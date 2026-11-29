//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// Commit and tag objects (gitformat-loose; git's commit.c, tag.c and fsck.c):
// a "tree" line first, "parent" lines, "author", "committer", any further
// headers (continued by a leading space), a blank line, the message. A tag
// has "object", "type", "tag" and usually "tagger". fsck's checks of each,
// and of each identity line "Name <email> <seconds> <+hhmm>", by git's
// message ids; all are errors by default but badTagName and
// missingTaggerEntry, which are info (git-fsck(1), "FSCK MESSAGES"). fsck
// stops at the first error, as git's does.

#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "ilmarinen/git/commit.h"

namespace ilmarinen::git {
namespace {

const std::string tree = "4b825dc642cb6eb9a060e54bf8d69288fbee4904";
const std::string parent = "ce013625030ba8dba906f756967f9e9ca394464a";
const std::string ident = "A U Thor <author@example.com> 1700000000 +0100";

std::vector<uint8_t> bytes(const std::string& text) { return {text.begin(), text.end()}; }

std::vector<std::string> ids(const std::vector<Finding>& findings) {
  std::vector<std::string> out;
  for (const auto& finding : findings) out.push_back(finding.id);
  return out;
}

std::string commit_text() {
  return "tree " + tree + "\nparent " + parent + "\nauthor " + ident + "\ncommitter " + ident +
         "\nencoding UTF-8\ngpgsig -----BEGIN-----\n line\n -----END-----\n\nSubject\n\nBody\n";
}

TEST(GitCommit, ParsesItsHeadersAndMessage) {
  const auto commit = parse_commit(ObjectFormat::sha1, bytes(commit_text()));
  EXPECT_EQ(commit.tree.hex(), tree);
  ASSERT_EQ(commit.parents.size(), 1u);
  EXPECT_EQ(commit.parents[0].hex(), parent);
  ASSERT_TRUE(commit.author);
  EXPECT_EQ(commit.author->line, ident);
  ASSERT_TRUE(commit.committer);
  ASSERT_EQ(commit.extra.size(), 2u);
  EXPECT_EQ(commit.extra[0].key, "encoding");
  EXPECT_EQ(commit.extra[1].key, "gpgsig");
  EXPECT_EQ(commit.extra[1].value, "-----BEGIN-----\nline\n-----END-----");
  EXPECT_EQ(commit.message, "Subject\n\nBody\n");
}

TEST(GitCommit, ARootCommitHasNoParents) {
  const auto commit = parse_commit(ObjectFormat::sha1, bytes("tree " + tree + "\nauthor " + ident + "\ncommitter " + ident + "\n\nm\n"));
  EXPECT_TRUE(commit.parents.empty());
}

TEST(GitCommit, ParseRefusesWhatGitCannotWalk) {
  EXPECT_THROW(parse_commit(ObjectFormat::sha1, bytes("author " + ident + "\n\n")), MalformedObject);
  EXPECT_THROW(parse_commit(ObjectFormat::sha1, bytes("tree " + tree.substr(1) + "\n\n")), MalformedObject);
  EXPECT_THROW(parse_commit(ObjectFormat::sha1, bytes("tree " + tree + "\nparent zz\n\n")), MalformedObject);
  // A SHA-1 commit read as SHA-256.
  EXPECT_THROW(parse_commit(ObjectFormat::sha256, bytes(commit_text())), MalformedObject);
}

TEST(GitCommit, ACleanCommitHasNoFindings) { EXPECT_TRUE(check_commit(ObjectFormat::sha1, bytes(commit_text())).empty()); }

TEST(GitCommit, FsckFindsWhatGitFinds) {
  const std::string head = "tree " + tree + "\n";
  const std::string people = "author " + ident + "\ncommitter " + ident + "\n";
  const std::vector<std::pair<std::string, std::string>> cases{
      {"author " + ident + "\n\n", "missingTree"},
      {"tree " + tree + "x\n" + people + "\n", "badTreeSha1"},
      {head + "parent " + parent.substr(2) + "\n" + people + "\n", "badParentSha1"},
      {head + "committer " + ident + "\n\n", "missingAuthor"},
      {head + "author " + ident + "\n" + people + "\n", "multipleAuthors"},
      {head + "author " + ident + "\n\n", "missingCommitter"},
      {head + people + "no blank line", "unterminatedHeader"},
      {head + std::string("author A <a> 1 +0000\0\n", 22) + "committer " + ident + "\n\n", "nulInHeader"},
  };
  for (const auto& [text, expected] : cases) {
    SCOPED_TRACE(expected);
    const auto findings = check_commit(ObjectFormat::sha1, bytes(text));
    ASSERT_EQ(ids(findings), std::vector<std::string>{expected});
    EXPECT_EQ(findings[0].severity, Severity::error);
  }
}

TEST(GitCommit, HeadersEndingAtTheLastNewlineAreTerminated) {
  EXPECT_TRUE(check_commit(ObjectFormat::sha1, bytes("tree " + tree + "\nauthor " + ident + "\ncommitter " + ident + "\n")).empty());
}

TEST(GitIdentity, EachMalformationHasGitsName) {
  const std::vector<std::pair<std::string, std::string>> cases{
      {"<a@b> 1 +0000\n", "missingNameBeforeEmail"},
      {"A> <a@b> 1 +0000\n", "badName"},
      {"A U Thor 1 +0000\n", "missingEmail"},
      {"A<a@b> 1 +0000\n", "missingSpaceBeforeEmail"},
      {"A <a<b> 1 +0000\n", "badEmail"},
      {"A <a@b>1 +0000\n", "missingSpaceBeforeDate"},
      {"A <a@b> 01 +0000\n", "zeroPaddedDate"},
      {"A <a@b> 99999999999999999999999 +0000\n", "badDateOverflow"},
      {"A <a@b> x +0000\n", "badDate"},
      {"A <a@b> 1+0000\n", "badDate"},
      {"A <a@b> 1 0000\n", "badTimezone"},
      {"A <a@b> 1 +000\n", "badTimezone"},
      {"A <a@b> 1 +0000 \n", "badTimezone"},
  };
  for (const auto& [line, expected] : cases) {
    SCOPED_TRACE(line);
    const auto finding = check_identity(line);
    ASSERT_TRUE(finding);
    EXPECT_EQ(finding->id, expected);
    EXPECT_EQ(finding->severity, Severity::error);
  }
  EXPECT_FALSE(check_identity(ident + "\n"));
  EXPECT_FALSE(check_identity("A <a@b> 0 -1200\n"));
}

std::string tag_text() { return "object " + parent + "\ntype commit\ntag v1.0\ntagger " + ident + "\n\nRelease\n"; }

TEST(GitTag, ParsesItsHeadersAndMessage) {
  const auto tag = parse_tag(ObjectFormat::sha1, bytes(tag_text()));
  EXPECT_EQ(tag.object.hex(), parent);
  EXPECT_EQ(tag.type, ObjectType::commit);
  EXPECT_EQ(tag.name, "v1.0");
  ASSERT_TRUE(tag.tagger);
  EXPECT_EQ(tag.tagger->line, ident);
  EXPECT_EQ(tag.message, "Release\n");
  EXPECT_TRUE(check_tag(ObjectFormat::sha1, bytes(tag_text())).empty());
}

TEST(GitTag, FsckFindsWhatGitFinds) {
  const std::string object = "object " + parent + "\n";
  EXPECT_EQ(ids(check_tag(ObjectFormat::sha1, bytes("type commit\n\n"))), std::vector<std::string>{"missingObject"});
  EXPECT_EQ(ids(check_tag(ObjectFormat::sha1, bytes("object 12\ntype commit\n\n"))), std::vector<std::string>{"badObjectSha1"});
  EXPECT_EQ(ids(check_tag(ObjectFormat::sha1, bytes(object + "tag v1\n\n"))), std::vector<std::string>{"missingTypeEntry"});
  EXPECT_EQ(ids(check_tag(ObjectFormat::sha1, bytes(object + "type blobby\ntag v1\n\n"))), std::vector<std::string>{"badType"});
  EXPECT_EQ(ids(check_tag(ObjectFormat::sha1, bytes(object + "type commit\n\n"))), std::vector<std::string>{"missingTagEntry"});
  // Info only: fsck goes on past each.
  const auto old = check_tag(ObjectFormat::sha1, bytes(object + "type commit\ntag bad..name\n\nm\n"));
  EXPECT_EQ(old, (std::vector<Finding>{{"badTagName", Severity::info}, {"missingTaggerEntry", Severity::info}}));
  EXPECT_EQ(ids(check_tag(ObjectFormat::sha1, bytes(object + "type commit\ntag v1\ntagger <a> 1 +0000\n\n"))),
            std::vector<std::string>{"missingNameBeforeEmail"});
}

TEST(GitTag, ParseRefusesATagWithoutAnObject) {
  EXPECT_THROW(parse_tag(ObjectFormat::sha1, bytes("type commit\ntag v1\n\n")), MalformedObject);
  EXPECT_THROW(parse_tag(ObjectFormat::sha1, bytes("object " + parent + "\ntype nothing\ntag v1\n\n")), MalformedObject);
}

}  // namespace
}  // namespace ilmarinen::git
