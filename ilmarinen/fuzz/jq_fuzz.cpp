//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// A `--jq` filter, and after a NUL the JSON it is run on (cli/jq.h). Any
// filter is read, or refused with a JqError and nothing else. One that is
// short, and names nothing that can go on without end, is run as well: it gives
// results, fails with a JqError or halts, and an array or an object it gives
// prints as JSON that can be read.

#include <algorithm>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "dannan/fuzz/fuzz.h"
#include "dannan/json/json.h"
#include "ilmarinen/cli/jq.h"
#include "ilmarinen/test/cli_fakes.h"

namespace {

using namespace ilmarinen;

// jq's language can loop for ever or double its results at each step, as jq
// itself would, so length and these names keep a run short.
bool ends_soon(std::string_view filter) {
  constexpr size_t longest_run = 48;
  constexpr std::string_view endless[] = {"def", "range", "repeat", "while", "until", "recurse", "combinations", "walk"};
  return filter.size() <= longest_run &&
         std::none_of(std::begin(endless), std::end(endless), [&](std::string_view name) { return filter.find(name) != std::string_view::npos; });
}

// A result is no deeper than the reader below reads back.
cli::JqLimits limits() {
  auto out = cli::testing::few_jq_limits();
  out.value_depth = 32;
  return out;
}

void check(std::span<const uint8_t> data) {
  const std::string_view text(reinterpret_cast<const char*>(data.data()), data.size());
  const auto end = std::min(text.find('\0'), text.size());
  const auto filter = text.substr(0, end);
  cli::testing::FakeWall wall;
  cli::testing::FakeZone zone;
  cli::testing::FakeVariables variables;
  cli::testing::FakeStack stack;
  const cli::Surroundings surroundings{wall, zone, variables, stack, limits};
  try {
    const cli::Jq jq(filter, surroundings.jq_limits(), stack);
    if (!ends_soon(filter)) return;
    const auto given = dannan::json::parse(end < text.size() ? text.substr(end + 1) : std::string_view("null"));
    if (!given) return;
    jq.run(
        *given, surroundings, [](std::string_view) {},
        [](const dannan::json::value& result) {
          const auto line = cli::jq_line(result, false);
          if ((result.is_array() || result.is_object()) && !dannan::json::parse(line)) throw std::logic_error("a result that does not read back");
        });
  } catch (const cli::JqError&) {
  } catch (const cli::JqHalted&) {
  }
}

const dannan::fuzz::Registration registration("jq", check, [] {
  const auto of = [](std::string_view filter, std::string_view input) {
    std::vector<uint8_t> out(filter.begin(), filter.end());
    out.push_back(0);
    out.insert(out.end(), input.begin(), input.end());
    return out;
  };
  return std::vector<std::vector<uint8_t>>{
      of(".[] | {name, n: .id}", R"([{"name":"a","id":1},{"name":"b","id":2.5}])"),
      of("reduce .[] as [$a, $b] (0; . + $a * $b)", "[[1,2],[3,4]]"),
      of("to_entries | map(select(.value != null))", R"({"a":null,"b":[1]})"),
      of(R"jq(gsub("(?<x>[a-z]+)"; "\(.x)!") | @base64)jq", R"("one two")"),
      of(".a[1:3] |= map(. + 1) | del(.b)", R"({"a":[1,2,3,4],"b":{}})"),
      of("try error(\"x\") catch . // empty", "null"),
      of(". as {a: $x} ?// [$x] | $x", R"([true])"),
      of("strptime(\"%Y-%m-%d\") | mktime | todate", R"("2026-12-23")"),
      of("def f(g; $n): if $n > 0 then g | f(g; $n - 1) else . end; f(. * 2; 3)", "1"),
      of("label $out | foreach .[] as $i (0; . + $i; if . > 3 then ., break $out else . end)", "[1,2,3]"),
  };
});

}  // namespace
