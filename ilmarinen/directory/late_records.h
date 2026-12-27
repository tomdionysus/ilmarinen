//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// The directory's records that a returning node brought (cluster design, 3.9
// and 4.9). A node that worked in a founding the cluster has since left joins
// again with what it took meanwhile, which the store merges for nobody: the
// host is handed it as a batch and answers. The directory's answer is one rule
// for each record:
// - one the cluster never saw is kept as it was written, at its own stamp, so
//   a write made since still wins;
// - one the cluster saw and removed stays removed;
// - one that cannot be told from a record removed and forgotten is an
//   operator's to judge: the batch is left unanswered, and so kept.
// The name of each user and repository brought is owed a settlement again
// (records.h, OwedName): it was decided in the founding left, and nothing of
// that is decided here.
//
// The batch is answered only when every record of it was dealt with, an empty
// one too, since the store keeps the bringer's copies until then. A take-over
// that ends early is safe to run again from the start: a record already kept is
// one the cluster holds, and a name owed twice is owed once.

#include <boost/asio/any_io_executor.hpp>
#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace ilmarinen::directory {

struct LateRecord {
  enum class Standing : uint8_t {
    held,       // the cluster holds the same write
    unseen,     // the cluster never saw it
    removed,    // the cluster saw it, and has removed it since
    uncertain,  // removed and forgotten, or never seen: it cannot be told
  };
  std::string key;
  Standing standing = Standing::uncertain;
  // The write brought is itself a removal.
  bool removal = false;
};

struct LatePage {
  bool finished = false;
  std::vector<LateRecord> records;
  // Where the next page starts; empty at the end.
  std::string next;
  std::string why;
};

// One batch brought, as the store hands it over. Each call answers once on
// `executor`, never inline, within `within`; `why` is empty when it was done.
class LateBatch {
 public:
  using Done = std::function<void(std::string why)>;
  virtual ~LateBatch() = default;
  virtual void list(std::string after, size_t limit, std::chrono::milliseconds within, boost::asio::any_io_executor executor,
                    std::function<void(LatePage)> done) = 0;
  // Merges the record at `key` as it was written.
  virtual void keep(std::string key, std::chrono::milliseconds within, boost::asio::any_io_executor executor, Done done) = 0;
  // Answers the batch: it was read and what was wanted kept.
  virtual void take(std::chrono::milliseconds within, boost::asio::any_io_executor executor, Done done) = 0;
};

struct TakenOver {
  enum class Outcome : uint8_t {
    taken,
    // Records are left for an operator, and the batch is not answered.
    left,
    // It ended early, for `why`: to be run again.
    unfinished,
  };
  Outcome outcome = Outcome::unfinished;
  size_t kept = 0;
  size_t stay_removed = 0;
  size_t uncertain = 0;
  // The first of the uncertain, to be named to an operator.
  std::vector<std::string> named;
  std::string why;
};

// Leaves the entry that owes a settlement to the name of the user or
// repository whose record is at `key`; done with nothing left where there is
// no record there.
using OweName = std::function<void(std::string key, std::chrono::milliseconds within, boost::asio::any_io_executor executor, LateBatch::Done done)>;

// Takes a batch over, one record after another, each call within `each`.
// Answers once, from a call's answer. Null `batch` throws std::invalid_argument.
void take_over(std::shared_ptr<LateBatch> batch, OweName owe, std::chrono::milliseconds each, boost::asio::any_io_executor executor,
               std::function<void(TakenOver)> done);

}  // namespace ilmarinen::directory
