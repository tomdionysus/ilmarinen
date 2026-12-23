//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/cli/json_output.h"

#include <algorithm>
#include <stdexcept>
#include <utility>

#include "ilmarinen/cli/command.h"
#include "ilmarinen/cli/printing.h"

namespace ilmarinen::cli {
namespace {

std::string without_escapes(const std::string& text) {
  std::string out;
  for (const char c : text) out += c == '\x1b' ? std::string("^[") : std::string(1, c);
  return out;
}

}  // namespace

std::vector<Flag> json_flags(bool shorthand) {
  return {{"json", 0, Flag::Kind::list, "fields", "Output JSON with the specified `fields`"},
          {"jq", shorthand ? 'q' : '\0', Flag::Kind::value, "expression", "Filter JSON output using a jq `expression`"},
          {"template", shorthand ? 't' : '\0', Flag::Kind::value, "string", "Format JSON output using a Go template; see \"ilm help formatting\""}};
}

JsonOutput::JsonOutput(std::vector<std::string> fields, std::optional<Jq> filter, std::optional<Template> made)
    : _fields(std::move(fields)), _filter(std::move(filter)), _template(std::move(made)) {}

std::optional<JsonOutput> JsonOutput::asked(const Arguments& arguments, const std::vector<std::string>& allowed, const Surroundings& surroundings) {
  if (!arguments.given("json")) {
    if (arguments.given("jq")) throw std::runtime_error("cannot use `--jq` without specifying `--json`");
    if (arguments.given("template")) throw std::runtime_error("cannot use `--template` without specifying `--json`");
    return std::nullopt;
  }
  std::vector<std::string> fields;
  for (const auto& given : arguments.list("json")) {
    for (size_t at = 0; at <= given.size();) {
      const auto end = std::min(given.find(',', at), given.size());
      auto name = given.substr(at, end - at);
      if (std::find(allowed.begin(), allowed.end(), name) == allowed.end())
        throw std::runtime_error("Unknown JSON field: \"" + name + "\"\nAvailable fields:" + field_lines(allowed));
      fields.push_back(std::move(name));
      at = end + 1;
    }
  }
  // An object's members are in order of name, as gh's are, however they were asked for.
  std::sort(fields.begin(), fields.end());
  const auto filter = arguments.value("jq").value_or("");
  const auto made = arguments.value("template").value_or("");
  return JsonOutput(std::move(fields), filter.empty() ? std::nullopt : std::optional<Jq>(Jq(filter, surroundings.jq_limits(), surroundings.stack)),
                    made.empty() ? std::nullopt : std::optional<Template>(Template(made)));
}

void JsonOutput::print(const dannan::json::value& answer, Terminal& terminal, const Surroundings& surroundings) const {
  const bool lay_out = terminal.output_is_terminal();
  if (_filter) {
    _filter->run(
        answer, surroundings, [&](std::string_view text) { terminal.error(without_escapes(std::string(text))); },
        [&](const dannan::json::value& result) { terminal.out(without_escapes(jq_line(result, lay_out))); });
    return;
  }
  if (_template) {
    // go-gh's width off a terminal; its template's table is always in columns.
    TemplateRun run(*_template, surroundings.wall, terminal.width().value_or(80), terminal.colour(), [&](std::string_view text) { terminal.out(text); });
    run.page(escapes_shown(answer));
    run.finish();
    return;
  }
  const auto text = json_text(answer);
  terminal.out(lay_out ? indented(text) : text + "\n");
}

}  // namespace ilmarinen::cli
