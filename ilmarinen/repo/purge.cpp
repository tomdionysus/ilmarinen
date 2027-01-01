//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/repo/purge.h"

#include <algorithm>
#include <boost/asio/post.hpp>
#include <stdexcept>
#include <utility>
#include <vector>

namespace ilmarinen::repo {
namespace {

// Where a listing goes on from after a page begun at `from`: none when it
// would not move on, so that no listing is walked for ever.
template <class Page>
std::optional<std::string> onward(const Page& page, const std::optional<std::string>& from) {
  if (!page.next || (from && *page.next <= *from)) return std::nullopt;
  return page.next;
}

bool all(const Committed& committed, Outcome outcome) {
  return !committed.outcomes.empty() && std::all_of(committed.outcomes.begin(), committed.outcomes.end(), [&](Outcome each) { return each == outcome; });
}

// What a refusal said, or why a commit failed.
std::string told(const Committed& committed) {
  if (all(committed, Outcome::exists)) return "the repository is not deleted in its shard";
  return committed.why;
}

constexpr const char* no_way_on = "a listing stopped with no way on";

}  // namespace

Purge::Purge(std::shared_ptr<const directory::Directory> directory, std::shared_ptr<const Repositories> repositories, const dannan::contract::WallClock& wall,
             boost::asio::any_io_executor executor, dannan::status::ScopedLogger log, After after, PurgeOptions options)
    : _directory(std::move(directory)),
      _repositories(std::move(repositories)),
      _wall(wall),
      _strand(std::move(executor)),
      _log(std::move(log)),
      _later(std::move(after)),
      _options(options) {
  if (_options.step <= std::chrono::milliseconds::zero()) throw std::invalid_argument("purge: a step's deadline must be positive");
  if (_options.page == 0 || _options.page > operations_max) throw std::invalid_argument("purge: a page must be 1 to " + std::to_string(operations_max));
  if (_options.waiting == 0) throw std::invalid_argument("purge: at least one repository must be able to wait");
  if (_options.tries == 0) throw std::invalid_argument("purge: no tries");
  if (_options.first <= std::chrono::milliseconds::zero() || _options.daily <= std::chrono::milliseconds::zero())
    throw std::invalid_argument("purge: a wait that is not positive");
}

void Purge::start() {
  arrive([this] {
    _started = true;
    read_all();
  });
}

void Purge::ask(const RepoId& repo) {
  arrive([this, repo] {
    if (_short) read_all();
    if (_queued.contains(repo)) return;
    if (_order.size() >= _options.waiting) {
      _log.info("more deleted repositories than may wait: every one marked is purged in its turn");
      _all = true;
      return;
    }
    _order.push_back(repo);
    _queued.insert(repo);
  });
}

void Purge::arrive(std::function<void()> take) {
  ++_arriving;
  boost::asio::post(_strand, [self = shared_from_this(), take = std::move(take)] {
    const bool ran = self->_barrier.run([&] {
      const bool resting = !self->_running;
      self->_running = true;
      --self->_arriving;
      take();
      if (resting) self->next();
    });
    if (!ran) --self->_arriving;
  });
}

void Purge::next() {
  if (!_order.empty()) {
    const auto repo = _order.front();
    _order.pop_front();
    _queued.erase(repo);
    return purge(repo);
  }
  if (!_page.empty()) {
    const auto repo = _page.front();
    _page.pop_front();
    return purge(repo);
  }
  if (!_reading && _all) {
    _all = false;
    _reading = true;
    _after.reset();
  }
  if (_reading) return read_markers();
  rest();
  _running = false;
}

void Purge::read_all() {
  _short = false;
  _all = true;
}

// Nothing is left to do now: what is looked at again later is settled here,
// with one timer at most for each reason.
void Purge::rest() {
  if (_started && !_daily_armed) {
    _daily_armed = true;
    wait(_options.daily, [this] {
      _daily_armed = false;
      read_all();
    });
  }
  if (!_short) {
    _fell_short = 0;
    return;
  }
  if (_retry_armed) return;
  if (_fell_short < _options.tries) ++_fell_short;
  if (_fell_short >= _options.tries)
    return _log.warn("deleted repositories could not all be purged in " + std::to_string(_fell_short) +
                     " readings: they are looked at again at the next deletion and once a day");
  const auto delay = _options.first * (int64_t{1} << std::min<size_t>(_fell_short - 1, 20));
  _log.info("looking at every deleted repository again in " + std::to_string(delay.count()) + " ms");
  _retry_armed = true;
  wait(delay, [this] {
    _retry_armed = false;
    // A deletion meanwhile had them all read, and none fell short.
    if (_short) read_all();
  });
}

void Purge::wait(std::chrono::milliseconds delay, std::function<void()> take) {
  _later(delay, [weak = weak_from_this(), take = std::move(take)] {
    if (const auto self = weak.lock()) self->arrive(take);
  });
}

void Purge::read_markers() {
  const auto after = _after ? RepoId::parse(*_after) : std::nullopt;
  _directory->deleted_repos(after, _options.page, _options.step, _strand,
                            [self = shared_from_this()](directory::Listed<directory::Entry<directory::DeletedRepo>> page) {
                              self->go_on([&] {
                                if (!page.finished) {
                                  self->_reading = false;
                                  self->fell_short("reading the repositories marked deleted", page.why);
                                  return self->next();
                                }
                                for (const auto& marker : page.items) self->_page.push_back(marker.record.id);
                                if (page.complete) {
                                  self->_reading = false;
                                  return self->next();
                                }
                                auto after_this = onward(page, self->_after);
                                if (!after_this || !RepoId::parse(*after_this)) {
                                  self->_reading = false;
                                  self->fell_short("reading the repositories marked deleted", no_way_on);
                                }
                                self->_after = std::move(after_this);
                                self->next();
                              });
                            });
}

void Purge::purge(const RepoId& repo) {
  auto one = std::make_shared<One>();
  one->repo = repo;
  _directory->deleted_repo(repo, _options.step, _strand, [self = shared_from_this(), one](directory::Found<directory::Entry<directory::DeletedRepo>> marker) {
    self->go_on([&] {
      if (!marker.finished) return self->give_up(one, marker.why);
      if (!marker.value) return self->next();
      one->marker = std::move(marker.value);
      self->converge(one);
    });
  });
}

// What the peers hold of it is taken first: a commit made on another node may
// not be here yet. Without it the rest still goes, and the purge is owed.
void Purge::converge(Work one) {
  _repositories->converge(one->repo, _options.step, _strand, [self = shared_from_this(), one](Found<bool> taken) {
    self->go_on([&] {
      if (!taken.finished) {
        one->short_of = true;
        self->fell_short("purging the repository " + to_string(one->repo), taken.why);
      }
      self->record(one);
    });
  });
}

// The directory's record, if a split brought it back beside the marker.
void Purge::record(Work one) {
  _directory->named_repo_ignoring_marker(
      one->repo, _options.step, _strand, [self = shared_from_this(), one](directory::Found<directory::Named<directory::Repo>> read) {
        self->go_on([&] {
          if (!read.finished) return self->give_up(one, read.why);
          if (!read.value) return self->meta(one);
          one->found = true;
          self->_directory->delete_repo(*read.value, one->marker->record.deleted_ns, self->_options.step, self->_strand,
                                        [self, one](directory::Written written) {
                                          self->go_on([&] {
                                            if (!written.done())
                                              return self->give_up(one, written.why.empty() ? "its record changed as it was read" : written.why);
                                            self->meta(one);
                                          });
                                        });
        });
      });
}

void Purge::meta(Work one) {
  _repositories->commit({DeleteRepo{one->repo}}, true, _options.step, _strand, [self = shared_from_this(), one](Committed committed) {
    self->go_on([&] {
      if (committed.done())
        one->found = true;
      else if (committed.result != Committed::Result::refused || !all(committed, Outcome::missing))
        return self->give_up(one, told(committed));
      self->entries(one, std::nullopt);
    });
  });
}

void Purge::entries(Work one, std::optional<std::string> from) {
  _repositories->live_keys(
      one->repo, from, _options.page, std::nullopt, _options.step, _strand, [self = shared_from_this(), one, from](Listing<std::string> page) {
        self->go_on([&] {
          if (!page.finished) return self->give_up(one, page.why);
          auto on = [self, one, complete = page.complete, then = onward(page, from)] {
            if (complete) return self->accesses(one, std::nullopt);
            if (!then) return self->give_up(one, no_way_on);
            self->entries(one, then);
          };
          if (page.items.empty()) return on();
          one->found = true;
          self->_repositories->commit({PurgeKeys{one->repo, std::move(page.items)}}, true, self->_options.step, self->_strand,
                                      [self, one, on = std::move(on)](Committed committed) {
                                        self->go_on([&] {
                                          // Refused with nothing amiss, there was nothing to write:
                                          // another node purged them since.
                                          if (!committed.done() && (committed.result != Committed::Result::refused || !all(committed, Outcome::done)))
                                            return self->give_up(one, told(committed));
                                          on();
                                        });
                                      });
        });
      });
}

void Purge::accesses(Work one, std::optional<std::string> from) {
  const auto after = from ? directory::UserId::parse(*from) : std::nullopt;
  if (from && !after) return give_up(one, no_way_on);
  _directory->accesses(one->repo, after, _options.page, _options.step, _strand,
                       [self = shared_from_this(), one, from](directory::Listed<std::pair<directory::UserId, directory::Access>> page) {
                         self->go_on([&] {
                           if (!page.finished) return self->give_up(one, page.why);
                           auto on = [self, one, complete = page.complete, then = onward(page, from)] {
                             if (complete) return self->forget(one);
                             if (!then) return self->give_up(one, no_way_on);
                             self->accesses(one, then);
                           };
                           if (page.items.empty()) return on();
                           one->found = true;
                           std::vector<directory::UserId> users;
                           for (const auto& [user, access] : page.items) users.push_back(user);
                           self->_directory->remove_accesses(one->repo, users, self->_options.step, self->_strand,
                                                             [self, one, on = std::move(on)](directory::Written written) {
                                                               self->go_on([&] {
                                                                 if (!written.done()) return self->give_up(one, written.why);
                                                                 on();
                                                               });
                                                             });
                         });
                       });
}

void Purge::forget(Work one) {
  const auto age_ns = static_cast<int64_t>(_wall.unix_ms()) * 1000000 - one->marker->record.deleted_ns;
  if (one->found || one->short_of || age_ns <= deletion_window_ns) {
    if (one->found) _log.info("purged the deleted repository " + to_string(one->repo));
    return next();
  }
  _directory->forget_deleted_repo(*one->marker, _options.step, _strand, [self = shared_from_this(), one](directory::Written written) {
    self->go_on([&] {
      // A conflict is another node's doing: it is forgotten, or marked anew.
      if (written.outcome == directory::Written::Outcome::failed) return self->give_up(one, written.why);
      self->next();
    });
  });
}

void Purge::fell_short(const std::string& what, const std::string& why) {
  _short = true;
  _log.warn(what + ": " + why + "; every deleted repository is looked at again");
}

void Purge::give_up(const Work& one, const std::string& why) {
  fell_short("purging the repository " + to_string(one->repo), why);
  next();
}

}  // namespace ilmarinen::repo
