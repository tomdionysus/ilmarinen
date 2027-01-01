//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

#include <chrono>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace ilmarinen::cli {

// A command's arguments read as `gh` reads its own, so that what a script
// passes to one means the same to the other: "--name value", "--name=value",
// "-n value", "-nvalue" and "-n=value"; toggles that take a value only after
// "=", and that may share one dash ("-iq .id"); flags anywhere among the
// other arguments; "--" ends them, and "-" alone is an argument. Every
// command also takes --help. Pure; thread-safe for distinct values.

// The arguments cannot be read. The message is in `gh`'s words; the program
// prints the command's usage after it.
class UsageError : public std::runtime_error {
 public:
  using std::runtime_error::runtime_error;
};

struct Flag {
  enum class Kind {
    // On or off.
    toggle,
    // One value; given again, the last counts.
    value,
    // A value each time it is given, in order.
    list,
  };
  // Without its dashes.
  std::string name = {};
  // 0: none.
  char shorthand = 0;
  Kind kind = Kind::value;
  // What its value is, for the usage: "key=value". Nothing for a toggle.
  std::string value = {};
  std::string usage = {};
};

class Arguments {
 public:
  // Throws UsageError for a flag not in `flags`, one with no value, and a
  // toggle's value that is not true or false.
  Arguments(const std::vector<Flag>& flags, const std::vector<std::string>& given);

  // What is not a flag, in order.
  const std::vector<std::string>& positional() const noexcept { return _positional; }
  // Whether a flag was given at all, "--name=false" included.
  bool given(const std::string& name) const { return _values.contains(name); }
  // A toggle, off unless given.
  bool on(const std::string& name) const;
  std::optional<std::string> value(const std::string& name) const;
  std::vector<std::string> list(const std::string& name) const;
  bool help() const { return on("help"); }

 private:
  std::vector<std::string> _positional;
  std::map<std::string, std::vector<std::string>> _values;
};

// A time as a flag gives it: "90s", "10m", "1h30m", "500ms"; at most a year.
// Throws UsageError, naming `flag` (without its dashes), for one that is not a
// time or is none.
std::chrono::milliseconds duration_of(const std::string& text, std::string_view flag);

}  // namespace ilmarinen::cli
