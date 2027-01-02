//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/repo/serve.h"

#include <boost/asio/post.hpp>
#include <stdexcept>
#include <utility>

#include "dannan/contract/thread_safety.h"

namespace ilmarinen::repo {
namespace {

class Pump : public std::enable_shared_from_this<Pump> {
 public:
  Pump(RangeSource source, WhenRoom when_room, Commanded command, const dannan::contract::TimeSource& time, std::chrono::milliseconds deadline,
       boost::asio::any_io_executor executor, std::function<void(Served)> done)
      : _source(std::move(source)),
        _when_room(std::move(when_room)),
        _time(time),
        _deadline(deadline),
        _executor(std::move(executor)),
        _command(std::move(command)),
        _done(std::move(done)) {}

  // Asks the command what it wants next and reads it; ends it when it wants
  // nothing more and nothing is still being read.
  void step() {
    std::vector<Range> ranges;
    {
      dannan::contract::Lock lock(_mutex);
      if (_ended) return;
      if (spent_locked() >= _deadline) return end_locked("serving the repository: past its deadline");
      try {
        ranges = _command.requests();
      } catch (const StoredPackError& error) {
        return end_locked(error.what(), true);
      } catch (const std::exception& error) {
        return end_locked(error.what());
      }
      _outstanding += ranges.size();
      if (_outstanding == 0) {
        if (_command.finished()) {
          _ended = true;
          _out = {true, {}};
          return settle_locked();
        }
        return end_locked("the command asks for nothing and has not finished");
      }
    }
    for (const auto& range : ranges) {
      {
        // Ended by a range before this one, or by a read already back.
        dannan::contract::Lock lock(_mutex);
        if (_ended) {
          --_outstanding;
          settle_locked();
          continue;
        }
      }
      // Never under the lock: `go` may run inline.
      _when_room([self = shared_from_this(), range](bool ok) { self->issue(range, ok); });
    }
  }

 private:
  // Reads `range` once there is room for it, unless the serving ended while
  // it waited or the client is no longer reading. Each path takes the range
  // off what is outstanding exactly once, so the serving is answered once.
  // The read is given the whole deadline from its issue: a bound smaller
  // than one read is not a bound (discipline 5), and a client still taking
  // bytes is never cut off (law 2).
  void issue(const Range& range, bool ok) {
    {
      dannan::contract::Lock lock(_mutex);
      if (_ended) {
        --_outstanding;
        return settle_locked();
      }
      if (!ok) {
        --_outstanding;
        return end_locked("the client is no longer reading");
      }
      if (_out_reads++ == 0) _running_since = _time.now();
    }
    try {
      _source(range, _deadline, _executor, [self = shared_from_this(), range](RangeRead got) { self->arrived(range, std::move(got)); });
    } catch (const std::exception& error) {
      dannan::contract::Lock lock(_mutex);
      --_outstanding;
      back_locked();
      end_locked(error.what());
    }
  }

  void arrived(const Range& range, RangeRead got) {
    {
      dannan::contract::Lock lock(_mutex);
      --_outstanding;
      back_locked();
      if (_ended) return settle_locked();
      if (!got.finished) return end_locked(got.why);
      // Compared before bytes set the clock back: a read answered with bytes
      // past the deadline still ends the serving.
      if (_spent >= _deadline) return end_locked("serving the repository: past its deadline");
      if (!got.bytes.empty()) _spent = std::chrono::milliseconds(0);
      try {
        _command.supply(range, got.bytes);
      } catch (const StoredPackError& error) {
        return end_locked(error.what(), true);
      } catch (const std::exception& error) {
        return end_locked(error.what());
      }
    }
    step();
  }

  // The time with a read out since bytes last arrived.
  std::chrono::milliseconds spent_locked() const DANNAN_REQUIRES(_mutex) {
    auto spent = _spent;
    if (_out_reads > 0) spent += std::chrono::duration_cast<std::chrono::milliseconds>(_time.now() - _running_since);
    return spent;
  }
  // A read issued is back: the time since the clock last ran is added, and
  // the clock stops once no read is out.
  void back_locked() DANNAN_REQUIRES(_mutex) {
    const auto now = _time.now();
    _spent += std::chrono::duration_cast<std::chrono::milliseconds>(now - _running_since);
    _running_since = now;
    --_out_reads;
  }

  // The first end is the one told.
  void end_locked(std::string why, bool damage = false) DANNAN_REQUIRES(_mutex) {
    if (!_ended) {
      _ended = true;
      _out = {false, std::move(why), damage};
    }
    settle_locked();
  }
  // Answers a serving that has ended once every read it asked for is back:
  // the caller then lets go of what they read from.
  void settle_locked() DANNAN_REQUIRES(_mutex) {
    if (!_ended || _outstanding > 0 || _answered) return;
    _answered = true;
    boost::asio::post(_executor, [done = std::move(_done), out = std::move(_out)]() mutable { done(std::move(out)); });
  }

  const RangeSource _source;
  const WhenRoom _when_room;
  const dannan::contract::TimeSource& _time;
  const std::chrono::milliseconds _deadline;
  const boost::asio::any_io_executor _executor;

  dannan::contract::Mutex _mutex;
  Commanded _command DANNAN_GUARDED_BY(_mutex);
  std::function<void(Served)> _done DANNAN_GUARDED_BY(_mutex);
  size_t _outstanding DANNAN_GUARDED_BY(_mutex) = 0;
  // Reads issued and not back, and the clock they run: the time spent before
  // `_running_since` with a read out and no bytes since.
  size_t _out_reads DANNAN_GUARDED_BY(_mutex) = 0;
  dannan::contract::TimePoint _running_since DANNAN_GUARDED_BY(_mutex){};
  std::chrono::milliseconds _spent DANNAN_GUARDED_BY(_mutex){0};
  bool _ended DANNAN_GUARDED_BY(_mutex) = false;
  bool _answered DANNAN_GUARDED_BY(_mutex) = false;
  Served _out DANNAN_GUARDED_BY(_mutex);
};

}  // namespace

RangeSource stored_ranges(std::shared_ptr<PackStore> packs, std::shared_ptr<const Snapshot> snapshot) {
  return [packs = std::move(packs), snapshot = std::move(snapshot)](const Range& range, std::chrono::milliseconds deadline,
                                                                    boost::asio::any_io_executor executor, std::function<void(RangeRead)> done) {
    const git::PackBytes* where = nullptr;
    try {
      where = &snapshot->bytes_of(range.pack);
    } catch (const std::out_of_range&) {
      throw std::invalid_argument("a range of a pack the repository does not name");
    }
    packs->read(*where, range.offset, range.length, deadline, std::move(executor), std::move(done));
  };
}

void room_always(std::function<void(bool ok)> go) { go(true); }

void serve(RangeSource source, WhenRoom when_room, Commanded command, const dannan::contract::TimeSource& time, std::chrono::milliseconds deadline,
           boost::asio::any_io_executor executor, std::function<void(Served)> done) {
  if (deadline.count() <= 0) throw std::invalid_argument("serve: a deadline that is not positive");
  auto start = executor;
  auto pump = std::make_shared<Pump>(std::move(source), std::move(when_room), std::move(command), time, deadline, std::move(executor), std::move(done));
  // The first step runs on the executor, so nothing completes inline.
  boost::asio::post(start, [pump] { pump->step(); });
}

void read_objects(RangeSource source, std::shared_ptr<ObjectReader> reader, std::vector<std::pair<git::ObjectId, bool>> wanted,
                  const dannan::contract::TimeSource& time, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor,
                  std::function<void(ObjectsRead)> done) {
  auto found = std::make_shared<ObjectsRead>();
  try {
    for (const auto& [id, content] : wanted) reader->want(id, content);
  } catch (const StoredPackError& error) {
    // A wanted object's first entry, placed as it is asked for, is damaged.
    found->why = error.what();
    found->damage = true;
    boost::asio::post(executor, [found, done = std::move(done)] { done(std::move(*found)); });
    return;
  }
  const auto take = [reader, found] {
    for (auto& object : reader->take()) found->objects.push_back(std::move(object));
  };
  Commanded command{[reader, take] {
                      take();
                      return reader->requests();
                    },
                    [reader, take](const Range& range, std::span<const uint8_t> bytes) {
                      reader->supply(range, bytes);
                      take();
                    },
                    [reader] { return reader->idle(); }};
  // Nothing reads what it finds as it is found: no client to wait for.
  serve(std::move(source), room_always, std::move(command), time, deadline, std::move(executor), [found, done = std::move(done)](Served served) {
    found->finished = served.finished;
    found->why = std::move(served.why);
    found->damage = served.damage;
    done(std::move(*found));
  });
}

}  // namespace ilmarinen::repo
