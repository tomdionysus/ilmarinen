//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// A pack's deltas resolved from a list to a list, for a test or a fuzz target
// that has its entries in memory, and the tables a test gives a received pack: the product's one resolver
// (repo/pack_resolver.h) over tables on the fake spool, their buffers a few
// records long, so that all but the smallest packs go through the files.

#include <algorithm>
#include <span>
#include <vector>

#include "ilmarinen/git/pack.h"
#include "ilmarinen/repo/pack_resolver.h"
#include "ilmarinen/repo/pack_tables.h"
#include "ilmarinen/test/fixtures/memory_spool.h"

namespace ilmarinen::repo::testing {

// Tables that spill after a few records.
inline SpoolTableOptions small_tables() { return {.buffer_bytes = 256, .window_bytes = 128, .fence_records = 4}; }

// A spool in memory with room for everything, for one received pack.
struct TestTables {
  MemorySpool files;
  SpoolRoom room{files, "/spool", 0};
  TableSpace space{files, room, "/spool/push-test", small_tables()};
};

// The objects in the pack's order.
inline git::ResolvedPack resolve_deltas(git::ObjectFormat format, std::span<const git::PackEntry> entries, const git::EntryReader& reader,
                                        const git::BaseLookup& lookup, const git::PackLimits& limits, const git::ObjectVisitor& visitor = {}) {
  TestTables tables;
  const auto& space = tables.space;
  PackEntries scanned(format, space);
  for (const auto& entry : entries) scanned.append(entry);
  scanned.seal();
  PackObjects objects(format, space);
  git::ResolvedPack out;
  out.outside_bases = resolve_pack(scanned, objects, reader, lookup, limits, visitor);
  PackObjects::Reader resolved(objects);
  for (uint64_t index = 0; index < objects.size(); ++index) out.objects.push_back(resolved.at(index));
  std::sort(out.objects.begin(), out.objects.end(), [](const git::ResolvedObject& a, const git::ResolvedObject& b) { return a.offset < b.offset; });
  return out;
}

}  // namespace ilmarinen::repo::testing
