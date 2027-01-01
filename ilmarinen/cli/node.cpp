//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/cli/node.h"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "dannan/http/fields.h"
#include "dannan/json/json.h"
#include "ilmarinen/cli/flags.h"
#include "ilmarinen/cli/json_output.h"
#include "ilmarinen/cli/repository.h"
#include "ilmarinen/cli/table.h"
#include "ilmarinen/repo/census_cursor.h"

namespace ilmarinen::cli {
namespace {

namespace json = dannan::json;

struct Session {
  Forge& forge;
  Configuration& configuration;
  const dannan::config::Environment& environment;
  Terminal& terminal;
  Runner& git;
  Pause& pause;
  const dannan::contract::TimeSource& time;
  const Surroundings& surroundings;
};

// The API's "caught_up" as `--json` names it: "caughtUp".
std::string camel(std::string_view name) {
  std::string out;
  bool raise = false;
  for (const char c : name) {
    if (c == '_') {
      raise = true;
      continue;
    }
    out += raise && c >= 'a' && c <= 'z' ? static_cast<char>(c - ('a' - 'A')) : c;
    raise = false;
  }
  return out;
}

json::value camel(const json::value& from) {
  if (const auto* const object = from.if_object()) {
    json::object out;
    for (const auto& each : *object) out[camel(std::string_view(each.key()))] = camel(each.value());
    return out;
  }
  if (const auto* const array = from.if_array()) {
    json::array out;
    for (const auto& each : *array) out.push_back(camel(each));
    return out;
  }
  return from;
}

// A check's answer, read a member at a time. Throws for one that is missing or
// of another kind: what a check did not say is not taken for a pass.
class Evidence {
 public:
  Evidence(const std::string& host, const json::value& from) : _host(host), _from(from) {
    if (!from.is_object()) throw wrong();
  }

  std::string text(const char* name) const {
    const auto& value = at(name);
    if (!value.is_string()) throw wrong();
    return std::string(value.as_string());
  }
  bool flag(const char* name) const {
    const auto& value = at(name);
    if (!value.is_bool()) throw wrong();
    return value.as_bool();
  }
  uint64_t count(const char* name) const {
    const auto& value = at(name);
    if (value.is_uint64()) return value.get_uint64();
    if (!value.is_int64() || value.get_int64() < 0) throw wrong();
    return static_cast<uint64_t>(value.get_int64());
  }
  std::string number(const char* name) const { return std::to_string(count(name)); }
  std::string yes_no(const char* name) const { return flag(name) ? "yes" : "no"; }
  Evidence in(const char* name) const { return Evidence(_host, at(name)); }
  std::vector<Evidence> each(const char* name) const {
    std::vector<Evidence> out;
    for (const auto& value : list(name)) out.emplace_back(_host, value);
    return out;
  }
  // Ids, with a comma between.
  std::string ids(const char* name) const {
    std::string out;
    for (const auto& value : list(name)) {
      if (!value.is_string()) throw wrong();
      out += (out.empty() ? "" : ",") + std::string(value.as_string());
    }
    return out;
  }

 private:
  std::runtime_error wrong() const { return std::runtime_error(_host + " answered with something that is not this check"); }
  const json::value& at(const char* name) const {
    const auto* const value = _from.as_object().if_contains(name);
    if (!value) throw wrong();
    return *value;
  }
  const json::array& list(const char* name) const {
    const auto& value = at(name);
    if (!value.is_array()) throw wrong();
    return value.as_array();
  }

  const std::string& _host;
  const json::value& _from;
};

// What a check comes to: whether it passed, that in a line, and its rows.
struct Finding {
  bool passed = false;
  std::string summary;
  Table table;
};

// The line is a heading on a terminal. For a program it is on standard error,
// and only when the check did not pass.
int report(const Session& session, const std::optional<JsonOutput>& output, const json::value& answer, const Finding& finding) {
  auto& terminal = session.terminal;
  const bool drawn = terminal.output_is_terminal();
  try {
    if (output) {
      json::object out;
      const auto all = camel(answer);
      for (const auto& name : output->fields()) {
        const auto* const value = all.as_object().if_contains(name);
        out[name] = value ? *value : json::value(nullptr);
      }
      output->print(out, terminal, session.surroundings);
    } else {
      if (drawn) terminal.out("\n" + one_line(finding.summary) + "\n\n");
      terminal.out(finding.table.text(drawn ? std::optional(terminal.width().value_or(80)) : std::nullopt));
    }
  } catch (const PagerClosed&) {
    // What the check found stands, however much of it was read.
  }
  if (!finding.passed && (output || !drawn)) terminal.error(one_line(finding.summary) + "\n");
  return finding.passed ? 0 : 1;
}

json::value answer_to(const Session& session, const Forge::Ask& ask) {
  const auto read = json::parse(session.forge.succeed(ask).body);
  if (!read) throw std::runtime_error(ask.host + " answered with something that is not JSON");
  return *read;
}

std::vector<std::string> peers_fields() { return {"caughtUp", "expected", "figures", "maintenance", "node", "owed", "spaces"}; }
std::vector<std::string> claims_fields() { return {"complete", "named", "node", "spaces", "unclaimed"}; }
std::vector<std::string> refill_fields() { return {"complete", "fetched", "held", "missing", "named", "node", "spaces", "unlisted", "unvisited"}; }
std::vector<std::string> copies_fields() { return {"complete", "from", "objects", "repository", "short", "stopped", "uncounted", "unknown"}; }

int peers(const Session& session, const Arguments& arguments) {
  const auto given = arguments.value("expect");
  if (!given) throw UsageError("`--expect` required: how many other nodes the cluster has");
  unsigned expect = 0;
  const auto [end, wrong] = std::from_chars(given->data(), given->data() + given->size(), expect);
  if (wrong != std::errc() || end != given->data() + given->size() || expect == 0)
    throw UsageError("invalid argument \"" + *given + "\" for \"--expect\" flag: a count from 1");
  const auto output = JsonOutput::asked(arguments, peers_fields(), session.surroundings);
  Forge::Ask ask;
  ask.host = session.forge.host(arguments.value("hostname"));
  ask.path = "node/peers?expect=" + std::to_string(expect);
  const auto answer = answer_to(session, ask);
  const Evidence check(ask.host, answer);

  Finding out{check.flag("caught_up"), {}, Table({"SPACE", "CAUGHT UP", "COMPARED", "GENERATION", "BEHIND", "UNHEARD", "WHY"})};
  for (const auto& space : check.each("spaces")) {
    std::string behind;
    for (const auto& peer : space.each("behind")) behind += (behind.empty() ? "" : ",") + peer.text("node");
    out.table.row({space.text("name"), space.yes_no("caught_up"), space.number("compared"), space.in("head").number("generation"), behind, space.ids("unheard"),
                   space.text("why")});
  }
  const auto owed = check.in("owed");
  out.summary = "Node " + check.text("node") + (out.passed ? " holds all that its peers hold" : " is NOT shown to hold all that its peers hold") + " (" +
                check.number("expected") + " expected); it owes copies of " + owed.number("data") + " data and " + owed.number("control") + " control objects";
  if (const auto parked = check.in("maintenance").each("parked").size(); parked > 0)
    out.summary += "; it could not maintain " + std::to_string(parked) + (parked == 1 ? " repository" : " repositories");
  return report(session, output, answer, out);
}

int claims(const Session& session, const Arguments& arguments) {
  const auto output = JsonOutput::asked(arguments, claims_fields(), session.surroundings);
  Forge::Ask ask;
  ask.host = session.forge.host(arguments.value("hostname"));
  if (arguments.on("again")) ask.method = dannan::http::Verb::post;
  ask.path = "node/claims";
  const auto answer = answer_to(session, ask);
  const Evidence check(ask.host, answer);

  Finding out{check.flag("complete"), {}, Table({"SPACE", "FINISHED", "NAMED", "UNCLAIMED", "GENERATION", "WHY"})};
  for (const auto& space : check.each("spaces"))
    out.table.row({space.text("name"), space.yes_no("finished"), space.number("named"), space.number("unclaimed"), space.in("head").number("generation"),
                   space.text("why")});
  out.summary = "Node " + check.text("node") + (out.passed ? " claims all that is named" : " is NOT shown to claim all that is named") + ": " +
                check.number("unclaimed") + " unclaimed of " + check.number("named");
  return report(session, output, answer, out);
}

int refill(const Session& session, const Arguments& arguments) {
  const auto output = JsonOutput::asked(arguments, refill_fields(), session.surroundings);
  Forge::Ask ask;
  ask.host = session.forge.host(arguments.value("hostname"));
  ask.method = dannan::http::Verb::post;
  ask.path = "node/refill";
  const auto answer = answer_to(session, ask);
  const Evidence check(ask.host, answer);

  Finding out{check.flag("complete"), {}, Table({"SPACE", "FINISHED", "NAMED", "HELD", "FETCHED", "MISSING", "UNVISITED", "UNLISTED", "WHY"})};
  for (const auto& space : check.each("spaces"))
    out.table.row({space.text("name"), space.yes_no("finished"), space.number("named"), space.number("held"), space.number("fetched"), space.number("missing"),
                   space.number("unvisited"), space.number("unlisted"), space.text("why")});
  out.summary = "Node " + check.text("node") + (out.passed ? " holds all that is named" : " is NOT shown to hold all that is named") + ": of " +
                check.number("named") + ", held " + check.number("held") + ", fetched " + check.number("fetched") + ", missing " + check.number("missing") +
                ", not looked for " + check.number("unvisited") + "; packs not read " + check.number("unlisted");
  return report(session, output, answer, out);
}

// Whole seconds, for what is said.
std::string in_seconds(std::chrono::milliseconds length) { return std::to_string(length.count() / 1000) + " s"; }

// A page of the census, asked again while the node answers that it could not
// make it yet (503), until `retry_for` from that first 503 (TODO/ACTIVE.md,
// Decisions, "A census that stops"). The wait is the larger of Retry-After and
// a backoff from 1 s, the backoff alone held to the time left; a Retry-After
// past the time left stops at once. Law 2: the operator is kept no longer than
// the bound; discipline 2: backoff, a budget, a stop that is said, and
// `--after` to take it up; discipline 5: at least one ask again, whatever the
// setting. Any other failure is thrown at once.
json::value census_page(const Session& session, const Forge::Ask& ask, std::chrono::milliseconds retry_for, size_t number,
                        const std::optional<std::string>& after) {
  using std::chrono::milliseconds;
  std::optional<dannan::contract::TimePoint> deadline;
  milliseconds backoff(1000);
  for (;;) {
    const auto answer = session.forge.ask(ask);
    if (answer.status != 503) {
      if (answer.status > 299) throw HttpFailure(answer);
      const auto read = json::parse(answer.body);
      if (!read) throw std::runtime_error(ask.host + " answered with something that is not JSON");
      return *read;
    }
    const auto now = session.time.now();
    if (!deadline) deadline = now + retry_for;
    const std::string failed = HttpFailure(answer).what();
    if (now >= *deadline) throw std::runtime_error(failed + "; not made within --retry-for");
    const auto left = std::chrono::duration_cast<milliseconds>(*deadline - now);
    // Whole seconds, bounded before any arithmetic; one that cannot be read is not said.
    const std::string said(answer.headers[boost::beast::http::field::retry_after]);
    std::optional<milliseconds> asked;
    if (!said.empty() && said.find_first_not_of("0123456789") == std::string::npos) {
      if (said.size() > 9)
        throw std::runtime_error(failed + "; the forge asked for more than the " + in_seconds(left) + " left of --retry-for: raise --retry-for to wait for it");
      asked = milliseconds(std::stoull(said) * 1000);
      if (*asked > left)
        throw std::runtime_error(failed + "; the forge asked to wait " + in_seconds(*asked) + ", more than the " + in_seconds(left) +
                                 " left of --retry-for: raise --retry-for to wait for it");
    }
    const auto wait = std::max(asked.value_or(milliseconds(0)), std::min(backoff, left));
    session.terminal.error("page " + std::to_string(number) + " of the census (" + (after ? "after " + *after : std::string("from the start")) +
                           ") is not ready: asking again in " + in_seconds(wait) + ", " + in_seconds(left - wait) + " left of --retry-for\n");
    session.pause.wait(wait);
    backoff = std::min(backoff * 2, milliseconds(std::chrono::hours(24)));
  }
}

int copies(const Session& session, const Arguments& arguments) {
  const auto output = JsonOutput::asked(arguments, copies_fields(), session.surroundings);
  std::chrono::milliseconds retry_for = std::chrono::minutes(2);
  if (const auto given = arguments.value("retry-for")) {
    retry_for = duration_of(*given, "retry-for");
    if (retry_for < std::chrono::seconds(1) || retry_for > std::chrono::hours(24))
      throw UsageError("invalid argument \"" + *given + "\" for \"--retry-for\" flag: from \"1s\" to \"24h\"");
  }
  const auto from = arguments.value("after");
  if (from && !repo::parse_census_cursor(*from))
    throw UsageError("invalid argument \"" + *from + "\" for \"--after\" flag: a cursor that a census gave as its next");
  const auto which = find_repository(arguments.positional().empty() ? std::nullopt : std::optional(arguments.positional().front()), session.environment,
                                     session.configuration, session.git);
  Forge::Ask ask;
  ask.host = which.host;
  ask.path = "repos/" + which.path();
  // The census goes by the repository's id.
  const auto named = answer_to(session, ask);
  const auto id = Evidence(ask.host, named).text("id");
  if (id.size() != 32 || id.find_first_not_of("0123456789abcdef") != std::string::npos)
    throw std::runtime_error(ask.host + " answered with something that is not a repository");
  // The census comes in pages (docs/api.md): each is followed by its `next`
  // while there is one, and they are counted as one answer. A page is read
  // whole before any of it is added; a census that stops keeps what it had
  // counted, and says the cursor to take it up from.
  const std::string census = "repos/" + id + "/copies";
  json::array objects, uncounted, unknown;
  uint64_t short_of = 0;
  bool complete = false;
  std::optional<uint64_t> first_generation, last_generation;
  std::set<std::string> seen;
  std::optional<std::string> after = from;
  if (from) seen.insert(*from);
  size_t pages = 0;
  struct Stop {
    std::optional<std::string> after;
    std::string why;
  };
  std::optional<Stop> stopped;
  for (;;) {
    ask.path = after ? census + "?after=" + *after : census;
    json::value answer;
    try {
      answer = census_page(session, ask, retry_for, pages + 1, after);
    } catch (const std::exception& failed) {
      if (pages == 0) throw;
      stopped = Stop{after, failed.what()};
      break;
    }
    json::array these_objects, these_uncounted, these_unknown;
    uint64_t these_short = 0;
    bool this_complete = false;
    uint64_t generation = 0;
    const json::value* next = nullptr;
    try {
      const Evidence check(ask.host, answer);
      const auto& page = answer.as_object();
      // Each is read as evidence first, so a page that is no census throws.
      const auto gather = [&](const char* name, json::array& into) {
        (void)check.each(name);
        for (const auto& each : page.at(name).as_array()) into.push_back(each);
      };
      gather("objects", these_objects);
      gather("uncounted", these_uncounted);
      gather("unknown", these_unknown);
      these_short = check.count("short");
      this_complete = check.flag("complete");
      generation = check.in("head").count("generation");
      next = page.if_contains("next");
      if (!next || !(next->is_null() || next->is_string())) throw std::runtime_error(ask.host + " answered with something that is not this check");
    } catch (const std::exception& failed) {
      if (pages == 0) throw;
      stopped = Stop{after, failed.what()};
      break;
    }
    ++pages;
    for (auto& each : these_objects) objects.push_back(std::move(each));
    for (auto& each : these_uncounted) uncounted.push_back(std::move(each));
    for (auto& each : these_unknown) unknown.push_back(std::move(each));
    short_of += these_short;
    complete = this_complete;
    if (!first_generation) first_generation = generation;
    last_generation = generation;
    if (next->is_null()) break;
    const std::string cursor(next->as_string());
    if (!repo::parse_census_cursor(cursor)) {
      stopped = Stop{after, ask.host + " answered with a next page that is not a cursor"};
      break;
    }
    if (after && cursor == *after) {
      stopped = Stop{after, ask.host + " named the page it answered as the next, " + cursor};
      break;
    }
    if (!seen.insert(cursor).second) {
      stopped = Stop{after, ask.host + " named a page already read as the next, " + cursor};
      break;
    }
    after = cursor;
  }
  // A census taken up from a cursor ran clean when it reached its end with
  // nothing unknown, but it is no whole one: what came before was not counted.
  const bool ran_clean = !stopped && complete && unknown.empty();
  json::value stop = nullptr;
  if (stopped) stop = json::object{{"after", stopped->after ? json::value(*stopped->after) : json::value(nullptr)}, {"pages", pages}, {"why", stopped->why}};
  const json::value answer = json::object{{"repository", id},
                                          {"complete", ran_clean && !from},
                                          {"from", from ? json::value(*from) : json::value(nullptr)},
                                          {"short", short_of},
                                          {"objects", objects},
                                          {"uncounted", uncounted},
                                          {"unknown", unknown},
                                          {"stopped", stop}};
  const Evidence check(ask.host, answer);

  const auto counted = check.each("objects");
  Finding out{ran_clean && short_of == 0, {}, Table({"ID", "KIND", "WANTED", "HELD", "HOLDERS", "UNANSWERED", "ABSENT", "OWED"})};
  for (const auto& each : counted)
    out.table.row({each.text("id"), each.text("kind"), each.number("wanted"), each.number("held"), each.ids("holders"), each.ids("unanswered"),
                   each.ids("absent"), each.yes_no("owed")});
  out.summary =
      which.path() + ": " + std::to_string(short_of) + " of " + std::to_string(counted.size()) + " objects counted have fewer copies than the store keeps";
  if (from) out.summary += ", counted from " + *from;
  if (stopped)
    out.summary += "; the count was NOT finished: it stopped after " + std::to_string(pages) + (pages == 1 ? " page" : " pages") + " at " +
                   (stopped->after ? *stopped->after : std::string("the start")) + ": " + stopped->why + (stopped->after ? "" : "; start again");
  else if (!complete && unknown.empty())
    out.summary += "; the count was NOT finished";
  out.summary += "; " + std::to_string(uncounted.size()) + " are not counted";
  if (!unknown.empty()) out.summary += "; " + std::to_string(unknown.size()) + " not known: asked, and not answered in time";
  if (first_generation != last_generation)
    out.summary +=
        "; the repository changed while it was counted (generation " + std::to_string(*first_generation) + " to " + std::to_string(*last_generation) + ")";
  return report(session, output, answer, out);
}

}  // namespace

Command node_command(Forge& forge, Configuration& configuration, const dannan::config::Environment& environment, Terminal& terminal, Runner& git, Pause& pause,
                     const dannan::contract::TimeSource& time, const Surroundings& surroundings) {
  constexpr auto toggle = Flag::Kind::toggle, value = Flag::Kind::value;
  const Session session{forge, configuration, environment, terminal, git, pause, time, surroundings};
  const auto always = [](const Arguments&) { return true; };
  const Flag hostname{"hostname", 0, value, "string", "The forge to ask, or one node of it by a name of its own"};

  Command out;
  out.name = "node";
  out.summary = "Check the cluster's nodes";
  out.description =
      "Ask a node what it holds, and what it lacks. These need an administrator's token with the admin scope. The node that answers is the one a balancer "
      "chose, and names itself. A check that does not pass is exit code 1, with its evidence printed all the same.";
  out.examples = "$ ilm node peers --expect 2\n$ ilm node claims\n$ ilm node copies ada/engine";

  Command one;
  one.name = "peers";
  one.summary = "Whether the node holds all that its peers hold";
  one.description = "Compare the directory and every shard of the node that answers with its peers', asked afresh, and count the copies it still owes.";
  one.flags = {{"expect", 0, value, "int", "How many other nodes the cluster has; each must have answered"}, hostname};
  for (auto& each : json_flags(true)) one.flags.push_back(std::move(each));
  one.json_fields = peers_fields();
  one.pages = always;
  one.run = [session](const Arguments& arguments) { return peers(session, arguments); };
  out.commands.push_back(std::move(one));

  one = Command();
  one.name = "claims";
  one.summary = "What the node holds no claim on";
  one.description =
      "Look for every object that the directory and the shards name among the claims of the node that answers. With `--again` they are first claimed again on "
      "every node, which is safe to repeat, and is how one that ran out of time is finished.";
  one.flags = {{"again", 0, toggle, "", "Make the claims again on every node first"}, hostname};
  for (auto& each : json_flags(true)) one.flags.push_back(std::move(each));
  one.json_fields = claims_fields();
  one.pages = always;
  one.run = [session](const Arguments& arguments) { return claims(session, arguments); };
  out.commands.push_back(std::move(one));

  one = Command();
  one.name = "refill";
  one.summary = "Fetch all that is named to the node's own stores";
  one.description =
      "For a node whose stores were lost: fetch from its peers every object that the directory and the shards name and it does not hold. It is safe to repeat, "
      "and that is how one that ran out of time is finished.";
  one.flags = {hostname};
  for (auto& each : json_flags(true)) one.flags.push_back(std::move(each));
  one.json_fields = refill_fields();
  one.pages = always;
  one.run = [session](const Arguments& arguments) { return refill(session, arguments); };
  out.commands.push_back(std::move(one));

  one = Command();
  one.name = "copies";
  one.summary = "How many copies of a repository the cluster holds";
  one.description =
      "Count the nodes that hold each piece of a repository's packs. The packs' indexes are not counted, and the summary says how many. Without an argument, "
      "the repository of the current directory. The census comes in pages, followed to the end. A page the node could not make yet is asked again, waiting "
      "as long as it says or longer, each wait said on the error stream, for about `--retry-for`: no ask starts after it, and one begun may run its own "
      "10 minutes. A census that stops prints what it had counted, exit code 1, and in JSON `stopped` gives the cursor to take it up from with `--after`. "
      "One taken up gives `from`, the cursor, and is never `complete`, since what came before was not counted; it is exit code 0 when its part ran to "
      "the end with nothing short or unknown.";
  one.operands = "[<repository>]";
  one.most = 1;
  one.flags = {{"after", 0, value, "cursor", "Count from a cursor that a census gave, where one stopped"},
               {"retry-for", 0, value, "duration", "How long to ask again for a page the node could not make yet, from \"1s\" to \"24h\" (default \"2m\")"}};
  for (auto& each : json_flags(true)) one.flags.push_back(std::move(each));
  one.json_fields = copies_fields();
  one.pages = always;
  one.run = [session](const Arguments& arguments) { return copies(session, arguments); };
  out.commands.push_back(std::move(one));
  return out;
}

}  // namespace ilmarinen::cli
