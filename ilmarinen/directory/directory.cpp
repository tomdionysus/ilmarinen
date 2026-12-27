//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/directory/directory.h"

#include <boost/asio/strand.hpp>
#include <stdexcept>

namespace ilmarinen::directory {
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

// A single register, decoded.
template <class T, class Decode>
void read_one(dagda::Context& context, const dagda::heads::SpaceId& space, std::string key, Decode decode, Deadline deadline, Executor executor,
              std::function<void(Found<T>)> done) {
  context.registers().get(space, key, deadline, executor, [key, decode, done = std::move(done)](RegisterRead read) {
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

// The same for a repository, and its name under its owner.
bool holder_of(const std::string& key, const dagda::heads::Register& held, Named<Repo>& named, std::string& why) {
  std::optional<RepoName> holder;
  if (!decoded<RepoName>(key, held, decode_repo_name, holder, why)) return false;
  if (holder->repo == named.entry.record.id) {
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
// first such reason or empty. Called on `executor`, where everything completes.
void read_each(dagda::Context& context, const dagda::heads::SpaceId& space, const dagda::heads::HeadIdentity& at, const std::vector<std::string>& keys,
               Deadline deadline, const Executor& executor, std::function<std::string(size_t, const RegisterRead&)> each,
               std::function<void(std::string)> done) {
  if (keys.empty()) return done({});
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
    context.registers().get_at(space, at, keys[i], deadline, strand, [reads, i, key = keys[i]](RegisterRead read) {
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

// Marks each repository of `out` that holds its name at the head `at`; then
// `done` with why one could not be read, or empty.
void hold_names(dagda::Context& context, const dagda::heads::SpaceId& space, const dagda::heads::HeadIdentity& at, std::shared_ptr<Listed<Named<Repo>>> out,
                Deadline deadline, const Executor& executor, std::function<void(std::string)> done) {
  std::vector<std::string> names;
  names.reserve(out->items.size());
  for (const auto& named : out->items) names.push_back(repo_name_key(named.entry.record.owner, named.entry.record.name));
  read_each(
      context, space, at, names, deadline, executor,
      [out, names](size_t i, const RegisterRead& name) -> std::string {
        std::string why;
        if (name.value) (void)holder_of(names[i], *name.value, out->items[i], why);
        return why;
      },
      std::move(done));
}

// A page of what `user` owns by its index under `index`: each record, under
// `records`, at the head the page was read at, passing over an entry whose
// record is gone or another user's.
template <class T, class Decode>
void owned_by(dagda::Context& context, const dagda::heads::SpaceId& space, const UserId& user, std::string index, std::string records, Decode decode,
              std::optional<std::string> after, size_t limit, Deadline deadline, Executor executor, std::function<void(Listed<Entry<T>>)> done) {
  std::optional<std::string> from;
  if (after) from = index + *after;
  context.registers().list(space, index, {std::move(from)}, limit, deadline, executor,
                           [&context, space, user, index, records, decode, deadline, executor, done = std::move(done)](dagda::RegisterList list) {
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
                                 context, space, list.at, keys, deadline, executor,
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

// The entry that owes the name under `name_key` a settlement for `claimant`.
RegisterOp owe(const std::string& name_key, Bytes claimant, bool removed = false) {
  auto key = owed_name_key(name_key, claimant);
  return RegisterOp::put(std::move(key), encode(OwedName{{}, std::move(claimant), OwedId::random(), removed}));
}
RegisterOp owe(const std::string& name_key, const Owner& owner) { return owe(name_key, encode(OwnerName{owner})); }
RegisterOp owe(const std::string& name_key, const RepoId& repo) { return owe(name_key, encode(RepoName{repo})); }

// The name's key and the version that `name_of` takes from the record read, if
// there is one.
template <class T, class NameOf>
std::function<void(Found<T>)> name_in(NameOf name_of, std::function<void(Found<Entry<std::string>>)> done) {
  return [name_of, done = std::move(done)](Found<T> read) {
    if (!read.finished) return done(failed<Entry<std::string>>(std::move(read.why)));
    done(found<Entry<std::string>>(read.value ? std::optional<Entry<std::string>>(name_of(*read.value)) : std::nullopt));
  };
}

// The registers a page of read_through's reads.
constexpr size_t through_page = 256;

// The entries saying that `claimant` is removed: for `name_key`, the name its
// record has, and for every other name still owed for it. A rename not settled
// yet has left it holding the name before, and with the record gone nothing else
// says that that name may go. `done` with them, or with why they could not be read.
void owe_removed(const Directory& directory, std::string name_key, Bytes claimant, Deadline deadline, const Executor& executor,
                 std::function<void(std::vector<RegisterOp>, std::string)> done) {
  auto ops = std::make_shared<std::vector<RegisterOp>>();
  ops->push_back(owe(name_key, claimant, true));
  read_through<Entry<OwedName>>(
      [directory, deadline, executor](std::optional<std::string> after, std::function<void(Listed<Entry<OwedName>>)> page) {
        directory.owed_names(std::move(after), through_page, deadline, executor, std::move(page));
      },
      [ops, name_key = std::move(name_key), claimant = std::move(claimant)](const Entry<OwedName>& owed) {
        if (owed.record.claimant == claimant && owed.record.name != name_key) ops->push_back(owe(owed.record.name, claimant, true));
        return true;
      },
      [ops, done = std::move(done)](std::string why) { done(std::move(*ops), std::move(why)); });
}

}  // namespace

void Directory::open(dagda::Context& context, Deadline deadline, Executor executor, Opened done) {
  // Named, never left to the default, which is another in a space founded now
  // than in one an earlier Dagda founded.
  auto options = dagda::Context::Registers::defaults();
  options.form.concurrent = dagda::heads::ConcurrentRule::later_write_wins;
  context.registers().open(space_name, std::move(options), deadline, executor, [&context, done = std::move(done)](dagda::SpaceOpened opened) {
    if (!opened.opened) return done(nullptr, "the directory's space " + std::string(space_name) + " did not open: " + opened.why);
    done(std::make_shared<const Directory>(context, opened.space), {});
  });
}

void Directory::commit(std::vector<RegisterOp> ops, Deadline deadline, Executor executor, Wrote done) const {
  _context.registers().commit(_space, std::move(ops), deadline, executor, [done = std::move(done)](RegisterEvidence evidence) {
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
  auto* context = &_context;
  const auto space = _space;
  _context.registers().get(space, key, deadline, executor, [context, space, key, deadline, executor, done = std::move(done)](RegisterRead read) {
    if (!read.finished) return done(failed<Named<T>>(read.why));
    if (!read.value) return done(found<Named<T>>(std::nullopt));
    std::optional<T> record;
    std::string why;
    if (!decoded<T>(key, *read.value, Kind<T>::decode, record, why)) return done(failed<Named<T>>(why));
    Named<T> named{{std::move(*record), read.value->version()}, false, std::nullopt};
    // The name's register, at the head the record was read at.
    const auto name_key = owner_name_key(named.entry.record.name);
    context->registers().get_at(space, read.at, name_key, deadline, executor, [name_key, named = std::move(named), done](RegisterRead name) mutable {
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
          RegisterOp::put(user_key(user.id), encode(user), {}, {}, RegisterExpect::absent()), owe(owner_name_key(user.name), Owner::of(user.id))},
         deadline, std::move(executor), std::move(done));
}

void Directory::create_user(const User& user, const Token& token, Deadline deadline, Executor executor, Wrote done) const {
  if (token.user != user.id) throw std::invalid_argument("create_user: the token is not the user's");
  commit({RegisterOp::put(owner_name_key(user.name), encode(OwnerName{Owner::of(user.id)}), {}, {}, RegisterExpect::absent()),
          RegisterOp::put(user_key(user.id), encode(user), {}, {}, RegisterExpect::absent()),
          RegisterOp::put(token_key(token.id), encode(token), {}, {}, RegisterExpect::absent()),
          RegisterOp::put(user_token_key(token.user, token.id), encode(OwnedEntry{})), owe(owner_name_key(user.name), Owner::of(user.id))},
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
    ops.push_back(owe(new_key, Owner::of(user.id)));
    if (new_key != old_key) ops.push_back(owe(old_key, Owner::of(user.id)));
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
  const Directory self = *this;
  auto commit_all = [self, removal, deadline, executor] { self.commit(std::move(removal->ops), deadline, executor, removal->done); };
  auto take_names = [self, removal, deadline, executor, commit_all, name = owner_name_key(user.name)] {
    owe_removed(self, name, encode(OwnerName{Owner::of(removal->user)}), deadline, executor,
                [removal, commit_all](std::vector<RegisterOp> owed, std::string why) {
                  if (!why.empty()) return removal->done({Written::Outcome::failed, {}, std::move(why)});
                  for (auto& op : owed) removal->ops.push_back(std::move(op));
                  commit_all();
                });
  };
  auto take_keys = [self, removal, deadline, executor, next, take_names] {
    read_through<Entry<SshKey>>(
        [self, removal, deadline, executor](std::optional<std::string> after, std::function<void(Listed<Entry<SshKey>>)> page) {
          self.keys_of(removal->user, std::move(after), through_page, deadline, executor, std::move(page));
        },
        [removal](const Entry<SshKey>& key) {
          removal->ops.push_back(RegisterOp::remove(ssh_key_key(key.record.fingerprint), RegisterExpect::at(key.version)));
          removal->ops.push_back(RegisterOp::remove(user_ssh_key_key(removal->user, key.record.fingerprint)));
          return true;
        },
        next(take_names));
  };
  auto take_tokens = [self, removal, deadline, executor, next, take_keys] {
    if (removal->owned) return removal->done({Written::Outcome::conflict, *removal->owned, "the user owns a repository"});
    read_through<Entry<Token>>(
        [self, removal, deadline, executor](std::optional<std::string> after, std::function<void(Listed<Entry<Token>>)> page) {
          self.tokens_of(removal->user, after ? TokenId::parse(*after) : std::nullopt, through_page, deadline, executor, std::move(page));
        },
        [removal](const Entry<Token>& token) {
          removal->ops.push_back(RegisterOp::remove(token_key(token.record.id), RegisterExpect::at(token.version)));
          removal->ops.push_back(RegisterOp::remove(user_token_key(removal->user, token.record.id)));
          return true;
        },
        next(take_keys));
  };
  read_through<Named<Repo>>(
      [self, removal, deadline, executor](std::optional<std::string> after, std::function<void(Listed<Named<Repo>>)> page) {
        self.repos_of(Owner::of(removal->user), std::move(after), through_page, deadline, executor, std::move(page));
      },
      [removal](const Named<Repo>& repo) {
        removal->owned = repo_name_key(repo.entry.record.owner, repo.entry.record.name);
        return false;
      },
      next(take_tokens));
}

void Directory::owner(std::string_view name, Deadline deadline, Executor executor, Read<Owner> done) const {
  read_one<OwnerName>(_context, _space, owner_name_key(name), decode_owner_name, deadline, std::move(executor),
                      [done = std::move(done)](Found<OwnerName> holder) {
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
          RegisterOp::put(member_key(org.id, creator), encode(Member{OrgRole::owner})), owe(owner_name_key(org.name), Owner::of(org.id))},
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
  read_one<Member>(_context, _space, member_key(org, user), decode_member, deadline, std::move(executor), std::move(done));
}

void Directory::members(const OrgId& org, std::optional<std::string> from, size_t limit, Deadline deadline, Executor executor,
                        Page<std::pair<UserId, Member>> done) const {
  const auto prefix = member_prefix(org);
  _context.registers().list(_space, prefix, {std::move(from)}, limit, deadline, executor, [prefix, done = std::move(done)](dagda::RegisterList list) {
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
          RegisterOp::put(repo_key(repo.id), encode(repo), {}, {}, RegisterExpect::absent()),
          RegisterOp::put(owner_repo_key(repo.owner, repo.id), encode(OwnedEntry{})), owe(repo_name_key(repo.owner, repo.name), repo.id)},
         deadline, std::move(executor), std::move(done));
}

void Directory::named_repo(const RepoId& id, Deadline deadline, Executor executor, Read<Named<Repo>> done) const {
  const auto key = repo_key(id);
  auto* context = &_context;
  const auto space = _space;
  _context.registers().get(space, key, deadline, executor, [context, space, key, deadline, executor, done = std::move(done)](RegisterRead read) {
    if (!read.finished) return done(failed<Named<Repo>>(read.why));
    if (!read.value) return done(found<Named<Repo>>(std::nullopt));
    std::optional<Repo> repo;
    std::string why;
    if (!decoded<Repo>(key, *read.value, decode_repo, repo, why)) return done(failed<Named<Repo>>(why));
    Named<Repo> named{{std::move(*repo), read.value->version()}, false, std::nullopt};
    // The name's register, at the head the record was read at.
    const auto name_key = repo_name_key(named.entry.record.owner, named.entry.record.name);
    context->registers().get_at(space, read.at, name_key, deadline, executor, [name_key, named = std::move(named), done](RegisterRead name) mutable {
      if (!name.finished) return done(failed<Named<Repo>>(name.why));
      if (name.value) {
        std::string name_why;
        if (!holder_of(name_key, *name.value, named, name_why)) return done(failed<Named<Repo>>(name_why));
      }
      done(found<Named<Repo>>(std::move(named)));
    });
  });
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
    ops.push_back(owe(new_key, repo.id));
    if (new_key != old_key) ops.push_back(owe(old_key, repo.id));
    if (read.holds_name) ops.push_back(RegisterOp::remove(old_key, RegisterExpect::at(*read.name_version)));
  }
  commit(std::move(ops), deadline, std::move(executor), std::move(done));
}

void Directory::delete_repo(const Named<Repo>& read, int64_t deleted_ns, Deadline deadline, Executor executor, Wrote done) const {
  const auto& repo = read.entry.record;
  std::vector<RegisterOp> ops{RegisterOp::remove(repo_key(repo.id), RegisterExpect::at(read.entry.version)),
                              RegisterOp::put(deleted_repo_key(repo.id), encode(DeletedRepo{repo.id, deleted_ns})),
                              RegisterOp::remove(owner_repo_key(repo.owner, repo.id))};
  if (read.holds_name) ops.push_back(RegisterOp::remove(repo_name_key(repo.owner, repo.name), RegisterExpect::at(*read.name_version)));
  owe_removed(*this, repo_name_key(repo.owner, repo.name), encode(RepoName{repo.id}), deadline, executor,
              [self = *this, ops = std::move(ops), deadline, executor, done = std::move(done)](std::vector<RegisterOp> owed, std::string why) mutable {
                if (!why.empty()) return done({Written::Outcome::failed, {}, std::move(why)});
                for (auto& op : owed) ops.push_back(std::move(op));
                self.commit(std::move(ops), deadline, executor, std::move(done));
              });
}

void Directory::deleted_repos(std::optional<RepoId> after, size_t limit, Deadline deadline, Executor executor, Page<Entry<DeletedRepo>> done) const {
  const auto prefix = deleted_repo_prefix();
  std::optional<std::string> from;
  if (after) from = deleted_repo_key(*after);
  _context.registers().list(_space, prefix, {std::move(from)}, limit, deadline, executor, [prefix, done = std::move(done)](dagda::RegisterList list) {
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
  _context.registers().get(_space, key, deadline, executor, [key, done = std::move(done)](RegisterRead read) {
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

void Directory::owed_names(std::optional<std::string> after, size_t limit, Deadline deadline, Executor executor, Page<Entry<OwedName>> done) const {
  const auto prefix = owed_name_prefix();
  std::optional<std::string> from;
  if (after) from = prefix + *after;
  _context.registers().list(_space, prefix, {std::move(from)}, limit, deadline, executor, [prefix, done = std::move(done)](dagda::RegisterList list) {
    auto out = page_of<Entry<OwedName>>(list, prefix);
    if (!list.finished) return done(std::move(out));
    for (const auto& [key, held] : list.page.items) {
      std::optional<OwedName> owed;
      if (!decoded<OwedName>(key, held, decode_owed_name, owed, out.why)) return done(refused(std::move(out)));
      owed->name = std::string(suffix_after(key, prefix));
      owed->name.resize(owed->name.rfind('/') == std::string::npos ? 0 : owed->name.rfind('/'));
      if (owed_name_key(owed->name, owed->claimant) != key) {
        out.why = "the register " + key + " is not under its claimant's key";
        return done(refused(std::move(out)));
      }
      out.items.push_back({std::move(*owed), held.version()});
    }
    done(std::move(out));
  });
}

void Directory::owed_name(const std::string& name_key, const Bytes& claimant, Deadline deadline, Executor executor, Read<Entry<OwedName>> done) const {
  const auto key = owed_name_key(name_key, claimant);
  _context.registers().get(_space, key, deadline, executor, [key, name_key, done = std::move(done)](RegisterRead read) {
    if (!read.finished) return done(failed<Entry<OwedName>>(read.why));
    if (!read.value) return done(found<Entry<OwedName>>(std::nullopt));
    std::optional<OwedName> owed;
    std::string why;
    if (!decoded<OwedName>(key, *read.value, decode_owed_name, owed, why)) return done(failed<Entry<OwedName>>(why));
    owed->name = name_key;
    done(found<Entry<OwedName>>(Entry<OwedName>{std::move(*owed), read.value->version()}));
  });
}

void Directory::settled_name(const Entry<OwedName>& read, Deadline deadline, Executor executor, Wrote done) const {
  commit({RegisterOp::remove(owed_name_key(read.record.name, read.record.claimant), RegisterExpect::at(read.version))}, deadline, std::move(executor),
         std::move(done));
}

void Directory::present_name(const std::string& name_key, const Bytes& claimant, Deadline deadline, Executor executor, Read<Entry<std::string>> done) const {
  std::string why;
  try {
    if (name_key.starts_with(owner_name_key(""))) {
      const auto owner = decode_owner_name(claimant).owner;
      if (owner.kind == OwnerKind::user) {
        UserId id;
        id.bytes = owner.id;
        return user(id, deadline, std::move(executor),
                    name_in<Named<User>>([](const Named<User>& read) { return Entry<std::string>{owner_name_key(read.entry.record.name), read.entry.version}; },
                                         std::move(done)));
      }
      OrgId id;
      id.bytes = owner.id;
      return org(id, deadline, std::move(executor),
                 name_in<Named<Org>>([](const Named<Org>& read) { return Entry<std::string>{owner_name_key(read.entry.record.name), read.entry.version}; },
                                     std::move(done)));
    }
    return repo(
        decode_repo_name(claimant).repo, deadline, std::move(executor),
        name_in<Entry<Repo>>([](const Entry<Repo>& read) { return Entry<std::string>{repo_name_key(read.record.owner, read.record.name), read.version}; },
                             std::move(done)));
  } catch (const MalformedRecord& error) {
    why = "the claimant of " + name_key + " is not a name's holder: " + error.what();
  }
  boost::asio::post(executor, [why = std::move(why), done = std::move(done)] { done(failed<Entry<std::string>>(why)); });
}

void Directory::repo(const RepoId& id, Deadline deadline, Executor executor, Read<Entry<Repo>> done) const {
  const auto key = repo_key(id);
  _context.registers().get(_space, key, deadline, executor, [key, done = std::move(done)](RegisterRead read) { repo_from(key, read, done); });
}

void Directory::repo_at_path(std::string_view owner_name, std::string_view name, Deadline deadline, Executor executor, Read<Entry<Repo>> done) const {
  // Three registers, read at the head the first was read at: the owner's
  // name, the repository's name under that owner, then the repository.
  auto* context = &_context;
  const auto space = _space;
  const auto owner_key = owner_name_key(owner_name);
  auto by_name = [context, space, deadline, executor, done](dagda::heads::HeadIdentity at, std::string name_key, RegisterRead read) {
    if (!read.finished) return done(failed<Entry<Repo>>(read.why));
    if (!read.value) return done(found<Entry<Repo>>(std::nullopt));
    std::optional<RepoName> named;
    std::string why;
    if (!decoded<RepoName>(name_key, *read.value, decode_repo_name, named, why)) return done(failed<Entry<Repo>>(why));
    const auto key = repo_key(named->repo);
    context->registers().get_at(space, at, key, deadline, executor, [key, done](RegisterRead repo_read) { repo_from(key, repo_read, done); });
  };
  _context.registers().get(space, owner_key, deadline, executor,
                           [context, space, owner_key, name = std::string(name), deadline, executor, done, by_name](RegisterRead read) {
                             if (!read.finished) return done(failed<Entry<Repo>>(read.why));
                             if (!read.value) return done(found<Entry<Repo>>(std::nullopt));
                             std::optional<OwnerName> holder;
                             std::string why;
                             if (!decoded<OwnerName>(owner_key, *read.value, decode_owner_name, holder, why)) return done(failed<Entry<Repo>>(why));
                             const auto at = read.at;
                             auto name_key = repo_name_key(holder->owner, name);
                             context->registers().get_at(space, at, name_key, deadline, executor,
                                                         [at, name_key, by_name](RegisterRead name_read) { by_name(at, name_key, std::move(name_read)); });
                           });
}

void Directory::users(std::optional<UserId> after, size_t limit, Deadline deadline, Executor executor, Page<Named<User>> done) const {
  const auto prefix = user_prefix();
  std::optional<std::string> from;
  if (after) from = user_key(*after);
  auto* context = &_context;
  const auto space = _space;
  _context.registers().list(space, prefix, {std::move(from)}, limit, deadline, executor,
                            [context, space, prefix, deadline, executor, done = std::move(done)](dagda::RegisterList list) {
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
                                  *context, space, list.at, names, deadline, executor,
                                  [out, names](size_t i, const RegisterRead& name) -> std::string {
                                    std::string why;
                                    if (name.value) (void)holder_of(names[i], *name.value, out->items[i], why);
                                    return why;
                                  },
                                  [out, done](std::string why) { done(settled(std::move(*out), std::move(why))); });
                            });
}

void Directory::repos(std::optional<RepoId> after, size_t limit, Deadline deadline, Executor executor, Page<Named<Repo>> done) const {
  const auto prefix = repo_prefix();
  std::optional<std::string> from;
  if (after) from = repo_key(*after);
  auto* context = &_context;
  const auto space = _space;
  _context.registers().list(space, prefix, {std::move(from)}, limit, deadline, executor,
                            [context, space, prefix, deadline, executor, done = std::move(done)](dagda::RegisterList list) {
                              auto out = std::make_shared<Listed<Named<Repo>>>(page_of<Named<Repo>>(list, prefix));
                              if (!list.finished) return done(std::move(*out));
                              for (const auto& [key, held] : list.page.items) {
                                std::optional<Repo> repo;
                                if (!decoded<Repo>(key, held, decode_repo, repo, out->why)) return done(refused(std::move(*out)));
                                out->items.push_back({{std::move(*repo), held.version()}, false, std::nullopt});
                              }
                              hold_names(*context, space, list.at, out, deadline, executor,
                                         [out, done](std::string why) { done(settled(std::move(*out), std::move(why))); });
                            });
}

void Directory::repos_of(const Owner& owner, std::optional<std::string> after, size_t limit, Deadline deadline, Executor executor,
                         Page<Named<Repo>> done) const {
  if (after && after->starts_with(name_mark)) return nameless_repos_of(owner, after->substr(1), limit, deadline, std::move(executor), std::move(done));
  const auto prefix = repo_name_prefix(owner);
  std::optional<std::string> from;
  if (after) from = repo_name_key(owner, *after);
  auto* context = &_context;
  const auto space = _space;
  _context.registers().list(
      space, prefix, {std::move(from)}, limit, deadline, executor,
      [context, space, prefix, deadline, executor, done = std::move(done)](dagda::RegisterList list) {
        auto out = std::make_shared<Listed<Named<Repo>>>(page_of<Named<Repo>>(list, prefix));
        if (!list.finished) return done(std::move(*out));
        // The names end where those without one begin.
        if (out->complete) {
          out->complete = false;
          out->next = std::string(1, name_mark);
        }
        // Each repository, at the head its name was read at.
        struct Row {
          std::string name_key;
          dagda::heads::RegisterVersion name_version;
          std::optional<Entry<Repo>> repo;
        };
        auto rows = std::make_shared<std::vector<Row>>();
        std::vector<std::string> keys;
        for (const auto& [key, held] : list.page.items) {
          std::optional<RepoName> name;
          if (!decoded<RepoName>(key, held, decode_repo_name, name, out->why)) return done(refused(std::move(*out)));
          keys.push_back(repo_key(name->repo));
          rows->push_back({key, held.version(), std::nullopt});
        }
        read_each(
            *context, space, list.at, keys, deadline, executor,
            [rows, keys](size_t i, const RegisterRead& read) -> std::string {
              std::string why;
              std::optional<Repo> repo;
              auto& row = (*rows)[i];
              // One that has another name by now is listed where that name is, or with those without one.
              if (read.value && decoded<Repo>(keys[i], *read.value, decode_repo, repo, why) && repo_name_key(repo->owner, repo->name) == row.name_key)
                row.repo = Entry<Repo>{std::move(*repo), read.value->version()};
              return why;
            },
            [out, rows, done](std::string why) {
              for (auto& row : *rows)
                if (row.repo) out->items.push_back({std::move(*row.repo), true, row.name_version});
              done(settled(std::move(*out), std::move(why)));
            });
      });
}

void Directory::nameless_repos_of(const Owner& owner, const std::string& after, size_t limit, Deadline deadline, Executor executor,
                                  Page<Named<Repo>> done) const {
  const auto prefix = owner_repo_prefix(owner);
  std::optional<std::string> from;
  if (!after.empty()) from = prefix + after;
  auto* context = &_context;
  const auto space = _space;
  _context.registers().list(space, prefix, {std::move(from)}, limit, deadline, executor,
                            [context, space, owner, prefix, deadline, executor, done = std::move(done)](dagda::RegisterList list) {
                              auto out = std::make_shared<Listed<Named<Repo>>>(page_of<Named<Repo>>(list, prefix));
                              if (!list.finished) return done(std::move(*out));
                              if (out->next) out->next = name_mark + *out->next;
                              std::vector<std::string> keys;
                              for (const auto& [key, held] : list.page.items) {
                                std::optional<OwnedEntry> entry;
                                if (!decoded<OwnedEntry>(key, held, decode_owned_entry, entry, out->why)) return done(refused(std::move(*out)));
                                keys.push_back(repo_prefix() + std::string(suffix_after(key, prefix)));
                              }
                              auto rows = std::make_shared<std::vector<std::optional<Entry<Repo>>>>(keys.size());
                              read_each(
                                  *context, space, list.at, keys, deadline, executor,
                                  [rows, keys, owner](size_t i, const RegisterRead& read) -> std::string {
                                    std::string why;
                                    std::optional<Repo> repo;
                                    if (read.value && decoded<Repo>(keys[i], *read.value, decode_repo, repo, why) && repo->owner == owner)
                                      (*rows)[i] = Entry<Repo>{std::move(*repo), read.value->version()};
                                    return why;
                                  },
                                  [context, space, at = list.at, out, rows, deadline, executor, done](std::string why) {
                                    if (!why.empty()) return done(settled(std::move(*out), std::move(why)));
                                    for (auto& row : *rows)
                                      if (row) out->items.push_back({std::move(*row), false, std::nullopt});
                                    hold_names(*context, space, at, out, deadline, executor, [out, done](std::string name_why) {
                                      std::erase_if(out->items, [](const Named<Repo>& repo) { return repo.holds_name; });
                                      done(settled(std::move(*out), std::move(name_why)));
                                    });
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
  read_one<Access>(_context, _space, access_key(repo, user), decode_access, deadline, std::move(executor), std::move(done));
}

void Directory::accesses(const RepoId& repo, std::optional<UserId> after, size_t limit, Deadline deadline, Executor executor,
                         Page<std::pair<UserId, Access>> done) const {
  const auto prefix = access_prefix(repo);
  std::optional<std::string> from;
  if (after) from = access_key(repo, *after);
  _context.registers().list(_space, prefix, {std::move(from)}, limit, deadline, executor, [prefix, done = std::move(done)](dagda::RegisterList list) {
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

void Directory::give_administrator(const UserId& user, const GrantId& grant, Deadline deadline, Executor executor, Wrote done) const {
  commit({RegisterOp::put(administrator_key(user, grant), encode(AdministratorGrant{true}), {}, {}, RegisterExpect::absent())}, deadline, std::move(executor),
         std::move(done));
}

void Directory::end_administrator(const UserId& user, Deadline deadline, Executor executor, Wrote done) const {
  const Directory self = *this;
  auto ops = std::make_shared<std::vector<RegisterOp>>();
  read_through<std::pair<GrantId, AdministratorGrant>>(
      [self, user, deadline, executor](std::optional<std::string> after, std::function<void(Listed<std::pair<GrantId, AdministratorGrant>>)> page) {
        self.grants_of(user, after ? GrantId::parse(*after) : std::nullopt, through_page, deadline, executor, std::move(page));
      },
      [ops, user](const std::pair<GrantId, AdministratorGrant>& grant) {
        if (grant.second.stands) ops->push_back(RegisterOp::put(administrator_key(user, grant.first), encode(AdministratorGrant{false})));
        return true;
      },
      [self, ops, deadline, executor, done = std::move(done)](std::string why) {
        if (!why.empty()) return done({Written::Outcome::failed, {}, std::move(why)});
        if (ops->empty()) return done({Written::Outcome::done, {}, {}});
        self.commit(std::move(*ops), deadline, executor, done);
      });
}

void Directory::is_administrator(const UserId& user, Deadline deadline, Executor executor, Read<bool> done) const {
  const Directory self = *this;
  auto stands = std::make_shared<bool>(false);
  read_through<std::pair<GrantId, AdministratorGrant>>(
      [self, user, deadline, executor](std::optional<std::string> after, std::function<void(Listed<std::pair<GrantId, AdministratorGrant>>)> page) {
        self.grants_of(user, after ? GrantId::parse(*after) : std::nullopt, through_page, deadline, executor, std::move(page));
      },
      [stands](const std::pair<GrantId, AdministratorGrant>& grant) {
        *stands = grant.second.stands;
        return !*stands;
      },
      [stands, done = std::move(done)](std::string why) {
        if (!why.empty()) return done(failed<bool>(std::move(why)));
        done(found<bool>(*stands));
      });
}

void Directory::grants_of(const UserId& user, std::optional<GrantId> after, size_t limit, Deadline deadline, Executor executor,
                          Page<std::pair<GrantId, AdministratorGrant>> done) const {
  const auto prefix = administrator_prefix(user);
  std::optional<std::string> from;
  if (after) from = administrator_key(user, *after);
  _context.registers().list(_space, prefix, {std::move(from)}, limit, deadline, executor, [prefix, done = std::move(done)](dagda::RegisterList list) {
    auto out = page_of<std::pair<GrantId, AdministratorGrant>>(list, prefix);
    if (!list.finished) return done(std::move(out));
    for (const auto& [key, held] : list.page.items) {
      const auto id = GrantId::parse(suffix_after(key, prefix));
      if (!id) {
        out.why = "the register " + key + " is not an administrator grant's key";
        return done(refused(std::move(out)));
      }
      std::optional<AdministratorGrant> grant;
      if (!decoded<AdministratorGrant>(key, held, decode_administrator_grant, grant, out.why)) return done(refused(std::move(out)));
      out.items.emplace_back(*id, *grant);
    }
    done(std::move(out));
  });
}

void Directory::add_key(const SshKey& key, Deadline deadline, Executor executor, Wrote done) const {
  commit({RegisterOp::put(ssh_key_key(key.fingerprint), encode(key), {}, {}, RegisterExpect::absent()),
          RegisterOp::put(user_ssh_key_key(key.user, key.fingerprint), encode(OwnedEntry{}))},
         deadline, std::move(executor), std::move(done));
}

void Directory::key(const std::array<uint8_t, 32>& fingerprint, Deadline deadline, Executor executor, Read<Entry<SshKey>> done) const {
  const auto key = ssh_key_key(fingerprint);
  _context.registers().get(_space, key, deadline, executor, [key, done = std::move(done)](RegisterRead read) {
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
  owned_by<SshKey>(_context, _space, user, user_ssh_key_prefix(user), ssh_key_prefix(), decode_ssh_key, std::move(after), limit, deadline, std::move(executor),
                   std::move(done));
}

void Directory::add_token(const Token& token, Deadline deadline, Executor executor, Wrote done) const {
  commit({RegisterOp::put(token_key(token.id), encode(token), {}, {}, RegisterExpect::absent()),
          RegisterOp::put(user_token_key(token.user, token.id), encode(OwnedEntry{}))},
         deadline, std::move(executor), std::move(done));
}

void Directory::token(const TokenId& id, Deadline deadline, Executor executor, Read<Token> done) const {
  read_one<Token>(_context, _space, token_key(id), decode_token, deadline, std::move(executor), std::move(done));
}

void Directory::remove_token(const Token& token, Deadline deadline, Executor executor, Wrote done) const {
  commit({RegisterOp::remove(token_key(token.id)), RegisterOp::remove(user_token_key(token.user, token.id))}, deadline, std::move(executor), std::move(done));
}

void Directory::tokens_of(const UserId& user, std::optional<TokenId> after, size_t limit, Deadline deadline, Executor executor, Page<Entry<Token>> done) const {
  std::optional<std::string> from;
  if (after) from = dannan::identity::to_string(*after);
  owned_by<Token>(_context, _space, user, user_token_prefix(user), token_prefix(), decode_token, std::move(from), limit, deadline, std::move(executor),
                  std::move(done));
}

void Directory::index_owned(Owned what, std::optional<std::string> after, size_t limit, Deadline deadline, Executor executor,
                            std::function<void(Indexed)> done) const {
  const auto prefix = what == Owned::ssh_key ? ssh_key_prefix() : what == Owned::token ? token_prefix() : repo_prefix();
  std::optional<std::string> from;
  if (after) from = prefix + *after;
  // A copy, so the Directory need not outlive its work.
  _context.registers().list(_space, prefix, {std::move(from)}, limit, deadline, executor,
                            [self = *this, what, prefix, deadline, executor, done = std::move(done)](dagda::RegisterList list) {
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
                                } else if (what == Owned::repo) {
                                  std::optional<Repo> record;
                                  if (!decoded<Repo>(key, held, decode_repo, record, why)) return fail(std::move(why));
                                  entries.push_back(owner_repo_key(record->owner, record->id));
                                } else {
                                  std::optional<Token> record;
                                  if (!decoded<Token>(key, held, decode_token, record, why)) return fail(std::move(why));
                                  entries.push_back(user_token_key(record->user, record->id));
                                }
                              }
                              auto missing = std::make_shared<std::vector<RegisterOp>>();
                              read_each(
                                  self._context, self._space, list.at, entries, deadline, executor,
                                  [missing, entries](size_t i, const RegisterRead& read) -> std::string {
                                    if (!read.value) missing->push_back(RegisterOp::put(entries[i], encode(OwnedEntry{})));
                                    return {};
                                  },
                                  [self, missing, out, fail, done, deadline, executor](std::string why) {
                                    if (!why.empty()) return fail(std::move(why));
                                    out->written = missing->size();
                                    if (missing->empty()) return done(std::move(*out));
                                    self.commit(std::move(*missing), deadline, executor, [out, fail, done](Written written) {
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
  read_one<Shards>(_context, _space, shards_key(), decode_shards, deadline, std::move(executor), std::move(done));
}

}  // namespace ilmarinen::directory
