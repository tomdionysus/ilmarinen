//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/directory/directory.h"

#include <boost/asio/post.hpp>
#include <boost/asio/strand.hpp>
#include <stdexcept>

#include "ilmarinen/limit/call_limit.h"
#include "ilmarinen/limit/calls_out.h"

namespace ilmarinen::directory {

// The register space, each call of it one that stop() ends.
class Registers {
 public:
  using Executor = boost::asio::any_io_executor;
  using Deadline = std::chrono::milliseconds;

  Registers(DirectoryRegisters& store, dagda::heads::SpaceId space) : _store(store), _space(space) {}

  void get(std::string key, Deadline deadline, Executor executor, std::function<void(dagda::RegisterRead)> done) const {
    dagda::RegisterRead cut;
    cut.why = stopping;
    _calls.call<dagda::RegisterRead>(executor, std::move(done), std::move(cut),
                                     [&](auto told) { _store.get(_space, std::move(key), deadline, executor, std::move(told)); });
  }

  void get_at(const dagda::heads::HeadIdentity& at, std::string key, Deadline deadline, Executor executor,
              std::function<void(dagda::RegisterRead)> done) const {
    dagda::RegisterRead cut;
    cut.why = stopping;
    _calls.call<dagda::RegisterRead>(executor, std::move(done), std::move(cut),
                                     [&](auto told) { _store.get_at(_space, at, std::move(key), deadline, executor, std::move(told)); });
  }

  void list(std::string prefix, std::optional<std::string> from, size_t most, Deadline deadline, Executor executor,
            std::function<void(dagda::RegisterList)> done) const {
    dagda::RegisterList cut;
    cut.why = stopping;
    _calls.call<dagda::RegisterList>(executor, std::move(done), std::move(cut),
                                     [&](auto told) { _store.list(_space, std::move(prefix), std::move(from), most, deadline, executor, std::move(told)); });
  }

  void commit(std::vector<dagda::heads::RegisterOp> ops, Deadline deadline, Executor executor, std::function<void(dagda::RegisterEvidence)> done) const {
    dagda::RegisterEvidence cut;
    cut.mutation.why = std::string(stopping) + ": whether the write was made is not known";
    _calls.call<dagda::RegisterEvidence>(executor, std::move(done), std::move(cut),
                                         [&](auto told) { _store.commit(_space, std::move(ops), deadline, executor, std::move(told)); });
  }

  void stop() { _calls.stop(); }
  const dagda::heads::SpaceId& space() const noexcept { return _space; }

 private:
  static constexpr const char* stopping = "the node is stopping";

  DirectoryRegisters& _store;
  const dagda::heads::SpaceId _space;
  limit::CallsOut _calls;
};

namespace {

using dagda::RegisterEvidence;
using dagda::RegisterRead;
using dagda::heads::RegisterExpect;
using dagda::heads::RegisterOp;
using Executor = boost::asio::any_io_executor;
using Deadline = std::chrono::milliseconds;

// What each kind of named record is read with.
template <class T>
struct Kind;

template <>
struct Kind<User> {
  static User decode(std::span<const uint8_t> bytes) { return decode_user(bytes); }
  static Owner owner(const User& user) { return Owner::of(user.id); }
};

template <>
struct Kind<Org> {
  static Org decode(std::span<const uint8_t> bytes) { return decode_org(bytes); }
  static Owner owner(const Org& org) { return Owner::of(org.id); }
};

// `decode` of the register at `key`; on a register that is not one, false
// with `why` naming the key.
template <class T, class Decode>
bool decoded(const std::string& key, const dagda::heads::Register& held, Decode decode, std::optional<T>& out, std::string& why) {
  try {
    out = decode(held.value);
    return true;
  } catch (const MalformedRecord& error) {
    why = "the register " + key + " is not a record of its kind: " + error.what();
    return false;
  }
}

template <class T>
Found<T> failed(std::string why) {
  Found<T> out;
  out.why = std::move(why);
  return out;
}

template <class T>
Found<T> found(std::optional<T> value) {
  Found<T> out;
  out.finished = true;
  out.value = std::move(value);
  return out;
}

// What a call of several reads fails with once its limit is over.
constexpr std::string_view past_deadline = "past its deadline";

// Why the step at `what` was never started.
std::string late(std::string_view what) { return std::string(what) + ": " + std::string(past_deadline); }

// A single register, decoded.
template <class T, class Decode>
void read_one(const Registers& registers, std::string key, Decode decode, Deadline deadline, Executor executor, std::function<void(Found<T>)> done) {
  registers.get(key, deadline, executor, [key, decode, done = std::move(done)](RegisterRead read) {
    if (!read.finished) return done(failed<T>(read.why));
    if (!read.value) return done(found<T>(std::nullopt));
    std::optional<T> value;
    std::string why;
    if (!decoded<T>(key, *read.value, decode, value, why)) return done(failed<T>(why));
    done(found<T>(std::move(value)));
  });
}

// The repository at `key` as `read` found it.
void repo_from(const std::string& key, const RegisterRead& read, const std::function<void(Found<Entry<Repo>>)>& done) {
  if (!read.finished) return done(failed<Entry<Repo>>(read.why));
  if (!read.value) return done(found<Entry<Repo>>(std::nullopt));
  std::optional<Repo> repo;
  std::string why;
  if (!decoded<Repo>(key, *read.value, decode_repo, repo, why)) return done(failed<Entry<Repo>>(why));
  done(found<Entry<Repo>>(Entry<Repo>{std::move(*repo), read.value->version()}));
}

std::string_view suffix_after(std::string_view key, std::string_view prefix) { return key.substr(prefix.size()); }

// Marks `named` as holding its name when the name's register, `held` at
// `key`, names it; false with `why` when the register is not a name's.
template <class T>
bool holder_of(const std::string& key, const dagda::heads::Register& held, Named<T>& named, std::string& why) {
  std::optional<OwnerName> holder;
  if (!decoded<OwnerName>(key, held, decode_owner_name, holder, why)) return false;
  if (holder->owner == Kind<T>::owner(named.entry.record)) {
    named.holds_name = true;
    named.name_version = held.version();
  }
  return true;
}

// Where `list` stopped, as the page of its items to be filled in: its `next`
// is the key's part after `prefix`.
template <class T>
Listed<T> page_of(const dagda::RegisterList& list, std::string_view prefix) {
  Listed<T> out;
  if (!list.finished) {
    out.why = list.why;
    return out;
  }
  out.finished = true;
  out.stopped = list.page.stopped;
  out.complete = list.page.stopped == dannan::sched::Stop::end;
  if (!out.complete && list.page.next.after) out.next = std::string(suffix_after(*list.page.next.after, prefix));
  return out;
}

// The page as a read that could not happen, with the `why` it holds.
template <class T>
Listed<T> refused(Listed<T> page) {
  Listed<T> out;
  out.why = std::move(page.why);
  return out;
}

// The page, or with a `why`, the read that could not happen.
template <class T>
Listed<T> settled(Listed<T> page, std::string why) {
  if (why.empty()) return page;
  page.why = std::move(why);
  return refused(std::move(page));
}

// Reads every key at the head `at`, together, and gives each to `each`, which
// answers why the read cannot stand, empty if it can; then `done`, once, the
// first such reason or empty. The reads are one step of the call `limit` bounds.
// Called on `executor`, where everything completes.
void read_each(const Registers& registers, const dagda::heads::HeadIdentity& at, const std::vector<std::string>& keys, const limit::CallLimit& limit,
               const Executor& executor, std::function<std::string(size_t, const RegisterRead&)> each, std::function<void(std::string)> done) {
  if (keys.empty()) return done({});
  const auto within = limit.left();
  if (!within) return done(late(keys.front()));
  struct Reads {
    size_t left;
    std::string why;
    std::function<std::string(size_t, const RegisterRead&)> each;
    std::function<void(std::string)> done;
  };
  // Every completion runs on the strand, so the count needs no lock.
  const Executor strand = boost::asio::make_strand(executor);
  auto reads = std::make_shared<Reads>(Reads{keys.size(), {}, std::move(each), std::move(done)});
  for (size_t i = 0; i < keys.size(); ++i) {
    registers.get_at(at, keys[i], *within, strand, [reads, i, key = keys[i]](RegisterRead read) {
      if (reads->why.empty()) {
        if (read.finished)
          reads->why = reads->each(i, read);
        else
          reads->why = read.why.empty() ? "the register " + key + " could not be read" : read.why;
      }
      if (--reads->left == 0) reads->done(std::move(reads->why));
    });
  }
}

// The registers under `prefix` after `from`, at most `most`, as the first step
// of the call `limit` bounds.
void list_first(const Registers& registers, const std::string& prefix, std::optional<std::string> from, size_t most, const limit::CallLimit& limit,
                const Executor& executor, std::function<void(dagda::RegisterList)> done) {
  const auto within = limit.left();
  if (!within) {
    dagda::RegisterList none;
    none.why = late(prefix);
    return boost::asio::post(executor, [none = std::move(none), done = std::move(done)]() mutable { done(std::move(none)); });
  }
  registers.list(prefix, std::move(from), most, *within, executor, std::move(done));
}

// `record`, unless the deletion's marker of `id` stands at the head `at`:
// then none. The marker's read is one step of the call `limit` bounds.
void unmarked(const Registers& registers, const dagda::heads::HeadIdentity& at, const RepoId& id, const limit::CallLimit& limit, const Executor& executor,
              Found<Entry<Repo>> record, std::function<void(Found<Entry<Repo>>)> done) {
  auto marked = std::make_shared<bool>(false);
  read_each(
      registers, at, {deleted_repo_key(id)}, limit, executor,
      [marked](size_t, const RegisterRead& read) -> std::string {
        *marked = read.value.has_value();
        return {};
      },
      [marked, record = std::move(record), done = std::move(done)](std::string why) {
        if (!why.empty()) return done(failed<Entry<Repo>>(std::move(why)));
        if (*marked) return done(found<Entry<Repo>>(std::nullopt));
        done(record);
      });
}

// The repository with the name's register beside it, read at the record's
// head, and when `honour_marker` the deletion's marker with the name.
void named_repo_read(const std::shared_ptr<Registers>& registers, const dannan::contract::TimeSource& time, const RepoId& id, bool honour_marker,
                     Deadline deadline, Executor executor, std::function<void(Found<Named<Repo>>)> done) {
  const auto key = repo_key(id);
  const limit::CallLimit limit(time, deadline);
  const auto first = limit.left();
  if (!first) return boost::asio::post(executor, [key, done = std::move(done)] { done(failed<Named<Repo>>(late(key))); });
  registers->get(key, *first, executor, [registers, key, id, honour_marker, limit, executor, done = std::move(done)](RegisterRead read) {
    if (!read.finished) return done(failed<Named<Repo>>(read.why));
    if (!read.value) return done(found<Named<Repo>>(std::nullopt));
    std::optional<Repo> repo;
    std::string why;
    if (!decoded<Repo>(key, *read.value, decode_repo, repo, why)) return done(failed<Named<Repo>>(why));
    auto named = std::make_shared<Named<Repo>>(Named<Repo>{{std::move(*repo), read.value->version()}, false, std::nullopt});
    const auto name_key = repo_name_key(named->entry.record.owner, named->entry.record.name);
    std::vector<std::string> keys{name_key};
    if (honour_marker) keys.push_back(deleted_repo_key(id));
    auto marked = std::make_shared<bool>(false);
    read_each(
        *registers, read.at, keys, limit, executor,
        [name_key, named, marked](size_t i, const RegisterRead& held) -> std::string {
          if (i == 1) {
            *marked = held.value.has_value();
            return {};
          }
          if (!held.value) return {};
          std::optional<RepoName> holder;
          std::string name_why;
          if (!decoded<RepoName>(name_key, *held.value, decode_repo_name, holder, name_why)) return name_why;
          if (holder->repo == named->entry.record.id) {
            named->holds_name = true;
            named->name_version = held.value->version();
          }
          return {};
        },
        [named, marked, done](std::string read_why) {
          if (!read_why.empty()) return done(failed<Named<Repo>>(std::move(read_why)));
          if (*marked) return done(found<Named<Repo>>(std::nullopt));
          done(found<Named<Repo>>(std::move(*named)));
        });
  });
}

// A page of what `user` owns by its index under `index`: each record, under
// `records`, at the head the page was read at, passing over an entry whose
// record is gone or another user's.
template <class T, class Decode>
void owned_by(const std::shared_ptr<Registers>& registers, const dannan::contract::TimeSource& time, const UserId& user, std::string index, std::string records,
              Decode decode, std::optional<std::string> after, size_t most, Deadline deadline, Executor executor, std::function<void(Listed<Entry<T>>)> done) {
  const limit::CallLimit limit(time, deadline);
  std::optional<std::string> from;
  if (after) from = index + *after;
  list_first(*registers, index, std::move(from), most, limit, executor,
             [registers, user, index, records, decode, limit, executor, done = std::move(done)](dagda::RegisterList list) {
               auto out = std::make_shared<Listed<Entry<T>>>(page_of<Entry<T>>(list, index));
               if (!list.finished) return done(std::move(*out));
               std::vector<std::string> keys;
               for (const auto& [key, held] : list.page.items) {
                 std::optional<OwnedEntry> entry;
                 if (!decoded<OwnedEntry>(key, held, decode_owned_entry, entry, out->why)) return done(refused(std::move(*out)));
                 keys.push_back(records + std::string(suffix_after(key, index)));
               }
               auto rows = std::make_shared<std::vector<std::optional<Entry<T>>>>(keys.size());
               read_each(
                   *registers, list.at, keys, limit, executor,
                   [rows, keys, user, decode](size_t i, const RegisterRead& read) -> std::string {
                     std::string why;
                     std::optional<T> record;
                     if (read.value && decoded<T>(keys[i], *read.value, decode, record, why) && record->user == user)
                       (*rows)[i] = Entry<T>{std::move(*record), read.value->version()};
                     return why;
                   },
                   [out, rows, done](std::string why) {
                     for (auto& row : *rows)
                       if (row) out->items.push_back(std::move(*row));
                     done(settled(std::move(*out), std::move(why)));
                   });
             });
}

// Gives each item of a listing to `each`, page by page from `from`, until it
// answers false or the listing ends; then `done`, with why it could not be
// read on, empty when it was.
template <class T>
void read_through(std::function<void(std::optional<std::string>, std::function<void(Listed<T>)>)> read, std::function<bool(const T&)> each,
                  std::function<void(std::string)> done, std::optional<std::string> from = std::nullopt) {
  read(from, [read, each, done, from](Listed<T> page) {
    if (!page.finished) return done(page.why.empty() ? "a list could not be read" : page.why);
    for (const auto& item : page.items)
      if (!each(item)) return done({});
    if (page.complete) return done({});
    if (!page.next || page.next == from) return done("a list could not be read on in the time allowed");
    read_through<T>(read, each, done, page.next);
  });
}

// Tells `page`, on `executor`, that `what` was not read: its call's limit is over.
template <class T>
void unread(const Executor& executor, std::string_view what, std::function<void(Listed<T>)> page) {
  Listed<T> none;
  none.why = late(what);
  boost::asio::post(executor, [none = std::move(none), page = std::move(page)] { page(none); });
}

// The registers a page of read_through's reads.
constexpr size_t through_page = 256;

}  // namespace

void Directory::open(DirectoryRegisters& registers, const dannan::contract::TimeSource& time, Deadline deadline, Executor executor, Opened done) {
  registers.open(space_name, deadline, executor, [&registers, &time, done = std::move(done)](dagda::SpaceOpened opened) {
    if (!opened.opened) return done(nullptr, "the directory's space " + std::string(space_name) + " did not open: " + opened.why);
    done(std::make_shared<const Directory>(registers, time, opened.space), {});
  });
}

Directory::Directory(DirectoryRegisters& registers, const dannan::contract::TimeSource& time, dagda::heads::SpaceId space)
    : _registers(std::make_shared<Registers>(registers, space)), _time(time) {}

void Directory::stop() const { _registers->stop(); }

const dagda::heads::SpaceId& Directory::space() const noexcept { return _registers->space(); }

void Directory::commit(std::vector<RegisterOp> ops, Deadline deadline, Executor executor, Wrote done) const {
  _registers->commit(std::move(ops), deadline, executor, [done = std::move(done)](RegisterEvidence evidence) {
    Written out;
    if (evidence.conflict) {
      out.outcome = Written::Outcome::conflict;
      out.conflict = *evidence.conflict;
      out.why = evidence.mutation.why;
    } else if (evidence.mutation.finished) {
      out.outcome = Written::Outcome::done;
    } else {
      out.why = evidence.mutation.why;
    }
    done(std::move(out));
  });
}

template <class T>
void Directory::named(std::string key, Deadline deadline, Executor executor, Read<Named<T>> done) const {
  const limit::CallLimit limit(_time, deadline);
  const auto first = limit.left();
  if (!first) return boost::asio::post(executor, [key, done = std::move(done)] { done(failed<Named<T>>(late(key))); });
  _registers->get(key, *first, executor, [registers = _registers, key, limit, executor, done = std::move(done)](RegisterRead read) {
    if (!read.finished) return done(failed<Named<T>>(read.why));
    if (!read.value) return done(found<Named<T>>(std::nullopt));
    std::optional<T> record;
    std::string why;
    if (!decoded<T>(key, *read.value, Kind<T>::decode, record, why)) return done(failed<Named<T>>(why));
    Named<T> named{{std::move(*record), read.value->version()}, false, std::nullopt};
    // The name's register, at the head the record was read at.
    const auto name_key = owner_name_key(named.entry.record.name);
    const auto left = limit.left();
    if (!left) return done(failed<Named<T>>(late(name_key)));
    registers->get_at(read.at, name_key, *left, executor, [name_key, named = std::move(named), done](RegisterRead name) mutable {
      if (!name.finished) return done(failed<Named<T>>(name.why));
      if (name.value) {
        std::string name_why;
        if (!holder_of(name_key, *name.value, named, name_why)) return done(failed<Named<T>>(name_why));
      }
      done(found<Named<T>>(std::move(named)));
    });
  });
}

void Directory::create_user(const User& user, Deadline deadline, Executor executor, Wrote done) const {
  commit({RegisterOp::put(owner_name_key(user.name), encode(OwnerName{Owner::of(user.id)}), {}, {}, RegisterExpect::absent()),
          RegisterOp::put(user_key(user.id), encode(user), {}, {}, RegisterExpect::absent())},
         deadline, std::move(executor), std::move(done));
}

void Directory::create_user(const User& user, const Token& token, Deadline deadline, Executor executor, Wrote done) const {
  if (token.user != user.id) throw std::invalid_argument("create_user: the token is not the user's");
  commit({RegisterOp::put(owner_name_key(user.name), encode(OwnerName{Owner::of(user.id)}), {}, {}, RegisterExpect::absent()),
          RegisterOp::put(user_key(user.id), encode(user), {}, {}, RegisterExpect::absent()),
          RegisterOp::put(token_key(token.id), encode(token), {}, {}, RegisterExpect::absent()),
          RegisterOp::put(user_token_key(token.user, token.id), encode(OwnedEntry{}))},
         deadline, std::move(executor), std::move(done));
}

void Directory::user(const UserId& id, Deadline deadline, Executor executor, Read<Named<User>> done) const {
  named<User>(user_key(id), deadline, std::move(executor), std::move(done));
}

void Directory::change_user(const Named<User>& read, const User& user, Deadline deadline, Executor executor, Wrote done) const {
  const auto& was = read.entry.record;
  if (user.id != was.id || user.created_ns != was.created_ns) throw std::invalid_argument("change_user: the id and time made are kept");
  if (!valid_owner_name(user.name)) throw std::invalid_argument("change_user: a user name GitHub would refuse");
  std::vector<RegisterOp> ops{RegisterOp::put(user_key(user.id), encode(user), {}, {}, RegisterExpect::at(read.entry.version))};
  const auto old_key = owner_name_key(was.name);
  const auto new_key = owner_name_key(user.name);
  // A change of case leaves a name's register that is held as it is; one that
  // is not is claimed only when the name is given anew.
  if (new_key != old_key || (user.name != was.name && !read.holds_name)) {
    ops.push_back(RegisterOp::put(new_key, encode(OwnerName{Owner::of(user.id)}), {}, {}, RegisterExpect::absent()));
    if (read.holds_name) ops.push_back(RegisterOp::remove(old_key, RegisterExpect::at(*read.name_version)));
  }
  commit(std::move(ops), deadline, std::move(executor), std::move(done));
}

void Directory::delete_user(const Named<User>& read, Deadline deadline, Executor executor, Wrote done) const {
  struct Removal {
    UserId user;
    std::vector<RegisterOp> ops;
    std::optional<std::string> owned;
    Wrote done;
  };
  const auto& user = read.entry.record;
  auto removal =
      std::make_shared<Removal>(Removal{user.id, {RegisterOp::remove(user_key(user.id), RegisterExpect::at(read.entry.version))}, {}, std::move(done)});
  if (read.holds_name) removal->ops.push_back(RegisterOp::remove(owner_name_key(user.name), RegisterExpect::at(*read.name_version)));

  // `then` on a listing read through, the write failed on one that was not.
  const auto next = [removal](std::function<void()> then) {
    return [removal, then = std::move(then)](std::string why) {
      if (!why.empty()) return removal->done({Written::Outcome::failed, {}, std::move(why)});
      then();
    };
  };
  // Each page and the commit are given what is left of the one limit.
  const Directory self = *this;
  const limit::CallLimit limit(_time, deadline);
  auto commit_all = [self, removal, limit, executor] {
    const auto within = limit.left();
    if (!within) return removal->done({Written::Outcome::failed, {}, late("the user's removal")});
    self.commit(std::move(removal->ops), *within, executor, removal->done);
  };
  auto take_keys = [self, removal, limit, executor, next, commit_all] {
    read_through<Entry<SshKey>>(
        [self, removal, limit, executor](std::optional<std::string> after, std::function<void(Listed<Entry<SshKey>>)> page) {
          const auto within = limit.left();
          if (!within) return unread(executor, "the user's keys", std::move(page));
          self.keys_of(removal->user, std::move(after), through_page, *within, executor, std::move(page));
        },
        [removal](const Entry<SshKey>& key) {
          removal->ops.push_back(RegisterOp::remove(ssh_key_key(key.record.fingerprint), RegisterExpect::at(key.version)));
          removal->ops.push_back(RegisterOp::remove(user_ssh_key_key(removal->user, key.record.fingerprint)));
          return true;
        },
        next(commit_all));
  };
  auto take_tokens = [self, removal, limit, executor, next, take_keys] {
    if (removal->owned) return removal->done({Written::Outcome::conflict, *removal->owned, "the user owns a repository"});
    read_through<Entry<Token>>(
        [self, removal, limit, executor](std::optional<std::string> after, std::function<void(Listed<Entry<Token>>)> page) {
          const auto within = limit.left();
          if (!within) return unread(executor, "the user's tokens", std::move(page));
          self.tokens_of(removal->user, after ? TokenId::parse(*after) : std::nullopt, through_page, *within, executor, std::move(page));
        },
        [removal](const Entry<Token>& token) {
          removal->ops.push_back(RegisterOp::remove(token_key(token.record.id), RegisterExpect::at(token.version)));
          removal->ops.push_back(RegisterOp::remove(user_token_key(removal->user, token.record.id)));
          return true;
        },
        next(take_keys));
  };
  read_through<Entry<Repo>>(
      [self, removal, limit, executor](std::optional<std::string> after, std::function<void(Listed<Entry<Repo>>)> page) {
        const auto within = limit.left();
        if (!within) return unread(executor, "the user's repositories", std::move(page));
        self.repos_of(Owner::of(removal->user), std::move(after), through_page, *within, executor, std::move(page));
      },
      [removal](const Entry<Repo>& repo) {
        removal->owned = repo_name_key(repo.record.owner, repo.record.name);
        return false;
      },
      next(take_tokens));
}

void Directory::owner(std::string_view name, Deadline deadline, Executor executor, Read<Owner> done) const {
  read_one<OwnerName>(*_registers, owner_name_key(name), decode_owner_name, deadline, std::move(executor), [done = std::move(done)](Found<OwnerName> holder) {
    Found<Owner> out;
    out.finished = holder.finished;
    out.why = std::move(holder.why);
    if (holder.value) out.value = holder.value->owner;
    done(std::move(out));
  });
}

void Directory::create_org(const Org& org, const UserId& creator, Deadline deadline, Executor executor, Wrote done) const {
  commit({RegisterOp::put(owner_name_key(org.name), encode(OwnerName{Owner::of(org.id)}), {}, {}, RegisterExpect::absent()),
          RegisterOp::put(org_key(org.id), encode(org), {}, {}, RegisterExpect::absent()),
          RegisterOp::put(member_key(org.id, creator), encode(Member{OrgRole::owner}))},
         deadline, std::move(executor), std::move(done));
}

void Directory::org(const OrgId& id, Deadline deadline, Executor executor, Read<Named<Org>> done) const {
  named<Org>(org_key(id), deadline, std::move(executor), std::move(done));
}

void Directory::set_member(const OrgId& org, const UserId& user, Member member, Deadline deadline, Executor executor, Wrote done) const {
  commit({RegisterOp::put(member_key(org, user), encode(member))}, deadline, std::move(executor), std::move(done));
}

void Directory::remove_member(const OrgId& org, const UserId& user, Deadline deadline, Executor executor, Wrote done) const {
  commit({RegisterOp::remove(member_key(org, user))}, deadline, std::move(executor), std::move(done));
}

void Directory::member(const OrgId& org, const UserId& user, Deadline deadline, Executor executor, Read<Member> done) const {
  read_one<Member>(*_registers, member_key(org, user), decode_member, deadline, std::move(executor), std::move(done));
}

void Directory::members(const OrgId& org, std::optional<std::string> from, size_t limit, Deadline deadline, Executor executor,
                        Page<std::pair<UserId, Member>> done) const {
  const auto prefix = member_prefix(org);
  _registers->list(prefix, std::move(from), limit, deadline, executor, [prefix, done = std::move(done)](dagda::RegisterList list) {
    Listed<std::pair<UserId, Member>> out;
    if (!list.finished) {
      out.why = list.why;
      return done(std::move(out));
    }
    for (const auto& [key, held] : list.page.items) {
      const auto user = UserId::parse(suffix_after(key, prefix));
      if (!user) {
        out.why = "the register " + key + " is not a member's key";
        return done(std::move(out));
      }
      std::optional<Member> member;
      if (!decoded<Member>(key, held, decode_member, member, out.why)) return done(std::move(out));
      out.items.emplace_back(*user, *member);
    }
    out.stopped = list.page.stopped;
    out.complete = list.page.stopped == dannan::sched::Stop::end;
    if (!out.complete) out.next = list.page.next.after;
    out.finished = true;
    done(std::move(out));
  });
}

void Directory::create_repo(const Repo& repo, Deadline deadline, Executor executor, Wrote done) const {
  commit({RegisterOp::put(repo_name_key(repo.owner, repo.name), encode(RepoName{repo.id}), {}, {}, RegisterExpect::absent()),
          RegisterOp::put(repo_key(repo.id), encode(repo), {}, {}, RegisterExpect::absent())},
         deadline, std::move(executor), std::move(done));
}

void Directory::named_repo(const RepoId& id, Deadline deadline, Executor executor, Read<Named<Repo>> done) const {
  named_repo_read(_registers, _time, id, true, deadline, std::move(executor), std::move(done));
}

void Directory::named_repo_ignoring_marker(const RepoId& id, Deadline deadline, Executor executor, Read<Named<Repo>> done) const {
  named_repo_read(_registers, _time, id, false, deadline, std::move(executor), std::move(done));
}

void Directory::update_repo(const Named<Repo>& read, const Repo& repo, Deadline deadline, Executor executor, Wrote done) const {
  const auto& was = read.entry.record;
  if (repo.id != was.id || repo.owner != was.owner || repo.format != was.format || repo.created_ns != was.created_ns)
    throw std::invalid_argument("update_repo: the id, owner, object format and time made are kept");
  if (!valid_repo_name(repo.name)) throw std::invalid_argument("update_repo: a repository name GitHub would refuse");
  std::vector<RegisterOp> ops{RegisterOp::put(repo_key(repo.id), encode(repo), {}, {}, RegisterExpect::at(read.entry.version))};
  const auto old_key = repo_name_key(was.owner, was.name);
  const auto new_key = repo_name_key(repo.owner, repo.name);
  // A change of case leaves a name's register that is held as it is; one that
  // is not is claimed only when the name is given anew.
  if (new_key != old_key || (repo.name != was.name && !read.holds_name)) {
    ops.push_back(RegisterOp::put(new_key, encode(RepoName{repo.id}), {}, {}, RegisterExpect::absent()));
    if (read.holds_name) ops.push_back(RegisterOp::remove(old_key, RegisterExpect::at(*read.name_version)));
  }
  commit(std::move(ops), deadline, std::move(executor), std::move(done));
}

void Directory::delete_repo(const Named<Repo>& read, int64_t deleted_ns, Deadline deadline, Executor executor, Wrote done) const {
  const auto& repo = read.entry.record;
  std::vector<RegisterOp> ops{RegisterOp::remove(repo_key(repo.id), RegisterExpect::at(read.entry.version)),
                              RegisterOp::put(deleted_repo_key(repo.id), encode(DeletedRepo{repo.id, deleted_ns}))};
  if (read.holds_name) ops.push_back(RegisterOp::remove(repo_name_key(repo.owner, repo.name), RegisterExpect::at(*read.name_version)));
  commit(std::move(ops), deadline, std::move(executor), std::move(done));
}

void Directory::deleted_repos(std::optional<RepoId> after, size_t limit, Deadline deadline, Executor executor, Page<Entry<DeletedRepo>> done) const {
  const auto prefix = deleted_repo_prefix();
  std::optional<std::string> from;
  if (after) from = deleted_repo_key(*after);
  _registers->list(prefix, std::move(from), limit, deadline, executor, [prefix, done = std::move(done)](dagda::RegisterList list) {
    auto out = page_of<Entry<DeletedRepo>>(list, prefix);
    if (!list.finished) return done(std::move(out));
    for (const auto& [key, held] : list.page.items) {
      std::optional<DeletedRepo> marker;
      if (!decoded<DeletedRepo>(key, held, decode_deleted_repo, marker, out.why)) return done(refused(std::move(out)));
      out.items.push_back({*marker, held.version()});
    }
    done(std::move(out));
  });
}

void Directory::deleted_repo(const RepoId& id, Deadline deadline, Executor executor, Read<Entry<DeletedRepo>> done) const {
  const auto key = deleted_repo_key(id);
  _registers->get(key, deadline, executor, [key, done = std::move(done)](RegisterRead read) {
    if (!read.finished) return done(failed<Entry<DeletedRepo>>(read.why));
    if (!read.value) return done(found<Entry<DeletedRepo>>(std::nullopt));
    std::optional<DeletedRepo> marker;
    std::string why;
    if (!decoded<DeletedRepo>(key, *read.value, decode_deleted_repo, marker, why)) return done(failed<Entry<DeletedRepo>>(why));
    done(found<Entry<DeletedRepo>>(Entry<DeletedRepo>{*marker, read.value->version()}));
  });
}

void Directory::forget_deleted_repo(const Entry<DeletedRepo>& read, Deadline deadline, Executor executor, Wrote done) const {
  commit({RegisterOp::remove(deleted_repo_key(read.record.id), RegisterExpect::at(read.version))}, deadline, std::move(executor), std::move(done));
}

void Directory::repo(const RepoId& id, Deadline deadline, Executor executor, Read<Entry<Repo>> done) const {
  const auto key = repo_key(id);
  const limit::CallLimit limit(_time, deadline);
  const auto first = limit.left();
  if (!first) return boost::asio::post(executor, [key, done = std::move(done)] { done(failed<Entry<Repo>>(late(key))); });
  _registers->get(key, *first, executor, [registers = _registers, key, id, limit, executor, done = std::move(done)](RegisterRead read) {
    repo_from(key, read, [registers, at = read.at, id, limit, executor, done](Found<Entry<Repo>> record) {
      if (!record.finished || !record.value) return done(std::move(record));
      unmarked(*registers, at, id, limit, executor, std::move(record), done);
    });
  });
}

void Directory::repo_at_path(std::string_view owner_name, std::string_view name, Deadline deadline, Executor executor, Read<Entry<Repo>> done) const {
  // Three registers, read at the head the first was read at: the owner's
  // name, the repository's name under that owner, then the repository with
  // its deletion's marker.
  const auto owner_key = owner_name_key(owner_name);
  const limit::CallLimit limit(_time, deadline);
  auto by_name = [registers = _registers, limit, executor, done](dagda::heads::HeadIdentity at, std::string name_key, RegisterRead read) {
    if (!read.finished) return done(failed<Entry<Repo>>(read.why));
    if (!read.value) return done(found<Entry<Repo>>(std::nullopt));
    std::optional<RepoName> named;
    std::string why;
    if (!decoded<RepoName>(name_key, *read.value, decode_repo_name, named, why)) return done(failed<Entry<Repo>>(why));
    const auto key = repo_key(named->repo);
    auto record = std::make_shared<Found<Entry<Repo>>>();
    auto marked = std::make_shared<bool>(false);
    read_each(
        *registers, at, {key, deleted_repo_key(named->repo)}, limit, executor,
        [key, record, marked](size_t i, const RegisterRead& held) -> std::string {
          if (i == 1) {
            *marked = held.value.has_value();
            return {};
          }
          repo_from(key, held, [record](Found<Entry<Repo>> got) { *record = std::move(got); });
          return record->finished ? std::string() : record->why;
        },
        [record, marked, done](std::string read_why) {
          if (!read_why.empty()) return done(failed<Entry<Repo>>(std::move(read_why)));
          if (*marked) return done(found<Entry<Repo>>(std::nullopt));
          done(std::move(*record));
        });
  };
  const auto first = limit.left();
  if (!first) return boost::asio::post(executor, [owner_key, done] { done(failed<Entry<Repo>>(late(owner_key))); });
  _registers->get(
      owner_key, *first, executor, [registers = _registers, owner_key, name = std::string(name), limit, executor, done, by_name](RegisterRead read) {
        if (!read.finished) return done(failed<Entry<Repo>>(read.why));
        if (!read.value) return done(found<Entry<Repo>>(std::nullopt));
        std::optional<OwnerName> holder;
        std::string why;
        if (!decoded<OwnerName>(owner_key, *read.value, decode_owner_name, holder, why)) return done(failed<Entry<Repo>>(why));
        const auto at = read.at;
        auto name_key = repo_name_key(holder->owner, name);
        const auto left = limit.left();
        if (!left) return done(failed<Entry<Repo>>(late(name_key)));
        registers->get_at(at, name_key, *left, executor, [at, name_key, by_name](RegisterRead name_read) { by_name(at, name_key, std::move(name_read)); });
      });
}

void Directory::users(std::optional<UserId> after, size_t most, Deadline deadline, Executor executor, Page<Named<User>> done) const {
  const limit::CallLimit limit(_time, deadline);
  const auto prefix = user_prefix();
  std::optional<std::string> from;
  if (after) from = user_key(*after);
  list_first(*_registers, prefix, std::move(from), most, limit, executor,
             [registers = _registers, prefix, limit, executor, done = std::move(done)](dagda::RegisterList list) {
               auto out = std::make_shared<Listed<Named<User>>>(page_of<Named<User>>(list, prefix));
               if (!list.finished) return done(std::move(*out));
               // Each name's register, at the head the page was read at.
               std::vector<std::string> names;
               for (const auto& [key, held] : list.page.items) {
                 std::optional<User> user;
                 if (!decoded<User>(key, held, decode_user, user, out->why)) return done(refused(std::move(*out)));
                 names.push_back(owner_name_key(user->name));
                 out->items.push_back({{std::move(*user), held.version()}, false, std::nullopt});
               }
               read_each(
                   *registers, list.at, names, limit, executor,
                   [out, names](size_t i, const RegisterRead& name) -> std::string {
                     std::string why;
                     if (name.value) (void)holder_of(names[i], *name.value, out->items[i], why);
                     return why;
                   },
                   [out, done](std::string why) { done(settled(std::move(*out), std::move(why))); });
             });
}

void Directory::repos(std::optional<RepoId> after, size_t most, Deadline deadline, Executor executor, Page<Entry<Repo>> done) const {
  const limit::CallLimit limit(_time, deadline);
  const auto prefix = repo_prefix();
  std::optional<std::string> from;
  if (after) from = repo_key(*after);
  list_first(*_registers, prefix, std::move(from), most, limit, executor,
             [registers = _registers, prefix, limit, executor, done = std::move(done)](dagda::RegisterList list) {
               auto out = std::make_shared<Listed<Entry<Repo>>>(page_of<Entry<Repo>>(list, prefix));
               if (!list.finished) return done(std::move(*out));
               // Each deletion's marker, at the head the page was read at.
               auto rows = std::make_shared<std::vector<Entry<Repo>>>();
               std::vector<std::string> markers;
               for (const auto& [key, held] : list.page.items) {
                 std::optional<Repo> repo;
                 if (!decoded<Repo>(key, held, decode_repo, repo, out->why)) return done(refused(std::move(*out)));
                 markers.push_back(deleted_repo_key(repo->id));
                 rows->push_back({std::move(*repo), held.version()});
               }
               auto marked = std::make_shared<std::vector<char>>(markers.size(), 0);
               read_each(
                   *registers, list.at, markers, limit, executor,
                   [marked](size_t i, const RegisterRead& read) -> std::string {
                     (*marked)[i] = read.value.has_value();
                     return {};
                   },
                   [out, rows, marked, done](std::string why) {
                     for (size_t i = 0; i < rows->size(); ++i)
                       if (!(*marked)[i]) out->items.push_back(std::move((*rows)[i]));
                     done(settled(std::move(*out), std::move(why)));
                   });
             });
}

void Directory::repos_of(const Owner& owner, std::optional<std::string> after, size_t most, Deadline deadline, Executor executor,
                         Page<Entry<Repo>> done) const {
  const limit::CallLimit limit(_time, deadline);
  const auto prefix = repo_name_prefix(owner);
  std::optional<std::string> from;
  if (after) from = repo_name_key(owner, *after);
  list_first(*_registers, prefix, std::move(from), most, limit, executor,
             [registers = _registers, prefix, limit, executor, done = std::move(done)](dagda::RegisterList list) {
               auto out = std::make_shared<Listed<Entry<Repo>>>(page_of<Entry<Repo>>(list, prefix));
               if (!list.finished) return done(std::move(*out));
               // Each repository and its deletion's marker, at the head its name
               // was read at: the records' keys, then the markers'.
               std::vector<std::string> keys;
               std::vector<std::string> markers;
               for (const auto& [key, held] : list.page.items) {
                 std::optional<RepoName> name;
                 if (!decoded<RepoName>(key, held, decode_repo_name, name, out->why)) return done(refused(std::move(*out)));
                 keys.push_back(repo_key(name->repo));
                 markers.push_back(deleted_repo_key(name->repo));
               }
               const size_t n = keys.size();
               keys.insert(keys.end(), markers.begin(), markers.end());
               auto rows = std::make_shared<std::vector<std::optional<Entry<Repo>>>>(n);
               auto marked = std::make_shared<std::vector<char>>(n, 0);
               read_each(
                   *registers, list.at, keys, limit, executor,
                   [rows, marked, keys, n](size_t i, const RegisterRead& read) -> std::string {
                     if (i >= n) {
                       (*marked)[i - n] = read.value.has_value();
                       return {};
                     }
                     std::string why;
                     std::optional<Repo> repo;
                     if (read.value && decoded<Repo>(keys[i], *read.value, decode_repo, repo, why))
                       (*rows)[i] = Entry<Repo>{std::move(*repo), read.value->version()};
                     return why;
                   },
                   [out, rows, marked, done](std::string why) {
                     for (size_t i = 0; i < rows->size(); ++i)
                       if ((*rows)[i] && !(*marked)[i]) out->items.push_back(std::move(*(*rows)[i]));
                     done(settled(std::move(*out), std::move(why)));
                   });
             });
}

void Directory::set_access(const RepoId& repo, const UserId& user, Access access, Deadline deadline, Executor executor, Wrote done) const {
  commit({RegisterOp::put(access_key(repo, user), encode(access))}, deadline, std::move(executor), std::move(done));
}

void Directory::remove_access(const RepoId& repo, const UserId& user, Deadline deadline, Executor executor, Wrote done) const {
  commit({RegisterOp::remove(access_key(repo, user))}, deadline, std::move(executor), std::move(done));
}

void Directory::access(const RepoId& repo, const UserId& user, Deadline deadline, Executor executor, Read<Access> done) const {
  read_one<Access>(*_registers, access_key(repo, user), decode_access, deadline, std::move(executor), std::move(done));
}

void Directory::accesses(const RepoId& repo, std::optional<UserId> after, size_t limit, Deadline deadline, Executor executor,
                         Page<std::pair<UserId, Access>> done) const {
  const auto prefix = access_prefix(repo);
  std::optional<std::string> from;
  if (after) from = access_key(repo, *after);
  _registers->list(prefix, std::move(from), limit, deadline, executor, [prefix, done = std::move(done)](dagda::RegisterList list) {
    auto out = page_of<std::pair<UserId, Access>>(list, prefix);
    if (!list.finished) return done(std::move(out));
    for (const auto& [key, held] : list.page.items) {
      const auto user = UserId::parse(suffix_after(key, prefix));
      if (!user) {
        out.why = "the register " + key + " is not an access record's key";
        return done(refused(std::move(out)));
      }
      std::optional<Access> access;
      if (!decoded<Access>(key, held, decode_access, access, out.why)) return done(refused(std::move(out)));
      out.items.emplace_back(*user, *access);
    }
    done(std::move(out));
  });
}

void Directory::remove_accesses(const RepoId& repo, const std::vector<UserId>& users, Deadline deadline, Executor executor, Wrote done) const {
  if (users.empty()) throw std::invalid_argument("remove_accesses: no users");
  std::vector<RegisterOp> ops;
  ops.reserve(users.size());
  for (const auto& user : users) ops.push_back(RegisterOp::remove(access_key(repo, user)));
  commit(std::move(ops), deadline, std::move(executor), std::move(done));
}

void Directory::add_key(const SshKey& key, Deadline deadline, Executor executor, Wrote done) const {
  commit({RegisterOp::put(ssh_key_key(key.fingerprint), encode(key), {}, {}, RegisterExpect::absent()),
          RegisterOp::put(user_ssh_key_key(key.user, key.fingerprint), encode(OwnedEntry{}))},
         deadline, std::move(executor), std::move(done));
}

void Directory::key(const std::array<uint8_t, 32>& fingerprint, Deadline deadline, Executor executor, Read<Entry<SshKey>> done) const {
  const auto key = ssh_key_key(fingerprint);
  _registers->get(key, deadline, executor, [key, done = std::move(done)](RegisterRead read) {
    if (!read.finished) return done(failed<Entry<SshKey>>(read.why));
    if (!read.value) return done(found<Entry<SshKey>>(std::nullopt));
    std::optional<SshKey> record;
    std::string why;
    if (!decoded<SshKey>(key, *read.value, decode_ssh_key, record, why)) return done(failed<Entry<SshKey>>(why));
    done(found<Entry<SshKey>>(Entry<SshKey>{std::move(*record), read.value->version()}));
  });
}

void Directory::remove_key(const Entry<SshKey>& read, Deadline deadline, Executor executor, Wrote done) const {
  commit({RegisterOp::remove(ssh_key_key(read.record.fingerprint), RegisterExpect::at(read.version)),
          RegisterOp::remove(user_ssh_key_key(read.record.user, read.record.fingerprint))},
         deadline, std::move(executor), std::move(done));
}

void Directory::keys_of(const UserId& user, std::optional<std::string> after, size_t limit, Deadline deadline, Executor executor,
                        Page<Entry<SshKey>> done) const {
  owned_by<SshKey>(_registers, _time, user, user_ssh_key_prefix(user), ssh_key_prefix(), decode_ssh_key, std::move(after), limit, deadline, std::move(executor),
                   std::move(done));
}

void Directory::add_token(const Token& token, Deadline deadline, Executor executor, Wrote done) const {
  commit({RegisterOp::put(token_key(token.id), encode(token), {}, {}, RegisterExpect::absent()),
          RegisterOp::put(user_token_key(token.user, token.id), encode(OwnedEntry{}))},
         deadline, std::move(executor), std::move(done));
}

void Directory::token(const TokenId& id, Deadline deadline, Executor executor, Read<Token> done) const {
  read_one<Token>(*_registers, token_key(id), decode_token, deadline, std::move(executor), std::move(done));
}

void Directory::remove_token(const Token& token, Deadline deadline, Executor executor, Wrote done) const {
  commit({RegisterOp::remove(token_key(token.id)), RegisterOp::remove(user_token_key(token.user, token.id))}, deadline, std::move(executor), std::move(done));
}

void Directory::tokens_of(const UserId& user, std::optional<TokenId> after, size_t limit, Deadline deadline, Executor executor, Page<Entry<Token>> done) const {
  std::optional<std::string> from;
  if (after) from = dannan::identity::to_string(*after);
  owned_by<Token>(_registers, _time, user, user_token_prefix(user), token_prefix(), decode_token, std::move(from), limit, deadline, std::move(executor),
                  std::move(done));
}

void Directory::index_owned(Owned what, std::optional<std::string> after, size_t most, Deadline deadline, Executor executor,
                            std::function<void(Indexed)> done) const {
  const limit::CallLimit limit(_time, deadline);
  const auto prefix = what == Owned::ssh_key ? ssh_key_prefix() : token_prefix();
  std::optional<std::string> from;
  if (after) from = prefix + *after;
  // A copy, so the Directory need not outlive its work.
  list_first(*_registers, prefix, std::move(from), most, limit, executor,
             [self = *this, what, prefix, limit, executor, done = std::move(done)](dagda::RegisterList list) {
               auto page = page_of<std::string>(list, prefix);
               auto out = std::make_shared<Indexed>(Indexed{page.finished, 0, page.complete, std::move(page.next), std::move(page.why)});
               if (!out->finished) return done(std::move(*out));
               const auto fail = [done](std::string why) { done(Indexed{false, 0, false, std::nullopt, std::move(why)}); };
               std::vector<std::string> entries;
               for (const auto& [key, held] : list.page.items) {
                 std::string why;
                 if (what == Owned::ssh_key) {
                   std::optional<SshKey> record;
                   if (!decoded<SshKey>(key, held, decode_ssh_key, record, why)) return fail(std::move(why));
                   entries.push_back(user_ssh_key_key(record->user, record->fingerprint));
                 } else {
                   std::optional<Token> record;
                   if (!decoded<Token>(key, held, decode_token, record, why)) return fail(std::move(why));
                   entries.push_back(user_token_key(record->user, record->id));
                 }
               }
               auto missing = std::make_shared<std::vector<RegisterOp>>();
               read_each(
                   *self._registers, list.at, entries, limit, executor,
                   [missing, entries](size_t i, const RegisterRead& read) -> std::string {
                     if (!read.value) missing->push_back(RegisterOp::put(entries[i], encode(OwnedEntry{})));
                     return {};
                   },
                   [self, missing, out, fail, done, limit, executor](std::string why) {
                     if (!why.empty()) return fail(std::move(why));
                     out->written = missing->size();
                     if (missing->empty()) return done(std::move(*out));
                     const auto within = limit.left();
                     if (!within) return fail(late("the index's write"));
                     self.commit(std::move(*missing), *within, executor, [out, fail, done](Written written) {
                       if (!written.done()) return fail("the index could not be written: " + written.why);
                       done(std::move(*out));
                     });
                   });
             });
}

void Directory::set_shards(const Shards& shards, Deadline deadline, Executor executor, Wrote done) const {
  commit({RegisterOp::put(shards_key(), encode(shards), {}, {}, RegisterExpect::absent())}, deadline, std::move(executor), std::move(done));
}

void Directory::shards(Deadline deadline, Executor executor, Read<Shards> done) const {
  read_one<Shards>(*_registers, shards_key(), decode_shards, deadline, std::move(executor), std::move(done));
}

namespace {

const SettingSpec& setting_named(std::string_view name) {
  const auto* spec = find_setting(name);
  if (!spec) throw std::invalid_argument("not a cluster setting: " + std::string(name));
  return *spec;
}

}  // namespace

void Directory::set_setting(std::string_view name, const SettingValue& value, Deadline deadline, Executor executor, Wrote done) const {
  if (auto why = refusal(setting_named(name), value); !why.empty()) throw std::invalid_argument(why);
  commit({RegisterOp::put(setting_key(name), encode(Setting{value}))}, deadline, std::move(executor), std::move(done));
}

void Directory::clear_setting(std::string_view name, Deadline deadline, Executor executor, Wrote done) const {
  (void)setting_named(name);
  commit({RegisterOp::remove(setting_key(name))}, deadline, std::move(executor), std::move(done));
}

void Directory::settings(Deadline deadline, Executor executor, Read<std::map<std::string, SettingValue>> done) const {
  using Set = std::map<std::string, SettingValue>;
  const auto prefix = settings_prefix();
  // Every setting and the shard count, and one more: a page that is not the
  // whole prefix holds a register no setting of this build's does.
  const size_t most = cluster_settings.size() + 2;
  _registers->list(prefix, std::nullopt, most, deadline, executor, [prefix, done = std::move(done)](dagda::RegisterList list) {
    if (!list.finished) return done(failed<Set>(list.why));
    if (list.page.stopped != dannan::sched::Stop::end) return done(failed<Set>("the registers under " + prefix + " are more than the cluster settings"));
    Set out;
    for (const auto& [key, held] : list.page.items) {
      if (key == shards_key()) continue;
      const std::string name(suffix_after(key, prefix));
      const auto* spec = find_setting(name);
      if (!spec) return done(failed<Set>("the register " + key + " is no cluster setting of this build"));
      std::optional<Setting> setting;
      std::string why;
      if (!decoded<Setting>(key, held, decode_setting, setting, why)) return done(failed<Set>(std::move(why)));
      if (auto refused = refusal(*spec, setting->value); !refused.empty())
        return done(failed<Set>("the register " + key + " holds a value its setting refuses: " + refused));
      out.emplace(name, std::move(setting->value));
    }
    done(found<Set>(std::move(out)));
  });
}

}  // namespace ilmarinen::directory
