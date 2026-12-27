//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// The pack store's object port with answers a test gives: reads of the pieces
// it names, and what every write reached. The rest goes to the real one.

#include <atomic>
#include <boost/asio/post.hpp>
#include <map>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include "dannan/contract/thread_safety.h"
#include "ilmarinen/repo/pack_objects.h"

namespace ilmarinen::repo::testing {

class ScriptedPackObjects final : public PackObjects {
 public:
  explicit ScriptedPackObjects(std::shared_ptr<PackObjects> real) : _real(std::move(real)) {}

  void answer(const dagda::store::ObjectId& id, ObjectAnswer given) {
    dannan::contract::Lock lock(_mutex);
    _given[id] = given;
  }
  // `id` is read through the real one again.
  void forget(const dagda::store::ObjectId& id) {
    dannan::contract::Lock lock(_mutex);
    _given.erase(id);
  }
  // The next read of a piece throws `why` and never begins.
  void throw_once(std::string why) {
    dannan::contract::Lock lock(_mutex);
    _throws = std::move(why);
  }
  // A read of a piece that is out until the test answers it.
  struct HeldRead {
    dagda::store::ObjectId id;
    std::chrono::milliseconds given;
    std::shared_ptr<std::atomic_bool> cancelled;
    std::function<void(PieceRead)> answer;
  };
  // Every read from now is held; held_reads() are those begun, in order.
  void hold_reads() {
    dannan::contract::Lock lock(_mutex);
    _holds = true;
  }
  std::vector<HeldRead> held_reads() const {
    dannan::contract::Lock lock(_mutex);
    return _held;
  }
  // Every write from now is made, and answers that it reached `reached` of
  // the `sought` copies.
  void reach(size_t reached, size_t sought) {
    dannan::contract::Lock lock(_mutex);
    _reach = {reached, sought};
  }

  void write_piece(std::vector<uint8_t> bytes, HeldOn held, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor,
                   std::function<void(PieceWritten)> done) override {
    std::optional<std::pair<size_t, size_t>> reach;
    {
      dannan::contract::Lock lock(_mutex);
      reach = _reach;
    }
    _real->write_piece(std::move(bytes), held, deadline, std::move(executor), [reach, done = std::move(done)](PieceWritten wrote) {
      if (reach) std::tie(wrote.reached, wrote.sought) = *reach;
      done(std::move(wrote));
    });
  }
  void read_piece(const dagda::store::ObjectId& id, std::chrono::milliseconds deadline, std::shared_ptr<std::atomic_bool> cancelled,
                  boost::asio::any_io_executor executor, std::function<void(PieceRead)> done) override {
    std::optional<ObjectAnswer> given;
    {
      dannan::contract::Lock lock(_mutex);
      if (_throws) throw std::runtime_error(*std::exchange(_throws, std::nullopt));
      if (const auto at = _given.find(id); at != _given.end()) given = at->second;
      if (_holds) {
        _held.push_back({id, deadline, std::move(cancelled), [executor, done = std::move(done)](PieceRead read) {
                           boost::asio::post(executor, [done, read = std::move(read)]() mutable { done(std::move(read)); });
                         }});
        return;
      }
    }
    if (!given) return _real->read_piece(id, deadline, std::move(cancelled), std::move(executor), std::move(done));
    boost::asio::post(executor, [given = *given, done = std::move(done)] { done({given, {}, {}}); });
  }
  IndexPut put_index(const dagda::store::ObjectId& id, const std::vector<uint8_t>& bytes) override { return _real->put_index(id, bytes); }

 private:
  const std::shared_ptr<PackObjects> _real;
  mutable dannan::contract::Mutex _mutex;
  std::map<dagda::store::ObjectId, ObjectAnswer> _given DANNAN_GUARDED_BY(_mutex);
  std::optional<std::string> _throws DANNAN_GUARDED_BY(_mutex);
  std::optional<std::pair<size_t, size_t>> _reach DANNAN_GUARDED_BY(_mutex);
  bool _holds DANNAN_GUARDED_BY(_mutex) = false;
  std::vector<HeldRead> _held DANNAN_GUARDED_BY(_mutex);
};

}  // namespace ilmarinen::repo::testing
