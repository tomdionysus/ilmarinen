//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/cli/prompt.h"

#include <charconv>

#include "ilmarinen/cli/command.h"
#include "ilmarinen/cli/table.h"

namespace ilmarinen::cli {
namespace {

constexpr size_t line_limit = 4096;

std::string lowered(std::string text) {
  for (auto& c : text) c = c >= 'A' && c <= 'Z' ? static_cast<char>(c + ('a' - 'A')) : c;
  return text;
}

}  // namespace

bool can_prompt(const Terminal& terminal, Configuration& configuration) {
  return terminal.input_is_terminal() && terminal.output_is_terminal() && configuration.get("prompt") == "enabled";
}

size_t choose(Terminal& terminal, const std::string& question, const std::vector<std::string>& options) {
  std::string text = question + "\n";
  for (size_t at = 0; at < options.size(); ++at) text += "  " + std::to_string(at + 1) + ". " + options[at] + "\n";
  terminal.error(text);
  while (true) {
    terminal.error("Choose 1 to " + std::to_string(options.size()) + ": ");
    const auto line = terminal.read_line(line_limit);
    if (!line) throw Cancelled();
    size_t chosen = 0;
    const auto read = std::from_chars(line->data(), line->data() + line->size(), chosen);
    if (read.ec == std::errc() && read.ptr == line->data() + line->size() && chosen >= 1 && chosen <= options.size()) return chosen - 1;
  }
}

bool confirm(Terminal& terminal, const std::string& question, bool otherwise) {
  while (true) {
    terminal.error(question + (otherwise ? " (Y/n) " : " (y/N) "));
    const auto line = terminal.read_line(line_limit);
    if (!line) throw Cancelled();
    const auto said = lowered(*line);
    if (said.empty()) return otherwise;
    if (said == "y" || said == "yes") return true;
    if (said == "n" || said == "no") return false;
  }
}

std::string ask_for(Terminal& terminal, const std::string& question, const std::string& otherwise) {
  terminal.error(question + (otherwise.empty() ? " " : " (" + otherwise + ") "));
  const auto line = terminal.read_line(line_limit);
  if (!line) throw Cancelled();
  return line->empty() ? otherwise : *line;
}

void confirm_by_typing(Terminal& terminal, const std::string& text) {
  while (true) {
    terminal.error("Type " + text + " to confirm deletion: ");
    const auto line = terminal.read_line(line_limit);
    if (!line) throw Cancelled();
    if (lowered(*line) == lowered(text)) return;
    terminal.error("You entered: \"" + one_line(*line) + "\"\n");
  }
}

}  // namespace ilmarinen::cli
