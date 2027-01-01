//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The pack a push sends (design, sections 4.1 and 6.2; git-index-pack(1),
// --strict and --fix-thin; git-fsck(1), "FSCK MESSAGES"):
// - a pack is stored byte for byte as it came, and indexed where it went;
// - a thin pack is completed with the bases it used, from the repository,
//   as whole objects after its entries, its count and checksum made again,
//   and a base the repository does not hold refuses it;
// - the outside bases are bounded;
// - a finding of error severity refuses the pack, a warning does not;
// - every object a commit, tree or tag names is in the pack or the
//   repository, of the type named; a gitlink is not followed;
// - a .gitmodules blob is checked, in the pack or once read from the
//   repository;
// - a malformed pack is refused as an unpack error.

#include <gtest/gtest.h>

#include <map>
#include <optional>
#include <span>
#include <string>
#include <tuple>
#include <vector>

#include "ilmarinen/git/delta.h"
#include "ilmarinen/git/object.h"
#include "ilmarinen/git/pack.h"
#include "ilmarinen/git/pack_index.h"
#include "ilmarinen/repo/received_pack.h"

namespace ilmarinen::repo {
namespace {

using git::ObjectFormat;
using git::ObjectId;
using git::ObjectType;

constexpr auto sha1 = ObjectFormat::sha1;

std::span<const uint8_t> bytes_of(const std::string& text) { return {reinterpret_cast<const uint8_t*>(text.data()), text.size()}; }
ObjectId id_of(ObjectType type, const std::string& content) { return git::object_id(sha1, type, bytes_of(content)); }

std::string tree_text(const std::vector<std::tuple<std::string, std::string, ObjectId>>& entries) {
  std::string out;
  for (const auto& [mode, name, id] : entries) {
    out += mode + " " + name + '\0';
    out.append(reinterpret_cast<const char*>(id.raw().data()), id.raw().size());
  }
  return out;
}

std::string commit_text(const ObjectId& tree, const std::vector<ObjectId>& parents = {}, bool author = true) {
  std::string out = "tree " + tree.hex() + "\n";
  for (const auto& parent : parents) out += "parent " + parent.hex() + "\n";
  if (author) out += "author A U Thor <author@example.com> 1700000000 +0000\n";
  out += "committer C O Mitter <committer@example.com> 1700000000 +0000\n\nmessage\n";
  return out;
}

// A pack written by git's writer, each entry's offset kept.
struct Built {
  std::vector<uint8_t> bytes;
  std::vector<uint64_t> offsets;
};

struct Builder {
  std::vector<uint8_t> bytes;
  git::PackWriter writer;
  std::vector<uint64_t> offsets;
  explicit Builder(uint32_t count) : writer(sha1, count, [this](std::span<const uint8_t> b) { bytes.insert(bytes.end(), b.begin(), b.end()); }) {}
  uint64_t add(ObjectType type, const std::string& content) {
    offsets.push_back(writer.add_object(type, bytes_of(content)));
    return offsets.back();
  }
  uint64_t add_ofs(uint64_t base, const std::string& from, const std::string& to) {
    offsets.push_back(writer.add_ofs_delta(base, *git::create_delta(bytes_of(from), bytes_of(to), 1 << 20)));
    return offsets.back();
  }
  uint64_t add_ref(const ObjectId& base, const std::string& from, const std::string& to) {
    offsets.push_back(writer.add_ref_delta(base, *git::create_delta(bytes_of(from), bytes_of(to), 1 << 20)));
    return offsets.back();
  }
  Built done() {
    writer.finish();
    return {bytes, offsets};
  }
};

SpoolReader spool_of(const std::vector<uint8_t>& pack) {
  return [&pack](uint64_t offset, size_t length) {
    if (offset > pack.size() || length > pack.size() - offset) throw std::out_of_range("spool: past the pack");
    return std::vector<uint8_t>(pack.begin() + static_cast<ptrdiff_t>(offset), pack.begin() + static_cast<ptrdiff_t>(offset + length));
  };
}

// The repository's objects by id: what a Presence answers from.
Presence holding(std::map<ObjectId, ObjectType> held) {
  return [held = std::move(held)](const ObjectId& id) -> std::optional<ObjectType> {
    const auto found = held.find(id);
    if (found == held.end()) return std::nullopt;
    return found->second;
  };
}

// Fed in two pieces, as the transport hands it over.
void feed(ReceivedPack& received, const std::vector<uint8_t>& pack) {
  const size_t split = pack.size() / 3;
  received.feed(std::span(pack).first(split));
  received.feed(std::span(pack).subspan(split));
  received.finish();
}

std::vector<uint8_t> written(ReceivedPack& received, const std::vector<uint8_t>& pack, uint64_t* length = nullptr) {
  std::vector<uint8_t> out;
  const auto n = received.write(spool_of(pack), [&](std::span<const uint8_t> b) { out.insert(out.end(), b.begin(), b.end()); });
  if (length) *length = n;
  return out;
}

const std::string v0 = std::string(3000, 'a');
const std::string v1 = [] {
  auto s = v0;
  s.replace(1000, 5, "hello");
  return s;
}();
const std::string v2 = [] {
  auto s = v1;
  s.replace(2000, 5, "world");
  return s;
}();

TEST(ReceivedPack, StoresAWholePackAsItCameAndIndexesWhereItWent) {
  const auto tree = tree_text({{"100644", "f", id_of(ObjectType::blob, v0)}});
  const auto commit = commit_text(id_of(ObjectType::tree, tree));
  Builder builder(3);
  builder.add(ObjectType::commit, commit);
  builder.add(ObjectType::tree, tree);
  builder.add(ObjectType::blob, v0);
  const auto pack = builder.done();

  ReceivedPack received(sha1);
  feed(received, pack.bytes);
  EXPECT_TRUE(received.outside_candidates().empty());
  received.check(spool_of(pack.bytes), holding({}));
  EXPECT_EQ(received.type_of(id_of(ObjectType::commit, commit)), ObjectType::commit);
  EXPECT_EQ(received.type_of(id_of(ObjectType::blob, v0)), ObjectType::blob);
  EXPECT_EQ(received.type_of(id_of(ObjectType::blob, v1)), std::nullopt);
  EXPECT_EQ(received.object_count(), 3u);

  uint64_t length = 0;
  EXPECT_EQ(written(received, pack.bytes, &length), pack.bytes);
  EXPECT_EQ(length, pack.bytes.size());
  git::PackName piece{};
  piece.fill(7);
  const auto index = git::PackIndex::parse(received.index({length, 1 << 20, {piece}}));
  ASSERT_EQ(index.size(), 3u);
  EXPECT_EQ(index.pack_bytes().length, length);
  EXPECT_EQ(index.find(id_of(ObjectType::commit, commit))->offset, pack.offsets[0]);
  EXPECT_EQ(index.find(id_of(ObjectType::tree, tree))->offset, pack.offsets[1]);
  EXPECT_EQ(index.find(id_of(ObjectType::blob, v0))->offset, pack.offsets[2]);
}

TEST(ReceivedPack, CompletesAThinPackWithTheBaseItUsed) {
  const auto b0 = id_of(ObjectType::blob, v0);
  const auto d1 = id_of(ObjectType::blob, v1);
  const auto tree = tree_text({{"100644", "f", d1}});
  const auto commit = commit_text(id_of(ObjectType::tree, tree));
  Builder builder(3);
  builder.add(ObjectType::commit, commit);
  builder.add(ObjectType::tree, tree);
  builder.add_ref(b0, v0, v1);
  const auto pack = builder.done();

  ReceivedPack received(sha1);
  feed(received, pack.bytes);
  EXPECT_EQ(received.outside_candidates(), std::vector<ObjectId>{b0});
  received.base(b0, {ObjectType::blob, std::vector<uint8_t>(v0.begin(), v0.end())});
  received.check(spool_of(pack.bytes), holding({{b0, ObjectType::blob}}));
  EXPECT_EQ(received.type_of(d1), ObjectType::blob);
  EXPECT_EQ(received.type_of(b0), std::nullopt);
  EXPECT_EQ(received.object_count(), 4u);

  uint64_t length = 0;
  const auto completed = written(received, pack.bytes, &length);
  EXPECT_EQ(length, completed.size());
  // A pack of its own: four objects, its checksum good, every delta resolving
  // without the repository.
  git::PackScanner scanner(sha1, {});
  std::vector<git::PackEntry> entries;
  scanner.feed(completed, entries);
  ASSERT_NO_THROW(scanner.finish());
  ASSERT_EQ(entries.size(), 4u);
  EXPECT_EQ(entries[3].id, b0);
  EXPECT_EQ(entries[3].offset, pack.bytes.size() - 20);
  const auto resolved = git::resolve_deltas(sha1, entries, git::memory_reader(completed, sha1, 1 << 20), {}, {});
  EXPECT_TRUE(resolved.outside_bases.empty());
  // The received entries are where they were.
  EXPECT_TRUE(std::equal(pack.bytes.begin() + 12, pack.bytes.end() - 20, completed.begin() + 12));

  git::PackName piece{};
  const auto index = git::PackIndex::parse(received.index({length, 1 << 20, {piece}}));
  ASSERT_EQ(index.size(), 4u);
  EXPECT_EQ(index.find(b0)->offset, pack.bytes.size() - 20);
  EXPECT_EQ(index.find(d1)->offset, pack.offsets[2]);
}

TEST(ReceivedPack, RefusesAThinPackWhoseBaseTheRepositoryLacks) {
  const auto b0 = id_of(ObjectType::blob, v0);
  Builder builder(1);
  builder.add_ref(b0, v0, v1);
  const auto pack = builder.done();
  ReceivedPack received(sha1);
  feed(received, pack.bytes);
  EXPECT_EQ(received.outside_candidates(), std::vector<ObjectId>{b0});
  EXPECT_THROW(received.check(spool_of(pack.bytes), holding({})), UnpackError);
}

TEST(ReceivedPack, NeedsNothingForABaseThatIsADeltaInThePack) {
  const auto d1 = id_of(ObjectType::blob, v1);
  Builder builder(3);
  const auto at = builder.add(ObjectType::blob, v0);
  builder.add_ofs(at, v0, v1);
  builder.add_ref(d1, v1, v2);
  const auto pack = builder.done();
  ReceivedPack received(sha1);
  feed(received, pack.bytes);
  EXPECT_EQ(received.outside_candidates(), std::vector<ObjectId>{d1});
  received.check(spool_of(pack.bytes), holding({}));
  EXPECT_EQ(received.object_count(), 3u);
  EXPECT_EQ(written(received, pack.bytes), pack.bytes);
}

TEST(ReceivedPack, BoundsTheOutsideBases) {
  const auto b0 = id_of(ObjectType::blob, v0);
  Builder builder(1);
  builder.add_ref(b0, v0, v1);
  const auto pack = builder.done();
  ReceiveLimits limits;
  limits.max_outside_bytes = 2999;
  ReceivedPack received(sha1, limits);
  feed(received, pack.bytes);
  EXPECT_THROW(received.base(b0, {ObjectType::blob, std::vector<uint8_t>(v0.begin(), v0.end())}), UnpackError);
}

// What `check` refused the pack for, or nothing when it took it.
template <class Check>
std::string refusal_of(Check check) {
  try {
    check();
  } catch (const UnpackError& error) {
    return error.what();
  }
  return {};
}

TEST(ReceivedPack, RefusesAFindingOfErrorSeverityButNotAWarning) {
  const auto blob = id_of(ObjectType::blob, v0);
  {
    // duplicateEntries is an error.
    const auto tree = tree_text({{"100644", "f", blob}, {"100644", "f", blob}});
    Builder builder(2);
    builder.add(ObjectType::tree, tree);
    builder.add(ObjectType::blob, v0);
    const auto pack = builder.done();
    ReceivedPack received(sha1);
    feed(received, pack.bytes);
    EXPECT_EQ(refusal_of([&] { received.check(spool_of(pack.bytes), holding({})); }), "object " + id_of(ObjectType::tree, tree).hex() + ": duplicateEntries");
  }
  {
    // So is a commit with no author (missingAuthor).
    const auto tree = tree_text({{"100644", "f", blob}});
    const auto commit = commit_text(id_of(ObjectType::tree, tree), {}, false);
    Builder builder(3);
    builder.add(ObjectType::commit, commit);
    builder.add(ObjectType::tree, tree);
    builder.add(ObjectType::blob, v0);
    const auto pack = builder.done();
    ReceivedPack received(sha1);
    feed(received, pack.bytes);
    EXPECT_EQ(refusal_of([&] { received.check(spool_of(pack.bytes), holding({})); }), "object " + id_of(ObjectType::commit, commit).hex() + ": missingAuthor");
  }
  {
    // zeroPaddedFilemode is a warning.
    const auto inner = tree_text({{"100644", "f", blob}});
    const auto tree = tree_text({{"040000", "d", id_of(ObjectType::tree, inner)}});
    Builder builder(3);
    builder.add(ObjectType::tree, tree);
    builder.add(ObjectType::tree, inner);
    builder.add(ObjectType::blob, v0);
    const auto pack = builder.done();
    ReceivedPack received(sha1);
    feed(received, pack.bytes);
    EXPECT_NO_THROW(received.check(spool_of(pack.bytes), holding({})));
  }
}

TEST(ReceivedPack, NeedsEveryObjectItNamesInThePackOrTheRepository) {
  const auto blob = id_of(ObjectType::blob, v0);
  const auto tree = tree_text({{"100644", "f", blob}});
  const auto parent = id_of(ObjectType::commit, commit_text(id_of(ObjectType::tree, tree)));
  const auto commit = commit_text(id_of(ObjectType::tree, tree), {parent});
  Builder builder(2);
  builder.add(ObjectType::commit, commit);
  builder.add(ObjectType::tree, tree);
  const auto pack = builder.done();
  {
    ReceivedPack received(sha1);
    feed(received, pack.bytes);
    EXPECT_EQ(refusal_of([&] { received.check(spool_of(pack.bytes), holding({{blob, ObjectType::blob}})); }), "missing necessary objects: " + parent.hex());
  }
  {
    ReceivedPack received(sha1);
    feed(received, pack.bytes);
    EXPECT_EQ(refusal_of([&] { received.check(spool_of(pack.bytes), holding({{parent, ObjectType::commit}})); }), "missing necessary objects: " + blob.hex());
  }
  {
    ReceivedPack received(sha1);
    feed(received, pack.bytes);
    EXPECT_NO_THROW(received.check(spool_of(pack.bytes), holding({{blob, ObjectType::blob}, {parent, ObjectType::commit}})));
  }
}

TEST(ReceivedPack, RefusesALinkToAnObjectOfAnotherType) {
  const auto blob = id_of(ObjectType::blob, v0);
  {
    // A commit whose tree is a blob of the pack.
    Builder builder(2);
    builder.add(ObjectType::commit, commit_text(blob));
    builder.add(ObjectType::blob, v0);
    const auto pack = builder.done();
    ReceivedPack received(sha1);
    feed(received, pack.bytes);
    EXPECT_EQ(refusal_of([&] { received.check(spool_of(pack.bytes), holding({})); }), "object " + blob.hex() + " is a blob, named as a tree");
  }
  {
    // A tree naming a blob that the repository holds as a tree.
    Builder builder(1);
    builder.add(ObjectType::tree, tree_text({{"100644", "f", blob}}));
    const auto pack = builder.done();
    ReceivedPack received(sha1);
    feed(received, pack.bytes);
    EXPECT_EQ(refusal_of([&] { received.check(spool_of(pack.bytes), holding({{blob, ObjectType::tree}})); }),
              "object " + blob.hex() + " is a tree, named as a blob");
  }
  {
    // A tag that says it names a commit, naming a blob.
    const auto tag = "object " + blob.hex() + "\ntype commit\ntag v1\ntagger T <t@example.com> 1700000000 +0000\n\nv1\n";
    Builder builder(1);
    builder.add(ObjectType::tag, tag);
    const auto pack = builder.done();
    ReceivedPack received(sha1);
    feed(received, pack.bytes);
    EXPECT_EQ(refusal_of([&] { received.check(spool_of(pack.bytes), holding({{blob, ObjectType::blob}})); }),
              "object " + blob.hex() + " is a blob, named as a commit");
  }
}

TEST(ReceivedPack, FollowsNoGitlink) {
  const auto submodule = id_of(ObjectType::commit, "elsewhere");
  Builder builder(1);
  builder.add(ObjectType::tree, tree_text({{"160000", "sub", submodule}}));
  const auto pack = builder.done();
  ReceivedPack received(sha1);
  feed(received, pack.bytes);
  EXPECT_NO_THROW(received.check(spool_of(pack.bytes), holding({})));
}

const std::string bad_gitmodules = "[submodule \"x\"]\n\tpath = x\n\turl = -upload-pack=evil\n";
const std::string good_gitmodules = "[submodule \"x\"]\n\tpath = x\n\turl = https://example.com/x.git\n";

TEST(ReceivedPack, ChecksAGitmodulesBlobInThePack) {
  for (const auto& [text, refused] : std::vector<std::pair<std::string, bool>>{{bad_gitmodules, true}, {good_gitmodules, false}}) {
    Builder builder(2);
    builder.add(ObjectType::tree, tree_text({{"100644", ".gitmodules", id_of(ObjectType::blob, text)}}));
    builder.add(ObjectType::blob, text);
    const auto pack = builder.done();
    ReceivedPack received(sha1);
    feed(received, pack.bytes);
    if (refused) {
      EXPECT_THROW(received.check(spool_of(pack.bytes), holding({})), UnpackError);
    } else {
      EXPECT_NO_THROW(received.check(spool_of(pack.bytes), holding({})));
      EXPECT_TRUE(received.outside_gitmodules().empty());
    }
  }
}

// A blob pushed earlier under another name, now named .gitmodules: git's
// fsck_finish reads it from the repository.
TEST(ReceivedPack, ChecksAGitmodulesBlobTheRepositoryHoldsOnceRead) {
  for (const auto& [text, refused] : std::vector<std::pair<std::string, bool>>{{bad_gitmodules, true}, {good_gitmodules, false}}) {
    const auto blob = id_of(ObjectType::blob, text);
    Builder builder(1);
    builder.add(ObjectType::tree, tree_text({{"100644", ".gitmodules", blob}}));
    const auto pack = builder.done();
    ReceivedPack received(sha1);
    feed(received, pack.bytes);
    received.check(spool_of(pack.bytes), holding({{blob, ObjectType::blob}}));
    EXPECT_EQ(received.outside_gitmodules(), std::vector<ObjectId>{blob});
    if (refused) {
      EXPECT_THROW(received.gitmodules(blob, bytes_of(text)), UnpackError);
    } else {
      EXPECT_NO_THROW(received.gitmodules(blob, bytes_of(text)));
    }
  }
}

TEST(ReceivedPack, RefusesAMalformedPackAsAnUnpackError) {
  Builder builder(1);
  builder.add(ObjectType::blob, v0);
  auto pack = builder.done();
  pack.bytes.back() ^= 1;
  ReceivedPack received(sha1);
  EXPECT_THROW(feed(received, pack.bytes), UnpackError);
  ReceivedPack short_one(sha1);
  short_one.feed(std::span(pack.bytes).first(30));
  EXPECT_THROW(short_one.finish(), UnpackError);
}

// A push that only moves refs to objects the repository holds sends a pack
// of no objects.
TEST(ReceivedPack, TakesAnEmptyPack) {
  Builder builder(0);
  const auto pack = builder.done();
  ReceivedPack received(sha1);
  feed(received, pack.bytes);
  received.check(spool_of(pack.bytes), holding({}));
  EXPECT_EQ(received.object_count(), 0u);
  EXPECT_EQ(written(received, pack.bytes), pack.bytes);
}

}  // namespace
}  // namespace ilmarinen::repo
