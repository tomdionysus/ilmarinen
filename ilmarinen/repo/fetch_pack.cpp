//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/repo/fetch_pack.h"

#include <algorithm>
#include <map>
#include <optional>
#include <string>
#include <utility>

namespace ilmarinen::repo {
namespace {

using git::ObjectId;
using git::ObjectType;
using git::PackEntryKind;

bool is_whole(PackEntryKind kind) noexcept { return !(kind == PackEntryKind::ofs_delta || kind == PackEntryKind::ref_delta); }

// Runs `step`, giving what the stored packs refuse as a FetchPackError.
template <class Step>
void as_fetch_pack(Step&& step) {
  try {
    step();
  } catch (const FetchPackError&) {
    throw;
  } catch (const StoredPackError& error) {
    throw FetchPackError(error.what());
  }
}

}  // namespace

struct FetchPack::State {
  // A delta on a base the client holds, for a thin pack: `thin`.
  enum class Plan : uint8_t { copy, delta, thin, rebuild };
  enum class Phase : uint8_t { headers, write, done };
  enum class Want : uint8_t { header, stream };

  struct Item {
    ObjectId id;
    ObjectType type;
    git::PackName pack;
    uint64_t offset;
    uint64_t length;
    std::optional<git::EntryHeader> header{};
    ObjectId base = ObjectId::null(git::ObjectFormat::sha1);
    Plan plan = Plan::copy;
    uint64_t out_offset = 0;
    uint8_t mark = 0;
  };

  struct Pending {
    Range range;
    Want want;
    size_t index;
  };

  State(git::ObjectFormat with_format, const Locator& with_locator, std::vector<git::IndexedPack> packs, FetchPackOptions with_options)
      : format(with_format),
        options(with_options),
        locator(&with_locator),
        layouts(with_format, std::move(packs)),
        reader(with_format, with_locator, layouts, ReaderLimits{with_options.max_object_size, with_options.max_delta_depth, 1}) {}

  git::ObjectFormat format;
  FetchPackOptions options;
  const Locator* locator;
  PackLayouts layouts;
  ObjectReader reader;
  git::PackSink sink;
  std::vector<Item> items;
  std::map<ObjectId, size_t> by_id;

  Phase phase = Phase::headers;
  size_t next_header = 0;
  size_t headers_owed = 0;
  std::vector<size_t> order;
  size_t next_write = 0;
  bool stream_asked = false;
  bool rebuild_asked = false;
  std::vector<Pending> asked;
  std::vector<Pending> pending;
  std::optional<git::PackWriter> writer;
  ObjectId checksum = ObjectId::null(git::ObjectFormat::sha1);
  size_t reused = 0;
  size_t rebuilt = 0;

  void ask(const Range& range, Want want, size_t index) {
    asked.push_back({range, want, index});
    pending.push_back({range, want, index});
  }

  void advance() {
    for (;;) {
      if (phase == Phase::headers) {
        while (next_header < items.size() && headers_owed < options.batch) {
          const Item& item = items[next_header];
          ask({item.pack, item.offset, std::min<uint64_t>(item.length, git::max_entry_header)}, Want::header, next_header);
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
          ask({item.pack, item.offset + item.header->length, item.length - item.header->length}, Want::stream, order[next_write]);
          stream_asked = true;
          return;
        }
        if (!rebuild_asked) {
          reader.want(item.id, true);
          rebuild_asked = true;
        }
        auto done = reader.take();
        if (done.empty()) return;
        auto& looked = done.front().second;
        if (!looked) throw FetchPackError("fetch pack: no pack holds " + item.id.hex());
        if (looked->type != item.type) throw FetchPackError("fetch pack: a stored object of another type than listed");
        item.out_offset = writer->add_object(looked->type, looked->content);
        rebuild_asked = false;
        ++rebuilt;
        ++next_write;
        continue;
      }
      return;
    }
  }

  // Which deltas go as deltas, and the order that writes each base first.
  void plan() {
    for (auto& item : items) {
      if (is_whole(item.header->kind)) {
        item.plan = Plan::copy;
      } else if (by_id.count(item.base)) {
        item.plan = Plan::delta;
      } else if (options.client_has && options.client_has(item.base)) {
        item.plan = Plan::thin;
      } else {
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

  void read_header(size_t at, const Range& range, std::span<const uint8_t> bytes) {
    Item& item = items[at];
    std::optional<git::EntryHeader> header;
    try {
      header = git::parse_entry_header(format, range.offset, bytes);
    } catch (const git::MalformedPack& error) {
      throw FetchPackError(std::string("fetch pack: a stored entry's header: ") + error.what());
    }
    if (!header) throw FetchPackError("fetch pack: a stored entry shorter than its header");
    if (header->size > options.max_object_size) throw FetchPackError("fetch pack: a stored entry past max_object_size");
    item.header = header;
    if (!is_whole(header->kind)) item.base = header->base_id ? *header->base_id : layouts.at(item.pack, *header->base_offset).id;
    --headers_owed;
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
                     FetchPackOptions options) {
  if (options.batch == 0) options.batch = 1;
  _state = std::make_unique<State>(format, locator, std::move(packs), options);
  State& s = *_state;
  s.sink = std::move(sink);
  as_fetch_pack([&] {
    for (const auto& object : objects) {
      if (s.by_id.count(object.id)) continue;
      const auto found = locator.find(object.id);
      if (!found) throw FetchPackError("fetch pack: no pack holds " + object.id.hex());
      if (found->type != object.type) throw FetchPackError("fetch pack: " + object.id.hex() + " is stored as another type than listed");
      const auto entry = s.layouts.at(found->pack, found->offset);
      if (entry.length > s.options.max_object_size + s.options.max_object_size / 8 + 4096) throw FetchPackError("fetch pack: an entry past max_object_size");
      s.by_id[object.id] = s.items.size();
      s.items.push_back({object.id, object.type, found->pack, found->offset, entry.length});
    }
    s.advance();
  });
}

FetchPack::~FetchPack() = default;

std::vector<Range> FetchPack::requests() {
  std::vector<Range> out;
  for (const auto& pending : _state->asked) out.push_back(pending.range);
  _state->asked.clear();
  for (auto& range : _state->reader.requests()) out.push_back(range);
  return out;
}

void FetchPack::supply(const Range& range, std::span<const uint8_t> bytes) {
  State& s = *_state;
  as_fetch_pack([&] {
    const auto found = std::find_if(s.pending.begin(), s.pending.end(), [&](const State::Pending& p) { return p.range == range; });
    if (found == s.pending.end()) {
      // The reader's, for a rebuild; it refuses a range it did not ask for either.
      s.reader.supply(range, bytes);
    } else {
      if (bytes.size() != range.length) throw std::logic_error("fetch pack: a range answered short or long");
      const State::Pending pending = *found;
      s.pending.erase(found);
      if (pending.want == State::Want::header) {
        s.read_header(pending.index, range, bytes);
      } else {
        s.write_copied(pending.index, bytes);
      }
    }
    s.advance();
  });
}

bool FetchPack::finished() const noexcept { return _state->phase == State::Phase::done; }

const git::ObjectId& FetchPack::checksum() const { return _state->checksum; }

size_t FetchPack::reused_deltas() const noexcept { return _state->reused; }

size_t FetchPack::rebuilt() const noexcept { return _state->rebuilt; }

}  // namespace ilmarinen::repo
