//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// A sans-IO command over stored packs (fetch_command.h, v0_fetch_command.h,
// ls_refs.h, an object_reader.h's reads, a push's checks) answered from
// where the packs are: each byte range it asks for is read through a range
// source, the pack store's for a snapshot's packs, and supplied to it as it
// arrives; whatever it asks for next is read then, until it asks for nothing.
// The command bounds its own ranges in flight (ReaderLimits::in_flight).
//
// The command is called one call at a time, under this pump's lock, never
// while a read is asked; the response it writes goes to its own sink as it
// is made, from the thread a read completed on.
//
// The deadline bounds progress, not the whole serving (git has no total):
// it is the time with a read out since bytes last arrived. Its clock runs
// only while at least one read is out; on each arrival the time is added and
// compared, and only then do bytes set it back to nothing, so an empty
// answer at 900 ms and bytes at 900 ms more end a deadline of 1000 ms. Each
// read is given the whole deadline from its issue. With several reads out,
// one arrival restarts the clock for the rest, so a read stuck behind them
// is ended by its own deadline at its source. A read waiting for room in the
// answer is not out: a slow client is not a slow store.
//
// Completes on the caller's executor exactly once, never inline, within the
// deadline: finished once the command has; otherwise why not, a read that
// could not happen or what the command threw (its message), and the caller
// ends the response as the command's header says (an ERR packet, or an
// error on side-band 3 once its pack has begun). What it threw as a
// StoredPackError is damage: stored bytes that are not what their index
// says, told apart so the node reports it as such. Thread-safe.
//
// However it ends, it completes only once every read it asked for is back,
// each by its own deadline: what the source reads from may be let go then.

#include <boost/asio/any_io_executor.hpp>
#include <chrono>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "dannan/contract/time_source.h"
#include "ilmarinen/repo/object_reader.h"
#include "ilmarinen/repo/pack_store.h"
#include "ilmarinen/repo/snapshot.h"
#include "ilmarinen/repo/walk.h"

namespace ilmarinen::repo {

struct Served {
  bool finished = false;
  std::string why;
  // Set with `why` when the stored packs were found damaged.
  bool damage = false;
};

// A command's three calls.
struct Commanded {
  std::function<std::vector<Range>()> requests;
  std::function<void(const Range&, std::span<const uint8_t>)> supply;
  std::function<bool()> finished;
};

// The three calls of `command`, which they keep alive.
template <class Command>
Commanded commanded(std::shared_ptr<Command> command) {
  return {[command] { return command->requests(); }, [command](const Range& range, std::span<const uint8_t> bytes) { command->supply(range, bytes); },
          [command] { return command->finished(); }};
}

// Reads one range of a pack and completes on `executor`, never inline.
// Throws std::invalid_argument, before anything starts, for a range it
// cannot place. A source that asks other nodes answers unfinished at the
// deadline it is given: serve() has no timer of its own and ends nothing
// while a read is out. stored_ranges does, through PackStore::read.
using RangeSource =
    std::function<void(const Range& range, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, std::function<void(RangeRead)> done)>;

// The snapshot's packs, read through the pack store.
RangeSource stored_ranges(std::shared_ptr<PackStore> packs, std::shared_ptr<const Snapshot> snapshot);

// Calls `go` once the one the serving answers has room for what the next read
// makes: true, or false once it is no longer taking any. It may call `go`
// inline or from another thread, and calls it exactly once. A read held for
// room has no deadline of the serving's: whoever hands in a WhenRoom calls
// `go(false)` once its reader is gone, or the serving waits on it.
using WhenRoom = std::function<void(std::function<void(bool ok)> go)>;

// A WhenRoom with no client behind it: room at once, every time.
void room_always(std::function<void(bool ok)> go);

// Runs `command` to its end, its ranges read from `source`, each only once
// `when_room` says go, within the deadline as `time` (which outlives it)
// measures it. Throws std::invalid_argument for a deadline that is not
// positive.
void serve(RangeSource source, WhenRoom when_room, Commanded command, const dannan::contract::TimeSource& time, std::chrono::milliseconds deadline,
           boost::asio::any_io_executor executor, std::function<void(Served)> done);

// Objects read through an ObjectReader, each with what the store holds, or
// nothing when no pack holds it.
struct ObjectsRead {
  bool finished = false;
  std::vector<std::pair<git::ObjectId, std::optional<Looked>>> objects;
  std::string why;
  // Set with `why` when the stored packs were found damaged.
  bool damage = false;
};

// Reads `wanted` (an id, and whether a blob's content is wanted) through
// `reader`, which no one else uses meanwhile, its ranges from `source`, by
// the deadline as `time` measures it.
void read_objects(RangeSource source, std::shared_ptr<ObjectReader> reader, std::vector<std::pair<git::ObjectId, bool>> wanted,
                  const dannan::contract::TimeSource& time, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor,
                  std::function<void(ObjectsRead)> done);

}  // namespace ilmarinen::repo
