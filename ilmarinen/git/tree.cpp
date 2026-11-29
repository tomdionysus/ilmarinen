//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/git/tree.h"

#include <algorithm>
#include <cstring>
#include <string_view>
#include <unordered_set>

namespace ilmarinen::git {

namespace {

// git's base_name_compare: names compared byte by byte, a tree's as if it
// ended in '/'.
int compare_entries(const TreeEntry& a, const TreeEntry& b) {
  const size_t common = std::min(a.name.size(), b.name.size());
  const int prefix = std::memcmp(a.name.data(), b.name.data(), common);
  if (prefix != 0) return prefix;
  const auto next = [common](const TreeEntry& entry) -> unsigned char {
    if (common < entry.name.size()) return static_cast<unsigned char>(entry.name[common]);
    return entry.is_tree() ? '/' : '\0';
  };
  return static_cast<int>(next(a)) - static_cast<int>(next(b));
}

bool good_mode(uint32_t mode) {
  switch (mode) {
    case mode_file:
    case mode_executable:
    case 0100664:  // what old git wrote; fsck accepts it unless --strict
    case mode_tree:
    case mode_symlink:
    case mode_gitlink:
      return true;
    default:
      return false;
  }
}

char lower(char c) { return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c; }

// git's is_ntfs_dotgit: ".git" or "git~1", in any case, then only dots and
// spaces to the end.
bool is_ntfs_dotgit(std::string_view name) {
  size_t at = 0;
  if (name.size() >= 4 && name[0] == '.' && lower(name[1]) == 'g' && lower(name[2]) == 'i' && lower(name[3]) == 't') {
    at = 4;
  } else if (name.size() >= 5 && lower(name[0]) == 'g' && lower(name[1]) == 'i' && lower(name[2]) == 't' && name[3] == '~' && name[4] == '1') {
    at = 5;
  } else {
    return false;
  }
  for (; at < name.size(); ++at) {
    if (name[at] != '.' && name[at] != ' ') return false;
  }
  return true;
}

// The code points HFS+ ignores in a name (git's utf8.c, next_hfs_char): the
// zero-width joiners and marks, the directional formatting characters, the
// deprecated format characters, and the byte order mark.
bool hfs_ignorable(uint32_t code) {
  return (code >= 0x200c && code <= 0x200f) || (code >= 0x202a && code <= 0x202e) || (code >= 0x206a && code <= 0x206f) || code == 0xfeff;
}

// git's is_hfs_dot_generic: `needle` (".git", ".gitmodules") in any case once
// the ignorable code points are taken out. A byte that is not well-formed
// UTF-8 is compared as it is.
bool is_hfs_dot(std::string_view name, std::string_view needle) {
  std::string folded;
  for (size_t at = 0; at < name.size();) {
    const auto byte = static_cast<unsigned char>(name[at]);
    if (byte == 0xe2 || byte == 0xef) {
      if (at + 2 < name.size()) {
        const auto b1 = static_cast<unsigned char>(name[at + 1]);
        const auto b2 = static_cast<unsigned char>(name[at + 2]);
        if ((b1 & 0xc0) == 0x80 && (b2 & 0xc0) == 0x80) {
          const uint32_t code = ((byte & 0x0fu) << 12) | ((b1 & 0x3fu) << 6) | (b2 & 0x3fu);
          if (hfs_ignorable(code)) {
            at += 3;
            continue;
          }
        }
      }
    }
    folded += lower(name[at]);
    if (folded.size() > needle.size()) return false;
    ++at;
  }
  return folded == needle;
}

bool is_hfs_dotgit(std::string_view name) { return is_hfs_dot(name, ".git"); }

// git's is_ntfs_dot_generic for "gitmodules": ".gitmodules" in any case, its
// short name "gitmod~1" to "~4", or the hashed short name of up to six of
// "gi7eba", '~', a digit from 1, more digits to eight characters; then only
// spaces and dots to the end, or a stream suffix after ':'.
bool is_ntfs_dotgitmodules(std::string_view name) {
  const auto rest_is_trailer = [&name](size_t at) {
    for (; at < name.size(); ++at) {
      if (name[at] == ':') return true;
      if (name[at] != ' ' && name[at] != '.') return false;
    }
    return true;
  };
  const auto matches = [&name](size_t at, std::string_view word) {
    if (name.size() < at + word.size()) return false;
    for (size_t index = 0; index < word.size(); ++index) {
      if (lower(name[at + index]) != word[index]) return false;
    }
    return true;
  };
  if (!name.empty() && name[0] == '.' && matches(1, "gitmodules")) return rest_is_trailer(11);
  if (matches(0, "gitmod") && name.size() >= 8 && name[6] == '~' && name[7] >= '1' && name[7] <= '4') return rest_is_trailer(8);
  constexpr std::string_view hashed = "gi7eba";
  bool saw_tilde = false;
  size_t at = 0;
  for (; at < 8; ++at) {
    if (at >= name.size()) return false;
    const char c = name[at];
    if (saw_tilde) {
      if (c < '0' || c > '9') return false;
    } else if (c == '~') {
      ++at;
      if (at >= name.size() || name[at] < '1' || name[at] > '9') return false;
      saw_tilde = true;
    } else if (at >= 6 || (static_cast<unsigned char>(c) & 0x80) || lower(c) != hashed[at]) {
      return false;
    }
  }
  return rest_is_trailer(at);
}

}  // namespace

bool is_dotgitmodules(std::string_view name) noexcept { return is_ntfs_dotgitmodules(name) || is_hfs_dot(name, ".gitmodules"); }

std::vector<ObjectId> gitmodules_blobs(const std::vector<TreeEntry>& entries) {
  std::vector<ObjectId> out;
  for (const auto& entry : entries) {
    if (is_dotgitmodules(entry.name) && !entry.is_tree() && entry.mode != mode_symlink && entry.mode != mode_gitlink) out.push_back(entry.id);
  }
  return out;
}

std::vector<TreeEntry> parse_tree(ObjectFormat format, std::span<const uint8_t> content) {
  const std::string_view text(reinterpret_cast<const char*>(content.data()), content.size());
  const size_t id_size = raw_size(format);
  std::vector<TreeEntry> entries;
  size_t at = 0;
  while (at < text.size()) {
    const auto space = text.find(' ', at);
    if (space == std::string_view::npos) throw MalformedObject("tree: an entry with no space after its mode");
    if (space == at) throw MalformedObject("tree: an entry with an empty mode");
    // git's decode_tree_entry: octal digits; six of them hold every mode.
    if (space - at > 7) throw MalformedObject("tree: a mode too long");
    uint32_t mode = 0;
    for (size_t digit = at; digit < space; ++digit) {
      if (text[digit] < '0' || text[digit] > '7') throw MalformedObject("tree: a mode that is not octal");
      mode = mode * 8 + static_cast<uint32_t>(text[digit] - '0');
    }
    const auto nul = text.find('\0', space + 1);
    if (nul == std::string_view::npos) throw MalformedObject("tree: a name with no NUL after it");
    if (text.size() - (nul + 1) < id_size) throw MalformedObject("tree: an entry cut off in its id");
    auto id = ObjectId::from_raw(format, content.subspan(nul + 1, id_size));
    entries.push_back(TreeEntry{mode, std::string(text.substr(space + 1, nul - space - 1)), *id, text[at] == '0'});
    at = nul + 1 + id_size;
  }
  return entries;
}

std::vector<Finding> check_tree(const std::vector<TreeEntry>& entries) {
  bool unsorted = false;
  bool duplicate = false;
  bool bad_mode = false;
  bool zero_padded = false;
  bool empty_name = false;
  bool full_path = false;
  bool dot = false;
  bool dotdot = false;
  bool dotgit = false;
  bool null_id = false;
  bool gitmodules_symlink = false;
  bool gitmodules_tree = false;

  std::unordered_set<std::string_view> names;
  names.reserve(entries.size());
  for (size_t index = 0; index < entries.size(); ++index) {
    const auto& entry = entries[index];
    // Equal names are duplicates whatever their modes, even when the sort
    // puts other names between them (a file "a", then "a.c", then a tree "a").
    if (!names.insert(entry.name).second) duplicate = true;
    if (index > 0 && compare_entries(entries[index - 1], entry) >= 0 && entries[index - 1].name != entry.name) unsorted = true;
    if (!good_mode(entry.mode)) bad_mode = true;
    if (entry.zero_padded) zero_padded = true;
    if (entry.name.empty()) empty_name = true;
    if (entry.name.find('/') != std::string::npos) full_path = true;
    if (entry.name == ".") dot = true;
    if (entry.name == "..") dotdot = true;
    if (is_dotgit(entry.name)) dotgit = true;
    if (entry.id.is_null()) null_id = true;
    if (is_dotgitmodules(entry.name)) {
      if (entry.mode == mode_symlink) gitmodules_symlink = true;
      if (entry.is_tree()) gitmodules_tree = true;
    }
  }

  std::vector<Finding> findings;
  if (unsorted) findings.push_back({"treeNotSorted", Severity::error});
  if (duplicate) findings.push_back({"duplicateEntries", Severity::error});
  if (bad_mode) findings.push_back({"badFilemode", Severity::info});
  if (zero_padded) findings.push_back({"zeroPaddedFilemode", Severity::warn});
  if (empty_name) findings.push_back({"emptyName", Severity::warn});
  if (full_path) findings.push_back({"fullPathname", Severity::warn});
  if (dot) findings.push_back({"hasDot", Severity::warn});
  if (dotdot) findings.push_back({"hasDotdot", Severity::warn});
  if (dotgit) findings.push_back({"hasDotgit", Severity::warn});
  if (null_id) findings.push_back({"nullSha1", Severity::warn});
  if (gitmodules_symlink) findings.push_back({"gitmodulesSymlink", Severity::error});
  if (gitmodules_tree) findings.push_back({"gitmodulesBlob", Severity::error});
  return findings;
}

bool is_dotgit(std::string_view name) noexcept { return is_ntfs_dotgit(name) || is_hfs_dotgit(name); }

}  // namespace ilmarinen::git
