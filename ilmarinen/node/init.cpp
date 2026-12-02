//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/node/init.h"

#include <memory>
#include <stdexcept>
#include <utility>

#include "ilmarinen/directory/directory.h"

namespace ilmarinen::node {
namespace {

using Done = std::function<void(Initialised)>;

Initialised failed(uint32_t shards, std::string why) {
  Initialised out;
  out.shards = shards;
  out.why = std::move(why);
  return out;
}

Initialised made(uint32_t shards, bool before) {
  Initialised out;
  out.finished = true;
  out.shards = shards;
  out.counted_before = before;
  return out;
}

}  // namespace

void initialise(std::shared_ptr<const directory::Directory> names, uint32_t shards, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor,
                Done done) {
  if (shards == 0 || shards > directory::shards_max) throw std::invalid_argument("init: a shard count of zero or past the bound");
  // The count, written where none is; one already there is taken when it is
  // this run's, and refused otherwise.
  auto held = names;
  held->set_shards(directory::Shards{shards}, deadline, executor,
                   [names = std::move(names), shards, deadline, executor, done = std::move(done)](directory::Written written) {
                     if (written.done()) return done(made(shards, false));
                     if (written.outcome != directory::Written::Outcome::conflict)
                       return done(failed(shards, "the shard count could not be written: " + written.why));
                     names->shards(deadline, executor, [shards, done](directory::Found<directory::Shards> found) {
                       if (!found.finished) return done(failed(shards, "the shard count could not be read: " + found.why));
                       if (!found.value) return done(failed(shards, "the shard count's register is set yet reads as nothing"));
                       if (found.value->count != shards)
                         return done(failed(shards, "this cluster was made with " + std::to_string(found.value->count) +
                                                        " shards, fixed since; init.shards is " + std::to_string(shards)));
                       done(made(shards, true));
                     });
                   });
}

}  // namespace ilmarinen::node
