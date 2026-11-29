//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// A git object's id, in either of git's object formats: SHA-1 (20 bytes) or
// SHA-256 (32 bytes). A repository's format is fixed when it is made
// (TODO/2026-11-29-design.md, section 4.2), so every id carries its format and
// two ids of different formats are never equal. Text form is lower-case hex,
// as git writes it on the wire and in objects; parsing refuses upper case,
// since git never sends it and one value should have one spelling.

#include <array>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace ilmarinen::git {

enum class ObjectFormat : uint8_t { sha1, sha256 };

// The raw length of an id: 20 or 32.
constexpr size_t raw_size(ObjectFormat format) noexcept { return format == ObjectFormat::sha1 ? 20 : 32; }
// The hex length of an id: 40 or 64.
constexpr size_t hex_size(ObjectFormat format) noexcept { return raw_size(format) * 2; }
// "sha1" or "sha256", as git's `object-format` capability names them.
std::string_view format_name(ObjectFormat format) noexcept;
// The format a capability names; nothing for any other name.
std::optional<ObjectFormat> parse_format_name(std::string_view name) noexcept;

class ObjectId {
 public:
  // The null id of a format: all zero bytes, git's "no object" in ref updates.
  static ObjectId null(ObjectFormat format) noexcept;
  // From raw bytes; nothing unless there are exactly raw_size(format) of them.
  static std::optional<ObjectId> from_raw(ObjectFormat format, std::span<const uint8_t> raw) noexcept;
  // From lower-case hex of exactly hex_size(format) characters; nothing otherwise.
  static std::optional<ObjectId> from_hex(ObjectFormat format, std::string_view hex) noexcept;

  ObjectFormat format() const noexcept { return _format; }
  std::span<const uint8_t> raw() const noexcept { return {_bytes.data(), raw_size(_format)}; }
  std::string hex() const;
  bool is_null() const noexcept;

  friend bool operator==(const ObjectId&, const ObjectId&) = default;
  friend auto operator<=>(const ObjectId&, const ObjectId&) = default;

 private:
  ObjectId(ObjectFormat format) noexcept : _format(format) {}

  ObjectFormat _format;
  // Zero past raw_size(_format), so the defaulted comparisons are exact.
  std::array<uint8_t, 32> _bytes{};
};

}  // namespace ilmarinen::git
