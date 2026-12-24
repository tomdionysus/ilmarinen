//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// Which host and token a request of `ilm`'s goes with, and how its answers
// read (TODO/2026-12-14-ilm.md, "Conformance to gh": hosts; docs/api.md,
// "Lists" and "Bodies and answers").

#include <gtest/gtest.h>

#include "ilmarinen/cli/command.h"
#include "ilmarinen/cli/flags.h"
#include "ilmarinen/cli/forge.h"
#include "ilmarinen/test/cli_fakes.h"

namespace ilmarinen::cli {
namespace {

using boost::beast::http::field;
using Reply = dannan::contract::Outcome<dannan::http::ClientResponse>;

dannan::http::ClientResponse answer(unsigned status, const std::string& body, const std::string& url = "https://h/api/v1/users") {
  dannan::http::ClientResponse out;
  out.status = status;
  out.body = body;
  out.url = url;
  return out;
}

struct CliForge : ::testing::Test {
  testing::FakeEnvironment environment;
  testing::FakeFiles files;
  testing::FakeRequester requester;
  CliForge() {
    environment.set["ILM_CONFIG_DIR"] = "/c";
    requester.answer = [](const auto&) { return Reply::success(answer(200, "[]")); };
  }
  void sign_in(const std::string& hosts) { files.held["/c/hosts.yml"] = hosts; }

  // The request for a path: its URL and its token.
  std::string sent(const std::string& path, const std::string& host = "h") {
    Configuration configuration(environment, files);
    Forge forge(requester, configuration, "ilm/1");
    try {
      const auto made = forge.request({.host = host, .path = path, .headers = {}, .body = {}});
      return made.url + " " + std::string(made.headers[field::authorization]);
    } catch (const std::runtime_error& error) {
      return error.what();
    }
  }
  std::string refusal(const std::function<void(Forge&)>& act) {
    Configuration configuration(environment, files);
    Forge forge(requester, configuration, "ilm/1");
    try {
      act(forge);
    } catch (const std::runtime_error& error) {
      return error.what();
    }
    return "done";
  }
};

const char* const two_hosts =
    "h: {user: ada, users: {ada: {oauth_token: ilm_h}}}\n"
    "'o:8443': {user: bob, users: {bob: {oauth_token: ilm_o}}}\n";

TEST_F(CliForge, APathIsUnderTheApiOfItsHostWithThatHostsToken) {
  sign_in(two_hosts);
  EXPECT_EQ(sent("users"), "https://h/api/v1/users Bearer ilm_h");
  EXPECT_EQ(sent("/users?a=b"), "https://h/api/v1/users?a=b Bearer ilm_h");
  EXPECT_EQ(sent("users", "o:8443"), "https://o:8443/api/v1/users Bearer ilm_o");
  EXPECT_EQ(sent("users", "new"), "https://new/api/v1/users ");
}

TEST_F(CliForge, AFullUrlTakesTheTokenOfItsOwnHost) {
  sign_in(two_hosts);
  EXPECT_EQ(sent("https://o:8443/api/v1/users"), "https://o:8443/api/v1/users Bearer ilm_o");
  EXPECT_EQ(sent("https://H:443/x"), "https://H:443/x Bearer ilm_h");
  EXPECT_EQ(sent("https://elsewhere/x"), "https://elsewhere/x ");
  EXPECT_EQ(sent("https://o/x"), "https://o/x ");
}

TEST_F(CliForge, PlainHttpIsForThisMachineAlone) {
  sign_in(two_hosts);
  EXPECT_EQ(sent("http://h/x"), "a token is not sent over plain HTTP: http://h/x");
  EXPECT_EQ(sent("http://localhost:8080/x"), "http://localhost:8080/x ");
  EXPECT_EQ(sent("https://ada@h/x"), "not a URL that can be asked for: https://ada@h/x");
}

TEST_F(CliForge, AFieldGivenTakesThePlaceOfItsOwn) {
  sign_in(two_hosts);
  Configuration configuration(environment, files);
  Forge forge(requester, configuration, "ilm/1");
  Forge::Ask ask{.host = "h", .path = "users", .headers = {}, .body = "{}"};
  const auto plain = forge.request(ask);
  EXPECT_EQ(plain.headers[field::content_type], "application/json");
  EXPECT_EQ(plain.headers[field::accept], "application/json");
  EXPECT_EQ(plain.headers[field::user_agent], "ilm/1");
  ask.headers.set(field::authorization, "Bearer other");
  ask.headers.set(field::accept, "text/plain");
  const auto own = forge.request(ask);
  EXPECT_EQ(own.headers[field::authorization], "Bearer other");
  EXPECT_EQ(own.headers[field::accept], "text/plain");
  EXPECT_EQ(own.headers.count(field::authorization), 1U);
}

TEST_F(CliForge, TheHostIsTheOneNamedElseTheOnlyOne) {
  const auto host = [&](const std::optional<std::string>& named) {
    std::string out;
    const auto said = refusal([&](Forge& forge) { out = forge.host(named); });
    return out.empty() ? said : out;
  };
  EXPECT_EQ(host("Git.Example.org"), "git.example.org");
  EXPECT_TRUE(host(std::nullopt).starts_with("To get started")) << host(std::nullopt);
  Configuration configuration(environment, files);
  Forge forge(requester, configuration, "ilm/1");
  EXPECT_THROW(forge.host(std::nullopt), SignInNeeded);
  sign_in("h: {user: ada, users: {ada: {oauth_token: ilm_h}}}\n");
  EXPECT_EQ(host(std::nullopt), "h");
  sign_in(two_hosts);
  EXPECT_EQ(host(std::nullopt), "signed in to several hosts: name one with `--hostname` or ILM_HOST");
  environment.set["ILM_HOST"] = "o:8443";
  EXPECT_EQ(host(std::nullopt), "o:8443");
}

TEST_F(CliForge, TheLongestAnswerIsASetting) {
  refusal([](Forge& forge) { forge.ask({.host = "h", .path = "users", .headers = {}, .body = {}, .deadline = std::chrono::seconds(3)}); });
  files.held["/c/config.yml"] = "api.max_body: 10\n";
  refusal([](Forge& forge) { forge.ask({.host = "h", .path = "users", .headers = {}, .body = {}}); });
  ASSERT_EQ(requester.allowed.size(), 2U);
  EXPECT_EQ(requester.allowed[0].answer, uint64_t{64} << 20);
  EXPECT_EQ(requester.allowed[0].deadline, std::chrono::seconds(3));
  EXPECT_EQ(requester.allowed[1].answer, 10U);
  EXPECT_EQ(requester.allowed[1].deadline, std::chrono::minutes(10));
}

TEST_F(CliForge, AFailureSaysWhatTheForgeSaid) {
  const auto ask = [](Forge& forge) { forge.succeed({.host = "h", .path = "users", .headers = {}, .body = {}}); };
  requester.answer = [](const auto&) { return Reply::success(answer(404, R"({"error":{"code":"not_found","message":"no such user"}})")); };
  EXPECT_EQ(refusal(ask), "HTTP 404: no such user (https://h/api/v1/users)");
  requester.answer = [](const auto&) { return Reply::success(answer(502, "<html>")); };
  EXPECT_EQ(refusal(ask), "HTTP 502 (https://h/api/v1/users)");
  requester.answer = [](const auto&) { return Reply::success(answer(401, "{}")); };
  EXPECT_EQ(refusal(ask), "HTTP 401 (https://h/api/v1/users)\nTry authenticating with:  ilm auth login --with-token -h h");
  requester.answer = [](const auto&) { return Reply::failure(dannan::contract::Fault::not_found, "no such name"); };
  EXPECT_EQ(refusal(ask), "error connecting to h: no such name");
}

TEST_F(CliForge, TheNextPageIsNeverOnAnotherHost) {
  auto page = answer(200, "[]");
  for (const std::string other : {"https://evil/api/v1/users", "//evil/x", "https://h:8443/x", "http://h/x"}) {
    page.headers.set(field::link, "<" + other + ">; rel=\"next\"");
    EXPECT_THROW(next_page(page), std::runtime_error) << other;
  }
}

TEST_F(CliForge, ANextPageThatIsNoUrlIsTheForgesFault) {
  auto page = answer(200, "[]");
  for (const std::string bad : {"https(://h/x", "https://h:99999/x", "https://a_b/x"}) {
    page.headers.set(field::link, "<" + bad + ">; rel=\"next\"");
    try {
      next_page(page);
      ADD_FAILURE() << bad;
    } catch (const UsageError&) {
      ADD_FAILURE() << "blamed on the command: " << bad;
    } catch (const std::exception& error) {
      EXPECT_EQ(std::string(error.what()), "the next page is not a URL that can be asked for: " + bad);
    }
  }
}

TEST_F(CliForge, APathIsEscapedWhereARequestLineNeedsIt) {
  EXPECT_EQ(sent("a b/\xc3\xa9%20"), "https://h/api/v1/a%20b/%C3%A9%20 ");
  EXPECT_EQ(sent("a\r\nHost: x"), "a path has no control characters");
}

TEST_F(CliForge, TheNextPageIsWhereTheAnswerCameFrom) {
  auto page = answer(200, "[]", "https://h:8443/api/v1/users?per_page=2");
  EXPECT_EQ(next_page(page), std::nullopt);
  page.headers.set(field::link, "</api/v1/users?per_page=2&after=x>; rel=\"next\"");
  EXPECT_EQ(next_page(page), "https://h:8443/api/v1/users?per_page=2&after=x");
  page.headers.set(field::link, "<https://p/a>; rel=\"prev\", <https://H:8443/b>; rel=\"next\"");
  EXPECT_EQ(next_page(page), "https://H:8443/b");
  for (const char* const bad : {"<https://p/a>; rel=\"prev\"", "<https://p/a", "<https://p/a>", "<https://p/a>;", "next"}) {
    page.headers.set(field::link, bad);
    EXPECT_EQ(next_page(page), std::nullopt) << bad;
  }
}

}  // namespace
}  // namespace ilmarinen::cli
