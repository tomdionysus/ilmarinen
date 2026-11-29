//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// Object ids and headers (gitformat-loose; gitprotocol-capabilities,
// "object-format"): an id is the format's hash of "<type> <size>\0" and the
// content, its text lower-case hex of the format's length; the header's type
// is one of four names and its size decimal with no leading zero. The ids
// below are git's own: `git hash-object` of the empty blob and `git mktree`
// of the empty tree, in each format.

#include <gtest/gtest.h>

#include <fstream>
#include <iterator>
#include <span>
#include <string>
#include <vector>

#include "ilmarinen/git/object.h"
#include "ilmarinen/git/object_id.h"

namespace ilmarinen::git {
namespace {

std::vector<uint8_t> bytes(std::string_view text) { return {text.begin(), text.end()}; }

TEST(GitObjectId, EmptyBlobAndTreeHaveGitsIdsInBothFormats) {
  EXPECT_EQ(object_id(ObjectFormat::sha1, ObjectType::blob, {}).hex(), "e69de29bb2d1d6434b8b29ae775ad8c2e48c5391");
  EXPECT_EQ(object_id(ObjectFormat::sha1, ObjectType::tree, {}).hex(), "4b825dc642cb6eb9a060e54bf8d69288fbee4904");
  EXPECT_EQ(object_id(ObjectFormat::sha256, ObjectType::blob, {}).hex(), "473a0f4c3be8a93681a267e3b1e9a7dcda1185436fe141f7749120a303721813");
  EXPECT_EQ(object_id(ObjectFormat::sha256, ObjectType::tree, {}).hex(), "6ef19b41225c5369f1c104d45d8d85efa9b057b53b14b4b9b939dd74decc5321");
}

TEST(GitObjectId, ABlobOfContentHasGitsId) {
  // echo hello | git hash-object --stdin
  EXPECT_EQ(object_id(ObjectFormat::sha1, ObjectType::blob, bytes("hello\n")).hex(), "ce013625030ba8dba906f756967f9e9ca394464a");
}

TEST(GitObjectHasher, StreamedContentHasTheSameIdAsWhole) {
  const auto content = bytes("hello\n");
  for (const auto format : {ObjectFormat::sha1, ObjectFormat::sha256}) {
    ObjectHasher hasher(format, ObjectType::blob, content.size());
    hasher.update(std::span(content).first(2));
    hasher.update({});
    hasher.update(std::span(content).subspan(2));
    EXPECT_EQ(hasher.finish(), object_id(format, ObjectType::blob, content));
  }
}

TEST(GitObjectHasher, RefusesContentOfAnotherSizeThanItsHeader) {
  const auto content = bytes("hello\n");
  ObjectHasher short_of_it(ObjectFormat::sha1, ObjectType::blob, 7);
  short_of_it.update(content);
  EXPECT_THROW(short_of_it.finish(), MalformedObject);
  ObjectHasher past_it(ObjectFormat::sha1, ObjectType::blob, 5);
  EXPECT_THROW(past_it.update(content), MalformedObject);
}

TEST(GitHasher, HashesRawBytesInEitherFormat) {
  // printf hello | sha1sum, and sha256sum.
  Hasher sha1(ObjectFormat::sha1);
  sha1.update(bytes("hel"));
  sha1.update(bytes("lo"));
  EXPECT_EQ(sha1.finish().hex(), "aaf4c61ddcc5e8a2dabede0f3b482cd9aea9434d");
  Hasher sha256(ObjectFormat::sha256);
  sha256.update(bytes("hello"));
  EXPECT_EQ(sha256.finish().hex(), "2cf24dba5fb0a30e26e83b2ac5b9e29e1b161e5c1fa7425e73043362938b9824");
}

TEST(GitHasher, ScreensSha1ForCollisionAttacks) {
  // The detector is a stack guarantee, not an option: a build without it must not pass.
  EXPECT_TRUE(Hasher::collision_detection());
}

std::vector<uint8_t> fixture(const char* name) {
  std::ifstream in(std::string(ILMARINEN_TEST_FIXTURES) + "/sha1dc/" + name, std::ios::binary);
  return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

// The SHAttered pair's first 320 bytes share one plain SHA-1; git refuses
// both, and so does every hash taken here, raw or of an object.
TEST(GitHasher, RefusesTheShatteredCollision) {
  for (const auto* name : {"shattered-1-prefix.bin", "shattered-2-prefix.bin"}) {
    const auto input = fixture(name);
    ASSERT_EQ(input.size(), 320u);
    Hasher hasher(ObjectFormat::sha1);
    hasher.update(input);
    EXPECT_THROW(hasher.finish(), CollisionAttack);
  }
}

TEST(GitHasher, ACollisionAttackIsAMalformedObject) {
  // A push check that refuses malformed objects refuses this one too.
  const CollisionAttack attack("x");
  EXPECT_NE(dynamic_cast<const MalformedObject*>(&attack), nullptr);
}

TEST(GitObjectId, HexRoundTripsAndKeepsItsFormat) {
  const auto id = ObjectId::from_hex(ObjectFormat::sha1, "ce013625030ba8dba906f756967f9e9ca394464a");
  ASSERT_TRUE(id);
  EXPECT_EQ(id->format(), ObjectFormat::sha1);
  EXPECT_EQ(id->raw().size(), 20u);
  EXPECT_EQ(id->hex(), "ce013625030ba8dba906f756967f9e9ca394464a");
  EXPECT_EQ(ObjectId::from_raw(ObjectFormat::sha1, id->raw()), id);
}

TEST(GitObjectId, HexOfTheWrongLengthCaseOrAlphabetIsRefused) {
  EXPECT_FALSE(ObjectId::from_hex(ObjectFormat::sha1, "ce013625030ba8dba906f756967f9e9ca394464"));
  EXPECT_FALSE(ObjectId::from_hex(ObjectFormat::sha1, "ce013625030ba8dba906f756967f9e9ca394464aa"));
  EXPECT_FALSE(ObjectId::from_hex(ObjectFormat::sha1, "CE013625030BA8DBA906F756967F9E9CA394464A"));
  EXPECT_FALSE(ObjectId::from_hex(ObjectFormat::sha1, "ce013625030ba8dba906f756967f9e9ca394464g"));
  EXPECT_FALSE(ObjectId::from_hex(ObjectFormat::sha256, "ce013625030ba8dba906f756967f9e9ca394464a"));
  EXPECT_FALSE(ObjectId::from_raw(ObjectFormat::sha256, std::vector<uint8_t>(20)));
}

TEST(GitObjectId, IdsOfDifferentFormatsAreNeverEqual) {
  const auto sha1 = ObjectId::null(ObjectFormat::sha1);
  const auto sha256 = ObjectId::null(ObjectFormat::sha256);
  EXPECT_TRUE(sha1.is_null());
  EXPECT_TRUE(sha256.is_null());
  EXPECT_NE(sha1, sha256);
  EXPECT_EQ(sha1.hex(), std::string(40, '0'));
  EXPECT_EQ(sha256.hex(), std::string(64, '0'));
}

TEST(GitObjectId, FormatNamesAreTheCapabilitysNames) {
  EXPECT_EQ(format_name(ObjectFormat::sha1), "sha1");
  EXPECT_EQ(format_name(ObjectFormat::sha256), "sha256");
  EXPECT_EQ(parse_format_name("sha256"), ObjectFormat::sha256);
  EXPECT_FALSE(parse_format_name("SHA1"));
}

TEST(GitObjectHeader, ParsesTypeSizeAndLength) {
  const auto header = parse_header(bytes(std::string("blob 6\0hello\n", 13)));
  EXPECT_EQ(header.type, ObjectType::blob);
  EXPECT_EQ(header.size, 6u);
  EXPECT_EQ(header.length, 7u);
  EXPECT_EQ(parse_header(bytes(std::string("tree 0\0", 7))).size, 0u);
}

TEST(GitObjectHeader, EncodesAsGitDoes) { EXPECT_EQ(encode_header(ObjectType::commit, 241), std::string("commit 241\0", 11)); }

TEST(GitObjectHeader, RefusesWhatGitRefuses) {
  for (const auto* text : {"blob 06", "blob 6", "blob6", "blob x", "blob ", "bob 6", "Blob 6", "blob -6", "blob 99999999999999999999"}) {
    SCOPED_TRACE(text);
    std::string input(text);
    if (input != "blob 6") input += '\0';
    EXPECT_THROW(parse_header(bytes(input)), MalformedObject);
  }
}

TEST(GitObjectType, NamesRoundTrip) {
  for (const auto type : {ObjectType::commit, ObjectType::tree, ObjectType::blob, ObjectType::tag}) EXPECT_EQ(parse_type_name(type_name(type)), type);
  EXPECT_FALSE(parse_type_name("ofs-delta"));
}

}  // namespace
}  // namespace ilmarinen::git
