//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// The one decision every transport and the REST API make (design, section
// 3): what access a principal holds on a repository. The most of:
//
// - read, for anyone, anonymous included, on a public repository;
// - admin, for the cluster's administrators;
// - admin, for the user that owns the repository;
// - on a repository an organisation owns: admin for its owners, read for its
//   members;
// - the access the repository gives the user (`access/<repo>/<user>`).
//
// A token holds no more than its scopes allow (auth/token.h): what the user
// holds is capped at the token's, and a token of no repo scope holds only
// what anyone may.
//
// level() is pure. resolve() reads what it needs from the directory, at the
// path `/<owner>/<name>`, and completes on the caller's executor exactly
// once, never inline, by the deadline.

#include <boost/asio/any_io_executor.hpp>
#include <chrono>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

#include "ilmarinen/directory/directory.h"

namespace ilmarinen::access {

using directory::AccessLevel;

struct Facts {
  const directory::Repo* repo = nullptr;
  // None: anonymous.
  const directory::User* user = nullptr;
  // The repository's access for the user.
  std::optional<directory::Access> grant;
  // The user's membership of the organisation that owns the repository.
  std::optional<directory::Member> membership;
  // The token's cap; none with a user: only what anyone may.
  std::optional<AccessLevel> scope;
};

// The level held; none for no access.
std::optional<AccessLevel> level(const Facts& facts);

struct Resolved {
  bool finished = false;
  // None: no repository at that path.
  std::optional<directory::Entry<directory::Repo>> repo;
  std::optional<AccessLevel> level;
  std::string why;
};

// The repository at `/<owner>/<name>` and the level `user` (none: anonymous)
// holds on it, capped at `scope`.
void resolve(std::shared_ptr<const directory::Directory> directory, std::string owner, std::string name, std::optional<directory::User> user,
             std::optional<AccessLevel> scope, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, std::function<void(Resolved)> done);
// The same for the repository `repo`, by its id.
void resolve(std::shared_ptr<const directory::Directory> directory, const directory::RepoId& repo, std::optional<directory::User> user,
             std::optional<AccessLevel> scope, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, std::function<void(Resolved)> done);

}  // namespace ilmarinen::access
