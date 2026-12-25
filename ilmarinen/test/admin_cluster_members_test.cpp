//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The administration API's cluster list (TODO/2026-12-24-plugin-api.md; Tir
// Admin's contract, /api/v1/cluster): each member of the agreed roster once,
// its state in the contract's words, its address from its record and its
// version as it advertises it; what is not known is empty, never guessed.

#include <gtest/gtest.h>

#include <string>
#include <string_view>

#include "ilmarinen/admin/cluster_members.h"

namespace ilmarinen::admin {
namespace {

using dannan::admin::DannanMember;
using dannan::identity::NodeId;
using dannan::membership::NodeRecord;

NodeRecord record_of(uint8_t seed, std::string host, uint16_t port, std::string_view version) {
  NodeRecord record;
  record.id.bytes.fill(seed);
  record.host = std::move(host);
  record.port = port;
  if (!version.empty()) record.adverts[version_advert] = dannan::net::Bytes(version.begin(), version.end());
  return record;
}

DannanMember member_of(const NodeRecord& record, std::string state) {
  DannanMember member;
  member.id = to_string(record.id);
  member.state = std::move(state);
  return member;
}

TEST(AdminClusterMembers, AMemberIsItsRecordsAddressAndVersion) {
  const auto one = record_of(1, "192.0.2.1", 7447, "0.1.2");
  const auto two = record_of(2, "node.example.org", 7448, "0.1.1");
  // The records in another order than the members: each is found by its id.
  const auto got = cluster_members({member_of(one, "present"), member_of(two, "present")}, {two, one});
  ASSERT_EQ(got.size(), 2u);
  EXPECT_EQ(got[0].id, to_string(one.id));
  EXPECT_EQ(got[0].address, "192.0.2.1:7447");
  EXPECT_EQ(got[0].version, "0.1.2");
  EXPECT_EQ(got[1].id, to_string(two.id));
  EXPECT_EQ(got[1].address, "node.example.org:7448");
  EXPECT_EQ(got[1].version, "0.1.1");
}

TEST(AdminClusterMembers, EachStateIsOneOfTheContracts) {
  const auto record = record_of(1, "192.0.2.1", 7447, "0.1.2");
  const auto got =
      cluster_members({member_of(record, "present"), member_of(record, "draining"), member_of(record, "silent"), member_of(record, "departed")}, {record});
  ASSERT_EQ(got.size(), 4u);
  EXPECT_EQ(got[0].state, "up");
  EXPECT_EQ(got[1].state, "leaving");
  EXPECT_EQ(got[2].state, "down");
  EXPECT_EQ(got[3].state, "down");
}

TEST(AdminClusterMembers, AnIpv6HostIsBracketed) {
  const auto record = record_of(1, "2001:db8::1", 7447, "0.1.2");
  const auto got = cluster_members({member_of(record, "present")}, {record});
  ASSERT_EQ(got.size(), 1u);
  EXPECT_EQ(got[0].address, "[2001:db8::1]:7447");
}

TEST(AdminClusterMembers, WhatIsNotKnownIsEmpty) {
  const auto unknown = record_of(1, "192.0.2.1", 7447, "0.1.2");
  const auto silent_on_version = record_of(2, "192.0.2.2", 7447, "");
  // A node that takes no inbound connection may name no host.
  const auto no_host = record_of(3, "", 0, "0.1.2");
  const auto got =
      cluster_members({member_of(unknown, "silent"), member_of(silent_on_version, "present"), member_of(no_host, "present")}, {silent_on_version, no_host});
  ASSERT_EQ(got.size(), 3u);
  EXPECT_EQ(got[0].id, to_string(unknown.id));
  EXPECT_EQ(got[0].address, "");
  EXPECT_EQ(got[0].version, "");
  EXPECT_EQ(got[0].state, "down");
  EXPECT_EQ(got[1].address, "192.0.2.2:7447");
  EXPECT_EQ(got[1].version, "");
  EXPECT_EQ(got[2].address, "");
  EXPECT_EQ(got[2].version, "0.1.2");
}

}  // namespace
}  // namespace ilmarinen::admin
