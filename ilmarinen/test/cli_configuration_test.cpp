//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// Where `ilm` keeps its settings and tokens, and which host and token a
// command uses, as `gh` decides them (TODO/2026-12-14-ilm.md, "Conformance to
// gh": hosts, configuration).

#include <gtest/gtest.h>

#include "ilmarinen/cli/configuration.h"
#include "ilmarinen/cli/flags.h"
#include "ilmarinen/test/cli_fakes.h"

namespace ilmarinen::cli {
namespace {

dannan::identity::Secret secret(const std::string& text) {
  return dannan::identity::Secret(std::span(reinterpret_cast<const uint8_t*>(text.data()), text.size()));
}

struct CliConfiguration : ::testing::Test {
  testing::FakeEnvironment environment;
  testing::FakeFiles files;
  CliConfiguration() { environment.set["ILM_CONFIG_DIR"] = "/c"; }

  // Read afresh, as the next command reads it.
  Configuration open() { return {environment, files}; }
  std::string token(const std::string& host, const std::optional<std::string>& user = std::nullopt) {
    const auto found = open().token(host, user);
    if (!found) return "none";
    const auto bytes = found->text.reveal();
    return std::string(bytes.begin(), bytes.end()) + " from " + found->source;
  }
  std::string refusal(const std::function<void(Configuration&)>& act) {
    auto configuration = open();
    try {
      act(configuration);
    } catch (const std::runtime_error& error) {
      return error.what();
    }
    return "done";
  }
};

TEST_F(CliConfiguration, TheDirectoryIsTheFirstTheEnvironmentNames) {
  environment.set = {{"ILM_CONFIG_DIR", "/own"}, {"XDG_CONFIG_HOME", "/xdg"}, {"HOME", "/home/ada"}};
  EXPECT_EQ(open().directory(), "/own");
  environment.set["ILM_CONFIG_DIR"] = "";
  EXPECT_EQ(open().directory(), "/xdg/ilm");
  environment.set.erase("XDG_CONFIG_HOME");
  EXPECT_EQ(open().directory(), "/home/ada/.config/ilm");
  environment.set.clear();
  EXPECT_THROW(open().directory(), std::runtime_error);
}

TEST_F(CliConfiguration, SigningInIsKeptInHostsYml) {
  open().sign_in("git.example.org", "ada", secret("ilm_a"));
  const auto kept = YAML::Load(files.held.at("/c/hosts.yml"));
  EXPECT_EQ(kept["git.example.org"]["user"].Scalar(), "ada");
  EXPECT_EQ(kept["git.example.org"]["users"]["ada"]["oauth_token"].Scalar(), "ilm_a");
  EXPECT_EQ(token("git.example.org"), "ilm_a from /c/hosts.yml");
  EXPECT_EQ(token("other.example.org"), "none");
}

TEST_F(CliConfiguration, TheLastAccountSignedInIsTheActiveOne) {
  open().sign_in("h", "ada", secret("ilm_a"));
  open().sign_in("h", "bob", secret("ilm_b"));
  const auto all = open().accounts();
  ASSERT_EQ(all.size(), 2u);
  EXPECT_EQ(all[0].user, "ada");
  EXPECT_FALSE(all[0].active);
  EXPECT_EQ(all[1].user, "bob");
  EXPECT_TRUE(all[1].active);
  EXPECT_EQ(token("h"), "ilm_b from /c/hosts.yml");
  EXPECT_EQ(token("h", "ada"), "ilm_a from /c/hosts.yml");
  EXPECT_TRUE(open().switch_to("h", "ada"));
  EXPECT_EQ(token("h"), "ilm_a from /c/hosts.yml");
  EXPECT_FALSE(open().switch_to("h", "eve"));
}

TEST_F(CliConfiguration, SigningOutLeavesAnotherAccountActiveAndThenNoHost) {
  open().sign_in("h", "ada", secret("ilm_a"));
  open().sign_in("h", "bob", secret("ilm_b"));
  EXPECT_FALSE(open().sign_out("h", "eve"));
  EXPECT_TRUE(open().sign_out("h", "bob"));
  EXPECT_EQ(token("h"), "ilm_a from /c/hosts.yml");
  EXPECT_EQ(token("h", "bob"), "none");
  EXPECT_TRUE(open().sign_out("h", "ada"));
  EXPECT_TRUE(open().hosts().empty());
  EXPECT_EQ(files.held.at("/c/hosts.yml").find("ilm_"), std::string::npos);
}

TEST_F(CliConfiguration, TheHostIsTheNamedOneElseTheOnlyOne) {
  EXPECT_EQ(open().default_host(), std::nullopt);
  open().sign_in("one", "ada", secret("ilm_a"));
  EXPECT_EQ(open().default_host(), "one");
  open().sign_in("two", "ada", secret("ilm_b"));
  EXPECT_EQ(open().default_host(), std::nullopt);
  environment.set["ILM_HOST"] = "Git.Example.ORG:8443";
  EXPECT_EQ(open().default_host(), "git.example.org:8443");
}

TEST_F(CliConfiguration, TheEnvironmentsTokenIsForTheDefaultHostOnly) {
  open().sign_in("one", "ada", secret("ilm_a"));
  environment.set["ILM_TOKEN"] = "ilm_env";
  EXPECT_EQ(token("one"), "ilm_env from ILM_TOKEN");
  EXPECT_EQ(token("one", "ada"), "ilm_a from /c/hosts.yml");
  // A command that names another host does not hand it this one's token.
  EXPECT_EQ(token("evil"), "none");
  environment.set["ILM_HOST"] = "two";
  EXPECT_EQ(token("two"), "ilm_env from ILM_TOKEN");
  EXPECT_EQ(token("one"), "ilm_a from /c/hosts.yml");
}

TEST_F(CliConfiguration, WithNothingSignedInTheEnvironmentsTokenIsForTheHostNamed) {
  environment.set["ILM_TOKEN"] = "ilm_env";
  EXPECT_EQ(token("one"), "ilm_env from ILM_TOKEN");
  environment.set["ILM_TOKEN"] = "";
  EXPECT_EQ(token("one"), "none");
}

TEST_F(CliConfiguration, ASettingIsTheHostsThenTheFilesThenItsDefault) {
  open().sign_in("h", "ada", secret("ilm_a"));
  EXPECT_EQ(open().get("git_protocol", "h"), "https");
  EXPECT_TRUE(open().set("git_protocol", "ssh"));
  EXPECT_EQ(open().get("git_protocol"), "ssh");
  EXPECT_EQ(open().get("git_protocol", "h"), "ssh");
  EXPECT_TRUE(open().set("git_protocol", "https", "h"));
  EXPECT_EQ(open().get("git_protocol"), "ssh");
  EXPECT_EQ(open().get("git_protocol", "h"), "https");
  EXPECT_EQ(token("h"), "ilm_a from /c/hosts.yml");
  EXPECT_EQ(open().list("h").front(), (std::pair<std::string, std::string>("git_protocol", "https")));
  // Nothing in hosts.yml but the settings is one.
  EXPECT_EQ(open().get("users", "h"), std::nullopt);
  EXPECT_EQ(open().get("user", "h"), std::nullopt);
}

TEST_F(CliConfiguration, AValueASettingDoesNotTakeIsRefusedInGhsWords) {
  EXPECT_EQ(refusal([](Configuration& it) { it.set("git_protocol", "carrier-pigeon"); }),
            "failed to set \"git_protocol\" to \"carrier-pigeon\": valid values are 'https', 'ssh'");
  EXPECT_EQ(refusal([](Configuration& it) { it.set("git_protocol", "ssh", "nowhere"); }), "not signed in to nowhere");
  EXPECT_EQ(files.written, 0u);
}

TEST_F(CliConfiguration, TheLongestAnswerIsANumberAboveNothing) {
  EXPECT_EQ(open().longest_answer(), uint64_t{64} << 20);
  EXPECT_TRUE(open().set("api.max_body", "1000"));
  EXPECT_EQ(open().longest_answer(), 1000u);
  for (const char* bad : {"", "0", "-1", "1k", "99999999999999999999"})
    EXPECT_EQ(refusal([&](Configuration& it) { it.set("api.max_body", bad); }),
              "failed to set \"api.max_body\" to \"" + std::string(bad) + "\": it is a number above 0");
  // One written by hand is refused where it is used, and can still be mended.
  files.held["/c/config.yml"] = "api.max_body: lots\n";
  EXPECT_EQ(refusal([](Configuration& it) { it.longest_answer(); }), "/c/config.yml: api.max_body is not a number above 0");
  EXPECT_TRUE(open().set("api.max_body", "5"));
  EXPECT_EQ(open().longest_answer(), 5u);
}

TEST_F(CliConfiguration, AFiltersLimitsAreNumbersAboveNothing) {
  const auto standing = open().jq_limits();
  EXPECT_EQ(standing.bytes, size_t{16} << 20);
  EXPECT_GE(standing.depth, 10000u);
  EXPECT_GE(standing.calls, 10000u);
  EXPECT_EQ(standing.value_depth, 100000u);
  EXPECT_TRUE(open().set("jq.max_bytes", "7"));
  EXPECT_TRUE(open().set("jq.max_depth", "8"));
  EXPECT_TRUE(open().set("jq.max_calls", "9"));
  EXPECT_TRUE(open().set("jq.max_value_depth", "10"));
  EXPECT_EQ(open().jq_limits().bytes, 7u);
  EXPECT_EQ(open().jq_limits().depth, 8u);
  EXPECT_EQ(open().jq_limits().calls, 9u);
  EXPECT_EQ(open().jq_limits().value_depth, 10u);
  for (const std::string key : {"jq.max_bytes", "jq.max_depth", "jq.max_calls", "jq.max_value_depth"}) {
    for (const char* bad : {"", "0", "-1", "1k", "99999999999999999999"})
      EXPECT_EQ(refusal([&](Configuration& it) { it.set(key, bad); }), "failed to set \"" + key + "\" to \"" + bad + "\": it is a number above 0");
    files.held["/c/config.yml"] = key + ": lots\n";
    EXPECT_EQ(refusal([](Configuration& it) { (void)it.jq_limits(); }), "/c/config.yml: " + key + " is not a number above 0");
    EXPECT_TRUE(open().set(key, "5"));
    EXPECT_NO_THROW((void)open().jq_limits());
  }
}

TEST_F(CliConfiguration, WhatItDoesNotKnowIsKept) {
  files.held["/c/config.yml"] = "aliases:\n  co: pr checkout\nmine: 3\n";
  EXPECT_FALSE(open().set("theirs", "4"));
  EXPECT_TRUE(open().set("pager", "less"));
  const auto kept = YAML::Load(files.held.at("/c/config.yml"));
  EXPECT_EQ(kept["aliases"]["co"].Scalar(), "pr checkout");
  EXPECT_EQ(kept["mine"].Scalar(), "3");
  EXPECT_EQ(open().get("theirs"), "4");
  EXPECT_EQ(open().get("nothing"), std::nullopt);
}

TEST_F(CliConfiguration, AFileThatCannotBeReadIsNamedAndNotQuotedOrReplaced) {
  const std::string broken = "h:\n  users: {ada: {oauth_token: ilm_secret\n";
  files.held["/c/hosts.yml"] = broken;
  const auto why = refusal([](Configuration& it) { it.sign_in("h", "bob", secret("ilm_b")); });
  EXPECT_NE(why.find("/c/hosts.yml"), std::string::npos) << why;
  EXPECT_EQ(why.find("ilm_secret"), std::string::npos) << why;
  EXPECT_EQ(files.held["/c/hosts.yml"], broken);
  files.held["/c/hosts.yml"] = "- a\n- b\n";
  EXPECT_EQ(refusal([](Configuration& it) { it.hosts(); }), "/c/hosts.yml is not a map of settings");
  // A host with nothing under it is a host with no account.
  files.held["/c/hosts.yml"] = "h:\n";
  EXPECT_TRUE(open().accounts().empty());
  EXPECT_EQ(token("h"), "none");
}

TEST_F(CliConfiguration, AKeyThatIsNoNameIsPassedOverAndKept) {
  for (const std::string key : {"? [x]\n: y\n", "? {a: b}\n: y\n", "~: y\n"}) {
    files.held["/c/hosts.yml"] = key + "h: {user: ada, users: {ada: {oauth_token: ilm_a}}}\n";
    EXPECT_EQ(open().hosts(), std::vector<std::string>{"h"}) << key;
    EXPECT_EQ(open().default_host(), "h") << key;
    EXPECT_EQ(token("h"), "ilm_a from /c/hosts.yml") << key;
    open().sign_in("h", "bob", secret("ilm_b"));
    EXPECT_EQ(YAML::Load(files.held.at("/c/hosts.yml")).size(), 2u) << key;
  }
}

TEST_F(CliConfiguration, WhatIsNotAMapIsNotWrittenUnder) {
  const auto sign_in = [](Configuration& it) { it.sign_in("h", "ada", secret("ilm_a")); };
  const auto held = [&](const std::string& text, const std::function<void(Configuration&)>& act) {
    files.held["/c/hosts.yml"] = text;
    const auto why = refusal(act);
    EXPECT_EQ(files.held["/c/hosts.yml"], text);
    return why;
  };
  EXPECT_EQ(held("h: x\n", sign_in), "/c/hosts.yml: h is not a map");
  EXPECT_EQ(held("h: [x]\n", sign_in), "/c/hosts.yml: h is not a map");
  EXPECT_EQ(held("h: {users: x}\n", sign_in), "/c/hosts.yml: users of h is not a map");
  EXPECT_EQ(held("h: {users: {ada: x}}\n", sign_in), "/c/hosts.yml: ada of h is not a map");
  EXPECT_EQ(held("h: x\n", [](Configuration& it) { it.set("git_protocol", "ssh", "h"); }), "/c/hosts.yml: h is not a map");
  // Nothing there is room for one.
  files.held["/c/hosts.yml"] = "h: {users: }\n";
  open().sign_in("h", "ada", secret("ilm_a"));
  EXPECT_EQ(token("h"), "ilm_a from /c/hosts.yml");
}

TEST_F(CliConfiguration, WhatWouldNotBeReadBackIsNotWritten) {
  const std::string text = "? []\n: y\nh: {user: bob, users: {bob: {oauth_token: ilm_b}}}\n";
  files.held["/c/hosts.yml"] = text;
  files.held["/c/config.yml"] = "? []\n: y\n";
  const std::string left = " is left as it was: what is in it cannot be written again without loss";
  EXPECT_EQ(refusal([](Configuration& it) { it.sign_in("h", "ada", secret("ilm_a")); }), "/c/hosts.yml" + left);
  EXPECT_EQ(refusal([](Configuration& it) { it.set("pager", "less"); }), "/c/config.yml" + left);
  EXPECT_EQ(files.held["/c/hosts.yml"], text);
  EXPECT_EQ(files.held["/c/config.yml"], "? []\n: y\n");
  EXPECT_EQ(token("h"), "ilm_b from /c/hosts.yml");
}

TEST_F(CliConfiguration, EveryOrdinaryWayToWriteAFileIsWrittenAgain) {
  for (const std::string text :
       {"a: ''\n", "a: \"x: y # z\"\n", "a: |\n  one\n  two\n", "a:\n", "a: {}\nb: []\n", "a: &x {n: 1}\nb: *x\n", "a: 'true'\nb: true\n", "'1': x\n",
        "a: !mine x\n", "a: \"\\t\\x01\\u00e9\"\n", "a: [1, {b: [c, d]}]\n", "# a remark\n---\na: b\n"}) {
    files.held["/c/config.yml"] = text;
    EXPECT_EQ(refusal([](Configuration& it) { it.set("pager", "less"); }), "done") << text;
    EXPECT_EQ(open().get("pager"), "less") << text;
  }
}

TEST(CliHostName, IsAHostAndMaybeAPort) {
  EXPECT_EQ(host_name("Git.Example.Org"), "git.example.org");
  EXPECT_EQ(host_name("localhost:8443"), "localhost:8443");
  EXPECT_EQ(host_name("[::1]:8443"), "[::1]:8443");
  for (const char* not_one : {"", "https://h", "h/path", "ada@h", "h:", "h:0", "h:99999", "h x", "h?q", "h#f"})
    EXPECT_THROW(host_name(not_one), UsageError) << not_one;
}

}  // namespace
}  // namespace ilmarinen::cli
