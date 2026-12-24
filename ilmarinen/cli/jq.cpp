//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/cli/jq.h"

#include <algorithm>
#include <array>
#include <bit>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <exception>
#include <limits>
#include <map>
#include <optional>
#include <utility>
#include <vector>

#include "dannan/encoding/base.h"
#include "dannan/encoding/percent.h"
#include "ilmarinen/cli/printing.h"
#include "ilmarinen/cli/regexp.h"
#include "ilmarinen/cli/timefmt.h"

namespace ilmarinen::cli {

using dannan::json::array;
using dannan::json::kind;
using dannan::json::object;
using dannan::json::value;

struct Jq::Node {
  enum class Kind : uint8_t {
    identity,
    everything,  // ..
    literal,
    variable,
    text,     // a string with filters in it
    format,   // @name
    index,    // of, key
    slice,    // of, from or none, to or none
    iterate,  // of
    collect,  // [filter] or []
    build,    // {key: value}: key, value, key, value
    negate,
    pipe,
    comma,
    otherwise,  // //
    both,
    either,
    compare,
    arithmetic,
    assign,   // path, value; name: the operator
    attempt,  // body, catch or none
    choose,   // condition, then, else or none
    bind,     // source, patterns, body
    call,     // a function of jq's own
    invoke,   // a definition or a parameter, by name/arity
    define,   // body, then what follows; parts: each parameter's function, then its variable or nothing
    label,    // body
    breaking,
    reduce,            // source, patterns, start, update
    foreach,           // source, patterns, start, update, extract or none
    patterns,          // each alternative; parts: every variable, when there are several
    pattern_variable,  // $name
    pattern_array,     // each element's pattern
    pattern_object,    // key, variable or none, pattern or none, and so on
  };
  Kind kind = Kind::identity;
  std::string name;  // the operator, function, variable or format
  value held;
  std::vector<std::string> parts;  // what stands between a text's filters
  std::vector<std::unique_ptr<const Node>> kids;
  size_t depth = 1;

  Node() = default;
  Node(const Node&) = delete;
  Node& operator=(const Node&) = delete;
  // One after another, never one inside another: a filter is freed on
  // whichever stack its owner has. No Node is made const, only held so.
  ~Node() {
    auto waiting = std::move(kids);
    while (!waiting.empty()) {
      const auto last = std::move(waiting.back());
      waiting.pop_back();
      if (!last) continue;
      for (auto& kid : const_cast<Node&>(*last).kids) waiting.push_back(std::move(kid));
    }
  }
};

namespace {

using Node = Jq::Node;
using NodePtr = std::unique_ptr<const Node>;
using Kind = Node::Kind;

std::string see(const char* setting) { return std::string(" (see ") + setting + " in `ilm config`)"; }

// The stack a filter is given: this for each level it may nest and each call
// it may make, over what is kept back for work that goes no deeper with it:
// some whatever it is, and this for each level of a value, as copying,
// comparing, printing and freeing one recurse with its nesting.
constexpr size_t level_bytes = size_t{8} << 10;
constexpr size_t call_bytes = size_t{32} << 10;
constexpr size_t value_level_bytes = size_t{2} << 10;
constexpr size_t kept_bytes = size_t{8} << 20;

struct StackSize {
  size_t usable = 0;  // by the filter's own nesting and calls
  size_t whole = 0;
};

StackSize stack_for(const JqLimits& limits) {
  size_t levels = 0;
  size_t calls = 0;
  size_t values = 0;
  StackSize out;
  if (__builtin_mul_overflow(limits.depth, level_bytes, &levels) || __builtin_mul_overflow(limits.calls, call_bytes, &calls) ||
      __builtin_mul_overflow(limits.value_depth, value_level_bytes, &values) || __builtin_add_overflow(levels, calls, &out.usable) ||
      __builtin_add_overflow(out.usable, kept_bytes, &out.usable) || __builtin_add_overflow(out.usable, values, &out.whole) ||
      __builtin_add_overflow(out.whole, kept_bytes, &out.whole))
    throw JqError("jq.max_depth, jq.max_calls and jq.max_value_depth ask for more stack than there can be (see `ilm config`)");
  return out;
}

// How much of its stack a filter has used, from where this was made.
class Used {
 public:
  explicit Used(size_t most) : _from(here()), _most(most) {}
  void check() const {
    const uintptr_t at = here();
    if ((at < _from ? _from - at : at - _from) > _most)
      throw JqError("the filter goes deeper than the stack that jq.max_depth and jq.max_calls give it (see `ilm config`)");
  }

 private:
  [[gnu::always_inline]] static uintptr_t here() { return reinterpret_cast<uintptr_t>(__builtin_frame_address(0)); }
  uintptr_t _from;
  size_t _most;
};

// --- Values ---

const char* type_of(const value& v) {
  switch (v.kind()) {
    case kind::null:
      return "null";
    case kind::bool_:
      return "boolean";
    case kind::int64:
    case kind::uint64:
    case kind::double_:
      return "number";
    case kind::string:
      return "string";
    case kind::array:
      return "array";
    case kind::object:
      return "object";
  }
  return "null";
}

bool truthy(const value& v) { return !v.is_null() && !(v.is_bool() && !v.get_bool()); }

double as_double(const value& v) {
  if (v.is_int64()) return static_cast<double>(v.get_int64());
  if (v.is_uint64()) return static_cast<double>(v.get_uint64());
  return v.get_double();
}

// A whole number is held as one wherever it fits.
value number(double d) {
  constexpr double exact = 9007199254740992.0;
  if (std::trunc(d) == d && std::fabs(d) <= exact) return value(static_cast<int64_t>(d));
  return value(d);
}

std::vector<std::string_view> keys_of(const object& from) {
  std::vector<std::string_view> out;
  out.reserve(from.size());
  for (const auto& each : from) out.emplace_back(each.key());
  std::sort(out.begin(), out.end());
  return out;
}

// The width of the character at `at`: a byte that begins none is one, as Go
// reads it.
size_t width_at(std::string_view text, size_t at) { return std::max<size_t>(dannan::encoding::utf8_length(text, at), 1); }

// A string's JSON as gojq writes it: DEL escaped, and U+FFFD for each byte
// that begins no character (@base64d makes such text).
void write(std::string& out, std::string_view text) {
  out += '"';
  size_t from = 0;
  const auto written = [&](size_t to) {
    const auto json = json_text(value(text.substr(from, to - from)));
    out.append(json, 1, json.size() - 2);
  };
  for (size_t at = 0; at < text.size();) {
    const size_t width = dannan::encoding::utf8_length(text, at);
    if (width == 0 || text[at] == '\x7f') {
      written(at);
      out += width == 0 ? "\\ufffd" : "\\u007f";
      from = at + 1;
    }
    at += std::max<size_t>(width, 1);
  }
  written(text.size());
  out += '"';
}

void write(std::string& out, const value& v) {
  if (v.is_double()) {
    const double d = v.get_double();
    if (!std::isfinite(d)) {
      out += std::isnan(d) ? "null" : d > 0 ? "1.7976931348623157e+308" : "-1.7976931348623157e+308";
      return;
    }
    char held[400];
    const double size = std::fabs(d);
    const auto form = size != 0 && (size < 1e-6 || size >= 1e21) ? std::chars_format::scientific : std::chars_format::fixed;
    const auto end = std::to_chars(held, held + sizeof held, d, form).ptr;
    out.append(held, end);
  } else if (v.is_array()) {
    out += '[';
    bool first = true;
    for (const auto& each : v.get_array()) {
      if (!std::exchange(first, false)) out += ',';
      write(out, each);
    }
    out += ']';
  } else if (v.is_object()) {
    out += '{';
    bool first = true;
    for (const auto key : keys_of(v.get_object())) {
      if (!std::exchange(first, false)) out += ',';
      write(out, key);
      out += ':';
      write(out, v.get_object().at(key));
    }
    out += '}';
  } else if (v.is_string()) {
    write(out, std::string_view(v.get_string().data(), v.get_string().size()));
  } else {
    out += json_text(v);
  }
}

std::string text_of(const value& v) {
  std::string out;
  write(out, v);
  return out;
}

std::string_view view(const value& v) { return {v.get_string().data(), v.get_string().size()}; }

std::string plain(const value& v) { return v.is_string() ? std::string(view(v)) : text_of(v); }

// gojq's Preview: a value as an error shows it, cut at 30 bytes on a whole
// character, with a tail saying what was cut.
std::string preview(const value& v) {
  std::string text = text_of(v);
  constexpr size_t most = 30;
  if (text.size() <= most) return text;
  const std::string_view tail = v.is_string() ? " ...\"" : v.is_array() ? " ...]" : v.is_object() ? " ...}" : " ...";
  size_t end = most - tail.size();
  while (end > 0 && (static_cast<unsigned char>(text[end]) & 0xC0) == 0x80) --end;
  text.resize(end);
  return text.append(tail);
}

// gojq's typeErrorPreview: a value as an error names it.
std::string named(const value& v) { return v.is_null() ? "null" : std::string(type_of(v)) + " (" + preview(v) + ")"; }

[[noreturn]] void expected(const char* what, const value& got) { throw JqError("expected " + std::string(what) + " but got: " + named(got)); }

const array& array_of(const value& v) {
  if (!v.is_array()) expected("an array", v);
  return v.get_array();
}
std::string_view string_of(const value& v) {
  if (!v.is_string()) expected("a string", v);
  return view(v);
}
double number_of(const value& v) {
  if (!v.is_number()) expected("a number", v);
  return as_double(v);
}

int rank(const value& v) {
  switch (v.kind()) {
    case kind::null:
      return 0;
    case kind::bool_:
      return v.get_bool() ? 2 : 1;
    case kind::int64:
    case kind::uint64:
    case kind::double_:
      return 3;
    case kind::string:
      return 4;
    case kind::array:
      return 5;
    case kind::object:
      return 6;
  }
  return 0;
}

template <class T>
int three_way(const T& a, const T& b) {
  return a < b ? -1 : b < a ? 1 : 0;
}

// jq's order: null, false, true, numbers, strings, arrays, objects.
int compare(const value& a, const value& b) {
  if (rank(a) != rank(b)) return three_way(rank(a), rank(b));
  if (a.is_number()) {
    if (a.is_int64() && b.is_int64()) return three_way(a.get_int64(), b.get_int64());
    if (a.is_uint64() && b.is_uint64()) return three_way(a.get_uint64(), b.get_uint64());
    return three_way(as_double(a), as_double(b));
  }
  if (a.is_string()) return three_way(view(a), view(b));
  if (a.is_array()) {
    const auto& left = a.get_array();
    const auto& right = b.get_array();
    for (size_t i = 0; i < std::min(left.size(), right.size()); ++i) {
      if (const int got = compare(left[i], right[i]); got != 0) return got;
    }
    return three_way(left.size(), right.size());
  }
  if (a.is_object()) {
    const auto left = keys_of(a.get_object());
    const auto right = keys_of(b.get_object());
    if (left != right) return left < right ? -1 : 1;
    for (const auto key : left) {
      if (const int got = compare(a.get_object().at(key), b.get_object().at(key)); got != 0) return got;
    }
  }
  return 0;
}

bool less(const value& a, const value& b) { return compare(a, b) < 0; }

// Where each character of the text begins, and its end.
std::vector<size_t> characters(std::string_view text) {
  std::vector<size_t> out;
  for (size_t i = 0; i < text.size(); i += width_at(text, i)) out.push_back(i);
  out.push_back(text.size());
  return out;
}

value index(const value& of, const value& key) {
  if (of.is_null() && (key.is_string() || key.is_number() || key.is_null())) return nullptr;
  if (key.is_string()) {
    if (!of.is_object()) expected("an object", of);
    const auto* held = of.get_object().if_contains(view(key));
    return held ? *held : value(nullptr);
  }
  if (key.is_number()) {
    const auto& items = array_of(of);
    double at = std::floor(as_double(key));
    if (at < 0) at += static_cast<double>(items.size());
    if (!(at >= 0 && at < static_cast<double>(items.size()))) return nullptr;
    return items[static_cast<size_t>(at)];
  }
  throw JqError("cannot index " + std::string(type_of(of)) + " with " + named(key));
}

// Where a slice of `size` items begins and ends.
std::pair<size_t, size_t> bounds_in(size_t size, const value& from, const value& to) {
  const auto place = [size](const value& given, size_t none, bool up) {
    if (given.is_null()) return none;
    double at = up ? std::ceil(number_of(given)) : std::floor(number_of(given));
    if (at < 0) at += static_cast<double>(size);
    return static_cast<size_t>(std::clamp(at, 0.0, static_cast<double>(size)));
  };
  const size_t begin = place(from, 0, false);
  return {begin, std::max(begin, place(to, size, true))};
}

value slice(const value& of, const value& from, const value& to) {
  if (of.is_null()) return nullptr;
  if (!of.is_array() && !of.is_string()) expected("an array or a string", of);
  const auto bounds = of.is_string() ? characters(view(of)) : std::vector<size_t>{};
  const size_t size = of.is_string() ? bounds.size() - 1 : of.get_array().size();
  const auto [begin, end] = bounds_in(size, from, to);
  if (of.is_string()) return value(view(of).substr(bounds[begin], bounds[end] - bounds[begin]));
  array out;
  for (size_t i = begin; i < end; ++i) out.push_back(of.get_array()[i]);
  return out;
}

// --- Paths ---

// The highest index an assignment makes an array reach: gojq's bound, which
// keeps one assignment from asking for gigabytes of nulls.
constexpr double index_max = 536870911;

std::ptrdiff_t offset(size_t at) { return static_cast<std::ptrdiff_t>(at); }

value part_of(const value& key, std::string_view name) {
  const auto* held = key.get_object().if_contains(name);
  return held ? *held : value(nullptr);
}

// One step along a path: a key, an index, or a slice as `{start, end}`.
value step(const value& of, const value& key) {
  if (key.is_object()) return slice(of, part_of(key, "start"), part_of(key, "end"));
  return index(of, key);
}

value getpath_of(const value& from, const array& path) {
  value at = from;
  for (const auto& key : path) {
    if (at.is_null()) return nullptr;
    at = step(at, key);
  }
  return at;
}

// Where a number puts an index into `size` items, for an assignment.
size_t placed(const value& key, size_t size) {
  double at = std::floor(as_double(key));
  if (at < 0) at += static_cast<double>(size);
  if (at < 0) throw JqError("out of bounds negative array index");
  if (at > index_max) throw JqError("array index too large: " + plain(key));
  return static_cast<size_t>(at);
}

bool nested_past(const value& v, size_t most) {
  const auto within = [most](const value& each) { return nested_past(each, most - 1); };
  if (v.is_array()) return most == 0 || std::any_of(v.get_array().begin(), v.get_array().end(), within);
  if (!v.is_object()) return false;
  return most == 0 || std::any_of(v.get_object().begin(), v.get_object().end(), [&](const auto& each) { return within(each.value()); });
}

[[noreturn]] void too_deep(const JqLimits& limits) {
  throw JqError("a value nested past " + std::to_string(limits.value_depth) + " levels" + see("jq.max_value_depth"));
}

// For a value just built round others, each of them within the bound already.
void bounded(const value& made, const JqLimits& limits) {
  if (nested_past(made, limits.value_depth)) too_deep(limits);
}

value setpath_of(const value& from, const array& path, size_t at, const value& to) {
  if (at == path.size()) return to;
  const value& key = path[at];
  if (key.is_string()) {
    if (!from.is_null() && !from.is_object()) expected("an object", from);
    object out = from.is_null() ? object() : from.get_object();
    const auto* held = out.if_contains(view(key));
    value next = setpath_of(held ? *held : value(nullptr), path, at + 1, to);
    out[view(key)] = std::move(next);
    return out;
  }
  if (!key.is_number() && !key.is_object()) throw JqError("invalid path component: " + named(key));
  if (!from.is_null() && !from.is_array()) expected("an array", from);
  array out = from.is_null() ? array() : from.get_array();
  if (key.is_number()) {
    const size_t i = placed(key, out.size());
    if (i >= out.size()) out.resize(i + 1);
    out[i] = setpath_of(out[i], path, at + 1, to);
    return out;
  }
  const auto [begin, end] = bounds_in(out.size(), part_of(key, "start"), part_of(key, "end"));
  const value made = setpath_of(array(out.begin() + offset(begin), out.begin() + offset(end)), path, at + 1, to);
  if (!made.is_array()) throw JqError("a slice of an array can only be assigned another array");
  out.erase(out.begin() + offset(begin), out.begin() + offset(end));
  out.insert(out.begin() + offset(begin), made.get_array().begin(), made.get_array().end());
  return out;
}

// Both of these recurse along the path, so its length is bounded as a value's
// nesting is, before the first step.
value set_at(const value& from, const array& path, const value& to, const JqLimits& limits) {
  if (path.size() > limits.value_depth || nested_past(to, limits.value_depth - path.size())) too_deep(limits);
  return setpath_of(from, path, 0, to);
}

value delpath_of(const value& from, const array& path, size_t at) {
  if (from.is_null() || at == path.size()) return nullptr;
  const value& key = path[at];
  if (at + 1 < path.size()) {
    const value inner = step(from, key);
    if (inner.is_null()) return from;
    array one;
    one.push_back(key);
    return setpath_of(from, one, 0, delpath_of(inner, path, at + 1));
  }
  if (key.is_string()) {
    if (!from.is_object()) expected("an object", from);
    object out = from.get_object();
    out.erase(view(key));
    return out;
  }
  if (!key.is_number() && !key.is_object()) throw JqError("invalid path component: " + named(key));
  array out = array_of(from);
  if (key.is_object()) {
    const auto [begin, end] = bounds_in(out.size(), part_of(key, "start"), part_of(key, "end"));
    out.erase(out.begin() + offset(begin), out.begin() + offset(end));
    return out;
  }
  double i = std::floor(as_double(key));
  if (i < 0) i += static_cast<double>(out.size());
  if (i >= 0 && i < static_cast<double>(out.size())) out.erase(out.begin() + offset(static_cast<size_t>(i)));
  return out;
}

// Deepest and last first, so no deletion moves a path still to come.
value delpaths_of(const value& from, const array& paths, const JqLimits& limits) {
  std::vector<value> order(paths.begin(), paths.end());
  std::sort(order.begin(), order.end(), [](const value& a, const value& b) { return less(b, a); });
  value out = from;
  for (const auto& path : order) {
    if (array_of(path).size() > limits.value_depth) too_deep(limits);
    out = delpath_of(out, path.get_array(), 0);
  }
  return out;
}

object merged(object into, const object& from) {
  for (const auto& each : from) {
    auto* held = into.if_contains(each.key());
    if (held && held->is_object() && each.value().is_object())
      *held = merged(std::move(held->get_object()), each.value().get_object());
    else
      into[each.key()] = each.value();
  }
  return into;
}

// gojq's repeatString: the count cut to a whole number, null below zero or
// for NaN, and a bound on the result's size: jq.max_bytes, in gojq's own words
// where gojq refuses it too.
value repeated(const value& text, const value& count, size_t most) {
  constexpr double gojqs = 2147483647.0;
  const double n = as_double(count);
  if (std::isnan(n) || n < 0) return nullptr;
  const auto part = view(text);
  if (part.empty()) return text;
  if (std::floor(n) > static_cast<double>(most / part.size())) {
    const bool ours = std::floor(n) * static_cast<double>(part.size()) < gojqs;
    throw JqError("repeat string result too large: " + preview(text) + " * " + preview(count) + (ours ? see("jq.max_bytes") : ""));
  }
  const auto times = static_cast<uint64_t>(n);
  std::string out;
  out.reserve(part.size() * times);
  for (uint64_t i = 0; i < times; ++i) out += part;
  return value(out);
}

value arithmetic(char op, const value& a, const value& b) {
  if (a.is_number() && b.is_number()) {
    if (a.is_int64() && b.is_int64()) {
      int64_t out = 0;
      const int64_t x = a.get_int64();
      const int64_t y = b.get_int64();
      if (op == '+' && !__builtin_add_overflow(x, y, &out)) return out;
      if (op == '-' && !__builtin_sub_overflow(x, y, &out)) return out;
      if (op == '*' && !__builtin_mul_overflow(x, y, &out)) return out;
      if (op == '%' && y != 0) return y == -1 ? value(int64_t{0}) : value(x % (y < 0 ? -y : y));
    }
    const double x = as_double(a);
    const double y = as_double(b);
    if (op == '+') return number(x + y);
    if (op == '-') return number(x - y);
    if (op == '*') return number(x * y);
    if (y == 0) throw JqError("cannot divide " + named(a) + " by: " + named(b));
    if (op == '/') return number(x / y);
    const double by = std::trunc(std::fabs(y));
    if (by == 0) throw JqError("cannot divide " + named(a) + " by: " + named(b));
    return number(std::fmod(std::trunc(x), by));
  }
  if (op == '+') {
    if (a.is_null()) return b;
    if (b.is_null()) return a;
    if (a.is_string() && b.is_string()) return value(std::string(view(a)) + std::string(view(b)));
    if (a.is_array() && b.is_array()) {
      array out = a.get_array();
      for (const auto& each : b.get_array()) out.push_back(each);
      return out;
    }
    if (a.is_object() && b.is_object()) {
      object out = a.get_object();
      for (const auto& each : b.get_object()) out[each.key()] = each.value();
      return out;
    }
  }
  if (op == '-' && a.is_array() && b.is_array()) {
    array out;
    for (const auto& each : a.get_array()) {
      if (std::none_of(b.get_array().begin(), b.get_array().end(), [&](const value& gone) { return compare(each, gone) == 0; })) out.push_back(each);
    }
    return out;
  }
  if (op == '*' && a.is_object() && b.is_object()) return merged(a.get_object(), b.get_object());
  if (op == '/' && a.is_string() && b.is_string()) {
    array out;
    const auto text = view(a);
    const auto by = view(b);
    if (text.empty()) return out;
    if (by.empty()) {
      const auto bounds = characters(text);
      for (size_t i = 0; i + 1 < bounds.size(); ++i) out.emplace_back(text.substr(bounds[i], bounds[i + 1] - bounds[i]));
      return out;
    }
    size_t at = 0;
    for (size_t found = text.find(by); found != std::string_view::npos; found = text.find(by, at)) {
      out.emplace_back(text.substr(at, found - at));
      at = found + by.size();
    }
    out.emplace_back(text.substr(at));
    return out;
  }
  const char* verb = op == '+' ? "add" : op == '-' ? "subtract" : op == '*' ? "multiply" : "divide";
  throw JqError("cannot " + std::string(verb) + ": " + named(a) + " and " + named(b));
}

bool contains(const value& a, const value& b) {
  if (a.is_object() && b.is_object()) {
    return std::all_of(b.get_object().begin(), b.get_object().end(), [&](const auto& each) {
      const auto* held = a.get_object().if_contains(each.key());
      return held && rank(*held) == rank(each.value()) && contains(*held, each.value());
    });
  }
  if (a.is_array() && b.is_array()) {
    return std::all_of(b.get_array().begin(), b.get_array().end(), [&](const value& want) {
      return std::any_of(a.get_array().begin(), a.get_array().end(), [&](const value& held) { return rank(held) == rank(want) && contains(held, want); });
    });
  }
  if (a.is_string() && b.is_string()) return view(a).find(view(b)) != std::string_view::npos;
  if (std::string_view(type_of(a)) == type_of(b)) return compare(a, b) == 0;
  throw JqError("cannot check contains: " + named(a) + " and " + named(b));
}

value length(const value& v) {
  if (v.is_null()) return int64_t{0};
  if (v.is_string()) return static_cast<int64_t>(characters(view(v)).size() - 1);
  if (v.is_array()) return static_cast<int64_t>(v.get_array().size());
  if (v.is_object()) return static_cast<int64_t>(v.get_object().size());
  if (v.is_number()) return number(std::fabs(as_double(v)));
  expected("a value with a length", v);
}

value sum(const array& items) {
  value out = nullptr;
  for (const auto& each : items) {
    // Long strings and lists are added to in place.
    if (out.is_string() && each.is_string())
      out.get_string().append(each.get_string());
    else if (out.is_array() && each.is_array())
      for (const auto& item : each.get_array()) out.get_array().push_back(item);
    else
      out = arithmetic('+', out, each);
  }
  return out;
}

void flatten(array& out, const array& from, double levels) {
  for (const auto& each : from) {
    if (each.is_array() && levels > 0)
      flatten(out, each.get_array(), levels - 1);
    else
      out.push_back(each);
  }
}

bool is_blank(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\v' || c == '\f'; }

std::string_view trim(std::string_view text, bool left, bool right) {
  while (left && !text.empty() && is_blank(text.front())) text.remove_prefix(1);
  while (right && !text.empty() && is_blank(text.back())) text.remove_suffix(1);
  return text;
}

// The text with U+FFFD for each byte that begins no character, as Go's JSON
// decoder reads it.
std::string utf8_of(std::string_view text) {
  std::string out;
  for (size_t at = 0; at < text.size();) {
    const size_t width = dannan::encoding::utf8_length(text, at);
    out += width == 0 ? std::string_view("\xEF\xBF\xBD") : text.substr(at, width);
    at += std::max<size_t>(width, 1);
  }
  return out;
}

value parsed(std::string_view text) {
  std::string why;
  auto out = dannan::json::parse(text, &why);
  if (!out) throw JqError("not JSON: " + why);
  return std::move(*out);
}

// --- Running ---

// False to stop: whoever asked has enough.
using Emit = std::function<bool(const value&)>;

// What one run counts as it goes.
struct Machine {
  const JqLimits& limits;
  Used used;
  size_t calls = 0;
  const Surroundings* surroundings = nullptr;
  const std::function<void(std::string_view)>* complain = nullptr;
};

// What a name means where it is used: a variable's value, a definition or a
// parameter with the scope it runs in, or a label. Each lives on the stack of
// the run that made it, which outlasts every use of it.
struct Scope {
  std::string_view name;
  const value* held = nullptr;
  const Node* def = nullptr;       // a definition; none for a parameter
  const Node* body = nullptr;      // what calling the name runs
  const Scope* closure = nullptr;  // where the body runs
  const Scope* outer = nullptr;
  Machine* machine = nullptr;
};

Scope variable(std::string_view name, const value& held, const Scope* outer) { return {name, &held, nullptr, nullptr, nullptr, outer, outer->machine}; }

const Scope& found(const Scope* scope, std::string_view name) {
  while (scope->name != name) scope = scope->outer;
  return *scope;
}

// `break $name` on its way to the label it names: not an error, so no `try`
// or `?` stops it.
struct Broken {
  const Scope* label;
};

// An operator of the filter's own: arithmetic, and a string repeated.
value operated(char op, const value& a, const value& b, const JqLimits& limits) {
  if (op == '*' && a.is_string() && b.is_number()) return repeated(a, b, limits.bytes);
  if (op == '*' && a.is_number() && b.is_string()) return repeated(b, a, limits.bytes);
  return arithmetic(op, a, b);
}

struct Deeper {
  explicit Deeper(Machine& machine) : _machine(machine) {
    if (_machine.calls == _machine.limits.calls)
      throw JqError("a definition called past " + std::to_string(_machine.limits.calls) + " levels" + see("jq.max_calls"));
    ++_machine.calls;
  }
  ~Deeper() { --_machine.calls; }
  Deeper(const Deeper&) = delete;
  Deeper& operator=(const Deeper&) = delete;
  Machine& _machine;
};

bool run(const Node& node, const value& in, const Scope* scope, const Emit& emit);

// A value with the path that reached it, as `path(f)` follows them.
struct Located {
  value at;
  array path;
};
using Trace = std::function<bool(const Located&)>;

// Runs `node` for the paths it names rather than the values it makes.
bool trace(const Node& node, const Located& in, const Scope* scope, const Trace& emit);

// Runs what `start` gives on, letting what goes wrong past `emit`, which is
// not the body's failure, through untouched.
template <class Item, class Start, class OnError>
bool sheltered(const Start& start, const std::function<bool(const Item&)>& emit, const OnError& on_error) {
  std::exception_ptr past;
  bool more = true;
  std::optional<JqError> failed;
  try {
    (void)start([&](const Item& v) {
      try {
        more = emit(v);
      } catch (...) {
        past = std::current_exception();
        more = false;
      }
      return more;
    });
  } catch (const JqError& error) {
    if (!past) failed = error;
  }
  if (past) std::rethrow_exception(past);
  return failed && more ? on_error(*failed) : more;
}

template <class OnError>
bool guarded(const Node& body, const value& in, const Scope* scope, const Emit& emit, const OnError& on_error) {
  return sheltered<value>([&](const Emit& then) { return run(body, in, scope, then); }, emit, on_error);
}

array collected(const Node& node, const value& in, const Scope* scope) {
  array out;
  (void)run(node, in, scope, [&out](const value& v) {
    out.push_back(v);
    return true;
  });
  return out;
}

// Each item beside what `by` makes of it, in that order.
std::vector<std::pair<value, value>> keyed(const value& in, const Node* by, const Scope* scope) {
  std::vector<std::pair<value, value>> out;
  for (const auto& each : array_of(in)) out.emplace_back(by ? value(collected(*by, each, scope)) : each, each);
  std::stable_sort(out.begin(), out.end(), [](const auto& a, const auto& b) { return less(a.first, b.first); });
  return out;
}

struct Call {
  const Node& node;
  const value& in;
  const Scope* scope;
  const Emit& emit;

  const Node& argument(size_t i) const { return *node.kids.at(i); }
  const JqLimits& limits() const { return scope->machine->limits; }
  // Runs `then` on each value of an argument.
  bool with(size_t i, const Emit& then) const { return run(argument(i), in, scope, then); }
  // The same with another input.
  bool with_input(size_t i, const value& given, const Emit& then) const { return run(argument(i), given, scope, then); }
  const Node* by() const { return node.kids.empty() ? nullptr : node.kids.front().get(); }
};

bool each_item(const value& of, const Emit& emit) {
  if (of.is_array()) {
    return std::all_of(of.get_array().begin(), of.get_array().end(), emit);
  }
  if (!of.is_object()) throw JqError("cannot iterate over: " + named(of));
  const auto keys = keys_of(of.get_object());
  return std::all_of(keys.begin(), keys.end(), [&](std::string_view key) { return emit(of.get_object().at(key)); });
}

bool descend(const value& v, const Emit& emit) {
  if (!emit(v)) return false;
  return (!v.is_array() && !v.is_object()) || each_item(v, [&emit](const value& each) { return descend(each, emit); });
}

Located along(const Located& from, const value& key, value at) {
  array path = from.path;
  path.push_back(key);
  return {std::move(at), std::move(path)};
}

bool each_located(const Located& of, const Trace& emit) {
  if (of.at.is_array()) {
    const auto& items = of.at.get_array();
    for (size_t i = 0; i < items.size(); ++i) {
      if (!emit(along(of, static_cast<int64_t>(i), items[i]))) return false;
    }
    return true;
  }
  if (!of.at.is_object()) throw JqError("cannot iterate over: " + named(of.at));
  const auto keys = keys_of(of.at.get_object());
  return std::all_of(keys.begin(), keys.end(), [&](std::string_view key) { return emit(along(of, value(key), of.at.get_object().at(key))); });
}

bool descend_paths(const Located& from, const Trace& emit) {
  if (!emit(from)) return false;
  return (!from.at.is_array() && !from.at.is_object()) || each_located(from, [&emit](const Located& each) { return descend_paths(each, emit); });
}

array located_paths(const Node& node, const value& in, const Scope* scope) {
  array out;
  (void)trace(node, {in, array()}, scope, [&out](const Located& each) {
    out.push_back(each.path);
    return true;
  });
  return out;
}

// What makes values rather than paths, refused as gojq refuses it when it
// gives one.
bool untraced(const Node& node, const value& in, const Scope* scope) {
  return run(node, in, scope, [](const value& v) -> bool { throw JqError("invalid path against: " + named(v)); });
}

// `tostream`'s events: each leaf with its path, and after a container with
// items in it, its last item's path alone.
bool streamed(const Located& at, const Emit& emit) {
  const bool filled = (at.at.is_array() && !at.at.get_array().empty()) || (at.at.is_object() && !at.at.get_object().empty());
  array event;
  if (!filled) {
    event.push_back(at.path);
    event.push_back(at.at);
    return emit(event);
  }
  value last;
  if (!each_located(at, [&](const Located& each) {
        last = each.path;
        return streamed(each, emit);
      }))
    return false;
  event.push_back(last);
  return emit(event);
}

const array& event_path(const value& event) {
  if (array_of(event).empty()) expected("a stream event", event);
  return array_of(event.get_array().front());
}

value entries(const value& in) {
  if (!in.is_object()) expected("an object", in);
  array out;
  for (const auto key : keys_of(in.get_object())) out.push_back(object{{"key", key}, {"value", in.get_object().at(key)}});
  return out;
}

value from_entries(const value& in) {
  object out;
  for (const auto& each : array_of(in)) {
    if (!each.is_object()) expected("an object", each);
    const auto first_of = [&](std::initializer_list<std::string_view> names) -> value {
      for (const auto name : names) {
        if (const auto* held = each.get_object().if_contains(name); held && !held->is_null()) return *held;
      }
      return nullptr;
    };
    const value key = first_of({"key", "k", "name", "Name", "Key", "K"});
    if (key.is_array() || key.is_object()) expected("a string for a key", key);
    out[plain(key)] = first_of({"value", "v", "Value", "V"});
  }
  return out;
}

bool has(const value& in, const value& key) {
  if (in.is_object() && key.is_string()) return in.get_object().contains(view(key));
  if (in.is_array() && key.is_number()) return as_double(key) >= 0 && as_double(key) < static_cast<double>(in.get_array().size());
  throw JqError("has(" + preview(key) + ") cannot be applied to: " + named(in));
}

bool any_or_all(const Call& c, bool any) {
  bool found = false;
  (void)each_item(c.in, [&](const value& each) {
    const auto look = [&](const value& v) {
      found = truthy(v) == any;
      return !found;
    };
    return c.by() ? run(*c.by(), each, c.scope, look) : look(each);
  });
  return c.emit(found == any);
}

bool range(const Call& c, double from, double to, double step) {
  if (step == 0) throw JqError("range cannot go by 0");
  // Counted rather than added up, so a fraction's error does not grow.
  for (double i = 0;; ++i) {
    const double at = from + i * step;
    if (!(step > 0 ? at < to : at > to)) return true;
    if (!c.emit(number(at))) return false;
  }
}

using Function = std::function<bool(const Call&)>;

// One value in, one out.
Function simple(value (*made)(const value&)) {
  return [made](const Call& c) { return c.emit(made(c.in)); };
}
// The same with an argument, for each of its values.
Function simple(value (*made)(const value&, const value&)) {
  return [made](const Call& c) { return c.with(0, [&](const value& given) { return c.emit(made(c.in, given)); }); };
}
Function only(bool (*wanted)(const value&)) {
  return [wanted](const Call& c) { return !wanted(c.in) || c.emit(c.in); };
}

value cased(const value& v, char from, char to) {
  std::string out(string_of(v));
  for (char& c : out) {
    if (c >= from && c <= from + 25) c = static_cast<char>(c - from + to);
  }
  return value(out);
}

Function extreme(bool most) {
  return [most](const Call& c) {
    const auto order = keyed(c.in, c.by(), c.scope);
    return c.emit(order.empty() ? value(nullptr) : most ? order.back().second : order.front().second);
  };
}

Function sorted() {
  return [](const Call& c) {
    array out;
    for (auto& each : keyed(c.in, c.by(), c.scope)) out.push_back(std::move(each.second));
    return c.emit(out);
  };
}

Function unique() {
  return [](const Call& c) {
    array out;
    const auto order = keyed(c.in, c.by(), c.scope);
    for (size_t i = 0; i < order.size(); ++i) {
      if (i == 0 || compare(order[i - 1].first, order[i].first) != 0) out.push_back(order[i].second);
    }
    return c.emit(out);
  };
}

Function limited(bool first) {
  return [first](const Call& c) {
    const auto take = [&](double most, const Node& from) {
      if (most <= 0) return true;
      bool more = true;
      double count = 0;
      (void)run(from, c.in, c.scope, [&](const value& v) {
        more = c.emit(v);
        return more && ++count < most;
      });
      return more;
    };
    return first ? take(1, c.argument(0)) : c.with(0, [&](const value& most) { return take(number_of(most), c.argument(1)); });
  };
}

// --- The remaining builtins ---

// `index`, for where a parameter of that name hides it.
value jq_index(const value& of, const value& key) { return index(of, key); }

[[noreturn]] void cannot(const char* name, const value& v) { throw JqError(std::string(name) + " cannot be applied to: " + named(v)); }

double real(const char* name, const value& v) {
  if (!v.is_number()) cannot(name, v);
  return as_double(v);
}

std::string_view text_for(const char* name, const value& v) {
  if (!v.is_string()) cannot(name, v);
  return view(v);
}

// --- Dates (step 5): gojq's gmtime, localtime, mktime, strftime,
// strflocaltime, strptime and now, over cli/timefmt, in the zone and by the
// wall clock the run was handed. An error names the function it is in by the
// name it was called by, so no call to the C library's like it is written here.

// gojq's func0WrapError and func1TypeError and func1WrapError.
[[noreturn]] void refused(const char* name, const value& v, const std::string& why) {
  throw JqError(std::string(name) + " cannot be applied to " + preview(v) + ": " + why);
}
[[noreturn]] void cannot(const char* name, const value& argument, const value& v) {
  throw JqError(std::string(name) + "(" + preview(argument) + ") cannot be applied to: " + named(v));
}
[[noreturn]] void refused(const char* name, const value& argument, const value& v, const std::string& why) {
  throw JqError(std::string(name) + "(" + preview(argument) + ") cannot be applied to " + preview(v) + ": " + why);
}

// --- Formats (step 6): gojq's func.go, funcFormat to funcToBase64d ---

std::string replaced(std::string_view text, const std::map<char, std::string_view>& by) {
  std::string out;
  for (const char c : text) {
    const auto found = by.find(c);
    if (found == by.end())
      out += c;
    else
      out += found->second;
  }
  return out;
}

// Go's url.QueryUnescape, a plus kept as one.
value from_uri(const value& v) {
  const std::string text = replaced(plain(v), {{'+', "%2B"}});
  const auto hex = [&](size_t i) { return i < text.size() && std::string_view("0123456789abcdefABCDEF").find(text[i]) != std::string_view::npos; };
  for (size_t at = text.find('%'); at != std::string::npos; at = text.find('%', at + 3)) {
    if (!hex(at + 1) || !hex(at + 2)) refused("@urid", v, "invalid URL escape " + go_quoted(std::string_view(text).substr(at, 3)));
  }
  return value(dannan::encoding::percent_decode(text));
}

// Go's base64.RawStdEncoding, given what stands before any padding: a line's
// end is passed over, anything else outside the alphabet is refused with its
// place.
value from_base64(const value& v) {
  const std::string whole = plain(v);
  const auto text = std::string_view(whole).substr(0, whole.find('='));
  const auto refuse = [&v](size_t at) { refused("@base64d", v, "illegal base64 data at input byte " + std::to_string(at)); };
  const size_t bad = text.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/\r\n");
  if (bad != std::string_view::npos) refuse(bad);
  const auto bytes = dannan::encoding::base64_decode(text);
  if (!bytes) refuse(text.size() - 1);
  return value(std::string(bytes->begin(), bytes->end()));
}

// A row of @csv, @tsv or @sh, each string written by `escaped`.
std::string joined(const char* name, const array& items, char between, const std::function<std::string(std::string_view)>& escaped) {
  const bool shell = std::string_view(name) == "@sh";
  std::string out;
  bool first = true;
  for (const auto& each : items) {
    if (!std::exchange(first, false)) out += between;
    if (each.is_array() || each.is_object()) throw JqError(std::string(name) + " cannot format an array including: " + named(each));
    if (each.is_string()) {
      out += escaped(view(each));
    } else if (const auto text = text_of(each); shell || text != "null") {
      out += text;
    }
  }
  return out;
}

// `v` in the format `name`, without its @.
value formatted(std::string_view name, const value& v) {
  if (name == "text") return value(plain(v));
  if (name == "json") return value(text_of(v));
  if (name == "html") return value(replaced(plain(v), {{'<', "&lt;"}, {'>', "&gt;"}, {'&', "&amp;"}, {'\'', "&apos;"}, {'"', "&quot;"}}));
  if (name == "uri") return value(dannan::encoding::percent_encode(plain(v)));
  if (name == "urid") return from_uri(v);
  if (name == "base64") {
    const std::string text = plain(v);
    return value(dannan::encoding::base64({reinterpret_cast<const uint8_t*>(text.data()), text.size()}));
  }
  if (name == "base64d") return from_base64(v);
  if (name == "csv") {
    if (!v.is_array()) cannot("@csv", v);
    return value(joined("@csv", v.get_array(), ',', [](std::string_view text) { return "\"" + replaced(text, {{'"', "\"\""}, {'\0', "\\0"}}) + "\""; }));
  }
  if (name == "tsv") {
    if (!v.is_array()) cannot("@tsv", v);
    return value(joined("@tsv", v.get_array(), '\t',
                        [](std::string_view text) { return replaced(text, {{'\\', "\\\\"}, {'\t', "\\t"}, {'\n', "\\n"}, {'\r', "\\r"}, {'\0', "\\0"}}); }));
  }
  if (name == "sh") {
    return value(joined("@sh", v.is_array() ? v.get_array() : array{v}, ' ',
                        [](std::string_view text) { return "'" + replaced(text, {{'\'', "'\\''"}, {'\0', "\\0"}}) + "'"; }));
  }
  throw JqError("format not defined: @" + std::string(name));
}

value format_of(const value& in, const value& name) {
  if (!name.is_string()) cannot("format", name);
  return formatted(view(name), in);
}

const Surroundings& surroundings_of(const Call& c) { return *c.scope->machine->surroundings; }

// gojq's timeToArray.
value broken_down(const timefmt::Time& t, const TimeZone& zone) {
  const auto b = timefmt::broken(t, zone);
  return array{value(b.year),
               value(int64_t{b.month - 1}),
               value(int64_t{b.day}),
               value(int64_t{b.hour}),
               value(int64_t{b.minute}),
               number(static_cast<double>(b.second) + static_cast<double>(b.nanos) / 1e9),
               value(int64_t{b.weekday}),
               value(int64_t{b.yearday - 1})};
}

// gojq's timeToEpoch.
value epoch(const timefmt::Time& t) { return number(static_cast<double>(t.unix) + static_cast<double>(t.nanos) / 1e9); }

// gojq's arrayToTime: as many of the eight as there are, the weekday and the
// day of the year read and not used.
timefmt::Time time_of(const array& a, const timefmt::Location& where, const TimeZone& zone) {
  std::array<int64_t, 8> fields{};
  int64_t nanos = 0;
  for (size_t i = 0; i < fields.size() && i < a.size(); ++i) {
    if (!a[i].is_number()) throw timefmt::TimeError("expected an array of 8 numbers");
    const double v = as_double(a[i]);
    if (!(v >= -9223372036854775808.0 && v < 9223372036854775808.0)) throw timefmt::TimeError("number is out of range");
    if (i == 5) {
      fields[i] = static_cast<int64_t>(std::floor(v));
      nanos = static_cast<int64_t>((v - std::floor(v)) * 1e9);
    } else {
      fields[i] = static_cast<int64_t>(v);
    }
  }
  return timefmt::date(fields[0], fields[1] + 1, fields[2], fields[3], fields[4], fields[5], nanos, where, zone);
}

Function broken_down_in(const char* name, bool local) {
  return [name, local](const Call& c) {
    if (!c.in.is_number()) cannot(name, c.in);
    const auto& zone = surroundings_of(c).zone;
    try {
      return c.emit(broken_down(timefmt::at_epoch(as_double(c.in), local ? timefmt::Location::local() : timefmt::Location::utc()), zone));
    } catch (const timefmt::TimeError& error) {
      refused(name, c.in, error.what());
    }
  };
}

bool made_time(const Call& c) {
  if (!c.in.is_array()) cannot("mktime", c.in);
  try {
    return c.emit(epoch(time_of(c.in.get_array(), timefmt::Location::utc(), surroundings_of(c).zone)));
  } catch (const timefmt::TimeError& error) {
    refused("mktime", c.in, error.what());
  }
}

// gojq's formatTimeFunc, for one format.
value written(const char* name, const value& in, const value& format, bool local, const TimeZone& zone) {
  if (!format.is_string()) cannot(name, format, in);
  const auto where = local ? timefmt::Location::local() : timefmt::Location::utc();
  if (!in.is_number() && !in.is_array()) cannot(name, format, in);
  try {
    const auto t = in.is_number() ? timefmt::at_epoch(as_double(in), where) : time_of(in.get_array(), where, zone);
    return value(timefmt::format(t, view(format), zone));
  } catch (const timefmt::TimeError& error) {
    refused(name, format, in, error.what());
  }
}

Function writing(const char* name, bool local) {
  return [name, local](const Call& c) {
    return c.with(0, [&](const value& format) { return c.emit(written(name, c.in, format, local, surroundings_of(c).zone)); });
  };
}

// gojq's funcStrptime.
value read_time(const value& in, const value& format, const TimeZone& zone) {
  constexpr const char* name = "strptime";
  if (!in.is_string() || !format.is_string()) cannot(name, format, in);
  try {
    auto t = timefmt::parse(view(in), view(format), zone);
    t.where = timefmt::Location::utc();
    return broken_down(t, zone);
  } catch (const timefmt::TimeError& error) {
    refused(name, format, in, error.what());
  }
}

// The ISO 8601 forms, as gojq's builtin.jq defines them over the others.
constexpr std::string_view iso8601_written = "%Y-%m-%dT%H:%M:%SZ";
constexpr std::string_view iso8601_read = "%Y-%m-%dT%H:%M:%S%z";

// The ISO 8601 form read, then made a time in seconds.
bool from_iso8601(const Call& c) {
  const value broken = read_time(c.in, value(iso8601_read), surroundings_of(c).zone);
  try {
    return c.emit(epoch(time_of(broken.get_array(), timefmt::Location::utc(), surroundings_of(c).zone)));
  } catch (const timefmt::TimeError& error) {
    refused("mktime", broken, error.what());
  }
}

bool now(const Call& c) {
  const uint64_t millis = surroundings_of(c).wall.unix_ms();
  return c.emit(number(static_cast<double>(millis / 1000) + static_cast<double>(millis % 1000) / 1e3));
}

// --- The environment, the error stream and halting (step 7), as gojq's
// command does them (cli/cli.go), for gh gives gojq the environment alone.

void complain(const Scope* scope, std::string_view text) { (*scope->machine->complain)(text); }

// `debug`, `debug(f)` and `stderr`, which write and pass their input on; false
// for any other call.
bool tells(const Node& node, const value& in, const Scope* scope) {
  const auto debug = [scope](const value& v) {
    complain(scope, "[\"DEBUG:\"," + text_of(v) + "]\n");
    return true;
  };
  if (node.name == "debug/0") return debug(in);
  if (node.name == "debug/1") return run(*node.kids[0], in, scope, debug);
  if (node.name != "stderr/0") return false;
  complain(scope, plain(in));
  return true;
}

bool told(const Call& c) { return tells(c.node, c.in, c.scope) && c.emit(c.in); }

value environment(const Call& c) {
  object out;
  for (const auto& [name, held] : surroundings_of(c).variables.all()) out[name] = value(held);
  return out;
}

[[noreturn]] void halt_with(const Call& c, const value& status) {
  if (!status.is_number()) cannot("halt_error", status);
  // gojq's ToInt cuts a fraction off and keeps what is past an integer at its
  // edge, NaN at the lowest; the system has a status's low eight bits.
  int64_t whole = 0;
  if (status.is_int64()) {
    whole = status.get_int64();
  } else {
    constexpr double edge = 9223372036854775808.0;
    const double d = as_double(status);
    whole = d >= edge ? INT64_MAX : d >= -edge ? static_cast<int64_t>(d) : INT64_MIN;
  }
  if (!c.in.is_null()) complain(c.scope, plain(c.in));
  throw JqHalted{static_cast<int>(whole & 0xff)};
}

const std::map<std::string, Function, std::less<>>& functions();

// Those a filter may call, so without gojq's `input/0` and `inputs/0`.
value builtins() {
  array out;
  for (const auto& [name, made] : functions()) out.push_back(value(name));
  return out;
}

// There is no library to look in, as gh gives a filter none.
value module_meta(const value& in) {
  if (!in.is_string()) cannot("modulemeta", in);
  throw JqError("cannot load module: " + text_of(in));
}

// --- Regular expressions (step 4): gojq's match, test, capture, scan,
// splits, split/2, sub and gsub, as its builtin.jq writes them over _match.

// A value as an error shows an argument.
std::string shown(const value& v) { return preview(v); }

// gojq's _match refusing what it cannot match: flags that are not a string
// or null, input or pattern that is not a string.
std::string_view matched_text(const char* name, const value& in, const value& re, const value& flags) {
  if ((!flags.is_null() && !flags.is_string()) || !in.is_string() || !re.is_string()) {
    throw JqError(std::string(name) + "(" + shown(re) + "; " + shown(flags) + ") cannot be applied to: " + named(in));
  }
  return view(in);
}

// gojq's flags: g, i and m, and no other; i and m put Go's (?i) and (?s)
// before the pattern, which a refusal then shows.
Regexp compiled(const value& re, const value& flags) {
  const std::string_view given = flags.is_null() ? std::string_view() : view(flags);
  if (given.find_first_not_of("gim") != std::string_view::npos) throw JqError("unsupported regular expression flag: " + go_quoted(given));
  std::string pattern(view(re));
  if (given.find('i') != std::string_view::npos) pattern = "(?i)" + pattern;
  if (given.find('m') != std::string_view::npos) pattern = "(?s)" + pattern;
  try {
    return Regexp(pattern);
  } catch (const RegexpError& refused) {
    throw JqError("invalid regular expression " + go_quoted(pattern) + ": " + refused.message);
  }
}

// Code points in text[from, to).
int64_t points(std::string_view text, size_t from, size_t to) {
  int64_t n = 0;
  for (size_t i = from; i < to; i += width_at(text, i)) ++n;
  return n;
}

struct Found {
  value object;    // {offset, length, string, captures}, offsets in code points
  value captured;  // _captures: each named group's string
  Regexp::Span span;
};

// _match($re; $flags; false): every match with g, else the first.
std::vector<Found> found(const value& in, const value& re, const value& flags) {
  const auto text = matched_text("match", in, re, flags);
  const Regexp regexp = compiled(re, flags);
  std::vector<Regexp::Match> matches;
  if (flags.is_string() && view(flags).find('g') != std::string_view::npos) {
    matches = regexp.find_all(text);
  } else if (auto first = regexp.find(text)) {
    matches.push_back(std::move(*first));
  }
  std::vector<Found> out;
  size_t counted_to = 0;
  int64_t counted = 0;
  for (const auto& match : matches) {
    counted += points(text, counted_to, match[0].begin);
    counted_to = match[0].begin;
    const auto part = [&](const Regexp::Span& span, object& into) {
      const int64_t offset = counted + points(text, match[0].begin, span.begin);
      into["offset"] = offset;
      into["length"] = points(text, span.begin, span.end);
      into["string"] = std::string_view(text.substr(span.begin, span.end - span.begin));
    };
    object whole;
    part(match[0], whole);
    array captures;
    object by_name;
    for (size_t i = 1; i < match.size(); ++i) {
      object capture;
      const auto& name = regexp.names()[i];
      capture["name"] = name.empty() ? value(nullptr) : value(name);
      if (match[i].begin == std::string_view::npos) {
        capture["offset"] = -1;
        capture["length"] = 0;
        capture["string"] = nullptr;
      } else {
        part(match[i], capture);
      }
      if (!name.empty()) by_name[name] = capture["string"];
      captures.push_back(std::move(capture));
    }
    whole["captures"] = std::move(captures);
    out.push_back({std::move(whole), std::move(by_name), match[0]});
  }
  return out;
}

// $re as match/1, test/1 and capture/1 take it: an array is [re, flags].
std::pair<value, value> pattern_of(const value& re) {
  if (!re.is_array()) return {re, nullptr};
  const auto& parts = re.get_array();
  return {parts.empty() ? value(nullptr) : parts[0], parts.size() < 2 ? value(nullptr) : parts[1]};
}

// match, capture or scan, each giving one value for each match.
using FromMatch = value (*)(const Found&);
value whole_of(const Found& f) { return f.object; }
value captured_of(const Found& f) { return f.captured; }
value scanned_of(const Found& f) {
  const auto& captures = f.object.get_object().at("captures").get_array();
  if (captures.empty()) return f.object.get_object().at("string");
  array out;
  for (const auto& each : captures) out.push_back(each.get_object().at("string"));
  return out;
}
bool each_match(const Call& c, const value& re, const value& flags, FromMatch made) {
  const auto all = found(c.in, re, flags);
  return std::all_of(all.begin(), all.end(), [&](const Found& f) { return c.emit(made(f)); });
}
Function matching(FromMatch made, bool global) {
  return [made, global](const Call& c) {
    if (c.node.kids.size() == 1) {
      return c.with(0, [&](const value& given) {
        const auto [re, flags] = global ? std::pair<value, value>{given, nullptr} : pattern_of(given);
        return each_match(c, re, global ? arithmetic('+', flags, value("g")) : flags, made);
      });
    }
    return c.with(0, [&](const value& re) {
      return c.with(1, [&](const value& flags) { return each_match(c, re, global ? arithmetic('+', flags, value("g")) : flags, made); });
    });
  };
}

bool tested(const Call& c, const value& re, const value& flags) {
  const auto text = matched_text("test", c.in, re, flags);
  return c.emit(compiled(re, flags).find(text).has_value());
}

// splits: the text between the matches, with g.
bool split_by(const Call& c, const value& re, const value& flags) {
  const auto all = found(c.in, re, arithmetic('+', flags, value("g")));
  const auto text = view(c.in);
  size_t next = 0;
  for (const auto& f : all) {
    if (!c.emit(value(text.substr(next, f.span.begin - next)))) return false;
    next = f.span.end;
  }
  return c.emit(value(text.substr(next)));
}

// sub as builtin.jq reduces it: the i-th value of the replacement for each
// match goes onto the i-th result, then the rest of the text; with no
// result, the text unchanged.
bool substituted(const Call& c, const value& re, const value& flags) {
  const auto all = found(c.in, re, flags);
  const auto text = view(c.in);
  std::vector<value> results;
  size_t next = 0;
  for (const auto& f : all) {
    const value before(text.substr(next, f.span.begin - next));
    size_t i = 0;
    (void)c.with_input(1, f.captured, [&](const value& replacement) {
      if (i == results.size()) results.emplace_back(nullptr);
      results[i] = arithmetic('+', results[i], arithmetic('+', before, replacement));
      ++i;
      return true;
    });
    next = f.span.end;
  }
  if (results.empty()) return c.emit(c.in);
  const value rest(text.substr(next));
  bool any = false;
  for (const auto& each : results) {
    const value made = arithmetic('+', each, rest);
    if (!truthy(made)) continue;
    any = true;
    if (!c.emit(made)) return false;
  }
  return any || c.emit(c.in);
}
Function substitution(bool global) {
  return [global](const Call& c) {
    const auto with_flags = [&](const value& re, const value& flags) { return substituted(c, re, global ? arithmetic('+', flags, value("g")) : flags); };
    if (c.node.kids.size() == 2) return c.with(0, [&](const value& re) { return with_flags(re, nullptr); });
    return c.with(0, [&](const value& re) { return c.with(2, [&](const value& flags) { return with_flags(re, flags); }); });
  };
}

// The C library's mathematics, as gojq gives it: one number in, one out, and
// with two or three arguments, for each of their values, the first changing
// fastest.
Function math(const char* name, double (*f)(double)) {
  return [name, f](const Call& c) { return c.emit(number(f(real(name, c.in)))); };
}
Function math(const char* name, double (*f)(double, double)) {
  return [name, f](const Call& c) {
    return c.with(1, [&](const value& b) {
      return c.with(0, [&](const value& a) {
        if (!a.is_number() || !b.is_number()) throw JqError(std::string(name) + " cannot be applied to: " + named(a) + ", " + named(b));
        return c.emit(number(f(as_double(a), as_double(b))));
      });
    });
  };
}

// An exponent as the C library takes one, held where every double is already
// past it.
int exponent(double e) { return static_cast<int>(std::clamp(e, -100000.0, 100000.0)); }

// The cube root as Go's math.Cbrt, which gojq uses, takes it (from FreeBSD's
// s_cbrt.c): within 0.667 ulp, so a perfect cube's root is whole, where the C
// library's may be an ulp off.
double cbrt_of(double x) {
  if (x == 0 || !std::isfinite(x)) return x;
  constexpr uint64_t b1 = 715094163;
  constexpr uint64_t b2 = 696219795;
  constexpr double c = 5.42857142857142815906e-01;
  constexpr double d = -7.05306122448979611050e-01;
  constexpr double e = 1.41428571428571436819e+00;
  constexpr double f = 1.60714285714285720630e+00;
  constexpr double g = 3.57142857142857150787e-01;
  const bool negative = x < 0;
  if (negative) x = -x;
  double t = std::bit_cast<double>(std::bit_cast<uint64_t>(x) / 3 + (b1 << 32));
  if (x < std::numeric_limits<double>::min()) {
    t = static_cast<double>(uint64_t{1} << 54) * x;
    t = std::bit_cast<double>(std::bit_cast<uint64_t>(t) / 3 + (b2 << 32));
  }
  double r = t * t / x;
  double s = c + r * t;
  t *= g + f / (s + e + d / s);
  t = std::bit_cast<double>((std::bit_cast<uint64_t>(t) & (uint64_t{0xFFFFFFFFC} << 28)) + (uint64_t{1} << 30));
  s = t * t;
  r = x / s;
  const double w = t + t;
  r = (r - t) / (w + r);
  t = t + t * r;
  return negative ? -t : t;
}

double significand_of(double x) {
  if (x == 0 || !std::isfinite(x)) return x;
  int e = 0;
  return std::frexp(x, &e) * 2;
}

value abs_of(const value& v) {
  if (v.is_int64()) {
    const int64_t i = v.get_int64();
    return i == std::numeric_limits<int64_t>::min() ? number(-static_cast<double>(i)) : value(i < 0 ? -i : i);
  }
  if (v.is_uint64()) return v;
  if (!v.is_number()) throw JqError("cannot negate: " + named(v));
  return number(std::fabs(as_double(v)));
}

uint32_t code_point(std::string_view one) {
  const auto lead = static_cast<unsigned char>(one[0]);
  if (lead < 0x80) return lead;
  if (one.size() == 1) return 0xFFFD;
  const size_t more = lead >= 0xF0 ? 3 : lead >= 0xE0 ? 2 : 1;
  uint32_t out = lead & (0x3Fu >> more);
  for (size_t i = 1; i <= more && i < one.size(); ++i) out = (out << 6) | (static_cast<unsigned char>(one[i]) & 0x3Fu);
  return out;
}

void put_code_point(std::string& out, uint32_t c) {
  if (c < 0x80) {
    out += static_cast<char>(c);
  } else if (c < 0x800) {
    out += static_cast<char>(0xC0 | (c >> 6));
    out += static_cast<char>(0x80 | (c & 0x3F));
  } else if (c < 0x10000) {
    out += static_cast<char>(0xE0 | (c >> 12));
    out += static_cast<char>(0x80 | ((c >> 6) & 0x3F));
    out += static_cast<char>(0x80 | (c & 0x3F));
  } else {
    out += static_cast<char>(0xF0 | (c >> 18));
    out += static_cast<char>(0x80 | ((c >> 12) & 0x3F));
    out += static_cast<char>(0x80 | ((c >> 6) & 0x3F));
    out += static_cast<char>(0x80 | (c & 0x3F));
  }
}

value explode_of(const value& in) {
  const auto text = text_for("explode", in);
  const auto bounds = characters(text);
  array out;
  for (size_t i = 0; i + 1 < bounds.size(); ++i) out.emplace_back(static_cast<int64_t>(code_point(text.substr(bounds[i], bounds[i + 1] - bounds[i]))));
  return out;
}

value implode_of(const value& in) {
  if (!in.is_array()) cannot("implode", in);
  std::string out;
  for (const auto& each : in.get_array()) {
    const double c = each.is_number() ? as_double(each) : -1;
    if (c < 0 || c > 0x10FFFF || (c >= 0xD800 && c <= 0xDFFF) || std::trunc(c) != c) cannot("implode", in);
    put_code_point(out, static_cast<uint32_t>(c));
  }
  return value(out);
}

value toboolean_of(const value& in) {
  if (in.is_bool()) return in;
  if (in.is_string() && (view(in) == "true" || view(in) == "false")) return value(view(in) == "true");
  cannot("toboolean", in);
}

// Where `x` stands in the input: code points into a string, places in an
// array, as gojq counts them, overlapping.
value indices_of(const value& in, const value& x) {
  if (in.is_null()) return nullptr;
  array out;
  if (in.is_string()) {
    const auto text = view(in);
    const auto part = text_for("indices", x);
    if (part.empty()) return nullptr;
    const auto bounds = characters(text);
    for (size_t i = 0; i + 1 < bounds.size(); ++i) {
      if (text.substr(bounds[i]).starts_with(part)) out.emplace_back(static_cast<int64_t>(i));
    }
    return out;
  }
  const auto& items = array_of(in);
  if (x.is_array()) {
    const auto& part = x.get_array();
    if (part.empty()) return nullptr;
    for (size_t i = 0; i + part.size() <= items.size(); ++i) {
      bool all = true;
      for (size_t j = 0; all && j < part.size(); ++j) all = compare(items[i + j], part[j]) == 0;
      if (all) out.emplace_back(static_cast<int64_t>(i));
    }
    return out;
  }
  for (size_t i = 0; i < items.size(); ++i) {
    if (compare(items[i], x) == 0) out.emplace_back(static_cast<int64_t>(i));
  }
  return out;
}

value one_index(const value& in, const value& x, bool last) {
  const value all = indices_of(in, x);
  if (all.is_null() || all.get_array().empty()) return nullptr;
  return last ? all.get_array().back() : all.get_array().front();
}

value bsearch_of(const value& in, const value& target) {
  const auto& items = array_of(in);
  size_t low = 0;
  size_t high = items.size();
  while (low < high) {
    const size_t mid = low + (high - low) / 2;
    const auto order = compare(items[mid], target);
    if (order == 0) return static_cast<int64_t>(mid);
    if (order < 0)
      low = mid + 1;
    else
      high = mid;
  }
  return -1 - static_cast<int64_t>(low);
}

value transposed(const value& in) {
  size_t most = 0;
  for (const auto& row : array_of(in)) most = std::max(most, array_of(row).size());
  array out;
  for (size_t j = 0; j < most; ++j) {
    array column;
    for (const auto& row : in.get_array()) column.push_back(j < row.get_array().size() ? row.get_array()[j] : value(nullptr));
    out.emplace_back(std::move(column));
  }
  return out;
}

// Every choice of one item from each, the last changing fastest, counted
// rather than recursed, so many lists are no deeper.
bool combined(const array& lists, const Emit& emit) {
  std::vector<array> choices;
  for (const auto& each : lists) {
    array items;
    (void)each_item(each, [&items](const value& v) {
      items.push_back(v);
      return true;
    });
    if (items.empty()) return true;
    choices.push_back(std::move(items));
  }
  std::vector<size_t> at(choices.size(), 0);
  for (;;) {
    array made;
    for (size_t i = 0; i < choices.size(); ++i) made.push_back(choices[i][at[i]]);
    if (!emit(made)) return false;
    size_t i = choices.size();
    while (i > 0 && ++at[i - 1] == choices[i - 1].size()) at[--i] = 0;
    if (i == 0) return true;
  }
}

// `walk(f)`: f on each value once what it holds has been walked; an object's
// value keeps f's first result, or goes when f gives none.
bool walk_over(const Node& f, const value& v, const Scope* scope, const Emit& emit) {
  value made = v;
  if (v.is_object()) {
    object out;
    for (const auto& each : v.get_object()) {
      (void)walk_over(f, each.value(), scope, [&](const value& r) {
        out[each.key()] = r;
        return false;
      });
    }
    made = std::move(out);
  } else if (v.is_array()) {
    array out;
    for (const auto& each : v.get_array()) {
      (void)walk_over(f, each, scope, [&](const value& r) {
        out.push_back(r);
        return true;
      });
    }
    made = std::move(out);
  }
  bounded(made, scope->machine->limits);
  return run(f, made, scope, emit);
}

// A step of a loop: a value to give, a value to visit, or what went wrong
// where the loop stood, raised in its place.
struct Step {
  value v;
  bool give = false;
  std::exception_ptr failed;
};
using Visit = std::function<void(const value&, std::vector<Step>&)>;

// The filters jq defines by recursion on their own results (recurse, repeat,
// while, until), run as a loop over a stack of steps, so a long one is no
// deeper. Each visit lists what it gives and what it visits next, in order.
bool looped(const value& start, const Visit& visit, const Emit& emit) {
  std::vector<Step> stack;
  stack.push_back({start, false, nullptr});
  std::vector<Step> made;
  while (!stack.empty()) {
    Step at = std::move(stack.back());
    stack.pop_back();
    if (at.failed) std::rethrow_exception(at.failed);
    if (at.give) {
      if (!emit(at.v)) return false;
      continue;
    }
    made.clear();
    visit(at.v, made);
    for (auto each = made.rbegin(); each != made.rend(); ++each) stack.push_back(std::move(*each));
  }
  return true;
}

// Each result of `node` on `in` to `each`; what goes wrong stops it there,
// to be raised after what came before it.
void gathered(const Node& node, const value& in, const Scope* scope, std::vector<Step>& out, const std::function<void(const value&)>& each) {
  try {
    (void)run(node, in, scope, [&each](const value& v) {
      each(v);
      return true;
    });
  } catch (...) {
    out.push_back({nullptr, false, std::current_exception()});
  }
}

void visit_next(const value& v, std::vector<Step>& out) { out.push_back({v, false, nullptr}); }

bool counted(const Call& c, const char* name, const std::function<bool(double, const Node&)>& then) {
  return c.with(0, [&](const value& n) {
    const double count = number_of(n);
    if (count < 0)
      throw JqError(std::string(name) + (std::string_view(name) == "nth" ? " doesn't support negative indices" : " doesn't support negative count"));
    return then(count, c.argument(1));
  });
}

// `any(gen; cond)` and `all(gen; cond)`, stopping at the first that settles it.
bool any_or_all_of(const Call& c, bool any) {
  bool found = false;
  (void)c.with(0, [&](const value& each) {
    (void)run(c.argument(1), each, c.scope, [&](const value& v) {
      found = truthy(v) == any;
      return !found;
    });
    return !found;
  });
  return c.emit(found == any);
}

bool joined(const Call& c, const value& index, const value& row, const Emit& then) {
  return run(c.argument(2), row, c.scope, [&](const value& key) {
    array pair;
    pair.push_back(row);
    pair.push_back(jq_index(index, key));
    return then(pair);
  });
}

const std::map<std::string, Function, std::less<>>& functions() {
  static const std::map<std::string, Function, std::less<>> all{
      {"add/0",
       [](const Call& c) {
         array items;
         (void)each_item(c.in, [&items](const value& each) {
           items.push_back(each);
           return true;
         });
         return c.emit(sum(items));
       }},
      {"add/1", [](const Call& c) { return c.emit(sum(collected(c.argument(0), c.in, c.scope))); }},
      {"all/0", [](const Call& c) { return any_or_all(c, false); }},
      {"all/1", [](const Call& c) { return any_or_all(c, false); }},
      {"any/0", [](const Call& c) { return any_or_all(c, true); }},
      {"any/1", [](const Call& c) { return any_or_all(c, true); }},
      {"arrays/0", only([](const value& v) { return v.is_array(); })},
      {"ascii_downcase/0", simple([](const value& in) { return cased(in, 'A', 'a'); })},
      {"ascii_upcase/0", simple([](const value& in) { return cased(in, 'a', 'A'); })},
      {"booleans/0", only([](const value& v) { return v.is_bool(); })},
      {"ceil/0", simple([](const value& in) { return number(std::ceil(number_of(in))); })},
      {"del/1", [](const Call& c) { return c.emit(delpaths_of(c.in, located_paths(c.argument(0), c.in, c.scope), c.limits())); }},
      {"delpaths/1", [](const Call& c) { return c.with(0, [&](const value& paths) { return c.emit(delpaths_of(c.in, array_of(paths), c.limits())); }); }},
      {"contains/1", simple([](const value& in, const value& what) { return value(contains(in, what)); })},
      {"empty/0", [](const Call&) { return true; }},
      {"endswith/1", simple([](const value& in, const value& by) { return value(string_of(in).ends_with(string_of(by))); })},
      {"error/0", [](const Call& c) -> bool { throw JqError("error: " + plain(c.in), c.in); }},
      {"error/1", [](const Call& c) { return c.with(0, [](const value& v) -> bool { throw JqError("error: " + plain(v), v); }); }},
      {"first/0", simple([](const value& in) { return index(in, int64_t{0}); })},
      {"first/1", limited(true)},
      {"flatten/0", simple([](const value& in) {
         array out;
         flatten(out, array_of(in), std::numeric_limits<double>::infinity());
         return value(out);
       })},
      {"flatten/1", simple([](const value& in, const value& levels) {
         array out;
         flatten(out, array_of(in), number_of(levels));
         return value(out);
       })},
      {"floor/0", simple([](const value& in) { return number(std::floor(number_of(in))); })},
      {"fromstream/1",
       [](const Call& c) {
         value made = nullptr;
         bool whole = false;
         return c.with(0, [&](const value& event) {
           if (std::exchange(whole, false)) made = nullptr;
           const auto& path = event_path(event);
           if (event.get_array().size() >= 2) {
             whole = path.empty();
             made = set_at(made, path, event.get_array()[1], c.limits());
           } else {
             whole = path.size() == 1;
           }
           return !whole || c.emit(made);
         });
       }},
      {"format/1", simple(format_of)},
      {"from_entries/0", simple([](const value& in) { return from_entries(in); })},
      {"fromjson/0", simple([](const value& in) { return parsed(utf8_of(string_of(in))); })},
      {"getpath/1", simple([](const value& in, const value& path) { return getpath_of(in, array_of(path)); })},
      {"group_by/1",
       [](const Call& c) {
         array out;
         const auto order = keyed(c.in, c.by(), c.scope);
         for (size_t i = 0; i < order.size(); ++i) {
           if (i == 0 || compare(order[i - 1].first, order[i].first) != 0) out.emplace_back(array());
           out.back().get_array().push_back(order[i].second);
         }
         return c.emit(out);
       }},
      {"has/1", simple([](const value& in, const value& key) { return value(has(in, key)); })},
      {"in/1", simple([](const value& in, const value& of) { return value(has(of, in)); })},
      {"inside/1", simple([](const value& in, const value& of) { return value(contains(of, in)); })},
      {"iterables/0", only([](const value& v) { return v.is_array() || v.is_object(); })},
      {"join/1", simple([](const value& in, const value& by) {
         std::string out;
         bool first = true;
         for (const auto& each : array_of(in)) {
           if (each.is_array() || each.is_object()) throw JqError("cannot join: " + named(each));
           if (!std::exchange(first, false)) out += string_of(by);
           if (!each.is_null()) out += plain(each);
         }
         return value(out);
       })},
      {"keys/0", simple([](const value& in) {
         array out;
         if (in.is_object())
           for (const auto key : keys_of(in.get_object())) out.emplace_back(key);
         else
           for (size_t i = 0; i < array_of(in).size(); ++i) out.emplace_back(static_cast<int64_t>(i));
         return value(out);
       })},
      {"last/0", simple([](const value& in) { return index(in, int64_t{-1}); })},
      {"length/0", simple(length)},
      {"limit/2", limited(false)},
      {"ltrim/0", simple([](const value& in) { return value(trim(string_of(in), true, false)); })},
      {"match/1", matching(whole_of, false)},
      {"match/2", matching(whole_of, false)},
      {"test/1", [](const Call& c) {
         return c.with(0, [&](const value& given) {
           const auto [re, flags] = pattern_of(given);
           return tested(c, re, flags);
         });
       }},
      {"test/2", [](const Call& c) { return c.with(0, [&](const value& re) { return c.with(1, [&](const value& flags) { return tested(c, re, flags); }); }); }},
      {"capture/1", matching(captured_of, false)},
      {"capture/2", matching(captured_of, false)},
      {"scan/1", matching(scanned_of, true)},
      {"scan/2", matching(scanned_of, true)},
      {"splits/1", [](const Call& c) { return c.with(0, [&](const value& re) { return split_by(c, re, nullptr); }); }},
      {"splits/2", [](const Call& c) { return c.with(0, [&](const value& re) { return c.with(1, [&](const value& flags) { return split_by(c, re, flags); }); }); }},
      {"split/2", [](const Call& c) {
         return c.with(0, [&](const value& re) {
           return c.with(1, [&](const value& flags) {
             array out;
             const Emit collect = [&out](const value& v) {
               out.push_back(v);
               return true;
             };
             (void)split_by(Call{c.node, c.in, c.scope, collect}, re, flags);
             return c.emit(out);
           });
         });
       }},
      {"sub/2", substitution(false)},
      {"sub/3", substitution(false)},
      {"gsub/2", substitution(true)},
      {"gsub/3", substitution(true)},
      {"ltrimstr/1", simple([](const value& in, const value& by) {
         const bool there = in.is_string() && by.is_string() && view(in).starts_with(view(by));
         return there ? value(view(in).substr(view(by).size())) : in;
       })},
      {"map/1",
       [](const Call& c) {
         array out;
         (void)each_item(c.in, [&](const value& each) {
           for (auto& made : collected(c.argument(0), each, c.scope)) out.push_back(std::move(made));
           return true;
         });
         return c.emit(out);
       }},
      {"map_values/1",
       [](const Call& c) {
         const auto first = [&](const value& each, const std::function<void(const value&)>& keep) {
           (void)run(c.argument(0), each, c.scope, [&](const value& v) {
             keep(v);
             return false;
           });
         };
         if (c.in.is_object()) {
           object out;
           for (const auto& each : c.in.get_object()) first(each.value(), [&](const value& v) { out[each.key()] = v; });
           return c.emit(out);
         }
         array out;
         for (const auto& each : array_of(c.in)) first(each, [&](const value& v) { out.push_back(v); });
         return c.emit(out);
       }},
      {"max/0", extreme(true)},
      {"max_by/1", extreme(true)},
      {"min/0", extreme(false)},
      {"min_by/1", extreme(false)},
      {"not/0", simple([](const value& in) { return value(!truthy(in)); })},
      {"nulls/0", only([](const value& v) { return v.is_null(); })},
      {"numbers/0", only([](const value& v) { return v.is_number(); })},
      {"objects/0", only([](const value& v) { return v.is_object(); })},
      {"path/1", [](const Call& c) { return trace(c.argument(0), {c.in, array()}, c.scope, [&](const Located& each) { return c.emit(each.path); }); }},
      {"paths/0", [](const Call& c) { return descend_paths({c.in, array()}, [&](const Located& each) { return each.path.empty() || c.emit(each.path); }); }},
      {"paths/1",
       [](const Call& c) {
         return descend_paths({c.in, array()}, [&](const Located& each) {
           return each.path.empty() || run(c.argument(0), each.at, c.scope, [&](const value& v) { return !truthy(v) || c.emit(each.path); });
         });
       }},
      {"pick/1",
       [](const Call& c) {
         value out = nullptr;
         for (const auto& path : located_paths(c.argument(0), c.in, c.scope)) out = set_at(out, path.get_array(), getpath_of(c.in, path.get_array()), c.limits());
         return c.emit(out);
       }},
      {"range/1", [](const Call& c) { return c.with(0, [&](const value& to) { return range(c, 0, number_of(to), 1); }); }},
      {"range/2",
       [](const Call& c) {
         return c.with(0, [&](const value& from) { return c.with(1, [&](const value& to) { return range(c, number_of(from), number_of(to), 1); }); });
       }},
      {"range/3",
       [](const Call& c) {
         return c.with(0, [&](const value& from) {
           return c.with(1,
                         [&](const value& to) { return c.with(2, [&](const value& by) { return range(c, number_of(from), number_of(to), number_of(by)); }); });
         });
       }},
      {"recurse/0", [](const Call& c) { return descend(c.in, c.emit); }},
      {"reverse/0", simple([](const value& in) {
         if (in.is_null()) return value(array());
         if (in.is_string()) {
           const auto bounds = characters(view(in));
           std::string out;
           for (size_t i = bounds.size() - 1; i > 0; --i) out += view(in).substr(bounds[i - 1], bounds[i] - bounds[i - 1]);
           return value(out);
         }
         array out;
         for (size_t i = array_of(in).size(); i > 0; --i) out.push_back(in.get_array()[i - 1]);
         return value(out);
       })},
      {"round/0", simple([](const value& in) { return number(std::round(number_of(in))); })},
      {"rtrim/0", simple([](const value& in) { return value(trim(string_of(in), false, true)); })},
      {"rtrimstr/1", simple([](const value& in, const value& by) {
         const bool there = in.is_string() && by.is_string() && view(in).ends_with(view(by));
         return there ? value(view(in).substr(0, view(in).size() - view(by).size())) : in;
       })},
      {"scalars/0", only([](const value& v) { return !v.is_array() && !v.is_object(); })},
      {"select/1", [](const Call& c) { return c.with(0, [&](const value& wanted) { return !truthy(wanted) || c.emit(c.in); }); }},
      {"setpath/2",
       [](const Call& c) {
         return c.with(0, [&](const value& path) { return c.with(1, [&](const value& to) { return c.emit(set_at(c.in, array_of(path), to, c.limits())); }); });
       }},
      {"sort/0", sorted()},
      {"sort_by/1", sorted()},
      {"split/1", simple([](const value& in, const value& by) { return arithmetic('/', value(string_of(in)), value(string_of(by))); })},
      {"startswith/1", simple([](const value& in, const value& by) { return value(string_of(in).starts_with(string_of(by))); })},
      {"strings/0", only([](const value& v) { return v.is_string(); })},
      {"to_entries/0", simple(entries)},
      {"tojson/0", simple([](const value& in) { return value(text_of(in)); })},
      {"tonumber/0", simple([](const value& in) {
         if (in.is_number()) return in;
         const auto got = dannan::json::parse(string_of(in));
         if (!got || !got->is_number()) throw JqError("cannot be read as a number: " + named(in));
         return *got;
       })},
      {"tostream/0", [](const Call& c) { return streamed({c.in, array()}, c.emit); }},
      {"tostring/0", simple([](const value& in) { return value(plain(in)); })},
      {"trim/0", simple([](const value& in) { return value(trim(string_of(in), true, true)); })},
      {"truncate_stream/1",
       [](const Call& c) {
         (void)number_of(c.in);
         return run(c.argument(0), nullptr, c.scope, [&](const value& event) {
           if (static_cast<double>(event_path(event).size()) <= as_double(c.in)) return true;
           array out = event.get_array();
           out[0] = slice(out[0], c.in, nullptr);
           return c.emit(out);
         });
       }},
      {"type/0", simple([](const value& in) { return value(type_of(in)); })},
      {"unique/0", unique()},
      {"unique_by/1", unique()},
      {"values/0", only([](const value& v) { return !v.is_null(); })},
      {"with_entries/1",
       [](const Call& c) {
         array out;
         const value held = entries(c.in);
         for (const auto& each : array_of(held))
           for (auto& made : collected(c.argument(0), each, c.scope)) out.push_back(std::move(made));
         return c.emit(from_entries(out));
       }},
      // Dates.
      {"gmtime/0", broken_down_in("gmtime", false)},
      {"localtime/0", broken_down_in("localtime", true)},
      {"mktime/0", made_time},
      {"strftime/1", writing("strftime", false)},
      {"strflocaltime/1", writing("strflocaltime", true)},
      {"strptime/1", [](const Call& c) { return c.with(0, [&](const value& format) { return c.emit(read_time(c.in, format, surroundings_of(c).zone)); }); }},
      {"now/0", now},
      {"todate/0", [](const Call& c) { return c.emit(written("strftime", c.in, value(iso8601_written), false, surroundings_of(c).zone)); }},
      {"todateiso8601/0", [](const Call& c) { return c.emit(written("strftime", c.in, value(iso8601_written), false, surroundings_of(c).zone)); }},
      {"fromdate/0", from_iso8601},
      {"fromdateiso8601/0", from_iso8601},
      // The C library's mathematics.
      {"acos/0", math("acos", [](double x) { return std::acos(x); })},
      {"acosh/0", math("acosh", [](double x) { return std::acosh(x); })},
      {"asin/0", math("asin", [](double x) { return std::asin(x); })},
      {"asinh/0", math("asinh", [](double x) { return std::asinh(x); })},
      {"atan/0", math("atan", [](double x) { return std::atan(x); })},
      {"atanh/0", math("atanh", [](double x) { return std::atanh(x); })},
      {"cbrt/0", math("cbrt", cbrt_of)},
      {"cos/0", math("cos", [](double x) { return std::cos(x); })},
      {"cosh/0", math("cosh", [](double x) { return std::cosh(x); })},
      {"erf/0", math("erf", [](double x) { return std::erf(x); })},
      {"erfc/0", math("erfc", [](double x) { return std::erfc(x); })},
      {"exp/0", math("exp", [](double x) { return std::exp(x); })},
      {"exp10/0", math("exp10", [](double x) { return std::pow(10.0, x); })},
      {"exp2/0", math("exp2", [](double x) { return std::exp2(x); })},
      {"expm1/0", math("expm1", [](double x) { return std::expm1(x); })},
      {"fabs/0", math("fabs", [](double x) { return std::fabs(x); })},
      {"gamma/0", math("gamma", [](double x) { return std::lgamma(x); })},
      {"j0/0", math("j0", [](double x) { return ::j0(x); })},
      {"j1/0", math("j1", [](double x) { return ::j1(x); })},
      {"lgamma/0", math("lgamma", [](double x) { return std::lgamma(x); })},
      {"log/0", math("log", [](double x) { return std::log(x); })},
      {"log10/0", math("log10", [](double x) { return std::log10(x); })},
      {"log1p/0", math("log1p", [](double x) { return std::log1p(x); })},
      {"log2/0", math("log2", [](double x) { return std::log2(x); })},
      {"logb/0", math("logb", [](double x) { return std::logb(x); })},
      {"nearbyint/0", math("nearbyint", [](double x) { return std::nearbyint(x); })},
      {"rint/0", math("rint", [](double x) { return std::rint(x); })},
      {"significand/0", math("significand", significand_of)},
      {"sin/0", math("sin", [](double x) { return std::sin(x); })},
      {"sinh/0", math("sinh", [](double x) { return std::sinh(x); })},
      {"sqrt/0", math("sqrt", [](double x) { return std::sqrt(x); })},
      {"tan/0", math("tan", [](double x) { return std::tan(x); })},
      {"tanh/0", math("tanh", [](double x) { return std::tanh(x); })},
      {"tgamma/0", math("tgamma", [](double x) { return std::tgamma(x); })},
      {"trunc/0", math("trunc", [](double x) { return std::trunc(x); })},
      {"y0/0", math("y0", [](double x) { return ::y0(x); })},
      {"y1/0", math("y1", [](double x) { return ::y1(x); })},
      {"atan2/2", math("atan2", [](double y, double x) { return std::atan2(y, x); })},
      {"copysign/2", math("copysign", [](double x, double y) { return std::copysign(x, y); })},
      {"drem/2", math("drem", [](double x, double y) { return std::remainder(x, y); })},
      {"fdim/2", math("fdim", [](double x, double y) { return std::fdim(x, y); })},
      {"fmax/2", math("fmax", [](double x, double y) { return std::fmax(x, y); })},
      {"fmin/2", math("fmin", [](double x, double y) { return std::fmin(x, y); })},
      {"fmod/2", math("fmod", [](double x, double y) { return std::fmod(x, y); })},
      {"hypot/2", math("hypot", [](double x, double y) { return std::hypot(x, y); })},
      {"jn/2", math("jn", [](double n, double x) { return ::jn(exponent(n), x); })},
      {"ldexp/2", math("ldexp", [](double x, double e) { return std::ldexp(x, exponent(e)); })},
      {"nextafter/2", math("nextafter", [](double x, double y) { return std::nextafter(x, y); })},
      {"nexttoward/2", math("nexttoward", [](double x, double y) { return std::nexttoward(x, static_cast<long double>(y)); })},
      {"pow/2", math("pow", [](double x, double y) { return std::pow(x, y); })},
      {"remainder/2", math("remainder", [](double x, double y) { return std::remainder(x, y); })},
      {"scalb/2", math("scalb", [](double x, double e) { return std::ldexp(x, exponent(e)); })},
      {"scalbln/2", math("scalbln", [](double x, double e) { return std::ldexp(x, exponent(e)); })},
      {"yn/2", math("yn", [](double n, double x) { return ::yn(exponent(n), x); })},
      {"fma/3",
       [](const Call& c) {
         return c.with(2, [&](const value& z) {
           return c.with(1, [&](const value& y) {
             return c.with(0, [&](const value& x) { return c.emit(number(std::fma(real("fma", x), real("fma", y), real("fma", z)))); });
           });
         });
       }},
      {"frexp/0", simple([](const value& in) {
         int e = 0;
         const double m = std::frexp(real("frexp", in), &e);
         array out;
         out.push_back(number(m));
         out.push_back(value(static_cast<int64_t>(e)));
         return value(out);
       })},
      {"modf/0", simple([](const value& in) {
         double whole = 0;
         const double part = std::modf(real("modf", in), &whole);
         array out;
         out.push_back(number(part));
         out.push_back(number(whole));
         return value(out);
       })},
      {"abs/0", simple(abs_of)},
      {"infinite/0", [](const Call& c) { return c.emit(value(std::numeric_limits<double>::infinity())); }},
      {"nan/0", [](const Call& c) { return c.emit(value(std::numeric_limits<double>::quiet_NaN())); }},
      {"isinfinite/0", simple([](const value& in) { return value(std::isinf(real("isinfinite", in))); })},
      {"isnan/0", simple([](const value& in) { return value(std::isnan(real("isnan", in))); })},
      {"isnormal/0", simple([](const value& in) { return value(std::isnormal(real("isnormal", in))); })},
      {"isfinite/0", simple([](const value& in) { return value(!std::isinf(real("isfinite", in))); })},
      {"finites/0", [](const Call& c) {
         const double x = real("isinfinite", c.in);
         return std::isinf(x) || std::isnan(x) || c.emit(c.in);
       }},
      {"normals/0", [](const Call& c) { return !std::isnormal(real("isnormal", c.in)) || c.emit(c.in); }},
      // The loops.
      {"recurse/1", [](const Call& c) {
         return looped(c.in, [&](const value& v, std::vector<Step>& out) {
           out.push_back({v, true, nullptr});
           gathered(c.argument(0), v, c.scope, out, [&](const value& next) { visit_next(next, out); });
         }, c.emit);
       }},
      {"recurse/2", [](const Call& c) {
         return looped(c.in, [&](const value& v, std::vector<Step>& out) {
           out.push_back({v, true, nullptr});
           gathered(c.argument(0), v, c.scope, out, [&](const value& next) {
             (void)run(c.argument(1), next, c.scope, [&](const value& wanted) {
               if (truthy(wanted)) visit_next(next, out);
               return true;
             });
           });
         }, c.emit);
       }},
      {"repeat/1", [](const Call& c) {
         return looped(c.in, [&](const value& v, std::vector<Step>& out) {
           out.push_back({v, true, nullptr});
           gathered(c.argument(0), v, c.scope, out, [&](const value& next) { visit_next(next, out); });
         }, c.emit);
       }},
      {"while/2", [](const Call& c) {
         return looped(c.in, [&](const value& v, std::vector<Step>& out) {
           gathered(c.argument(0), v, c.scope, out, [&](const value& holds) {
             if (!truthy(holds)) return;
             out.push_back({v, true, nullptr});
             gathered(c.argument(1), v, c.scope, out, [&](const value& next) { visit_next(next, out); });
           });
         }, c.emit);
       }},
      {"until/2", [](const Call& c) {
         return looped(c.in, [&](const value& v, std::vector<Step>& out) {
           gathered(c.argument(0), v, c.scope, out, [&](const value& done) {
             if (truthy(done)) {
               out.push_back({v, true, nullptr});
               return;
             }
             gathered(c.argument(1), v, c.scope, out, [&](const value& next) { visit_next(next, out); });
           });
         }, c.emit);
       }},
      // Streams.
      {"skip/2", [](const Call& c) {
         return counted(c, "skip", [&](double count, const Node& from) {
           double seen = 0;
           return run(from, c.in, c.scope, [&](const value& v) { return seen++ < count || c.emit(v); });
         });
       }},
      {"nth/2", [](const Call& c) {
         return counted(c, "nth", [&](double at, const Node& from) {
           bool more = true;
           double seen = 0;
           (void)run(from, c.in, c.scope, [&](const value& v) {
             if (seen++ < at) return true;
             more = c.emit(v);
             return false;
           });
           return more;
         });
       }},
      {"nth/1", simple([](const value& in, const value& at) { return jq_index(in, at); })},
      {"last/1", [](const Call& c) {
         std::optional<value> last;
         (void)c.with(0, [&last](const value& v) {
           last = v;
           return true;
         });
         return !last || c.emit(*last);
       }},
      {"isempty/1", [](const Call& c) {
         bool any = false;
         (void)c.with(0, [&any](const value&) {
           any = true;
           return false;
         });
         return c.emit(!any);
       }},
      {"all/2", [](const Call& c) { return any_or_all_of(c, false); }},
      {"any/2", [](const Call& c) { return any_or_all_of(c, true); }},
      {"walk/1", [](const Call& c) { return walk_over(c.argument(0), c.in, c.scope, c.emit); }},
      {"combinations/0", [](const Call& c) { return combined(array_of(c.in), c.emit); }},
      {"combinations/1", [](const Call& c) {
         return c.with(0, [&](const value& n) {
           array lists;
           for (double i = 0; i < number_of(n); ++i) lists.push_back(c.in);
           return combined(lists, c.emit);
         });
       }},
      {"transpose/0", simple(transposed)},
      // The environment, the error stream and halting.
      {"env/0", [](const Call& c) { return c.emit(environment(c)); }},
      {"input_filename/0", [](const Call& c) { return c.emit(nullptr); }},
      {"debug/0", told},
      {"debug/1", told},
      {"stderr/0", told},
      {"halt/0", [](const Call&) -> bool { throw JqHalted{0}; }},
      {"halt_error/0", [](const Call& c) -> bool { halt_with(c, int64_t{5}); }},
      {"halt_error/1", [](const Call& c) { return c.with(0, [&c](const value& status) -> bool { halt_with(c, status); }); }},
      {"builtins/0", [](const Call& c) { return c.emit(builtins()); }},
      {"modulemeta/0", simple(module_meta)},
      // Search.
      {"bsearch/1", simple(bsearch_of)},
      {"indices/1", simple(indices_of)},
      {"index/1", simple([](const value& in, const value& x) { return one_index(in, x, false); })},
      {"rindex/1", simple([](const value& in, const value& x) { return one_index(in, x, true); })},
      // The SQL-like ones.
      {"IN/1", [](const Call& c) {
         bool found = false;
         (void)c.with(0, [&](const value& v) { return !(found = compare(v, c.in) == 0); });
         return c.emit(found);
       }},
      {"IN/2", [](const Call& c) {
         bool found = false;
         (void)c.with(0, [&](const value& a) {
           (void)c.with(1, [&](const value& b) { return !(found = compare(a, b) == 0); });
           return !found;
         });
         return c.emit(found);
       }},
      {"INDEX/1", [](const Call& c) {
         object out;
         (void)each_item(c.in, [&](const value& row) {
           return run(c.argument(0), row, c.scope, [&](const value& key) {
             out[plain(key)] = row;
             return true;
           });
         });
         return c.emit(out);
       }},
      {"INDEX/2", [](const Call& c) {
         object out;
         (void)c.with(0, [&](const value& row) {
           return run(c.argument(1), row, c.scope, [&](const value& key) {
             out[plain(key)] = row;
             return true;
           });
         });
         return c.emit(out);
       }},
      {"JOIN/2", [](const Call& c) {
         return c.with(0, [&](const value& index) {
           array out;
           (void)each_item(c.in, [&](const value& row) {
             return run(c.argument(1), row, c.scope, [&](const value& key) {
               array pair;
               pair.push_back(row);
               pair.push_back(jq_index(index, key));
               out.emplace_back(std::move(pair));
               return true;
             });
           });
           return c.emit(out);
         });
       }},
      {"JOIN/3", [](const Call& c) {
         return c.with(0, [&](const value& index) {
           return c.with(1, [&](const value& row) { return joined(c, index, row, c.emit); });
         });
       }},
      {"JOIN/4", [](const Call& c) {
         return c.with(0, [&](const value& index) {
           return c.with(1, [&](const value& row) {
             return joined(c, index, row, [&](const value& pair) { return run(c.argument(3), pair, c.scope, c.emit); });
           });
         });
       }},
      // The strings'.
      {"utf8bytelength/0", simple([](const value& in) { return value(static_cast<int64_t>(text_for("utf8bytelength", in).size())); })},
      {"explode/0", simple(explode_of)},
      {"implode/0", simple(implode_of)},
      {"toboolean/0", simple(toboolean_of)},
      {"trimstr/1", simple([](const value& in, const value& by) {
         if (!in.is_string() || !by.is_string()) return in;
         std::string_view text = view(in);
         if (text.starts_with(view(by))) text.remove_prefix(view(by).size());
         if (text.ends_with(view(by))) text.remove_suffix(view(by).size());
         return value(text);
       })},
  };
  return all;
}

// The functions that only hand on values there are already. What any other
// gives may hold them a level deeper, and is measured.
bool hands_on(std::string_view name) {
  static constexpr std::array<std::string_view, 25> all{"arrays/0",  "booleans/0", "debug/0",  "debug/1",   "first/1",   "iterables/0", "last/1",
                                                        "limit/2",   "normals/0",  "nth/2",    "nulls/0",   "numbers/0", "objects/0",   "recurse/0",
                                                        "recurse/1", "recurse/2",  "repeat/1", "scalars/0", "select/1",  "skip/2",      "stderr/0",
                                                        "strings/0", "until/2",    "values/0", "while/2"};
  return std::binary_search(all.begin(), all.end(), name);
}

bool build(const Node& node, size_t at, object made, const value& in, const Scope* scope, const Emit& emit) {
  if (at == node.kids.size()) return emit(made);
  return run(*node.kids[at], in, scope, [&](const value& key) {
    if (!key.is_string()) expected("a string for an object's key", key);
    return run(*node.kids[at + 1], in, scope, [&](const value& held) {
      object next = made;
      next[view(key)] = held;
      return build(node, at + 2, std::move(next), in, scope, emit);
    });
  });
}

// A string about its filters, whose first `left` are still to be run: gojq
// adds the parts, and an addition runs its right side first.
bool fill(const Node& node, size_t left, const std::string& after, const value& in, const Scope* scope, const Emit& emit) {
  const std::string made = node.parts[left] + after;
  if (left == 0) return emit(value(made));
  return run(*node.kids[left - 1], in, scope, [&](const value& v) {
    const value text = node.name.empty() ? value(plain(v)) : formatted(node.name, v);
    return fill(node, left - 1, std::string(view(text)) + made, in, scope, emit);
  });
}

// --- Patterns ---

using Bound = std::function<bool(const Scope*)>;
// What runs where a pattern has bound its variables, giving its results on.
template <class Item>
using Body = std::function<bool(const Scope*, const std::function<bool(const Item&)>&)>;

bool destructure(const Node& pattern, const value& v, const value& in, const Scope* scope, const Bound& then);

bool elements(const Node& pattern, size_t at, const value& v, const value& in, const Scope* scope, const Bound& then) {
  if (at == pattern.kids.size()) return then(scope);
  if (!v.is_array() && !v.is_null()) throw JqError("cannot index " + std::string(type_of(v)) + " with number");
  const value item = index(v, static_cast<int64_t>(at));
  return destructure(*pattern.kids[at], item, in, scope, [&](const Scope* inner) { return elements(pattern, at + 1, v, in, inner, then); });
}

// A key's filter runs on the value the pattern was given to take apart, and
// sees the variables bound before it.
bool fields(const Node& pattern, size_t at, const value& v, const value& in, const Scope* scope, const Bound& then) {
  if (at == pattern.kids.size()) return then(scope);
  return run(*pattern.kids[at], in, scope, [&](const value& key) {
    if (!key.is_string()) throw JqError("cannot index " + std::string(type_of(v)) + " with " + named(key));
    const value item = index(v, key);
    const auto rest = [&](const Scope* inner) {
      const Bound next = [&](const Scope* after) { return fields(pattern, at + 3, v, in, after, then); };
      return pattern.kids[at + 2] ? destructure(*pattern.kids[at + 2], item, in, inner, next) : next(inner);
    };
    if (!pattern.kids[at + 1]) return rest(scope);
    const Scope bound = variable(pattern.kids[at + 1]->name, item, scope);
    return rest(&bound);
  });
}

bool destructure(const Node& pattern, const value& v, const value& in, const Scope* scope, const Bound& then) {
  if (pattern.kind == Kind::pattern_array) return elements(pattern, 0, v, in, scope, then);
  if (pattern.kind == Kind::pattern_object) return fields(pattern, 0, v, in, scope, then);
  const Scope bound = variable(pattern.name, v, scope);
  return then(&bound);
}

// With alternatives, every variable of every one is bound, null until its own
// pattern binds it, and each is tried while the one before fails, in its
// pattern or its body, before a result of its own has gone on.
template <class Item>
bool alternatives(const Node& patterns, size_t at, const value& none, const value& v, const value& in, const Scope* scope, const Body<Item>& body,
                  const std::function<bool(const Item&)>& emit) {
  if (at < patterns.parts.size()) {
    const Scope bound = variable(patterns.parts[at], none, scope);
    return alternatives<Item>(patterns, at + 1, none, v, in, &bound, body, emit);
  }
  for (size_t i = 0;; ++i) {
    const auto attempt = [&](const std::function<bool(const Item&)>& then) {
      return destructure(*patterns.kids[i], v, in, scope, [&](const Scope* inner) { return body(inner, then); });
    };
    if (i + 1 == patterns.kids.size()) return attempt(emit);
    std::exception_ptr past;
    bool more = true;
    bool failed = false;
    try {
      (void)attempt([&](const Item& result) {
        try {
          more = emit(result);
        } catch (...) {
          past = std::current_exception();
          more = false;
        }
        return more;
      });
    } catch (const JqError&) {
      failed = !past;
    }
    if (past) std::rethrow_exception(past);
    if (!failed || !more) return more;
  }
}

template <class Item>
bool bind_patterns(const Node& patterns, const value& v, const value& in, const Scope* scope, const Body<Item>& body,
                   const std::function<bool(const Item&)>& emit) {
  const value none = nullptr;
  return alternatives<Item>(patterns, 0, none, v, in, scope, body, emit);
}

// --- Definitions ---

// Binds a definition's parameters, each argument to run where it was
// written, and runs its body; a `$` parameter is also bound to each value of
// its argument, in order.
bool enter(const Node& def, const Node& call, size_t at, const Scope* inner, const value& in, const Scope* caller, const Bound& then) {
  if (at == call.kids.size()) return then(inner);
  const Scope filter{def.parts[2 * at], nullptr, nullptr, call.kids[at].get(), caller, inner, inner->machine};
  if (def.parts[2 * at + 1].empty()) return enter(def, call, at + 1, &filter, in, caller, then);
  return run(*call.kids[at], in, caller, [&](const value& v) {
    const Scope bound = variable(def.parts[2 * at + 1], v, &filter);
    return enter(def, call, at + 1, &bound, in, caller, then);
  });
}

bool holds(std::string_view op, const value& a, const value& b) {
  const int order = compare(a, b);
  if (op == "==") return order == 0;
  if (op == "!=") return order != 0;
  if (op == "<") return order < 0;
  if (op == "<=") return order <= 0;
  return op == ">" ? order > 0 : order >= 0;
}

// `=` and `op=` set each path to what their right side, run on the input,
// gives, one result for each of its values; `|=` runs its right side on each
// path's value and keeps its first result, deleting a path it gives none.
bool assign(const Node& node, const value& in, const Scope* scope, const Emit& emit) {
  const JqLimits& limits = scope->machine->limits;
  const std::string_view op = node.name;
  if (op == "|=") {
    value out = in;
    for (const auto& path : located_paths(*node.kids[0], in, scope)) {
      std::optional<value> made;
      (void)run(*node.kids[1], getpath_of(out, path.get_array()), scope, [&made](const value& v) {
        made = v;
        return false;
      });
      array one;
      one.push_back(path);
      out = made ? set_at(out, path.get_array(), *made, limits) : delpaths_of(out, one, limits);
    }
    return emit(out);
  }
  std::optional<array> paths;
  return run(*node.kids[1], in, scope, [&](const value& given) {
    if (!paths) paths = located_paths(*node.kids[0], in, scope);
    value out = in;
    for (const auto& each : *paths) {
      const auto& path = each.get_array();
      value to = given;
      if (op == "//=") {
        value now = getpath_of(out, path);
        if (truthy(now)) to = std::move(now);
      } else if (op != "=") {
        to = operated(op[0], getpath_of(out, path), given, limits);
      }
      out = set_at(out, path, to, limits);
    }
    return emit(out);
  });
}

bool run(const Node& node, const value& in, const Scope* scope, const Emit& emit) {
  scope->machine->used.check();
  const auto kid = [&](size_t i) -> const Node& { return *node.kids[i]; };
  switch (node.kind) {
    case Kind::identity:
      return emit(in);
    case Kind::everything:
      return descend(in, emit);
    case Kind::literal:
      return emit(node.held);
    case Kind::variable:
      return emit(*found(scope, node.name).held);
    case Kind::text:
      return fill(node, node.kids.size(), "", in, scope, emit);
    case Kind::format:
      return emit(formatted(node.name, in));
    case Kind::index:
      return run(kid(0), in, scope, [&](const value& of) { return run(kid(1), in, scope, [&](const value& key) { return emit(index(of, key)); }); });
    case Kind::slice: {
      const auto bound = [&](size_t i, const Emit& then) { return node.kids[i] ? run(kid(i), in, scope, then) : then(nullptr); };
      return run(kid(0), in, scope, [&](const value& of) {
        return bound(2, [&](const value& to) { return bound(1, [&](const value& from) { return emit(slice(of, from, to)); }); });
      });
    }
    case Kind::iterate:
      return run(kid(0), in, scope, [&](const value& of) { return each_item(of, emit); });
    case Kind::collect: {
      const value made = node.kids.empty() ? array() : collected(kid(0), in, scope);
      bounded(made, scope->machine->limits);
      return emit(made);
    }
    case Kind::build:
      return build(node, 0, {}, in, scope, [&](const value& made) {
        bounded(made, scope->machine->limits);
        return emit(made);
      });
    case Kind::negate:
      return run(kid(0), in, scope, [&](const value& v) {
        if (!v.is_number()) throw JqError("cannot negate: " + named(v));
        return emit(arithmetic('-', int64_t{0}, v));
      });
    case Kind::pipe:
      return run(kid(0), in, scope, [&](const value& v) { return run(kid(1), v, scope, emit); });
    case Kind::comma:
      return run(kid(0), in, scope, emit) && run(kid(1), in, scope, emit);
    case Kind::otherwise: {
      bool any = false;
      const auto ignore = [](const JqError&) { return true; };
      const bool more = guarded(
          kid(0), in, scope,
          [&](const value& v) {
            if (!truthy(v)) return true;
            any = true;
            return emit(v);
          },
          ignore);
      return any ? more : run(kid(1), in, scope, emit);
    }
    case Kind::both:
    case Kind::either: {
      const bool settles = node.kind == Kind::either;
      return run(kid(0), in, scope, [&](const value& a) {
        return truthy(a) == settles ? emit(settles) : run(kid(1), in, scope, [&](const value& b) { return emit(truthy(b)); });
      });
    }
    case Kind::compare:
      return run(kid(1), in, scope, [&](const value& b) { return run(kid(0), in, scope, [&](const value& a) { return emit(holds(node.name, a, b)); }); });
    case Kind::arithmetic:
      return run(kid(1), in, scope, [&](const value& b) {
        return run(kid(0), in, scope, [&](const value& a) { return emit(operated(node.name[0], a, b, scope->machine->limits)); });
      });
    case Kind::assign:
      return assign(node, in, scope, emit);
    case Kind::attempt:
      return guarded(kid(0), in, scope, emit, [&](const JqError& error) { return !node.kids[1] || run(kid(1), error.value, scope, emit); });
    case Kind::choose:
      return run(kid(0), in, scope, [&](const value& v) {
        if (truthy(v)) return run(kid(1), in, scope, emit);
        return node.kids[2] ? run(kid(2), in, scope, emit) : emit(in);
      });
    case Kind::bind:
      return run(kid(0), in, scope, [&](const value& v) {
        return bind_patterns<value>(kid(1), v, in, scope, [&](const Scope* inner, const Emit& then) { return run(kid(2), in, inner, then); }, emit);
      });
    case Kind::call:
      if (hands_on(node.name)) return functions().at(node.name)({node, in, scope, emit});
      return functions().at(node.name)({node, in, scope, [&](const value& made) {
                                          bounded(made, scope->machine->limits);
                                          return emit(made);
                                        }});
    case Kind::invoke: {
      const Scope& named_here = found(scope, node.name);
      const Deeper deeper(*scope->machine);
      if (!named_here.def) return run(*named_here.body, in, named_here.closure, emit);
      return enter(*named_here.def, node, 0, &named_here, in, scope, [&](const Scope* inner) { return run(*named_here.def->kids[0], in, inner, emit); });
    }
    case Kind::define: {
      Scope defined{node.name, nullptr, &node, &kid(0), nullptr, scope, scope->machine};
      defined.closure = &defined;
      return run(kid(1), in, &defined, emit);
    }
    case Kind::label: {
      const Scope label{node.name, nullptr, nullptr, nullptr, nullptr, scope, scope->machine};
      try {
        return run(kid(0), in, &label, emit);
      } catch (const Broken& broken) {
        if (broken.label != &label) throw;
        return true;
      }
    }
    case Kind::breaking:
      throw Broken{&found(scope, node.name)};
    case Kind::reduce:
      // Each update's last result is the state; one with none leaves null.
      return run(kid(2), in, scope, [&](const value& start) {
        value state = start;
        (void)run(kid(0), in, scope, [&](const value& v) {
          value next = nullptr;
          (void)bind_patterns<value>(
              kid(1), v, in, scope, [&](const Scope* inner, const Emit& then) { return run(kid(3), state, inner, then); },
              [&](const value& made) {
                next = made;
                return true;
              });
          state = std::move(next);
          return true;
        });
        return emit(state);
      });
    case Kind::foreach:
      // Each update's every result is the state in turn, and is given on, or
      // what the extract makes of it.
      return run(kid(2), in, scope, [&](const value& start) {
        value state = start;
        return run(kid(0), in, scope, [&](const value& v) {
          return bind_patterns<value>(
              kid(1), v, in, scope,
              [&](const Scope* inner, const Emit& then) {
                const value current = state;
                return run(kid(3), current, inner, [&](const value& made) {
                  state = made;
                  const value now = state;
                  return node.kids[4] ? run(kid(4), now, inner, then) : then(now);
                });
              },
              emit);
        });
      });
    case Kind::patterns:
    case Kind::pattern_variable:
    case Kind::pattern_array:
    case Kind::pattern_object:
      break;  // taken apart by bind_patterns, never run
  }
  return true;
}

// What `path(f)` follows: the filters that name a place in their input. Any
// other gives values, which are refused as paths.
bool trace(const Node& node, const Located& in, const Scope* scope, const Trace& emit) {
  scope->machine->used.check();
  const auto kid = [&](size_t i) -> const Node& { return *node.kids[i]; };
  switch (node.kind) {
    case Kind::identity:
      return emit(in);
    case Kind::everything:
      return descend_paths(in, emit);
    case Kind::index:
      return trace(kid(0), in, scope,
                   [&](const Located& of) { return run(kid(1), in.at, scope, [&](const value& key) { return emit(along(of, key, index(of.at, key))); }); });
    case Kind::slice: {
      const auto bound = [&](size_t i, const Emit& then) { return node.kids[i] ? run(kid(i), in.at, scope, then) : then(nullptr); };
      return trace(kid(0), in, scope, [&](const Located& of) {
        return bound(2, [&](const value& to) {
          return bound(1, [&](const value& from) { return emit(along(of, object{{"start", from}, {"end", to}}, slice(of.at, from, to))); });
        });
      });
    }
    case Kind::iterate:
      return trace(kid(0), in, scope, [&](const Located& of) { return each_located(of, emit); });
    case Kind::pipe:
      return trace(kid(0), in, scope, [&](const Located& v) { return trace(kid(1), v, scope, emit); });
    case Kind::comma:
      return trace(kid(0), in, scope, emit) && trace(kid(1), in, scope, emit);
    case Kind::otherwise: {
      bool any = false;
      const bool more = sheltered<Located>([&](const Trace& then) { return trace(kid(0), in, scope, then); },
                                           [&](const Located& v) {
                                             if (!truthy(v.at)) return true;
                                             any = true;
                                             return emit(v);
                                           },
                                           [](const JqError&) { return true; });
      return any ? more : trace(kid(1), in, scope, emit);
    }
    case Kind::attempt:
      return sheltered<Located>([&](const Trace& then) { return trace(kid(0), in, scope, then); }, emit,
                                [&](const JqError& error) { return !node.kids[1] || untraced(kid(1), error.value, scope); });
    case Kind::choose:
      return run(kid(0), in.at, scope, [&](const value& v) {
        if (truthy(v)) return trace(kid(1), in, scope, emit);
        return node.kids[2] ? trace(kid(2), in, scope, emit) : emit(in);
      });
    case Kind::bind:
      return run(kid(0), in.at, scope, [&](const value& v) {
        return bind_patterns<Located>(kid(1), v, in.at, scope, [&](const Scope* inner, const Trace& then) { return trace(kid(2), in, inner, then); }, emit);
      });
    case Kind::call: {
      if (node.name == "empty/0") return true;
      if (node.name == "recurse/0") return descend_paths(in, emit);
      if (tells(node, in.at, scope)) return emit(in);
      if (node.name == "select/1") return run(kid(0), in.at, scope, [&](const value& wanted) { return !truthy(wanted) || emit(in); });
      if (node.name == "getpath/1") {
        return run(kid(0), in.at, scope, [&](const value& path) {
          Located out = in;
          for (const auto& key : array_of(path)) out = along(out, key, out.at.is_null() ? value(nullptr) : step(out.at, key));
          return emit(out);
        });
      }
      const auto take = [&](double most, const Node& from) {
        if (most <= 0) return true;
        bool more = true;
        double count = 0;
        (void)trace(from, in, scope, [&](const Located& v) {
          more = emit(v);
          return more && ++count < most;
        });
        return more;
      };
      if (node.name == "first/1") return take(1, kid(0));
      if (node.name == "limit/2") return run(kid(0), in.at, scope, [&](const value& most) { return take(number_of(most), kid(1)); });
      return untraced(node, in.at, scope);
    }
    case Kind::invoke: {
      const Scope& named_here = found(scope, node.name);
      const Deeper deeper(*scope->machine);
      if (!named_here.def) return trace(*named_here.body, in, named_here.closure, emit);
      return enter(*named_here.def, node, 0, &named_here, in.at, scope, [&](const Scope* inner) { return trace(*named_here.def->kids[0], in, inner, emit); });
    }
    case Kind::define: {
      Scope defined{node.name, nullptr, &node, &kid(0), nullptr, scope, scope->machine};
      defined.closure = &defined;
      return trace(kid(1), in, &defined, emit);
    }
    case Kind::label: {
      const Scope label{node.name, nullptr, nullptr, nullptr, nullptr, scope, scope->machine};
      try {
        return trace(kid(0), in, &label, emit);
      } catch (const Broken& broken) {
        if (broken.label != &label) throw;
        return true;
      }
    }
    case Kind::breaking:
      throw Broken{&found(scope, node.name)};
    case Kind::literal:
    case Kind::variable:
    case Kind::text:
    case Kind::format:
    case Kind::collect:
    case Kind::build:
    case Kind::negate:
    case Kind::both:
    case Kind::either:
    case Kind::compare:
    case Kind::arithmetic:
    case Kind::assign:
    case Kind::reduce:
    case Kind::foreach:
    case Kind::patterns:
    case Kind::pattern_variable:
    case Kind::pattern_array:
    case Kind::pattern_object:
      break;
  }
  return untraced(node, in.at, scope);
}

// --- Reading ---

class Reader {
 public:
  Reader(std::string_view text, const JqLimits& limits, size_t usable) : _text(text), _limits(limits), _used(usable) {}

  NodePtr read() {
    if (_text.size() > _limits.bytes) throw JqError("the jq expression is longer than " + std::to_string(_limits.bytes) + " bytes" + see("jq.max_bytes"));
    blank();
    if (_at == _text.size()) return make(Kind::identity);
    auto out = pipe();
    if (_at < _text.size()) unexpected();
    return out;
  }

 private:
  template <class... Kids>
  NodePtr make(Kind kind, std::string name = {}, Kids... kids) {
    std::vector<NodePtr> all;
    (all.push_back(std::move(kids)), ...);
    return make_of(kind, std::move(name), std::move(all));
  }
  NodePtr make_of(Kind kind, std::string name, std::vector<NodePtr> kids, value held = nullptr, std::vector<std::string> parts = {}) {
    auto out = std::make_unique<Node>();
    out->kind = kind;
    out->name = std::move(name);
    out->held = std::move(held);
    out->parts = std::move(parts);
    for (const auto& kid : kids) {
      if (kid) out->depth = std::max(out->depth, kid->depth + 1);
    }
    if (out->depth > _limits.depth) too_deep();
    out->kids = std::move(kids);
    return out;
  }
  NodePtr literal(value held) { return make_of(Kind::literal, {}, {}, std::move(held)); }

  [[noreturn]] void fail(const std::string& why) const {
    const size_t before = _text.substr(0, _at).rfind('\n');
    const size_t begin = before == std::string_view::npos ? 0 : before + 1;
    const auto line = std::count(_text.begin(), _text.begin() + static_cast<std::ptrdiff_t>(_at), '\n') + 1;
    const auto shown = _text.substr(begin, std::min(_text.find('\n', _at), _text.size()) - begin);
    throw JqError("failed to parse jq expression (line " + std::to_string(line) + ", column " + std::to_string(_at - begin + 1) + ")\n    " +
                  std::string(shown) + "\n    " + std::string(_at - begin, ' ') + "^  " + why);
  }
  [[noreturn]] void too_deep() const { fail("nested past " + std::to_string(_limits.depth) + " levels" + see("jq.max_depth")); }
  [[noreturn]] void unexpected() const {
    if (_at >= _text.size()) fail("unexpected end of the expression");
    const auto name = word();
    fail("unexpected token \"" + (name.empty() ? std::string(1, _text[_at]) : std::string(name)) + "\"");
  }

  static bool starts_word(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_'; }
  static bool is_digit(char c) { return c >= '0' && c <= '9'; }

  void blank() {
    while (_at < _text.size()) {
      if (_text[_at] == '#')
        _at = std::min(_text.find('\n', _at), _text.size());
      else if (is_blank(_text[_at]))
        ++_at;
      else
        return;
    }
  }
  char peek(size_t ahead = 0) const { return _at + ahead < _text.size() ? _text[_at + ahead] : '\0'; }
  std::string_view word() const {
    size_t end = _at;
    if (starts_word(peek()))
      while (end < _text.size() && (starts_word(_text[end]) || is_digit(_text[end]))) ++end;
    return _text.substr(_at, end - _at);
  }
  std::string taken_word() {
    const auto out = word();
    if (out.empty()) unexpected();
    _at += out.size();
    blank();
    return std::string(out);
  }
  bool take(std::string_view symbol) {
    if (!_text.substr(_at).starts_with(symbol)) return false;
    _at += symbol.size();
    blank();
    return true;
  }
  // An operator that is not the start of an assignment.
  bool take_operator(std::string_view symbol) { return peek(symbol.size()) != '=' && take(symbol); }
  bool take_word(std::string_view name) {
    if (word() != name) return false;
    _at += name.size();
    blank();
    return true;
  }
  void need(std::string_view symbol) {
    if (!take(symbol)) unexpected();
  }
  void need_word(std::string_view name) {
    if (!take_word(name)) unexpected();
  }

  // Taken wherever the reader may enter itself again, once for each nesting.
  struct Level {
    explicit Level(Reader& reader) : _reader(reader) {
      if (_reader._level == _reader._limits.depth) _reader.too_deep();
      _reader._used.check();
      ++_reader._level;
    }
    ~Level() { --_reader._level; }
    Level(const Level&) = delete;
    Level& operator=(const Level&) = delete;
    Reader& _reader;
  };

  NodePtr pipe() {
    const Level level(*this);
    auto left = comma();
    if (!take_operator("|")) return left;
    auto right = pipe();
    return make(Kind::pipe, {}, std::move(left), std::move(right));
  }
  NodePtr comma() {
    auto out = otherwise();
    while (take(",")) {
      auto right = otherwise();
      out = make(Kind::comma, {}, std::move(out), std::move(right));
    }
    return out;
  }
  NodePtr otherwise() {
    auto left = assignment();
    if (!take_operator("//")) return left;
    const Level level(*this);
    auto right = otherwise();
    return make(Kind::otherwise, {}, std::move(left), std::move(right));
  }
  // `path op value`: below `//`, above `or`, and never chained.
  NodePtr assignment() {
    auto left = either();
    for (const std::string_view op : {"|=", "+=", "-=", "*=", "/=", "%=", "//=", "="}) {
      if (!_text.substr(_at).starts_with(op) || _text.substr(_at).starts_with("==")) continue;
      (void)take(op);
      const Level level(*this);
      auto right = either();
      return make(Kind::assign, std::string(op), std::move(left), std::move(right));
    }
    return left;
  }
  NodePtr either() {
    auto out = both();
    while (take_word("or")) {
      auto right = both();
      out = make(Kind::either, {}, std::move(out), std::move(right));
    }
    return out;
  }
  NodePtr both() {
    auto out = comparison();
    while (take_word("and")) {
      auto right = comparison();
      out = make(Kind::both, {}, std::move(out), std::move(right));
    }
    return out;
  }
  NodePtr comparison() {
    auto left = additive();
    for (const std::string_view op : {"==", "!=", "<=", ">=", "<", ">"}) {
      if (!take(op)) continue;
      auto right = additive();
      return make(Kind::compare, std::string(op), std::move(left), std::move(right));
    }
    return left;
  }
  NodePtr additive() {
    auto out = multiplicative();
    for (;;) {
      const std::string op(1, peek());
      if ((op != "+" && op != "-") || !take_operator(op)) return out;
      auto right = multiplicative();
      out = make(Kind::arithmetic, op, std::move(out), std::move(right));
    }
  }
  NodePtr multiplicative() {
    auto out = unary();
    for (;;) {
      const std::string op(1, peek());
      if ((op != "*" && op != "/" && op != "%") || peek(1) == '/' || !take_operator(op)) return out;
      auto right = unary();
      out = make(Kind::arithmetic, op, std::move(out), std::move(right));
    }
  }
  NodePtr unary() {
    if (take("-")) {
      const Level level(*this);
      return make(Kind::negate, {}, unary());
    }
    if (word() == "def") return definition();
    if (word() == "label") return labelled();
    auto out = postfix();
    if (!take_word("as")) return out;
    const size_t outer = _variables.size();
    auto patterns = patterns_of();
    need("|");
    auto body = pipe();
    _variables.resize(outer);
    return make(Kind::bind, {}, std::move(out), std::move(patterns), std::move(body));
  }

  // `def name(f; $v): body; what follows`. The body sees the definition
  // itself, its parameters and what was defined before it; what follows sees
  // the definition.
  NodePtr definition() {
    need_word("def");
    const std::string name(word());
    for (const std::string_view reserved : {"true",    "false", "null",  "def",   "if",     "then",    "elif",   "else", "end", "as",    "reduce",
                                            "foreach", "try",   "catch", "label", "import", "include", "module", "and",  "or",  "break", "__loc__"}) {
      if (name == reserved) unexpected();
    }
    (void)taken_word();
    std::vector<std::string> parts;
    if (take("(")) {
      do {
        const bool held = take("$");
        const std::string parameter = taken_word();
        parts.push_back(parameter + "/0");
        parts.push_back(held ? parameter : "");
      } while (take(";"));
      need(")");
    }
    need(":");
    const std::string full = name + "/" + std::to_string(parts.size() / 2);
    const size_t defined = _defined.size();
    const size_t variables = _variables.size();
    _defined.push_back(full);
    for (size_t i = 0; i < parts.size(); i += 2) {
      _defined.push_back(parts[i]);
      if (!parts[i + 1].empty()) _variables.push_back(parts[i + 1]);
    }
    std::vector<NodePtr> kids;
    kids.push_back(pipe());
    need(";");
    _defined.resize(defined + 1);
    _variables.resize(variables);
    kids.push_back(pipe());
    _defined.resize(defined);
    return make_of(Kind::define, full, std::move(kids), nullptr, std::move(parts));
  }

  NodePtr labelled() {
    need_word("label");
    if (peek() != '$') unexpected();
    ++_at;
    const std::string name = taken_word();
    need("|");
    _labels.push_back(name);
    auto body = pipe();
    _labels.pop_back();
    return make(Kind::label, "*" + name, std::move(body));
  }

  // Patterns, with `?//` between alternatives; their variables are left
  // defined for what follows.
  NodePtr patterns_of() {
    const size_t first = _variables.size();
    std::vector<NodePtr> each;
    do {
      each.push_back(pattern());
    } while (take("?//"));
    std::vector<std::string> all;
    if (each.size() > 1) {
      for (size_t i = first; i < _variables.size(); ++i) {
        if (std::find(all.begin(), all.end(), _variables[i]) == all.end()) all.push_back(_variables[i]);
      }
    }
    return make_of(Kind::patterns, {}, std::move(each), nullptr, std::move(all));
  }
  NodePtr pattern() {
    const Level level(*this);
    if (take("$")) {
      const std::string name = taken_word();
      _variables.push_back(name);
      return make(Kind::pattern_variable, name);
    }
    std::vector<NodePtr> kids;
    if (take("[")) {
      do {
        kids.push_back(pattern());
      } while (take(","));
      need("]");
      return make_of(Kind::pattern_array, {}, std::move(kids));
    }
    need("{");
    do {
      NodePtr key;
      NodePtr bound;
      NodePtr held;
      if (take("$")) {
        const std::string name = taken_word();
        key = literal(value(name));
        bound = make(Kind::pattern_variable, name);
        _variables.push_back(name);
        if (take(":")) held = pattern();
      } else {
        if (peek() == '"') {
          key = text("");
        } else if (take("(")) {
          key = pipe();
          need(")");
        } else {
          key = literal(value(taken_word()));
        }
        need(":");
        held = pattern();
      }
      kids.push_back(std::move(key));
      kids.push_back(std::move(bound));
      kids.push_back(std::move(held));
    } while (take(","));
    need("}");
    return make_of(Kind::pattern_object, {}, std::move(kids));
  }

  // `reduce source as patterns (start; update)` and `foreach ... (start;
  // update; extract)`: the start does not see the patterns' variables.
  NodePtr reduction(bool each) {
    auto source = postfix();
    need_word("as");
    const size_t outer = _variables.size();
    auto patterns = patterns_of();
    const std::vector<std::string> bound(_variables.begin() + static_cast<std::ptrdiff_t>(outer), _variables.end());
    _variables.resize(outer);
    need("(");
    std::vector<NodePtr> kids;
    kids.push_back(std::move(source));
    kids.push_back(std::move(patterns));
    kids.push_back(pipe());
    need(";");
    _variables.insert(_variables.end(), bound.begin(), bound.end());
    kids.push_back(pipe());
    if (each) kids.push_back(take(";") ? pipe() : NodePtr());
    need(")");
    _variables.resize(outer);
    return make_of(each ? Kind::foreach : Kind::reduce, {}, std::move(kids));
  }

  NodePtr postfix() {
    auto out = term();
    for (;;) {
      if (peek() == '.' && (starts_word(peek(1)) || peek(1) == '"')) {
        ++_at;
        auto key = peek() == '"' ? text("") : literal(value(taken_word()));
        out = make(Kind::index, {}, std::move(out), std::move(key));
      } else if (peek() == '[' || (peek() == '.' && peek(1) == '[')) {
        (void)take(".");
        need("[");
        out = bracket(std::move(out));
      } else if (take("?")) {
        out = make(Kind::attempt, {}, std::move(out), NodePtr());
      } else if (take(".")) {
        unexpected();
      } else {
        return out;
      }
    }
  }
  NodePtr bracket(NodePtr of) {
    if (take("]")) return make(Kind::iterate, {}, std::move(of));
    NodePtr from;
    if (peek() != ':') from = pipe();
    if (from && take("]")) return make(Kind::index, {}, std::move(of), std::move(from));
    need(":");
    NodePtr to;
    if (!from || peek() != ']') to = pipe();
    need("]");
    return make(Kind::slice, {}, std::move(of), std::move(from), std::move(to));
  }

  NodePtr term() {
    const char c = peek();
    // `.5` is a number, as gojq's lexer reads it.
    if (c == '.' && is_digit(peek(1))) return digits();
    if (c == '.') {
      if (peek(1) == '.') {
        need("..");
        return make(Kind::everything);
      }
      // `.name` and `.[` are what follows an identity.
      if (!starts_word(peek(1)) && peek(1) != '"' && peek(1) != '[') need(".");
      return make(Kind::identity);
    }
    if (is_digit(c)) return digits();
    if (c == '"') return text("");
    if (c == '@') {
      ++_at;
      // A name it does not know fails when it is run, as gojq's does, and may
      // begin with a digit.
      size_t end = _at;
      while (end < _text.size() && (starts_word(_text[end]) || is_digit(_text[end]))) ++end;
      if (end == _at) unexpected();
      const std::string name(_text.substr(_at, end - _at));
      _at = end;
      blank();
      return peek() == '"' ? text(name) : make(Kind::format, name);
    }
    if (c == '$') {
      ++_at;
      const size_t at = _at;
      const std::string name = taken_word();
      if (std::find(_variables.begin(), _variables.end(), name) == _variables.end()) {
        if (name == "ENV") return make(Kind::call, "env/0");
        _at = at - 1;
        fail("variable not defined: $" + name);
      }
      return make(Kind::variable, name);
    }
    if (take("(")) {
      auto out = pipe();
      need(")");
      return out;
    }
    if (take("[")) {
      if (take("]")) return make(Kind::collect);
      auto out = pipe();
      need("]");
      return make(Kind::collect, {}, std::move(out));
    }
    if (take("{")) return braces();
    return words();
  }

  NodePtr digits() {
    size_t end = _at;
    const auto run_of_digits = [&] {
      while (end < _text.size() && is_digit(_text[end])) ++end;
    };
    run_of_digits();
    if (end < _text.size() && _text[end] == '.') {
      ++end;
      run_of_digits();
    }
    if (end < _text.size() && (_text[end] == 'e' || _text[end] == 'E')) {
      size_t after = end + 1;
      if (after < _text.size() && (_text[after] == '+' || _text[after] == '-')) ++after;
      if (after < _text.size() && is_digit(_text[after])) {
        end = after;
        run_of_digits();
      }
    }
    const auto token = _text.substr(_at, end - _at);
    int64_t whole = 0;
    double fraction = 0;
    const char* const last = token.data() + token.size();
    const auto read = std::from_chars(token.data(), last, whole);
    const bool is_whole = read.ec == std::errc() && read.ptr == last;
    if (!is_whole && std::from_chars(token.data(), last, fraction).ec != std::errc()) fail("not a number this can hold: " + std::string(token));
    _at = end;
    blank();
    return literal(is_whole ? value(whole) : number(fraction));
  }

  // A string, its filters' results written in `format`.
  NodePtr text(const std::string& format) {
    const size_t start = _at++;
    std::vector<std::string> parts;
    std::vector<NodePtr> kids;
    std::string raw = "\"";
    const auto end_part = [&] {
      const auto held = dannan::json::parse(raw + "\"");
      if (!held || !held->is_string()) {
        _at = start;
        fail("a string that is not well formed");
      }
      parts.emplace_back(view(*held));
      raw = "\"";
    };
    for (;;) {
      if (_at >= _text.size()) {
        _at = start;
        fail("a string that does not end");
      }
      const char c = _text[_at++];
      if (c == '"') break;
      if (c == '\\' && peek() == '(') {
        end_part();
        need("(");
        kids.push_back(pipe());
        // What follows the bracket is the string's, blanks and all.
        if (peek() != ')') unexpected();
        ++_at;
      } else if (c == '\\' && _at < _text.size()) {
        raw += {c, _text[_at++]};
      } else if (c == '\n' || c == '\t' || c == '\r') {
        raw += c == '\n' ? "\\n" : c == '\t' ? "\\t" : "\\r";
      } else {
        raw += c;
      }
    }
    end_part();
    blank();
    if (kids.empty()) return literal(value(parts.front()));
    return make_of(Kind::text, format, std::move(kids), nullptr, std::move(parts));
  }

  NodePtr braces() {
    std::vector<NodePtr> kids;
    if (take("}")) return make(Kind::build);
    do {
      NodePtr key;
      NodePtr held;
      if (take("(")) {
        key = pipe();
        need(")");
        if (peek() != ':') unexpected();
      } else if (peek() == '$') {
        ++_at;
        key = literal(value(word()));
        --_at;
        held = term();
      } else if (peek() == '"') {
        const size_t at = _at;
        key = text("");
        if (peek() != ':') {
          const size_t after = std::exchange(_at, at);
          held = make(Kind::index, {}, make(Kind::identity), text(""));
          _at = after;
        }
      } else if (is_digit(peek())) {
        fail("an object's key is a string");
      } else {
        const std::string name = taken_word();
        key = literal(value(name));
        if (peek() != ':') held = make(Kind::index, {}, make(Kind::identity), literal(value(name)));
      }
      if (!held) {
        need(":");
        const Level level(*this);
        held = otherwise();
        while (take_operator("|")) {
          auto right = otherwise();
          held = make(Kind::pipe, {}, std::move(held), std::move(right));
        }
      }
      kids.push_back(std::move(key));
      kids.push_back(std::move(held));
    } while (take(","));
    need("}");
    return make_of(Kind::build, {}, std::move(kids));
  }

  NodePtr words() {
    const size_t at = _at;
    const auto name = std::string(word());
    if (name == "import" || name == "include" || name == "module") fail("modules are not supported");
    for (const std::string_view keyword : {"then", "elif", "else", "end", "as", "and", "or", "catch", "def", "label"}) {
      if (name == keyword) unexpected();
    }
    if (take_word("reduce")) return reduction(false);
    if (take_word("foreach")) return reduction(true);
    if (take_word("break")) {
      const size_t named_at = _at;
      if (peek() != '$') unexpected();
      ++_at;
      const std::string label = taken_word();
      if (std::find(_labels.begin(), _labels.end(), label) == _labels.end()) {
        _at = named_at;
        fail("label not defined: $" + label);
      }
      return make(Kind::breaking, "*" + label);
    }
    if (take_word("if")) return choice();
    if (take_word("try")) {
      const Level level(*this);
      auto body = postfix();
      NodePtr caught;
      if (take_word("catch")) caught = postfix();
      return make(Kind::attempt, {}, std::move(body), std::move(caught));
    }
    if (take_word("true")) return literal(value(true));
    if (take_word("false")) return literal(value(false));
    if (take_word("null")) return literal(value(nullptr));
    (void)taken_word();
    std::vector<NodePtr> given;
    if (take("(")) {
      do {
        given.push_back(pipe());
      } while (take(";"));
      need(")");
    }
    const std::string full = name + "/" + std::to_string(given.size());
    if (std::find(_defined.rbegin(), _defined.rend(), full) != _defined.rend()) return make_of(Kind::invoke, full, std::move(given));
    if (!functions().contains(full)) {
      _at = at;
      // As gojq refuses them where it is given no more inputs than the one.
      if (full == "input/0" || full == "inputs/0") fail("input(s)/0 is not allowed");
      fail("function not defined: " + full);
    }
    return make_of(Kind::call, full, std::move(given));
  }
  NodePtr choice() {
    auto condition = pipe();
    need_word("then");
    auto then = pipe();
    NodePtr other;
    if (take_word("elif")) {
      const Level level(*this);
      other = choice();
    } else {
      if (take_word("else")) other = pipe();
      need_word("end");
    }
    return make(Kind::choose, {}, std::move(condition), std::move(then), std::move(other));
  }

  std::string_view _text;
  const JqLimits& _limits;
  Used _used;
  size_t _at = 0;
  size_t _level = 0;
  std::vector<std::string> _variables;
  std::vector<std::string> _defined;  // definitions and parameters, as name/arity
  std::vector<std::string> _labels;
};

}  // namespace

Jq::Jq(std::string_view filter, const JqLimits& limits, DeepStack& stack) : _limits(limits), _stack(&stack) {
  const auto size = stack_for(_limits);
  _stack->run(size.whole, [&] { _root = Reader(filter, _limits, size.usable).read(); });
}
Jq::~Jq() = default;
Jq::Jq(Jq&&) noexcept = default;
Jq& Jq::operator=(Jq&&) noexcept = default;

void Jq::run(const value& input, const Surroundings& surroundings, const std::function<void(std::string_view)>& complain,
             const std::function<void(const value&)>& each) const {
  const auto size = stack_for(_limits);
  _stack->run(size.whole, [&] {
    Machine machine{_limits, Used(size.usable), 0, &surroundings, &complain};
    const Scope root{"", nullptr, nullptr, nullptr, nullptr, nullptr, &machine};
    try {
      (void)cli::run(*_root, input, &root, [&each](const value& v) {
        each(v);
        return true;
      });
    } catch (const JqError& error) {
      // Its value may be too deep to be freed on the caller's stack.
      throw JqError(error.what());
    }
  });
}

std::string jq_line(const value& result, bool lay_out) {
  if (result.is_null()) return "\n";
  if (lay_out && (result.is_array() || result.is_object())) return indented(text_of(result));
  return plain(result) + "\n";
}

std::string jq_functions() {
  std::string out;
  for (const auto& [name, made] : functions()) out += (out.empty() ? "" : " ") + name;
  return out;
}

}  // namespace ilmarinen::cli
