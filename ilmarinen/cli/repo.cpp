//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/cli/repo.h"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "dannan/encoding/base.h"
#include "dannan/encoding/percent.h"
#include "dannan/json/json.h"
#include "ilmarinen/api/model.h"
#include "ilmarinen/cli/git.h"
#include "ilmarinen/cli/json_output.h"
#include "ilmarinen/cli/printing.h"
#include "ilmarinen/cli/prompt.h"
#include "ilmarinen/cli/repository.h"
#include "ilmarinen/cli/table.h"

namespace ilmarinen::cli {
namespace {

namespace json = dannan::json;

// A repository as the forge's API gives it.
struct Repo {
  std::string id;
  std::string owner_id;
  std::string owner;
  std::string name;
  std::string visibility;
  std::string description;
  std::string default_branch;
  std::string object_format;
  std::string created_at;
  // None when the forge has no public address.
  std::optional<std::string> clone_url;

  std::string path() const { return owner + "/" + name; }
};

// What --json may name.
std::vector<std::string> repo_fields() {
  return {"createdAt", "defaultBranchRef", "description", "id", "isPrivate", "name", "nameWithOwner", "objectFormat", "owner", "url", "visibility"};
}

struct Session {
  Forge& forge;
  Configuration& configuration;
  const dannan::config::Environment& environment;
  Terminal& terminal;
  Runner& git;
  const dannan::contract::WallClock& wall;
  std::string self;
};

std::runtime_error not_a_repository(const std::string& host) { return std::runtime_error(host + " answered with something that is not a repository"); }

// Throws for an answer that is not one; what is missing is not guessed.
Repo read_repo(const std::string& host, const json::value& from) {
  const auto member = [&](const json::object& object, const char* name) -> std::string {
    const auto* const value = object.if_contains(name);
    if (!value || !value->is_string()) throw not_a_repository(host);
    return std::string(value->as_string());
  };
  const auto* const object = from.if_object();
  const auto* const owner = object ? object->if_contains("owner") : nullptr;
  if (!owner || !owner->is_object()) throw not_a_repository(host);
  Repo out;
  out.id = member(*object, "id");
  out.owner_id = member(owner->as_object(), "id");
  out.owner = member(owner->as_object(), "name");
  out.name = member(*object, "name");
  out.visibility = member(*object, "visibility");
  out.description = member(*object, "description");
  out.default_branch = member(*object, "default_branch");
  out.object_format = member(*object, "object_format");
  out.created_at = member(*object, "created_at");
  if (const auto* const url = object->if_contains("clone_url"); url && url->is_string()) out.clone_url = std::string(url->as_string());
  return out;
}

json::value field_of(const Repo& repo, const std::string& name) {
  if (name == "createdAt") return json::value(repo.created_at);
  if (name == "defaultBranchRef") return json::object{{"name", repo.default_branch}};
  if (name == "description") return json::value(repo.description);
  if (name == "id") return json::value(repo.id);
  if (name == "isPrivate") return json::value(repo.visibility != "public");
  if (name == "name") return json::value(repo.name);
  if (name == "nameWithOwner") return json::value(repo.path());
  if (name == "objectFormat") return json::value(repo.object_format);
  if (name == "owner") return json::object{{"id", repo.owner_id}, {"login", repo.owner}};
  if (name == "url") return repo.clone_url ? json::value(*repo.clone_url) : json::value(nullptr);
  std::string upper = repo.visibility;
  std::transform(upper.begin(), upper.end(), upper.begin(), [](char c) { return c >= 'a' && c <= 'z' ? static_cast<char>(c - ('a' - 'A')) : c; });
  return json::value(upper);
}

json::value exported(const Repo& repo, const std::vector<std::string>& fields) {
  json::object out;
  for (const auto& name : fields) out[name] = field_of(repo, name);
  return out;
}

// The repository a command's one argument means: a name alone is the user's
// own, and none at all is the working tree's.
Repository meant(const Session& session, const Arguments& arguments) {
  if (arguments.positional().empty()) return find_repository(std::nullopt, session.environment, session.configuration, session.git);
  const auto& text = arguments.positional().front();
  if (text.find('/') != std::string::npos) return parse_repository(text, session.configuration.default_host());
  const auto host = session.forge.host(std::nullopt);
  // Read before anything is asked, so that what is no name is refused.
  auto out = parse_repository("-/" + text, host);
  out.owner = owner_of(session.forge, host).name;
  return out;
}

Repo fetch(const Session& session, const Repository& which) {
  Forge::Ask ask;
  ask.host = which.host;
  ask.path = "repos/" + which.path();
  const auto read = json::parse(session.forge.succeed(ask).body);
  if (!read) throw not_a_repository(which.host);
  return read_repo(which.host, *read);
}

size_t limit_of(const Arguments& arguments) {
  const auto given = arguments.value("limit");
  if (!given) return 30;
  int64_t out = 0;
  const auto* const end = given->data() + given->size();
  const auto read = std::from_chars(given->data(), end, out);
  if (read.ec != std::errc() || read.ptr != end) throw UsageError("invalid argument \"" + *given + "\" for \"-L, --limit\" flag");
  if (out < 1) throw UsageError("invalid limit: " + *given);
  return static_cast<size_t>(out);
}

// Empty for either.
std::string visibility_of(const Arguments& arguments) {
  const auto named = arguments.value("visibility").value_or("");
  const bool open = arguments.on("public"), closed = arguments.on("private");
  if (int{open} + int{closed} + int{!named.empty()} > 1) throw UsageError("specify only one of `--public`, `--private`, or `--visibility`");
  if (open) return "public";
  if (closed) return "private";
  if (!named.empty() && named != "public" && named != "private")
    throw UsageError("invalid argument \"" + named + "\" for \"--visibility\" flag: valid values are {public|private}");
  return named;
}

struct Listed {
  std::vector<Repo> repos;
  // There are more than were asked for.
  bool more = false;
};

Listed listed(const Session& session, const std::string& host, const std::string& path, size_t limit, const std::string& visibility) {
  Listed out;
  Forge::Ask ask;
  ask.host = host;
  ask.path = path + "?per_page=" + std::to_string(visibility.empty() ? std::min(limit, api::page_max) : api::page_max);
  while (true) {
    const auto answer = session.forge.succeed(ask);
    const auto read = json::parse(answer.body);
    if (!read || !read->is_array()) throw not_a_repository(host);
    for (const auto& each : read->as_array()) {
      auto repo = read_repo(host, each);
      if (!visibility.empty() && repo.visibility != visibility) continue;
      if (out.repos.size() == limit) {
        out.more = true;
        return out;
      }
      out.repos.push_back(std::move(repo));
    }
    const auto next = next_page(answer);
    if (!next) return out;
    if (out.repos.size() == limit) {
      // With a filter, what follows may hold none that match.
      out.more = true;
      return out;
    }
    ask.path = *next;
  }
}

std::string title(const Listed& found, const std::string& owner, bool filtered) {
  const auto count = std::to_string(found.repos.size());
  if (found.repos.empty()) return filtered ? "No results match your search" : "There are no repositories in @" + owner;
  // The API does not say how many there are past those asked for.
  return (found.more ? "Showing the first " + count : "Showing " + count + " of " + count) + " repositories in @" + owner +
         (filtered ? " that match your search" : "");
}

int list(const Session& session, const Arguments& arguments) {
  const auto limit = limit_of(arguments);
  const auto visibility = visibility_of(arguments);
  const auto output = JsonOutput::asked(arguments, repo_fields());
  const auto host = session.forge.host(std::nullopt);
  const std::string owner = arguments.positional().empty() ? "" : arguments.positional().front();
  if (!arguments.positional().empty()) {
    bool named = owner.find('/') == std::string::npos;
    try {
      parse_repository(owner + "/-", host);
    } catch (const std::runtime_error&) {
      named = false;
    }
    if (!named) throw std::runtime_error("not an owner's name: \"" + owner + "\"");
  }

  Listed found;
  try {
    found = listed(session, host, owner.empty() ? "user/repos" : "users/" + owner + "/repos", limit, visibility);
  } catch (const HttpFailure& failure) {
    if (owner.empty() || failure.status() != 404) throw;
    throw std::runtime_error("the owner handle \"" + owner + "\" was not recognized as either a user or an organization");
  }

  auto& terminal = session.terminal;
  if (output) {
    json::array all;
    for (const auto& each : found.repos) all.push_back(exported(each, output->fields()));
    output->print(all, terminal);
    return 0;
  }
  const bool drawn = terminal.output_is_terminal();
  if (drawn) {
    const auto whose = !found.repos.empty() ? found.repos.front().owner : !owner.empty() ? owner : owner_of(session.forge, host).name;
    terminal.out("\n" + one_line(title(found, whose, !visibility.empty())) + "\n\n");
  }
  if (found.repos.empty()) return 0;
  Table table({"NAME", "DESCRIPTION", "INFO", "UPDATED"});
  const auto now = static_cast<int64_t>(session.wall.unix_ms() / 1000);
  for (const auto& each : found.repos) {
    const auto made = drawn ? api::parse_rfc3339(each.created_at) : std::nullopt;
    table.row({each.path(), each.description, each.visibility, made ? how_long_ago(std::chrono::seconds(now - *made / 1'000'000'000)) : each.created_at});
  }
  terminal.out(table.text(drawn ? std::optional(terminal.width().value_or(80)) : std::nullopt));
  return 0;
}

// A repository's README, or why it is not here to show; neither when the
// repository has none.
struct Readme {
  std::optional<std::string> text;
  std::string why;
};

Readme fetch_readme(const Session& session, const Repository& which, const std::optional<std::string>& branch) {
  Forge::Ask ask;
  ask.host = which.host;
  ask.path = "repos/" + which.path() + "/readme" + (branch ? "?ref=" + dannan::encoding::percent_encode(*branch) : "");
  const auto answer = session.forge.ask(ask);
  if (answer.status == 404) {
    const auto said = error_message(answer);
    if (said == api::no_readme) return {};
    // No answer of the API's own: a forge that has no such call.
    if (said.empty()) return {std::nullopt, which.host + " does not serve READMEs"};
  }
  if (answer.status > 299) throw HttpFailure(answer);
  const std::runtime_error not_one(which.host + " answered with something that is not a README");
  const auto read = json::parse(answer.body);
  const auto* const object = read ? read->if_object() : nullptr;
  const auto member = [&](const char* name) {
    const auto* const value = object ? object->if_contains(name) : nullptr;
    if (!value) throw not_one;
    return *value;
  };
  const auto encoding = member("encoding"), content = member("content"), name = member("name"), size = member("size");
  if (!encoding.is_string() || !content.is_string() || !name.is_string()) throw not_one;
  if (encoding.as_string() == "none")
    return {std::nullopt,
            std::string(name.as_string()) + " is " + json_text(size) + " bytes, more than " + which.host + " sends: clone the repository to read it"};
  auto text = encoding.as_string() == "base64" ? dannan::encoding::base64_decode<std::string>(std::string_view(content.as_string())) : std::nullopt;
  if (!text) throw not_one;
  return {std::move(text), ""};
}

int view(const Session& session, const Arguments& arguments) {
  const auto output = JsonOutput::asked(arguments, repo_fields());
  const auto which = meant(session, arguments);
  const auto repo = fetch(session, which);
  auto& terminal = session.terminal;
  if (output) {
    output->print(exported(repo, output->fields()), terminal);
    return 0;
  }
  const auto readme = fetch_readme(session, which, arguments.value("branch"));
  const auto name = one_line(repo.path());
  const auto description = one_line(repo.description);
  if (!terminal.output_is_terminal()) {
    terminal.out("name:\t" + name + "\ndescription:\t" + description + "\n");
    if (readme.text) terminal.out("--\n" + *readme.text + "\n");
    if (!readme.why.empty()) terminal.error(one_line(readme.why) + "\n");
    return 0;
  }
  terminal.out(name + "\n" + (description.empty() ? "No description provided" : description) + "\n\n");
  auto shown = readme.text ? many_lines(*readme.text) : readme.why.empty() ? "This repository does not have a README" : one_line(readme.why);
  shown.erase(shown.find_last_not_of('\n') + 1);
  terminal.out(shown + "\n");
  if (repo.clone_url) terminal.out("\nClone this repository: " + one_line(*repo.clone_url) + "\n");
  return 0;
}

std::vector<Flag> create_flags() {
  using enum Flag::Kind;
  return {{"clone", 'c', toggle, "", "Clone the new repository to the current directory"},
          {"description", 'd', value, "string", "Description of the repository"},
          {"hash-algorithm", 0, value, "string", "Object format of the new repository: {sha1|sha256}"},
          {"private", 0, toggle, "", "Make the new repository private"},
          {"public", 0, toggle, "", "Make the new repository public"},
          {"push", 0, toggle, "", "Push local commits to the new repository"},
          {"remote", 'r', value, "string", "Specify remote name for the new repository"},
          {"source", 's', value, "string", "Specify path to local repository to use as source"}};
}

std::string lowered(std::string text) {
  for (auto& c : text) c = c >= 'A' && c <= 'Z' ? static_cast<char>(c + ('a' - 'A')) : c;
  return text;
}

constexpr size_t longest_git_answer = 64 * 1024;

std::runtime_error git_failed(const std::string& what, int status) {
  return std::runtime_error("failed to run git: git " + what + " ended with status " + std::to_string(status));
}

// Runs git on the user's own streams.
void run_git(const Session& session, const std::string& what, const std::vector<std::string>& words) {
  if (const int status = session.git.run(words); status != 0) throw git_failed(what, status);
}

// The first line git answers, or nothing when it fails or says nothing.
std::optional<std::string> ask_git(const Session& session, const std::vector<std::string>& words) {
  const auto ended = session.git.capture(words, longest_git_answer);
  const auto line = ended.out.substr(0, ended.out.find('\n'));
  return ended.status != 0 || line.empty() ? std::nullopt : std::optional(line);
}

std::runtime_error no_ssh(const std::string& host, const std::string& path) {
  return std::runtime_error(host + " gives no SSH address for " + path + ": name it by its HTTPS URL or as " + path + ", with git_protocol set to https");
}

// Where git reaches it.
std::string address_of(const std::string& host, const Repo& repo) {
  if (!repo.clone_url) throw std::runtime_error(host + " gives no address to clone " + repo.path() + " from");
  return *repo.clone_url;
}

// As a message names it: with its host unless that is the one meant anyway.
std::string shown(const Session& session, const Repository& which) {
  return session.configuration.default_host() == which.host ? which.path() : which.host + "/" + which.path();
}

void say(const Session& session, const std::string& text) {
  if (session.terminal.output_is_terminal()) session.terminal.out(one_line(text) + "\n");
}

std::string text_of(const json::object& body) {
  const auto bytes = json::to_bytes(body);
  return {bytes.begin(), bytes.end()};
}

Repo change(const Session& session, const Repository& which, const json::object& body) {
  Forge::Ask ask;
  ask.host = which.host;
  ask.method = dannan::http::Verb::patch;
  ask.path = "repos/" + which.path();
  ask.body = text_of(body);
  const auto read = json::parse(session.forge.succeed(ask).body);
  if (!read) throw not_a_repository(which.host);
  return read_repo(which.host, *read);
}

// What `ilm repo create` makes, and what it does with it here.
struct Wanted {
  // As it was named, and its parts; the owner is empty for the user's own.
  std::string named;
  std::string host;
  std::string owner;
  std::string name;
  std::string visibility;
  std::string description;
  std::string format;
  bool clone = false;
  // An existing repository to push from; empty for none.
  std::string source;
  std::string remote;
  bool push = false;
  bool bare = false;
  // The source's current one.
  std::string branch;
};

void name_it(const Session& session, Wanted& wanted, const std::string& named) {
  wanted.named = named;
  const bool whole = named.find('/') != std::string::npos;
  const auto read = whole ? parse_repository(named, session.configuration.default_host()) : parse_repository("-/" + named, session.forge.host(std::nullopt));
  wanted.host = read.host;
  wanted.owner = whole ? read.owner : "";
  wanted.name = read.name;
}

// Reads the source before anything is made on the forge. Answers its top.
std::string inspect(const Session& session, Wanted& wanted) {
  const auto in_source = [&](std::vector<std::string> words) {
    words.insert(words.begin(), {"git", "-C", wanted.source});
    return words;
  };
  const auto kind = session.git.capture(in_source({"rev-parse", "--is-bare-repository", "--show-object-format"}), longest_git_answer);
  if (kind.status != 0) {
    if (wanted.source == ".") throw std::runtime_error("current directory is not a git repository. Run `git init` to initialize it");
    throw std::runtime_error(wanted.source + " is not a git repository. Run `git -C \"" + wanted.source + "\" init` to initialize it");
  }
  wanted.bare = kind.out.starts_with("true\n");
  const auto from = std::min(kind.out.find('\n'), kind.out.size() - 1) + 1;
  const auto format = kind.out.substr(from, kind.out.find('\n', from) - from);
  const auto top = ask_git(session, in_source({"rev-parse", wanted.bare ? "--absolute-git-dir" : "--show-toplevel"}));
  if (!top) throw std::runtime_error("unable to find the top of the repository in " + wanted.source);
  if (!wanted.format.empty() && wanted.format != format)
    throw std::runtime_error("cannot create a " + wanted.format + " repository from " + *top + ", which uses " + format);
  wanted.format = format;
  if (wanted.push && !ask_git(session, in_source({"rev-parse", "--quiet", "--verify", "HEAD"})))
    throw std::runtime_error("`--push` enabled but no commits found in " + *top);
  wanted.branch = ask_git(session, in_source({"symbolic-ref", "--quiet", "--short", "HEAD"})).value_or("");
  return *top;
}

std::string name_from(std::string top) {
  while (top.size() > 1 && top.ends_with('/')) top.pop_back();
  if (top.ends_with("/.git")) top.erase(top.size() - 5);
  if (top.ends_with(".git")) top.erase(top.size() - 4);
  return top.substr(top.rfind('/') + 1);
}

Repo make(const Session& session, const Wanted& wanted) {
  json::object body;
  body["owner"] = wanted.owner.empty() ? owner_of(session.forge, wanted.host).name : wanted.owner;
  body["name"] = wanted.name;
  body["visibility"] = wanted.visibility;
  if (!wanted.description.empty()) body["description"] = wanted.description;
  if (!wanted.branch.empty()) body["default_branch"] = wanted.branch;
  if (!wanted.format.empty()) body["object_format"] = wanted.format;
  Forge::Ask ask;
  ask.host = wanted.host;
  ask.method = dannan::http::Verb::post;
  ask.path = "repos";
  ask.body = text_of(body);
  const auto read = json::parse(session.forge.succeed(ask).body);
  if (!read) throw not_a_repository(wanted.host);
  auto out = read_repo(wanted.host, *read);
  auto& terminal = session.terminal;
  const auto url = one_line(out.clone_url.value_or("https://" + wanted.host + "/" + out.path()));
  terminal.out(terminal.output_is_terminal() ? "Created repository " + one_line(out.path()) + " on " + wanted.host + "\n  " + url + "\n" : url + "\n");
  return out;
}

void clone_empty(const Session& session, const std::string& host, const Repo& repo) {
  const auto url = address_of(host, repo);
  run_git(session, "init", {"git", "init", "--quiet", "--object-format=" + repo.object_format, "--initial-branch=" + repo.default_branch, repo.name});
  run_git(session, "remote", {"git", "-C", repo.name, "remote", "add", "origin", url});
}

void add_remote(const Session& session, const Wanted& wanted, const std::string& url) {
  if (session.git.run({"git", "-C", wanted.source, "remote", "add", wanted.remote, url}) != 0)
    throw std::runtime_error("Unable to add remote \"" + wanted.remote + "\"");
  say(session, "Added remote " + url);
}

void push_source(const Session& session, const Wanted& wanted, const std::string& url) {
  std::vector<std::string> words{"-C", wanted.source, "push"};
  for (const auto& each : wanted.bare ? std::vector<std::string>{wanted.remote, "--mirror"} : std::vector<std::string>{"--set-upstream", wanted.remote, "HEAD"})
    words.push_back(each);
  run_git(session, "push", signed_in_git(session.self, wanted.host, words));
  say(session, (wanted.bare ? "Mirrored all refs to " : "Pushed commits to ") + url);
}

void refuse_ssh(const Session& session, const Wanted& wanted) {
  if (session.configuration.get("git_protocol", wanted.host) == "ssh") throw no_ssh(wanted.host, wanted.named);
}

std::string ask_name(const Session& session, const std::string& question, const std::string& otherwise) {
  while (true)
    if (auto out = ask_for(session.terminal, question, otherwise); !out.empty()) return out;
}

int create_interactively(const Session& session) {
  auto& terminal = session.terminal;
  Wanted wanted;
  const bool local =
      choose(terminal, "What would you like to do?", {"Create a new repository from scratch", "Push an existing local repository to the forge"}) == 1;
  std::string otherwise;
  if (local) {
    wanted.source = ask_for(terminal, "Path to local repository", ".");
    otherwise = name_from(inspect(session, wanted));
  }
  name_it(session, wanted, ask_name(session, "Repository name", otherwise));
  wanted.description = ask_for(terminal, "Description", "");
  wanted.visibility = choose(terminal, "Visibility", {"Public", "Private"}) == 0 ? "public" : "private";
  if (!confirm(terminal, "This will create \"" + wanted.named + "\" as a " + wanted.visibility + " repository on " + wanted.host + ". Continue?", true))
    throw Cancelled();
  const auto made = make(session, wanted);
  if (!local) {
    if (!confirm(terminal, "Clone the new repository locally?", true)) return 0;
    refuse_ssh(session, wanted);
    clone_empty(session, wanted.host, made);
    return 0;
  }
  if (!confirm(terminal, "Add a remote?", true)) return 0;
  refuse_ssh(session, wanted);
  const auto url = address_of(wanted.host, made);
  wanted.remote = ask_for(terminal, "What should the new remote be called?", "origin");
  add_remote(session, wanted, url);
  if (!ask_git(session, {"git", "-C", wanted.source, "rev-parse", "--quiet", "--verify", "HEAD"})) return 0;
  const auto question =
      (wanted.bare ? "Would you like to mirror all refs to \"" : "Would you like to push commits from the current branch to \"") + wanted.remote + "\"?";
  if (confirm(terminal, question, true)) push_source(session, wanted, url);
  return 0;
}

int create(const Session& session, const Arguments& arguments) {
  const bool named = !arguments.positional().empty();
  const auto flags = create_flags();
  const bool told = std::any_of(flags.begin(), flags.end(), [&](const Flag& each) { return arguments.given(each.name); });
  if (!named && !told) {
    if (!can_prompt(session.terminal, session.configuration)) throw UsageError("at least one argument required in non-interactive mode");
    return create_interactively(session);
  }
  const bool open = arguments.on("public"), closed = arguments.on("private");
  if (open && closed) throw UsageError("expected exactly one of `--public` or `--private`");
  if (!open && !closed) throw UsageError("`--public` or `--private` required when not running interactively");
  Wanted wanted;
  wanted.visibility = open ? "public" : "private";
  wanted.description = arguments.value("description").value_or("");
  wanted.source = arguments.value("source").value_or("");
  wanted.remote = arguments.value("remote").value_or("");
  wanted.push = arguments.on("push");
  wanted.clone = arguments.on("clone");
  if (wanted.source.empty()) {
    if (!wanted.remote.empty()) throw UsageError("the `--remote` option can only be used with `--source`");
    if (wanted.push) throw UsageError("the `--push` option can only be used with `--source`");
    if (!named) throw UsageError("name argument required to create new remote repository");
  } else if (wanted.clone) {
    throw UsageError("the `--source` option is not supported with `--clone`");
  }
  if (const auto given = arguments.value("hash-algorithm")) {
    wanted.format = lowered(*given);
    if (wanted.format != "sha1" && wanted.format != "sha256")
      throw UsageError("invalid argument \"" + *given + "\" for \"--hash-algorithm\" flag: valid values are {sha1|sha256}");
  }
  if (named) name_it(session, wanted, arguments.positional().front());
  if (!wanted.source.empty()) {
    const auto top = inspect(session, wanted);
    if (!named) name_it(session, wanted, name_from(top));
  }
  if (wanted.clone || !wanted.source.empty()) refuse_ssh(session, wanted);

  const auto made = make(session, wanted);
  if (wanted.clone) clone_empty(session, wanted.host, made);
  if (wanted.source.empty()) return 0;
  const auto url = address_of(wanted.host, made);
  if (wanted.remote.empty()) wanted.remote = "origin";
  add_remote(session, wanted, url);
  if (wanted.push) push_source(session, wanted, url);
  return 0;
}

int edit(const Session& session, const Arguments& arguments) {
  auto& terminal = session.terminal;
  json::object body;
  if (const auto given = arguments.value("description")) body["description"] = *given;
  if (const auto given = arguments.value("default-branch")) body["default_branch"] = *given;
  if (arguments.given("visibility")) {
    if (!arguments.on("accept-visibility-change-consequences"))
      throw UsageError("use of --visibility flag requires --accept-visibility-change-consequences flag");
    body["visibility"] = visibility_of(arguments);
  }
  const bool asking = body.empty();
  if (asking && !can_prompt(terminal, session.configuration)) throw UsageError("specify properties to edit when not running interactively");
  const auto which = meant(session, arguments);
  if (asking) {
    const auto now = fetch(session, which);
    switch (choose(terminal, "What do you want to edit?", {"Default Branch Name", "Description", "Visibility"})) {
      case 0:
        body["default_branch"] = ask_for(terminal, "Default branch name", one_line(now.default_branch));
        break;
      case 1:
        body["description"] = ask_for(terminal, "Description of the repository", now.description);
        break;
      default: {
        const std::string to = choose(terminal, "Visibility", {"Public", "Private"}) == 0 ? "public" : "private";
        if (!confirm(terminal, "Do you want to change visibility to " + to + "?", false)) throw Cancelled();
        body["visibility"] = to;
      }
    }
  }
  change(session, which, body);
  say(session, "Edited repository " + shown(session, which));
  return 0;
}

int rename(const Session& session, const Arguments& arguments) {
  auto& terminal = session.terminal;
  const bool asking = can_prompt(terminal, session.configuration);
  const bool sure = arguments.on("yes") || arguments.on("confirm");
  const auto elsewhere = arguments.value("repo");
  std::string name = arguments.positional().empty() ? "" : arguments.positional().front();
  if (name.empty() && !asking) throw UsageError("new name argument required when not running interactively");
  if (!name.empty() && !sure && !elsewhere && !asking) throw UsageError("--yes required when passing a single argument");
  const auto check = [](const std::string& text) {
    if (text.find('/') != std::string::npos)
      throw std::runtime_error("New repository name cannot contain '/' character - to transfer a repository to a new owner, use its forge's own settings");
  };
  check(name);
  const auto which = find_repository(elsewhere, session.environment, session.configuration, session.git);
  const bool typed = name.empty();
  if (typed) {
    name = ask_name(session, "Rename " + shown(session, which) + " to:", "");
    check(name);
  } else if (!sure && !elsewhere && !confirm(terminal, "Rename " + shown(session, which) + " to " + name + "?", false)) {
    return 0;
  }
  const auto renamed = change(session, which, json::object{{"name", name}});
  say(session, "Renamed repository " + renamed.path());
  if (elsewhere) return 0;

  // It is renamed whatever becomes of the remote.
  std::string remote;
  try {
    for (const auto& each : known_remotes(session.environment, session.configuration, session.git))
      if (remote.empty() && each.repository == which) remote = each.name;
    if (remote.empty()) return 0;
    if (const auto ended = session.git.capture({"git", "remote", "set-url", remote, address_of(which.host, renamed)}, longest_git_answer); ended.status != 0)
      throw git_failed("remote", ended.status);
    say(session, "Updated the \"" + remote + "\" remote");
  } catch (const std::runtime_error& error) {
    terminal.error("Warning: unable to update remote \"" + one_line(remote) + "\": " + error.what() + "\n");
  }
  return 0;
}

int remove(const Session& session, const Arguments& arguments) {
  auto& terminal = session.terminal;
  const bool asking = can_prompt(terminal, session.configuration);
  const bool named = !arguments.positional().empty();
  bool sure = arguments.on("yes") || arguments.on("confirm");
  if (!named) {
    if (sure) terminal.error("Warning: `--yes` is ignored since no repository was specified\n");
    sure = false;
    if (!asking) throw UsageError("cannot non-interactively delete current repository. Please specify a repository or run interactively");
  }
  if (!sure && !asking) throw UsageError("--yes required when not running interactively");
  const auto which = meant(session, arguments);
  if (!sure) confirm_by_typing(terminal, shown(session, which));
  Forge::Ask ask;
  ask.host = which.host;
  ask.method = dannan::http::Verb::delete_;
  ask.path = "repos/" + which.path();
  session.forge.succeed(ask);
  say(session, "Deleted repository " + shown(session, which));
  return 0;
}

int clone(const Session& session, const Arguments& arguments) {
  const auto& given = arguments.positional();
  if (given.empty()) throw UsageError("cannot clone: repository argument required");
  const auto which = meant(session, arguments);
  const bool by_url = given.front().find("://") != std::string::npos;
  if (is_ssh_url(given.front()) || (!by_url && session.configuration.get("git_protocol", which.host) == "ssh")) throw no_ssh(which.host, which.path());
  // The forge's own address, so that a name of another case or an old one is
  // not kept in the clone.
  const auto url = address_of(which.host, fetch(session, which));
  auto rest = given.begin() + 1;
  std::string directory;
  if (rest != given.end() && !rest->starts_with('-')) directory = *rest++;
  std::vector<std::string> words{"clone"};
  words.insert(words.end(), rest, given.end());
  words.push_back(url);
  if (!directory.empty()) words.push_back(directory);
  run_git(session, "clone", signed_in_git(session.self, which.host, words));
  return 0;
}

int set_default(const Session& session, const Arguments& arguments) {
  auto& terminal = session.terminal;
  const bool viewing = arguments.on("view"), unsetting = arguments.on("unset");
  const std::string text = arguments.positional().empty() ? "" : arguments.positional().front();
  if (viewing && unsetting) throw UsageError("specify only one of `--view` or `--unset`");
  if (!viewing && !unsetting && text.empty() && !can_prompt(terminal, session.configuration))
    throw UsageError("repository required when not running interactively");
  if (!ask_git(session, {"git", "rev-parse", "--git-dir"})) throw std::runtime_error("must be run from inside a git repository");

  const auto known = known_remotes(session.environment, session.configuration, session.git);
  if (known.empty()) throw std::runtime_error("none of the git remotes correspond to a valid remote repository");
  const auto write = [&](std::vector<std::string> words) {
    words.insert(words.begin(), {"git", "config", "--local"});
    if (const auto ended = session.git.capture(words, longest_git_answer); ended.status != 0) throw git_failed("config", ended.status);
  };
  const auto forget = [&](const std::optional<std::string>& remote) {
    if (remote) write({"--unset-all", default_remote_key(*remote)});
  };

  if (viewing || unsetting) {
    const auto now = default_remote(session.git);
    const auto at = std::find_if(known.begin(), known.end(), [&](const KnownRemote& each) { return now && each.name == *now; });
    if (viewing) {
      if (at == known.end())
        terminal.error("No default remote repository has been set. To learn more about the default repository, run: ilm repo set-default --help\n");
      else
        terminal.out(shown(session, at->repository) + "\n");
      return 0;
    }
    forget(now);
    say(session,
        !now ? "no default repository has been set" : "Unset " + (at == known.end() ? *now : shown(session, at->repository)) + " as default repository");
    return 0;
  }

  const KnownRemote* chosen = nullptr;
  const auto find = [&](const auto& matches) {
    const auto at = std::find_if(known.begin(), known.end(), matches);
    return at == known.end() ? nullptr : &*at;
  };
  if (text.empty()) {
    if (known.size() == 1) {
      say(session, "Found only one known remote repo, " + known.front().repository.path() + " on " + known.front().repository.host + ".");
      chosen = &known.front();
    } else {
      std::vector<std::string> options;
      for (const auto& each : known) options.push_back(shown(session, each.repository));
      chosen = &known[choose(terminal, "Which repository should be the default?", options)];
    }
  } else if (chosen = find([&](const KnownRemote& each) { return each.name == text; }); !chosen) {
    Repository which;
    try {
      which = parse_repository(text, session.configuration.default_host());
    } catch (const SignInNeeded&) {
      throw;
    } catch (const std::runtime_error& error) {
      throw std::runtime_error(std::string("given arg is not a valid repo or git remote: ") + error.what());
    }
    chosen = find([&](const KnownRemote& each) { return each.repository.host == which.host && lowered(each.repository.path()) == lowered(which.path()); });
    if (!chosen) throw std::runtime_error(shown(session, which) + " does not correspond to any git remotes");
  }
  // One that is gone, or that may not be read, is no default.
  fetch(session, chosen->repository);
  forget(default_remote(session.git));
  write({"--add", default_remote_key(chosen->name), "base"});
  say(session, "Set " + shown(session, chosen->repository) + " as the default repository for the current directory");
  return 0;
}

}  // namespace

Command repo_command(Forge& forge, Configuration& configuration, const dannan::config::Environment& environment, Terminal& terminal, Runner& git,
                     const dannan::contract::WallClock& wall, const std::string& self) {
  constexpr auto toggle = Flag::Kind::toggle, value = Flag::Kind::value;
  const Session session{forge, configuration, environment, terminal, git, wall, self};
  const auto with_json = [](std::vector<Flag> flags) {
    for (auto& each : json_flags(true)) flags.push_back(std::move(each));
    return flags;
  };

  Command out;
  out.name = "repo";
  out.summary = "Manage repositories";
  out.description = "Work with repositories. One is given as \"OWNER/REPO\", \"HOST/OWNER/REPO\" or by its URL.";
  out.examples = "$ ilm repo create\n$ ilm repo clone ada/engine\n$ ilm repo view ada/engine";

  Command lists;
  lists.name = "list";
  lists.aliases = {"ls"};
  lists.summary = "List repositories owned by a user or organization";
  lists.description = "List the repositories of a user or organization, or your own, by name. Only those you may read are listed.";
  lists.operands = "[<owner>]";
  lists.most = 1;
  lists.flags = with_json({{"limit", 'L', Flag::Kind::value, "int", "Maximum number of repositories to list (default 30)"},
                           {"visibility", 0, Flag::Kind::value, "string", "Filter by repository visibility: {public|private}"},
                           {"public", 0, Flag::Kind::toggle, "", "Show only public repositories"},
                           {"private", 0, Flag::Kind::toggle, "", "Show only private repositories"}});
  lists.json_fields = repo_fields();
  lists.run = [session](const Arguments& arguments) { return list(session, arguments); };
  out.commands.push_back(std::move(lists));

  Command views;
  views.name = "view";
  views.summary = "View a repository";
  views.description = "Display the description and the README of a repository. With no argument, the repository of the current directory is displayed.";
  views.operands = "[<repository>]";
  views.most = 1;
  views.flags = with_json({{"branch", 'b', value, "string", "View the README of a specific branch of the repository"}});
  views.json_fields = repo_fields();
  views.run = [session](const Arguments& arguments) { return view(session, arguments); };
  out.commands.push_back(std::move(views));

  Command creates;
  creates.name = "create";
  creates.aliases = {"new"};
  creates.summary = "Create a new repository";
  creates.description =
      "Create a new repository on the forge.\n\n"
      "With no arguments it asks for what it needs. Otherwise give the name and one of `--public` or `--private`; a name with no owner is yours. Pass "
      "`--clone` to have it here.\n\n"
      "To make one from an existing local repository, give its directory with `--source`. Its name, object format and current branch are then the new "
      "repository's. `--push` pushes its commits, or every ref of a bare one.";
  creates.operands = "[<name>]";
  creates.most = 1;
  creates.flags = create_flags();
  creates.examples =
      "$ ilm repo create my-project --public --clone\n$ ilm repo create my-org/my-project --private\n$ ilm repo create my-project --private --source=. "
      "--remote=upstream --push";
  creates.run = [session](const Arguments& arguments) { return create(session, arguments); };
  out.commands.push_back(std::move(creates));

  Command edits;
  edits.name = "edit";
  edits.summary = "Edit repository settings";
  edits.description =
      "Edit a repository's settings. With no argument, the repository of the current directory is edited. A change of visibility changes who may read it, so "
      "it "
      "must be accepted with `--accept-visibility-change-consequences`.";
  edits.operands = "[<repository>]";
  edits.most = 1;
  edits.flags = {{"accept-visibility-change-consequences", 0, toggle, "", "Accept the consequences of changing the repository visibility"},
                 {"default-branch", 0, value, "name", "Set the default branch name for the repository"},
                 {"description", 'd', value, "string", "Description of the repository"},
                 {"visibility", 0, value, "string", "Change the visibility of the repository to {public|private}"}};
  edits.run = [session](const Arguments& arguments) { return edit(session, arguments); };
  out.commands.push_back(std::move(edits));

  const Flag yes{"yes", 'y', toggle, "", "Skip the confirmation prompt"};
  const Flag confirmed{"confirm", 0, toggle, "", "Deprecated: use `--yes` instead"};

  Command renames;
  renames.name = "rename";
  renames.summary = "Rename a repository";
  renames.description =
      "Rename a repository: the current directory's, unless another is named with `--repo`. The remote of the current directory that had the old name is given "
      "the "
      "new one.";
  renames.operands = "[<new-name>]";
  renames.most = 1;
  renames.flags = {{"repo", 'R', value, "[HOST/]OWNER/REPO", "Select another repository"}, yes, confirmed};
  renames.run = [session](const Arguments& arguments) { return rename(session, arguments); };
  out.commands.push_back(std::move(renames));

  Command deletes;
  deletes.name = "delete";
  deletes.summary = "Delete a repository";
  deletes.description =
      "Delete a repository. With no argument, the repository of the current directory is deleted, once its name has been typed. The token needs the scope to "
      "administer it.";
  deletes.operands = "[<repository>]";
  deletes.most = 1;
  deletes.flags = {yes, confirmed};
  deletes.run = [session](const Arguments& arguments) { return remove(session, arguments); };
  out.commands.push_back(std::move(deletes));

  Command clones;
  clones.name = "clone";
  clones.summary = "Clone a repository locally";
  clones.description =
      "Clone a repository. A name with no owner is yours. Pass `git clone` flags after `--`. git signs in as ilm does, whether or not `ilm auth setup-git` was "
      "run.";
  clones.operands = "<repository> [<directory>] [-- <gitflags>...]";
  clones.most = std::numeric_limits<size_t>::max();
  clones.examples = "$ ilm repo clone ada/engine\n$ ilm repo clone ada/engine workspace/engine -- --depth=1";
  clones.run = [session](const Arguments& arguments) { return clone(session, arguments); };
  out.commands.push_back(std::move(clones));

  Command defaults;
  defaults.name = "set-default";
  defaults.summary = "Configure default repository for this directory";
  defaults.description =
      "Choose which of the current directory's remotes the commands mean when they are given no repository. It is kept in the local repository's git "
      "configuration.";
  defaults.operands = "[<repository>]";
  defaults.most = 1;
  defaults.flags = {{"unset", 'u', toggle, "", "Unset the current default repository"}, {"view", 'v', toggle, "", "View the current default repository"}};
  defaults.run = [session](const Arguments& arguments) { return set_default(session, arguments); };
  out.commands.push_back(std::move(defaults));
  return out;
}

}  // namespace ilmarinen::cli
