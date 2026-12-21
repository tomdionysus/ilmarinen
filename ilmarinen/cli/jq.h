//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

#include <functional>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>

#include "dannan/json/json.h"

namespace ilmarinen::cli {

// --jq: a filter in jq's language, written by hand and a part of it. It has
// paths, iteration, slices, `..`, pipes, commas, `?`, `try`, `as $name`, `if`,
// `//`, and, or, comparison, arithmetic, strings with `\( )`, arrays, objects,
// the `@` formats and the functions that jq_functions names. Anything else in
// jq (definitions, reduce, assignment, regular expressions, dates) is refused
// by name when the filter is read, before a request is made.
//
// A filter is the user's own text, bounded at 64 KiB and 256 levels.

// What is wrong with a filter, or went wrong in one as it ran; `value` is what
// `catch` is given.
class JqError : public std::runtime_error {
 public:
  JqError(const std::string& what, dannan::json::value carried) : std::runtime_error(what), value(std::move(carried)) {}
  explicit JqError(const std::string& what) : JqError(what, dannan::json::value(what)) {}
  dannan::json::value value;
};

// A filter read once and run on any number of values. Immutable; thread-safe.
class Jq {
 public:
  // Throws JqError, with the place in the filter, for one it cannot run.
  explicit Jq(std::string_view filter);
  ~Jq();
  Jq(Jq&&) noexcept;
  Jq& operator=(Jq&&) noexcept;

  // Each result, in order. Throws JqError where the filter fails, after the
  // results before it.
  void run(const dannan::json::value& input, const std::function<void(const dannan::json::value&)>& each) const;

  struct Node;

 private:
  std::unique_ptr<const Node> _root;
};

// A result as gh prints one, its newline included: a string as it is, null as
// nothing, anything else as JSON with its keys in order, laid out when `lay_out`.
std::string jq_line(const dannan::json::value& result, bool lay_out);

// The functions a filter may call, as name/arity, in order.
std::string jq_functions();

}  // namespace ilmarinen::cli
