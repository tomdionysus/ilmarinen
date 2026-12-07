//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// A stored pack entry's header, read at random as a fetch reads it. The
// first byte picks the format and the next two the entry's offset; the rest
// is the entry. Only MalformedPack may escape; a header that parses lies
// within its bytes and max_entry_header, names a base inside the pack before
// it, and parses the same from exactly its own bytes.

#include <span>
#include <stdexcept>
#include <string>
#include <vector>

#include "dannan/fuzz/fuzz.h"
#include "ilmarinen/git/pack.h"

namespace {

using namespace ilmarinen::git;

void fail(const char* what) { throw std::logic_error(std::string("pack entry: ") + what); }

void check(std::span<const uint8_t> data) {
  if (data.size() < 3) return;
  const auto format = (data[0] & 1) ? ObjectFormat::sha256 : ObjectFormat::sha1;
  const uint64_t offset = 12 + ((uint64_t{data[1]} << 8) | data[2]);
  const auto bytes = data.subspan(3);
  try {
    const auto header = parse_entry_header(format, offset, bytes);
    if (!header) return;
    if (header->length == 0 || header->length > bytes.size() || header->length > max_entry_header) fail("a length outside its bytes");
    if (header->base_offset && (*header->base_offset >= offset || *header->base_offset < 12)) fail("a base outside the pack before it");
    if (header->base_id && header->base_id->format() != format) fail("a base of another format");
    const auto again = parse_entry_header(format, offset, bytes.first(header->length));
    if (!again || again->kind != header->kind || again->size != header->size || again->base_offset != header->base_offset ||
        again->base_id != header->base_id || again->length != header->length)
      fail("a header that reads otherwise from its own bytes");
  } catch (const MalformedPack&) {
  }
}

const dannan::fuzz::Registration registration("pack_entry", check, [] {
  std::vector<uint8_t> ref{0, 0, 100, 0x75};
  ref.insert(ref.end(), 20, 0x33);
  ref.push_back(0x78);
  return std::vector<std::vector<uint8_t>>{
      {0, 0, 0, 0x95, 0x0a, 0x78, 0x9c},  // a blob of 165 bytes, its stream after
      {0, 0, 100, 0x61, 0x58},            // an ofs-delta on the first entry
      {0, 1, 0, 0xe3, 0x81, 0x01, 0x1f},  // a ref-delta short of its id
      ref,                                // a ref-delta with its id
      {1, 0, 0, 0x50},                    // type 5
  };
});

}  // namespace
