//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/cli/listing.h"

#include <algorithm>
#include <charconv>
#include <cstdint>
#include <stdexcept>

#include "ilmarinen/api/model.h"

namespace ilmarinen::cli {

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

Listing listing(Forge& forge, const std::string& host, const std::string& path, size_t limit, const std::string& what,
                const std::function<bool(const dannan::json::value&)>& wanted) {
  Listing out;
  Forge::Ask ask;
  ask.host = host;
  ask.path = path + "?per_page=" + std::to_string(wanted ? api::page_max : std::min(limit, api::page_max));
  while (true) {
    const auto answer = forge.succeed(ask);
    const auto read = dannan::json::parse(answer.body);
    if (!read || !read->is_array()) throw std::runtime_error(host + " answered with something that is not " + what);
    for (const auto& each : read->as_array()) {
      if (wanted && !wanted(each)) continue;
      if (out.items.size() == limit) {
        out.more = true;
        return out;
      }
      out.items.push_back(each);
    }
    const auto next = next_page(answer);
    if (!next) return out;
    if (out.items.size() == limit) {
      // With a filter, what follows may hold none that match.
      out.more = true;
      return out;
    }
    ask.path = *next;
  }
}

}  // namespace ilmarinen::cli
