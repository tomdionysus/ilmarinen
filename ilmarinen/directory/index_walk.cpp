//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/directory/index_walk.h"

#include <algorithm>
#include <boost/asio/post.hpp>
#include <stdexcept>
#include <utility>

namespace ilmarinen::directory {

IndexWalk::IndexWalk(Page page, After after, boost::asio::any_io_executor executor, dannan::status::ScopedLogger log, IndexWalkOptions options)
    : _page(std::move(page)), _later(std::move(after)), _strand(std::move(executor)), _log(std::move(log)), _options(options) {
  if (_options.first <= std::chrono::milliseconds::zero()) throw std::invalid_argument("index walk: the first wait must be positive");
  if (_options.most < _options.first) throw std::invalid_argument("index walk: the longest wait must be no shorter than the first");
}

void IndexWalk::start() {
  boost::asio::post(_strand, [self = shared_from_this()] { self->_barrier.run([&] { self->step(); }); });
}

void IndexWalk::step() {
  _page(_what, _after, _strand, [self = shared_from_this()](Indexed page) { self->_barrier.run([&] { self->stepped(std::move(page)); }); });
}

void IndexWalk::stepped(Indexed page) {
  // One that stopped short with no way on is a page that failed.
  if (page.finished && !page.complete && (!page.next || (_after && *page.next <= *_after))) {
    page.finished = false;
    page.why = "a page stopped with no way on";
  }
  if (!page.finished) {
    _pause = _pause.count() == 0 ? _options.first : std::min(_pause * 2, _options.most);
    _log.warn("the index of owners' keys, tokens and repositories is not whole yet: " + page.why + "; trying again in " + std::to_string(_pause.count()) +
              " ms");
    return _later(_pause, [weak = weak_from_this()] {
      if (const auto held = weak.lock()) held->_barrier.run([&] { held->start(); });
    });
  }
  _pause = std::chrono::milliseconds(0);
  _written += page.written;
  if (!page.complete) {
    _after = std::move(page.next);
  } else if (_what != Owned::repo) {
    _what = _what == Owned::ssh_key ? Owned::token : Owned::repo;
    _after.reset();
  } else {
    _log.info("owners' keys, tokens and repositories are indexed; " + std::to_string(_written) + " had no entry");
    _done = true;
    return;
  }
  step();
}

}  // namespace ilmarinen::directory
