//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// A pack index as another node stored it. Only MalformedIndex may escape;
// an index that parses finds each of its own entries, and encodes back to
// exactly its bytes.

#include <span>
#include <stdexcept>
#include <string>
#include <vector>

#include "dannan/fuzz/fuzz.h"
#include "ilmarinen/git/pack_index.h"

namespace {

using namespace ilmarinen::git;

void fail(const char* what) { throw std::logic_error(std::string("pack index: ") + what); }

void check(std::span<const uint8_t> data) {
  try {
    const auto index = PackIndex::parse(data);
    std::vector<IndexEntry> entries;
    for (size_t at = 0; at < index.size(); ++at) {
      const auto entry = index.entry(at);
      if (index.find(entry.id) != entry) fail("an entry its own index does not find");
      entries.push_back(entry);
    }
    const auto again =
        index.multi() ? encode_multi_pack_index(index.format(), index.pack_names(), entries) : encode_pack_index(index.format(), index.pack_bytes(), entries);
    if (!std::equal(again.begin(), again.end(), data.begin(), data.end())) fail("an index that does not encode back to its bytes");
  } catch (const MalformedIndex&) {
  }
}

const dannan::fuzz::Registration registration("pack_index", check, [] {
  const auto id = [](uint8_t first) {
    std::vector<uint8_t> raw(20, 0x22);
    raw[0] = first;
    return *ObjectId::from_raw(ObjectFormat::sha1, raw);
  };
  const std::vector<PackName> packs{PackName{1}, PackName{2}};
  return std::vector<std::vector<uint8_t>>{
      encode_multi_pack_index(ObjectFormat::sha1, packs,
                              {{id(0x00), ObjectType::commit, 200, 0, 12}, {id(0x7f), ObjectType::blob, 9, 1, 4096}, {id(0xff), ObjectType::tree, 64, 0, 99}}),
      encode_pack_index(ObjectFormat::sha1, PackBytes{400, 256, {PackName{3}, PackName{4}}},
                        {{id(0x10), ObjectType::tag, 150, 0, 12}, {id(0x20), ObjectType::blob, 0, 0, 300}}),
      encode_multi_pack_index(ObjectFormat::sha256, {}, {}),
  };
});

}  // namespace
