//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// The REST API's bodies (design, section 7): what a request asks for, read
// from its JSON, and the directory's records as the API shows them.
//
// A request body is untrusted input. It is one JSON object of at most
// body_max bytes, read by Dannan's parser (Boost.JSON: UTF-8 checked, depth
// bounded); every member is known, of its type and within the directory's
// bounds, and anything else is refused with what was wrong, never guessed at.
// A refusal names the member, never echoes its value.
//
// Ids are the directory's, 32 lower-case hex digits. Times are RFC 3339 in
// UTC to the second ("2026-12-02T10:00:00Z"), read in that one spelling only.
//
// Pure: waits on nothing; thread-safe.

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "dannan/json/json.h"
#include "ilmarinen/api/times.h"
#include "ilmarinen/directory/cluster_settings.h"
#include "ilmarinen/directory/records.h"
#include "ilmarinen/node/figures.h"
#include "ilmarinen/node/peer_check.h"
#include "ilmarinen/repo/control_claims.h"
#include "ilmarinen/repo/copy_census.h"
#include "ilmarinen/repo/maintenance_schedule.h"
#include "ilmarinen/repo/readme.h"
#include "ilmarinen/repo/refill.h"

namespace ilmarinen::api {

namespace json = dannan::json;

// The most bytes a request body may hold.
inline constexpr uint64_t body_max = 64 * 1024;

// Why a request was refused: an error's code and message, as the API sends
// them ({"error": {"code", "message"}}).
struct Problem {
  std::string code;
  std::string message;
  bool operator==(const Problem&) const = default;
};

// The codes.
inline constexpr std::string_view code_malformed = "malformed";              // 400: not one JSON object
inline constexpr std::string_view code_invalid = "invalid";                  // 422: a member is wrong
inline constexpr std::string_view code_unauthenticated = "unauthenticated";  // 401
inline constexpr std::string_view code_forbidden = "forbidden";              // 403
inline constexpr std::string_view code_not_found = "not_found";              // 404
// Its message where the repository and the ref are there and hold no README:
// `ilm` tells by it that one is missing from every other 404.
inline constexpr std::string_view no_readme = "README not found";
inline constexpr std::string_view code_conflict = "conflict";                   // 409: a name is taken
inline constexpr std::string_view code_unsupported = "unsupported_media_type";  // 415
inline constexpr std::string_view code_damaged = "damaged";                     // 500: stored objects are not what they should be
inline constexpr std::string_view code_timeout = "request_timeout";             // 408: the body did not arrive in time
inline constexpr std::string_view code_unavailable = "unavailable";             // 503

// POST /api/v1/users.
struct NewUser {
  std::string name;
  std::string full_name;
  std::string email;
  bool admin = false;
  bool operator==(const NewUser&) const = default;
};

// PATCH /api/v1/users/{id}: what it names is replaced, the rest kept.
struct UserChange {
  std::optional<std::string> name;
  std::optional<std::string> full_name;
  std::optional<std::string> email;
  std::optional<bool> admin;
  std::optional<directory::UserState> state;
  bool operator==(const UserChange&) const = default;
};

// POST /api/v1/users/{id}/tokens.
struct NewToken {
  std::string name;
  std::vector<std::string> scopes;
  // Wall-clock nanoseconds since the Unix epoch; none: it never expires.
  std::optional<int64_t> expires_ns;
  bool operator==(const NewToken&) const = default;
};

// POST /api/v1/repos.
struct NewRepo {
  // The owner's name, a user's or an organisation's.
  std::string owner;
  std::string name;
  directory::Visibility visibility = directory::Visibility::private_;
  std::string description;
  std::string default_branch = "main";
  git::ObjectFormat format = git::ObjectFormat::sha1;
  bool operator==(const NewRepo&) const = default;
};

// PATCH /api/v1/repos/{id}: what it names is replaced, the rest kept.
struct RepoChange {
  std::optional<std::string> name;
  std::optional<directory::Visibility> visibility;
  std::optional<std::string> description;
  std::optional<std::string> default_branch;
  bool operator==(const RepoChange&) const = default;
};

template <class T>
using Read = std::variant<T, Problem>;

// The bodies: `name` (required), `full_name`, `email`, `admin`.
Read<NewUser> read_new_user(std::string_view body);
// `name`, `full_name`, `email` and `admin`, each as read_new_user takes it,
// and `state` ("active" or "suspended"), none required.
Read<UserChange> read_user_change(std::string_view body);
// `name` (required), `scopes` (required, at least one, each known and once),
// `expires_at` (a time, or null).
Read<NewToken> read_new_token(std::string_view body);
// `owner` and `name` (required), `visibility` ("private" or "public"),
// `description`, `default_branch`, `object_format` ("sha1" or "sha256").
Read<NewRepo> read_new_repo(std::string_view body);
// `name`, `visibility`, `description` and `default_branch`, each as
// read_new_repo takes it, none required.
Read<RepoChange> read_repo_change(std::string_view body);

// A user as the API shows it; `holds_name` false shows it needs a rename.
json::value user_json(const directory::User& user, bool holds_name);
// A token as the API shows it, never its secret.
json::value token_json(const directory::Token& token);
// PUT /api/v1/settings/{name}: `value` (required), of `spec`'s form and
// inside its bounds; a refusal names the bounds, never the value.
Read<directory::SettingValue> read_setting_value(const directory::SettingSpec& spec, std::string_view body);
// A cluster setting: {"name", "value", "default", "set", "bounds"}; unset,
// its value is its default, which for a text with none is null.
json::value setting_json(const directory::SettingSpec& spec, const std::optional<directory::SettingValue>& set);
// Every cluster setting, in the order directory/cluster_settings.h gives
// them: {"settings": [setting_json]}.
json::value settings_json(const std::map<std::string, directory::SettingValue>& set);

// A repository, under its owner's name; with a public URL, its clone URL.
json::value repo_json(const directory::Repo& repo, std::string_view owner_name, const std::optional<std::string>& public_url);
// A repository's README with the members GitHub gives it: {"type": "file",
// "name", "path", "sha", "size", "encoding", "content"}. Its content is in
// base64; left out, `encoding` is "none" and `content` empty.
json::value readme_json(const repo::Readme& readme, const std::optional<std::vector<uint8_t>>& content);
// A finished copy census of a repository: {"repository", "complete",
// "short", "objects": [{"id", "kind", "wanted", "held", "holders",
// "unanswered", "absent", "owed"}], "uncounted": [{"id", "kind"}], "unknown":
// [{"id", "kind"}], "next", "head": {"generation", "hash"}}, one page; `short`
// counts objects held by fewer nodes than the store keeps; `uncounted` are
// the CONTROL objects Dagda does not count; `unknown` the counts asked and
// not answered in time; `next` the following page's cursor, null at the end.
json::value copies_json(const directory::RepoId& repo, const repo::Census& census);

// Objects this node still owes copies of: its DATA debts and its CONTROL debts.
struct OwedCopies {
  size_t data = 0;
  size_t control = 0;
};
// This node's check against its peers: {"node", "caught_up", "expected",
// "owed": {"data", "control"}, "spaces": [{"name", "caught_up", "compared",
// "head": {"generation", "hash"}, "behind": [{"node", "generation", "hash"}],
// "unheard", "why"}], "figures": {"requests": {"in_flight", "limit"},
// "history_truncations",
// "spaces": [{"name", "history_records", "history_file_bytes",
// "history_resident_payload_bytes", "head_holders", "head_holders_present",
// "heads_set_aside", "claims_owed_commits", "claims_owed_bytes",
// "claims_owed_dropped"}]}, "maintenance": {"retrying", "parked":
// [{"repository", "why"}]}}. A space's `caught_up` is the check's own answer
// (node/peer_check.h), stricter than the store's. A figure that is absent
// (node/figures.h) is null.
json::value peers_json(const dannan::identity::NodeId& node, const node::PeerReport& report, const OwedCopies& owed, const node::Figures& figures,
                       const repo::MaintenanceStanding& maintenance);

struct SpaceClaims {
  std::string name;
  repo::ClaimReport report;
};
// The most ids of unclaimed objects one space lists.
inline constexpr size_t unclaimed_listed_max = 100;
// The CONTROL claims this node holds: {"node", "complete", "named",
// "unclaimed", "spaces": [{"name", "finished", "named", "unclaimed",
// "unclaimed_ids", "head", "why"}]}; `complete`: every space finished with
// nothing unclaimed.
json::value claims_json(const dannan::identity::NodeId& node, const std::vector<SpaceClaims>& spaces);

struct SpaceRefill {
  std::string name;
  repo::RefillReport report;
};
// This node's stores filled again: {"node", "complete", "named", "held",
// "fetched", "missing", "unvisited", "unlisted", "spaces": [{"name",
// "finished", the same six counts, "missing_objects": [{"id", "store"}],
// "unlisted_packs", "head", "why"}]}. Every missing object and unlisted pack
// is listed, however many; `complete`: every space whole (repo/refill.h).
json::value refill_json(const dannan::identity::NodeId& node, const std::vector<SpaceRefill>& spaces);
// The `expect` of a peer check's query: how many peers to compare with, 1 to
// 1000 in decimal digits.
Read<size_t> read_expected_peers(const std::multimap<std::string, std::string>& query);

// The `ref` a README is asked for at; none when it is not given.
Read<std::optional<std::string>> read_ref(const std::multimap<std::string, std::string>& query);

// The `name` a list of users is asked for; none when it is not given.
Read<std::optional<std::string>> read_name(const std::multimap<std::string, std::string>& query);

// A list's page as its query asks for it: `per_page`, page_default unless
// given and never more than page_max, and `after`, the cursor of the page
// before. What a cursor says is the list's own.
inline constexpr size_t page_default = 30;
inline constexpr size_t page_max = 100;
struct PageAsked {
  size_t per_page = page_default;
  std::optional<std::string> after;
  bool operator==(const PageAsked&) const = default;
};
Read<PageAsked> read_page(const std::multimap<std::string, std::string>& query);
// The `after` a paged answer is asked from, as read_page reads it; none when
// it is not given.
Read<std::optional<std::string>> read_after(const std::multimap<std::string, std::string>& query);
// The Link field (RFC 8288) to the page after `after` of the list at `path`,
// absolute with a public URL. `path` and `after` are sent as they are: names
// the directory holds and ids, which need no encoding.
std::string next_link(const std::optional<std::string>& public_url, std::string_view path, size_t per_page, std::string_view after);
// The same for an answer whose pages are bounded by the server, not asked
// for: the Link names only `after`.
std::string after_link(const std::optional<std::string>& public_url, std::string_view path, std::string_view after);

// {"error": {"code", "message"}}.
json::value error_json(const Problem& problem);

}  // namespace ilmarinen::api
