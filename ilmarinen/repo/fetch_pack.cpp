//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/repo/fetch_pack.h"

#include <algorithm>
#include <iterator>
#include <map>
#include <optional>
#include <string>
#include <utility>

#include "dannan/encoding/zlib.h"
#include "ilmarinen/git/delta.h"

namespace ilmarinen::repo {
namespace {

using git::ObjectId;
using git::ObjectType;
using git::PackEntryKind;

bool is_whole(PackEntryKind kind) noexcept { return !(kind == PackEntryKind::ofs_delta || kind == PackEntryKind::ref_delta); }

std::vector<uint8_t> inflate_exactly(std::span<const uint8_t> stream, uint64_t size) {
  dannan::encoding::Inflated inflated;
  try {
    inflated = dannan::encoding::inflate(stream, size);
  } catch (const std::runtime_error& error) {
    throw FetchPackError(std::string("fetch pack: a stored stream does not inflate: ") + error.what());
  }
  if (inflated.bytes.size() != size) throw FetchPackError("fetch pack: a stored stream inflates to other than its size");
  return std::move(inflated.bytes);
}

}  // namespace

struct FetchPack::State {
  // A delta on a base the client holds, for a thin pack: `thin`.
  enum class Plan : uint8_t { copy, delta, thin, rebuild };
  enum class Phase : uint8_t { headers, write, done };
  enum class Want : uint8_t { item_header, item_stream, link_header, link_stream };

  struct PackInfo {
    const git::PackIndex* index = nullptr;
    // Every entry's offset and id, by offset: an entry's length and an
    // ofs-delta's base. Made when the pack is first read.
    std::vector<std::pair<uint64_t, ObjectId>> by_offset;
  };

  struct Item {
    ObjectId id;
    ObjectType type;
    git::PackName pack;
    uint64_t offset;
    uint64_t length;
    std::optional<git::EntryHeader> header;
    ObjectId base = ObjectId::null(git::ObjectFormat::sha1);
    Plan plan = Plan::copy;
    uint64_t out_offset = 0;
    uint8_t mark = 0;
  };

  // One entry of a chain being rebuilt, from the listed object down.
  struct Link {
    git::PackName pack;
    uint64_t offset;
    uint64_t length;
    std::optional<git::EntryHeader> header;
    bool header_asked = false;
    bool stream_asked = false;
    std::optional<std::vector<uint8_t>> stream;
  };

  struct Pending {
    Range range;
    Want want;
    size_t index;
  };

  git::ObjectFormat format;
  FetchPackOptions options;
  const Locator* locator;
  git::PackSink sink;
  std::map<git::PackName, PackInfo> packs;
  std::vector<Item> items;
  std::map<ObjectId, size_t> by_id;

  Phase phase = Phase::headers;
  size_t next_header = 0;
  size_t headers_owed = 0;
  std::vector<size_t> order;
  size_t next_write = 0;
  bool stream_asked = false;
  std::vector<Link> chain;
  std::vector<Pending> asked;
  std::vector<Pending> pending;
  std::optional<git::PackWriter> writer;
  ObjectId checksum = ObjectId::null(git::ObjectFormat::sha1);
  size_t reused = 0;
  size_t rebuilt = 0;

  PackInfo& info(const git::PackName& pack) {
    auto found = packs.find(pack);
    if (found == packs.end()) throw std::invalid_argument("fetch pack: a pack without its index");
    PackInfo& out = found->second;
    if (out.by_offset.empty() && out.index->size() > 0) {
      out.by_offset.reserve(out.index->size());
      for (size_t at = 0; at < out.index->size(); ++at) {
        const auto entry = out.index->entry(at);
        out.by_offset.emplace_back(entry.offset, entry.id);
      }
      std::sort(out.by_offset.begin(), out.by_offset.end());
    }
    return out;
  }

  // The entry at `offset` of `pack`: where the next begins, or the checksum.
  std::pair<uint64_t, ObjectId> entry_at(const git::PackName& pack, uint64_t offset) {
    PackInfo& in = info(pack);
    const auto found = std::lower_bound(in.by_offset.begin(), in.by_offset.end(), offset, [](const auto& e, uint64_t at) { return e.first < at; });
    if (found == in.by_offset.end() || found->first != offset) throw FetchPackError("fetch pack: an offset that is no entry of its pack");
    const uint64_t end = std::next(found) == in.by_offset.end() ? in.index->pack_bytes().length - git::raw_size(format) : std::next(found)->first;
    const uint64_t length = end - offset;
    if (length > options.max_object_size + options.max_object_size / 8 + 4096) throw FetchPackError("fetch pack: an entry past max_object_size");
    return {length, found->second};
  }

  void ask(const Range& range, Want want, size_t index) {
    asked.push_back({range, want, index});
    pending.push_back({range, want, index});
  }

  git::EntryHeader header_of(const Range& range, std::span<const uint8_t> bytes) {
    std::optional<git::EntryHeader> header;
    try {
      header = git::parse_entry_header(format, range.offset, bytes);
    } catch (const git::MalformedPack& error) {
      throw FetchPackError(std::string("fetch pack: a stored entry's header: ") + error.what());
    }
    if (!header) throw FetchPackError("fetch pack: a stored entry shorter than its header");
    if (header->size > options.max_object_size) throw FetchPackError("fetch pack: a stored entry past max_object_size");
    return *header;
  }

  // A delta's base, as an id.
  ObjectId base_of(const git::PackName& pack, const git::EntryHeader& header) {
    if (header.base_id) return *header.base_id;
    return entry_at(pack, *header.base_offset).second;
  }

  void advance() {
    for (;;) {
      if (phase == Phase::headers) {
        while (next_header < items.size() && headers_owed < options.batch) {
          const Item& item = items[next_header];
          ask({item.pack, item.offset, std::min<uint64_t>(item.length, git::max_entry_header)}, Want::item_header, next_header);
          ++next_header;
          ++headers_owed;
        }
        if (headers_owed > 0) return;
        plan();
        writer.emplace(format, static_cast<uint32_t>(items.size()), sink);
        phase = Phase::write;
        continue;
      }
      if (phase == Phase::write) {
        if (next_write == order.size()) {
          checksum = writer->finish();
          phase = Phase::done;
          return;
        }
        Item& item = items[order[next_write]];
        if (item.plan != Plan::rebuild) {
          if (stream_asked) return;
          if (item.length <= item.header->length) throw FetchPackError("fetch pack: a stored entry with no stream");
          ask({item.pack, item.offset + item.header->length, item.length - item.header->length}, Want::item_stream, order[next_write]);
          stream_asked = true;
          return;
        }
        if (!step_chain(item)) return;
        continue;
      }
      return;
    }
  }

  // Whether the chain of the item next written is rebuilt and written.
  bool step_chain(Item& item) {
    if (chain.empty()) chain.push_back({item.pack, item.offset, item.length, item.header, true, false, std::nullopt});
    for (;;) {
      Link& last = chain.back();
      if (!last.header) {
        if (!last.header_asked) {
          ask({last.pack, last.offset, std::min<uint64_t>(last.length, git::max_entry_header)}, Want::link_header, chain.size() - 1);
          last.header_asked = true;
        }
        return false;
      }
      if (is_whole(last.header->kind)) break;
      if (chain.size() > options.max_delta_depth) throw FetchPackError("fetch pack: a chain past max_delta_depth");
      git::PackName pack = last.pack;
      uint64_t offset;
      if (last.header->base_offset) {
        offset = *last.header->base_offset;
      } else {
        const auto found = locator->find(*last.header->base_id);
        if (!found) throw FetchPackError("fetch pack: a stored delta's base no pack holds");
        pack = found->pack;
        offset = found->offset;
      }
      const auto [length, id] = entry_at(pack, offset);
      chain.push_back({pack, offset, length, std::nullopt, false, false, std::nullopt});
    }
    bool owed = false;
    for (size_t at = 0; at < chain.size(); ++at) {
      Link& link = chain[at];
      if (link.stream) continue;
      owed = true;
      if (link.stream_asked) continue;
      if (link.length <= link.header->length) throw FetchPackError("fetch pack: a stored entry with no stream");
      ask({link.pack, link.offset + link.header->length, link.length - link.header->length}, Want::link_stream, at);
      link.stream_asked = true;
    }
    if (owed) return false;
    const Link& whole = chain.back();
    const auto type = static_cast<ObjectType>(whole.header->kind);
    if (type != item.type) throw FetchPackError("fetch pack: a stored object of another type than listed");
    auto content = inflate_exactly(*whole.stream, whole.header->size);
    for (size_t at = chain.size() - 1; at-- > 0;) {
      const auto delta = inflate_exactly(*chain[at].stream, chain[at].header->size);
      try {
        content = git::apply_delta(content, delta, options.max_object_size);
      } catch (const git::MalformedDelta& error) {
        throw FetchPackError(std::string("fetch pack: a stored delta that does not apply: ") + error.what());
      }
    }
    item.out_offset = writer->add_object(type, content);
    chain.clear();
    ++rebuilt;
    ++next_write;
    return true;
  }

  // Which deltas go as deltas, and the order that writes each base first.
  void plan() {
    for (auto& item : items) {
      if (is_whole(item.header->kind)) {
        item.plan = Plan::copy;
      } else {
        if (by_id.count(item.base))
          item.plan = Plan::delta;
        else if (options.client_has && options.client_has(item.base))
          item.plan = Plan::thin;
        else
          item.plan = Plan::rebuild;
      }
    }
    for (size_t at = 0; at < items.size(); ++at) visit(at, 0);
  }

  void visit(size_t at, uint32_t depth) {
    Item& item = items[at];
    if (item.mark == 2) return;
    item.mark = 1;
    if (item.plan == Plan::delta) {
      const size_t base = by_id.at(item.base);
      // A cycle, or a chain of listed deltas past the bound: rebuilt whole.
      if (items[base].mark == 1 || depth >= options.max_delta_depth) {
        item.plan = Plan::rebuild;
      } else {
        visit(base, depth + 1);
      }
    }
    order.push_back(at);
    item.mark = 2;
  }

  void write_copied(size_t at, std::span<const uint8_t> stream) {
    Item& item = items[at];
    if (item.plan == Plan::copy) {
      if (static_cast<ObjectType>(item.header->kind) != item.type) throw FetchPackError("fetch pack: a stored object of another type than listed");
      item.out_offset = writer->copy_entry(item.header->kind, item.header->size, std::nullopt, std::nullopt, stream);
    } else if (item.plan == Plan::thin) {
      item.out_offset = writer->copy_entry(PackEntryKind::ref_delta, item.header->size, std::nullopt, item.base, stream);
      ++reused;
    } else {
      const Item& base = items[by_id.at(item.base)];
      if (options.ofs_delta) {
        item.out_offset = writer->copy_entry(PackEntryKind::ofs_delta, item.header->size, base.out_offset, std::nullopt, stream);
      } else {
        item.out_offset = writer->copy_entry(PackEntryKind::ref_delta, item.header->size, std::nullopt, base.id, stream);
      }
      ++reused;
    }
    stream_asked = false;
    ++next_write;
  }
};

FetchPack::FetchPack(git::ObjectFormat format, std::vector<Listed> objects, const Locator& locator, std::vector<git::IndexedPack> packs, git::PackSink sink,
                     FetchPackOptions options)
    : _state(std::make_unique<State>()) {
  State& s = *_state;
  s.format = format;
  s.options = options;
  if (s.options.batch == 0) s.options.batch = 1;
  s.locator = &locator;
  s.sink = std::move(sink);
  for (const auto& pack : packs) {
    if (pack.index == nullptr || pack.index->multi()) throw std::invalid_argument("fetch pack: a pack's own index is needed");
    s.packs[pack.name] = State::PackInfo{pack.index, {}};
  }
  for (const auto& object : objects) {
    if (s.by_id.count(object.id)) continue;
    const auto found = locator.find(object.id);
    if (!found) throw FetchPackError("fetch pack: no pack holds " + object.id.hex());
    if (found->type != object.type) throw FetchPackError("fetch pack: " + object.id.hex() + " is stored as another type than listed");
    const auto [length, id] = s.entry_at(found->pack, found->offset);
    s.by_id[object.id] = s.items.size();
    s.items.push_back({object.id, object.type, found->pack, found->offset, length, std::nullopt});
  }
  s.advance();
}

FetchPack::~FetchPack() = default;

std::vector<Range> FetchPack::requests() {
  std::vector<Range> out;
  for (const auto& pending : _state->asked) out.push_back(pending.range);
  _state->asked.clear();
  return out;
}

void FetchPack::supply(const Range& range, std::span<const uint8_t> bytes) {
  State& s = *_state;
  const auto found = std::find_if(s.pending.begin(), s.pending.end(), [&](const State::Pending& p) { return p.range == range; });
  if (found == s.pending.end()) throw std::logic_error("fetch pack: a range not asked for");
  if (bytes.size() != range.length) throw std::logic_error("fetch pack: a range answered short or long");
  const State::Pending pending = *found;
  s.pending.erase(found);
  switch (pending.want) {
    case State::Want::item_header: {
      auto& item = s.items[pending.index];
      item.header = s.header_of(range, bytes);
      if (!is_whole(item.header->kind)) item.base = s.base_of(item.pack, *item.header);
      --s.headers_owed;
      break;
    }
    case State::Want::item_stream:
      s.write_copied(pending.index, bytes);
      break;
    case State::Want::link_header:
      s.chain[pending.index].header = s.header_of(range, bytes);
      break;
    case State::Want::link_stream:
      s.chain[pending.index].stream.emplace(bytes.begin(), bytes.end());
      break;
  }
  s.advance();
}

bool FetchPack::finished() const noexcept { return _state->phase == State::Phase::done; }

const git::ObjectId& FetchPack::checksum() const { return _state->checksum; }

size_t FetchPack::reused_deltas() const noexcept { return _state->reused; }

size_t FetchPack::rebuilt() const noexcept { return _state->rebuilt; }

}  // namespace ilmarinen::repo
