//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/http/body.h"

#include <boost/asio/post.hpp>
#include <span>
#include <stdexcept>
#include <utility>

namespace ilmarinen::http {

namespace {

BodyPiece failure(std::string why, bool too_large = false) {
  BodyPiece out;
  out.too_large = too_large;
  out.why = std::move(why);
  return out;
}

}  // namespace

BodyReader::BodyReader(std::shared_ptr<dannan::http::Exchange> exchange, bool gzip, uint64_t limit, size_t piece, boost::asio::any_io_executor executor)
    : _exchange(std::move(exchange)), _gzip(gzip), _limit(limit), _piece(piece), _executor(std::move(executor)) {
  if (_gzip) _inflater.emplace(dannan::encoding::Inflater::Limits{_limit}, dannan::encoding::Framing::gzip);
}

void BodyReader::complete(std::function<void(BodyPiece)> done, BodyPiece piece) {
  boost::asio::post(_executor, [done = std::move(done), piece = std::move(piece)]() mutable { done(std::move(piece)); });
}

void BodyReader::next(std::function<void(BodyPiece)> done) {
  if (!_gzip) {
    _exchange->read_body(_piece, [self = shared_from_this(), done = std::move(done)](std::optional<std::string> piece, std::string why) mutable {
      if (!piece) return self->complete(std::move(done), failure(std::move(why)));
      self->_total += piece->size();
      if (self->_total > self->_limit) return self->complete(std::move(done), failure("the body is past its limit", true));
      BodyPiece out;
      out.bytes.emplace(piece->begin(), piece->end());
      self->complete(std::move(done), std::move(out));
    });
    return;
  }
  step(std::move(done));
}

// Inflates what is held; reads more only when that gives nothing.
void BodyReader::step(std::function<void(BodyPiece)> done) {
  auto& inflater = *_inflater;
  if (inflater.finished()) {
    if (_at < _input.size()) return complete(std::move(done), failure("data after the gzip stream"));
    if (_ended) return complete(std::move(done), BodyPiece{std::vector<uint8_t>{}, false, {}});
    // The stream has ended: the body must end with it.
    _exchange->read_body(_piece, [self = shared_from_this(), done = std::move(done)](std::optional<std::string> piece, std::string why) mutable {
      if (!piece) return self->complete(std::move(done), failure(std::move(why)));
      if (!piece->empty()) return self->complete(std::move(done), failure("data after the gzip stream"));
      self->_ended = true;
      self->complete(std::move(done), BodyPiece{std::vector<uint8_t>{}, false, {}});
    });
    return;
  }
  if (_at < _input.size()) {
    std::vector<uint8_t> out(_piece);
    dannan::encoding::Inflater::Step inflated;
    try {
      inflated = inflater.inflate(std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(_input.data()) + _at, _input.size() - _at), out);
    } catch (const std::runtime_error& error) {
      const bool too_large = inflater.total_out() >= _limit;
      return complete(std::move(done),
                      failure(too_large ? "the inflated body is past its limit" : std::string("the gzip body is corrupt: ") + error.what(), too_large));
    }
    _at += inflated.consumed;
    if (_at == _input.size()) {
      _input.clear();
      _at = 0;
    }
    if (inflated.produced > 0) {
      out.resize(inflated.produced);
      return complete(std::move(done), BodyPiece{std::move(out), false, {}});
    }
    if (inflated.finished || inflated.consumed > 0) return step(std::move(done));
  }
  if (_ended) return complete(std::move(done), failure("the body ended inside its gzip stream"));
  _exchange->read_body(_piece, [self = shared_from_this(), done = std::move(done)](std::optional<std::string> piece, std::string why) mutable {
    if (!piece) return self->complete(std::move(done), failure(std::move(why)));
    if (piece->empty()) {
      self->_ended = true;
    } else {
      self->_input.append(*piece);
    }
    self->step(std::move(done));
  });
}

}  // namespace ilmarinen::http
