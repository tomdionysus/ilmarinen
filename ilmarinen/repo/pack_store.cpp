//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/repo/pack_store.h"

#include <algorithm>
#include <atomic>
#include <boost/asio/post.hpp>
#include <boost/asio/steady_timer.hpp>
#include <cstring>
#include <iterator>
#include <limits>
#include <optional>
#include <set>
#include <stdexcept>
#include <stop_token>
#include <utility>

namespace ilmarinen::repo {
namespace {

constexpr const char* stopping_why = "the node is stopping";

// An operation's one completion: the first finish() posts `done` to the
// caller's executor, every later one does nothing, and the deadline, as the
// time source measures it, or the store's stop, finishes it unfinished when
// nothing has before.
// The timer only wakes it to look again (Dannan's TimeSource::wake_within:
// the whole remainder on the real clock, a step on a stepped one).
template <class T>
class Completion : public std::enable_shared_from_this<Completion<T>> {
 public:
  Completion(const dannan::contract::TimeSource& time, boost::asio::any_io_executor executor, std::function<void(T)> done, std::chrono::milliseconds deadline)
      : _time(time), _executor(std::move(executor)), _done(std::move(done)), _until(time.now() + deadline), _timer(_executor) {}

  // Arms the stop and the deadline's timer: before any work that may finish it
  // starts. A stop asked for already finishes it here.
  void arm(std::string what, std::stop_token stopping) {
    _what = std::move(what);
    _on_stop.emplace(std::move(stopping), [weak = this->weak_from_this()] {
      if (const auto self = weak.lock()) self->end_unfinished(stopping_why);
    });
    look();
  }

  void finish(T value) {
    if (_ended.exchange(true)) return;
    std::function<void()> left;
    {
      dannan::contract::Lock lock(_timer_mutex);
      _timer.cancel();
      left = std::exchange(_left, nullptr);
    }
    if (left) left();
    boost::asio::post(_executor, [done = std::move(_done), value = std::move(value)]() mutable { done(std::move(value)); });
  }

  bool ended() const noexcept { return _ended.load(); }
  // What is left of the deadline, at least a millisecond: what each call to
  // the store is given.
  std::chrono::milliseconds left() const {
    const auto rest = std::chrono::duration_cast<std::chrono::milliseconds>(_until - _time.now());
    return std::max(rest, std::chrono::milliseconds(1));
  }
  dannan::contract::TimePoint until() const noexcept { return _until; }
  const boost::asio::any_io_executor& executor() const noexcept { return _executor; }

  // `left` is run once as it ends, before the caller hears; never once it has
  // ended, so what is begun after must look at ended() itself.
  void on_end(std::function<void()> left) {
    dannan::contract::Lock lock(_timer_mutex);
    if (!ended()) _left = std::move(left);
  }

 private:
  void end_unfinished(std::string why) {
    T out;
    out.why = std::move(why);
    finish(std::move(out));
  }

  // Past the deadline, finishes it; otherwise sleeps until the source says
  // to look again.
  void look() {
    const auto rest = std::chrono::duration_cast<std::chrono::milliseconds>(_until - _time.now());
    if (rest.count() <= 0) return end_unfinished(_what + ": past its deadline");
    dannan::contract::Lock lock(_timer_mutex);
    if (ended()) return;
    _timer.expires_after(_time.wake_within(rest));
    _timer.async_wait([self = this->shared_from_this()](const boost::system::error_code& error) {
      if (error || self->ended()) return;
      self->look();
    });
  }

  const dannan::contract::TimeSource& _time;
  boost::asio::any_io_executor _executor;
  std::function<void(T)> _done;
  dannan::contract::TimePoint _until;
  std::string _what;
  // finish() may run on any thread while look() rearms the timer.
  dannan::contract::Mutex _timer_mutex;
  boost::asio::steady_timer _timer DANNAN_GUARDED_BY(_timer_mutex);
  std::function<void()> _left DANNAN_GUARDED_BY(_timer_mutex);
  std::atomic<bool> _ended{false};
  // Last, so it is gone before anything its callback reaches.
  std::optional<std::stop_callback<std::function<void()>>> _on_stop;
};

template <class T>
std::shared_ptr<Completion<T>> completion(const dannan::contract::TimeSource& time, boost::asio::any_io_executor executor, std::function<void(T)> done,
                                          std::chrono::milliseconds deadline, std::string what, std::stop_token stopping) {
  if (deadline.count() <= 0) throw std::invalid_argument("pack store: a deadline that is not positive");
  if (!done) throw std::invalid_argument("pack store: no completion");
  auto out = std::make_shared<Completion<T>>(time, std::move(executor), std::move(done), deadline);
  out->arm(std::move(what), std::move(stopping));
  return out;
}

std::string text_of(const dagda::store::ObjectId& id) { return dagda::store::to_string(id); }

uint64_t pieces_for(uint64_t length, uint64_t piece_bytes) { return (length - 1) / piece_bytes + 1; }

}  // namespace

dagda::store::ObjectId object_of(const git::PackName& name) {
  dagda::store::ObjectId out{};
  std::copy(name.begin(), name.end(), out.bytes.begin());
  return out;
}

git::PackName name_of(const dagda::store::ObjectId& id) {
  git::PackName out{};
  std::copy(id.bytes.begin(), id.bytes.end(), out.begin());
  return out;
}

PackStore::PackStore(std::shared_ptr<PackObjects> objects, std::shared_ptr<ControlReads> control, dannan::sched::RetainedMemoryLedger& memory,
                     const dannan::contract::TimeSource& time, boost::asio::any_io_executor blocking, PackStoreOptions options)
    : _objects(std::move(objects)),
      _control(std::move(control)),
      _memory(memory),
      _time(time),
      _blocking(std::move(blocking)),
      _options(options),
      _indexes(options.index_cache_bytes),
      _pieces(options.piece_cache_bytes),
      _reaches(options.reach_cache_bytes) {
  if (!_objects) throw std::invalid_argument("pack store: nothing to keep the packs in");
  if (!_control) throw std::invalid_argument("pack store: nothing to read the indexes by");
  if (_options.piece_bytes == 0) throw std::invalid_argument("pack store: pieces of no bytes");
  if (_options.pieces_in_flight == 0) throw std::invalid_argument("pack store: no pieces in flight");
  _memory.add_owner(std::string(piece_cache_owner_name));
}

void PackStore::stop() { _stopping.request_stop(); }

// Writing: each piece read from the spool on `blocking`, then written, at
// most pieces_in_flight of them between the two at once; the last written
// finishes it.
void PackStore::write_pieces(std::shared_ptr<SpoolInput> spool, uint64_t length, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor,
                             Wrote done) {
  // On this node's disk, or the next in placement order: a push is
  // acknowledged where it was taken and spreads from there (design 4.4).
  write_pieces(std::move(spool), length, HeldOn::one_node, deadline, std::move(executor), std::move(done));
}

void PackStore::write_pieces(std::shared_ptr<SpoolInput> spool, uint64_t length, HeldOn held, std::chrono::milliseconds deadline,
                             boost::asio::any_io_executor executor, Wrote done) {
  if (length == 0) throw std::invalid_argument("pack store: a pack of no bytes");
  if (!spool) throw std::invalid_argument("pack store: no spool to read");
  struct Writing {
    Writing(std::shared_ptr<SpoolInput> from, uint64_t bytes, uint64_t piece_count)
        : spool(std::move(from)), length(bytes), count(piece_count), pieces(static_cast<size_t>(piece_count)) {}
    const std::shared_ptr<SpoolInput> spool;
    const uint64_t length;
    const uint64_t count;
    dannan::contract::Mutex mutex;
    uint64_t next DANNAN_GUARDED_BY(mutex) = 0;
    uint64_t written DANNAN_GUARDED_BY(mutex) = 0;
    size_t sought DANNAN_GUARDED_BY(mutex) = 0;
    std::vector<dagda::store::ObjectId> pieces DANNAN_GUARDED_BY(mutex);
  };
  auto finish = completion<PiecesWritten>(_time, std::move(executor), std::move(done), deadline, "writing a pack's pieces", _stopping.get_token());
  auto writing = std::make_shared<Writing>(std::move(spool), length, pieces_for(length, _options.piece_bytes));

  auto self = shared_from_this();
  auto step = std::make_shared<std::function<void()>>();
  // The step holds itself only through the calls it starts, so it goes when
  // the last of them has.
  std::weak_ptr<std::function<void()>> weak_step = step;
  const uint64_t piece_bytes = _options.piece_bytes;
  *step = [self, finish, writing, weak_step, piece_bytes, held] {
    uint64_t at = 0;
    {
      dannan::contract::Lock lock(writing->mutex);
      if (finish->ended() || writing->next == writing->count) return;
      at = writing->next++;
    }
    auto again = weak_step.lock();
    boost::asio::post(self->_blocking, [self, finish, writing, at, again, piece_bytes, held] {
      if (finish->ended()) return;
      const uint64_t offset = at * self->_options.piece_bytes;
      const auto size = static_cast<size_t>(std::min(self->_options.piece_bytes, writing->length - offset));
      try {
        auto bytes = writing->spool->read(offset, size);
        self->_objects->write_piece(
            std::move(bytes), held, finish->left(), finish->executor(), [finish, writing, at, again, piece_bytes, held](PieceWritten wrote) {
              const bool enough = held == HeldOn::spread ? wrote.reached >= wrote.sought : wrote.reached > 0;
              if (!wrote.written || !enough) {
                PiecesWritten out;
                out.sought = wrote.sought;
                out.why = "piece " + std::to_string(at) + " of the pack (" + text_of(wrote.id) + ") is held by " + std::to_string(wrote.reached) + " of the " +
                          std::to_string(wrote.sought) + " nodes sought" + (wrote.why.empty() ? std::string() : ": " + wrote.why);
                finish->finish(std::move(out));
                return;
              }
              bool last = false;
              PiecesWritten out;
              {
                dannan::contract::Lock lock(writing->mutex);
                writing->pieces[at] = wrote.id;
                writing->sought = std::max(writing->sought, wrote.sought);
                last = ++writing->written == writing->count;
                if (last) {
                  out.finished = true;
                  out.bytes.length = writing->length;
                  out.bytes.piece_bytes = piece_bytes;
                  out.sought = writing->sought;
                  for (const auto& piece : writing->pieces) out.bytes.pieces.push_back(name_of(piece));
                }
              }
              if (last) {
                finish->finish(std::move(out));
              } else if (again) {
                (*again)();
              }
            });
      } catch (const std::exception& error) {
        PiecesWritten out;
        out.why = "piece " + std::to_string(at) + " of the pack: " + error.what();
        finish->finish(std::move(out));
      }
    });
  };
  const auto first = std::min<uint64_t>(_options.pieces_in_flight, writing->count);
  for (uint64_t i = 0; i < first; ++i) (*step)();
}

void PackStore::write_index(std::vector<uint8_t> bytes, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, Indexed done) {
  write_index(std::move(bytes), _options.index_holders, deadline, std::move(executor), std::move(done));
}

void PackStore::write_index(std::vector<uint8_t> bytes, size_t holders, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor,
                            Indexed done) {
  if (bytes.empty()) throw std::invalid_argument("pack store: an index of no bytes");
  if (holders == 0) throw std::invalid_argument("pack store: an index no node need hold");
  auto finish = completion<IndexWritten>(_time, std::move(executor), std::move(done), deadline, "writing a pack's index", _stopping.get_token());
  boost::asio::post(_blocking, [self = shared_from_this(), finish, holders, bytes = std::move(bytes)] {
    if (finish->ended()) return;
    IndexWritten out;
    out.id = dagda::store::object_id(bytes);
    if (bytes.size() > self->_options.max_index_bytes) {
      out.why = "the index " + text_of(out.id) + " is " + std::to_string(bytes.size()) + " bytes, past the " + std::to_string(self->_options.max_index_bytes) +
                " another node takes in one object";
      return finish->finish(std::move(out));
    }
    try {
      const auto put = self->_objects->put_index(out.id, bytes);
      out.held_by = put.held_by;
      if (!put.put)
        out.why = "the index " + text_of(out.id) + ": this node's control store did not take it";
      else if (put.held_by < holders)
        out.why = "the index " + text_of(out.id) + " is held by " + std::to_string(put.held_by) + " nodes, short of " + std::to_string(holders);
      else
        out.finished = true;
    } catch (const std::exception& error) {
      out.why = "the index " + text_of(out.id) + ": " + error.what();
    }
    finish->finish(std::move(out));
  });
}

// Loading: the first caller for an id starts the load on `blocking`, later
// ones wait on it; the load ends every waiter, each through its own
// completion, so each keeps its own deadline.
void PackStore::index(const PackId& id, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, Loaded done) {
  auto finish = completion<IndexRead>(_time, std::move(executor), std::move(done), deadline, "reading the index " + text_of(id), _stopping.get_token());
  IndexDone waiter = [finish](std::shared_ptr<const git::PackIndex> index, ObjectAnswer answer, std::string why) {
    IndexRead out;
    out.answer = answer;
    out.finished = index != nullptr;
    out.index = std::move(index);
    out.why = std::move(why);
    finish->finish(std::move(out));
  };
  {
    dannan::contract::Lock lock(_mutex);
    if (auto held = _indexes.find(id)) {
      lock.unlock();
      waiter(std::move(held), ObjectAnswer::found, {});
      return;
    }
    auto& waiting = _loading_indexes[id];
    waiting.push_back(std::move(waiter));
    if (waiting.size() > 1) return;
  }
  boost::asio::post(_blocking, [self = shared_from_this(), id] {
    std::shared_ptr<const git::PackIndex> index;
    size_t size = 0;
    auto answer = ObjectAnswer::unfinished;
    std::string why;
    try {
      if (self->_stopping.stop_requested()) throw std::runtime_error(stopping_why);
      const auto read = self->_control->read(id);
      answer = read.answer;
      const auto& bytes = read.bytes;
      if (!bytes) {
        why = "the index " + text_of(id) + ": " + answer_text(answer);
      } else {
        size = bytes->size();
        index = std::make_shared<const git::PackIndex>(git::PackIndex::parse(*bytes));
      }
    } catch (const std::exception& error) {
      why = "the index " + text_of(id) + ": " + error.what();
      index = nullptr;
    }
    std::vector<IndexDone> waiting;
    {
      dannan::contract::Lock lock(self->_mutex);
      if (index) self->_indexes.put(id, index, size);
      waiting = std::move(self->_loading_indexes[id]);
      self->_loading_indexes.erase(id);
    }
    for (auto& each : waiting) each(index, answer, why);
  });
}

// As index(): one load for an id, bound from the first caller's `multis`;
// each waiter checks that the view is bound to one of its own.
void PackStore::reach(const PackId& id, Multis multis, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, ReachLoaded done) {
  auto finish =
      completion<ReachRead>(_time, std::move(executor), std::move(done), deadline, "reading the reachability index " + text_of(id), _stopping.get_token());
  std::set<git::PackName> names;
  for (const auto& [name, midx] : multis) names.insert(name);
  ReachDone waiter = [finish, id, names](std::shared_ptr<const ReachView> view, ObjectAnswer answer, std::string why) {
    ReachRead out;
    out.answer = answer;
    if (view && !names.contains(view->midx())) {
      out.why = "the reachability index " + text_of(id) + " is built with a multi-pack index the repository does not name";
    } else {
      out.finished = view != nullptr;
      out.view = std::move(view);
      out.why = std::move(why);
    }
    finish->finish(std::move(out));
  };
  {
    dannan::contract::Lock lock(_mutex);
    if (auto held = _reaches.find(id)) {
      lock.unlock();
      waiter(std::move(held), ObjectAnswer::found, {});
      return;
    }
    auto& waiting = _loading_reaches[id];
    waiting.push_back(std::move(waiter));
    if (waiting.size() > 1) return;
  }
  boost::asio::post(_blocking, [self = shared_from_this(), id, multis = std::move(multis)] {
    std::shared_ptr<const ReachView> view;
    size_t size = 0;
    auto answer = ObjectAnswer::unfinished;
    std::string why;
    try {
      if (self->_stopping.stop_requested()) throw std::runtime_error(stopping_why);
      const auto read = self->_control->read(id);
      answer = read.answer;
      const auto& bytes = read.bytes;
      if (!bytes) {
        why = "the reachability index " + text_of(id) + ": " + answer_text(answer);
      } else {
        auto index = parse_reach_index(*bytes);
        const auto midx = multis.find(index.midx);
        if (midx == multis.end()) {
          why = "the reachability index " + text_of(id) + " is built with a multi-pack index the repository does not name";
        } else {
          const auto name = midx->first;
          view = std::make_shared<const ReachView>(std::move(index), midx->second, name);
          // Its stored form and the inverse of its order.
          size = bytes->size() + size_t{4} * view->objects();
        }
      }
    } catch (const std::exception& error) {
      why = "the reachability index " + text_of(id) + ": " + error.what();
      view = nullptr;
    }
    std::vector<ReachDone> waiting;
    {
      dannan::contract::Lock lock(self->_mutex);
      if (view) self->_reaches.put(id, view, size);
      waiting = std::move(self->_loading_reaches[id]);
      self->_loading_reaches.erase(id);
    }
    for (auto& each : waiting) each(view, answer, why);
  });
}

void PackStore::piece(const dagda::store::ObjectId& id, uint64_t expected, PieceReader reader) {
  reader.done = [id, expected, done = std::move(reader.done)](std::shared_ptr<const Piece> piece, ObjectAnswer answer, std::string why) {
    if (piece && piece->bytes.size() != expected) {
      done(nullptr, answer,
           "the stored piece " + text_of(id) + " is " + std::to_string(piece->bytes.size()) + " bytes, not the " + std::to_string(expected) +
               " its place in the pack takes");
      return;
    }
    done(std::move(piece), answer, std::move(why));
  };
  auto load = std::make_shared<PieceLoad>();
  load->until = reader.until;
  load->executor = reader.executor;
  {
    dannan::contract::Lock lock(_mutex);
    if (auto held = _pieces.find(id)) {
      lock.unlock();
      reader.done(std::move(held), ObjectAnswer::found, {});
      return;
    }
    auto& waiting = _waiting_pieces[id];
    waiting.readers.push_back(std::move(reader));
    if (waiting.load) return;
    waiting.load = load;
  }
  begin(id, load);
}

void PackStore::begin(const dagda::store::ObjectId& id, const std::shared_ptr<PieceLoad>& load) {
  auto loaded = [self = shared_from_this(), id, load](PieceRead got) {
    std::shared_ptr<const Piece> piece;
    std::string why;
    if (got.answer == ObjectAnswer::found)
      piece = self->keep(id, std::move(got.bytes));
    else
      why = "the piece " + text_of(id) + ": " + (got.why.empty() ? answer_text(got.answer) : got.why);
    self->loaded(id, load, piece, got.answer, why, got.answer == ObjectAnswer::unfinished);
  };
  const auto rest = std::chrono::duration_cast<std::chrono::milliseconds>(load->until - _time.now());
  // A read that could not begin ends its readers too, or every later one of
  // the piece would wait on a load that is not there.
  try {
    _objects->read_piece(id, std::max(rest, std::chrono::milliseconds(1)), load->cancelled, load->executor, std::move(loaded));
  } catch (const std::exception& error) {
    boost::asio::post(load->executor, [self = shared_from_this(), id, load, why = "the piece " + text_of(id) + ": " + error.what()] {
      self->loaded(id, load, nullptr, ObjectAnswer::unfinished, why, false);
    });
  }
}

void PackStore::loaded(const dagda::store::ObjectId& id, const std::shared_ptr<PieceLoad>& load, const std::shared_ptr<const Piece>& piece, ObjectAnswer answer,
                       const std::string& why, bool out_of_time) {
  std::vector<PieceReader> ended;
  std::shared_ptr<PieceLoad> again;
  {
    dannan::contract::Lock lock(_mutex);
    const auto at = _waiting_pieces.find(id);
    // Cancelled: its readers had gone, and any there now wait on another.
    if (at == _waiting_pieces.end() || at->second.load != load) return;
    auto& readers = at->second.readers;
    // Only those with longer than this load had: each load made again ends
    // later than the last, so there is an end to them.
    const auto longer =
        std::stable_partition(readers.begin(), readers.end(), [&](const PieceReader& each) { return !out_of_time || each.until <= load->until; });
    ended.assign(std::make_move_iterator(readers.begin()), std::make_move_iterator(longer));
    readers.erase(readers.begin(), longer);
    if (readers.empty()) {
      _waiting_pieces.erase(at);
    } else {
      const auto longest = std::max_element(readers.begin(), readers.end(), [](const PieceReader& a, const PieceReader& b) { return a.until < b.until; });
      again = std::make_shared<PieceLoad>();
      again->until = longest->until;
      again->executor = longest->executor;
      at->second.load = again;
    }
  }
  for (auto& each : ended) each.done(piece, answer, why);
  if (again) begin(id, again);
}

void PackStore::leave(const dagda::store::ObjectId& id, const void* reader) {
  // Let go outside the lock, with whatever their callbacks hold.
  std::vector<PieceReader> gone;
  dannan::contract::Lock lock(_mutex);
  const auto at = _waiting_pieces.find(id);
  if (at == _waiting_pieces.end()) return;
  auto& readers = at->second.readers;
  const auto left = std::stable_partition(readers.begin(), readers.end(), [&](const PieceReader& each) { return each.reader != reader; });
  gone.assign(std::make_move_iterator(left), std::make_move_iterator(readers.end()));
  readers.erase(left, readers.end());
  if (!readers.empty()) return;
  at->second.load->cancelled->store(true);
  _waiting_pieces.erase(at);
}

std::shared_ptr<const PackStore::Piece> PackStore::keep(const dagda::store::ObjectId& id, std::vector<uint8_t> bytes) {
  auto piece = std::make_shared<Piece>();
  piece->bytes = std::move(bytes);
  // Asked outside the cache's lock: the ledger never waits here, and its shed
  // callback takes that lock.
  auto lease = _memory.try_acquire(dannan::sched::WorkClass::speculative, piece_cache_owner, piece->bytes.size(), true,
                                   [weak = weak_from_this(), id, address = piece.get()] {
                                     if (auto self = weak.lock()) self->shed(id, address);
                                   });
  if (!lease) return piece;
  piece->lease = std::move(*lease);
  std::shared_ptr<const Piece> kept = piece;
  {
    dannan::contract::Lock lock(_mutex);
    _pieces.put(id, kept, kept->bytes.size());
  }
  return kept;
}

void PackStore::shed(const dagda::store::ObjectId& id, const Piece* piece) {
  std::shared_ptr<const Piece> dropped;
  {
    dannan::contract::Lock lock(_mutex);
    dropped = _pieces.erase(id, piece);
  }
  // Let go outside the lock; its charge ends when its last reader lets go.
}

// Reading: the pieces the range spans, at most pieces_in_flight asked at
// once, each copied into place as it comes; the last finishes it.
void PackStore::read(const git::PackBytes& where, uint64_t offset, uint64_t length, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor,
                     Read done) {
  if (where.piece_bytes == 0 || where.length == 0 || where.pieces.size() != pieces_for(where.length, where.piece_bytes))
    throw std::invalid_argument("pack store: pieces other than the pack's length takes");
  if (offset > where.length || length > where.length - offset) throw std::invalid_argument("pack store: a range past the pack");
  if (length > std::numeric_limits<size_t>::max()) throw std::invalid_argument("pack store: a range past what memory holds");
  auto finish = completion<RangeRead>(_time, std::move(executor), std::move(done), deadline, "reading a pack", _stopping.get_token());
  if (length == 0) {
    RangeRead out;
    out.finished = true;
    out.answer = ObjectAnswer::found;
    finish->finish(std::move(out));
    return;
  }
  struct Reading {
    Reading(const git::PackBytes& pack, uint64_t from, uint64_t size)
        : where(pack),
          offset(from),
          length(size),
          first(from / pack.piece_bytes),
          count((from + size - 1) / pack.piece_bytes - first + 1),
          bytes(static_cast<size_t>(size)) {}
    const git::PackBytes where;
    const uint64_t offset;
    const uint64_t length;
    const uint64_t first;
    const uint64_t count;
    dannan::contract::Mutex mutex;
    uint64_t next DANNAN_GUARDED_BY(mutex) = 0;
    uint64_t copied DANNAN_GUARDED_BY(mutex) = 0;
    std::vector<uint8_t> bytes DANNAN_GUARDED_BY(mutex);
    // The pieces waited for, one entry for each wait.
    std::multiset<dagda::store::ObjectId> out DANNAN_GUARDED_BY(mutex);
  };
  auto reading = std::make_shared<Reading>(where, offset, length);

  auto self = shared_from_this();
  finish->on_end([self, reading] {
    std::multiset<dagda::store::ObjectId> out;
    {
      dannan::contract::Lock lock(reading->mutex);
      out.swap(reading->out);
    }
    for (const auto& id : out) self->leave(id, reading.get());
  });
  auto step = std::make_shared<std::function<void()>>();
  std::weak_ptr<std::function<void()>> weak_step = step;
  *step = [self, finish, reading, weak_step] {
    uint64_t at = 0;
    dagda::store::ObjectId id{};
    {
      dannan::contract::Lock lock(reading->mutex);
      if (finish->ended() || reading->next == reading->count) return;
      at = reading->first + reading->next++;
      id = object_of(reading->where.pieces[at]);
      reading->out.insert(id);
    }
    auto again = weak_step.lock();
    const auto& pack = reading->where;
    const uint64_t start = at * pack.piece_bytes;
    const uint64_t expected = std::min(pack.piece_bytes, pack.length - start);
    self->piece(id, expected,
                {reading.get(), finish->until(), finish->executor(),
                 [finish, reading, start, again, id](std::shared_ptr<const Piece> piece, ObjectAnswer answer, std::string why) {
                   {
                     dannan::contract::Lock lock(reading->mutex);
                     if (const auto waited = reading->out.find(id); waited != reading->out.end()) reading->out.erase(waited);
                   }
                   if (!piece) {
                     RangeRead out;
                     out.answer = answer;
                     out.why = std::move(why);
                     finish->finish(std::move(out));
                     return;
                   }
                   // The part of this piece the range holds.
                   const uint64_t from = std::max(start, reading->offset);
                   const uint64_t to = std::min(start + piece->bytes.size(), reading->offset + reading->length);
                   bool last = false;
                   RangeRead out;
                   {
                     dannan::contract::Lock lock(reading->mutex);
                     std::memcpy(reading->bytes.data() + (from - reading->offset), piece->bytes.data() + (from - start), static_cast<size_t>(to - from));
                     last = ++reading->copied == reading->count;
                     if (last) out.bytes = std::move(reading->bytes);
                   }
                   if (last) {
                     out.finished = true;
                     out.answer = ObjectAnswer::found;
                     finish->finish(std::move(out));
                   } else if (again) {
                     (*again)();
                   }
                 }});
    // Ended while it joined the load: its leaving found nothing to leave.
    if (finish->ended()) self->leave(id, reading.get());
  };
  const auto first = std::min<uint64_t>(_options.pieces_in_flight, reading->count);
  for (uint64_t i = 0; i < first; ++i) (*step)();
}

}  // namespace ilmarinen::repo
