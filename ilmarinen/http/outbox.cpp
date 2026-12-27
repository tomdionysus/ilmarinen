//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/http/outbox.h"

#include <boost/asio/post.hpp>
#include <exception>
#include <optional>
#include <utility>

namespace ilmarinen::http {

Outbox::Outbox(std::shared_ptr<dannan::http::Exchange> exchange, dannan::http::Status status, dannan::http::Headers headers, size_t high_water,
               size_t write_bytes)
    : _status(status), _high_water(high_water), _write_bytes(write_bytes), _headers(std::move(headers)), _holding(std::move(exchange)) {}

void Outbox::append(std::string_view bytes) {
  if (bytes.empty()) return;
  {
    dannan::contract::Lock lock(_mutex);
    if (_failed || _ending) return;
    _pending.emplace_back(bytes);
    _waiting += bytes.size();
    _appended += bytes.size();
  }
  pump();
}

void Outbox::when_room(std::function<void(bool ok)> go) {
  bool ok = true;
  {
    dannan::contract::Lock lock(_mutex);
    if (!_failed && _waiting >= _high_water) {
      _held.push_back(std::move(go));
      return;
    }
    ok = !_failed;
  }
  go(ok);
}

void Outbox::end() {
  {
    dannan::contract::Lock lock(_mutex);
    if (_failed) return;
    _ending = true;
  }
  pump();
}

void Outbox::abort() {
  std::vector<std::function<void(bool)>> held;
  std::shared_ptr<dannan::http::Exchange> dropped;
  {
    dannan::contract::Lock lock(_mutex);
    _failed = true;
    _pending.clear();
    held.swap(_held);
    dropped = std::move(_holding);
  }
  for (auto& go : held) go(false);
}

bool Outbox::failed() const {
  dannan::contract::Lock lock(_mutex);
  return _failed;
}

uint64_t Outbox::appended() const {
  dannan::contract::Lock lock(_mutex);
  return _appended;
}

void Outbox::pump() {
  enum class Act : uint8_t { begin, write, end };
  Act act;
  std::shared_ptr<dannan::http::Exchange> exchange;
  dannan::http::Headers headers;
  std::string piece;
  {
    dannan::contract::Lock lock(_mutex);
    if (_writing || _failed || !_holding) return;
    if (!_began) {
      if (_pending.empty() && !_ending) return;
      _began = true;
      _writing = true;
      act = Act::begin;
      headers = std::move(_headers);
      exchange = _holding;
    } else if (!_pending.empty()) {
      while (!_pending.empty() && piece.size() < _write_bytes) {
        piece += _pending.front();
        _pending.pop_front();
      }
      _in_write = piece.size();
      _writing = true;
      act = Act::write;
      exchange = _holding;
    } else if (_ending && !_ended) {
      _ended = true;
      act = Act::end;
      exchange = std::move(_holding);
    } else {
      return;
    }
  }
  switch (act) {
    case Act::begin:
      exchange->begin(_status, std::move(headers), std::nullopt, [self = shared_from_this()](bool ok) { self->wrote(ok); });
      break;
    case Act::write:
      exchange->write(std::move(piece), [self = shared_from_this()](bool ok) { self->wrote(ok); });
      break;
    case Act::end:
      exchange->end();
      break;
  }
}

void Outbox::wrote(bool ok) {
  std::vector<std::function<void(bool)>> released;
  std::shared_ptr<dannan::http::Exchange> dropped;
  {
    dannan::contract::Lock lock(_mutex);
    _writing = false;
    if (ok) {
      _waiting -= _in_write;
      _in_write = 0;
      if (_waiting < _high_water) released.swap(_held);
    } else {
      _failed = true;
      _pending.clear();
      released.swap(_held);
      dropped = std::move(_holding);
    }
  }
  for (auto& go : released) go(ok);
  pump();
}

repo::RangeSource Outbox::gated(repo::RangeSource source, std::shared_ptr<Outbox> outbox) {
  return [source = std::move(source), outbox = std::move(outbox)](const repo::Range& range, std::chrono::milliseconds deadline,
                                                                  boost::asio::any_io_executor executor, std::function<void(repo::RangeRead)> done) {
    outbox->when_room([source, range, deadline, executor, done = std::move(done)](bool ok) mutable {
      if (!ok) {
        boost::asio::post(executor,
                          [done = std::move(done)] { done(repo::RangeRead{false, repo::ObjectAnswer::unfinished, {}, "the client is no longer reading"}); });
        return;
      }
      try {
        source(range, deadline, executor, done);
      } catch (const std::exception& error) {
        boost::asio::post(executor,
                          [done = std::move(done), why = std::string(error.what())] { done(repo::RangeRead{false, repo::ObjectAnswer::unfinished, {}, why}); });
      }
    });
  };
}

}  // namespace ilmarinen::http
