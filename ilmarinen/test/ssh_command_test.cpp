//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The command git's SSH transport sends (gitprotocol-pack, "SSH Transport"):
// git's connect.c runs "<program> <path>" with the path quoted by quote.c's
// sq_quote, which wraps it in single quotes and writes a quote or "!" inside
// as '\'' and '\!'. Plan TODO/2026-12-07-ssh.md, "The helper": the command
// forms, with and without "/", and anything else refused.

#include <gtest/gtest.h>

#include <string>

#include "ilmarinen/ssh/command.h"

namespace ilmarinen::ssh {
namespace {

Command command(Service service, std::string owner, std::string repo) { return Command{service, std::move(owner), std::move(repo)}; }

TEST(SshCommand, ScpLikeRemoteHasNoLeadingSlash) {
  // git@host:owner/repo.git
  EXPECT_EQ(parse_command("git-upload-pack 'owner/repo.git'"), command(Service::upload_pack, "owner", "repo.git"));
  EXPECT_EQ(parse_command("git-receive-pack 'owner/repo.git'"), command(Service::receive_pack, "owner", "repo.git"));
}

TEST(SshCommand, SshUrlHasALeadingSlash) {
  // ssh://git@host/owner/repo
  EXPECT_EQ(parse_command("git-upload-pack '/owner/repo'"), command(Service::upload_pack, "owner", "repo"));
  EXPECT_EQ(parse_command("git-receive-pack '/owner/repo.git'"), command(Service::receive_pack, "owner", "repo.git"));
}

TEST(SshCommand, ATrailingSlashIsPassedOver) {
  EXPECT_EQ(parse_command("git-upload-pack 'owner/repo.git/'"), command(Service::upload_pack, "owner", "repo.git"));
}

TEST(SshCommand, TheProgramMayHaveASpaceForItsDash) {
  EXPECT_EQ(parse_command("git upload-pack 'owner/repo'"), command(Service::upload_pack, "owner", "repo"));
  EXPECT_EQ(parse_command("git receive-pack 'owner/repo'"), command(Service::receive_pack, "owner", "repo"));
}

TEST(SshCommand, SqQuotedQuoteAndBangAreDequoted) {
  // sq_quote writes ' as '\'' and ! as '\!'.
  EXPECT_EQ(parse_command(R"(git-upload-pack 'own'\''er/re'\!'po')"), command(Service::upload_pack, "own'er", "re!po"));
  EXPECT_EQ(parse_command(R"(git-upload-pack ''\''owner/repo')"), command(Service::upload_pack, "'owner", "repo"));
}

TEST(SshCommand, SpacesInsideTheQuotesAreThePath) {
  EXPECT_EQ(parse_command("git-upload-pack 'my owner/my repo'"), command(Service::upload_pack, "my owner", "my repo"));
}

TEST(SshCommand, OtherProgramsAreRefused) {
  for (const auto* text : {"git-upload-archive 'owner/repo'", "git-upload-packx 'owner/repo'", "upload-pack 'owner/repo'", "git  upload-pack 'owner/repo'",
                           "Git-upload-pack 'owner/repo'", "sh -c 'id'", "git-upload-pack", "git-upload-pack ", "", "git-receive-pack\t'owner/repo'"}) {
    SCOPED_TRACE(text);
    EXPECT_THROW(parse_command(text), CommandRefused);
  }
}

TEST(SshCommand, APathNotQuotedAsSqQuoteQuotesItIsRefused) {
  for (const auto* text : {"git-upload-pack owner/repo", "git-upload-pack 'owner/repo", "git-upload-pack \"owner/repo\"", "git-upload-pack 'owner/repo' x",
                           "git-upload-pack 'owner/repo' ", "git-upload-pack 'owner'/repo", R"(git-upload-pack 'own'\x'er/repo')",
                           R"(git-upload-pack 'own'\'er/repo')", "git-upload-pack  'owner/repo'"}) {
    SCOPED_TRACE(text);
    EXPECT_THROW(parse_command(text), CommandRefused);
  }
}

TEST(SshCommand, APathOfOtherThanTwoSegmentsIsRefused) {
  for (const auto* text : {"git-upload-pack 'repo'", "git-upload-pack '/repo'", "git-upload-pack 'a/b/c'", "git-upload-pack '/'", "git-upload-pack ''",
                           "git-upload-pack '//owner/repo'", "git-upload-pack 'owner//repo'", "git-upload-pack 'owner/repo//'", "git-upload-pack '/owner/'"}) {
    SCOPED_TRACE(text);
    EXPECT_THROW(parse_command(text), CommandRefused);
  }
}

TEST(SshCommand, DotSegmentsAreRefused) {
  for (const auto* text : {"git-upload-pack '../repo'", "git-upload-pack 'owner/..'", "git-upload-pack './repo'", "git-upload-pack 'owner/.'"}) {
    SCOPED_TRACE(text);
    EXPECT_THROW(parse_command(text), CommandRefused);
  }
}

TEST(SshCommand, ControlBytesAreRefused) {
  static constexpr char with_nul[] = "git-upload-pack 'owner/re\0po'";
  for (const std::string& text : {std::string("git-upload-pack 'owner/re\npo'"), std::string(with_nul, sizeof(with_nul) - 1),
                                  std::string("git-upload-pack 'owner/re\x7fpo'"), std::string("git-upload-pack 'owner/re\tpo'")}) {
    SCOPED_TRACE(text);
    EXPECT_THROW(parse_command(text), CommandRefused);
  }
}

TEST(SshCommand, ACommandLongerThanItsLimitIsRefused) {
  const std::string text = "git-upload-pack 'owner/" + std::string(100, 'r') + "'";
  EXPECT_NO_THROW(parse_command(text, CommandLimits{text.size()}));
  EXPECT_THROW(parse_command(text, CommandLimits{text.size() - 1}), CommandRefused);
}

TEST(SshCommand, TheRefusalNeverEchoesTheCommand) {
  try {
    parse_command("git-upload-archive 'secret-owner/secret-repo'");
    FAIL() << "not refused";
  } catch (const CommandRefused& refused) {
    EXPECT_EQ(std::string(refused.what()).find("secret"), std::string::npos);
  }
}

}  // namespace
}  // namespace ilmarinen::ssh
