// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// A test that is left out on one system, or under a sanitizer, says why: with the issue that brings it back, or with
// what makes it impossible there. Else a fault hides behind a green line, and nobody looks for it again.

#include "Rules.h"

#include <string_view>
#include <utility>

using namespace rules;

namespace
{
  /**
   * Whether a line is empty or a comment, also one within a block.
   */
  bool SaysNothing(
    std::string_view line
  )
  {
    line.remove_prefix(std::min(line.find_first_not_of(" \t"), line.size()));
    if (line.starts_with("/*")) {
      const std::size_t end = line.find("*/", 2);
      return end == line.npos || line.find_first_not_of(" \t\r", end + 2) == line.npos;
    }
    return line.empty() || line.starts_with("//") || line.starts_with("* ") || line.starts_with("*/") || line == "*";
  }

  /**
   * Each GTEST_SKIP that stands directly behind an `#if` with a system or a sanitizer, without an issue or a reason.
   */
  Breaches SkipsWithoutAReason(
    const Texts& texts
  )
  {
    static const std::regex condition(R"(^\s*#\s*(if|elif)\b.*(SCFA_PLATFORM_|SCFA_ARCH_|_sanitizer))");
    static const std::regex reason(R"(https://github\.com/Draiget/scfa-re/issues/\d+|"cannot work here: [^"]{20,})");
    Breaches breaches;
    for (const auto& [file, text] : texts) {
      bool decided = false; // the last line that is no comment was such an #if
      const auto lines = Lines(text);
      for (std::size_t at = 0; at < lines.size(); ++at) {
        const auto& [number, line] = lines[at];
        if (SaysNothing(line)) {
          continue;
        }
        const bool here = std::exchange(decided, std::regex_search(line, condition));
        if (here && line.contains("GTEST_SKIP()")) {
          std::string words;
          for (std::size_t next = at; next < lines.size(); ++next) {
            words += lines[next].second;
            if (lines[next].second.ends_with(";")) {
              break;
            }
          }
          if (!std::regex_search(words, reason)) {
            breaches.push_back(
              {file,
               number,
               "a test is left out on a system or under a sanitizer without its reason",
               "a fault can hide behind it, and nobody brings the test back",
               "Name the open issue that cures it, or write \"cannot work here: \" and what makes it impossible"}
            );
          }
        }
      }
    }
    return breaches;
  }

  const Texts& Tests()
  {
    static const Texts texts = [] {
      Texts all;
      Read(all, "tests", std::regex(R"(.*\.(cpp|h|inl))"));
      std::erase_if(all, [](const auto& one) {
        return one.first.starts_with("tests/launch/"); // whose texts are examples
      });
      return all;
    }();
    return texts;
  }

  TEST(
    SkipRules,
    ATestThatIsLeftOutSaysWhy
  )
  {
    const Breaches breaches = SkipsWithoutAReason(Tests());
    EXPECT_TRUE(breaches.empty()) << Tell(breaches);
  }

  TEST(
    SkipRules,
    ATestThatIsLeftOutSaysWhy_FindsEachMistake
  )
  {
    const std::string file = "tests/core/HeapTests.cpp";
    const auto with = [&](const std::string& text) {
      Texts texts = Tests();
      texts[file] += text;
      return texts;
    };
    const std::string what = "without its reason";
    const std::string mac = "#if SCFA_PLATFORM_MACOS\n";
    ExpectFound(SkipsWithoutAReason, with(mac + "  GTEST_SKIP();\n#endif\n"), file, what);
    ExpectFound(SkipsWithoutAReason, with(mac + "  GTEST_SKIP() << \"red here\";\n#endif\n"), file, what);
    ExpectFound(SkipsWithoutAReason, with(mac + "  GTEST_SKIP() << \"cannot work here: no\";\n#endif\n"), file, what);
    ExpectFound(
      SkipsWithoutAReason, with("#if __has_feature(thread_sanitizer)\n  GTEST_SKIP()\n    << 1;\n#endif\n"), file, what
    );
    for (const std::string between : {"  // why\n", "  /* why */\n", "  /**\n   * Why.\n   *\n   */\n", "\n"}) {
      ExpectFound(SkipsWithoutAReason, with(mac + between + "  GTEST_SKIP();\n#endif\n"), file, what);
    }
    ExpectFound(SkipsWithoutAReason, with("#if 0\n#elif SCFA_ARCH_X86\n  GTEST_SKIP();\n#endif\n"), file, what);

    EXPECT_TRUE(SkipsWithoutAReason(with("  GTEST_SKIP() << \"no screen\";\n")).empty());
    EXPECT_TRUE(
      SkipsWithoutAReason(
        with(mac + "  GTEST_SKIP() << \"x: https://github.com/Draiget/scfa-re/issues/822\";\n#endif\n  GTEST_SKIP();\n")
      )
        .empty()
    );
  }

  constexpr auto kRaces = "cmake/launch/commands/test/races.cmake";

  /**
   * The tests that `scfa test races` leaves out by name, without a word on them in the comment above the list.
   */
  Breaches LeftOutOfTheRacesUnsaid(
    const Texts& texts
  )
  {
    constexpr std::string_view kList = "set(SCFA_TESTS_OF_ONE_THREAD ";
    std::string comment;
    std::string list;
    for (const auto& [number, line] : Lines(texts.at(kRaces))) {
      if (line.starts_with(kList) || !list.empty()) {
        list += (list.empty() ? line.substr(kList.size()) : line) + ' '; // it may go on in the next line
        if (const std::size_t end = list.find(')'); end != std::string::npos) {
          list.resize(end);
          break;
        }
        continue;
      }
      comment = line.starts_with("#") ? comment + line + '\n' : "";
    }
    if (list.empty()) {
      return {{kRaces, 1, "SCFA_TESTS_OF_ONE_THREAD is gone", "this rule reads nothing", "Name the new list here"}};
    }
    Breaches breaches;
    std::istringstream names(list);
    for (std::string name; names >> name;) {
      if (!comment.contains("- `" + name + "`: ")) {
        breaches.push_back(
          {kRaces,
           1,
           "the race tests leave out " + name + " without its reason",
           "a race in it stays unseen, and nobody knows that it was passed over",
           "Write \"# - `" + name + "`: \" and why it has nothing to find above the list, or take it out of the list"}
        );
      }
    }
    return breaches;
  }

  TEST(
    SkipRules,
    TheRaceTestsSayWhatTheyLeaveOut
  )
  {
    Texts texts = Checkout();
    const Breaches breaches = LeftOutOfTheRacesUnsaid(texts);
    EXPECT_TRUE(breaches.empty()) << Tell(breaches);
    std::string& races = texts[kRaces];
    races = std::regex_replace(races, std::regex(R"(\(SCFA_TESTS_OF_ONE_THREAD )"), "(SCFA_TESTS_OF_ONE_THREAD jobs ");
    ExpectFound(LeftOutOfTheRacesUnsaid, texts, kRaces, "the race tests leave out jobs without its reason");
    races = std::regex_replace(
      races, std::regex(R"(\(SCFA_TESTS_OF_ONE_THREAD jobs )"), "(SCFA_TESTS_OF_ONE_THREAD math_dump\n  core "
    );
    ExpectFound(LeftOutOfTheRacesUnsaid, texts, kRaces, "the race tests leave out core without its reason");
  }

  /**
   * The game's effect files are not ours, so a machine may lack them, and some machine has to have them
   * (https://github.com/Draiget/scfa-re/issues/1271).
   */
  constexpr const char* kReader = "tests/StockEffects.h";
  constexpr const char* kWorkflow = ".github/workflows/linux-client.yml";

  Breaches EffectFilesMissedInSilence(
    const Texts& texts
  )
  {
    Breaches breaches;
    for (const auto& [file, text] : texts) {
      if (file.starts_with("tests/") && !file.starts_with("tests/launch/") && file != kReader) {
        if (const std::size_t at = text.find("STOCK_FX_DIR\")"); at != std::string::npos) {
          breaches.push_back(
            {file,
             1 + static_cast<int>(std::count(text.begin(), text.begin() + static_cast<std::ptrdiff_t>(at), '\n')),
             "a test looks for the game's effect files itself",
             "it can pass without them, or with one that is missing",
             "Take them with stock_effects::Read (tests/StockEffects.h)"}
          );
        } else if (
          text.contains("stock_effects::Read") && !text.contains("stock_effects::kNoFolder") &&
          !text.contains("RunStock")
        ) { // the parts of a program that LightCollectorTests.cpp starts
          breaches.push_back(
            {file,
             1,
             "a test with the game's effect files does not say that it was skipped",
             "without the files it would count as passed",
             "GTEST_SKIP() << stock_effects::kNoFolder, or return stock_effects::kSkipped"}
          );
        }
      }
    }
    if (
      const auto workflow = texts.find(kWorkflow);
      workflow == texts.end() || !workflow->second.contains("SCFA_STOCK_FX_DIR=")
    ) {
      breaches.push_back(
        {kWorkflow,
         1,
         "no workflow has the game's effect files",
         "the tests that need them would be skipped on every machine",
         "Fetch them and set SCFA_STOCK_FX_DIR before ctest"}
      );
    }
    return breaches;
  }

  TEST(
    SkipRules,
    TheGamesEffectFilesAreNeverMissedInSilence
  )
  {
    Texts texts;
    Read(texts, "tests", std::regex(R"(.*\.(cpp|h))"));
    Read(texts, ".github/workflows", std::regex(R"(.*\.yml)"));
    ASSERT_TRUE(texts.contains(kReader));
    const Breaches breaches = EffectFilesMissedInSilence(texts);
    EXPECT_TRUE(breaches.empty()) << Tell(breaches);
  }

  TEST(
    SkipRules,
    TheGamesEffectFilesAreNeverMissedInSilence_FindsEachMistake
  )
  {
    const std::string file = "tests/water/WaterTests.cpp";
    const Texts right{{kWorkflow, "echo \"SCFA_STOCK_FX_DIR=x\""}};
    const auto with = [&right, &file](const char* const text) {
      Texts texts = right;
      texts[file] = text;
      return texts;
    };
    EXPECT_TRUE(EffectFilesMissedInSilence(right).empty());
    ExpectFound(EffectFilesMissedInSilence, with("std::getenv(SCFA_ENV(\"STOCK_FX_DIR\"))"), file, "itself");
    ExpectFound(EffectFilesMissedInSilence, with("stock_effects::Read(\"a.fx\")"), file, "skipped");
    ExpectFound(EffectFilesMissedInSilence, Texts{{file, ""}}, kWorkflow, "no workflow");
  }
} // namespace
