//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/node/await_opening.h"

#include <utility>

namespace ilmarinen::node {

AwaitOpening::AwaitOpening(Ask ask, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, std::function<void()> opened, Why waiting,
                           Why refused)
    : _ask(std::move(ask)),
      _deadline(deadline),
      _executor(std::move(executor)),
      _opened(std::move(opened)),
      _waiting(std::move(waiting)),
      _refused(std::move(refused)) {}

void AwaitOpening::changed() {
  _barrier.run([&] {
    {
      dannan::contract::Lock lock(_mutex);
      if (_over) return;
      if (_asking) {
        _again = true;
        return;
      }
      _asking = true;
      _repeat = false;
    }
    ask();
  });
}

void AwaitOpening::stop() {
  _barrier.close();
  _barrier.wait();
}

void AwaitOpening::ask() {
  _ask(_deadline, _executor, [self = shared_from_this()](OpenAnswer answer) { self->_barrier.run([&] { self->answered(std::move(answer)); }); });
}

void AwaitOpening::answered(OpenAnswer answer) {
  using Outcome = OpenAnswer::Outcome;
  const bool over = answer.outcome == Outcome::opened || answer.outcome == Outcome::refused;
  bool next = false;
  {
    dannan::contract::Lock lock(_mutex);
    const bool changed = std::exchange(_again, false);
    const bool repeat = answer.outcome == Outcome::unsettled && !_repeat;
    _over = over;
    next = !over && (changed || repeat);
    // A change told meanwhile makes the next ask a new one, not the repeat.
    _repeat = next && !changed;
    _asking = next;
  }
  if (answer.outcome == Outcome::opened) return _opened();
  if (answer.outcome == Outcome::refused) return _refused(std::move(answer.why));
  _waiting(std::move(answer.why));
  if (next) ask();
}

}  // namespace ilmarinen::node
