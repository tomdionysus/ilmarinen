//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// Which file is a repository's README (repo/readme.h): GitHub's documented
// order of directories (.github, the root, docs), names in any case with
// Markdown first, and symbolic links followed as git follows them inside a
// tree, never out of it and never for ever.

#include <gtest/gtest.h>

#include <map>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "ilmarinen/git/object.h"
#include "ilmarinen/repo/object_reader.h"
#include "ilmarinen/repo/readme.h"
#include "ilmarinen/test/fixtures/stored_repository.h"

namespace ilmarinen::repo {
namespace {

using git::ObjectId;
using git::ObjectType;
constexpr auto sha1 = git::ObjectFormat::sha1;

class RepoReadme : public ::testing::Test {
 protected:
  ObjectId add(ObjectType type, const std::string& content) {
    const std::vector<uint8_t> bytes(content.begin(), content.end());
    const auto id = git::object_id(sha1, type, bytes);
    held[id] = Looked{type, bytes.size(), bytes};
    return id;
  }
  ObjectId blob(const std::string& content) { return add(ObjectType::blob, content); }
  // Entries in the order given, which for these names is git's.
  ObjectId tree(const std::vector<std::pair<std::string, std::pair<std::string, ObjectId>>>& entries) {
    std::string content;
    for (const auto& [name, what] : entries) content += testing::StoredRepository::entry(what.first, name, what.second);
    return add(ObjectType::tree, content);
  }
  static std::pair<std::string, ObjectId> file(const ObjectId& id) { return {"100644", id}; }
  static std::pair<std::string, ObjectId> link(const ObjectId& id) { return {"120000", id}; }
  static std::pair<std::string, ObjectId> dir(const ObjectId& id) { return {"40000", id}; }
  ObjectId commit(const ObjectId& root) { return add(ObjectType::commit, testing::StoredRepository::commit(root, std::nullopt, 1700000000)); }

  std::optional<Readme> find(const ObjectId& at) {
    ReadmeSearch search(sha1, at);
    while (const auto wanted = search.wanted()) {
      const auto it = held.find(wanted->first);
      if (it == held.end()) {
        search.supply(std::nullopt);
        continue;
      }
      auto given = it->second;
      // A reader leaves out the content of a blob it was not asked for.
      if (given.type == ObjectType::blob && !wanted->second) given.content.clear();
      if (given.type == ObjectType::blob && wanted->second) targets_read.push_back(wanted->first);
      search.supply(given);
    }
    return search.found();
  }
  std::string path_of(const ObjectId& root) {
    const auto found = find(commit(root));
    return found ? found->path : "(none)";
  }

  std::map<ObjectId, Looked> held;
  std::vector<ObjectId> targets_read;
};

TEST_F(RepoReadme, IsTheRootsWithItsBlobAndSizeAndItsContentIsNotRead) {
  const auto text = blob("# Engine\n");
  const auto found = find(commit(tree({{"README.md", file(text)}, {"a", file(blob("one\n"))}})));
  ASSERT_TRUE(found);
  EXPECT_EQ(found->path, "README.md");
  EXPECT_EQ(found->id, text);
  EXPECT_EQ(found->size, 9u);
  EXPECT_TRUE(targets_read.empty());
}

TEST_F(RepoReadme, IsFoundFromATagOfATagOfTheCommit) {
  const auto at = commit(tree({{"README", file(blob("x"))}}));
  const std::string tagger = "tagger A U Thor <author@example.com> 1700000300 +0000\n\nt\n";
  const auto tag = add(ObjectType::tag, "object " + at.hex() + "\ntype commit\ntag a\n" + tagger);
  const auto outer = add(ObjectType::tag, "object " + tag.hex() + "\ntype tag\ntag b\n" + tagger);
  const auto found = find(outer);
  ASSERT_TRUE(found);
  EXPECT_EQ(found->path, "README");
}

TEST_F(RepoReadme, TheDirectoriesAreTriedInGitHubsOrder) {
  const auto text = blob("x");
  const auto in = tree({{"README.md", file(text)}});
  const auto without = tree({{"index.md", file(text)}});
  EXPECT_EQ(path_of(tree({{".github", dir(in)}, {"README.md", file(text)}, {"docs", dir(in)}})), ".github/README.md");
  EXPECT_EQ(path_of(tree({{".github", dir(without)}, {"README.md", file(text)}, {"docs", dir(in)}})), "README.md");
  EXPECT_EQ(path_of(tree({{".github", dir(without)}, {"a", file(text)}, {"docs", dir(in)}})), "docs/README.md");
  EXPECT_EQ(path_of(tree({{"docs", dir(without)}, {"src", dir(in)}})), "(none)");
}

TEST_F(RepoReadme, MarkdownIsFirstOfOneDirectorysAndNamesAreTakenInAnyCase) {
  const auto text = file(blob("x"));
  EXPECT_EQ(path_of(tree({{"README", text}, {"README.fr.md", text}, {"README.markdown", text}, {"README.rst", text}, {"readme.MD", text}})), "readme.MD");
  EXPECT_EQ(path_of(tree({{"README", text}, {"README.fr.md", text}, {"README.markdown", text}, {"README.rst", text}})), "README.markdown");
  EXPECT_EQ(path_of(tree({{"README", text}, {"README.fr.md", text}, {"README.rst", text}})), "README.rst");
  EXPECT_EQ(path_of(tree({{"README", text}, {"README.fr.md", text}})), "README");
  EXPECT_EQ(path_of(tree({{"README.fr.md", text}})), "README.fr.md");
  EXPECT_EQ(path_of(tree({{"READMEFIRST", text}, {"README~", text}, {"notreadme.md", text}})), "(none)");
}

TEST_F(RepoReadme, ADirectoryOrASubmoduleOfTheNameIsNone) {
  const auto text = file(blob("x"));
  const auto sub = tree({{"a", text}});
  EXPECT_EQ(path_of(tree({{"README.md", dir(sub)}, {"README.txt", text}})), "README.txt");
  EXPECT_EQ(path_of(tree({{"README.md", {"160000", sub}}})), "(none)");
}

TEST_F(RepoReadme, ALinkIsFollowedInsideTheTreeAndKeepsItsOwnName) {
  const auto text = blob("linked\n");
  const auto guide = tree({{"start.md", file(text)}});
  const auto up = tree({{"README.md", link(blob("../guide/./start.md"))}});
  const auto found = find(commit(tree({{".github", dir(up)}, {"guide", dir(guide)}})));
  ASSERT_TRUE(found);
  EXPECT_EQ(found->path, ".github/README.md");
  EXPECT_EQ(found->id, text);
  EXPECT_EQ(found->size, 7u);
  // Through a link to a directory, and a link to a link.
  EXPECT_EQ(path_of(tree({{"README.md", link(blob("two"))}, {"g", link(blob("guide"))}, {"guide", dir(guide)}, {"two", link(blob("g/start.md"))}})),
            "README.md");
}

TEST_F(RepoReadme, ALinkThatLeadsToNoFileIsPassedOver) {
  const auto text = file(blob("x"));
  for (const std::string target : {"gone.md", "../README.txt", "/README.txt", "docs", "README.txt/a", "", "README.md"}) {
    const auto docs = tree({{"a", text}});
    EXPECT_EQ(path_of(tree({{"README.md", link(blob(target))}, {"README.txt", text}, {"docs", dir(docs)}})), "README.txt") << "to \"" << target << "\"";
  }
}

TEST_F(RepoReadme, FortyLinksAreFollowedAndNoMore) {
  const auto chain = [&](size_t links) {
    std::vector<std::pair<std::string, std::pair<std::string, ObjectId>>> entries;
    const auto name = [](size_t i) { return i == 0 ? std::string("README.md") : "l" + std::string(i < 10 ? "0" : "") + std::to_string(i); };
    for (size_t i = 0; i < links; ++i) entries.emplace_back(name(i), link(blob(name(i + 1))));
    entries.emplace_back(name(links), file(blob("x")));
    return tree(entries);
  };
  EXPECT_EQ(path_of(chain(40)), "README.md");
  EXPECT_EQ(path_of(chain(41)), "(none)");
}

TEST_F(RepoReadme, ALinksTargetPastAnyPathsLengthIsNotRead) {
  const auto text = file(blob("x"));
  std::string dots;
  while (dots.size() < ReadmeSearch::target_max - 4) dots += "./";
  const auto at = blob(dots + ".//a");
  const auto past = blob(dots + ".///a");
  ASSERT_EQ(held.at(at).size, ReadmeSearch::target_max);
  EXPECT_EQ(path_of(tree({{"README.md", link(at)}, {"a", text}})), "README.md");
  EXPECT_EQ(targets_read, std::vector<ObjectId>{at});
  targets_read.clear();
  EXPECT_EQ(path_of(tree({{"README.md", link(past)}, {"a", text}})), "(none)");
  EXPECT_TRUE(targets_read.empty());
}

TEST_F(RepoReadme, WhereThereIsNoCommitThereIsNone) {
  EXPECT_FALSE(find(ObjectId::null(sha1)));
  EXPECT_FALSE(find(blob("README.md")));
  EXPECT_EQ(path_of(tree({})), "(none)");
}

TEST_F(RepoReadme, AnObjectTheRepositoryNamesAndLacksIsDamage) {
  const auto gone = git::object_id(sha1, ObjectType::blob, std::vector<uint8_t>{1});
  EXPECT_THROW(find(commit(gone)), StoredPackError);
  EXPECT_THROW(find(commit(tree({{"README.md", file(gone)}}))), StoredPackError);
  EXPECT_THROW(find(commit(tree({{".github", dir(gone)}}))), StoredPackError);
  // Named as a tree, and a blob.
  EXPECT_THROW(find(commit(blob("x"))), StoredPackError);
}

}  // namespace
}  // namespace ilmarinen::repo
