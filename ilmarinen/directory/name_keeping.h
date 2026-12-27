//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// Brings the decided keys of names (name_claims.h) into line with the
// directory's records (cluster design, 3.7). The write that makes, renames or
// deletes a named thing leaves an entry for each name it touches
// (records.h, OwedName); settling one is one rule: a thing whose record has the
// name claims it, one whose record has another lets it go once that other is its
// own. The entry is then removed on condition
// that it is as it was read, and settled again when it is not, so neither a
// node that stops part way nor a second change made meanwhile is lost. Any node
// may settle any entry, and two at once do no harm.
//
// A name found taken by a thing whose own record has another name is a release
// that was lost: it is made, and the name claimed once more. A thing with no record
// here may be one not heard of yet, so it keeps its names, unless its entry says
// that it was removed. A record that is here is judged by, whatever an entry says.
//
// Every call answers once on `executor`, never inline. Thread-safe.

#include <boost/asio/any_io_executor.hpp>
#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>

#include "dannan/contract/time_source.h"
#include "ilmarinen/directory/directory.h"
#include "ilmarinen/directory/name_claims.h"

namespace ilmarinen::directory {

struct Settled {
  enum class Outcome : uint8_t {
    held,         // decided for the claimant
    released,     // the claimant's record has not that name, and it is let go
    taken,        // decided for another, `by`
    unconfirmed,  // not settled: the entry stands, to be settled again
  };
  Outcome outcome = Outcome::unconfirmed;
  Bytes by;
  std::string why;
};

struct SettledAll {
  // Whether every entry was read; `why` when not.
  bool finished = false;
  size_t settled = 0;
  size_t unconfirmed = 0;
  std::string why;
};

// A write of a named thing, and how its name stands. A write whose name was
// decided for another is taken back and answered as a conflict on that name.
struct NamedWrite {
  enum class Name : uint8_t {
    settled,
    unconfirmed,  // the write stands, its name not decided yet, for `why`
    lost,         // the write stands and could not be taken back, for `why`; its name is another's
  };
  Written written;
  Name name = Name::settled;
  std::string why;
};

class NameKeeping {
 public:
  // Null `directory` throws std::invalid_argument. `time` outlives this and
  // every call begun on it.
  NameKeeping(std::shared_ptr<const Directory> directory, NameClaims claims, const dannan::contract::TimeSource& time);

  using Kept = std::function<void(NamedWrite)>;

  // Directory's writes of the same names, each then settling the names it
  // touched, all within `within`. A write that changes no name asks nothing of
  // the decided keys.
  void create_user(const User& user, const std::optional<Token>& token, std::chrono::milliseconds within, boost::asio::any_io_executor executor,
                   Kept done) const;
  void change_user(const Named<User>& read, const User& user, std::chrono::milliseconds within, boost::asio::any_io_executor executor, Kept done) const;
  void delete_user(const Named<User>& read, std::chrono::milliseconds within, boost::asio::any_io_executor executor, Kept done) const;

  // `now_ns` is when a repository taken back counts as deleted.
  void create_repo(const Repo& repo, int64_t now_ns, std::chrono::milliseconds within, boost::asio::any_io_executor executor, Kept done) const;
  void update_repo(const Named<Repo>& read, const Repo& repo, std::chrono::milliseconds within, boost::asio::any_io_executor executor, Kept done) const;
  void delete_repo(const Named<Repo>& read, int64_t deleted_ns, std::chrono::milliseconds within, boost::asio::any_io_executor executor, Kept done) const;

  // Settles the name under `name_key` for `claimant`, within `within`. A name
  // let go by a rename is kept until the new one is the claimant's.
  void settle(const std::string& name_key, const Bytes& claimant, std::chrono::milliseconds within, boost::asio::any_io_executor executor,
              std::function<void(Settled)> done) const;
  // Settles every entry owed, one after another, each within `each`: at a
  // node's start, and when it can decide again.
  void settle_all(std::chrono::milliseconds each, boost::asio::any_io_executor executor, std::function<void(SettledAll)> done) const;

 private:
  const std::shared_ptr<const Directory> _directory;
  const NameClaims _claims;
  const dannan::contract::TimeSource& _time;
};

}  // namespace ilmarinen::directory
