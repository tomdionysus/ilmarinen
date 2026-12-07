//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/repo/progress.h"

#include <algorithm>
#include <cstdio>
#include <span>
#include <utility>

#include "ilmarinen/protocol/response.h"

namespace ilmarinen::repo {
namespace {

std::string number(uint64_t n) { return std::to_string(n); }

// progress.c's "%3u%% (%u/%u)".
std::string counters(int percent, uint64_t done, uint64_t total) {
  char text[16];
  std::snprintf(text, sizeof text, "%3d%%", percent);
  return std::string(text) + " (" + number(done) + "/" + number(total) + ")";
}

}  // namespace

Progress::Progress(std::function<void(std::string_view)> sink, bool on, uint64_t step) : _sink(std::move(sink)), _on(on), _step(std::max<uint64_t>(step, 1)) {}

void Progress::send(const std::string& line) {
  if (!_on) return;
  _sink(protocol::encode_sideband(protocol::Band::progress, std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(line.data()), line.size())));
}

void Progress::enumerating(uint64_t count) {
  if (_enumerated || count < _enumerated_shown + _step) return;
  _enumerated_shown = count;
  send("Enumerating objects: " + number(count) + "\r");
}

void Progress::enumerated(uint64_t count) {
  if (_enumerated) return;
  _enumerated = true;
  send("Enumerating objects: " + number(count) + ", done.\n");
}

void Progress::counting(uint64_t done, uint64_t total) {
  if (_counted) return;
  done = std::min(done, total);
  const int percent = total == 0 ? 100 : static_cast<int>(done * 100 / total);
  if (done == total) {
    _counted = true;
    send("Counting objects: " + counters(100, done, total) + ", done.\n");
    return;
  }
  if (percent == _percent_shown) return;
  _percent_shown = percent;
  send("Counting objects: " + counters(percent, done, total) + "\r");
}

void Progress::total(uint64_t objects, uint64_t deltas, uint64_t reused, uint64_t reused_deltas) {
  send("Total " + number(objects) + " (delta " + number(deltas) + "), reused " + number(reused) + " (delta " + number(reused_deltas) + "), pack-reused 0\n");
}

}  // namespace ilmarinen::repo
