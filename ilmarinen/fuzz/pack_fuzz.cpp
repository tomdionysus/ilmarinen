//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// A pack as a client pushes it, fed in two pieces split where the first byte
// says, then its deltas resolved. Only MalformedPack and MalformedObject (a
// collision attack) may escape; a pack that scans has its entries in order,
// each starting where the last ended, from the header to the checksum, and
// every entry resolves to an object or the whole pack is refused; and the
// writer's copy of its stored streams reads back as the same entries.

#include <map>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "dannan/encoding/zlib.h"
#include "dannan/fuzz/fuzz.h"
#include "ilmarinen/git/delta.h"
#include "ilmarinen/git/pack.h"
#include "ilmarinen/test/fixtures/table_resolver.h"

namespace {

using namespace ilmarinen::git;

void fail(const char* what) { throw std::logic_error(std::string("pack: ") + what); }

// Every stored stream of a pack that read cleanly, copied by the writer: the
// copy reads back as the same entries, each base where its base went.
void rewrite(std::span<const uint8_t> pack, const std::vector<PackEntry>& entries, const PackLimits& limits) {
  std::vector<uint8_t> copy;
  PackWriter writer(ObjectFormat::sha1, static_cast<uint32_t>(entries.size()),
                    [&](std::span<const uint8_t> bytes) { copy.insert(copy.end(), bytes.begin(), bytes.end()); });
  std::map<uint64_t, uint64_t> moved;
  for (const auto& entry : entries) {
    const auto bytes = pack.subspan(entry.offset, entry.length);
    size_t at = 0;
    while (bytes[at] & 0x80) ++at;
    ++at;
    if (entry.kind == PackEntryKind::ofs_delta) {
      while (bytes[at] & 0x80) ++at;
      ++at;
    } else if (entry.kind == PackEntryKind::ref_delta) {
      at += 20;
    }
    std::optional<uint64_t> base;
    if (entry.base_offset) base = moved.at(*entry.base_offset);
    moved[entry.offset] = writer.copy_entry(entry.kind, entry.size, base, entry.base_id, bytes.subspan(at));
  }
  writer.finish();
  PackScanner scanner(ObjectFormat::sha1, limits);
  std::vector<PackEntry> again;
  try {
    scanner.feed(copy, again);
    scanner.finish();
  } catch (const MalformedPack&) {
    fail("a copy of a pack that read cleanly does not read");
  }
  if (again.size() != entries.size()) fail("a copy with another count of entries");
  for (size_t i = 0; i < entries.size(); ++i) {
    const auto& was = entries[i];
    const auto& is = again[i];
    if (is.kind != was.kind || is.size != was.size || is.id != was.id || is.base_id != was.base_id || is.offset != moved.at(was.offset)) {
      fail("a copied entry that reads back as another");
    }
    if (was.base_offset && is.base_offset != moved.at(*was.base_offset)) fail("a copied ofs-delta whose base moved elsewhere");
  }
}

void check(std::span<const uint8_t> data) {
  if (data.empty()) return;
  const auto pack = data.subspan(1);
  const size_t split = std::min<size_t>(data[0], pack.size());
  PackLimits limits;
  limits.max_objects = 64;
  limits.max_pack_bytes = 1 << 20;
  limits.max_object_size = 1 << 20;
  limits.max_delta_depth = 8;
  try {
    PackScanner scanner(ObjectFormat::sha1, limits);
    std::vector<PackEntry> entries;
    scanner.feed(pack.first(split), entries);
    scanner.feed(pack.subspan(split), entries);
    scanner.finish();
    if (entries.size() != scanner.object_count()) fail("a finished pack short of its count");
    uint64_t at = 12;
    for (const auto& entry : entries) {
      if (entry.offset != at) fail("an entry not where the last one ended");
      at += entry.length;
      if (entry.is_delta() == entry.id.has_value()) fail("an id on a delta, or none on a whole object");
    }
    if (at + 20 != pack.size()) fail("entries that do not end at the checksum");
    const auto resolved =
        ilmarinen::repo::testing::resolve_deltas(ObjectFormat::sha1, entries, memory_reader(pack, ObjectFormat::sha1, limits.max_object_size), {}, limits);
    if (resolved.objects.size() != entries.size()) fail("a resolved pack short of its entries");
    rewrite(pack, entries, limits);
  } catch (const MalformedPack&) {
  } catch (const MalformedObject&) {
  }
}

void entry_header(std::vector<uint8_t>& out, uint8_t kind, uint64_t size) {
  uint8_t byte = static_cast<uint8_t>((kind << 4) | (size & 0x0f));
  size >>= 4;
  while (size != 0) {
    out.push_back(byte | 0x80);
    byte = size & 0x7f;
    size >>= 7;
  }
  out.push_back(byte);
}

void stream(std::vector<uint8_t>& out, std::span<const uint8_t> content) {
  const auto deflated = dannan::encoding::deflate(content);
  out.insert(out.end(), deflated.begin(), deflated.end());
}

// The split byte, then "PACK", version 2 and `count`.
std::vector<uint8_t> pack_header(uint8_t count) {
  std::vector<uint8_t> out;
  out.reserve(1024);
  for (const char byte : std::string_view("\x28PACK\0\0\0\x02\0\0\0", 12)) out.push_back(static_cast<uint8_t>(byte));
  out.push_back(count);
  return out;
}

std::vector<uint8_t> seal(std::vector<uint8_t> pack) {
  Hasher hasher(ObjectFormat::sha1);
  hasher.update(std::span(pack).subspan(1));
  const auto checksum = hasher.finish();
  pack.insert(pack.end(), checksum.raw().begin(), checksum.raw().end());
  return pack;
}

const dannan::fuzz::Registration registration("pack", check, [] {
  const std::string base_text(200, 'a');
  std::string target_text = base_text;
  target_text.replace(100, 5, "hello");
  const std::span<const uint8_t> base(reinterpret_cast<const uint8_t*>(base_text.data()), base_text.size());
  const std::span<const uint8_t> target(reinterpret_cast<const uint8_t*>(target_text.data()), target_text.size());
  const auto delta = *create_delta(base, target, 1000);
  auto empty = pack_header(0);
  auto whole = pack_header(1);
  entry_header(whole, 3, base.size());
  stream(whole, base);
  // A base, an ofs-delta on it (back to offset 12), and a ref-delta on that.
  auto deltas = pack_header(3);
  entry_header(deltas, 3, base.size());
  stream(deltas, base);
  const size_t second = deltas.size() - 1;
  entry_header(deltas, 6, delta.size());
  deltas.push_back(static_cast<uint8_t>(second - 12));
  stream(deltas, delta);
  std::string third_text = target_text;
  third_text.replace(150, 5, "world");
  const auto again = *create_delta(target, std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(third_text.data()), third_text.size()), 1000);
  entry_header(deltas, 7, again.size());
  const auto target_id = object_id(ObjectFormat::sha1, ObjectType::blob, target);
  deltas.insert(deltas.end(), target_id.raw().begin(), target_id.raw().end());
  stream(deltas, again);
  return std::vector<std::vector<uint8_t>>{seal(empty), seal(whole), seal(deltas)};
});

}  // namespace
