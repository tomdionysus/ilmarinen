//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// Where a copy census page starts (repo/copy_census.h, Tom's cursor pages of
// 2027-01-01), as the forge writes it in `next` and reads it in `after`. It
// stands alone so that a reader of a census, the command line among them,
// checks a cursor as the forge does without the census's store.

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include "dagda/store/object_id.h"

namespace ilmarinen::repo {

// Where a census page starts, version 1. The walk's order: the multi-pack
// index's candidates and then the reachability index's, each by id; each
// present pack by id, its index and then its pieces; each Git LFS object
// by oid, each live candidate by its identity, its pieces and then a
// manifest's data pieces.
struct CensusCursor {
  enum class Stage : uint8_t { multi_pack_index, reach_index, pack, lfs };
  Stage stage = Stage::multi_pack_index;
  // The pack's id or the LFS object's oid, as sixty-four lowercase hex
  // digits; empty for the two indexes, and for a pack or LFS stage from its
  // first source.
  std::string source;
  // For an index, the first candidate not done; for an LFS object, the
  // candidate the offset counts in (identity_of); zero, which is none, for
  // a pack, which its id makes immutable, and at a stage's start.
  dagda::store::ObjectId identity{};
  // The source's objects done: for a pack, its index and then its pieces;
  // for an LFS candidate, its pieces and then its data pieces. Zero for an
  // index.
  uint64_t offset = 0;
  friend bool operator==(const CensusCursor&, const CensusCursor&) = default;
};
// The longest cursor text; a longer one is refused unread.
inline constexpr size_t census_cursor_max = 160;
// "1.<m|r|p|l>.<source>.<identity>.<offset>": an empty source or identity
// is none, the offset is decimal with no leading zero, and at a stage's
// start (no source, or an index with no identity) it is 0.
std::string to_string(const CensusCursor& cursor);
// The cursor `text` names in its one canonical form; none for any other
// text, a longer one than census_cursor_max among them. A parser of outside
// bytes: it reads at most census_cursor_max of them.
std::optional<CensusCursor> parse_census_cursor(std::string_view text);

}  // namespace ilmarinen::repo
