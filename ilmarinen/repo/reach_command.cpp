//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/repo/reach_command.h"

#include <utility>

namespace ilmarinen::repo {

struct ReachCommand::State {
  State(git::ObjectFormat format, const Locator& locator, std::vector<git::IndexedPack> packs, const git::PackIndex* midx, const git::PackName& midx_name,
        std::vector<git::ObjectId> tips, ReachCommandLimits limits)
      : layouts(format, std::move(packs)), reader(format, locator, layouts, limits.reader), builder(midx, midx_name, std::move(tips), limits.build) {}

  // Hands the builder's requests to the reader and the reader's answers to
  // the builder until neither has anything for the other.
  void pump() {
    for (;;) {
      bool moved = false;
      for (const auto& id : builder.requests()) {
        reader.want(id);
        moved = true;
      }
      for (auto& [id, looked] : reader.take()) {
        builder.supply(id, std::move(looked));
        moved = true;
      }
      if (!moved) return;
    }
  }

  PackLayouts layouts;
  ObjectReader reader;
  ReachBuilder builder;
};

ReachCommand::ReachCommand(git::ObjectFormat format, const Locator& locator, std::vector<git::IndexedPack> packs, const git::PackIndex* midx,
                           const git::PackName& midx_name, std::vector<git::ObjectId> tips, ReachCommandLimits limits)
    : _state(std::make_unique<State>(format, locator, std::move(packs), midx, midx_name, std::move(tips), limits)) {}

ReachCommand::~ReachCommand() = default;

std::vector<Range> ReachCommand::requests() {
  _state->pump();
  if (_state->builder.finished()) return {};
  return _state->reader.requests();
}

void ReachCommand::supply(const Range& range, std::span<const uint8_t> bytes) {
  _state->reader.supply(range, bytes);
  _state->pump();
}

bool ReachCommand::finished() const noexcept { return _state->builder.finished(); }

const ReachIndex& ReachCommand::index() const { return _state->builder.index(); }

}  // namespace ilmarinen::repo
