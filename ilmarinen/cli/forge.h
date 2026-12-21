//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

#include <chrono>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "dannan/http/client.h"
#include "ilmarinen/cli/configuration.h"
#include "ilmarinen/cli/ports.h"

namespace ilmarinen::cli {

// The forge's REST API as a command asks it: the host chosen, the URL made,
// the host's token added. A token goes only to the host it is for, over
// HTTPS; plain HTTP is for a full URL on this machine alone. Waits on the
// network. Not thread-safe.
class Forge {
 public:
  // Both must outlive it. `agent` names the program: "ilm/0.1.2".
  Forge(Requester& requester, Configuration& configuration, std::string agent);

  struct Ask {
    std::string host;
    dannan::http::Verb method = dannan::http::Verb::get;
    // Under /api/v1, with or without its first slash, or a full URL.
    std::string path;
    // Sent as they are; one given here takes the place of one of Forge's own.
    dannan::http::Headers headers;
    std::string body;
    std::chrono::milliseconds deadline = std::chrono::minutes(10);
  };

  // The host a command is for: the one named, else the default one. Throws
  // SignInNeeded when there is none, and std::runtime_error when there are
  // several to choose from.
  std::string host(const std::optional<std::string>& named);

  // What will be sent: the URL whole, the fields and token in place.
  dannan::http::ClientRequest request(const Ask& ask);

  // Any answer, whatever its status. Throws std::runtime_error when there is
  // none.
  dannan::http::ClientResponse send(dannan::http::ClientRequest request, std::chrono::milliseconds deadline);
  dannan::http::ClientResponse ask(const Ask& ask) { return send(request(ask), ask.deadline); }

  // An answer below 300; any other is thrown as HttpFailure.
  dannan::http::ClientResponse succeed(const Ask& ask);

 private:
  Requester& _requester;
  Configuration& _configuration;
  std::string _agent;
};

// The forge answered that it would not: "HTTP 404: no such user (URL)".
class HttpFailure : public std::runtime_error {
 public:
  explicit HttpFailure(const dannan::http::ClientResponse& answer);
  unsigned status() const noexcept { return _status; }

 private:
  unsigned _status;
};

// Whose token a host is asked with, as its forge says.
struct Owner {
  std::string name;
  std::vector<std::string> scopes;
};

// Of `token`, or of the one the host is signed in to with when there is none.
Owner owner_of(Forge& forge, const std::string& host, const dannan::identity::Secret* token = nullptr);

// The URL of a list's next page, whole; nothing on the last. Throws
// std::runtime_error for one on another host: a forge does not choose who else
// is sent the token it was given.
std::optional<std::string> next_page(const dannan::http::ClientResponse& answer);

// What an error's body says; empty when it says nothing that can be read.
std::string error_message(const dannan::http::ClientResponse& answer);

// A URL's host as hosts.yml names it: with its port unless that is HTTPS's.
std::string host_of(const std::string& url);

}  // namespace ilmarinen::cli
