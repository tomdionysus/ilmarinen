//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// Regular expressions for `--jq` (TODO/2026-12-22-jq.md, step 4): Go's
// regexp syntax, as gojq v0.12.20 hands its patterns to Go's regexp, read by
// a parser that refuses what Go refuses in Go's words, and run by a Pike VM,
// so matching is linear in the input whatever the pattern (no backtracking).
// Leftmost-first, as Go's (Perl's) choice among alternatives and repeats.
// Offsets are bytes of the UTF-8 text; the caller counts code points.
// Pure logic: no ports.

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ilmarinen::cli {

// What a pattern Go would refuse is refused with: Go's message, "error
// parsing regexp: <code>: `<expr>`".
struct RegexpError {
  std::string message;
};

// A string as Go's %q writes it (strconv.Quote), as gojq names a pattern
// or flags it refuses.
std::string go_quoted(std::string_view text);

class Regexp {
 public:
  // The span of a match and of each group; a group that took no part is
  // {npos, npos}.
  struct Span {
    size_t begin = std::string_view::npos;
    size_t end = std::string_view::npos;
  };
  using Match = std::vector<Span>;  // [0] the whole match, then each group

  // Throws RegexpError for a pattern Go's regexp.Compile refuses.
  explicit Regexp(std::string_view pattern);
  ~Regexp();
  Regexp(Regexp&&) noexcept;
  Regexp& operator=(Regexp&&) noexcept;

  // The first match at or after byte `from`, the text before it still seen
  // by ^, \b and \B, as Go's FindStringSubmatchIndex on the whole text.
  std::optional<Match> find(std::string_view text, size_t from = 0) const;
  // Every match, as gojq's g flag reports them: Go's
  // FindAllStringSubmatchIndex(text, -1), but keeping an empty match next to
  // a non-empty one, which Go skips (gojq probes for it).
  // Only the same empty match found twice is reported once.
  std::vector<Match> find_all(std::string_view text) const;
  // Group names, [0] empty, an unnamed group empty.
  const std::vector<std::string>& names() const;

 private:
  struct Program;
  Program* _program;
};

}  // namespace ilmarinen::cli
