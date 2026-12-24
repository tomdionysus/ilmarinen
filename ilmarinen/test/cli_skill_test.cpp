//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The skill shipped with ilm (skills/ilm/SKILL.md), held to the real
// program's own help both ways: every command, flag and JSON field it names
// exists, and every command that exists is named. Its examples never print a
// token or answer a confirmation for the user.

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <fstream>
#include <iterator>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include "dannan/test/fixtures/child_process.h"
#include "dannan/test/fixtures/temp_dir.h"

namespace {

using Words = std::vector<std::string>;

Words words_of(const std::string& text) {
  std::istringstream in(text);
  return {std::istream_iterator<std::string>(in), {}};
}

std::vector<std::string> lines_of(const std::string& text) {
  std::istringstream in(text);
  std::vector<std::string> out;
  for (std::string line; std::getline(in, line);) out.push_back(line);
  return out;
}

// The flag a word of help or of an example is: "--json" of "--json", "--json,"
// and "--json=name"; "-R" of "-R,"; empty when it is none.
std::string flag_of(const std::string& word) {
  if (word.size() < 2 || word[0] != '-') return {};
  const auto end = word.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ-");
  const auto flag = word.substr(0, end);
  return flag.find_first_not_of('-') == std::string::npos ? std::string() : flag;
}

// What `ilm help reference` lists: each command by its path, with its flags.
using Reference = std::map<std::string, std::set<std::string>>;

Reference read_reference(const std::string& text) {
  Reference out;
  std::string at;
  for (const auto& line : lines_of(text)) {
    const auto words = words_of(line);
    if (line.starts_with("ilm ")) {
      at = "ilm";
      for (size_t i = 1; i < words.size() && std::string("<[").find(words[i][0]) == std::string::npos; ++i) at += " " + words[i];
      out[at];
    } else if (!at.empty() && line.starts_with("  ")) {
      for (const auto& word : words) {
        const auto flag = flag_of(word);
        if (flag.empty()) break;
        out[at].insert(flag);
        if (flag.starts_with("--")) break;
      }
    }
  }
  return out;
}

// What a skill names: the lines of its fenced blocks, and its `inline` code.
struct Named {
  std::vector<std::string> examples;
  std::vector<std::string> inlines;
};

Named read_skill(const std::string& text) {
  Named out;
  std::string prose;
  bool fenced = false;
  for (const auto& line : lines_of(text)) {
    if (line.starts_with("```")) {
      fenced = !fenced;
    } else if (fenced) {
      out.examples.push_back(line);
    } else {
      prose += line + " ";
    }
  }
  for (size_t at = prose.find('`'); at != std::string::npos;) {
    const auto end = prose.find('`', at + 1);
    if (end == std::string::npos) break;
    out.inlines.push_back(prose.substr(at + 1, end - at - 1));
    at = prose.find('`', end + 1);
  }
  return out;
}

// The command a line runs: the longest path the reference has.
std::string command_of(const Words& words, const Reference& reference) {
  std::string path = "ilm";
  std::string found;
  for (size_t i = 1; i < words.size(); ++i) {
    path += " " + words[i];
    if (!reference.contains(path)) break;
    found = path;
  }
  return found;
}

// Whether an example has ilm itself make the file a new token goes to, with no
// shell between them.
bool to_a_new_file(const std::string& line) {
  const auto words = words_of(line);
  const auto to = std::find(words.begin(), words.end(), "--output");
  return to != words.end() && to + 1 != words.end() && !(to + 1)->starts_with("-") && !(to + 1)->starts_with("/dev/") &&
         line.find_first_of("|&;<>()$`") == std::string::npos;
}

// What is wrong with `skill`, a line for each fault; none when it holds.
std::vector<std::string> faults(const std::string& skill, const Reference& reference, const std::set<std::string>& topics) {
  std::vector<std::string> out;
  std::set<std::string> named;
  std::set<std::string> every_flag{"--help"};
  for (const auto& [path, flags] : reference) every_flag.insert(flags.begin(), flags.end());
  const auto is_group = [&](const std::string& path) {
    return std::any_of(reference.begin(), reference.end(), [&](const auto& each) { return each.first.starts_with(path + " "); });
  };
  const auto check = [&](const std::string& line) {
    const auto words = words_of(line);
    if (words.empty()) return;
    if (words[0] != "ilm") {
      const auto flag = flag_of(words[0]);
      if (!flag.empty() && !every_flag.contains(flag)) out.push_back("no such flag: " + line);
      return;
    }
    if (words.size() == 1) return;
    if (words[1] == "help") {
      if (words.size() != 3 || !topics.contains(words[2])) out.push_back("no such help topic: " + line);
      return;
    }
    const auto path = command_of(words, reference);
    if (path.empty() || (is_group(path) && words.size() > words_of(path).size())) {
      out.push_back("no such command: " + line);
      return;
    }
    named.insert(path);
    for (const auto& word : words) {
      const auto flag = flag_of(word);
      if (!flag.empty() && !reference.at(path).contains(flag)) out.push_back("no flag " + flag + ": " + line);
    }
  };
  const auto read = read_skill(skill);
  for (const auto& line : read.inlines) check(line);
  for (const auto& line : read.examples) {
    if (!line.empty() && !line.starts_with("ilm ")) out.push_back("not an ilm command: " + line);
    check(line);
    for (const char* never : {"ilm auth token", "--show-token", " -t", "--yes", " -y", "--confirm"})
      if (line.find(never) != std::string::npos) out.push_back("prints a token or skips a confirmation: " + line);
    if (command_of(words_of(line), reference) == "ilm token create" && !to_a_new_file(line)) out.push_back("shows a new token to others: " + line);
  }
  for (const auto& [path, flags] : reference)
    if (!is_group(path) && !named.contains(path)) out.push_back("not named: " + path);
  return out;
}

const Reference small{{"ilm repo", {}}, {"ilm repo view", {"--json", "-q", "--jq"}}, {"ilm api", {"--method"}}};
const std::string both = "`ilm repo view` and `ilm api`.\n";

TEST(SkillCheck, ReadsTheReferencesCommandsAndFlags) {
  const auto got = read_reference(
      "ilm repo <command> [flags]\n\n  Manage repositories\n\nilm repo view [<repository>] [flags]\n\n  View one\n\n"
      "  -q, --jq expression   Filter using `--json`\n      --json fields     Output JSON\n\nilm api <endpoint> [flags]\n\n  Ask\n\n"
      "      --method string   The method\n");
  EXPECT_EQ(got, small);
}

TEST(SkillCheck, FindsWhatDoesNotExistAndWhatIsMissing) {
  const std::set<std::string> topics{"reference"};
  EXPECT_EQ(faults(both + "`ilm help reference`, `--json`\n```\nilm repo view a/b --json name\n```\n", small, topics), Words{});
  for (const char* wrong : {"`ilm pr list`", "`ilm repo fork`", "`ilm repo view --web`", "`--web`", "`ilm help pages`", "```\nilm pr merge 1\n```",
                            "```\nilm api --method=GET -X\n```", "```\ncurl forge\n```"})
    EXPECT_EQ(faults(both + wrong + "\n", small, topics).size(), 1u) << wrong;
  EXPECT_EQ(faults("`ilm api`\n", small, topics), Words{"not named: ilm repo view"});
}

TEST(SkillCheck, FindsAnExampleThatPrintsATokenOrSkipsAConfirmation) {
  const Reference risky{
      {"ilm auth", {}}, {"ilm auth token", {}}, {"ilm auth status", {"--show-token", "-t"}}, {"ilm repo", {}}, {"ilm repo delete", {"--yes", "-y"}}};
  const std::string all = "`ilm auth token`, `ilm auth status --show-token`, `ilm repo delete --yes`\n";
  EXPECT_EQ(faults(all, risky, {}), Words{});
  for (const char* wrong : {"ilm auth token", "ilm auth token | pbcopy", "ilm auth status --show-token", "ilm auth status -t", "ilm repo delete a/b --yes",
                            "ilm repo delete a/b -y"})
    EXPECT_EQ(faults(all + "```\n" + wrong + "\n```\n", risky, {}).size(), 1u) << wrong;
}

// A new token's text goes to a new file that ilm makes, and to no terminal,
// program or redirection an example chose.
TEST(SkillCheck, FindsAnExampleThatShowsANewToken) {
  const Reference tokens{{"ilm token", {}}, {"ilm token create", {"--scope", "--output"}}};
  const std::string named = "`ilm token create`\n";
  const auto example = [&](const std::string& line) { return faults(named + "```\n" + line + "\n```\n", tokens, {}); };
  const std::string create = "ilm token create ci --scope admin";
  EXPECT_EQ(example(create + " --output token.txt"), Words{});
  for (const char* wrong : {"", " > token.txt", " | cat", " --output", " --output --scope", " --output /dev/stdout", " --output token.txt | cat",
                            " --output token.txt; cat token.txt", " --output token.txt && cat token.txt"})
    EXPECT_EQ(example(create + wrong).size(), 1u) << wrong;
  EXPECT_EQ(example("(umask 077; set -C; " + create + " > token.txt)").size(), 1u);
}

class Skill : public testing::Test {
 protected:
  std::string ilm(Words words) {
    words.insert(words.begin(), ILM_BINARY);
    dannan::test::ChildOptions options;
    options.environment = {"ILM_CONFIG_DIR=" + (directory.path() / "ilm").string(), "PATH=/usr/bin:/bin"};
    dannan::test::ChildProcess child(words, directory.path() / "error", options);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(60);
    auto out = child.read_all(deadline);
    EXPECT_EQ(child.wait(deadline).value_or(-1), 0);
    return out;
  }

  static std::string text() {
    std::ifstream in(ILMARINEN_SOURCE_DIR "/skills/ilm/SKILL.md", std::ios::binary);
    EXPECT_TRUE(in) << "skills/ilm/SKILL.md is not there";
    return {std::istreambuf_iterator<char>(in), {}};
  }

  // The first words of the lines of `section` in a command's help.
  static std::set<std::string> section(const std::string& help, const std::string& title) {
    std::set<std::string> out;
    bool in = false;
    for (const auto& line : lines_of(help)) {
      if (line == title) {
        in = true;
      } else if (in && line.empty()) {
        break;
      } else if (in) {
        out.insert(line);
      }
    }
    return out;
  }

  dannan::test::TempDir directory;
};

TEST_F(Skill, NamesOnlyWhatIlmHasAndEveryCommandOfIt) {
  const auto reference = read_reference(ilm({"help", "reference"}));
  ASSERT_TRUE(reference.contains("ilm repo view")) << "the reference was not read";
  std::set<std::string> topics;
  for (const auto& line : section(ilm({"--help"}), "HELP TOPICS")) {
    const auto name = words_of(line).at(0);
    topics.insert(name.substr(0, name.find(':')));
  }
  for (const auto& fault : faults(text(), reference, topics)) ADD_FAILURE() << fault;
}

TEST_F(Skill, NamesOnlyTheJsonFieldsACommandHas) {
  const auto reference = read_reference(ilm({"help", "reference"}));
  size_t checked = 0;
  for (const auto& line : read_skill(text()).examples) {
    const auto words = words_of(line);
    const auto json = std::find(words.begin(), words.end(), "--json");
    if (json == words.end() || json + 1 == words.end()) continue;
    auto command = words_of(command_of(words, reference));
    ASSERT_FALSE(command.empty()) << line;
    command.erase(command.begin());
    command.push_back("--help");
    std::set<std::string> fields;
    for (const auto& each : section(ilm(command), "JSON FIELDS"))
      for (const auto& field : words_of(each)) fields.insert(field.substr(0, field.find(',')));
    std::istringstream wanted(*(json + 1));
    for (std::string field; std::getline(wanted, field, ','); ++checked) EXPECT_TRUE(fields.contains(field)) << field << ": " << line;
  }
  EXPECT_GT(checked, 0u) << "no example uses --json";
}

}  // namespace
