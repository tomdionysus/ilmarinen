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
  const auto renamed = write(2, [&](const Directory& d, auto executor, auto done) { d.rename_user(loser, "grace-2", deadline, executor, done); });
  ASSERT_TRUE(renamed.done()) << renamed.why;
  const auto after = read_user(2, loser.entry.record.id);
  ASSERT_TRUE(after && after->value);
  EXPECT_EQ(after->value->entry.record.name, "grace-2");
  EXPECT_TRUE(after->value->holds_name);
}

TEST_F(DirectoryTest, ARenameFreesTheOldName) {
  const auto ada = user_named("ada");
  ASSERT_TRUE(write(0, [&](const Directory& d, auto executor, auto done) { d.create_user(ada, deadline, executor, done); }).done());
  const auto read = read_user(0, ada.id);
  ASSERT_TRUE(read && read->value);
  ASSERT_TRUE(write(0, [&](const Directory& d, auto executor, auto done) { d.rename_user(*read->value, "lovelace", deadline, executor, done); }).done());

  const auto old_name = call<Found<Owner>>(world, [&](auto executor, auto done) { at(0).owner("ada", deadline, executor, done); });
  ASSERT_TRUE(old_name && old_name->finished);
  EXPECT_FALSE(old_name->value);
  const auto new_name = call<Found<Owner>>(world, [&](auto executor, auto done) { at(0).owner("lovelace", deadline, executor, done); });
  ASSERT_TRUE(new_name && new_name->value);
  EXPECT_EQ(*new_name->value, Owner::of(ada.id));

  // A rename from a stale read is refused: the user has moved on since.
  const auto stale = write(0, [&](const Directory& d, auto executor, auto done) { d.rename_user(*read->value, "countess", deadline, executor, done); });
  EXPECT_EQ(stale.outcome, Written::Outcome::conflict);

  // A change of case keeps the one register.
  const auto now = read_user(0, ada.id);
  ASSERT_TRUE(now && now->value);
  ASSERT_TRUE(write(0, [&](const Directory& d, auto executor, auto done) { d.rename_user(*now->value, "Lovelace", deadline, executor, done); }).done());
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
    const auto of_ada = every_page<Entry<Repo>>(
        world, limit, [&](const auto& after, size_t most, auto executor, auto done) { at(0).repos_of(ada, after, most, deadline, executor, done); });
    ASSERT_EQ(of_ada.size(), 3u) << "in pages of " << limit;
    EXPECT_EQ(of_ada[0].record.name, "Anvil");
    EXPECT_EQ(of_ada[1].record.name, "hammer");
    EXPECT_EQ(of_ada[2].record.name, "zinc");
    EXPECT_EQ(of_ada[1].record, made[2]);
  }
  const auto of_nobody = every_page<Entry<Repo>>(world, 100, [&](const auto& after, size_t most, auto executor, auto done) {
    at(0).repos_of(Owner::of(UserId::random()), after, most, deadline, executor, done);
  });
  EXPECT_TRUE(of_nobody.empty());

  std::sort(made.begin(), made.end(), [](const Repo& a, const Repo& b) { return repo_key(a.id) < repo_key(b.id); });
  for (const size_t limit : {1u, 3u, 100u}) {
    const auto all = every_page<Entry<Repo>>(world, limit, [&](const auto& after, size_t most, auto executor, auto done) {
      at(0).repos(after ? RepoId::parse(*after) : std::nullopt, most, deadline, executor, done);
    });
    ASSERT_EQ(all.size(), made.size()) << "in pages of " << limit;
    for (size_t i = 0; i < made.size(); ++i) EXPECT_EQ(all[i].record, made[i]);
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
  const auto all = every_page<Entry<Repo>>(
      world, 1, [&](const auto& after, size_t most, auto executor, auto done) { at(0).repos_of(owner, after, most, deadline, executor, done); });
  ASSERT_EQ(all.size(), 1u);
  EXPECT_EQ(all[0].record, made[1]);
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

  const auto read = call<Found<SshKey>>(world, [&](auto executor, auto done) { at(0).key(key.fingerprint, deadline, executor, done); });
  ASSERT_TRUE(read && read->value);
  EXPECT_EQ(read->value->user, key.user);
  ASSERT_TRUE(write(0, [&](const Directory& d, auto executor, auto done) { d.remove_key(key.fingerprint, deadline, executor, done); }).done());
  EXPECT_TRUE(write(0, [&](const Directory& d, auto executor, auto done) { d.add_key(stolen, deadline, executor, done); }).done());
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
  ASSERT_TRUE(write(0, [&](const Directory& d, auto executor, auto done) { d.remove_token(token.id, deadline, executor, done); }).done());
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

}  // namespace
}  // namespace ilmarinen::directory
