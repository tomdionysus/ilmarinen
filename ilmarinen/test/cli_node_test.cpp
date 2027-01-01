//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// `ilm node` (TODO/2026-12-14-ilm.md, "Administration"): what each check asks
// of the forge, the evidence it prints, and that only a check which passed is
// exit code 0. The copy census comes in pages (docs/api.md): the command
// follows each page's `next` and counts them as one; a count left unknown on
// any page, a page that fails, a next that names the page just read or is no
// cursor, is not a pass, and a head that moved between pages is said.

#include <gtest/gtest.h>

#include <map>

#include "ilmarinen/cli/node.h"
#include "ilmarinen/test/cli_fakes.h"

namespace ilmarinen::cli {
namespace {

using Reply = dannan::contract::Outcome<dannan::http::ClientResponse>;

const std::string node(32, 'a');
const std::string peer(32, 'b');
const std::string object(64, 'e');
const std::string head = R"("head":{"generation":7,"hash":")" + std::string(64, '1') + R"("})";

struct CliNode : ::testing::Test {
  testing::FakeEnvironment environment;
  testing::FakeFiles files;
  testing::FakeRequester requester;
  testing::FakeTerminal terminal;
  testing::FakeRunner git;
  testing::FakeWall wall;
  testing::FakeZone zone;
  testing::FakeVariables variables;
  testing::FakeStack stack;
  Surroundings surroundings{wall, zone, variables, stack, testing::few_jq_limits};
  // By verb and URL; any other is not found.
  std::map<std::string, std::string> pages;
  // The status a page is answered with, where it is not 200.
  std::map<std::string, unsigned> statuses;

  CliNode() {
    environment.set["ILM_CONFIG_DIR"] = "/c";
    files.held["/c/hosts.yml"] = "h: {user: ada, users: {ada: {oauth_token: ilm_ada}}}\n";
    requester.answer = [this](const dannan::http::ClientRequest& request) {
      dannan::http::ClientResponse out;
      out.url = request.url;
      const auto asked = std::string(boost::beast::http::to_string(request.method)) + " " + request.url;
      const auto found = pages.find(asked);
      out.status = found == pages.end() ? 404 : statuses.count(asked) ? statuses.at(asked) : 200;
      out.body = found == pages.end() ? R"({"error":{"code":"not_found","message":"no such thing"}})" : found->second;
      return Reply::success(std::move(out));
    };
  }
  int run(std::vector<std::string> words) {
    words.insert(words.begin(), "node");
    terminal.printed.clear();
    terminal.complained.clear();
    requester.asked.clear();
    Configuration configuration(environment, files);
    Forge forge(requester, configuration, "ilm/1");
    Command root;
    root.name = "ilm";
    root.commands.push_back(node_command(forge, configuration, environment, terminal, git, surroundings));
    return dispatch(root, words, terminal);
  }
  // The requests that were not a GET.
  std::string changed() const {
    std::string out;
    for (const auto& each : requester.asked)
      if (each.method != dannan::http::Verb::get) out += std::string(boost::beast::http::to_string(each.method)) + " " + each.url + " " + each.body;
    return out;
  }
};

std::string peers(bool caught_up, const std::string& behind, const std::string& unheard, const std::string& parked = "") {
  const std::string passed = caught_up ? "true" : "false";
  return R"({"node":")" + node + R"(","caught_up":)" + passed + R"(,"expected":2,"owed":{"data":3,"control":1},"spaces":[{"name":"shard 4","caught_up":)" +
         passed + R"(,"compared":2,)" + head + R"(,"behind":[)" + behind + R"(],"unheard":[)" + unheard +
         R"(],"why":""}],"figures":{"requests":{"in_flight":1,"limit":null},"history_truncations":null,"spaces":[]},"maintenance":{"retrying":1,"parked":[)" +
         parked + "]}}";
}

TEST_F(CliNode, ANodeThatHoldsAllItsPeersHoldPasses) {
  pages["GET https://h/api/v1/node/peers?expect=2"] = peers(true, "", "");
  EXPECT_EQ(run({"peers", "--expect", "2"}), 0) << terminal.complained;
  EXPECT_EQ(terminal.printed, "shard 4\tyes\t2\t7\t\t\t\n");
  EXPECT_EQ(terminal.complained, "");
  terminal.out_terminal = true;
  EXPECT_EQ(run({"peers", "--expect", "2"}), 0) << terminal.complained;
  EXPECT_NE(terminal.printed.find("Node " + node + " holds all that its peers hold (2 expected); it owes copies of 3 data and 1 control objects\n"),
            std::string::npos)
      << terminal.printed;
}

// It holds what its peers hold, so the check passes and the parked are named beside it.
TEST_F(CliNode, RepositoriesTheNodeCouldNotMaintainAreCountedAndListed) {
  const std::string one = R"({"repository":")" + std::string(32, 'a') + R"(","why":"no room"})";
  terminal.out_terminal = true;
  pages["GET https://h/api/v1/node/peers?expect=2"] = peers(true, "", "", one);
  EXPECT_EQ(run({"peers", "--expect", "2"}), 0) << terminal.complained;
  EXPECT_NE(terminal.printed.find("1 control objects; it could not maintain 1 repository\n"), std::string::npos) << terminal.printed;
  pages["GET https://h/api/v1/node/peers?expect=2"] = peers(true, "", "", one + "," + one);
  EXPECT_EQ(run({"peers", "--expect", "2"}), 0) << terminal.complained;
  EXPECT_NE(terminal.printed.find("1 control objects; it could not maintain 2 repositories\n"), std::string::npos) << terminal.printed;
  terminal.out_terminal = false;
  pages["GET https://h/api/v1/node/peers?expect=2"] = peers(true, "", "", one);
  EXPECT_EQ(run({"peers", "--expect", "2", "--json", "maintenance"}), 0) << terminal.complained;
  EXPECT_EQ(terminal.printed, R"({"maintenance":{"retrying":1,"parked":[)" + one + "]}}\n");
}

// The API answers 200 to a check that does not pass: the exit code must not.
TEST_F(CliNode, ACheckThatDoesNotPassFailsWithItsEvidence) {
  pages["GET https://h/api/v1/node/peers?expect=2"] =
      peers(false, R"({"node":")" + peer + R"(","generation":8,"hash":")" + std::string(64, '2') + "\"}", "\"" + node + "\",\"" + peer + "\"");
  EXPECT_EQ(run({"peers", "--expect", "2"}), 1);
  EXPECT_EQ(terminal.printed, "shard 4\tno\t2\t7\t" + peer + "\t" + node + "," + peer + "\t\n");
  EXPECT_NE(terminal.complained.find("is NOT shown to hold all that its peers hold"), std::string::npos) << terminal.complained;
  EXPECT_EQ(run({"peers", "--expect", "2", "--json", "owed,caughtUp,figures"}), 1);
  EXPECT_EQ(terminal.printed,
            R"({"caughtUp":false,"figures":{"requests":{"inFlight":1,"limit":null},"historyTruncations":null,"spaces":[]},"owed":{"data":3,"control":1}})"
            "\n");
}

TEST_F(CliNode, HowManyPeersToExpectMustBeSaid) {
  for (const auto& wrong : {std::vector<std::string>{"peers"}, {"peers", "--expect", "0"}, {"peers", "--expect", "2x"}, {"peers", "--expect", "-1"}}) {
    EXPECT_NE(run(wrong), 0) << wrong.back();
    EXPECT_TRUE(requester.asked.empty()) << wrong.back();
  }
}

TEST_F(CliNode, ClaimsAreReadAndMadeAgainOnlyWhenAsked) {
  const auto answer = [](const std::string& complete, const std::string& unclaimed) {
    return R"({"node":")" + node + R"(","complete":)" + complete + R"(,"named":9,"unclaimed":)" + unclaimed +
           R"(,"spaces":[{"name":"directory","finished":true,"named":9,)" + R"("unclaimed":)" + unclaimed + R"(,"unclaimed_ids":[],)" + head +
           R"(,"why":""}]})";
  };
  pages["GET https://h/api/v1/node/claims"] = answer("false", "2");
  pages["POST https://h/api/v1/node/claims"] = answer("true", "0");
  EXPECT_EQ(run({"claims"}), 1);
  EXPECT_EQ(changed(), "");
  EXPECT_EQ(terminal.printed, "directory\tyes\t9\t2\t7\t\n");
  EXPECT_NE(terminal.complained.find("2 unclaimed of 9"), std::string::npos) << terminal.complained;
  EXPECT_EQ(run({"claims", "--again"}), 0) << terminal.complained;
  EXPECT_EQ(changed(), "POST https://h/api/v1/node/claims ");
  EXPECT_EQ(terminal.printed, "directory\tyes\t9\t0\t7\t\n");
}

TEST_F(CliNode, ARefillIsDoneOnlyWhenItIsComplete) {
  for (const bool complete : {true, false}) {
    const std::string missing = complete ? "0" : "1";
    pages["POST https://h/api/v1/node/refill"] =
        R"({"node":")" + node + R"(","complete":)" + (complete ? "true" : "false") + R"(,"named":5,"held":3,"fetched":1,"missing":)" + missing +
        R"(,"unvisited":0,"unlisted":0,"spaces":[{"name":"directory","finished":true,"named":5,"held":3,"fetched":1,)" + R"("missing":)" + missing +
        R"(,"unvisited":0,"unlisted":0,"missing_objects":[],"unlisted_packs":[],)" + head + R"(,"why":""}]})";
    EXPECT_EQ(run({"refill"}), complete ? 0 : 1);
    EXPECT_EQ(changed(), "POST https://h/api/v1/node/refill ");
    EXPECT_EQ(terminal.printed, "directory\tyes\t5\t3\t1\t" + missing + "\t0\t0\t\n");
  }
}

TEST_F(CliNode, ARepositorysCopiesAreCountedByItsId) {
  const std::string id(32, 'c');
  pages["GET https://h/api/v1/repos/ada/engine"] = R"({"id":")" + id + "\"}";
  const auto census = "GET https://h/api/v1/repos/" + id + "/copies";
  const auto answer = [&](const std::string& complete, const std::string& few) {
    return R"({"repository":")" + id + R"(","complete":)" + complete + R"(,"short":)" + few + R"(,"objects":[{"id":")" + object +
           R"(","kind":"pack_piece","wanted":2,"held":2,"holders":[")" + node + "\",\"" + peer +
           R"("],"unanswered":[],"absent":[],"owed":false}],"uncounted":[],"unknown":[],"next":null,)" + head + "}";
  };
  pages[census] = answer("true", "0");
  EXPECT_EQ(run({"copies", "ada/engine"}), 0) << terminal.complained;
  EXPECT_EQ(terminal.printed, object + "\tpack_piece\t2\t2\t" + node + "," + peer + "\t\t\tno\n");
  pages[census] = answer("true", "1");
  EXPECT_EQ(run({"copies", "ada/engine"}), 1) << "too few copies";
  pages[census] = answer("false", "0");
  EXPECT_EQ(run({"copies", "ada/engine"}), 1) << "a count that stopped early shows nothing";
  EXPECT_NE(terminal.complained.find("NOT finished"), std::string::npos) << terminal.complained;
  pages["GET https://h/api/v1/repos/ada/engine"] = R"({"id":"../users"})";
  EXPECT_EQ(run({"copies", "ada/engine"}), 1);
  EXPECT_EQ(requester.asked.size(), 1u) << "an id that is none goes into no path";
}

struct CliNodeCensus : CliNode {
  const std::string id = std::string(32, 'c');
  const std::string census = "GET https://h/api/v1/repos/" + id + "/copies";
  const std::string first = "1.p." + std::string(64, 'd') + "..1";
  const std::string second = "1.p." + std::string(64, 'd') + "..2";
  CliNodeCensus() { pages["GET https://h/api/v1/repos/ada/engine"] = R"({"id":")" + id + "\"}"; }
  // A page of one piece, `o`, with what it ends on.
  std::string page(char o, const std::string& complete, const std::string& unknown, const std::string& next, int generation = 7) const {
    return R"({"repository":")" + id + R"(","complete":)" + complete + R"(,"short":0,"objects":[{"id":")" + std::string(64, o) +
           R"(","kind":"pack_piece","wanted":2,"held":2,"holders":[")" + node + "\",\"" + peer + R"("],"unanswered":[],"absent":[],"owed":false}],)" +
           R"("uncounted":[],"unknown":[)" + unknown + R"(],"next":)" + (next.empty() ? "null" : "\"" + next + "\"") + R"(,"head":{"generation":)" +
           std::to_string(generation) + R"(,"hash":")" + std::string(64, '1') + "\"}}";
  }
  std::string unknown_piece() const { return R"({"id":")" + std::string(64, '9') + R"(","kind":"pack_piece"})"; }
  std::string row(char o) const { return std::string(64, o) + "\tpack_piece\t2\t2\t" + node + "," + peer + "\t\t\tno\n"; }
};

TEST_F(CliNodeCensus, ACensusOfManyPagesIsFollowedToItsEndAndCountedAsOne) {
  pages[census] = page('e', "false", "", first);
  pages[census + "?after=" + first] = page('f', "true", "", "");
  EXPECT_EQ(run({"copies", "ada/engine"}), 0) << terminal.complained;
  EXPECT_EQ(terminal.printed, row('e') + row('f'));
  EXPECT_EQ(requester.asked.size(), 3u) << "the name, then two pages";
  EXPECT_EQ(run({"copies", "ada/engine", "--json", "objects"}), 0) << terminal.complained;
  EXPECT_NE(terminal.printed.find(std::string(64, 'e')), std::string::npos) << terminal.printed;
  EXPECT_NE(terminal.printed.find(std::string(64, 'f')), std::string::npos) << terminal.printed;
  terminal.out_terminal = true;
  EXPECT_EQ(run({"copies", "ada/engine"}), 0) << terminal.complained;
  EXPECT_NE(terminal.printed.find("0 of 2 objects counted"), std::string::npos) << terminal.printed;
}

TEST_F(CliNodeCensus, ACountUnknownOnAnyPageIsNotAPass) {
  pages[census] = page('e', "false", unknown_piece(), first);
  pages[census + "?after=" + first] = page('f', "true", "", "");
  EXPECT_EQ(run({"copies", "ada/engine"}), 1) << "the last page was complete, the first was not";
  EXPECT_NE(terminal.complained.find("1 not known"), std::string::npos) << terminal.complained;
  EXPECT_EQ(run({"copies", "ada/engine", "--json", "unknown"}), 1);
  EXPECT_NE(terminal.printed.find(std::string(64, '9')), std::string::npos) << terminal.printed;
}

TEST_F(CliNodeCensus, AHeadThatMovedBetweenPagesIsSaid) {
  pages[census] = page('e', "false", "", first, 7);
  pages[census + "?after=" + first] = page('f', "true", "", "", 8);
  terminal.out_terminal = true;
  EXPECT_EQ(run({"copies", "ada/engine"}), 0) << terminal.complained;
  EXPECT_NE(terminal.printed.find("the repository changed while it was counted (generation 7 to 8)"), std::string::npos) << terminal.printed;
}

TEST_F(CliNodeCensus, APageThatFailsStopsTheCensusAndSaysWhere) {
  pages[census] = page('e', "false", "", first);
  EXPECT_EQ(run({"copies", "ada/engine"}), 1) << "the second page is not found";
  EXPECT_NE(terminal.complained.find("stopped after 1 page at " + first), std::string::npos) << terminal.complained;
  // Not finished, and no next: the forge could not make the page, and says from where.
  const auto again = census + "?after=" + first;
  pages[again] = R"({"error":{"code":"unavailable","message":"the copy census did not finish: no page could be made at pack )" + std::string(64, 'd') + "\"}}";
  statuses[again] = 503;
  EXPECT_EQ(run({"copies", "ada/engine"}), 1);
  EXPECT_NE(terminal.complained.find("stopped after 1 page at " + first), std::string::npos) << terminal.complained;
  EXPECT_NE(terminal.complained.find("at pack " + std::string(64, 'd')), std::string::npos) << terminal.complained;
}

TEST_F(CliNodeCensus, ANextThatIsNoStepOnIsNotFollowed) {
  pages[census] = page('e', "false", "", first);
  pages[census + "?after=" + first] = page('f', "false", "", first);
  EXPECT_EQ(run({"copies", "ada/engine"}), 1) << "a page that names itself as the next";
  EXPECT_EQ(requester.asked.size(), 3u);
  EXPECT_NE(terminal.complained.find("named the page it answered as the next"), std::string::npos) << terminal.complained;
  for (const std::string wrong : {std::string("../users"), std::string("1.p.D..1"), std::string("1.p.d..1&x=y"), std::string(161, 'a')}) {
    pages[census] = page('e', "false", "", wrong);
    EXPECT_EQ(run({"copies", "ada/engine"}), 1) << wrong;
    EXPECT_EQ(requester.asked.size(), 2u) << "a next that is no cursor goes into no path: " << wrong;
  }
  pages[census] = page('e', "false", "", first);
  pages[census + "?after=" + first] = page('f', "false", "", second);
  pages[census + "?after=" + second] = page('g', "false", "", first);
  EXPECT_EQ(run({"copies", "ada/engine"}), 1) << "a next that goes back to a page already read";
  EXPECT_EQ(requester.asked.size(), 4u);
}

TEST_F(CliNode, AnAnswerThatIsNoCheckIsNotAPass) {
  for (const std::string body :
       {"{}", "[]", "nonsense", R"({"node":"a","complete":true})", R"({"node":"a","complete":"true","named":0,"unclaimed":0,"spaces":[]})"}) {
    pages["GET https://h/api/v1/node/claims"] = body;
    EXPECT_EQ(run({"claims"}), 1) << body;
    EXPECT_EQ(terminal.printed, "") << body;
  }
  pages.clear();
  EXPECT_EQ(run({"claims"}), 1) << "a forge that tells no administrator so";
}

}  // namespace
}  // namespace ilmarinen::cli
