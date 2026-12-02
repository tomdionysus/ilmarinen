//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The pack a push sends, checked as receive-pack checks it, into a
// repository holding one blob a thin pack may name as its base; fed in two
// pieces split where the first byte says. Only UnpackError may escape. A pack
// that is taken is written as it came unless it used the base, and then as a
// pack of its own whose deltas resolve without the repository; either way
// its index holds every object it stores, each of the type the check found.

#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

#include "dannan/fuzz/fuzz.h"
#include "ilmarinen/git/delta.h"
#include "ilmarinen/git/pack.h"
#include "ilmarinen/git/pack_index.h"
#include "ilmarinen/repo/received_pack.h"

namespace {

using namespace ilmarinen;
using git::ObjectFormat;
using git::ObjectType;

void fail(const char* what) { throw std::logic_error(std::string("received pack: ") + what); }

const std::string held_text(64, 'a');

const git::ObjectId& held() {
  static const auto id = git::object_id(ObjectFormat::sha1, ObjectType::blob,
                                        std::span(reinterpret_cast<const uint8_t*>(held_text.data()), held_text.size()));
  return id;
}

std::vector<uint8_t> held_bytes() { return {held_text.begin(), held_text.end()}; }

void check(std::span<const uint8_t> data) {
  if (data.empty()) return;
  const std::vector<uint8_t> pack(data.begin() + 1, data.end());
  const size_t split = std::min<size_t>(data[0], pack.size());
  repo::ReceiveLimits limits;
  limits.pack.max_objects = 64;
  limits.pack.max_pack_bytes = 1 << 20;
  limits.pack.max_object_size = 1 << 20;
  limits.pack.max_delta_depth = 8;
  limits.max_outside_bytes = 1 << 16;
  limits.spool_read_bytes = 7;
  const repo::SpoolReader spool = [&pack](uint64_t offset, size_t length) {
    if (offset > pack.size() || length > pack.size() - offset) fail("a spool read past the pack");
    return std::vector<uint8_t>(pack.begin() + static_cast<ptrdiff_t>(offset), pack.begin() + static_cast<ptrdiff_t>(offset + length));
  };
  try {
    repo::ReceivedPack received(ObjectFormat::sha1, limits);
    received.feed(std::span(pack).first(split));
    received.feed(std::span(pack).subspan(split));
    received.finish();
    for (const auto& id : received.outside_candidates()) {
      if (id == held()) received.base(id, {ObjectType::blob, held_bytes()});
    }
    received.check(spool, [](const git::ObjectId& id) -> std::optional<ObjectType> {
      if (id == held()) return ObjectType::blob;
      return std::nullopt;
    });
    for (const auto& id : received.outside_gitmodules()) {
      if (id != held()) fail("a .gitmodules blob outside the pack that the repository does not hold");
      const auto content = held_bytes();
      received.gitmodules(id, content);
    }
    std::vector<uint8_t> stored;
    const auto length = received.write(spool, [&](std::span<const uint8_t> bytes) { stored.insert(stored.end(), bytes.begin(), bytes.end()); });
    if (length != stored.size()) fail("a length that is not what was written");
    git::PackScanner scanner(ObjectFormat::sha1, limits.pack);
    std::vector<git::PackEntry> entries;
    scanner.feed(stored, entries);
    scanner.finish();
    if (entries.size() != received.object_count()) fail("a stored pack with another count than it says");
    const auto resolved = git::resolve_deltas(ObjectFormat::sha1, entries, git::memory_reader(stored, ObjectFormat::sha1, 1 << 20), {}, limits.pack);
    if (!resolved.outside_bases.empty()) fail("a stored pack that is still thin");
    // Completing a thin pack only ever adds to it.
    if (stored.size() == pack.size() && stored != pack) fail("a pack not thin, stored otherwise than it came");
    git::PackName piece{};
    const auto index = git::PackIndex::parse(received.index({length, 1 << 20, {piece}}));
    if (index.size() != received.object_count()) fail("an index short of the stored pack");
    for (const auto& object : resolved.objects) {
      const auto entry = index.find(object.id);
      if (!entry || entry->offset != object.offset || entry->type != object.type) fail("an index entry not where the stored pack has it");
      const auto type = received.type_of(object.id);
      if (object.id != held() && type != object.type) fail("a stored object of another type than the check found");
    }
  } catch (const repo::UnpackError&) {
  } catch (const git::MalformedPack&) {
    fail("a stored pack that does not read");
  }
}

std::vector<uint8_t> with_split(std::vector<uint8_t> pack) {
  pack.insert(pack.begin(), 40);
  return pack;
}

const dannan::fuzz::Registration registration("received_pack", check, [] {
  const auto bytes = [](const std::string& s) { return std::span(reinterpret_cast<const uint8_t*>(s.data()), s.size()); };
  const auto blob_id = git::object_id(ObjectFormat::sha1, ObjectType::blob, bytes(held_text));
  std::string tree = std::string("100644 f") + '\0' + std::string(reinterpret_cast<const char*>(blob_id.raw().data()), 20);
  const auto tree_id = git::object_id(ObjectFormat::sha1, ObjectType::tree, bytes(tree));
  const std::string commit = "tree " + tree_id.hex() +
                             "\nauthor A <a@example.com> 1700000000 +0000\ncommitter C <c@example.com> 1700000000 +0000\n\nmessage\n";
  std::vector<uint8_t> whole;
  git::PackWriter a(ObjectFormat::sha1, 3, [&](std::span<const uint8_t> b) { whole.insert(whole.end(), b.begin(), b.end()); });
  a.add_object(ObjectType::commit, bytes(commit));
  a.add_object(ObjectType::tree, bytes(tree));
  a.add_object(ObjectType::blob, bytes(held_text));
  a.finish();
  std::string next = held_text;
  next.replace(10, 5, "hello");
  std::vector<uint8_t> thin;
  git::PackWriter b(ObjectFormat::sha1, 1, [&](std::span<const uint8_t> x) { thin.insert(thin.end(), x.begin(), x.end()); });
  b.add_ref_delta(blob_id, *git::create_delta(bytes(held_text), bytes(next), 1000));
  b.finish();
  return std::vector<std::vector<uint8_t>>{with_split(whole), with_split(thin)};
});

}  // namespace
