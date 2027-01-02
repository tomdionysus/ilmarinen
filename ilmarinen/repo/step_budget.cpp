//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/repo/step_budget.h"

namespace ilmarinen::repo {

// Today's budgets, before the floor: every step the flat two minutes of
// lfs_piece_budget.
std::chrono::milliseconds step_budget(uint64_t) { return floor_period; }

std::chrono::milliseconds index_offer_budget(uint64_t, size_t, std::chrono::milliseconds) { return floor_period; }

std::chrono::milliseconds commit_budget(uint64_t) { return floor_period; }

}  // namespace ilmarinen::repo
