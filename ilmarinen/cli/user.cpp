//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/cli/user.h"

#include <algorithm>
#include <chrono>
#include <optional>
#include <stdexcept>
#include <utility>
#include <vector>

#include "dannan/encoding/percent.h"
#include "dannan/json/json.h"
#include "ilmarinen/api/model.h"
#include "ilmarinen/cli/json_output.h"
#include "ilmarinen/cli/listing.h"
#include "ilmarinen/cli/prompt.h"
#include "ilmarinen/cli/table.h"

namespace ilmarinen::cli {
namespace {

namespace json = dannan::json;

struct Session {
  Forge& forge;
  Configuration& configuration;
  Terminal& terminal;
  const Surroundings& surroundings;
};

// What --json may name. `login` and `name` are gh's words for a user's name
// and full name.
std::vector<std::string> user_fields() { return {"createdAt", "email", "id", "isAdmin", "login", "name", "needsRename", "state"}; }

std::runtime_error not_a_user(const std::string& host) { return std::runtime_error(host + " answered with something that is not a user"); }

// Throws for an answer that is not one; what is missing is not guessed.
User read_user(const std::string& host, const json::value& from) {
  const auto* const object = from.if_object();
  const auto text = [&](const char* name) {
    const auto* const value = object ? object->if_contains(name) : nullptr;
    if (!value || !value->is_string()) throw not_a_user(host);
    return std::string(value->as_string());
  };
  const auto truth = [&](const char* name) {
    const auto* const value = object ? object->if_contains(name) : nullptr;
    if (!value || !value->is_bool()) throw not_a_user(host);
    return value->as_bool();
  };
  User out;
  out.id = text("id");
  out.name = text("name");
  out.full_name = text("full_name");
  out.email = text("email");
  out.admin = truth("admin");
  out.state = text("state");
  out.needs_rename = truth("needs_rename");
  out.created_at = text("created_at");
  return out;
}

User read_user(const std::string& host, const std::string& body) {
  const auto read = json::parse(body);
  if (!read) throw not_a_user(host);
  return read_user(host, *read);
}

std::string lowered(std::string text) {
  for (auto& c : text) c = c >= 'A' && c <= 'Z' ? static_cast<char>(c + ('a' - 'A')) : c;
  return text;
}

json::value field_of(const User& user, const std::string& name) {
  if (name == "createdAt") return json::value(user.created_at);
  if (name == "email") return json::value(user.email);
  if (name == "id") return json::value(user.id);
  if (name == "isAdmin") return json::value(user.admin);
  if (name == "login") return json::value(user.name);
  if (name == "name") return json::value(user.full_name);
  if (name == "needsRename") return json::value(user.needs_rename);
  std::string upper = user.state;
  std::transform(upper.begin(), upper.end(), upper.begin(), [](char c) { return c >= 'a' && c <= 'z' ? static_cast<char>(c - ('a' - 'A')) : c; });
  return json::value(upper);
}

json::value exported(const User& user, const std::vector<std::string>& fields) {
  json::object out;
  for (const auto& name : fields) out[name] = field_of(user, name);
  return out;
}

std::string info(const User& user) { return (user.admin ? "admin, " : "") + user.state + (user.needs_rename ? ", needs a new name" : ""); }

std::string text_of(const json::object& body) {
  const auto bytes = json::to_bytes(body);
  return {bytes.begin(), bytes.end()};
}

void say(const Session& session, const std::string& text) {
  if (session.terminal.output_is_terminal()) session.terminal.out(one_line(text) + "\n");
}

int list(const Session& session, const Arguments& arguments) {
  const auto limit = limit_of(arguments);
  const auto output = JsonOutput::asked(arguments, user_fields(), session.surroundings);
  const auto host = session.forge.host(std::nullopt);
  const auto found = listing(session.forge, host, "users", limit, "a user");
  std::vector<User> users;
  for (const auto& each : found.items) users.push_back(read_user(host, each));

  auto& terminal = session.terminal;
  if (output) {
    json::array all;
    for (const auto& each : users) all.push_back(exported(each, output->fields()));
    output->print(all, terminal, session.surroundings);
    return 0;
  }
  const bool drawn = terminal.output_is_terminal();
  const auto count = std::to_string(users.size());
  if (drawn) terminal.out("\n" + (found.more ? "Showing the first " + count : "Showing " + count + " of " + count) + " users on " + host + "\n\n");
  if (users.empty()) return 0;
  Table table({"NAME", "FULL NAME", "EMAIL", "INFO", "CREATED"});
  const auto now = static_cast<int64_t>(session.surroundings.wall.unix_ms() / 1000);
  for (const auto& each : users) {
    const auto made = drawn ? api::parse_rfc3339(each.created_at) : std::nullopt;
    table.row({each.name, each.full_name, each.email, info(each), made ? how_long_ago(std::chrono::seconds(now - *made / 1'000'000'000)) : each.created_at});
  }
  terminal.out(table.text(drawn ? std::optional(terminal.width().value_or(80)) : std::nullopt));
  return 0;
}

int view(const Session& session, const Arguments& arguments) {
  const auto output = JsonOutput::asked(arguments, user_fields(), session.surroundings);
  const auto host = session.forge.host(std::nullopt);
  const auto user = arguments.positional().empty() ? signed_in_user(session.forge, host) : find_user(session.forge, host, arguments.positional().front());
  if (output) {
    output->print(exported(user, output->fields()), session.terminal, session.surroundings);
    return 0;
  }
  session.terminal.out("name:\t" + one_line(user.name) + "\nfull name:\t" + one_line(user.full_name) + "\nemail:\t" + one_line(user.email) + "\ninfo:\t" +
                       one_line(info(user)) + "\ncreated:\t" + one_line(user.created_at) + "\n");
  return 0;
}

// The members the flags name, of a user made or changed.
json::object described(const Arguments& arguments) {
  json::object out;
  if (const auto given = arguments.value("full-name")) out["full_name"] = *given;
  if (const auto given = arguments.value("email")) out["email"] = *given;
  if (arguments.given("admin")) out["admin"] = arguments.on("admin");
  return out;
}

int create(const Session& session, const Arguments& arguments) {
  if (arguments.positional().empty()) throw UsageError("name argument required to create a user");
  auto body = described(arguments);
  body["name"] = arguments.positional().front();
  Forge::Ask ask;
  ask.host = session.forge.host(std::nullopt);
  ask.method = dannan::http::Verb::post;
  ask.path = "users";
  ask.body = text_of(body);
  const auto made = read_user(ask.host, session.forge.succeed(ask).body);
  say(session, "Created user " + made.name + " on " + ask.host);
  return 0;
}

int edit(const Session& session, const Arguments& arguments) {
  if (arguments.positional().empty()) throw UsageError("name argument required to edit a user");
  auto body = described(arguments);
  if (const auto given = arguments.value("name")) body["name"] = *given;
  if (const auto given = arguments.value("state")) {
    if (*given != "active" && *given != "suspended")
      throw UsageError("invalid argument \"" + *given + "\" for \"--state\" flag: valid values are {active|suspended}");
    body["state"] = *given;
  }
  if (body.empty()) throw UsageError("specify properties to edit");
  Forge::Ask ask;
  ask.host = session.forge.host(std::nullopt);
  ask.method = dannan::http::Verb::patch;
  ask.path = "users/" + find_user(session.forge, ask.host, arguments.positional().front()).id;
  ask.body = text_of(body);
  say(session, "Edited user " + read_user(ask.host, session.forge.succeed(ask).body).name);
  return 0;
}

int remove(const Session& session, const Arguments& arguments) {
  if (arguments.positional().empty()) throw UsageError("name argument required to delete a user");
  const bool sure = arguments.on("yes");
  if (!sure && !can_prompt(session.terminal, session.configuration)) throw UsageError("--yes required when not running interactively");
  Forge::Ask ask;
  ask.host = session.forge.host(std::nullopt);
  const auto user = find_user(session.forge, ask.host, arguments.positional().front());
  if (!sure) confirm_by_typing(session.terminal, user.name);
  ask.method = dannan::http::Verb::delete_;
  ask.path = "users/" + user.id;
  session.forge.succeed(ask);
  say(session, "Deleted user " + user.name);
  return 0;
}

}  // namespace

User find_user(Forge& forge, const std::string& host, const std::string& name) {
  Forge::Ask ask;
  ask.host = host;
  ask.path = "users?name=" + dannan::encoding::percent_encode(name);
  const auto read = json::parse(forge.succeed(ask).body);
  if (!read || !read->is_array()) throw not_a_user(host);
  for (const auto& each : read->as_array())
    if (auto user = read_user(host, each); lowered(user.name) == lowered(name)) return user;
  // A forge from before the parameter answers with a page of everyone.
  if (!read->as_array().empty()) throw std::runtime_error(host + " does not find users by name");
  throw std::runtime_error("no user \"" + name + "\" on " + host);
}

User signed_in_user(Forge& forge, const std::string& host) {
  Forge::Ask ask;
  ask.host = host;
  ask.path = "user";
  return read_user(host, forge.succeed(ask).body);
}

Command user_command(Forge& forge, Configuration& configuration, Terminal& terminal, const Surroundings& surroundings) {
  constexpr auto toggle = Flag::Kind::toggle, value = Flag::Kind::value;
  const Session session{forge, configuration, terminal, surroundings};
  const auto with_json = [](std::vector<Flag> flags) {
    for (auto& each : json_flags(true)) flags.push_back(std::move(each));
    return flags;
  };
  const Flag full_name{"full-name", 0, value, "string", "The user's full name"};
  const Flag email{"email", 0, value, "string", "The user's email address"};

  Command out;
  out.name = "user";
  out.summary = "Manage the forge's users";
  out.description = "Work with the forge's users. All but `ilm user view` with no argument needs an administrator's token with the admin scope.";
  out.examples = "$ ilm user list\n$ ilm user create grace --full-name \"Grace Hopper\"\n$ ilm user edit grace --state suspended";

  Command lists;
  lists.name = "list";
  lists.aliases = {"ls"};
  lists.summary = "List users";
  lists.description = "List the forge's users, in order of id.";
  lists.flags = with_json({{"limit", 'L', value, "int", "Maximum number of users to list (default 30)"}});
  lists.json_fields = user_fields();
  lists.pages = [](const Arguments&) { return true; };
  lists.run = [session](const Arguments& arguments) { return list(session, arguments); };
  out.commands.push_back(std::move(lists));

  Command views;
  views.name = "view";
  views.summary = "View a user";
  views.description = "Display a user. With no argument, the user you are signed in as is displayed.";
  views.operands = "[<name>]";
  views.most = 1;
  views.flags = with_json({});
  views.json_fields = user_fields();
  views.run = [session](const Arguments& arguments) { return view(session, arguments); };
  out.commands.push_back(std::move(views));

  Command creates;
  creates.name = "create";
  creates.aliases = {"new"};
  creates.summary = "Create a user";
  creates.description = "Create a user. It has no token and no key until it is given one.";
  creates.operands = "<name>";
  creates.most = 1;
  creates.flags = {{"admin", 0, toggle, "", "Make the user an administrator"}, email, full_name};
  creates.run = [session](const Arguments& arguments) { return create(session, arguments); };
  out.commands.push_back(std::move(creates));

  Command edits;
  edits.name = "edit";
  edits.summary = "Edit a user";
  edits.description = "Edit a user. Only what is given is changed. You cannot suspend yourself, nor take your own administration away.";
  edits.operands = "<name>";
  edits.most = 1;
  edits.flags = {{"admin", 0, toggle, "", "Make the user an administrator, or with `--admin=false` no longer one"},
                 email,
                 full_name,
                 {"name", 0, value, "string", "Rename the user"},
                 {"state", 0, value, "string", "Set the user's state: {active|suspended}"}};
  edits.examples = "$ ilm user edit grace --name hopper\n$ ilm user edit grace --admin=false";
  edits.run = [session](const Arguments& arguments) { return edit(session, arguments); };
  out.commands.push_back(std::move(edits));

  Command deletes;
  deletes.name = "delete";
  deletes.summary = "Delete a user";
  deletes.description = "Delete a user, once its name has been typed. Its tokens and keys go with it, and its name is free for another.";
  deletes.operands = "<name>";
  deletes.most = 1;
  deletes.flags = {{"yes", 'y', toggle, "", "Skip the confirmation prompt"}};
  deletes.run = [session](const Arguments& arguments) { return remove(session, arguments); };
  out.commands.push_back(std::move(deletes));
  return out;
}

}  // namespace ilmarinen::cli
