//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/repo/reach_builder.h"

#include <algorithm>
#include <deque>
#include <numeric>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>

#include "ilmarinen/git/commit.h"
#include "ilmarinen/git/tree.h"
#include "ilmarinen/repo/bitmap.h"

namespace ilmarinen::repo {

namespace {

constexpr uint32_t none = 0xffffffff;

[[noreturn]] void refuse(const std::string& what, const git::ObjectId& id) { throw ReachBuildError("reach index: " + what + " " + id.hex()); }

}  // namespace

struct ReachBuilder::State {
  enum class Phase { graph, bitmaps, done };

  // A commit of the graph, by its multi-pack index entry.
  struct Node {
    uint32_t entry = 0;
    uint32_t tree = 0;
    uint64_t time = 0;
    // Entries; `none` for a parent outside.
    std::vector<uint32_t> parents;
    uint32_t generation = 0;
    uint32_t depth = 0;
  };

  const git::PackIndex* midx;
  ReachBuildLimits limits;
  Phase phase = Phase::graph;
  ReachIndex out;
  // For each entry, its position, and its node or `none`.
  std::vector<uint32_t> positions;
  std::vector<uint32_t> node_of;
  std::vector<Node> nodes;
  std::vector<uint32_t> tip_commits;
  std::vector<uint32_t> tip_tags;
  // A tag read: the entry it names.
  std::unordered_map<uint32_t, uint32_t> tag_target;

  // Entries to read, and those asked for and not yet answered.
  std::deque<uint32_t> queue;
  std::unordered_set<uint32_t> owed;

  // The bitmap phase: the selected entries in build order, the one being
  // built, its set, what is below it, and the entries left to expand.
  std::vector<uint32_t> selected;
  size_t building = 0;
  Bitmap below;
  Bitmap current;
  std::vector<uint32_t> stack;
  std::unordered_map<uint32_t, std::vector<uint8_t>> built;

  git::IndexEntry entry(uint32_t at) const { return midx->entry(at); }

  uint32_t locate(const git::ObjectId& id) const {
    const auto at = midx->locate(id);
    return at ? static_cast<uint32_t>(*at) : none;
  }

  void ask(uint32_t at) { queue.push_back(at); }

  void add_commit(uint32_t at) {
    if (node_of[at] != none) return;
    node_of[at] = static_cast<uint32_t>(nodes.size());
    Node node;
    node.entry = at;
    nodes.push_back(std::move(node));
    ask(at);
  }

  // A tip, a tag's target, as the graph phase meets it.
  void meet(uint32_t at, bool tip) {
    switch (entry(at).type) {
      case git::ObjectType::commit:
        if (tip) tip_commits.push_back(at);
        add_commit(at);
        break;
      case git::ObjectType::tag:
        if (tip) tip_tags.push_back(at);
        if (!tag_target.contains(at)) {
          tag_target.emplace(at, none);
          ask(at);
        }
        break;
      default:
        break;
    }
  }

  void read_graph(uint32_t at, const git::ObjectId& id, const Looked& looked) {
    const auto format = midx->format();
    if (looked.type == git::ObjectType::tag) {
      const auto tag = parse_tag(format, looked.content);
      const uint32_t target = locate(tag.object);
      if (target == none) refuse("a tag names an object the repository lacks:", id);
      tag_target[at] = target;
      meet(target, false);
      return;
    }
    const auto commit = parse_commit(format, looked.content);
    auto& node = nodes[node_of[at]];
    node.tree = locate(commit.tree);
    if (node.tree == none || entry(node.tree).type != git::ObjectType::tree) refuse("a commit whose tree the repository lacks:", id);
    const int64_t date = committer_date(commit);
    node.time = date < 0 ? 0 : static_cast<uint64_t>(date);
    std::vector<uint32_t> parents;
    for (const auto& parent : commit.parents) {
      const uint32_t found = locate(parent);
      if (found != none && entry(found).type != git::ObjectType::commit) refuse("a commit whose parent is not a commit:", id);
      parents.push_back(found);
    }
    // add_commit may move `nodes`.
    nodes[node_of[at]].parents = parents;
    for (const uint32_t parent : parents)
      if (parent != none) add_commit(parent);
  }

  // Generations and first-parent depths, parents first; a cycle refused.
  void settle_graph() {
    std::vector<uint8_t> mark(nodes.size(), 0);  // 1 on the path, 2 done
    for (uint32_t root = 0; root < nodes.size(); ++root) {
      if (mark[root] == 2) continue;
      std::vector<std::pair<uint32_t, size_t>> path{{root, 0}};
      mark[root] = 1;
      while (!path.empty()) {
        auto& [at, next] = path.back();
        const auto& parents = nodes[at].parents;
        if (next < parents.size()) {
          const uint32_t parent = parents[next++];
          if (parent == none) continue;
          const uint32_t node = node_of[parent];
          if (mark[node] == 1) refuse("a cycle through", entry(parent).id);
          if (mark[node] == 0) {
            mark[node] = 1;
            path.push_back({node, 0});
          }
          continue;
        }
        auto& done = nodes[at];
        uint32_t highest = 0;
        for (const uint32_t parent : done.parents)
          if (parent != none) highest = std::max(highest, nodes[node_of[parent]].generation);
        if (highest >= reach_outside - 1) refuse("a history too deep at", entry(done.entry).id);
        done.generation = highest + 1;
        const uint32_t first = done.parents.empty() ? none : done.parents.front();
        done.depth = first == none ? 1 : nodes[node_of[first]].depth + 1;
        mark[at] = 2;
        path.pop_back();
      }
    }
  }

  void select() {
    std::unordered_set<uint32_t> chosen;
    std::unordered_set<uint32_t> lined;
    for (const uint32_t tip : tip_commits) {
      chosen.insert(tip);
      for (uint32_t at = tip; at != none && lined.insert(at).second;) {
        const auto& node = nodes[node_of[at]];
        if (node.depth % limits.every == 0) chosen.insert(at);
        at = node.parents.empty() ? none : node.parents.front();
      }
    }
    selected.assign(chosen.begin(), chosen.end());
    std::sort(selected.begin(), selected.end(), [&](uint32_t a, uint32_t b) {
      const auto ga = nodes[node_of[a]].generation, gb = nodes[node_of[b]].generation;
      return ga != gb ? ga < gb : positions[a] < positions[b];
    });
    // Tags last: no commit is below one.
    std::vector<uint32_t> tags(tip_tags);
    std::sort(tags.begin(), tags.end(), [&](uint32_t a, uint32_t b) { return positions[a] < positions[b]; });
    tags.erase(std::unique(tags.begin(), tags.end()), tags.end());
    selected.insert(selected.end(), tags.begin(), tags.end());
  }

  // The union of the bitmaps of the nearest bitmapped commits at or below
  // `starts`.
  void gather_below(const std::vector<uint32_t>& starts) {
    below = Bitmap(static_cast<uint32_t>(positions.size()));
    std::unordered_set<uint32_t> seen;
    std::vector<uint32_t> todo;
    for (const uint32_t at : starts)
      if (at != none && entry(at).type == git::ObjectType::commit) todo.push_back(at);
    while (!todo.empty()) {
      const uint32_t at = todo.back();
      todo.pop_back();
      if (!seen.insert(at).second) continue;
      if (const auto found = built.find(at); found != built.end()) {
        below |= decode_bitmap(found->second, below.size());
        continue;
      }
      for (const uint32_t parent : nodes[node_of[at]].parents)
        if (parent != none) todo.push_back(parent);
    }
  }

  void start_bitmap() {
    const uint32_t at = selected[building];
    current = Bitmap(static_cast<uint32_t>(positions.size()));
    if (entry(at).type == git::ObjectType::commit) {
      gather_below(nodes[node_of[at]].parents);
      stack.push_back(at);
    } else {
      // An annotated tag: its chain, then what the last names.
      uint32_t target = at;
      while (entry(target).type == git::ObjectType::tag) {
        if (current.test(positions[target])) refuse("a cycle of tags at", entry(at).id);
        current.set(positions[target]);
        target = tag_target.at(target);
      }
      gather_below({target});
      stack.push_back(target);
    }
    expand();
  }

  void expand() {
    while (!stack.empty()) {
      const uint32_t at = stack.back();
      stack.pop_back();
      const uint32_t position = positions[at];
      if (below.test(position) || current.test(position)) continue;
      current.set(position);
      switch (entry(at).type) {
        case git::ObjectType::commit: {
          const auto& node = nodes[node_of[at]];
          stack.push_back(node.tree);
          for (const uint32_t parent : node.parents)
            if (parent != none) stack.push_back(parent);
          break;
        }
        case git::ObjectType::tree:
          ask(at);
          break;
        default:
          break;
      }
    }
  }

  void read_tree(const git::ObjectId& id, const Looked& looked) {
    for (const auto& child : git::parse_tree(midx->format(), looked.content)) {
      if ((child.mode & 0170000) == git::mode_gitlink) continue;
      const uint32_t at = locate(child.id);
      if (at == none) refuse("a tree names an object the repository lacks:", id);
      const auto type = entry(at).type;
      if (child.is_tree() ? type != git::ObjectType::tree : type != git::ObjectType::blob) refuse("a tree names an object of another type:", id);
      stack.push_back(at);
    }
    expand();
  }

  void finish_bitmap() {
    // The walk skipped what is below; the bitmap holds it too.
    current |= below;
    built.emplace(selected[building], encode_bitmap(current));
    ++building;
  }

  void assemble() {
    std::vector<uint32_t> by_position(nodes.size());
    std::iota(by_position.begin(), by_position.end(), 0);
    std::sort(by_position.begin(), by_position.end(), [&](uint32_t a, uint32_t b) { return positions[nodes[a].entry] < positions[nodes[b].entry]; });
    std::vector<uint32_t> number(nodes.size());
    for (uint32_t at = 0; at < by_position.size(); ++at) number[by_position[at]] = at;
    for (const uint32_t node_at : by_position) {
      const auto& node = nodes[node_at];
      ReachCommit commit{positions[node.entry], positions[node.tree], node.generation, node.time, {}};
      for (const uint32_t parent : node.parents) commit.parents.push_back(parent == none ? reach_outside : number[node_of[parent]]);
      out.commits.push_back(std::move(commit));
    }
    for (auto& [at, coded] : built) out.bitmaps.push_back({positions[at], std::move(coded)});
    std::sort(out.bitmaps.begin(), out.bitmaps.end(), [](const ReachBitmap& a, const ReachBitmap& b) { return a.position < b.position; });
    check_reach_index(out);
  }

  // Moves on whenever nothing is queued or owed.
  void advance() {
    while (phase != Phase::done && queue.empty() && owed.empty()) {
      if (phase == Phase::graph) {
        settle_graph();
        select();
        phase = Phase::bitmaps;
        if (building < selected.size()) start_bitmap();
        continue;
      }
      if (building < selected.size()) {
        finish_bitmap();
        if (building < selected.size()) start_bitmap();
        continue;
      }
      assemble();
      phase = Phase::done;
    }
  }
};

ReachBuilder::ReachBuilder(const git::PackIndex* midx, const git::PackName& midx_name, std::vector<git::ObjectId> tips, ReachBuildLimits limits)
    : _state(std::make_unique<State>()) {
  if (midx == nullptr || !midx->multi()) throw std::invalid_argument("reach builder: not a multi-pack index");
  if (limits.batch == 0 || limits.every == 0) throw std::invalid_argument("reach builder: a limit of zero");
  for (const auto& tip : tips)
    if (tip.format() != midx->format()) throw std::invalid_argument("reach builder: a tip of another format");
  auto& state = *_state;
  state.midx = midx;
  state.limits = limits;
  state.out.format = midx->format();
  state.out.midx = midx_name;
  const auto count = static_cast<uint32_t>(midx->size());
  // Packs oldest first, each by offset.
  state.out.order.resize(count);
  std::iota(state.out.order.begin(), state.out.order.end(), 0);
  std::vector<std::pair<uint32_t, uint64_t>> places(count);
  for (uint32_t at = 0; at < count; ++at) {
    const auto entry = midx->entry(at);
    places[at] = {entry.pack, entry.offset};
  }
  std::sort(state.out.order.begin(), state.out.order.end(), [&](uint32_t a, uint32_t b) {
    return places[a].first != places[b].first ? places[a].first > places[b].first : places[a].second < places[b].second;
  });
  state.positions.resize(count);
  for (uint32_t at = 0; at < count; ++at) state.positions[state.out.order[at]] = at;
  state.node_of.assign(count, none);
  for (const auto& tip : tips) {
    const uint32_t at = state.locate(tip);
    if (at == none) refuse("a tip the repository lacks:", tip);
    state.meet(at, true);
  }
  std::sort(state.tip_commits.begin(), state.tip_commits.end());
  state.tip_commits.erase(std::unique(state.tip_commits.begin(), state.tip_commits.end()), state.tip_commits.end());
  state.advance();
}

ReachBuilder::~ReachBuilder() = default;

std::vector<git::ObjectId> ReachBuilder::requests() {
  auto& state = *_state;
  std::vector<git::ObjectId> out;
  while (!state.queue.empty() && out.size() < state.limits.batch) {
    const uint32_t at = state.queue.front();
    state.queue.pop_front();
    if (!state.owed.insert(at).second) continue;
    out.push_back(state.entry(at).id);
  }
  return out;
}

void ReachBuilder::supply(const git::ObjectId& id, std::optional<Looked> looked) {
  auto& state = *_state;
  const uint32_t at = state.locate(id);
  if (at == none || state.owed.erase(at) == 0) throw std::logic_error("reach builder: an answer not asked for");
  const auto type = state.entry(at).type;
  if (!looked) refuse("an object the store does not answer:", id);
  if (looked->type != type) refuse("an object of another type than its index says:", id);
  try {
    if (state.phase == State::Phase::graph) {
      state.read_graph(at, id, *looked);
    } else {
      state.read_tree(id, *looked);
    }
  } catch (const git::MalformedObject&) {
    refuse("an object that does not parse:", id);
  }
  state.advance();
}

bool ReachBuilder::finished() const noexcept { return _state->phase == State::Phase::done; }

const ReachIndex& ReachBuilder::index() const {
  if (!finished()) throw std::logic_error("reach builder: not finished");
  return _state->out;
}

}  // namespace ilmarinen::repo
