//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/git/commit.h"

#include <limits>
#include <string_view>

#include "ilmarinen/git/ref_name.h"

namespace ilmarinen::git {

namespace {

std::string_view as_text(std::span<const uint8_t> content) { return {reinterpret_cast<const char*>(content.data()), content.size()}; }

bool is_digit(char c) { return c >= '0' && c <= '9'; }

// git's parse_oid_hex then "*p == '\n'": an id of the format's hex length at
// `at`, then a newline. The position after the newline, or nothing.
std::optional<std::pair<ObjectId, size_t>> id_line(ObjectFormat format, std::string_view text, size_t at) {
  const size_t length = hex_size(format);
  if (text.size() - at < length + 1) return std::nullopt;
  auto id = ObjectId::from_hex(format, text.substr(at, length));
  if (!id || text[at + length] != '\n') return std::nullopt;
  return std::make_pair(*id, at + length + 1);
}

bool starts_at(std::string_view text, size_t at, std::string_view prefix) { return at <= text.size() && text.substr(at).starts_with(prefix); }

// git's verify_headers: no NUL before the blank line, and the headers end
// with a blank line or the last newline.
std::optional<Finding> verify_headers(std::string_view text) {
  for (size_t index = 0; index < text.size(); ++index) {
    if (text[index] == '\0') return Finding{"nulInHeader", Severity::error};
    if (text[index] == '\n' && index + 1 < text.size() && text[index + 1] == '\n') return std::nullopt;
  }
  if (!text.empty() && text.back() == '\n') return std::nullopt;
  return Finding{"unterminatedHeader", Severity::error};
}

// The header lines from `at` to the blank line, each continuation (a line
// beginning with a space) folded into the line before; and where the message
// begins.
struct Headers {
  std::vector<Header> lines;
  size_t message = 0;
};

Headers read_headers(std::string_view text, size_t at) {
  Headers out;
  while (at < text.size() && text[at] != '\n') {
    auto end = text.find('\n', at);
    if (end == std::string_view::npos) end = text.size();
    const auto line = text.substr(at, end - at);
    if (line.front() == ' ' && !out.lines.empty()) {
      out.lines.back().value += '\n';
      out.lines.back().value += line.substr(1);
    } else {
      const auto space = line.find(' ');
      if (space == std::string_view::npos) {
        out.lines.push_back({std::string(line), {}});
      } else {
        out.lines.push_back({std::string(line.substr(0, space)), std::string(line.substr(space + 1))});
      }
    }
    at = end + 1;
  }
  out.message = at < text.size() ? at + 1 : text.size();
  return out;
}

// The identity value starting at `at` up to its newline, and the position after it.
std::pair<std::string_view, size_t> line_from(std::string_view text, size_t at) {
  auto end = text.find('\n', at);
  if (end == std::string_view::npos) return {text.substr(at), text.size()};
  return {text.substr(at, end - at + 1), end + 1};
}

}  // namespace

std::optional<Finding> check_identity(std::string_view line) {
  const auto error = [](const char* id) { return Finding{id, Severity::error}; };
  size_t p = 0;
  const auto at = [&line](size_t index) -> char { return index < line.size() ? line[index] : '\0'; };
  if (at(p) == '<') return error("missingNameBeforeEmail");
  for (;;) {
    if (p >= line.size() || at(p) == '\n') return error("missingEmail");
    if (at(p) == '>') return error("badName");
    if (at(p) == '<') break;
    ++p;
  }
  if (p == 0 || at(p - 1) != ' ') return error("missingSpaceBeforeEmail");
  ++p;
  for (;;) {
    if (p >= line.size() || at(p) == '<' || at(p) == '\n') return error("badEmail");
    if (at(p) == '>') break;
    ++p;
  }
  ++p;
  if (at(p) != ' ') return error("missingSpaceBeforeDate");
  ++p;
  if (at(p) == '0' && at(p + 1) != ' ') return error("zeroPaddedDate");
  const size_t start = p;
  uint64_t seconds = 0;
  bool overflow = false;
  while (is_digit(at(p))) {
    const auto digit = static_cast<uint64_t>(at(p) - '0');
    if (seconds > (std::numeric_limits<uint64_t>::max() - digit) / 10) overflow = true;
    if (!overflow) seconds = seconds * 10 + digit;
    ++p;
  }
  // git's date_overflows: past what a signed 64-bit time holds.
  if (overflow || seconds > static_cast<uint64_t>(std::numeric_limits<int64_t>::max())) return error("badDateOverflow");
  if (p == start || at(p) != ' ') return error("badDate");
  ++p;
  if ((at(p) != '+' && at(p) != '-') || !is_digit(at(p + 1)) || !is_digit(at(p + 2)) || !is_digit(at(p + 3)) || !is_digit(at(p + 4)) || at(p + 5) != '\n') {
    return error("badTimezone");
  }
  return std::nullopt;
}

Commit parse_commit(ObjectFormat format, std::span<const uint8_t> content) {
  const auto text = as_text(content);
  if (!starts_at(text, 0, "tree ")) throw MalformedObject("commit: no tree line");
  const auto tree = id_line(format, text, 5);
  if (!tree) throw MalformedObject("commit: a tree id that is not an id");
  Commit commit{tree->first, {}, {}, {}, {}, {}};
  size_t at = tree->second;
  while (starts_at(text, at, "parent ")) {
    const auto parent = id_line(format, text, at + 7);
    if (!parent) throw MalformedObject("commit: a parent id that is not an id");
    commit.parents.push_back(parent->first);
    at = parent->second;
  }
  auto headers = read_headers(text, at);
  for (auto& header : headers.lines) {
    if (header.key == "author" && !commit.author) {
      commit.author = Identity{std::move(header.value)};
    } else if (header.key == "committer" && !commit.committer) {
      commit.committer = Identity{std::move(header.value)};
    } else {
      commit.extra.push_back(std::move(header));
    }
  }
  commit.message = std::string(text.substr(headers.message));
  return commit;
}

int64_t committer_date(const Commit& commit) noexcept {
  if (!commit.committer) return 0;
  const std::string_view line = commit.committer->line;
  size_t at = line.find('>');
  if (at == std::string_view::npos) return 0;
  ++at;
  while (at < line.size() && line[at] == ' ') ++at;
  int64_t seconds = 0;
  bool any = false;
  for (; at < line.size() && line[at] >= '0' && line[at] <= '9'; ++at) {
    const int digit = line[at] - '0';
    if (seconds > (std::numeric_limits<int64_t>::max() - digit) / 10) return 0;
    seconds = seconds * 10 + digit;
    any = true;
  }
  return any ? seconds : 0;
}

std::vector<Finding> check_commit(ObjectFormat format, std::span<const uint8_t> content) {
  const auto text = as_text(content);
  if (auto finding = verify_headers(text)) return {*finding};
  if (!starts_at(text, 0, "tree ")) return {{"missingTree", Severity::error}};
  const auto tree = id_line(format, text, 5);
  if (!tree) return {{"badTreeSha1", Severity::error}};
  size_t at = tree->second;
  while (starts_at(text, at, "parent ")) {
    const auto parent = id_line(format, text, at + 7);
    if (!parent) return {{"badParentSha1", Severity::error}};
    at = parent->second;
  }
  int authors = 0;
  while (starts_at(text, at, "author ")) {
    ++authors;
    const auto [line, next] = line_from(text, at + 7);
    if (auto finding = check_identity(line)) return {*finding};
    at = next;
  }
  if (authors < 1) return {{"missingAuthor", Severity::error}};
  if (authors > 1) return {{"multipleAuthors", Severity::error}};
  if (!starts_at(text, at, "committer ")) return {{"missingCommitter", Severity::error}};
  const auto [line, next] = line_from(text, at + 10);
  if (auto finding = check_identity(line)) return {*finding};
  return {};
}

Tag parse_tag(ObjectFormat format, std::span<const uint8_t> content) {
  const auto text = as_text(content);
  if (!starts_at(text, 0, "object ")) throw MalformedObject("tag: no object line");
  const auto object = id_line(format, text, 7);
  if (!object) throw MalformedObject("tag: an object id that is not an id");
  auto headers = read_headers(text, object->second);
  std::optional<ObjectType> type;
  Tag tag{object->first, ObjectType::commit, {}, {}, {}, {}};
  bool named = false;
  for (auto& header : headers.lines) {
    if (header.key == "type" && !type) {
      type = parse_type_name(header.value);
      if (!type) throw MalformedObject("tag: an unknown type");
    } else if (header.key == "tag" && !named) {
      tag.name = std::move(header.value);
      named = true;
    } else if (header.key == "tagger" && !tag.tagger) {
      tag.tagger = Identity{std::move(header.value)};
    } else {
      tag.extra.push_back(std::move(header));
    }
  }
  if (!type) throw MalformedObject("tag: no type line");
  if (!named) throw MalformedObject("tag: no tag line");
  tag.type = *type;
  tag.message = std::string(text.substr(headers.message));
  return tag;
}

std::vector<Finding> check_tag(ObjectFormat format, std::span<const uint8_t> content) {
  const auto text = as_text(content);
  if (auto finding = verify_headers(text)) return {*finding};
  if (!starts_at(text, 0, "object ")) return {{"missingObject", Severity::error}};
  const auto object = id_line(format, text, 7);
  if (!object) return {{"badObjectSha1", Severity::error}};
  size_t at = object->second;
  if (!starts_at(text, at, "type ")) return {{"missingTypeEntry", Severity::error}};
  auto eol = text.find('\n', at);
  if (eol == std::string_view::npos) return {{"missingType", Severity::error}};
  if (!parse_type_name(text.substr(at + 5, eol - at - 5))) return {{"badType", Severity::error}};
  at = eol + 1;
  if (!starts_at(text, at, "tag ")) return {{"missingTagEntry", Severity::error}};
  eol = text.find('\n', at);
  if (eol == std::string_view::npos) return {{"missingTag", Severity::error}};
  std::vector<Finding> findings;
  if (!valid_ref_name("refs/tags/" + std::string(text.substr(at + 4, eol - at - 4)))) findings.push_back({"badTagName", Severity::info});
  at = eol + 1;
  if (!starts_at(text, at, "tagger ")) {
    findings.push_back({"missingTaggerEntry", Severity::info});
  } else if (auto finding = check_identity(line_from(text, at + 7).first)) {
    findings.push_back(*finding);
  }
  return findings;
}

}  // namespace ilmarinen::git
