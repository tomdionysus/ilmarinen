//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

#include <functional>
#include <string>
#include <string_view>
#include <vector>

#include "dannan/json/json.h"

namespace ilmarinen::cli {

// The parameters `ilm api` takes with -f and -F, in `gh`'s grammar:
// "key=value", "key[sub]=value", "key[]=value" for an item of an array, and
// "key[]" for an empty one. Pure but for the two functions given; thread-safe
// for distinct values.

// What a typed field's value may stand for.
struct FieldSources {
  // What a file holds; "-" is standard input.
  std::function<std::string(const std::string& name)> file;
  // The text with its placeholders ({owner}, {repo}, {branch}) filled in.
  std::function<std::string(const std::string& text)> fill;
};

// The raw fields are strings. A typed one is a number, true, false, null, a
// file's contents after "@", or else a string with placeholders. Throws
// std::runtime_error in `gh`'s words for a field that cannot be read or that
// contradicts one before it.
dannan::json::object read_fields(const std::vector<std::string>& raw, const std::vector<std::string>& typed, const FieldSources& sources);

// The path with the fields added to its query, by name.
std::string with_query(const std::string& path, const dannan::json::object& fields);

// The text with each {owner}, {repo} and {branch}, or :owner, :repo and
// :branch, replaced by what `value` answers for the name. Another {word} is
// left as it is.
std::string fill_placeholders(const std::string& text, const std::function<std::string(const std::string& name)>& value);

}  // namespace ilmarinen::cli
