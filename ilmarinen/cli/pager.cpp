//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/cli/pager.h"

#include <exception>
#include <stdexcept>
#include <utility>

namespace ilmarinen::cli {

std::vector<std::string> shell_words(std::string_view line) {
  std::vector<std::string> out;
  // The word being read; an empty one in quotes is a word too.
  std::optional<std::string> word;
  char quote = 0;
  for (size_t at = 0; at < line.size(); ++at) {
    const char c = line[at];
    const bool space = c == ' ' || c == '\t' || c == '\r' || c == '\n';
    if (c == '\\' && quote != '\'') {
      if (++at == line.size()) throw std::runtime_error("a backslash with nothing after it: " + std::string(line));
      word = word.value_or("") + line[at];
    } else if (quote != 0) {
      if (c == quote)
        quote = 0;
      else
        *word += c;
    } else if (c == '"' || c == '\'') {
      quote = c;
      if (!word) word.emplace();
    } else if (space) {
      if (word) out.push_back(*std::exchange(word, std::nullopt));
    } else if (c == '#' && !word) {
      while (at + 1 < line.size() && line[at + 1] != '\n') ++at;
    } else {
      word = word.value_or("") + c;
    }
  }
  if (quote != 0) throw std::runtime_error("a quote that is not closed: " + std::string(line));
  if (word) out.push_back(*word);
  return out;
}

PagedTerminal::PagedTerminal(Terminal& terminal, Pager& pager, const dannan::config::Environment& environment, const Variables& variables,
                             Configuration& configuration)
    : _terminal(terminal), _pager(pager), _environment(environment), _variables(variables), _configuration(configuration) {}

int PagedTerminal::paged(const std::function<int()>& body) {
  _state = State::wanted;
  int status = 0;
  std::exception_ptr thrown;
  try {
    status = body();
  } catch (const PagerClosed&) {
    status = 0;
  } catch (...) {
    thrown = std::current_exception();
  }
  // Before a failure is told, so that it is not lost behind the pages.
  if (std::exchange(_state, State::off) == State::open) _pager.finish();
  if (thrown) std::rethrow_exception(thrown);
  return status;
}

void PagedTerminal::out(std::string_view text) {
  if (text.empty()) return;
  if (_state == State::wanted) _state = start() ? State::open : State::off;
  if (_state == State::open)
    _pager.write(text);
  else
    _terminal.out(text);
}

std::string PagedTerminal::chosen() const {
  if (const auto own = _environment.get("ILM_PAGER")) return *own;
  if (const auto set = _configuration.get("pager"); set && !set->empty()) return *set;
  return _environment.get("PAGER").value_or("");
}

bool PagedTerminal::start() {
  if (!_terminal.output_is_terminal()) return false;
  try {
    const auto words = shell_words(chosen());
    if (words.empty() || words == std::vector<std::string>{"cat"}) return false;
    auto environment = _variables.all();
    environment.erase("PAGER");
    // Each is left as it is where it is set.
    environment.emplace("LESS", "FRX");
    environment.emplace("LV", "-c");
    _pager.start(words, environment);
    return true;
  } catch (const std::runtime_error& error) {
    _terminal.error(std::string("failed to start pager: ") + error.what() + "\n");
    return false;
  }
}

void page_output(Command& root, PagedTerminal& terminal) {
  for (auto& each : root.commands) page_output(each, terminal);
  if (!root.pages || !root.run) return;
  root.run = [&terminal, pages = root.pages, run = std::move(root.run)](const Arguments& arguments) {
    return pages(arguments) ? terminal.paged([&] { return run(arguments); }) : run(arguments);
  };
}

}  // namespace ilmarinen::cli
