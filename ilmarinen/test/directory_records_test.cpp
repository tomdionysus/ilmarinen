//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The directory's records (design, section 5): each round-trips; each is
// versioned from 1 and refused on any other version, on another kind's
// bytes, past its bounds or with bytes after it; names follow GitHub's
// rules and are held folded; keys name ids, not names.

#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "dannan/identity/crypto.h"
#include "ilmarinen/directory/records.h"

namespace ilmarinen::directory {
namespace {

User a_user() {
  User user;
  user.id = UserId::random();
  user.name = "Ada-Lovelace";
  user.full_name = "Ada Lovelace";
  user.email = "ada@example.org";
  user.password = dannan::identity::PasswordHash{{8, 1, 1}, {1, 2, 3}, {4, 5, 6}};
  user.admin = true;
  user.created_ns = 1'700'000'000'000'000'000;
  return user;
}

Repo a_repo() {
  Repo repo;
  repo.id = RepoId::random();
  repo.owner = Owner::of(OrgId::random());
  repo.name = "forge.core_2";
  repo.visibility = Visibility::public_;
  repo.description = "The forge's core";
  repo.default_branch = "trunk";
  repo.format = git::ObjectFormat::sha256;
  repo.created_ns = 42;
  return repo;
}

SshKey a_key() {
  SshKey key;
  key.blob = {0, 0, 0, 11, 's', 's', 'h', '-', 'e', 'd', '2', '5', '5', '1', '9', 0, 0, 0, 32};
  key.blob.resize(key.blob.size() + 32, 0x5a);
  key.fingerprint = dannan::identity::sha256(key.blob).bytes;
  key.user = UserId::random();
  key.title = "laptop";
  key.algorithm = "ssh-ed25519";
  key.created_ns = 7;
  return key;
}

Token a_token() {
  Token token;
  token.id = TokenId::random();
  token.user = UserId::random();
  token.name = "ci";
  token.secret_hash.fill(0xab);
  token.scopes = {"repo:read", "repo:write"};
  token.expires_ns = 99;
  token.created_ns = 3;
  return token;
}

TEST(DirectoryRecords, EachRoundTrips) {
  const auto user = a_user();
  EXPECT_EQ(decode_user(encode(user)), user);
  auto keyless = user;
  keyless.password.reset();
  keyless.admin = false;
  keyless.state = UserState::suspended;
  EXPECT_EQ(decode_user(encode(keyless)), keyless);

  const Org org{OrgId::random(), "forge", "Smiths", 5};
  EXPECT_EQ(decode_org(encode(org)), org);
  EXPECT_EQ(decode_member(encode(Member{OrgRole::owner})).role, OrgRole::owner);
  const auto repo = a_repo();
  EXPECT_EQ(decode_repo(encode(repo)), repo);
  EXPECT_EQ(decode_access(encode(Access{AccessLevel::write})).level, AccessLevel::write);
  const auto key = a_key();
  EXPECT_EQ(decode_ssh_key(encode(key)), key);
  const auto token = a_token();
  EXPECT_EQ(decode_token(encode(token)), token);
  auto lasting = token;
  lasting.expires_ns.reset();
  lasting.scopes.clear();
  EXPECT_EQ(decode_token(encode(lasting)), lasting);
  const OwnerName holder{Owner::of(UserId::random())};
  EXPECT_EQ(decode_owner_name(encode(holder)), holder);
  const RepoName named{RepoId::random()};
  EXPECT_EQ(decode_repo_name(encode(named)), named);
  EXPECT_EQ(decode_shards(encode(Shards{16})), Shards{16});
  const DeletedRepo gone{RepoId::random(), 1'700'000'000'000'000'000};
  EXPECT_EQ(decode_deleted_repo(encode(gone)), gone);
}

TEST(DirectoryRecords, AClaimOnANameKeepsWhoAsksAndTheVersionThatAsked) {
  // Cluster design, 3.7: a claim carries the version of the record that asked.
  NameClaim claim{encode(OwnerName{Owner::of(UserId::random())}), {0x0102030405060708, {}}};
  claim.asked.node.bytes.fill(0xcd);
  const auto bytes = encode(claim);
  EXPECT_EQ(decode_name_claim(bytes), claim);
  EXPECT_THROW(decode_name_claim(claim.claimant), MalformedRecord) << "a claimant alone was read as a claim";
  EXPECT_THROW(decode_name_claim(std::span(bytes).first(bytes.size() - 1)), MalformedRecord);
  EXPECT_THROW((void)encode(NameClaim{}), std::invalid_argument);
  EXPECT_THROW((void)encode(NameClaim{Bytes(claimant_max + 1, 1), {}}), std::invalid_argument);
}

TEST(DirectoryRecords, AnOwedNameSaysWhetherItsThingIsRemoved) {
  for (const bool removed : {false, true}) {
    const OwedName owed{{}, {1, 2}, OwedId::random(), removed};
    EXPECT_EQ(decode_owed_name(encode(owed)), owed);
  }
}

TEST(DirectoryRecords, TheShardCountIsBounded) {
  // Design 4.2: K is at least one, and bounded so a count read from a peer
  // cannot make a node open more spaces than it can hold.
  EXPECT_THROW((void)encode(Shards{0}), std::invalid_argument);
  EXPECT_THROW((void)encode(Shards{shards_max + 1}), std::invalid_argument);
  EXPECT_EQ(decode_shards(encode(Shards{shards_max})).count, shards_max);
  auto bytes = encode(Shards{1});
  bytes.back() = 0;
  EXPECT_THROW(decode_shards(bytes), MalformedRecord);
  EXPECT_THROW(decode_shards(encode(Member{OrgRole::member})), MalformedRecord);
  EXPECT_EQ(shards_key(), "settings/shards");
}

TEST(DirectoryRecords, AnotherVersionIsRefused) {
  for (const auto& bytes : {encode(a_user()), encode(a_repo()), encode(Member{}), encode(a_token())}) {
    auto other = bytes;
    other[0] = 2;
    EXPECT_THROW(decode_user(other), MalformedRecord);
    EXPECT_THROW(decode_repo(other), MalformedRecord);
    EXPECT_THROW(decode_member(other), MalformedRecord);
    EXPECT_THROW(decode_token(other), MalformedRecord);
  }
}

TEST(DirectoryRecords, AnotherKindIsRefused) {
  // A member and an access record are both one byte of level: only the kind tells them apart.
  EXPECT_THROW(decode_access(encode(Member{OrgRole::member})), MalformedRecord);
  EXPECT_THROW(decode_member(encode(Access{AccessLevel::read})), MalformedRecord);
  EXPECT_THROW(decode_org(encode(a_user())), MalformedRecord);
  EXPECT_THROW(decode_repo_name(encode(OwnerName{})), MalformedRecord);
  EXPECT_THROW(decode_deleted_repo(encode(RepoName{RepoId::random()})), MalformedRecord);
}

TEST(DirectoryRecords, TruncatedOrTrailingBytesAreRefused) {
  for (const auto& bytes : {encode(a_user()), encode(a_repo()), encode(a_key()), encode(a_token())}) {
    for (size_t cut = 0; cut < bytes.size(); ++cut) {
      const std::vector<uint8_t> shorter(bytes.begin(), bytes.begin() + static_cast<std::ptrdiff_t>(cut));
      EXPECT_THROW(decode_user(shorter), MalformedRecord);
      EXPECT_THROW(decode_repo(shorter), MalformedRecord);
      EXPECT_THROW(decode_ssh_key(shorter), MalformedRecord);
      EXPECT_THROW(decode_token(shorter), MalformedRecord);
    }
  }
  auto longer = encode(a_user());
  longer.push_back(0);
  EXPECT_THROW(decode_user(longer), MalformedRecord);
}

TEST(DirectoryRecords, OutOfRangeValuesAreRefused) {
  auto access = encode(Access{AccessLevel::admin});
  access.back() = 4;
  EXPECT_THROW(decode_access(access), MalformedRecord);
  access.back() = 0;
  EXPECT_THROW(decode_access(access), MalformedRecord);
  auto holder = encode(OwnerName{});
  holder[2] = 3;  // the owner's kind
  EXPECT_THROW(decode_owner_name(holder), MalformedRecord);
}

TEST(DirectoryRecords, AKeyWhoseFingerprintIsNotItsBlobsIsRefused) {
  auto key = a_key();
  key.fingerprint[0] ^= 1;
  EXPECT_THROW(encode(key), std::invalid_argument);
  auto bytes = encode(a_key());
  bytes[2] ^= 1;  // the fingerprint's first byte
  EXPECT_THROW(decode_ssh_key(bytes), MalformedRecord);
}

TEST(DirectoryRecords, APasswordOutOfBoundsIsRefusedBeforeAnythingIsSpent) {
  auto user = a_user();
  user.password->costs.memory_kib = dannan::identity::Argon2Costs::max_memory_kib + 1;
  EXPECT_THROW(encode(user), std::invalid_argument);
  auto bytes = encode(a_user());
  // version, kind, id, then three strings, then the flag and the memory cost.
  const size_t memory = 2 + 16 + (4 + a_user().name.size()) + (4 + a_user().full_name.size()) + (4 + a_user().email.size()) + 1;
  bytes[memory] = 0xff;
  EXPECT_THROW(decode_user(bytes), MalformedRecord);
}

TEST(DirectoryRecords, TextAPersonReadsIsPrintable) {
  auto user = a_user();
  user.full_name = "Ada\nLovelace";
  EXPECT_THROW(encode(user), std::invalid_argument);
  user.full_name = "Ada \xff";
  EXPECT_THROW(encode(user), std::invalid_argument);
  user.full_name = "Ad\xc3\xa1";
  EXPECT_EQ(decode_user(encode(user)), user);
}

TEST(DirectoryRecords, OwnerNamesAreGitHubs) {
  for (const auto& name : std::vector<std::string>{"a", "ada", "Ada-Lovelace", "a1-b2-c3", std::string(39, 'x')}) {
    SCOPED_TRACE(name);
    EXPECT_TRUE(valid_owner_name(name));
  }
  for (const auto& name : std::vector<std::string>{"", "-ada", "ada-", "a--b", "a_b", "a.b", "a b", "\xc3\xa1", std::string(40, 'x')}) {
    SCOPED_TRACE(name);
    EXPECT_FALSE(valid_owner_name(name));
  }
}

TEST(DirectoryRecords, RepoNamesAreGitHubs) {
  for (const auto& name : std::vector<std::string>{"a", "forge", "forge.core_2", "-x", ".x", "x.gitx", std::string(100, 'r')}) {
    SCOPED_TRACE(name);
    EXPECT_TRUE(valid_repo_name(name));
  }
  for (const auto& name : std::vector<std::string>{"", ".", "..", "x.git", "x.GIT", ".git", "a/b", "a b", std::string(101, 'r')}) {
    SCOPED_TRACE(name);
    EXPECT_FALSE(valid_repo_name(name));
  }
}

TEST(DirectoryRecords, DefaultBranchesAreBranchNames) {
  EXPECT_TRUE(valid_branch_name("main"));
  EXPECT_TRUE(valid_branch_name("release/1.0"));
  EXPECT_FALSE(valid_branch_name(""));
  EXPECT_FALSE(valid_branch_name("a..b"));
  EXPECT_FALSE(valid_branch_name("x.lock"));
  auto repo = a_repo();
  repo.default_branch = "bad..name";
  EXPECT_THROW(encode(repo), std::invalid_argument);
}

TEST(DirectoryRecords, NamesAreHeldFolded) {
  EXPECT_EQ(owner_name_key("Ada-Lovelace"), owner_name_key("ada-lovelace"));
  EXPECT_EQ(owner_name_key("ADA"), "owner-name/ada");
  const auto owner = Owner::of(UserId::random());
  EXPECT_EQ(repo_name_key(owner, "Forge"), repo_name_key(owner, "forge"));
}

TEST(DirectoryRecords, KeysNameIds) {
  const auto user = *UserId::parse("00112233445566778899aabbccddeeff");
  const auto org = *OrgId::parse("ffeeddccbbaa99887766554433221100");
  EXPECT_EQ(user_key(user), "user/00112233445566778899aabbccddeeff");
  EXPECT_EQ(org_key(org), "org/ffeeddccbbaa99887766554433221100");
  EXPECT_EQ(member_key(org, user), "member/ffeeddccbbaa99887766554433221100/00112233445566778899aabbccddeeff");
  EXPECT_EQ(member_key(org, user).rfind(member_prefix(org), 0), 0u);
  const RepoId repo{user.bytes};
  EXPECT_EQ(access_key(repo, user).rfind(access_prefix(repo), 0), 0u);
  EXPECT_EQ(repo_name_key(Owner::of(org), "x"), "repo-name/ffeeddccbbaa99887766554433221100/x");
  EXPECT_EQ(ssh_key_key(a_key().fingerprint), "key/" + dannan::identity::hex(a_key().fingerprint));
  EXPECT_EQ(user_token_key(user, TokenId{org.bytes}), "user-token/00112233445566778899aabbccddeeff/ffeeddccbbaa99887766554433221100");
  EXPECT_EQ(user_token_key(user, TokenId{org.bytes}).rfind(user_token_prefix(user), 0), 0u);
  EXPECT_EQ(user_ssh_key_key(user, a_key().fingerprint), "user-key/00112233445566778899aabbccddeeff/" + dannan::identity::hex(a_key().fingerprint));
  EXPECT_EQ(user_ssh_key_key(user, a_key().fingerprint).rfind(user_ssh_key_prefix(user), 0), 0u);
  EXPECT_EQ(token_key(TokenId{org.bytes}).rfind(token_prefix(), 0), 0u);
  EXPECT_EQ(ssh_key_key(a_key().fingerprint).rfind(ssh_key_prefix(), 0), 0u);
  EXPECT_EQ(owner_repo_key(Owner::of(org), repo), "owner-repo/ffeeddccbbaa99887766554433221100/00112233445566778899aabbccddeeff");
  EXPECT_EQ(owner_repo_key(Owner::of(org), repo).rfind(owner_repo_prefix(Owner::of(org)), 0), 0u);
}

// Cluster design, 3.7: the loser stands under a marked name. The mark is twelve
// digits of its identity, and no name anyone may take can hold it.
TEST(DirectoryRecords, AMarkedNameIsTheNameAndTwelveDigitsOfTheIdentity) {
  const auto user = *UserId::parse("00112233445566778899aabbccddeeff");
  EXPECT_EQ(marked_name("Ada", user.bytes), "Ada~001122334455");
}

// The key says whose and which: the register holds only that it is one.
TEST(DirectoryRecords, AnIndexEntryIsOnlyItsKind) {
  const auto bytes = encode(OwnedEntry{});
  EXPECT_EQ(decode_owned_entry(bytes), OwnedEntry{});
  auto longer = bytes;
  longer.push_back(0);
  EXPECT_THROW((void)decode_owned_entry(longer), MalformedRecord);
  EXPECT_THROW((void)decode_owned_entry(encode(Shards{16})), MalformedRecord);
  EXPECT_THROW((void)decode_owned_entry({}), MalformedRecord);
}

// One grant of the role to one user: its key says whose and which, its value
// only whether it stands.
TEST(DirectoryRecords, AGrantStandsOrIsEnded) {
  for (const bool stands : {true, false}) {
    const auto bytes = encode(AdministratorGrant{stands});
    EXPECT_EQ(decode_administrator_grant(bytes), AdministratorGrant{stands});
    auto longer = bytes;
    longer.push_back(0);
    EXPECT_THROW((void)decode_administrator_grant(longer), MalformedRecord);
  }
  auto neither = encode(AdministratorGrant{true});
  neither.back() = 2;
  EXPECT_THROW((void)decode_administrator_grant(neither), MalformedRecord);
  EXPECT_THROW((void)decode_administrator_grant(encode(Access{AccessLevel::read})), MalformedRecord);
  const auto user = *UserId::parse("00112233445566778899aabbccddeeff");
  const auto grant = *GrantId::parse("ffeeddccbbaa99887766554433221100");
  EXPECT_EQ(administrator_key(user, grant), "administrator/00112233445566778899aabbccddeeff/ffeeddccbbaa99887766554433221100");
  EXPECT_EQ(administrator_prefix(user), "administrator/00112233445566778899aabbccddeeff/");
}

}  // namespace
}  // namespace ilmarinen::directory
