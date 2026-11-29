//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// Tree objects (gitformat-loose; git's tree-walk.c and fsck.c): entries of
// "<octal mode> <name>\0<raw id>", sorted with a tree's name compared as if it
// ended in "/", no name twice. fsck's message ids and default severities
// (git-fsck(1), "FSCK MESSAGES"): treeNotSorted and duplicateEntries are
// errors; badFilemode is info; zeroPaddedFilemode, emptyName, fullPathname,
// hasDot, hasDotdot, hasDotgit and nullSha1 are warnings. The .git names are
// CVE-2014-9390's: any case, NTFS's trailing dots and spaces and "git~1",
// HFS+'s ignorable code points.

#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "ilmarinen/git/tree.h"

namespace ilmarinen::git {
namespace {

ObjectId id(uint8_t fill, ObjectFormat format = ObjectFormat::sha1) { return *ObjectId::from_raw(format, std::vector<uint8_t>(raw_size(format), fill)); }

std::string entry(std::string_view mode, std::string_view name, const ObjectId& oid) {
  std::string out(mode);
  out += ' ';
  out += name;
  out += '\0';
  out.append(reinterpret_cast<const char*>(oid.raw().data()), oid.raw().size());
  return out;
}

std::vector<uint8_t> bytes(const std::string& text) { return {text.begin(), text.end()}; }

std::vector<std::string> ids(const std::vector<Finding>& findings) {
  std::vector<std::string> out;
  for (const auto& finding : findings) out.push_back(finding.id);
  return out;
}

TEST(GitTree, ParsesEntriesInOrder) {
  const auto content = entry("100644", "README", id(1)) + entry("40000", "src", id(2)) + entry("120000", "link", id(3));
  const auto entries = parse_tree(ObjectFormat::sha1, bytes(content));
  ASSERT_EQ(entries.size(), 3u);
  EXPECT_EQ(entries[0].mode, mode_file);
  EXPECT_EQ(entries[0].name, "README");
  EXPECT_EQ(entries[0].id, id(1));
  EXPECT_TRUE(entries[1].is_tree());
  EXPECT_EQ(entries[2].mode, mode_symlink);
}

TEST(GitTree, ReadsSha256Ids) {
  const auto entries = parse_tree(ObjectFormat::sha256, bytes(entry("100644", "a", id(7, ObjectFormat::sha256))));
  ASSERT_EQ(entries.size(), 1u);
  EXPECT_EQ(entries[0].id, id(7, ObjectFormat::sha256));
}

TEST(GitTree, AnEmptyTreeHasNoEntries) { EXPECT_TRUE(parse_tree(ObjectFormat::sha1, {}).empty()); }

TEST(GitTree, RefusesWhatGitCannotRead) {
  const auto good = entry("100644", "a", id(1));
  for (const auto& bad : {std::string("100644 a"), good.substr(0, good.size() - 1), std::string("10064x a\0", 9) + std::string(20, '\1'),
                          std::string(" a\0", 3) + std::string(20, '\1'), std::string("100644a\0", 8) + std::string(20, '\1')}) {
    EXPECT_THROW(parse_tree(ObjectFormat::sha1, bytes(bad)), MalformedObject);
  }
  // A SHA-1 entry read as SHA-256 runs out of bytes.
  EXPECT_THROW(parse_tree(ObjectFormat::sha256, bytes(good)), MalformedObject);
}

TEST(GitTree, ACleanTreeHasNoFindings) {
  const auto entries = parse_tree(ObjectFormat::sha1, bytes(entry("100644", "a", id(1)) + entry("100755", "b", id(2)) + entry("40000", "c", id(3)) +
                                                            entry("160000", "d", id(4)) + entry("120000", "e", id(5))));
  EXPECT_TRUE(check_tree(entries).empty());
}

TEST(GitTree, ATreeSortsAsIfItsNameEndedInASlash) {
  // "a.c" < "a/" but "a" < "a.c": the tree "a" comes after the file "a.c".
  EXPECT_TRUE(check_tree(parse_tree(ObjectFormat::sha1, bytes(entry("100644", "a.c", id(1)) + entry("40000", "a", id(2))))).empty());
  EXPECT_EQ(ids(check_tree(parse_tree(ObjectFormat::sha1, bytes(entry("40000", "a", id(2)) + entry("100644", "a.c", id(1)))))),
            std::vector<std::string>{"treeNotSorted"});
}

TEST(GitTree, UnsortedAndDuplicateNamesAreErrors) {
  const auto unsorted = check_tree(parse_tree(ObjectFormat::sha1, bytes(entry("100644", "b", id(1)) + entry("100644", "a", id(2)))));
  ASSERT_EQ(unsorted.size(), 1u);
  EXPECT_EQ(unsorted[0], (Finding{"treeNotSorted", Severity::error}));
  // A file and a tree of one name, not next to each other in sorted order.
  const auto duplicate =
      check_tree(parse_tree(ObjectFormat::sha1, bytes(entry("100644", "a", id(1)) + entry("100644", "a.c", id(2)) + entry("40000", "a", id(3)))));
  EXPECT_EQ(ids(duplicate), std::vector<std::string>{"duplicateEntries"});
  EXPECT_EQ(duplicate[0].severity, Severity::error);
}

TEST(GitTree, ModesAreCheckedAsFsckDoes) {
  const auto odd = check_tree(parse_tree(ObjectFormat::sha1, bytes(entry("100600", "a", id(1)))));
  EXPECT_EQ(odd, (std::vector<Finding>{{"badFilemode", Severity::info}}));
  const auto padded = check_tree(parse_tree(ObjectFormat::sha1, bytes(entry("040000", "a", id(1)))));
  EXPECT_EQ(padded, (std::vector<Finding>{{"zeroPaddedFilemode", Severity::warn}}));
  // git accepts 100664 from old repositories without a word.
  EXPECT_TRUE(check_tree(parse_tree(ObjectFormat::sha1, bytes(entry("100664", "a", id(1))))).empty());
}

TEST(GitTree, NamesThatEscapeTheTreeAreWarned) {
  EXPECT_EQ(ids(check_tree(parse_tree(ObjectFormat::sha1, bytes(entry("100644", "", id(1)))))), std::vector<std::string>{"emptyName"});
  EXPECT_EQ(ids(check_tree(parse_tree(ObjectFormat::sha1, bytes(entry("100644", "a/b", id(1)))))), std::vector<std::string>{"fullPathname"});
  EXPECT_EQ(ids(check_tree(parse_tree(ObjectFormat::sha1, bytes(entry("40000", ".", id(1)))))), std::vector<std::string>{"hasDot"});
  EXPECT_EQ(ids(check_tree(parse_tree(ObjectFormat::sha1, bytes(entry("40000", "..", id(1)))))), std::vector<std::string>{"hasDotdot"});
  EXPECT_EQ(ids(check_tree(parse_tree(ObjectFormat::sha1, bytes(entry("40000", ".GiT", id(1)))))), std::vector<std::string>{"hasDotgit"});
  EXPECT_EQ(ids(check_tree(parse_tree(ObjectFormat::sha1, bytes(entry("100644", "a", ObjectId::null(ObjectFormat::sha1)))))),
            std::vector<std::string>{"nullSha1"});
}

TEST(GitTree, DotGitIsRecognisedOnEveryFileSystemGitKnows) {
  for (const std::string name : {".git", ".GIT", ".Git", ".git.", ".git ", ".git. .", "git~1", "GIT~1", ".g\xe2\x80\x8cit", "\xef\xbb\xbf.git"}) {
    SCOPED_TRACE(name);
    EXPECT_TRUE(is_dotgit(name));
  }
  for (const std::string name : {".gitignore", "git", ".gi", "git~2", "x.git", ".gitmodules"}) {
    SCOPED_TRACE(name);
    EXPECT_FALSE(is_dotgit(name));
  }
}

}  // namespace
}  // namespace ilmarinen::git
