//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/access/access.h"

#include <algorithm>
#include <boost/asio/post.hpp>
#include <utility>

#include "ilmarinen/limit/call_limit.h"

namespace ilmarinen::access {

namespace {

void raise(std::optional<AccessLevel>& level, AccessLevel to) {
  if (!level || *level < to) level = to;
}

}  // namespace

std::optional<AccessLevel> level(const Facts& facts) {
  std::optional<AccessLevel> out;
  if (facts.user && facts.scope) {
    const auto& user = *facts.user;
    const auto& owner = facts.repo->owner;
    if (user.admin) raise(out, AccessLevel::admin);
    if (owner.kind == directory::OwnerKind::user && owner.id == user.id.bytes) raise(out, AccessLevel::admin);
    if (owner.kind == directory::OwnerKind::org && facts.membership)
      raise(out, facts.membership->role == directory::OrgRole::owner ? AccessLevel::admin : AccessLevel::read);
    if (facts.grant) raise(out, facts.grant->level);
    if (out && *out > *facts.scope) out = facts.scope;
  }
  // What anyone may, a token of no scope included.
  if (facts.repo->visibility == directory::Visibility::public_) raise(out, AccessLevel::read);
  return out;
}

namespace {

// One resolution's state, through its reads: the repository, its access for
// the user, then, for an organisation's repository, the membership.
struct Resolving {
  std::shared_ptr<const directory::Directory> directory;
  std::optional<directory::User> user;
  std::optional<AccessLevel> scope;
  limit::CallLimit ends;
  boost::asio::any_io_executor executor;
  std::function<void(Resolved)> done;
  Resolved out;
  std::optional<directory::Access> grant;

  void fail(std::string why) {
    Resolved failed;
    failed.why = std::move(why);
    done(std::move(failed));
  }
  void decide(std::optional<directory::Member> membership) {
    out.level = level({&out.repo->record, user ? &*user : nullptr, grant, std::move(membership), user ? scope : std::nullopt});
    done(std::move(out));
  }
};

// The rest, once the repository is read.
void from_repo(const std::shared_ptr<Resolving>& state, directory::Found<directory::Entry<directory::Repo>> found) {
  if (!found.finished) return state->fail("the repository could not be read: " + found.why);
  state->out.finished = true;
  if (!found.value) return state->done(std::move(state->out));
  state->out.repo = std::move(found.value);
  if (!state->user) return state->decide(std::nullopt);
  const auto& record = state->out.repo->record;
  const auto left = state->ends.left();
  if (!left) return state->fail("the repository's access could not be read: past its deadline");
  state->directory->access(record.id, state->user->id, *left, state->executor, [state](directory::Found<directory::Access> given) {
    if (!given.finished) return state->fail("the repository's access could not be read: " + given.why);
    state->grant = given.value;
    const auto& held = state->out.repo->record;
    if (held.owner.kind != directory::OwnerKind::org) return state->decide(std::nullopt);
    directory::OrgId org;
    org.bytes = held.owner.id;
    const auto rest = state->ends.left();
    if (!rest) return state->fail("the organisation's membership could not be read: past its deadline");
    state->directory->member(org, state->user->id, *rest, state->executor, [state](directory::Found<directory::Member> member) {
      if (!member.finished) return state->fail("the organisation's membership could not be read: " + member.why);
      state->decide(member.value);
    });
  });
}

}  // namespace

void resolve(std::shared_ptr<const directory::Directory> directory, std::string owner, std::string name, std::optional<directory::User> user,
             std::optional<AccessLevel> scope, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, std::function<void(Resolved)> done) {
  auto state = std::make_shared<Resolving>(
      Resolving{directory, std::move(user), scope, limit::CallLimit(directory->time(), deadline), executor, std::move(done), {}, {}});
  const auto left = state->ends.left();
  if (!left) return boost::asio::post(executor, [state] { state->fail("the repository could not be read: past its deadline"); });
  directory->repo_at_path(owner, name, *left, executor,
                          [state](directory::Found<directory::Entry<directory::Repo>> found) { from_repo(state, std::move(found)); });
}

void resolve(std::shared_ptr<const directory::Directory> directory, const directory::RepoId& repo, std::optional<directory::User> user,
             std::optional<AccessLevel> scope, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, std::function<void(Resolved)> done) {
  auto state = std::make_shared<Resolving>(
      Resolving{directory, std::move(user), scope, limit::CallLimit(directory->time(), deadline), executor, std::move(done), {}, {}});
  const auto left = state->ends.left();
  if (!left) return boost::asio::post(executor, [state] { state->fail("the repository could not be read: past its deadline"); });
  directory->repo(repo, *left, executor, [state](directory::Found<directory::Entry<directory::Repo>> found) { from_repo(state, std::move(found)); });
}

}  // namespace ilmarinen::access
