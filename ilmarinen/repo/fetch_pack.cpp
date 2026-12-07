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
  // `later`: a delta on a listed base not yet written, read again after the
  // stream. `thin`: a delta on a base the client holds.
  enum class Plan : uint8_t { unknown, copy, delta, thin, later, rebuild };
  // The stream of stored order, the rebuilds, the deltas read again.
  enum class Phase : uint8_t { stream, rebuild, again, done };

  struct Item {
    ObjectId id;
    ObjectType type;
    git::PackName pack;
    uint64_t offset;
    uint64_t length;
    std::optional<git::EntryHeader> header{};
    ObjectId base = ObjectId::null(git::ObjectFormat::sha1);
    Plan plan = Plan::unknown;
    bool written = false;
    uint64_t out_offset = 0;
    uint32_t depth = 0;
    uint8_t mark = 0;
  };

  // Entries of one pack read as one stretch of bytes.
  struct Run {
    git::PackName pack;
    uint64_t start;
    uint64_t end;
  };

  struct Span {
    Range range;
    uint64_t sequence;
  };

  State(git::ObjectFormat with_format, const Locator& with_locator, std::vector<git::IndexedPack> with_packs, FetchPackOptions with_options)
      : format(with_format),
        options(with_options),
        locator(&with_locator),
        packs(with_packs),
        layouts(with_format, std::move(with_packs)),
        reader(with_format, with_locator, layouts,
               ReaderLimits{with_options.max_object_size, with_options.max_delta_depth, std::max<size_t>(1, with_options.rebuilds_in_flight)}) {}

  git::ObjectFormat format;
  FetchPackOptions options;
  const Locator* locator;
  std::vector<git::IndexedPack> packs;
  PackLayouts layouts;
  ObjectReader reader;
  git::PackSink sink;
  std::vector<Item> items;
  std::map<ObjectId, size_t> by_id;
  std::optional<git::PackWriter> writer;

  Phase phase = Phase::stream;
  // The entries of this pass in the order they are read, and their runs.
  std::vector<size_t> order;
  std::vector<Run> runs;
  // The next span to ask for: its run and offset.
  size_t next_run = 0;
  uint64_t next_at = 0;
  uint64_t next_sequence = 0;
  // Spans asked for and not yet handed back; spans arrived ahead of their turn.
  std::vector<Span> asked;
  std::vector<Span> owed;
  std::map<uint64_t, std::vector<uint8_t>> early;
  uint64_t due = 0;
  // Where the span being taken in stands: the entry, its header so far, its
  // stream's bytes still to come.
  size_t at_entry = 0;
  std::vector<uint8_t> head;
  bool in_stream = false;
  uint64_t stream_left = 0;
  bool copying = false;

  std::vector<size_t> rebuilds;
  size_t next_rebuild = 0;
  size_t rebuilds_owed = 0;
  std::vector<size_t> again;

  ObjectId checksum = ObjectId::null(git::ObjectFormat::sha1);
  size_t reused = 0;
  size_t rebuilt = 0;
  size_t written = 0;

  uint64_t piece_bytes(const git::PackName& pack) const {
    for (const auto& indexed : packs)
      if (indexed.name == pack) return indexed.index->pack_bytes().piece_bytes;
    throw std::invalid_argument("fetch pack: a pack not given");
  }

  // The pass over `entries`, in that order: runs of near neighbours.
  void begin_pass(std::vector<size_t> entries) {
    order = std::move(entries);
    runs.clear();
    for (const size_t at : order) {
      const Item& item = items[at];
      if (!runs.empty() && runs.back().pack == item.pack && item.offset >= runs.back().end && item.offset - runs.back().end <= options.gap_bytes) {
        runs.back().end = item.offset + item.length;
      } else {
        runs.push_back({item.pack, item.offset, item.offset + item.length});
      }
    }
    next_run = 0;
    next_at = runs.empty() ? 0 : runs[0].start;
    at_entry = 0;
    head.clear();
    in_stream = false;
  }

  bool pass_done() const { return at_entry == order.size() && owed.empty(); }

  void ask_spans() {
    while (owed.size() < options.spans_in_flight && next_run < runs.size()) {
      const Run& run = runs[next_run];
      uint64_t end = std::min(run.end, next_at + options.span_bytes);
      const uint64_t piece = piece_bytes(run.pack);
      if (piece != 0) end = std::min(end, (next_at / piece + 1) * piece);
      const Span span{{run.pack, next_at, end - next_at}, next_sequence++};
      asked.push_back(span);
      owed.push_back(span);
      next_at = end;
      if (next_at == run.end && ++next_run < runs.size()) next_at = runs[next_run].start;
    }
  }

  // The span's bytes, taken in entry by entry.
  void take_span(const Range& range, std::span<const uint8_t> bytes) {
    uint64_t at = range.offset;
    while (!bytes.empty()) {
      if (at_entry == order.size()) throw std::logic_error("fetch pack: bytes past the pass");
      Item& item = items[order[at_entry]];
      if (!in_stream) {
        if (at < item.offset) {  // a gap read through
          const uint64_t skip = std::min<uint64_t>(item.offset - at, bytes.size());
          at += skip;
          bytes = bytes.subspan(skip);
          continue;
        }
        const size_t whole = static_cast<size_t>(std::min<uint64_t>(item.length, git::max_entry_header));
        const size_t take = std::min(whole - head.size(), bytes.size());
        head.insert(head.end(), bytes.begin(), bytes.begin() + static_cast<ptrdiff_t>(take));
        std::optional<git::EntryHeader> header;
        try {
          header = git::parse_entry_header(format, item.offset, head);
        } catch (const git::MalformedPack& error) {
          throw FetchPackError(std::string("fetch pack: a stored entry's header: ") + error.what());
        }
        if (!header) {
          if (head.size() == whole) throw FetchPackError("fetch pack: a stored entry shorter than its header");
          at += take;
          bytes = bytes.subspan(take);
          continue;
        }
        // The header ends within what this span gave: the rest is stream.
        const size_t used = take - (head.size() - header->length);
        at += used;
        bytes = bytes.subspan(used);
        head.clear();
        if (item.length <= header->length) throw FetchPackError("fetch pack: a stored entry with no stream");
        start_entry(item, *header);
        if (phase == Phase::again && !copying) throw FetchPackError("fetch pack: a delta read again could not be written");
        in_stream = true;
        stream_left = item.length - header->length;
        continue;
      }
      const uint64_t take = std::min<uint64_t>(stream_left, bytes.size());
      if (copying) writer->copy_more(bytes.first(static_cast<size_t>(take)));
      at += take;
      bytes = bytes.subspan(static_cast<size_t>(take));
      stream_left -= take;
      if (stream_left == 0) {
        if (copying) {
          item.written = true;
          ++written;
        }
        copying = false;
        in_stream = false;
        ++at_entry;
      }
    }
  }

  // An entry whose header is read: written now, later, or rebuilt.
  void start_entry(Item& item, const git::EntryHeader& header) {
    if (header.size > options.max_object_size) throw FetchPackError("fetch pack: a stored entry past max_object_size");
    item.header = header;
    copying = false;
    if (is_whole(header.kind)) {
      if (static_cast<ObjectType>(header.kind) != item.type) throw FetchPackError("fetch pack: a stored object of another type than listed");
      item.plan = Plan::copy;
      item.depth = 0;
      item.out_offset = writer->begin_copy(header.kind, header.size, std::nullopt, std::nullopt);
      copying = true;
      return;
    }
    item.base = header.base_id ? *header.base_id : layouts.at(item.pack, *header.base_offset).id;
    const auto listed = by_id.find(item.base);
    if (listed != by_id.end() && items[listed->second].written) {
      const Item& base = items[listed->second];
      if (base.depth + 1 > options.max_delta_depth) {
        item.plan = Plan::rebuild;
        return;
      }
      item.plan = Plan::delta;
      item.depth = base.depth + 1;
      item.out_offset = options.ofs_delta ? writer->begin_copy(PackEntryKind::ofs_delta, header.size, base.out_offset, std::nullopt)
                                          : writer->begin_copy(PackEntryKind::ref_delta, header.size, std::nullopt, base.id);
      ++reused;
      copying = true;
      return;
    }
    if (phase == Phase::again) throw FetchPackError("fetch pack: a delta read again before its base");
    if (options.client_has && options.client_has(item.base)) {
      item.plan = Plan::thin;
      item.depth = 1;
      item.out_offset = writer->begin_copy(PackEntryKind::ref_delta, header.size, std::nullopt, item.base);
      ++reused;
      copying = true;
      return;
    }
    item.plan = listed != by_id.end() ? Plan::later : Plan::rebuild;
  }

  // The deltas read again, each after its base, and what joins the rebuilds:
  // a cycle, or a chain past the bound.
  void settle_later() {
    for (size_t at = 0; at < items.size(); ++at) {
      if (items[at].plan == Plan::later) visit(at);
    }
    for (size_t at = 0; at < items.size(); ++at) {
      if (items[at].plan == Plan::rebuild) rebuilds.push_back(at);
    }
  }

  void visit(size_t at) {
    Item& item = items[at];
    if (item.mark == 2) return;
    item.mark = 1;
    Item& base = items[by_id.at(item.base)];
    if (base.plan == Plan::later) {
      if (base.mark == 1) {
        item.plan = Plan::rebuild;
      } else {
        visit(by_id.at(item.base));
      }
    }
    if (item.plan == Plan::later) {
      const uint32_t below = base.plan == Plan::rebuild ? 0 : base.depth;
      if (below + 1 > options.max_delta_depth) {
        item.plan = Plan::rebuild;
      } else {
        item.depth = below + 1;
        again.push_back(at);
      }
    }
    item.mark = 2;
  }

  void advance() {
    for (;;) {
      if (phase == Phase::stream) {
        ask_spans();
        drain();
        if (!pass_done()) return;
        settle_later();
        phase = Phase::rebuild;
        continue;
      }
      if (phase == Phase::rebuild) {
        while (next_rebuild < rebuilds.size() && rebuilds_owed < std::max<size_t>(1, options.rebuilds_in_flight)) {
          reader.want(items[rebuilds[next_rebuild++]].id, true);
          ++rebuilds_owed;
        }
        for (auto& [id, looked] : reader.take()) {
          --rebuilds_owed;
          if (!looked) throw FetchPackError("fetch pack: no pack holds " + id.hex());
          Item& item = items[by_id.at(id)];
          if (looked->type != item.type) throw FetchPackError("fetch pack: a stored object of another type than listed");
          item.out_offset = writer->add_object(looked->type, looked->content);
          item.written = true;
          item.depth = 0;
          ++rebuilt;
          ++written;
        }
        if (next_rebuild < rebuilds.size() || rebuilds_owed > 0) {
          if (next_rebuild < rebuilds.size() && rebuilds_owed < std::max<size_t>(1, options.rebuilds_in_flight)) continue;
          return;
        }
        phase = Phase::again;
        begin_pass(std::move(again));
        continue;
      }
      if (phase == Phase::again) {
        ask_spans();
        drain();
        if (!pass_done()) return;
        checksum = writer->finish();
        phase = Phase::done;
        return;
      }
      return;
    }
  }

  // The spans that have arrived in their turn, taken in.
  void drain() {
    for (auto found = early.find(due); found != early.end(); found = early.find(due)) {
      const auto bytes = std::move(found->second);
      early.erase(found);
      take_due(bytes);
    }
  }

  void take_due(std::span<const uint8_t> bytes) {
    const Span span = owed.front();
    owed.erase(owed.begin());
    ++due;
    take_span(span.range, bytes);
  }
};

FetchPack::FetchPack(git::ObjectFormat format, std::vector<Listed> objects, const Locator& locator, std::vector<git::IndexedPack> packs, git::PackSink sink,
                     FetchPackOptions options) {
  if (options.span_bytes == 0 || options.spans_in_flight == 0) throw std::invalid_argument("fetch pack: a span size or spans in flight of zero");
  // Oldest first: the snapshot holds them newest first.
  std::map<git::PackName, size_t> age;
  for (size_t i = 0; i < packs.size(); ++i) age[packs[i].name] = packs.size() - 1 - i;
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
    std::vector<size_t> stored(s.items.size());
    for (size_t i = 0; i < stored.size(); ++i) stored[i] = i;
    std::sort(stored.begin(), stored.end(), [&](size_t a, size_t b) {
      const auto& x = s.items[a];
      const auto& y = s.items[b];
      return std::pair(age.at(x.pack), x.offset) < std::pair(age.at(y.pack), y.offset);
    });
    s.writer.emplace(format, static_cast<uint32_t>(s.items.size()), s.sink);
    s.begin_pass(std::move(stored));
    s.advance();
  });
}

FetchPack::~FetchPack() = default;

std::vector<Range> FetchPack::requests() {
  std::vector<Range> out;
  for (const auto& span : _state->asked) out.push_back(span.range);
  _state->asked.clear();
  for (auto& range : _state->reader.requests()) out.push_back(range);
  return out;
}

void FetchPack::supply(const Range& range, std::span<const uint8_t> bytes) {
  State& s = *_state;
  as_fetch_pack([&] {
    const auto found = std::find_if(s.owed.begin(), s.owed.end(), [&](const State::Span& span) { return span.range == range; });
    if (found == s.owed.end() || s.early.count(found->sequence)) {
      // The reader's, for a rebuild; it refuses a range it did not ask for either.
      s.reader.supply(range, bytes);
    } else {
      if (bytes.size() != range.length) throw std::logic_error("fetch pack: a range answered short or long");
      if (found->sequence == s.due) {
        s.take_due(bytes);
      } else {
        s.early[found->sequence] = std::vector<uint8_t>(bytes.begin(), bytes.end());
      }
    }
    s.advance();
  });
}

bool FetchPack::finished() const noexcept { return _state->phase == State::Phase::done; }

const git::ObjectId& FetchPack::checksum() const { return _state->checksum; }

size_t FetchPack::reused_deltas() const noexcept { return _state->reused; }

size_t FetchPack::rebuilt() const noexcept { return _state->rebuilt; }

size_t FetchPack::written() const noexcept { return _state->written; }

size_t FetchPack::total() const noexcept { return _state->items.size(); }

}  // namespace ilmarinen::repo
