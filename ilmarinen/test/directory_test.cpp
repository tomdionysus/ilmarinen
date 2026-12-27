//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The directory (design, section 5) on three of Dagda's simulated nodes
// (dagda::test::SimStore): what one node writes another reads; a name is
// given once on one node's view, in any case; a name given twice across a
// split is held by one record after the fold, and the other reads as
// needing a rename; a rename frees the old name; a repository is found by
// its path, at one head; a key is held by one user; a register that is not
// its kind's record fails the read, naming it. The cluster's shard count is
// written once (design 4.2: fixed after `ilmarinend init`) and read on every
// node. Every call is the
// asynchronous form, the world stepped until it completes (Dagda's guide,
// "Testing on simulated nodes").

#include "ilmarinen/directory/directory.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "dagda/context.h"
#include "dagda/test/fixtures/sim_nodes.h"
#include "dannan/identity/crypto.h"

namespace ilmarinen::directory {
namespace {

using dannan::test::sim::NetworkFaults;
using dannan::test::sim::SimNodes;
using dannan::test::sim::World;

constexpr std::chrono::milliseconds deadline{10000};

template <class T, class Start>
std::optional<T> call(World& world, Start&& start) {
  auto result = std::make_shared<std::optional<T>>();
  start(world.io.get_executor(), [result](T value) { *result = std::move(value); });
  if (!dagda::test::run_paced(world, [&] { return result->has_value(); })) return std::nullopt;
  return *result;
}

bool everyone_knows_everyone(SimNodes& nodes) {
  for (size_t i = 0; i < nodes.size(); ++i) {
    if (!nodes.up(i)) return false;
    const auto roster = nodes.node(i).context().nodes().active();
    for (size_t j = 0; j < nodes.size(); ++j)
      if (i != j && std::none_of(roster.begin(), roster.end(), [&](const auto& record) { return record.id == nodes.id(j); })) return false;
  }
  return true;
}

User user_named(std::string name) {
  User user;
  user.id = UserId::random();
  user.name = std::move(name);
  user.full_name = "Someone";
  user.email = "someone@example.org";
  return user;
}

// Every item of a listing, taken `limit` at a time from its start: each page
// holds no more than `limit`, and goes on from the last one's `next`.
template <class T, class Start>
std::vector<T> every_page(World& world, size_t limit, Start&& start) {
  std::vector<T> all;
  std::optional<std::string> after;
  for (int page = 0; page < 50; ++page) {
    const auto got = call<Listed<T>>(world, [&](auto executor, auto done) { start(after, limit, executor, done); });
    if (!got || !got->finished) {
      ADD_FAILURE() << (got ? got->why : "never answered");
      return all;
    }
    EXPECT_LE(got->items.size(), limit);
    all.insert(all.end(), got->items.begin(), got->items.end());
    if (got->complete) return all;
    if (!got->next || got->next == after) {
      ADD_FAILURE() << "a page that is not the last says where the next begins";
      return all;
    }
    after = got->next;
  }
  ADD_FAILURE() << "the listing never ended";
  return all;
}

class DirectoryTest : public ::testing::Test {
 protected:
  explicit DirectoryTest(size_t size = 3) : world(11), nodes(world, size, faults(), 0, 0, false), stores(nodes) {
    nodes.start_all();
    if (!dagda::test::run_paced(world, [&] { return everyone_knows_everyone(nodes); })) ADD_FAILURE() << "the nodes never met";
    for (size_t i = 0; i < size; ++i) {
      auto opened = std::make_shared<std::optional<std::shared_ptr<const Directory>>>();
      auto why = std::make_shared<std::string>();
      Directory::open(stores.api(i), deadline, world.io.get_executor(), [opened, why](std::shared_ptr<const Directory> directory, std::string reason) {
        *opened = std::move(directory);
        *why = std::move(reason);
      });
      if (!dagda::test::run_paced(world, [&] { return opened->has_value(); }) || !**opened) {
        ADD_FAILURE() << "node " << i << "'s directory did not open: " << *why;
        directories.push_back(nullptr);
      } else {
        directories.push_back(**opened);
      }
    }
  }

  static NetworkFaults faults() {
    NetworkFaults out;
    out.max_delay_ms = 10;
    return out;
  }

  const Directory& at(size_t i) { return *directories.at(i); }

  // Lets node `i` take its peers' heads: a converged read of the space.
  void converge(size_t i) {
    (void)call<dagda::HeadReadEvidence>(
        world, [&](auto executor, auto done) { stores.api(i).heads().read(at(i).space(), dagda::HeadRead::converged, deadline, executor, done); });
  }

  // Reads on node `i`, converging first, until `ready` holds of what it read.
  template <class T, class Read, class Ready>
  std::optional<Found<T>> eventually(size_t i, Read read, Ready ready) {
    std::optional<Found<T>> got;
    for (int attempt = 0; attempt < 200; ++attempt) {
      converge(i);
      got = call<Found<T>>(world, read);
      if (got && got->finished && ready(*got)) return got;
      dagda::test::run_paced(world, [] { return false; }, std::chrono::milliseconds(50));
    }
    return got;
  }

  Written write(size_t i, std::function<void(const Directory&, boost::asio::any_io_executor, Directory::Wrote)> start) {
    const auto written = call<Written>(world, [&](auto executor, auto done) { start(at(i), executor, done); });
    return written ? *written : Written{Written::Outcome::failed, {}, "never answered"};
  }

  std::optional<Found<Named<User>>> read_user(size_t i, const UserId& id) {
    return call<Found<Named<User>>>(world, [&](auto executor, auto done) { at(i).user(id, deadline, executor, done); });
  }

  Written give(size_t i, const UserId& user, const GrantId& grant = GrantId::random()) {
    return write(i, [&](const Directory& d, auto executor, auto done) { d.give_administrator(user, grant, deadline, executor, done); });
  }
  Written end(size_t i, const UserId& user) {
    return write(i, [&](const Directory& d, auto executor, auto done) { d.end_administrator(user, deadline, executor, done); });
  }
  // Whether node `i` holds the user to be an administrator; none when it cannot say.
  std::optional<bool> administers(size_t i, const UserId& user) {
    const auto got = call<Found<bool>>(world, [&](auto executor, auto done) { at(i).is_administrator(user, deadline, executor, done); });
    return got && got->finished ? got->value : std::nullopt;
  }
  // The same once node `i` has heard what makes it `expected`.
  std::optional<bool> administers_in_time(size_t i, const UserId& user, bool expected) {
    const auto got = eventually<bool>(
        i, [&](auto executor, auto done) { at(i).is_administrator(user, deadline, executor, done); }, [&](const auto& read) { return read.value == expected; });
    return got && got->finished ? got->value : std::nullopt;
  }
  // The space is past its founding on every node, so that a split's commits ask no peer.
  void found_everywhere() {
    for (size_t i = 0; i < directories.size(); ++i) {
      const auto seeded =
          write(i, [&](const Directory& d, auto executor, auto done) { d.create_user(user_named("founder-" + std::to_string(i)), deadline, executor, done); });
      ASSERT_TRUE(seeded.done()) << seeded.why;
    }
  }

  // Registers as another build, or the fold of a split, leaves them.
  void put_raw(std::vector<dagda::heads::RegisterOp> ops) {
    const auto wrote = call<dagda::RegisterEvidence>(
        world, [&](auto executor, auto done) { stores.api(0).registers().commit(at(0).space(), std::move(ops), deadline, executor, done); });
    ASSERT_TRUE(wrote && wrote->mutation.finished);
  }

  // What was read, under another name.
  static User renamed_to(const Named<User>& read, std::string name) {
    auto out = read.entry.record;
    out.name = std::move(name);
    return out;
  }

  static Token token_of(const UserId& user, std::string name) {
    Token token;
    token.id = TokenId::random();
    token.user = user;
    token.name = std::move(name);
    token.secret_hash.fill(0x11);
    token.scopes = {"repo"};
    return token;
  }

  static SshKey key_of(const UserId& user, uint8_t seed) {
    SshKey key;
    key.blob = {0, 0, 0, 11, 's', 's', 'h', '-', 'e', 'd', '2', '5', '5', '1', '9', seed};
    key.fingerprint = dannan::identity::sha256(key.blob).bytes;
    key.user = user;
    key.algorithm = "ssh-ed25519";
    return key;
  }

  std::vector<Token> tokens_of(const UserId& user, size_t limit) {
    std::vector<Token> out;
    for (auto& entry : every_page<Entry<Token>>(world, limit, [&](const auto& after, size_t most, auto executor, auto done) {
           at(0).tokens_of(user, after ? TokenId::parse(*after) : std::nullopt, most, deadline, executor, done);
         }))
      out.push_back(std::move(entry.record));
    return out;
  }

  std::vector<SshKey> keys_of(const UserId& user, size_t limit) {
    std::vector<SshKey> out;
    for (auto& entry : every_page<Entry<SshKey>>(
             world, limit, [&](const auto& after, size_t most, auto executor, auto done) { at(0).keys_of(user, after, most, deadline, executor, done); }))
      out.push_back(std::move(entry.record));
    return out;
  }

  static Repo repo_of(const Owner& owner, std::string name) {
    Repo repo;
    repo.id = RepoId::random();
    repo.owner = owner;
    repo.name = std::move(name);
    return repo;
  }

  std::vector<Named<Repo>> repos_of(const Owner& owner, size_t limit) {
    return every_page<Named<Repo>>(
        world, limit, [&](const auto& after, size_t most, auto executor, auto done) { at(0).repos_of(owner, after, most, deadline, executor, done); });
  }

  // Every page of the walk over `what`: how many entries it wrote.
  size_t walk(Owned what, size_t limit) {
    size_t written = 0;
    std::optional<std::string> after;
    for (int page = 0; page < 100; ++page) {
      const auto got = call<Indexed>(world, [&](auto executor, auto done) { at(0).index_owned(what, after, limit, deadline, executor, done); });
      if (!got || !got->finished) {
        ADD_FAILURE() << "the walk stopped: " << (got ? got->why : "never answered");
        return written;
      }
      written += got->written;
      if (got->complete) return written;
      after = got->next;
    }
    ADD_FAILURE() << "the walk never ended";
    return written;
  }

  World world;
  SimNodes nodes;
  dagda::test::SimStore stores;
  std::vector<std::shared_ptr<const Directory>> directories;
};

TEST_F(DirectoryTest, AUserWrittenOnOneNodeIsReadOnAnother) {
  const auto ada = user_named("Ada");
  const auto made = write(0, [&](const Directory& d, auto executor, auto done) { d.create_user(ada, deadline, executor, done); });
  ASSERT_TRUE(made.done()) << made.why;

  const auto here = read_user(0, ada.id);
  ASSERT_TRUE(here && here->finished && here->value) << (here ? here->why : "never answered");
  EXPECT_EQ(here->value->entry.record, ada);
  EXPECT_TRUE(here->value->holds_name);

  const auto there = eventually<Named<User>>(
      2, [&](auto executor, auto done) { at(2).user(ada.id, deadline, executor, done); }, [](const auto& got) { return got.value.has_value(); });
  ASSERT_TRUE(there && there->value) << "node 2 never read node 0's user";
  EXPECT_EQ(there->value->entry.record, ada);
  EXPECT_TRUE(there->value->holds_name);

  const auto holder = call<Found<Owner>>(world, [&](auto executor, auto done) { at(2).owner("ADA", deadline, executor, done); });
  ASSERT_TRUE(holder && holder->finished && holder->value);
  EXPECT_EQ(*holder->value, Owner::of(ada.id));
}

TEST_F(DirectoryTest, NothingFoundIsAFinishedReadWithNoValue) {
  // Before anything is written, no head is decoded and nothing can be read: that read fails,
  // saying so. Once the space holds a head, a register it lacks reads as nothing.
  const auto before = read_user(1, UserId::random());
  ASSERT_TRUE(before);
  EXPECT_FALSE(before->finished);
  EXPECT_FALSE(before->why.empty());
  ASSERT_TRUE(write(1, [&](const Directory& d, auto executor, auto done) { d.create_user(user_named("ada"), deadline, executor, done); }).done());
  const auto none = read_user(1, UserId::random());
  ASSERT_TRUE(none && none->finished) << (none ? none->why : "never answered");
  EXPECT_FALSE(none->value);
  const auto nobody = call<Found<Owner>>(world, [&](auto executor, auto done) { at(1).owner("nobody", deadline, executor, done); });
  ASSERT_TRUE(nobody && nobody->finished);
  EXPECT_FALSE(nobody->value);
}

TEST_F(DirectoryTest, ANameIsGivenOnceInAnyCase) {
  const auto ada = user_named("ada");
  ASSERT_TRUE(write(0, [&](const Directory& d, auto executor, auto done) { d.create_user(ada, deadline, executor, done); }).done());
  const auto other = user_named("ADA");
  const auto refused = write(0, [&](const Directory& d, auto executor, auto done) { d.create_user(other, deadline, executor, done); });
  EXPECT_EQ(refused.outcome, Written::Outcome::conflict);
  EXPECT_EQ(refused.conflict, owner_name_key("ada"));
  // All or nothing: the refused user's record was not written either.
  const auto none = read_user(0, other.id);
  ASSERT_TRUE(none && none->finished);
  EXPECT_FALSE(none->value);

  // An organisation is an owner too.
  const Org org{OrgId::random(), "Ada", "", 0};
  const auto org_refused = write(0, [&](const Directory& d, auto executor, auto done) { d.create_org(org, ada.id, deadline, executor, done); });
  EXPECT_EQ(org_refused.outcome, Written::Outcome::conflict);
}

// Design, section 5: the last writer's record stands. A space that kept both writes
// would hold the other beside it for a settling that nothing here does.
TEST_F(DirectoryTest, OfTwoWritesASplitKeptApartOneIsKept) {
  found_everywhere();
  const auto ada = user_named("ada");
  ASSERT_TRUE(write(0, [&](const Directory& d, auto executor, auto done) { d.create_user(ada, deadline, executor, done); }).done());
  const auto known = eventually<Named<User>>(
      2, [&](auto executor, auto done) { at(2).user(ada.id, deadline, executor, done); }, [](const auto& got) { return got.value.has_value(); });
  ASSERT_TRUE(known && known->value);
  nodes.network().partition({{0}, {1, 2}});
  std::vector<User> edits;
  for (const size_t i : {0u, 2u}) {
    const auto read = read_user(i, ada.id);
    ASSERT_TRUE(read && read->value);
    edits.push_back(read->value->entry.record);
    edits.back().full_name = "Edited on " + std::to_string(i);
    ASSERT_TRUE(write(i, [&](const Directory& d, auto executor, auto done) { d.change_user(*read->value, edits.back(), deadline, executor, done); }).done());
  }
  nodes.network().heal();
  // Something only node 2 wrote says that node 0 has its head.
  const auto marker = user_named("marker");
  ASSERT_TRUE(write(2, [&](const Directory& d, auto executor, auto done) { d.create_user(marker, deadline, executor, done); }).done());
  const auto heard = eventually<Named<User>>(
      0, [&](auto executor, auto done) { at(0).user(marker.id, deadline, executor, done); }, [](const auto& got) { return got.value.has_value(); });
  ASSERT_TRUE(heard && heard->value);
  const auto stands = call<dagda::RegisterRead>(
      world, [&](auto executor, auto done) { stores.api(0).registers().get(at(0).space(), user_key(ada.id), deadline, executor, done); });
  ASSERT_TRUE(stands && stands->finished && stands->value);
  EXPECT_TRUE(stands->value->siblings.empty());
  EXPECT_TRUE(stands->value->value == encode(edits[0]) || stands->value->value == encode(edits[1]));
}

TEST_F(DirectoryTest, ANameGivenTwiceAcrossASplitIsHeldByOneAfterTheFold) {
  // The space is past its founding on every node before the split: the first commit into a
  // fresh space surveys its peers to find or found it (Dagda, 2026-11-30), and in a split
  // that survey waits on the peers it cannot reach. Once founded, a commit asks no peer.
  for (size_t i = 0; i < 3; ++i) {
    const auto seeded =
        write(i, [&](const Directory& d, auto executor, auto done) { d.create_user(user_named("seed-" + std::to_string(i)), deadline, executor, done); });
    ASSERT_TRUE(seeded.done()) << seeded.why;
  }
  nodes.network().partition({{0}, {1, 2}});
  const auto first = user_named("grace");
  const auto second = user_named("Grace");
  const auto made_first = write(0, [&](const Directory& d, auto executor, auto done) { d.create_user(first, deadline, executor, done); });
  ASSERT_TRUE(made_first.done()) << made_first.why << "; node 0's clock in bounds: " << nodes.node(0).context().nodes().clock_in_bounds();
  const auto made_second = write(1, [&](const Directory& d, auto executor, auto done) { d.create_user(second, deadline, executor, done); });
  ASSERT_TRUE(made_second.done()) << made_second.why << "; node 1's clock in bounds: " << nodes.node(1).context().nodes().clock_in_bounds();
  nodes.network().heal();

  // Once node 2 holds both users, exactly one holds the name.
  std::optional<Found<Named<User>>> a, b;
  for (int attempt = 0; attempt < 200; ++attempt) {
    converge(2);
    a = read_user(2, first.id);
    b = read_user(2, second.id);
    if (a && a->value && b && b->value && a->value->holds_name != b->value->holds_name) break;
    dagda::test::run_paced(world, [] { return false; }, std::chrono::milliseconds(50));
  }
  ASSERT_TRUE(a && a->value && b && b->value) << "node 2 never held both users";
  EXPECT_NE(a->value->holds_name, b->value->holds_name);
  const auto holder = call<Found<Owner>>(world, [&](auto executor, auto done) { at(2).owner("grace", deadline, executor, done); });
  ASSERT_TRUE(holder && holder->value);
  EXPECT_EQ(*holder->value, Owner::of(a->value->holds_name ? first.id : second.id));

  // The one that lost is renamed, and then holds its new name.
  const auto& loser = a->value->holds_name ? *b->value : *a->value;
  const auto renamed =
      write(2, [&](const Directory& d, auto executor, auto done) { d.change_user(loser, renamed_to(loser, "grace-2"), deadline, executor, done); });
  ASSERT_TRUE(renamed.done()) << renamed.why;
  const auto after = read_user(2, loser.entry.record.id);
  ASSERT_TRUE(after && after->value);
  EXPECT_EQ(after->value->entry.record.name, "grace-2");
  EXPECT_TRUE(after->value->holds_name);
}

TEST_F(DirectoryTest, AUsersWholeRecordChangesInOneCommit) {
  const auto ada = user_named("ada");
  const auto bob = user_named("bob");
  ASSERT_TRUE(write(0, [&](const Directory& d, auto executor, auto done) { d.create_user(ada, deadline, executor, done); }).done());
  ASSERT_TRUE(write(0, [&](const Directory& d, auto executor, auto done) { d.create_user(bob, deadline, executor, done); }).done());
  const auto read = read_user(0, ada.id);
  ASSERT_TRUE(read && read->value);

  // A taken name refuses the rest with it.
  auto changed = read->value->entry.record;
  changed.name = "bob";
  changed.email = "ada@example.org";
  const auto taken = write(0, [&](const Directory& d, auto executor, auto done) { d.change_user(*read->value, changed, deadline, executor, done); });
  EXPECT_EQ(taken.outcome, Written::Outcome::conflict);
  auto now = read_user(0, ada.id);
  ASSERT_TRUE(now && now->value);
  EXPECT_EQ(now->value->entry.record, read->value->entry.record);

  changed.name = "lovelace";
  changed.admin = true;
  changed.state = UserState::suspended;
  ASSERT_TRUE(write(0, [&](const Directory& d, auto executor, auto done) { d.change_user(*read->value, changed, deadline, executor, done); }).done());
  now = read_user(0, ada.id);
  ASSERT_TRUE(now && now->value);
  EXPECT_EQ(now->value->entry.record, changed);
  EXPECT_TRUE(now->value->holds_name);

  auto another = changed;
  another.id = UserId::random();
  EXPECT_THROW(at(0).change_user(*now->value, another, deadline, world.io.get_executor(), [](Written) {}), std::invalid_argument);
  another = changed;
  another.name = "not a name";
  EXPECT_THROW(at(0).change_user(*now->value, another, deadline, world.io.get_executor(), [](Written) {}), std::invalid_argument);
}

TEST_F(DirectoryTest, ADeletedUserTakesItsNameTokensAndKeysWithIt) {
  const auto ada = user_named("ada");
  const auto bob = user_named("bob");
  ASSERT_TRUE(write(0, [&](const Directory& d, auto executor, auto done) { d.create_user(ada, deadline, executor, done); }).done());
  ASSERT_TRUE(write(0, [&](const Directory& d, auto executor, auto done) { d.create_user(bob, deadline, executor, done); }).done());
  const auto token = token_of(ada.id, "one"), another = token_of(ada.id, "two"), bobs = token_of(bob.id, "his");
  const auto key = key_of(ada.id, 1), bobs_key = key_of(bob.id, 2);
  for (const auto& each : {token, another, bobs})
    ASSERT_TRUE(write(0, [&](const Directory& d, auto executor, auto done) { d.add_token(each, deadline, executor, done); }).done());
  for (const auto& each : {key, bobs_key})
    ASSERT_TRUE(write(0, [&](const Directory& d, auto executor, auto done) { d.add_key(each, deadline, executor, done); }).done());
  const auto read = read_user(0, ada.id);
  ASSERT_TRUE(read && read->value);

  // From a stale read nothing goes.
  auto changed = read->value->entry.record;
  changed.email = "ada@example.org";
  ASSERT_TRUE(write(0, [&](const Directory& d, auto executor, auto done) { d.change_user(*read->value, changed, deadline, executor, done); }).done());
  EXPECT_EQ(write(0, [&](const Directory& d, auto executor, auto done) { d.delete_user(*read->value, deadline, executor, done); }).outcome,
            Written::Outcome::conflict);
  EXPECT_EQ(tokens_of(ada.id, 100).size(), 2u);

  const auto now = read_user(0, ada.id);
  ASSERT_TRUE(now && now->value);
  const auto deleted = write(0, [&](const Directory& d, auto executor, auto done) { d.delete_user(*now->value, deadline, executor, done); });
  ASSERT_TRUE(deleted.done()) << deleted.why << deleted.conflict;
  const auto gone = read_user(0, ada.id);
  ASSERT_TRUE(gone && gone->finished);
  EXPECT_FALSE(gone->value);
  for (const auto& each : {token, another}) {
    const auto held = call<Found<Token>>(world, [&](auto executor, auto done) { at(0).token(each.id, deadline, executor, done); });
    ASSERT_TRUE(held && held->finished);
    EXPECT_FALSE(held->value);
  }
  const auto held = call<Found<Entry<SshKey>>>(world, [&](auto executor, auto done) { at(0).key(key.fingerprint, deadline, executor, done); });
  ASSERT_TRUE(held && held->finished);
  EXPECT_FALSE(held->value);
  EXPECT_EQ(tokens_of(bob.id, 100).size(), 1u);
  EXPECT_EQ(keys_of(bob.id, 100).size(), 1u);
  // Nothing was left under its index: what is there names records that are gone.
  EXPECT_TRUE(tokens_of(ada.id, 100).empty());
  EXPECT_TRUE(keys_of(ada.id, 100).empty());
  // Its name is free.
  EXPECT_TRUE(write(0, [&](const Directory& d, auto executor, auto done) { d.create_user(user_named("ada"), deadline, executor, done); }).done());
}

TEST_F(DirectoryTest, AUserWhoOwnsARepositoryIsNotDeleted) {
  const auto ada = user_named("ada");
  ASSERT_TRUE(write(0, [&](const Directory& d, auto executor, auto done) { d.create_user(ada, deadline, executor, done); }).done());
  Repo repo;
  repo.id = RepoId::random();
  repo.owner = Owner::of(ada.id);
  repo.name = "engine";
  ASSERT_TRUE(write(0, [&](const Directory& d, auto executor, auto done) { d.create_repo(repo, deadline, executor, done); }).done());
  const auto read = read_user(0, ada.id);
  ASSERT_TRUE(read && read->value);
  const auto refused = write(0, [&](const Directory& d, auto executor, auto done) { d.delete_user(*read->value, deadline, executor, done); });
  EXPECT_EQ(refused.outcome, Written::Outcome::conflict);
  EXPECT_EQ(refused.conflict, repo_name_key(repo.owner, repo.name));
  const auto now = read_user(0, ada.id);
  ASSERT_TRUE(now && now->value);
  EXPECT_TRUE(now->value->holds_name);
}

TEST_F(DirectoryTest, ARenameFreesTheOldName) {
  const auto ada = user_named("ada");
  ASSERT_TRUE(write(0, [&](const Directory& d, auto executor, auto done) { d.create_user(ada, deadline, executor, done); }).done());
  const auto read = read_user(0, ada.id);
  ASSERT_TRUE(read && read->value);
  ASSERT_TRUE(write(0, [&](const Directory& d, auto executor, auto done) {
                d.change_user(*read->value, renamed_to(*read->value, "lovelace"), deadline, executor, done);
              }).done());

  const auto old_name = call<Found<Owner>>(world, [&](auto executor, auto done) { at(0).owner("ada", deadline, executor, done); });
  ASSERT_TRUE(old_name && old_name->finished);
  EXPECT_FALSE(old_name->value);
  const auto new_name = call<Found<Owner>>(world, [&](auto executor, auto done) { at(0).owner("lovelace", deadline, executor, done); });
  ASSERT_TRUE(new_name && new_name->value);
  EXPECT_EQ(*new_name->value, Owner::of(ada.id));

  // A rename from a stale read is refused: the user has moved on since.
  const auto stale = write(
      0, [&](const Directory& d, auto executor, auto done) { d.change_user(*read->value, renamed_to(*read->value, "countess"), deadline, executor, done); });
  EXPECT_EQ(stale.outcome, Written::Outcome::conflict);

  // A change of case keeps the one register.
  const auto now = read_user(0, ada.id);
  ASSERT_TRUE(now && now->value);
  ASSERT_TRUE(write(0, [&](const Directory& d, auto executor, auto done) {
                d.change_user(*now->value, renamed_to(*now->value, "Lovelace"), deadline, executor, done);
              }).done());
  const auto cased = read_user(0, ada.id);
  ASSERT_TRUE(cased && cased->value);
  EXPECT_EQ(cased->value->entry.record.name, "Lovelace");
  EXPECT_TRUE(cased->value->holds_name);
}

TEST_F(DirectoryTest, AnOrganisationsCreatorIsItsOwner) {
  const auto ada = user_named("ada");
  const auto bob = user_named("bob");
  const Org org{OrgId::random(), "forge", "Smiths", 0};
  ASSERT_TRUE(write(0, [&](const Directory& d, auto executor, auto done) { d.create_org(org, ada.id, deadline, executor, done); }).done());
  ASSERT_TRUE(write(0, [&](const Directory& d, auto executor, auto done) { d.set_member(org.id, bob.id, Member{}, deadline, executor, done); }).done());

  const auto read = call<Found<Named<Org>>>(world, [&](auto executor, auto done) { at(0).org(org.id, deadline, executor, done); });
  ASSERT_TRUE(read && read->value);
  EXPECT_EQ(read->value->entry.record, org);
  EXPECT_TRUE(read->value->holds_name);

  const auto owner = call<Found<Member>>(world, [&](auto executor, auto done) { at(0).member(org.id, ada.id, deadline, executor, done); });
  ASSERT_TRUE(owner && owner->value);
  EXPECT_EQ(owner->value->role, OrgRole::owner);
  const auto member = call<Found<Member>>(world, [&](auto executor, auto done) { at(0).member(org.id, bob.id, deadline, executor, done); });
  ASSERT_TRUE(member && member->value);
  EXPECT_EQ(member->value->role, OrgRole::member);

  ASSERT_TRUE(write(0, [&](const Directory& d, auto executor, auto done) { d.remove_member(org.id, bob.id, deadline, executor, done); }).done());
  const auto gone = call<Found<Member>>(world, [&](auto executor, auto done) { at(0).member(org.id, bob.id, deadline, executor, done); });
  ASSERT_TRUE(gone && gone->finished);
  EXPECT_FALSE(gone->value);
}

TEST_F(DirectoryTest, MembersAreListedInPages) {
  const auto ada = user_named("ada");
  const auto bob = user_named("bob");
  const Org org{OrgId::random(), "forge", "Smiths", 0};
  ASSERT_TRUE(write(0, [&](const Directory& d, auto executor, auto done) { d.create_org(org, ada.id, deadline, executor, done); }).done());
  ASSERT_TRUE(write(0, [&](const Directory& d, auto executor, auto done) { d.set_member(org.id, bob.id, Member{}, deadline, executor, done); }).done());

  const auto listed =
      call<Listed<std::pair<UserId, Member>>>(world, [&](auto executor, auto done) { at(0).members(org.id, std::nullopt, 100, deadline, executor, done); });
  ASSERT_TRUE(listed && listed->finished) << (listed ? listed->why : "never answered");
  EXPECT_TRUE(listed->complete) << "stopped: " << static_cast<int>(listed->stopped);
  ASSERT_EQ(listed->items.size(), 2u);
  for (const auto& [user, member] : listed->items) EXPECT_EQ(member.role, user == ada.id ? OrgRole::owner : OrgRole::member);

  // Paged one at a time, the cursor carries on to the end.
  std::vector<UserId> paged;
  std::optional<std::string> from;
  for (int page = 0; page < 10; ++page) {
    const auto got =
        call<Listed<std::pair<UserId, Member>>>(world, [&](auto executor, auto done) { at(0).members(org.id, from, 1, deadline, executor, done); });
    ASSERT_TRUE(got && got->finished);
    for (const auto& item : got->items) paged.push_back(item.first);
    if (got->complete) break;
    from = got->next;
  }
  EXPECT_EQ(paged.size(), 2u);
}

// The record changes under its id, and a new name frees the old one, in one commit.
TEST_F(DirectoryTest, ARepositoryIsChangedAndRenamed) {
  const auto ada = user_named("ada");
  ASSERT_TRUE(write(0, [&](const Directory& d, auto executor, auto done) { d.create_user(ada, deadline, executor, done); }).done());
  Repo forge;
  forge.id = RepoId::random();
  forge.owner = Owner::of(ada.id);
  forge.name = "forge";
  auto other = forge;
  other.id = RepoId::random();
  other.name = "anvil";
  for (const auto& repo : {forge, other})
    ASSERT_TRUE(write(0, [&](const Directory& d, auto executor, auto done) { d.create_repo(repo, deadline, executor, done); }).done());
  const auto read = [&] { return call<Found<Named<Repo>>>(world, [&](auto executor, auto done) { at(0).named_repo(forge.id, deadline, executor, done); }); };
  const auto at_path = [&](const std::string& name) {
    return call<Found<Entry<Repo>>>(world, [&](auto executor, auto done) { at(0).repo_at_path("ada", name, deadline, executor, done); });
  };
  const auto update = [&](const Named<Repo>& from, const Repo& to) {
    return write(0, [&](const Directory& d, auto executor, auto done) { d.update_repo(from, to, deadline, executor, done); });
  };

  const auto first = read();
  ASSERT_TRUE(first && first->value) << (first ? first->why : "never answered");
  EXPECT_EQ(first->value->entry.record, forge);
  EXPECT_TRUE(first->value->holds_name);
  auto wanted = forge;
  wanted.description = "Where it is made";
  wanted.visibility = Visibility::public_;
  ASSERT_TRUE(update(*first->value, wanted).done());
  auto found = at_path("forge");
  ASSERT_TRUE(found && found->value);
  EXPECT_EQ(found->value->record, wanted);

  // What was read is no longer so, whether or not the name would change.
  EXPECT_EQ(update(*first->value, forge).outcome, Written::Outcome::conflict);

  // A name another repository holds, in any case: nothing changes.
  const auto second = read();
  ASSERT_TRUE(second && second->value);
  auto taken = wanted;
  taken.name = "ANVIL";
  taken.description = "lost";
  EXPECT_EQ(update(*second->value, taken).outcome, Written::Outcome::conflict);
  EXPECT_EQ(at_path("anvil")->value->record, other);
  EXPECT_EQ(at_path("forge")->value->record, wanted);

  wanted.name = "smithy";
  ASSERT_TRUE(update(*second->value, wanted).done());
  found = at_path("smithy");
  ASSERT_TRUE(found && found->value);
  EXPECT_EQ(found->value->record, wanted);
  const auto old = at_path("forge");
  ASSERT_TRUE(old && old->finished);
  EXPECT_FALSE(old->value);

  // A change of case keeps the one register.
  const auto third = read();
  ASSERT_TRUE(third && third->value);
  wanted.name = "Smithy";
  ASSERT_TRUE(update(*third->value, wanted).done());
  const auto cased = read();
  ASSERT_TRUE(cased && cased->value);
  EXPECT_EQ(cased->value->entry.record, wanted);
  EXPECT_TRUE(cased->value->holds_name);
  EXPECT_EQ(at_path("smithy")->value->record, wanted);

  // Its id, its owner, its object format and when it was made are what it is.
  auto moved = wanted;
  moved.id = RepoId::random();
  EXPECT_THROW(at(0).update_repo(*cased->value, moved, deadline, world.io.get_executor(), [](Written) {}), std::invalid_argument);
  auto nameless = wanted;
  nameless.name = "a/b";
  EXPECT_THROW(at(0).update_repo(*cased->value, nameless, deadline, world.io.get_executor(), [](Written) {}), std::invalid_argument);
}

// Two repositories made with one name on two sides of a split: one holds it,
// and renaming the other leaves the name with its holder.
TEST_F(DirectoryTest, ARepositoryThatLostItsNameIsRenamedAndTakesNoOthers) {
  const auto ada = user_named("ada");
  ASSERT_TRUE(write(0, [&](const Directory& d, auto executor, auto done) { d.create_user(ada, deadline, executor, done); }).done());
  Repo holder, loser;
  for (auto* repo : {&holder, &loser}) {
    repo->id = RepoId::random();
    repo->owner = Owner::of(ada.id);
    repo->name = "forge";
  }
  ASSERT_TRUE(write(0, [&](const Directory& d, auto executor, auto done) { d.create_repo(holder, deadline, executor, done); }).done());
  // The loser's record as the fold leaves it: there, its name another's.
  const auto left = call<dagda::RegisterEvidence>(world, [&](auto executor, auto done) {
    stores.api(0).registers().commit(at(0).space(), {dagda::heads::RegisterOp::put(repo_key(loser.id), encode(loser))}, deadline, executor, done);
  });
  ASSERT_TRUE(left && left->mutation.finished);

  const auto read = call<Found<Named<Repo>>>(world, [&](auto executor, auto done) { at(0).named_repo(loser.id, deadline, executor, done); });
  ASSERT_TRUE(read && read->value) << (read ? read->why : "never answered");
  EXPECT_FALSE(read->value->holds_name);
  auto wanted = loser;
  wanted.name = "forge-2";
  ASSERT_TRUE(write(0, [&](const Directory& d, auto executor, auto done) { d.update_repo(*read->value, wanted, deadline, executor, done); }).done());
  for (const auto& repo : {holder, wanted}) {
    const auto found = call<Found<Entry<Repo>>>(world, [&](auto executor, auto done) { at(0).repo_at_path("ada", repo.name, deadline, executor, done); });
    ASSERT_TRUE(found && found->value) << repo.name;
    EXPECT_EQ(found->value->record, repo);
  }
}

// A repository deleted is gone from every read, its name free, in one commit
// that marks it for the purge of what it held.
TEST_F(DirectoryTest, ARepositoryIsDeletedAndMarkedForItsPurge) {
  const auto ada = user_named("ada");
  ASSERT_TRUE(write(0, [&](const Directory& d, auto executor, auto done) { d.create_user(ada, deadline, executor, done); }).done());
  Repo forge;
  forge.id = RepoId::random();
  forge.owner = Owner::of(ada.id);
  forge.name = "Forge";
  const auto create = [&](const Repo& repo) {
    return write(0, [&](const Directory& d, auto executor, auto done) { d.create_repo(repo, deadline, executor, done); });
  };
  const auto read = [&](const RepoId& id) {
    return call<Found<Named<Repo>>>(world, [&](auto executor, auto done) { at(0).named_repo(id, deadline, executor, done); });
  };
  const auto remove = [&](const Named<Repo>& from, int64_t when) {
    return write(0, [&](const Directory& d, auto executor, auto done) { d.delete_repo(from, when, deadline, executor, done); });
  };
  const auto at_path = [&] {
    return call<Found<Entry<Repo>>>(world, [&](auto executor, auto done) { at(0).repo_at_path("ada", "forge", deadline, executor, done); });
  };
  const auto marked = [&] {
    return every_page<Entry<DeletedRepo>>(world, 1, [&](const auto& after, size_t most, auto executor, auto done) {
      at(0).deleted_repos(after ? RepoId::parse(*after) : std::nullopt, most, deadline, executor, done);
    });
  };
  ASSERT_TRUE(create(forge).done());
  EXPECT_TRUE(marked().empty());

  // Changed since it was read: not deleted, and not marked.
  const auto stale = read(forge.id);
  ASSERT_TRUE(stale && stale->value) << (stale ? stale->why : "never answered");
  auto changed = forge;
  changed.description = "Where it is made";
  ASSERT_TRUE(write(0, [&](const Directory& d, auto executor, auto done) { d.update_repo(*stale->value, changed, deadline, executor, done); }).done());
  EXPECT_EQ(remove(*stale->value, 5).outcome, Written::Outcome::conflict);
  EXPECT_TRUE(marked().empty());
  ASSERT_TRUE(at_path() && at_path()->value);

  const auto now = read(forge.id);
  ASSERT_TRUE(now && now->value);
  ASSERT_TRUE(remove(*now->value, 7).done());
  const auto gone = read(forge.id);
  ASSERT_TRUE(gone && gone->finished);
  EXPECT_FALSE(gone->value);
  const auto nothing = at_path();
  ASSERT_TRUE(nothing && nothing->finished);
  EXPECT_FALSE(nothing->value);
  const auto first = marked();
  ASSERT_EQ(first.size(), 1u);
  EXPECT_EQ(first[0].record, (DeletedRepo{forge.id, 7}));

  // Its name is another's to take, which its own deletion then frees too.
  auto next = forge;
  next.id = RepoId::random();
  ASSERT_TRUE(create(next).done());
  ASSERT_TRUE(at_path() && at_path()->value);
  EXPECT_EQ(at_path()->value->record, next);
  const auto again = read(next.id);
  ASSERT_TRUE(again && again->value);
  ASSERT_TRUE(remove(*again->value, 9).done());
  auto both = marked();
  ASSERT_EQ(both.size(), 2u);

  // The purge done, its marker goes, if it is still the one that was read.
  const auto forget = [&](const Entry<DeletedRepo>& marker) {
    return write(0, [&](const Directory& d, auto executor, auto done) { d.forget_deleted_repo(marker, deadline, executor, done); });
  };
  ASSERT_TRUE(forget(both[0]).done());
  const auto left = marked();
  ASSERT_EQ(left.size(), 1u);
  EXPECT_EQ(left[0].record, both[1].record);
  EXPECT_EQ(forget(both[0]).outcome, Written::Outcome::conflict);
}

// One marker is read by its repository's id, as the purge reads it before it
// touches anything: none for a repository that was not deleted.
TEST_F(DirectoryTest, ADeletedRepositorysMarkerIsReadByItsId) {
  const auto ada = user_named("ada");
  ASSERT_TRUE(write(0, [&](const Directory& d, auto executor, auto done) { d.create_user(ada, deadline, executor, done); }).done());
  Repo forge;
  forge.id = RepoId::random();
  forge.owner = Owner::of(ada.id);
  forge.name = "forge";
  ASSERT_TRUE(write(0, [&](const Directory& d, auto executor, auto done) { d.create_repo(forge, deadline, executor, done); }).done());
  const auto marker = [&] {
    return call<Found<Entry<DeletedRepo>>>(world, [&](auto executor, auto done) { at(0).deleted_repo(forge.id, deadline, executor, done); });
  };
  const auto before = marker();
  ASSERT_TRUE(before && before->finished) << (before ? before->why : "never answered");
  EXPECT_FALSE(before->value);

  const auto read = call<Found<Named<Repo>>>(world, [&](auto executor, auto done) { at(0).named_repo(forge.id, deadline, executor, done); });
  ASSERT_TRUE(read && read->value);
  ASSERT_TRUE(write(0, [&](const Directory& d, auto executor, auto done) { d.delete_repo(*read->value, 7, deadline, executor, done); }).done());
  const auto after = marker();
  ASSERT_TRUE(after && after->value) << (after ? after->why : "never answered");
  EXPECT_EQ(after->value->record, (DeletedRepo{forge.id, 7}));

  // A register that is no marker fails the read, naming its key; what was
  // read before it no longer stands.
  const auto broken = call<dagda::RegisterEvidence>(world, [&](auto executor, auto done) {
    stores.api(0).registers().commit(at(0).space(), {dagda::heads::RegisterOp::put(deleted_repo_key(forge.id), {0xff})}, deadline, executor, done);
  });
  ASSERT_TRUE(broken && broken->mutation.finished);
  const auto unread = marker();
  ASSERT_TRUE(unread);
  EXPECT_FALSE(unread->finished);
  EXPECT_NE(unread->why.find(deleted_repo_key(forge.id)), std::string::npos) << unread->why;
  EXPECT_EQ(write(0, [&](const Directory& d, auto executor, auto done) { d.forget_deleted_repo(*after->value, deadline, executor, done); }).outcome,
            Written::Outcome::conflict);
}

// A repository that lost its name is deleted without freeing its holder's.
TEST_F(DirectoryTest, DeletingARepositoryThatLostItsNameLeavesTheNameWithItsHolder) {
  const auto ada = user_named("ada");
  ASSERT_TRUE(write(0, [&](const Directory& d, auto executor, auto done) { d.create_user(ada, deadline, executor, done); }).done());
  Repo holder, loser;
  for (auto* repo : {&holder, &loser}) {
    repo->id = RepoId::random();
    repo->owner = Owner::of(ada.id);
    repo->name = "forge";
  }
  ASSERT_TRUE(write(0, [&](const Directory& d, auto executor, auto done) { d.create_repo(holder, deadline, executor, done); }).done());
  const auto left = call<dagda::RegisterEvidence>(world, [&](auto executor, auto done) {
    stores.api(0).registers().commit(at(0).space(), {dagda::heads::RegisterOp::put(repo_key(loser.id), encode(loser))}, deadline, executor, done);
  });
  ASSERT_TRUE(left && left->mutation.finished);
  const auto read = call<Found<Named<Repo>>>(world, [&](auto executor, auto done) { at(0).named_repo(loser.id, deadline, executor, done); });
  ASSERT_TRUE(read && read->value) << (read ? read->why : "never answered");
  ASSERT_TRUE(write(0, [&](const Directory& d, auto executor, auto done) { d.delete_repo(*read->value, 3, deadline, executor, done); }).done());
  const auto found = call<Found<Entry<Repo>>>(world, [&](auto executor, auto done) { at(0).repo_at_path("ada", "forge", deadline, executor, done); });
  ASSERT_TRUE(found && found->value);
  EXPECT_EQ(found->value->record, holder);
}

// The users given access to a repository, in pages, and taken away together.
TEST_F(DirectoryTest, ARepositorysAccessIsListedAndRemovedTogether) {
  const auto repo = RepoId::random();
  const auto other = RepoId::random();
  std::vector<UserId> users;
  for (int i = 0; i < 3; ++i) {
    users.push_back(UserId::random());
    for (const auto& to : {repo, other})
      ASSERT_TRUE(write(0, [&](const Directory& d, auto executor, auto done) {
                    d.set_access(to, users.back(), {AccessLevel::write}, deadline, executor, done);
                  }).done());
  }
  std::sort(users.begin(), users.end(), [](const UserId& a, const UserId& b) { return a.bytes < b.bytes; });
  const auto listed = [&](const RepoId& of, size_t limit) {
    std::vector<UserId> out;
    for (const auto& [user, access] : every_page<std::pair<UserId, Access>>(world, limit, [&](const auto& after, size_t most, auto executor, auto done) {
           at(0).accesses(of, after ? UserId::parse(*after) : std::nullopt, most, deadline, executor, done);
         })) {
      EXPECT_EQ(access.level, AccessLevel::write);
      out.push_back(user);
    }
    return out;
  };
  for (const size_t limit : {1u, 2u, 100u}) EXPECT_EQ(listed(repo, limit), users) << "in pages of " << limit;
  ASSERT_TRUE(write(0, [&](const Directory& d, auto executor, auto done) { d.remove_accesses(repo, users, deadline, executor, done); }).done());
  EXPECT_TRUE(listed(repo, 100).empty());
  EXPECT_EQ(listed(other, 100), users);
  EXPECT_THROW(at(0).remove_accesses(repo, {}, deadline, world.io.get_executor(), [](Written) {}), std::invalid_argument);
}

TEST_F(DirectoryTest, ARepositoryIsFoundByItsPath) {
  const auto ada = user_named("ada");
  const auto bob = user_named("bob");
  ASSERT_TRUE(write(0, [&](const Directory& d, auto executor, auto done) { d.create_user(ada, deadline, executor, done); }).done());
  ASSERT_TRUE(write(0, [&](const Directory& d, auto executor, auto done) { d.create_user(bob, deadline, executor, done); }).done());
  Repo repo;
  repo.id = RepoId::random();
  repo.owner = Owner::of(ada.id);
  repo.name = "Forge";
  ASSERT_TRUE(write(0, [&](const Directory& d, auto executor, auto done) { d.create_repo(repo, deadline, executor, done); }).done());

  const auto found = call<Found<Entry<Repo>>>(world, [&](auto executor, auto done) { at(0).repo_at_path("ADA", "forge", deadline, executor, done); });
  ASSERT_TRUE(found && found->finished && found->value) << (found ? found->why : "never answered");
  EXPECT_EQ(found->value->record, repo);
  const auto by_id = call<Found<Entry<Repo>>>(world, [&](auto executor, auto done) { at(0).repo(repo.id, deadline, executor, done); });
  ASSERT_TRUE(by_id && by_id->value);
  EXPECT_EQ(by_id->value->record, repo);

  for (const auto& [owner, name] : std::vector<std::pair<std::string, std::string>>{{"bob", "forge"}, {"ada", "other"}, {"nobody", "forge"}}) {
    const auto none = call<Found<Entry<Repo>>>(world, [&](auto executor, auto done) { at(0).repo_at_path(owner, name, deadline, executor, done); });
    ASSERT_TRUE(none && none->finished);
    EXPECT_FALSE(none->value) << owner << "/" << name;
  }

  // One name under one owner, in any case; the same name under another owner is another repository.
  auto again = repo;
  again.id = RepoId::random();
  again.name = "FORGE";
  EXPECT_EQ(write(0, [&](const Directory& d, auto executor, auto done) { d.create_repo(again, deadline, executor, done); }).outcome,
            Written::Outcome::conflict);
  again.owner = Owner::of(bob.id);
  EXPECT_TRUE(write(0, [&](const Directory& d, auto executor, auto done) { d.create_repo(again, deadline, executor, done); }).done());
}

TEST_F(DirectoryTest, UsersAreListedInPagesInOrderOfId) {
  std::vector<User> made;
  for (const auto* name : {"ada", "Bob", "cleo"}) {
    made.push_back(user_named(name));
    ASSERT_TRUE(write(0, [&](const Directory& d, auto executor, auto done) { d.create_user(made.back(), deadline, executor, done); }).done());
  }
  // Organisations are owners, not users: none is listed.
  const Org org{OrgId::random(), "forge", "Smiths", 0};
  ASSERT_TRUE(write(0, [&](const Directory& d, auto executor, auto done) { d.create_org(org, made[0].id, deadline, executor, done); }).done());
  // One loses its name to another, as the fold of a split leaves it: it is listed all the same.
  const auto taken = call<dagda::RegisterEvidence>(world, [&](auto executor, auto done) {
    stores.api(0).registers().commit(at(0).space(), {dagda::heads::RegisterOp::put(owner_name_key("bob"), encode(OwnerName{Owner::of(made[0].id)}))}, deadline,
                                     executor, done);
  });
  ASSERT_TRUE(taken && taken->mutation.finished);

  std::sort(made.begin(), made.end(), [](const User& a, const User& b) { return user_key(a.id) < user_key(b.id); });
  for (const size_t limit : {1u, 2u, 3u, 100u}) {
    const auto all = every_page<Named<User>>(world, limit, [&](const auto& after, size_t most, auto executor, auto done) {
      at(0).users(after ? UserId::parse(*after) : std::nullopt, most, deadline, executor, done);
    });
    ASSERT_EQ(all.size(), made.size()) << "in pages of " << limit;
    for (size_t i = 0; i < made.size(); ++i) {
      EXPECT_EQ(all[i].entry.record, made[i]);
      EXPECT_EQ(all[i].holds_name, made[i].name != "Bob");
      EXPECT_EQ(all[i].name_version.has_value(), all[i].holds_name);
    }
  }
}

TEST_F(DirectoryTest, RepositoriesAreListedByIdAndAnOwnersByName) {
  const auto ada = Owner::of(UserId::random());
  const auto forge = Owner::of(OrgId::random());
  std::vector<Repo> made;
  const auto make = [&](const Owner& owner, std::string name) {
    Repo repo;
    repo.id = RepoId::random();
    repo.owner = owner;
    repo.name = std::move(name);
    ASSERT_TRUE(write(0, [&](const Directory& d, auto executor, auto done) { d.create_repo(repo, deadline, executor, done); }).done());
    made.push_back(repo);
  };
  for (const auto* name : {"zinc", "Anvil", "hammer"}) make(ada, name);
  make(forge, "bellows");

  for (const size_t limit : {1u, 2u, 100u}) {
    const auto of_ada = every_page<Named<Repo>>(
        world, limit, [&](const auto& after, size_t most, auto executor, auto done) { at(0).repos_of(ada, after, most, deadline, executor, done); });
    ASSERT_EQ(of_ada.size(), 3u) << "in pages of " << limit;
    EXPECT_EQ(of_ada[0].entry.record.name, "Anvil");
    EXPECT_EQ(of_ada[1].entry.record.name, "hammer");
    EXPECT_EQ(of_ada[2].entry.record.name, "zinc");
    EXPECT_EQ(of_ada[1].entry.record, made[2]);
  }
  const auto of_nobody = every_page<Named<Repo>>(world, 100, [&](const auto& after, size_t most, auto executor, auto done) {
    at(0).repos_of(Owner::of(UserId::random()), after, most, deadline, executor, done);
  });
  EXPECT_TRUE(of_nobody.empty());

  std::sort(made.begin(), made.end(), [](const Repo& a, const Repo& b) { return repo_key(a.id) < repo_key(b.id); });
  for (const size_t limit : {1u, 3u, 100u}) {
    const auto all = every_page<Named<Repo>>(world, limit, [&](const auto& after, size_t most, auto executor, auto done) {
      at(0).repos(after ? RepoId::parse(*after) : std::nullopt, most, deadline, executor, done);
    });
    ASSERT_EQ(all.size(), made.size()) << "in pages of " << limit;
    for (size_t i = 0; i < made.size(); ++i) {
      EXPECT_EQ(all[i].entry.record, made[i]);
      EXPECT_TRUE(all[i].holds_name);
    }
  }
}

TEST_F(DirectoryTest, ANameWhoseRepositoryIsGoneIsNotListed) {
  const auto owner = Owner::of(UserId::random());
  std::vector<Repo> made;
  for (const auto* name : {"anvil", "bellows"}) {
    Repo repo;
    repo.id = RepoId::random();
    repo.owner = owner;
    repo.name = name;
    ASSERT_TRUE(write(0, [&](const Directory& d, auto executor, auto done) { d.create_repo(repo, deadline, executor, done); }).done());
    made.push_back(repo);
  }
  const auto gone = call<dagda::RegisterEvidence>(world, [&](auto executor, auto done) {
    stores.api(0).registers().commit(at(0).space(), {dagda::heads::RegisterOp::remove(repo_key(made[0].id))}, deadline, executor, done);
  });
  ASSERT_TRUE(gone && gone->mutation.finished);
  // One at a time, the first page is empty and still leads to the second.
  const auto all = every_page<Named<Repo>>(
      world, 1, [&](const auto& after, size_t most, auto executor, auto done) { at(0).repos_of(owner, after, most, deadline, executor, done); });
  ASSERT_EQ(all.size(), 1u);
  EXPECT_EQ(all[0].entry.record, made[1]);
}

TEST_F(DirectoryTest, AListingWithARegisterThatIsNotItsKindsRecordFails) {
  const auto id = UserId::random();
  const auto wrong = call<dagda::RegisterEvidence>(world, [&](auto executor, auto done) {
    stores.api(0).registers().commit(at(0).space(), {dagda::heads::RegisterOp::put(user_key(id), encode(Org{OrgId::random(), "forge", "", 0}))}, deadline,
                                     executor, done);
  });
  ASSERT_TRUE(wrong && wrong->mutation.finished);
  const auto listed = call<Listed<Named<User>>>(world, [&](auto executor, auto done) { at(0).users(std::nullopt, 100, deadline, executor, done); });
  ASSERT_TRUE(listed);
  EXPECT_FALSE(listed->finished);
  EXPECT_NE(listed->why.find(user_key(id)), std::string::npos) << listed->why;
}

TEST_F(DirectoryTest, AccessIsSetReadAndRemoved) {
  const auto repo = RepoId::random();
  const auto user = UserId::random();
  ASSERT_TRUE(
      write(0, [&](const Directory& d, auto executor, auto done) { d.set_access(repo, user, Access{AccessLevel::write}, deadline, executor, done); }).done());
  const auto read = call<Found<Access>>(world, [&](auto executor, auto done) { at(0).access(repo, user, deadline, executor, done); });
  ASSERT_TRUE(read && read->value);
  EXPECT_EQ(read->value->level, AccessLevel::write);
  ASSERT_TRUE(write(0, [&](const Directory& d, auto executor, auto done) { d.remove_access(repo, user, deadline, executor, done); }).done());
  const auto gone = call<Found<Access>>(world, [&](auto executor, auto done) { at(0).access(repo, user, deadline, executor, done); });
  ASSERT_TRUE(gone && gone->finished);
  EXPECT_FALSE(gone->value);
}

TEST_F(DirectoryTest, AKeyIsHeldByOneUser) {
  SshKey key;
  key.blob = {0, 0, 0, 11, 's', 's', 'h', '-', 'e', 'd', '2', '5', '5', '1', '9'};
  key.fingerprint = dannan::identity::sha256(key.blob).bytes;
  key.user = UserId::random();
  key.algorithm = "ssh-ed25519";
  ASSERT_TRUE(write(0, [&](const Directory& d, auto executor, auto done) { d.add_key(key, deadline, executor, done); }).done());
  auto stolen = key;
  stolen.user = UserId::random();
  const auto refused = write(0, [&](const Directory& d, auto executor, auto done) { d.add_key(stolen, deadline, executor, done); });
  EXPECT_EQ(refused.outcome, Written::Outcome::conflict);
  EXPECT_EQ(refused.conflict, ssh_key_key(key.fingerprint));

  const auto read = call<Found<Entry<SshKey>>>(world, [&](auto executor, auto done) { at(0).key(key.fingerprint, deadline, executor, done); });
  ASSERT_TRUE(read && read->value);
  EXPECT_EQ(read->value->record.user, key.user);
  ASSERT_TRUE(write(0, [&](const Directory& d, auto executor, auto done) { d.remove_key(*read->value, deadline, executor, done); }).done());
  EXPECT_TRUE(write(0, [&](const Directory& d, auto executor, auto done) { d.add_key(stolen, deadline, executor, done); }).done());

  // A removal goes by what was read: the key is another user's now, and stays.
  const auto late = write(0, [&](const Directory& d, auto executor, auto done) { d.remove_key(*read->value, deadline, executor, done); });
  EXPECT_EQ(late.outcome, Written::Outcome::conflict);
  EXPECT_EQ(late.conflict, ssh_key_key(key.fingerprint));
  EXPECT_TRUE(keys_of(key.user, 100).empty());
  EXPECT_EQ(keys_of(stolen.user, 100), std::vector<SshKey>{stolen});
}

TEST_F(DirectoryTest, AUsersKeysAreListedInPages) {
  const auto user = UserId::random();
  std::vector<SshKey> mine;
  for (uint8_t i = 0; i < 3; ++i) {
    mine.push_back(key_of(user, i));
    ASSERT_TRUE(write(0, [&](const Directory& d, auto executor, auto done) { d.add_key(mine.back(), deadline, executor, done); }).done());
  }
  const auto other = key_of(UserId::random(), 9);
  ASSERT_TRUE(write(0, [&](const Directory& d, auto executor, auto done) { d.add_key(other, deadline, executor, done); }).done());
  std::sort(mine.begin(), mine.end(), [](const SshKey& a, const SshKey& b) { return a.fingerprint < b.fingerprint; });
  for (const size_t limit : {1u, 2u, 100u}) EXPECT_EQ(keys_of(user, limit), mine) << "in pages of " << limit;
  EXPECT_EQ(keys_of(other.user, 100), std::vector<SshKey>{other});
  EXPECT_TRUE(keys_of(UserId::random(), 100).empty());
}

TEST_F(DirectoryTest, AUsersTokensAreListedInPages) {
  const auto ada = user_named("ada");
  std::vector<Token> mine{token_of(ada.id, "first")};
  // The first is made with its user, the others after.
  ASSERT_TRUE(write(0, [&](const Directory& d, auto executor, auto done) { d.create_user(ada, mine[0], deadline, executor, done); }).done());
  for (const auto* name : {"ci", "laptop"}) {
    mine.push_back(token_of(ada.id, name));
    ASSERT_TRUE(write(0, [&](const Directory& d, auto executor, auto done) { d.add_token(mine.back(), deadline, executor, done); }).done());
  }
  const auto other = token_of(UserId::random(), "other");
  ASSERT_TRUE(write(0, [&](const Directory& d, auto executor, auto done) { d.add_token(other, deadline, executor, done); }).done());
  std::sort(mine.begin(), mine.end(), [](const Token& a, const Token& b) { return a.id.bytes < b.id.bytes; });
  for (const size_t limit : {1u, 2u, 100u}) EXPECT_EQ(tokens_of(ada.id, limit), mine) << "in pages of " << limit;
  EXPECT_EQ(tokens_of(other.user, 100), std::vector<Token>{other});

  ASSERT_TRUE(write(0, [&](const Directory& d, auto executor, auto done) { d.remove_token(mine[1], deadline, executor, done); }).done());
  mine.erase(mine.begin() + 1);
  EXPECT_EQ(tokens_of(ada.id, 100), mine);
}

// The record is the truth: an entry left without its token, or for a key that
// is another user's, stands for nothing.
TEST_F(DirectoryTest, AnIndexEntryWithoutItsRecordIsPassedOver) {
  const auto user = UserId::random();
  const auto token = token_of(user, "ci");
  const auto key = key_of(UserId::random(), 1);
  ASSERT_TRUE(write(0, [&](const Directory& d, auto executor, auto done) { d.add_token(token, deadline, executor, done); }).done());
  ASSERT_TRUE(write(0, [&](const Directory& d, auto executor, auto done) { d.add_key(key, deadline, executor, done); }).done());
  put_raw({dagda::heads::RegisterOp::put(user_token_key(user, TokenId::random()), encode(OwnedEntry{})),
           dagda::heads::RegisterOp::put(user_ssh_key_key(user, key.fingerprint), encode(OwnedEntry{}))});
  EXPECT_EQ(tokens_of(user, 100), std::vector<Token>{token});
  EXPECT_TRUE(keys_of(user, 100).empty());
}

// A node of 0.1.1 writes no index: the walk gives its tokens, keys and
// repositories theirs, in pages, writes nothing that is there, and answers how many it wrote.
TEST_F(DirectoryTest, TheWalkIndexesWhatHasNoEntry) {
  const auto user = UserId::random();
  const auto indexed = token_of(user, "new");
  ASSERT_TRUE(write(0, [&](const Directory& d, auto executor, auto done) { d.add_token(indexed, deadline, executor, done); }).done());
  std::vector<Token> tokens{indexed};
  std::vector<SshKey> keys;
  std::vector<dagda::heads::RegisterOp> old;
  for (uint8_t i = 0; i < 3; ++i) {
    tokens.push_back(token_of(user, "old"));
    old.push_back(dagda::heads::RegisterOp::put(token_key(tokens.back().id), encode(tokens.back())));
    keys.push_back(key_of(user, i));
    old.push_back(dagda::heads::RegisterOp::put(ssh_key_key(keys.back().fingerprint), encode(keys.back())));
  }
  put_raw(std::move(old));
  EXPECT_EQ(tokens_of(user, 100), std::vector<Token>{indexed});
  EXPECT_TRUE(keys_of(user, 100).empty());

  EXPECT_EQ(walk(Owned::token, 2), 3u);
  EXPECT_EQ(walk(Owned::ssh_key, 2), 3u);
  std::sort(tokens.begin(), tokens.end(), [](const Token& a, const Token& b) { return a.id.bytes < b.id.bytes; });
  std::sort(keys.begin(), keys.end(), [](const SshKey& a, const SshKey& b) { return a.fingerprint < b.fingerprint; });
  EXPECT_EQ(tokens_of(user, 100), tokens);
  EXPECT_EQ(keys_of(user, 100), keys);
  EXPECT_EQ(walk(Owned::token, 100), 0u);
  EXPECT_EQ(walk(Owned::ssh_key, 100), 0u);
}

// Repositories of a build that wrote no index: found by their owner without
// their names once the walk has passed, and it writes nothing twice.
TEST_F(DirectoryTest, TheWalkIndexesRepositoriesUnderTheirOwner) {
  const auto owner = Owner::of(UserId::random());
  const std::vector<Repo> repos{repo_of(owner, "anvil"), repo_of(owner, "bellows"), repo_of(owner, "forge")};
  std::vector<dagda::heads::RegisterOp> old;
  for (const auto& repo : repos) old.push_back(dagda::heads::RegisterOp::put(repo_key(repo.id), encode(repo)));
  put_raw(std::move(old));
  EXPECT_TRUE(repos_of(owner, 100).empty());
  EXPECT_EQ(walk(Owned::repo, 2), 3u);
  EXPECT_EQ(repos_of(owner, 100).size(), 3u);
  EXPECT_EQ(walk(Owned::repo, 100), 0u);
}

// Cluster design, 3.7: the loser is kept whole. Its owner sees it, once, after
// those that hold their names, and so does the list of all.
TEST_F(DirectoryTest, ARepositoryThatLostItsNameIsInItsOwnersList) {
  const auto owner = Owner::of(UserId::random());
  const auto holder = repo_of(owner, "forge"), other = repo_of(owner, "zinc"), loser = repo_of(owner, "forge");
  for (const auto& repo : {holder, other})
    ASSERT_TRUE(write(0, [&](const Directory& d, auto executor, auto done) { d.create_repo(repo, deadline, executor, done); }).done());
  put_raw(
      {dagda::heads::RegisterOp::put(repo_key(loser.id), encode(loser)), dagda::heads::RegisterOp::put(owner_repo_key(owner, loser.id), encode(OwnedEntry{}))});
  for (const size_t limit : {1u, 2u, 100u}) {
    const auto listed = repos_of(owner, limit);
    ASSERT_EQ(listed.size(), 3u) << "in pages of " << limit;
    EXPECT_EQ(listed[0].entry.record, holder);
    EXPECT_EQ(listed[1].entry.record, other);
    EXPECT_EQ(listed[2].entry.record, loser);
    EXPECT_TRUE(listed[0].holds_name);
    EXPECT_TRUE(listed[1].holds_name);
    EXPECT_FALSE(listed[2].holds_name);
  }
  const auto all = every_page<Named<Repo>>(world, 2, [&](const auto& after, size_t most, auto executor, auto done) {
    at(0).repos(after ? RepoId::parse(*after) : std::nullopt, most, deadline, executor, done);
  });
  ASSERT_EQ(all.size(), 3u);
  for (const auto& repo : all) EXPECT_EQ(repo.holds_name, repo.entry.record.id != loser.id);
}

// What lost its name still has an owner, who is not deleted from over it;
// deleted, it leaves nothing behind in its owner's index.
TEST_F(DirectoryTest, TheOwnerOfARepositoryThatLostItsNameIsNotDeletedBeforeIt) {
  const auto ada = user_named("ada");
  ASSERT_TRUE(write(0, [&](const Directory& d, auto executor, auto done) { d.create_user(ada, deadline, executor, done); }).done());
  const auto lost = repo_of(Owner::of(ada.id), "forge");
  put_raw({dagda::heads::RegisterOp::put(repo_key(lost.id), encode(lost)),
           dagda::heads::RegisterOp::put(owner_repo_key(lost.owner, lost.id), encode(OwnedEntry{}))});
  const auto remove_ada = [&] {
    const auto read = read_user(0, ada.id);
    if (!read || !read->value) return Written{Written::Outcome::failed, {}, "the user was not read"};
    return write(0, [&](const Directory& d, auto executor, auto done) { d.delete_user(*read->value, deadline, executor, done); });
  };
  EXPECT_EQ(remove_ada().outcome, Written::Outcome::conflict);

  const auto read = call<Found<Named<Repo>>>(world, [&](auto executor, auto done) { at(0).named_repo(lost.id, deadline, executor, done); });
  ASSERT_TRUE(read && read->value) << (read ? read->why : "never answered");
  ASSERT_TRUE(write(0, [&](const Directory& d, auto executor, auto done) { d.delete_repo(*read->value, 3, deadline, executor, done); }).done());
  const auto entry = call<dagda::RegisterRead>(
      world, [&](auto executor, auto done) { stores.api(0).registers().get(at(0).space(), owner_repo_key(lost.owner, lost.id), deadline, executor, done); });
  ASSERT_TRUE(entry && entry->finished);
  EXPECT_FALSE(entry->value);
  EXPECT_TRUE(remove_ada().done());
}

// Cluster design, 3.7: a claim is given up when "the thing is removed", which
// an absent record does not say. A delete says so of every name still owed.
TEST_F(DirectoryTest, ADeleteMarksEveryNameStillOwedAsRemoved) {
  const auto owed = [&](const std::string& prefix) {
    std::vector<std::pair<std::string, bool>> out;
    const auto all = every_page<Entry<OwedName>>(
        world, 100, [&](const auto& after, size_t most, auto executor, auto done) { at(0).owed_names(after, most, deadline, executor, done); });
    for (const auto& item : all)
      if (item.record.name.starts_with(prefix)) out.emplace_back(item.record.name, item.record.removed);
    std::sort(out.begin(), out.end());
    return out;
  };
  using Owed = std::vector<std::pair<std::string, bool>>;
  const auto ada = user_named("ada");
  ASSERT_TRUE(write(0, [&](const Directory& d, auto executor, auto done) { d.create_user(ada, deadline, executor, done); }).done());
  const auto named = read_user(0, ada.id);
  ASSERT_TRUE(named && named->value);
  auto lovelace = ada;
  lovelace.name = "lovelace";
  ASSERT_TRUE(write(0, [&](const Directory& d, auto executor, auto done) { d.change_user(*named->value, lovelace, deadline, executor, done); }).done());

  const auto forge = repo_of(Owner::of(ada.id), "forge");
  const auto read_forge = [&] {
    return call<Found<Named<Repo>>>(world, [&](auto executor, auto done) { at(0).named_repo(forge.id, deadline, executor, done); });
  };
  ASSERT_TRUE(write(0, [&](const Directory& d, auto executor, auto done) { d.create_repo(forge, deadline, executor, done); }).done());
  const auto made = read_forge();
  ASSERT_TRUE(made && made->value);
  auto mill = forge;
  mill.name = "mill";
  ASSERT_TRUE(write(0, [&](const Directory& d, auto executor, auto done) { d.update_repo(*made->value, mill, deadline, executor, done); }).done());

  const auto prefix = repo_name_prefix(forge.owner);
  const Owed repo_standing{{prefix + "forge", false}, {prefix + "mill", false}}, repo_gone{{prefix + "forge", true}, {prefix + "mill", true}};
  const Owed user_standing{{owner_name_key("ada"), false}, {owner_name_key("lovelace"), false}},
      user_gone{{owner_name_key("ada"), true}, {owner_name_key("lovelace"), true}};
  EXPECT_EQ(owed(prefix), repo_standing);
  EXPECT_EQ(owed("owner-name/"), user_standing);

  const auto last = read_forge();
  ASSERT_TRUE(last && last->value);
  ASSERT_TRUE(write(0, [&](const Directory& d, auto executor, auto done) { d.delete_repo(*last->value, 3, deadline, executor, done); }).done());
  EXPECT_EQ(owed(prefix), repo_gone);
  EXPECT_EQ(owed("owner-name/"), user_standing) << "another thing's names were marked";

  const auto now = read_user(0, ada.id);
  ASSERT_TRUE(now && now->value);
  ASSERT_TRUE(write(0, [&](const Directory& d, auto executor, auto done) { d.delete_user(*now->value, deadline, executor, done); }).done());
  EXPECT_EQ(owed("owner-name/"), user_gone);
}

TEST_F(DirectoryTest, TheWalkNamesARegisterThatIsNotItsKindsRecord) {
  const auto id = TokenId::random();
  put_raw({dagda::heads::RegisterOp::put(token_key(id), encode(Org{OrgId::random(), "forge", "", 0}))});
  const auto page = call<Indexed>(world, [&](auto executor, auto done) { at(0).index_owned(Owned::token, std::nullopt, 100, deadline, executor, done); });
  ASSERT_TRUE(page);
  EXPECT_FALSE(page->finished);
  EXPECT_NE(page->why.find(token_key(id)), std::string::npos) << page->why;
}

TEST_F(DirectoryTest, ATokenIsAddedReadAndRemoved) {
  Token token;
  token.id = TokenId::random();
  token.user = UserId::random();
  token.name = "ci";
  token.secret_hash.fill(0x11);
  token.scopes = {"repo"};
  ASSERT_TRUE(write(0, [&](const Directory& d, auto executor, auto done) { d.add_token(token, deadline, executor, done); }).done());
  const auto read = call<Found<Token>>(world, [&](auto executor, auto done) { at(0).token(token.id, deadline, executor, done); });
  ASSERT_TRUE(read && read->value);
  EXPECT_EQ(*read->value, token);
  ASSERT_TRUE(write(0, [&](const Directory& d, auto executor, auto done) { d.remove_token(token, deadline, executor, done); }).done());
  const auto gone = call<Found<Token>>(world, [&](auto executor, auto done) { at(0).token(token.id, deadline, executor, done); });
  ASSERT_TRUE(gone && gone->finished);
  EXPECT_FALSE(gone->value);
}

TEST_F(DirectoryTest, TheShardCountIsWrittenOnceAndReadOnEveryNode) {
  ASSERT_TRUE(write(0, [&](const Directory& d, auto executor, auto done) { d.set_shards(Shards{16}, deadline, executor, done); }).done());
  for (size_t i = 0; i < nodes.size(); ++i) {
    const auto read = eventually<Shards>(
        i, [&](auto executor, auto done) { at(i).shards(deadline, executor, done); }, [](const Found<Shards>& found) { return found.value.has_value(); });
    ASSERT_TRUE(read && read->value) << "node " << i << ": " << (read ? read->why : "never answered");
    EXPECT_EQ(read->value->count, 16u);
  }
  // A second count, or the same one again, is a conflict on the count's register.
  for (const uint32_t count : {8u, 16u}) {
    const auto again = write(1, [&](const Directory& d, auto executor, auto done) { d.set_shards(Shards{count}, deadline, executor, done); });
    EXPECT_EQ(again.outcome, Written::Outcome::conflict) << count;
    EXPECT_EQ(again.conflict, shards_key());
  }
}

TEST_F(DirectoryTest, ARegisterThatIsNotItsKindsRecordFailsTheRead) {
  const auto id = UserId::random();
  // An organisation's record where a user's belongs.
  const auto wrong = call<dagda::RegisterEvidence>(world, [&](auto executor, auto done) {
    stores.api(0).registers().commit(at(0).space(), {dagda::heads::RegisterOp::put(user_key(id), encode(Org{OrgId::random(), "forge", "", 0}))}, deadline,
                                     executor, done);
  });
  ASSERT_TRUE(wrong && wrong->mutation.finished);
  const auto read = read_user(0, id);
  ASSERT_TRUE(read);
  EXPECT_FALSE(read->finished);
  EXPECT_NE(read->why.find(user_key(id)), std::string::npos) << read->why;
}

// Administrators (cluster design, 3.8; Tom, 2026-12-26): taking one away is
// final against any later edit of that id, and giving the role again is a new id.
TEST_F(DirectoryTest, TheAdministratorRoleIsGivenAndTakenAway) {
  const auto ada = user_named("ada").id;
  const auto bob = user_named("bob").id;
  found_everywhere();
  EXPECT_EQ(administers(0, ada), false);
  ASSERT_TRUE(give(0, ada).done());
  EXPECT_EQ(administers(0, ada), true);
  EXPECT_EQ(administers(0, bob), false) << "one user's role was read as another's";
  EXPECT_EQ(administers_in_time(2, ada, true), true);

  ASSERT_TRUE(end(0, ada).done());
  EXPECT_EQ(administers(0, ada), false);
  EXPECT_TRUE(end(0, ada).done()) << "there is nothing left to take away";
  ASSERT_TRUE(give(0, ada).done()) << "the role is given again by a new grant";
  EXPECT_EQ(administers(0, ada), true);
}

TEST_F(DirectoryTest, EveryStandingGrantIsEndedAndAnEndedOneIsNotGivenAgain) {
  const auto ada = user_named("ada").id;
  const auto grant = GrantId::random();
  found_everywhere();
  ASSERT_TRUE(give(0, ada, grant).done());
  ASSERT_TRUE(give(0, ada).done());
  ASSERT_TRUE(end(0, ada).done());
  EXPECT_EQ(administers(0, ada), false) << "a second grant was left standing";
  EXPECT_EQ(give(0, ada, grant).outcome, Written::Outcome::conflict) << "an ended grant was written as standing";
  EXPECT_EQ(administers(0, ada), false);
}

TEST_F(DirectoryTest, ANodeAloneGivesAndTakesTheAdministratorRole) {
  const auto ada = user_named("ada").id;
  const auto bob = user_named("bob").id;
  found_everywhere();
  ASSERT_TRUE(give(0, ada).done());
  ASSERT_EQ(administers_in_time(2, ada, true), true);
  nodes.network().partition({{0, 1}, {2}});
  EXPECT_EQ(administers(2, ada), true) << "a node cut off forgot who administers";
  ASSERT_TRUE(give(2, bob).done());
  EXPECT_EQ(administers(2, bob), true);
  ASSERT_TRUE(end(2, ada).done());
  EXPECT_EQ(administers(2, ada), false);
  nodes.network().heal();
  EXPECT_EQ(administers_in_time(0, ada, false), false);
  EXPECT_EQ(administers_in_time(0, bob, true), true);
}

TEST_F(DirectoryTest, NoLaterWriteOfACutOffNodeBringsTheAdministratorRoleBack) {
  const auto ada = user_named("ada");
  found_everywhere();
  ASSERT_TRUE(write(0, [&](const Directory& d, auto executor, auto done) { d.create_user(ada, deadline, executor, done); }).done());
  const auto grant = GrantId::random();
  ASSERT_TRUE(give(0, ada.id, grant).done());
  ASSERT_EQ(administers_in_time(2, ada.id, true), true);
  nodes.network().partition({{0, 1}, {2}});
  ASSERT_TRUE(end(0, ada.id).done());
  // After it, on the node that has not heard: her details changed, and the grant given again.
  const auto read = read_user(2, ada.id);
  ASSERT_TRUE(read && read->value);
  auto changed = read->value->entry.record;
  changed.full_name = "Ada Again";
  ASSERT_TRUE(write(2, [&](const Directory& d, auto executor, auto done) { d.change_user(*read->value, changed, deadline, executor, done); }).done());
  EXPECT_EQ(give(2, ada.id, grant).outcome, Written::Outcome::conflict);
  nodes.network().heal();

  const auto heard = eventually<Named<User>>(
      0, [&](auto executor, auto done) { at(0).user(ada.id, deadline, executor, done); },
      [](const auto& got) { return got.value && got.value->entry.record.full_name == "Ada Again"; });
  ASSERT_TRUE(heard && heard->value && heard->value->entry.record.full_name == "Ada Again") << "node 0 never heard node 2's write";
  EXPECT_EQ(administers(0, ada.id), false);
  EXPECT_EQ(administers_in_time(2, ada.id, false), false);
}

TEST_F(DirectoryTest, AGrantThatCannotBeReadMakesNobodyAnAdministrator) {
  const auto ada = user_named("ada").id;
  EXPECT_EQ(administers(0, ada), std::nullopt) << "nothing can be read yet";
  found_everywhere();
  const auto key = administrator_key(ada, GrantId::random());
  put_raw({dagda::heads::RegisterOp::put(key, {1, 14, 2})});
  const auto got = call<Found<bool>>(world, [&](auto executor, auto done) { at(0).is_administrator(ada, deadline, executor, done); });
  ASSERT_TRUE(got);
  EXPECT_FALSE(got->finished);
  EXPECT_FALSE(got->value);
  EXPECT_NE(got->why.find(key), std::string::npos) << got->why;
}

}  // namespace
}  // namespace ilmarinen::directory
