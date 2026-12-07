//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/ssh/public_key.h"

#include <algorithm>

#include "dannan/encoding/base.h"
#include "dannan/identity/crypto.h"

namespace ilmarinen::ssh {
namespace {

constexpr std::string_view ed25519_name = "ssh-ed25519";
constexpr std::string_view p256_name = "ecdsa-sha2-nistp256";
constexpr std::string_view p256_curve = "nistp256";
constexpr size_t ed25519_key_bytes = 32;
// SEC 1 section 2.3.3: 0x04, then x and y of 32 bytes each.
constexpr size_t p256_point_bytes = 65;
constexpr std::string_view fingerprint_prefix = "SHA256:";
// 32 bytes in base64 without its one '='.
constexpr size_t fingerprint_symbols = 43;

[[noreturn]] void refuse(const char* why) { throw KeyRefused(std::string("ssh key refused: ") + why); }

bool control(char c) noexcept {
  const auto byte = static_cast<unsigned char>(c);
  return byte < 0x20 || byte == 0x7f;
}

// SSH's wire form (RFC 4251 section 5): strings each a 32-bit big-endian
// length and its bytes, read with every length checked against what is left.
class BlobReader {
 public:
  explicit BlobReader(std::span<const uint8_t> blob) : _rest(blob) {}

  std::span<const uint8_t> string() {
    if (_rest.size() < 4) refuse("a key blob cut short");
    const size_t size = (size_t{_rest[0]} << 24) | (size_t{_rest[1]} << 16) | (size_t{_rest[2]} << 8) | size_t{_rest[3]};
    _rest = _rest.subspan(4);
    if (size > _rest.size()) refuse("a key blob cut short");
    const auto out = _rest.first(size);
    _rest = _rest.subspan(size);
    return out;
  }

  bool text_is(std::string_view expected) {
    const auto got = string();
    return std::equal(got.begin(), got.end(), expected.begin(), expected.end(), [](uint8_t a, char b) { return a == static_cast<uint8_t>(b); });
  }

  void finish() const {
    if (!_rest.empty()) refuse("a key blob with bytes past its fields");
  }

 private:
  std::span<const uint8_t> _rest;
};

void check_blob(KeyType type, std::span<const uint8_t> blob) {
  BlobReader reader(blob);
  if (!reader.text_is(key_type_name(type))) refuse("a key blob of another type than the one named");
  if (type == KeyType::ed25519) {
    if (reader.string().size() != ed25519_key_bytes) refuse("an ssh-ed25519 key not of 32 bytes");
  } else {
    if (!reader.text_is(p256_curve)) refuse("an ecdsa-sha2-nistp256 key on another curve");
    const auto point = reader.string();
    if (point.size() != p256_point_bytes || point[0] != 0x04) refuse("an ecdsa-sha2-nistp256 point not uncompressed");
  }
  reader.finish();
}

}  // namespace

std::string_view key_type_name(KeyType type) noexcept { return type == KeyType::ed25519 ? ed25519_name : p256_name; }

PublicKey parse_key(std::string_view type, std::string_view base64, KeyLimits limits) {
  PublicKey key;
  if (type == ed25519_name) {
    key.type = KeyType::ed25519;
  } else if (type == p256_name) {
    key.type = KeyType::ecdsa_p256;
  } else {
    refuse("a key type other than ssh-ed25519 or ecdsa-sha2-nistp256");
  }
  if (base64.size() > limits.max_bytes) refuse("a key longer than the limit");
  auto blob = dannan::encoding::base64_decode<std::vector<uint8_t>>(base64, dannan::encoding::Strictness::canonical);
  if (!blob || blob->empty()) refuse("a key that is not canonical base64");
  check_blob(key.type, *blob);
  key.blob = std::move(*blob);
  return key;
}

PublicKey parse_key_line(std::string_view line, KeyLimits limits) {
  if (line.ends_with("\r\n")) {
    line.remove_suffix(2);
  } else if (line.ends_with('\n')) {
    line.remove_suffix(1);
  }
  if (line.size() > limits.max_bytes) refuse("a key line longer than the limit");
  if (std::any_of(line.begin(), line.end(), control)) refuse("a key line with a control byte");
  const auto type_end = line.find(' ');
  if (type_end == std::string_view::npos) refuse("a key line with no key");
  const auto rest = line.substr(type_end + 1);
  const auto base64_end = rest.find(' ');
  const auto base64 = rest.substr(0, base64_end);
  const auto comment = base64_end == std::string_view::npos ? std::string_view() : rest.substr(base64_end + 1);
  if (comment.size() > limits.max_comment) refuse("a key comment longer than the limit");
  auto key = parse_key(line.substr(0, type_end), base64, limits);
  key.comment = std::string(comment);
  return key;
}

Fingerprint fingerprint_of(std::span<const uint8_t> blob) { return dannan::identity::sha256(blob).bytes; }

std::string fingerprint_text(const Fingerprint& fingerprint) {
  auto text = dannan::encoding::base64(fingerprint);
  while (!text.empty() && text.back() == '=') text.pop_back();
  return std::string(fingerprint_prefix) + text;
}

std::optional<Fingerprint> parse_fingerprint_text(std::string_view text) {
  if (!text.starts_with(fingerprint_prefix)) return std::nullopt;
  text.remove_prefix(fingerprint_prefix.size());
  if (text.size() != fingerprint_symbols) return std::nullopt;
  const auto bytes = dannan::encoding::base64_decode<std::vector<uint8_t>>(std::string(text) + "=", dannan::encoding::Strictness::canonical);
  if (!bytes || bytes->size() != Fingerprint().size()) return std::nullopt;
  Fingerprint out;
  std::copy(bytes->begin(), bytes->end(), out.begin());
  return out;
}

std::string key_line(KeyType type, std::span<const uint8_t> blob) { return std::string(key_type_name(type)) + " " + dannan::encoding::base64(blob); }

}  // namespace ilmarinen::ssh
