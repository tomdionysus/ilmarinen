//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// A `--template`, and after a NUL the JSON it is run on (cli/template.h). Any
// template is read, or refused with a TemplateError and nothing else. One that
// is short, and calls no template that could call itself without end, is run as
// well, to its table: it prints, or fails with a TemplateError.

#include <algorithm>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

#include "dannan/fuzz/fuzz.h"
#include "dannan/json/json.h"
#include "ilmarinen/cli/template.h"
#include "ilmarinen/test/cli_fakes.h"

namespace {

using namespace ilmarinen;

// What is before the first NUL, and what is after it.
std::pair<std::string_view, std::string_view> halves(std::span<const uint8_t> data) {
  const std::string_view text(reinterpret_cast<const char*>(data.data()), data.size());
  const auto end = std::min(text.find('\0'), text.size());
  return {text.substr(0, end), end < text.size() ? text.substr(end + 1) : std::string_view()};
}

std::vector<uint8_t> of(std::string_view first, std::string_view second) {
  std::vector<uint8_t> out(first.begin(), first.end());
  out.push_back(0);
  out.insert(out.end(), second.begin(), second.end());
  return out;
}

void check(std::span<const uint8_t> data) {
  constexpr size_t longest_run = 256;
  const auto [text, input] = halves(data);
  const cli::testing::FakeWall wall;
  try {
    const cli::Template made(text);
    if (text.size() > longest_run || text.find("define") != std::string_view::npos || text.find("block") != std::string_view::npos) return;
    const auto given = dannan::json::parse(input);
    if (!given) return;
    cli::TemplateRun run(made, wall, 80, true, [](std::string_view) {});
    run.page(*given);
    run.finish();
  } catch (const cli::TemplateError&) {
  }
}

const dannan::fuzz::Registration registration("template", check, [] {
  return std::vector<std::vector<uint8_t>>{
      of("{{range .}}{{.name}}\t{{.id}}\n{{end}}", R"([{"name":"a","id":1},{"name":"b","id":2.5}])"),
      of("{{range $i, $e := .}}{{if $i}}, {{end}}{{$e | printf \"%05.2f\"}}{{else}}none{{end}}", "[1,2,3]"),
      of("{{range .}}{{tablerow .a (timeago .t)}}{{end}}{{tablerender}}", R"([{"a":"x","t":"2026-12-15T12:00:00Z"}])"),
      of("{{with .a}}{{index . 0 | autocolor \"green\"}}{{end}}{{- /* c */ -}}", R"({"a":["x"]})"),
      of("{{pluck \"name\" . | join \",\" | truncate 5}}", R"([{"name":"one"},{"name":"two"}])"),
      of("{{define \"t\"}}[{{.}}]{{end}}{{template \"t\" .}}", "1"),
  };
});

}  // namespace
