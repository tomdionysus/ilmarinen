//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/repo/object_reader.h"

#include <algorithm>
#include <deque>
#include <iterator>
#include <set>
#include <string>

#include "dannan/encoding/zlib.h"
#include "ilmarinen/git/delta.h"
#include "ilmarinen/git/pack.h"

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
    throw StoredPackError(std::string("stored pack: a stream does not inflate: ") + error.what());
  }
  if (inflated.bytes.size() != size) throw StoredPackError("stored pack: a stream inflates to other than its size");
  return std::move(inflated.bytes);
}

}  // namespace

PackLayouts::PackLayouts(git::ObjectFormat format, std::vector<git::IndexedPack> packs) : _format(format) {
  for (const auto& pack : packs) {
    if (pack.index == nullptr || pack.index->multi()) throw std::invalid_argument("pack layouts: a pack's own index is needed");
    _packs[pack.name] = Layout{pack.index, {}};
  }
}

PackLayouts::Entry PackLayouts::at(const git::PackName& pack, uint64_t offset) {
  auto found = _packs.find(pack);
  if (found == _packs.end()) throw std::invalid_argument("pack layouts: a pack without its index");
  Layout& layout = found->second;
  if (layout.by_offset.empty() && layout.index->size() > 0) {
    layout.by_offset.reserve(layout.index->size());
    for (size_t at = 0; at < layout.index->size(); ++at) {
      const auto entry = layout.index->entry(at);
      layout.by_offset.emplace_back(entry.offset, entry.id);
    }
    std::sort(layout.by_offset.begin(), layout.by_offset.end());
  }
  const auto& entries = layout.by_offset;
  const auto entry = std::lower_bound(entries.begin(), entries.end(), offset, [](const auto& e, uint64_t at) { return e.first < at; });
  if (entry == entries.end() || entry->first != offset) throw StoredPackError("stored pack: an offset that is no entry of its pack");
  const uint64_t end = std::next(entry) == entries.end() ? layout.index->pack_bytes().length - git::raw_size(_format) : std::next(entry)->first;
  return {end - offset, entry->second};
}

uint64_t PackLayouts::piece_bytes(const git::PackName& pack) const {
  const auto found = _packs.find(pack);
  if (found == _packs.end()) throw std::invalid_argument("pack layouts: a pack without its index");
  return std::max<uint64_t>(found->second.index->pack_bytes().piece_bytes, 1);
}

struct ObjectReader::State {
  // One entry of a chain, from the object asked for down to a whole one:
  // its bytes, header and stream, read as one range.
  struct Link {
    Range range;
    std::optional<std::vector<uint8_t>> bytes{};
    std::optional<git::EntryHeader> header{};
    bool asked = false;
  };
  struct Job {
    ObjectId id;
    uint64_t size;
    std::vector<Link> chain;
  };
  struct Pending {
    Range range;
    uint64_t job;
    size_t link;
  };

  git::ObjectFormat format;
  const Locator* locator;
  PackLayouts* layouts;
  ReaderLimits limits;
  std::deque<std::pair<ObjectId, Location>> waiting;
  std::map<uint64_t, Job> active;
  uint64_t next_job = 0;
  std::vector<Pending> pending;
  std::vector<Range> outstanding;
  // Ranges asked for but not yet handed out, waiting for room among the
  // pieces; and each piece being read, with the ranges handed out in it.
  std::deque<Range> held;
  std::map<std::pair<git::PackName, uint64_t>, size_t> loading;
  std::vector<Range> to_request;
  std::vector<std::pair<ObjectId, std::optional<Looked>>> results;
  size_t wanted = 0;
  // Entries read lately, most recent first, within limits.cache_bytes.
  std::deque<std::pair<Range, std::vector<uint8_t>>> cache;
  size_t cached = 0;

  const std::vector<uint8_t>* cached_entry(const Range& range) const {
    for (const auto& [at, bytes] : cache)
      if (at == range) return &bytes;
    return nullptr;
  }

  void keep(const Range& range, std::span<const uint8_t> bytes) {
    if (bytes.size() > limits.cache_bytes || cached_entry(range)) return;
    cache.emplace_front(range, std::vector<uint8_t>(bytes.begin(), bytes.end()));
    cached += bytes.size();
    while (cached > limits.cache_bytes) {
      cached -= cache.back().second.size();
      cache.pop_back();
    }
  }

  Range range_of(const git::PackName& pack, uint64_t offset) {
    const auto entry = layouts->at(pack, offset);
    if (entry.length > limits.max_object_size + limits.max_object_size / 8 + 4096) throw StoredPackError("stored pack: an entry past max_object_size");
    return {pack, offset, entry.length};
  }

  void ask(uint64_t job, size_t link) {
    Link& l = active.at(job).chain[link];
    l.asked = true;
    pending.push_back({l.range, job, link});
    if (std::find(outstanding.begin(), outstanding.end(), l.range) == outstanding.end()) {
      outstanding.push_back(l.range);
      held.push_back(l.range);
      release();
    }
  }

  std::vector<std::pair<git::PackName, uint64_t>> pieces_of(const Range& range) const {
    const uint64_t piece = layouts->piece_bytes(range.pack);
    std::vector<std::pair<git::PackName, uint64_t>> out;
    const uint64_t last = (range.offset + std::max<uint64_t>(range.length, 1) - 1) / piece;
    for (uint64_t at = range.offset / piece; at <= last; ++at) out.emplace_back(range.pack, at);
    return out;
  }

  // Hands out every held range whose pieces fit beside those being read, in
  // the order asked; one wider than the bound only when nothing is read.
  void release() {
    const size_t bound = std::max<size_t>(limits.pieces_in_flight, 1);
    for (auto it = held.begin(); it != held.end();) {
      const auto pieces = pieces_of(*it);
      size_t added = 0;
      for (const auto& piece : pieces) added += loading.count(piece) ? 0 : 1;
      if (added > 0 && loading.size() + added > bound && !loading.empty()) {
        ++it;
        continue;
      }
      for (const auto& piece : pieces) ++loading[piece];
      to_request.push_back(*it);
      it = held.erase(it);
    }
  }

  void answered(const Range& range) {
    for (const auto& piece : pieces_of(range)) {
      const auto found = loading.find(piece);
      if (found != loading.end() && --found->second == 0) loading.erase(found);
    }
    release();
  }

  void pump() {
    while (active.size() < std::max<size_t>(limits.in_flight, 1) && !waiting.empty()) {
      const auto [id, location] = waiting.front();
      waiting.pop_front();
      const uint64_t job = next_job++;
      active.emplace(job, Job{id, location.size, {Link{range_of(location.pack, location.offset)}}});
      step(job);
    }
  }

  // Follows a job's chain down as its entries arrive; rebuilds it at a whole object.
  void step(uint64_t job_id) {
    Job& job = active.at(job_id);
    for (;;) {
      Link& last = job.chain.back();
      if (!last.bytes) {
        if (const auto* kept = cached_entry(last.range)) {
          last.bytes = *kept;
          continue;
        }
        if (!last.asked) ask(job_id, job.chain.size() - 1);
        return;
      }
      if (!last.header) {
        try {
          last.header = git::parse_entry_header(format, last.range.offset, *last.bytes);
        } catch (const git::MalformedPack& error) {
          throw StoredPackError(std::string("stored pack: an entry's header: ") + error.what());
        }
        if (!last.header || last.header->length >= last.bytes->size()) throw StoredPackError("stored pack: an entry shorter than its header and stream");
        if (last.header->size > limits.max_object_size) throw StoredPackError("stored pack: an entry past max_object_size");
      }
      if (is_whole(last.header->kind)) break;
      if (job.chain.size() > limits.max_delta_depth) throw StoredPackError("stored pack: a chain past max_delta_depth");
      Range base{};
      if (last.header->base_offset) {
        base = range_of(last.range.pack, *last.header->base_offset);
      } else {
        const auto found = locator->find(*last.header->base_id);
        if (!found) throw StoredPackError("stored pack: a delta's base no pack holds");
        base = range_of(found->pack, found->offset);
      }
      job.chain.push_back(Link{base});
    }
    const Link& whole = job.chain.back();
    const auto stream_of = [](const Link& link) { return std::span<const uint8_t>(*link.bytes).subspan(link.header->length); };
    auto content = inflate_exactly(stream_of(whole), whole.header->size);
    for (size_t at = job.chain.size() - 1; at-- > 0;) {
      const auto delta = inflate_exactly(stream_of(job.chain[at]), job.chain[at].header->size);
      try {
        content = git::apply_delta(content, delta, limits.max_object_size);
      } catch (const git::MalformedDelta& error) {
        throw StoredPackError(std::string("stored pack: a delta that does not apply: ") + error.what());
      }
    }
    if (content.size() != job.size) throw StoredPackError("stored pack: an object of another size than its index says");
    const auto type = static_cast<ObjectType>(whole.header->kind);
    results.emplace_back(job.id, Looked{type, content.size(), std::move(content)});
    active.erase(job_id);
    pump();
  }
};

ObjectReader::ObjectReader(git::ObjectFormat format, const Locator& locator, PackLayouts& layouts, ReaderLimits limits) : _state(std::make_unique<State>()) {
  _state->format = format;
  _state->locator = &locator;
  _state->layouts = &layouts;
  _state->limits = limits;
}

ObjectReader::~ObjectReader() = default;

void ObjectReader::want(const git::ObjectId& id, bool blob_content) {
  State& s = *_state;
  ++s.wanted;
  const auto found = s.locator->find(id);
  if (!found) {
    s.results.emplace_back(id, std::nullopt);
    return;
  }
  if (found->type == ObjectType::blob && !blob_content) {
    s.results.emplace_back(id, Looked{ObjectType::blob, found->size, {}});
    return;
  }
  s.waiting.emplace_back(id, *found);
  s.pump();
}

std::vector<Range> ObjectReader::requests() { return std::exchange(_state->to_request, {}); }

void ObjectReader::supply(const Range& range, std::span<const uint8_t> bytes) {
  State& s = *_state;
  const auto outstanding = std::find(s.outstanding.begin(), s.outstanding.end(), range);
  if (outstanding == s.outstanding.end()) throw std::logic_error("object reader: a range not asked for");
  if (bytes.size() != range.length) throw std::logic_error("object reader: a range answered short or long");
  if (std::find(s.held.begin(), s.held.end(), range) != s.held.end()) throw std::logic_error("object reader: a range not yet handed out");
  s.outstanding.erase(outstanding);
  s.answered(range);
  s.keep(range, bytes);
  std::set<uint64_t> jobs;
  for (auto it = s.pending.begin(); it != s.pending.end();) {
    if (it->range == range) {
      s.active.at(it->job).chain[it->link].bytes.emplace(bytes.begin(), bytes.end());
      jobs.insert(it->job);
      it = s.pending.erase(it);
    } else {
      ++it;
    }
  }
  for (const auto job : jobs)
    if (s.active.count(job)) s.step(job);
}

std::vector<std::pair<git::ObjectId, std::optional<Looked>>> ObjectReader::take() {
  auto out = std::exchange(_state->results, {});
  _state->wanted -= out.size();
  return out;
}

bool ObjectReader::idle() const noexcept { return _state->wanted == 0; }

}  // namespace ilmarinen::repo
