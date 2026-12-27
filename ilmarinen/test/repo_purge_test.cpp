//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The purge of deleted repositories (TODO/2026-12-14-ilm.md, "Changing and
// deleting a repository"), on three of Dagda's simulated nodes:
// - everything a deleted repository held goes, its shard's entries and the
//   access given to it, in pages however small, and another's stays;
// - an id that is not marked deleted is left as it is, whoever asks;
// - the marker stays for the window in which a split may bring some of it
//   back, and is forgotten once past it with nothing found;
// - what a push on the other side of a split brings back, and a record brought
//   back beside its marker, go at the next purge;
// - a start reads every marker, and asks past the bound lose nothing;
// - a marker that cannot be read ends the reading, said in the log, and the
//   next ask reads them all again;
// - with nobody asking, what fell short is read again after waits that double
//   and then daily, and every marker is read daily in any case;
// - once stopped, nothing more is touched, and the stop is a barrier: what
//   the purge was given may be destroyed after it.

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "dannan/test/fixtures/recording_sink.h"
#include "dannan/test/fixtures/stepped_time.h"
#include "ilmarinen/directory/directory.h"
#include "ilmarinen/repo/purge.h"
#include "ilmarinen/test/fixtures/held.h"
#include "ilmarinen/test/fixtures/sim_repositories.h"

namespace ilmarinen::repo {
namespace {

using dannan::status::LogLevel;
using directory::Directory;
using testing::call;

const auto sha1 = git::ObjectFormat::sha1;
const git::ObjectId null = git::ObjectId::null(sha1);

git::ObjectId commit_id(uint8_t n) {
  std::array<uint8_t, 20> raw{};
  raw.fill(n);
  return *git::ObjectId::from_raw(sha1, raw);
}

// A log that calls `on_line` for every line: a seam inside the purge's work.
class SeamSink final : public dannan::status::LogSink {
 public:
  explicit SeamSink(std::function<void(std::string_view)> on_line) : _on_line(std::move(on_line)) {}
  bool enabled(LogLevel) const noexcept override { return true; }
  void write(LogLevel, std::string_view, std::string_view message) override { _on_line(message); }

 private:
  const std::function<void(std::string_view)> _on_line;
};

class PurgeTest : public testing::SimRepositories {
 protected:
  PurgeTest() {
    for (size_t i = 0; i < nodes.size(); ++i) {
      const auto opened = call<std::pair<std::shared_ptr<const Directory>, std::string>>(world, [&](auto executor, auto done) {
        Directory::open(stores.api(i), time, deadline, executor,
                        [done](std::shared_ptr<const Directory> got, std::string why) { done({std::move(got), std::move(why)}); });
      });
      if (!opened || !opened->first) ADD_FAILURE() << "node " << i << "'s directory did not open: " << (opened ? opened->second : "never answered");
      names.push_back(opened ? opened->first : nullptr);
    }
  }

  void SetUp() override {
    for (const auto& open : names) ASSERT_TRUE(open);
    ada = make_user("ada");
    bob = make_user("bob");
  }

  // What is in flight borrows the wall clock and the log's sink.
  void TearDown() override {
    for (const auto& purge : purges) purge->stop();
    EXPECT_TRUE(dagda::test::run_paced(world, [&] { return std::all_of(purges.begin(), purges.end(), [](const auto& purge) { return purge->idle(); }); }));
  }

  std::shared_ptr<Purge> a_purge(PurgeOptions options = {}) {
    options.step = deadline;
    return purges.emplace_back(
        std::make_shared<Purge>(names.at(0), repositories.at(0), wall, world.io.get_executor(), dannan::status::ScopedLogger(sink, "purge"), after(), options));
  }
  void settle(const Purge& purge) {
    ASSERT_TRUE(dagda::test::run_paced(world, [&] { return purge.idle(); })) << "the purge never came to rest";
  }

  template <class Start>
  void write(Start&& start) {
    const auto written = call<directory::Written>(world, [&](auto executor, auto done) { start(*names.at(0), executor, done); });
    ASSERT_TRUE(written && written->done()) << (written ? written->why + written->conflict : "never answered");
  }

  directory::UserId make_user(const std::string& name) {
    directory::User user;
    user.id = directory::UserId::random();
    user.name = name;
    write([&](const Directory& d, auto executor, auto done) { d.create_user(user, deadline, executor, done); });
    return user.id;
  }

  // A repository of ada's that bob may write to, with three branches, a pack
  // and an index.
  directory::Repo make(const std::string& name) {
    directory::Repo repo;
    repo.id = RepoId::random();
    repo.owner = directory::Owner::of(ada);
    repo.name = name;
    write([&](const Directory& d, auto executor, auto done) { d.create_repo(repo, deadline, executor, done); });
    for (const auto& user : {ada, bob})
      write([&](const Directory& d, auto executor, auto done) { d.set_access(repo.id, user, {directory::AccessLevel::write}, deadline, executor, done); });
    PackId pack{};
    pack.bytes.fill(0x70);
    EXPECT_TRUE(commit(0, {CreateRepo{repo.id, {sha1, "refs/heads/main"}}}).done());
    std::vector<Operation> held{AddPack{repo.id, pack, {}}, SetMultiPackIndex{repo.id, pack}};
    for (const auto branch : {"refs/heads/main", "refs/heads/a", "refs/heads/b"}) held.push_back(UpdateRef{repo.id, branch, null, commit_id(1)});
    const auto pushed = commit(0, held, true);
    EXPECT_TRUE(pushed.done()) << pushed.why;
    EXPECT_EQ(keys(repo.id).size(), 5u);
    return repo;
  }

  std::optional<directory::Found<directory::Named<directory::Repo>>> record(const RepoId& id) {
    return call<directory::Found<directory::Named<directory::Repo>>>(world,
                                                                     [&](auto executor, auto done) { names.at(0)->named_repo(id, deadline, executor, done); });
  }

  void remove(const directory::Repo& repo) {
    const auto read = record(repo.id);
    ASSERT_TRUE(read && read->value);
    write([&](const Directory& d, auto executor, auto done) { d.delete_repo(*read->value, now_ns(), deadline, executor, done); });
  }

  int64_t now_ns() const { return static_cast<int64_t>(wall.unix_ms()) * 1000000; }

  // The keys of `id` that hold something on node 0.
  std::vector<std::string> keys(const RepoId& id) {
    const auto page = call<Listing<std::string>>(
        world, [&](auto executor, auto done) { repositories.at(0)->live_keys(id, std::nullopt, 1000, std::nullopt, deadline, executor, done); });
    EXPECT_TRUE(page && page->finished && page->complete) << (page ? page->why : "never answered");
    return page ? page->items : std::vector<std::string>{"never answered"};
  }

  size_t accesses(const RepoId& id) {
    const auto page = call<directory::Listed<std::pair<directory::UserId, directory::Access>>>(
        world, [&](auto executor, auto done) { names.at(0)->accesses(id, std::nullopt, 1000, deadline, executor, done); });
    EXPECT_TRUE(page && page->finished && page->complete) << (page ? page->why : "never answered");
    return page ? page->items.size() : 0;
  }

  bool in_shard(const RepoId& id) {
    const auto meta = call<Found<MetaSlot>>(world, [&](auto executor, auto done) { repositories.at(0)->meta(id, std::nullopt, deadline, executor, done); });
    EXPECT_TRUE(meta && meta->finished) << (meta ? meta->why : "never answered");
    return meta && meta->value;
  }

  std::optional<directory::DeletedRepo> marker(const RepoId& id) {
    const auto read = call<directory::Found<directory::Entry<directory::DeletedRepo>>>(
        world, [&](auto executor, auto done) { names.at(0)->deleted_repo(id, deadline, executor, done); });
    EXPECT_TRUE(read && read->finished) << (read ? read->why : "never answered");
    if (!read || !read->value) return std::nullopt;
    return read->value->record;
  }

  void expect_gone(const directory::Repo& repo) {
    EXPECT_FALSE(in_shard(repo.id)) << repo.name;
    EXPECT_TRUE(keys(repo.id).empty()) << repo.name;
    EXPECT_EQ(accesses(repo.id), 0u) << repo.name;
  }
  void expect_whole(const directory::Repo& repo) {
    EXPECT_TRUE(in_shard(repo.id)) << repo.name;
    EXPECT_EQ(keys(repo.id).size(), 5u) << repo.name;
    EXPECT_EQ(accesses(repo.id), 2u) << repo.name;
  }

  // Registers of the directory's, written as another node's merge may leave them.
  void put(std::vector<dagda::heads::RegisterOp> ops) {
    const auto written = call<dagda::RegisterEvidence>(
        world, [&](auto executor, auto done) { stores.api(0).registers().commit(names.at(0)->space(), std::move(ops), deadline, executor, done); });
    ASSERT_TRUE(written && written->mutation.finished) << (written ? written->mutation.why : "never answered");
  }

  // A marker no reading can get past, before every other in order.
  static RepoId damaged() {
    RepoId out;
    out.bytes.fill(0);
    return out;
  }
  void damage() { put({dagda::heads::RegisterOp::put(directory::deleted_repo_key(damaged()), directory::Bytes{0xff})}); }
  void mend() { put({dagda::heads::RegisterOp::remove(directory::deleted_repo_key(damaged()))}); }

  using Waits = std::vector<std::chrono::milliseconds>;
  Purge::After after() {
    return [this](std::chrono::milliseconds delay, std::function<void()> fn) { timers.emplace_back(delay, std::move(fn)); };
  }
  // The timers set and not ended, the shortest first.
  Waits waits() const {
    Waits out;
    for (const auto& [delay, fn] : timers) out.push_back(delay);
    std::sort(out.begin(), out.end());
    return out;
  }
  // The timer of `delay` ends, and what it starts comes to rest.
  void due(const Purge& purge, std::chrono::milliseconds delay) {
    const auto at = std::find_if(timers.begin(), timers.end(), [&](const auto& each) { return each.first == delay; });
    ASSERT_NE(at, timers.end()) << "nothing waits " << delay.count() << " ms";
    const auto fn = std::move(at->second);
    timers.erase(at);
    fn();
    settle(purge);
  }

  std::vector<std::shared_ptr<const Directory>> names;
  dannan::test::SteppedWall wall;
  const std::shared_ptr<dannan::test::RecordingSink> sink = std::make_shared<dannan::test::RecordingSink>();
  std::vector<std::shared_ptr<Purge>> purges;
  std::vector<std::pair<std::chrono::milliseconds, std::function<void()>>> timers;
  directory::UserId ada;
  directory::UserId bob;
};

TEST_F(PurgeTest, EverythingADeletedRepositoryHeldGoesAndAnothersStays) {
  for (const size_t page : {1u, 2u, 1000u}) {
    const auto gone = make("gone-" + std::to_string(page));
    const auto kept = make("kept-" + std::to_string(page));
    remove(gone);
    PurgeOptions options;
    options.page = page;
    const auto purge = a_purge(options);
    purge->ask(gone.id);
    settle(*purge);
    expect_gone(gone);
    expect_whole(kept);
    const auto still = record(kept.id);
    EXPECT_TRUE(still && still->value);
    // Some of it may yet come back: the marker stays.
    EXPECT_EQ(marker(gone.id), (directory::DeletedRepo{gone.id, now_ns()}));
  }
  EXPECT_TRUE(sink->lines(LogLevel::warn).empty()) << sink->text();
}

// Its indexes are looked at no more, so what was said of them is taken back
// (node/index_watch.h).
TEST_F(PurgeTest, IndexesBehindOfAMarkedRepositoryAreForgotten) {
  const auto gone = make("gone");
  const auto kept = make("kept");
  remove(gone);
  std::vector<RepoId> marked;
  PurgeOptions options;
  options.marked = [&](const RepoId& repo) { marked.push_back(repo); };
  const auto purge = a_purge(options);
  purge->ask(kept.id);
  purge->ask(gone.id);
  settle(*purge);
  EXPECT_EQ(marked, std::vector<RepoId>{gone.id});
}

TEST_F(PurgeTest, ARepositoryThatIsNotMarkedIsLeftAsItIs) {
  const auto repo = make("forge");
  const auto purge = a_purge();
  purge->ask(repo.id);
  purge->ask(RepoId::random());
  settle(*purge);
  expect_whole(repo);
  const auto still = record(repo.id);
  ASSERT_TRUE(still && still->value);
  EXPECT_TRUE(still->value->holds_name);
}

TEST_F(PurgeTest, TheMarkerIsForgottenOnceItsWindowHasPassedAndNothingIsFound) {
  const auto repo = make("forge");
  remove(repo);
  const auto purge = a_purge();
  purge->ask(repo.id);
  settle(*purge);
  expect_gone(repo);

  // Nothing is left, and the window is not past.
  wall.advance(std::chrono::microseconds(deletion_window_ns / 1000));
  purge->ask(repo.id);
  settle(*purge);
  EXPECT_TRUE(marker(repo.id));

  wall.advance(std::chrono::milliseconds(1));
  purge->ask(repo.id);
  settle(*purge);
  EXPECT_FALSE(marker(repo.id));
  EXPECT_TRUE(sink->lines(LogLevel::warn).empty()) << sink->text();
}

TEST_F(PurgeTest, ABranchPushedOnTheOtherSideOfASplitGoesAtTheNextStart) {
  const auto repo = make("forge");
  for (int attempt = 0; attempt < 200; ++attempt) {
    converge(1, repo.id);
    const auto main = call<Found<RefSlot>>(
        world, [&](auto executor, auto done) { repositories.at(1)->ref(repo.id, "refs/heads/main", std::nullopt, deadline, executor, done); });
    if (main && main->value) break;
    dagda::test::run_paced(world, [] { return false; }, std::chrono::milliseconds(50));
  }

  nodes.network().partition({{0}, {1, 2}});
  remove(repo);
  a_purge()->ask(repo.id);
  settle(*purges.back());
  expect_gone(repo);
  const auto pushed = commit(1, {UpdateRef{repo.id, "refs/heads/late", null, commit_id(2)}});
  ASSERT_TRUE(pushed.done()) << pushed.why;
  nodes.network().heal();
  for (int attempt = 0; attempt < 200 && keys(repo.id).empty(); ++attempt) {
    converge(0, repo.id);
    dagda::test::run_paced(world, [] { return false; }, std::chrono::milliseconds(50));
  }
  ASSERT_EQ(keys(repo.id), std::vector<std::string>{ref_key(repo.id, "refs/heads/late")}) << "only the late push comes back";

  a_purge()->start();
  settle(*purges.back());
  expect_gone(repo);
  EXPECT_TRUE(marker(repo.id));
}

TEST_F(PurgeTest, ARecordBesideItsMarkerIsRemovedWithItsName) {
  const auto repo = make("forge");
  remove(repo);
  const auto when = now_ns();
  put({dagda::heads::RegisterOp::put(directory::repo_key(repo.id), directory::encode(repo)),
       dagda::heads::RegisterOp::put(directory::repo_name_key(repo.owner, repo.name), directory::encode(directory::RepoName{repo.id}))});
  wall.advance(std::chrono::hours(1));
  const auto purge = a_purge();
  purge->ask(repo.id);
  settle(*purge);
  expect_gone(repo);
  const auto read = record(repo.id);
  ASSERT_TRUE(read && read->finished);
  EXPECT_FALSE(read->value);
  // Its window is still the deletion's, and its name is free.
  EXPECT_EQ(marker(repo.id), (directory::DeletedRepo{repo.id, when}));
  make("forge");
}

TEST_F(PurgeTest, AStartPurgesEveryRepositoryMarked) {
  std::vector<directory::Repo> gone;
  for (const auto name : {"a", "b", "c"}) {
    gone.push_back(make(name));
    remove(gone.back());
  }
  const auto kept = make("kept");
  PurgeOptions options;
  options.page = 2;
  const auto purge = a_purge(options);
  purge->start();
  settle(*purge);
  for (const auto& repo : gone) expect_gone(repo);
  expect_whole(kept);
}

TEST_F(PurgeTest, AsksPastTheBoundLoseNothing) {
  std::vector<directory::Repo> gone;
  for (const auto name : {"a", "b", "c", "d"}) {
    gone.push_back(make(name));
    remove(gone.back());
  }
  PurgeOptions options;
  options.waiting = 1;
  const auto purge = a_purge(options);
  for (const auto& repo : gone) purge->ask(repo.id);
  settle(*purge);
  for (const auto& repo : gone) expect_gone(repo);
}

TEST_F(PurgeTest, AMarkerThatCannotBeReadEndsTheReadingAndTheNextAskReadsThemAll) {
  const auto first = make("a");
  const auto second = make("b");
  remove(first);
  remove(second);
  RepoId damaged;
  damaged.bytes.fill(0);
  put({dagda::heads::RegisterOp::put(directory::deleted_repo_key(damaged), directory::Bytes{0xff})});
  const auto purge = a_purge();
  purge->start();
  settle(*purge);
  EXPECT_EQ(keys(first.id).size(), 5u);
  EXPECT_EQ(keys(second.id).size(), 5u);
  EXPECT_EQ(sink->count(LogLevel::warn, directory::deleted_repo_key(damaged)), 1u) << sink->text();

  put({dagda::heads::RegisterOp::remove(directory::deleted_repo_key(damaged))});
  purge->ask(first.id);
  settle(*purge);
  expect_gone(first);
  expect_gone(second);
  EXPECT_EQ(sink->lines(LogLevel::warn).size(), 1u) << sink->text();
}

TEST_F(PurgeTest, AReadingThatFellShortIsMadeAgainWithNobodyAsking) {
  const auto repo = make("a");
  remove(repo);
  damage();
  const auto purge = a_purge();
  purge->start();
  settle(*purge);
  EXPECT_EQ(keys(repo.id).size(), 5u);
  EXPECT_EQ(waits(), (Waits{std::chrono::minutes(1), std::chrono::hours(24)}));

  mend();
  ASSERT_NO_FATAL_FAILURE(due(*purge, std::chrono::minutes(1)));
  expect_gone(repo);
  EXPECT_EQ(sink->lines(LogLevel::warn).size(), 1u) << sink->text();
  EXPECT_EQ(waits(), (Waits{std::chrono::hours(24)}));
}

TEST_F(PurgeTest, TheWaitsDoubleAndThenTheDailyReadingIsTheNextTry) {
  const auto repo = make("a");
  remove(repo);
  damage();
  const auto purge = a_purge();
  purge->start();
  settle(*purge);
  for (const auto minutes : {1, 2, 4, 8}) {
    ASSERT_EQ(waits(), (Waits{std::chrono::minutes(minutes), std::chrono::hours(24)}));
    ASSERT_NO_FATAL_FAILURE(due(*purge, std::chrono::minutes(minutes)));
  }
  EXPECT_EQ(sink->count(LogLevel::warn, "could not all be purged in 5 readings"), 1u) << sink->text();
  EXPECT_EQ(waits(), (Waits{std::chrono::hours(24)}));
  // Still damaged a day later: one reading, and the day after is the next.
  ASSERT_NO_FATAL_FAILURE(due(*purge, std::chrono::hours(24)));
  EXPECT_EQ(waits(), (Waits{std::chrono::hours(24)}));
  EXPECT_EQ(keys(repo.id).size(), 5u);

  mend();
  ASSERT_NO_FATAL_FAILURE(due(*purge, std::chrono::hours(24)));
  expect_gone(repo);
  // What fails next starts from the first wait.
  damage();
  ASSERT_NO_FATAL_FAILURE(due(*purge, std::chrono::hours(24)));
  EXPECT_EQ(waits(), (Waits{std::chrono::minutes(1), std::chrono::hours(24)}));
}

TEST_F(PurgeTest, EachDayEveryMarkerIsReadAgainThoughNothingFailed) {
  const auto repo = make("forge");
  remove(repo);
  const auto purge = a_purge();
  purge->start();
  settle(*purge);
  expect_gone(repo);
  ASSERT_EQ(waits(), (Waits{std::chrono::hours(24)}));
  EXPECT_TRUE(marker(repo.id));

  wall.advance(std::chrono::microseconds(deletion_window_ns / 1000) + std::chrono::milliseconds(1));
  ASSERT_NO_FATAL_FAILURE(due(*purge, std::chrono::hours(24)));
  EXPECT_FALSE(marker(repo.id));
  EXPECT_EQ(waits(), (Waits{std::chrono::hours(24)}));
}

TEST_F(PurgeTest, DeletionsWhileItWaitsAddNoTimer) {
  const auto first = make("a");
  const auto second = make("b");
  remove(first);
  remove(second);
  damage();
  const auto purge = a_purge();
  purge->start();
  settle(*purge);
  for (const auto& repo : {first, second}) {
    purge->ask(repo.id);
    settle(*purge);
    // The deletion itself is purged, whatever another marker holds.
    expect_gone(repo);
    EXPECT_EQ(waits(), (Waits{std::chrono::minutes(1), std::chrono::hours(24)}));
  }
}

TEST_F(PurgeTest, ATimerThatEndsAfterTheStopDoesNothing) {
  const auto repo = make("a");
  remove(repo);
  damage();
  const auto purge = a_purge();
  purge->start();
  settle(*purge);
  mend();
  purge->stop();
  ASSERT_NO_FATAL_FAILURE(due(*purge, std::chrono::minutes(1)));
  ASSERT_NO_FATAL_FAILURE(due(*purge, std::chrono::hours(24)));
  EXPECT_EQ(keys(repo.id).size(), 5u);
  EXPECT_TRUE(timers.empty());
}

TEST_F(PurgeTest, StoppedItTouchesNothingMore) {
  const auto repo = make("forge");
  remove(repo);
  const auto purge = a_purge();
  purge->ask(repo.id);
  EXPECT_FALSE(purge->idle());
  purge->stop();
  settle(*purge);
  purge->start();
  purge->ask(repo.id);
  settle(*purge);
  EXPECT_EQ(keys(repo.id).size(), 5u);
  EXPECT_EQ(accesses(repo.id), 2u);
}

TEST_F(PurgeTest, StopWaitsForAStepInFlight) {
  const auto repo = make("forge");
  remove(repo);
  std::shared_ptr<Purge> purge;
  ilmarinen::testing::Held seam([&] { return purge->stop_waits(); });
  const auto log = std::make_shared<SeamSink>([&](std::string_view said) {
    if (said.starts_with("purged the deleted repository")) seam.hold();
  });
  PurgeOptions options;
  options.step = deadline;
  purge = purges.emplace_back(
      std::make_shared<Purge>(names.at(0), repositories.at(0), wall, world.io.get_executor(), dannan::status::ScopedLogger(log, "purge"), after(), options));
  purge->ask(repo.id);
  EXPECT_TRUE(seam.stop_is_a_barrier([&] { dagda::test::run_paced(world, [&] { return purge->idle(); }); }, [&] { purge->stop(); }));
  expect_gone(repo);
}

TEST_F(PurgeTest, SettingsItCannotRunWithAreRefused) {
  const auto with = [&](auto set) {
    PurgeOptions options;
    set(options);
    Purge(names.at(0), repositories.at(0), wall, world.io.get_executor(), dannan::status::ScopedLogger(sink, "purge"), after(), options);
  };
  EXPECT_THROW(with([](PurgeOptions& o) { o.step = std::chrono::milliseconds(0); }), std::invalid_argument);
  EXPECT_THROW(with([](PurgeOptions& o) { o.page = 0; }), std::invalid_argument);
  EXPECT_THROW(with([](PurgeOptions& o) { o.page = operations_max + 1; }), std::invalid_argument);
  EXPECT_THROW(with([](PurgeOptions& o) { o.waiting = 0; }), std::invalid_argument);
  EXPECT_THROW(with([](PurgeOptions& o) { o.tries = 0; }), std::invalid_argument);
  EXPECT_THROW(with([](PurgeOptions& o) { o.first = std::chrono::milliseconds(0); }), std::invalid_argument);
  EXPECT_THROW(with([](PurgeOptions& o) { o.daily = std::chrono::milliseconds(0); }), std::invalid_argument);
}

}  // namespace
}  // namespace ilmarinen::repo
