//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/repo/census_cursor.h"

#include <algorithm>
#include <vector>

#include "dannan/encoding/base.h"

namespace ilmarinen::repo {

namespace {

using Stage = CensusCursor::Stage;

constexpr size_t hex_digits = 64;

char stage_letter(Stage stage) noexcept {
  switch (stage) {
    case Stage::multi_pack_index:
      return 'm';
    case Stage::reach_index:
      return 'r';
    case Stage::pack:
      return 'p';
    case Stage::lfs:
      return 'l';
  }
  return '?';
}

// Sixty-four lowercase hex digits as an id; none for any other text.
std::optional<dagda::store::ObjectId> id_of_hex(std::string_view text) {
  if (text.size() != hex_digits) return std::nullopt;
  for (const char c : text)
    if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return std::nullopt;
  const auto bytes = dannan::encoding::unhex(text);
  if (!bytes || bytes->size() != dagda::store::ObjectId{}.bytes.size()) return std::nullopt;
  dagda::store::ObjectId out{};
  std::copy(bytes->begin(), bytes->end(), out.bytes.begin());
  return out;
}

// A decimal with no sign, space or leading zero, within 64 bits.
std::optional<uint64_t> decimal(std::string_view text) {
  if (text.empty() || text.size() > 20 || (text.size() > 1 && text.front() == '0')) return std::nullopt;
  uint64_t out = 0;
  for (const char c : text) {
    if (c < '0' || c > '9') return std::nullopt;
    const auto digit = static_cast<uint64_t>(c - '0');
    if (out > (UINT64_MAX - digit) / 10) return std::nullopt;
    out = out * 10 + digit;
  }
  return out;
}

}  // namespace

std::string to_string(const CensusCursor& cursor) {
  std::string out = "1.";
  out += stage_letter(cursor.stage);
  out += '.';
  out += cursor.source;
  out += '.';
  if (cursor.identity != dagda::store::ObjectId{}) out += dagda::store::to_string(cursor.identity);
  out += '.';
  out += std::to_string(cursor.offset);
  return out;
}

std::optional<CensusCursor> parse_census_cursor(std::string_view text) {
  if (text.size() > census_cursor_max) return std::nullopt;
  std::vector<std::string_view> fields;
  for (size_t from = 0;;) {
    const auto dot = text.find('.', from);
    fields.push_back(text.substr(from, dot == std::string_view::npos ? std::string_view::npos : dot - from));
    if (dot == std::string_view::npos) break;
    from = dot + 1;
    if (fields.size() == 5) return std::nullopt;
  }
  if (fields.size() != 5 || fields[0] != "1" || fields[1].size() != 1) return std::nullopt;
  CensusCursor out;
  switch (fields[1][0]) {
    case 'm':
      out.stage = Stage::multi_pack_index;
      break;
    case 'r':
      out.stage = Stage::reach_index;
      break;
    case 'p':
      out.stage = Stage::pack;
      break;
    case 'l':
      out.stage = Stage::lfs;
      break;
    default:
      return std::nullopt;
  }
  if (!fields[2].empty()) {
    if (!id_of_hex(fields[2])) return std::nullopt;
    out.source = std::string(fields[2]);
  }
  if (!fields[3].empty()) {
    const auto identity = id_of_hex(fields[3]);
    if (!identity || *identity == dagda::store::ObjectId{}) return std::nullopt;
    out.identity = *identity;
  }
  const auto offset = decimal(fields[4]);
  if (!offset) return std::nullopt;
  out.offset = *offset;
  const bool source = !out.source.empty(), identity = out.identity != dagda::store::ObjectId{};
  switch (out.stage) {
    case Stage::multi_pack_index:
    case Stage::reach_index:
      if (source || out.offset != 0) return std::nullopt;
      break;
    case Stage::pack:
      if (identity || (!source && out.offset != 0)) return std::nullopt;
      break;
    case Stage::lfs:
      if (!source && (identity || out.offset != 0)) return std::nullopt;
      if (source && !identity && out.offset != 0) return std::nullopt;
      break;
  }
  return out;
}

}  // namespace ilmarinen::repo
