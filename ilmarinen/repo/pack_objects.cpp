//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/repo/pack_objects.h"

#include <utility>

namespace ilmarinen::repo {
namespace {

// Dagda's not_found is of the nodes it reached: no proof that none holds it.
ObjectAnswer answer_of(dagda::store::ReadEnd end) {
  switch (end) {
    case dagda::store::ReadEnd::served:
      return ObjectAnswer::found;
    case dagda::store::ReadEnd::not_found:
    case dagda::store::ReadEnd::unavailable:
      return ObjectAnswer::unreachable;
    case dagda::store::ReadEnd::cancelled:
    case dagda::store::ReadEnd::timed_out:
      return ObjectAnswer::unfinished;
  }
  return ObjectAnswer::unfinished;
}

const char* end_name(dagda::store::ReadEnd end) {
  switch (end) {
    case dagda::store::ReadEnd::served:
      return "served";
    case dagda::store::ReadEnd::not_found:
      return answer_text(ObjectAnswer::unreachable);
    case dagda::store::ReadEnd::cancelled:
      return "cancelled";
    case dagda::store::ReadEnd::timed_out:
      return "past its deadline";
    case dagda::store::ReadEnd::unavailable:
      return "unavailable";
  }
  return "unknown";
}

}  // namespace

void DagdaPackObjects::write_piece(std::vector<uint8_t> bytes, HeldOn held, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor,
                                   std::function<void(PieceWritten)> done) {
  dagda::store::WriteOptions options;
  options.ack_level = held == HeldOn::spread ? dagda::store::Durability::replicated : dagda::store::Durability::persisted;
  options.frame = dannan::sched::FrameType::foreground;
  _context.objects().write(std::move(bytes), options, deadline, std::move(executor), [done = std::move(done)](dagda::store::WriteEvidence evidence) {
    PieceWritten out;
    out.written = evidence.met && !evidence.cancelled;
    out.id = evidence.id;
    out.sought = evidence.sought;
    out.reached = evidence.acknowledged();
    if (evidence.cancelled) out.why = "cancelled";
    done(std::move(out));
  });
}

void DagdaPackObjects::read_piece(const dagda::store::ObjectId& id, std::chrono::milliseconds deadline, std::shared_ptr<std::atomic_bool> cancelled,
                                  boost::asio::any_io_executor executor, std::function<void(PieceRead)> done) {
  dagda::store::ReadOptions options;
  options.cancelled = std::move(cancelled);
  options.frame = dannan::sched::FrameType::foreground;
  _context.objects().read(id, options, deadline, std::move(executor), [done = std::move(done)](dagda::store::ReadResult result) {
    PieceRead out;
    if (result.end == dagda::store::ReadEnd::served && result.object) {
      out.answer = ObjectAnswer::found;
      out.bytes.assign(result.object->bytes.begin(), result.object->bytes.end());
    } else {
      if (result.end != dagda::store::ReadEnd::served) out.answer = answer_of(result.end);
      out.why = end_name(result.end);
    }
    // Dagda's buffer, and the extent's lease it holds, go now.
    result.object.reset();
    done(std::move(out));
  });
}

IndexPut DagdaPackObjects::put_index(const dagda::store::ObjectId& id, const std::vector<uint8_t>& bytes) {
  auto& control = _context.control();
  if (!control.put(id, bytes)) return {};
  return {true, control.offer({id}).held_by};
}

}  // namespace ilmarinen::repo
