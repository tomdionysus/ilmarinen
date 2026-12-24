//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

#include <string>
#include <string_view>

#include "dannan/json/json.h"

namespace ilmarinen::cli {

// How a command's answers are written out. Pure; thread-safe.

// A value's JSON text, compact.
std::string json_text(const dannan::json::value& value);

// JSON text laid out for a person, two spaces a level and a newline at its
// end. Its numbers and strings are kept byte for byte; text that is not JSON
// is laid out no worse than it came.
std::string indented(std::string_view json);

// Whether text would do more to a terminal than be read: it holds an escape
// character.
bool has_escapes(std::string_view text);
// The value with each escape character in its strings and keys shown as "^[",
// for what the forge holds is other people's text. Its depth is the parser's.
dannan::json::value escapes_shown(const dannan::json::value& value);
// Whether bytes are no text at all.
bool is_binary(std::string_view bytes);

}  // namespace ilmarinen::cli
