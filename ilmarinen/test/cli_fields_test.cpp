//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The fields `ilm api` takes, read as `gh api` reads its own
// (TODO/2026-12-14-ilm.md, "Conformance to gh").

#include <gtest/gtest.h>

#include <stdexcept>

#include "ilmarinen/cli/fields.h"
#include "ilmarinen/cli/printing.h"

namespace ilmarinen::cli {
namespace {

using Words = std::vector<std::string>;

const FieldSources sources{[](const std::string& name) {
                             if (name == "none") throw std::runtime_error("none: no such file");
                             return "in " + name;
                           },
                           [](const std::string& text) { return text == "{owner}" ? std::string("ada") : text; }};

std::string read(const Words& raw, const Words& typed = {}) {
  try {
    return json_text(read_fields(raw, typed, sources));
  } catch (const std::runtime_error& error) {
    return error.what();
  }
}

TEST(CliFields, ARawFieldIsAString) {
  EXPECT_EQ(read({"a=1", "b=true", "c=", "d=x=y", "e=@f"}), R"({"a":"1","b":"true","c":"","d":"x=y","e":"@f"})");
  EXPECT_EQ(read({}), "{}");
}

TEST(CliFields, ATypedFieldIsWhatItLooksLike) {
  EXPECT_EQ(read({}, {"a=1", "b=-2", "c=+3", "d=true", "e=false", "f=null", "g=1.5", "h=x", "i="}),
            R"({"a":1,"b":-2,"c":3,"d":true,"e":false,"f":null,"g":"1.5","h":"x","i":""})");
  EXPECT_EQ(read({}, {"a=+-3"}), R"({"a":"+-3"})");
  EXPECT_EQ(read({}, {"a=@notes.md", "b=@-", "c={owner}"}), R"({"a":"in notes.md","b":"in -","c":"ada"})");
  EXPECT_EQ(read({}, {"a=99999999999999999999"}), R"({"a":"99999999999999999999"})");
  EXPECT_EQ(read({}, {"a[b]=@none"}), "error parsing \"a[b]\" value: none: no such file");
}

TEST(CliFields, KeysNest) {
  EXPECT_EQ(read({"a[b]=1", "a[c][d]=2"}), R"({"a":{"b":"1","c":{"d":"2"}}})");
  EXPECT_EQ(read({"a[]=1", "a[]=2"}), R"({"a":["1","2"]})");
  EXPECT_EQ(read({"a[]"}), R"({"a":[]})");
  EXPECT_EQ(read({"a[b][]=1"}), R"({"a":{"b":["1"]}})");
}

TEST(CliFields, AKeyGivenAgainBeginsTheNextItem) {
  EXPECT_EQ(read({"a[][x]=1", "a[][y]=2", "a[][x]=3"}), R"({"a":[{"x":"1","y":"2"},{"x":"3"}]})");
  EXPECT_EQ(read({"a[][x][]=1", "a[][x][]=2"}), R"({"a":[{"x":["1","2"]}]})");
}

TEST(CliFields, WhatCannotBeReadIsRefused) {
  EXPECT_EQ(read({"abc"}), "invalid key: \"abc\"");
  EXPECT_EQ(read({""}), "invalid key: \"\"");
  EXPECT_EQ(read({"a[b]"}), "field \"a[b]\" requires a value separated by an '=' sign");
  EXPECT_EQ(read({"a=1", "a=2"}), "unexpected override existing field under \"a\"");
  EXPECT_EQ(read({"a=1", "a[b]=2"}), "expected map type under \"a\", got string");
  EXPECT_EQ(read({"a[b]=1", "a[]=2"}), "expected array type under \"a\", got map");
}

TEST(CliFields, PlaceholdersAreTheRepositorys) {
  const auto fill = [](const std::string& text) { return fill_placeholders(text, [](const std::string& name) { return "<" + name + ">"; }); };
  EXPECT_EQ(fill("repos/{owner}/{repo}/x?ref={branch}"), "repos/<owner>/<repo>/x?ref=<branch>");
  EXPECT_EQ(fill("repos/:owner/:repo"), "repos/<owner>/<repo>");
  EXPECT_EQ(fill(":owners :owner_ :repo. {user} {owner {Owner} {} : {"), ":owners :owner_ <repo>. {user} {owner {Owner} {} : {");
  EXPECT_EQ(fill(""), "");
}

TEST(CliFields, FieldsJoinAPathsQuery) {
  const auto query = [](const std::string& path, const Words& typed) { return with_query(path, read_fields({}, typed, sources)); };
  EXPECT_EQ(query("users", {}), "users");
  EXPECT_EQ(query("users", {"b=x y&z", "a=2"}), "users?a=2&b=x+y%26z");
  EXPECT_EQ(query("users?c=1", {"a=true", "b=null"}), "users?c=1&a=true&b=");
  EXPECT_EQ(query("users", {"a[]=1", "a[]=2"}), "users?a%5B%5D=1&a%5B%5D=2");
}

}  // namespace
}  // namespace ilmarinen::cli
