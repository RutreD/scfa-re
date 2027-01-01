// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// A script of the simulation can ask for the time of the computer, to print how long something took. Each player's
// computer has another one, so whatever follows from it in the game takes the players out of step:
// https://github.com/Draiget/scfa-re/blob/master/docs/platforms/system/time.md#clock-in-a-script
#include "Rules.h"

using namespace rules;

namespace
{
  constexpr std::string_view kClock = "GetSystemTimeSecondsOnlyForProfileUse";

  /**
   * Each place where a script that we ship asks for the time of the computer. None of them measures anything.
   */
  Breaches ClocksInScripts(
    const Texts& texts
  )
  {
    Breaches breaches;
    for (const auto& [file, text] : texts) {
      if (!file.ends_with(".lua")) {
        continue;
      }
      for (std::size_t at = text.find(kClock); at != std::string::npos; at = text.find(kClock, at + kClock.size())) {
        const std::size_t begin = text.rfind('\n', at) + 1; // npos + 1 is 0, the start of the text
        if (std::string_view(text).substr(begin, at - begin).contains("--")) {
          continue; // a comment
        }
        breaches.push_back(
          {file,
           static_cast<int>(std::count(text.begin(), text.begin() + static_cast<std::ptrdiff_t>(at), '\n')) + 1,
           "a script asks for the time of the computer",
           "each player's computer has another one, and what follows from it in the game takes them out of step",
           "Take GetGameTick() (docs/platforms/system/time.md)"}
        );
      }
    }
    return breaches;
  }

  /**
   * The scripts that the engine brings along.
   */
  const Texts& Scripts()
  {
    static const Texts texts = [] {
      Texts all;
      Read(all, "data", std::regex(R"(.*\.lua)"));
      return all;
    }();
    return texts;
  }

  TEST(
    ClockRules,
    NoScriptOfOursReadsTheClockInTheSimulation
  )
  {
    ASSERT_GT(Scripts().size(), 100U);
    const Breaches breaches = ClocksInScripts(Scripts());
    EXPECT_TRUE(breaches.empty()) << Tell(breaches);
  }

  TEST(
    ClockRules,
    NoScriptOfOursReadsTheClockInTheSimulation_FindsEachMistake
  )
  {
    const std::string clock(kClock);
    Texts planted = Scripts();
    planted["data/lua/sim/Planted.lua"] = "local one = 1\nif " + clock + "() > 5 then one = 2 end\n";
    ExpectFound(ClocksInScripts, planted, "data/lua/sim/Planted.lua", "asks for the time of the computer");
    const Breaches breaches = ClocksInScripts(planted);
    ASSERT_EQ(breaches.size(), 1U) << Tell(breaches);
    EXPECT_EQ(breaches[0].file, "data/lua/sim/Planted.lua");
    EXPECT_EQ(breaches[0].line, 2);
    EXPECT_EQ(ClocksInScripts({{"data/a.lua", "local clock = " + clock}}).size(), 1U) << "a second name for it";
    EXPECT_TRUE(ClocksInScripts({{"data/a.lua", "-- " + clock + "() is for measurements\n"}}).empty());
    EXPECT_TRUE(ClocksInScripts({{"data/a.txt", clock}}).empty());
  }
} // namespace
