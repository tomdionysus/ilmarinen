//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/directory/name_keeping.h"

#include <optional>
#include <stdexcept>
#include <utility>
#include <vector>

namespace ilmarinen::directory {
namespace {

using Executor = boost::asio::any_io_executor;
using dagda::heads::RegisterVersion;
using std::chrono::milliseconds;

// One entry's settling. Each step begins on the answer to the one before it.
class Settling : public std::enable_shared_from_this<Settling> {
 public:
  Settling(std::shared_ptr<const Directory> directory, NameClaims claims, const dannan::contract::TimeSource& time, std::string name, Bytes claimant,
           milliseconds within, Executor executor, std::function<void(Settled)> done)
      : _directory(std::move(directory)),
        _claims(std::move(claims)),
        _time(time),
        _name(std::move(name)),
        _claimant(std::move(claimant)),
        _until(time.now() + within),
        _executor(std::move(executor)),
        _done(std::move(done)) {}

  // The entry is read before the record, so a change made after the record was
  // read has written the entry again.
  void begin(milliseconds within) {
    _directory->owed_name(_name, _claimant, within, _executor, [self = shared_from_this()](Found<Entry<OwedName>> entry) {
      if (!entry.finished) return self->unconfirmed(std::move(entry.why));
      self->_entry = std::move(entry.value);
      self->in_time([self](milliseconds left) {
        self->_directory->present_name(self->_name, self->_claimant, left, self->_executor, [self](Found<Entry<std::string>> has) {
          if (!has.finished) return self->unconfirmed(std::move(has.why));
          if (!has.value) {
            // What was here in this settling and is not now was removed.
            if (self->_was_here || (self->_entry && self->_entry->record.removed)) return self->release(std::nullopt);
            return self->unconfirmed("what the name is owed for is not known here");
          }
          self->_was_here = true;
          if (has.value->record == self->_name) return self->claim(has.value->version);
          self->release_after(*has.value);
        });
      });
    });
  }

 private:
  void in_time(const std::function<void(milliseconds)>& step) {
    const auto left = std::chrono::duration_cast<milliseconds>(_until - _time.now());
    if (left.count() <= 0) return unconfirmed("the name was not settled in the time allowed");
    step(left);
  }
  void unconfirmed(std::string why) { _done({Settled::Outcome::unconfirmed, {}, std::move(why)}); }

  void claim(RegisterVersion asked) {
    in_time([self = shared_from_this(), asked](milliseconds left) {
      self->_claims.claim(self->_name, {self->_claimant, asked}, left, self->_executor, [self, asked](Claimed got) {
        switch (got.outcome) {
          case Claimed::Outcome::held:
            return self->settled({Settled::Outcome::held, {}, {}});
          case Claimed::Outcome::taken:
            return self->taken({Settled::Outcome::taken, std::move(got.by), std::move(got.why)}, asked);
          case Claimed::Outcome::unconfirmed:
            return self->unconfirmed(std::move(got.why));
        }
      });
    });
  }

  // `asked` is the version the name was claimed with.
  void taken(Settled out, RegisterVersion asked) {
    if (_asked_holder) return settled(std::move(out));
    _asked_holder = true;
    in_time([self = shared_from_this(), out = std::move(out), asked](milliseconds left) {
      self->_directory->present_name(self->_name, out.by, left, self->_executor, [self, out, asked](Found<Entry<std::string>> has) {
        if (!has.finished) return self->unconfirmed("the name's holder could not be read: " + has.why);
        if (!has.value) return self->holder_absent(out, asked);
        if (has.value->record == self->_name) return self->settled(out);
        self->let_go(out, has.value->version, asked);
      });
    });
  }
  void holder_absent(const Settled& out, RegisterVersion asked) {
    in_time([self = shared_from_this(), out, asked](milliseconds left) {
      self->_directory->owed_name(self->_name, out.by, left, self->_executor, [self, out, asked](Found<Entry<OwedName>> entry) {
        if (!entry.finished) return self->unconfirmed("the name's holder could not be read: " + entry.why);
        if (!entry.value || !entry.value->record.removed) return self->settled(out);
        self->let_go(out, std::nullopt, asked);
      });
    });
  }
  // Has the holder let the name go, judged by its record at `copy`, and claims
  // the name once more.
  void let_go(const Settled& out, std::optional<RegisterVersion> copy, RegisterVersion asked) {
    in_time([self = shared_from_this(), out, copy, asked](milliseconds left) {
      self->_claims.release(self->_name, out.by, copy, left, self->_executor, [self, out, asked](Released got) {
        switch (got.outcome) {
          case Released::Outcome::released:
            return self->claim(asked);
          case Released::Outcome::kept:
            return self->settled(out);
          case Released::Outcome::unconfirmed:
            return self->unconfirmed(std::move(got.why));
        }
      });
    });
  }

  // A renamed thing keeps its old name until its new one is its own.
  void release_after(const Entry<std::string>& present) {
    in_time([self = shared_from_this(), present](milliseconds left) {
      self->_claims.held_here(present.record, {self->_claimant, present.version}, left, self->_executor, [self, present](bool held) {
        if (held) return self->release(present.version);
        self->in_time([self, present](milliseconds still) {
          std::make_shared<Settling>(self->_directory, self->_claims, self->_time, present.record, self->_claimant, still, self->_executor,
                                     [self, present](Settled got) {
                                       if (got.outcome == Settled::Outcome::held) return self->release(present.version);
                                       self->unconfirmed("its new name is not its own: " + got.why);
                                     })
              ->begin(still);
        });
      });
    });
  }

  // `copy` as NameClaims::release has it.
  void release(std::optional<RegisterVersion> copy) {
    in_time([self = shared_from_this(), copy](milliseconds left) {
      self->_claims.release(self->_name, self->_claimant, copy, left, self->_executor, [self](Released got) {
        if (got.outcome != Released::Outcome::released) return self->unconfirmed(std::move(got.why));
        self->settled({Settled::Outcome::released, {}, {}});
      });
    });
  }

  // Removes the entry, or settles again when it was written anew meanwhile.
  void settled(Settled out) {
    in_time([self = shared_from_this(), out = std::move(out)](milliseconds left) {
      if (!self->_entry) {
        self->_directory->owed_name(self->_name, self->_claimant, left, self->_executor, [self, out](Found<Entry<OwedName>> entry) {
          if (!entry.finished || !entry.value) return self->_done(out);
          self->again();
        });
        return;
      }
      self->_directory->settled_name(*self->_entry, left, self->_executor, [self, out](Written wrote) {
        if (wrote.outcome == Written::Outcome::conflict) return self->again();
        // An entry left behind is settled again later, to the same end.
        self->_done(out);
      });
    });
  }
  void again() {
    _asked_holder = false;
    in_time([self = shared_from_this()](milliseconds left) { self->begin(left); });
  }

  const std::shared_ptr<const Directory> _directory;
  const NameClaims _claims;
  const dannan::contract::TimeSource& _time;
  const std::string _name;
  const Bytes _claimant;
  const dannan::contract::TimePoint _until;
  const Executor _executor;
  const std::function<void(Settled)> _done;
  std::optional<Entry<OwedName>> _entry;
  bool _asked_holder = false;
  bool _was_here = false;
};

// A write of a named thing, then the settling of the names it touched.
class Naming : public std::enable_shared_from_this<Naming> {
 public:
  using Step = std::function<void(milliseconds, Directory::Wrote)>;
  Naming(NameKeeping keeping, const dannan::contract::TimeSource& time, Bytes claimant, milliseconds within, Executor executor,
         std::function<void(NamedWrite)> done)
      : _keeping(std::move(keeping)),
        _time(time),
        _claimant(std::move(claimant)),
        _until(time.now() + within),
        _executor(std::move(executor)),
        _done(std::move(done)) {}

  // `wanted` is the name claimed, `left` the one let go, each if there is one;
  // `take_back` undoes the write.
  void begin(milliseconds within, const Step& write, std::optional<std::string> wanted, std::optional<std::string> left, Step take_back) {
    _wanted = std::move(wanted);
    _left = std::move(left);
    _take_back = std::move(take_back);
    write(within, [self = shared_from_this()](Written wrote) {
      self->_out.written = std::move(wrote);
      if (!self->_out.written.done()) return self->_done(self->_out);
      if (!self->_wanted) return self->let_go();
      self->settle(*self->_wanted, [self](Settled got) {
        if (got.outcome == Settled::Outcome::taken) return self->undo();
        if (got.outcome == Settled::Outcome::held) return self->let_go();
        self->_out.name = NamedWrite::Name::unconfirmed;
        self->_out.why = std::move(got.why);
        self->_done(self->_out);
      });
    });
  }

 private:
  milliseconds still() const { return std::chrono::duration_cast<milliseconds>(_until - _time.now()); }
  void settle(const std::string& name, std::function<void(Settled)> then) {
    if (still().count() <= 0) return then({Settled::Outcome::unconfirmed, {}, "no time was left to settle the name"});
    _keeping.settle(name, _claimant, still(), _executor, std::move(then));
  }
  // The write stands whatever comes of this: what is not let go stays owed.
  void let_go() {
    if (!_left) return _done(_out);
    settle(*_left, [self = shared_from_this()](const Settled&) { self->_done(self->_out); });
  }
  void undo() {
    const auto lost = [](const std::shared_ptr<Naming>& self, std::string why) {
      self->_out.name = NamedWrite::Name::lost;
      self->_out.why = std::move(why);
      self->_done(self->_out);
    };
    if (still().count() <= 0) return lost(shared_from_this(), "no time was left to take the write back");
    _take_back(still(), [self = shared_from_this(), lost](Written undone) {
      if (!undone.done()) return lost(self, "the write could not be taken back: " + undone.conflict + undone.why);
      self->_out.written = {Written::Outcome::conflict, *self->_wanted, "another holds the name"};
      self->settle(*self->_wanted, [self](const Settled&) { self->let_go(); });
    });
  }

  const NameKeeping _keeping;
  const dannan::contract::TimeSource& _time;
  const Bytes _claimant;
  const dannan::contract::TimePoint _until;
  const Executor _executor;
  const std::function<void(NamedWrite)> _done;
  std::optional<std::string> _wanted;
  std::optional<std::string> _left;
  Step _take_back;
  NamedWrite _out;
};

// Goes on with a thing just written, if it is still as it was written.
template <class T, class Then>
std::function<void(Found<Named<T>>)> unchanged(T wrote, Directory::Wrote done, Then then) {
  return [wrote = std::move(wrote), done = std::move(done), then = std::move(then)](Found<Named<T>> read) {
    if (!read.finished) return done({Written::Outcome::failed, {}, std::move(read.why)});
    if (!read.value || !(read.value->entry.record == wrote)) return done({Written::Outcome::failed, {}, "it was changed again"});
    then(*read.value, done);
  };
}

// Entries read at a time.
constexpr size_t page_size = 64;

class SettlingAll : public std::enable_shared_from_this<SettlingAll> {
 public:
  SettlingAll(NameKeeping keeping, std::shared_ptr<const Directory> directory, milliseconds each, Executor executor, std::function<void(SettledAll)> done)
      : _keeping(std::move(keeping)), _directory(std::move(directory)), _each(each), _executor(std::move(executor)), _done(std::move(done)) {}

  void page(std::optional<std::string> after) {
    _directory->owed_names(after, page_size, _each, _executor, [self = shared_from_this(), after](Listed<Entry<OwedName>> list) {
      if (!list.finished) return self->stopped(std::move(list.why));
      if (!list.complete && (!list.next || list.next == after)) return self->stopped("the names owed could not be read on in the time allowed");
      self->_items = std::move(list.items);
      self->_next = list.complete ? std::nullopt : std::move(list.next);
      self->_at = 0;
      self->one();
    });
  }

 private:
  void stopped(std::string why) {
    _out.why = std::move(why);
    _done(std::move(_out));
  }
  void one() {
    if (_at == _items.size()) {
      if (_next) return page(_next);
      _out.finished = true;
      return _done(std::move(_out));
    }
    const auto& owed = _items[_at++].record;
    _keeping.settle(owed.name, owed.claimant, _each, _executor, [self = shared_from_this()](const Settled& got) {
      ++(got.outcome == Settled::Outcome::unconfirmed ? self->_out.unconfirmed : self->_out.settled);
      self->one();
    });
  }

  const NameKeeping _keeping;
  const std::shared_ptr<const Directory> _directory;
  const milliseconds _each;
  const Executor _executor;
  const std::function<void(SettledAll)> _done;
  std::vector<Entry<OwedName>> _items;
  std::optional<std::string> _next;
  size_t _at = 0;
  SettledAll _out;
};

}  // namespace

NameKeeping::NameKeeping(std::shared_ptr<const Directory> directory, NameClaims claims, const dannan::contract::TimeSource& time)
    : _directory(std::move(directory)), _claims(std::move(claims)), _time(time) {
  if (!_directory) throw std::invalid_argument("name keeping: no directory");
}

void NameKeeping::settle(const std::string& name_key, const Bytes& claimant, milliseconds within, Executor executor, std::function<void(Settled)> done) const {
  std::make_shared<Settling>(_directory, _claims, _time, name_key, claimant, within, std::move(executor), std::move(done))->begin(within);
}

void NameKeeping::create_user(const User& user, const std::optional<Token>& token, milliseconds within, Executor executor, Kept done) const {
  std::make_shared<Naming>(*this, _time, encode(OwnerName{Owner::of(user.id)}), within, executor, std::move(done))
      ->begin(
          within,
          [&](milliseconds left, Directory::Wrote wrote) {
            if (token) return _directory->create_user(user, *token, left, executor, std::move(wrote));
            _directory->create_user(user, left, executor, std::move(wrote));
          },
          owner_name_key(user.name), std::nullopt,
          [directory = _directory, user, executor](milliseconds left, Directory::Wrote wrote) {
            directory->user(user.id, left, executor, unchanged<User>(user, std::move(wrote), [directory, left, executor](const Named<User>& read, auto undone) {
                              directory->delete_user(read, left, executor, undone);
                            }));
          });
}

void NameKeeping::change_user(const Named<User>& read, const User& user, milliseconds within, Executor executor, Kept done) const {
  const auto was = owner_name_key(read.entry.record.name);
  const auto now = owner_name_key(user.name);
  const bool renamed = was != now;
  std::make_shared<Naming>(*this, _time, encode(OwnerName{Owner::of(user.id)}), within, executor, std::move(done))
      ->begin(
          within, [&](milliseconds left, Directory::Wrote wrote) { _directory->change_user(read, user, left, executor, std::move(wrote)); },
          renamed || !read.holds_name ? std::optional(now) : std::nullopt, renamed ? std::optional(was) : std::nullopt,
          [directory = _directory, before = read.entry.record, user, executor](milliseconds left, Directory::Wrote wrote) {
            directory->user(user.id, left, executor,
                            unchanged<User>(user, std::move(wrote), [directory, before, left, executor](const Named<User>& now_read, auto undone) {
                              directory->change_user(now_read, before, left, executor, undone);
                            }));
          });
}

void NameKeeping::delete_user(const Named<User>& read, milliseconds within, Executor executor, Kept done) const {
  std::make_shared<Naming>(*this, _time, encode(OwnerName{Owner::of(read.entry.record.id)}), within, executor, std::move(done))
      ->begin(within, [&](milliseconds left, Directory::Wrote wrote) { _directory->delete_user(read, left, executor, std::move(wrote)); }, std::nullopt,
              owner_name_key(read.entry.record.name), {});
}

void NameKeeping::create_repo(const Repo& repo, int64_t now_ns, milliseconds within, Executor executor, Kept done) const {
  std::make_shared<Naming>(*this, _time, encode(RepoName{repo.id}), within, executor, std::move(done))
      ->begin(
          within, [&](milliseconds left, Directory::Wrote wrote) { _directory->create_repo(repo, left, executor, std::move(wrote)); },
          repo_name_key(repo.owner, repo.name), std::nullopt,
          [directory = _directory, repo, now_ns, executor](milliseconds left, Directory::Wrote wrote) {
            directory->named_repo(repo.id, left, executor,
                                  unchanged<Repo>(repo, std::move(wrote), [directory, now_ns, left, executor](const Named<Repo>& read, auto undone) {
                                    directory->delete_repo(read, now_ns, left, executor, undone);
                                  }));
          });
}

void NameKeeping::update_repo(const Named<Repo>& read, const Repo& repo, milliseconds within, Executor executor, Kept done) const {
  const auto was = repo_name_key(read.entry.record.owner, read.entry.record.name);
  const auto now = repo_name_key(repo.owner, repo.name);
  const bool moved = was != now;
  std::make_shared<Naming>(*this, _time, encode(RepoName{repo.id}), within, executor, std::move(done))
      ->begin(
          within, [&](milliseconds left, Directory::Wrote wrote) { _directory->update_repo(read, repo, left, executor, std::move(wrote)); },
          moved || !read.holds_name ? std::optional(now) : std::nullopt, moved ? std::optional(was) : std::nullopt,
          [directory = _directory, before = read.entry.record, repo, executor](milliseconds left, Directory::Wrote wrote) {
            directory->named_repo(repo.id, left, executor,
                                  unchanged<Repo>(repo, std::move(wrote), [directory, before, left, executor](const Named<Repo>& now_read, auto undone) {
                                    directory->update_repo(now_read, before, left, executor, undone);
                                  }));
          });
}

void NameKeeping::delete_repo(const Named<Repo>& read, int64_t deleted_ns, milliseconds within, Executor executor, Kept done) const {
  std::make_shared<Naming>(*this, _time, encode(RepoName{read.entry.record.id}), within, executor, std::move(done))
      ->begin(within, [&](milliseconds left, Directory::Wrote wrote) { _directory->delete_repo(read, deleted_ns, left, executor, std::move(wrote)); },
              std::nullopt, repo_name_key(read.entry.record.owner, read.entry.record.name), {});
}

void NameKeeping::settle_all(milliseconds each, Executor executor, std::function<void(SettledAll)> done) const {
  std::make_shared<SettlingAll>(*this, _directory, each, std::move(executor), std::move(done))->page(std::nullopt);
}

}  // namespace ilmarinen::directory
