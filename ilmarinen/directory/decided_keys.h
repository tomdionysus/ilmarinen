//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// One key decided by the cluster (cluster design, 3.4 and 5): a change of it
// needs a deciding half of the nodes that keep it, so it is refused at once
// where that half is out of reach, and no other node can have been told
// otherwise once it applied. What may have only one answer in the cluster is
// kept this way: who holds a name.
//
// Each call answers on the executor passed exactly once, never inline, within
// `within`. Safe from any thread.

#include <boost/asio/any_io_executor.hpp>
#include <chrono>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>

#include "ilmarinen/directory/records.h"

namespace ilmarinen::directory {

struct DecidedChange {
  enum class Outcome : uint8_t {
    applied,
    // The key did not hold what was expected: nothing changed.
    declined,
    // Nothing was started, for `why`.
    refused,
    // Begun, its end not learnt: it may yet stand. A strict read settles it.
    not_known,
  };
  Outcome outcome = Outcome::refused;
  // `declined`: what the key holds; none: nothing.
  std::optional<Bytes> stands;
  std::string why;
};

struct DecidedRead {
  // Whether a deciding half answered; `value` says nothing otherwise.
  bool finished = false;
  std::optional<Bytes> value;
  std::string why;
};

class DecidedKeys {
 public:
  virtual ~DecidedKeys() = default;
  // Makes `key` hold `value` (none: nothing) if it holds `expected` (none:
  // nothing) now.
  virtual void change(const std::string& key, std::optional<Bytes> expected, std::optional<Bytes> value, std::chrono::milliseconds within,
                      boost::asio::any_io_executor executor, std::function<void(DecidedChange)> done) = 0;
  // What is decided now, never what this node happens to hold.
  virtual void read(const std::string& key, std::chrono::milliseconds within, boost::asio::any_io_executor executor, std::function<void(DecidedRead)> done) = 0;
  // What this node holds as decided, asking no other: it may be behind, and it
  // answers on a node cut off.
  virtual void held(const std::string& key, std::chrono::milliseconds within, boost::asio::any_io_executor executor, std::function<void(DecidedRead)> done) = 0;
};

}  // namespace ilmarinen::directory
