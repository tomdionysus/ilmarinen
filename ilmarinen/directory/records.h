//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// The directory's records (design, section 5): what each register of the
// directory's register map holds, and the key it is held under. Every
// record is versioned from 1 and refused on any other version; every field
// read from a register is bounded and checked, as a peer wrote it.
//
// Keys name records by id, never by name, so a rename moves nothing; a name
// is its own register naming its holder. Users and organisations share one
// namespace of owner names (`owner-name/<name>`), as a repository's path
// `/<owner>/<name>` needs; a repository's name is held under its owner's id
// (`repo-name/<owner id>/<name>`). Names are held folded to lower case, as
// GitHub's are: two names differing only in case are one name.

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "dagda/heads/register_map.h"
#include "dannan/identity/password.h"
#include "dannan/identity/random_id.h"
#include "ilmarinen/git/object_id.h"

namespace ilmarinen::directory {

using Bytes = std::vector<uint8_t>;

struct UserTag {};
struct OrgTag {};
struct RepoTag {};
struct TokenTag {};
struct OwedTag {};
struct GrantTag {};
using UserId = dannan::identity::RandomId<UserTag>;
using OrgId = dannan::identity::RandomId<OrgTag>;
using RepoId = dannan::identity::RandomId<RepoTag>;
using TokenId = dannan::identity::RandomId<TokenTag>;
using OwedId = dannan::identity::RandomId<OwedTag>;
using GrantId = dannan::identity::RandomId<GrantTag>;

// A register whose bytes are not a record of the kind its key names.
class MalformedRecord : public std::runtime_error {
 public:
  using std::runtime_error::runtime_error;
};

// The bounds a record is held to, on write and on read.
inline constexpr size_t owner_name_max = 39;
inline constexpr size_t repo_name_max = 100;
inline constexpr size_t full_name_max = 255;
inline constexpr size_t email_max = 254;
inline constexpr size_t description_max = 1024;
inline constexpr size_t branch_max = 255;
inline constexpr size_t title_max = 255;
inline constexpr size_t key_blob_max = 16 * 1024;
inline constexpr size_t algorithm_max = 64;
inline constexpr size_t scopes_max = 32;
inline constexpr size_t scope_max = 64;
inline constexpr size_t claimant_max = 64;

// An owner's name as GitHub's: 1 to 39 ASCII letters, digits and hyphens,
// no hyphen first, last or twice running.
bool valid_owner_name(std::string_view name) noexcept;
// A repository's name as GitHub's: 1 to 100 ASCII letters, digits, '.',
// '-' and '_'; not "." or "..", and not ending ".git" in any case.
bool valid_repo_name(std::string_view name) noexcept;
// A branch name a repository may default to: "refs/heads/<name>" is a valid
// ref name, at most branch_max bytes.
bool valid_branch_name(std::string_view name) noexcept;
// What a user or repository that lost its name to another is shown as: the
// name, '~', and the first 12 hex digits of its id. No owner or repository may
// be named so, and it is worked out wherever it is shown, never stored.
inline constexpr char name_mark = '~';
std::string marked_name(std::string_view name, std::span<const uint8_t, 16> id);
// A name folded as it is held: ASCII upper case to lower.
std::string fold_name(std::string_view name);

enum class OwnerKind : uint8_t { user = 1, org = 2 };

// Who owns a repository, or holds an owner name.
struct Owner {
  OwnerKind kind = OwnerKind::user;
  std::array<uint8_t, 16> id{};
  static Owner of(const UserId& user) { return {OwnerKind::user, user.bytes}; }
  static Owner of(const OrgId& org) { return {OwnerKind::org, org.bytes}; }
  bool operator==(const Owner&) const = default;
};

enum class UserState : uint8_t { active = 1, suspended = 2 };

// `user/<id>`. Whether the user must be renamed is not stored: it is that
// `owner-name/<name>` no longer names it (section 5).
struct User {
  UserId id;
  std::string name;  // as the user gave it; held folded under owner-name
  std::string full_name;
  std::string email;
  std::optional<dannan::identity::PasswordHash> password;  // none: signs in only by key or token
  bool admin = false;
  UserState state = UserState::active;
  int64_t created_ns = 0;
  bool operator==(const User&) const = default;
};

// `org/<id>`.
struct Org {
  OrgId id;
  std::string name;
  std::string description;
  int64_t created_ns = 0;
  bool operator==(const Org&) const = default;
};

enum class OrgRole : uint8_t { member = 1, owner = 2 };

// `member/<org id>/<user id>`.
struct Member {
  OrgRole role = OrgRole::member;
  bool operator==(const Member&) const = default;
};

enum class Visibility : uint8_t { private_ = 1, public_ = 2 };

// `repo/<id>`. The object format is fixed when the repository is made.
struct Repo {
  RepoId id;
  Owner owner;
  std::string name;
  Visibility visibility = Visibility::private_;
  std::string description;
  std::string default_branch = "main";
  git::ObjectFormat format = git::ObjectFormat::sha1;
  int64_t created_ns = 0;
  bool operator==(const Repo&) const = default;
};

enum class AccessLevel : uint8_t { read = 1, write = 2, admin = 3 };

// `access/<repo id>/<user id>`.
struct Access {
  AccessLevel level = AccessLevel::read;
  bool operator==(const Access&) const = default;
};

// `key/<fingerprint in hex>`: an SSH public key, by its fingerprint, the
// SHA-256 of its blob (what ssh-keygen -l prints in base64). A record whose
// fingerprint is not its blob's is malformed.
struct SshKey {
  std::array<uint8_t, 32> fingerprint{};
  UserId user;
  std::string title;
  std::string algorithm;  // the key's type, as its blob names it
  Bytes blob;             // the public key in SSH's wire form
  int64_t created_ns = 0;
  bool operator==(const SshKey&) const = default;
};

// `token/<id>`: a personal access token. Only the SHA-256 of its secret is
// kept; the secret is shown once, when it is made.
struct Token {
  TokenId id;
  UserId user;
  std::string name;
  std::array<uint8_t, 32> secret_hash{};
  std::vector<std::string> scopes;
  std::optional<int64_t> expires_ns;
  int64_t created_ns = 0;
  bool operator==(const Token&) const = default;
};

// `owner-name/<folded name>`: which user or organisation holds the name.
struct OwnerName {
  Owner owner;
  bool operator==(const OwnerName&) const = default;
};

// `repo-name/<owner id>/<folded name>`: which repository holds the name.
struct RepoName {
  RepoId repo;
  bool operator==(const RepoName&) const = default;
};

// `deleted-repo/<id>`: a repository deleted, and when. It marks what is left
// in the repositories' shard to be purged, and stays for the window in which
// the other side of a split may bring some of it back.
struct DeletedRepo {
  RepoId id;
  int64_t deleted_ns = 0;
  bool operator==(const DeletedRepo&) const = default;
};

// `user-token/<user id>/<token id>`, `user-key/<user id>/<fingerprint>` and
// `owner-repo/<owner id>/<repo id>`: the index of what an owner has, written
// beside each token, key and repository. The key says it all; the thing's own
// record is the truth, and an entry without one, or whose record is another's,
// stands for nothing.
struct OwnedEntry {
  bool operator==(const OwnedEntry&) const = default;
};

// `name-owed/<name's key>/<claimant in hex>`: a name whose decided key is to be
// brought into line with the claimant's record: claimed if the record has that
// name, let go if not. Written in the commit that made, renamed or deleted the
// thing, and removed once the key is settled (name_keeping.h). `removed` is
// written by the delete, for every name still owed for the thing: a thing with no
// record here may be one not heard of yet, and only this says that it is gone.
struct OwedName {
  std::string name;  // the name's key, from the register's own; not in its bytes
  Bytes claimant;    // the OwnerName or RepoName record of the thing
  OwedId write;      // new on each write, so that one made again is seen as made again
  bool removed = false;
  bool operator==(const OwedName&) const = default;
};

// What a name's decided key holds: who claims it, and the version of the
// claimant's record that asked for it. A node whose copy of that record is older
// cannot say that the name is not asked for (name_claims.h).
struct NameClaim {
  Bytes claimant;  // the OwnerName or RepoName record of the thing
  dagda::heads::RegisterVersion asked;
  bool operator==(const NameClaim&) const = default;
};

// `administrator/<user id>/<grant id>`: the administrator role given to a user
// once. A user is an administrator while any grant of theirs stands. A grant is
// written as standing once and after that only as ended, so no later write brings
// it back; ended is kept as a value, since the mark a removal leaves in the store
// does not last.
struct AdministratorGrant {
  bool stands = false;
  bool operator==(const AdministratorGrant&) const = default;
};

// `settings/shards`: the count of the repositories' shard spaces, chosen at
// `ilmarinend init` and fixed after (design, section 4.2).
inline constexpr uint32_t shards_max = 1024;
struct Shards {
  uint32_t count = 0;
  bool operator==(const Shards&) const = default;
};

// The keys, each `<kind>/<ids...>`, ids in lower-case hex.
std::string user_key(const UserId& id);
std::string user_prefix();
std::string org_key(const OrgId& id);
std::string member_key(const OrgId& org, const UserId& user);
std::string member_prefix(const OrgId& org);
std::string repo_key(const RepoId& id);
std::string repo_prefix();
std::string access_key(const RepoId& repo, const UserId& user);
std::string access_prefix(const RepoId& repo);
std::string ssh_key_key(const std::array<uint8_t, 32>& fingerprint);
std::string ssh_key_prefix();
std::string user_ssh_key_key(const UserId& user, const std::array<uint8_t, 32>& fingerprint);
std::string user_ssh_key_prefix(const UserId& user);
std::string token_key(const TokenId& id);
std::string token_prefix();
std::string user_token_key(const UserId& user, const TokenId& id);
std::string user_token_prefix(const UserId& user);
std::string owner_name_key(std::string_view name);
std::string repo_name_key(const Owner& owner, std::string_view name);
std::string repo_name_prefix(const Owner& owner);
std::string owner_repo_key(const Owner& owner, const RepoId& repo);
std::string owner_repo_prefix(const Owner& owner);
std::string administrator_key(const UserId& user, const GrantId& grant);
std::string administrator_prefix(const UserId& user);
std::string shards_key();
std::string deleted_repo_key(const RepoId& id);
std::string deleted_repo_prefix();
std::string owed_name_key(std::string_view name_key, std::span<const uint8_t> claimant);
std::string owed_name_prefix();

// Each record to its register's bytes, and back. encode throws
// std::invalid_argument for a record outside its bounds, before anything is
// written; decode throws MalformedRecord for anything but a record of that
// kind, version 1, within its bounds, with nothing after it.
Bytes encode(const User& record);
Bytes encode(const Org& record);
Bytes encode(const Member& record);
Bytes encode(const Repo& record);
Bytes encode(const Access& record);
Bytes encode(const SshKey& record);
Bytes encode(const Token& record);
Bytes encode(const OwnerName& record);
Bytes encode(const RepoName& record);
Bytes encode(const Shards& record);
Bytes encode(const DeletedRepo& record);
Bytes encode(const OwnedEntry& record);
Bytes encode(const OwedName& record);
Bytes encode(const NameClaim& record);
Bytes encode(const AdministratorGrant& record);
User decode_user(std::span<const uint8_t> bytes);
Org decode_org(std::span<const uint8_t> bytes);
Member decode_member(std::span<const uint8_t> bytes);
Repo decode_repo(std::span<const uint8_t> bytes);
Access decode_access(std::span<const uint8_t> bytes);
SshKey decode_ssh_key(std::span<const uint8_t> bytes);
Token decode_token(std::span<const uint8_t> bytes);
OwnerName decode_owner_name(std::span<const uint8_t> bytes);
RepoName decode_repo_name(std::span<const uint8_t> bytes);
Shards decode_shards(std::span<const uint8_t> bytes);
DeletedRepo decode_deleted_repo(std::span<const uint8_t> bytes);
OwnedEntry decode_owned_entry(std::span<const uint8_t> bytes);
OwedName decode_owed_name(std::span<const uint8_t> bytes);
NameClaim decode_name_claim(std::span<const uint8_t> bytes);
AdministratorGrant decode_administrator_grant(std::span<const uint8_t> bytes);

}  // namespace ilmarinen::directory
