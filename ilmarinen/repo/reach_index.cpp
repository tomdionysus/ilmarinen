//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/repo/reach_index.h"

#include <algorithm>
#include <array>
#include <string>

namespace ilmarinen::repo {

namespace {

constexpr std::array<uint8_t, 4> magic{'I', 'L', 'R', 'X'};
constexpr size_t name_size = std::tuple_size_v<git::PackName>;
constexpr size_t header = 4 + 4 + 1 + 3 + name_size + 4;
// A commit's position, tree, generation, time and parent count.
constexpr size_t commit_size = 4 + 4 + 4 + 8 + 4;
// A bitmap's position and coded length.
constexpr size_t bitmap_size = 4 + 4;

void put32(std::vector<uint8_t>& out, uint32_t value) {
  for (int shift = 24; shift >= 0; shift -= 8) out.push_back(static_cast<uint8_t>(value >> shift));
}

void put64(std::vector<uint8_t>& out, uint64_t value) {
  for (int shift = 56; shift >= 0; shift -= 8) out.push_back(static_cast<uint8_t>(value >> shift));
}

// Reads the bytes in order, every read checked against what is left.
class Reader {
 public:
  explicit Reader(std::span<const uint8_t> bytes) : _bytes(bytes) {}

  std::span<const uint8_t> take(size_t count) {
    if (_bytes.size() - _at < count) throw MalformedReach("reach index: cut short");
    const auto out = _bytes.subspan(_at, count);
    _at += count;
    return out;
  }
  uint64_t number(size_t width) {
    uint64_t value = 0;
    for (const uint8_t byte : take(width)) value = (value << 8) | byte;
    return value;
  }
  uint32_t u32() { return static_cast<uint32_t>(number(4)); }
  uint64_t u64() { return number(8); }
  // Whether `count` items of `size` bytes each could still follow.
  bool room(uint64_t count, size_t size) const { return count <= (_bytes.size() - _at) / size; }
  bool done() const { return _at == _bytes.size(); }

 private:
  std::span<const uint8_t> _bytes;
  size_t _at = 0;
};

// Why `index` is not one version 1 allows, or nullptr.
const char* fault(const ReachIndex& index) {
  if (index.format != git::ObjectFormat::sha1 && index.format != git::ObjectFormat::sha256) return "an unknown object format";
  if (index.order.size() > reach_outside) return "too many objects";
  const auto objects = static_cast<uint32_t>(index.order.size());
  std::vector<bool> seen(objects, false);
  for (const uint32_t entry : index.order) {
    if (entry >= objects) return "an order entry past the objects";
    if (seen[entry]) return "an order entry twice";
    seen[entry] = true;
  }
  if (index.commits.size() >= reach_outside) return "too many commits";
  for (size_t at = 0; at < index.commits.size(); ++at) {
    const auto& commit = index.commits[at];
    if (commit.position >= objects || commit.tree >= objects) return "a commit or tree past the objects";
    if (at > 0 && commit.position <= index.commits[at - 1].position) return "commits not by increasing position";
    uint32_t highest = 0;
    for (const uint32_t parent : commit.parents) {
      if (parent == reach_outside) continue;
      if (parent >= index.commits.size()) return "a parent that is not a commit held";
      highest = std::max(highest, index.commits[parent].generation);
    }
    // Equal at every commit, the generations also refuse a cycle.
    if (highest == reach_outside - 1 || commit.generation != highest + 1) return "a generation its parents do not give";
  }
  for (size_t at = 0; at < index.bitmaps.size(); ++at) {
    const auto& bitmap = index.bitmaps[at];
    if (bitmap.position >= objects) return "a bitmap past the objects";
    if (at > 0 && bitmap.position <= index.bitmaps[at - 1].position) return "bitmaps not by increasing position";
    if (bitmap.coded.size() > reach_outside) return "a bitmap too long";
    try {
      check_bitmap(bitmap.coded, objects);
    } catch (const MalformedBitmap&) {
      return "a bitmap not coded as a set of the objects";
    }
  }
  return nullptr;
}

}  // namespace

std::vector<uint8_t> encode_reach_index(const ReachIndex& index) {
  if (const char* why = fault(index)) throw std::invalid_argument(std::string("reach index: ") + why);
  std::vector<uint8_t> out(magic.begin(), magic.end());
  put32(out, reach_index_version);
  out.push_back(index.format == git::ObjectFormat::sha1 ? 1 : 2);
  out.insert(out.end(), 3, 0);
  out.insert(out.end(), index.midx.begin(), index.midx.end());
  put32(out, static_cast<uint32_t>(index.order.size()));
  for (const uint32_t entry : index.order) put32(out, entry);
  put32(out, static_cast<uint32_t>(index.commits.size()));
  for (const auto& commit : index.commits) {
    put32(out, commit.position);
    put32(out, commit.tree);
    put32(out, commit.generation);
    put64(out, commit.time);
    put32(out, static_cast<uint32_t>(commit.parents.size()));
  }
  for (const auto& commit : index.commits)
    for (const uint32_t parent : commit.parents) put32(out, parent);
  put32(out, static_cast<uint32_t>(index.bitmaps.size()));
  for (const auto& bitmap : index.bitmaps) {
    put32(out, bitmap.position);
    put32(out, static_cast<uint32_t>(bitmap.coded.size()));
  }
  for (const auto& bitmap : index.bitmaps) out.insert(out.end(), bitmap.coded.begin(), bitmap.coded.end());
  return out;
}

ReachIndex parse_reach_index(std::span<const uint8_t> bytes) {
  if (bytes.size() < header) throw MalformedReach("reach index: shorter than its header");
  Reader in(bytes);
  const auto start = in.take(magic.size());
  if (!std::equal(start.begin(), start.end(), magic.begin())) throw MalformedReach("reach index: not one");
  if (const uint32_t version = in.u32(); version != reach_index_version)
    throw MalformedReach("reach index: version " + std::to_string(version) + ", expected " + std::to_string(reach_index_version));
  ReachIndex out;
  const uint8_t format = in.take(1)[0];
  if (format != 1 && format != 2) throw MalformedReach("reach index: an unknown object format");
  out.format = format == 1 ? git::ObjectFormat::sha1 : git::ObjectFormat::sha256;
  const auto zeros = in.take(3);
  if (std::any_of(zeros.begin(), zeros.end(), [](uint8_t byte) { return byte != 0; })) throw MalformedReach("reach index: reserved bytes set");
  const auto midx = in.take(name_size);
  std::copy(midx.begin(), midx.end(), out.midx.begin());

  const uint32_t objects = in.u32();
  if (!in.room(objects, 4)) throw MalformedReach("reach index: cut short in its order");
  out.order.reserve(objects);
  for (uint32_t at = 0; at < objects; ++at) out.order.push_back(in.u32());

  const uint32_t commits = in.u32();
  if (!in.room(commits, commit_size)) throw MalformedReach("reach index: cut short in its commits");
  out.commits.resize(commits);
  std::vector<uint32_t> parent_counts(commits);
  for (uint32_t at = 0; at < commits; ++at) {
    auto& commit = out.commits[at];
    commit.position = in.u32();
    commit.tree = in.u32();
    commit.generation = in.u32();
    commit.time = in.u64();
    parent_counts[at] = in.u32();
  }
  for (uint32_t at = 0; at < commits; ++at) {
    if (!in.room(parent_counts[at], 4)) throw MalformedReach("reach index: cut short in its parents");
    auto& parents = out.commits[at].parents;
    parents.reserve(parent_counts[at]);
    for (uint32_t index = 0; index < parent_counts[at]; ++index) parents.push_back(in.u32());
  }

  const uint32_t bitmaps = in.u32();
  if (!in.room(bitmaps, bitmap_size)) throw MalformedReach("reach index: cut short in its bitmaps");
  out.bitmaps.resize(bitmaps);
  std::vector<uint32_t> lengths(bitmaps);
  for (uint32_t at = 0; at < bitmaps; ++at) {
    out.bitmaps[at].position = in.u32();
    lengths[at] = in.u32();
  }
  for (uint32_t at = 0; at < bitmaps; ++at) {
    const auto coded = in.take(lengths[at]);
    out.bitmaps[at].coded.assign(coded.begin(), coded.end());
  }
  if (!in.done()) throw MalformedReach("reach index: bytes after its end");
  check_reach_index(out);
  return out;
}

void check_reach_index(const ReachIndex& index) {
  if (const char* why = fault(index)) throw MalformedReach(std::string("reach index: ") + why);
}

}  // namespace ilmarinen::repo
