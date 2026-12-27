//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// This node's own figures, for an operator about to upgrade or restore it: how
// much history each space keeps and who holds its head, the claims still owed,
// and how many requests are in flight against the server's limit. Dagda's
// repair figures are not among them: repair works from what a provider or a
// register names, and nothing names a pack piece or an LFS one, so a repair
// figure would say nothing of them.
//
// How full its stores are is read here too, for the warnings before a limit.
//
// The store's are those Dagda publishes on Dannan's status surface each
// NodeOptions::status_interval, so they are as of its last publish. A figure
// not published, or of another type than Dagda gives it, is absent, never
// zero: a zero here is a zero Dagda counted.
//
// Pure: waits on nothing; thread-safe.

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "dannan/status/surface.h"
#include "ilmarinen/node/fill_watch.h"

namespace ilmarinen::node {

using Figure = std::optional<uint64_t>;

// A space by both its names.
struct PublishedSpace {
  // What an operator calls it, as NamedSpace's.
  std::string name;
  // What Dagda publishes it under.
  std::string published_as;
};

struct SpaceFigures {
  std::string name;
  Figure history_records;
  Figure history_file_bytes;
  Figure history_resident_payload_bytes;
  Figure head_holders;
  Figure head_holders_present;
  Figure heads_set_aside;
  Figure claims_owed_commits;
  Figure claims_owed_bytes;
  Figure claims_owed_dropped;
};

struct Figures {
  // The HTTP server's exchanges in flight, and the most it takes.
  Figure requests_in_flight;
  Figure requests_limit;
  Figure history_truncations;
  // In the order given.
  std::vector<SpaceFigures> spaces;
};

// The store's figures in `published`; the requests' are left absent.
Figures store_figures(const dannan::status::Surface::Snapshot& published, const std::vector<PublishedSpace>& spaces);

// How full this node's stores are.
StoresFill stores_fill(const dannan::status::Surface::Snapshot& published);

}  // namespace ilmarinen::node
