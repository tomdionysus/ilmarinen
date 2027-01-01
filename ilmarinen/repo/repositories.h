//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// The repositories' refs, packs and settings in Dagda (design, sections 4.2
// to 4.4): the K shard spaces `ilmarinen.repos.<n>`, opened on this node with
// ShardOwner's spec, every commit one Heads::mutate_delta on the shard that
// holds the repository, every read one Heads::lookup or Heads::list of the
// owner's tree. Ilmarinen keeps no copy.
//
// A commit is acknowledged once it is in this node's head (design 4.4: no
// node is special, and the only node working accepts every write); it then
// spreads to the others and folds into theirs when they meet, a ref moved on
// both sides becoming a conflicted ref. A commit an operation refused (a
// stale ref, all or nothing when atomic) commits nothing and is reported
// refused, with each operation's outcome.
//
// Reads are at this node's current view of the shard, or at the head `at`
// names (a read's own `at`), so an advertisement reads the meta and every
// page of refs at one head.
//
// Contract. Every call takes a deadline and the caller's executor and
// completes there, exactly once, never inline (Dagda's calls post to it); a
// commit waits on Dagda's Heads::mutate_waits, a read on the spaces' thread.
// A read that finds nothing finishes with no value; `finished` false means it
// could not happen, and `why` says why. An entry not of its key's kind fails
// the read, naming the key. Operations past the bounds, or of more than one
// repository, throw std::invalid_argument before anything starts.
//
// A stop ends every call out, each answered on its own executor as one that
// could not happen, and every later one, which reaches the store no more; a
// commit cut so is answered `failed`, with no outcomes, its `why` saying that
// whether it was made is not known. What the store answers later reaches
// nothing of the caller's.
//
// Thread-safe: immutable once opened, but for its stop, and kept alive by each
// call it starts.

#include <boost/asio/any_io_executor.hpp>
#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "dagda/context.h"
#include "dannan/sched/walk.h"
#include "dannan/sched/work.h"
#include "ilmarinen/limit/calls_out.h"
#include "ilmarinen/repo/shard.h"

namespace ilmarinen::repo {

// What a read found at head `at`: `finished`, with `value` none for nothing;
// or not, with `why`.
template <class T>
struct Found {
  bool finished = false;
  std::optional<T> value;
  dagda::heads::HeadIdentity at;
  std::string why;
};

// A page of a listing, in key order, at head `at`. `complete`: the listing
// reached its end; otherwise it stopped at its limit or deadline (`stopped`
// says which), and `next` is the cursor to go on from.
template <class T>
struct Listing {
  bool finished = false;
  std::vector<T> items;
  bool complete = false;
  std::optional<std::string> next;
  dannan::sched::Stop stopped = dannan::sched::Stop::end;
  dagda::heads::HeadIdentity at;
  std::string why;
};

// A page of `prefix`'s entries as items, each kept only when `item` gives
// one; an entry not of the kind fails the page, and so does a page that
// stopped with no cursor to go on from.
template <class T, class Make>
Listing<T> page_of(dagda::HeadListing<Entry>&& got, const std::string& prefix, Make item) {
  Listing<T> out;
  out.at = got.at;
  if (!got.finished) {
    out.why = std::move(got.why);
    return out;
  }
  for (auto& [key, entry] : got.page.items) {
    auto made = item(key.substr(prefix.size()), std::move(entry));
    if (!made) {
      out.why = "a repository entry not of its key's kind: " + key;
      return out;
    }
    out.items.push_back(std::move(*made));
  }
  out.stopped = got.page.stopped;
  out.complete = got.page.complete();
  if (!out.complete) {
    // A walk stopped before its first item on a listing's first page: going
    // on would start it again, and ending would take it for the whole.
    if (!got.page.next.after) {
      out.why = "the listing of " + prefix + " stopped with no cursor to go on from";
      return out;
    }
    out.next = got.page.next.after->substr(prefix.size());
  }
  out.finished = true;
  return out;
}

// What a commit came to.
struct Committed {
  enum class Result : uint8_t {
    done,     // committed in this node's head, or already there
    refused,  // an operation refused it on this node's view: nothing was committed
    failed    // it could not happen, or past the deadline: it may yet land
  };
  Result result = Result::failed;
  // Each operation's outcome, in order, as the attempt that ended found them;
  // empty when no attempt reached them.
  std::vector<Outcome> outcomes;
  std::optional<dagda::heads::CommitOutcome> commit;
  std::string why;
  bool done() const noexcept { return result == Result::done; }
};

class Repositories : public std::enable_shared_from_this<Repositories> {
 public:
  static constexpr dannan::sched::ThreadSafety safety = dannan::sched::ThreadSafety::thread_safe;

  using Opened = std::function<void(std::shared_ptr<const Repositories>, std::string why)>;
  using Wrote = std::function<void(Committed)>;
  template <class T>
  using Read = std::function<void(Found<T>)>;
  template <class T>
  using Page = std::function<void(Listing<T>)>;

  // Opens or joins the `shards` shard spaces on this node; `done` is given
  // the repositories, or none and why not. `context` outlives them. Throws
  // std::invalid_argument for no shards.
  static void open(dagda::Context& context, uint32_t shards, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, Opened done);

  uint32_t shards() const noexcept { return static_cast<uint32_t>(_spaces.size()); }
  // Every shard space, in shard order.
  const std::vector<dagda::heads::SpaceId>& spaces() const noexcept { return _spaces; }
  // The shard space holding `repo` on this node.
  const dagda::heads::SpaceId& space_of(const RepoId& repo) const;

  // The operations, all of one repository, as one commit on its shard
  // (ShardOwner::mutation): `atomic` all or nothing.
  void commit(std::vector<Operation> operations, bool atomic, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, Wrote done) const;

  // The repository's meta: none for no such repository, or one deleted.
  void meta(const RepoId& repo, std::optional<dagda::heads::HeadIdentity> at, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor,
            Read<MetaSlot> done) const;
  // One ref by its full name: none for never written, or dropped once its
  // deletion lapsed.
  void ref(const RepoId& repo, std::string name, std::optional<dagda::heads::HeadIdentity> at, std::chrono::milliseconds deadline,
           boost::asio::any_io_executor executor, Read<RefSlot> done) const;
  // The refs by full name, at most `limit`, after `from` (a page's `next`).
  void refs(const RepoId& repo, std::optional<std::string> from, size_t limit, std::optional<dagda::heads::HeadIdentity> at, std::chrono::milliseconds deadline,
            boost::asio::any_io_executor executor, Page<std::pair<std::string, RefSlot>> done) const;
  // The packs by id, as refs() pages them.
  void packs(const RepoId& repo, std::optional<std::string> from, size_t limit, std::optional<dagda::heads::HeadIdentity> at,
             std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, Page<std::pair<PackId, PackSlot>> done) const;
  // The whole keys of the entries that still hold something, the meta's not
  // among them: what PurgeKeys is given once the repository is deleted. A page
  // reads at most `limit` entries, so it may name fewer, or none, and not be
  // the last.
  void live_keys(const RepoId& repo, std::optional<std::string> from, size_t limit, std::optional<dagda::heads::HeadIdentity> at,
                 std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, Page<std::string> done) const;
  // The multi-pack index: none before the first repack.
  void multi_pack_index(const RepoId& repo, std::optional<dagda::heads::HeadIdentity> at, std::chrono::milliseconds deadline,
                        boost::asio::any_io_executor executor, Read<MidxSlot> done) const;
  // The reachability index (design 4.5): none before the first build.
  void reach_index(const RepoId& repo, std::optional<dagda::heads::HeadIdentity> at, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor,
                   Read<ReachSlot> done) const;
  // Where a Git LFS object's bytes are (design 4.7): none for an object the
  // repository has never stored.
  void lfs(const RepoId& repo, const LfsOid& oid, std::optional<dagda::heads::HeadIdentity> at, std::chrono::milliseconds deadline,
           boost::asio::any_io_executor executor, Read<LfsSlot> done) const;
  // The Git LFS objects by id, as refs() pages them.
  void lfs_objects(const RepoId& repo, std::optional<std::string> from, size_t limit, std::optional<dagda::heads::HeadIdentity> at,
                   std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, Page<std::pair<LfsOid, LfsSlot>> done) const;
  // Whether this node is caught up with its peers in the shard holding
  // `repo`, asked fresh (Dagda's Freshness::fresh): every head the peers it
  // hears hold is covered here, or the answer is no by the deadline (design
  // 4.5). Dagda's evidence as it gives it.
  void caught_up(const RepoId& repo, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor,
                 std::function<void(dagda::CaughtUp)> done) const;
  // Takes the heads of `repo`'s shard that the peers it can reach hold (a
  // converged read): `value` true and `at` the head reached, or none for a
  // space with no head yet.
  void converge(const RepoId& repo, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, Read<bool> done) const;

  // Ends what is out. Does not wait.
  void stop() const { _calls.stop(); }

  Repositories(dagda::Context& context, std::vector<dagda::heads::SpaceId> spaces, std::shared_ptr<const ShardOwner> owner)
      : _context(context), _spaces(std::move(spaces)), _owner(std::move(owner)) {}

 private:
  template <class S>
  void slot(const RepoId& repo, std::string key, std::optional<dagda::heads::HeadIdentity> at, std::chrono::milliseconds deadline,
            boost::asio::any_io_executor executor, Read<S> done) const;

  dagda::Context& _context;
  const std::vector<dagda::heads::SpaceId> _spaces;
  const std::shared_ptr<const ShardOwner> _owner;
  // Thread-safe itself; the stop is the one thing that changes.
  mutable limit::CallsOut _calls;
};

}  // namespace ilmarinen::repo
