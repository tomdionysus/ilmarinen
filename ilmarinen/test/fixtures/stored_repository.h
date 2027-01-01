//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// A small repository stored whole in one pack, with its index and a Locator
// over it, for the commands over stored packs (fetch_command.h, ls_refs.h):
//
//   c1 <- c2 <- c3, each adding a file; an annotated tag `tag` on c3, and
//   `tag2` on `tag`;
//   an orphan branch `orphan` (no parent, newest);
//   late <- old <- c2, where `old` is dated before every commit of the main line.
//
// Its reachability index (repo/reach_view.h), bitmaps at every ref's id, the
// one built before c3, its tags and `late` were pushed, and
// the pack with some entries' bytes zeroed, so that reading them fails.

#include <gtest/gtest.h>

#include <algorithm>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "ilmarinen/git/object.h"
#include "ilmarinen/git/pack.h"
#include "ilmarinen/git/pack_index.h"
#include "ilmarinen/repo/locator.h"
#include "ilmarinen/repo/reach_builder.h"
#include "ilmarinen/repo/reach_view.h"
#include "ilmarinen/repo/walk.h"

namespace ilmarinen::repo::testing {

// Answers what `command` asks for with `answer(command, asked)` until it
// finishes. A command that stops asking unfinished, or is still asking after
// `rounds`, fails the test, so a caller that reads what the command wrote
// need not check finished() itself.
template <class Command, class Answer>
void answer_until_finished(Command& command, Answer answer, int rounds) {
  for (int round = 0; round < rounds && !command.finished(); ++round) {
    const auto asked = command.requests();
    if (asked.empty()) break;
    for (const auto& each : asked) answer(command, each);
  }
  EXPECT_TRUE(command.finished()) << "the command never finished: it stopped asking, or was still asking after " << rounds << " rounds";
}

struct StoredRepository {
  static constexpr git::ObjectFormat sha1 = git::ObjectFormat::sha1;

  std::vector<std::pair<git::ObjectType, std::string>> objects;
  git::ObjectId blob1 = git::ObjectId::null(sha1), blob2 = blob1, blob3 = blob1, t1 = blob1, t2 = blob1, t3 = blob1, c1 = blob1, c2 = blob1, c3 = blob1;
  git::ObjectId orphan = blob1, old = blob1, late = blob1, tag = blob1, tag2 = blob1;
  std::vector<uint8_t> pack;
  std::optional<git::PackIndex> index;
  git::PackName name{};

  git::ObjectId add(git::ObjectType type, const std::string& content) {
    objects.emplace_back(type, content);
    return git::object_id(sha1, type, std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(content.data()), content.size()));
  }

  static std::string entry(const std::string& mode, const std::string& file, const git::ObjectId& id) {
    return mode + " " + file + std::string(1, '\0') + std::string(reinterpret_cast<const char*>(id.raw().data()), id.raw().size());
  }

  static std::string commit(const git::ObjectId& tree, const std::optional<git::ObjectId>& parent, int64_t time) {
    std::string out = "tree " + tree.hex() + "\n";
    if (parent) out += "parent " + parent->hex() + "\n";
    const std::string who = "A U Thor <author@example.com> " + std::to_string(time) + " +0000\n";
    return out + "author " + who + "committer " + who + "\nm\n";
  }

  StoredRepository() {
    name.fill(7);
    blob1 = add(git::ObjectType::blob, "one\n");
    blob2 = add(git::ObjectType::blob, "two\n");
    blob3 = add(git::ObjectType::blob, "three\n");
    t1 = add(git::ObjectType::tree, entry("100644", "a", blob1));
    t2 = add(git::ObjectType::tree, entry("100644", "a", blob1) + entry("100644", "b", blob2));
    t3 = add(git::ObjectType::tree, entry("100644", "a", blob1) + entry("100644", "b", blob2) + entry("100644", "c", blob3));
    c1 = add(git::ObjectType::commit, commit(t1, std::nullopt, 1700000100));
    c2 = add(git::ObjectType::commit, commit(t2, c1, 1700000200));
    c3 = add(git::ObjectType::commit, commit(t3, c2, 1700000300));
    orphan = add(git::ObjectType::commit, commit(t1, std::nullopt, 1700000400));
    old = add(git::ObjectType::commit, commit(t2, c2, 1700000050));
    late = add(git::ObjectType::commit, commit(t3, old, 1700000500));
    tag = add(git::ObjectType::tag, "object " + c3.hex() + "\ntype commit\ntag v3\ntagger A U Thor <author@example.com> 1700000300 +0000\n\nt\n");
    tag2 = add(git::ObjectType::tag, "object " + tag.hex() + "\ntype tag\ntag v3-again\ntagger A U Thor <author@example.com> 1700000300 +0000\n\nt\n");
    git::PackWriter writer(sha1, static_cast<uint32_t>(objects.size()), [&](std::span<const uint8_t> b) { pack.insert(pack.end(), b.begin(), b.end()); });
    for (const auto& [type, content] : objects)
      writer.add_object(type, std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(content.data()), content.size()));
    writer.finish();
    git::PackScanner scanner(sha1, {});
    std::vector<git::PackEntry> entries;
    scanner.feed(pack, entries);
    const auto resolved = git::resolve_deltas(sha1, entries, git::memory_reader(pack, sha1, 1 << 20), {}, {});
    index = git::PackIndex::parse(git::index_of(sha1, resolved, git::PackBytes{pack.size(), 1 << 24, {name}}));
  }

  Locator locator() const { return Locator(sha1, {name}, {}, {{name, &*index}}); }
  std::vector<git::IndexedPack> packs() const { return {{name, &*index}}; }

  std::optional<Looked> looked(const git::ObjectId& id) const {
    for (const auto& [type, content] : objects) {
      const std::span<const uint8_t> bytes(reinterpret_cast<const uint8_t*>(content.data()), content.size());
      if (git::object_id(sha1, type, bytes) == id) return Looked{type, bytes.size(), std::vector<uint8_t>(bytes.begin(), bytes.end())};
    }
    return std::nullopt;
  }

  // The reachability index over the pack, its bitmaps at every ref's id,
  // bound to the multi-pack index of the one pack.
  std::shared_ptr<const ReachView> reach() const { return reach_over(*index, {c3, late, orphan, tag, tag2}); }

  // As it was before c3, its tags and `late` were pushed: those and what came
  // with them (t3, blob3) are outside it, as in a pack pushed since the build.
  std::shared_ptr<const ReachView> stale_reach() const {
    const std::vector<git::ObjectId> since{c3, late, tag, tag2, t3, blob3};
    std::vector<git::IndexEntry> entries;
    for (size_t at = 0; at < index->size(); ++at) {
      const auto entry = index->entry(at);
      if (std::find(since.begin(), since.end(), entry.id) == since.end()) entries.push_back(entry);
    }
    return reach_over(git::PackIndex::parse(git::encode_pack_index(sha1, index->pack_bytes(), std::move(entries))), {c2, old, orphan});
  }

  std::shared_ptr<const ReachView> reach_over(const git::PackIndex& over, std::vector<git::ObjectId> tips) const {
    const std::vector<git::IndexedPack> indexed{{name, &over}};
    auto midx = std::make_shared<const git::PackIndex>(git::PackIndex::parse(git::multi_pack_index_of(sha1, indexed)));
    git::PackName midx_name{};
    midx_name.fill(9);
    ReachBuilder builder(midx.get(), midx_name, std::move(tips));
    answer_until_finished(builder, [&](ReachBuilder& b, const git::ObjectId& id) { b.supply(id, looked(id)); }, 1000);
    return std::make_shared<const ReachView>(builder.index(), midx, midx_name);
  }

  // The pack with every byte of the entries of `ids` zeroed.
  std::vector<uint8_t> without(const std::vector<git::ObjectId>& ids) const {
    std::vector<uint64_t> starts;
    for (size_t at = 0; at < index->size(); ++at) starts.push_back(index->entry(at).offset);
    // The trailer's checksum ends the last entry.
    starts.push_back(pack.size() - git::raw_size(sha1));
    std::sort(starts.begin(), starts.end());
    std::vector<uint8_t> out = pack;
    for (const auto& id : ids) {
      const uint64_t start = index->find(id)->offset;
      const uint64_t end = *std::upper_bound(starts.begin(), starts.end(), start);
      std::fill(out.begin() + static_cast<ptrdiff_t>(start), out.begin() + static_cast<ptrdiff_t>(end), 0);
    }
    return out;
  }

  // Whether `failure`, a StoredPackError's message, names the entry of one of
  // `ids`: a read of the pack `without` them failed where it was damaged.
  bool names_entry_of(std::string_view failure, const std::vector<git::ObjectId>& ids) const {
    return std::any_of(ids.begin(), ids.end(), [&](const git::ObjectId& id) {
      return failure.find("offset " + std::to_string(index->find(id)->offset) + ")") != std::string_view::npos;
    });
  }

  // Answers every range a command asks for until it finishes; one left
  // unfinished fails the test.
  template <class Command>
  void run(Command& command) {
    answer_until_finished(
        command, [&](Command& c, const auto& range) { c.supply(range, std::span<const uint8_t>(pack).subspan(range.offset, range.length)); }, 10000);
  }
};

}  // namespace ilmarinen::repo::testing
