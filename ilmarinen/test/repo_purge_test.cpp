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
// And until the purge, the directory's reads honour the marker (ACTIVE.md,
// Decisions, "Reads in Directory honour the deletion marker"):
// - a record and name brought back beside it are found by no read: not by id,
//   by path or by name, not resolved either way, and in neither listing;
// - a page whose every repository is marked still leads on to the next;
// - a marker whose read cannot happen fails the read, with its reason; one
//   there that does not decode is a deletion all the same;
// - the name stays taken until the purge, and is free after it;
// - the owner may go first, and the purge still removes the record and name.

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <boost/asio/post.hpp>
#include <chrono>
#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

#include "dannan/test/fixtures/recording_sink.h"
#include "dannan/test/fixtures/stepped_time.h"
#include "ilmarinen/access/access.h"
#include "ilmarinen/directory/directory.h"
#include "ilmarinen/directory/registers.h"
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

// The directory's registers, but that no read of a marker can happen.
class MarkersUnread final : public directory::DirectoryRegisters {
 public:
  static constexpr std::string_view why = "the marker's read could not happen";

  explicit MarkersUnread(directory::DirectoryRegisters& to) : _to(to) {}

  void open(std::string name, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, Opened done) override {
    _to.open(std::move(name), deadline, std::move(executor), std::move(done));
  }
  void commit(const dagda::heads::SpaceId& space, std::vector<dagda::heads::RegisterOp> ops, std::chrono::milliseconds deadline,
              boost::asio::any_io_executor executor, Committed done) override {
    _to.commit(space, std::move(ops), deadline, std::move(executor), std::move(done));
  }
  void get(const dagda::heads::SpaceId& space, std::string key, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, Read done) override {
    if (marker(key)) return refuse(executor, std::move(done));
    _to.get(space, std::move(key), deadline, std::move(executor), std::move(done));
  }
  void get_at(const dagda::heads::SpaceId& space, dagda::heads::HeadIdentity at, std::string key, std::chrono::milliseconds deadline,
              boost::asio::any_io_executor executor, Read done) override {
    if (marker(key)) return refuse(executor, std::move(done));
    _to.get_at(space, at, std::move(key), deadline, std::move(executor), std::move(done));
  }
  void list(const dagda::heads::SpaceId& space, std::string prefix, std::optional<std::string> from, size_t most, std::chrono::milliseconds deadline,
            boost::asio::any_io_executor executor, Listed done) override {
    _to.list(space, std::move(prefix), std::move(from), most, deadline, std::move(executor), std::move(done));
  }

 private:
  static bool marker(const std::string& key) { return key.starts_with(directory::deleted_repo_prefix()); }
  static void refuse(const boost::asio::any_io_executor& executor, Read done) {
    boost::asio::post(executor, [done = std::move(done)] {
      dagda::RegisterRead read;
      read.why = std::string(why);
      done(std::move(read));
    });
  }

  directory::DirectoryRegisters& _to;
};

class PurgeTest : public testing::SimRepositories {
 protected:
  PurgeTest() {
    for (size_t i = 0; i < nodes.size(); ++i) {
      const auto opened = call<std::pair<std::shared_ptr<const Directory>, std::string>>(world, [&](auto executor, auto done) {
        Directory::open(registers(i), time, deadline, executor,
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
  // The record and its name, as a split may bring them back beside the marker.
  void bring_back(const directory::Repo& repo) {
    put({dagda::heads::RegisterOp::put(directory::repo_key(repo.id), directory::encode(repo)),
         dagda::heads::RegisterOp::put(directory::repo_name_key(repo.owner, repo.name), directory::encode(directory::RepoName{repo.id}))});
  }
  // A repository deleted and brought back, and one that was never deleted.
  std::pair<directory::Repo, directory::Repo> brought_back_and_kept() {
    const auto gone = make("forge");
    const auto kept = make("kept");
    remove(gone);
    bring_back(gone);
    return {gone, kept};
  }

  // The reads, on the directory `d`, node 0's unless named.
  using Entry = directory::Entry<directory::Repo>;
  std::optional<directory::Found<Entry>> by_id(const RepoId& id, const Directory* d = nullptr) {
    return call<directory::Found<Entry>>(world, [&](auto executor, auto done) { (d ? *d : *names.at(0)).repo(id, deadline, executor, done); });
  }
  std::optional<directory::Found<Entry>> by_path(const std::string& name, const Directory* d = nullptr) {
    return call<directory::Found<Entry>>(world, [&](auto executor, auto done) { (d ? *d : *names.at(0)).repo_at_path("ada", name, deadline, executor, done); });
  }
  std::optional<directory::Found<directory::Named<directory::Repo>>> named(const RepoId& id, const Directory* d = nullptr) {
    return call<directory::Found<directory::Named<directory::Repo>>>(
        world, [&](auto executor, auto done) { (d ? *d : *names.at(0)).named_repo(id, deadline, executor, done); });
  }
  std::optional<directory::Listed<Entry>> all(std::optional<RepoId> after, size_t most, const Directory* d = nullptr) {
    return call<directory::Listed<Entry>>(world, [&](auto executor, auto done) { (d ? *d : *names.at(0)).repos(after, most, deadline, executor, done); });
  }
  std::optional<directory::Listed<Entry>> adas(std::optional<std::string> after, size_t most, const Directory* d = nullptr) {
    return call<directory::Listed<Entry>>(
        world, [&](auto executor, auto done) { (d ? *d : *names.at(0)).repos_of(directory::Owner::of(ada), after, most, deadline, executor, done); });
  }
  std::optional<access::Resolved> resolved(const RepoId& id) {
    return call<access::Resolved>(
        world, [&](auto executor, auto done) { access::resolve(names.at(0), id, a_user(ada), directory::AccessLevel::admin, deadline, executor, done); });
  }
  std::optional<access::Resolved> resolved(const std::string& name) {
    return call<access::Resolved>(world, [&](auto executor, auto done) {
      access::resolve(names.at(0), "ada", name, a_user(ada), directory::AccessLevel::admin, deadline, executor, done);
    });
  }
  directory::User a_user(const directory::UserId& id) {
    const auto read =
        call<directory::Found<directory::Named<directory::User>>>(world, [&](auto executor, auto done) { names.at(0)->user(id, deadline, executor, done); });
    EXPECT_TRUE(read && read->value) << (read ? read->why : "never answered");
    return read && read->value ? read->value->entry.record : directory::User{};
  }
  // The ids a listing gave, page by page to its end, and how many pages.
  template <class Cursor, class Ask>
  std::pair<std::vector<RepoId>, size_t> every(Ask ask) {
    std::vector<RepoId> ids;
    std::optional<Cursor> after;
    for (size_t pages = 1; pages <= 20; ++pages) {
      const auto page = ask(after);
      EXPECT_TRUE(page && page->finished) << (page ? page->why : "never answered");
      if (!page || !page->finished) return {ids, pages};
      for (const auto& item : page->items) ids.push_back(item.record.id);
      if (page->complete) return {ids, pages};
      EXPECT_TRUE(page->next) << "a page that is not the last gave no next";
      if (!page->next) return {ids, pages};
      if constexpr (std::is_same_v<Cursor, RepoId>) {
        after = RepoId::parse(*page->next);
        EXPECT_TRUE(after) << *page->next;
      } else {
        after = *page->next;
      }
    }
    ADD_FAILURE() << "the listing never ended";
    return {ids, 0};
  }
  // A directory on node 0 whose every read of a marker fails.
  std::shared_ptr<const Directory> markers_unread() {
    unread = std::make_unique<MarkersUnread>(registers(0));
    const auto opened = call<std::pair<std::shared_ptr<const Directory>, std::string>>(world, [&](auto executor, auto done) {
      Directory::open(*unread, time, deadline, executor,
                      [done](std::shared_ptr<const Directory> got, std::string why) { done({std::move(got), std::move(why)}); });
    });
    EXPECT_TRUE(opened && opened->first) << (opened ? opened->second : "never answered");
    return opened ? opened->first : nullptr;
  }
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

  std::unique_ptr<MarkersUnread> unread;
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

// Each read of a repository, with a record and name brought back beside its
// marker and no purge yet run.

TEST_F(PurgeTest, ARecordBroughtBackIsNotFoundById) {
  const auto [gone, kept] = brought_back_and_kept();
  const auto read = by_id(gone.id);
  ASSERT_TRUE(read && read->finished) << (read ? read->why : "never answered");
  EXPECT_FALSE(read->value);
  const auto other = by_id(kept.id);
  ASSERT_TRUE(other && other->value);
  EXPECT_EQ(other->value->record.id, kept.id);
  EXPECT_EQ(keys(gone.id).size(), 5u);
}

TEST_F(PurgeTest, ARecordBroughtBackIsNotFoundByPath) {
  const auto [gone, kept] = brought_back_and_kept();
  const auto read = by_path("forge");
  ASSERT_TRUE(read && read->finished) << (read ? read->why : "never answered");
  EXPECT_FALSE(read->value);
  const auto other = by_path("kept");
  ASSERT_TRUE(other && other->value);
  EXPECT_EQ(other->value->record.id, kept.id);
}

TEST_F(PurgeTest, ARecordBroughtBackIsNotFoundWithItsName) {
  const auto [gone, kept] = brought_back_and_kept();
  const auto read = named(gone.id);
  ASSERT_TRUE(read && read->finished) << (read ? read->why : "never answered");
  EXPECT_FALSE(read->value);
  const auto other = named(kept.id);
  ASSERT_TRUE(other && other->value);
  EXPECT_TRUE(other->value->holds_name);
}

TEST_F(PurgeTest, ARecordBroughtBackIsNotResolvedByIdOrPath) {
  const auto [gone, kept] = brought_back_and_kept();
  for (const auto& read : {resolved(gone.id), resolved(std::string("forge"))}) {
    ASSERT_TRUE(read && read->finished) << (read ? read->why : "never answered");
    EXPECT_FALSE(read->repo);
  }
  for (const auto& read : {resolved(kept.id), resolved(std::string("kept"))}) {
    ASSERT_TRUE(read && read->repo) << (read ? read->why : "never answered");
    EXPECT_EQ(read->repo->record.id, kept.id);
  }
}

TEST_F(PurgeTest, ARecordBroughtBackIsInNeitherListing) {
  const auto [gone, kept] = brought_back_and_kept();
  for (const auto& page : {all(std::nullopt, 100), adas(std::nullopt, 100)}) {
    ASSERT_TRUE(page && page->finished) << (page ? page->why : "never answered");
    EXPECT_TRUE(page->complete);
    ASSERT_EQ(page->items.size(), 1u);
    EXPECT_EQ(page->items.front().record.id, kept.id);
  }
}

// One repository to a page, two of the three marked: the listing still reaches
// its end, past pages with nothing to show.
TEST_F(PurgeTest, APageWhoseEveryRepositoryIsMarkedLeadsToTheNext) {
  const auto a = make("a");
  const auto b = make("b");
  const auto kept = make("kept");
  for (const auto& repo : {a, b}) {
    remove(repo);
    bring_back(repo);
  }
  const auto [ids, pages] = every<RepoId>([&](const std::optional<RepoId>& after) { return all(after, 1); });
  EXPECT_EQ(ids, std::vector<RepoId>{kept.id});
  EXPECT_GE(pages, 3u);
  const auto [owned, owned_pages] = every<std::string>([&](const std::optional<std::string>& after) { return adas(after, 1); });
  EXPECT_EQ(owned, std::vector<RepoId>{kept.id});
  EXPECT_GE(owned_pages, 3u);
}

// Nothing is deleted here: each read must still ask for the marker, and fails
// when it cannot.
TEST_F(PurgeTest, AMarkerWhoseReadCannotHappenFailsEachRead) {
  const auto kept = make("kept");
  const auto d = markers_unread();
  ASSERT_TRUE(d);
  const auto expect_failed = [](const auto& read, const char* what) {
    ASSERT_TRUE(read) << what << " never answered";
    EXPECT_FALSE(read->finished) << what;
    EXPECT_NE(read->why.find(MarkersUnread::why), std::string::npos) << what << ": " << read->why;
  };
  expect_failed(by_id(kept.id, d.get()), "repo");
  expect_failed(by_path("kept", d.get()), "repo_at_path");
  expect_failed(named(kept.id, d.get()), "named_repo");
  expect_failed(all(std::nullopt, 100, d.get()), "repos");
  expect_failed(adas(std::nullopt, 100, d.get()), "repos_of");
}

// Only a deletion writes the marker's key, so its presence is the answer,
// whatever its bytes; the purge is the one that warns of them.
TEST_F(PurgeTest, AMarkerThatDoesNotDecodeIsADeletionAllTheSame) {
  const auto gone = make("forge");
  const auto kept = make("kept");
  put({dagda::heads::RegisterOp::put(directory::deleted_repo_key(gone.id), directory::Bytes{0xff})});
  const auto read = by_id(gone.id);
  ASSERT_TRUE(read && read->finished) << (read ? read->why : "never answered");
  EXPECT_FALSE(read->value);
  const auto path = by_path("forge");
  ASSERT_TRUE(path && path->finished) << (path ? path->why : "never answered");
  EXPECT_FALSE(path->value);
  for (const auto& page : {all(std::nullopt, 100), adas(std::nullopt, 100)}) {
    ASSERT_TRUE(page && page->finished) << (page ? page->why : "never answered");
    EXPECT_TRUE(page->complete);
    ASSERT_EQ(page->items.size(), 1u);
    EXPECT_EQ(page->items.front().record.id, kept.id);
  }
}

// The name brought back is found by no read, and is not given again until the
// purge removes it (the API's 409); create_repo is not widened.
TEST_F(PurgeTest, ANameBroughtBackIsTakenUntilThePurgeAndFreeAfterIt) {
  const auto [gone, kept] = brought_back_and_kept();
  directory::Repo again;
  again.id = RepoId::random();
  again.owner = directory::Owner::of(ada);
  again.name = "forge";
  const auto create = [&] {
    return call<directory::Written>(world, [&](auto executor, auto done) { names.at(0)->create_repo(again, deadline, executor, done); });
  };
  const auto taken = create();
  ASSERT_TRUE(taken);
  EXPECT_EQ(taken->outcome, directory::Written::Outcome::conflict) << taken->why;
  const auto purge = a_purge();
  purge->ask(gone.id);
  settle(*purge);
  expect_gone(gone);
  const auto made = create();
  ASSERT_TRUE(made);
  EXPECT_TRUE(made->done()) << made->why << made->conflict;
}

// The owner's removal passes over a repository that is marked, so the user
// may go while its record and name are still there: the purge removes them
// with no owner to find.
TEST_F(PurgeTest, AnOwnerGoneBeforeThePurgeLeavesNothingOfTheRepository) {
  const auto gone = make("forge");
  remove(gone);
  bring_back(gone);
  const auto user =
      call<directory::Found<directory::Named<directory::User>>>(world, [&](auto executor, auto done) { names.at(0)->user(ada, deadline, executor, done); });
  ASSERT_TRUE(user && user->value);
  const auto removed = call<directory::Written>(world, [&](auto executor, auto done) { names.at(0)->delete_user(*user->value, deadline, executor, done); });
  ASSERT_TRUE(removed);
  ASSERT_TRUE(removed->done()) << removed->why << removed->conflict;
  const auto purge = a_purge();
  purge->ask(gone.id);
  settle(*purge);
  expect_gone(gone);
  for (const auto& key : {directory::repo_key(gone.id), directory::repo_name_key(gone.owner, gone.name)}) {
    const auto held =
        call<dagda::RegisterRead>(world, [&](auto executor, auto done) { registers(0).get(names.at(0)->space(), key, deadline, executor, done); });
    ASSERT_TRUE(held && held->finished) << key << ": " << (held ? held->why : "never answered");
    EXPECT_FALSE(held->value) << key;
  }
}

}  // namespace
}  // namespace ilmarinen::repo
