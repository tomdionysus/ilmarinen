//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The REST API's bodies (design, section 7; api/model.h): a request body is one JSON object whose
// members are each known, typed and within the directory's bounds, and anything else is refused,
// 400 for what is not one object and 422 for a member, naming the member and never its value;
// times are RFC 3339 in UTC to the second, one spelling; records are shown with their ids in
// lower-case hex, a token never with its secret, a repository with its clone URL when the cluster
// has a public URL. A refill's answer names every object that is missing and is complete only when
// every space is whole.

#include <gtest/gtest.h>

#include <map>
#include <optional>
#include <string>
#include <variant>
#include <vector>

#include "ilmarinen/api/model.h"

namespace ilmarinen::api {
namespace {

template <class T>
Problem problem_of(const Read<T>& read) {
  const auto* problem = std::get_if<Problem>(&read);
  EXPECT_TRUE(problem) << "the body was taken";
  return problem ? *problem : Problem{};
}

json::value parsed(const json::value& value) {
  const auto bytes = json::to_bytes(value);
  return *json::parse(std::span<const uint8_t>(bytes));
}

TEST(ApiModel, ANewUserIsReadWithItsDefaults) {
  const auto read = read_new_user(R"({"name":"Ada-L"})");
  ASSERT_TRUE(std::holds_alternative<NewUser>(read));
  EXPECT_EQ(std::get<NewUser>(read), (NewUser{"Ada-L", "", "", false}));
  const auto full = read_new_user(R"({"name":"ada","full_name":"Ada Lovelace","email":"ada@example.org","admin":true})");
  ASSERT_TRUE(std::holds_alternative<NewUser>(full));
  EXPECT_EQ(std::get<NewUser>(full), (NewUser{"ada", "Ada Lovelace", "ada@example.org", true}));
}

TEST(ApiModel, WhatIsNotOneJsonObjectIsMalformed) {
  for (const char* body : {"", "not json", "[]", "\"ada\"", "{\"name\":\"ada\"} {}", "{\"name\":\"ada\""})
    EXPECT_EQ(problem_of(read_new_user(body)).code, code_malformed) << body;
  EXPECT_EQ(problem_of(read_new_user(std::string(body_max + 1, ' '))).code, code_malformed);
}

TEST(ApiModel, AMemberWrongMissingOrUnknownIsInvalidNamingItAndNotItsValue) {
  const auto missing = problem_of(read_new_user("{}"));
  EXPECT_EQ(missing, (Problem{"invalid", "name is required"}));
  EXPECT_EQ(problem_of(read_new_user(R"({"name":7})")).message, "name must be a string");
  EXPECT_EQ(problem_of(read_new_user(R"({"name":"-ada"})")).code, code_invalid);
  EXPECT_EQ(problem_of(read_new_user(R"({"name":"ada","admin":"yes"})")).message, "admin must be true or false");
  EXPECT_EQ(problem_of(read_new_user(R"({"name":"ada","full_name":"a\u0001b"})")).message, "full_name must be free of control characters");
  EXPECT_EQ(problem_of(read_new_user(R"({"name":"ada","email":"nobody"})")).message, "email must be an address");
  const auto unknown = problem_of(read_new_user(R"({"name":"ada","password":"hunter2"})"));
  EXPECT_EQ(unknown.message, "unknown member password");
  EXPECT_EQ(unknown.message.find("hunter2"), std::string::npos);
  EXPECT_EQ(problem_of(read_new_user(R"({"name":"ada","full_name":")" + std::string(256, 'x') + "\"}")).message, "full_name must be at most 255 bytes");
}

TEST(ApiModel, ANewTokenNamesKnownScopesOnceAndMayExpire) {
  const auto read = read_new_token(R"({"name":"laptop","scopes":["repo:write","repo:read"],"expires_at":"2027-01-31T23:59:59Z"})");
  ASSERT_TRUE(std::holds_alternative<NewToken>(read));
  const auto& token = std::get<NewToken>(read);
  EXPECT_EQ(token.scopes, (std::vector<std::string>{"repo:write", "repo:read"}));
  EXPECT_EQ(token.expires_ns, parse_rfc3339("2027-01-31T23:59:59Z"));
  const auto never = read_new_token(R"({"name":"ci","scopes":["admin"],"expires_at":null})");
  ASSERT_TRUE(std::holds_alternative<NewToken>(never));
  EXPECT_FALSE(std::get<NewToken>(never).expires_ns);

  EXPECT_EQ(problem_of(read_new_token(R"({"name":"x","scopes":[]})")).message, "scopes must hold at least one scope");
  EXPECT_EQ(problem_of(read_new_token(R"({"name":"x","scopes":["repo:read","repo:read"]})")).message, "scopes must name each scope once");
  EXPECT_EQ(problem_of(read_new_token(R"({"name":"x","scopes":["repo"]})")).code, code_invalid);
  EXPECT_EQ(problem_of(read_new_token(R"({"name":"x","scopes":"repo:read"})")).code, code_invalid);
  EXPECT_EQ(problem_of(read_new_token(R"({"name":"x","scopes":["repo:read"],"expires_at":"2027-01-31"})")).code, code_invalid);
  EXPECT_EQ(problem_of(read_new_token(R"({"scopes":["repo:read"]})")).message, "name is required");
}

// A time is held as int64 nanoseconds, which end within 2262-04-11T23:47:16Z: a later one is refused
// where the body is read, never wrapped or clamped (the api_body fuzz target found 4054 wrapping).
TEST(ApiModel, ATimePastWhatNanosecondsHoldIsRefusedWhereItIsRead) {
  EXPECT_EQ(parse_rfc3339("2262-04-11T23:47:16Z"), int64_t{9'223'372'036} * 1'000'000'000);
  EXPECT_EQ(rfc3339(int64_t{9'223'372'036} * 1'000'000'000), "2262-04-11T23:47:16Z");
  for (const char* text : {"2262-04-11T23:47:17Z", "2262-04-12T00:00:00Z", "4054-01-31T23:59:59Z", "9999-12-31T23:59:59Z"}) {
    EXPECT_FALSE(parse_rfc3339(text)) << text;
    const auto refused = problem_of(read_new_token(R"({"name":"laptop","scopes":["repo:read","repo:write"],"expires_at":")" + std::string(text) + "\"}"));
    EXPECT_EQ(refused, (Problem{"invalid", "expires_at must be a time as YYYY-MM-DDTHH:MM:SSZ, at most 2262-04-11T23:47:16Z, or null"})) << text;
  }
}

TEST(ApiModel, ANewRepoIsReadWithItsDefaultsAndItsChoices) {
  const auto read = read_new_repo(R"({"owner":"ada","name":"engine"})");
  ASSERT_TRUE(std::holds_alternative<NewRepo>(read));
  const auto& made = std::get<NewRepo>(read);
  EXPECT_EQ(made.visibility, directory::Visibility::private_);
  EXPECT_EQ(made.default_branch, "main");
  EXPECT_EQ(made.format, git::ObjectFormat::sha1);
  const auto all =
      read_new_repo(R"({"owner":"ada","name":"engine.rs","visibility":"public","description":"d","default_branch":"trunk","object_format":"sha256"})");
  ASSERT_TRUE(std::holds_alternative<NewRepo>(all));
  EXPECT_EQ(std::get<NewRepo>(all), (NewRepo{"ada", "engine.rs", directory::Visibility::public_, "d", "trunk", git::ObjectFormat::sha256}));

  EXPECT_EQ(problem_of(read_new_repo(R"({"owner":"ada","name":"x.git"})")).code, code_invalid);
  EXPECT_EQ(problem_of(read_new_repo(R"({"owner":"ada","name":".."})")).code, code_invalid);
  EXPECT_EQ(problem_of(read_new_repo(R"({"owner":"ada","name":"x","visibility":"internal"})")).message, "visibility must be \"private\" or \"public\"");
  EXPECT_EQ(problem_of(read_new_repo(R"({"owner":"ada","name":"x","object_format":"md5"})")).code, code_invalid);
  EXPECT_EQ(problem_of(read_new_repo(R"({"owner":"ada","name":"x","default_branch":"a..b"})")).code, code_invalid);
  EXPECT_EQ(problem_of(read_new_repo(R"({"name":"x"})")).message, "owner is required");
}

TEST(ApiModel, ARepositorysChangeHoldsOnlyWhatTheBodyNames) {
  const auto none = read_repo_change("{}");
  ASSERT_TRUE(std::holds_alternative<RepoChange>(none));
  EXPECT_EQ(std::get<RepoChange>(none), RepoChange{});
  const auto emptied = read_repo_change(R"({"description":""})");
  ASSERT_TRUE(std::holds_alternative<RepoChange>(emptied));
  EXPECT_EQ(std::get<RepoChange>(emptied), (RepoChange{std::nullopt, std::nullopt, "", std::nullopt}));
  const auto all = read_repo_change(R"({"name":"engine.rs","visibility":"public","description":"d","default_branch":"trunk"})");
  ASSERT_TRUE(std::holds_alternative<RepoChange>(all));
  EXPECT_EQ(std::get<RepoChange>(all), (RepoChange{"engine.rs", directory::Visibility::public_, "d", "trunk"}));

  EXPECT_EQ(problem_of(read_repo_change(R"({"name":""})")).code, code_invalid);
  EXPECT_EQ(problem_of(read_repo_change(R"({"name":"x.git"})")).code, code_invalid);
  EXPECT_EQ(problem_of(read_repo_change(R"({"name":null})")).code, code_invalid);
  EXPECT_EQ(problem_of(read_repo_change(R"({"default_branch":"a..b"})")).code, code_invalid);
  EXPECT_EQ(problem_of(read_repo_change(R"({"visibility":"internal"})")).message, "visibility must be \"private\" or \"public\"");
  // What a repository keeps for good is no member of a change.
  EXPECT_EQ(problem_of(read_repo_change(R"({"object_format":"sha256"})")).message, "unknown member object_format");
  EXPECT_EQ(problem_of(read_repo_change(R"({"owner":"bob"})")).message, "unknown member owner");
  EXPECT_EQ(problem_of(read_repo_change("[]")).code, code_malformed);
}

TEST(ApiModel, AUsersChangeHoldsOnlyWhatTheBodyNames) {
  const auto none = read_user_change("{}");
  ASSERT_TRUE(std::holds_alternative<UserChange>(none));
  EXPECT_EQ(std::get<UserChange>(none), UserChange{});
  const auto emptied = read_user_change(R"({"full_name":"","email":""})");
  ASSERT_TRUE(std::holds_alternative<UserChange>(emptied));
  EXPECT_EQ(std::get<UserChange>(emptied), (UserChange{std::nullopt, "", "", std::nullopt, std::nullopt}));
  const auto all = read_user_change(R"({"name":"ada","full_name":"Ada","email":"ada@example.org","admin":false,"state":"suspended"})");
  ASSERT_TRUE(std::holds_alternative<UserChange>(all));
  EXPECT_EQ(std::get<UserChange>(all), (UserChange{"ada", "Ada", "ada@example.org", false, directory::UserState::suspended}));

  EXPECT_EQ(problem_of(read_user_change(R"({"name":""})")).code, code_invalid);
  EXPECT_EQ(problem_of(read_user_change(R"({"name":"-ada"})")).code, code_invalid);
  EXPECT_EQ(problem_of(read_user_change(R"({"email":"nowhere"})")).code, code_invalid);
  EXPECT_EQ(problem_of(read_user_change(R"({"admin":"yes"})")).code, code_invalid);
  EXPECT_EQ(problem_of(read_user_change(R"({"state":"gone"})")).message, "state must be \"active\" or \"suspended\"");
  EXPECT_EQ(problem_of(read_user_change(R"({"id":"x"})")).message, "unknown member id");
  EXPECT_EQ(problem_of(read_user_change("[]")).code, code_malformed);
}

TEST(ApiModel, TimesAreRfc3339InUtcToTheSecondInOneSpelling) {
  EXPECT_EQ(parse_rfc3339("1970-01-01T00:00:00Z"), 0);
  EXPECT_EQ(parse_rfc3339("2026-12-02T10:00:00Z"), int64_t{1'796'205'600} * 1'000'000'000);
  EXPECT_EQ(rfc3339(int64_t{1'796'205'600} * 1'000'000'000 + 999), "2026-12-02T10:00:00Z");
  EXPECT_EQ(rfc3339(0), "1970-01-01T00:00:00Z");
  EXPECT_EQ(parse_rfc3339("2028-02-29T23:59:59Z"), parse_rfc3339("2028-03-01T00:00:00Z").value() - 1'000'000'000);
  for (const char* text : {"2027-02-29T00:00:00Z", "2026-13-01T00:00:00Z", "2026-12-02T24:00:00Z", "2026-12-02T10:00:00+00:00", "2026-12-02t10:00:00z",
                           "2026-12-02T10:00:00.5Z", "1969-12-31T23:59:59Z", "2026-12-2T10:00:00Z", ""})
    EXPECT_FALSE(parse_rfc3339(text)) << text;
}

TEST(ApiModel, RecordsAreShownWithHexIdsAndATokenNeverWithItsSecret) {
  directory::User user;
  user.id.bytes.fill(0xab);
  user.name = "ada";
  user.admin = true;
  const auto shown = parsed(user_json(user, false));
  EXPECT_EQ(shown.at("id").as_string(), "abababababababababababababababab");
  EXPECT_EQ(shown.at("needs_rename").as_bool(), true);
  EXPECT_EQ(shown.at("marked_name").as_string(), "ada~abababababab");
  EXPECT_TRUE(parsed(user_json(user, true)).at("marked_name").is_null());
  EXPECT_EQ(shown.at("state").as_string(), "active");
  EXPECT_EQ(shown.at("created_at").as_string(), "1970-01-01T00:00:00Z");

  directory::Token token;
  token.secret_hash.fill(0x5a);
  token.scopes = {"repo:read"};
  token.name = "laptop";
  const auto token_shown = parsed(token_json(token));
  EXPECT_FALSE(token_shown.as_object().contains("secret_hash"));
  EXPECT_FALSE(token_shown.as_object().contains("token"));
  EXPECT_TRUE(token_shown.at("expires_at").is_null());
  EXPECT_EQ(token_shown.at("scopes").as_array().size(), 1u);
}

TEST(ApiModel, ARepositoryIsShownUnderItsOwnersNameWithItsCloneUrl) {
  directory::Repo repo;
  repo.owner.kind = directory::OwnerKind::org;
  repo.name = "engine";
  repo.visibility = directory::Visibility::public_;
  const auto with = parsed(repo_json(repo, true, {"forge"}, std::string("https://git.example.org")));
  EXPECT_EQ(with.at("full_name").as_string(), "forge/engine");
  EXPECT_EQ(with.at("owner").at("kind").as_string(), "org");
  EXPECT_EQ(with.at("clone_url").as_string(), "https://git.example.org/forge/engine.git");
  EXPECT_EQ(with.at("visibility").as_string(), "public");
  EXPECT_TRUE(parsed(repo_json(repo, true, {"forge"}, std::nullopt)).at("clone_url").is_null());
  EXPECT_EQ(parsed(error_json({"conflict", "taken"})).at("error").at("code").as_string(), "conflict");
}

// Cluster design, 3.7: what lost its name is shown under a marked one. The path
// of either loser leads to the other thing, so no address is given.
TEST(ApiModel, ARepositoryWhoseNameOrOwnersNameIsLostIsShownUnderTheMarkedName) {
  directory::Repo repo;
  repo.id.bytes.fill(0xcd);
  repo.owner = directory::Owner::of(directory::UserId{});
  repo.owner.id.fill(0xab);
  repo.name = "engine";
  const std::string at = "https://git.example.org";

  const auto held = parsed(repo_json(repo, true, {"ada"}, at));
  EXPECT_FALSE(held.at("needs_rename").as_bool());
  EXPECT_TRUE(held.at("marked_name").is_null());

  const auto lost = parsed(repo_json(repo, false, {"ada"}, at));
  EXPECT_TRUE(lost.at("needs_rename").as_bool());
  EXPECT_EQ(lost.at("name").as_string(), "engine");
  EXPECT_EQ(lost.at("marked_name").as_string(), "engine~cdcdcdcdcdcd");
  EXPECT_EQ(lost.at("full_name").as_string(), "ada/engine~cdcdcdcdcdcd");
  EXPECT_TRUE(lost.at("clone_url").is_null());

  const auto owner_lost = parsed(repo_json(repo, true, {"ada", false}, at));
  EXPECT_FALSE(owner_lost.at("needs_rename").as_bool());
  EXPECT_EQ(owner_lost.at("full_name").as_string(), "ada~abababababab/engine");
  EXPECT_TRUE(owner_lost.at("clone_url").is_null());
}

TEST(ApiModel, ARefillNamesEveryMissingObjectAndIsCompleteOnlyWhenEverySpaceIsWhole) {
  const auto object = [](uint16_t number) {
    dagda::store::ObjectId out{};
    out.bytes[0] = static_cast<uint8_t>(number >> 8);
    out.bytes[1] = static_cast<uint8_t>(number);
    return out;
  };
  dannan::identity::NodeId node{};
  node.bytes.fill(0xab);
  SpaceRefill whole{"directory", {}};
  whole.report.finished = true;
  whole.report.named = 5;
  whole.report.held = 3;
  whole.report.fetched = 2;
  const auto good = parsed(refill_json(node, {whole}));
  EXPECT_EQ(good.at("node").as_string(), dannan::identity::to_string(node));
  EXPECT_TRUE(good.at("complete").as_bool());
  EXPECT_EQ(good.at("spaces").as_array().front().at("head").at("hash").as_string().size(), 64u);

  auto lost = whole;
  lost.name = "shard 0";
  lost.report.named = 5 + 1000;
  lost.report.missing.push_back({object(0), repo::StoreClass::control});
  for (uint16_t i = 1; i < 1000; ++i) lost.report.missing.push_back({object(i), repo::StoreClass::data});
  lost.report.why = "no node could supply it";
  const auto bad = parsed(refill_json(node, {whole, lost}));
  EXPECT_FALSE(bad.at("complete").as_bool());
  EXPECT_EQ(bad.at("named").to_number<int64_t>(), 1010);
  EXPECT_EQ(bad.at("held").to_number<int64_t>(), 6);
  EXPECT_EQ(bad.at("fetched").to_number<int64_t>(), 4);
  EXPECT_EQ(bad.at("missing").to_number<int64_t>(), 1000);
  const auto& space = bad.at("spaces").as_array().at(1);
  EXPECT_EQ(space.at("why").as_string(), "no node could supply it");
  const auto& missing = space.at("missing_objects").as_array();
  ASSERT_EQ(missing.size(), 1000u) << "none left out";
  EXPECT_EQ(missing.front().at("store").as_string(), "control");
  EXPECT_EQ(missing.back().at("store").as_string(), "data");
  EXPECT_EQ(missing.back().at("answer").as_string(), "unreachable");
  EXPECT_EQ(missing.back().at("id").as_string(), dagda::store::to_string(object(999)));

  auto told = whole;
  using repo::ObjectAnswer;
  for (const auto answer : {ObjectAnswer::not_found, ObjectAnswer::gone, ObjectAnswer::unfinished})
    told.report.missing.push_back({object(1), repo::StoreClass::data, answer});
  const auto answers = parsed(refill_json(node, {told}));
  const auto& each = answers.at("spaces").as_array().front().at("missing_objects").as_array();
  ASSERT_EQ(each.size(), 3u);
  EXPECT_EQ(each.at(0).at("answer").as_string(), "not_found");
  EXPECT_EQ(each.at(1).at("answer").as_string(), "gone");
  EXPECT_EQ(each.at(2).at("answer").as_string(), "unfinished");

  auto unvisited = whole;
  unvisited.report.unvisited = 1;
  EXPECT_FALSE(parsed(refill_json(node, {unvisited})).at("complete").as_bool());
  auto unfinished = whole;
  unfinished.report.finished = false;
  EXPECT_FALSE(parsed(refill_json(node, {unfinished, whole})).at("complete").as_bool());
  auto unlisted = whole;
  unlisted.report.unlisted.push_back(object(7));
  const auto shown = parsed(refill_json(node, {unlisted}));
  EXPECT_FALSE(shown.at("complete").as_bool());
  EXPECT_EQ(shown.at("unlisted").to_number<int64_t>(), 1);
  EXPECT_EQ(shown.at("spaces").as_array().front().at("unlisted_packs").as_array().front().as_string(), dagda::store::to_string(object(7)));
}

// A list's query, as GitHub's: 30 to a page unless asked, never more than 100.
TEST(ApiModel, AListsPageIsReadFromItsQuery) {
  using Query = std::multimap<std::string, std::string>;
  const auto page = [](const Query& query) {
    auto read = read_page(query);
    EXPECT_TRUE(std::holds_alternative<PageAsked>(read));
    return std::holds_alternative<PageAsked>(read) ? std::get<PageAsked>(read) : PageAsked{0, std::nullopt};
  };
  EXPECT_EQ(page({}), (PageAsked{30, std::nullopt}));
  EXPECT_EQ(page({{"per_page", "1"}}), (PageAsked{1, std::nullopt}));
  EXPECT_EQ(page({{"per_page", "100"}, {"after", "forge"}}), (PageAsked{100, "forge"}));
  EXPECT_EQ(page({{"per_page", "101"}}).per_page, 100u);
  EXPECT_EQ(page({{"per_page", "99999999999999999999999"}}).per_page, 100u) << "past any integer is still past 100";
  EXPECT_EQ(page({{"sort", "updated"}}), (PageAsked{30, std::nullopt})) << "what a list does not know is left alone";

  for (const Query& wrong : std::vector<Query>{{{"per_page", "0"}},
                                               {{"per_page", ""}},
                                               {{"per_page", "-1"}},
                                               {{"per_page", "ten"}},
                                               {{"per_page", "5x"}},
                                               {{"per_page", "5"}, {"per_page", "6"}},
                                               {{"after", "a"}, {"after", "b"}},
                                               {{"after", ""}}}) {
    const auto read = read_page(wrong);
    ASSERT_TRUE(std::holds_alternative<Problem>(read)) << wrong.begin()->first << "=" << wrong.begin()->second;
    EXPECT_EQ(std::get<Problem>(read).code, code_invalid);
  }
}

TEST(ApiModel, APageLinksToTheNext) {
  EXPECT_EQ(next_link("https://git.example.org", "/api/v1/user/repos", 30, "forge"),
            "<https://git.example.org/api/v1/user/repos?per_page=30&after=forge>; rel=\"next\"");
  EXPECT_EQ(next_link(std::nullopt, "/api/v1/users", 1, "ab"), "</api/v1/users?per_page=1&after=ab>; rel=\"next\"") << "relative when the node has no URL";
}

}  // namespace
}  // namespace ilmarinen::api
