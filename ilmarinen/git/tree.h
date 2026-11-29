//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// A tree object's content: entries of "<octal mode> <name>\0<raw id>", one
// after another (gitformat-loose; git's tree-walk.c). parse_tree takes what
// git itself can read and throws MalformedObject for what it cannot.
// check_tree reports what git's fsck reports of a tree it can read, with
// git's message ids and default severities: an unsorted tree, duplicate
// names, odd modes, and the names that would write into a checkout's .git
// (CVE-2014-9390), on case-insensitive, NTFS and HFS+ file systems alike.

#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include "ilmarinen/git/object.h"

namespace ilmarinen::git {

// The modes git writes.
inline constexpr uint32_t mode_tree = 040000;
inline constexpr uint32_t mode_file = 0100644;
inline constexpr uint32_t mode_executable = 0100755;
inline constexpr uint32_t mode_symlink = 0120000;
inline constexpr uint32_t mode_gitlink = 0160000;

struct TreeEntry {
  uint32_t mode;
  std::string name;
  ObjectId id;
  // The mode was written with a leading zero ("040000"); fsck's zeroPaddedFilemode.
  bool zero_padded = false;

  bool is_tree() const noexcept { return (mode & 0170000) == mode_tree; }
};

// Throws MalformedObject for a mode that is not octal or is empty, an entry
// with no space after its mode, no NUL after its name, or fewer bytes left than
// an id of `format`.
std::vector<TreeEntry> parse_tree(ObjectFormat format, std::span<const uint8_t> content);

// git's fsck of a parsed tree: treeNotSorted, duplicateEntries, badFilemode,
// zeroPaddedFilemode, emptyName, fullPathname, hasDot, hasDotdot, hasDotgit,
// nullSha1, gitmodulesSymlink (a .gitmodules that is a symlink) and
// gitmodulesBlob (one that is a tree). Each at most once, in that order.
std::vector<Finding> check_tree(const std::vector<TreeEntry>& entries);

// Whether a name is .gitmodules on some file system git supports: any case,
// NTFS's trailing dots, spaces and stream suffix, its short names "gitmod~1"
// to "gitmod~4" and the hashed "gi7eba~N", and HFS+'s ignorable code points.
bool is_dotgitmodules(std::string_view name) noexcept;

// The blobs of a tree that git's fsck parses as .gitmodules
// (git/gitmodules.h): every file at a .gitmodules name.
std::vector<ObjectId> gitmodules_blobs(const std::vector<TreeEntry>& entries);

// Whether a path component would name the repository directory on some file
// system git supports: ".git" in any case, NTFS's trailing dots and spaces and
// its short name "git~1", and HFS+'s ignorable code points inside it.
bool is_dotgit(std::string_view name) noexcept;

}  // namespace ilmarinen::git
