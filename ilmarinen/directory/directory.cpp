//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/directory/directory.h"

#include <boost/asio/post.hpp>
#include <stdexcept>

#include "ilmarinen/limit/call_limit.h"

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

// What a call of several reads fails with once its limit is over.
constexpr std::string_view past_deadline = "past its deadline";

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

}  // namespace

void Directory::open(dagda::Context& context, const dannan::contract::TimeSource& time, Deadline deadline, Executor executor, Opened done) {
  context.registers().open(space_name, dagda::Context::Registers::defaults(), deadline, executor,
                           [&context, &time, done = std::move(done)](dagda::SpaceOpened opened) {
                             if (!opened.opened) return done(nullptr, "the directory's space " + std::string(space_name) + " did not open: " + opened.why);
                             done(std::make_shared<const Directory>(context, time, opened.space), {});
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
  const limit::CallLimit limit(_time, deadline);
  const auto first = limit.left();
  if (!first) return boost::asio::post(executor, [key, done = std::move(done)] { done(failed<Named<T>>(key + ": " + std::string(past_deadline))); });
  _context.registers().get(space, key, *first, executor, [context, space, key, limit, executor, done = std::move(done)](RegisterRead read) {
    if (!read.finished) return done(failed<Named<T>>(read.why));
    if (!read.value) return done(found<Named<T>>(std::nullopt));
    std::optional<T> record;
    std::string why;
    if (!decoded<T>(key, *read.value, Kind<T>::decode, record, why)) return done(failed<Named<T>>(why));
    Named<T> named{{std::move(*record), read.value->version()}, false, std::nullopt};
    // The name's register, at the head the record was read at.
    const auto name_key = owner_name_key(named.entry.record.name);
    const auto left = limit.left();
    if (!left) return done(failed<Named<T>>(name_key + ": " + std::string(past_deadline)));
    context->registers().get_at(space, read.at, name_key, *left, executor, [name_key, named = std::move(named), done](RegisterRead name) mutable {
      if (!name.finished) return done(failed<Named<T>>(name.why));
      if (name.value) {
        std::optional<OwnerName> holder;
        std::string name_why;
        if (!decoded<OwnerName>(name_key, *name.value, decode_owner_name, holder, name_why)) return done(failed<Named<T>>(name_why));
        if (holder->owner == Kind<T>::owner(named.entry.record)) {
          named.holds_name = true;
          named.name_version = name.value->version();
        }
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
          RegisterOp::put(token_key(token.id), encode(token), {}, {}, RegisterExpect::absent())},
         deadline, std::move(executor), std::move(done));
}

void Directory::user(const UserId& id, Deadline deadline, Executor executor, Read<Named<User>> done) const {
  named<User>(user_key(id), deadline, std::move(executor), std::move(done));
}

void Directory::rename_user(const Named<User>& read, std::string name, Deadline deadline, Executor executor, Wrote done) const {
  if (!valid_owner_name(name)) throw std::invalid_argument("rename_user: a user name GitHub would refuse");
  auto user = read.entry.record;
  const auto old_key = owner_name_key(user.name);
  const auto new_key = owner_name_key(name);
  user.name = std::move(name);
  std::vector<RegisterOp> ops{RegisterOp::put(user_key(user.id), encode(user), {}, {}, RegisterExpect::at(read.entry.version))};
  const auto holder = encode(OwnerName{Owner::of(user.id)});
  if (new_key == old_key) {
    // Only the name's case changes: the register is the same one.
    ops.push_back(RegisterOp::put(new_key, holder, {}, {}, read.holds_name ? RegisterExpect::at(*read.name_version) : RegisterExpect::absent()));
  } else {
    ops.push_back(RegisterOp::put(new_key, holder, {}, {}, RegisterExpect::absent()));
    if (read.holds_name) ops.push_back(RegisterOp::remove(old_key, RegisterExpect::at(*read.name_version)));
  }
  commit(std::move(ops), deadline, std::move(executor), std::move(done));
}

void Directory::update_user(const Entry<User>& read, const User& user, Deadline deadline, Executor executor, Wrote done) const {
  if (user.id != read.record.id || user.name != read.record.name) throw std::invalid_argument("update_user: the id and name are kept; rename_user renames");
  commit({RegisterOp::put(user_key(user.id), encode(user), {}, {}, RegisterExpect::at(read.version))}, deadline, std::move(executor), std::move(done));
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
          RegisterOp::put(repo_key(repo.id), encode(repo), {}, {}, RegisterExpect::absent())},
         deadline, std::move(executor), std::move(done));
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
  const limit::CallLimit limit(_time, deadline);
  auto by_name = [context, space, limit, executor, done](dagda::heads::HeadIdentity at, std::string name_key, RegisterRead read) {
    if (!read.finished) return done(failed<Entry<Repo>>(read.why));
    if (!read.value) return done(found<Entry<Repo>>(std::nullopt));
    std::optional<RepoName> named;
    std::string why;
    if (!decoded<RepoName>(name_key, *read.value, decode_repo_name, named, why)) return done(failed<Entry<Repo>>(why));
    const auto key = repo_key(named->repo);
    const auto left = limit.left();
    if (!left) return done(failed<Entry<Repo>>(key + ": " + std::string(past_deadline)));
    context->registers().get_at(space, at, key, *left, executor, [key, done](RegisterRead repo_read) { repo_from(key, repo_read, done); });
  };
  const auto first = limit.left();
  if (!first) return boost::asio::post(executor, [owner_key, done] { done(failed<Entry<Repo>>(owner_key + ": " + std::string(past_deadline))); });
  _context.registers().get(space, owner_key, *first, executor,
                           [context, space, owner_key, name = std::string(name), limit, executor, done, by_name](RegisterRead read) {
                             if (!read.finished) return done(failed<Entry<Repo>>(read.why));
                             if (!read.value) return done(found<Entry<Repo>>(std::nullopt));
                             std::optional<OwnerName> holder;
                             std::string why;
                             if (!decoded<OwnerName>(owner_key, *read.value, decode_owner_name, holder, why)) return done(failed<Entry<Repo>>(why));
                             const auto at = read.at;
                             auto name_key = repo_name_key(holder->owner, name);
                             const auto left = limit.left();
                             if (!left) return done(failed<Entry<Repo>>(name_key + ": " + std::string(past_deadline)));
                             context->registers().get_at(space, at, name_key, *left, executor,
                                                         [at, name_key, by_name](RegisterRead name_read) { by_name(at, name_key, std::move(name_read)); });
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

void Directory::add_key(const SshKey& key, Deadline deadline, Executor executor, Wrote done) const {
  commit({RegisterOp::put(ssh_key_key(key.fingerprint), encode(key), {}, {}, RegisterExpect::absent())}, deadline, std::move(executor), std::move(done));
}

void Directory::key(const std::array<uint8_t, 32>& fingerprint, Deadline deadline, Executor executor, Read<SshKey> done) const {
  read_one<SshKey>(_context, _space, ssh_key_key(fingerprint), decode_ssh_key, deadline, std::move(executor), std::move(done));
}

void Directory::remove_key(const std::array<uint8_t, 32>& fingerprint, Deadline deadline, Executor executor, Wrote done) const {
  commit({RegisterOp::remove(ssh_key_key(fingerprint))}, deadline, std::move(executor), std::move(done));
}

void Directory::add_token(const Token& token, Deadline deadline, Executor executor, Wrote done) const {
  commit({RegisterOp::put(token_key(token.id), encode(token), {}, {}, RegisterExpect::absent())}, deadline, std::move(executor), std::move(done));
}

void Directory::token(const TokenId& id, Deadline deadline, Executor executor, Read<Token> done) const {
  read_one<Token>(_context, _space, token_key(id), decode_token, deadline, std::move(executor), std::move(done));
}

void Directory::remove_token(const TokenId& id, Deadline deadline, Executor executor, Wrote done) const {
  commit({RegisterOp::remove(token_key(id))}, deadline, std::move(executor), std::move(done));
}

void Directory::set_shards(const Shards& shards, Deadline deadline, Executor executor, Wrote done) const {
  commit({RegisterOp::put(shards_key(), encode(shards), {}, {}, RegisterExpect::absent())}, deadline, std::move(executor), std::move(done));
}

void Directory::shards(Deadline deadline, Executor executor, Read<Shards> done) const {
  read_one<Shards>(_context, _space, shards_key(), decode_shards, deadline, std::move(executor), std::move(done));
}

}  // namespace ilmarinen::directory
