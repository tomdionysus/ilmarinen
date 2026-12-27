//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/node/init.h"

#include <boost/asio/post.hpp>
#include <memory>
#include <stdexcept>
#include <utility>

#include "ilmarinen/auth/token.h"
#include "ilmarinen/directory/directory.h"
#include "ilmarinen/limit/call_limit.h"

namespace ilmarinen::node {
namespace {

using Done = std::function<void(Initialised)>;
using Names = std::shared_ptr<const directory::Directory>;
using Deadline = std::chrono::milliseconds;

Initialised failed(uint32_t shards, std::string why) {
  Initialised out;
  out.shards = shards;
  out.why = std::move(why);
  return out;
}

// The administrator `admin.name`: made with its token where the name is free,
// taken where an administrator holds it.
void make_admin(Names names, Initialised counted, Administrator admin, limit::CallLimit limit, boost::asio::any_io_executor executor, Done done) {
  counted.admin = admin.name;
  const auto left = limit.left();
  if (!left) return done(failed(counted.shards, "the administrator's name could not be read: past its deadline"));
  auto held = names;
  held->owner(admin.name, *left, executor,
              [names = std::move(names), counted = std::move(counted), admin, limit, executor,
               done = std::move(done)](directory::Found<directory::Owner> holder) mutable {
                if (!holder.finished) return done(failed(counted.shards, "the administrator's name could not be read: " + holder.why));
                if (holder.value) {
                  if (holder.value->kind != directory::OwnerKind::user)
                    return done(failed(counted.shards, "the name " + admin.name + " is held by an organisation, not an administrator"));
                  directory::UserId id;
                  id.bytes = holder.value->id;
                  const auto rest = limit.left();
                  if (!rest) return done(failed(counted.shards, "the administrator could not be read: past its deadline"));
                  auto again = names;
                  again->user(id, *rest, executor,
                              [counted = std::move(counted), admin, done = std::move(done)](directory::Found<directory::Named<directory::User>> user) mutable {
                                if (!user.finished) return done(failed(counted.shards, "the administrator could not be read: " + user.why));
                                if (!user.value || !user.value->entry.record.admin)
                                  return done(failed(counted.shards, "the name " + admin.name + " is held by a user who is not an administrator"));
                                counted.finished = true;
                                counted.admin_before = true;
                                done(std::move(counted));
                              });
                  return;
                }
                const auto rest = limit.left();
                if (!rest) return done(failed(counted.shards, "the administrator could not be written: past its deadline"));
                directory::User user;
                user.id = directory::UserId::random();
                user.name = admin.name;
                user.admin = true;
                user.created_ns = admin.now_ns;
                auto made = std::make_shared<auth::MadeToken>(auth::make_token(user.id, "init", {std::string(auth::scope_admin)}, std::nullopt, admin.now_ns));
                names->create_user(user, made->record, *rest, executor,
                                   [counted = std::move(counted), admin, made, done = std::move(done)](directory::Written written) mutable {
                                     if (written.outcome == directory::Written::Outcome::conflict)
                                       return done(failed(counted.shards, "the name " + admin.name + " was taken while init ran; run it again"));
                                     if (!written.done()) return done(failed(counted.shards, "the administrator could not be written: " + written.why));
                                     counted.finished = true;
                                     counted.token = std::make_shared<const dannan::identity::Secret>(std::move(made->text));
                                     done(std::move(counted));
                                   });
              });
}

}  // namespace

void initialise(Names names, uint32_t shards, Administrator admin, Deadline deadline, boost::asio::any_io_executor executor, Done done) {
  if (shards == 0 || shards > directory::shards_max) throw std::invalid_argument("init: a shard count of zero or past the bound");
  if (!directory::valid_owner_name(admin.name)) throw std::invalid_argument("init: an administrator's name GitHub would refuse");
  // The count, written where none is; one already there is taken when it is
  // this run's, and refused otherwise.
  const limit::CallLimit limit(names->time(), deadline);
  const auto first = limit.left();
  if (!first)
    return boost::asio::post(executor, [shards, done = std::move(done)] { done(failed(shards, "the shard count could not be written: past its deadline")); });
  auto held = names;
  held->set_shards(directory::Shards{shards}, *first, executor,
                   [names = std::move(names), shards, admin = std::move(admin), limit, executor, done = std::move(done)](directory::Written written) mutable {
                     Initialised counted;
                     counted.shards = shards;
                     if (written.done()) return make_admin(std::move(names), std::move(counted), std::move(admin), limit, executor, std::move(done));
                     if (written.outcome != directory::Written::Outcome::conflict)
                       return done(failed(shards, "the shard count could not be written: " + written.why));
                     const auto left = limit.left();
                     if (!left) return done(failed(shards, "the shard count could not be read: past its deadline"));
                     auto again = names;
                     again->shards(*left, executor,
                                   [names = std::move(names), counted = std::move(counted), admin = std::move(admin), limit, executor,
                                    done = std::move(done)](directory::Found<directory::Shards> found) mutable {
                                     const auto count = counted.shards;
                                     if (!found.finished) return done(failed(count, "the shard count could not be read: " + found.why));
                                     if (!found.value) return done(failed(count, "the shard count's register is set yet reads as nothing"));
                                     if (found.value->count != count)
                                       return done(failed(count, "this cluster was made with " + std::to_string(found.value->count) +
                                                                     " shards, fixed since; init.shards is " + std::to_string(count)));
                                     counted.counted_before = true;
                                     make_admin(std::move(names), std::move(counted), std::move(admin), limit, executor, std::move(done));
                                   });
                   });
}

}  // namespace ilmarinen::node
