//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/cli/api.h"

#include <algorithm>
#include <charconv>
#include <cstdint>
#include <limits>
#include <map>
#include <optional>
#include <utility>
#include <vector>

#include "ilmarinen/cli/fields.h"
#include "ilmarinen/cli/jq.h"
#include "ilmarinen/cli/printing.h"
#include "ilmarinen/cli/template.h"

namespace ilmarinen::cli {
namespace {

using boost::beast::http::field;
using dannan::http::ClientResponse;
using dannan::http::Verb;

// What a user gives is the user's own to bound.
constexpr size_t unbounded = std::numeric_limits<size_t>::max();

constexpr const char* escapes_refused = "the response contains terminal escape sequences; pass --allow-escape-sequences to output it anyway";

bool is_space(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }

std::string trimmed(const std::string& text) {
  const auto begin = std::find_if_not(text.begin(), text.end(), is_space);
  const auto end = std::find_if_not(text.rbegin(), std::make_reverse_iterator(begin), is_space).base();
  return std::string(begin, end);
}

std::string open_file(Files& files, Terminal& terminal, const std::string& name) {
  if (name == "-") return terminal.read_all(unbounded);
  auto held = files.read(name, unbounded);
  if (!held) throw std::runtime_error("open " + name + ": no such file or directory");
  return std::move(*held);
}

Verb method_of(std::string text) {
  std::transform(text.begin(), text.end(), text.begin(), [](char c) { return c >= 'a' && c <= 'z' ? static_cast<char>(c - 'a' + 'A') : c; });
  const Verb out = boost::beast::http::string_to_verb(text);
  if (out == Verb::unknown) throw UsageError("not an HTTP method: \"" + text + "\"");
  return out;
}

dannan::http::Headers headers_of(const std::vector<std::string>& given) {
  dannan::http::Headers out;
  for (const auto& each : given) {
    const size_t colon = each.find(':');
    if (colon == std::string::npos) throw std::runtime_error("header \"" + each + "\" requires a value separated by ':'");
    const std::string name = trimmed(each.substr(0, colon));
    const std::string value = trimmed(each.substr(colon + 1));
    const auto is_token = [](char c) {
      return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
             std::string_view("!#$%&'*+-.^_`|~").find(c) != std::string_view::npos;
    };
    const auto is_control = [](char c) { return (static_cast<unsigned char>(c) < 0x20 && c != '\t') || c == 0x7f; };
    if (name.empty() || !std::all_of(name.begin(), name.end(), is_token) || std::any_of(value.begin(), value.end(), is_control))
      throw std::runtime_error("header \"" + name + "\" cannot be sent");
    out.insert(name, value);
  }
  return out;
}

// "90s", "10m", "1h30m", "500ms".
std::chrono::milliseconds duration_of(const std::string& text) {
  constexpr uint64_t longest = uint64_t{1000} * 3600 * 24 * 365;
  uint64_t total = 0;
  const char* at = text.data();
  const char* const end = text.data() + text.size();
  while (at != end) {
    uint64_t count = 0;
    const auto read = std::from_chars(at, end, count);
    const std::string_view rest(read.ptr, static_cast<size_t>(end - read.ptr));
    const auto [unit, length] = rest.starts_with("ms")  ? std::pair<uint64_t, int>(1, 2)
                                : rest.starts_with('s') ? std::pair<uint64_t, int>(1000, 1)
                                : rest.starts_with('m') ? std::pair<uint64_t, int>(60 * 1000, 1)
                                : rest.starts_with('h') ? std::pair<uint64_t, int>(3600 * 1000, 1)
                                                        : std::pair<uint64_t, int>(0, 0);
    if (read.ec != std::errc() || unit == 0 || count > longest / unit) {
      total = 0;
      break;
    }
    total = std::min(longest, total + count * unit);
    at = read.ptr + length;
  }
  if (total == 0) throw UsageError("invalid argument \"" + text + "\" for \"--timeout\" flag: a time is written \"90s\", \"10m\" or \"1h30m\"");
  return std::chrono::milliseconds(total);
}

bool is_json(const ClientResponse& answer) {
  const std::string type(answer.headers[field::content_type]);
  for (size_t at = type.find("json"); at != std::string::npos; at = type.find("json", at + 1)) {
    if (at > 0 && (type[at - 1] == '/' || type[at - 1] == '+') && (at + 4 == type.size() || type[at + 4] == ';')) return true;
  }
  return false;
}

// "HTTP/1.1 200 OK" and the fields by name, those given twice on one line.
std::string head_of(const ClientResponse& answer) {
  std::map<std::string, std::string> fields;
  for (const auto& each : answer.headers) {
    auto& held = fields[std::string(each.name_string())];
    held += (held.empty() ? "" : ", ") + std::string(each.value());
  }
  const auto reason = boost::beast::http::obsolete_reason(boost::beast::http::int_to_status(answer.status));
  std::string out = "HTTP/1.1 " + std::to_string(answer.status) + " " + std::string(reason) + "\n";
  for (const auto& [name, value] : fields) out += name + ": " + value + "\r\n";
  return out + "\r\n";
}

// The request as --verbose shows it: never the credential in it.
std::string shown(const dannan::http::ClientRequest& request) {
  std::string out = "> " + std::string(boost::beast::http::to_string(request.method)) + " " + request.url + "\n";
  for (const auto& each : request.headers) {
    const bool secret = each.name() == field::authorization || each.name() == field::cookie;
    out += "> " + std::string(each.name_string()) + ": " + (secret ? "(not shown)" : std::string(each.value())) + "\n";
  }
  return out + "\n" + request.body + (request.body.empty() ? "" : "\n\n");
}

// Pages that are JSON arrays, written out as one; `any` is whether an item has
// been, on this page or one before it.
std::string joined(const std::string& body, bool first, bool last, bool& any) {
  const auto begin = std::find_if_not(body.begin(), body.end(), is_space);
  if (begin == body.end() || *begin != '[') return body;
  const auto end = std::find_if_not(body.rbegin(), std::make_reverse_iterator(begin), is_space).base();
  if (end - begin < 2 || *(end - 1) != ']') return body;
  const std::string inside(begin + 1, end - 1);
  const bool empty = std::all_of(inside.begin(), inside.end(), is_space);
  std::string out = first ? "[" : "";
  if (!empty) out += (any ? "," : "") + inside;
  any = any || !empty;
  return out + (last ? "]" : "");
}

struct Api {
  Forge& forge;
  Files& files;
  Terminal& terminal;
  const Surroundings& surroundings;
  std::function<std::string(const std::string&)> placeholder;

  struct Output {
    bool include;
    bool silent;
    bool verbose;
    bool escapes;
    bool paginate;
    bool slurp;
    std::optional<Jq> filter;
    std::optional<Template> made;
  };

  // Each result as it comes, so that a failure keeps those before it.
  void filter(const ClientResponse& answer, const Output& how) const {
    const auto read = is_json(answer) ? dannan::json::parse(answer.body) : std::nullopt;
    if (!read) throw std::runtime_error("the response is not JSON, so `--jq` cannot be used on it");
    const auto allowed = [&how](std::string text) {
      if (!how.escapes && has_escapes(text)) throw std::runtime_error(escapes_refused);
      return text;
    };
    how.filter->run(
        *read, surroundings, [&](std::string_view text) { terminal.error(allowed(std::string(text))); },
        [&](const dannan::json::value& result) { terminal.out(allowed(jq_line(result, terminal.output_is_terminal()))); });
  }

  // A page through the template, whose table gathers across pages. The forge's
  // escapes are refused as a filter's are; the template's own colours are not
  // the forge's.
  void format(const ClientResponse& answer, const Output& how, TemplateRun& run) const {
    const auto read = is_json(answer) ? dannan::json::parse(answer.body) : std::nullopt;
    if (!read) throw std::runtime_error("the response is not JSON, so `--template` cannot be used on it");
    if (!how.escapes && escapes_shown(*read) != *read) throw std::runtime_error(escapes_refused);
    run.page(*read);
  }

  // Prints one answer; false when it is a failure. `any` is joined's.
  bool print(const ClientResponse& answer, const Output& how, bool first, bool last, bool& any, TemplateRun* run) const {
    if (how.include || how.verbose) terminal.out(head_of(answer));
    if (answer.status == 204) return true;
    if (how.filter && answer.status <= 299) {
      filter(answer, how);
      return true;
    }
    if (run && answer.status <= 299) {
      format(answer, how, *run);
      return true;
    }
    const bool json = is_json(answer);
    if (!how.silent) {
      if (!how.escapes && has_escapes(answer.body)) throw std::runtime_error(escapes_refused);
      if (!how.escapes && terminal.output_is_terminal() && is_binary(answer.body))
        throw std::runtime_error("the response is binary; redirect or pipe stdout to save it, or pass --allow-escape-sequences to output it anyway");
      if (how.slurp && !how.verbose) terminal.out(first ? "[" : ",");
      if (json && terminal.output_is_terminal())
        terminal.out(indented(answer.body));
      else if (json && how.paginate && !how.slurp && !how.include && !how.verbose && answer.status <= 299)
        terminal.out(joined(answer.body, first, last, any));
      else
        terminal.out(answer.body);
      if (how.slurp && !how.verbose && (last || answer.status > 299)) terminal.out("]");
    }
    if (answer.status <= 299) return true;
    const std::string said = json ? error_message(answer) : "";
    const std::string status = "HTTP " + std::to_string(answer.status);
    terminal.error("ilm: " + (said.empty() ? status : said + " (" + status + ")") + "\n");
    return false;
  }

  int run(const Arguments& given) const {
    const bool paginate = given.on("paginate");
    const auto input = given.value("input");
    const Verb asked = method_of(given.value("method").value_or("GET"));
    if (paginate && asked != Verb::get) throw UsageError("the `--paginate` option is not supported for non-GET requests");
    if (paginate && input) throw UsageError("the `--paginate` option is not supported with `--input`");
    const auto query = given.value("jq").value_or("");
    const auto formed = given.value("template").value_or("");
    if (given.on("slurp") && (!query.empty() || !formed.empty())) throw UsageError("the `--slurp` option is not supported with `--jq` or `--template`");
    if (given.on("slurp") && !paginate) throw UsageError("`--paginate` required when passing `--slurp`");
    if (int{given.on("silent")} + int{given.on("verbose")} + int{!query.empty()} + int{!formed.empty()} > 1)
      throw UsageError("only one of `--template`, `--jq`, `--silent`, or `--verbose` may be used");

    const Output how{given.on("include"),
                     given.on("silent"),
                     given.on("verbose"),
                     given.on("allow-escape-sequences"),
                     paginate,
                     given.on("slurp"),
                     query.empty() ? std::nullopt : std::optional<Jq>(Jq(query, surroundings.jq_limits(), surroundings.stack)),
                     formed.empty() ? std::nullopt : std::optional<Template>(Template(formed))};

    Forge::Ask ask;
    if (const auto limit = given.value("timeout")) ask.deadline = duration_of(*limit);
    const auto fill = [this](const std::string& text) { return fill_placeholders(text, placeholder); };
    auto fields =
        read_fields(given.list("raw-field"), given.list("field"), {[this](const std::string& name) { return open_file(files, terminal, name); }, fill});
    try {
      ask.path = fill(given.positional().at(0));
    } catch (const SignInNeeded&) {
      throw;
    } catch (const std::runtime_error& error) {
      throw std::runtime_error(std::string("unable to expand placeholder in path: ") + error.what());
    }
    ask.headers = headers_of(given.list("header"));
    const bool in_body = !fields.empty() || input;
    ask.method = !given.given("method") && in_body ? Verb::post : asked;
    if (input) {
      ask.path = with_query(ask.path, fields);
      ask.body = open_file(files, terminal, *input);
    } else if (ask.method == Verb::get) {
      if (paginate && !fields.contains("per_page") && !names_per_page(ask.path)) fields["per_page"] = 100;
      ask.path = with_query(ask.path, fields);
    } else if (!fields.empty()) {
      ask.body = json_text(fields);
    }
    if (!ask.path.starts_with("https://") && !ask.path.starts_with("http://")) ask.host = forge.host(given.value("hostname"));

    // go-gh's: its table is always in columns, 80 wide off a terminal, and
    // drawn after the last page where the template did not draw it.
    std::optional<TemplateRun> run;
    if (how.made)
      run.emplace(*how.made, surroundings.wall, terminal.width().value_or(80), terminal.colour(), [this](std::string_view text) { terminal.out(text); });
    bool any = false;
    for (bool first = true;; first = false) {
      auto request = forge.request(ask);
      if (how.verbose) terminal.out(shown(request));
      const auto answer = forge.send(std::move(request), ask.deadline);
      const auto next = paginate && answer.status <= 299 ? next_page(answer) : std::nullopt;
      if (!print(answer, how, first, !next, any, run ? &*run : nullptr)) return 1;
      if (!next) {
        if (run) run->finish();
        return 0;
      }
      if (how.include) terminal.out("\n");
      ask.path = *next;
      ask.body.clear();
    }
  }

  static bool names_per_page(const std::string& path) {
    const size_t query = path.find('?');
    return query != std::string::npos && (path.find("?per_page=", query) != std::string::npos || path.find("&per_page=", query) != std::string::npos);
  }
};

}  // namespace

Command api_command(Forge& forge, Files& files, Terminal& terminal, const Surroundings& surroundings,
                    std::function<std::string(const std::string& name)> placeholder) {
  using enum Flag::Kind;
  Command out;
  out.name = "api";
  out.summary = "Make an authenticated request of the forge's API";
  out.description =
      "Makes an authenticated HTTP request of the forge's REST API and prints the response.\n\n"
      "The endpoint is a path of the API, such as `repos/{owner}/{repo}`, or a full URL of it.\n"
      "`{owner}`, `{repo}` and `{branch}` in it are those of the repository in the current\n"
      "directory, or of the one ILM_REPO names.\n\n"
      "The method is GET, or POST when parameters are given. `--raw-field` adds a string;\n"
      "`--field` one that is a number, true, false or null when it reads as one, a file's\n"
      "contents after `@`, or has its placeholders filled in. `key[sub]=value` nests and\n"
      "`key[]=value` adds to an array. With `--method GET` they go to the query.\n\n"
      "With `--paginate` every page of a list is asked for, and arrays are joined into one.";
  out.operands = "<endpoint>";
  out.least = out.most = 1;
  out.flags = {
      {"hostname", 0, value, "string", "The forge's host for the request"},
      {"method", 'X', value, "string", "The HTTP method for the request (default \"GET\")"},
      {"field", 'F', list, "key=value", "Add a typed parameter in key=value format (\"@<path>\" or \"@-\" reads the value from a file or stdin)"},
      {"raw-field", 'f', list, "key=value", "Add a string parameter in key=value format"},
      {"header", 'H', list, "key:value", "Add a HTTP request header in key:value format"},
      {"include", 'i', toggle, "", "Include HTTP response status line and headers in the output"},
      {"slurp", 0, toggle, "", "Use with \"--paginate\" to return an array of all pages"},
      {"paginate", 0, toggle, "", "Make additional HTTP requests to fetch all pages of results"},
      {"input", 0, value, "file", "The file to use as body for the HTTP request (\"-\" reads standard input)"},
      {"jq", 'q', value, "string", "Query to select values from the response using jq syntax"},
      {"template", 't', value, "string", "Format JSON output using a Go template; see \"ilm help formatting\""},
      {"silent", 0, toggle, "", "Do not print the response body"},
      {"verbose", 0, toggle, "", "Include the full HTTP request and response in the output"},
      {"timeout", 0, value, "duration", "How long to wait for each answer, e.g. \"90s\", \"1h\" (default \"10m\")"},
      {"allow-escape-sequences", 0, toggle, "", "Allow printing terminal escape sequences"},
  };
  out.examples =
      "$ ilm api repos/{owner}/{repo}\n"
      "$ ilm api users --paginate --jq '.[].name'\n"
      "$ ilm api repos -f name=engine -F private=true\n"
      "$ ilm api -X PATCH repos/{owner}/{repo} -f default_branch=main";
  out.pages = [](const Arguments& given) { return !given.on("silent"); };
  out.run = [api = Api{forge, files, terminal, surroundings, std::move(placeholder)}](const Arguments& given) { return api.run(given); };
  return out;
}

}  // namespace ilmarinen::cli
