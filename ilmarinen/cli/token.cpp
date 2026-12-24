//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/cli/token.h"

#include <algorithm>
#include <chrono>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "dannan/json/json.h"
#include "ilmarinen/api/model.h"
#include "ilmarinen/cli/json_output.h"
#include "ilmarinen/cli/listing.h"
#include "ilmarinen/cli/prompt.h"
#include "ilmarinen/cli/table.h"
#include "ilmarinen/cli/user.h"

namespace ilmarinen::cli {
namespace {

namespace json = dannan::json;

struct Session {
  Forge& forge;
  Configuration& configuration;
  Files& files;
  Terminal& terminal;
  const Surroundings& surroundings;
};

// A token as the forge's API gives it, without its text.
struct Token {
  std::string id;
  std::string name;
  std::vector<std::string> scopes;
  // None for one that does not expire.
  std::optional<std::string> expires_at;
  std::string created_at;
};

std::vector<std::string> token_fields() { return {"createdAt", "expiresAt", "id", "name", "scopes"}; }

std::runtime_error not_a_token(const std::string& host) { return std::runtime_error(host + " answered with something that is not a token"); }

// Throws for an answer that is not one; what is missing is not guessed.
Token read_token(const std::string& host, const json::value& from) {
  const auto* const object = from.if_object();
  const auto member = [&](const char* name) {
    const auto* const value = object ? object->if_contains(name) : nullptr;
    if (!value) throw not_a_token(host);
    return *value;
  };
  const auto text = [&](const json::value& value) {
    if (!value.is_string()) throw not_a_token(host);
    return std::string(value.as_string());
  };
  Token out;
  out.id = text(member("id"));
  out.name = text(member("name"));
  const auto scopes = member("scopes");
  if (!scopes.is_array()) throw not_a_token(host);
  for (const auto& each : scopes.as_array()) out.scopes.push_back(text(each));
  if (const auto expires = member("expires_at"); !expires.is_null()) out.expires_at = text(expires);
  out.created_at = text(member("created_at"));
  return out;
}

json::value exported(const Token& token, const std::vector<std::string>& fields) {
  json::object out;
  for (const auto& name : fields) {
    if (name == "createdAt") out[name] = token.created_at;
    if (name == "expiresAt") out[name] = token.expires_at ? json::value(*token.expires_at) : json::value(nullptr);
    if (name == "id") out[name] = token.id;
    if (name == "name") out[name] = token.name;
    if (name == "scopes") {
      json::array scopes;
      for (const auto& each : token.scopes) scopes.push_back(json::value(each));
      out[name] = std::move(scopes);
    }
  }
  return out;
}

// Whose tokens a command means: the one `--user` names, else the one signed in.
User meant(const Session& session, const std::string& host, const Arguments& arguments) {
  const auto named = arguments.value("user");
  return named ? find_user(session.forge, host, *named) : signed_in_user(session.forge, host);
}

int list(const Session& session, const Arguments& arguments) {
  const auto limit = limit_of(arguments);
  const auto output = JsonOutput::asked(arguments, token_fields(), session.surroundings);
  const auto host = session.forge.host(std::nullopt);
  const auto user = meant(session, host, arguments);
  const auto found = listing(session.forge, host, "users/" + user.id + "/tokens", limit, "a token");
  std::vector<Token> tokens;
  for (const auto& each : found.items) tokens.push_back(read_token(host, each));

  auto& terminal = session.terminal;
  if (output) {
    json::array all;
    for (const auto& each : tokens) all.push_back(exported(each, output->fields()));
    output->print(all, terminal, session.surroundings);
    return 0;
  }
  const bool drawn = terminal.output_is_terminal();
  const auto count = std::to_string(tokens.size());
  if (drawn)
    terminal.out("\n" +
                 one_line(tokens.empty() ? "There are no tokens for @" + user.name
                                         : (found.more ? "Showing the first " + count : "Showing " + count + " of " + count) + " tokens for @" + user.name) +
                 "\n\n");
  if (tokens.empty()) return 0;
  Table table({"ID", "NAME", "SCOPES", "EXPIRES", "CREATED"});
  const auto now = static_cast<int64_t>(session.surroundings.wall.unix_ms() / 1000);
  for (const auto& each : tokens) {
    std::string scopes;
    for (const auto& scope : each.scopes) scopes += (scopes.empty() ? "" : ", ") + scope;
    const auto made = drawn ? api::parse_rfc3339(each.created_at) : std::nullopt;
    table.row({each.id, each.name, scopes, each.expires_at.value_or("never"),
               made ? how_long_ago(std::chrono::seconds(now - *made / 1'000'000'000)) : each.created_at});
  }
  terminal.out(table.text(drawn ? std::optional(terminal.width().value_or(80)) : std::nullopt));
  return 0;
}

// Each of `--scope`'s, which may be repeated and may be several with commas.
std::vector<std::string> scopes_of(const Arguments& arguments) {
  std::vector<std::string> out;
  for (const auto& given : arguments.list("scope")) {
    for (size_t at = 0; at <= given.size();) {
      const auto end = std::min(given.find(',', at), given.size());
      const auto scope = given.substr(at, end - at);
      if (scope != "repo:read" && scope != "repo:write" && scope != "admin")
        throw UsageError("invalid argument \"" + scope + "\" for \"--scope\" flag: valid values are {repo:read|repo:write|admin}");
      if (std::find(out.begin(), out.end(), scope) == out.end()) out.push_back(scope);
      at = end + 1;
    }
  }
  return out;
}

int create(const Session& session, const Arguments& arguments) {
  if (arguments.positional().empty()) throw UsageError("name argument required to create a token");
  const auto scopes = scopes_of(arguments);
  if (scopes.empty()) throw UsageError("`--scope` required: what the token may do");
  json::object body{{"name", arguments.positional().front()}};
  json::array named;
  for (const auto& each : scopes) named.push_back(json::value(each));
  body["scopes"] = std::move(named);
  if (const auto given = arguments.value("expires-at")) {
    if (!api::parse_rfc3339(*given)) throw UsageError("invalid argument \"" + *given + "\" for \"--expires-at\" flag: not a time like 2027-01-31T00:00:00Z");
    body["expires_at"] = *given;
  }

  const auto output = arguments.value("output");
  if (output && (output->empty() || *output == "-")) throw UsageError("`--output` is the name of a new file: leave it out for standard output");

  // Before the forge is asked: a token made and not written helps nobody.
  std::unique_ptr<NewFile> file;
  if (output) {
    try {
      file = session.files.create(*output);
    } catch (const std::runtime_error& e) {
      throw std::runtime_error("no token was created: " + std::string(e.what()) + ". Give a new name");
    }
  } else if (session.terminal.output_is_exposed()) {
    throw std::runtime_error("no token was created: standard output is a file that others can read. Name a new file with `--output` instead");
  }

  Forge::Ask ask;
  ask.host = session.forge.host(std::nullopt);
  const auto user = meant(session, ask.host, arguments);
  ask.method = dannan::http::Verb::post;
  ask.path = "users/" + user.id + "/tokens";
  const auto bytes = json::to_bytes(body);
  ask.body.assign(bytes.begin(), bytes.end());
  const auto read = json::parse(session.forge.succeed(ask).body);
  if (!read) throw not_a_token(ask.host);
  const auto made = read_token(ask.host, *read);
  const auto* const text = read->as_object().if_contains("token");
  if (!text || !text->is_string()) throw std::runtime_error(ask.host + " made token " + made.id + " but did not give its text: revoke it");
  auto& terminal = session.terminal;
  const auto text_line = one_line(std::string(text->as_string())) + "\n";
  if (file) {
    try {
      file->keep(text_line);
    } catch (const std::runtime_error& e) {
      throw std::runtime_error("token " + one_line(made.id) + " was created and its text is lost: revoke it. " + e.what());
    }
  }
  // Standard output is the token alone, so that it can be piped to where it is kept.
  if (terminal.output_is_terminal())
    terminal.error("Created token " + one_line(made.name) + " (" + one_line(made.id) + ") for @" + one_line(user.name) + ". It is not shown again" +
                   (file ? ", and is in " + one_line(*output) : ":") + "\n");
  if (!file) terminal.out(text_line);
  return 0;
}

int revoke(const Session& session, const Arguments& arguments) {
  if (arguments.positional().empty()) throw UsageError("the token's id is required: see `ilm token list`");
  const auto& id = arguments.positional().front();
  if (id.size() != 32 || !std::all_of(id.begin(), id.end(), [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); }))
    throw UsageError("not a token's id: \"" + id + "\" (see `ilm token list`)");
  const bool sure = arguments.on("yes");
  if (!sure && !can_prompt(session.terminal, session.configuration)) throw UsageError("--yes required when not running interactively");
  Forge::Ask ask;
  ask.host = session.forge.host(std::nullopt);
  const auto user = meant(session, ask.host, arguments);
  if (!sure && !confirm(session.terminal, "Revoke token " + id + " of @" + one_line(user.name) + "? What uses it stops working", false)) throw Cancelled();
  ask.method = dannan::http::Verb::delete_;
  ask.path = "users/" + user.id + "/tokens/" + id;
  session.forge.succeed(ask);
  if (session.terminal.output_is_terminal()) session.terminal.out("Revoked token " + id + "\n");
  return 0;
}

}  // namespace

Command token_command(Forge& forge, Configuration& configuration, Files& files, Terminal& terminal, const Surroundings& surroundings) {
  constexpr auto toggle = Flag::Kind::toggle, value = Flag::Kind::value;
  const Session session{forge, configuration, files, terminal, surroundings};
  const Flag user{"user", 'u', value, "name", "Another user's tokens; needs an administrator's token"};

  Command out;
  out.name = "token";
  out.summary = "Manage access tokens";
  out.description = "Work with the access tokens of the user you are signed in as, or with `--user` of another. The one ilm itself uses is `ilm auth token`.";
  out.examples =
      "$ ilm token list\n$ ilm token create ci --scope repo:read --user grace --output token.txt\n$ ilm token revoke "
      "0123456789abcdef0123456789abcdef";

  Command lists;
  lists.name = "list";
  lists.aliases = {"ls"};
  lists.summary = "List access tokens";
  lists.description = "List access tokens, in order of id. Their text is not shown: the forge does not keep it.";
  lists.flags = {{"limit", 'L', value, "int", "Maximum number of tokens to list (default 30)"}, user};
  for (auto& each : json_flags(true)) lists.flags.push_back(std::move(each));
  lists.json_fields = token_fields();
  lists.pages = [](const Arguments&) { return true; };
  lists.run = [session](const Arguments& arguments) { return list(session, arguments); };
  out.commands.push_back(std::move(lists));

  Command creates;
  creates.name = "create";
  creates.aliases = {"new"};
  creates.summary = "Create an access token";
  creates.description =
      "Create an access token and give its text, once: it cannot be read again. `--output` puts it in a new file that is yours alone to read, and refuses "
      "a name that is taken. Without it, standard output is the text alone, to be piped to where it is kept; a file that others can read is refused. "
      "Only an administrator's token with the admin scope may create one.";
  creates.operands = "<name>";
  creates.most = 1;
  creates.flags = {{"expires-at", 0, value, "time", "When the token stops working, like 2027-01-31T00:00:00Z (default never)"},
                   {"output", 'o', value, "file", "Write the token's text to this new file, not to standard output"},
                   {"scope", 's', Flag::Kind::list, "strings", "What the token may do: {repo:read|repo:write|admin}"},
                   user};
  creates.examples = "$ ilm token create ci --scope repo:read --user grace --output token.txt";
  creates.run = [session](const Arguments& arguments) { return create(session, arguments); };
  out.commands.push_back(std::move(creates));

  Command revokes;
  revokes.name = "revoke";
  revokes.aliases = {"delete"};
  revokes.summary = "Revoke an access token";
  revokes.description = "Revoke an access token by its id. What uses it stops working at once.";
  revokes.operands = "<id>";
  revokes.most = 1;
  revokes.flags = {user, {"yes", 'y', toggle, "", "Skip the confirmation prompt"}};
  revokes.run = [session](const Arguments& arguments) { return revoke(session, arguments); };
  out.commands.push_back(std::move(revokes));
  return out;
}

}  // namespace ilmarinen::cli
