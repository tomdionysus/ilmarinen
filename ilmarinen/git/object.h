//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// A git object as git stores and hashes it: a header "<type> <size>\0" and
// the content, the id being the object format's hash of both
// (gitformat-loose, "Loose objects"). Every function here is pure and
// bounded by its input; a malformed object throws MalformedObject, never
// anything undocumented.
//
// What git's fsck says of an object it can parse is a Finding, named by git's
// own message id and carrying git's default severity (git-fsck(1), "FSCK
// MESSAGES"), so a push check can refuse exactly what git would and an
// operator reads the names git uses.

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "ilmarinen/git/object_id.h"

namespace ilmarinen::git {

// The four object types, numbered as a pack numbers them.
enum class ObjectType : uint8_t { commit = 1, tree = 2, blob = 3, tag = 4 };

// "commit", "tree", "blob" or "tag".
std::string_view type_name(ObjectType type) noexcept;
// The type a name spells; nothing for any other name.
std::optional<ObjectType> parse_type_name(std::string_view name) noexcept;

// Bytes that are not the object they claim to be. The message names what is
// wrong and where, never the content.
class MalformedObject : public std::runtime_error {
 public:
  using std::runtime_error::runtime_error;
};

struct ObjectHeader {
  ObjectType type;
  uint64_t size;
  // Bytes the header takes, its NUL included: the content starts here.
  size_t length;
};

// "<type> <decimal size>\0", as git writes it. Throws MalformedObject for an
// unknown type, a size with a leading zero or past 2^63, or no NUL.
ObjectHeader parse_header(std::span<const uint8_t> bytes);
std::string encode_header(ObjectType type, uint64_t size);

// The id of an object of `type` with `content`, in `format`.
ObjectId object_id(ObjectFormat format, ObjectType type, std::span<const uint8_t> content);

enum class Severity : uint8_t { info, warn, error };

struct Finding {
  // git's message id: "treeNotSorted", "badTimezone", ...
  std::string id;
  Severity severity;

  friend bool operator==(const Finding&, const Finding&) = default;
};

}  // namespace ilmarinen::git
