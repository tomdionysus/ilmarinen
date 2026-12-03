//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/repo/pack_sender.h"

#include <iterator>
#include <map>
#include <optional>
#include <set>
#include <stdexcept>
#include <utility>

#include "ilmarinen/git/commit.h"
#include "ilmarinen/protocol/pkt_line.h"
#include "ilmarinen/protocol/response.h"

namespace ilmarinen::repo {

struct PackSender::State {
  git::ObjectFormat format;
  const Walk* walk;
  ObjectReader* reader;
  const Locator* locator;
  std::vector<git::IndexedPack> packs;
  std::function<void(std::string_view)> sink;
  PackSenderOptions options;

  std::vector<Listed> listed;
  std::set<git::ObjectId> sent;
  // include-tag: each chain being followed (the tags met so far, the last the
  // one to read), and every tag read with what it names (nothing when it
  // would not parse).
  std::vector<std::vector<git::ObjectId>> chains;
  std::map<git::ObjectId, std::optional<git::ObjectId>> read_tags;
  std::set<git::ObjectId> wanted_tags;

  std::unique_ptr<FetchPack> pack;
  std::vector<uint8_t> buffer;
  bool done = false;

  bool is_tag(const git::ObjectId& id) const {
    const auto found = locator->find(id);
    return found && found->type == git::ObjectType::tag;
  }

  // Each chain followed through the tags read; true once every chain is
  // settled, its tags added to the list when it ends at an object sent.
  bool follow_chains() {
    for (auto& [id, looked] : reader->take()) {
      std::optional<git::ObjectId> target;
      if (looked && looked->type == git::ObjectType::tag) {
        try {
          target = git::parse_tag(format, looked->content).object;
        } catch (const git::MalformedObject&) {
        }
      }
      read_tags[id] = target;
    }
    bool owed = false;
    for (auto it = chains.begin(); it != chains.end();) {
      auto& chain = *it;
      bool settled = false;
      for (;;) {
        const auto read = read_tags.find(chain.back());
        if (read == read_tags.end()) {
          if (wanted_tags.insert(chain.back()).second) reader->want(chain.back(), false);
          owed = true;
          break;
        }
        if (!read->second || chain.size() > options.max_chain) {
          settled = true;
          break;
        }
        if (is_tag(*read->second) && !sent.count(*read->second)) {
          chain.push_back(*read->second);
          continue;
        }
        if (sent.count(*read->second)) {
          for (const auto& tag : chain)
            if (sent.insert(tag).second) listed.push_back({tag, git::ObjectType::tag});
        }
        settled = true;
        break;
      }
      it = settled ? chains.erase(it) : std::next(it);
    }
    return !owed && chains.empty();
  }

  void start_pack() {
    FetchPackOptions pack_options = options.pack;
    if (options.thin) {
      const Walk* walked = walk;
      pack_options.client_has = [walked](const git::ObjectId& id) { return walked->client_has(id); };
    }
    pack = std::make_unique<FetchPack>(format, std::move(listed), *locator, packs, [this](std::span<const uint8_t> bytes) { emit(bytes); }, pack_options);
    count();
    finish_if_done();
  }

  void count() {
    if (options.progress) options.progress->counting(pack->written(), pack->total());
  }

  // The pack's bytes, on side-band 1 in full packets as they fill, or raw.
  void emit(std::span<const uint8_t> bytes) {
    if (!options.sideband) {
      sink(std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size()));
      return;
    }
    buffer.insert(buffer.end(), bytes.begin(), bytes.end());
    while (buffer.size() >= protocol::max_sideband_payload) {
      sink(protocol::encode_sideband(protocol::Band::data, std::span<const uint8_t>(buffer).first(protocol::max_sideband_payload)));
      buffer.erase(buffer.begin(), buffer.begin() + static_cast<ptrdiff_t>(protocol::max_sideband_payload));
    }
  }

  void finish_if_done() {
    if (done || !pack || !pack->finished()) return;
    if (options.sideband) {
      if (!buffer.empty()) sink(protocol::encode_sideband(protocol::Band::data, buffer));
      buffer.clear();
      if (options.progress) {
        count();
        const uint64_t reused_deltas = pack->reused_deltas();
        options.progress->total(pack->total(), reused_deltas, pack->total() - pack->rebuilt(), reused_deltas);
      }
      sink(protocol::encode_flush());
    }
    done = true;
  }
};

PackSender::PackSender(git::ObjectFormat format, const Walk& walk, ObjectReader& reader, const Locator& locator, std::vector<git::IndexedPack> packs,
                       std::function<void(std::string_view)> sink, PackSenderOptions options)
    : _state(std::make_unique<State>()) {
  State& s = *_state;
  s.format = format;
  s.walk = &walk;
  s.reader = &reader;
  s.locator = &locator;
  s.packs = std::move(packs);
  s.sink = std::move(sink);
  s.options = std::move(options);
  s.listed = walk.listed();
  if (s.options.include_tag) {
    for (const auto& item : s.listed) s.sent.insert(item.id);
    std::set<git::ObjectId> seen;
    for (const auto& id : s.options.tag_refs)
      if (!s.sent.count(id) && s.is_tag(id) && seen.insert(id).second) s.chains.push_back({id});
  }
  if (s.follow_chains()) s.start_pack();
}

PackSender::~PackSender() = default;

std::vector<Range> PackSender::requests() {
  State& s = *_state;
  if (s.pack) return s.pack->requests();
  return s.reader->requests();
}

void PackSender::supply(const Range& range, std::span<const uint8_t> bytes) {
  State& s = *_state;
  if (s.pack) {
    s.pack->supply(range, bytes);
    s.count();
    s.finish_if_done();
    return;
  }
  s.reader->supply(range, bytes);
  if (s.follow_chains()) s.start_pack();
}

bool PackSender::finished() const noexcept { return _state->done; }

}  // namespace ilmarinen::repo
