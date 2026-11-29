//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// ilmarinend: one node of Ilmarinen, a Dannan node that will serve git. Every node is the same;
// there is no node of any other kind. Its main is Dannan's node-program helper: the settings
// (cluster.*, log.*, node.*; `ilmarinend --help` lists them), the node, signals and the drain.
// It serves nothing yet: the git service is built on it step by step (TODO/ACTIVE.md).

#include "dannan/supervise/node_program.h"
#include "ilmarinen/version.h"

int main(int argc, char** argv) {
  dannan::supervise::ProgramSpec spec;
  spec.name = "ilmarinend";
  spec.prefix = "ILMARINEN";
  spec.version = ilmarinen::kVersion;
  spec.default_config = "/etc/ilmarinen/config.yaml";

  return dannan::supervise::run_node_program(argc, argv, spec, [](dannan::supervise::Program& program) {
    auto log = program.logger("ilmarinen.node");
    log.info("node started; no git service is built yet");
  });
}
