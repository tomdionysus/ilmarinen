//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The grammar `ilm` shares with `gh` (TODO/2026-12-14-ilm.md, "Conformance to
// gh"): what a script written for `gh` passes is read the same way, and what
// cannot be read is refused in the same words.

#include <gtest/gtest.h>

#include "ilmarinen/cli/flags.h"

namespace ilmarinen::cli {
namespace {

using Words = std::vector<std::string>;

// `gh api`'s own, which has one of each kind.
const std::vector<Flag> flags{{"method", 'X', Flag::Kind::value, "string", "The method"},
                              {"raw-field", 'f', Flag::Kind::list, "key=value", "A string parameter"},
                              {"include", 'i', Flag::Kind::toggle, {}, "The answer's fields"},
                              {"silent", 0, Flag::Kind::toggle, {}, "No body"},
                              {"jq", 'q', Flag::Kind::value, "string", "A query"}};

std::string refusal(const Words& given) {
  try {
    Arguments read(flags, given);
  } catch (const UsageError& error) {
    return error.what();
  }
  return "read";
}

TEST(CliFlags, AValueComesEveryWayGhTakesIt) {
  for (const auto& given : {Words{"--method", "PUT"}, Words{"--method=PUT"}, Words{"-X", "PUT"}, Words{"-XPUT"}, Words{"-X=PUT"}})
    EXPECT_EQ(Arguments(flags, given).value("method"), "PUT") << given.front();
}

TEST(CliFlags, AValueMayBeEmptyOrBeginWithADash) {
  EXPECT_EQ(Arguments(flags, {"--method="}).value("method"), "");
  EXPECT_EQ(Arguments(flags, {"--method", "--include"}).value("method"), "--include");
  EXPECT_FALSE(Arguments(flags, {"--method", "--include"}).on("include"));
  EXPECT_EQ(Arguments(flags, {"-f", "a=b=c"}).list("raw-field"), Words{"a=b=c"});
}

TEST(CliFlags, AListKeepsEveryValueInOrderAndAValueTheLast) {
  const Arguments read(flags, {"-f", "a=1", "--raw-field=b=2", "-fa=3", "-X", "PUT", "-X", "POST"});
  EXPECT_EQ(read.list("raw-field"), (Words{"a=1", "b=2", "a=3"}));
  EXPECT_EQ(read.value("method"), "POST");
  EXPECT_EQ(read.list("method"), Words{"POST"});
}

TEST(CliFlags, AToggleTakesAValueOnlyAfterEquals) {
  const Arguments read(flags, {"--include", "false"});
  EXPECT_TRUE(read.on("include"));
  EXPECT_EQ(read.positional(), Words{"false"});
  EXPECT_FALSE(Arguments(flags, {"--include=false"}).on("include"));
  EXPECT_TRUE(Arguments(flags, {"--include=false"}).given("include"));
  EXPECT_FALSE(Arguments(flags, {"-i=0"}).on("include"));
  EXPECT_TRUE(Arguments(flags, {"-i=T"}).on("include"));
}

TEST(CliFlags, ShorthandsShareADash) {
  const Arguments read(flags, {"-iq", ".id", "repos"});
  EXPECT_TRUE(read.on("include"));
  EXPECT_EQ(read.value("jq"), ".id");
  EXPECT_EQ(read.positional(), Words{"repos"});
  EXPECT_EQ(Arguments(flags, {"-iq.id"}).value("jq"), ".id");
}

TEST(CliFlags, FlagsComeAnywhereAndTwoDashesEndThem) {
  const Arguments read(flags, {"user", "--silent", "-", "--", "--include", "-X"});
  EXPECT_TRUE(read.on("silent"));
  EXPECT_FALSE(read.given("include"));
  EXPECT_EQ(read.positional(), (Words{"user", "-", "--include", "-X"}));
}

TEST(CliFlags, WhatIsNotGivenIsToldFromWhatIs) {
  const Arguments read(flags, {});
  EXPECT_FALSE(read.given("method"));
  EXPECT_EQ(read.value("method"), std::nullopt);
  EXPECT_TRUE(read.list("raw-field").empty());
  EXPECT_FALSE(read.on("silent"));
  EXPECT_FALSE(read.help());
}

TEST(CliFlags, EveryCommandTakesHelp) {
  EXPECT_TRUE(Arguments({}, {"--help"}).help());
  EXPECT_TRUE(Arguments({}, {"-h"}).help());
  // `gh auth login` has an -h of its own, which is not help.
  const Arguments read({{"hostname", 'h', Flag::Kind::value, "string", "The host"}}, {"-h", "git.example.org"});
  EXPECT_FALSE(read.help());
  EXPECT_EQ(read.value("hostname"), "git.example.org");
}

TEST(CliFlags, WhatCannotBeReadIsRefusedInGhsWords) {
  EXPECT_EQ(refusal({"--nope"}), "unknown flag: --nope");
  EXPECT_EQ(refusal({"--nope=1"}), "unknown flag: --nope");
  EXPECT_EQ(refusal({"-iz"}), "unknown shorthand flag: 'z' in -iz");
  EXPECT_EQ(refusal({"--method"}), "flag needs an argument: --method");
  EXPECT_EQ(refusal({"-iX"}), "flag needs an argument: 'X' in -iX");
  EXPECT_EQ(refusal({"--=x"}), "bad flag syntax: --=x");
  EXPECT_EQ(refusal({"---x"}), "bad flag syntax: ---x");
  EXPECT_EQ(refusal({"--include=perhaps"}), "invalid argument \"perhaps\" for \"-i, --include\" flag: not true or false");
}

}  // namespace
}  // namespace ilmarinen::cli
