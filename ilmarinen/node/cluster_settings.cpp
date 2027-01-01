//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/node/cluster_settings.h"

#include <utility>

namespace ilmarinen::node {

std::shared_ptr<ClusterSettings> ClusterSettings::start(GateHeads&, dagda::heads::SpaceId, Read, const dannan::contract::TimeSource&, std::chrono::milliseconds,
                                                        DirectoryWatch::After, DirectoryWatch::Retry, boost::asio::any_io_executor, Trouble, Ready) {
  auto held = std::make_shared<Held>();
  {
    dannan::contract::Lock lock(held->mutex);
    held->values = std::make_shared<const directory::ClusterValues>();
  }
  return std::make_shared<ClusterSettings>(std::move(held), nullptr);
}

ClusterSettings::Values ClusterSettings::current() const {
  dannan::contract::Lock lock(_held->mutex);
  return _held->values;
}

void ClusterSettings::stop() {}

bool ClusterSettings::stop_waits() const { return false; }

}  // namespace ilmarinen::node
