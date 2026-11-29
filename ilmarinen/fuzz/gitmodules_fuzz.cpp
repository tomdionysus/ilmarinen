//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// A .gitmodules blob as a push carries it, through git's config syntax and
// fsck's submodule checks. Only MalformedConfig may escape the parser; the
// checks escape nothing, and report each finding once.

#include <set>
#include <span>
#include <stdexcept>
#include <string>

#include "dannan/fuzz/fuzz.h"
#include "ilmarinen/fuzz/seeds.h"
#include "ilmarinen/git/gitmodules.h"

namespace {

using namespace ilmarinen::git;

void fail(const char* what) { throw std::logic_error(std::string("gitmodules: ") + what); }

void check(std::span<const uint8_t> data) {
  const std::string_view text(reinterpret_cast<const char*>(data.data()), data.size());
  try {
    for (const auto& entry : parse_config(text)) {
      if (entry.section.empty()) fail("an entry with no section");
    }
  } catch (const MalformedConfig&) {
  }
  std::set<std::string> seen;
  for (const auto& finding : check_gitmodules(data, 4096)) {
    if (!seen.insert(finding.id).second) fail("a finding twice");
  }
}

const dannan::fuzz::Registration registration("gitmodules", check, [] {
  return ilmarinen::fuzz::seeds({
      "[submodule \"lib\"]\n\tpath = lib\n\turl = https://example.com/lib.git\n",
      "[submodule \"../evil\"]\n\tpath = -x\n\turl = \"./%0a\" ; c\n\tupdate = !sh\n",
      "[core]\n\tbare\n[a.B]\n\tk = v\\\n w\n",
  });
});

}  // namespace
