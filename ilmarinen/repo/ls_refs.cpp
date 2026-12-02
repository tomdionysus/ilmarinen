//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/repo/ls_refs.h"

#include <iterator>
#include <map>
#include <set>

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
  protocol::LsRefsArguments arguments;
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
      sink(protocol::encode_ls_refs(entries, arguments));
      done = true;
    }
  }
};

LsRefsCommand::LsRefsCommand(git::ObjectFormat format, protocol::LsRefsArguments arguments, const Meta& meta,
                             const std::vector<std::pair<std::string, RefSlot>>& refs, const Locator& locator, std::vector<git::IndexedPack> packs,
                             ResponseSink sink, ReaderLimits limits)
    : _state(std::make_unique<State>(format, locator, std::move(packs), limits)) {
  State& s = *_state;
  s.sink = std::move(sink);
  s.arguments = std::move(arguments);
  s.entries = advertised_refs(meta, refs);
  if (s.arguments.peel) {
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
