//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// The directory (design, section 5): users, organisations and membership,
// repositories' settings, access, SSH keys and tokens, in one register space
// of Dagda's, `ilmarinen.directory`, opened through Context::registers(), on
// every node. Ilmarinen keeps no copy: every read is the space's, at one
// head, and every write is one register commit, all or nothing.
//
// Names. Making a user, an organisation or a repository writes its name's
// register on condition that the name is free, in the same commit as the
// record. The condition holds on this node's view only (Dagda's register
// guide, "Conditional writes"): two nodes on two sides of a split can each
// give one name away, and the merge keeps the later. The record whose name
// register no longer names it reads with `holds_name` false: such a user is
// shown as needing a rename, and refused sign-in until renamed (section 5).
//
// Contract. Every operation takes a deadline and the caller's executor and
// completes there, exactly once, never inline (Dagda's calls post to it);
// it waits on the register space's thread (Dagda's Heads::mutate_waits for
// a write, Space::entries_waits for a read). A read that finds nothing
// finishes with no value; `finished` false means the read could not
// happen, and `why` says why. A write refused by a condition is a
// conflict naming the register, never a failure. A register that does not
// decode as its kind fails the read, naming the key, never its bytes. A
// write whose record is outside its bounds throws std::invalid_argument
// before anything starts.
//
// Thread-safe: a Directory is immutable once opened.

#include <boost/asio/any_io_executor.hpp>
#include <chrono>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "dagda/context.h"
#include "dannan/sched/walk.h"
#include "dannan/sched/work.h"
#include "ilmarinen/directory/records.h"

namespace ilmarinen::directory {

// The register space's name.
inline constexpr const char* space_name = "ilmarinen.directory";

// A record as one head held it, with the version a conditional write names.
template <class T>
struct Entry {
  T record;
  dagda::heads::RegisterVersion version;
};

// A user, organisation or repository, and whether its name's register still names it.
template <class T>
struct Named {
  Entry<T> entry;
  bool holds_name = false;
  // The name register's version, when it names this record.
  std::optional<dagda::heads::RegisterVersion> name_version;
};

// What a read found: `finished`, with `value` none for nothing; or not,
// with `why`.
template <class T>
struct Found {
  bool finished = false;
  std::optional<T> value;
  std::string why;
};

// A page of a listing, in key order. `complete`: the listing reached its
// end; otherwise it stopped at its limit or deadline (`stopped` says
// which), and `next` is the cursor to go on from, none to start again.
template <class T>
struct Listed {
  bool finished = false;
  std::vector<T> items;
  bool complete = false;
  std::optional<std::string> next;
  dannan::sched::Stop stopped = dannan::sched::Stop::end;
  std::string why;
};

// What an owner has that is found through an index of theirs.
enum class Owned : uint8_t { ssh_key, token, repo };

// A page of the walk that writes the index: how many entries it wrote, and as
// a listing, whether it reached the end and where to go on from.
struct Indexed {
  bool finished = false;
  size_t written = 0;
  bool complete = false;
  std::optional<std::string> next;
  std::string why;
};

// What a write came to.
struct Written {
  enum class Outcome : uint8_t {
    done,      // committed, or already in the head
    conflict,  // a condition failed on this node's view: nothing was committed
    failed     // it could not happen, or the deadline passed (it may yet land)
  };
  Outcome outcome = Outcome::failed;
  std::string conflict;  // the register whose condition failed
  std::string why;
  bool done() const noexcept { return outcome == Outcome::done; }
};

class Directory {
 public:
  static constexpr dannan::sched::ThreadSafety safety = dannan::sched::ThreadSafety::thread_safe;

  using Opened = std::function<void(std::shared_ptr<const Directory>, std::string why)>;
  using Wrote = std::function<void(Written)>;
  template <class T>
  using Read = std::function<void(Found<T>)>;
  template <class T>
  using Page = std::function<void(Listed<T>)>;

  // Opens or joins the directory's space on this node; `done` is given the
  // directory, or none and why not. `context` outlives the directory.
  static void open(dagda::Context& context, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, Opened done);

  // Users. create_user writes the user and claims its name.
  void create_user(const User& user, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, Wrote done) const;
  // The user and its first token, in one commit: neither stands without the
  // other. Throws std::invalid_argument for a token of another user.
  void create_user(const User& user, const Token& token, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, Wrote done) const;
  void user(const UserId& id, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, Read<Named<User>> done) const;
  // Replaces the user's record, on condition that it is as `read` found it.
  // Another name is claimed, and the old one released if it was held: a
  // conflict when someone has it. The id and the time it was made are kept:
  // throws std::invalid_argument when one differs, or for a name GitHub would
  // refuse.
  void change_user(const Named<User>& read, const User& user, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, Wrote done) const;
  // Removes the user, its name if it held it, and every token and key its
  // index names, in one commit, on condition that each is as it was read: the
  // index must be whole (index_owned). A conflict naming a repository's name
  // register when the user owns one, whether or not it holds that name. `deadline` bounds each page read and the
  // commit. What is made for the user on another node meanwhile outlives it
  // and signs no one in; its memberships and access records name an id no one
  // has again.
  void delete_user(const Named<User>& read, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, Wrote done) const;

  // Listings. Each is one page: at most `limit` registers after `after`, read
  // at one head, an item's other registers with it. A page may hold fewer
  // items than `limit` and still not be the last (`complete`): a removed
  // register is visited and not listed. `next` is what to give as `after`.
  //
  // The users in id order (their `next` an id's text), whether or not each
  // still holds its name.
  void users(std::optional<UserId> after, size_t limit, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor,
             Page<Named<User>> done) const;

  // Who holds an owner name: none when no one does.
  void owner(std::string_view name, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, Read<Owner> done) const;

  // Organisations: create_org writes the organisation, claims its name and
  // makes `creator` its owner, in one commit.
  void create_org(const Org& org, const UserId& creator, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, Wrote done) const;
  void org(const OrgId& id, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, Read<Named<Org>> done) const;
  void set_member(const OrgId& org, const UserId& user, Member member, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor,
                  Wrote done) const;
  void remove_member(const OrgId& org, const UserId& user, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, Wrote done) const;
  void member(const OrgId& org, const UserId& user, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, Read<Member> done) const;
  // At most `limit` members after `from`, in user id order.
  void members(const OrgId& org, std::optional<std::string> from, size_t limit, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor,
               Page<std::pair<UserId, Member>> done) const;

  // Repositories: create_repo writes the repository and claims its name
  // under its owner.
  void create_repo(const Repo& repo, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, Wrote done) const;
  void repo(const RepoId& id, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, Read<Entry<Repo>> done) const;
  // The repository, and whether its name under its owner is still its own.
  void named_repo(const RepoId& id, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, Read<Named<Repo>> done) const;
  // Replaces the repository's record, on condition that it is as `read` found
  // it. Another name is claimed, and the old one released if it was held: a
  // conflict when another repository of the owner has it. The id, the owner,
  // the object format and the time it was made are kept: throws
  // std::invalid_argument when one differs, or for a name GitHub would refuse.
  void update_repo(const Named<Repo>& read, const Repo& repo, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, Wrote done) const;
  // Removes the repository, on condition that it is as `read` found it, frees
  // its name if it held it, and marks it deleted at `deleted_ns`: no read
  // here finds it again. What it holds in its shard, and its access records,
  // are left to the purge its marker asks for.
  void delete_repo(const Named<Repo>& read, int64_t deleted_ns, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, Wrote done) const;
  // The markers of deleted repositories, in id order (`next` an id's text);
  // and one's removal, on condition that it is as it was read.
  void deleted_repos(std::optional<RepoId> after, size_t limit, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor,
                     Page<Entry<DeletedRepo>> done) const;
  // One repository's marker: none when it was not deleted, or its marker is
  // forgotten.
  void deleted_repo(const RepoId& id, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, Read<Entry<DeletedRepo>> done) const;
  void forget_deleted_repo(const Entry<DeletedRepo>& read, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, Wrote done) const;
  // `/<owner>/<name>`, both read at one head: none when either name is free.
  void repo_at_path(std::string_view owner, std::string_view name, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor,
                    Read<Entry<Repo>> done) const;

  // Every repository in id order (`next` an id's text), whether or not each
  // still holds its name. An owner's: those that hold their names in order of
  // folded name (`next` a folded name), then in id order those that do not
  // (`next` name_mark, with an id's text after it once one page has been read).
  // A name whose repository is gone is not listed.
  void repos(std::optional<RepoId> after, size_t limit, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor,
             Page<Named<Repo>> done) const;
  void repos_of(const Owner& owner, std::optional<std::string> after, size_t limit, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor,
                Page<Named<Repo>> done) const;

  // Access a user is given to a repository.
  void set_access(const RepoId& repo, const UserId& user, Access access, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor,
                  Wrote done) const;
  void remove_access(const RepoId& repo, const UserId& user, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, Wrote done) const;
  void access(const RepoId& repo, const UserId& user, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, Read<Access> done) const;

  // The users given access to a repository, in id order (`next` an id's text);
  // and the removal of some of them in one commit: throws
  // std::invalid_argument for none.
  void accesses(const RepoId& repo, std::optional<UserId> after, size_t limit, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor,
                Page<std::pair<UserId, Access>> done) const;
  void remove_accesses(const RepoId& repo, const std::vector<UserId>& users, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor,
                       Wrote done) const;

  // The administrator role (records.h, AdministratorGrant). Giving it writes a
  // new grant: a conflict when that grant was written before, standing or ended.
  // Taking it away ends every standing grant this node holds, in one commit, and
  // is done with nothing to write when none stands; a grant made meanwhile, or
  // on another node and not heard of here, stands. `deadline` bounds each page
  // read and the commit. Neither asks for a majority.
  void give_administrator(const UserId& user, const GrantId& grant, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor,
                          Wrote done) const;
  void end_administrator(const UserId& user, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, Wrote done) const;
  // Whether any grant of the user's stands, as this node knows: always a value
  // when finished. One not finished makes nobody an administrator.
  void is_administrator(const UserId& user, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, Read<bool> done) const;
  // The user's grants, ended ones too, in id order (`next` an id's text).
  void grants_of(const UserId& user, std::optional<GrantId> after, size_t limit, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor,
                 Page<std::pair<GrantId, AdministratorGrant>> done) const;

  // SSH keys, each held once: adding a key another user holds is a conflict,
  // and so is removing one that is not as it was read. A user's, in
  // fingerprint order (`after` and `next` a fingerprint's hex digits).
  void add_key(const SshKey& key, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, Wrote done) const;
  void key(const std::array<uint8_t, 32>& fingerprint, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor,
           Read<Entry<SshKey>> done) const;
  void remove_key(const Entry<SshKey>& read, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, Wrote done) const;
  void keys_of(const UserId& user, std::optional<std::string> after, size_t limit, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor,
               Page<Entry<SshKey>> done) const;

  // Personal access tokens; a user's, in id order (`next` an id's text).
  void add_token(const Token& token, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, Wrote done) const;
  void token(const TokenId& id, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, Read<Token> done) const;
  void remove_token(const Token& token, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, Wrote done) const;

  void tokens_of(const UserId& user, std::optional<TokenId> after, size_t limit, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor,
                 Page<Entry<Token>> done) const;

  // The index that keys_of, tokens_of and the end of repos_of read is written
  // with each key, token and repository, but not by a build before 0.1.2, nor
  // for repositories by one before 0.2.0. This reads a page of every owner's and
  // writes each entry that is missing; what is there is not written again.
  // Until a walk of every page, those lists may leave out what such a build
  // wrote. An entry whose record is gone stands for nothing.
  void index_owned(Owned what, std::optional<std::string> after, size_t limit, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor,
                   std::function<void(Indexed)> done) const;

  // Names owed a settlement of their decided keys (records.h, OwedName): every
  // write above that makes, renames or deletes a named thing leaves one for
  // each name it touches, and a delete one marked `removed` for every name still
  // owed for the thing besides. In key order (`next` a key's part after the prefix);
  // one as it stands, none when it is settled; and one's removal, on condition
  // that it is as it was read.
  void owed_names(std::optional<std::string> after, size_t limit, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor,
                  Page<Entry<OwedName>> done) const;
  void owed_name(const std::string& name_key, const Bytes& claimant, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor,
                 Read<Entry<OwedName>> done) const;
  void settled_name(const Entry<OwedName>& read, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, Wrote done) const;
  // The key of the name the claimant's record has, with that record's version,
  // the claimant being what the name under `name_key` is held by: none when there
  // is no such record here.
  void present_name(const std::string& name_key, const Bytes& claimant, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor,
                    Read<Entry<std::string>> done) const;

  // The cluster's shard count, written once: a conflict on shards_key()
  // when it was already set, whatever to.
  void set_shards(const Shards& shards, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, Wrote done) const;
  // The shard count: none before `ilmarinend init` set it.
  void shards(std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, Read<Shards> done) const;

  const dagda::heads::SpaceId& space() const noexcept { return _space; }

  // Use open().
  Directory(dagda::Context& context, dagda::heads::SpaceId space) : _context(context), _space(space) {}

 private:
  void commit(std::vector<dagda::heads::RegisterOp> ops, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, Wrote done) const;
  template <class T>
  void named(std::string key, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, Read<Named<T>> done) const;
  // The owner's repositories that do not hold their names, after the id `after`.
  void nameless_repos_of(const Owner& owner, const std::string& after, size_t limit, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor,
                         Page<Named<Repo>> done) const;

  dagda::Context& _context;
  const dagda::heads::SpaceId _space;
};

}  // namespace ilmarinen::directory
