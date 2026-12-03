//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// upload-pack's keepalive (git's uploadpack.keepAlive; upload-pack.c,
// create_pack_file): once a response has reached a point where side-band 1
// is what the client reads, an empty side-band 1 packet whenever nothing has
// been sent for the interval, so a long walk or a quiet stretch of the pack
// does not look to the client, or to anything between, like a stalled
// connection. The fetch commands send every byte through this, and tick it
// after each step; it sends nothing until armed, and nothing with a zero
// interval. Time is injected. One thread at a time; waits on nothing.

#include <chrono>
#include <string_view>
#include <utility>

#include "dannan/contract/time_source.h"
#include "ilmarinen/repo/fetch_command.h"

namespace ilmarinen::repo {

class Keepalive {
 public:
  Keepalive(std::chrono::milliseconds every, const dannan::contract::TimeSource* time, ResponseSink sink)
      : _every(every), _time(time ? time : &dannan::contract::steady_time_source()), _sink(std::move(sink)), _last(_time->now()) {}

  void send(std::string_view bytes) {
    _sink(bytes);
    _last = _time->now();
  }

  // From here on side-band 1 is what the client reads.
  void arm() noexcept { _armed = true; }
  bool armed() const noexcept { return _armed; }

  void tick() {
    if (!_armed || _every.count() <= 0) return;
    if (_time->now() - _last < _every) return;
    send(std::string_view("0005\1", 5));
  }

 private:
  std::chrono::milliseconds _every;
  const dannan::contract::TimeSource* _time;
  ResponseSink _sink;
  dannan::contract::TimePoint _last;
  bool _armed = false;
};

}  // namespace ilmarinen::repo
