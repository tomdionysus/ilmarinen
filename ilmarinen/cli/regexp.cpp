//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/cli/regexp.h"

#include <algorithm>
#include <cstdint>
#include <iterator>
#include <memory>
#include <tuple>
#include <utility>

namespace ilmarinen::cli {

namespace {

struct Range {
  uint32_t lo;
  uint32_t hi;
};
struct UnicodeTable {
  std::string_view name;
  const Range* ranges;
  size_t size;
};
#include "ilmarinen/cli/unicode_tables.inc"

using Ranges = std::vector<Range>;
constexpr uint32_t kMaxRune = 0x10FFFF;
constexpr uint32_t kReplacement = 0xFFFD;
constexpr size_t kNone = std::string_view::npos;

// Go's own bounds (regexp/syntax): a repeat count, the nesting of the parse,
// and the size of the program, each refused past it as Go refuses it.
constexpr int kMaxRepeat = 1000;
constexpr size_t kMaxHeight = 1000;
constexpr size_t kMaxInstructions = (size_t{128} << 20) / 40;

[[noreturn]] void refuse(std::string_view code, std::string_view expr) {
  throw RegexpError{"error parsing regexp: " + std::string(code) + ": `" + std::string(expr) + "`"};
}

// Go's utf8.DecodeRuneInString: a byte that starts no valid encoding reads as
// U+FFFD, one byte wide.
std::pair<uint32_t, size_t> decode(std::string_view s, size_t at) {
  const auto byte = [&](size_t i) { return static_cast<unsigned char>(s[at + i]); };
  const size_t left = s.size() - at;
  const unsigned char b0 = byte(0);
  if (b0 < 0x80) return {b0, 1};
  const auto continues = [&](size_t i) { return i < left && (byte(i) & 0xC0) == 0x80; };
  if (b0 >= 0xC2 && b0 <= 0xDF && continues(1)) return {((b0 & 0x1Fu) << 6) | (byte(1) & 0x3Fu), 2};
  if (b0 >= 0xE0 && b0 <= 0xEF && continues(1) && continues(2)) {
    const uint32_t c = ((b0 & 0x0Fu) << 12) | ((byte(1) & 0x3Fu) << 6) | (byte(2) & 0x3Fu);
    if (c >= 0x800 && (c < 0xD800 || c > 0xDFFF)) return {c, 3};
  }
  if (b0 >= 0xF0 && b0 <= 0xF4 && continues(1) && continues(2) && continues(3)) {
    const uint32_t c = ((b0 & 0x07u) << 18) | ((byte(1) & 0x3Fu) << 12) | ((byte(2) & 0x3Fu) << 6) | (byte(3) & 0x3Fu);
    if (c >= 0x10000 && c <= kMaxRune) return {c, 4};
  }
  return {kReplacement, 1};
}

bool is_word(unsigned char c) { return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_'; }
bool is_alnum(uint32_t c) { return c < 0x80 && is_word(static_cast<unsigned char>(c)) && c != '_'; }

// Sorted and merged.
Ranges cleaned(Ranges ranges) {
  std::sort(ranges.begin(), ranges.end(), [](const Range& a, const Range& b) { return a.lo < b.lo || (a.lo == b.lo && a.hi > b.hi); });
  Ranges out;
  for (const auto& r : ranges) {
    if (!out.empty() && r.lo <= out.back().hi + 1) {
      out.back().hi = std::max(out.back().hi, r.hi);
    } else {
      out.push_back(r);
    }
  }
  return out;
}

Ranges negated(const Ranges& ranges) {
  Ranges out;
  uint32_t next = 0;
  for (const auto& r : cleaned(ranges)) {
    if (r.lo > next) out.push_back({next, r.lo - 1});
    next = r.hi + 1;
  }
  if (next <= kMaxRune) out.push_back({next, kMaxRune});
  return out;
}

void append(Ranges& to, const Range* from, size_t size, bool negate) {
  if (!negate) {
    to.insert(to.end(), from, from + size);
    return;
  }
  const auto out = negated(Ranges(from, from + size));
  to.insert(to.end(), out.begin(), out.end());
}

// Go's Perl and POSIX groups (regexp/syntax/perl_groups.go): ASCII only.
struct Group {
  std::string name;
  bool negate;
  Ranges ranges;
};
const std::vector<Group>& groups() {
  static const std::vector<Group> all = [] {
    const std::vector<std::pair<std::string_view, Ranges>> base{
        {"\\d", {{'0', '9'}}},
        {"\\s", {{'\t', '\n'}, {'\f', '\r'}, {' ', ' '}}},
        {"\\w", {{'0', '9'}, {'A', 'Z'}, {'_', '_'}, {'a', 'z'}}},
        {"[:alnum:]", {{'0', '9'}, {'A', 'Z'}, {'a', 'z'}}},
        {"[:alpha:]", {{'A', 'Z'}, {'a', 'z'}}},
        {"[:ascii:]", {{0, 0x7F}}},
        {"[:blank:]", {{'\t', '\t'}, {' ', ' '}}},
        {"[:cntrl:]", {{0, 0x1F}, {0x7F, 0x7F}}},
        {"[:digit:]", {{'0', '9'}}},
        {"[:graph:]", {{'!', '~'}}},
        {"[:lower:]", {{'a', 'z'}}},
        {"[:print:]", {{' ', '~'}}},
        {"[:punct:]", {{'!', '/'}, {':', '@'}, {'[', '`'}, {'{', '~'}}},
        {"[:space:]", {{'\t', '\r'}, {' ', ' '}}},
        {"[:upper:]", {{'A', 'Z'}}},
        {"[:word:]", {{'0', '9'}, {'A', 'Z'}, {'_', '_'}, {'a', 'z'}}},
        {"[:xdigit:]", {{'0', '9'}, {'A', 'F'}, {'a', 'f'}}},
    };
    std::vector<Group> out;
    for (const auto& [name, ranges] : base) {
      out.push_back({std::string(name), false, ranges});
      if (name[0] == '\\') {
        out.push_back({name == "\\d" ? "\\D" : name == "\\s" ? "\\S" : "\\W", true, ranges});
      } else {
        out.push_back({"[:^" + std::string(name.substr(2)), true, ranges});
      }
    }
    return out;
  }();
  return all;
}
const Group* group(std::string_view name) {
  for (const auto& g : groups()) {
    if (g.name == name) return &g;
  }
  return nullptr;
}

const UnicodeTable* unicode_table(std::string_view name) {
  static constexpr Range any[] = {{0, kMaxRune}};
  static constexpr UnicodeTable any_table{"Any", any, 1};
  if (name == "Any") return &any_table;
  const auto end = std::end(kUnicodeTables);
  const auto at = std::lower_bound(std::begin(kUnicodeTables), end, name, [](const UnicodeTable& t, std::string_view n) { return t.name < n; });
  return at != end && at->name == name ? &*at : nullptr;
}

// --- The parse: Go's regexp/syntax parse with the Perl flags, which is what
// regexp.Compile uses, refusing what it refuses, in its order and words.

enum class Op : uint8_t {
  empty,
  literal,
  any,
  any_not_nl,
  begin_line,
  end_line,
  begin_text,
  end_text,
  word_boundary,
  no_word_boundary,
  capture,
  star,
  plus,
  quest,
  repeat,
  concat,
  alternate,
};

struct Node;
using NodePtr = std::unique_ptr<Node>;
struct Node {
  Op op = Op::empty;
  Ranges ranges;  // a literal: one range, a class: many
  int cap = 0;
  int min = 0;
  int max = 0;
  bool greedy = true;
  std::vector<NodePtr> subs;
};

NodePtr made(Op op) {
  auto node = std::make_unique<Node>();
  node->op = op;
  return node;
}

enum Flag : unsigned { kFoldCase = 1, kDotNl = 2, kOneLine = 4, kNonGreedy = 8 };

bool repeat_valid(const Node& node, int n) {
  if (node.op == Op::repeat) {
    int m = node.max;
    if (m == 0) return true;
    if (m < 0) m = node.min;
    if (m > n) return false;
    if (m > 0) n /= m;
  }
  return std::all_of(node.subs.begin(), node.subs.end(), [n](const NodePtr& sub) { return repeat_valid(*sub, n); });
}

size_t height(const Node& node) {
  size_t most = 0;
  for (const auto& sub : node.subs) most = std::max(most, height(*sub));
  return most + 1;
}

class Parser {
 public:
  explicit Parser(std::string_view whole) : _whole(whole) {}

  NodePtr parse() {
    _frames.push_back({});
    _frames.back().flags = _flags;
    size_t t = 0;
    size_t last_repeat = kNone;
    while (t < _whole.size()) {
      size_t repeat = kNone;
      const char c = _whole[t];
      if (c == '(') {
        if (t + 1 < _whole.size() && _whole[t + 1] == '?') {
          t = perl_flags(t);
        } else {
          open(++_caps, "", t);
          ++t;
        }
      } else if (c == '|') {
        bar();
        ++t;
      } else if (c == ')') {
        close();
        ++t;
      } else if (c == '^') {
        push(made(_flags & kOneLine ? Op::begin_text : Op::begin_line));
        ++t;
      } else if (c == '$') {
        push(made(_flags & kOneLine ? Op::end_text : Op::end_line));
        ++t;
      } else if (c == '.') {
        push(made(_flags & kDotNl ? Op::any : Op::any_not_nl));
        ++t;
      } else if (c == '[') {
        t = char_class(t);
      } else if (c == '*' || c == '+' || c == '?') {
        const size_t before = t;
        t = repeated(c == '*' ? Op::star : c == '+' ? Op::plus : Op::quest, 0, 0, before, t + 1, last_repeat);
        repeat = before;
      } else if (c == '{') {
        const size_t before = t;
        int min = 0, max = 0;
        size_t after = 0;
        if (!repeat_bounds(t, min, max, after)) {
          literal('{');
          ++t;
        } else {
          if (min < 0 || min > kMaxRepeat || max > kMaxRepeat || (max >= 0 && min > max)) refuse("invalid repeat count", _whole.substr(before, after - before));
          t = repeated(Op::repeat, min, max, before, after, last_repeat);
          repeat = before;
        }
      } else if (c == '\\') {
        t = backslash(t);
      } else {
        const auto [r, width] = next_rune(t);
        literal(r);
        t += width;
      }
      last_repeat = repeat;
    }
    if (_frames.size() != 1) refuse("missing closing )", _whole);
    auto root = finished(_frames.back());
    if (height(*root) > kMaxHeight) refuse("expression nests too deeply", _whole);
    return root;
  }

  int caps() const { return _caps; }
  bool folds() const { return _folds; }
  std::vector<std::string>& names() { return _names; }

 private:
  struct Frame {
    std::vector<NodePtr> alternatives;
    std::vector<NodePtr> concat;
    unsigned flags = 0;  // as they were at the parenthesis, restored at its close
    int cap = 0;         // 0: no capture
  };

  std::pair<uint32_t, size_t> next_rune(size_t at) const {
    const auto [r, width] = decode(_whole, at);
    if (r == kReplacement && width == 1) refuse("invalid UTF-8", _whole.substr(at));
    return {r, width};
  }

  void push(NodePtr node) { _frames.back().concat.push_back(std::move(node)); }

  void literal(uint32_t r) {
    if (_flags & kFoldCase) _folds = true;
    auto node = made(Op::literal);
    node->ranges.push_back({r, r});
    push(std::move(node));
  }

  void klass(Ranges ranges) {
    if (_flags & kFoldCase) _folds = true;
    auto node = made(Op::literal);
    node->ranges = cleaned(std::move(ranges));
    push(std::move(node));
  }

  void open(int cap, std::string name, size_t) {
    if (_frames.size() > kMaxHeight) refuse("expression nests too deeply", _whole);
    Frame frame;
    frame.flags = _flags;
    frame.cap = cap;
    if (cap > 0) _names.push_back(std::move(name));
    _frames.push_back(std::move(frame));
  }

  static NodePtr joined(std::vector<NodePtr> concat) {
    if (concat.size() == 1) return std::move(concat.front());
    auto node = made(concat.empty() ? Op::empty : Op::concat);
    node->subs = std::move(concat);
    return node;
  }

  void bar() {
    auto& frame = _frames.back();
    frame.alternatives.push_back(joined(std::move(frame.concat)));
    frame.concat.clear();
  }

  static NodePtr finished(Frame& frame) {
    auto last = joined(std::move(frame.concat));
    if (frame.alternatives.empty()) return last;
    auto node = made(Op::alternate);
    node->subs = std::move(frame.alternatives);
    node->subs.push_back(std::move(last));
    return node;
  }

  void close() {
    if (_frames.size() < 2) refuse("unexpected )", _whole);
    Frame frame = std::move(_frames.back());
    _frames.pop_back();
    _flags = frame.flags;
    auto body = finished(frame);
    if (frame.cap > 0) {
      auto node = made(Op::capture);
      node->cap = frame.cap;
      node->subs.push_back(std::move(body));
      body = std::move(node);
    }
    push(std::move(body));
  }

  size_t repeated(Op op, int min, int max, size_t before, size_t after, size_t last_repeat) {
    unsigned flags = _flags;
    if (after < _whole.size() && _whole[after] == '?') {
      ++after;
      flags ^= kNonGreedy;
    }
    if (last_repeat != kNone) refuse("invalid nested repetition operator", _whole.substr(last_repeat, after - last_repeat));
    auto& concat = _frames.back().concat;
    if (concat.empty()) refuse("missing argument to repetition operator", _whole.substr(before, after - before));
    auto node = made(op);
    node->min = min;
    node->max = max;
    node->greedy = !(flags & kNonGreedy);
    node->subs.push_back(std::move(concat.back()));
    concat.back() = std::move(node);
    if (op == Op::repeat && (min >= 2 || max >= 2) && !repeat_valid(*concat.back(), kMaxRepeat)) {
      refuse("invalid repeat count", _whole.substr(before, after - before));
    }
    return after;
  }

  // Go's parseInt: digits without a leading zero, -1 past 1e8.
  bool integer(size_t& t, int& n) const {
    if (t >= _whole.size() || _whole[t] < '0' || _whole[t] > '9') return false;
    if (t + 1 < _whole.size() && _whole[t] == '0' && _whole[t + 1] >= '0' && _whole[t + 1] <= '9') return false;
    n = 0;
    for (; t < _whole.size() && _whole[t] >= '0' && _whole[t] <= '9'; ++t) {
      if (n >= 100000000) {
        n = -1;
      } else if (n >= 0) {
        n = n * 10 + (_whole[t] - '0');
      }
    }
    return true;
  }

  // {n}, {n,} or {n,m}; false when it is none of them, and then { is a literal.
  bool repeat_bounds(size_t t, int& min, int& max, size_t& after) const {
    ++t;
    if (!integer(t, min) || t >= _whole.size()) return false;
    if (_whole[t] != ',') {
      max = min;
    } else {
      ++t;
      if (t >= _whole.size()) return false;
      if (_whole[t] == '}') {
        max = -1;
      } else if (!integer(t, max)) {
        return false;
      } else if (max < 0) {
        min = -1;
      }
    }
    if (t >= _whole.size() || _whole[t] != '}') return false;
    after = t + 1;
    return true;
  }

  size_t perl_flags(size_t s) {
    size_t t = s;
    const bool p_name = _whole.size() - t > 4 && _whole[t + 2] == 'P' && _whole[t + 3] == '<';
    const bool name_only = _whole.size() - t > 3 && _whole[t + 2] == '<';
    if (p_name || name_only) {
      const size_t start = t + (p_name ? 4 : 3);
      const size_t end = _whole.find('>', t);
      if (end == kNone) {
        for (size_t i = t; i < _whole.size(); i += next_rune(i).second) {
        }
        refuse("invalid named capture", _whole.substr(s));
      }
      const auto name = _whole.substr(start, end - start);
      for (size_t i = 0; i < name.size(); i += next_rune(start + i).second) {
      }
      if (name.empty() || !std::all_of(name.begin(), name.end(), [](char c) { return c == '_' || is_alnum(static_cast<unsigned char>(c)); })) {
        refuse("invalid named capture", _whole.substr(s, end + 1 - s));
      }
      open(++_caps, std::string(name), s);
      return end + 1;
    }
    t += 2;
    unsigned flags = _flags;
    bool negative = false;
    bool saw = false;
    while (t < _whole.size()) {
      const auto [c, width] = next_rune(t);
      t += width;
      if (c == 'i') {
        flags = negative ? flags & ~kFoldCase : flags | kFoldCase;
        saw = true;
      } else if (c == 'm') {
        flags = negative ? flags | kOneLine : flags & ~kOneLine;
        saw = true;
      } else if (c == 's') {
        flags = negative ? flags & ~kDotNl : flags | kDotNl;
        saw = true;
      } else if (c == 'U') {
        flags = negative ? flags & ~kNonGreedy : flags | kNonGreedy;
        saw = true;
      } else if (c == '-') {
        if (negative) break;
        negative = true;
        saw = false;
      } else if (c == ':' || c == ')') {
        if (negative && !saw) break;
        if (c == ':') open(0, "", s);
        _flags = flags;
        return t;
      } else {
        break;
      }
    }
    refuse("invalid or unsupported Perl syntax", _whole.substr(s, t - s));
  }

  // Go's parseEscape: one character from \ at `s`.
  std::pair<uint32_t, size_t> escape(size_t s) const {
    size_t t = s + 1;
    if (t >= _whole.size()) refuse("trailing backslash at end of expression", "");
    const auto [c, width] = next_rune(t);
    t += width;
    const auto octal = [&](size_t i) { return i < _whole.size() && _whole[i] >= '0' && _whole[i] <= '7'; };
    const auto hex = [](uint32_t h) -> int {
      if (h >= '0' && h <= '9') return static_cast<int>(h - '0');
      if (h >= 'a' && h <= 'f') return static_cast<int>(h - 'a' + 10);
      if (h >= 'A' && h <= 'F') return static_cast<int>(h - 'A' + 10);
      return -1;
    };
    switch (c) {
      case '1':
      case '2':
      case '3':
      case '4':
      case '5':
      case '6':
      case '7':
        if (!octal(t)) break;
        [[fallthrough]];
      case '0': {
        uint32_t r = c - '0';
        for (int i = 1; i < 3 && octal(t); ++i) r = r * 8 + static_cast<uint32_t>(_whole[t++] - '0');
        return {r, t - s};
      }
      case 'x': {
        if (t >= _whole.size()) break;
        auto [d, dw] = next_rune(t);
        t += dw;
        if (d == '{') {
          int digits = 0;
          uint32_t r = 0;
          for (;;) {
            if (t >= _whole.size()) refuse("invalid escape sequence", _whole.substr(s, t - s));
            const auto [e, ew] = next_rune(t);
            t += ew;
            if (e == '}') break;
            const int v = hex(e);
            if (v < 0) refuse("invalid escape sequence", _whole.substr(s, t - s));
            r = r * 16 + static_cast<uint32_t>(v);
            if (r > kMaxRune) refuse("invalid escape sequence", _whole.substr(s, t - s));
            ++digits;
          }
          if (digits == 0) break;
          return {r, t - s};
        }
        const int x = hex(d);
        if (t >= _whole.size()) {
          t = _whole.size();
          break;
        }
        const auto [e, ew] = next_rune(t);
        t += ew;
        const int y = hex(e);
        if (x < 0 || y < 0) break;
        return {static_cast<uint32_t>(x * 16 + y), t - s};
      }
      case 'a':
        return {'\a', t - s};
      case 'f':
        return {'\f', t - s};
      case 'n':
        return {'\n', t - s};
      case 'r':
        return {'\r', t - s};
      case 't':
        return {'\t', t - s};
      case 'v':
        return {'\v', t - s};
      default:
        if (c < 0x80 && !is_alnum(c)) return {c, t - s};
    }
    refuse("invalid escape sequence", _whole.substr(s, t - s));
  }

  // \p{Name}, \pN, \P..., \p{^Name}: false when `t` starts none.
  bool unicode_class(size_t& t, Ranges& into) const {
    if (_whole.size() - t < 2 || _whole[t] != '\\' || (_whole[t + 1] != 'p' && _whole[t + 1] != 'P')) return false;
    bool negate = _whole[t + 1] == 'P';
    size_t after = t + 2;
    std::string_view seq, name;
    uint32_t c = 0;
    if (after < _whole.size()) {
      const auto [r, width] = next_rune(after);
      c = r;
      after += width;
    }
    if (c != '{') {
      seq = _whole.substr(t, after - t);
      name = seq.substr(2);
    } else {
      const size_t end = _whole.find('}', t);
      if (end == kNone) {
        for (size_t i = t; i < _whole.size(); i += next_rune(i).second) {
        }
        refuse("invalid character class range", _whole.substr(t));
      }
      seq = _whole.substr(t, end + 1 - t);
      name = _whole.substr(t + 3, end - t - 3);
      after = end + 1;
    }
    if (!name.empty() && name[0] == '^') {
      negate = !negate;
      name.remove_prefix(1);
    }
    const auto* table = unicode_table(name);
    if (!table) refuse("invalid character class range", seq);
    append(into, table->ranges, table->size, negate);
    t = after;
    return true;
  }

  bool perl_class(size_t& t, Ranges& into) const {
    if (_whole.size() - t < 2 || _whole[t] != '\\') return false;
    const auto* g = group(_whole.substr(t, 2));
    if (!g) return false;
    append(into, g->ranges.data(), g->ranges.size(), g->negate);
    t += 2;
    return true;
  }

  size_t backslash(size_t t) {
    if (t + 1 < _whole.size()) {
      switch (_whole[t + 1]) {
        case 'A':
          push(made(Op::begin_text));
          return t + 2;
        case 'b':
          push(made(Op::word_boundary));
          return t + 2;
        case 'B':
          push(made(Op::no_word_boundary));
          return t + 2;
        case 'C':
          refuse("invalid escape sequence", _whole.substr(t, 2));
        case 'Q': {
          const size_t from = t + 2;
          const size_t end = _whole.find("\\E", from);
          const size_t stop = end == kNone ? _whole.size() : end;
          for (size_t i = from; i < stop;) {
            const auto [r, width] = next_rune(i);
            literal(r);
            i += width;
          }
          return end == kNone ? _whole.size() : end + 2;
        }
        case 'z':
          push(made(Op::end_text));
          return t + 2;
        default:
          break;
      }
    }
    Ranges ranges;
    if (unicode_class(t, ranges) || perl_class(t, ranges)) {
      klass(std::move(ranges));
      return t;
    }
    const auto [r, width] = escape(t);
    literal(r);
    return t + width;
  }

  size_t char_class(size_t s) {
    size_t t = s + 1;
    bool negate = false;
    if (t < _whole.size() && _whole[t] == '^') {
      negate = true;
      ++t;
    }
    Ranges ranges;
    bool first = true;
    const auto class_char = [&](size_t& at) {
      if (at >= _whole.size()) refuse("missing closing ]", _whole.substr(s));
      if (_whole[at] == '\\') {
        const auto [r, width] = escape(at);
        at += width;
        return r;
      }
      const auto [r, width] = next_rune(at);
      at += width;
      return r;
    };
    while (t >= _whole.size() || _whole[t] != ']' || first) {
      first = false;
      if (_whole.size() - t > 2 && _whole[t] == '[' && _whole[t + 1] == ':') {
        const size_t end = _whole.find(":]", t + 2);
        if (end != kNone) {
          const auto name = _whole.substr(t, end + 2 - t);
          const auto* g = group(name);
          if (!g) refuse("invalid character class range", name);
          append(ranges, g->ranges.data(), g->ranges.size(), g->negate);
          t = end + 2;
          continue;
        }
      }
      if (t < _whole.size() && (unicode_class(t, ranges) || perl_class(t, ranges))) continue;
      const size_t range_start = t;
      const uint32_t lo = class_char(t);
      uint32_t hi = lo;
      if (_whole.size() - t >= 2 && _whole[t] == '-' && _whole[t + 1] != ']') {
        ++t;
        hi = class_char(t);
        if (hi < lo) refuse("invalid character class range", _whole.substr(range_start, t - range_start));
      }
      ranges.push_back({lo, hi});
    }
    ++t;
    klass(negate ? negated(ranges) : std::move(ranges));
    return t;
  }

  std::string_view _whole;
  unsigned _flags = kOneLine;
  int _caps = 0;
  bool _folds = false;
  std::vector<std::string> _names{""};
  std::vector<Frame> _frames;
};

// --- The program: Pike's VM, as RE2 and Go run it, so each step of the input
// visits each instruction at most once.

enum class Code : uint8_t { klass, any, any_not_nl, split, jump, save, assertion, match };

struct Inst {
  Code code;
  Op assertion = Op::empty;
  uint32_t x = 0;  // split: the preferred branch; jump: the target; save: the slot; klass: the first range
  uint32_t y = 0;  // split: the other branch; klass: the range count
};

size_t size_of(const Node& node) {
  const auto sum = [&] {
    size_t total = 0;
    for (const auto& sub : node.subs) total = std::min(kMaxInstructions + 1, total + size_of(*sub));
    return total;
  };
  switch (node.op) {
    case Op::empty:
      return 0;
    case Op::concat:
      return sum();
    case Op::alternate:
      return std::min(kMaxInstructions + 1, sum() + 2 * node.subs.size());
    case Op::capture:
      return size_of(*node.subs[0]) + 2;
    case Op::star:
    case Op::plus:
    case Op::quest:
      return size_of(*node.subs[0]) + 2;
    case Op::repeat: {
      const size_t copies = static_cast<size_t>(node.max < 0 ? node.min + 1 : node.max);
      return std::min(kMaxInstructions + 1, copies * (size_of(*node.subs[0]) + 2));
    }
    default:
      return 1;
  }
}

class Compiler {
 public:
  Compiler(std::vector<Inst>& program, Ranges& ranges) : _program(program), _ranges(ranges) {}

  void compile(const Node& node) {
    switch (node.op) {
      case Op::empty:
        return;
      case Op::literal:
        emit({Code::klass, Op::empty, static_cast<uint32_t>(_ranges.size()), static_cast<uint32_t>(node.ranges.size())});
        _ranges.insert(_ranges.end(), node.ranges.begin(), node.ranges.end());
        return;
      case Op::any:
        emit({Code::any});
        return;
      case Op::any_not_nl:
        emit({Code::any_not_nl});
        return;
      case Op::concat:
        for (const auto& sub : node.subs) compile(*sub);
        return;
      case Op::alternate: {
        std::vector<size_t> ends;
        for (size_t i = 0; i < node.subs.size(); ++i) {
          if (i + 1 == node.subs.size()) {
            compile(*node.subs[i]);
            break;
          }
          const size_t split = emit({Code::split});
          _program[split].x = here();
          compile(*node.subs[i]);
          ends.push_back(emit({Code::jump}));
          _program[split].y = here();
        }
        for (const size_t end : ends) _program[end].x = here();
        return;
      }
      case Op::capture:
        emit({Code::save, Op::empty, static_cast<uint32_t>(2 * node.cap)});
        compile(*node.subs[0]);
        emit({Code::save, Op::empty, static_cast<uint32_t>(2 * node.cap + 1)});
        return;
      case Op::star:
        star(*node.subs[0], node.greedy);
        return;
      case Op::plus:
        plus(*node.subs[0], node.greedy);
        return;
      case Op::quest:
        quest(*node.subs[0], node.greedy);
        return;
      case Op::repeat:
        repeat(node);
        return;
      default:
        emit({Code::assertion, node.op});
        return;
    }
  }

 private:
  uint32_t here() const { return static_cast<uint32_t>(_program.size()); }
  size_t emit(Inst inst) {
    _program.push_back(inst);
    return _program.size() - 1;
  }
  void branch(size_t split, uint32_t into, uint32_t out, bool greedy) {
    _program[split].x = greedy ? into : out;
    _program[split].y = greedy ? out : into;
  }
  void star(const Node& sub, bool greedy) {
    const size_t split = emit({Code::split});
    compile(sub);
    emit({Code::jump, Op::empty, static_cast<uint32_t>(split)});
    branch(split, static_cast<uint32_t>(split + 1), here(), greedy);
  }
  void plus(const Node& sub, bool greedy) {
    const uint32_t start = here();
    compile(sub);
    const size_t split = emit({Code::split});
    branch(split, start, here(), greedy);
  }
  void quest(const Node& sub, bool greedy) {
    const size_t split = emit({Code::split});
    compile(sub);
    branch(split, static_cast<uint32_t>(split + 1), here(), greedy);
  }
  // As Go's simplify writes x{n,m}: n copies, then x* or x+ for no maximum,
  // else m-n nested optional copies.
  void repeat(const Node& node) {
    const Node& sub = *node.subs[0];
    if (node.max < 0) {
      if (node.min == 0) return star(sub, node.greedy);
      for (int i = 1; i < node.min; ++i) compile(sub);
      return plus(sub, node.greedy);
    }
    for (int i = 0; i < node.min; ++i) compile(sub);
    std::vector<size_t> splits;
    for (int i = node.min; i < node.max; ++i) {
      splits.push_back(emit({Code::split}));
      compile(sub);
    }
    for (const size_t split : splits) branch(split, static_cast<uint32_t>(split + 1), here(), node.greedy);
  }

  std::vector<Inst>& _program;
  Ranges& _ranges;
};

bool within(const UnicodeTable& table, uint32_t r) {
  const auto* end = table.ranges + table.size;
  const auto* at = std::upper_bound(table.ranges, end, r, [](uint32_t c, const Range& range) { return c < range.lo; });
  return at != table.ranges && r <= (at - 1)->hi;
}

// Go's unicode.IsPrint: letters, marks, numbers, punctuation, symbols and
// the ASCII space.
bool printable(uint32_t r) {
  if (r == ' ') return true;
  static constexpr std::string_view kinds[] = {"L", "M", "N", "P", "S"};
  return std::any_of(std::begin(kinds), std::end(kinds), [r](std::string_view name) {
    const auto* table = unicode_table(name);
    return table && within(*table, r);
  });
}

}  // namespace

std::string go_quoted(std::string_view text) {
  static constexpr char hex[] = "0123456789abcdef";
  std::string out = "\"";
  const auto escaped = [&](char kind, uint32_t r, int digits) {
    out += '\\';
    out += kind;
    for (int shift = 4 * (digits - 1); shift >= 0; shift -= 4) out += hex[(r >> shift) & 0xF];
  };
  for (size_t i = 0; i < text.size();) {
    const auto [r, width] = decode(text, i);
    if (r == kReplacement && width == 1) {
      escaped('x', static_cast<unsigned char>(text[i]), 2);
      ++i;
      continue;
    }
    i += width;
    if (r == '"' || r == '\\') {
      out += '\\';
      out += static_cast<char>(r);
    } else if (printable(r)) {
      out.append(text.substr(i - width, width));
    } else if (r == '\a' || r == '\b' || r == '\f' || r == '\n' || r == '\r' || r == '\t' || r == '\v') {
      out += '\\';
      out += "abtnvfr"[std::string_view("\a\b\t\n\v\f\r").find(static_cast<char>(r))];
    } else if (r < ' ' || r == 0x7F) {
      escaped('x', r, 2);
    } else if (r < 0x10000) {
      escaped('u', r, 4);
    } else {
      escaped('U', r, 8);
    }
  }
  out += '"';
  return out;
}

struct Regexp::Program {
  std::vector<Inst> program;
  Ranges ranges;
  std::vector<std::string> names;
  size_t slots = 0;

  bool in_class(const Inst& inst, uint32_t r) const {
    const auto* first = ranges.data() + inst.x;
    const auto* last = first + inst.y;
    const auto* at = std::upper_bound(first, last, r, [](uint32_t c, const Range& range) { return c < range.lo; });
    return at != first && r <= (at - 1)->hi;
  }
};

namespace {

// The threads of one step, by priority, each with its slots, and which
// instructions this step has already reached.
struct Threads {
  std::vector<uint32_t> pcs;
  std::vector<size_t> slots;
  std::vector<uint32_t> seen;  // the step each instruction was last reached in
  uint32_t step = 0;

  void clear(uint32_t next_step) {
    pcs.clear();
    slots.clear();
    step = next_step;
  }
};

bool holds(Op assertion, std::string_view text, size_t at) {
  const bool before_word = at > 0 && is_word(static_cast<unsigned char>(text[at - 1]));
  const bool after_word = at < text.size() && is_word(static_cast<unsigned char>(text[at]));
  switch (assertion) {
    case Op::begin_text:
      return at == 0;
    case Op::end_text:
      return at == text.size();
    case Op::begin_line:
      return at == 0 || text[at - 1] == '\n';
    case Op::end_line:
      return at == text.size() || text[at] == '\n';
    case Op::word_boundary:
      return before_word != after_word;
    case Op::no_word_boundary:
      return before_word == after_word;
    default:
      return false;
  }
}

struct Pending {
  uint32_t pc;
  bool restore;
  uint32_t slot;
  size_t value;
};

// Follows every instruction that consumes nothing from `start`, in priority
// order, adding the ones that consume (and the match) to `into`.
void add(const std::vector<Inst>& program, Threads& into, uint32_t start, std::vector<size_t>& slots, std::string_view text, size_t at,
         std::vector<Pending>& stack) {
  stack.clear();
  stack.push_back({start, false, 0, 0});
  while (!stack.empty()) {
    const Pending top = stack.back();
    stack.pop_back();
    if (top.restore) {
      slots[top.slot] = top.value;
      continue;
    }
    uint32_t pc = top.pc;
    for (;;) {
      if (into.seen[pc] == into.step) break;
      into.seen[pc] = into.step;
      const Inst& inst = program[pc];
      if (inst.code == Code::jump) {
        pc = inst.x;
      } else if (inst.code == Code::split) {
        stack.push_back({inst.y, false, 0, 0});
        pc = inst.x;
      } else if (inst.code == Code::save) {
        stack.push_back({0, true, inst.x, slots[inst.x]});
        slots[inst.x] = at;
        ++pc;
      } else if (inst.code == Code::assertion) {
        if (!holds(inst.assertion, text, at)) break;
        ++pc;
      } else {
        into.pcs.push_back(pc);
        into.slots.insert(into.slots.end(), slots.begin(), slots.end());
        break;
      }
    }
  }
}

}  // namespace

Regexp::Regexp(std::string_view pattern) : _program(nullptr) {
  auto program = std::make_unique<Program>();
  Parser parser(pattern);
  auto root = parser.parse();
  if (parser.folds()) {
    throw RegexpError{"ignoring case (the i flag, or (?i)) is not available yet: it waits for Dannan 0.16.0's case folding"};
  }
  if (size_of(*root) + 3 > kMaxInstructions) refuse("expression too large", pattern);
  program->names = std::move(parser.names());
  program->slots = 2 * (static_cast<size_t>(parser.caps()) + 1);
  program->program.push_back({Code::save, Op::empty, 0});
  Compiler(program->program, program->ranges).compile(*root);
  program->program.push_back({Code::save, Op::empty, 1});
  program->program.push_back({Code::match});
  _program = program.release();
}

Regexp::~Regexp() { delete _program; }
Regexp::Regexp(Regexp&& other) noexcept : _program(std::exchange(other._program, nullptr)) {}
Regexp& Regexp::operator=(Regexp&& other) noexcept {
  if (this != &other) {
    delete _program;
    _program = std::exchange(other._program, nullptr);
  }
  return *this;
}

const std::vector<std::string>& Regexp::names() const { return _program->names; }

std::optional<Regexp::Match> Regexp::find(std::string_view text, size_t from) const {
  const auto& program = _program->program;
  const size_t slots = _program->slots;
  Threads now, next;
  now.seen.assign(program.size(), 0);
  next.seen.assign(program.size(), 0);
  uint32_t step = 1;
  now.clear(step);
  std::vector<size_t> fresh(slots, kNone), working;
  std::vector<Pending> stack;
  std::optional<std::vector<size_t>> best;
  for (size_t at = from;;) {
    if (!best) {
      working = fresh;
      add(program, now, 0, working, text, at, stack);
    }
    if (now.pcs.empty() && best) break;
    uint32_t r = 0;
    size_t width = 0;
    if (at < text.size()) std::tie(r, width) = decode(text, at);
    next.clear(++step);
    for (size_t i = 0; i < now.pcs.size(); ++i) {
      const Inst& inst = program[now.pcs[i]];
      const auto mine = now.slots.begin() + static_cast<std::ptrdiff_t>(i * slots);
      if (inst.code == Code::match) {
        best.emplace(mine, mine + static_cast<std::ptrdiff_t>(slots));
        break;
      }
      if (at >= text.size()) continue;
      const bool takes = inst.code == Code::any || (inst.code == Code::any_not_nl && r != '\n') || (inst.code == Code::klass && _program->in_class(inst, r));
      if (!takes) continue;
      working.assign(mine, mine + static_cast<std::ptrdiff_t>(slots));
      add(program, next, now.pcs[i] + 1, working, text, at + width, stack);
    }
    if (at >= text.size()) break;
    std::swap(now, next);
    at += width;
  }
  if (!best) return std::nullopt;
  Match match(slots / 2);
  for (size_t i = 0; i < match.size(); ++i) {
    if ((*best)[2 * i] != kNone && (*best)[2 * i + 1] != kNone) match[i] = {(*best)[2 * i], (*best)[2 * i + 1]};
  }
  return match;
}

std::vector<Regexp::Match> Regexp::find_all(std::string_view text) const {
  std::vector<Match> out;
  size_t previous_end = kNone;
  bool previous_empty = false;
  for (size_t at = 0; at <= text.size();) {
    auto match = find(text, at);
    if (!match) break;
    const Span whole = (*match)[0];
    bool keep = true;
    if (whole.end == at) {
      // An empty match: Go drops one next to the previous match; gojq keeps it
      // unless that match was this same empty one.
      if (whole.begin == previous_end && previous_empty) keep = false;
      at += at < text.size() ? decode(text, at).second : 1;
    } else {
      at = whole.end;
    }
    previous_end = whole.end;
    if (keep) {
      previous_empty = whole.begin == whole.end;
      out.push_back(std::move(*match));
    }
  }
  return out;
}

}  // namespace ilmarinen::cli
