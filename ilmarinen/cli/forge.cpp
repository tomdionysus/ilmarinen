//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/cli/forge.h"

#include <algorithm>
#include <cstdint>
#include <utility>

#include "dannan/json/json.h"
#include "ilmarinen/cli/command.h"
#include "ilmarinen/cli/flags.h"

namespace ilmarinen::cli {
namespace {

using boost::beast::http::field;

bool is_url(std::string_view path) { return path.starts_with("https://") || path.starts_with("http://"); }

bool is_this_machine(const std::string& host) { return host == "localhost" || host.ends_with(".localhost") || host == "127.0.0.1" || host == "::1"; }

// A path as typed, with what a request line cannot carry escaped.
std::string for_request_line(const std::string& path) {
  static constexpr char digits[] = "0123456789ABCDEF";
  std::string out;
  for (const char c : path) {
    const auto byte = static_cast<uint8_t>(c);
    if (byte < 0x20 || byte == 0x7f) throw std::runtime_error("a path has no control characters");
    if (byte == ' ' || byte > 0x7f) {
      out += '%';
      out += digits[byte >> 4];
      out += digits[byte & 15];
    } else {
      out += c;
    }
  }
  return out;
}

}  // namespace

std::string host_of(const std::string& url) {
  const auto parsed = dannan::http::parse_url(url);
  std::string out = parsed.host.find(':') == std::string::npos ? parsed.host : "[" + parsed.host + "]";
  if (parsed.port != 443) out += ":" + std::to_string(parsed.port);
  return host_name(out);
}

Forge::Forge(Requester& requester, Configuration& configuration, std::string agent)
    : _requester(requester), _configuration(configuration), _agent(std::move(agent)) {}

std::string Forge::host(const std::optional<std::string>& named) {
  if (named) return host_name(*named);
  if (const auto found = _configuration.default_host()) return *found;
  if (!_configuration.hosts().empty()) throw std::runtime_error("signed in to several hosts: name one with `--hostname` or ILM_HOST");
  throw SignInNeeded(
      "To get started with the Ilmarinen command line, please run:  ilm auth login --with-token -h <hostname>\n"
      "Alternatively, set ILM_HOST to the forge's host and ILM_TOKEN to a token of yours there.");
}

dannan::http::ClientRequest Forge::request(const Ask& ask) {
  dannan::http::ClientRequest out;
  out.method = ask.method;
  const std::string path = for_request_line(ask.path);
  out.url = is_url(path) ? path : "https://" + ask.host + "/api/v1/" + path.substr(path.starts_with('/') ? 1 : 0);
  std::string host;
  try {
    if (out.url.starts_with("http://") && !is_this_machine(dannan::http::parse_url(out.url).host))
      throw std::runtime_error("a token is not sent over plain HTTP: " + out.url);
    host = host_of(out.url);
  } catch (const std::invalid_argument&) {
    throw std::runtime_error("not a URL that can be asked for: " + out.url);
  }
  out.headers = ask.headers;
  out.body = ask.body;
  const auto set_default = [&](field name, const std::string& text) {
    if (out.headers.find(name) == out.headers.end()) out.headers.set(name, text);
  };
  set_default(field::accept, "application/json");
  set_default(field::user_agent, _agent);
  if (!out.body.empty()) set_default(field::content_type, "application/json");
  if (const auto token = _configuration.token(host)) {
    const auto bytes = token->text.reveal();
    set_default(field::authorization, "Bearer " + std::string(bytes.begin(), bytes.end()));
  }
  return out;
}

dannan::http::ClientResponse Forge::send(dannan::http::ClientRequest request, std::chrono::milliseconds deadline) {
  const std::string host = host_of(request.url);
  auto out = _requester.send(std::move(request), {deadline, _configuration.longest_answer()});
  if (!out.ok()) throw std::runtime_error("error connecting to " + host + ": " + (out.message.empty() ? dannan::contract::fault_name(out.fault) : out.message));
  return std::move(out.value);
}

dannan::http::ClientResponse Forge::succeed(const Ask& ask) {
  auto answer = this->ask(ask);
  if (answer.status > 299) throw HttpFailure(answer);
  return answer;
}

HttpFailure::HttpFailure(const dannan::http::ClientResponse& answer)
    : std::runtime_error([&] {
        std::string out = "HTTP " + std::to_string(answer.status);
        if (const auto said = error_message(answer); !said.empty()) out += ": " + said;
        out += " (" + answer.url + ")";
        if (answer.status == 401) out += "\nTry authenticating with:  ilm auth login --with-token -h " + host_of(answer.url);
        return out;
      }()),
      _status(answer.status) {}

Owner owner_of(Forge& forge, const std::string& host, const dannan::identity::Secret* token) {
  Forge::Ask ask;
  ask.host = host;
  ask.path = "user";
  if (token) {
    const auto bytes = token->reveal();
    ask.headers.set(field::authorization, "Bearer " + std::string(bytes.begin(), bytes.end()));
  }
  const auto answer = forge.succeed(ask);
  const auto read = dannan::json::parse(answer.body);
  const auto* const object = read ? read->if_object() : nullptr;
  const auto* const name = object ? object->if_contains("name") : nullptr;
  if (!name || !name->is_string() || name->as_string().empty()) throw std::runtime_error(host + " did not say whose token it is");
  Owner out;
  out.name = std::string(name->as_string());
  const std::string scopes(answer.headers["X-OAuth-Scopes"]);
  for (size_t at = 0; at < scopes.size();) {
    const auto end = std::min(scopes.find(',', at), scopes.size());
    const auto first = scopes.find_first_not_of(" \t", at);
    if (first < end) out.scopes.push_back(scopes.substr(first, scopes.find_last_not_of(" \t", end - 1) - first + 1));
    at = end + 1;
  }
  return out;
}

std::optional<std::string> next_page(const dannan::http::ClientResponse& answer) {
  const auto found = answer.headers.find(field::link);
  if (found == answer.headers.end()) return std::nullopt;
  const std::string_view links(found->value().data(), found->value().size());
  for (size_t at = links.find('<'); at != std::string_view::npos; at = links.find('<', at + 1)) {
    const size_t end = links.find('>', at);
    if (end == std::string_view::npos) break;
    const size_t after = links.find_first_not_of(" \t", std::min(end + 2, links.size()));
    if (links.substr(end + 1).starts_with(';') && after != std::string_view::npos && links.substr(after).starts_with("rel=\"next\"")) {
      const std::string named(links.substr(at + 1, end - at - 1));
      std::string out;
      std::string host;
      // The forge's mistake, not one in the command as typed.
      try {
        out = dannan::http::resolve_url(dannan::http::parse_url(answer.url), named);
        host = host_of(out);
      } catch (const std::invalid_argument&) {
        throw std::runtime_error("the next page is not a URL that can be asked for: " + named);
      } catch (const UsageError&) {
        throw std::runtime_error("the next page is not a URL that can be asked for: " + named);
      }
      if (host != host_of(answer.url)) throw std::runtime_error("the next page is on another host, and is not asked for: " + out);
      return out;
    }
  }
  return std::nullopt;
}

std::string error_message(const dannan::http::ClientResponse& answer) {
  const auto body = dannan::json::parse(answer.body, nullptr);
  if (!body || !body->is_object()) return "";
  const dannan::json::value* at = body->as_object().if_contains("error");
  const auto* const map = at && at->is_object() ? &at->as_object() : &body->as_object();
  const auto* const message = map->if_contains("message");
  return message && message->is_string() ? std::string(message->as_string()) : "";
}

}  // namespace ilmarinen::cli
