//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// Smart HTTP's AnswerWriter (repo/outbox.h): a streamed answer written to a
// Dannan exchange. The head is the status and headers given here; abort()
// lets the exchange go unended, which closes the connection, so a client
// reading a raw pack sees it cut short. The outbox calls it one operation at
// a time and lets it go once the answer ends, fails or is aborted.

#include <memory>

#include "dannan/http/server.h"
#include "ilmarinen/repo/outbox.h"

namespace ilmarinen::http {

class ExchangeWriter : public repo::AnswerWriter {
 public:
  ExchangeWriter(std::shared_ptr<dannan::http::Exchange> exchange, dannan::http::Status status, dannan::http::Headers headers);

  void begin(std::function<void(bool ok)> done) override;
  void write(std::string bytes, std::function<void(bool ok)> done) override;
  void end() override;
  void abort() override;

 private:
  const dannan::http::Status _status;
  dannan::http::Headers _headers;
  std::shared_ptr<dannan::http::Exchange> _exchange;
};

}  // namespace ilmarinen::http
