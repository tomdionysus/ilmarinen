//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// The opening of the repositories' shard spaces against the node's stop. The
// shard count found, the spaces are opened, and `answered` gives them to what
// serves (the git service, the API, the gate into service). The stop resets
// those same things, on another thread, so it stops this first.
//
// Contract. `answered` is called by the open's completion, as that calls it.
// stop() is a barrier (node/stop_barrier.h): it refuses an open not yet asked
// and an answer not yet begun, and waits for an answer being given on another
// thread, none of which waits itself. After it `answered` is never called, so
// whoever owns what the answer reaches may reset it. Thread-safe.

#include <cstdint>
#include <functional>
#include <memory>
#include <string>

#include "ilmarinen/node/stop_barrier.h"
#include "ilmarinen/repo/repositories.h"

namespace ilmarinen::node {

class ShardOpening : public std::enable_shared_from_this<ShardOpening> {
 public:
  // The spaces, or none and why.
  using Opened = std::function<void(std::shared_ptr<const repo::Repositories> repositories, std::string why)>;
  using Open = std::function<void(uint32_t shards, Opened done)>;
  using Answered = std::function<void(uint32_t shards, std::shared_ptr<const repo::Repositories> repositories, std::string why)>;

  ShardOpening(Open open, Answered answered) : _open(std::move(open)), _answered(std::move(answered)) {}

  void open(uint32_t shards) {
    _barrier.run([&] {
      _open(shards, [self = shared_from_this(), shards](std::shared_ptr<const repo::Repositories> repositories, std::string why) {
        self->_barrier.run([&] { self->_answered(shards, std::move(repositories), std::move(why)); });
      });
    });
  }

  void stop() {
    _barrier.close();
    _barrier.wait();
  }
  // Whether stop() is waiting for an answer now.
  bool stop_waits() const { return _barrier.waiting(); }

 private:
  const Open _open;
  const Answered _answered;
  StopBarrier _barrier;
};

}  // namespace ilmarinen::node
