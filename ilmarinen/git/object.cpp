//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/git/object.h"

#include <algorithm>
#include <limits>

#include "dannan/encoding/base.h"
#include "dannan/identity/crypto.h"
#include "ilmarinen/git/object_id.h"

namespace ilmarinen::git {

std::string_view format_name(ObjectFormat format) noexcept { return format == ObjectFormat::sha1 ? "sha1" : "sha256"; }

std::optional<ObjectFormat> parse_format_name(std::string_view name) noexcept {
  if (name == "sha1") return ObjectFormat::sha1;
  if (name == "sha256") return ObjectFormat::sha256;
  return std::nullopt;
}

ObjectId ObjectId::null(ObjectFormat format) noexcept { return ObjectId(format); }

std::optional<ObjectId> ObjectId::from_raw(ObjectFormat format, std::span<const uint8_t> raw) noexcept {
  if (raw.size() != raw_size(format)) return std::nullopt;
  ObjectId id(format);
  std::copy(raw.begin(), raw.end(), id._bytes.begin());
  return id;
}

std::optional<ObjectId> ObjectId::from_hex(ObjectFormat format, std::string_view hex) noexcept {
  if (hex.size() != hex_size(format)) return std::nullopt;
  // Lower case only: git writes no other, and unhex would take either.
  for (const char c : hex) {
    if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return std::nullopt;
  }
  const auto raw = dannan::encoding::unhex(hex);
  if (!raw) return std::nullopt;
  return from_raw(format, *raw);
}

std::string ObjectId::hex() const { return dannan::encoding::hex(raw()); }

bool ObjectId::is_null() const noexcept {
  const auto bytes = raw();
  return std::all_of(bytes.begin(), bytes.end(), [](uint8_t b) { return b == 0; });
}

std::string_view type_name(ObjectType type) noexcept {
  switch (type) {
    case ObjectType::commit:
      return "commit";
    case ObjectType::tree:
      return "tree";
    case ObjectType::blob:
      return "blob";
    case ObjectType::tag:
      return "tag";
  }
  return {};
}

std::optional<ObjectType> parse_type_name(std::string_view name) noexcept {
  for (const auto type : {ObjectType::commit, ObjectType::tree, ObjectType::blob, ObjectType::tag}) {
    if (type_name(type) == name) return type;
  }
  return std::nullopt;
}

ObjectHeader parse_header(std::span<const uint8_t> bytes) {
  const auto* begin = reinterpret_cast<const char*>(bytes.data());
  const std::string_view text(begin, bytes.size());
  const auto space = text.find(' ');
  // The longest type name is six characters: a header with no space soon is not one.
  if (space == std::string_view::npos || space > 6) throw MalformedObject("object header: no type");
  const auto type = parse_type_name(text.substr(0, space));
  if (!type) throw MalformedObject("object header: unknown type");

  size_t at = space + 1;
  if (at >= text.size() || text[at] < '0' || text[at] > '9') throw MalformedObject("object header: no size");
  // git's own rule: a size that begins with 0 is 0, and must end there.
  if (text[at] == '0' && at + 1 < text.size() && text[at + 1] != '\0') throw MalformedObject("object header: size with a leading zero");
  constexpr uint64_t limit = uint64_t{1} << 63;
  uint64_t size = 0;
  while (at < text.size() && text[at] >= '0' && text[at] <= '9') {
    const uint64_t digit = static_cast<uint64_t>(text[at] - '0');
    if (size > (limit - digit) / 10) throw MalformedObject("object header: size past 2^63");
    size = size * 10 + digit;
    ++at;
  }
  if (at >= text.size() || text[at] != '\0') throw MalformedObject("object header: no NUL after the size");
  return {*type, size, at + 1};
}

std::string encode_header(ObjectType type, uint64_t size) {
  std::string out(type_name(type));
  out += ' ';
  out += std::to_string(size);
  out += '\0';
  return out;
}

ObjectId object_id(ObjectFormat format, ObjectType type, std::span<const uint8_t> content) {
  const auto header = encode_header(type, content.size());
  const std::span<const uint8_t> head(reinterpret_cast<const uint8_t*>(header.data()), header.size());
  if (format == ObjectFormat::sha256) {
    dannan::identity::Sha256Hasher hasher;
    hasher.update(head);
    hasher.update(content);
    return *ObjectId::from_raw(format, hasher.finish().bytes);
  }
  // Until Dannan's incremental Sha1Hasher lands, SHA-1 is one span: the
  // header and content joined. Bounded by the content the caller holds.
  std::vector<uint8_t> joined;
  joined.reserve(head.size() + content.size());
  joined.insert(joined.end(), head.begin(), head.end());
  joined.insert(joined.end(), content.begin(), content.end());
  return *ObjectId::from_raw(format, dannan::identity::sha1(joined));
}

}  // namespace ilmarinen::git
