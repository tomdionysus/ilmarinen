//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/repo/shard.h"

#include <algorithm>
#include <map>
#include <set>
#include <string>
#include <type_traits>
#include <utility>

#include "dannan/identity/crypto.h"
#include "dannan/net/codec.h"

namespace ilmarinen::repo {

using dagda::heads::DecodeError;
using dagda::heads::HeadClock;
using dagda::heads::Magic;
using dagda::heads::State;
using dagda::heads::Tree;
using dannan::net::Reader;
using dannan::net::Writer;

namespace {

constexpr Magic head_magic{'I', 'L', 'R', 'P', 'H', 'E', 'D', '1'};
constexpr Magic delta_magic{'I', 'L', 'R', 'P', 'D', 'L', 'T', '1'};
constexpr Magic genesis_payload{'I', 'L', 'R', 'P', 'G', 'E', 'N', '1'};
constexpr Magic shard_seed_magic{'I', 'L', 'R', 'P', 'S', 'E', 'E', 'D'};

const dagda::heads::ReplicaMagics& shard_magics() {
  static const dagda::heads::ReplicaMagics magics{{'I', 'L', 'R', 'P', 'C', 'H', 'K', '1'}, {'I', 'L', 'R', 'P', 'J', 'N', 'L', '1'},
                                                  {'I', 'L', 'R', 'P', 'H', 'S', 'T', '1'}, {'I', 'L', 'R', 'P', 'A', 'C', 'C', '1'},
                                                  {'I', 'L', 'R', 'P', 'A', 'U', 'T', '1'}, {'I', 'L', 'R', 'P', 'S', 'A', 'S', '1'}};
  return magics;
}

dagda::heads::TreeForm shard_form() {
  dagda::heads::TreeForm form;
  form.leaf_magic = {'I', 'R', 'L', '1'};
  form.branch_magic = {'I', 'R', 'B', '1'};
  form.child_leaf_magic = {'I', 'R', 'X', '1'};
  form.child_branch_magic = {'I', 'R', 'Y', '1'};
  form.entry_domain = "ilmarinen/repo/entry/v1";
  form.branch_domain = "ilmarinen/repo/branch/v1";
  form.child_domain = "ilmarinen/repo/child/v1";
  form.child_branch_domain = "ilmarinen/repo/child-branch/v1";
  form.child_record_bytes = 32;
  return form;
}

// An entry in its leaf: its encoding, length-prefixed. An entry names no
// child records and no DATA of its own: a pack's objects are claimed by the
// commit that adds it.
class EntryValues final : public dagda::heads::TreeValues<Entry> {
 public:
  void encode(Writer& out, const Entry& value, dagda::heads::TreeChildWriter& children) const override {
    (void)children;
    const auto bytes = repo::encode(value);
    if (bytes.size() > entry_bytes_max) throw std::invalid_argument("repository entry past " + std::to_string(entry_bytes_max) + " bytes");
    out.bytes(bytes);
  }

  Entry decode(Reader& in, const dagda::heads::TreeChildReader& children, bool with_children) const override {
    (void)children;
    (void)with_children;
    const auto bytes = in.view_bytes(entry_bytes_max);
    try {
      return decode_entry(bytes);
    } catch (const MalformedEntry& error) {
      throw DecodeError(error.what());
    }
  }

  dagda::heads::TreeReferences references(const Entry& value, dagda::heads::TreeChildWriter& children) const override {
    (void)value;
    (void)children;
    return {};
  }

  void skip(Reader& in) const override { (void)in.view_bytes(entry_bytes_max); }

  dagda::heads::TreeRecordShape shape(Reader& in) const override {
    skip(in);
    return {};
  }

  std::span<const uint8_t> child_boundary(std::span<const uint8_t> record) const override { return record; }
  std::optional<dagda::store::ObjectId> child_data(std::span<const uint8_t> record) const override {
    (void)record;
    return std::nullopt;
  }
};

const EntryValues& entry_values() {
  static const EntryValues values;
  return values;
}

const ShardHead& head_cast(const State& state) { return *std::static_pointer_cast<const ShardHead>(state); }

Bytes encode_head(const ShardHead& head) {
  if (head.floor == 0) return Bytes(genesis_payload.begin(), genesis_payload.end());
  Writer out;
  out.raw(head_magic);
  out.u32(head.floor);
  dagda::heads::encode_clock(out, head.clock);
  dagda::heads::encode_merge_parents(out, head.merge_parents);
  out.u8(head.root ? 1 : 0);
  if (head.root) out.fixed(head.root->bytes);
  return out.take();
}

ShardHead decode_head(std::span<const uint8_t> payload) {
  ShardHead head;
  if (std::equal(payload.begin(), payload.end(), genesis_payload.begin(), genesis_payload.end())) {
    head.floor = 0;
    return head;
  }
  Reader in(payload);
  const auto magic = in.view(head_magic.size());
  if (!std::equal(magic.begin(), magic.end(), head_magic.begin())) throw DecodeError("bad repository shard head");
  head.floor = in.u32();
  if (head.floor == 0) throw DecodeError("bad repository shard floor");
  head.clock = dagda::heads::decode_clock(in);
  head.merge_parents = dagda::heads::decode_merge_parents(in);
  const auto rooted = in.u8();
  if (rooted > 1) throw DecodeError("bad repository shard root flag");
  if (rooted) head.root = dagda::store::ObjectId{in.fixed<32>()};
  in.finish();
  return head;
}

// What a delta says: the clock's entries that moved, the parents replaced,
// and the tree's keys. A floor never changes in one.
struct ShardDelta {
  HeadClock clock;
  std::optional<std::vector<dagda::heads::Hash256>> merge_parents;
  std::map<std::string, Entry> upsert;
  std::vector<std::string> erase;
};

Bytes encode_delta_bytes(const ShardDelta& delta) {
  Writer out;
  out.raw(delta_magic);
  dagda::heads::encode_clock(out, delta.clock);
  out.u8(delta.merge_parents ? 1 : 0);
  if (delta.merge_parents) dagda::heads::encode_merge_parents(out, *delta.merge_parents);
  out.u32(static_cast<uint32_t>(delta.upsert.size()));
  for (const auto& [key, value] : delta.upsert) {
    out.string(key);
    out.bytes(repo::encode(value));
  }
  out.u32(static_cast<uint32_t>(delta.erase.size()));
  for (const auto& key : delta.erase) out.string(key);
  return out.take();
}

ShardDelta decode_delta_bytes(std::span<const uint8_t> bytes, size_t key_max) {
  Reader in(bytes);
  const auto magic = in.view(delta_magic.size());
  if (!std::equal(magic.begin(), magic.end(), delta_magic.begin())) throw DecodeError("bad repository shard delta");
  ShardDelta delta;
  delta.clock = dagda::heads::decode_clock(in);
  const auto parents = in.u8();
  if (parents > 1) throw DecodeError("bad repository shard delta parents flag");
  if (parents) delta.merge_parents = dagda::heads::decode_merge_parents(in);
  for (uint32_t i = 0, n = in.u32(); i < n; ++i) {
    auto key = in.string(key_max);
    const auto value = in.view_bytes(entry_bytes_max);
    try {
      delta.upsert[std::move(key)] = decode_entry(value);
    } catch (const MalformedEntry& error) {
      throw DecodeError(error.what());
    }
  }
  for (uint32_t i = 0, n = in.u32(); i < n; ++i) delta.erase.push_back(in.string(key_max));
  in.finish();
  return delta;
}

// The delta from `before` to `after`, the tree aside; nothing if a clock
// goes back or the floor changes.
std::optional<ShardDelta> head_delta(const ShardHead& before, const ShardHead& after) {
  if (before.floor != after.floor) return std::nullopt;
  ShardDelta delta;
  for (const auto& [author, sequence] : before.clock) {
    const auto found = after.clock.find(author);
    if (found == after.clock.end() || found->second < sequence) return std::nullopt;
  }
  for (const auto& [author, sequence] : after.clock) {
    const auto found = before.clock.find(author);
    if (found == before.clock.end() || found->second != sequence) delta.clock[author] = sequence;
  }
  if (before.merge_parents != after.merge_parents) delta.merge_parents = after.merge_parents;
  return delta;
}

HeadClock joined_clock(const HeadClock& left, const HeadClock& right) {
  auto out = left;
  for (const auto& [author, sequence] : right) {
    auto& current = out[author];
    current = std::max(current, sequence);
  }
  return out;
}

// The slot of kind S an entry holds, none for none. Throws DecodeError for
// an entry of another kind under a key of this one.
template <class S>
std::optional<S> slot_of(const std::optional<Entry>& entry) {
  if (!entry) return std::nullopt;
  const auto* slot = std::get_if<S>(&entry->slot);
  if (!slot) throw DecodeError("a repository shard entry of another kind than its key");
  return *slot;
}

bool ref_conflicted(const std::optional<Entry>& entry) {
  const auto* ref = entry ? std::get_if<RefSlot>(&entry->slot) : nullptr;
  return ref && conflicted(*ref);
}

}  // namespace

class ShardTree final : public Tree<Entry> {
 public:
  ShardTree() : Tree<Entry>(entry_values(), shard_form()) {}
};

namespace {

// ---- The codec --------------------------------------------------------------

class ShardCodec final : public dagda::heads::Codec {
 public:
  explicit ShardCodec(std::shared_ptr<const ShardTree> tree) : _tree(std::move(tree)) {}

  Bytes genesis() const override { return Bytes(genesis_payload.begin(), genesis_payload.end()); }
  State decode_full(std::span<const uint8_t> payload) const override { return std::make_shared<const ShardHead>(decode_head(payload)); }
  Bytes encode_full(const State& state) const override { return encode_head(head_cast(state)); }

  // Only what is not the tree: a change of root is said by the mutation's own delta.
  std::optional<Bytes> encode_delta(const State& before, const State& after) const override {
    const auto& from = head_cast(before);
    const auto& to = head_cast(after);
    if (from.root != to.root) return std::nullopt;
    const auto delta = head_delta(from, to);
    if (!delta) return std::nullopt;
    return encode_delta_bytes(*delta);
  }

  void check_delta(std::span<const uint8_t> delta) const override { (void)decode_delta_bytes(delta, _tree->form().limits.key_max_bytes); }

  State apply_delta(const State& parent, std::span<const uint8_t> bytes, dagda::heads::TreeNodeStore* nodes) const override {
    const auto delta = decode_delta_bytes(bytes, _tree->form().limits.key_max_bytes);
    auto next = std::make_shared<ShardHead>(head_cast(parent));
    for (const auto& [author, sequence] : delta.clock) next->clock[author] = sequence;
    if (delta.merge_parents) next->merge_parents = *delta.merge_parents;
    if (!delta.upsert.empty() || !delta.erase.empty()) {
      if (!next->root) throw DecodeError("a repository shard delta names keys of a head with no tree");
      if (nodes == nullptr) throw DecodeError("a repository shard delta needs a node store");
      Tree<Entry>::Delta changes;
      changes.erase = delta.erase;
      changes.upsert = delta.upsert;
      next->root = _tree->apply(*next->root, *nodes, changes);
    }
    return next;
  }

  Bytes encode_after_delta(std::span<const uint8_t> delta, const State& state) const override {
    if (dagda::heads::form_version(delta, "ILRPDLT") != 1) throw DecodeError("bad repository shard delta");
    return encode_head(head_cast(state));
  }

  dagda::heads::HeadFields head_fields(const State& state) const override {
    const auto& head = head_cast(state);
    return {head.clock, head.merge_parents, head.floor, head.root, {}};
  }

  uint64_t resident_bytes(const State& state) const override {
    const auto& head = head_cast(state);
    return sizeof(ShardHead) + head.clock.size() * 64 + head.merge_parents.size() * 32;
  }

 private:
  const std::shared_ptr<const ShardTree> _tree;
};

// ---- The merge --------------------------------------------------------------

// Per key, records.h's merge of the two entries; a key one side lacks is the
// other's. Nothing but the two heads is read (H8).
class ShardMerge final : public dagda::heads::Merge {
 public:
  explicit ShardMerge(std::shared_ptr<const ShardTree> tree) : _tree(std::move(tree)) {}

  Result merge(const std::optional<State>& base, const dagda::heads::MergeHeads& heads) const override {
    (void)base;
    const auto& primary = head_cast(heads.primary_state);
    const auto& secondary = head_cast(heads.secondary_state);
    Result out;
    auto merged = std::make_shared<ShardHead>();
    merged->floor = std::max(primary.floor, secondary.floor);
    merged->clock = joined_clock(primary.clock, secondary.clock);
    merged->merge_parents = {heads.secondary.hash};

    Tree<Entry>::Changes changes;
    if (primary.root && secondary.root) {
      for (auto& [key, difference] : _tree->diff(*primary.root, *secondary.root, heads.reader, heads.pause)) {
        if (heads.pause) heads.pause();
        std::optional<Entry> result;
        if (difference.before && difference.after) {
          try {
            result = repo::merge(*difference.before, *difference.after);
          } catch (const MalformedEntry& error) {
            out.why = "repository shard key " + key + ": " + error.what();
            return out;
          }
          const bool was = ref_conflicted(difference.before) || ref_conflicted(difference.after);
          if (ref_conflicted(result) && !was) ++out.conflicts_created;
          if (!ref_conflicted(result) && was) ++out.conflicts_superseded;
        } else {
          result = difference.before ? difference.before : difference.after;
        }
        if (result != difference.before) changes[key] = std::move(result);
      }
      merged->root = _tree->update(*primary.root, heads.nodes, changes);
    } else {
      merged->root = primary.root ? primary.root : secondary.root;
    }

    if (primary.root || !secondary.root) {
      if (auto delta = head_delta(primary, *merged)) {
        for (const auto& [key, value] : changes) {
          if (value)
            delta->upsert[key] = *value;
          else
            delta->erase.push_back(key);
        }
        out.delta = encode_delta_bytes(*delta);
      }
    }
    out.state = std::move(merged);
    return out;
  }

 private:
  const std::shared_ptr<const ShardTree> _tree;
};

// ---- The mutation -----------------------------------------------------------

class ShardMutation final : public dagda::heads::Mutation {
 public:
  ShardMutation(const State& parent, std::shared_ptr<const ShardTree> tree, std::shared_ptr<const std::vector<Operation>> operations, bool atomic,
                std::shared_ptr<Outcomes> outcomes)
      : _parent(head_cast(parent)),
        _next(std::make_shared<ShardHead>(_parent)),
        _tree(std::move(tree)),
        _operations(std::move(operations)),
        _atomic(atomic),
        _outcomes(std::move(outcomes)) {}

  // Every operation checked against the parent, those before it applied,
  // and its entry written at the attempt's dot.
  void edit(const dagda::heads::MutationContext& context) override {
    _next->merge_parents.clear();
    if (!_parent.merge_parents.empty()) _delta.merge_parents = _next->merge_parents;
    _dot = Dot{context.dot.author, context.dot.sequence};
    _now_ns = context.now_ns;
    std::vector<Outcome> outcomes;
    std::string refused;
    for (const auto& operation : *_operations) {
      const auto outcome = std::visit([&](const auto& op) { return apply_op(op, context); }, operation);
      outcomes.push_back(outcome);
      if (outcome != Outcome::done && refused.empty()) refused = "operation " + std::to_string(outcomes.size()) + " refused";
    }
    const bool refuse = (_atomic && !refused.empty()) || _delta.upsert.empty();
    if (_outcomes) {
      _outcomes->outcomes = outcomes;
      _outcomes->refused = refuse;
    }
    if (_atomic && !refused.empty()) throw Refused("atomic repository commit refused: " + refused);
    if (_delta.upsert.empty()) throw Refused("repository commit with nothing to write");
  }

  void stamp(const dagda::heads::MutationContext& context) override { (void)context; }

  void advance_clock(const dagda::heads::MutationContext& context) override {
    _next->clock[context.dot.author] = context.dot.sequence;
    _delta.clock[context.dot.author] = context.dot.sequence;
    if (context.identity) {
      _next->clock[context.identity->origin] = context.identity->sequence;
      _delta.clock[context.identity->origin] = context.identity->sequence;
    }
  }

  // The writes, and in each leaf they touch the slots that hold only a
  // removal older than the deletion window, dropped: the merge never drops one.
  void apply(const dagda::heads::MutationContext& context) override {
    if (!_parent.root) throw std::logic_error("a repository shard commit on a head with no tree");
    std::set<dagda::store::ObjectId> swept;
    std::set<std::string> dropped;
    for (const auto& [key, value] : _delta.upsert) {
      auto leaf = _tree->leaf_holding(*_parent.root, key, context.reader);
      if (!swept.insert(leaf.id).second) continue;
      for (const auto& [neighbour, held] : leaf.items)
        if (!_delta.upsert.contains(neighbour) && lapsed(held, context.now_ns)) dropped.insert(neighbour);
    }
    _delta.erase.assign(dropped.begin(), dropped.end());
    Tree<Entry>::Changes changes;
    for (const auto& key : _delta.erase) changes[key] = std::nullopt;
    for (const auto& [key, value] : _delta.upsert) changes[key] = value;
    _next->root = _tree->update(*_parent.root, context.nodes, changes);
  }

  State state() const override { return _next; }
  Bytes delta() const override { return encode_delta_bytes(_delta); }

  // A pack added names its index, CONTROL, and its extents, DATA a node
  // present must hold; a multi-pack or reachability index named is CONTROL
  // too, and an LFS object's pieces are DATA: its value's, and for a
  // manifest the data pieces its name list names, which the op carries.
  dagda::heads::Introduced introduced(const dagda::heads::MutationContext& context) const override {
    (void)context;
    dagda::heads::Introduced out;
    for (const auto* pack : _added) {
      out.control.push_back(pack->pack);
      out.data.insert(out.data.end(), pack->extents.begin(), pack->extents.end());
      out.brought.insert(out.brought.end(), pack->extents.begin(), pack->extents.end());
    }
    out.control.insert(out.control.end(), _indexes.begin(), _indexes.end());
    for (const auto* lfs : _lfs)
      for (const auto* pieces : {&lfs->bytes.pieces, &lfs->data})
        for (const auto& piece : *pieces) {
          out.data.push_back(object_of(piece));
          out.brought.push_back(object_of(piece));
        }
    return out;
  }

 private:
  // The entry under `key` as this commit stands: written by an operation
  // before, else the parent's.
  std::optional<Entry> working(const std::string& key, const dagda::heads::MutationContext& context) {
    if (const auto found = _delta.upsert.find(key); found != _delta.upsert.end()) return found->second;
    return parent_entry(key, context);
  }

  const std::optional<Entry>& parent_entry(const std::string& key, const dagda::heads::MutationContext& context) {
    if (const auto found = _parents.find(key); found != _parents.end()) return found->second;
    std::optional<Entry> held;
    if (_parent.root) held = _tree->lookup(*_parent.root, key, context.reader);
    return _parents.emplace(key, std::move(held)).first->second;
  }

  // A write of `value` under `key` at this commit's dot. A second write of a
  // key in one commit replaces the first: both stand on the parent's slot.
  template <class T>
  void put(const std::string& key, T value, const dagda::heads::MutationContext& context) {
    const auto parent = slot_of<Slot<T>>(parent_entry(key, context));
    _delta.upsert[key] = Entry{write<T>(parent, std::move(value), _dot, _now_ns)};
  }

  // The repository's meta; none for one never made, or deleted.
  std::optional<Meta> meta(const RepoId& repo, const dagda::heads::MutationContext& context) {
    const auto slot = slot_of<MetaSlot>(working(meta_key(repo), context));
    if (!slot || deleted(*slot)) return std::nullopt;
    return slot->candidates.front().value;
  }

  // Whether the repository has a ref as this commit stands, read up to the
  // first one found.
  bool has_refs(const RepoId& repo, const dagda::heads::MutationContext& context) {
    const auto prefix = ref_prefix(repo);
    for (auto at = _delta.upsert.lower_bound(prefix); at != _delta.upsert.end() && at->first.starts_with(prefix); ++at)
      if (live(at->second)) return true;
    if (!_parent.root) return false;
    bool found = false;
    _tree->scan(*_parent.root, context.reader, prefix, [&](const std::string& key, const Entry& entry) {
      using Step = dagda::heads::TreeScanStep;
      if (!key.starts_with(prefix)) return Step::stop();
      if (_delta.upsert.contains(key) || !live(entry)) return Step::next();
      found = true;
      return Step::stop();
    });
    return found;
  }

  Outcome apply_op(const CreateRepo& op, const dagda::heads::MutationContext& context) {
    // One deleted is not made again: an id is never given twice.
    if (working(meta_key(op.repo), context)) return Outcome::exists;
    put<Meta>(meta_key(op.repo), op.meta, context);
    return Outcome::done;
  }

  Outcome apply_op(const UpdateRef& op, const dagda::heads::MutationContext& context) {
    const auto held = meta(op.repo, context);
    if (!held) return Outcome::missing;
    if (op.old.format() != held->format || op.now.format() != held->format) return Outcome::format;
    const auto key = ref_key(op.repo, op.name);
    if (!op.force && !expects(slot_of<RefSlot>(working(key, context)), op.old)) return Outcome::stale;
    put<RefValue>(key, op.now.is_null() ? RefValue{} : RefValue{op.now}, context);
    return Outcome::done;
  }

  Outcome apply_op(const AddPack& op, const dagda::heads::MutationContext& context) {
    if (!meta(op.repo, context)) return Outcome::missing;
    put<PackValue>(pack_key(op.repo, op.pack), true, context);
    _added.push_back(&op);
    return Outcome::done;
  }

  Outcome apply_op(const RemovePack& op, const dagda::heads::MutationContext& context) {
    if (!meta(op.repo, context)) return Outcome::missing;
    const auto key = pack_key(op.repo, op.pack);
    const auto held = slot_of<PackSlot>(working(key, context));
    if (held && present(*held)) put<PackValue>(key, false, context);
    return Outcome::done;
  }

  Outcome apply_op(const SetMultiPackIndex& op, const dagda::heads::MutationContext& context) {
    if (!meta(op.repo, context)) return Outcome::missing;
    put<PackId>(midx_key(op.repo), op.index, context);
    _indexes.push_back(op.index);
    return Outcome::done;
  }

  Outcome apply_op(const SetReachIndex& op, const dagda::heads::MutationContext& context) {
    if (!meta(op.repo, context)) return Outcome::missing;
    put<ReachValue>(reach_key(op.repo), ReachValue{op.index}, context);
    _indexes.push_back(op.index);
    return Outcome::done;
  }

  Outcome apply_op(const AddLfsObject& op, const dagda::heads::MutationContext& context) {
    if (!meta(op.repo, context)) return Outcome::missing;
    put<LfsValue>(lfs_key(op.repo, op.oid), op.bytes, context);
    _lfs.push_back(&op);
    return Outcome::done;
  }

  Outcome apply_op(const SetHead& op, const dagda::heads::MutationContext& context) {
    auto held = meta(op.repo, context);
    if (!held) return Outcome::missing;
    const auto target = working(ref_key(op.repo, op.head), context);
    if (!(target && live(*target)) && has_refs(op.repo, context)) return Outcome::no_ref;
    held->head = op.head;
    put<Meta>(meta_key(op.repo), std::move(*held), context);
    return Outcome::done;
  }

  Outcome apply_op(const DeleteRepo& op, const dagda::heads::MutationContext& context) {
    auto held = meta(op.repo, context);
    if (!held) return Outcome::missing;
    held->head = deleted_head;
    put<Meta>(meta_key(op.repo), std::move(*held), context);
    return Outcome::done;
  }

  Outcome apply_op(const PurgeKeys& op, const dagda::heads::MutationContext& context) {
    if (meta(op.repo, context)) return Outcome::exists;
    for (const auto& key : op.keys) {
      const auto held = working(key, context);
      if (!held || !live(*held)) continue;
      std::visit(
          [&](const auto& slot) {
            using S = std::decay_t<decltype(slot)>;
            if constexpr (std::is_same_v<S, RefSlot>) {
              put<RefValue>(key, std::nullopt, context);
            } else if constexpr (std::is_same_v<S, PackSlot>) {
              put<PackValue>(key, false, context);
            } else if constexpr (std::is_same_v<S, MidxSlot>) {
              put<PackId>(key, PackId{}, context);
            } else if constexpr (std::is_same_v<S, ReachSlot>) {
              put<ReachValue>(key, ReachValue{}, context);
            } else if constexpr (std::is_same_v<S, LfsSlot>) {
              put<LfsValue>(key, deleted_lfs(), context);
            }
          },
          held->slot);
    }
    return Outcome::done;
  }

  static dagda::store::ObjectId object_of(const git::PackName& name) {
    dagda::store::ObjectId out{};
    out.bytes = name;
    return out;
  }

  const ShardHead _parent;
  std::shared_ptr<ShardHead> _next;
  const std::shared_ptr<const ShardTree> _tree;
  const std::shared_ptr<const std::vector<Operation>> _operations;
  const bool _atomic;
  const std::shared_ptr<Outcomes> _outcomes;
  Dot _dot;
  int64_t _now_ns = 0;
  std::map<std::string, std::optional<Entry>> _parents;
  std::vector<const AddPack*> _added;
  std::vector<PackId> _indexes;
  std::vector<const AddLfsObject*> _lfs;
  ShardDelta _delta;
};

void check_head(const std::string& head) {
  if (!valid_ref(head) || head == deleted_head) throw std::invalid_argument("repository commit: a HEAD that is not a valid ref name");
}

void check_operation(const Operation& operation) {
  std::visit(
      [](const auto& op) {
        using O = std::decay_t<decltype(op)>;
        if constexpr (std::is_same_v<O, CreateRepo>) {
          check_head(op.meta.head);
        } else if constexpr (std::is_same_v<O, UpdateRef>) {
          (void)ref_key(op.repo, op.name);
          if (op.old.format() != op.now.format()) throw std::invalid_argument("repository commit: a ref update across object formats");
        } else if constexpr (std::is_same_v<O, AddPack>) {
          if (op.extents.size() > 65536) throw std::invalid_argument("repository commit: a pack of more extents than the bound");
        } else if constexpr (std::is_same_v<O, AddLfsObject>) {
          if (!whole(op.bytes)) throw std::invalid_argument("repository commit: an LFS object whose pieces are not what its length takes");
          if (op.data.size() != (op.bytes.manifest ? data_pieces(op.bytes) : 0))
            throw std::invalid_argument("repository commit: an LFS object's data pieces other than its manifest names");
        } else if constexpr (std::is_same_v<O, SetMultiPackIndex> || std::is_same_v<O, SetReachIndex>) {
          if (op.index == PackId{}) throw std::invalid_argument("repository commit: an index under the zero id");
        } else if constexpr (std::is_same_v<O, SetHead>) {
          check_head(op.head);
        } else if constexpr (std::is_same_v<O, PurgeKeys>) {
          if (op.keys.empty() || op.keys.size() > operations_max) throw std::invalid_argument("repository commit: a purge of no keys, or more than the bound");
          const auto prefix = repo_prefix(op.repo);
          const auto meta = meta_key(op.repo);
          for (const auto& key : op.keys)
            if (!key.starts_with(prefix) || key == meta) throw std::invalid_argument("repository commit: a purge of a key not the repository's, or its meta");
        }
      },
      operation);
}

}  // namespace

uint32_t shard_of(const RepoId& repo, uint32_t count) {
  if (count == 0) throw std::invalid_argument("a shard count of zero");
  const auto digest = dannan::identity::sha256(repo.bytes).bytes;
  uint64_t value = 0;
  for (size_t i = 0; i < 8; ++i) value = (value << 8) | digest[i];
  return static_cast<uint32_t>(value % count);
}

std::string shard_name(uint32_t shard) { return "ilmarinen.repos." + std::to_string(shard); }

ShardOwner::ShardOwner()
    : _tree(std::make_shared<const ShardTree>()), _codec(std::make_shared<const ShardCodec>(_tree)), _merge(std::make_shared<const ShardMerge>(_tree)) {}

ShardOwner::~ShardOwner() = default;

const Tree<Entry>& ShardOwner::tree() const noexcept { return *_tree; }

const ShardHead& ShardOwner::head_of(const State& state) { return head_cast(state); }

dagda::heads::SpaceSpec ShardOwner::spec(uint32_t shard) const {
  dagda::heads::SpaceSpec spec;
  spec.name = shard_name(shard);
  spec.codec = _codec;
  spec.merge = _merge;
  spec.policy = dagda::heads::Policy::every_node();
  spec.magics = shard_magics();
  spec.seed_magic = shard_seed_magic;
  spec.tree = _tree;
  // A function of nothing, so every founder builds one commit.
  spec.founding = [tree = _tree](dagda::heads::TreeNodeStore& nodes) -> State {
    auto head = std::make_shared<ShardHead>();
    head->floor = 1;
    head->root = tree->build({}, nodes);
    return head;
  };
  // Accepted by the node that makes it (design 4.2, 4.4): no node is
  // special, and the only node working accepts every write.
  spec.majority = false;
  return spec;
}

dagda::heads::MutationFactory ShardOwner::mutation(std::vector<Operation> operations, bool atomic, std::shared_ptr<Outcomes> outcomes) const {
  if (operations.empty()) throw std::invalid_argument("repository commit: no operations");
  if (operations.size() > operations_max) throw std::invalid_argument("repository commit: more operations than the bound");
  for (const auto& operation : operations) check_operation(operation);
  auto shared = std::make_shared<const std::vector<Operation>>(std::move(operations));
  return [tree = _tree, shared, atomic, outcomes](const State& parent) -> std::unique_ptr<dagda::heads::Mutation> {
    return std::make_unique<ShardMutation>(parent, tree, shared, atomic, outcomes);
  };
}

}  // namespace ilmarinen::repo
