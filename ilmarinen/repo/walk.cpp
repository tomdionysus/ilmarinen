//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/repo/walk.h"

#include <cstring>
#include <limits>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>

#include "ilmarinen/git/commit.h"
#include "ilmarinen/git/tree.h"
#include "ilmarinen/repo/reach_view.h"

namespace ilmarinen::repo {
namespace {

using git::ObjectId;
using git::ObjectType;

// git's SLOP (revision.c): commits walked past the point where every commit
// left is uninteresting, for the ones a skewed clock hides.
constexpr int slop_commits = 5;

struct IdHash {
  size_t operator()(const ObjectId& id) const noexcept {
    uint64_t h;
    std::memcpy(&h, id.raw().data(), sizeof h);
    return static_cast<size_t>(h);
  }
};

}  // namespace

struct Walk::State {
  enum class Load : uint8_t { none, asked, loaded, missing };
  // In order: the wants' (and given haves') tips; the shallow answer; waiting
  // for haves to come later; their tips; the queue started; the commits.
  enum class Phase : uint8_t { tips, shallow, waiting, have_tips, queue, commits, edges, traverse, done };
  // What a tip is: wanted, had, or a deepen-not's, whose history is cut.
  enum class Tip : uint8_t { want, have, cut };
  enum class Step : uint8_t { start, depth, exclude, select, finish, parents };

  struct Node {
    Load load = Load::none;
    ObjectType type = ObjectType::blob;
    uint64_t size = 0;
    bool want = false;
    bool have = false;
    bool common = false;
    bool uninteresting = false;
    bool queued = false;
    bool seen = false;
    // A tree marked uninteresting with its contents (edges).
    bool marked = false;
    // A commit's or tag's content that would not parse.
    bool malformed = false;
    // Shallow fetches: one of the client's shallow commits; a commit the
    // new history keeps with its parents (git's NOT_SHALLOW); one a
    // deepen-not reaches; one a deepen-since or -not keeps; one whose
    // parents are cut. `level` is its depth from the wants, 0 unreached.
    bool client_shallow = false;
    bool not_shallow = false;
    bool excluded = false;
    bool included = false;
    bool grafted = false;
    uint64_t level = 0;
    // A commit: its tree, parents and date. A tag: `tree` is its target.
    ObjectId tree = ObjectId::null(git::ObjectFormat::sha1);
    std::vector<ObjectId> parents;
    int64_t date = 0;
    // A tree's content, until it is expanded.
    std::vector<uint8_t> content;
  };

  // A commit in the walk's queue: newest first, then first queued.
  struct Queued {
    int64_t date;
    uint64_t order;
    ObjectId id;
    bool operator<(const Queued& other) const noexcept {
      if (date != other.date) return date > other.date;
      return order < other.order;
    }
  };

  struct Item {
    ObjectId id;
    ObjectType expected;
    uint64_t depth;
    bool provided;
    bool list = false;
    bool expand = false;
  };

  git::ObjectFormat format;
  WalkLimits limits;
  std::shared_ptr<const ReachView> graph;
  Phase phase = Phase::tips;
  // False for a walk whose haves come later, until they do.
  bool haves_given = true;
  std::unordered_map<ObjectId, Node, IdHash> nodes;
  std::vector<ObjectId> asked;
  size_t owed = 0;

  // The filter, folded: what every filter of a combine allows.
  bool blob_none = false;
  std::optional<uint64_t> blob_limit;
  std::optional<uint64_t> tree_limit;
  std::optional<ObjectType> only_type;
  bool no_type = false;  // two object:type filters of different types

  // Tips still to resolve, with what they are.
  std::vector<std::pair<ObjectId, Tip>> tips;
  std::vector<ObjectId> tip_tags;
  std::vector<Item> tip_roots;
  std::vector<ObjectId> have_trees;
  std::vector<ObjectId> want_commits;
  std::vector<ObjectId> have_commits;
  std::vector<ObjectId> cut_commits;

  Deepen deepen;
  Step step = Step::start;
  std::vector<ObjectId> client_shallows;
  std::vector<ObjectId> frontier;
  uint64_t frontier_level = 1;
  uint64_t depth_limit = 0;
  std::vector<ObjectId> selected;
  std::vector<ObjectId> candidates;
  std::vector<ObjectId> unshallow_parents;

  std::set<Queued> queue;
  uint64_t queued = 0;
  std::optional<ObjectId> current;
  int slop = slop_commits;
  int64_t last_date = std::numeric_limits<int64_t>::max();
  std::vector<ObjectId> popped;
  // The commits sent, listed or not as the filter says: their trees are walked.
  std::vector<ObjectId> sent;

  std::vector<ObjectId> edges;
  std::vector<Item> level;
  bool level_asked = false;

  std::vector<Listed> commits_out;
  std::vector<Listed> tags_out;
  std::vector<Listed> objects_out;
  std::vector<Listed> listed;
  std::vector<ObjectId> common;
  std::vector<ObjectId> shallow_out;
  std::vector<ObjectId> unshallow_out;

  Node& node(const ObjectId& id) {
    auto found = nodes.find(id);
    if (found != nodes.end()) return found->second;
    if (nodes.size() >= limits.max_objects) throw WalkError("walk: more than " + std::to_string(limits.max_objects) + " objects");
    return nodes.emplace(id, Node{}).first->second;
  }

  // Asks for an object unless it is asked for or known already, or the
  // commit-graph answers it.
  void ask(const ObjectId& id) {
    Node& n = node(id);
    if (n.load != Load::none) return;
    if (from_graph(id, n)) return;
    n.load = Load::asked;
    asked.push_back(id);
    ++owed;
  }

  // A commit the graph holds whole: every parent in it, its time not
  // clamped (the builder holds a negative committer date as 0).
  bool from_graph(const ObjectId& id, Node& n) const {
    if (!graph) return false;
    const auto at = graph->position(id);
    if (!at) return false;
    const auto number = graph->commit_at(*at);
    if (!number) return false;
    const ReachCommit& commit = graph->commits()[*number];
    if (commit.time == 0 || commit.time > static_cast<uint64_t>(std::numeric_limits<int64_t>::max())) return false;
    std::vector<ObjectId> parents;
    parents.reserve(commit.parents.size());
    for (const uint32_t parent : commit.parents) {
      if (parent == reach_outside) return false;
      parents.push_back(graph->object(graph->commits()[parent].position).id);
    }
    n.load = Load::loaded;
    n.type = ObjectType::commit;
    n.size = graph->object(*at).size;
    n.tree = graph->object(commit.tree).id;
    n.parents = std::move(parents);
    n.date = static_cast<int64_t>(commit.time);
    return true;
  }

  bool loaded_as(const Node& n, ObjectType type) const { return n.load == Load::loaded && n.type == type && !n.malformed; }

  bool allowed(ObjectType type, uint64_t depth) const {
    if (no_type || (only_type && *only_type != type)) return false;
    if (type == ObjectType::blob) {
      if (blob_none) return false;
      if (tree_limit && depth >= *tree_limit) return false;
    }
    if (type == ObjectType::tree && tree_limit && depth >= *tree_limit) return false;
    return true;
  }

  bool expands(uint64_t depth) const { return allowed(ObjectType::tree, depth + 1) || allowed(ObjectType::blob, depth + 1); }

  void advance() {
    while (owed == 0 && phase != Phase::done && phase != Phase::waiting) {
      switch (phase) {
        case Phase::tips:
        case Phase::have_tips:
          resolve_tips();
          break;
        case Phase::shallow:
          shallow_step();
          break;
        case Phase::queue:
          start_queue();
          break;
        case Phase::waiting:
          break;
        case Phase::commits:
          walk_commits();
          break;
        case Phase::edges:
          mark_edges();
          break;
        case Phase::traverse:
          traverse();
          break;
        case Phase::done:
          break;
      }
    }
  }

  // The wants, haves and deepen-not tips, tags peeled to what they tag.
  void resolve_tips() {
    std::vector<std::pair<ObjectId, Tip>> next;
    for (const auto& [id, kind] : tips) {
      const bool wanted = kind == Tip::want;
      Node& n = node(id);
      if (n.load == Load::missing) {
        if (wanted) throw WalkError("walk: no object " + id.hex() + (n.want ? ", which is wanted" : ", which a wanted tag tags"));
        continue;
      }
      if (kind == Tip::have) {
        if (n.have && !n.common) {
          n.common = true;
          common.push_back(id);
        }
        n.uninteresting = true;
      }
      switch (n.type) {
        case ObjectType::commit:
          if (n.malformed) {
            if (wanted) throw WalkError("walk: commit " + id.hex() + " does not parse");
            break;
          }
          (kind == Tip::want ? want_commits : kind == Tip::have ? have_commits : cut_commits).push_back(id);
          break;
        case ObjectType::tree:
          if (wanted)
            tip_roots.push_back({id, ObjectType::tree, 0, n.want});
          else if (kind == Tip::have)
            have_trees.push_back(id);
          break;
        case ObjectType::blob:
          if (wanted) tip_roots.push_back({id, ObjectType::blob, 0, n.want});
          break;
        case ObjectType::tag:
          if (n.malformed) {
            if (wanted) throw WalkError("walk: tag " + id.hex() + " does not parse");
            break;
          }
          if (wanted && n.want) tip_tags.push_back(id);
          next.emplace_back(n.tree, kind);
          ask(n.tree);
          break;
      }
    }
    tips = std::move(next);
    if (!tips.empty()) return;
    phase = phase == Phase::have_tips ? Phase::queue : Phase::shallow;
  }

  // A shallow fetch's new history, as git's upload-pack finds it before
  // its walk; a fetch that is not shallow passes through to the queue.
  void shallow_step() {
    switch (step) {
      case Step::start:
        return shallow_start();
      case Step::depth:
        return depth_level();
      case Step::exclude:
        return exclude_level();
      case Step::select:
        return select_level();
      case Step::finish:
        return shallow_finish();
      case Step::parents:
        return shallow_parents();
    }
  }

  // git's process_shallow: one not here is passed over, one not a commit refused.
  void shallow_start() {
    for (const auto& id : deepen.shallows) {
      Node& n = node(id);
      if (n.load == Load::missing) continue;
      if (!loaded_as(n, ObjectType::commit)) throw WalkError("walk: the shallow " + id.hex() + " is no commit");
      if (n.client_shallow) continue;
      n.client_shallow = true;
      client_shallows.push_back(id);
    }
    if (!deepen.deepens()) {
      step = Step::finish;
    } else if (deepen.depth && *deepen.depth >= protocol::infinite_depth) {
      for (const auto& id : client_shallows) node(id).not_shallow = true;
      step = Step::finish;
    } else if (deepen.depth) {
      // get_shallow_commits: from the wants, or from the client's shallow
      // commits one deeper for deepen-relative.
      frontier = deepen.relative ? client_shallows : want_commits;
      depth_limit = uint64_t{*deepen.depth} + (deepen.relative ? 1 : 0);
      step = Step::depth;
    } else {
      // get_shallow_commits_by_rev_list: rev-list --max-age=<since> <wants> --not <deepen-not>.
      frontier = cut_commits;
      step = Step::exclude;
    }
  }

  // One level of the depth count: level by level, so a commit is counted
  // where it is shallowest, as git's depth slots settle.
  void depth_level() {
    std::vector<ObjectId> next;
    for (const auto& id : frontier) {
      Node& n = node(id);
      if (!loaded_as(n, ObjectType::commit)) throw WalkError("walk: no commit " + id.hex() + ", which a shallow fetch reaches");
      if (n.level != 0) continue;
      n.level = frontier_level;
      if (frontier_level >= depth_limit) {
        candidates.push_back(id);
        continue;
      }
      n.not_shallow = true;
      for (const auto& parent : n.parents) {
        if (node(parent).level != 0) continue;
        ask(parent);
        next.push_back(parent);
      }
    }
    frontier = std::move(next);
    ++frontier_level;
    if (frontier.empty()) step = Step::finish;
  }

  // What the deepen-not tips reach, all of it.
  void exclude_level() {
    std::vector<ObjectId> next;
    for (const auto& id : frontier) {
      Node& n = node(id);
      if (!loaded_as(n, ObjectType::commit) || n.excluded) continue;
      n.excluded = true;
      for (const auto& parent : n.parents) {
        if (node(parent).excluded) continue;
        ask(parent);
        next.push_back(parent);
      }
    }
    frontier = std::move(next);
    if (!frontier.empty()) return;
    frontier = want_commits;
    step = Step::select;
  }

  // What the wants reach that is not excluded and not older than since. A
  // commit older than since is not passed, where git marks it uninteresting
  // and carries that to its parents: the two differ only where a clock is
  // skewed, and then this keeps more.
  void select_level() {
    std::vector<ObjectId> next;
    for (const auto& id : frontier) {
      Node& n = node(id);
      if (!loaded_as(n, ObjectType::commit)) throw WalkError("walk: no commit " + id.hex() + ", which a shallow fetch reaches");
      if (n.excluded || n.included) continue;
      if (deepen.since && n.date < *deepen.since) continue;
      n.included = true;
      selected.push_back(id);
      for (const auto& parent : n.parents) {
        const Node& p = node(parent);
        if (p.excluded || p.included) continue;
        ask(parent);
        next.push_back(parent);
      }
    }
    frontier = std::move(next);
    if (!frontier.empty()) return;
    if (selected.empty()) throw WalkError("walk: no commits selected for shallow requests");
    // A selected commit with a parent not selected is a border, and shallow.
    for (const auto& id : selected) {
      Node& n = node(id);
      bool border = false;
      for (const auto& parent : n.parents) border = border || !node(parent).included;
      if (border)
        candidates.push_back(id);
      else
        n.not_shallow = true;
    }
    step = Step::finish;
  }

  // git's send_shallow and send_unshallow: the new shallow commits the
  // client did not have as such, and its shallow commits now passed, whose
  // parents it is sent; every one of them has its parents cut.
  void shallow_finish() {
    for (const auto& id : candidates) {
      Node& n = node(id);
      if (n.not_shallow || n.client_shallow) continue;
      shallow_out.push_back(id);
      n.grafted = true;
    }
    for (const auto& id : client_shallows) {
      Node& n = node(id);
      if (n.not_shallow) {
        unshallow_out.push_back(id);
        for (const auto& parent : n.parents) {
          ask(parent);
          unshallow_parents.push_back(parent);
        }
      }
      n.grafted = true;
    }
    for (auto& [id, n] : nodes)
      if (n.grafted) n.parents.clear();
    step = Step::parents;
  }

  void shallow_parents() {
    for (const auto& id : unshallow_parents)
      if (!loaded_as(node(id), ObjectType::commit)) throw WalkError("walk: no commit " + id.hex() + ", which an unshallowed commit names");
    phase = haves_given ? Phase::queue : Phase::waiting;
  }

  // The haves known: the wanted tags the client lacks, and git's limit_list begun.
  void start_queue() {
    for (const auto& id : tip_tags)
      if (!node(id).uninteresting) tags_out.push_back({id, ObjectType::tag});
    for (const auto& id : want_commits) enqueue(id, node(id));
    for (const auto& id : have_commits) enqueue(id, node(id));
    for (const auto& id : unshallow_parents) enqueue(id, node(id));
    for (const auto& id : unshallow_out) {
      Node& n = node(id);
      n.uninteresting = true;
      enqueue(id, n);
    }
    phase = Phase::commits;
  }

  void enqueue(const ObjectId& id, Node& n) {
    if (n.queued) return;
    n.queued = true;
    queue.insert({n.date, queued++, id});
  }

  // A parent's parents, and theirs, uninteresting (git's
  // mark_parents_uninteresting), down through commits already read.
  void mark_parents_uninteresting(const ObjectId& id) {
    std::vector<ObjectId> stack;
    const Node& start = node(id);
    if (!loaded_as(start, ObjectType::commit)) return;
    stack.insert(stack.end(), start.parents.begin(), start.parents.end());
    while (!stack.empty()) {
      const ObjectId at = stack.back();
      stack.pop_back();
      Node& n = node(at);
      if (n.uninteresting) continue;
      n.uninteresting = true;
      if (loaded_as(n, ObjectType::commit)) stack.insert(stack.end(), n.parents.begin(), n.parents.end());
    }
  }

  bool everybody_uninteresting() {
    for (const auto& entry : queue)
      if (!node(entry.id).uninteresting) return false;
    return true;
  }

  // git's limit_list: pop the newest, read its parents, queue them.
  void walk_commits() {
    for (;;) {
      if (current) {
        const ObjectId id = *current;
        current.reset();
        if (!finish_pop(id)) {
          start_edges();
          return;
        }
        continue;
      }
      if (queue.empty()) {
        start_edges();
        return;
      }
      const Queued top = *queue.begin();
      queue.erase(queue.begin());
      Node& n = node(top.id);
      current = top.id;
      const auto parents = n.parents;
      for (const auto& parent : parents) ask(parent);
      if (owed > 0) {
        ask_ahead();
        return;
      }
    }
  }

  // While a pop's parents are owed, the parents of the commits queued,
  // newest first: the next generation in the same round trip.
  void ask_ahead() {
    const size_t bound = owed + limits.batch;
    for (const auto& entry : queue) {
      if (owed >= bound) return;
      const Node& n = node(entry.id);
      if (!loaded_as(n, ObjectType::commit)) continue;
      const auto parents = n.parents;
      for (const auto& parent : parents) ask(parent);
    }
  }

  // The rest of a pop once its parents are read; false once the walk ends.
  bool finish_pop(const ObjectId& id) {
    const bool uninteresting = node(id).uninteresting;
    const auto parents = node(id).parents;
    for (const auto& parent : parents) {
      Node& p = node(parent);
      if (!loaded_as(p, ObjectType::commit)) {
        if (!uninteresting) throw WalkError("walk: commit " + id.hex() + " has a parent " + parent.hex() + " that is no commit here");
        continue;
      }
      if (uninteresting) {
        p.uninteresting = true;
        mark_parents_uninteresting(parent);
      }
      enqueue(parent, p);
    }
    if (!uninteresting) {
      last_date = node(id).date;
      popped.push_back(id);
      return true;
    }
    if (queue.empty()) return false;
    if (last_date <= queue.begin()->date || !everybody_uninteresting()) {
      slop = slop_commits;
      return true;
    }
    return --slop > 0;
  }

  // The trees of the commits sent's uninteresting parents, and of tree
  // haves, uninteresting with all they hold (git's mark_edges_uninteresting).
  void start_edges() {
    for (const auto& id : popped) {
      const Node& n = node(id);
      if (n.uninteresting) continue;
      sent.push_back(id);
      if (n.want || allowed(ObjectType::commit, 0)) commits_out.push_back({id, ObjectType::commit});
    }
    // A walk that will list nothing below the commits (no wanted tree or blob,
    // the filter keeping no root tree and nothing in one) reads no tree.
    if (tip_roots.empty() && !allowed(ObjectType::tree, 0) && !expands(0)) {
      phase = Phase::edges;
      return;
    }
    std::vector<ObjectId> roots = have_trees;
    for (const auto& id : popped) {
      if (node(id).uninteresting) continue;
      const auto parents = node(id).parents;
      for (const auto& parent : parents) {
        const Node& p = node(parent);
        if (p.uninteresting && loaded_as(p, ObjectType::commit)) roots.push_back(p.tree);
      }
    }
    for (const auto& tree : roots) mark_tree(tree);
    phase = Phase::edges;
  }

  void mark_tree(const ObjectId& id) {
    Node& n = node(id);
    if (n.marked) return;
    n.marked = true;
    n.uninteresting = true;
    ask(id);
    edges.push_back(id);
  }

  void mark_edges() {
    std::vector<ObjectId> current_edges = std::move(edges);
    edges.clear();
    for (const auto& id : current_edges) {
      Node& n = node(id);
      if (!loaded_as(n, ObjectType::tree)) continue;
      std::vector<git::TreeEntry> entries;
      try {
        entries = git::parse_tree(format, n.content);
      } catch (const git::MalformedObject&) {
        continue;
      }
      n.content.clear();
      n.content.shrink_to_fit();
      for (const auto& entry : entries) {
        if (entry.mode == git::mode_gitlink) continue;
        if (entry.is_tree())
          mark_tree(entry.id);
        else
          node(entry.id).uninteresting = true;
      }
    }
    if (!edges.empty()) return;
    for (const auto& id : sent) level.push_back({node(id).tree, ObjectType::tree, 0, false});
    level.insert(level.end(), tip_roots.begin(), tip_roots.end());
    phase = Phase::traverse;
  }

  // Level by level from the root trees: so a tree is first met where it is
  // shallowest, as tree:<depth> counts it.
  void traverse() {
    if (!level_asked) {
      std::vector<Item> kept;
      for (auto item : level) {
        Node& n = node(item.id);
        if (n.uninteresting || n.seen) continue;
        n.seen = true;
        item.list = item.provided || allowed(item.expected, item.depth);
        item.expand = item.expected == ObjectType::tree && expands(item.depth);
        if (!item.list && !item.expand) continue;
        ask(item.id);
        kept.push_back(item);
      }
      level = std::move(kept);
      level_asked = true;
      return;
    }
    std::vector<Item> next;
    for (const auto& item : level) {
      Node& n = node(item.id);
      if (n.load == Load::missing) throw WalkError("walk: no object " + item.id.hex() + ", which a wanted object reaches");
      if (n.type != item.expected)
        throw WalkError("walk: " + item.id.hex() + " is a " + std::string(git::type_name(n.type)) + " where a " + std::string(git::type_name(item.expected)) +
                        " is named");
      if (item.list && (item.provided || item.expected != ObjectType::blob || !blob_limit || n.size < *blob_limit))
        objects_out.push_back({item.id, item.expected});
      if (!item.expand) continue;
      std::vector<git::TreeEntry> entries;
      try {
        entries = git::parse_tree(format, n.content);
      } catch (const git::MalformedObject&) {
        throw WalkError("walk: tree " + item.id.hex() + " does not parse");
      }
      n.content.clear();
      n.content.shrink_to_fit();
      for (const auto& entry : entries) {
        if (entry.mode == git::mode_gitlink) continue;
        next.push_back({entry.id, entry.is_tree() ? ObjectType::tree : ObjectType::blob, item.depth + 1, false});
      }
    }
    level = std::move(next);
    level_asked = false;
    if (!level.empty()) return;
    listed.reserve(commits_out.size() + tags_out.size() + objects_out.size());
    listed.insert(listed.end(), commits_out.begin(), commits_out.end());
    listed.insert(listed.end(), tags_out.begin(), tags_out.end());
    listed.insert(listed.end(), objects_out.begin(), objects_out.end());
    phase = Phase::done;
  }
};

Walk::Walk(git::ObjectFormat format, std::vector<git::ObjectId> wants, std::vector<git::ObjectId> haves, std::vector<protocol::Filter> filter,
           WalkLimits limits, Deepen deepen, std::shared_ptr<const ReachView> graph)
    : _state(std::make_unique<State>()) {
  start(format, std::move(wants), std::move(haves), std::move(filter), limits, std::move(deepen), std::move(graph));
}

void Walk::start(git::ObjectFormat format, std::vector<git::ObjectId> wants, std::vector<git::ObjectId> haves, std::vector<protocol::Filter> filter,
                 WalkLimits limits, Deepen deepen, std::shared_ptr<const ReachView> graph) {
  State& s = *_state;
  s.format = format;
  s.limits = limits;
  s.graph = std::move(graph);
  const auto check = [format](const std::vector<git::ObjectId>& ids, const char* what) {
    for (const auto& id : ids)
      if (id.format() != format) throw WalkError(std::string("walk: ") + what + " of another object format: " + id.hex());
  };
  check(wants, "a want");
  check(haves, "a have");
  check(deepen.shallows, "a shallow");
  check(deepen.not_tips, "a deepen-not");
  for (const auto& f : filter) {
    switch (f.kind) {
      case protocol::Filter::Kind::blob_none:
        s.blob_none = true;
        break;
      case protocol::Filter::Kind::blob_limit:
        s.blob_limit = s.blob_limit ? std::min(*s.blob_limit, f.value) : f.value;
        break;
      case protocol::Filter::Kind::tree_depth:
        s.tree_limit = s.tree_limit ? std::min(*s.tree_limit, f.value) : f.value;
        break;
      case protocol::Filter::Kind::object_type:
        if (s.only_type && *s.only_type != f.type) s.no_type = true;
        s.only_type = f.type;
        break;
    }
  }
  for (const auto& id : wants) {
    s.node(id).want = true;
    s.tips.emplace_back(id, State::Tip::want);
  }
  for (const auto& id : haves) {
    s.node(id).have = true;
    s.tips.emplace_back(id, State::Tip::have);
  }
  for (const auto& id : deepen.not_tips) s.tips.emplace_back(id, State::Tip::cut);
  for (const auto& [id, kind] : s.tips) s.ask(id);
  for (const auto& id : deepen.shallows) s.ask(id);
  s.deepen = std::move(deepen);
  s.advance();
}

Walk::Walk(git::ObjectFormat format, std::vector<git::ObjectId> wants, HavesLater, std::vector<protocol::Filter> filter, WalkLimits limits, Deepen deepen,
           std::shared_ptr<const ReachView> graph)
    : _state(std::make_unique<State>()) {
  _state->haves_given = false;
  start(format, std::move(wants), {}, std::move(filter), limits, std::move(deepen), std::move(graph));
}

bool Walk::settled() const noexcept { return _state->phase >= State::Phase::waiting; }

void Walk::give_haves(std::vector<git::ObjectId> haves) {
  State& s = *_state;
  if (s.haves_given) throw std::logic_error("walk: haves given twice");
  if (s.phase != State::Phase::waiting) throw std::logic_error("walk: haves given before the walk is settled");
  for (const auto& id : haves)
    if (id.format() != s.format) throw WalkError("walk: a have of another object format: " + id.hex());
  s.haves_given = true;
  for (const auto& id : haves) {
    s.node(id).have = true;
    s.tips.emplace_back(id, State::Tip::have);
  }
  for (const auto& [id, kind] : s.tips) s.ask(id);
  s.phase = State::Phase::have_tips;
  s.advance();
}

Walk::~Walk() = default;

std::vector<git::ObjectId> Walk::requests() { return std::exchange(_state->asked, {}); }

void Walk::supply(const git::ObjectId& id, std::optional<Looked> looked) {
  State& s = *_state;
  auto found = s.nodes.find(id);
  if (found == s.nodes.end() || found->second.load != State::Load::asked) throw std::logic_error("walk: an answer for " + id.hex() + " not asked for");
  State::Node& n = found->second;
  --s.owed;
  if (!looked) {
    n.load = State::Load::missing;
  } else {
    n.load = State::Load::loaded;
    n.type = looked->type;
    n.size = looked->size;
    try {
      switch (looked->type) {
        case ObjectType::commit: {
          const auto commit = git::parse_commit(s.format, looked->content);
          n.tree = commit.tree;
          n.parents = commit.parents;
          n.date = git::committer_date(commit);
          break;
        }
        case ObjectType::tag:
          n.tree = git::parse_tag(s.format, looked->content).object;
          break;
        case ObjectType::tree:
          n.content = std::move(looked->content);
          break;
        case ObjectType::blob:
          break;
      }
    } catch (const git::MalformedObject&) {
      n.malformed = true;
    }
  }
  s.advance();
}

bool Walk::finished() const noexcept { return _state->phase == State::Phase::done; }

const std::vector<Listed>& Walk::listed() const noexcept { return _state->listed; }

uint64_t Walk::found() const noexcept {
  const State& s = *_state;
  if (s.phase == State::Phase::done) return s.listed.size();
  const size_t commits = s.phase <= State::Phase::commits ? s.popped.size() : s.commits_out.size();
  return commits + s.tags_out.size() + s.objects_out.size();
}

const std::vector<git::ObjectId>& Walk::common() const noexcept { return _state->common; }

const std::vector<git::ObjectId>& Walk::shallow() const noexcept { return _state->shallow_out; }

const std::vector<git::ObjectId>& Walk::unshallow() const noexcept { return _state->unshallow_out; }

bool Walk::client_has(const git::ObjectId& id) const noexcept {
  const auto found = _state->nodes.find(id);
  return found != _state->nodes.end() && found->second.uninteresting && found->second.load != State::Load::missing;
}

}  // namespace ilmarinen::repo
