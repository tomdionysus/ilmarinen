//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// Who holds a name (cluster design, 3.7: "accept now, confirm the name when
// decided, first decided first"). The thing named is written first, by any
// node, alone or not; its name is then claimed here on one decided key, whose
// value is the claimant's own identity and the version of its record that asked
// (records.h, NameClaim). So a claim made twice is one claim, and one whose
// answer was lost is settled by reading the key. A name out of reach of a
// decision is `unconfirmed`, never refused: the thing stands and is claimed for
// again.
//
// A claim is given up only by a change on condition of the very claim judged,
// and only where the record judged by is at least as late as the version that
// asked: an older copy, showing another name, may not have heard that the thing
// took this one back. "Not as late" and "cannot be said" are one answer here,
// and neither frees a name. Today's versions are in one order whatever made
// them, so they do not tell two writes made apart from two made in turn: a
// record changed on both sides of a cut may lose a name it asks for. Nobody
// then has a name that another holds; the loser is claimed for again, or
// renamed.
//
// Thread-safe.

#include <boost/asio/any_io_executor.hpp>
#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>

#include "dannan/contract/time_source.h"
#include "ilmarinen/directory/decided_keys.h"

namespace ilmarinen::directory {

struct Claimed {
  enum class Outcome : uint8_t {
    // Decided for the claimant, now or before.
    held,
    // Decided for another, `by`: the claimant's thing is the one renamed.
    taken,
    // Not decided, or not known to be.
    unconfirmed,
  };
  Outcome outcome = Outcome::unconfirmed;
  Bytes by;
  std::string why;
};

struct Released {
  enum class Outcome : uint8_t {
    // The name is known to be the claimant's no more.
    released,
    // The claimant holds it, by a version the record judged by does not cover.
    kept,
    // Not decided, or not known to be.
    unconfirmed,
  };
  Outcome outcome = Outcome::unconfirmed;
  std::string why;
};

class NameClaims {
 public:
  // Null `keys` throws std::invalid_argument. `time` outlives this and every
  // call begun on it.
  NameClaims(std::shared_ptr<DecidedKeys> keys, const dannan::contract::TimeSource& time);

  // Each answers once on `executor`, never inline, within `within`. No claimant
  // throws std::invalid_argument.

  // An older claim of the same thing is written again with the later version.
  void claim(const std::string& key, const NameClaim& claim, std::chrono::milliseconds within, boost::asio::any_io_executor executor,
             std::function<void(Claimed)> done) const;
  // Lets the name go if the claimant holds it; another's is left alone. `copy`
  // is the version of the claimant's record, seen not to ask for the name; none:
  // the thing is known to be removed, and its identity is never used again.
  void release(const std::string& key, const Bytes& claimant, const std::optional<dagda::heads::RegisterVersion>& copy, std::chrono::milliseconds within,
               boost::asio::any_io_executor executor, std::function<void(Released)> done) const;
  // Whether this node's own copy has the name decided for the claim, asking no
  // other node. False says nothing.
  void held_here(const std::string& key, const NameClaim& claim, std::chrono::milliseconds within, boost::asio::any_io_executor executor,
                 std::function<void(bool)> done) const;

 private:
  const std::shared_ptr<DecidedKeys> _keys;
  const dannan::contract::TimeSource& _time;
};

}  // namespace ilmarinen::directory
