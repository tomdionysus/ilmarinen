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
#include "ilmarinen/cli/ports.h"

namespace ilmarinen::cli {

// --jq: a filter in jq's language, written by hand, as gojq v0.12.20, the jq
// gh runs, has it (TODO/2026-12-22-jq.md). It has paths, iteration, slices,
// `..`, pipes, commas, `?`, `try`, `if`, `//`, and, or, comparison,
// arithmetic, strings with `\( )`, arrays, objects, the `@` formats,
// definitions with filter and `$` parameters, `reduce`, `foreach`, `label`
// and `break`, patterns that take a value apart, with `?//` alternatives,
// `path(f)` and every assignment operator, and the functions that
// jq_functions names. Modules, `input` and `inputs` are refused by name when
// the filter is read, before a request is made, as gh gives a filter no library
// and one input. Where gh leaves `debug`, `stderr` and `halt_error` nowhere to
// write, they do as gojq's own command does.
//
// gojq bounds a filter by nothing but its stack, which grows. Here the user
// sets the bounds (JqLimits), the stack is made to suit them, and what a filter
// has used of it is measured as it is read and as it runs, so that one going
// past is refused, by the settings' names, before the stack ends.

// What is wrong with a filter, or went wrong in one as it ran; `value` is what
// `catch` is given.
class JqError : public std::runtime_error {
 public:
  JqError(const std::string& what, dannan::json::value carried) : std::runtime_error(what), value(std::move(carried)) {}
  explicit JqError(const std::string& what) : JqError(what, dannan::json::value(what)) {}
  dannan::json::value value;
};

// `halt` or `halt_error` on its way out: the program ends with this status, and
// nothing more is said. Not an error, so nothing that catches one stops it.
struct JqHalted {
  int status;
};

// A filter read once and run on any number of values. Immutable; thread-safe.
class Jq {
 public:
  // Throws JqError, with the place in the filter, for one it cannot run.
  // `stack`, which must outlive it, is what it is read and run on, so what
  // `run` is given is called on another thread than the caller's, which waits.
  Jq(std::string_view filter, const JqLimits& limits, DeepStack& stack);
  ~Jq();
  Jq(Jq&&) noexcept;
  Jq& operator=(Jq&&) noexcept;

  // Each result, in order, its dates and its environment read by `surroundings`,
  // which outlive the call. `complain` is given what the filter writes to the
  // error stream (`debug`, `stderr`, `halt_error`) as it writes it. Throws
  // JqError where the filter fails and JqHalted where it halts, after the
  // results before it.
  void run(const dannan::json::value& input, const Surroundings& surroundings, const std::function<void(std::string_view)>& complain,
           const std::function<void(const dannan::json::value&)>& each) const;

  struct Node;

 private:
  JqLimits _limits;
  DeepStack* _stack;
  std::unique_ptr<const Node> _root;
};

// A result as gh prints one, its newline included: a string as it is, null as
// nothing, anything else as JSON with its keys in order, laid out when `lay_out`.
std::string jq_line(const dannan::json::value& result, bool lay_out);

// The functions a filter may call, as name/arity, in order.
std::string jq_functions();

}  // namespace ilmarinen::cli
