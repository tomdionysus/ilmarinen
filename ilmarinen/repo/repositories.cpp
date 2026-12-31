//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/repo/repositories.h"

#include <algorithm>
#include <stdexcept>
#include <type_traits>
#include <variant>

#include "dannan/contract/thread_safety.h"
#include "dannan/encoding/base.h"

namespace ilmarinen::repo {
namespace {

const RepoId& repo_of(const Operation& operation) {
  return std::visit([](const auto& op) -> const RepoId& { return op.repo; }, operation);
}

// The shard spaces' opens, gathered: the last to complete answers.
struct Opening {
  explicit Opening(uint32_t shards) : spaces(shards), pending(shards) {}
  dannan::contract::Mutex mutex;
  std::vector<dagda::heads::SpaceId> spaces DANNAN_GUARDED_BY(mutex);
  size_t pending DANNAN_GUARDED_BY(mutex);
  std::string why DANNAN_GUARDED_BY(mutex);
};

// A page of `prefix`'s entries as items, each kept only when `item` gives
// one; an entry not of the kind fails the page.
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
  out.finished = true;
  out.stopped = got.page.stopped;
  out.complete = got.page.complete();
  if (!out.complete && got.page.next.after) out.next = got.page.next.after->substr(prefix.size());
  return out;
}

// Why a call was ended by the stop.
constexpr const char* stopping = "the node is stopping";

// The answer of a read the stop ends.
template <class T>
T unread() {
  T out;
  out.why = stopping;
  return out;
}

dannan::sched::Cursor<std::string> cursor(const std::string& prefix, const std::optional<std::string>& from) {
  dannan::sched::Cursor<std::string> out;
  if (from) out.after = prefix + *from;
  return out;
}

}  // namespace

void Repositories::open(dagda::Context& context, uint32_t shards, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, Opened done) {
  if (shards == 0) throw std::invalid_argument("repositories: no shards");
  auto owner = std::make_shared<const ShardOwner>();
  auto opening = std::make_shared<Opening>(shards);
  auto finished = std::make_shared<Opened>(std::move(done));
  for (uint32_t shard = 0; shard < shards; ++shard) {
    context.heads().open(owner->spec(shard), deadline, executor, [&context, owner, opening, finished, shard](dagda::SpaceOpened opened) {
      std::vector<dagda::heads::SpaceId> spaces;
      std::string why;
      {
        dannan::contract::Lock lock(opening->mutex);
        opening->spaces[shard] = opened.space;
        if (!opened.opened && opening->why.empty()) opening->why = shard_name(shard) + ": " + opened.why;
        if (--opening->pending != 0) return;
        spaces = std::move(opening->spaces);
        why = std::move(opening->why);
      }
      if (!why.empty()) {
        (*finished)(nullptr, why);
        return;
      }
      (*finished)(std::make_shared<const Repositories>(context, std::move(spaces), owner), {});
    });
  }
}

const dagda::heads::SpaceId& Repositories::space_of(const RepoId& repo) const { return _spaces.at(shard_of(repo, shards())); }

void Repositories::caught_up(const RepoId& repo, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor,
                             std::function<void(dagda::CaughtUp)> done) const {
  _calls.call<dagda::CaughtUp>(executor, std::move(done), unread<dagda::CaughtUp>(), [&](auto told) {
    _context.heads().caught_up(space_of(repo), dagda::heads::Freshness::fresh, deadline, executor,
                               [self = shared_from_this(), done = std::move(told)](dagda::CaughtUp answer) { done(std::move(answer)); });
  });
}

void Repositories::converge(const RepoId& repo, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, Read<bool> done) const {
  _calls.call<Found<bool>>(executor, std::move(done), unread<Found<bool>>(), [&](auto told) {
    _context.heads().read(space_of(repo), dagda::HeadRead::converged, deadline, executor,
                          [self = shared_from_this(), done = std::move(told)](dagda::HeadReadEvidence evidence) {
                            Found<bool> out;
                            out.finished = evidence.finished;
                            out.why = std::move(evidence.why);
                            if (evidence.view) {
                              out.value = true;
                              out.at = dagda::heads::HeadIdentity{evidence.view->generation, evidence.view->hash};
                            }
                            done(std::move(out));
                          });
  });
}

void Repositories::commit(std::vector<Operation> operations, bool atomic, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor,
                          Wrote done) const {
  if (operations.empty()) throw std::invalid_argument("repositories: a commit of no operations");
  const RepoId repo = repo_of(operations.front());
  for (const auto& operation : operations)
    if (repo_of(operation) != repo) throw std::invalid_argument("repositories: a commit of more than one repository");
  // The attempt may still be writing the outcomes when the stop comes, so the
  // cut answer has none.
  Committed cut;
  cut.why = std::string(stopping) + ": whether the commit was made is not known";
  auto outcomes = std::make_shared<Outcomes>();
  auto mutation = _owner->mutation(std::move(operations), atomic, outcomes);
  _calls.call<Committed>(executor, std::move(done), std::move(cut), [&](auto told) {
    _context.heads().mutate_delta(space_of(repo), std::move(mutation), deadline, executor,
                                  [self = shared_from_this(), outcomes, done = std::move(told)](dagda::MutationEvidence evidence) {
                                    Committed out;
                                    out.outcomes = outcomes->outcomes;
                                    if (evidence.finished) {
                                      out.result = Committed::Result::done;
                                      out.commit = std::move(evidence.outcome);
                                    } else {
                                      out.result = outcomes->refused ? Committed::Result::refused : Committed::Result::failed;
                                      out.why = std::move(evidence.why);
                                    }
                                    done(std::move(out));
                                  });
  });
}

template <class S>
void Repositories::slot(const RepoId& repo, std::string key, std::optional<dagda::heads::HeadIdentity> at, std::chrono::milliseconds deadline,
                        boost::asio::any_io_executor executor, Read<S> done) const {
  const auto& space = space_of(repo);
  _calls.call<Found<S>>(executor, std::move(done), unread<Found<S>>(), [&](auto told) {
    _context.heads().lookup(_owner->tree(), space, at, key, deadline, executor,
                            [self = shared_from_this(), key, done = std::move(told)](dagda::HeadLookup<Entry> got) {
                              Found<S> out;
                              out.at = got.at;
                              if (!got.finished) {
                                out.why = std::move(got.why);
                              } else if (!got.value) {
                                out.finished = true;
                              } else if (auto* held = std::get_if<S>(&got.value->slot)) {
                                out.finished = true;
                                // A deleted ref is read as its deletion, which a push is
                                // compared with; a deletion of any other kind as none.
                                if (std::is_same_v<S, RefSlot> || live(*got.value)) out.value = std::move(*held);
                              } else {
                                out.why = "a repository entry not of its key's kind: " + key;
                              }
                              done(std::move(out));
                            });
  });
}

void Repositories::meta(const RepoId& repo, std::optional<dagda::heads::HeadIdentity> at, std::chrono::milliseconds deadline,
                        boost::asio::any_io_executor executor, Read<MetaSlot> done) const {
  slot<MetaSlot>(repo, meta_key(repo), at, deadline, std::move(executor), std::move(done));
}

void Repositories::ref(const RepoId& repo, std::string name, std::optional<dagda::heads::HeadIdentity> at, std::chrono::milliseconds deadline,
                       boost::asio::any_io_executor executor, Read<RefSlot> done) const {
  slot<RefSlot>(repo, ref_key(repo, name), at, deadline, std::move(executor), std::move(done));
}

void Repositories::multi_pack_index(const RepoId& repo, std::optional<dagda::heads::HeadIdentity> at, std::chrono::milliseconds deadline,
                                    boost::asio::any_io_executor executor, Read<MidxSlot> done) const {
  slot<MidxSlot>(repo, midx_key(repo), at, deadline, std::move(executor), std::move(done));
}

void Repositories::reach_index(const RepoId& repo, std::optional<dagda::heads::HeadIdentity> at, std::chrono::milliseconds deadline,
                               boost::asio::any_io_executor executor, Read<ReachSlot> done) const {
  slot<ReachSlot>(repo, reach_key(repo), at, deadline, std::move(executor), std::move(done));
}

void Repositories::lfs(const RepoId& repo, const LfsOid& oid, std::optional<dagda::heads::HeadIdentity> at, std::chrono::milliseconds deadline,
                       boost::asio::any_io_executor executor, Read<LfsSlot> done) const {
  slot<LfsSlot>(repo, lfs_key(repo, oid), at, deadline, std::move(executor), std::move(done));
}

void Repositories::refs(const RepoId& repo, std::optional<std::string> from, size_t limit, std::optional<dagda::heads::HeadIdentity> at,
                        std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, Page<std::pair<std::string, RefSlot>> done) const {
  if (limit == 0) throw std::invalid_argument("repositories: a page of no refs");
  auto prefix = ref_prefix(repo);
  _calls.call<Listing<std::pair<std::string, RefSlot>>>(executor, std::move(done), unread<Listing<std::pair<std::string, RefSlot>>>(), [&](auto told) {
    _context.heads().list(_owner->tree(), space_of(repo), at, prefix, cursor(prefix, from), limit, deadline, executor,
                          [self = shared_from_this(), prefix, done = std::move(told)](dagda::HeadListing<Entry> got) {
                            done(page_of<std::pair<std::string, RefSlot>>(std::move(got), prefix,
                                                                          [](std::string name, Entry entry) -> std::optional<std::pair<std::string, RefSlot>> {
                                                                            auto* held = std::get_if<RefSlot>(&entry.slot);
                                                                            if (!held) return std::nullopt;
                                                                            return std::pair{std::move(name), std::move(*held)};
                                                                          }));
                          });
  });
}

void Repositories::lfs_objects(const RepoId& repo, std::optional<std::string> from, size_t limit, std::optional<dagda::heads::HeadIdentity> at,
                               std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, Page<std::pair<LfsOid, LfsSlot>> done) const {
  if (limit == 0) throw std::invalid_argument("repositories: a page of no LFS objects");
  auto prefix = lfs_prefix(repo);
  _calls.call<Listing<std::pair<LfsOid, LfsSlot>>>(executor, std::move(done), unread<Listing<std::pair<LfsOid, LfsSlot>>>(), [&](auto told) {
    _context.heads().list(_owner->tree(), space_of(repo), at, prefix, cursor(prefix, from), limit, deadline, executor,
                          [self = shared_from_this(), prefix, done = std::move(told)](dagda::HeadListing<Entry> got) {
                            done(page_of<std::pair<LfsOid, LfsSlot>>(std::move(got), prefix,
                                                                     [](const std::string& hex, Entry entry) -> std::optional<std::pair<LfsOid, LfsSlot>> {
                                                                       auto* held = std::get_if<LfsSlot>(&entry.slot);
                                                                       const auto bytes = dannan::encoding::unhex(hex);
                                                                       LfsOid oid{};
                                                                       if (!held || !bytes || bytes->size() != oid.size()) return std::nullopt;
                                                                       std::copy(bytes->begin(), bytes->end(), oid.begin());
                                                                       return std::pair{oid, std::move(*held)};
                                                                     }));
                          });
  });
}

void Repositories::live_keys(const RepoId& repo, std::optional<std::string> from, size_t limit, std::optional<dagda::heads::HeadIdentity> at,
                             std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, Page<std::string> done) const {
  if (limit == 0) throw std::invalid_argument("repositories: a page of no keys");
  auto prefix = repo_prefix(repo);
  _calls.call<Listing<std::string>>(executor, std::move(done), unread<Listing<std::string>>(), [&](auto told) {
    _context.heads().list(_owner->tree(), space_of(repo), at, prefix, cursor(prefix, from), limit, deadline, executor,
                          [self = shared_from_this(), prefix, meta = meta_key(repo), done = std::move(told)](dagda::HeadListing<Entry> got) {
                            std::erase_if(got.page.items, [&](const auto& item) { return item.first == meta || !live(item.second); });
                            done(page_of<std::string>(std::move(got), prefix,
                                                      [&prefix](const std::string& name, const Entry&) { return std::optional<std::string>(prefix + name); }));
                          });
  });
}

void Repositories::packs(const RepoId& repo, std::optional<std::string> from, size_t limit, std::optional<dagda::heads::HeadIdentity> at,
                         std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, Page<std::pair<PackId, PackSlot>> done) const {
  if (limit == 0) throw std::invalid_argument("repositories: a page of no packs");
  auto prefix = pack_prefix(repo);
  _calls.call<Listing<std::pair<PackId, PackSlot>>>(executor, std::move(done), unread<Listing<std::pair<PackId, PackSlot>>>(), [&](auto told) {
    _context.heads().list(_owner->tree(), space_of(repo), at, prefix, cursor(prefix, from), limit, deadline, executor,
                          [self = shared_from_this(), prefix, done = std::move(told)](dagda::HeadListing<Entry> got) {
                            done(page_of<std::pair<PackId, PackSlot>>(
                                std::move(got), prefix, [&prefix](const std::string& hex, Entry entry) -> std::optional<std::pair<PackId, PackSlot>> {
                                  auto* held = std::get_if<PackSlot>(&entry.slot);
                                  const auto pack = pack_of_key(prefix + hex);
                                  if (!held || !pack) return std::nullopt;
                                  return std::pair{*pack, std::move(*held)};
                                }));
                          });
  });
}

}  // namespace ilmarinen::repo
