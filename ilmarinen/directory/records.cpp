//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/directory/records.h"

#include <algorithm>
#include <string>

#include "dannan/encoding/base.h"
#include "dannan/identity/crypto.h"
#include "dannan/net/codec.h"
#include "ilmarinen/git/ref_name.h"

namespace ilmarinen::directory {
namespace {

using dannan::net::Reader;
using dannan::net::Writer;

constexpr uint8_t record_version = 1;

// Each record's kind, written after the version, so a register of one kind
// is never read as another.
enum class Kind : uint8_t {
  user = 1,
  org = 2,
  member = 3,
  repo = 4,
  access = 5,
  ssh_key = 6,
  token = 7,
  owner_name = 8,
  repo_name = 9,
  shards = 10,
  deleted_repo = 11,
  owned_entry = 12,
  owed_name = 13,
  administrator_grant = 14,
  name_claim = 15
};

bool alnum(char c) noexcept { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'); }

// A text a person reads, of at most `max` bytes; empty allowed.
bool text_ok(std::string_view text, size_t max) noexcept { return text.size() <= max && dannan::encoding::printable(text); }

void require(bool ok, const char* what) {
  if (!ok) throw std::invalid_argument(std::string("directory record: ") + what);
}

Writer start(Kind kind) {
  Writer writer;
  writer.u8(record_version);
  writer.u8(static_cast<uint8_t>(kind));
  return writer;
}

template <class Tag>
void write_id(Writer& writer, const dannan::identity::RandomId<Tag>& id) {
  writer.fixed(id.bytes);
}

void write_owner(Writer& writer, const Owner& owner) {
  require(owner.kind == OwnerKind::user || owner.kind == OwnerKind::org, "an owner of no kind");
  writer.u8(static_cast<uint8_t>(owner.kind));
  writer.fixed(owner.id);
}

void write_optional_i64(Writer& writer, const std::optional<int64_t>& value) {
  writer.u8(value ? 1 : 0);
  if (value) writer.i64(*value);
}

// Reads one record, refusing anything not exactly what encode makes.
class RecordReader {
 public:
  RecordReader(std::span<const uint8_t> bytes, Kind kind) : _reader(bytes) {
    call([&] {
      if (_reader.u8() != record_version) fail("a version other than 1");
      if (_reader.u8() != static_cast<uint8_t>(kind)) fail("a record of another kind");
    });
  }

  [[noreturn]] static void fail(const std::string& what) { throw MalformedRecord("directory record: " + what); }

  // Runs `read`, turning the codec's DecodeError into MalformedRecord.
  template <class Read>
  auto call(Read read) -> decltype(read()) {
    try {
      return read();
    } catch (const dannan::net::DecodeError& error) {
      fail(error.what());
    }
  }

  uint8_t u8() {
    return call([&] { return _reader.u8(); });
  }
  uint32_t u32() {
    return call([&] { return _reader.u32(); });
  }
  uint64_t u64() {
    return call([&] { return _reader.u64(); });
  }
  int64_t i64() {
    return call([&] { return _reader.i64(); });
  }
  bool flag() {
    const auto value = u8();
    if (value > 1) fail("a flag other than 0 or 1");
    return value == 1;
  }
  std::string string(size_t max) {
    return call([&] { return _reader.string(max); });
  }
  std::string text(size_t max) {
    auto value = string(max);
    if (!dannan::encoding::printable(value)) fail("text that is not printable UTF-8");
    return value;
  }
  Bytes bytes(size_t max) {
    return call([&] { return _reader.bytes(max); });
  }
  template <size_t N>
  std::array<uint8_t, N> fixed() {
    return call([&] { return _reader.fixed<N>(); });
  }
  template <class Id>
  Id id() {
    Id out;
    out.bytes = fixed<16>();
    return out;
  }
  template <class Enum>
  Enum enumerated(uint8_t low, uint8_t high) {
    const auto value = u8();
    if (value < low || value > high) fail("a value out of its range");
    return static_cast<Enum>(value);
  }
  Owner owner() {
    Owner out;
    out.kind = enumerated<OwnerKind>(1, 2);
    out.id = fixed<16>();
    return out;
  }
  std::optional<int64_t> optional_i64() {
    if (!flag()) return std::nullopt;
    return i64();
  }
  void finish() {
    call([&] { _reader.finish(); });
  }

 private:
  Reader _reader;
};

std::string ids_key(std::string_view kind, std::span<const uint8_t> first, std::span<const uint8_t> second = {}) {
  std::string key(kind);
  key += '/';
  key += dannan::encoding::hex(first);
  if (!second.empty()) {
    key += '/';
    key += dannan::encoding::hex(second);
  }
  return key;
}

}  // namespace

bool valid_owner_name(std::string_view name) noexcept {
  if (name.empty() || name.size() > owner_name_max || name.front() == '-' || name.back() == '-') return false;
  char previous = 0;
  for (const char c : name) {
    if (!alnum(c) && c != '-') return false;
    if (c == '-' && previous == '-') return false;
    previous = c;
  }
  return true;
}

bool valid_repo_name(std::string_view name) noexcept {
  if (name.empty() || name.size() > repo_name_max || name == "." || name == "..") return false;
  for (const char c : name) {
    if (!alnum(c) && c != '.' && c != '-' && c != '_') return false;
  }
  return !(name.size() >= 4 && fold_name(name.substr(name.size() - 4)) == ".git");
}

bool valid_branch_name(std::string_view name) noexcept {
  return !name.empty() && name.size() <= branch_max && git::valid_ref_name("refs/heads/" + std::string(name));
}

std::string marked_name(std::string_view name, std::span<const uint8_t, 16> id) { return std::string(name) + name_mark + dannan::encoding::hex(id.first(6)); }

std::string fold_name(std::string_view name) {
  std::string out(name);
  std::transform(out.begin(), out.end(), out.begin(), [](char c) { return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c; });
  return out;
}

std::string user_key(const UserId& id) { return ids_key("user", id.bytes); }
std::string user_prefix() { return "user/"; }
std::string org_key(const OrgId& id) { return ids_key("org", id.bytes); }
std::string member_key(const OrgId& org, const UserId& user) { return ids_key("member", org.bytes, user.bytes); }
std::string member_prefix(const OrgId& org) { return ids_key("member", org.bytes) + "/"; }
std::string repo_key(const RepoId& id) { return ids_key("repo", id.bytes); }
std::string repo_prefix() { return "repo/"; }
std::string access_key(const RepoId& repo, const UserId& user) { return ids_key("access", repo.bytes, user.bytes); }
std::string access_prefix(const RepoId& repo) { return ids_key("access", repo.bytes) + "/"; }
std::string ssh_key_key(const std::array<uint8_t, 32>& fingerprint) { return ids_key("key", fingerprint); }
std::string ssh_key_prefix() { return "key/"; }
std::string user_ssh_key_key(const UserId& user, const std::array<uint8_t, 32>& fingerprint) { return ids_key("user-key", user.bytes, fingerprint); }
std::string user_ssh_key_prefix(const UserId& user) { return ids_key("user-key", user.bytes) + "/"; }
std::string token_key(const TokenId& id) { return ids_key("token", id.bytes); }
std::string token_prefix() { return "token/"; }
std::string user_token_key(const UserId& user, const TokenId& id) { return ids_key("user-token", user.bytes, id.bytes); }
std::string user_token_prefix(const UserId& user) { return ids_key("user-token", user.bytes) + "/"; }
std::string owner_name_key(std::string_view name) { return "owner-name/" + fold_name(name); }
std::string repo_name_key(const Owner& owner, std::string_view name) { return repo_name_prefix(owner) + fold_name(name); }
std::string repo_name_prefix(const Owner& owner) { return ids_key("repo-name", owner.id) + "/"; }
std::string owner_repo_key(const Owner& owner, const RepoId& repo) { return ids_key("owner-repo", owner.id, repo.bytes); }
std::string owner_repo_prefix(const Owner& owner) { return ids_key("owner-repo", owner.id) + "/"; }
std::string administrator_key(const UserId& user, const GrantId& grant) { return ids_key("administrator", user.bytes, grant.bytes); }
std::string administrator_prefix(const UserId& user) { return ids_key("administrator", user.bytes) + "/"; }
std::string shards_key() { return "settings/shards"; }
std::string deleted_repo_key(const RepoId& id) { return ids_key("deleted-repo", id.bytes); }
std::string deleted_repo_prefix() { return "deleted-repo/"; }
std::string owed_name_key(std::string_view name_key, std::span<const uint8_t> claimant) {
  return owed_name_prefix() + std::string(name_key) + "/" + dannan::encoding::hex(claimant);
}
std::string owed_name_prefix() { return "name-owed/"; }

Bytes encode(const User& record) {
  require(valid_owner_name(record.name), "a user name GitHub would refuse");
  require(text_ok(record.full_name, full_name_max), "a full name out of bounds");
  require(text_ok(record.email, email_max), "an email out of bounds");
  require(!record.password || record.password->costs.valid(), "a password's costs out of bounds");
  require(record.state == UserState::active || record.state == UserState::suspended, "a user state out of range");
  auto writer = start(Kind::user);
  write_id(writer, record.id);
  writer.string(record.name);
  writer.string(record.full_name);
  writer.string(record.email);
  writer.u8(record.password ? 1 : 0);
  if (record.password) {
    writer.u32(record.password->costs.memory_kib);
    writer.u32(record.password->costs.iterations);
    writer.u32(record.password->costs.lanes);
    writer.fixed(record.password->salt);
    writer.fixed(record.password->hash);
  }
  writer.u8(record.admin ? 1 : 0);
  writer.u8(static_cast<uint8_t>(record.state));
  writer.i64(record.created_ns);
  return writer.take();
}

User decode_user(std::span<const uint8_t> bytes) {
  RecordReader reader(bytes, Kind::user);
  User out;
  out.id = reader.id<UserId>();
  out.name = reader.string(owner_name_max);
  if (!valid_owner_name(out.name)) RecordReader::fail("a user name GitHub would refuse");
  out.full_name = reader.text(full_name_max);
  out.email = reader.text(email_max);
  if (reader.flag()) {
    dannan::identity::PasswordHash password;
    password.costs.memory_kib = reader.u32();
    password.costs.iterations = reader.u32();
    password.costs.lanes = reader.u32();
    if (!password.costs.valid()) RecordReader::fail("a password's costs out of bounds");
    password.salt = reader.fixed<dannan::identity::password_salt_bytes>();
    password.hash = reader.fixed<dannan::identity::password_hash_bytes>();
    out.password = password;
  }
  out.admin = reader.flag();
  out.state = reader.enumerated<UserState>(1, 2);
  out.created_ns = reader.i64();
  reader.finish();
  return out;
}

Bytes encode(const Org& record) {
  require(valid_owner_name(record.name), "an organisation name GitHub would refuse");
  require(text_ok(record.description, description_max), "a description out of bounds");
  auto writer = start(Kind::org);
  write_id(writer, record.id);
  writer.string(record.name);
  writer.string(record.description);
  writer.i64(record.created_ns);
  return writer.take();
}

Org decode_org(std::span<const uint8_t> bytes) {
  RecordReader reader(bytes, Kind::org);
  Org out;
  out.id = reader.id<OrgId>();
  out.name = reader.string(owner_name_max);
  if (!valid_owner_name(out.name)) RecordReader::fail("an organisation name GitHub would refuse");
  out.description = reader.text(description_max);
  out.created_ns = reader.i64();
  reader.finish();
  return out;
}

Bytes encode(const Member& record) {
  require(record.role == OrgRole::member || record.role == OrgRole::owner, "a role out of range");
  auto writer = start(Kind::member);
  writer.u8(static_cast<uint8_t>(record.role));
  return writer.take();
}

Member decode_member(std::span<const uint8_t> bytes) {
  RecordReader reader(bytes, Kind::member);
  Member out;
  out.role = reader.enumerated<OrgRole>(1, 2);
  reader.finish();
  return out;
}

Bytes encode(const Repo& record) {
  require(valid_repo_name(record.name), "a repository name GitHub would refuse");
  require(text_ok(record.description, description_max), "a description out of bounds");
  require(valid_branch_name(record.default_branch), "a default branch that is not a branch name");
  require(record.visibility == Visibility::private_ || record.visibility == Visibility::public_, "a visibility out of range");
  require(record.format == git::ObjectFormat::sha1 || record.format == git::ObjectFormat::sha256, "an object format out of range");
  auto writer = start(Kind::repo);
  write_id(writer, record.id);
  write_owner(writer, record.owner);
  writer.string(record.name);
  writer.u8(static_cast<uint8_t>(record.visibility));
  writer.string(record.description);
  writer.string(record.default_branch);
  // As git's extensions.objectFormat: 1 for sha1, 2 for sha256.
  writer.u8(record.format == git::ObjectFormat::sha1 ? 1 : 2);
  writer.i64(record.created_ns);
  return writer.take();
}

Repo decode_repo(std::span<const uint8_t> bytes) {
  RecordReader reader(bytes, Kind::repo);
  Repo out;
  out.id = reader.id<RepoId>();
  out.owner = reader.owner();
  out.name = reader.string(repo_name_max);
  if (!valid_repo_name(out.name)) RecordReader::fail("a repository name GitHub would refuse");
  out.visibility = reader.enumerated<Visibility>(1, 2);
  out.description = reader.text(description_max);
  out.default_branch = reader.string(branch_max);
  if (!valid_branch_name(out.default_branch)) RecordReader::fail("a default branch that is not a branch name");
  out.format = reader.enumerated<uint8_t>(1, 2) == 1 ? git::ObjectFormat::sha1 : git::ObjectFormat::sha256;
  out.created_ns = reader.i64();
  reader.finish();
  return out;
}

Bytes encode(const Access& record) {
  require(record.level >= AccessLevel::read && record.level <= AccessLevel::admin, "an access level out of range");
  auto writer = start(Kind::access);
  writer.u8(static_cast<uint8_t>(record.level));
  return writer.take();
}

Access decode_access(std::span<const uint8_t> bytes) {
  RecordReader reader(bytes, Kind::access);
  Access out;
  out.level = reader.enumerated<AccessLevel>(1, 3);
  reader.finish();
  return out;
}

Bytes encode(const SshKey& record) {
  require(!record.blob.empty() && record.blob.size() <= key_blob_max, "a key blob out of bounds");
  require(dannan::identity::sha256(record.blob).bytes == record.fingerprint, "a fingerprint that is not its blob's");
  require(text_ok(record.title, title_max), "a title out of bounds");
  require(!record.algorithm.empty() && text_ok(record.algorithm, algorithm_max), "an algorithm out of bounds");
  auto writer = start(Kind::ssh_key);
  writer.fixed(record.fingerprint);
  write_id(writer, record.user);
  writer.string(record.title);
  writer.string(record.algorithm);
  writer.bytes(record.blob);
  writer.i64(record.created_ns);
  return writer.take();
}

SshKey decode_ssh_key(std::span<const uint8_t> bytes) {
  RecordReader reader(bytes, Kind::ssh_key);
  SshKey out;
  out.fingerprint = reader.fixed<32>();
  out.user = reader.id<UserId>();
  out.title = reader.text(title_max);
  out.algorithm = reader.text(algorithm_max);
  if (out.algorithm.empty()) RecordReader::fail("a key of no algorithm");
  out.blob = reader.bytes(key_blob_max);
  if (out.blob.empty()) RecordReader::fail("an empty key blob");
  if (dannan::identity::sha256(out.blob).bytes != out.fingerprint) RecordReader::fail("a fingerprint that is not its blob's");
  out.created_ns = reader.i64();
  reader.finish();
  return out;
}

Bytes encode(const Token& record) {
  require(text_ok(record.name, title_max), "a token name out of bounds");
  require(record.scopes.size() <= scopes_max, "too many scopes");
  for (const auto& scope : record.scopes) require(!scope.empty() && text_ok(scope, scope_max), "a scope out of bounds");
  auto writer = start(Kind::token);
  write_id(writer, record.id);
  write_id(writer, record.user);
  writer.string(record.name);
  writer.fixed(record.secret_hash);
  writer.u8(static_cast<uint8_t>(record.scopes.size()));
  for (const auto& scope : record.scopes) writer.string(scope);
  write_optional_i64(writer, record.expires_ns);
  writer.i64(record.created_ns);
  return writer.take();
}

Token decode_token(std::span<const uint8_t> bytes) {
  RecordReader reader(bytes, Kind::token);
  Token out;
  out.id = reader.id<TokenId>();
  out.user = reader.id<UserId>();
  out.name = reader.text(title_max);
  out.secret_hash = reader.fixed<32>();
  const auto scopes = reader.u8();
  if (scopes > scopes_max) RecordReader::fail("too many scopes");
  for (uint8_t i = 0; i < scopes; ++i) {
    auto scope = reader.text(scope_max);
    if (scope.empty()) RecordReader::fail("an empty scope");
    out.scopes.push_back(std::move(scope));
  }
  out.expires_ns = reader.optional_i64();
  out.created_ns = reader.i64();
  reader.finish();
  return out;
}

Bytes encode(const OwnerName& record) {
  auto writer = start(Kind::owner_name);
  write_owner(writer, record.owner);
  return writer.take();
}

OwnerName decode_owner_name(std::span<const uint8_t> bytes) {
  RecordReader reader(bytes, Kind::owner_name);
  OwnerName out;
  out.owner = reader.owner();
  reader.finish();
  return out;
}

Bytes encode(const RepoName& record) {
  auto writer = start(Kind::repo_name);
  write_id(writer, record.repo);
  return writer.take();
}

RepoName decode_repo_name(std::span<const uint8_t> bytes) {
  RecordReader reader(bytes, Kind::repo_name);
  RepoName out;
  out.repo = reader.id<RepoId>();
  reader.finish();
  return out;
}

Bytes encode(const Shards& record) {
  require(record.count >= 1 && record.count <= shards_max, "a shard count out of bounds");
  auto writer = start(Kind::shards);
  writer.u32(record.count);
  return writer.take();
}

Shards decode_shards(std::span<const uint8_t> bytes) {
  RecordReader reader(bytes, Kind::shards);
  Shards out;
  out.count = reader.u32();
  if (out.count < 1 || out.count > shards_max) RecordReader::fail("a shard count out of bounds");
  reader.finish();
  return out;
}

Bytes encode(const DeletedRepo& record) {
  auto writer = start(Kind::deleted_repo);
  write_id(writer, record.id);
  writer.i64(record.deleted_ns);
  return writer.take();
}

DeletedRepo decode_deleted_repo(std::span<const uint8_t> bytes) {
  RecordReader reader(bytes, Kind::deleted_repo);
  DeletedRepo out;
  out.id = reader.id<RepoId>();
  out.deleted_ns = reader.i64();
  reader.finish();
  return out;
}

Bytes encode(const OwnedEntry&) { return start(Kind::owned_entry).take(); }

OwnedEntry decode_owned_entry(std::span<const uint8_t> bytes) {
  RecordReader reader(bytes, Kind::owned_entry);
  reader.finish();
  return {};
}

Bytes encode(const OwedName& record) {
  require(!record.claimant.empty() && record.claimant.size() <= claimant_max, "a claimant out of bounds");
  auto writer = start(Kind::owed_name);
  writer.bytes(record.claimant);
  write_id(writer, record.write);
  writer.u8(record.removed ? 1 : 0);
  return writer.take();
}

OwedName decode_owed_name(std::span<const uint8_t> bytes) {
  RecordReader reader(bytes, Kind::owed_name);
  OwedName out;
  out.claimant = reader.bytes(claimant_max);
  if (out.claimant.empty()) RecordReader::fail("no claimant");
  out.write = reader.id<OwedId>();
  out.removed = reader.flag();
  reader.finish();
  return out;
}

Bytes encode(const NameClaim& record) {
  require(!record.claimant.empty() && record.claimant.size() <= claimant_max, "a claimant out of bounds");
  auto writer = start(Kind::name_claim);
  writer.bytes(record.claimant);
  writer.u64(record.asked.stamp);
  writer.fixed(record.asked.node.bytes);
  return writer.take();
}

NameClaim decode_name_claim(std::span<const uint8_t> bytes) {
  RecordReader reader(bytes, Kind::name_claim);
  NameClaim out;
  out.claimant = reader.bytes(claimant_max);
  if (out.claimant.empty()) RecordReader::fail("no claimant");
  out.asked.stamp = reader.u64();
  out.asked.node = reader.id<dagda::heads::NodeId>();
  reader.finish();
  return out;
}

Bytes encode(const AdministratorGrant& record) {
  auto writer = start(Kind::administrator_grant);
  writer.u8(record.stands ? 1 : 0);
  return writer.take();
}

AdministratorGrant decode_administrator_grant(std::span<const uint8_t> bytes) {
  RecordReader reader(bytes, Kind::administrator_grant);
  AdministratorGrant out;
  out.stands = reader.flag();
  reader.finish();
  return out;
}

}  // namespace ilmarinen::directory
