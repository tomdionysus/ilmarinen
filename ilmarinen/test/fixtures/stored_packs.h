//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// Two stored packs in memory, with their own indexes and a Locator over them,
// and the store's side of the sans-IO readers (object_reader.h,
// fetch_pack.h): every range asked for answered from the bytes.
//
//   older: b0, a whole blob of 3000 bytes, and d1, an ofs-delta on it;
//   newer: d2, a ref-delta on d1 (in the older pack), and t, a whole tree.

#include <map>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

#include "ilmarinen/git/delta.h"
#include "ilmarinen/git/object.h"
#include "ilmarinen/git/pack.h"
#include "ilmarinen/git/pack_index.h"
#include "ilmarinen/repo/locator.h"

namespace ilmarinen::repo::testing {

inline std::span<const uint8_t> as_bytes(const std::string& text) { return {reinterpret_cast<const uint8_t*>(text.data()), text.size()}; }

inline git::PackName pack_name(uint8_t n) {
  git::PackName out{};
  out.fill(n);
  return out;
}

struct StoredPacks {
  static constexpr git::ObjectFormat sha1 = git::ObjectFormat::sha1;

  std::string v0 = std::string(3000, 'a');
  std::string v1 = [this] {
    auto s = v0;
    s.replace(1000, 5, "hello");
    return s;
  }();
  std::string v2 = [this] {
    auto s = v1;
    s.replace(2000, 5, "world");
    return s;
  }();
  git::ObjectId b0 = git::object_id(sha1, git::ObjectType::blob, as_bytes(v0));
  git::ObjectId d1 = git::object_id(sha1, git::ObjectType::blob, as_bytes(v1));
  git::ObjectId d2 = git::object_id(sha1, git::ObjectType::blob, as_bytes(v2));
  std::string tree_bytes = std::string("100644 f") + '\0' + std::string(reinterpret_cast<const char*>(b0.raw().data()), 20);
  git::ObjectId t = git::object_id(sha1, git::ObjectType::tree, as_bytes(tree_bytes));

  git::PackName older = pack_name(1), newer = pack_name(2);
  std::map<git::PackName, std::vector<uint8_t>> bytes;
  std::vector<git::PackIndex> indexes;  // older, newer

  StoredPacks() {
    std::vector<uint8_t> a;
    git::PackWriter wa(sha1, 2, [&](std::span<const uint8_t> b) { a.insert(a.end(), b.begin(), b.end()); });
    const auto at = wa.add_object(git::ObjectType::blob, as_bytes(v0));
    wa.add_ofs_delta(at, *git::create_delta(as_bytes(v0), as_bytes(v1), 1000));
    wa.finish();
    std::vector<uint8_t> b;
    git::PackWriter wb(sha1, 2, [&](std::span<const uint8_t> x) { b.insert(b.end(), x.begin(), x.end()); });
    wb.add_ref_delta(d1, *git::create_delta(as_bytes(v1), as_bytes(v2), 1000));
    wb.add_object(git::ObjectType::tree, as_bytes(tree_bytes));
    wb.finish();
    bytes[older] = a;
    bytes[newer] = b;
    indexes.push_back(index(a, older, {}));
    indexes.push_back(index(b, newer, [this](const git::ObjectId& id) -> std::optional<git::OutsideObject> {
      if (id == d1) return git::OutsideObject{git::ObjectType::blob, std::vector<uint8_t>(v1.begin(), v1.end())};
      return std::nullopt;
    }));
  }

  static git::PackIndex index(const std::vector<uint8_t>& pack, git::PackName piece, const git::BaseLookup& lookup) {
    git::PackScanner scanner(sha1, {});
    std::vector<git::PackEntry> entries;
    scanner.feed(pack, entries);
    const auto resolved = git::resolve_deltas(sha1, entries, git::memory_reader(pack, sha1, 1 << 20), lookup, {});
    return git::PackIndex::parse(git::index_of(sha1, resolved, git::PackBytes{pack.size(), 1 << 24, {piece}}));
  }

  Locator locator() const { return Locator(sha1, {newer, older}, {}, {{newer, &indexes[1]}, {older, &indexes[0]}}); }
  // Newest first, as the snapshot holds them.
  std::vector<git::IndexedPack> packs() const { return {{newer, &indexes[1]}, {older, &indexes[0]}}; }

  // Answers every range a reader asks for until it asks for none.
  template <class Reader>
  void run(Reader& reader) {
    for (int round = 0; round < 10000; ++round) {
      const auto ranges = reader.requests();
      if (ranges.empty()) return;
      for (const auto& range : ranges) {
        const auto& all = bytes.at(range.pack);
        if (range.offset + range.length > all.size()) throw std::logic_error("stored packs: a range past the pack");
        reader.supply(range, std::span<const uint8_t>(all).subspan(range.offset, range.length));
      }
    }
  }
};

}  // namespace ilmarinen::repo::testing
