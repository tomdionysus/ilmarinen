//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// upload-pack's `ls-refs` command over one repository (gitprotocol-v2,
// "ls-refs"): what the repository advertises (advertisement.h), each
// annotated tag peeled when the client asks, through its chain of tags to
// the object it names, read from the stored packs. The caller reads the meta
// and refs at one view of the shard space. Sans-IO as the fetch command is:
// `requests()` names byte ranges of stored packs, `supply()` answers them,
// and the answer goes to the sink once whole. One thread at a time; waits on
// nothing.

#include <memory>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "ilmarinen/git/pack_index.h"
#include "ilmarinen/protocol/response.h"
#include "ilmarinen/protocol/v2.h"
#include "ilmarinen/repo/fetch_command.h"
#include "ilmarinen/repo/locator.h"
#include "ilmarinen/repo/object_reader.h"
#include "ilmarinen/repo/records.h"

namespace ilmarinen::repo {

class LsRefsCommand {
 public:
  // `locator` and `packs` outlive this. Throws StoredPackError as the object
  // reader does.
  LsRefsCommand(git::ObjectFormat format, protocol::LsRefsArguments arguments, const Meta& meta, const std::vector<std::pair<std::string, RefSlot>>& refs,
                const Locator& locator, std::vector<git::IndexedPack> packs, ResponseSink sink, ReaderLimits limits = {});
  // Protocol v0's advertisement in place of ls-refs' answer, every annotated
  // tag peeled (protocol::encode_v0_advertisement).
  LsRefsCommand(git::ObjectFormat format, protocol::V0Capabilities capabilities, bool version_1, const Meta& meta,
                const std::vector<std::pair<std::string, RefSlot>>& refs, const Locator& locator, std::vector<git::IndexedPack> packs, ResponseSink sink,
                ReaderLimits limits = {});
  ~LsRefsCommand();
  LsRefsCommand(const LsRefsCommand&) = delete;
  LsRefsCommand& operator=(const LsRefsCommand&) = delete;

  std::vector<Range> requests();
  void supply(const Range& range, std::span<const uint8_t> bytes);
  bool finished() const noexcept;

 private:
  void start(const Meta& meta, const std::vector<std::pair<std::string, RefSlot>>& refs, bool peel);

  struct State;
  std::unique_ptr<State> _state;
};

}  // namespace ilmarinen::repo
