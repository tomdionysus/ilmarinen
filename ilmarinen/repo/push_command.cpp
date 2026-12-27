//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/repo/push_command.h"

#include <cstdint>
#include <map>
#include <queue>
#include <set>
#include <span>
#include <stdexcept>
#include <utility>

#include "ilmarinen/git/commit.h"
#include "ilmarinen/protocol/receive_pack.h"
#include "ilmarinen/protocol/response.h"
#include "ilmarinen/repo/shard.h"

namespace ilmarinen::repo {

namespace {

// One commit carries a push's every command and its pack.
static_assert(protocol::PushLimits{}.max_commands + 1 <= operations_max, "a push at receive-pack's bound must fit one repository commit");

constexpr uint8_t parent1 = 1;  // reachable from the old tip
constexpr uint8_t parent2 = 2;  // reachable from the new tip
constexpr uint8_t stale = 4;    // below a commit reachable from both

bool starts_with(const std::string& s, std::string_view prefix) { return s.compare(0, prefix.size(), prefix) == 0; }

}  // namespace

struct PushCommand::State {
  // A commit as the ancestry needs it: none read yet, or not a commit, or
  // not held.
  struct Read {
    bool commit = false;
    int64_t date = 0;
    std::vector<git::ObjectId> parents;
  };

  // git's in_merge_bases(old, new) as paint_down_to_common: commits in a
  // queue by date, newest first, then by the order they were queued.
  struct Paint {
    size_t command = 0;
    git::ObjectId old_tip = git::ObjectId::null(git::ObjectFormat::sha1);
    git::ObjectId new_tip = git::ObjectId::null(git::ObjectFormat::sha1);
    bool started = false;
    std::map<git::ObjectId, uint8_t> flags;
    struct Queued {
      int64_t date;
      uint64_t order;
      git::ObjectId id;
      bool operator<(const Queued& other) const { return date != other.date ? date < other.date : order > other.order; }
    };
    std::priority_queue<Queued> queue;
    std::map<git::ObjectId, size_t> in_queue;
    uint64_t order = 0;
    size_t nonstale = 0;
    // A parent on the way was not held.
    bool cut_short = false;
    bool finished = false;
  };

  git::ObjectFormat format;
  RepoId repo;
  std::string head;
  protocol::PushRequest request;
  std::optional<std::string> unpack_error;
  std::optional<AddPack> pack;
  bool may_force;
  const Presence& present;
  PushCommandLimits limits;
  std::string lost;

  // Per command: its refusal, if any, before the commit.
  std::vector<std::optional<std::string>> errors;
  std::vector<Paint> paints;

  std::map<git::ObjectId, std::optional<Read>> reads;  // asked or read
  std::set<git::ObjectId> asked;
  std::vector<git::ObjectId> to_ask;
  size_t visits = 0;

  State(git::ObjectFormat f, RepoId r, std::string h, protocol::PushRequest q, std::optional<std::string> u, std::optional<AddPack> p, bool force,
        const Presence& pr, PushCommandLimits l, std::string lost_)
      : format(f),
        repo(r),
        head(std::move(h)),
        request(std::move(q)),
        unpack_error(std::move(u)),
        pack(std::move(p)),
        may_force(force),
        present(pr),
        limits(l),
        lost(std::move(lost_)),
        errors(request.commands.size()) {}

  // Whether `id` has been read; asks for it if not yet asked.
  const Read* need(const git::ObjectId& id) {
    const auto found = reads.find(id);
    if (found != reads.end()) return found->second ? &*found->second : nullptr;
    if (asked.insert(id).second) to_ask.push_back(id);
    return nullptr;
  }
  bool known(const git::ObjectId& id) const {
    const auto found = reads.find(id);
    return found != reads.end() && found->second;
  }

  // A refusal for want of an object: git's words, or `ours` and the lost packs
  // while there are any.
  std::string wanting(const char* gits, const char* ours) const { return lost.empty() ? std::string(gits) : std::string(ours) + ": " + lost; }

  void check_commands() {
    for (size_t i = 0; i < request.commands.size(); ++i) {
      const auto& c = request.commands[i];
      if (unpack_error) {
        errors[i] = push_reason::unpacker_error;
        continue;
      }
      if (starts_with(c.ref, "refs/ilmarinen/")) {
        errors[i] = push_reason::reserved;
        continue;
      }
      // Refused here, as git refuses a command, before the commit would.
      if (!valid_ref(c.ref)) {
        errors[i] = push_reason::ref_too_long;
        continue;
      }
      if (!c.is_delete() && !present(c.new_id)) {
        errors[i] = wanting(push_reason::missing_objects, push_reason::missing_objects);
        continue;
      }
      if (c.is_delete() && c.ref == head) {
        errors[i] = push_reason::delete_current;
        continue;
      }
      if (!may_force && !c.is_create() && !c.is_delete() && starts_with(c.ref, "refs/heads/")) {
        Paint paint;
        paint.command = i;
        paint.old_tip = c.old_id;
        paint.new_tip = c.new_id;
        paints.push_back(std::move(paint));
      }
    }
  }

  // git's `p->object.flags |= flags; prio_queue_put(p)`. `nonstale` counts
  // the queue's entries whose commit is not stale, as queue_has_nonstale
  // reads them.
  void queue(Paint& paint, const git::ObjectId& id, const Read& read, uint8_t flags) {
    auto& f = paint.flags[id];
    auto& entries = paint.in_queue[id];
    if (!(f & stale) && (flags & stale)) paint.nonstale -= entries;
    f |= flags;
    ++entries;
    if (!(f & stale)) ++paint.nonstale;
    paint.queue.push({read.date, paint.order++, id});
  }

  void end(Paint& paint, std::optional<std::string> error) {
    paint.finished = true;
    if (error) errors[paint.command] = std::move(error);
  }

  // Runs the paint as far as the reads allow.
  void advance(Paint& paint) {
    if (paint.finished) return;
    if (!paint.started) {
      const auto* old_read = need(paint.old_tip);
      const auto* new_read = need(paint.new_tip);
      const bool old_done = reads.count(paint.old_tip) != 0;
      const bool new_done = reads.count(paint.new_tip) != 0;
      if (!old_done || !new_done) return;
      if (!old_read || !new_read) return end(paint, wanting(push_reason::bad_ref, push_reason::history_not_held));
      if (!old_read->commit || !new_read->commit) return end(paint, push_reason::bad_ref);
      if (paint.old_tip == paint.new_tip) return end(paint, std::nullopt);
      paint.started = true;
      queue(paint, paint.old_tip, *old_read, parent1);
      queue(paint, paint.new_tip, *new_read, parent2);
    }
    while (paint.nonstale > 0) {
      if ((paint.flags[paint.old_tip] & parent2) != 0) return end(paint, std::nullopt);
      // The top's parents must be read before it is taken.
      const auto top = paint.queue.top();
      const auto& read = *reads.at(top.id);
      bool waiting = false;
      for (const auto& p : read.parents) {
        if (reads.count(p)) continue;
        if (visits >= limits.max_visits) return end(paint, push_reason::past_bound);
        need(p);
        waiting = true;
      }
      if (waiting) return;
      paint.queue.pop();
      --paint.in_queue[top.id];
      auto flags = static_cast<uint8_t>(paint.flags[top.id] & (parent1 | parent2 | stale));
      if (!(flags & stale)) --paint.nonstale;
      // A commit both reach: its parents are stale, as a found merge
      // base's are.
      if ((flags & (parent1 | parent2)) == (parent1 | parent2)) flags |= stale;
      for (const auto& p : read.parents) {
        const auto& parent = reads.at(p);
        // A parent the repository lacks: history cut short, which cannot
        // show the old tip below the new one.
        if (!parent) paint.cut_short = true;
        if (!parent || !parent->commit) continue;
        if ((paint.flags[p] & flags) == flags) continue;
        queue(paint, p, *parent, flags);
      }
    }
    if ((paint.flags[paint.old_tip] & parent2) != 0) return end(paint, std::nullopt);
    end(paint, paint.cut_short ? wanting(push_reason::non_fast_forward, push_reason::history_not_held) : std::string(push_reason::non_fast_forward));
  }

  void advance_all() {
    for (auto& paint : paints) advance(paint);
  }

  bool idle() const {
    if (!to_ask.empty()) return false;
    for (const auto& paint : paints)
      if (!paint.finished) return false;
    return true;
  }
};

PushCommand::PushCommand(git::ObjectFormat format, RepoId repo, std::string head, protocol::PushRequest request, std::optional<std::string> unpack_error,
                         std::optional<AddPack> pack, bool may_force, const Presence& present, PushCommandLimits limits, std::string lost)
    : _state(std::make_unique<State>(format, repo, std::move(head), std::move(request), std::move(unpack_error), std::move(pack), may_force, present, limits,
                                     std::move(lost))) {
  _state->check_commands();
  _state->advance_all();
}

PushCommand::~PushCommand() = default;

std::vector<git::ObjectId> PushCommand::requests() { return std::exchange(_state->to_ask, {}); }

void PushCommand::supply(const git::ObjectId& id, std::optional<Looked> looked) {
  auto& s = *_state;
  if (!s.asked.count(id) || s.reads.count(id)) throw std::logic_error("push command: an object not asked for");
  std::optional<State::Read> read;
  if (looked) {
    State::Read r;
    if (looked->type == git::ObjectType::commit) {
      const auto commit = git::parse_commit(s.format, looked->content);
      r.commit = true;
      r.date = git::committer_date(commit);
      r.parents = commit.parents;
    }
    read = std::move(r);
  }
  ++s.visits;
  s.reads.emplace(id, std::move(read));
  // Once nothing is owed, every paint goes as far as it can.
  bool owed = false;
  for (const auto& asked : s.asked)
    if (!s.reads.count(asked)) owed = true;
  if (!owed) s.advance_all();
}

bool PushCommand::idle() const noexcept { return _state->idle(); }

bool PushCommand::atomic() const noexcept { return _state->request.uses("atomic"); }

std::vector<Operation> PushCommand::operations() const {
  const auto& s = *_state;
  if (!s.idle()) throw std::logic_error("push command: operations before the checks are done");
  std::vector<Operation> ops;
  bool any_error = false;
  for (const auto& e : s.errors) any_error = any_error || e.has_value();
  if (atomic() && any_error) return ops;
  for (size_t i = 0; i < s.request.commands.size(); ++i) {
    if (s.errors[i]) continue;
    const auto& c = s.request.commands[i];
    ops.push_back(UpdateRef{s.repo, c.ref, c.old_id, c.new_id, false});
  }
  if (ops.empty()) return ops;
  if (s.pack) ops.insert(ops.begin(), *s.pack);
  return ops;
}

std::string PushCommand::report(const std::optional<Committed>& committed) const {
  const auto& s = *_state;
  if (!s.idle()) throw std::logic_error("push command: a report before the checks are done");
  const bool v2 = s.request.uses("report-status-v2");
  if (!v2 && !s.request.uses("report-status")) return "";

  std::vector<std::optional<std::string>> errors = s.errors;
  bool any_error = false;
  for (const auto& e : errors) any_error = any_error || e.has_value();
  const bool is_atomic = atomic();
  if (is_atomic && any_error) {
    for (auto& e : errors)
      if (!e) e = push_reason::atomic_failure;
  } else {
    // The commands in the commit, in order, after the pack when it led.
    const size_t first = s.pack ? 1 : 0;
    size_t op = first;
    for (size_t i = 0; i < errors.size(); ++i) {
      if (errors[i]) continue;
      const size_t index = op++;
      if (!committed) {
        errors[i] = push_reason::failed_update;
        continue;
      }
      if (committed->result == Committed::Result::failed) {
        errors[i] = push_reason::unconfirmed;
        continue;
      }
      const bool reached = index < committed->outcomes.size();
      const auto outcome = reached ? committed->outcomes[index] : Outcome::stale;
      if (outcome != Outcome::done) {
        errors[i] = push_reason::failed_update;
      } else if (committed->result == Committed::Result::refused) {
        errors[i] = is_atomic ? push_reason::atomic_failed : push_reason::failed_update;
      }
    }
  }

  std::vector<protocol::RefResult> results;
  for (size_t i = 0; i < errors.size(); ++i) {
    protocol::RefResult r;
    r.ref = s.request.commands[i].ref;
    r.error = errors[i];
    results.push_back(std::move(r));
  }
  const auto inner = protocol::encode_report_status(s.unpack_error, results, v2);
  if (!s.request.uses("side-band-64k")) return inner;
  return protocol::encode_sideband(protocol::Band::data, std::span(reinterpret_cast<const uint8_t*>(inner.data()), inner.size())) + protocol::encode_flush();
}

}  // namespace ilmarinen::repo
