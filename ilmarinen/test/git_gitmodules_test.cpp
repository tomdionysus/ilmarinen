//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The .gitmodules checks of git's fsck (fsck.c, submodule-config.c), from the
// attacks they close: names climbing out of .git/modules (CVE-2018-11235,
// git's t7415), paths and urls read as options (CVE-2018-17456, t7416), an
// update command, urls carrying a newline (CVE-2020-11008, t7416); and git's
// config syntax (git-config(1), "CONFIGURATION FILE"). Also the tree side:
// a .gitmodules that is a symlink or a tree, under every spelling NTFS and
// HFS+ would write as .gitmodules.

#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "ilmarinen/git/gitmodules.h"
#include "ilmarinen/git/tree.h"

namespace ilmarinen::git {
namespace {

std::vector<uint8_t> bytes(std::string_view text) { return {text.begin(), text.end()}; }

std::vector<std::string> ids(const std::vector<Finding>& findings) {
  std::vector<std::string> out;
  for (const auto& finding : findings) out.push_back(finding.id);
  return out;
}

TEST(GitConfig, ParsesSectionsSubsectionsKeysAndValues) {
  const auto entries = parse_config(
      "# comment\n"
      "[Submodule \"lib/a\"]\n"
      "\tPath = lib/a ; trailing comment\n"
      "\turl = \"https://example.com/a b\"\n"
      "\tactive\n"
      "[core]\n"
      "\tbare = false\n"
      "[submodule \"we\\\"ird\\\\\"]\n"
      "\tpath = one\\\n"
      "two\n");
  ASSERT_EQ(entries.size(), 5u);
  EXPECT_EQ(entries[0].section, "submodule");
  EXPECT_EQ(entries[0].subsection, "lib/a");
  EXPECT_EQ(entries[0].key, "path");
  EXPECT_EQ(entries[0].value, "lib/a");
  EXPECT_EQ(entries[1].value, "https://example.com/a b");
  EXPECT_EQ(entries[2].key, "active");
  EXPECT_FALSE(entries[2].value);
  EXPECT_EQ(entries[3].section, "core");
  EXPECT_FALSE(entries[3].subsection);
  EXPECT_EQ(entries[4].subsection, "we\"ird\\");
  EXPECT_EQ(entries[4].value, "onetwo");
}

TEST(GitConfig, ValueEscapesAreGits) { EXPECT_EQ(parse_config("[a]\nk = x\\ty\\n\\\"\\\\\n")[0].value, "x\ty\n\"\\"); }

TEST(GitConfig, RefusesWhatGitsParserRefuses) {
  for (const auto* text : {"[a\n", "[a \"b]\n", "[a \"b\nc\"]\n", "k = v\n", "[a]\n1k = v\n", "[a]\nk = \"open\n", "[a]\nk = bad\\q\n", "[a b]\n", "[.x]\nk\n",
                           "[x.]\nk\n", "[.]\nk\n"}) {
    SCOPED_TRACE(text);
    EXPECT_THROW(parse_config(text), MalformedConfig);
  }
}

TEST(GitModules, ACleanFileHasNoFindings) {
  EXPECT_TRUE(check_gitmodules(bytes("[submodule \"lib\"]\n\tpath = lib\n\turl = https://example.com/lib.git\n\tupdate = rebase\n")).empty());
  EXPECT_TRUE(check_gitmodules(bytes("[submodule \"x\"]\n\turl = git@example.com:x.git\n\tpath = deps/x\n")).empty());
}

TEST(GitModules, EachAttackHasGitsFinding) {
  const std::vector<std::pair<std::string, std::string>> cases{
      {"[submodule \"../../modules/evil\"]\n\tpath = a\n", "gitmodulesName"},
      {"[submodule \"a\\\\..\"]\n\tpath = a\n", "gitmodulesName"},
      {"[submodule \"\"]\n\tpath = a\n", "gitmodulesName"},
      {"[submodule \"a\"]\n\tpath = -x\n", "gitmodulesPath"},
      {"[submodule \"a\"]\n\turl = -upload-pack=touch /tmp/pwned\n", "gitmodulesUrl"},
      {"[submodule \"a\"]\n\turl = ./%0ahost=two\n", "gitmodulesUrl"},
      {"[submodule \"a\"]\n\turl = https://example.com%0a/x\n", "gitmodulesUrl"},
      {"[submodule \"a\"]\n\turl = https:///x\n", "gitmodulesUrl"},
      {"[submodule \"a\"]\n\tupdate = !rm -rf ~\n", "gitmodulesUpdate"},
  };
  for (const auto& [text, expected] : cases) {
    SCOPED_TRACE(text);
    const auto findings = check_gitmodules(bytes(text));
    ASSERT_EQ(ids(findings), std::vector<std::string>{expected});
    EXPECT_EQ(findings[0].severity, Severity::error);
  }
}

TEST(GitModules, AFileGitCannotParseIsInfoAndATooLargeOneIsAnError) {
  EXPECT_EQ(check_gitmodules(bytes("[submodule \"a\n")), (std::vector<Finding>{{"gitmodulesParse", Severity::info}}));
  EXPECT_EQ(check_gitmodules(bytes("[submodule \"a\"]\n\tpath = a\n"), 10), (std::vector<Finding>{{"gitmodulesLarge", Severity::error}}));
}

TEST(GitModules, NamesAndUrlsAsGitChecksThem) {
  for (const auto* name : {"a", "a/b", "a..b", "..a", "a/..b"}) EXPECT_TRUE(valid_submodule_name(name)) << name;
  for (const auto* name : {"", "..", "../a", "a/..", "a/../b", "a\\..\\b"}) EXPECT_FALSE(valid_submodule_name(name)) << name;
  for (const auto* url : {"https://example.com/a", "../sibling.git", "git://example.com/a", "host:path", "/srv/git/a"})
    EXPECT_TRUE(valid_submodule_url(url)) << url;
  for (const auto* url : {"-x", "../%0a", "git://example.com/%0a", "https://ex%0dample.com/", "http://"}) EXPECT_FALSE(valid_submodule_url(url)) << url;
}

ObjectId id(uint8_t fill) { return *ObjectId::from_raw(ObjectFormat::sha1, std::vector<uint8_t>(20, fill)); }

TEST(GitModulesInTrees, EverySpellingOfGitmodulesIsKnown) {
  for (const std::string name :
       {".gitmodules", ".GITMODULES", ".gitmodules.", ".gitmodules ", "gitmod~1", "GITMOD~4", "gi7eba~1", ".gitmodules::$DATA", ".git\xe2\x80\x8cmodules"}) {
    EXPECT_TRUE(is_dotgitmodules(name)) << name;
  }
  for (const std::string name : {"gitmodules", ".gitmodule", "gitmod~5", ".gitmodulesx", "x.gitmodules"}) EXPECT_FALSE(is_dotgitmodules(name)) << name;
}

TEST(GitModulesInTrees, ASymlinkOrATreeAtGitmodulesIsAnError) {
  EXPECT_EQ(check_tree({{mode_symlink, ".gitmodules", id(1)}}), (std::vector<Finding>{{"gitmodulesSymlink", Severity::error}}));
  EXPECT_EQ(check_tree({{mode_tree, ".gitmodules", id(1)}}), (std::vector<Finding>{{"gitmodulesBlob", Severity::error}}));
  EXPECT_TRUE(check_tree({{mode_file, ".gitmodules", id(1)}}).empty());
}

TEST(GitModulesInTrees, TheBlobsToCheckAreFound) {
  const auto found = gitmodules_blobs({{mode_file, ".GitModules", id(1)}, {mode_file, "README", id(2)}, {mode_symlink, ".gitmodules", id(3)}});
  EXPECT_EQ(found, std::vector<ObjectId>{id(1)});
}

}  // namespace
}  // namespace ilmarinen::git
