//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/http/exchange_writer.h"

#include <optional>
#include <utility>

namespace ilmarinen::http {

ExchangeWriter::ExchangeWriter(std::shared_ptr<dannan::http::Exchange> exchange, dannan::http::Status status, dannan::http::Headers headers)
    : _status(status), _headers(std::move(headers)), _exchange(std::move(exchange)) {}

void ExchangeWriter::begin(std::function<void(bool ok)> done) { _exchange->begin(_status, std::move(_headers), std::nullopt, std::move(done)); }

void ExchangeWriter::write(std::string bytes, std::function<void(bool ok)> done) { _exchange->write(std::move(bytes), std::move(done)); }

void ExchangeWriter::end() {
  _exchange->end();
  _exchange.reset();
}

void ExchangeWriter::abort() { _exchange.reset(); }

}  // namespace ilmarinen::http
