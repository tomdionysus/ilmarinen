//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// unicode_tables <UnicodeData.txt> <Scripts.txt> <out>: the general categories
// and scripts `\p{...}` names in `--jq`'s regular expressions (cli/regexp.cpp),
// the build's own step, as Dannan makes its case folding table. Writes each
// table as ascending, merged code point ranges, named as Go's unicode package
// names them: the two-letter categories, the one-letter unions (C being Cc,
// Cf, Co and Cs, as Go's), and each script by its long name. A line it cannot
// read fails the build rather than leaving a code point out.

#include <cstdint>
#include <fstream>
#include <iostream>
#include <map>
#include <optional>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace {

using Ranges = std::vector<std::pair<uint32_t, uint32_t>>;

std::string trim(const std::string& text) {
  const auto first = text.find_first_not_of(" \t");
  if (first == std::string::npos) return "";
  return text.substr(first, text.find_last_not_of(" \t") - first + 1);
}

bool code_point(const std::string& field, uint32_t& out) {
  if (field.empty() || field.size() > 6 || field.find_first_not_of("0123456789ABCDEFabcdef") != std::string::npos) return false;
  out = static_cast<uint32_t>(std::stoul(field, nullptr, 16));
  return out <= 0x10FFFF;
}

void add(Ranges& to, uint32_t lo, uint32_t hi) {
  if (!to.empty() && to.back().second + 1 >= lo && to.back().first <= lo) {
    if (hi > to.back().second) to.back().second = hi;
    return;
  }
  to.emplace_back(lo, hi);
}

// Sorted and merged.
Ranges cleaned(Ranges ranges) {
  std::map<uint32_t, uint32_t> sorted;
  for (const auto& [lo, hi] : ranges) {
    auto& end = sorted[lo];
    if (hi > end) end = hi;
  }
  Ranges out;
  for (const auto& [lo, hi] : sorted) {
    if (!out.empty() && out.back().second + 1 >= lo) {
      if (hi > out.back().second) out.back().second = hi;
    } else {
      out.emplace_back(lo, hi);
    }
  }
  return out;
}

int fail(const std::string& why) {
  std::cerr << "unicode_tables: " << why << "\n";
  return 1;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc != 4) {
    std::cerr << "usage: unicode_tables <UnicodeData.txt> <Scripts.txt> <out>\n";
    return 2;
  }
  std::map<std::string, Ranges> tables;

  // UnicodeData.txt: <code>;<name>;<category>;...; a range is a "<..., First>"
  // line followed by its "<..., Last>".
  std::ifstream data(argv[1]);
  if (!data) return fail(std::string("cannot read ") + argv[1]);
  std::string line;
  std::optional<std::pair<uint32_t, std::string>> first;
  size_t points = 0;
  for (size_t number = 1; std::getline(data, line); ++number) {
    if (line.empty()) continue;
    std::stringstream fields(line);
    std::string code, name, category;
    std::getline(fields, code, ';');
    std::getline(fields, name, ';');
    std::getline(fields, category, ';');
    uint32_t at = 0;
    if (!code_point(code, at) || category.size() != 2)
      return fail(std::string(argv[1]) + ":" + std::to_string(number) + " is not a code point's line: " + line);
    const bool opens = name.size() > 8 && name.ends_with(", First>");
    const bool closes = name.size() > 7 && name.ends_with(", Last>");
    if (first && (!closes || first->second != category))
      return fail(std::string(argv[1]) + ":" + std::to_string(number) + " does not close its range: " + line);
    if (opens) {
      first = std::make_pair(at, category);
      continue;
    }
    const uint32_t lo = first ? first->first : at;
    first.reset();
    add(tables[category], lo, at);
    points += at - lo + 1;
  }
  if (first || points < 100000) return fail(std::string(argv[1]) + " is not a UnicodeData.txt");
  for (const char* one : {"L", "M", "N", "P", "S", "Z"}) {
    Ranges all;
    for (const auto& [name, ranges] : tables) {
      if (name.size() == 2 && name[0] == one[0]) all.insert(all.end(), ranges.begin(), ranges.end());
    }
    tables[one] = cleaned(all);
  }
  Ranges other;
  for (const char* two : {"Cc", "Cf", "Co", "Cs"}) other.insert(other.end(), tables[two].begin(), tables[two].end());
  tables["C"] = cleaned(other);

  // Scripts.txt: <code>[..<code>] ; <script> # ...
  std::ifstream scripts(argv[2]);
  if (!scripts) return fail(std::string("cannot read ") + argv[2]);
  std::string version;
  std::map<std::string, Ranges> by_script;
  for (size_t number = 1; std::getline(scripts, line); ++number) {
    if (number == 1 && line.rfind("# Scripts-", 0) == 0) version = trim(line.substr(2));
    const auto entry = trim(line.substr(0, line.find('#')));
    if (entry.empty()) continue;
    const auto semicolon = entry.find(';');
    const auto span = trim(entry.substr(0, semicolon));
    const auto script = semicolon == std::string::npos ? "" : trim(entry.substr(semicolon + 1));
    const auto dots = span.find("..");
    uint32_t lo = 0, hi = 0;
    const bool read = dots == std::string::npos ? code_point(span, lo) && code_point(span, hi)
                                                : code_point(span.substr(0, dots), lo) && code_point(span.substr(dots + 2), hi);
    if (!read || hi < lo || script.empty() || tables.count(script) != 0) {
      return fail(std::string(argv[2]) + ":" + std::to_string(number) + " is not a script's range: " + line);
    }
    by_script[script].emplace_back(lo, hi);
  }
  if (version.empty() || by_script.size() < 100) return fail(std::string(argv[2]) + " is not a Scripts.txt");
  for (auto& [script, ranges] : by_script) tables[script] = cleaned(ranges);

  std::ofstream out(argv[3]);
  out << "// Made by tools/unicode_tables.cpp from " << version << " and its UnicodeData.txt: " << tables.size()
      << " tables, Go's categories and scripts. Not edited.\n";
  out << std::hex;
  size_t index = 0;
  for (const auto& [name, ranges] : tables) {
    out << "constexpr Range kTable" << std::dec << index++ << std::hex << "[] = {";
    for (const auto& [lo, hi] : ranges) out << "{0x" << lo << ", 0x" << hi << "},";
    out << "};\n";
  }
  out << "constexpr UnicodeTable kUnicodeTables[] = {\n";
  index = 0;
  for (const auto& [name, ranges] : tables) {
    out << "    {\"" << name << "\", kTable" << std::dec << index << ", " << ranges.size() << "},\n";
    ++index;
  }
  out << "};\n";
  out.close();
  if (!out) return fail(std::string("cannot write ") + argv[3]);
  return 0;
}
