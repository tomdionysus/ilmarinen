//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// `ilm api` behaves as `gh api` does (TODO/2026-12-14-ilm.md, "Conformance
// to gh"): its method, parameters, pages, output and failures.

#include <gtest/gtest.h>

#include <deque>

#include "ilmarinen/cli/api.h"
#include "ilmarinen/test/cli_fakes.h"

namespace ilmarinen::cli {
namespace {

using boost::beast::http::field;
using dannan::http::Verb;
using Reply = dannan::contract::Outcome<dannan::http::ClientResponse>;
using Words = std::vector<std::string>;

struct CliApi : ::testing::Test {
  testing::FakeEnvironment environment;
  testing::FakeFiles files;
  testing::FakeRequester requester;
  testing::FakeTerminal terminal;
  testing::FakeWall wall;
  testing::FakeZone zone;
  testing::FakeVariables variables;
  const testing::FakeStack stack;
  Surroundings surroundings{wall, zone, variables, stack, testing::few_jq_limits};
  // What the forge answers, in turn; then an empty array.
  std::deque<dannan::http::ClientResponse> answers;

  CliApi() {
    environment.set["ILM_CONFIG_DIR"] = "/c";
    files.held["/c/hosts.yml"] = "h: {user: ada, users: {ada: {oauth_token: ilm_h}}}\n";
    requester.answer = [this](const dannan::http::ClientRequest& request) {
      auto out = answers.empty() ? answer("[]") : answers.front();
      if (!answers.empty()) answers.pop_front();
      out.url = request.url;
      return Reply::success(std::move(out));
    };
  }
  static dannan::http::ClientResponse answer(const std::string& body, unsigned status = 200, const std::string& type = "application/json") {
    dannan::http::ClientResponse out;
    out.status = status;
    out.body = body;
    if (!type.empty()) out.headers.set(field::content_type, type);
    return out;
  }
  static dannan::http::ClientResponse page(const std::string& body, const std::string& next) {
    auto out = answer(body);
    if (!next.empty()) out.headers.set(field::link, "<" + next + ">; rel=\"next\"");
    return out;
  }
  int run(Words words) {
    words.insert(words.begin(), "api");
    Configuration configuration(environment, files);
    Forge forge(requester, configuration, "ilm/1");
    Command root;
    root.name = "ilm";
    root.summary = "The forge";
    root.commands.push_back(api_command(forge, files, terminal, surroundings, [](const std::string& name) -> std::string {
      if (name == "branch") throw std::runtime_error("no branch");
      return name == "owner" ? "ada" : "engine";
    }));
    return dispatch(root, words, terminal);
  }
  dannan::http::ClientRequest last() const { return requester.asked.empty() ? dannan::http::ClientRequest{} : requester.asked.back(); }
  // "GET url body" of the last request.
  std::string asked() const {
    if (requester.asked.empty()) return "nothing";
    const auto& last = requester.asked.back();
    return std::string(to_string(last.method)) + " " + last.url + (last.body.empty() ? "" : " " + last.body);
  }
};

TEST_F(CliApi, APathIsAskedForAndItsBodyPrintedAsItCame) {
  answers = {answer("{\"a\": 1}\n")};
  EXPECT_EQ(run({"users"}), 0);
  EXPECT_EQ(asked(), "GET https://h/api/v1/users");
  EXPECT_EQ(requester.asked.at(0).headers[field::authorization], "Bearer ilm_h");
  EXPECT_EQ(terminal.printed, "{\"a\": 1}\n");
  EXPECT_EQ(terminal.complained, "");
}

TEST_F(CliApi, JsonIsIndentedOnATerminal) {
  terminal.out_terminal = true;
  answers = {answer(R"({"a":1})"), answer("{a b}", 200, "text/plain")};
  EXPECT_EQ(run({"users"}), 0);
  EXPECT_EQ(run({"text"}), 0);
  EXPECT_EQ(terminal.printed, "{\n  \"a\": 1\n}\n{a b}");
}

TEST_F(CliApi, ParametersMakeAPostUnlessTheMethodIsGiven) {
  run({"repos", "-f", "name=007", "-F", "private=true", "-F", "owner={owner}"});
  EXPECT_EQ(asked(), R"(POST https://h/api/v1/repos {"name":"007","private":true,"owner":"ada"})");
  EXPECT_EQ(last().headers[field::content_type], "application/json");
  run({"repos", "-X", "get", "-f", "name=007"});
  EXPECT_EQ(asked(), "GET https://h/api/v1/repos?name=007");
  run({"repos/1", "-X", "patch", "-F", "private=false"});
  EXPECT_EQ(asked(), R"(PATCH https://h/api/v1/repos/1 {"private":false})");
  run({"repos/1", "-X", "DELETE"});
  EXPECT_EQ(asked(), "DELETE https://h/api/v1/repos/1");
}

TEST_F(CliApi, AFileIsTheBodyAndTheParametersGoToTheQuery) {
  files.held["body.json"] = R"({"x": 1})";
  run({"repos", "--input", "body.json", "-f", "a=b"});
  EXPECT_EQ(asked(), R"(POST https://h/api/v1/repos?a=b {"x": 1})");
  terminal.input = "typed";
  run({"repos", "-X", "PUT", "--input", "-"});
  EXPECT_EQ(asked(), "PUT https://h/api/v1/repos typed");
  EXPECT_EQ(run({"repos", "--input", "none"}), 1);
  EXPECT_EQ(terminal.complained, "open none: no such file or directory\n");
}

TEST_F(CliApi, ThePathIsOfTheRepositoryWorkedIn) {
  run({"repos/{owner}/:repo"});
  EXPECT_EQ(asked(), "GET https://h/api/v1/repos/ada/engine");
  EXPECT_EQ(run({"x/{branch}"}), 1);
  EXPECT_EQ(terminal.complained, "unable to expand placeholder in path: no branch\n");
}

TEST_F(CliApi, AHostNamedOrAFullUrlNeedsNoHostSignedInTo) {
  files.held.clear();
  EXPECT_EQ(run({"users"}), 4);
  EXPECT_TRUE(requester.asked.empty());
  EXPECT_EQ(run({"users", "--hostname", "o:8443"}), 0);
  EXPECT_EQ(asked(), "GET https://o:8443/api/v1/users");
  EXPECT_EQ(run({"https://p/api/v1/users"}), 0);
  EXPECT_EQ(asked(), "GET https://p/api/v1/users");
}

TEST_F(CliApi, PagesOfArraysAreJoinedIntoOne) {
  answers = {page("[1,2]", "/api/v1/users?after=2&per_page=100"), page("[ ]", "/api/v1/users?after=3&per_page=100"), page("[3]\n", "")};
  EXPECT_EQ(run({"users", "--paginate"}), 0);
  EXPECT_EQ(terminal.printed, "[1,2,3]");
  ASSERT_EQ(requester.asked.size(), 3U);
  EXPECT_EQ(requester.asked[0].url, "https://h/api/v1/users?per_page=100");
  EXPECT_EQ(requester.asked[1].url, "https://h/api/v1/users?after=2&per_page=100");
  EXPECT_EQ(requester.asked[2].url, "https://h/api/v1/users?after=3&per_page=100");
  terminal.printed.clear();
  answers = {page("[]", "/api/v1/users?after=1"), page("[3]", "/api/v1/users?after=2"), page("[4]", "")};
  EXPECT_EQ(run({"users", "--paginate"}), 0);
  EXPECT_EQ(terminal.printed, "[3,4]");
}

TEST_F(CliApi, ASizeOfPageAskedForIsKept) {
  run({"users?per_page=5", "--paginate"});
  EXPECT_EQ(asked(), "GET https://h/api/v1/users?per_page=5");
  run({"users", "--paginate", "-X", "GET", "-F", "per_page=7"});
  EXPECT_EQ(asked(), "GET https://h/api/v1/users?per_page=7");
}

TEST_F(CliApi, WithoutPaginateOnlyTheFirstPageIsAskedFor) {
  answers = {page("[1]", "/api/v1/users?after=1")};
  EXPECT_EQ(run({"users"}), 0);
  EXPECT_EQ(terminal.printed, "[1]");
  EXPECT_EQ(requester.asked.size(), 1U);
}

TEST_F(CliApi, SlurpKeepsEachPageWhole) {
  answers = {page("[1]", "/a"), page(R"({"b":2})", "")};
  EXPECT_EQ(run({"users", "--paginate", "--slurp"}), 0);
  EXPECT_EQ(terminal.printed, R"([[1],{"b":2}])");
}

TEST_F(CliApi, IncludeShowsTheStatusAndTheFieldsByName) {
  auto shown = answer("[]");
  shown.headers.set("X-B", "2");
  shown.headers.insert("A-Field", "1");
  shown.headers.insert("A-Field", "3");
  answers = {shown, answer("", 204, "")};
  EXPECT_EQ(run({"users", "-i"}), 0);
  EXPECT_EQ(terminal.printed, "HTTP/1.1 200 OK\nA-Field: 1, 3\r\nContent-Type: application/json\r\nX-B: 2\r\n\r\n[]");
  terminal.printed.clear();
  EXPECT_EQ(run({"users", "-i"}), 0);
  EXPECT_EQ(terminal.printed, "HTTP/1.1 204 No Content\n\r\n");
}

TEST_F(CliApi, AFailureIsPrintedWholeAndThenSaid) {
  answers = {answer(R"({"error":{"code":"not_found","message":"no such user"}})", 404), answer("<html>", 502, "text/html")};
  EXPECT_EQ(run({"users/x"}), 1);
  EXPECT_EQ(terminal.printed, R"({"error":{"code":"not_found","message":"no such user"}})");
  EXPECT_EQ(terminal.complained, "ilm: no such user (HTTP 404)\n");
  terminal.complained.clear();
  EXPECT_EQ(run({"users/x", "--silent"}), 1);
  EXPECT_EQ(terminal.complained, "ilm: HTTP 502\n");
}

TEST_F(CliApi, SilentPrintsNoBody) {
  answers = {answer("[1]")};
  EXPECT_EQ(run({"users", "--silent"}), 0);
  EXPECT_EQ(terminal.printed, "");
}

TEST_F(CliApi, WhatWouldDriveTheTerminalIsRefusedUnlessAllowed) {
  const auto escapes = answer("a\x1b]0;b\x07", 200, "text/plain");
  const auto binary = answer(std::string("a\0b", 3), 200, "application/octet-stream");
  answers = {escapes, escapes, binary, binary};
  EXPECT_EQ(run({"raw"}), 1);
  EXPECT_EQ(terminal.complained, "the response contains terminal escape sequences; pass --allow-escape-sequences to output it anyway\n");
  EXPECT_EQ(terminal.printed, "");
  EXPECT_EQ(run({"raw", "--allow-escape-sequences"}), 0);
  EXPECT_EQ(terminal.printed, "a\x1b]0;b\x07");
  terminal.printed.clear();
  EXPECT_EQ(run({"raw"}), 0);
  EXPECT_EQ(terminal.printed, std::string("a\0b", 3));
  terminal.out_terminal = true;
  EXPECT_EQ(run({"raw"}), 1);
  EXPECT_EQ(terminal.printed.size(), 3U);
}

TEST_F(CliApi, AFilterPicksFromEachPageAlone) {
  answers = {page(R"([{"name":"ada"},{"name":"bob"}])", "/api/v1/users?after=2"), page(R"([{"name":"cy"}])", "")};
  EXPECT_EQ(run({"users", "--paginate", "--jq", ".[].name"}), 0);
  EXPECT_EQ(terminal.printed, "ada\nbob\ncy\n");
  terminal.printed.clear();
  answers = {page("[1,2]", "/api/v1/users?after=2"), page("[3]", "")};
  EXPECT_EQ(run({"users", "--paginate", "-q", "length"}), 0);
  EXPECT_EQ(terminal.printed, "2\n1\n");
}

TEST_F(CliApi, WhatAFilterGivesIsLaidOutOnATerminalAlone) {
  answers = {answer(R"({"b":[1],"a":null})"), answer(R"({"b":[1],"a":null})")};
  EXPECT_EQ(run({"x", "-q", "."}), 0);
  EXPECT_EQ(terminal.printed, "{\"a\":null,\"b\":[1]}\n");
  terminal.printed.clear();
  terminal.out_terminal = true;
  EXPECT_EQ(run({"x", "-q", "."}), 0);
  EXPECT_EQ(terminal.printed, "{\n  \"a\": null,\n  \"b\": [\n    1\n  ]\n}\n");
}

TEST_F(CliApi, AFilterThatCannotBeReadIsToldOfBeforeAnythingIsAsked) {
  EXPECT_EQ(run({"users", "-X", "DELETE", "--jq", ".["}), 1);
  EXPECT_NE(terminal.complained, "");
  EXPECT_TRUE(requester.asked.empty());
}

TEST_F(CliApi, AFailedFilterKeepsWhatCameBefore) {
  answers = {answer(R"([1,"a"])")};
  EXPECT_EQ(run({"x", "--jq", ".[] | . + 1"}), 1);
  EXPECT_EQ(terminal.printed, "2\n");
  EXPECT_NE(terminal.complained, "");
}

TEST_F(CliApi, AFailureIsNotFiltered) {
  answers = {answer(R"({"error":{"code":"not_found","message":"no such user"}})", 404)};
  EXPECT_EQ(run({"users/x", "--jq", ".name"}), 1);
  EXPECT_EQ(terminal.printed, R"({"error":{"code":"not_found","message":"no such user"}})");
  EXPECT_EQ(terminal.complained, "ilm: no such user (HTTP 404)\n");
}

TEST_F(CliApi, AnAnswerThatIsNotJsonCannotBeFiltered) {
  answers = {answer("<html>", 200, "text/html")};
  EXPECT_EQ(run({"x", "--jq", "."}), 1);
  EXPECT_EQ(terminal.printed, "");
  EXPECT_EQ(terminal.complained, "the response is not JSON, so `--jq` cannot be used on it\n");
}

// JSON writes an escape character as text; a filter's string is the character.
TEST_F(CliApi, AFilterDoesNotLetEscapesThrough) {
  const auto hidden = answer(R"({"name":"a\u001b]0;b"})");
  answers = {hidden, hidden};
  EXPECT_EQ(run({"x", "--jq", ".name"}), 1);
  EXPECT_EQ(terminal.printed, "");
  EXPECT_EQ(terminal.complained, "the response contains terminal escape sequences; pass --allow-escape-sequences to output it anyway\n");
  EXPECT_EQ(run({"x", "--jq", ".name", "--allow-escape-sequences"}), 0);
  EXPECT_EQ(terminal.printed, "a\x1b]0;b\n");
}

// A halt ends the program: no later page is asked for.
TEST_F(CliApi, AFilterThatHaltsEndsTheCommandWithItsStatus) {
  answers = {page("[1,2]", "/api/v1/users?after=2"), page("[3]", "")};
  EXPECT_EQ(run({"users", "--paginate", "--jq", ".[0], (\"enough\" | halt_error(42))"}), 42);
  EXPECT_EQ(terminal.printed, "1\n");
  EXPECT_EQ(terminal.complained, "enough");
  EXPECT_EQ(requester.asked.size(), 1U);
  terminal.complained.clear();
  answers = {answer("1")};
  EXPECT_EQ(run({"x", "--jq", "halt"}), 0);
  EXPECT_EQ(terminal.complained, "");
}

TEST_F(CliApi, AFilterReadsTheEnvironment) {
  variables.set["WHO"] = "ada";
  answers = {answer("1")};
  EXPECT_EQ(run({"x", "--jq", "$ENV.WHO"}), 0);
  EXPECT_EQ(terminal.printed, "ada\n");
}

// What the filter writes there is held to the same rule as its results.
TEST_F(CliApi, AFilterDoesNotLetEscapesThroughOnTheErrorStream) {
  const auto hidden = answer(R"({"name":"a\u001b]0;b"})");
  answers = {hidden, hidden, hidden};
  EXPECT_EQ(run({"x", "--jq", ".name | halt_error"}), 1);
  EXPECT_EQ(terminal.complained, "the response contains terminal escape sequences; pass --allow-escape-sequences to output it anyway\n");
  terminal.complained.clear();
  EXPECT_EQ(run({"x", "--jq", ".name | halt_error", "--allow-escape-sequences"}), 5);
  EXPECT_EQ(terminal.complained, "a\x1b]0;b");
  terminal.complained.clear();
  // JSON writes the character as text.
  EXPECT_EQ(run({"x", "--jq", ".name | debug | empty"}), 0);
  EXPECT_EQ(terminal.complained, "[\"DEBUG:\",\"a\\u001b]0;b\"]\n");
}

// gh's api: the template runs on each page, and its table is drawn once, after
// the last.
TEST_F(CliApi, ATemplateRunsOnEachPageAndItsTableIsDrawnAtTheEnd) {
  answers = {page(R"([{"name":"ada"},{"name":"bob"}])", "/api/v1/users?after=2"), page(R"([{"name":"cyrus"}])", "")};
  EXPECT_EQ(run({"users", "--paginate", "-t", "{{range .}}{{tablerow .name \"x\"}}{{end}}"}), 0);
  EXPECT_EQ(terminal.printed, "ada    x\nbob    x\ncyrus  x\n");
  terminal.printed.clear();
  answers = {page("[1]", "/api/v1/users?after=1"), page("[2]", "")};
  EXPECT_EQ(run({"users", "--paginate", "--template", "{{range .}}<{{.}}>{{end}}"}), 0);
  EXPECT_EQ(terminal.printed, "<1><2>");
}

TEST_F(CliApi, ATemplateThatCannotBeReadIsToldOfBeforeAnythingIsAsked) {
  EXPECT_EQ(run({"users", "-X", "DELETE", "-t", "{{.name"}), 1);
  EXPECT_TRUE(terminal.complained.starts_with("template: line 1: ")) << terminal.complained;
  EXPECT_TRUE(requester.asked.empty());
}

TEST_F(CliApi, AFailureIsNotPutThroughTheTemplate) {
  answers = {answer(R"({"error":{"code":"not_found","message":"no such user"}})", 404)};
  EXPECT_EQ(run({"users/x", "-t", "{{.name}}"}), 1);
  EXPECT_EQ(terminal.printed, R"({"error":{"code":"not_found","message":"no such user"}})");
  EXPECT_EQ(terminal.complained, "ilm: no such user (HTTP 404)\n");
}

TEST_F(CliApi, AnAnswerThatIsNotJsonCannotGoThroughATemplate) {
  answers = {answer("<html>", 200, "text/html")};
  EXPECT_EQ(run({"x", "-t", "{{.}}"}), 1);
  EXPECT_EQ(terminal.complained, "the response is not JSON, so `--template` cannot be used on it\n");
}

// The forge's escapes are refused, as everywhere in api; the template's own
// colours are not the forge's.
TEST_F(CliApi, ATemplateDoesNotLetTheForgesEscapesThrough) {
  const auto hidden = answer(R"({"name":"a\u001b]0;b"})");
  answers = {hidden, hidden, answer(R"({"name":"a"})")};
  EXPECT_EQ(run({"x", "-t", "{{.name}}"}), 1);
  EXPECT_EQ(terminal.printed, "");
  EXPECT_EQ(terminal.complained, "the response contains terminal escape sequences; pass --allow-escape-sequences to output it anyway\n");
  EXPECT_EQ(run({"x", "-t", "{{.name}}", "--allow-escape-sequences"}), 0);
  EXPECT_EQ(terminal.printed, "a\x1b]0;b");
  terminal.printed.clear();
  EXPECT_EQ(run({"x", "-t", "{{color \"red\" .name}}"}), 0);
  EXPECT_EQ(terminal.printed, "\x1b[0;31ma\x1b[0m");
}

TEST_F(CliApi, AHeaderIsSentAsGiven) {
  run({"users", "-H", "Accept: text/plain", "-H", "X-One:  a b "});
  EXPECT_EQ(last().headers[field::accept], "text/plain");
  EXPECT_EQ(last().headers["X-One"], "a b");
  EXPECT_EQ(run({"users", "-H", "Accept"}), 1);
  EXPECT_EQ(terminal.complained, "header \"Accept\" requires a value separated by ':'\n");
  EXPECT_EQ(run({"users", "-H", "X: a\r\nY: b"}), 1);
  EXPECT_EQ(run({"users", "-H", "X Y: a"}), 1);
  EXPECT_EQ(requester.asked.size(), 1U);
}

TEST_F(CliApi, VerboseShowsTheRequestAndNeverItsToken) {
  answers = {answer("[1]")};
  EXPECT_EQ(run({"users", "--verbose"}), 0);
  EXPECT_NE(terminal.printed.find("> GET https://h/api/v1/users\n"), std::string::npos) << terminal.printed;
  EXPECT_NE(terminal.printed.find("> Authorization: (not shown)\n"), std::string::npos) << terminal.printed;
  EXPECT_NE(terminal.printed.find("HTTP/1.1 200 OK\n"), std::string::npos) << terminal.printed;
  EXPECT_TRUE(terminal.printed.ends_with("[1]")) << terminal.printed;
  EXPECT_EQ(terminal.printed.find("ilm_h"), std::string::npos);
}

TEST_F(CliApi, TheTimeoutIsADuration) {
  for (const char* const each : {"90s", "1h30m", "500ms"}) EXPECT_EQ(run({"users", "--timeout", each}), 0) << each;
  ASSERT_EQ(requester.allowed.size(), 3U);
  EXPECT_EQ(requester.allowed[0].deadline, std::chrono::seconds(90));
  EXPECT_EQ(requester.allowed[1].deadline, std::chrono::minutes(90));
  EXPECT_EQ(requester.allowed[2].deadline, std::chrono::milliseconds(500));
  for (const char* const each : {"", "0s", "5", "s", "5d", "-1s", "99999999999999999999h"}) EXPECT_EQ(run({"users", "--timeout", each}), 1) << each;
  EXPECT_EQ(requester.asked.size(), 3U);
}

TEST_F(CliApi, WhatDoesNotGoTogetherIsRefusedInGhsWords) {
  const std::vector<std::pair<Words, std::string>> refused{
      {{"users", "--paginate", "-X", "POST"}, "the `--paginate` option is not supported for non-GET requests"},
      {{"users", "--paginate", "--input", "x"}, "the `--paginate` option is not supported with `--input`"},
      {{"users", "--slurp"}, "`--paginate` required when passing `--slurp`"},
      {{"users", "--silent", "--verbose"}, "only one of `--template`, `--jq`, `--silent`, or `--verbose` may be used"},
      {{"users", "--jq", ".", "--verbose"}, "only one of `--template`, `--jq`, `--silent`, or `--verbose` may be used"},
      {{"users", "--jq", ".", "--silent"}, "only one of `--template`, `--jq`, `--silent`, or `--verbose` may be used"},
      {{"users", "--paginate", "--slurp", "--jq", "."}, "the `--slurp` option is not supported with `--jq` or `--template`"},
      {{"users", "--paginate", "--slurp", "-t", "{{.}}"}, "the `--slurp` option is not supported with `--jq` or `--template`"},
      {{"users", "-t", "{{.}}", "--jq", "."}, "only one of `--template`, `--jq`, `--silent`, or `--verbose` may be used"},
      {{"users", "-t", "{{.}}", "--silent"}, "only one of `--template`, `--jq`, `--silent`, or `--verbose` may be used"},
      {{"users", "-t", "{{.}}", "--verbose"}, "only one of `--template`, `--jq`, `--silent`, or `--verbose` may be used"},
      {{"users", "-X", "FETCH"}, "not an HTTP method: \"FETCH\""},
  };
  for (const auto& [words, why] : refused) {
    terminal.complained.clear();
    EXPECT_EQ(run(words), 1);
    EXPECT_TRUE(terminal.complained.starts_with(why + "\n")) << terminal.complained;
  }
  EXPECT_TRUE(requester.asked.empty());
}

}  // namespace
}  // namespace ilmarinen::cli
