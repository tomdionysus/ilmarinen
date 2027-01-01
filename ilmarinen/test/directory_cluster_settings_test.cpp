//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The cluster-wide settings (TODO/2027-01-01-cluster-settings.md): six, each
// with the bounds and the default the node file held it to ("Limits this
// imposes": none new); an unset one is its default; a value out of its
// bounds, of the other form, or a public URL that is not an https origin,
// is refused naming the setting, and so is a name that is not one.

#include <gtest/gtest.h>

#include <map>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "ilmarinen/directory/cluster_settings.h"

namespace ilmarinen::directory {
namespace {

TEST(ClusterSettings, TheSixAreFoundByName) {
  for (const auto& spec : cluster_settings) {
    const auto* found = find_setting(spec.name);
    ASSERT_NE(found, nullptr) << spec.name;
    EXPECT_EQ(found->name, spec.name);
  }
  for (const char* other : {"shards", "settings/https.idle_ms", "https.drain_grace_ms", "", "lfs.max_object_bytes "})
    EXPECT_EQ(find_setting(other), nullptr) << other;
}

TEST(ClusterSettings, AnUnsetSettingIsItsDefault) {
  const ClusterValues values = values_of({});
  EXPECT_EQ(values, ClusterValues{});
  EXPECT_EQ(values.lfs_max_object_bytes, uint64_t{2} << 30);
  // git's own bound on ls-refs' prefixes.
  EXPECT_EQ(values.ls_refs_max_prefixes, 65536u);
  EXPECT_FALSE(values.public_url);
  EXPECT_EQ(values.idle, std::chrono::milliseconds(120000));
  EXPECT_EQ(values.max_unnamed_packs, 16u);
  EXPECT_EQ(values.growth_divisor, 4u);
  for (const char* name :
       {"lfs.max_object_bytes", "ls_refs.max_prefixes", "https.idle_ms", "maintenance.index.max_unnamed_packs", "maintenance.index.growth_divisor"})
    ASSERT_NE(find_setting(name), nullptr) << name;
  EXPECT_EQ(find_setting("lfs.max_object_bytes")->number_default, values.lfs_max_object_bytes);
  EXPECT_EQ(find_setting("ls_refs.max_prefixes")->number_default, values.ls_refs_max_prefixes);
  EXPECT_EQ(find_setting("https.idle_ms")->number_default, static_cast<uint64_t>(values.idle.count()));
  EXPECT_EQ(find_setting("maintenance.index.max_unnamed_packs")->number_default, values.max_unnamed_packs);
  EXPECT_EQ(find_setting("maintenance.index.growth_divisor")->number_default, values.growth_divisor);
}

TEST(ClusterSettings, EachSetValueTakesItsPlace) {
  const std::map<std::string, SettingValue> set{
      {"lfs.max_object_bytes", uint64_t{1} << 36},
      {"ls_refs.max_prefixes", uint64_t{1}},
      {"https.public_url", std::string("https://git.example.org:8443")},
      {"https.idle_ms", uint64_t{1000}},
      {"maintenance.index.max_unnamed_packs", uint64_t{0}},
      {"maintenance.index.growth_divisor", uint64_t{1} << 20},
  };
  const auto values = values_of(set);
  EXPECT_EQ(values.lfs_max_object_bytes, uint64_t{1} << 36);
  EXPECT_EQ(values.ls_refs_max_prefixes, 1u);
  EXPECT_EQ(values.public_url, "https://git.example.org:8443");
  EXPECT_EQ(values.idle, std::chrono::milliseconds(1000));
  EXPECT_EQ(values.max_unnamed_packs, 0u);
  EXPECT_EQ(values.growth_divisor, uint32_t{1} << 20);
}

TEST(ClusterSettings, AValueOutOfBoundsOrOfTheOtherFormIsRefusedNamingTheSetting) {
  const std::vector<std::pair<std::string, SettingValue>> refused{
      {"lfs.max_object_bytes", uint64_t{0}},
      {"lfs.max_object_bytes", (uint64_t{1} << 36) + 1},
      {"ls_refs.max_prefixes", (uint64_t{1} << 20) + 1},
      {"https.idle_ms", uint64_t{999}},
      {"https.idle_ms", uint64_t{3600001}},
      {"maintenance.index.max_unnamed_packs", (uint64_t{1} << 20) + 1},
      {"maintenance.index.growth_divisor", (uint64_t{1} << 20) + 1},
  };
  for (const auto& [name, value] : refused) {
    ASSERT_NE(find_setting(name), nullptr) << name;
    const auto why = refusal(*find_setting(name), value);
    EXPECT_NE(why.find(name), std::string::npos) << name << ": " << why;
    EXPECT_THROW((void)values_of({{name, value}}), std::invalid_argument) << name;
  }
  // Every bound itself is taken.
  for (const auto& spec : cluster_settings) {
    if (spec.form != SettingForm::number) continue;
    EXPECT_EQ(refusal(spec, spec.least), "") << spec.name;
    EXPECT_EQ(refusal(spec, spec.most), "") << spec.name;
    EXPECT_NE(refusal(spec, std::string("16")), "") << spec.name << ": a text where a number belongs";
  }
  ASSERT_NE(find_setting("https.public_url"), nullptr);
  const auto& url = *find_setting("https.public_url");
  EXPECT_NE(refusal(url, uint64_t{443}), "");
  for (const char* bad : {"http://git.example.org", "https://git.example.org/x", ""}) EXPECT_NE(refusal(url, std::string(bad)), "") << bad;
  EXPECT_EQ(refusal(url, std::string("https://[2001:db8::1]:443")), "");
  EXPECT_THROW((void)values_of({{"https.drain_grace_ms", uint64_t{1}}}), std::invalid_argument);
}

}  // namespace
}  // namespace ilmarinen::directory
