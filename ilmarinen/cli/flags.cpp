//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/cli/flags.h"

#include <algorithm>
#include <string_view>

namespace ilmarinen::cli {
namespace {

// The words a toggle takes, as Go's strconv.ParseBool has them.
std::optional<bool> truth(std::string_view text) {
  for (const std::string_view yes : {"1", "t", "T", "true", "TRUE", "True"})
    if (text == yes) return true;
  for (const std::string_view no : {"0", "f", "F", "false", "FALSE", "False"})
    if (text == no) return false;
  return std::nullopt;
}

std::string shown(const Flag& flag) { return (flag.shorthand ? std::string("-") + flag.shorthand + ", " : std::string()) + "--" + flag.name; }

}  // namespace

Arguments::Arguments(const std::vector<Flag>& flags, const std::vector<std::string>& given) {
  std::vector<Flag> known = flags;
  if (std::none_of(known.begin(), known.end(), [](const Flag& flag) { return flag.name == "help"; }))
    known.push_back({"help", 0, Flag::Kind::toggle, {}, "Show help for command"});
  const auto take = [&](const Flag& flag, std::string text) {
    if (flag.kind == Flag::Kind::toggle) {
      const auto on = truth(text);
      if (!on) throw UsageError("invalid argument \"" + text + "\" for \"" + shown(flag) + "\" flag: not true or false");
      text = *on ? "true" : "false";
    }
    auto& values = _values[flag.name];
    if (flag.kind != Flag::Kind::list) values.clear();
    values.push_back(std::move(text));
  };

  for (size_t at = 0; at < given.size(); ++at) {
    const std::string& word = given[at];
    if (word.size() < 2 || word[0] != '-') {
      _positional.push_back(word);
      continue;
    }
    if (word == "--") {
      _positional.insert(_positional.end(), given.begin() + static_cast<std::ptrdiff_t>(at) + 1, given.end());
      return;
    }

    if (word[1] == '-') {
      const auto equals = word.find('=');
      const std::string name = word.substr(2, equals == std::string::npos ? equals : equals - 2);
      if (name.empty() || name[0] == '-') throw UsageError("bad flag syntax: " + word);
      const auto flag = std::find_if(known.begin(), known.end(), [&](const Flag& each) { return each.name == name; });
      if (flag == known.end()) throw UsageError("unknown flag: --" + name);
      if (equals != std::string::npos) {
        take(*flag, word.substr(equals + 1));
      } else if (flag->kind == Flag::Kind::toggle) {
        take(*flag, "true");
      } else if (at + 1 < given.size()) {
        take(*flag, given[++at]);
      } else {
        throw UsageError("flag needs an argument: --" + name);
      }
      continue;
    }

    for (size_t letter = 1; letter < word.size(); ++letter) {
      // -h is --help where a command has no -h of its own.
      auto flag = std::find_if(known.begin(), known.end(), [&](const Flag& each) { return each.shorthand == word[letter]; });
      if (flag == known.end() && word[letter] == 'h') flag = std::find_if(known.begin(), known.end(), [](const Flag& each) { return each.name == "help"; });
      if (flag == known.end()) throw UsageError(std::string("unknown shorthand flag: '") + word[letter] + "' in " + word);
      const std::string rest = word.substr(letter + 1);
      if (!rest.empty() && rest[0] == '=') {
        take(*flag, rest.substr(1));
        break;
      }
      if (flag->kind == Flag::Kind::toggle) {
        take(*flag, "true");
        continue;
      }
      if (!rest.empty()) {
        take(*flag, rest);
      } else if (at + 1 < given.size()) {
        take(*flag, given[++at]);
      } else {
        throw UsageError(std::string("flag needs an argument: '") + word[letter] + "' in " + word);
      }
      break;
    }
  }
}

bool Arguments::on(const std::string& name) const { return value(name) == "true"; }

std::optional<std::string> Arguments::value(const std::string& name) const {
  const auto found = _values.find(name);
  if (found == _values.end()) return std::nullopt;
  return found->second.back();
}

std::vector<std::string> Arguments::list(const std::string& name) const {
  const auto found = _values.find(name);
  return found == _values.end() ? std::vector<std::string>{} : found->second;
}

}  // namespace ilmarinen::cli
