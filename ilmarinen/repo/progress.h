//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// git's progress lines on a fetch's side-band 2 (design, section 4.5), as
// `git pack-objects` prints them (progress.c, builtin/pack-objects.c) and
// the client shows them after "remote: ":
//
//   Enumerating objects: 1000\r ... Enumerating objects: 4321, done.\n
//   Counting objects:  50% (2160/4321)\r ... Counting objects: 100% (4321/4321), done.\n
//   Total 4321 (delta 1200), reused 4300 (delta 1200), pack-reused 0\n
//
// A running line is sent each `step` objects enumerated, and each whole
// percent counted, so a fetch sends a bounded number of them however large;
// none at all when `on` is false (the client asked for no-progress, or v0
// without side-band). Each line is one side-band 2 packet to `sink`.
// One thread at a time; waits on nothing.

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>

namespace ilmarinen::repo {

class Progress {
 public:
  Progress(std::function<void(std::string_view)> sink, bool on, uint64_t step = 1000);

  bool on() const noexcept { return _on; }
  // The objects listed so far; a line when another `step` have been.
  void enumerating(uint64_t count);
  // The list is complete: its closing line, once.
  void enumerated(uint64_t count);
  // `done` of `total` written; a line at each new whole percent, and the
  // closing line, once, when `done` reaches `total`.
  void counting(uint64_t done, uint64_t total);
  // The pack is written: the "Total" line.
  void total(uint64_t objects, uint64_t deltas, uint64_t reused, uint64_t reused_deltas);

 private:
  void send(const std::string& line);

  std::function<void(std::string_view)> _sink;
  bool _on;
  uint64_t _step;
  uint64_t _enumerated_shown = 0;
  bool _enumerated = false;
  int _percent_shown = -1;
  bool _counted = false;
};

}  // namespace ilmarinen::repo
