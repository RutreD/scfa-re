// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// tools/sampler: what the samples of `scfa perf` on Windows say about each function.
#include <cstdint>
#include <string>

#include <gtest/gtest.h>

#include "../../tools/sampler/Calls.h"

namespace
{
  using namespace scfa::sampler;

  [[nodiscard]] Profile Read(
    const std::string& folded
  )
  {
    Profile profile;
    EXPECT_EQ(profile.Read(folded), 0U);
    return profile;
  }

  [[nodiscard]] Calls::Share ShareOf(
    Profile& profile,
    const std::string& thread,
    const std::string& function
  )
  {
    return profile.threads.at(thread).Functions()[profile.names.NumberOf(function)];
  }

  TEST(
    SamplerCalls,
    EachFunctionHasItsOwnTimeAndThatOfWhatItCalls
  )
  {
    Profile profile =
      Read("t;main;Beat;Path 3\nt;main;Beat 1\nt;main;Draw;Path 4\nt;main;ntdll.dll!NtWaitForSingleObject 2\n");
    const Calls& calls = profile.threads.at("t");
    EXPECT_EQ(calls.Samples(), 10U);
    EXPECT_EQ(ShareOf(profile, "t", "Beat").self, 1U);
    EXPECT_EQ(ShareOf(profile, "t", "Beat").whole, 4U);
    EXPECT_EQ(ShareOf(profile, "t", "Path").self, 7U);
    EXPECT_EQ(ShareOf(profile, "t", "main").whole, 10U);

    const std::string top = TopText(profile.names, calls, 1);
    EXPECT_EQ(
      top,
      "10 samples, 20.0 % of them waits\n-- in the function itself\n 70.00 % Path\n-- with what each calls\n100.00 % "
      "main\n"
    );
    EXPECT_EQ(
      SplitText(profile.names, calls, "Beat", false, 9),
      "Beat: 40.00 % of the thread\n 30.00 %,  75.0 % of it: Path\n 10.00 %,  25.0 % of it: <itself>\n"
    );
    EXPECT_EQ(
      SplitText(profile.names, calls, "Path", true, 9),
      "Path: 70.00 % of the thread\n 40.00 %,  57.1 % of it: Draw\n 30.00 %,  42.9 % of it: Beat\n"
    );
    EXPECT_EQ(
      SplitText(profile.names, calls, "main", true, 9),
      "main: 100.00 % of the thread\n100.00 %, 100.0 % of it: <nobody>\n"
    );
    EXPECT_EQ(SplitText(profile.names, calls, "Gone", true, 9), "Gone: 0.00 % of the thread\n");
  }

  /**
   * a calls b, which calls a again: the time of the inner a is in that of the outer one already.
   */
  TEST(
    SamplerCalls,
    AFunctionThatCallsItselfCountsOnce
  )
  {
    Profile profile = Read("t;a;b;a;c 5\nt;a 1\n");
    EXPECT_EQ(ShareOf(profile, "t", "a").whole, 6U);
    EXPECT_EQ(ShareOf(profile, "t", "a").self, 1U);
    EXPECT_EQ(
      SplitText(profile.names, profile.threads.at("t"), "a", false, 9),
      "a: 100.00 % of the thread\n 83.33 %,  83.3 % of it: b\n 16.67 %,  16.7 % of it: <itself>\n"
    );
  }

  TEST(
    SamplerCalls,
    WhatIsWrittenIsReadBack
  )
  {
    const std::string folded = "main;WinMain;Draw 2\nmain;WinMain;std::map<int, int>::find 1\nsim;Run 7\n";
    EXPECT_EQ(Read(folded).Folded(), folded);

    Profile twice = Read(folded);
    twice.threads["sim"].Add(Read("sim;Run 3\n").threads.at("sim")); // the same first function in both
    EXPECT_EQ(twice.threads.at("sim").Samples(), 10U);

    Profile odd;
    const std::uint32_t operators[] = {odd.names.NumberOf("operator;")};
    odd.threads["t"].Add(operators);
    EXPECT_EQ(odd.Folded(), "t;operator, 1\n");

    EXPECT_EQ(Profile().Read("t;a 1\n\nt;a b\n"), 3U);
    EXPECT_EQ(Profile().Read("t 1\n"), 1U);
    EXPECT_EQ(Profile().Read("t;a 0\n"), 1U);
  }

  TEST(
    SamplerCalls,
    TheThreadsOfTheWindowAndTheSimulationAreFound
  )
  {
    const auto role = [](const std::string& folded) {
      const Profile profile = Read(folded);
      return std::string(RoleOf(profile.names, profile.threads.at("t")));
    };
    EXPECT_EQ(role("t;Start;WinMain;Draw 5\n"), "main");
    EXPECT_EQ(role("t;Start;Work;moho::Sim::AdvanceBeat;Path 5\nt;Start;Work;Wait 50\n"), "sim");
    EXPECT_EQ(role("t;Start;Work 5\n"), "");
    // Headless plays the simulation where its main() runs.
    EXPECT_EQ(role("t;Start;main;moho::Sim::AdvanceBeat 5\nt;Start;main;Load 1\n"), "sim");
  }
} // namespace
