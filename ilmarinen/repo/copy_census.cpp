//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/repo/copy_census.h"

#include <algorithm>
#include <boost/asio/post.hpp>
#include <boost/asio/strand.hpp>
#include <optional>
#include <set>
#include <stdexcept>
#include <utility>

#include "dagda/store/object_id.h"
#include "dannan/contract/time_wait.h"
#include "dannan/encoding/base.h"
#include "ilmarinen/limit/call_limit.h"
#include "ilmarinen/repo/lfs_store.h"

namespace ilmarinen::repo {

std::string_view kind_name(StoredKind kind) noexcept {
  switch (kind) {
    case StoredKind::pack_index:
      return "pack_index";
    case StoredKind::pack_piece:
      return "pack_piece";
    case StoredKind::multi_pack_index:
      return "multi_pack_index";
    case StoredKind::reach_index:
      return "reach_index";
    case StoredKind::lfs_piece:
      return "lfs_piece";
  }
  return "unknown";
}

bool counted(StoredKind kind) noexcept { return kind == StoredKind::pack_piece || kind == StoredKind::lfs_piece; }

namespace {

using Stage = CensusCursor::Stage;

constexpr size_t hex_digits = 64;

char stage_letter(Stage stage) noexcept {
  switch (stage) {
    case Stage::multi_pack_index:
      return 'm';
    case Stage::reach_index:
      return 'r';
    case Stage::pack:
      return 'p';
    case Stage::lfs:
      return 'l';
  }
  return '?';
}

bool zero(const dagda::store::ObjectId& id) noexcept {
  return std::all_of(id.bytes.begin(), id.bytes.end(), [](uint8_t b) { return b == 0; });
}

// Sixty-four lowercase hex digits as an id; none for any other text.
std::optional<dagda::store::ObjectId> id_of_hex(std::string_view text) {
  if (text.size() != hex_digits) return std::nullopt;
  for (const char c : text)
    if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return std::nullopt;
  const auto bytes = dannan::encoding::unhex(text);
  if (!bytes || bytes->size() != dagda::store::ObjectId{}.bytes.size()) return std::nullopt;
  dagda::store::ObjectId out{};
  std::copy(bytes->begin(), bytes->end(), out.bytes.begin());
  return out;
}

// A decimal with no sign, space or leading zero, within 64 bits.
std::optional<uint64_t> decimal(std::string_view text) {
  if (text.empty() || text.size() > 20 || (text.size() > 1 && text.front() == '0')) return std::nullopt;
  uint64_t out = 0;
  for (const char c : text) {
    if (c < '0' || c > '9') return std::nullopt;
    const auto digit = static_cast<uint64_t>(c - '0');
    if (out > (UINT64_MAX - digit) / 10) return std::nullopt;
    out = out * 10 + digit;
  }
  return out;
}

// The key a listing goes on after so that `source`, the hex of an id, is its
// first: one digit short of it, so below it and above every id below it but
// those sharing its other digits, which the walk drops.
std::string before(const std::string& source) { return source.substr(0, hex_digits - 1); }

std::string where(const CensusCursor& at) {
  switch (at.stage) {
    case Stage::multi_pack_index:
      return "the multi-pack index";
    case Stage::reach_index:
      return "the reachability index";
    case Stage::pack:
      return at.source.empty() ? "the packs" : "the pack " + at.source;
    case Stage::lfs:
      return at.source.empty() ? "the LFS objects" : "the LFS object " + at.source;
  }
  return "the census";
}

void put_u64(std::vector<uint8_t>& out, uint64_t value) {
  for (int shift = 56; shift >= 0; shift -= 8) out.push_back(static_cast<uint8_t>(value >> shift));
}

}  // namespace

std::string to_string(const CensusCursor& cursor) {
  std::string out = "1.";
  out += stage_letter(cursor.stage);
  out += '.';
  out += cursor.source;
  out += '.';
  if (!zero(cursor.identity)) out += dagda::store::to_string(cursor.identity);
  out += '.';
  out += std::to_string(cursor.offset);
  return out;
}

std::optional<CensusCursor> parse_census_cursor(std::string_view text) {
  if (text.size() > census_cursor_max) return std::nullopt;
  std::vector<std::string_view> fields;
  for (size_t from = 0;;) {
    const auto dot = text.find('.', from);
    fields.push_back(text.substr(from, dot == std::string_view::npos ? std::string_view::npos : dot - from));
    if (dot == std::string_view::npos) break;
    from = dot + 1;
    if (fields.size() == 5) return std::nullopt;
  }
  if (fields.size() != 5 || fields[0] != "1" || fields[1].size() != 1) return std::nullopt;
  CensusCursor out;
  switch (fields[1][0]) {
    case 'm':
      out.stage = Stage::multi_pack_index;
      break;
    case 'r':
      out.stage = Stage::reach_index;
      break;
    case 'p':
      out.stage = Stage::pack;
      break;
    case 'l':
      out.stage = Stage::lfs;
      break;
    default:
      return std::nullopt;
  }
  if (!fields[2].empty()) {
    if (!id_of_hex(fields[2])) return std::nullopt;
    out.source = std::string(fields[2]);
  }
  if (!fields[3].empty()) {
    const auto identity = id_of_hex(fields[3]);
    if (!identity || zero(*identity)) return std::nullopt;
    out.identity = *identity;
  }
  const auto offset = decimal(fields[4]);
  if (!offset) return std::nullopt;
  out.offset = *offset;
  const bool source = !out.source.empty(), identity = !zero(out.identity);
  switch (out.stage) {
    case Stage::multi_pack_index:
    case Stage::reach_index:
      if (source || out.offset != 0) return std::nullopt;
      break;
    case Stage::pack:
      if (identity || (!source && out.offset != 0)) return std::nullopt;
      break;
    case Stage::lfs:
      if (!source && (identity || out.offset != 0)) return std::nullopt;
      if (source && !identity && out.offset != 0) return std::nullopt;
      break;
  }
  return out;
}

dagda::store::ObjectId identity_of(const LfsValue& candidate) {
  std::vector<uint8_t> bytes;
  bytes.reserve(17 + candidate.pieces.size() * git::PackName{}.size());
  put_u64(bytes, candidate.length);
  put_u64(bytes, candidate.piece_bytes);
  bytes.push_back(candidate.manifest ? 1 : 0);
  for (const auto& piece : candidate.pieces) bytes.insert(bytes.end(), piece.begin(), piece.end());
  return dagda::store::object_id(bytes);
}

// One page, on a strand of its own: the record read from the cursor, each
// object listed with the cursor that starts at it, until the page is full;
// then the copy counts asked.
struct CopyCensus::Walk : std::enable_shared_from_this<CopyCensus::Walk> {
  enum class State : uint8_t { listed, asked, answered };
  struct Item {
    dagda::store::ObjectId id{};
    StoredKind kind = StoredKind::pack_index;
    CensusCursor at;
    State state = State::listed;
    CopyCount count;
  };

  std::shared_ptr<const CopyCensus> census;
  RepoId repo;
  std::optional<CensusCursor> after;
  std::chrono::milliseconds page_time{0};
  // The page's, set as it starts.
  std::optional<limit::CallLimit> whole;
  boost::asio::any_io_executor strand;
  boost::asio::any_io_executor caller;
  std::function<void(Census)> done;

  std::vector<Item> items;
  std::set<dagda::store::ObjectId> listed;
  std::optional<dagda::heads::HeadIdentity> at;
  // Where the walk is: the cursor a page would start from had it stopped
  // here, everything listed lying before it.
  CensusCursor position;
  // The first object the page had no room for.
  std::optional<CensusCursor> cut;
  bool gathered = false;
  // The present packs, or the LFS objects, of the listing page being walked.
  std::vector<PackId> packs;
  std::vector<std::pair<LfsOid, LfsSlot>> objects;
  size_t ask_from = 0;
  size_t in_flight = 0;
  bool ended = false;
  // The deadline's wait: it holds the walk until it fires or the page ends.
  std::shared_ptr<dannan::contract::TimeWait> wait;

  // The cursor resumes inside `stage`.
  bool resumes(Stage stage) const { return after && after->stage == stage; }

  // Lists the object at `cursor`; false once the page is full, the walk to
  // stop there.
  bool add(const dagda::store::ObjectId& id, StoredKind kind, CensusCursor cursor) {
    if (cut) return false;
    if (listed.contains(id)) return true;
    if (items.size() >= census->_limits.max_objects) {
      cut = std::move(cursor);
      return false;
    }
    listed.insert(id);
    items.push_back({id, kind, std::move(cursor), State::listed, {}});
    return true;
  }

  void post(Census out) {
    boost::asio::post(caller, [done = std::move(done), out = std::move(out)]() mutable { done(std::move(out)); });
  }

  void refuse(std::string why) {
    if (ended) return;
    ended = true;
    if (wait) wait->cancel();
    Census out;
    out.refused = true;
    out.why = std::move(why);
    if (at) out.at = *at;
    post(std::move(out));
  }

  // The page as far as it is done: every object up to the first counted
  // one never asked, whose cursor is the next page's.
  void end(std::string why = {}) {
    if (ended) return;
    ended = true;
    if (wait) wait->cancel();
    Census out;
    if (at) out.at = *at;
    size_t done_count = 0;
    std::optional<CensusCursor> next;
    for (auto& item : items) {
      if (counted(item.kind) && item.state == State::listed) {
        next = item.at;
        break;
      }
      ++done_count;
      if (!counted(item.kind))
        out.uncounted.push_back({item.id, item.kind});
      else if (item.state == State::answered)
        out.objects.push_back({item.id, item.kind, std::move(item.count)});
      else
        out.unknown.push_back({item.id, item.kind});
    }
    if (!next) {
      if (cut)
        next = cut;
      else if (!gathered)
        next = position;
    }
    if (done_count == 0 && next) {
      out.why = (why.empty() ? std::string("the page ended before anything was done") : why) + ", at " + where(*next);
      return post(std::move(out));
    }
    out.finished = true;
    out.next = std::move(next);
    out.complete = !out.next && out.unknown.empty();
    out.why = std::move(why);
    post(std::move(out));
  }

  // A read's failure: the page ends as far as it is done.
  void failed(std::string why) { end(std::move(why)); }

  void start() {
    position = after ? *after : CensusCursor{};
    if (!after || after->stage == Stage::multi_pack_index) return multi();
    if (after->stage == Stage::reach_index) return reach();
    if (after->stage == Stage::pack) return list(after->source.empty() ? std::nullopt : std::optional<std::string>(before(after->source)));
    lfs(after->source.empty() ? std::nullopt : std::optional<std::string>(before(after->source)));
  }

  // An index's candidates by id, each once, deletions dropped, from the
  // cursor's on.
  std::vector<PackId> from_cursor(std::vector<PackId> ids, Stage stage) const {
    std::erase_if(ids, [](const PackId& id) { return zero(id); });
    std::sort(ids.begin(), ids.end());
    ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
    if (resumes(stage) && !zero(after->identity)) std::erase_if(ids, [&](const PackId& id) { return id < after->identity; });
    return ids;
  }

  void multi() {
    const auto left = whole->left();
    if (!left) return end("the deadline passed reading the multi-pack index");
    census->_repositories->multi_pack_index(repo, at, *left, strand, [self = shared_from_this()](Found<MidxSlot> found) {
      // Discipline, not a fault's guard: on the one clock, a read answered
      // after the page ended finds `whole` run out at its next step, so no
      // read follows. This keeps its answer out of a page gone to the caller.
      if (self->ended) return;
      if (!found.finished) return self->failed("the multi-pack index could not be read: " + found.why);
      if (!self->at) self->at = found.at;
      std::vector<PackId> ids;
      if (found.value)
        for (const auto& candidate : found.value->candidates) ids.push_back(candidate.value);
      for (const auto& id : self->from_cursor(std::move(ids), Stage::multi_pack_index))
        if (!self->add(id, StoredKind::multi_pack_index, {Stage::multi_pack_index, {}, id, 0})) return self->ask();
      self->position = {Stage::reach_index, {}, {}, 0};
      self->reach();
    });
  }

  void reach() {
    const auto left = whole->left();
    if (!left) return end("the deadline passed reading the reachability index");
    census->_repositories->reach_index(repo, at, *left, strand, [self = shared_from_this()](Found<ReachSlot> found) {
      if (self->ended) return;
      if (!found.finished) return self->failed("the reachability index could not be read: " + found.why);
      if (!self->at) self->at = found.at;
      std::vector<PackId> ids;
      if (found.value)
        for (const auto& candidate : found.value->candidates) ids.push_back(candidate.value.index);
      for (const auto& id : self->from_cursor(std::move(ids), Stage::reach_index))
        if (!self->add(id, StoredKind::reach_index, {Stage::reach_index, {}, id, 0})) return self->ask();
      self->position = {Stage::pack, {}, {}, 0};
      self->list(std::nullopt);
    });
  }

  void list(std::optional<std::string> from) {
    const auto left = whole->left();
    if (!left) return end("the deadline passed listing the packs");
    census->_repositories->packs(repo, std::move(from), census->_limits.page, at, *left, strand,
                                 [self = shared_from_this()](Listing<std::pair<PackId, PackSlot>> page) {
                                   if (self->ended) return;
                                   if (!page.finished) return self->failed("the packs could not be listed: " + page.why);
                                   if (!self->at) self->at = page.at;
                                   self->packs.clear();
                                   for (const auto& [id, slot] : page.items) {
                                     if (!present(slot)) continue;
                                     if (self->resumes(Stage::pack) && !self->after->source.empty() && dagda::store::to_string(id) < self->after->source)
                                       continue;
                                     self->packs.push_back(id);
                                   }
                                   std::optional<std::string> next;
                                   if (!page.complete && page.next) next = page.next;
                                   self->load(0, std::move(next));
                                 });
  }

  // The listing page's packs, one index at a time: each pack's index and
  // then its pieces.
  void load(size_t i, std::optional<std::string> next) {
    if (i == packs.size()) {
      if (next) return list(std::move(next));
      position = {Stage::lfs, {}, {}, 0};
      return lfs(std::nullopt);
    }
    const auto source = dagda::store::to_string(packs[i]);
    uint64_t offset = 0;
    if (resumes(Stage::pack) && after->source == source) offset = after->offset;
    position = {Stage::pack, source, {}, offset};
    const auto left = whole->left();
    if (!left) return end("the deadline passed reading the pack indexes");
    census->_packs->index(packs[i], *left, strand, [self = shared_from_this(), i, next = std::move(next), source, offset](IndexRead read) mutable {
      if (self->ended) return;
      if (!read.finished) return self->failed("the pack index " + source + " could not be read: " + read.why);
      const auto& pieces = read.index->pack_bytes().pieces;
      if (offset > 1 + pieces.size()) return self->refuse("the cursor's offset " + std::to_string(offset) + " is past the end of the pack " + source);
      // The cursor is spent once its pack is reached.
      if (self->resumes(Stage::pack)) self->after.reset();
      if (offset == 0 && !self->add(self->packs[i], StoredKind::pack_index, {Stage::pack, source, {}, 0})) return self->ask();
      for (uint64_t j = offset == 0 ? 0 : offset - 1; j < pieces.size(); ++j)
        if (!self->add(object_of(pieces[j]), StoredKind::pack_piece, {Stage::pack, source, {}, j + 1})) return self->ask();
      self->position = {Stage::pack, source, {}, 1 + pieces.size()};
      self->load(i + 1, std::move(next));
    });
  }

  // The LFS objects by oid, each live candidate by identity: its pieces, and
  // then a manifest's data pieces, read from its name list a run at a time.
  void lfs(std::optional<std::string> from) {
    const auto left = whole->left();
    if (!left) return end("the deadline passed listing the LFS objects");
    census->_repositories->lfs_objects(repo, std::move(from), census->_limits.page, at, *left, strand,
                                       [self = shared_from_this()](Listing<std::pair<LfsOid, LfsSlot>> page) {
                                         if (self->ended) return;
                                         if (!page.finished) return self->failed("the LFS objects could not be listed: " + page.why);
                                         if (!self->at) self->at = page.at;
                                         self->objects.clear();
                                         for (auto& [oid, slot] : page.items) {
                                           if (self->resumes(Stage::lfs) && !self->after->source.empty() && dannan::encoding::hex(oid) < self->after->source)
                                             continue;
                                           self->objects.emplace_back(oid, std::move(slot));
                                         }
                                         std::optional<std::string> next;
                                         if (!page.complete && page.next) next = page.next;
                                         self->object(0, std::move(next));
                                       });
  }

  struct Candidate {
    dagda::store::ObjectId identity{};
    LfsValue value;
  };

  static uint64_t total(const LfsValue& value) { return value.pieces.size() + (value.manifest ? data_pieces(value) : 0); }

  void object(size_t i, std::optional<std::string> next) {
    if (i == objects.size()) {
      if (next) return lfs(std::move(next));
      gathered = true;
      return ask();
    }
    const auto source = dannan::encoding::hex(objects[i].first);
    std::vector<Candidate> candidates;
    for (const auto& candidate : objects[i].second.candidates) {
      if (candidate.value == deleted_lfs()) continue;
      candidates.push_back({identity_of(candidate.value), candidate.value});
    }
    std::sort(candidates.begin(), candidates.end(), [](const Candidate& a, const Candidate& b) { return a.identity < b.identity; });
    candidates.erase(std::unique(candidates.begin(), candidates.end(), [](const Candidate& a, const Candidate& b) { return a.identity == b.identity; }),
                     candidates.end());
    size_t from = 0;
    uint64_t offset = 0;
    if (resumes(Stage::lfs) && after->source == source && !zero(after->identity)) {
      const auto found = std::find_if(candidates.begin(), candidates.end(), [&](const Candidate& c) { return c.identity == after->identity; });
      // A candidate superseded between pages: the object is listed from its
      // start, so none of the new candidate's pieces is passed over.
      if (found != candidates.end()) {
        if (after->offset > total(found->value))
          return refuse("the cursor's offset " + std::to_string(after->offset) + " is past the end of the LFS object " + source);
        from = static_cast<size_t>(found - candidates.begin());
        offset = after->offset;
      }
    }
    if (resumes(Stage::lfs)) after.reset();
    auto held = std::make_shared<std::vector<Candidate>>(std::move(candidates));
    candidate(i, std::move(next), source, held, from, offset);
  }

  void candidate(size_t i, std::optional<std::string> next, std::string source, std::shared_ptr<std::vector<Candidate>> candidates, size_t c, uint64_t offset) {
    if (c == candidates->size()) return object(i + 1, std::move(next));
    const auto& value = (*candidates)[c].value;
    const auto identity = (*candidates)[c].identity;
    for (uint64_t j = offset; j < value.pieces.size(); ++j)
      if (!add(object_of(value.pieces[j]), StoredKind::lfs_piece, {Stage::lfs, source, identity, j})) return ask();
    position = {Stage::lfs, source, identity, std::max<uint64_t>(offset, value.pieces.size())};
    if (!value.manifest) {
      position.offset = total(value);
      return candidate(i, std::move(next), std::move(source), std::move(candidates), c + 1, 0);
    }
    data(i, std::move(next), std::move(source), std::move(candidates), c, position.offset - value.pieces.size());
  }

  void data(size_t i, std::optional<std::string> next, std::string source, std::shared_ptr<std::vector<Candidate>> candidates, size_t c, uint64_t first) {
    const auto& value = (*candidates)[c].value;
    const uint64_t count = data_pieces(value);
    if (first >= count) {
      position = {Stage::lfs, source, (*candidates)[c].identity, total(value)};
      return candidate(i, std::move(next), std::move(source), std::move(candidates), c + 1, 0);
    }
    const auto left = whole->left();
    if (!left) return end("the deadline passed reading the LFS name lists");
    const uint64_t run = std::min<uint64_t>(count - first, lfs_pieces_max);
    lfs_names(census->_packs, value, first, run, *left, strand,
              [self = shared_from_this(), i, next = std::move(next), source = std::move(source), candidates, c, first, run](LfsNames got) mutable {
                if (self->ended) return;
                if (!got.finished) return self->failed("the name list of the LFS object " + source + " could not be read: " + got.why);
                const auto& value = (*candidates)[c].value;
                const auto identity = (*candidates)[c].identity;
                for (uint64_t k = 0; k < got.names.size(); ++k)
                  if (!self->add(object_of(got.names[k]), StoredKind::lfs_piece, {Stage::lfs, source, identity, value.pieces.size() + first + k}))
                    return self->ask();
                self->position = {Stage::lfs, source, identity, value.pieces.size() + first + run};
                self->data(i, std::move(next), std::move(source), std::move(candidates), c, first + run);
              });
  }

  // The counts, at most in_flight at once, each given the ask time (or the
  // page's, if less), none begun with less than that left: one not answered
  // has had its whole time and is unknown, never cut short by where it fell.
  void ask() {
    if (ended) return;
    const auto time = std::min(census->_limits.ask, page_time);
    bool stopped = false;
    while (in_flight < census->_limits.in_flight) {
      while (ask_from < items.size() && !counted(items[ask_from].kind)) ++ask_from;
      if (ask_from == items.size()) break;
      const auto left = whole->left();
      if (!left || *left < time) {
        stopped = true;
        break;
      }
      const size_t i = ask_from++;
      items[i].state = State::asked;
      ++in_flight;
      census->_counter(items[i].id, time, strand, [self = shared_from_this(), i](CopyCount count) {
        // The deadline ended the page with this count still being asked.
        if (self->ended) return;
        // Answered after the deadline, though before its timer ran: never
        // recorded, so unknown.
        if (!self->whole->left()) return self->end("the deadline passed asking the copy counts");
        self->items[i].count = std::move(count);
        self->items[i].state = State::answered;
        --self->in_flight;
        self->ask();
      });
    }
    if (in_flight == 0) end(stopped ? "the page's time left was less than a copy count's" : "");
  }
};

CopyCensus::CopyCensus(std::shared_ptr<const Repositories> repositories, std::shared_ptr<PackStore> packs, CopyCounter counter, CensusLimits limits)
    : _repositories(std::move(repositories)), _packs(std::move(packs)), _counter(std::move(counter)), _limits(limits) {
  if (!_repositories || !_packs || !_counter) throw std::invalid_argument("a copy census needs the repositories, the pack store and a copy counter");
  if (_limits.max_objects == 0 || _limits.in_flight == 0 || _limits.page == 0 || _limits.ask.count() <= 0)
    throw std::invalid_argument("a copy census's limits are at least 1");
}

void CopyCensus::count(const RepoId& repo, const std::optional<CensusCursor>& after, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor,
                       std::function<void(Census)> done) const {
  auto walk = std::make_shared<Walk>();
  walk->census = shared_from_this();
  walk->repo = repo;
  walk->after = after;
  walk->page_time = deadline;
  walk->whole.emplace(_packs->time(), deadline);
  walk->strand = boost::asio::make_strand(executor);
  walk->caller = std::move(executor);
  walk->done = std::move(done);
  // The deadline ends the page even while nothing answers: a wait on the
  // clock `whole` reads, started on the strand after it, so it fires only
  // once `whole` has run out. Started there because the strand alone touches
  // the walk.
  boost::asio::post(walk->strand, [walk, deadline] {
    const auto& time = walk->census->_packs->time();
    walk->wait =
        dannan::contract::TimeWait::start(walk->strand, time, time.now() + deadline, [walk] { walk->end("the deadline passed before the page ended"); });
    walk->start();
  });
}

}  // namespace ilmarinen::repo
