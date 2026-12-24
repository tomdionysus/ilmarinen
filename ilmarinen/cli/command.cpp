//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/cli/command.h"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <string_view>

#include "ilmarinen/cli/jq.h"

namespace ilmarinen::cli {
namespace {

// A command and the words that reach it: "ilm auth login".
struct Found {
  const Command* command;
  std::string path;
};

const Command* child(const Command& command, const std::string& name) {
  const auto found = std::find_if(command.commands.begin(), command.commands.end(), [&](const Command& each) {
    return each.name == name || std::find(each.aliases.begin(), each.aliases.end(), name) != each.aliases.end();
  });
  return found == command.commands.end() ? nullptr : &*found;
}

std::string use_line(const Found& at) {
  std::string out = at.path;
  if (!at.command->commands.empty()) out += " <command>";
  if (!at.command->operands.empty()) out += " " + at.command->operands;
  return out + (at.command->commands.empty() && at.command->flags.empty() ? "" : " [flags]");
}

// The flags by name, one a line, their descriptions in a column.
std::string flag_lines(std::vector<Flag> flags) {
  std::sort(flags.begin(), flags.end(), [](const Flag& a, const Flag& b) { return a.name < b.name; });
  const bool any_short = std::any_of(flags.begin(), flags.end(), [](const Flag& flag) { return flag.shorthand != 0; });
  std::vector<std::string> left;
  size_t widest = 0;
  for (const auto& flag : flags) {
    std::string text = flag.shorthand ? std::string("-") + flag.shorthand + ", " : std::string(any_short ? 4 : 0, ' ');
    text += "--" + flag.name;
    if (flag.kind != Flag::Kind::toggle) text += " " + (flag.value.empty() ? std::string("string") : flag.value);
    widest = std::max(widest, text.size());
    left.push_back(std::move(text));
  }
  std::string out;
  for (size_t at = 0; at < flags.size(); ++at) out += "  " + left[at] + std::string(widest - left[at].size() + 3, ' ') + flags[at].usage + "\n";
  return out;
}

std::string usage(const Found& at) {
  std::string out = "Usage:  " + use_line(at);
  if (!at.command->commands.empty()) {
    out += "\n\nAvailable commands:\n";
    for (const auto& each : at.command->commands)
      if (!each.hidden && !each.topic) out += "  " + each.name + "\n";
    return out;
  }
  if (!at.command->flags.empty()) out += "\n\nFlags:\n" + flag_lines(at.command->flags);
  return out + "\n";
}

std::string indented(const std::string& text) {
  std::string out;
  for (size_t at = 0; at < text.size();) {
    const auto end = std::min(text.find('\n', at), text.size());
    if (end > at) out += "  " + text.substr(at, end - at);
    out += "\n";
    at = end + 1;
  }
  return out;
}

std::string child_line(const Command& command) {
  const std::string name = command.name + ":";
  return "  " + name + std::string(name.size() < 14 ? 15 - name.size() : 1, ' ') + command.summary + "\n";
}

// "  a, b, c", broken between names before the line is too long to read.
std::string in_lines(std::vector<std::string> names) {
  constexpr size_t longest = 78;
  std::sort(names.begin(), names.end());
  std::string out = " ";
  size_t line = 1;
  for (size_t at = 0; at < names.size(); ++at) {
    const std::string word = names[at] + (at + 1 < names.size() ? "," : "");
    if (line > 1 && line + 1 + word.size() > longest) {
      out += "\n ";
      line = 1;
    }
    out += " " + word;
    line += 1 + word.size();
  }
  return out + "\n";
}

std::string help(const Found& at) {
  const Command& command = *at.command;
  if (command.topic) return command.description;
  std::string out = (command.description.empty() ? command.summary : command.description) + "\n\nUSAGE\n  " + use_line(at) + "\n\n";
  if (!command.aliases.empty()) {
    const auto parent = at.path.substr(0, at.path.size() - command.name.size());
    out += "ALIASES\n";
    for (const auto& each : command.aliases) out += "  " + parent + each + "\n";
    out += "\n";
  }
  if (!command.commands.empty()) {
    out += "AVAILABLE COMMANDS\n";
    for (const auto& each : command.commands) {
      if (!each.hidden && !each.topic) out += child_line(each);
    }
    out += "\n";
    if (std::any_of(command.commands.begin(), command.commands.end(), [](const Command& each) { return each.topic; })) {
      out += "HELP TOPICS\n";
      for (const auto& each : command.commands)
        if (each.topic) out += child_line(each);
      out += "\n";
    }
  }
  if (!command.flags.empty()) out += "FLAGS\n" + flag_lines(command.flags) + "\n";
  out += "INHERITED FLAGS\n  --help   Show help for command\n\n";
  if (!command.json_fields.empty()) out += "JSON FIELDS\n" + in_lines(command.json_fields) + "\n";
  if (!command.examples.empty()) out += "EXAMPLES\n" + indented(command.examples) + "\n";
  return out + "LEARN MORE\n  Use `ilm <command> <subcommand> --help` for more information about a command.\n\n";
}

std::string unknown(const std::string& word, const Found& at) { return "unknown command \"" + word + "\" for \"" + at.path + "\""; }

std::string wrong_count(const Command& command, size_t given) {
  const std::string received = ", received " + std::to_string(given);
  if (command.least == command.most) return "accepts " + std::to_string(command.least) + " arg(s)" + received;
  if (given < command.least) return "requires at least " + std::to_string(command.least) + " arg(s), only received " + std::to_string(given);
  return "accepts at most " + std::to_string(command.most) + " arg(s)" + received;
}

// The command's arguments. `--json` with no value asks what it may name.
Arguments read(const Command& command, const std::vector<std::string>& words) {
  try {
    return Arguments(command.flags, words);
  } catch (const UsageError& error) {
    if (command.json_fields.empty() || std::string_view(error.what()) != "flag needs an argument: --json") throw;
    throw std::runtime_error("Specify one or more comma-separated fields for `--json`:" + field_lines(command.json_fields));
  }
}

int run(Found& at, const std::vector<std::string>& words, Terminal& terminal) {
  size_t next = 0;
  // `ilm help auth login` is `ilm auth login --help`.
  const bool asked = !words.empty() && words[0] == "help" && !child(*at.command, "help");
  if (asked) ++next;
  for (; next < words.size() && !at.command->commands.empty() && !words[next].starts_with('-'); ++next) {
    const Command* found = child(*at.command, words[next]);
    if (!found) throw UsageError(unknown(words[next], at));
    at = {found, at.path + " " + found->name};
  }

  const Arguments arguments = read(*at.command, {words.begin() + static_cast<std::ptrdiff_t>(next), words.end()});
  if (asked || arguments.help()) {
    terminal.out(help(at));
    return 0;
  }
  if (!at.command->version.empty() && arguments.given("version")) {
    terminal.out(at.command->version);
    return 0;
  }
  const auto& operands = arguments.positional();
  if (!at.command->commands.empty() && !operands.empty()) throw UsageError(unknown(operands[0], at));
  if (!at.command->run) {
    terminal.out(help(at));
    return 0;
  }
  if (operands.size() < at.command->least || operands.size() > at.command->most) throw std::runtime_error(wrong_count(*at.command, operands.size()));
  return at.command->run(arguments);
}

void refer(const Found& at, std::string& out) {
  for (const auto& each : at.command->commands) {
    if (each.hidden || each.topic) continue;
    const Found child{&each, at.path + " " + each.name};
    out += use_line(child) + "\n\n" + indented(each.summary) + "\n";
    if (!each.flags.empty()) out += flag_lines(each.flags) + "\n";
    refer(child, out);
  }
}

// Text as roff prints it: a backslash and a minus as themselves, and a line
// roff would read as a request kept as text.
std::string roff(std::string_view text) {
  std::string out;
  bool line_start = true;
  for (const char c : text) {
    if (line_start && (c == '.' || c == '\'')) out += "\\&";
    if (c == '\\') {
      out += "\\e";
    } else if (c == '-') {
      out += "\\-";
    } else {
      out += c;
    }
    line_start = c == '\n';
  }
  return out;
}

// Text in no-fill, as help lays it out.
std::string unfilled(std::string_view text) {
  std::string out = ".nf\n" + roff(text);
  if (!out.ends_with('\n')) out += '\n';
  return out + ".fi\n";
}

std::string page_name(const std::string& path) {
  std::string out = path;
  std::replace(out.begin(), out.end(), ' ', '-');
  return out;
}

std::string option(const Flag& flag) {
  std::string out = ".TP\n";
  if (flag.shorthand) out += "\\fB\\-" + std::string(1, flag.shorthand) + "\\fR, ";
  out += "\\fB\\-\\-" + roff(flag.name) + "\\fR";
  if (flag.kind != Flag::Kind::toggle) out += " \\fI" + roff(flag.value.empty() ? std::string("string") : flag.value) + "\\fR";
  return out + "\n" + roff(flag.usage) + "\n";
}

void pages_of(const Found& at, const std::string& parent, const std::string& version, std::vector<ManualPage>& out) {
  const Command& command = *at.command;
  const std::string name = page_name(at.path);
  std::string text = ".TH \"" + roff(name);
  for (auto& c : text) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
  text += "\" \"1\" \"\" \"ilm " + roff(version) + "\" \"ilm manual\"\n";
  text += ".SH NAME\n" + roff(name) + " \\- " + roff(command.summary) + "\n";
  if (command.topic) {
    text += ".SH DESCRIPTION\n" + unfilled(command.description);
  } else {
    text += ".SH SYNOPSIS\n\\fB" + roff(use_line(at)) + "\\fR\n";
    text += ".SH DESCRIPTION\n" + unfilled(command.description.empty() ? command.summary : command.description);
    if (!command.aliases.empty()) {
      const auto prefix = at.path.substr(0, at.path.size() - command.name.size());
      std::string aliases;
      for (const auto& each : command.aliases) aliases += prefix + each + "\n";
      text += ".SH ALIASES\n" + unfilled(aliases);
    }
    if (!command.flags.empty()) {
      auto flags = command.flags;
      std::sort(flags.begin(), flags.end(), [](const Flag& a, const Flag& b) { return a.name < b.name; });
      text += ".SH OPTIONS\n";
      for (const auto& flag : flags) text += option(flag);
    }
    text += ".SH OPTIONS INHERITED FROM PARENT COMMANDS\n.TP\n\\fB\\-\\-help\\fR\nShow help for command\n";
    if (!command.json_fields.empty()) {
      auto fields = command.json_fields;
      std::sort(fields.begin(), fields.end());
      std::string joined;
      for (const auto& each : fields) joined += (joined.empty() ? "" : ", ") + each;
      text += ".SH JSON FIELDS\n" + roff(joined) + "\n";
    }
    if (!command.examples.empty()) text += ".SH EXAMPLE\n" + unfilled(command.examples);
  }
  std::vector<std::string> see;
  if (!parent.empty()) see.push_back(parent);
  std::vector<Found> under;
  for (const auto& each : command.commands) {
    if (each.hidden) continue;
    under.push_back({&each, at.path + " " + each.name});
    see.push_back(page_name(under.back().path));
  }
  if (!see.empty()) {
    text += ".SH SEE ALSO\n";
    for (size_t i = 0; i < see.size(); ++i) text += (i ? ", " : "") + ("\\fB" + roff(see[i]) + "\\fR(1)");
    text += "\n";
  }
  out.push_back({name, std::move(text)});
  for (const auto& each : under) pages_of(each, name, version, out);
}

}  // namespace

std::vector<ManualPage> manual_pages(const Command& root, const std::string& version) {
  std::vector<ManualPage> out;
  pages_of({&root, root.name}, "", version, out);
  return out;
}

Command manuals_command(const Command& root, std::string version, Files& files) {
  Command out;
  out.name = "manuals";
  out.summary = "Write ilm's manual pages into a directory";
  out.operands = "<directory>";
  out.least = 1;
  out.most = 1;
  out.hidden = true;
  out.run = [&root, version = std::move(version), &files](const Arguments& arguments) {
    const std::filesystem::path directory(arguments.positional()[0]);
    for (const auto& page : manual_pages(root, version)) files.replace(directory / (page.name + ".1"), page.text);
    return 0;
  };
  return out;
}

std::string field_lines(std::vector<std::string> fields) {
  std::sort(fields.begin(), fields.end());
  std::string out;
  for (const auto& each : fields) out += "\n  " + each;
  return out;
}

std::string reference(const Command& root) {
  std::string out;
  refer({&root, root.name}, out);
  return out;
}

int dispatch(const Command& root, const std::vector<std::string>& words, Terminal& terminal) {
  Found at{&root, root.name};
  try {
    return run(at, words, terminal);
  } catch (const UsageError& error) {
    terminal.error(std::string(error.what()) + "\n\n" + usage(at));
    return 1;
  } catch (const Cancelled&) {
    return 2;
  } catch (const JqHalted& halted) {
    return halted.status;
  } catch (const SignInNeeded& error) {
    terminal.error(std::string(error.what()) + "\n");
    return 4;
  } catch (const std::exception& error) {
    terminal.error(std::string(error.what()) + "\n");
    return 1;
  }
}

}  // namespace ilmarinen::cli
