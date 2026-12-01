//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// Commit and tag objects: header lines, a blank line, then the message
// (gitformat-loose; git's commit.c and tag.c). A header whose value runs
// over several lines continues each with a leading space, as gpgsig does.
//
// parse_commit and parse_tag read what a fetch or a walk needs, and throw
// MalformedObject only where git itself cannot read the object (no tree, a
// tree or parent id that is not hex of the format). check_commit and
// check_tag are git's fsck of the same bytes, by git's message ids and
// default severities, including each identity line's (fsck_ident in git's
// fsck.c).

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "ilmarinen/git/object.h"

namespace ilmarinen::git {

// "Name <email> <seconds> <+hhmm>", as git writes it. Kept as written: a
// signature covers the bytes, so nothing is rewritten.
struct Identity {
  std::string line;
};

struct Header {
  std::string key;
  // The value, its continuation lines joined with "\n" and their leading
  // space removed.
  std::string value;
};

struct Commit {
  ObjectId tree;
  std::vector<ObjectId> parents;
  std::optional<Identity> author;
  std::optional<Identity> committer;
  // Every header after the committer, in order (encoding, gpgsig, mergetag, ...).
  std::vector<Header> extra;
  std::string message;
};

struct Tag {
  ObjectId object;
  ObjectType type;
  std::string name;
  std::optional<Identity> tagger;
  std::vector<Header> extra;
  std::string message;
};

Commit parse_commit(ObjectFormat format, std::span<const uint8_t> content);

// The committer line's seconds, as git's parse_commit_date reads them: the
// digits after the first '>', zero when there are none or too many.
int64_t committer_date(const Commit& commit) noexcept;
Tag parse_tag(ObjectFormat format, std::span<const uint8_t> content);

// git's fsck of a commit's bytes: nulInHeader, unterminatedHeader,
// missingTree, badTreeSha1, badParentSha1, missingAuthor, multipleAuthors,
// missingCommitter, and the identity checks of each identity line.
std::vector<Finding> check_commit(ObjectFormat format, std::span<const uint8_t> content);
// git's fsck of a tag's bytes: nulInHeader, unterminatedHeader,
// missingObject, badObjectSha1, missingTypeEntry, badType, missingTagEntry,
// badTagName, missingTaggerEntry, and the tagger's identity checks.
std::vector<Finding> check_tag(ObjectFormat format, std::span<const uint8_t> content);

// git's fsck of one identity value (after "author "), its line's newline
// included: missingNameBeforeEmail, badName, missingEmail,
// missingSpaceBeforeEmail, badEmail, missingSpaceBeforeDate, zeroPaddedDate,
// badDateOverflow, badDate, badTimezone. The first found, or nothing.
std::optional<Finding> check_identity(std::string_view value_and_newline);

}  // namespace ilmarinen::git
