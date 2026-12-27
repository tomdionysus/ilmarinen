//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/node/init.h"

#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>

#include "ilmarinen/auth/token.h"
#include "ilmarinen/directory/directory.h"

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

void check(uint32_t shards, const Administrator& admin) {
  if (shards == 0 || shards > directory::shards_max) throw std::invalid_argument("init: a shard count of zero or past the bound");
  if (!directory::valid_owner_name(admin.name)) throw std::invalid_argument("init: an administrator's name GitHub would refuse");
}

// Why init goes no further after the act's answer; nothing when it does.
std::optional<std::string> refusal(const FoundAnswer& answer) {
  switch (answer.outcome) {
    case FoundAnswer::Outcome::founded:
      return std::nullopt;
    case FoundAnswer::Outcome::already_founded:
      if (answer.peer.empty()) return std::nullopt;
      return "the node " + answer.peer + " is in a cluster already; start this node to join it, and do not run init here";
    case FoundAnswer::Outcome::joined:
      return "this node has joined a cluster it did not found, or is joining it; nothing was made, and init is not run here";
    case FoundAnswer::Outcome::holds_stores:
      return "this node holds stores from before; init makes a new cluster only, and nothing was changed: " + answer.why;
    case FoundAnswer::Outcome::unfinished:
      return "the cluster could not be founded: " + answer.why;
  }
  return "the act of founding gave an answer init does not know";
}

// The administrator `admin.name`: made with its token where the name is free,
// taken where an administrator holds it.
void make_admin(Names names, Initialised counted, Administrator admin, Deadline deadline, boost::asio::any_io_executor executor, Done done) {
  counted.admin = admin.name;
  auto held = names;
  held->owner(admin.name, deadline, executor,
              [names = std::move(names), counted = std::move(counted), admin, deadline, executor,
               done = std::move(done)](directory::Found<directory::Owner> holder) mutable {
                if (!holder.finished) return done(failed(counted.shards, "the administrator's name could not be read: " + holder.why));
                if (holder.value) {
                  if (holder.value->kind != directory::OwnerKind::user)
                    return done(failed(counted.shards, "the name " + admin.name + " is held by an organisation, not an administrator"));
                  directory::UserId id;
                  id.bytes = holder.value->id;
                  auto again = names;
                  again->user(id, deadline, executor,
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
                directory::User user;
                user.id = directory::UserId::random();
                user.name = admin.name;
                user.admin = true;
                user.created_ns = admin.now_ns;
                auto made = std::make_shared<auth::MadeToken>(auth::make_token(user.id, "init", {std::string(auth::scope_admin)}, std::nullopt, admin.now_ns));
                names->create_user(user, made->record, deadline, executor,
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
  check(shards, admin);
  // The count, written where none is; one already there is taken when it is
  // this run's, and refused otherwise.
  auto held = names;
  held->set_shards(
      directory::Shards{shards}, deadline, executor,
      [names = std::move(names), shards, admin = std::move(admin), deadline, executor, done = std::move(done)](directory::Written written) mutable {
        Initialised counted;
        counted.shards = shards;
        if (written.done()) return make_admin(std::move(names), std::move(counted), std::move(admin), deadline, executor, std::move(done));
        if (written.outcome != directory::Written::Outcome::conflict) return done(failed(shards, "the shard count could not be written: " + written.why));
        auto again = names;
        again->shards(deadline, executor,
                      [names = std::move(names), counted = std::move(counted), admin = std::move(admin), deadline, executor,
                       done = std::move(done)](directory::Found<directory::Shards> found) mutable {
                        const auto count = counted.shards;
                        if (!found.finished) return done(failed(count, "the shard count could not be read: " + found.why));
                        if (!found.value) return done(failed(count, "the shard count's register is set yet reads as nothing"));
                        if (found.value->count != count)
                          return done(failed(count, "this cluster was made with " + std::to_string(found.value->count) +
                                                        " shards, fixed since; init.shards is " + std::to_string(count)));
                        counted.counted_before = true;
                        make_admin(std::move(names), std::move(counted), std::move(admin), deadline, executor, std::move(done));
                      });
      });
}

void make_cluster(FoundAct& act, OpenNames open, uint32_t shards, Administrator admin, Deadline deadline, boost::asio::any_io_executor executor, Done done) {
  check(shards, admin);
  act.found(
      deadline, executor, [open = std::move(open), shards, admin = std::move(admin), deadline, executor, done = std::move(done)](FoundAnswer answer) mutable {
        if (auto why = refusal(answer)) return done(failed(shards, std::move(*why)));
        const bool before = answer.outcome == FoundAnswer::Outcome::already_founded;
        auto finish = [before, done = std::move(done)](Initialised made) {
          made.founded_before = before;
          done(std::move(made));
        };
        open(deadline, executor, [shards, admin = std::move(admin), deadline, executor, finish = std::move(finish)](Names names, std::string why) mutable {
          if (!names) return finish(failed(shards, "the directory did not open: " + why));
          initialise(std::move(names), shards, std::move(admin), deadline, executor, std::move(finish));
        });
      });
}

}  // namespace ilmarinen::node
