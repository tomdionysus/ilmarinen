//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// A request body read in pieces (design, section 6.4: streamed with
// backpressure, never held whole), inflated as it comes when the client sent
// it gzipped (`Content-Encoding: gzip`, as git does for a large upload-pack
// request; Dannan's core decodes no content coding). The route's body limit
// bounds the bytes as sent; `limit` bounds them as inflated, so a small
// gzipped body cannot inflate past what the route takes (discipline 5).
//
// Contract. One next() at a time, the next only once the last completed;
// each completes on `executor` exactly once, never inline: a piece of at most
// `piece` bytes, an empty one at the end, or none and why. `too_large` says
// the inflated body passed `limit`. Gzip data after its stream's end, or a
// body that ends inside the stream, fails.

#include <boost/asio/any_io_executor.hpp>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "dannan/encoding/zlib.h"
#include "dannan/http/server.h"

namespace ilmarinen::http {

struct BodyPiece {
  // None: the read failed, saying why.
  std::optional<std::vector<uint8_t>> bytes;
  bool too_large = false;
  std::string why;
};

class BodyReader : public std::enable_shared_from_this<BodyReader> {
 public:
  BodyReader(std::shared_ptr<dannan::http::Exchange> exchange, bool gzip, uint64_t limit, size_t piece, boost::asio::any_io_executor executor);

  void next(std::function<void(BodyPiece)> done);

 private:
  void step(std::function<void(BodyPiece)> done);
  void complete(std::function<void(BodyPiece)> done, BodyPiece piece);

  const std::shared_ptr<dannan::http::Exchange> _exchange;
  const bool _gzip;
  const uint64_t _limit;
  const size_t _piece;
  const boost::asio::any_io_executor _executor;
  std::optional<dannan::encoding::Inflater> _inflater;
  // Compressed bytes read and not yet inflated, from `_at`.
  std::string _input;
  size_t _at = 0;
  uint64_t _total = 0;
  bool _ended = false;
};

}  // namespace ilmarinen::http
