//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// A forge's answer as `ilm` reads one: a byte for its status, its Link field to
// the first NUL, then its body. Whatever a forge says, reading it ends or fails
// with a std::runtime_error, and no second request leaves the host that was
// asked: a forge does not choose who else is sent the token.

#include <algorithm>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "dannan/fuzz/fuzz.h"
#include "ilmarinen/cli/configuration.h"
#include "ilmarinen/cli/forge.h"
#include "ilmarinen/cli/listing.h"
#include "ilmarinen/test/cli_fakes.h"

namespace {

using namespace ilmarinen;

void check(std::span<const uint8_t> data) {
  using Reply = dannan::contract::Outcome<dannan::http::ClientResponse>;
  constexpr size_t most_pages = 4;
  constexpr unsigned statuses[] = {200, 204, 302, 401, 404, 500};
  if (data.empty()) return;
  const std::string_view text(reinterpret_cast<const char*>(data.data()) + 1, data.size() - 1);
  const auto end = std::min(text.find('\0'), text.size());
  const std::string_view link = text.substr(0, end);
  // A field's value holds no control character: the HTTP reader refuses one.
  if (std::ranges::any_of(link, [](char c) { return static_cast<unsigned char>(c) < 0x20 || c == 0x7f; })) return;
  const std::string body(end < text.size() ? text.substr(end + 1) : std::string_view());

  cli::testing::FakeEnvironment environment;
  environment.set["ILM_CONFIG_DIR"] = "/c";
  cli::testing::FakeFiles files;
  files.held["/c/hosts.yml"] = "h.example: {user: ada, users: {ada: {oauth_token: ilm_ada}}}\n";
  cli::testing::FakeRequester requester;
  requester.answer = [&](const dannan::http::ClientRequest& request) {
    if (cli::host_of(request.url) != "h.example") throw std::logic_error("a request to another host");
    if (requester.asked.size() > most_pages) return Reply::failure(dannan::contract::Fault::unavailable, "enough");
    dannan::http::ClientResponse out;
    out.url = request.url;
    out.status = statuses[data[0] % std::size(statuses)];
    out.headers.set("Link", std::string(link));
    out.body = body;
    return Reply::success(std::move(out));
  };
  cli::Configuration configuration(environment, files);
  cli::Forge forge(requester, configuration, "ilm/1");
  constexpr size_t limit = 100;
  try {
    if (cli::listing(forge, "h.example", "repos", limit, "repository").items.size() > limit) throw std::logic_error("more items than were asked for");
  } catch (const std::runtime_error&) {
  }
  requester.asked.clear();
  try {
    (void)cli::owner_of(forge, "h.example");
  } catch (const std::runtime_error&) {
  }
}

const dannan::fuzz::Registration registration("forge_answer", check, [] {
  const auto of = [](uint8_t status, std::string_view link, std::string_view body) {
    std::vector<uint8_t> out{status};
    out.insert(out.end(), link.begin(), link.end());
    out.push_back(0);
    out.insert(out.end(), body.begin(), body.end());
    return out;
  };
  return std::vector<std::vector<uint8_t>>{
      of(0, "<https://h.example/api/v1/repos?after=x>; rel=\"next\"", R"([{"name":"a"},{"name":"b"}])"),
      of(0, "<https://other.example/api/v1/repos>; rel=\"next\"", R"([{"name":"a"}])"),
      of(0, "<https(://other.example/x>; rel=\"next\"", R"([{"name":"a"}])"),
      of(0, "</api/v1/repos?p=2>; rel=next, <x>; rel=last", "[]"),
      of(0, "", R"({"name":"ada"})"),
      of(4, "", R"({"error":{"code":"not_found","message":"no such user"}})"),
  };
});

}  // namespace
