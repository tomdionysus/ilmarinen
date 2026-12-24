//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// Times as the API writes and reads them: RFC 3339 in UTC, to the second.
// They stand alone, apart from the model, so that the command line, which
// reads the same times, links them without the store the model reaches.

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace ilmarinen::api {

// A time as RFC 3339 in UTC to the second; nanoseconds past it are dropped.
std::string rfc3339(int64_t ns);
// "YYYY-MM-DDTHH:MM:SSZ", a real date and time from 1970 to
// 2262-04-11T23:47:16Z (the last second int64 nanoseconds hold), as nanoseconds
// since the Unix epoch; nothing for any other text.
std::optional<int64_t> parse_rfc3339(std::string_view text);

}  // namespace ilmarinen::api
