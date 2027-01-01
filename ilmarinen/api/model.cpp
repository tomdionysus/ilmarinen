//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/api/model.h"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cstdio>
#include <functional>
#include <limits>
#include <map>
#include <system_error>
#include <utility>

#include "dannan/encoding/base.h"
#include "dannan/identity/random_id.h"
#include "ilmarinen/auth/token.h"

namespace ilmarinen::api {

namespace {

constexpr size_t token_name_max = directory::title_max;

Problem malformed(std::string message) { return {std::string(code_malformed), std::move(message)}; }
Problem invalid(std::string message) { return {std::string(code_invalid), std::move(message)}; }

// The body as one JSON object, or why not.
std::variant<json::object, Problem> object_of(std::string_view body) {
  if (body.size() > body_max) return malformed("the body is past " + std::to_string(body_max) + " bytes");
  std::string why;
  auto value = json::parse(body, &why);
  if (!value) return malformed("the body is not JSON: " + why);
  if (!value->is_object()) return malformed("the body is not a JSON object");
  return std::move(value->as_object());
}

// Text with no control characters.
bool printable(std::string_view text) {
  return std::none_of(text.begin(), text.end(), [](char c) { return static_cast<unsigned char>(c) < 0x20 || c == 0x7f; });
}

// Reads an object's members, each by its reader; a member with no reader, or
// one its reader refuses, is the problem.
class Members {
 public:
  explicit Members(const json::object& object) : _object(object) {}

  // A string member of at most `most` bytes, printable; `required` refuses
  // its absence, and `empty` allows "".
  void text(const char* name, size_t most, bool required, bool empty, std::string& out) {
    _known.push_back(name);
    if (_problem) return;
    const auto* value = _object.if_contains(name);
    if (!value) {
      if (required) _problem = invalid(std::string(name) + " is required");
      return;
    }
    if (!value->is_string()) return refuse(name, "a string");
    const auto& held = value->as_string();
    const std::string_view text(held.data(), held.size());
    if (text.size() > most) return refuse(name, "at most " + std::to_string(most) + " bytes");
    if (text.empty() && !empty) return refuse(name, "not empty");
    if (!printable(text)) return refuse(name, "free of control characters");
    out.assign(text);
  }

  void flag(const char* name, bool& out) {
    _known.push_back(name);
    if (_problem) return;
    const auto* value = _object.if_contains(name);
    if (!value) return;
    if (!value->is_bool()) return refuse(name, "true or false");
    out = value->as_bool();
  }

  // One of `choices`, by its spelling.
  template <class T>
  void choice(const char* name, const std::map<std::string, T>& choices, T& out) {
    _known.push_back(name);
    if (_problem) return;
    const auto* value = _object.if_contains(name);
    if (!value) return;
    std::string spellings;
    for (const auto& [spelling, _] : choices) spellings += (spellings.empty() ? "" : " or ") + ("\"" + spelling + "\"");
    if (!value->is_string()) return refuse(name, spellings);
    const auto& held = value->as_string();
    const auto it = choices.find(std::string(held.data(), held.size()));
    if (it == choices.end()) return refuse(name, spellings);
    out = it->second;
  }

  // An array of strings, each read by `each`, at most `most` of them.
  void strings(const char* name, size_t most, bool required, const std::function<bool(std::string_view)>& each, const std::string& what,
               std::vector<std::string>& out) {
    _known.push_back(name);
    if (_problem) return;
    const auto* value = _object.if_contains(name);
    if (!value) {
      if (required) _problem = invalid(std::string(name) + " is required");
      return;
    }
    if (!value->is_array()) return refuse(name, "an array of " + what);
    const auto& items = value->as_array();
    if (items.size() > most) return refuse(name, "at most " + std::to_string(most) + " items");
    for (const auto& item : items) {
      if (!item.is_string()) return refuse(name, "an array of " + what);
      const auto& held = item.as_string();
      const std::string_view text(held.data(), held.size());
      if (!each(text)) return refuse(name, "an array of " + what);
      out.emplace_back(text);
    }
  }

  // A time, or null.
  void time(const char* name, std::optional<int64_t>& out) {
    _known.push_back(name);
    if (_problem) return;
    const auto* value = _object.if_contains(name);
    if (!value || value->is_null()) return;
    if (!value->is_string()) return refuse(name, "a time as YYYY-MM-DDTHH:MM:SSZ, at most 2262-04-11T23:47:16Z, or null");
    const auto& held = value->as_string();
    out = parse_rfc3339(std::string_view(held.data(), held.size()));
    if (!out) return refuse(name, "a time as YYYY-MM-DDTHH:MM:SSZ, at most 2262-04-11T23:47:16Z, or null");
  }

  // A member of any form, which the caller reads; none when it is absent.
  const json::value* any(const char* name) {
    _known.push_back(name);
    return _problem ? nullptr : _object.if_contains(name);
  }

  // The checks no single member makes.
  void check(bool holds, std::string message) {
    if (!_problem && !holds) _problem = invalid(std::move(message));
  }

  // The problem, the first member read wrong or an unknown member.
  std::optional<Problem> finish() {
    if (_problem) return _problem;
    for (const auto& member : _object) {
      const std::string_view key(member.key().data(), member.key().size());
      if (std::find(_known.begin(), _known.end(), key) == _known.end()) {
        // An unknown member is named only when it is printable and short; its value never.
        const bool nameable = key.size() <= 64 && printable(key);
        return invalid(nameable ? "unknown member " + std::string(key) : std::string("an unknown member"));
      }
    }
    return std::nullopt;
  }

 private:
  void refuse(const char* name, const std::string& what) { _problem = invalid(std::string(name) + " must be " + what); }

  const json::object& _object;
  std::vector<std::string_view> _known;
  std::optional<Problem> _problem;
};

const std::map<std::string, directory::Visibility> visibilities{{"private", directory::Visibility::private_}, {"public", directory::Visibility::public_}};
constexpr const char* owner_name_rule = "name must be 1 to 39 letters, digits and single hyphens, not starting or ending with one";
constexpr const char* repo_name_rule = "name must be 1 to 100 letters, digits, '.', '-' and '_', not ending .git";
constexpr const char* branch_rule = "default_branch must be a branch name git takes";

bool email_like(std::string_view email) { return email.empty() || (email.find('@') != std::string_view::npos && email.find(' ') == std::string_view::npos); }

std::string id_text(const std::array<uint8_t, 16>& bytes) {
  directory::UserId id;
  id.bytes = bytes;
  return dannan::identity::to_string(id);
}

}  // namespace

Read<NewUser> read_new_user(std::string_view body) {
  auto object = object_of(body);
  if (auto* problem = std::get_if<Problem>(&object)) return *problem;
  Members members(std::get<json::object>(object));
  NewUser out;
  members.text("name", directory::owner_name_max, true, false, out.name);
  members.text("full_name", directory::full_name_max, false, true, out.full_name);
  members.text("email", directory::email_max, false, true, out.email);
  members.flag("admin", out.admin);
  members.check(directory::valid_owner_name(out.name), owner_name_rule);
  members.check(email_like(out.email), "email must be an address");
  if (auto problem = members.finish()) return *problem;
  return out;
}

Read<UserChange> read_user_change(std::string_view body) {
  auto object = object_of(body);
  if (auto* problem = std::get_if<Problem>(&object)) return *problem;
  const auto& given = std::get<json::object>(object);
  Members members(given);
  std::string name, full_name, email;
  bool admin = false;
  auto state = directory::UserState::active;
  members.text("name", directory::owner_name_max, false, false, name);
  members.text("full_name", directory::full_name_max, false, true, full_name);
  members.text("email", directory::email_max, false, true, email);
  members.flag("admin", admin);
  members.choice("state", std::map<std::string, directory::UserState>{{"active", directory::UserState::active}, {"suspended", directory::UserState::suspended}},
                 state);
  UserChange out;
  if (given.contains("name")) out.name = std::move(name);
  if (given.contains("full_name")) out.full_name = std::move(full_name);
  if (given.contains("email")) out.email = std::move(email);
  if (given.contains("admin")) out.admin = admin;
  if (given.contains("state")) out.state = state;
  members.check(!out.name || directory::valid_owner_name(*out.name), owner_name_rule);
  members.check(!out.email || email_like(*out.email), "email must be an address");
  if (auto problem = members.finish()) return *problem;
  return out;
}

Read<NewToken> read_new_token(std::string_view body) {
  auto object = object_of(body);
  if (auto* problem = std::get_if<Problem>(&object)) return *problem;
  Members members(std::get<json::object>(object));
  NewToken out;
  members.text("name", token_name_max, true, false, out.name);
  members.strings(
      "scopes", directory::scopes_max, true, [](std::string_view scope) { return auth::known_scope(scope); }, "repo:read, repo:write and admin", out.scopes);
  members.time("expires_at", out.expires_ns);
  members.check(!out.scopes.empty(), "scopes must hold at least one scope");
  auto sorted = out.scopes;
  std::sort(sorted.begin(), sorted.end());
  members.check(std::adjacent_find(sorted.begin(), sorted.end()) == sorted.end(), "scopes must name each scope once");
  if (auto problem = members.finish()) return *problem;
  return out;
}

Read<NewRepo> read_new_repo(std::string_view body) {
  auto object = object_of(body);
  if (auto* problem = std::get_if<Problem>(&object)) return *problem;
  Members members(std::get<json::object>(object));
  NewRepo out;
  members.text("owner", directory::owner_name_max, true, false, out.owner);
  members.text("name", directory::repo_name_max, true, false, out.name);
  members.choice("visibility", visibilities, out.visibility);
  members.text("description", directory::description_max, false, true, out.description);
  members.text("default_branch", directory::branch_max, false, false, out.default_branch);
  members.choice("object_format", std::map<std::string, git::ObjectFormat>{{"sha1", git::ObjectFormat::sha1}, {"sha256", git::ObjectFormat::sha256}},
                 out.format);
  members.check(directory::valid_owner_name(out.owner), "owner must be a user's or an organisation's name");
  members.check(directory::valid_repo_name(out.name), repo_name_rule);
  members.check(directory::valid_branch_name(out.default_branch), branch_rule);
  if (auto problem = members.finish()) return *problem;
  return out;
}

Read<RepoChange> read_repo_change(std::string_view body) {
  auto object = object_of(body);
  if (auto* problem = std::get_if<Problem>(&object)) return *problem;
  const auto& given = std::get<json::object>(object);
  Members members(given);
  std::string name, description, default_branch;
  auto visibility = directory::Visibility::private_;
  members.text("name", directory::repo_name_max, false, false, name);
  members.choice("visibility", visibilities, visibility);
  members.text("description", directory::description_max, false, true, description);
  members.text("default_branch", directory::branch_max, false, false, default_branch);
  RepoChange out;
  if (given.contains("name")) out.name = std::move(name);
  if (given.contains("visibility")) out.visibility = visibility;
  if (given.contains("description")) out.description = std::move(description);
  if (given.contains("default_branch")) out.default_branch = std::move(default_branch);
  members.check(!out.name || directory::valid_repo_name(*out.name), repo_name_rule);
  members.check(!out.default_branch || directory::valid_branch_name(*out.default_branch), branch_rule);
  if (auto problem = members.finish()) return *problem;
  return out;
}

// A setting no node uses yet, whose default is in force on every node: until
// the git routes take a live idle (Dannan's Exchange::set_idle), each keeps
// its registration's, 120000 ms, so https.idle_ms is neither written nor
// shown as anything else (LDC, 2027-01-01). An answer never lists a value
// that changes nothing.
namespace {
bool held_at_default(const directory::SettingSpec& spec) { return std::string_view(spec.name) == "https.idle_ms"; }
}  // namespace

Read<directory::SettingValue> read_setting_value(const directory::SettingSpec& spec, std::string_view body) {
  auto object = object_of(body);
  if (auto* problem = std::get_if<Problem>(&object)) return *problem;
  Members members(std::get<json::object>(object));
  const auto* value = members.any("value");
  if (auto problem = members.finish()) return *problem;
  const auto takes = std::string(spec.name) + " takes " + std::string(spec.bounds);
  if (!value) return invalid("value is required: " + takes);
  directory::SettingValue out;
  if (value->is_uint64())
    out = value->as_uint64();
  else if (value->is_int64() && value->as_int64() >= 0)
    out = static_cast<uint64_t>(value->as_int64());
  else if (value->is_string())
    out = std::string(value->as_string().data(), value->as_string().size());
  else
    return invalid(takes);
  auto why = directory::refusal(spec, out);
  if (!why.empty()) return invalid(std::move(why));
  if (held_at_default(spec))
    return invalid(std::string(spec.name) + " is held at " + std::to_string(spec.number_default) + " until the git routes take a live idle: every node uses " +
                   std::to_string(spec.number_default));
  return out;
}

json::value setting_json(const directory::SettingSpec& spec, const std::optional<directory::SettingValue>& set) {
  const json::value fallback = spec.form == directory::SettingForm::number ? json::value(spec.number_default) : json::value(nullptr);
  const bool shown = set && !held_at_default(spec);
  const json::value value = shown ? std::visit([](const auto& held) { return json::value(held); }, *set) : fallback;
  return json::object{{"name", spec.name}, {"value", value}, {"default", fallback}, {"set", shown}, {"bounds", spec.bounds}};
}

json::value settings_json(const std::map<std::string, directory::SettingValue>& set) {
  json::array out;
  for (const auto& spec : directory::cluster_settings) {
    const auto it = set.find(std::string(spec.name));
    out.push_back(setting_json(spec, it == set.end() ? std::nullopt : std::optional<directory::SettingValue>(it->second)));
  }
  return json::object{{"settings", std::move(out)}};
}

json::value user_json(const directory::User& user, bool holds_name) {
  return json::object{{"id", dannan::identity::to_string(user.id)},
                      {"name", user.name},
                      {"full_name", user.full_name},
                      {"email", user.email},
                      {"admin", user.admin},
                      {"state", user.state == directory::UserState::active ? "active" : "suspended"},
                      {"needs_rename", !holds_name},
                      {"created_at", rfc3339(user.created_ns)}};
}

json::value token_json(const directory::Token& token) {
  json::array scopes;
  for (const auto& scope : token.scopes) scopes.emplace_back(scope);
  return json::object{{"id", dannan::identity::to_string(token.id)},
                      {"user", dannan::identity::to_string(token.user)},
                      {"name", token.name},
                      {"scopes", std::move(scopes)},
                      {"expires_at", token.expires_ns ? json::value(rfc3339(*token.expires_ns)) : json::value(nullptr)},
                      {"created_at", rfc3339(token.created_ns)}};
}

json::value repo_json(const directory::Repo& repo, std::string_view owner_name, const std::optional<std::string>& public_url) {
  const std::string full_name = std::string(owner_name) + "/" + repo.name;
  json::object out{{"id", dannan::identity::to_string(repo.id)},
                   {"owner", json::object{{"kind", repo.owner.kind == directory::OwnerKind::user ? "user" : "org"},
                                          {"id", id_text(repo.owner.id)},
                                          {"name", std::string(owner_name)}}},
                   {"name", repo.name},
                   {"full_name", full_name},
                   {"visibility", repo.visibility == directory::Visibility::public_ ? "public" : "private"},
                   {"description", repo.description},
                   {"default_branch", repo.default_branch},
                   {"object_format", repo.format == git::ObjectFormat::sha1 ? "sha1" : "sha256"},
                   {"created_at", rfc3339(repo.created_ns)}};
  out["clone_url"] = public_url ? json::value(*public_url + "/" + full_name + ".git") : json::value(nullptr);
  return out;
}

namespace {

json::object head_json(const dagda::heads::HeadIdentity& head) { return {{"generation", head.generation}, {"hash", dannan::encoding::hex(head.hash.bytes)}}; }

}  // namespace

json::value copies_json(const directory::RepoId& repo, const repo::Census& census) {
  const auto nodes = [](const std::vector<dannan::identity::NodeId>& ids) {
    json::array out;
    for (const auto& id : ids) out.emplace_back(dannan::identity::to_string(id));
    return out;
  };
  json::array objects;
  uint64_t short_of = 0;
  for (const auto& stored : census.objects) {
    const auto& count = stored.count;
    if (count.held < count.wanted) ++short_of;
    objects.emplace_back(json::object{{"id", dagda::store::to_string(stored.id)},
                                      {"kind", std::string(repo::kind_name(stored.kind))},
                                      {"wanted", static_cast<uint64_t>(count.wanted)},
                                      {"held", static_cast<uint64_t>(count.held)},
                                      {"holders", nodes(count.holders)},
                                      {"unanswered", nodes(count.unanswered)},
                                      {"absent", nodes(count.absent)},
                                      {"owed", count.owed}});
  }
  const auto named = [](const std::vector<repo::StoredObject>& stored) {
    json::array out;
    for (const auto& one : stored) out.emplace_back(json::object{{"id", dagda::store::to_string(one.id)}, {"kind", std::string(repo::kind_name(one.kind))}});
    return out;
  };
  return json::object{{"repository", dannan::identity::to_string(repo)},
                      {"complete", census.complete},
                      {"short", short_of},
                      {"objects", std::move(objects)},
                      {"uncounted", named(census.uncounted)},
                      {"unknown", named(census.unknown)},
                      {"next", census.next ? json::value(repo::to_string(*census.next)) : json::value(nullptr)},
                      {"head", head_json(census.at)}};
}

namespace {

json::value figure_json(const node::Figure& figure) { return figure ? json::value(*figure) : json::value(nullptr); }

json::object figures_json(const node::Figures& figures) {
  json::array spaces;
  for (const auto& space : figures.spaces) {
    spaces.emplace_back(json::object{{"name", space.name},
                                     {"history_records", figure_json(space.history_records)},
                                     {"history_file_bytes", figure_json(space.history_file_bytes)},
                                     {"history_resident_payload_bytes", figure_json(space.history_resident_payload_bytes)},
                                     {"head_holders", figure_json(space.head_holders)},
                                     {"head_holders_present", figure_json(space.head_holders_present)},
                                     {"heads_set_aside", figure_json(space.heads_set_aside)},
                                     {"claims_owed_commits", figure_json(space.claims_owed_commits)},
                                     {"claims_owed_bytes", figure_json(space.claims_owed_bytes)},
                                     {"claims_owed_dropped", figure_json(space.claims_owed_dropped)}});
  }
  return {{"requests", json::object{{"in_flight", figure_json(figures.requests_in_flight)}, {"limit", figure_json(figures.requests_limit)}}},
          {"history_truncations", figure_json(figures.history_truncations)},
          {"spaces", std::move(spaces)}};
}

}  // namespace

json::value peers_json(const dannan::identity::NodeId& node, const node::PeerReport& report, const OwedCopies& owed, const node::Figures& figures,
                       const repo::MaintenanceStanding& maintenance) {
  json::array spaces;
  for (const auto& space : report.spaces) {
    json::array behind;
    for (const auto& ahead : space.answer.behind) {
      auto one = head_json(ahead.head);
      one["node"] = dannan::identity::to_string(ahead.peer);
      behind.emplace_back(std::move(one));
    }
    json::array unheard;
    for (const auto& peer : space.answer.unheard) unheard.emplace_back(dannan::identity::to_string(peer));
    spaces.emplace_back(json::object{{"name", space.name},
                                     {"caught_up", space.stands},
                                     {"compared", static_cast<uint64_t>(space.answer.peers_compared)},
                                     {"head", head_json(space.answer.at)},
                                     {"behind", std::move(behind)},
                                     {"unheard", std::move(unheard)},
                                     {"why", space.answer.why}});
  }
  json::array parked;
  for (const auto& each : maintenance.parked) parked.emplace_back(json::object{{"repository", dannan::identity::to_string(each.repo)}, {"why", each.why}});
  return json::object{{"node", dannan::identity::to_string(node)},
                      {"caught_up", report.caught_up},
                      {"expected", static_cast<uint64_t>(report.peers)},
                      {"owed", json::object{{"data", static_cast<uint64_t>(owed.data)}, {"control", static_cast<uint64_t>(owed.control)}}},
                      {"spaces", std::move(spaces)},
                      {"figures", figures_json(figures)},
                      {"maintenance", json::object{{"retrying", static_cast<uint64_t>(maintenance.retrying)}, {"parked", std::move(parked)}}}};
}

json::value claims_json(const dannan::identity::NodeId& node, const std::vector<SpaceClaims>& spaces) {
  bool complete = true;
  uint64_t named = 0, unclaimed = 0;
  json::array out;
  for (const auto& [name, report] : spaces) {
    complete = complete && report.finished && report.unclaimed.empty();
    named += report.named;
    unclaimed += report.unclaimed.size();
    json::array ids;
    for (size_t i = 0; i < std::min(report.unclaimed.size(), unclaimed_listed_max); ++i) ids.emplace_back(dagda::store::to_string(report.unclaimed[i]));
    out.emplace_back(json::object{{"name", name},
                                  {"finished", report.finished},
                                  {"named", static_cast<uint64_t>(report.named)},
                                  {"unclaimed", static_cast<uint64_t>(report.unclaimed.size())},
                                  {"unclaimed_ids", std::move(ids)},
                                  {"head", head_json(report.at)},
                                  {"why", report.why}});
  }
  return json::object{
      {"node", dannan::identity::to_string(node)}, {"complete", complete}, {"named", named}, {"unclaimed", unclaimed}, {"spaces", std::move(out)}};
}

json::value refill_json(const dannan::identity::NodeId& node, const std::vector<SpaceRefill>& spaces) {
  struct Counts {
    uint64_t named = 0, held = 0, fetched = 0, missing = 0, unvisited = 0, unlisted = 0;
    void put_in(json::object& out) const {
      out["named"] = named;
      out["held"] = held;
      out["fetched"] = fetched;
      out["missing"] = missing;
      out["unvisited"] = unvisited;
      out["unlisted"] = unlisted;
    }
  };
  bool complete = true;
  Counts all;
  json::array out;
  for (const auto& [name, report] : spaces) {
    complete = complete && report.whole();
    const Counts counts{report.named, report.held, report.fetched, report.missing.size(), report.unvisited, report.unlisted.size()};
    all.named += counts.named;
    all.held += counts.held;
    all.fetched += counts.fetched;
    all.missing += counts.missing;
    all.unvisited += counts.unvisited;
    all.unlisted += counts.unlisted;
    json::array missing, unlisted;
    for (const auto& object : report.missing)
      missing.emplace_back(json::object{{"id", dagda::store::to_string(object.id)}, {"store", object.store == repo::StoreClass::control ? "control" : "data"}});
    for (const auto& pack : report.unlisted) unlisted.emplace_back(dagda::store::to_string(pack));
    json::object space{{"name", name}, {"finished", report.finished}};
    counts.put_in(space);
    space["missing_objects"] = std::move(missing);
    space["unlisted_packs"] = std::move(unlisted);
    space["head"] = head_json(report.at);
    space["why"] = report.why;
    out.emplace_back(std::move(space));
  }
  json::object answer{{"node", dannan::identity::to_string(node)}, {"complete", complete}};
  all.put_in(answer);
  answer["spaces"] = std::move(out);
  return answer;
}

Read<size_t> read_expected_peers(const std::multimap<std::string, std::string>& query) {
  const Problem wrong{std::string(code_invalid), "expect must be given once: how many peers to compare with, 1 to 1000"};
  if (query.count("expect") != 1) return wrong;
  const auto& text = query.find("expect")->second;
  size_t value = 0;
  const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
  if (error != std::errc() || end != text.data() + text.size() || value < 1 || value > 1000) return wrong;
  return value;
}

Read<std::optional<std::string>> read_ref(const std::multimap<std::string, std::string>& query) {
  const auto given = query.count("ref");
  if (given == 0) return std::optional<std::string>();
  const auto& text = query.find("ref")->second;
  if (given != 1 || text.empty()) return Problem{std::string(code_invalid), "ref must be given once: a branch, a tag or an object's id"};
  return std::optional<std::string>(text);
}

Read<std::optional<std::string>> read_name(const std::multimap<std::string, std::string>& query) {
  const auto given = query.count("name");
  if (given == 0) return std::optional<std::string>();
  const auto& text = query.find("name")->second;
  if (given != 1 || text.empty()) return Problem{std::string(code_invalid), "name must be given once: a user's name"};
  return std::optional<std::string>(text);
}

Read<PageAsked> read_page(const std::multimap<std::string, std::string>& query) {
  PageAsked out;
  if (const auto given = query.count("per_page"); given != 0) {
    const Problem wrong{std::string(code_invalid), "per_page must be given once: how many to a page, 1 to 100"};
    const auto& text = query.find("per_page")->second;
    if (given != 1 || text.empty() || !std::all_of(text.begin(), text.end(), [](char c) { return c >= '0' && c <= '9'; })) return wrong;
    size_t value = 0;
    // Digits past any integer are past the most there is.
    if (std::from_chars(text.data(), text.data() + text.size(), value).ec != std::errc()) value = page_max;
    if (value == 0) return wrong;
    out.per_page = std::min(value, page_max);
  }
  auto after = read_after(query);
  if (auto* wrong = std::get_if<Problem>(&after)) return std::move(*wrong);
  out.after = std::get<std::optional<std::string>>(std::move(after));
  return out;
}

Read<std::optional<std::string>> read_after(const std::multimap<std::string, std::string>& query) {
  const auto given = query.count("after");
  if (given == 0) return std::optional<std::string>();
  const auto& text = query.find("after")->second;
  if (given != 1 || text.empty()) return Problem{std::string(code_invalid), "after must be given once: a page's cursor, as its Link field gave it"};
  return std::optional<std::string>(text);
}

std::string next_link(const std::optional<std::string>& public_url, std::string_view path, size_t per_page, std::string_view after) {
  return "<" + public_url.value_or("") + std::string(path) + "?per_page=" + std::to_string(per_page) + "&after=" + std::string(after) + ">; rel=\"next\"";
}

std::string after_link(const std::optional<std::string>& public_url, std::string_view path, std::string_view after) {
  return "<" + public_url.value_or("") + std::string(path) + "?after=" + std::string(after) + ">; rel=\"next\"";
}

json::value readme_json(const repo::Readme& readme, const std::optional<std::vector<uint8_t>>& content) {
  return json::object{{"type", "file"},
                      {"name", readme.path.substr(readme.path.rfind('/') + 1)},
                      {"path", readme.path},
                      {"sha", readme.id.hex()},
                      {"size", readme.size},
                      {"encoding", content ? "base64" : "none"},
                      {"content", content ? dannan::encoding::base64(*content) : std::string()}};
}

json::value error_json(const Problem& problem) { return json::object{{"error", json::object{{"code", problem.code}, {"message", problem.message}}}}; }

}  // namespace ilmarinen::api
