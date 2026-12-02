//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/repo/ready_check.h"

#include <map>
#include <set>
#include <stdexcept>
#include <utility>

#include "ilmarinen/git/commit.h"

namespace ilmarinen::repo {

struct ReadyCheck::State {
  struct CommitInfo {
    std::vector<git::ObjectId> parents;
    int64_t date = 0;
  };

  git::ObjectFormat format;
  const Locator* locator;
  size_t max_visits;

  // What has been read: commits' parents and dates, tags' targets; what is
  // not here, or is neither, or would not parse.
  std::map<git::ObjectId, CommitInfo> commits;
  std::map<git::ObjectId, git::ObjectId> tags;
  std::set<git::ObjectId> missing;
  std::set<git::ObjectId> loading;
  std::vector<git::ObjectId> asked;

  // got_oid's record: the client's commits (THEY_HAVE), have_obj's count,
  // the oldest have commit's date (0 with none, as git's oldest_have).
  std::set<git::ObjectId> they_have;
  size_t have_objects = 0;
  int64_t oldest = 0;

  // The wants peeled to commits once, then searched each check; a want
  // found reaching the client's stays found.
  std::vector<git::ObjectId> peeling;
  bool peeled = false;
  std::vector<git::ObjectId> candidates;
  std::set<git::ObjectId> reached;

  bool checking = false;
  std::optional<bool> result;
  size_t candidate = 0;
  std::vector<git::ObjectId> frontier;
  std::set<git::ObjectId> visited;
  size_t visits = 0;

  void load(const git::ObjectId& id) {
    if (commits.count(id) || tags.count(id) || missing.count(id) || loading.count(id)) return;
    loading.insert(id);
    asked.push_back(id);
  }

  void pump() {
    if (!checking || !loading.empty()) return;
    while (!peeled) {
      std::vector<git::ObjectId> next;
      for (const auto& id : peeling) {
        const auto found = locator->find(id);
        if (!found || missing.count(id)) continue;
        if (found->type == git::ObjectType::commit) {
          candidates.push_back(id);
        } else if (found->type == git::ObjectType::tag) {
          const auto target = tags.find(id);
          if (target != tags.end()) {
            next.push_back(target->second);
          } else {
            load(id);
            next.push_back(id);
          }
        }
        // A tree or blob says nothing of ancestry: it does not hold the answer back.
      }
      peeling = std::move(next);
      if (!loading.empty()) return;
      peeled = peeling.empty();
    }
    reach();
  }

  // can_all_from_reach_with_flag: each wanted commit, one at a time, its
  // ancestry searched for one of the client's commits, not past commits older
  // than the oldest have.
  void reach() {
    while (candidate < candidates.size()) {
      const auto& want = candidates[candidate];
      if (frontier.empty()) {
        if (they_have.count(want) || reached.count(want)) {
          ++candidate;
          continue;
        }
        frontier = {want};
        visited = {want};
      }
      bool owed = false;
      for (const auto& id : frontier) {
        if (!commits.count(id) && !missing.count(id)) {
          load(id);
          owed = true;
        }
      }
      if (owed) return;
      std::vector<git::ObjectId> next;
      bool found = false;
      for (const auto& id : frontier) {
        const auto commit = commits.find(id);
        if (commit == commits.end()) continue;
        if (id != want && commit->second.date < oldest) continue;
        for (const auto& parent : commit->second.parents) {
          if (they_have.count(parent)) found = true;
          if (visited.insert(parent).second) next.push_back(parent);
        }
      }
      if (found) {
        reached.insert(want);
        frontier.clear();
        ++candidate;
        continue;
      }
      visits += next.size();
      if (next.empty() || visits > max_visits) return finish(false);
      frontier = std::move(next);
    }
    finish(true);
  }

  void finish(bool ready) {
    result = ready;
    checking = false;
    frontier.clear();
    visited.clear();
  }
};

ReadyCheck::ReadyCheck(git::ObjectFormat format, const Locator& locator, std::vector<git::ObjectId> wants, size_t max_visits)
    : _state(std::make_unique<State>()) {
  _state->format = format;
  _state->locator = &locator;
  _state->max_visits = max_visits;
  _state->peeling = std::move(wants);
}

ReadyCheck::~ReadyCheck() = default;

void ReadyCheck::read(const std::vector<git::ObjectId>& haves) {
  for (const auto& id : haves) {
    const auto found = _state->locator->find(id);
    if (found && found->type == git::ObjectType::commit) _state->load(id);
  }
}

std::vector<git::ObjectId> ReadyCheck::requests() { return std::exchange(_state->asked, {}); }

void ReadyCheck::supply(const git::ObjectId& id, std::optional<Looked> looked) {
  State& s = *_state;
  if (!s.loading.erase(id)) throw std::logic_error("ready check: an answer for " + id.hex() + " not asked for");
  if (!looked) {
    s.missing.insert(id);
  } else {
    try {
      if (looked->type == git::ObjectType::commit) {
        const auto commit = git::parse_commit(s.format, looked->content);
        s.commits[id] = State::CommitInfo{commit.parents, git::committer_date(commit)};
      } else if (looked->type == git::ObjectType::tag) {
        s.tags.emplace(id, git::parse_tag(s.format, looked->content).object);
      } else {
        s.missing.insert(id);
      }
    } catch (const git::MalformedObject&) {
      s.missing.insert(id);
    }
  }
  s.pump();
}

bool ReadyCheck::idle() const noexcept { return _state->loading.empty(); }

bool ReadyCheck::got(const git::ObjectId& id) {
  State& s = *_state;
  const auto found = s.locator->find(id);
  if (found && found->type == git::ObjectType::commit && !s.missing.count(id)) {
    const auto commit = s.commits.find(id);
    if (commit == s.commits.end()) throw std::logic_error("ready check: the have " + id.hex() + " is not read");
    const bool knew = !s.they_have.insert(id).second;
    if (s.oldest == 0 || commit->second.date < s.oldest) s.oldest = commit->second.date;
    for (const auto& parent : commit->second.parents) s.they_have.insert(parent);
    if (knew) return false;
  }
  ++s.have_objects;
  return true;
}

bool ReadyCheck::any() const noexcept { return _state->have_objects > 0; }

void ReadyCheck::check() {
  State& s = *_state;
  if (s.result == true) return;
  s.result.reset();
  if (s.have_objects == 0) {
    s.result = false;
    return;
  }
  s.checking = true;
  s.candidate = 0;
  s.visits = 0;
  s.frontier.clear();
  s.pump();
}

std::optional<bool> ReadyCheck::answer() const noexcept { return _state->result; }

}  // namespace ilmarinen::repo
