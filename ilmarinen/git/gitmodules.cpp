//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/git/gitmodules.h"

#include <algorithm>

namespace ilmarinen::git {

namespace {

bool is_alpha(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
bool is_alnum(char c) { return is_alpha(c) || (c >= '0' && c <= '9'); }
bool is_blank(char c) { return c == ' ' || c == '\t'; }
char lower(char c) { return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c; }

std::string lowered(std::string_view text) {
  std::string out(text);
  std::transform(out.begin(), out.end(), out.begin(), lower);
  return out;
}

class ConfigParser {
 public:
  explicit ConfigParser(std::string_view text) : _text(text) {}

  std::vector<ConfigEntry> parse() {
    while (_at < _text.size()) {
      const char c = _text[_at];
      if (is_blank(c) || c == '\n' || c == '\r') {
        ++_at;
      } else if (c == '#' || c == ';') {
        skip_line();
      } else if (c == '[') {
        ++_at;
        section();
      } else if (is_alpha(c)) {
        entry();
      } else {
        throw MalformedConfig("config: a line that is neither a section nor a key");
      }
    }
    return std::move(_entries);
  }

 private:
  bool more() const { return _at < _text.size(); }
  char peek() const { return _text[_at]; }

  void skip_line() {
    while (more() && peek() != '\n') ++_at;
  }

  void section() {
    std::string name;
    while (more() && (is_alnum(peek()) || peek() == '-' || peek() == '.')) name += lower(_text[_at++]);
    if (name.empty() || !more()) throw MalformedConfig("config: a section header cut off");
    if (peek() == ']') {
      ++_at;
      // The old form [section.subsection], its subsection lower-cased.
      const auto dot = name.find('.');
      // Neither part may be empty: "[.x]" and "[x.]" name no section.
      if (dot == 0 || dot + 1 == name.size()) throw MalformedConfig("config: a section header with an empty part");
      if (dot == std::string::npos) {
        _section = name;
        _subsection.reset();
      } else {
        _section = name.substr(0, dot);
        _subsection = name.substr(dot + 1);
      }
      return;
    }
    if (name.find('.') != std::string::npos || !is_blank(peek())) throw MalformedConfig("config: a bad section header");
    while (more() && is_blank(peek())) ++_at;
    if (!more() || peek() != '"') throw MalformedConfig("config: a subsection that is not quoted");
    ++_at;
    std::string subsection;
    while (true) {
      if (!more() || peek() == '\n') throw MalformedConfig("config: a subsection cut off");
      char c = _text[_at++];
      if (c == '"') break;
      if (c == '\\') {
        if (!more() || peek() == '\n') throw MalformedConfig("config: a subsection cut off");
        c = _text[_at++];
      }
      subsection += c;
    }
    if (!more() || peek() != ']') throw MalformedConfig("config: a section header without its ']'");
    ++_at;
    _section = name;
    _subsection = std::move(subsection);
  }

  void entry() {
    if (!_section) throw MalformedConfig("config: a key outside any section");
    std::string key;
    while (more() && (is_alnum(peek()) || peek() == '-')) key += lower(_text[_at++]);
    while (more() && is_blank(peek())) ++_at;
    ConfigEntry out{*_section, _subsection, key, std::nullopt};
    if (!more() || peek() == '\n' || peek() == '\r') {
      _entries.push_back(std::move(out));
      return;
    }
    if (peek() != '=') throw MalformedConfig("config: a key followed by neither '=' nor the end of its line");
    ++_at;
    out.value = value();
    _entries.push_back(std::move(out));
  }

  std::string value() {
    while (more() && is_blank(peek())) ++_at;
    std::string out;
    size_t kept = 0;  // the length without trailing blanks outside quotes
    bool quoted = false;
    while (more()) {
      char c = _text[_at++];
      if (c == '\r' && more() && peek() == '\n') continue;
      if (c == '\n') {
        if (quoted) throw MalformedConfig("config: a quoted value cut off by its line's end");
        break;
      }
      if (!quoted && (c == '#' || c == ';')) {
        skip_line();
        break;
      }
      if (c == '"') {
        quoted = !quoted;
        kept = out.size();
        continue;
      }
      if (c == '\\') {
        if (!more()) throw MalformedConfig("config: a value ending in a backslash");
        c = _text[_at++];
        switch (c) {
          case '\n':
            continue;
          case 't':
            c = '\t';
            break;
          case 'n':
            c = '\n';
            break;
          case 'b':
            c = '\b';
            break;
          case '\\':
          case '"':
            break;
          default:
            throw MalformedConfig("config: an escape git does not know");
        }
        out += c;
        kept = out.size();
        continue;
      }
      out += c;
      if (quoted || !is_blank(c)) kept = out.size();
    }
    if (quoted) throw MalformedConfig("config: a quoted value cut off");
    out.resize(kept);
    return out;
  }

  std::string_view _text;
  size_t _at = 0;
  std::optional<std::string> _section;
  std::optional<std::string> _subsection;
  std::vector<ConfigEntry> _entries;
};

int hex_digit(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

// git's url_decode: %XX escapes decoded, anything else kept as it is.
std::string url_decode(std::string_view text) {
  std::string out;
  for (size_t at = 0; at < text.size(); ++at) {
    if (text[at] == '%' && at + 2 < text.size()) {
      const int high = hex_digit(text[at + 1]);
      const int low = hex_digit(text[at + 2]);
      if (high >= 0 && low >= 0) {
        out += static_cast<char>(high * 16 + low);
        at += 2;
        continue;
      }
    }
    out += text[at];
  }
  return out;
}

bool starts_with_folded(std::string_view text, std::string_view prefix) {
  return text.size() >= prefix.size() && lowered(text.substr(0, prefix.size())) == prefix;
}

}  // namespace

std::vector<ConfigEntry> parse_config(std::string_view text) { return ConfigParser(text).parse(); }

bool valid_submodule_name(std::string_view name) noexcept {
  if (name.empty()) return false;
  const auto separator = [](char c) { return c == '/' || c == '\\'; };
  // Each component begins at the start or after a separator.
  for (size_t at = 0; at <= name.size(); ++at) {
    if (at != 0 && !separator(name[at - 1])) continue;
    if (at + 1 < name.size() && name[at] == '.' && name[at + 1] == '.' && (at + 2 == name.size() || separator(name[at + 2]))) return false;
  }
  return true;
}

bool valid_submodule_url(std::string_view url) {
  if (url.starts_with('-')) return false;
  if (url.starts_with("./") || url.starts_with("../") || starts_with_folded(url, "git://")) {
    return url_decode(url).find('\n') == std::string::npos;
  }
  for (const std::string_view scheme : {"http://", "https://", "ftp://", "ftps://"}) {
    if (!starts_with_folded(url, scheme)) continue;
    const auto decoded = url_decode(url);
    if (decoded.find_first_of("\r\n") != std::string::npos) return false;
    auto authority = std::string_view(decoded).substr(scheme.size());
    authority = authority.substr(0, authority.find_first_of("/?#"));
    const auto at = authority.rfind('@');
    if (at != std::string_view::npos) authority = authority.substr(at + 1);
    return !authority.empty();
  }
  return true;
}

std::vector<Finding> check_gitmodules(std::span<const uint8_t> blob, size_t max_size) {
  if (blob.size() > max_size) return {{"gitmodulesLarge", Severity::error}};
  std::vector<ConfigEntry> entries;
  try {
    entries = parse_config(std::string_view(reinterpret_cast<const char*>(blob.data()), blob.size()));
  } catch (const MalformedConfig&) {
    return {{"gitmodulesParse", Severity::info}};
  }
  std::vector<Finding> findings;
  const auto add = [&findings](const char* id) {
    if (std::none_of(findings.begin(), findings.end(), [id](const Finding& finding) { return finding.id == id; })) findings.push_back({id, Severity::error});
  };
  for (const auto& entry : entries) {
    if (entry.section != "submodule" || !entry.subsection) continue;
    if (!valid_submodule_name(*entry.subsection)) add("gitmodulesName");
    if (!entry.value) continue;
    if (entry.key == "url" && !valid_submodule_url(*entry.value)) add("gitmodulesUrl");
    if (entry.key == "path" && entry.value->starts_with('-')) add("gitmodulesPath");
    if (entry.key == "update" && entry.value->starts_with('!')) add("gitmodulesUpdate");
  }
  return findings;
}

}  // namespace ilmarinen::git
