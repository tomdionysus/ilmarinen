//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/cli/template.h"

#include <algorithm>
#include <boost/regex.hpp>
#include <charconv>
#include <cmath>
#include <cstring>
#include <limits>
#include <map>
#include <optional>
#include <set>
#include <span>

#include "ilmarinen/cli/table.h"

namespace ilmarinen::cli {

using dannan::json::array;
using dannan::json::kind;
using dannan::json::object;
using dannan::json::value;

namespace {

constexpr size_t longest_template = 64 * 1024;
constexpr int deepest = 256;
// Calls of one template from another, nested.
constexpr int deepest_call = 1000;

[[noreturn]] void fail(int line, const std::string& why) { throw TemplateError("template: line " + std::to_string(line) + ": " + why); }

// A rune of UTF-8 at `at`, and its length; a byte that begins none is itself, as U+FFFD.
std::pair<char32_t, size_t> rune_at(std::string_view text, size_t at) {
  const auto byte = static_cast<unsigned char>(text[at]);
  if (byte < 0x80) return {byte, 1};
  const size_t length = byte >= 0xf0 ? 4 : byte >= 0xe0 ? 3 : byte >= 0xc0 ? 2 : 0;
  if (length == 0 || byte > 0xf4 || at + length > text.size()) return {0xfffd, 1};
  char32_t rune = byte & (0x7f >> length);
  for (size_t i = 1; i < length; i++) {
    const auto next = static_cast<unsigned char>(text[at + i]);
    if ((next & 0xc0) != 0x80) return {0xfffd, 1};
    rune = rune << 6 | (next & 0x3f);
  }
  constexpr char32_t least[] = {0, 0, 0x80, 0x800, 0x10000};
  if (rune < least[length] || rune > 0x10ffff || (rune >= 0xd800 && rune < 0xe000)) return {0xfffd, 1};
  return {rune, length};
}

void put_rune(std::string& out, char32_t rune) {
  if (rune > 0x10ffff || (rune >= 0xd800 && rune < 0xe000)) rune = 0xfffd;
  if (rune < 0x80) {
    out += static_cast<char>(rune);
  } else if (rune < 0x800) {
    out += static_cast<char>(0xc0 | rune >> 6), out += static_cast<char>(0x80 | (rune & 0x3f));
  } else if (rune < 0x10000) {
    out += static_cast<char>(0xe0 | rune >> 12), out += static_cast<char>(0x80 | (rune >> 6 & 0x3f)), out += static_cast<char>(0x80 | (rune & 0x3f));
  } else {
    out += static_cast<char>(0xf0 | rune >> 18), out += static_cast<char>(0x80 | (rune >> 12 & 0x3f));
    out += static_cast<char>(0x80 | (rune >> 6 & 0x3f)), out += static_cast<char>(0x80 | (rune & 0x3f));
  }
}

size_t rune_count(std::string_view text) {
  size_t count = 0;
  for (size_t at = 0; at < text.size(); at += rune_at(text, at).second) count++;
  return count;
}

// Go's %#U of a rune: U+002D '-'.
std::string named_rune(char32_t rune) {
  char code[16];
  std::snprintf(code, sizeof code, "U+%04X", static_cast<unsigned>(rune));
  std::string out = code;
  if (rune >= 0x20 && rune != 0x7f) {
    out += " '";
    put_rune(out, rune);
    out += "'";
  }
  return out;
}

// ---- Words ----

struct Token {
  enum class Type {
    text,
    left,
    right,
    space,
    identifier,
    keyword,
    boolean,
    dot,
    field,
    variable,
    declare,
    assign,
    comma,
    pipe,
    left_paren,
    right_paren,
    string,
    raw,
    character,
    number,
    end
  };
  Type type;
  std::string text;
  int line;
};
using T = Token::Type;

bool is_space(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }
bool is_word(char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_' || static_cast<unsigned char>(c) >= 0x80; }

const std::set<std::string, std::less<>> keywords = {"block", "break", "continue", "define", "else", "end", "if", "range", "nil", "template", "with"};

std::vector<Token> words_of(std::string_view text) {
  std::vector<Token> out;
  int line = 1;
  const auto lines_in = [](std::string_view part) { return static_cast<int>(std::count(part.begin(), part.end(), '\n')); };
  size_t at = 0;
  while (at < text.size()) {
    auto opens = text.find("{{", at);
    if (opens == std::string_view::npos) opens = text.size();
    const bool trim_left =
        opens + 3 < text.size() + 1 && opens + 2 < text.size() && text[opens + 2] == '-' && opens + 3 < text.size() && is_space(text[opens + 3]);
    size_t text_end = opens;
    if (trim_left)
      while (text_end > at && is_space(text[text_end - 1])) text_end--;
    if (text_end > at) out.push_back({T::text, std::string(text.substr(at, text_end - at)), line});
    line += lines_in(text.substr(at, opens - at));
    if (opens == text.size()) break;
    at = opens + (trim_left ? 3 : 2);
    // A comment is the whole of its action.
    size_t from = at;
    while (trim_left && from < text.size() && is_space(text[from])) from++;
    if (text.substr(trim_left ? from : at).starts_with("/*")) {
      const auto closes = text.find("*/", at);
      if (closes == std::string_view::npos) fail(line, "unclosed comment");
      line += lines_in(text.substr(at, closes - at));
      at = closes + 2;
      if (text.substr(at).starts_with("}}")) {
        at += 2;
      } else if (at < text.size() && is_space(text[at]) && text.substr(at + 1).starts_with("-}}")) {
        at += 4;
        while (at < text.size() && is_space(text[at])) line += text[at++] == '\n';
      } else {
        fail(line, "comment ends before closing delimiter");
      }
      continue;
    }
    out.push_back({T::left, "{{", line});
    int parens = 0;
    for (;;) {
      if (at >= text.size()) fail(line, "unclosed action");
      const char c = text[at];
      if (text.substr(at).starts_with("}}")) {
        if (parens > 0) fail(line, "unclosed left paren");
        out.push_back({T::right, "}}", line});
        at += 2;
        break;
      }
      if (is_space(c)) {
        size_t end = at;
        while (end < text.size() && is_space(text[end])) end++;
        if (text.substr(end).starts_with("-}}")) {
          if (parens > 0) fail(line, "unclosed left paren");
          line += lines_in(text.substr(at, end - at));
          out.push_back({T::right, "}}", line});
          at = end + 3;
          while (at < text.size() && is_space(text[at])) line += text[at++] == '\n';
          break;
        }
        out.push_back({T::space, " ", line});
        line += lines_in(text.substr(at, end - at));
        at = end;
        continue;
      }
      const auto ends_word = [&](size_t end) {
        if (end >= text.size()) return;
        const char next = text[end];
        if (is_space(next) || std::strchr(".,|:)(", next) != nullptr || text.substr(end).starts_with("}}")) return;
        fail(line, "bad character " + named_rune(rune_at(text, end).first));
      };
      const auto number_at = [&](size_t start) {
        size_t end = start;
        if (text[end] == '+' || text[end] == '-') end++;
        std::string_view digits = "0123456789_";
        if (text.substr(end).starts_with("0x") || text.substr(end).starts_with("0X"))
          digits = "0123456789abcdefABCDEF_", end += 2;
        else if (text.substr(end).starts_with("0b") || text.substr(end).starts_with("0B"))
          digits = "01_", end += 2;
        else if (text.substr(end).starts_with("0o") || text.substr(end).starts_with("0O"))
          digits = "01234567_", end += 2;
        const auto run = [&](std::string_view of) {
          while (end < text.size() && of.find(text[end]) != std::string_view::npos) end++;
        };
        run(digits);
        if (end < text.size() && text[end] == '.') end++, run(digits);
        if (end < text.size() && std::strchr(digits.size() > 16 ? "pP" : "eEpP", text[end]) != nullptr && text[end] != '\0') {
          end++;
          if (end < text.size() && (text[end] == '+' || text[end] == '-')) end++;
          run("0123456789_");
        }
        if (end < text.size() && text[end] == 'i') end++;
        if (end < text.size() && is_word(text[end])) {
          while (end < text.size() && is_word(text[end])) end++;
          fail(line, "bad number syntax: \"" + std::string(text.substr(start, end - start)) + "\"");
        }
        out.push_back({T::number, std::string(text.substr(start, end - start)), line});
        at = end;
      };
      if (c == '"' || c == '`' || c == '\'') {
        size_t end = at + 1;
        while (end < text.size() && text[end] != c) {
          if (c != '`' && text[end] == '\\') end++;
          if (c != '`' && end < text.size() && text[end] == '\n') end = text.size();
          end++;
        }
        if (end >= text.size())
          fail(line, c == '"' ? "unterminated quoted string" : c == '`' ? "unterminated raw quoted string" : "unterminated character constant");
        out.push_back({c == '"' ? T::string : c == '`' ? T::raw : T::character, std::string(text.substr(at, end + 1 - at)), line});
        line += lines_in(text.substr(at, end - at));
        at = end + 1;
      } else if (c == '$') {
        size_t end = at + 1;
        while (end < text.size() && is_word(text[end])) end++;
        out.push_back({T::variable, std::string(text.substr(at, end - at)), line});
        ends_word(end);
        at = end;
      } else if (c == '.' && at + 1 < text.size() && std::isdigit(static_cast<unsigned char>(text[at + 1]))) {
        number_at(at);
      } else if (c == '.') {
        size_t end = at + 1;
        while (end < text.size() && is_word(text[end])) end++;
        out.push_back({end == at + 1 ? T::dot : T::field, std::string(text.substr(at, end - at)), line});
        ends_word(end);
        at = end;
      } else if (std::isdigit(static_cast<unsigned char>(c)) ||
                 ((c == '+' || c == '-') && at + 1 < text.size() && std::isdigit(static_cast<unsigned char>(text[at + 1])))) {
        number_at(at);
      } else if (is_word(c)) {
        size_t end = at;
        while (end < text.size() && is_word(text[end])) end++;
        const std::string word(text.substr(at, end - at));
        out.push_back({word == "true" || word == "false" ? T::boolean : keywords.contains(word) ? T::keyword : T::identifier, word, line});
        ends_word(end);
        at = end;
      } else if (text.substr(at).starts_with(":=")) {
        out.push_back({T::declare, ":=", line}), at += 2;
      } else if (c == '=' || c == ',' || c == '|') {
        out.push_back({c == '=' ? T::assign : c == ',' ? T::comma : T::pipe, std::string(1, c), line}), at++;
      } else if (c == '(') {
        if (++parens > deepest) fail(line, "max expression depth exceeded");
        out.push_back({T::left_paren, "(", line}), at++;
      } else if (c == ')') {
        if (--parens < 0) fail(line, "unexpected right paren");
        out.push_back({T::right_paren, ")", line}), at++;
      } else {
        fail(line, "bad character " + named_rune(rune_at(text, at).first));
      }
    }
  }
  out.push_back({T::end, "", line});
  return out;
}

// Go's escapes in a quoted string or character, its quotes taken off.
std::optional<std::string> unquoted(std::string_view quoted, int line) {
  const char quote = quoted.front();
  const auto inside = quoted.substr(1, quoted.size() - 2);
  if (quote == '`') {
    std::string out;
    for (const char c : inside)
      if (c != '\r') out += c;
    return out;
  }
  std::string out;
  for (size_t at = 0; at < inside.size();) {
    if (inside[at] != '\\') {
      if (inside[at] == quote) return std::nullopt;
      out += inside[at++];
      continue;
    }
    if (++at >= inside.size()) return std::nullopt;
    const char c = inside[at++];
    const auto hex = [&](size_t count) -> std::optional<uint32_t> {
      if (at + count > inside.size()) return std::nullopt;
      uint32_t got = 0;
      if (std::from_chars(inside.data() + at, inside.data() + at + count, got, 16).ptr != inside.data() + at + count) return std::nullopt;
      at += count;
      return got;
    };
    switch (c) {
      case 'a':
        out += '\a';
        break;
      case 'b':
        out += '\b';
        break;
      case 'f':
        out += '\f';
        break;
      case 'n':
        out += '\n';
        break;
      case 'r':
        out += '\r';
        break;
      case 't':
        out += '\t';
        break;
      case 'v':
        out += '\v';
        break;
      case '\\':
        out += '\\';
        break;
      case '\'':
      case '"':
        if (c != quote) return std::nullopt;
        out += c;
        break;
      case 'x': {
        const auto byte = hex(2);
        if (!byte) return std::nullopt;
        if (quote == '\'')
          put_rune(out, *byte);
        else
          out += static_cast<char>(*byte);
        break;
      }
      case 'u':
      case 'U': {
        const auto rune = hex(c == 'u' ? 4 : 8);
        if (!rune || *rune > 0x10ffff || (*rune >= 0xd800 && *rune < 0xe000)) return std::nullopt;
        put_rune(out, *rune);
        break;
      }
      default: {
        if (c < '0' || c > '7' || at + 2 > inside.size()) return std::nullopt;
        uint32_t byte = c - '0';
        for (int i = 0; i < 2; i++) {
          if (inside[at] < '0' || inside[at] > '7') return std::nullopt;
          byte = byte * 8 + (inside[at++] - '0');
        }
        if (byte > 255) return std::nullopt;
        out += static_cast<char>(byte);
      }
    }
  }
  (void)line;
  return out;
}

// A number constant as Go reads one: whole where it can be, else a float.
value number_of(const std::string& written, int line) {
  if (written.ends_with('i')) fail(line, "complex numbers are not supported: \"" + written + "\"");
  const auto bad = [&]() -> value { fail(line, "bad number syntax: \"" + written + "\""); };
  std::string digits;
  for (size_t i = 0; i < written.size(); i++) {
    if (written[i] != '_') {
      digits += written[i];
      continue;
    }
    if (i == 0 || i + 1 == written.size() || !std::isxdigit(static_cast<unsigned char>(written[i + 1]))) return bad();
  }
  bool negative = false;
  std::string_view rest = digits;
  if (rest.starts_with('+') || rest.starts_with('-')) negative = rest.front() == '-', rest.remove_prefix(1);
  int base = 10;
  if (rest.size() > 1 && rest[0] == '0') {
    const char b = static_cast<char>(std::tolower(rest[1]));
    if (b == 'x')
      base = 16, rest.remove_prefix(2);
    else if (b == 'b')
      base = 2, rest.remove_prefix(2);
    else if (b == 'o')
      base = 8, rest.remove_prefix(2);
    else if (rest.find_first_of(".eE") == std::string_view::npos)
      base = 8, rest.remove_prefix(1);
  }
  if (rest.empty()) return bad();
  if (rest.find_first_of(base == 16 ? ".pP" : ".eEpP") == std::string_view::npos) {
    uint64_t whole = 0;
    const auto [end, why] = std::from_chars(rest.data(), rest.data() + rest.size(), whole, base);
    if (end != rest.data() + rest.size()) return bad();
    if (why == std::errc::result_out_of_range) {
      if (base != 10) return bad();
      double big = 0;
      std::from_chars(rest.data(), rest.data() + rest.size(), big);
      return value(negative ? -big : big);
    }
    if (!negative) return whole <= uint64_t(std::numeric_limits<int64_t>::max()) ? value(int64_t(whole)) : value(whole);
    if (whole <= uint64_t(std::numeric_limits<int64_t>::max()) + 1) return value(int64_t(0 - whole));
    return value(-double(whole));
  }
  if (base != 10 && base != 16) return bad();
  double got = 0;
  const auto [end, why] = std::from_chars(rest.data(), rest.data() + rest.size(), got, base == 16 ? std::chars_format::hex : std::chars_format::general);
  if (end != rest.data() + rest.size() || why != std::errc()) return bad();
  if (base == 16 && rest.find_first_of("pP") == std::string_view::npos) return bad();
  return value(negative ? -got : got);
}

}  // namespace

// ---- The tree ----

// Named apart, as nothing outside this file may meet them.
namespace template_tree {

struct Pipe;

struct Operand {
  enum class Kind { dot, variable, field, constant, nil, function, pipe } kind;
  std::string name;
  std::vector<std::string> fields;
  value constant;
  std::shared_ptr<const Pipe> pipe;
  std::string written;
};

struct Command {
  std::vector<Operand> operands;
};

struct Pipe {
  std::vector<std::string> variables;
  bool assigns = false;
  std::vector<Command> commands;
  int line = 0;
};

struct Node {
  enum class Kind { text, action, when, range, with, call, stop, skip } kind;
  int line = 0;
  std::string text;
  std::shared_ptr<const Pipe> pipe;
  std::vector<Node> body;
  std::vector<Node> otherwise;
};

}  // namespace template_tree

using namespace template_tree;

struct Template::Parsed {
  std::vector<Node> root;
  std::map<std::string, std::vector<Node>, std::less<>> defined;
};

namespace {

struct Arity {
  size_t least;
  size_t most;
};
constexpr size_t any = std::numeric_limits<size_t>::max();

// Go's own, then gh's, then Sprig's that gh has.
const std::vector<std::pair<std::string, Arity>> functions = {
    {"and", {1, any}},      {"call", {1, any}},      {"html", {0, any}},     {"index", {1, any}},   {"slice", {1, any}},  {"js", {0, any}},
    {"len", {1, 1}},        {"not", {1, 1}},         {"or", {1, any}},       {"print", {0, any}},   {"printf", {1, any}}, {"println", {0, any}},
    {"urlquery", {0, any}}, {"eq", {1, any}},        {"ge", {2, 2}},         {"gt", {2, 2}},        {"le", {2, 2}},       {"lt", {2, 2}},
    {"ne", {2, 2}},         {"autocolor", {2, 2}},   {"color", {2, 2}},      {"hyperlink", {2, 2}}, {"join", {2, 2}},     {"pluck", {2, 2}},
    {"tablerow", {0, any}}, {"tablerender", {0, 0}}, {"timeago", {1, 1}},    {"timefmt", {2, 2}},   {"truncate", {2, 2}}, {"contains", {2, 2}},
    {"hasPrefix", {2, 2}},  {"hasSuffix", {2, 2}},   {"regexMatch", {2, 2}}, {"replace", {3, 3}},
};

const Arity* arity_of(std::string_view name) {
  for (const auto& [each, arity] : functions)
    if (each == name) return &arity;
  return nullptr;
}

std::string shown(const Token& token) {
  switch (token.type) {
    case T::end:
      return "EOF";
    case T::right:
      return "}}";
    case T::left:
      return "{{";
    case T::keyword:
      return "<" + token.text + ">";
    default:
      return "\"" + token.text + "\"";
  }
}

class Parser {
 public:
  explicit Parser(std::vector<Token> tokens) : _tokens(std::move(tokens)) {}

  Template::Parsed parse() {
    std::map<std::string, std::vector<Node>, std::less<>> defined;
    while (peek().type != T::end) {
      if (peek().type == T::left) {
        const size_t mark = _at;
        next();
        if (next_non_space().type == T::keyword && current().text == "define") {
          define();
          continue;
        }
        _at = mark;
      }
      auto [node, ended] = text_or_action();
      if (!ended.empty()) fail(current().line, "unexpected {{" + ended + "}}");
      _out.root.push_back(std::move(*node));
    }
    for (const auto& [name, line] : _called)
      if (!_out.defined.contains(name)) fail(line, "template \"" + name + "\" not defined");
    return std::move(_out);
  }

 private:
  const Token& peek() const { return _tokens[_at]; }
  const Token& current() const { return _tokens[_at == 0 ? 0 : _at - 1]; }
  const Token& next() { return _tokens[_at < _tokens.size() - 1 ? _at++ : _at]; }
  const Token& next_non_space() {
    while (peek().type == T::space) next();
    return next();
  }
  const Token& peek_non_space() {
    while (peek().type == T::space) next();
    return peek();
  }
  [[noreturn]] void unexpected(const Token& token, const std::string& context) { fail(token.line, "unexpected " + shown(token) + " in " + context); }
  void expect(T type, const std::string& context) {
    const auto& token = next_non_space();
    if (token.type != type) unexpected(token, context);
  }

  void deeper(int line) {
    if (++_depth > deepest) fail(line, "max control structure depth exceeded");
  }

  bool declared(std::string_view name) const { return std::find(_variables.begin(), _variables.end(), name) != _variables.end(); }

  std::string name_of(const std::string& context) {
    const auto& token = next_non_space();
    if (token.type != T::string && token.type != T::raw) unexpected(token, context);
    auto name = unquoted(token.text, token.line);
    if (!name) fail(token.line, "invalid syntax");
    return *name;
  }

  void keep(const std::string& name, std::vector<Node> body, int line) {
    auto& kept = _out.defined[name];
    if (!kept.empty() && !body.empty()) fail(line, "template: multiple definition of template \"" + name + "\"");
    if (!body.empty() || !_out.defined.contains(name)) kept = std::move(body);
  }

  void define() {
    const int line = current().line;
    const auto name = name_of("define clause");
    expect(T::right, "define clause");
    auto outer = std::exchange(_variables, {"$"});
    auto [body, ended] = list();
    if (ended != "end") fail(current().line, "unexpected {{" + ended + "}} in define clause");
    _variables = std::move(outer);
    keep(name, std::move(body), line);
  }

  // Nodes up to an {{end}} or {{else}}, which is named.
  std::pair<std::vector<Node>, std::string> list() {
    std::vector<Node> out;
    for (;;) {
      if (peek().type == T::end) fail(peek().line, "unexpected EOF");
      auto [node, ended] = text_or_action();
      if (!ended.empty()) return {std::move(out), ended};
      out.push_back(std::move(*node));
    }
  }

  std::pair<std::optional<Node>, std::string> text_or_action() {
    const auto& token = next();
    if (token.type == T::text) return {Node{Node::Kind::text, token.line, token.text, nullptr, {}, {}}, ""};
    if (token.type != T::left) unexpected(token, "input");
    return action();
  }

  std::pair<std::optional<Node>, std::string> action() {
    const auto& token = next_non_space();
    const int line = token.line;
    if (token.type == T::keyword) {
      const auto word = token.text;
      if (word == "end") {
        expect(T::right, "end");
        return {std::nullopt, "end"};
      }
      if (word == "else") {
        // {{else if}} and {{else with}} leave their word to be read.
        const auto& after = peek_non_space();
        if (after.type == T::keyword && (after.text == "if" || after.text == "with")) {
          _else_of = after.text;
          return {std::nullopt, "else"};
        }
        _else_of.clear();
        expect(T::right, "else");
        return {std::nullopt, "else"};
      }
      if (word == "if" || word == "with" || word == "range") return {control(word, line), ""};
      if (word == "break" || word == "continue") {
        if (_ranges == 0) fail(line, "{{" + word + "}} outside {{range}}");
        expect(T::right, "{{" + word + "}}");
        return {Node{word == "break" ? Node::Kind::stop : Node::Kind::skip, line, "", nullptr, {}, {}}, ""};
      }
      if (word == "template" || word == "block") {
        const auto name = name_of(word + " clause");
        std::shared_ptr<const Pipe> pipe;
        if (peek_non_space().type != T::right)
          pipe = pipeline(word + " clause", T::right);
        else
          next();
        if (word == "block") {
          deeper(line);
          auto outer = std::exchange(_variables, {"$"});
          auto [body, ended] = list();
          if (ended != "end") fail(current().line, "unexpected {{" + ended + "}} in block clause");
          _variables = std::move(outer);
          _depth--;
          keep(name, std::move(body), line);
        } else {
          _called.emplace_back(name, line);
        }
        return {Node{Node::Kind::call, line, name, pipe, {}, {}}, ""};
      }
      if (word != "nil") unexpected(token, "command");
    }
    _at--;
    return {Node{Node::Kind::action, line, "", pipeline("command", T::right), {}, {}}, ""};
  }

  Node control(const std::string& context, int line) {
    deeper(line);
    const size_t scope = _variables.size();
    Node out{context == "if" ? Node::Kind::when : context == "with" ? Node::Kind::with : Node::Kind::range, line, "", pipeline(context, T::right), {}, {}};
    if (context == "range") _ranges++;
    auto [body, ended] = list();
    if (context == "range") _ranges--;
    out.body = std::move(body);
    if (ended == "else") {
      if (!_else_of.empty() && _else_of == context && context != "range") {
        next_non_space();
        out.otherwise.push_back(control(context, current().line));
      } else if (!_else_of.empty()) {
        unexpected(peek(), "else");
      } else {
        auto [otherwise, last] = list();
        if (last != "end") fail(current().line, "expected end; found {{" + last + "}}");
        out.otherwise = std::move(otherwise);
      }
    }
    _variables.resize(scope);
    _depth--;
    return out;
  }

  std::shared_ptr<const Pipe> pipeline(const std::string& context, T end) {
    auto out = std::make_shared<Pipe>();
    out->line = peek_non_space().line;
    while (peek_non_space().type == T::variable) {
      const size_t mark = _at;
      const auto variable = next().text;
      const auto& after = peek_non_space();
      if (after.type == T::declare || after.type == T::assign) {
        next();
        out->assigns = after.type == T::assign;
        if (out->assigns && !declared(variable)) fail(after.line, "undefined variable \"" + variable + "\"");
        out->variables.push_back(variable);
        break;
      }
      if (after.type == T::comma) {
        next();
        out->variables.push_back(variable);
        if (context != "range" || out->variables.size() > 1) fail(after.line, "too many declarations in " + context);
        if (peek_non_space().type != T::variable) fail(after.line, "range can only initialize variables");
        continue;
      }
      _at = mark;
      break;
    }
    if (!out->variables.empty() && !out->assigns && out->variables.size() == 1 && _at > 0 && current().type != T::declare && current().type != T::assign)
      fail(out->line, "missing := after variables");
    for (;;) {
      const auto& token = next_non_space();
      if (token.type == end) break;
      switch (token.type) {
        case T::boolean:
        case T::character:
        case T::dot:
        case T::field:
        case T::identifier:
        case T::number:
        case T::raw:
        case T::string:
        case T::variable:
        case T::left_paren:
          _at--;
          out->commands.push_back(command());
          if (current().type == T::pipe && (peek_non_space().type == end)) fail(token.line, "missing value for command");
          break;
        case T::keyword:
          if (token.text == "nil") {
            _at--;
            out->commands.push_back(command());
            break;
          }
          [[fallthrough]];
        default:
          unexpected(token, context);
      }
    }
    if (out->commands.empty()) fail(out->line, "missing value for " + context);
    for (size_t stage = 0; stage < out->commands.size(); stage++) {
      const auto& first = out->commands[stage].operands.front();
      if (stage > 0 && (first.kind == Operand::Kind::constant || first.kind == Operand::Kind::dot || first.kind == Operand::Kind::nil))
        fail(out->line, "non executable command in pipeline stage " + std::to_string(stage + 1));
      if (first.kind == Operand::Kind::nil) fail(out->line, "nil is not a command");
      if (first.kind != Operand::Kind::function) continue;
      const auto& arity = *arity_of(first.name);
      const size_t given = out->commands[stage].operands.size() - 1 + (stage > 0 ? 1 : 0);
      if (given < arity.least || given > arity.most)
        fail(out->line, "wrong number of args for " + first.name + ": want " + (arity.most == any ? "at least " : "") + std::to_string(arity.least) + " got " +
                            std::to_string(given));
    }
    // A variable is seen from the end of its pipeline.
    if (!out->assigns)
      for (const auto& each : out->variables) _variables.push_back(each);
    return out;
  }

  Command command() {
    Command out;
    for (;;) {
      peek_non_space();
      if (auto each = operand()) out.operands.push_back(std::move(*each));
      const auto& token = next();
      if (token.type == T::space) continue;
      if (token.type == T::right || token.type == T::right_paren) {
        _at--;
      } else if (token.type != T::pipe) {
        unexpected(token, "operand");
      }
      break;
    }
    if (out.operands.empty()) fail(current().line, "empty command");
    return out;
  }

  std::optional<Operand> operand() {
    auto out = term();
    if (!out) return out;
    if (peek().type != T::field) return out;
    if (out->kind == Operand::Kind::constant || out->kind == Operand::Kind::nil || out->kind == Operand::Kind::dot)
      fail(peek().line, "unexpected . after term \"" + out->written + "\"");
    if (out->kind == Operand::Kind::function) {
      // A function's result, taken apart: as Go's chain of a call.
      Operand called{Operand::Kind::pipe, "", {}, nullptr, nullptr, out->written};
      auto pipe = std::make_shared<Pipe>();
      pipe->line = peek().line;
      pipe->commands.push_back(Command{{std::move(*out)}});
      called.pipe = pipe;
      out = std::move(called);
    }
    while (peek().type == T::field) out->fields.push_back(next().text.substr(1));
    return out;
  }

  std::optional<Operand> term() {
    const auto& token = next_non_space();
    using K = Operand::Kind;
    switch (token.type) {
      case T::identifier:
        if (!arity_of(token.text)) fail(token.line, "function \"" + token.text + "\" not defined");
        return Operand{K::function, token.text, {}, nullptr, nullptr, token.text};
      case T::dot:
        return Operand{K::dot, "", {}, nullptr, nullptr, "."};
      case T::keyword:
        if (token.text == "nil") return Operand{K::nil, "", {}, nullptr, nullptr, "nil"};
        break;
      case T::variable:
        if (!declared(token.text)) fail(token.line, "undefined variable \"" + token.text + "\"");
        return Operand{K::variable, token.text, {}, nullptr, nullptr, token.text};
      case T::field:
        return Operand{K::field, "", {token.text.substr(1)}, nullptr, nullptr, token.text};
      case T::boolean:
        return Operand{K::constant, "", {}, value(token.text == "true"), nullptr, token.text};
      case T::number:
        return Operand{K::constant, "", {}, number_of(token.text, token.line), nullptr, token.text};
      case T::character: {
        const auto inside = unquoted(token.text, token.line);
        if (!inside || inside->empty() || rune_at(*inside, 0).second != inside->size()) fail(token.line, "malformed character constant: " + token.text);
        return Operand{K::constant, "", {}, value(int64_t(rune_at(*inside, 0).first)), nullptr, token.text};
      }
      case T::left_paren: {
        auto inner = pipeline("parenthesized pipeline", T::right_paren);
        return Operand{K::pipe, "", {}, nullptr, inner, "(...)"};
      }
      case T::string:
      case T::raw: {
        auto text = unquoted(token.text, token.line);
        if (!text) fail(token.line, "invalid syntax");
        return Operand{K::constant, "", {}, value(*text), nullptr, token.text};
      }
      default:
        break;
    }
    _at--;
    return std::nullopt;
  }

  std::vector<Token> _tokens;
  size_t _at = 0;
  Template::Parsed _out;
  std::vector<std::string> _variables = {"$"};
  std::vector<std::pair<std::string, int>> _called;
  std::string _else_of;
  int _ranges = 0;
  int _depth = 0;
};

}  // namespace

// ---- Values, and Go's fmt over them ----

namespace {

// A value in hand: a part of the page, held by its owner, or one made here.
using Held = std::shared_ptr<const value>;

Held made_of(value made) { return std::make_shared<const value>(std::move(made)); }
Held nothing() { return made_of(value()); }
Held part_of(const Held& whole, const value& part) { return Held(whole, &part); }

std::string go_type(const value& v) {
  switch (v.kind()) {
    case kind::null:
      return "<nil>";
    case kind::bool_:
      return "bool";
    case kind::string:
      return "string";
    case kind::array:
      return "[]interface {}";
    case kind::object:
      return "map[string]interface {}";
    default:
      return "float64";
  }
}

bool is_number(const value& v) { return v.is_int64() || v.is_uint64() || v.is_double(); }

// A number as a whole one, where it is one.
struct Whole {
  bool negative;
  uint64_t magnitude;
};

std::optional<Whole> whole_of(const value& v) {
  if (v.is_int64()) {
    const int64_t i = v.as_int64();
    return Whole{i < 0, i < 0 ? 0 - static_cast<uint64_t>(i) : static_cast<uint64_t>(i)};
  }
  if (v.is_uint64()) return Whole{false, v.as_uint64()};
  if (!v.is_double()) return std::nullopt;
  const double d = v.as_double();
  if (!std::isfinite(d) || std::trunc(d) != d || std::fabs(d) >= 18446744073709551616.0) return std::nullopt;
  return Whole{d < 0, static_cast<uint64_t>(std::fabs(d))};
}

std::optional<int64_t> int_of(const value& v) {
  const auto whole = whole_of(v);
  if (!whole) return std::nullopt;
  if (!whole->negative && whole->magnitude <= uint64_t(std::numeric_limits<int64_t>::max())) return int64_t(whole->magnitude);
  if (whole->negative && whole->magnitude <= uint64_t(std::numeric_limits<int64_t>::max()) + 1) return int64_t(0 - whole->magnitude);
  return std::nullopt;
}

long double numeric(const value& v) {
  if (v.is_int64()) return v.as_int64();
  if (v.is_uint64()) return v.as_uint64();
  return v.as_double();
}

// Shortest digits that read back as `d`, and the exponent of the first: 1234.5 is 12345, 3.
std::pair<std::string, int> shortest(double d) {
  char text[64];
  const auto end = std::to_chars(text, text + sizeof text, std::fabs(d), std::chars_format::scientific).ptr;
  const std::string_view written(text, end - text);
  const auto e = written.find('e');
  std::string digits;
  for (const char c : written.substr(0, e))
    if (c != '.') digits += c;
  int exponent = 0;
  std::from_chars(written.data() + e + 1 + (written[e + 1] == '+'), end, exponent);
  return {digits, exponent};
}

// Go's %e of shortest digits, its exponent of two digits at least.
std::string as_exponent(const std::string& digits, int exponent, char e) {
  std::string out = digits.substr(0, 1);
  if (digits.size() > 1) out += "." + digits.substr(1);
  out += e;
  out += exponent < 0 ? '-' : '+';
  const auto shown = std::to_string(std::abs(exponent));
  return out + (shown.size() < 2 ? "0" : "") + shown;
}

std::string as_decimal(const std::string& digits, int exponent) {
  if (exponent < 0) return "0." + std::string(-exponent - 1, '0') + digits;
  if (static_cast<size_t>(exponent) + 1 >= digits.size()) return digits + std::string(exponent + 1 - digits.size(), '0');
  return digits.substr(0, exponent + 1) + "." + digits.substr(exponent + 1);
}

// %g with no precision: Go's shortest, with an exponent from `beyond` on.
std::string shortest_g(double d, int beyond, char e) {
  if (d == 0) return std::signbit(d) ? "-0" : "0";
  const auto [digits, exponent] = shortest(d);
  const auto body = exponent < -4 || exponent >= beyond ? as_exponent(digits, exponent, e) : as_decimal(digits, exponent);
  return (d < 0 ? "-" : "") + body;
}

std::string whole_text(const Whole& whole) { return (whole.negative ? "-" : "") + std::to_string(whole.magnitude); }

// A number as this prints one: a whole one exactly, any other in its shortest form.
std::string number_text(const value& v) {
  if (const auto whole = whole_of(v); whole && (!v.is_double() || std::fabs(v.as_double()) < 1e21)) return whole_text(*whole);
  return shortest_g(v.as_double(), 21, 'e');
}

// gh's text of a scalar: a fraction to two places.
std::optional<std::string> scalar_text(const value& v) {
  switch (v.kind()) {
    case kind::string:
      return std::string(v.get_string());
    case kind::null:
      return std::string();
    case kind::bool_:
      return std::string(v.as_bool() ? "true" : "false");
    case kind::array:
    case kind::object:
      return std::nullopt;
    default:
      if (whole_of(v)) return number_text(v);
      char text[512];
      std::snprintf(text, sizeof text, "%.2f", v.as_double());
      return std::string(text);
  }
}

bool printable(char32_t rune) { return rune >= 0x20 && rune != 0x7f && !(rune >= 0x80 && rune < 0xa0) && rune != 0xfffd && rune != 0xfeff; }

void escaped_rune(std::string& out, char32_t rune, char quote, bool ascii) {
  if (rune == static_cast<char32_t>(quote) || rune == '\\') {
    out += '\\';
    out += static_cast<char>(rune);
    return;
  }
  if (ascii ? (rune < 0x80 && printable(rune)) : printable(rune)) return put_rune(out, rune);
  char code[16];
  switch (rune) {
    case '\a':
      out += "\\a";
      return;
    case '\b':
      out += "\\b";
      return;
    case '\f':
      out += "\\f";
      return;
    case '\n':
      out += "\\n";
      return;
    case '\r':
      out += "\\r";
      return;
    case '\t':
      out += "\\t";
      return;
    case '\v':
      out += "\\v";
      return;
  }
  if (rune < 0x20 || rune == 0x7f)
    std::snprintf(code, sizeof code, "\\x%02x", static_cast<unsigned>(rune));
  else if (rune < 0x10000)
    std::snprintf(code, sizeof code, "\\u%04x", static_cast<unsigned>(rune));
  else
    std::snprintf(code, sizeof code, "\\U%08x", static_cast<unsigned>(rune));
  out += code;
}

// strconv.Quote, and QuoteToASCII.
std::string quoted(std::string_view text, bool ascii) {
  std::string out = "\"";
  for (size_t at = 0; at < text.size();) {
    const auto [rune, length] = rune_at(text, at);
    if (rune == 0xfffd && length == 1 && !text.substr(at).starts_with("\xef\xbf\xbd")) {
      char code[8];
      std::snprintf(code, sizeof code, "\\x%02x", static_cast<unsigned char>(text[at]));
      out += code;
    } else {
      escaped_rune(out, rune, '"', ascii);
    }
    at += length;
  }
  return out + "\"";
}

bool backquotable(std::string_view text) {
  for (size_t at = 0; at < text.size();) {
    const auto [rune, length] = rune_at(text, at);
    if (rune == '`' || rune == 0xfeff || (rune == 0xfffd && length == 1) || (rune < 0x20 && rune != '\t') || rune == 0x7f) return false;
    at += length;
  }
  return true;
}

// One printf conversion: Go's flags, width and precision.
struct Spec {
  bool plus = false, minus = false, sharp = false, space = false, zero = false;
  std::optional<int> width, precision;
  char verb = 'v';
  bool go_syntax = false;  // %#v
};

std::string formatted(const Spec& spec, const value& v, int depth);

std::string padded(const Spec& spec, std::string text) {
  if (!spec.width) return text;
  const size_t count = rune_count(text);
  if (count >= static_cast<size_t>(*spec.width)) return text;
  const std::string pad(*spec.width - count, spec.zero && !spec.minus ? '0' : ' ');
  return spec.minus ? text + pad : pad + text;
}

// A padding of spaces only, as Go's numbers have once their zeros are in.
std::string spaced(const Spec& spec, std::string text) {
  Spec only = spec;
  only.zero = false;
  return padded(only, std::move(text));
}

std::string bad_verb(char verb, const value* v) {
  std::string out = "%!";
  out += verb;
  out += "(";
  if (!v || v->is_null()) return out + "<nil>)";
  Spec plain;
  return out + go_type(*v) + "=" + formatted(plain, *v, 0) + ")";
}

std::string integer(const Spec& spec, const Whole& whole) {
  const char verb = spec.verb;
  uint64_t u = whole.magnitude;
  if (verb == 'c' || verb == 'q' || verb == 'U') {
    const char32_t rune = whole.negative || u > 0x10ffff ? 0xfffd : static_cast<char32_t>(u);
    std::string out;
    if (verb == 'c') {
      put_rune(out, rune);
    } else if (verb == 'q') {
      out = "'";
      escaped_rune(out, rune, '\'', spec.plus);
      out += "'";
    } else {
      char code[24];
      std::snprintf(code, sizeof code, "U+%04llX", static_cast<unsigned long long>(whole.negative ? 0xfffd : u));
      out = code;
      if (spec.sharp && printable(rune)) {
        out += " '";
        put_rune(out, rune);
        out += "'";
      }
    }
    return spaced(spec, out);
  }
  const int base = verb == 'b' ? 2 : verb == 'o' || verb == 'O' ? 8 : verb == 'x' || verb == 'X' ? 16 : 10;
  std::string digits;
  if (!(spec.precision && *spec.precision == 0 && u == 0)) {
    const char* const set = verb == 'X' ? "0123456789ABCDEF" : "0123456789abcdef";
    do digits.insert(digits.begin(), set[u % base]), u /= base;
    while (u > 0);
  }
  size_t least = 0;
  if (spec.precision)
    least = *spec.precision;
  else if (spec.zero && !spec.minus && spec.width)
    least = *spec.width - ((whole.negative || spec.plus || spec.space) ? 1 : 0);
  if (digits.size() < least) digits.insert(0, least - digits.size(), '0');
  std::string prefix;
  if (spec.sharp && base == 2) prefix = "0b";
  if (spec.sharp && base == 8 && digits.front() != '0') prefix = "0";
  if (spec.sharp && base == 16) prefix = verb == 'X' ? "0X" : "0x";
  if (verb == 'O') prefix = "0o";
  const std::string sign = whole.negative ? "-" : spec.plus ? "+" : spec.space ? " " : "";
  return spaced(spec, sign + prefix + digits);
}

std::string floating(const Spec& spec, double d) {
  char verb = spec.verb == 'v' ? 'g' : spec.verb == 'F' ? 'f' : spec.verb;
  std::string body;
  const bool negative = std::signbit(d);
  if (!std::isfinite(d)) {
    body = std::isnan(d) ? "NaN" : "Inf";
  } else if (verb == 'b') {
    int exponent = 0;
    const double fraction = std::frexp(std::fabs(d), &exponent);
    const auto mantissa = static_cast<uint64_t>(std::ldexp(fraction, 53));
    body = std::to_string(mantissa) + "p" + (exponent - 53 < 0 ? "-" : "+") + std::to_string(std::abs(exponent - 53));
  } else if (verb == 'x' || verb == 'X') {
    char text[128];
    if (spec.precision)
      std::snprintf(text, sizeof text, verb == 'x' ? "%.*a" : "%.*A", *spec.precision, std::fabs(d));
    else
      std::snprintf(text, sizeof text, verb == 'x' ? "%a" : "%A", std::fabs(d));
    body = text;
    // Go writes the exponent in two digits at least.
    const auto p = body.find_first_of("pP");
    if (p != std::string::npos && body.size() - p == 3) body.insert(p + 2, "0");
  } else if ((verb == 'g' || verb == 'G') && !spec.precision) {
    body = shortest_g(std::fabs(d), 6, verb == 'g' ? 'e' : 'E');
    if (spec.verb == 'v' && whole_of(value(d)) && std::fabs(d) < 1e21)
      body = whole_text(*whole_of(value(std::fabs(d))));
    else if (spec.verb == 'v')
      body = shortest_g(std::fabs(d), 21, 'e');
  } else {
    char text[512];
    const std::string format = std::string("%.*") + verb;
    std::snprintf(text, sizeof text, format.c_str(), spec.precision.value_or(6), std::fabs(d));
    body = text;
  }
  const std::string sign = negative && !std::isnan(d) ? "-" : spec.plus ? "+" : spec.space ? " " : "";
  if (spec.zero && !spec.minus && spec.width && std::isfinite(d) && rune_count(sign + body) < static_cast<size_t>(*spec.width))
    return sign + std::string(*spec.width - rune_count(sign + body), '0') + body;
  return spaced(spec, sign + body);
}

std::string go_syntax(const value& v, bool inside) {
  switch (v.kind()) {
    case kind::null:
      return inside ? "interface {}(nil)" : "<nil>";
    case kind::string:
      return quoted(v.get_string(), false);
    case kind::bool_:
      return v.as_bool() ? "true" : "false";
    case kind::array: {
      std::string out = "[]interface {}{";
      for (size_t i = 0; i < v.get_array().size(); i++) out += (i ? ", " : "") + go_syntax(v.get_array()[i], true);
      return out + "}";
    }
    case kind::object: {
      std::vector<std::string_view> keys;
      for (const auto& member : v.get_object()) keys.push_back(member.key());
      std::sort(keys.begin(), keys.end());
      std::string out = "map[string]interface {}{";
      for (size_t i = 0; i < keys.size(); i++) out += (i ? ", " : "") + quoted(keys[i], false) + ":" + go_syntax(v.get_object().at(keys[i]), true);
      return out + "}";
    }
    default:
      return number_text(v);
  }
}

// What Go's fmt prints for `v` by `spec`; a list or a map each of its members so.
std::string formatted(const Spec& spec, const value& v, int depth) {
  if (spec.go_syntax) return go_syntax(v, false);
  const char verb = spec.verb;
  if (verb == 'T') return padded(spec, go_type(v));
  switch (v.kind()) {
    case kind::null:
      return verb == 'v' ? padded(spec, "<nil>") : bad_verb(verb, nullptr);
    case kind::bool_:
      return verb == 'v' || verb == 't' ? padded(spec, v.as_bool() ? "true" : "false") : bad_verb(verb, &v);
    case kind::string: {
      std::string_view text = v.get_string();
      switch (verb) {
        case 'v':
        case 's':
          if (spec.precision) {
            size_t at = 0;
            for (int i = 0; i < *spec.precision && at < text.size(); i++) at += rune_at(text, at).second;
            text = text.substr(0, at);
          }
          return padded(spec, std::string(text));
        case 'q':
          if (spec.sharp && backquotable(text)) return padded(spec, "`" + std::string(text) + "`");
          return padded(spec, quoted(text, spec.plus));
        case 'x':
        case 'X': {
          if (spec.precision && static_cast<size_t>(*spec.precision) < text.size()) text = text.substr(0, *spec.precision);
          std::string out;
          for (size_t i = 0; i < text.size(); i++) {
            if (i > 0 && spec.space) out += ' ';
            if (spec.sharp && (i == 0 || spec.space)) out += verb == 'x' ? "0x" : "0X";
            char hex[4];
            std::snprintf(hex, sizeof hex, verb == 'x' ? "%02x" : "%02X", static_cast<unsigned char>(text[i]));
            out += hex;
          }
          return padded(spec, out);
        }
        default:
          return bad_verb(verb, &v);
      }
    }
    case kind::array: {
      std::string out = "[";
      for (size_t i = 0; i < v.get_array().size(); i++) out += (i ? " " : "") + formatted(spec, v.get_array()[i], depth + 1);
      return out + "]";
    }
    case kind::object: {
      std::vector<std::string_view> keys;
      for (const auto& member : v.get_object()) keys.push_back(member.key());
      std::sort(keys.begin(), keys.end());
      std::string out = "map[";
      for (size_t i = 0; i < keys.size(); i++)
        out += (i ? " " : "") + formatted(spec, value(keys[i]), depth + 1) + ":" + formatted(spec, v.get_object().at(keys[i]), depth + 1);
      return out + "]";
    }
    default:
      break;
  }
  const auto whole = whole_of(v);
  switch (verb) {
    case 'v':
      if (whole && (!v.is_double() || std::fabs(v.as_double()) < 1e21))
        return integer(Spec{spec.plus, spec.minus, false, spec.space, spec.zero, spec.width, spec.precision, 'd'}, *whole);
      return floating(spec, v.as_double());
    case 'd':
    case 'o':
    case 'O':
    case 'c':
    case 'q':
    case 'U':
      if (whole) return integer(spec, *whole);
      return bad_verb(verb, &v);
    case 'b':
    case 'x':
    case 'X':
      if (whole) return integer(spec, *whole);
      return floating(spec, v.as_double());
    case 'e':
    case 'E':
    case 'f':
    case 'F':
    case 'g':
    case 'G':
      return floating(spec, static_cast<double>(numeric(v)));
    default:
      return bad_verb(verb, &v);
  }
}

// Go's Sprint: a space between operands where neither is a string.
std::string sprint(const std::vector<Held>& args, bool line) {
  std::string out;
  for (size_t i = 0; i < args.size(); i++) {
    if (i > 0 && (line || (!args[i]->is_string() && !args[i - 1]->is_string()))) out += ' ';
    out += formatted(Spec{}, *args[i], 0);
  }
  return line ? out + "\n" : out;
}

constexpr int largest_width = 1000000;

// Go's Sprintf.
std::string go_sprintf(std::string_view format, const std::vector<Held>& args) {
  std::string out;
  size_t next = 0;
  bool reordered = false;
  for (size_t at = 0; at < format.size();) {
    const auto percent = format.find('%', at);
    out += format.substr(at, percent - at);
    if (percent == std::string_view::npos) break;
    at = percent + 1;
    Spec spec;
    bool good_index = true;
    // Flags.
    for (; at < format.size(); at++) {
      const char c = format[at];
      if (c == '#')
        spec.sharp = true;
      else if (c == '0')
        spec.zero = true;
      else if (c == '+')
        spec.plus = true;
      else if (c == '-')
        spec.minus = true;
      else if (c == ' ')
        spec.space = true;
      else
        break;
    }
    const auto index = [&] {
      if (at >= format.size() || format[at] != '[') return;
      reordered = true;
      const auto closes = format.find(']', at);
      int n = 0;
      if (closes == std::string_view::npos || std::from_chars(format.data() + at + 1, format.data() + closes, n).ptr != format.data() + closes || n < 1 ||
          static_cast<size_t>(n) > args.size()) {
        good_index = false;
        at = closes == std::string_view::npos ? format.size() : closes + 1;
        return;
      }
      next = n - 1;
      at = closes + 1;
    };
    const auto number = [&]() -> std::optional<int> {
      size_t end = at;
      long long n = 0;
      while (end < format.size() && std::isdigit(static_cast<unsigned char>(format[end]))) {
        if (n <= largest_width) n = n * 10 + (format[end] - '0');
        end++;
      }
      if (end == at) return std::nullopt;
      at = end;
      return n > largest_width ? -1 : static_cast<int>(n);
    };
    const auto from_argument = [&]() -> std::optional<int> {
      if (next >= args.size()) return std::nullopt;
      const auto n = int_of(*args[next++]);
      if (!n || *n > largest_width || *n < -largest_width) return std::nullopt;
      return static_cast<int>(*n);
    };
    index();
    if (at < format.size() && format[at] == '*') {
      at++;
      if (const auto n = from_argument()) {
        spec.width = std::abs(*n);
        if (*n < 0) spec.minus = true;
      } else {
        out += "%!(BADWIDTH)";
      }
    } else if (const auto n = number()) {
      if (*n < 0)
        out += "%!(BADWIDTH)";
      else
        spec.width = *n;
    }
    if (at < format.size() && format[at] == '.') {
      at++;
      index();
      if (at < format.size() && format[at] == '*') {
        at++;
        const auto n = from_argument();
        if (n && *n >= 0)
          spec.precision = *n;
        else
          out += "%!(BADPREC)";
      } else {
        const auto n = number();
        if (n && *n < 0)
          out += "%!(BADPREC)";
        else
          spec.precision = n.value_or(0);
      }
    }
    index();
    if (at >= format.size()) {
      out += "%!(NOVERB)";
      break;
    }
    const auto [verb_rune, verb_length] = rune_at(format, at);
    at += verb_length;
    if (spec.minus) spec.zero = false;
    std::string verb_text;
    put_rune(verb_text, verb_rune);
    if (verb_rune == '%') {
      out += '%';
      continue;
    }
    if (!good_index) {
      out += "%!" + verb_text + "(BADINDEX)";
      continue;
    }
    if (next >= args.size()) {
      out += "%!" + verb_text + "(MISSING)";
      continue;
    }
    const auto& arg = *args[next++];
    if (verb_rune > 0x7f) {
      out += "%!" + verb_text + "(" + (arg.is_null() ? "<nil>" : go_type(arg) + "=" + formatted(Spec{}, arg, 0)) + ")";
      continue;
    }
    spec.verb = static_cast<char>(verb_rune);
    if (spec.verb == 'v' && spec.sharp) spec.go_syntax = true;
    out += formatted(spec, arg, 0);
  }
  if (!reordered && next < args.size()) {
    out += "%!(EXTRA ";
    for (size_t i = next; i < args.size(); i++) {
      if (i > next) out += ", ";
      out += args[i]->is_null() ? "<nil>" : go_type(*args[i]) + "=" + formatted(Spec{}, *args[i], 0);
    }
    out += ")";
  }
  return out;
}

// text/template's escapers take one string, or print what they are given.
std::string one_text(const std::vector<Held>& args) {
  if (args.size() == 1 && args[0]->is_string()) return std::string(args[0]->get_string());
  return sprint(args, false);
}

std::string html_escaped(std::string_view text) {
  std::string out;
  for (const char c : text) {
    switch (c) {
      case '&':
        out += "&amp;";
        break;
      case '\'':
        out += "&#39;";
        break;
      case '<':
        out += "&lt;";
        break;
      case '>':
        out += "&gt;";
        break;
      case '"':
        out += "&#34;";
        break;
      case '\0':
        out += "\xef\xbf\xbd";
        break;
      default:
        out += c;
    }
  }
  return out;
}

std::string js_escaped(std::string_view text) {
  std::string out;
  for (size_t at = 0; at < text.size();) {
    const auto [rune, length] = rune_at(text, at);
    char code[16];
    switch (rune) {
      case '\\':
        out += "\\\\";
        break;
      case '\'':
        out += "\\'";
        break;
      case '"':
        out += "\\\"";
        break;
      case '<':
        out += "\\u003C";
        break;
      case '>':
        out += "\\u003E";
        break;
      case '&':
        out += "\\u0026";
        break;
      case '=':
        out += "\\u003D";
        break;
      default:
        if (rune < 0x20 || (rune >= 0x80 && !printable(rune))) {
          std::snprintf(code, sizeof code, "\\u%04X", static_cast<unsigned>(rune));
          out += code;
        } else {
          out += text.substr(at, length);
        }
    }
    at += length;
  }
  return out;
}

std::string query_escaped(std::string_view text) {
  std::string out;
  for (const char c : text) {
    if (std::isalnum(static_cast<unsigned char>(c)) || c == '-' || c == '_' || c == '.' || c == '~') {
      out += c;
    } else if (c == ' ') {
      out += '+';
    } else {
      char code[4];
      std::snprintf(code, sizeof code, "%%%02X", static_cast<unsigned char>(c));
      out += code;
    }
  }
  return out;
}

}  // namespace

// ---- gh's functions, and Sprig's that gh has ----

namespace {

// What a function says is wrong with its arguments; the call names it.
class Refused : public std::runtime_error {
 public:
  using std::runtime_error::runtime_error;
};

// A time as RFC 3339 writes one, kept in the offset it was written with.
struct Moment {
  int64_t seconds;  // Since 1970, UTC.
  int64_t nanos;
  int offset;  // Seconds east of UTC.
  bool utc;    // Written with "Z".
};

int64_t days_from_civil(int64_t y, unsigned m, unsigned d) {
  y -= m <= 2;
  const int64_t era = (y >= 0 ? y : y - 399) / 400;
  const auto yoe = static_cast<unsigned>(y - era * 400);
  const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return era * 146097 + static_cast<int64_t>(doe) - 719468;
}

struct Civil {
  int64_t year;
  unsigned month, day;
};

Civil civil_from_days(int64_t z) {
  z += 719468;
  const int64_t era = (z >= 0 ? z : z - 146096) / 146097;
  const auto doe = static_cast<unsigned>(z - era * 146097);
  const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  const unsigned mp = (5 * doy + 2) / 153;
  const unsigned d = doy - (153 * mp + 2) / 5 + 1;
  const unsigned m = mp < 10 ? mp + 3 : mp - 9;
  return {static_cast<int64_t>(yoe) + era * 400 + (m <= 2), m, d};
}

bool leap(int64_t year) { return year % 4 == 0 && (year % 100 != 0 || year % 400 == 0); }

unsigned days_in(int64_t year, unsigned month) {
  constexpr unsigned days[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
  return month == 2 && leap(year) ? 29 : days[month - 1];
}

std::optional<Moment> rfc3339(std::string_view text) {
  size_t at = 0;
  const auto digits = [&](size_t count) -> std::optional<int> {
    if (at + count > text.size()) return std::nullopt;
    int out = 0;
    for (size_t i = 0; i < count; i++) {
      const char c = text[at + i];
      if (c < '0' || c > '9') return std::nullopt;
      out = out * 10 + (c - '0');
    }
    at += count;
    return out;
  };
  const auto literal = [&](char c) {
    if (at >= text.size() || text[at] != c) return false;
    at++;
    return true;
  };
  const auto year = digits(4);
  if (!year || !literal('-')) return std::nullopt;
  const auto month = digits(2);
  if (!month || !literal('-')) return std::nullopt;
  const auto day = digits(2);
  if (!day || !literal('T')) return std::nullopt;
  const auto hour = digits(2);
  if (!hour || !literal(':')) return std::nullopt;
  const auto minute = digits(2);
  if (!minute || !literal(':')) return std::nullopt;
  const auto second = digits(2);
  if (!second) return std::nullopt;
  if (*month < 1 || *month > 12 || *day < 1 || static_cast<unsigned>(*day) > days_in(*year, *month) || *hour > 23 || *minute > 59 || *second > 59)
    return std::nullopt;
  int64_t nanos = 0;
  if (at < text.size() && (text[at] == '.' || text[at] == ',')) {
    at++;
    size_t count = 0;
    for (; at < text.size() && std::isdigit(static_cast<unsigned char>(text[at])); at++, count++)
      if (count < 9) nanos = nanos * 10 + (text[at] - '0');
    if (count == 0) return std::nullopt;
    for (; count < 9; count++) nanos *= 10;
  }
  Moment out{0, nanos, 0, false};
  if (literal('Z')) {
    out.utc = true;
  } else {
    if (at >= text.size() || (text[at] != '+' && text[at] != '-')) return std::nullopt;
    const int sign = text[at++] == '-' ? -1 : 1;
    const auto hours = digits(2);
    if (!hours || !literal(':')) return std::nullopt;
    const auto minutes = digits(2);
    if (!minutes || *hours > 23 || *minutes > 59) return std::nullopt;
    out.offset = sign * (*hours * 3600 + *minutes * 60);
  }
  if (at != text.size()) return std::nullopt;
  out.seconds = days_from_civil(*year, *month, *day) * 86400 + *hour * 3600 + *minute * 60 + *second - out.offset;
  return out;
}

constexpr const char* day_names[] = {"Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"};
constexpr const char* month_names[] = {"January", "February", "March",     "April",   "May",      "June",
                                       "July",    "August",   "September", "October", "November", "December"};

std::string zero_padded(int64_t n, size_t width) {
  auto out = std::to_string(n < 0 ? -n : n);
  if (out.size() < width) out.insert(0, width - out.size(), '0');
  return (n < 0 ? "-" : "") + out;
}

bool lower_next(std::string_view layout, size_t at) { return at < layout.size() && layout[at] >= 'a' && layout[at] <= 'z'; }

// Time.Format: each of Go's layout words, the rest as it is.
std::string go_format(const Moment& when, std::string_view layout) {
  const int64_t local = when.seconds + when.offset;
  const int64_t days = (local >= 0 ? local : local - 86399) / 86400;
  const int64_t clock = local - days * 86400;
  const auto [year, month, day] = civil_from_days(days);
  const int64_t yday = days - days_from_civil(year, 1, 1) + 1;
  const int weekday = static_cast<int>(((days % 7) + 11) % 7);
  const int hour = static_cast<int>(clock / 3600), minute = static_cast<int>(clock / 60 % 60), second = static_cast<int>(clock % 60);
  const int hour12 = hour % 12 == 0 ? 12 : hour % 12;
  const auto zone = [&](bool iso, bool colon, bool minutes, bool seconds) {
    if (iso && when.offset == 0) return std::string("Z");
    const int east = when.offset < 0 ? -when.offset : when.offset;
    std::string out = when.offset < 0 ? "-" : "+";
    out += zero_padded(east / 3600, 2);
    if (minutes) out += (colon ? ":" : "") + zero_padded(east / 60 % 60, 2);
    if (seconds) out += (colon ? ":" : "") + zero_padded(east % 60, 2);
    return out;
  };
  std::string out;
  size_t at = 0;
  const auto word = [&](std::string_view w) { return layout.substr(at).starts_with(w); };
  while (at < layout.size()) {
    const char c = layout[at];
    if (word("January"))
      out += month_names[month - 1], at += 7;
    else if (word("Jan") && !lower_next(layout, at + 3))
      out += std::string(month_names[month - 1]).substr(0, 3), at += 3;
    else if (word("Monday"))
      out += day_names[weekday], at += 6;
    else if (word("Mon") && !lower_next(layout, at + 3))
      out += std::string(day_names[weekday]).substr(0, 3), at += 3;
    else if (word("MST"))
      out += when.utc ? "UTC" : zone(false, false, true, false), at += 3;
    else if (word("01"))
      out += zero_padded(month, 2), at += 2;
    else if (word("02"))
      out += zero_padded(day, 2), at += 2;
    else if (word("03"))
      out += zero_padded(hour12, 2), at += 2;
    else if (word("04"))
      out += zero_padded(minute, 2), at += 2;
    else if (word("05"))
      out += zero_padded(second, 2), at += 2;
    else if (word("06"))
      out += zero_padded((year < 0 ? -year : year) % 100, 2), at += 2;
    else if (word("002"))
      out += zero_padded(yday, 3), at += 3;
    else if (word("15"))
      out += zero_padded(hour, 2), at += 2;
    else if (word("2006"))
      out += zero_padded(year, 4), at += 4;
    else if (word("_2006"))
      out += "_" + zero_padded(year, 4), at += 5;
    else if (word("__2"))
      out += (yday < 100 ? std::string(yday < 10 ? 2 : 1, ' ') : "") + std::to_string(yday), at += 3;
    else if (word("_2"))
      out += (day < 10 ? " " : "") + std::to_string(day), at += 2;
    else if (c == '1')
      out += std::to_string(month), at += 1;
    else if (c == '2')
      out += std::to_string(day), at += 1;
    else if (c == '3')
      out += std::to_string(hour12), at += 1;
    else if (c == '4')
      out += std::to_string(minute), at += 1;
    else if (c == '5')
      out += std::to_string(second), at += 1;
    else if (word("PM"))
      out += hour >= 12 ? "PM" : "AM", at += 2;
    else if (word("pm"))
      out += hour >= 12 ? "pm" : "am", at += 2;
    else if (word("-070000"))
      out += zone(false, false, true, true), at += 7;
    else if (word("-07:00:00"))
      out += zone(false, true, true, true), at += 9;
    else if (word("-0700"))
      out += zone(false, false, true, false), at += 5;
    else if (word("-07:00"))
      out += zone(false, true, true, false), at += 6;
    else if (word("-07"))
      out += zone(false, false, false, false), at += 3;
    else if (word("Z070000"))
      out += zone(true, false, true, true), at += 7;
    else if (word("Z07:00:00"))
      out += zone(true, true, true, true), at += 9;
    else if (word("Z0700"))
      out += zone(true, false, true, false), at += 5;
    else if (word("Z07:00"))
      out += zone(true, true, true, false), at += 6;
    else if (word("Z07"))
      out += zone(true, false, false, false), at += 3;
    else if ((c == '.' || c == ',') && at + 1 < layout.size() && (layout[at + 1] == '0' || layout[at + 1] == '9')) {
      const char fill = layout[at + 1];
      size_t end = at + 1;
      while (end < layout.size() && layout[end] == fill) end++;
      if (end < layout.size() && std::isdigit(static_cast<unsigned char>(layout[end]))) {
        out += c, at++;
        continue;
      }
      const size_t count = std::min<size_t>(end - at - 1, 9);
      std::string fraction = zero_padded(when.nanos, 9).substr(0, count);
      if (fill == '9') {
        while (!fraction.empty() && fraction.back() == '0') fraction.pop_back();
        if (!fraction.empty()) out += c + fraction;
      } else {
        out += c + fraction;
      }
      at = end;
    } else {
      out += c, at++;
    }
  }
  return out;
}

std::string counted_ago(int64_t count, const std::string& unit) { return std::to_string(count) + " " + unit + (count == 1 ? "" : "s") + " ago"; }

// gh's timeAgo, from milliseconds.
std::string time_ago(int64_t ago_ms) {
  constexpr int64_t minute = 60000, hour = 60 * minute, day = 24 * hour;
  if (ago_ms < minute) return "just now";
  if (ago_ms < hour) return counted_ago(ago_ms / minute, "minute");
  if (ago_ms < day) return counted_ago(ago_ms / hour, "hour");
  if (ago_ms < 30 * day) return counted_ago(ago_ms / hour / 24, "day");
  if (ago_ms < 365 * day) return counted_ago(ago_ms / hour / 24 / 30, "month");
  return counted_ago(ago_ms / hour / 24 / 365, "year");
}

// mgutz/ansi's Color, which gh's color is.
std::string coloured(std::string_view style, const std::string& text) {
  constexpr std::string_view reset = "\x1b[0m";
  if (style.empty()) return text;
  if (style == "reset") return std::string(reset) + text + std::string(reset);
  if (style == "off") return text + std::string(reset);
  const auto split = [](std::string_view whole, char at) -> std::pair<std::string_view, std::string_view> {
    const auto found = whole.find(at);
    if (found == std::string_view::npos) return {whole, {}};
    auto rest = whole.substr(found + 1);
    // As Go's Split, a second one ends the part after the first.
    if (const auto again = rest.find(at); again != std::string_view::npos) rest = rest.substr(0, again);
    return {whole.substr(0, found), rest};
  };
  const auto [front, back] = split(style, ':');
  const auto [fg, fg_style] = split(front, '+');
  const auto [bg, bg_style] = split(back, '+');
  const auto code_of = [](std::string_view name) {
    constexpr std::pair<std::string_view, int> colours[] = {{"black", 0},   {"red", 1},  {"green", 2}, {"yellow", 3}, {"blue", 4},
                                                            {"magenta", 5}, {"cyan", 6}, {"white", 7}, {"default", 9}};
    for (const auto& [each, code] : colours)
      if (each == name) return code;
    return 0;
  };
  const auto number = [](std::string_view name) -> std::optional<long long> {
    if (name.starts_with('+')) name.remove_prefix(1);
    long long n = 0;
    if (name.empty() || std::from_chars(name.data(), name.data() + name.size(), n).ptr != name.data() + name.size()) return std::nullopt;
    return n;
  };
  std::string out = "\x1b[0;";
  int base = 30;
  for (const auto& [letter, code] :
       std::initializer_list<std::pair<char, const char*>>{{'b', "1;"}, {'d', "2;"}, {'B', "5;"}, {'u', "4;"}, {'i', "7;"}, {'s', "9;"}})
    if (fg_style.find(letter) != std::string_view::npos) out += code;
  if (fg_style.find('h') != std::string_view::npos) base = 90;
  if (const auto n = number(fg))
    out += "38;5;" + std::to_string(*n) + ";";
  else
    out += std::to_string(base + code_of(fg)) + ";";
  if (!bg.empty()) {
    const int bg_base = bg_style.find('h') != std::string_view::npos ? 100 : 40;
    if (const auto n = number(bg))
      out += "48;5;" + std::to_string(*n) + ";";
    else
      out += std::to_string(bg_base + code_of(bg)) + ";";
  }
  out.back() = 'm';
  return out + text + std::string(reset);
}

std::string hyperlinked(const std::string& link, const std::string& text) {
  return "\x1b]8;;" + link + "\x1b\\" + (text.empty() ? link : text) + "\x1b]8;;\x1b\\";
}

std::wstring wide_of(std::string_view text) {
  std::wstring out;
  for (size_t at = 0; at < text.size();) {
    const auto [rune, length] = rune_at(text, at);
    out += static_cast<wchar_t>(rune);
    at += length;
  }
  return out;
}

// Go's regexp.MatchString, by Boost's: a pattern Boost cannot read, or
// would take too long over the text, is refused and not taken as no match.
bool regex_match(const std::string& pattern, const std::string& text) {
  try {
    const boost::wregex made(wide_of(pattern), boost::regex_constants::perl | boost::regex_constants::no_mod_m | boost::regex_constants::no_mod_s);
    return boost::regex_search(wide_of(text), made);
  } catch (const std::exception& error) {
    throw Refused(error.what());
  }
}

// A table cell as gh's truncateMultiline has it: the first line.
std::string first_line(const std::string& text) {
  const auto end = text.find('\n');
  return end == std::string::npos ? text : text.substr(0, end) + "...";
}

}  // namespace

// ---- Running ----

namespace {

// Template calls and control structures nested as a template runs, together:
// each is a frame of this program's stack, where Go's grows as it needs.
constexpr int deepest_nesting = 2000;

enum class Flow { on, stop, skip };

// A value the tree or the page holds, lent for as long as the run.
Held lent(const value& v) { return Held(std::shared_ptr<const void>(), &v); }

bool truth(const value& v) {
  switch (v.kind()) {
    case kind::null:
      return false;
    case kind::bool_:
      return v.as_bool();
    case kind::string:
      return !v.get_string().empty();
    case kind::array:
      return !v.get_array().empty();
    case kind::object:
      return !v.get_object().empty();
    case kind::int64:
      return v.as_int64() != 0;
    case kind::uint64:
      return v.as_uint64() != 0;
    default:
      return v.as_double() != 0;
  }
}

std::string shown_value(const value& v) { return formatted(Spec{}, v, 0); }

std::string text_arg(const Held& v) {
  if (v->is_null()) throw Refused("invalid value; expected string");
  if (!v->is_string()) throw Refused("wrong type for value; expected string; got " + go_type(*v));
  return std::string(v->get_string());
}

int64_t integer_arg(const Held& v) {
  const auto n = int_of(*v);
  if (!n) throw Refused("wrong type for value; expected int; got " + go_type(*v));
  return *n;
}

std::string scalar_arg(const Held& v) {
  const auto text = scalar_text(*v);
  if (!text) throw Refused("cannot convert type to string: " + shown_value(*v));
  return *text;
}

// Comparison's kinds: numbers are one.
enum class Basic { null, boolean, number, string, other };

Basic basic_of(const value& v) {
  if (v.is_null()) return Basic::null;
  if (v.is_bool()) return Basic::boolean;
  if (is_number(v)) return Basic::number;
  if (v.is_string()) return Basic::string;
  return Basic::other;
}

int ordered(const value& a, const value& b) {
  if (is_number(a)) {
    if (const auto x = whole_of(a), y = whole_of(b); x && y) {
      if (x->negative != y->negative) return x->negative ? -1 : 1;
      if (x->magnitude == y->magnitude) return 0;
      return (x->magnitude < y->magnitude) != x->negative ? -1 : 1;
    }
    const long double x = numeric(a), y = numeric(b);
    return x < y ? -1 : x > y ? 1 : 0;
  }
  if (a.is_bool()) return a.as_bool() == b.as_bool() ? 0 : 1;
  return a.get_string().compare(b.get_string()) < 0 ? -1 : a.get_string() == b.get_string() ? 0 : 1;
}

bool equal(const std::vector<Held>& args) {
  if (args.size() < 2) throw Refused("missing argument for comparison");
  const auto& first = *args[0];
  for (size_t i = 1; i < args.size(); i++) {
    const auto& other = *args[i];
    const auto a = basic_of(first), b = basic_of(other);
    if (a == Basic::null || b == Basic::null) {
      if (a == b) return true;
      continue;
    }
    if (a != b) throw Refused("incompatible types for comparison");
    if (a == Basic::other) throw Refused("non-comparable type " + go_type(first) + ": " + shown_value(first));
    if (ordered(first, other) == 0) return true;
  }
  return false;
}

bool less(const value& a, const value& b) {
  const auto x = basic_of(a), y = basic_of(b);
  if (x == Basic::null || x == Basic::other || y == Basic::null || y == Basic::other) throw Refused("invalid type for comparison");
  if (x != y) throw Refused("incompatible types for comparison");
  if (x == Basic::boolean) throw Refused("invalid type for comparison");
  return ordered(a, b) < 0;
}

// What Go takes as an index of a list or a string.
int64_t index_arg(const Held& index) {
  if (index->is_null()) throw Refused("cannot index slice/array with nil");
  const auto n = is_number(*index) ? int_of(*index) : std::nullopt;
  if (!n) throw Refused("cannot index slice/array with type " + go_type(*index));
  return *n;
}

Held indexed(const std::vector<Held>& args) {
  Held item = args[0];
  for (size_t i = 1; i < args.size(); i++) {
    const auto& at = args[i];
    if (item->is_null()) throw Refused("index of untyped nil");
    if (item->is_array() || item->is_string()) {
      const auto n = index_arg(at);
      const size_t size = item->is_array() ? item->get_array().size() : item->get_string().size();
      if (n < 0 || static_cast<uint64_t>(n) >= size) throw Refused("index out of range: " + std::to_string(n));
      if (item->is_array())
        item = part_of(item, item->get_array()[n]);
      else
        item = made_of(value(static_cast<int64_t>(static_cast<unsigned char>(item->get_string()[n]))));
    } else if (item->is_object()) {
      if (!at->is_string()) throw Refused("value has type " + go_type(*at) + "; should be string");
      const auto& members = item->get_object();
      const auto found = members.find(at->get_string());
      item = found == members.end() ? nothing() : part_of(item, found->value());
    } else {
      throw Refused("can't index item of type " + go_type(*item));
    }
  }
  return item;
}

Held sliced(const std::vector<Held>& args) {
  const Held& item = args[0];
  if (item->is_null()) throw Refused("slice of untyped nil");
  if (args.size() > 4) throw Refused("too many slice indexes: " + std::to_string(args.size() - 1));
  if (!item->is_array() && !item->is_string()) throw Refused("can't slice item of type " + go_type(*item));
  if (item->is_string() && args.size() == 4) throw Refused("cannot 3-index slice a string");
  const size_t size = item->is_array() ? item->get_array().size() : item->get_string().size();
  int64_t bounds[3] = {0, static_cast<int64_t>(size), static_cast<int64_t>(size)};
  for (size_t i = 1; i < args.size(); i++) {
    const auto n = index_arg(args[i]);
    if (n < 0 || static_cast<uint64_t>(n) > size) throw Refused("index out of range: " + std::to_string(n));
    bounds[i - 1] = n;
  }
  if (bounds[0] > bounds[1]) throw Refused("invalid slice index: " + std::to_string(bounds[0]) + " > " + std::to_string(bounds[1]));
  if (args.size() == 4 && bounds[1] > bounds[2]) throw Refused("invalid slice index: " + std::to_string(bounds[1]) + " > " + std::to_string(bounds[2]));
  if (item->is_string()) return made_of(value(std::string_view(item->get_string()).substr(bounds[0], bounds[1] - bounds[0])));
  const auto& list = item->get_array();
  return made_of(value(array(list.begin() + bounds[0], list.begin() + bounds[1])));
}

Held length_of(const Held& item) {
  if (item->is_null()) throw Refused("len of untyped nil");
  if (item->is_array()) return made_of(value(static_cast<int64_t>(item->get_array().size())));
  if (item->is_object()) return made_of(value(static_cast<int64_t>(item->get_object().size())));
  if (item->is_string()) return made_of(value(static_cast<int64_t>(item->get_string().size())));
  throw Refused("len of type " + go_type(*item));
}

Moment moment_arg(const Held& v) {
  const auto text = text_arg(v);
  const auto moment = rfc3339(text);
  if (!moment) throw Refused("parsing time \"" + text + "\": not RFC 3339");
  return *moment;
}

std::string replaced(const std::string& old_text, const std::string& new_text, const std::string& source) {
  std::string out;
  if (old_text.empty()) {
    // As Go's strings.Replace: before each character, and at the end.
    for (size_t at = 0; at < source.size();) {
      const size_t length = rune_at(source, at).second;
      out += new_text + source.substr(at, length);
      at += length;
    }
    return out + new_text;
  }
  size_t at = 0;
  for (auto found = source.find(old_text); found != std::string::npos; found = source.find(old_text, at)) {
    out += source.substr(at, found - at) + new_text;
    at = found + old_text.size();
  }
  return out + source.substr(at);
}

class Run {
 public:
  Run(const Template::Parsed& parsed, const dannan::contract::WallClock& wall, size_t width, bool colour, const std::function<void(std::string_view)>& out,
      std::vector<std::vector<std::string>>& rows)
      : _parsed(parsed), _wall(wall), _width(width), _colour(colour), _out(out), _rows(rows) {}

  void page(const value& page) {
    const auto dot = lent(page);
    _variables = {{"$", dot}};
    walk(_parsed.root, dot);
  }

 private:
  class Deeper {
   public:
    Deeper(int& depth, int most, int line, const std::string& why) : _depth(depth) {
      if (_depth >= most) fail(line, why);
      _depth++;
    }
    ~Deeper() { _depth--; }
    Deeper(const Deeper&) = delete;
    Deeper& operator=(const Deeper&) = delete;

   private:
    int& _depth;
  };

  Deeper nested(int line) { return Deeper(_nesting, deepest_nesting, line, "exceeded maximum nesting (" + std::to_string(deepest_nesting) + ")"); }

  Flow walk(const std::vector<Node>& nodes, const Held& dot) {
    for (const auto& node : nodes)
      if (const auto flow = one(node, dot); flow != Flow::on) return flow;
    return Flow::on;
  }

  Flow one(const Node& node, const Held& dot) {
    switch (node.kind) {
      case Node::Kind::text:
        _out(node.text);
        return Flow::on;
      case Node::Kind::action: {
        const auto got = pipe_of(*node.pipe, dot, true);
        if (node.pipe->variables.empty()) _out(got->is_null() ? "<no value>" : shown_value(*got));
        return Flow::on;
      }
      case Node::Kind::when:
      case Node::Kind::with:
        return choose(node, dot);
      case Node::Kind::range:
        return range(node, dot);
      case Node::Kind::call:
        return call_template(node, dot);
      case Node::Kind::stop:
        return Flow::stop;
      case Node::Kind::skip:
        return Flow::skip;
    }
    return Flow::on;
  }

  Flow choose(const Node& node, const Held& dot) {
    const auto deeper = nested(node.line);
    const size_t mark = _variables.size();
    const auto got = pipe_of(*node.pipe, dot, true);
    const auto flow = truth(*got) ? walk(node.body, node.kind == Node::Kind::with ? got : dot) : walk(node.otherwise, dot);
    _variables.erase(_variables.begin() + mark, _variables.end());
    return flow;
  }

  Flow range(const Node& node, const Held& dot) {
    const auto deeper = nested(node.line);
    const size_t mark = _variables.size();
    const auto& pipe = *node.pipe;
    const auto got = pipe_of(pipe, dot, false);
    bool iterated = false;
    // False where the range is broken off.
    const auto once = [&](const Held& key, const Held& element) {
      iterated = true;
      const size_t inner = _variables.size();
      if (pipe.variables.size() == 1) bound(pipe, pipe.variables[0], element);
      if (pipe.variables.size() == 2) bound(pipe, pipe.variables[0], key), bound(pipe, pipe.variables[1], element);
      const auto flow = walk(node.body, element);
      _variables.erase(_variables.begin() + inner, _variables.end());
      return flow != Flow::stop;
    };
    const auto& v = *got;
    if (v.is_array()) {
      const auto& list = v.get_array();
      for (size_t i = 0; i < list.size(); i++)
        if (!once(made_of(value(static_cast<int64_t>(i))), part_of(got, list[i]))) break;
    } else if (v.is_object()) {
      std::vector<std::pair<std::string_view, const value*>> members;
      for (const auto& member : v.get_object()) members.emplace_back(member.key(), &member.value());
      std::sort(members.begin(), members.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
      for (const auto& [key, member] : members)
        if (!once(made_of(value(key)), part_of(got, *member))) break;
    } else if (const auto count = is_number(v) ? int_of(v) : std::nullopt) {
      if (pipe.variables.size() > 1) fail(node.line, "can't use " + shown_value(v) + " to iterate over more than one variable");
      for (int64_t i = 0; i < *count; i++)
        if (!once(nullptr, made_of(value(i)))) break;
    } else if (!v.is_null()) {
      fail(node.line, "range can't iterate over " + shown_value(v));
    }
    auto flow = Flow::on;
    if (!iterated) flow = walk(node.otherwise, dot);
    _variables.erase(_variables.begin() + mark, _variables.end());
    return flow;
  }

  Flow call_template(const Node& node, const Held& dot) {
    const Deeper calls(_calls, deepest_call, node.line, "exceeded maximum template depth (" + std::to_string(deepest_call) + ")");
    const auto deeper = nested(node.line);
    const auto inner = node.pipe ? pipe_of(*node.pipe, dot, true) : nothing();
    auto outer = std::exchange(_variables, {{"$", inner}});
    walk(_parsed.defined.find(node.text)->second, inner);
    _variables = std::move(outer);
    return Flow::on;
  }

  void bound(const Pipe& pipe, const std::string& name, const Held& got) {
    if (!pipe.assigns) {
      _variables.emplace_back(name, got);
      return;
    }
    for (auto each = _variables.rbegin(); each != _variables.rend(); ++each)
      if (each->first == name) {
        each->second = got;
        return;
      }
    fail(pipe.line, "undefined variable \"" + name + "\"");
  }

  const Held& variable(const std::string& name, int line) const {
    for (auto each = _variables.rbegin(); each != _variables.rend(); ++each)
      if (each->first == name) return each->second;
    fail(line, "undefined variable \"" + name + "\"");
  }

  Held pipe_of(const Pipe& pipe, const Held& dot, bool binds) {
    Held last;
    for (const auto& command : pipe.commands) last = command_of(command, dot, last, pipe.line);
    if (binds)
      for (const auto& name : pipe.variables) bound(pipe, name, last);
    return last;
  }

  Held command_of(const Command& command, const Held& dot, const Held& final, int line) {
    using K = Operand::Kind;
    const auto& first = command.operands.front();
    const std::span<const Operand> args(command.operands.data() + 1, command.operands.size() - 1);
    const bool more = !args.empty() || final;
    const auto not_a_function = [&] {
      if (more) fail(line, "can't give argument to non-function " + first.written);
    };
    switch (first.kind) {
      case K::function:
        return call(first.name, args, dot, final, line);
      case K::field:
        return fields_of(dot, first.fields, more, line);
      case K::variable:
      case K::pipe: {
        auto got = first.kind == K::variable ? variable(first.name, line) : pipe_of(*first.pipe, dot, true);
        if (first.fields.empty()) not_a_function();
        return first.fields.empty() ? got : fields_of(got, first.fields, more, line);
      }
      default:
        not_a_function();
        return operand_value(first, dot, line);
    }
  }

  // The chain of fields from `receiver`; the last may not be given arguments.
  Held fields_of(Held receiver, const std::vector<std::string>& fields, bool more, int line) {
    for (size_t i = 0; i < fields.size(); i++) {
      const auto& name = fields[i];
      if (receiver->is_null()) return nothing();
      if (!receiver->is_object()) fail(line, "can't evaluate field " + name + " in type " + go_type(*receiver));
      if (more && i + 1 == fields.size()) fail(line, name + " is not a method but has arguments");
      const auto& members = receiver->get_object();
      const auto found = members.find(name);
      receiver = found == members.end() ? nothing() : part_of(receiver, found->value());
    }
    return receiver;
  }

  Held operand_value(const Operand& operand, const Held& dot, int line) {
    using K = Operand::Kind;
    switch (operand.kind) {
      case K::dot:
        return dot;
      case K::nil:
        return nothing();
      case K::constant:
        return lent(operand.constant);
      case K::field:
        return fields_of(dot, operand.fields, false, line);
      case K::variable:
        return fields_of(variable(operand.name, line), operand.fields, false, line);
      case K::pipe:
        return fields_of(pipe_of(*operand.pipe, dot, true), operand.fields, false, line);
      case K::function:
        return call(operand.name, {}, dot, nullptr, line);
    }
    return nothing();
  }

  Held call(const std::string& name, std::span<const Operand> operands, const Held& dot, const Held& final, int line) {
    const auto& arity = *arity_of(name);
    const size_t given = operands.size() + (final ? 1 : 0);
    if (given < arity.least || given > arity.most)
      fail(line, "wrong number of args for " + name + ": want " + (arity.most == any ? "at least " : "") + std::to_string(arity.least) + " got " +
                     std::to_string(given));
    const auto argument = [&](size_t i) { return i < operands.size() ? operand_value(operands[i], dot, line) : final; };
    // What is not needed is not worked out.
    if (name == "and" || name == "or") {
      Held got;
      for (size_t i = 0; i < given; i++)
        if (got = argument(i); truth(*got) != (name == "and")) return got;
      return got;
    }
    std::vector<Held> args;
    for (size_t i = 0; i < given; i++) args.push_back(argument(i));
    try {
      return apply(name, args);
    } catch (const Refused& why) {
      fail(line, "error calling " + name + ": " + why.what());
    }
  }

  Held apply(const std::string& name, const std::vector<Held>& args) {
    const auto text = [](std::string made) { return made_of(value(std::move(made))); };
    const auto boolean = [](bool made) { return made_of(value(made)); };
    if (name == "not") return boolean(!truth(*args[0]));
    if (name == "eq") return boolean(equal(args));
    if (name == "ne") return boolean(!equal(args));
    if (name == "lt") return boolean(less(*args[0], *args[1]));
    if (name == "le") return boolean(less(*args[0], *args[1]) || equal(args));
    if (name == "gt") return boolean(!(less(*args[0], *args[1]) || equal(args)));
    if (name == "ge") return boolean(!less(*args[0], *args[1]));
    if (name == "index") return indexed(args);
    if (name == "slice") return sliced(args);
    if (name == "len") return length_of(args[0]);
    if (name == "call") throw Refused(args[0]->is_null() ? "call of nil" : "non-function of type " + go_type(*args[0]));
    if (name == "print") return text(sprint(args, false));
    if (name == "println") return text(sprint(args, true));
    if (name == "printf") return text(go_sprintf(text_arg(args[0]), std::vector<Held>(args.begin() + 1, args.end())));
    if (name == "html") return text(html_escaped(one_text(args)));
    if (name == "js") return text(js_escaped(one_text(args)));
    if (name == "urlquery") return text(query_escaped(one_text(args)));
    if (name == "autocolor") return text(_colour ? coloured(text_arg(args[0]), scalar_arg(args[1])) : scalar_arg(args[1]));
    if (name == "color") return text(coloured(text_arg(args[0]), scalar_arg(args[1])));
    if (name == "hyperlink") return text(hyperlinked(text_arg(args[0]), text_arg(args[1])));
    if (name == "join") {
      const auto& list = *args[1];
      if (list.is_null()) return text("");
      if (!list.is_array()) throw Refused("wrong type for value; expected a list; got " + go_type(list));
      std::string out;
      const auto between = text_arg(args[0]);
      for (size_t i = 0; i < list.get_array().size(); i++) out += (i ? between : "") + scalar_arg(lent(list.get_array()[i]));
      return text(out);
    }
    if (name == "pluck") {
      const auto field = text_arg(args[0]);
      const auto& list = *args[1];
      array out;
      if (!list.is_null() && !list.is_array()) throw Refused("wrong type for value; expected a list of objects; got " + go_type(list));
      if (list.is_array())
        for (const auto& each : list.get_array()) {
          if (!each.is_object()) throw Refused("expected a list of objects; found " + go_type(each));
          const auto found = each.get_object().find(field);
          out.push_back(found == each.get_object().end() ? value() : found->value());
        }
      return made_of(value(std::move(out)));
    }
    if (name == "tablerow") {
      std::vector<std::string> row;
      for (const auto& each : args) row.push_back(first_line(scalar_arg(each)));
      if (!_rows.empty() && _rows.front().size() != row.size())
        throw Refused(std::to_string(row.size()) + " values in a table of " + std::to_string(_rows.front().size()) + " columns");
      _rows.push_back(std::move(row));
      return text("");
    }
    if (name == "tablerender") {
      _out(laid_out(_rows, _width));
      _rows.clear();
      return text("");
    }
    if (name == "timeago") {
      const auto when = moment_arg(args[0]);
      return text(time_ago(static_cast<int64_t>(_wall.unix_ms()) - (when.seconds * 1000 + when.nanos / 1000000)));
    }
    if (name == "timefmt") return text(go_format(moment_arg(args[1]), text_arg(args[0])));
    if (name == "truncate") {
      const auto width = integer_arg(args[0]);
      const auto& v = *args[1];
      if (v.is_null()) return text("");
      if (!v.is_string()) throw Refused("invalid value; expected string, got " + go_type(v));
      return text(cut_to_width(v.get_string(), static_cast<size_t>(std::max<int64_t>(width, 0))));
    }
    if (name == "contains") return boolean(text_arg(args[1]).find(text_arg(args[0])) != std::string::npos);
    if (name == "hasPrefix") return boolean(text_arg(args[1]).starts_with(text_arg(args[0])));
    if (name == "hasSuffix") return boolean(text_arg(args[1]).ends_with(text_arg(args[0])));
    if (name == "regexMatch") return boolean(regex_match(text_arg(args[0]), text_arg(args[1])));
    if (name == "replace") return text(replaced(text_arg(args[0]), text_arg(args[1]), text_arg(args[2])));
    throw Refused("not a function");
  }

  const Template::Parsed& _parsed;
  const dannan::contract::WallClock& _wall;
  size_t _width;
  bool _colour;
  const std::function<void(std::string_view)>& _out;
  std::vector<std::vector<std::string>>& _rows;
  std::vector<std::pair<std::string, Held>> _variables;
  int _calls = 0;
  int _nesting = 0;
};

}  // namespace

Template::Template(std::string_view text) {
  if (text.size() > longest_template) throw TemplateError("template: longer than " + std::to_string(longest_template) + " bytes");
  _parsed = std::make_unique<const Parsed>(Parser(words_of(text)).parse());
}

Template::~Template() = default;
Template::Template(Template&&) noexcept = default;
Template& Template::operator=(Template&&) noexcept = default;

TemplateRun::TemplateRun(const Template& made, const dannan::contract::WallClock& wall, size_t width, bool colour, std::function<void(std::string_view)> out)
    : _made(made), _wall(wall), _width(width), _colour(colour), _out(std::move(out)) {}

void TemplateRun::page(const dannan::json::value& page) { Run(*_made._parsed, _wall, _width, _colour, _out, _rows).page(page); }

void TemplateRun::finish() {
  if (_rows.empty()) return;
  _out(laid_out(_rows, _width));
  _rows.clear();
}

std::string template_functions() {
  std::string out;
  for (const auto& [name, arity] : functions) out += (out.empty() ? "" : " ") + name;
  return out;
}

}  // namespace ilmarinen::cli
