//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// A directory register as another node wrote it, read as every kind of
// record. Only MalformedRecord may escape; a register that reads as a
// record encodes back to exactly its bytes.

#include <algorithm>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

#include "dannan/fuzz/fuzz.h"
#include "dannan/identity/crypto.h"
#include "ilmarinen/directory/records.h"

namespace {

using namespace ilmarinen::directory;

template <class Decode>
void round_trip(std::span<const uint8_t> data, const char* kind, Decode decode) {
  try {
    const auto again = encode(decode(data));
    if (!std::equal(again.begin(), again.end(), data.begin(), data.end()))
      throw std::logic_error(std::string(kind) + ": a record that does not encode back to its bytes");
  } catch (const MalformedRecord&) {
  }
}

void check(std::span<const uint8_t> data) {
  round_trip(data, "user", decode_user);
  round_trip(data, "org", decode_org);
  round_trip(data, "member", decode_member);
  round_trip(data, "repo", decode_repo);
  round_trip(data, "access", decode_access);
  round_trip(data, "ssh key", decode_ssh_key);
  round_trip(data, "token", decode_token);
  round_trip(data, "owner name", decode_owner_name);
  round_trip(data, "repo name", decode_repo_name);
  round_trip(data, "shards", decode_shards);
  round_trip(data, "deleted repo", decode_deleted_repo);
  round_trip(data, "owned entry", decode_owned_entry);
  round_trip(data, "owed name", decode_owed_name);
  round_trip(data, "administrator grant", decode_administrator_grant);
  round_trip(data, "name claim", decode_name_claim);
}

const dannan::fuzz::Registration registration("directory_record", check, [] {
  User user;
  user.id = UserId::random();
  user.name = "ada";
  user.full_name = "Ada";
  user.password = dannan::identity::PasswordHash{{8, 1, 1}, {}, {}};
  Repo repo;
  repo.id = RepoId::random();
  repo.owner = Owner::of(user.id);
  repo.name = "forge";
  SshKey key;
  key.blob = {0, 0, 0, 3, 'k', 'e', 'y'};
  key.fingerprint = dannan::identity::sha256(key.blob).bytes;
  key.algorithm = "ssh-ed25519";
  Token token;
  token.scopes = {"repo"};
  token.expires_ns = 1;
  return std::vector<std::vector<uint8_t>>{
      encode(user),
      encode(Org{OrgId::random(), "forge", "", 0}),
      encode(Member{OrgRole::owner}),
      encode(repo),
      encode(Access{AccessLevel::admin}),
      encode(key),
      encode(token),
      encode(OwnerName{Owner::of(user.id)}),
      encode(RepoName{repo.id}),
      encode(Shards{16}),
      encode(DeletedRepo{repo.id, 1}),
      encode(OwedName{{}, {1}, OwedId::random(), true}),
      encode(AdministratorGrant{true}),
      encode(NameClaim{{1}, {7, {}}}),
  };
});

}  // namespace
