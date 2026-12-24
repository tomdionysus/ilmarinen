//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

#include <functional>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "dannan/contract/time_source.h"
#include "dannan/json/json.h"

namespace ilmarinen::cli {

// --template: Go's text/template over JSON with gh's functions beside Go's own,
// written by hand (TODO/2026-12-14-ilm.md, "--template"). Where gh is the
// narrower of the two, this is the wider: numbers are one family, a whole one
// printed exactly, and what null holds is empty in place of an error.
//
// A template is the user's own text, bounded at 64 KiB and 256 levels.

// What is wrong with a template, or went wrong in one as it ran.
class TemplateError : public std::runtime_error {
 public:
  using std::runtime_error::runtime_error;
};

// A template read once and run on any number of values. Immutable; thread-safe.
class Template {
 public:
  // Throws TemplateError, with the line, for one it cannot run: each function
  // it names is known, and given as many arguments as it takes.
  explicit Template(std::string_view text);
  ~Template();
  Template(Template&&) noexcept;
  Template& operator=(Template&&) noexcept;

  struct Parsed;

 private:
  friend class TemplateRun;
  std::unique_ptr<const Parsed> _parsed;
};

// One printing of a template over the pages of an answer: the rows of its table
// gather from page to page, and are drawn by finish(). What it is given must
// outlive it. Not thread-safe.
class TemplateRun {
 public:
  // `width` is in columns; `colour` is whether `autocolor` colours.
  TemplateRun(const Template& made, const dannan::contract::WallClock& wall, size_t width, bool colour, std::function<void(std::string_view)> out);

  // Throws TemplateError where the template fails, after what it wrote before.
  // An escape in `page` is the caller's to have taken out.
  void page(const dannan::json::value& page);
  void finish();

 private:
  const Template& _made;
  const dannan::contract::WallClock& _wall;
  size_t _width;
  bool _colour;
  std::function<void(std::string_view)> _out;
  std::vector<std::vector<std::string>> _rows;
};

// The functions a template may call, in order, separated by spaces.
std::string template_functions();

}  // namespace ilmarinen::cli
