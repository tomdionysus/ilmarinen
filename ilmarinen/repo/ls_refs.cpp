//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/repo/ls_refs.h"

#include <functional>
#include <iterator>
#include <map>
#include <set>
#include <string>

#include "ilmarinen/git/commit.h"
#include "ilmarinen/protocol/response.h"
#include "ilmarinen/repo/advertisement.h"

namespace ilmarinen::repo {

struct LsRefsCommand::State {
  State(git::ObjectFormat with_format, const Locator& with_locator, std::vector<git::IndexedPack> packs, ReaderLimits with_limits)
      : format(with_format),
        locator(&with_locator),
        layouts(with_format, std::move(packs)),
        reader(with_format, with_locator, layouts, with_limits),
        limits(with_limits) {}

  git::ObjectFormat format;
  const Locator* locator;
  PackLayouts layouts;
  ObjectReader reader;
  ReaderLimits limits;
  ResponseSink sink;
  // ls-refs' answer, or v0's advertisement, once every entry is peeled.
  std::function<std::string(const std::vector<protocol::LsRefsEntry>&)> encode;
  std::vector<protocol::LsRefsEntry> entries;
  // Per entry being peeled: the tag it has reached, and how many deep.
  std::map<size_t, std::pair<git::ObjectId, uint32_t>> chasing;
  std::set<git::ObjectId> wanted;
  // Every tag read, with what it names (nothing when it would not parse).
  std::map<git::ObjectId, std::optional<git::ObjectId>> read_tags;
  bool done = false;

  bool is_tag(const git::ObjectId& id) const {
    const auto found = locator->find(id);
    return found && found->type == git::ObjectType::tag;
  }

  void want(const git::ObjectId& id) {
    if (wanted.insert(id).second) reader.want(id, false);
  }

  void pump() {
    for (auto& [id, looked] : reader.take()) {
      std::optional<git::ObjectId> target;
      if (looked && looked->type == git::ObjectType::tag) {
        try {
          target = git::parse_tag(format, looked->content).object;
        } catch (const git::MalformedObject&) {
        }
      }
      read_tags[id] = target;
    }
    for (auto it = chasing.begin(); it != chasing.end();) {
      auto& [at, chase] = *it;
      bool settled = false;
      for (;;) {
        const auto read = read_tags.find(chase.first);
        if (read == read_tags.end()) {
          want(chase.first);
          break;
        }
        // A tag that cannot be read is left unpeeled, as git leaves one it cannot parse.
        if (!read->second || chase.second >= limits.max_delta_depth) {
          settled = true;
          break;
        }
        if (is_tag(*read->second)) {
          chase = {*read->second, chase.second + 1};
          continue;
        }
        entries[at].peeled = *read->second;
        settled = true;
        break;
      }
      it = settled ? chasing.erase(it) : std::next(it);
    }
    if (chasing.empty() && !done) {
      sink(encode(entries));
      done = true;
    }
  }
};

LsRefsCommand::LsRefsCommand(git::ObjectFormat format, protocol::LsRefsArguments arguments, const Meta& meta,
                             const std::vector<std::pair<std::string, RefSlot>>& refs, const Locator& locator, std::vector<git::IndexedPack> packs,
                             ResponseSink sink, ReaderLimits limits)
    : _state(std::make_unique<State>(format, locator, std::move(packs), limits)) {
  _state->sink = std::move(sink);
  const bool peel = arguments.peel;
  _state->encode = [arguments = std::move(arguments)](const std::vector<protocol::LsRefsEntry>& entries) {
    return protocol::encode_ls_refs(entries, arguments);
  };
  start(meta, refs, peel);
}

LsRefsCommand::LsRefsCommand(git::ObjectFormat format, protocol::V0Capabilities capabilities, bool version_1, const Meta& meta,
                             const std::vector<std::pair<std::string, RefSlot>>& refs, const Locator& locator, std::vector<git::IndexedPack> packs,
                             ResponseSink sink, ReaderLimits limits)
    : _state(std::make_unique<State>(format, locator, std::move(packs), limits)) {
  _state->sink = std::move(sink);
  _state->encode = [capabilities = std::move(capabilities), version_1](const std::vector<protocol::LsRefsEntry>& entries) {
    return protocol::encode_v0_advertisement(entries, capabilities, version_1);
  };
  start(meta, refs, true);
}

void LsRefsCommand::start(const Meta& meta, const std::vector<std::pair<std::string, RefSlot>>& refs, bool peel) {
  State& s = *_state;
  s.entries = advertised_refs(meta, refs);
  if (peel) {
    for (size_t at = 0; at < s.entries.size(); ++at) {
      const auto& id = s.entries[at].id;
      if (!id || !s.is_tag(*id)) continue;
      s.chasing.emplace(at, std::pair<git::ObjectId, uint32_t>{*id, 1});
    }
  }
  s.pump();
}

LsRefsCommand::~LsRefsCommand() = default;

std::vector<Range> LsRefsCommand::requests() { return _state->reader.requests(); }

void LsRefsCommand::supply(const Range& range, std::span<const uint8_t> bytes) {
  _state->reader.supply(range, bytes);
  _state->pump();
}

bool LsRefsCommand::finished() const noexcept { return _state->done; }

}  // namespace ilmarinen::repo
