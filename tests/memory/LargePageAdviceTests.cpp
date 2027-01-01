// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later

// When memory is asked for in pages of 2 MB, and when a first write to it may wait
// (scfa/core/memory/LargePageAdvice.h).

#include "scfa/core/memory/LargePageAdvice.h"

#include <gtest/gtest.h>

#include <string_view>

TEST(
  LargePageAdvice,
  TheSystemsSettingsSayWhetherAFirstWriteMayWait
)
{
  constexpr std::string_view kSize = "2097152\n";
  constexpr std::string_view kAlways = "[always] madvise never\n";
  constexpr std::string_view kOnRequest = "always [madvise] never\n";
  constexpr std::string_view kWaitsIfAsked = "always defer defer+madvise [madvise] never\n";
  constexpr std::string_view kNeverWaits = "always [defer] defer+madvise madvise never\n";

  const scfa::LargePageRule usual = scfa::LargePageRuleOf(kAlways, kWaitsIfAsked, kSize);
  EXPECT_TRUE(usual.given && usual.unasked && !usual.waits);
  const scfa::LargePageRule everyWriteWaits =
    scfa::LargePageRuleOf(kAlways, "[always] defer defer+madvise madvise never\n", kSize);
  EXPECT_TRUE(everyWriteWaits.given && everyWriteWaits.unasked && everyWriteWaits.waits);
  const scfa::LargePageRule asked = scfa::LargePageRuleOf(kOnRequest, kWaitsIfAsked, kSize);
  EXPECT_TRUE(asked.given && !asked.unasked && asked.waits);
  EXPECT_TRUE(scfa::LargePageRuleOf(kOnRequest, "always defer [defer+madvise] madvise never\n", kSize).waits);
  const scfa::LargePageRule askedFreely = scfa::LargePageRuleOf(kOnRequest, kNeverWaits, kSize);
  EXPECT_TRUE(askedFreely.given && !askedFreely.unasked && !askedFreely.waits);

  EXPECT_FALSE(scfa::LargePageRuleOf("always madvise [never]\n", kNeverWaits, kSize).given);
  EXPECT_FALSE(scfa::LargePageRuleOf(kAlways, kNeverWaits, "536870912\n").given);
  EXPECT_FALSE(scfa::LargePageRuleOf("", "", "").given);
}
