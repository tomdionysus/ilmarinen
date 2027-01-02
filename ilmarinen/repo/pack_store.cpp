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
#include <cstring>
#include <limits>
#include <optional>
#include <set>
#include <stdexcept>
#include <stop_token>
#include <utility>

#include "dannan/contract/time_wait.h"

namespace ilmarinen::repo {
namespace {

// A write's acknowledgement level, as a failure names it.
const char* level_of(dagda::store::Durability level) {
  switch (level) {
    case dagda::store::Durability::ephemeral:
      return "queued";
    case dagda::store::Durability::persisted:
      return "persisted";
    case dagda::store::Durability::replicated:
      return "replicated";
    case dagda::store::Durability::durable:
      return "durable";
  }
  return "written";
}

constexpr const char* stopping_why = "the node is stopping";

// An operation's one completion: the first finish() posts `done` to the
// caller's executor, every later one does nothing, and the deadline, as the
// time source measures it, or the store's stop, finishes it unfinished when
// nothing has before.
// The deadline is waited for by Dannan's TimeWait on the same time source: no
// timer of its own, and none at all on a stepped clock, which says when it
// moves. Paced (EachPiece), it is a bound on the store's progress: it stands
// only while a write to the store is out, each acknowledged write moves it a
// budget on, and while none is out (the pieces waiting for a blocking thread,
// or reading the spool) no time counts. The wait is not remade as it moves,
// only when it fires before the deadline it finds, so one wait is out at a
// time however many pieces move it.
template <class T>
class Completion : public std::enable_shared_from_this<Completion<T>> {
 public:
  Completion(const dannan::contract::TimeSource& time, boost::asio::any_io_executor executor, std::function<void(T)> done, std::chrono::milliseconds deadline)
      : _time(time), _executor(std::move(executor)), _done(std::move(done)), _until(time.now() + deadline) {}

  // Arms the stop and the deadline's wait: before any work that may finish it
  // starts. A stop asked for already finishes it here.
  void arm(std::string what, std::stop_token stopping) {
    _what = std::move(what);
    {
      dannan::contract::Lock lock(_wait_mutex);
      _late = _pace ? _what + ": no piece written in " + std::to_string(_pace->count()) + " ms" : _what + ": past its deadline";
    }
    _on_stop.emplace(std::move(stopping), [weak = this->weak_from_this()] {
      if (const auto self = weak.lock()) self->end_unfinished(stopping_why);
    });
    if (_ended.load()) return;
    {
      dannan::contract::Lock lock(_wait_mutex);
      if (_pace) return;
    }
    wait_for_deadline();
  }

  // Paced: no deadline stands until a write is out, and then each is
  // `budget`. Called by completion(), before arm().
  void pace(std::chrono::milliseconds budget) {
    dannan::contract::Lock lock(_wait_mutex);
    _pace = budget;
  }
  // A write to the store goes out: with none out before, the deadline starts
  // now, and a wait for it is made if none is out. Returns what the write is
  // given.
  std::chrono::milliseconds write_out() {
    bool wait = false;
    {
      dannan::contract::Lock lock(_wait_mutex);
      if (_out++ == 0) _until = _time.now() + *_pace;
      wait = !_waiting;
      _waiting = true;
    }
    if (wait) wait_for_deadline();
    return left();
  }
  // A write acknowledged: progress, so the deadline moves a budget on.
  void acknowledged() {
    dannan::contract::Lock lock(_wait_mutex);
    --_out;
    _until = _time.now() + *_pace;
  }

  void finish(T value) {
    if (_ended.exchange(true)) return;
    {
      dannan::contract::Lock lock(_wait_mutex);
      if (_wait) _wait->cancel();
      _wait.reset();
    }
    boost::asio::post(_executor, [done = std::move(_done), value = std::move(value)]() mutable { done(std::move(value)); });
  }

  // Answered already, or past its deadline as the time source measures it,
  // which answers it now: the deadline is the time source's, and the wait
  // is only what makes it look.
  bool ended() {
    if (_ended.load()) return true;
    std::string late;
    {
      dannan::contract::Lock lock(_wait_mutex);
      if (_pace && _out == 0) return false;
      if (_time.now() < _until) return false;
      late = _late;
    }
    end_unfinished(std::move(late));
    return true;
  }
  // What is left of the deadline, at least a millisecond: what each call to
  // the store is given.
  std::chrono::milliseconds left() const {
    dannan::contract::Lock lock(_wait_mutex);
    const auto rest = std::chrono::duration_cast<std::chrono::milliseconds>(_until - _time.now());
    return std::max(rest, std::chrono::milliseconds(1));
  }
  const boost::asio::any_io_executor& executor() const noexcept { return _executor; }

 private:
  // Waits for the deadline as it stands; a wait that fires before the
  // deadline, moved on meanwhile, waits again for the one it finds.
  void wait_for_deadline() {
    dannan::contract::TimePoint until;
    {
      dannan::contract::Lock lock(_wait_mutex);
      until = _until;
    }
    auto wait = dannan::contract::TimeWait::start(_executor, _time, until, [weak = this->weak_from_this()] {
      const auto self = weak.lock();
      if (!self || self->ended()) return;
      {
        dannan::contract::Lock lock(self->_wait_mutex);
        if (self->_pace && self->_out == 0) {
          self->_waiting = false;
          return self->_wait.reset();
        }
      }
      self->wait_for_deadline();
    });
    dannan::contract::Lock lock(_wait_mutex);
    // Answered meanwhile: the wait is let go here, as finish() would have.
    if (_ended.load()) return wait->cancel();
    _wait = std::move(wait);
  }

  void end_unfinished(std::string why) {
    T out;
    out.why = std::move(why);
    finish(std::move(out));
  }

  const dannan::contract::TimeSource& _time;
  boost::asio::any_io_executor _executor;
  std::function<void(T)> _done;
  std::string _what;
  // finish() may run on any thread while arm() sets the wait, and extend()
  // on any store completion's while another reads the deadline.
  mutable dannan::contract::Mutex _wait_mutex;
  dannan::contract::TimePoint _until DANNAN_GUARDED_BY(_wait_mutex);
  std::string _late DANNAN_GUARDED_BY(_wait_mutex);
  std::shared_ptr<dannan::contract::TimeWait> _wait DANNAN_GUARDED_BY(_wait_mutex);
  // Paced: each write's budget, and the writes out.
  std::optional<std::chrono::milliseconds> _pace DANNAN_GUARDED_BY(_wait_mutex);
  uint64_t _out DANNAN_GUARDED_BY(_wait_mutex) = 0;
  bool _waiting DANNAN_GUARDED_BY(_wait_mutex) = false;
  std::atomic<bool> _ended{false};
  // Last, so it is gone before anything its callback reaches.
  std::optional<std::stop_callback<std::function<void()>>> _on_stop;
};

template <class T>
std::shared_ptr<Completion<T>> completion(const dannan::contract::TimeSource& time, boost::asio::any_io_executor executor, std::function<void(T)> done,
                                          std::chrono::milliseconds deadline, std::string what, std::stop_token stopping, bool paced = false) {
  if (deadline.count() <= 0) throw std::invalid_argument("pack store: a deadline that is not positive");
  if (!done) throw std::invalid_argument("pack store: no completion");
  auto out = std::make_shared<Completion<T>>(time, std::move(executor), std::move(done), deadline);
  if (paced) out->pace(deadline);
  out->arm(std::move(what), std::move(stopping));
  return out;
}

std::string text_of(const dagda::store::ObjectId& id) { return dagda::store::to_string(id); }

uint64_t pieces_for(uint64_t length, uint64_t piece_bytes) { return (length - 1) / piece_bytes + 1; }

const char* end_name(dagda::store::ReadEnd end) {
  switch (end) {
    case dagda::store::ReadEnd::served:
      return "served";
    case dagda::store::ReadEnd::not_found:
      return "held by no node";
    case dagda::store::ReadEnd::cancelled:
      return "cancelled";
    case dagda::store::ReadEnd::timed_out:
      return "past its deadline";
    case dagda::store::ReadEnd::unavailable:
      return "unavailable";
  }
  return "unknown";
}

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

PackStore::PackStore(dagda::Context& context, ControlStore& control, dannan::sched::RetainedMemoryLedger& memory, const dannan::contract::TimeSource& time,
                     boost::asio::any_io_executor blocking, PackStoreOptions options)
    : _context(context),
      _control(control),
      _memory(memory),
      _time(time),
      _blocking(std::move(blocking)),
      _options(options),
      _indexes(options.index_cache_bytes),
      _pieces(options.piece_cache_bytes),
      _reaches(options.reach_cache_bytes) {
  if (_options.piece_bytes == 0) throw std::invalid_argument("pack store: pieces of no bytes");
  if (_options.pieces_in_flight == 0) throw std::invalid_argument("pack store: no pieces in flight");
}

void PackStore::stop() { _stopping.request_stop(); }

// Writing: each piece read from the spool on `blocking`, then written, at
// most pieces_in_flight of them between the two at once; the last written
// finishes it.
void PackStore::write_pieces(std::shared_ptr<SpoolInput> spool, uint64_t length, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor,
                             Wrote done) {
  // On this node's disk, or the next in placement order: a push is
  // acknowledged where it was taken and spreads from there (design 4.4).
  write_pieces(std::move(spool), length, dagda::store::Durability::persisted, deadline, std::move(executor), std::move(done));
}

void PackStore::write_pieces(std::shared_ptr<SpoolInput> spool, uint64_t length, EachPiece each, boost::asio::any_io_executor executor, Wrote done) {
  write_pieces_at(std::move(spool), length, dagda::store::Durability::persisted, each.budget, true, std::move(executor), std::move(done));
}

void PackStore::write_pieces(std::shared_ptr<SpoolInput> spool, uint64_t length, dagda::store::Durability durability, std::chrono::milliseconds deadline,
                             boost::asio::any_io_executor executor, Wrote done) {
  write_pieces_at(std::move(spool), length, durability, deadline, false, std::move(executor), std::move(done));
}

void PackStore::write_pieces_at(std::shared_ptr<SpoolInput> spool, uint64_t length, dagda::store::Durability durability, std::chrono::milliseconds deadline,
                                bool each, boost::asio::any_io_executor executor, Wrote done) {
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
  auto finish = completion<PiecesWritten>(_time, std::move(executor), std::move(done), deadline, "writing a pack's pieces", _stopping.get_token(), each);
  auto writing = std::make_shared<Writing>(std::move(spool), length, pieces_for(length, _options.piece_bytes));

  auto self = shared_from_this();
  auto step = std::make_shared<std::function<void()>>();
  // The step holds itself only through the calls it starts, so it goes when
  // the last of them has.
  std::weak_ptr<std::function<void()>> weak_step = step;
  const uint64_t piece_bytes = _options.piece_bytes;
  *step = [self, finish, writing, weak_step, piece_bytes, durability, deadline, each] {
    uint64_t at = 0;
    {
      dannan::contract::Lock lock(writing->mutex);
      if (finish->ended() || writing->next == writing->count) return;
      at = writing->next++;
    }
    auto again = weak_step.lock();
    boost::asio::post(self->_blocking, [self, finish, writing, at, again, piece_bytes, durability, deadline, each] {
      if (finish->ended()) return;
      const uint64_t offset = at * self->_options.piece_bytes;
      const auto size = static_cast<size_t>(std::min(self->_options.piece_bytes, writing->length - offset));
      try {
        auto bytes = writing->spool->read(offset, size);
        dagda::store::WriteOptions options;
        options.ack_level = durability;
        options.frame = dannan::sched::FrameType::foreground;
        const auto given = each ? finish->write_out() : finish->left();
        self->_context.objects().write(std::move(bytes), options, given, finish->executor(),
                                       [finish, writing, at, again, piece_bytes, durability, deadline, each](dagda::store::WriteEvidence evidence) {
                                         if (!evidence.met || evidence.cancelled) {
                                           PiecesWritten out;
                                           out.sought = evidence.sought;
                                           out.why = "piece " + std::to_string(at) + " of the pack (" + text_of(evidence.id) + ") is not " +
                                                     level_of(durability) + ": " + std::to_string(evidence.acknowledged()) + " of " +
                                                     std::to_string(evidence.sought) + " acknowledged";
                                           finish->finish(std::move(out));
                                           return;
                                         }
                                         // Progress: the deadline moves a budget on from here.
                                         if (each) finish->acknowledged();
                                         bool last = false;
                                         PiecesWritten out;
                                         {
                                           dannan::contract::Lock lock(writing->mutex);
                                           writing->pieces[at] = evidence.id;
                                           writing->sought = std::max(writing->sought, evidence.sought);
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
      if (!self->_control.put(out.id, bytes)) {
        out.why = "the index " + text_of(out.id) + ": this node's control store did not take it";
      } else {
        // Once put, it is offered whatever the deadline: the offer is what makes
        // every node it cannot reach a debt (Dagda's Control::offer), so a push
        // answered past its deadline still leaves no index here alone. Past
        // it, the answer is given now, unfinished, and what the offer comes to
        // does not change it.
        (void)finish->ended();
        const auto offer = self->_control.offer({out.id});
        out.held_by = offer.held_by;
        if (offer.held_by < holders)
          out.why = "the index " + text_of(out.id) + " is held by " + std::to_string(offer.held_by) + " nodes, short of " + std::to_string(holders);
        else
          out.finished = true;
      }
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
  IndexDone waiter = [finish](std::shared_ptr<const git::PackIndex> index, std::string why) {
    IndexRead out;
    out.finished = index != nullptr;
    out.index = std::move(index);
    out.why = std::move(why);
    finish->finish(std::move(out));
  };
  {
    dannan::contract::Lock lock(_mutex);
    if (auto held = _indexes.find(id)) {
      lock.unlock();
      waiter(std::move(held), {});
      return;
    }
    auto& waiting = _loading_indexes[id];
    waiting.push_back(std::move(waiter));
    if (waiting.size() > 1) return;
  }
  boost::asio::post(_blocking, [self = shared_from_this(), id] {
    std::shared_ptr<const git::PackIndex> index;
    size_t size = 0;
    std::string why;
    try {
      if (self->_stopping.stop_requested()) throw std::runtime_error(stopping_why);
      auto bytes = self->_control.get(id);
      if (!bytes && self->_control.ensure_local(id)) bytes = self->_control.get(id);
      if (!bytes) {
        why = "the index " + text_of(id) + ": no node could supply it";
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
    for (auto& each : waiting) each(index, why);
  });
}

// As index(): one load for an id, bound from the first caller's `multis`;
// each waiter checks that the view is bound to one of its own.
void PackStore::reach(const PackId& id, Multis multis, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, ReachLoaded done) {
  auto finish =
      completion<ReachRead>(_time, std::move(executor), std::move(done), deadline, "reading the reachability index " + text_of(id), _stopping.get_token());
  std::set<git::PackName> names;
  for (const auto& [name, midx] : multis) names.insert(name);
  ReachDone waiter = [finish, id, names](std::shared_ptr<const ReachView> view, std::string why) {
    ReachRead out;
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
      waiter(std::move(held), {});
      return;
    }
    auto& waiting = _loading_reaches[id];
    waiting.push_back(std::move(waiter));
    if (waiting.size() > 1) return;
  }
  boost::asio::post(_blocking, [self = shared_from_this(), id, multis = std::move(multis)] {
    std::shared_ptr<const ReachView> view;
    size_t size = 0;
    std::string why;
    try {
      if (self->_stopping.stop_requested()) throw std::runtime_error(stopping_why);
      auto bytes = self->_control.get(id);
      if (!bytes && self->_control.ensure_local(id)) bytes = self->_control.get(id);
      if (!bytes) {
        why = "the reachability index " + text_of(id) + ": no node could supply it";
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
    for (auto& each : waiting) each(view, why);
  });
}

void PackStore::piece(const dagda::store::ObjectId& id, uint64_t expected, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor,
                      PieceDone done) {
  PieceDone waiter = [id, expected, done = std::move(done)](std::shared_ptr<const Piece> piece, std::string why) {
    if (piece && piece->bytes.size() != expected) {
      done(nullptr, "the stored piece " + text_of(id) + " is " + std::to_string(piece->bytes.size()) + " bytes, not the " + std::to_string(expected) +
                        " its place in the pack takes");
      return;
    }
    done(std::move(piece), std::move(why));
  };
  {
    dannan::contract::Lock lock(_mutex);
    if (auto held = _pieces.find(id)) {
      lock.unlock();
      waiter(std::move(held), {});
      return;
    }
    auto& waiting = _loading_pieces[id];
    waiting.push_back(std::move(waiter));
    if (waiting.size() > 1) return;
  }
  dagda::store::ReadOptions options;
  options.frame = dannan::sched::FrameType::foreground;
  _context.objects().read(id, options, deadline, std::move(executor), [self = shared_from_this(), id](dagda::store::ReadResult result) {
    std::shared_ptr<const Piece> piece;
    std::string why;
    if (result.end == dagda::store::ReadEnd::served && result.object)
      piece = self->keep(id, *result.object);
    else
      why = "the piece " + text_of(id) + ": " + end_name(result.end);
    // Dagda's buffer, and the extent's lease it holds, go now.
    result.object.reset();
    std::vector<PieceDone> waiting;
    {
      dannan::contract::Lock lock(self->_mutex);
      waiting = std::move(self->_loading_pieces[id]);
      self->_loading_pieces.erase(id);
    }
    for (auto& each : waiting) each(piece, why);
  });
}

std::shared_ptr<const PackStore::Piece> PackStore::keep(const dagda::store::ObjectId& id, const dagda::store::ObjectBuffer& read) {
  auto piece = std::make_shared<Piece>();
  piece->bytes.assign(read.bytes.begin(), read.bytes.end());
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
  };
  auto reading = std::make_shared<Reading>(where, offset, length);

  auto self = shared_from_this();
  auto step = std::make_shared<std::function<void()>>();
  std::weak_ptr<std::function<void()>> weak_step = step;
  *step = [self, finish, reading, weak_step] {
    uint64_t at = 0;
    {
      dannan::contract::Lock lock(reading->mutex);
      if (finish->ended() || reading->next == reading->count) return;
      at = reading->first + reading->next++;
    }
    auto again = weak_step.lock();
    const auto& pack = reading->where;
    const uint64_t start = at * pack.piece_bytes;
    const uint64_t expected = std::min(pack.piece_bytes, pack.length - start);
    self->piece(object_of(pack.pieces[at]), expected, finish->left(), finish->executor(),
                [finish, reading, start, again](std::shared_ptr<const Piece> piece, std::string why) {
                  if (!piece) {
                    RangeRead out;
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
                    finish->finish(std::move(out));
                  } else if (again) {
                    (*again)();
                  }
                });
  };
  const auto first = std::min<uint64_t>(_options.pieces_in_flight, reading->count);
  for (uint64_t i = 0; i < first; ++i) (*step)();
}

}  // namespace ilmarinen::repo
