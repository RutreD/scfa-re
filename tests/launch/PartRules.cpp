// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
/**
 * `scfa <do> <how> <what>` guesses nothing and says little.
 *
 * What the commands can do stands in one table, cmake/settings/parts.cmake. These rules look at the whole table, at
 * every command that a guide shows, and at how much a command prints when no person watches: each line there costs
 * whoever reads it, and an assistant pays for it again with every further step.
 *
 * docs/rules/a-command-says-what-it-does-and-guesses-nothing.md, docs/rules/a-program-prints-only-what-one-acts-on.md
 */

#include "Rules.h"

#include <algorithm>
#include <filesystem>
#include <format>
#include <fstream>
#include <future>
#include <map>
#include <optional>
#include <regex>
#include <set>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace
{
  std::string Script(
    const std::string& name
  )
  {
    return "-P \"" + (rules::kSource / "tests/launch" / name).generic_string() + "\"";
  }

  /**
   * A folder for one test's files, outside the checkout.
   */
  std::string Work(
    const std::string& name
  )
  {
    return rules::WorkFolder(name).generic_string();
  }

  std::ptrdiff_t Lines(
    const std::string& text
  )
  {
    return std::ranges::count(text, '\n');
  }

  /**
   * The commands that a text shows as code: `scfa build dev`, without those that hold a placeholder.
   */
  std::set<std::string> CommandsIn(
    const std::string& text
  )
  {
    static const std::regex shown(R"re(`(?:\./|sh \./)?scfa(?:\.cmd)? ([a-z][^`<>\n]*)`)re");
    std::set<std::string> found;
    for (std::sregex_iterator at(text.begin(), text.end(), shown), end; at != end; ++at) {
      std::string words = (*at)[1];
      if (const std::size_t dry = words.find("--dry-run"); dry != std::string::npos) {
        words.erase(dry, std::string_view("--dry-run").size());
      }
      // Which code a line is about is read before its other words: LineRules has that.
      words = std::regex_replace(words, std::regex(" with( [0-9]+)+| --trust=[a-z,]+"), "");
      if (!words.contains("...")) {
        found.insert(words.substr(0, words.find(" #")));
      }
    }
    return found;
  }

  /**
   * The commands that a script tells somebody to type: `${SCFA_COMMAND} test dev`, without those it puts together.
   */
  std::set<std::string> CommandsInMessages(
    const std::string& text
  )
  {
    static const std::regex shown(
      R"re(\$\{SCFA_COMMAND\} ((?:build|test|play|debug|perf|package)(?: -{0,2}[a-z][a-z-]*)*)(?=[^ $a-z-]| [^$a-z-]))re"
    );
    std::set<std::string> found;
    for (std::sregex_iterator at(text.begin(), text.end(), shown), end; at != end; ++at) {
      found.insert(std::regex_replace((*at)[1].str(), std::regex(" with$"), "")); // its numbers are no words
    }
    return found;
  }

  /**
   * What `scfa` answers to <words> on one of the systems, or "" when one of them runs it.
   */
  std::string Refused(
    const std::string& words
  )
  {
    std::string said;
    for (const std::string host : {"macos-arm64", "windows-x64"}) {
      said = rules::Prints("-DHOST=" + host + " " + Script("words.cmake") + " -- " + words);
      if (!said.contains("Write: ") && !said.contains("There is no")) {
        return "";
      }
    }
    return said.substr(0, said.find("\n(it ended with a failure)"));
  }
} // namespace

TEST(
  PartRules,
  EachCombinationRunsOrSaysWhy
)
{
  const std::string said = rules::Prints(Script("table.cmake"));
  EXPECT_TRUE(std::regex_match(said, std::regex(R"(\n?[1-9][0-9]{3} combinations\n)")))
    << said
    << "\nGive each a row in cmake/settings/parts.cmake: what is built, `yes`, or \"-- <reason>\". Why: "
       "docs/rules/a-command-says-what-it-does-and-guesses-nothing.md";
}

TEST(
  PartRules,
  EachCombinationRunsOrSaysWhy_FindsEachWay
)
{
  const auto planted = [](const std::string& code) {
    return rules::Prints("\"-DPLANT=" + code + "\" " + Script("table.cmake"));
  };
  EXPECT_TRUE(planted("scfa_part(moon x)").contains("no cell: build dev moon"));
  EXPECT_TRUE(planted("scfa_how(slow x)").contains("no cell: test slow game"));
  EXPECT_TRUE(planted("scfa_cells(build game HOW dev ELSE yes)").contains("two cells: build dev game"));
  EXPECT_TRUE(planted("scfa_cells(build moon HOW dev ELSE yes)").contains("no part moon"));
}

TEST(
  PartRules,
  EachWrittenCommandRuns
)
{
  std::set<std::string> commands;
  std::vector<std::filesystem::path> guides{rules::kSource / "README.md", rules::kSource / "CONTRIBUTING.md"};
  for (const auto& entry : std::filesystem::recursive_directory_iterator(rules::kSource / "docs")) {
    if (entry.path().extension() == ".md") {
      guides.push_back(entry.path());
    }
  }
  for (const std::filesystem::path& guide : guides) {
    std::ifstream file(guide);
    const std::string text(std::istreambuf_iterator<char>(file), {});
    commands.merge(CommandsIn(text));
  }
  for (const auto& entry : std::filesystem::recursive_directory_iterator(rules::kSource / "cmake" / "launch")) {
    if (entry.path().extension() == ".cmake") {
      std::ifstream file(entry.path());
      const std::string text(std::istreambuf_iterator<char>(file), {});
      commands.merge(CommandsInMessages(text));
    }
  }
  EXPECT_GT(commands.size(), 40U);
  // Each is a program that only reads: as many at a time as this computer has threads.
  std::vector<std::pair<std::string, std::future<std::string>>> running;
  const std::size_t threads = std::max(1U, std::thread::hardware_concurrency());
  const auto end = [&] {
    EXPECT_EQ(running.front().second.get(), "") << "A guide shows `scfa " << running.front().first << "`.";
    running.erase(running.begin());
  };
  for (const std::string& words : commands) {
    if (running.size() >= threads) {
      end();
    }
    running.emplace_back(words, std::async(std::launch::async, Refused, words));
  }
  while (!running.empty()) {
    end();
  }
}

TEST(
  PartRules,
  EachWrittenCommandRuns_FindsOneThatDoesNot
)
{
  EXPECT_EQ(
    CommandsIn("`scfa build <how>`, `./scfa test dev server # x` and `scfa.cmd play --dry-run dev`").size(), 2U
  );
  EXPECT_EQ(
    CommandsInMessages("\"${SCFA_COMMAND} test replays dev\" ${SCFA_COMMAND} test ${how} ${SCFA_COMMAND} play dev."),
    (std::set<std::string>{"test replays dev", "play dev"})
  );
  EXPECT_NE(Refused("test replays dev"), "");
  EXPECT_NE(Refused("perf release"), "");
  EXPECT_NE(Refused("build dev moon"), "");
  EXPECT_NE(Refused("fly"), "");
  EXPECT_EQ(Refused("test dev server -R x"), "");
  // A match on a server of one's own (issue #977).
  EXPECT_EQ(Refused("play dev server --ais 0"), "");
  EXPECT_EQ(Refused("play dev server --ais 15 --map scmp_009"), "");
}

/**
 * "Only these again: ..." stands under a build that failed, so it has to be a line that runs and makes the same build.
 */
TEST(
  PartRules,
  ABuildThatFailedNamesALineThatRuns
)
{
  for (const std::string host : {"macos-arm64", "linux-x64", "windows-x64"}) {
    const std::string said = rules::Prints("-DHOST=" + host + " " + Script("again.cmake"));
    EXPECT_TRUE(said.contains("memory: test memory -N\n") && !said.contains("(it ended with a failure)"))
      << host << "\n"
      << said;
  }
}

TEST(
  PartRules,
  OnlyListingTheTestsKeepsTheCountsOfCoverage
)
{
  const std::string script =
    "-DSCFA_HOST=linux-x64 " + Script("../../cmake/launch/scfa.cmake") + " -- --dry-run test coverage";
  EXPECT_TRUE(rules::Prints(script).contains("tmp/coverage/raw"));
  for (const std::string lists : {" -N", " --show-only=json-v1"}) {
    const std::string said = rules::Prints(script + lists);
    EXPECT_TRUE(said.contains("ctest") && !said.contains("tmp/coverage")) << lists << ": " << said;
  }
}

/**
 * `package app` alone is Android's: it is the part that says so, and not a value that is called the same.
 */
TEST(
  PartRules,
  OnlyThePartAppMeansAndroid
)
{
  const std::string script =
    "-DSCFA_HOST=linux-x64 " + Script("../../cmake/launch/scfa.cmake") + " -- --dry-run package ";
  EXPECT_TRUE(rules::Prints(script + "app").contains("android-arm64"));
  const std::string value = rules::Prints(script + "--fa-lua app");
  EXPECT_TRUE(value.contains("There is no folder") && !value.contains("android-arm64")) << value;
}

/**
 * Whoever types a command as it was called before reads what it is called now, and nothing starts.
 */
TEST(
  PartRules,
  AnOldSpellingIsAnsweredWithTheNewOne
)
{
  for (const auto& [old, now] :
       {std::pair{"coverage", "test coverage"},
        std::pair{"test replays dev", "test dev replays"},
        std::pair{"build test", "test dev -N"},
        std::pair{"build headless", "build dev headless"},
        std::pair{"package linux-x64", "package game --target linux-x64"},
        std::pair{"debug", "debug debug game"},
        std::pair{"debug /windowed 1920 1080", "debug debug game"},
        std::pair{"test", "test dev all"}}) {
    const std::string said = rules::Prints(
      "-DSCFA_HOST=macos-arm64 -P \"" + (rules::kSource / "cmake/launch/scfa.cmake").generic_string() +
      "\" -- --dry-run " + old
    );
    EXPECT_TRUE(said.contains(" " + std::string(now) + "\n")) << old << ": " << said;
    EXPECT_FALSE(said.contains("> ")) << old << " starts something: " << said;
  }
}

/**
 * A part that is asked for alone starts its own tests and no others, in each way.
 */
TEST(
  PartRules,
  EachPartStartsOnlyItsOwnTests
)
{
  struct Case
  {
    const char* words;
    const char* starts;
    const char* never;
  };
  for (const auto& [words, starts, never] :
       {Case{"test dev server", "ctest", "go test"},
        Case{"test races server", "ctest", "go test"},
        Case{"test races tools", "ctest", "unittest"},
        Case{"test dev replays", "headless", "ctest"}}) {
    const std::string said = rules::Prints(
      "-DSCFA_HOST=linux-x64 -P \"" + (rules::kSource / "cmake/launch/scfa.cmake").generic_string() +
      "\" -- --dry-run " + words
    );
    EXPECT_TRUE(said.contains(starts) && !said.contains(never)) << words << ": " << said;
  }
}

/**
 * A selection that leaves nothing to run, or that would drop a part somebody named, ends the command before it starts.
 */
TEST(
  PartRules,
  WhatWasNamedRunsOrIsRefused
)
{
  for (const std::string words :
       {"test dev game --no-cpp",
        "test memory server --no-cpp",
        "test dev game scripts -R lua",
        "test dev changed -R lua",
        "build dev game --target linux-x64 --target linux-x64",
        "package --list game"}) {
    const std::string said = rules::Prints(
      "-DSCFA_HOST=linux-x64 -P \"" + (rules::kSource / "cmake/launch/scfa.cmake").generic_string() +
      "\" -- --dry-run " + words
    );
    EXPECT_TRUE(said.contains("(it ended with a failure)") && !said.contains("> ")) << words << ": " << said;
  }
}

/**
 * ctest before 3.29 reads no names from a file, so it gets them as a pattern.
 */
TEST(
  PartRules,
  AnOlderCtestGetsTheSameTests
)
{
  EXPECT_EQ(
    rules::Prints("\"-DWORK=" + Work("pattern") + "\" " + Script("pattern.cmake")),
    "^(lua|net\\+core)$ -V\n^(lua|net\\+core|a\\.b)$\nlua a.b \n"
  );
}

/**
 * ctest's own --rerun-failed passes over the parts and over -R, and runs every test when none failed.
 */
TEST(
  PartRules,
  OnlyWhatFailedAndWasAskedForRunsAgain
)
{
  const std::string work = Work("rerun");
  const auto again = [&](const std::string& asked) {
    return rules::Prints("\"-DWORK=" + work + "\" \"-DASKED=" + asked + "\" " + Script("rerun.cmake"));
  };
  EXPECT_EQ(again("server;online"), "again: server\n\n");
  EXPECT_EQ(again(""), "again: server\nlua\n\n");
  EXPECT_TRUE(again("online").contains("nothing to run again"));
}

/**
 * ctest lists a test without its program when that is not built. Left out of the chosen parts, it would count as
 * passed.
 */
TEST(
  PartRules,
  ATestWhoseProgramDidNotBuildIsNamed
)
{
  const std::string work = Work("unbuilt");
  EXPECT_EQ(
    rules::Prints("\"-DWORK=" + work + "\" " + Script("unbuilt.cmake")),
    "one;/b/one_tests;two;/b/two_tests;three;/b/three_tests;four;/b/four_tests;five;/b/five_tests\n"
  );
}

/**
 * The log of a workflow is all that one can read of it: tmp/logs is gone with the machine.
 */
TEST(
  PartRules,
  AWorkflowShowsWhatFailed
)
{
  const std::string said = rules::Prints(
    "\"-DWORK=" + Work("workflow-output") + "\" -DWORKFLOW=ON -DFAILED=1 " + Script("short-output.cmake")
  );
  EXPECT_TRUE(said.contains("Expected equality of these values:") && said.contains("Which is: 6")) << said;
}

/**
 * Without a terminal: what a script or an assistant reads.
 */
TEST(
  PartRules,
  OutputIsShort
)
{
  const std::string work = Work("short-output");
  const auto step = [&](int failed) {
    return rules::Prints(std::format("\"-DWORK={}\" -DFAILED={} {}", work, failed, Script("short-output.cmake")));
  };
  const std::string good = step(0);
  EXPECT_LE(Lines(good), 1) << good;
  EXPECT_LE(good.size(), 100U) << good;
  const auto after = [&](const std::string& words, int failed = 0) {
    return rules::Prints(
      std::format("\"-DWORK={}\" \"-DSAYS={}\" -DFAILED={} {}", work, words, failed, Script("short-output.cmake"))
    );
  };
  const std::string old = "NOTE: The game's profile: 49 % are found.";
  EXPECT_TRUE(after(old).contains(old)) << "a build with a profile that no longer fits says nothing of it";
  EXPECT_TRUE(after(old, 1).contains(old)) << "it is said once for a commit, so a build that fails has to say it too";
  EXPECT_EQ(Lines(after("NOTE: of something else")), Lines(good));
  const std::string one = step(1);
  EXPECT_LE(Lines(one), 2) << one;
  EXPECT_TRUE(one.contains("test_1") && one.contains("Suite.Case1") && one.contains("tmp/logs/")) << one;
  const std::string forty = step(40);
  EXPECT_LE(Lines(forty), 15) << forty;
  EXPECT_LE(forty.size(), 1536U) << forty << "See docs/rules/a-program-prints-only-what-one-acts-on.md";
  EXPECT_TRUE(forty.contains("40 of 134") && forty.contains("30 more")) << forty;

  for (const std::string words :
       {"build foo", "test dev moon", "perf release", "play dev editor", "test replays dev"}) {
    const std::string said = Refused(words);
    EXPECT_LE(Lines(said), 3) << said;
    EXPECT_LE(said.size(), 400U) << said;
  }

  const std::string scfa = "-P \"" + (rules::kSource / "cmake/launch/scfa.cmake").generic_string() + "\" -- ";
  const std::string help = rules::Prints(scfa + "help");
  EXPECT_LE(Lines(help), 45) << help;
  EXPECT_LE(help.size(), 2560U) << help;
  EXPECT_LE(rules::Prints(scfa + "help --json").size(), 16384U);
}

namespace
{
  /**
   * What makes ctest fail a program of GoogleTest that ran nothing.
   */
  const std::vector<rules::Need> kEmptyFails{
    {"cmake/ScfaTests.cmake",
     "_scfa_tests_fail_when_empty",
     "file",
     {"CONFIGURE", "*GTEST_FAIL_IF_NO_TEST_LINKED} 1*", "*GTEST_FAIL_IF_NO_TEST_SELECTED} 1*"},
     "a test whose file is no longer linked, or that a filter no longer finds by its name, passes without having run"},
    {"cmake/ScfaTests.cmake",
     "_scfa_tests_fail_when_empty",
     "set_property",
     {"DIRECTORY", "${CMAKE_SOURCE_DIR}", "TEST_INCLUDE_FILES", "${file}"},
     "ctest never reads the file"},
    {"cmake/ScfaTests.cmake", "scfa_add_tests_target", "_scfa_tests_fail_when_empty", {}, "nobody writes the file"},
  };
} // namespace

TEST(
  PartRules,
  ATestProgramThatRunsNothingFails
)
{
  rules::ExpectKept([](const rules::Texts& texts) {
    return rules::Missing(texts, kEmptyFails);
  });
  rules::ExpectEveryWordCounts(kEmptyFails);
}

namespace
{
  /**
   * What the 32-bit engine, which Windows alone has, says to a macro of platform/PlatformDefines.h or to the variable
   * of the same name in CMake. Nothing: that is no such name.
   */
  std::optional<bool> OnX86(
    const std::string_view name
  )
  {
    static const std::set<std::string_view> yes{"1", "SCFA_ARCH_X86", "SCFA_ARCH_X87", "SCFA_PLATFORM_WINDOWS"};
    if (yes.contains(name)) {
      return true;
    }
    return name == "0" || name.starts_with("SCFA_ARCH_") || name.starts_with("SCFA_PLATFORM_") ? std::optional(false)
                                                                                               : std::nullopt;
  }

  /**
   * What x86 says to a condition of names, `!`, `&&` and `||`, with nothing when it depends on something else.
   */
  std::optional<bool> OnX86(
    const std::vector<std::string>& condition
  )
  {
    std::optional<bool> any = false;
    std::optional<bool> all = true;
    bool turned = false;
    const auto alternative = [&] {
      any = any == true || all == true ? std::optional(true) : any == false && all == false ? any : std::nullopt;
      all = true;
    };
    for (const std::string& word : condition) {
      if (word == "||") {
        alternative();
      } else if (word == "!") {
        turned = !turned;
      } else if (word == "(" || word == ")") {
        return std::nullopt;
      } else if (word != "&&") {
        const std::optional<bool> says = OnX86(word);
        const std::optional<bool> one = says ? std::optional(*says != std::exchange(turned, false)) : says;
        turned = false;
        all = all == false || one == false ? std::optional(false) : all == true && one == true ? all : std::nullopt;
      }
    }
    alternative();
    return any;
  }

  /**
   * The `#if`s or `if()`s around a place, and whether x86 leaves the place out.
   */
  class Around
  {
  public:
    void Take(
      const std::string_view word,
      const std::vector<std::string>& condition
    )
    {
      if (word == "if" || word == "ifdef" || word == "ifndef") {
        mOpen.push_back({});
      }
      if (mOpen.empty()) {
        return;
      }
      if (word == "endif") {
        mOpen.pop_back();
      } else if (word == "if" || word == "elif" || word == "elseif") {
        const std::optional<bool> says = OnX86(condition);
        mOpen.back().out = mOpen.back().taken || says == false;
        mOpen.back().taken |= says == true;
      } else if (word == "else") {
        mOpen.back().out = mOpen.back().taken;
      }
    }
    [[nodiscard]] bool LeftOut() const
    {
      return std::ranges::any_of(mOpen, &Branch::out);
    }

  private:
    struct Branch
    {
      bool out = false;
      bool taken = false; ///< x86 has one of the branches before
    };
    std::vector<Branch> mOpen;
  };

  struct Cases
  {
    int all = 0;
    int on_x86 = 0;
  };

  Cases CasesOf(
    const std::string& text
  )
  {
    static const std::set<std::string_view> kinds{"TEST", "TEST_F", "TEST_P", "TYPED_TEST", "TYPED_TEST_P"};
    Cases cases;
    Around around;
    std::vector<std::string> directive;
    const auto end = [&] {
      if (!directive.empty()) {
        around.Take(directive.front(), {directive.begin() + 1, directive.end()});
        directive.clear();
      }
    };
    cpp_text::Reader reader(text);
    while (const auto piece = reader.Next()) {
      if (piece->kind == cpp_text::Kind::Comment) {
        continue;
      }
      if (!piece->directive || piece->whole == "#") {
        end();
      }
      if (!piece->directive) {
        if (piece->kind == cpp_text::Kind::Name && kinds.contains(piece->whole)) {
          ++cases.all;
          cases.on_x86 += around.LeftOut() ? 0 : 1;
        }
      } else if (piece->whole != "#") {
        const bool second =
          !directive.empty() && (piece->whole == "&" || piece->whole == "|") && directive.back() == piece->whole;
        second ? directive.back() += piece->whole : directive.emplace_back(piece->whole);
      }
    }
    return cases;
  }

  /**
   * The programs of tests/ that are built for a processor on which none of their cases exists, and those that the
   * 32-bit build leaves out although it has a case for them. The other systems have no 32-bit engine.
   */
  rules::Breaches BuiltWhereNothingRuns(
    const rules::Texts& texts
  )
  {
    struct Program
    {
      std::string file;
      int line = 0;
      bool out = false;  ///< x86 leaves it out
      bool wide = false; ///< it stands in a block `if(SCFA_ARCH_64BIT)`
      bool whole = true; ///< each of its sources was found
      Cases cases;
    };
    std::map<std::string, Program> programs;
    std::set<std::string> left_out; // folders
    constexpr std::string_view kEnd = "/CMakeLists.txt";
    for (const auto& [file, text] : texts) { // tests/CMakeLists.txt stands before those of the folders below
      if (!file.starts_with("tests/") || !file.ends_with(kEnd)) {
        continue;
      }
      const std::string folder = file.substr(0, file.size() - kEnd.size() + 1);
      Around around;
      std::vector<bool> wide; // of each open if()
      for (const rules::Command& command : rules::ReadCMake(file, text)) {
        std::vector<std::string> words;
        for (const rules::Word& word : command.words) {
          words.push_back(word.text == "AND" ? "&&" : word.text == "OR" ? "||" : word.text == "NOT" ? "!" : word.text);
        }
        around.Take(command.name, words);
        if (command.name == "if") {
          wide.push_back(words == std::vector<std::string>{"SCFA_ARCH_64BIT"});
        } else if (command.name == "endif" && !wide.empty()) {
          wide.pop_back();
        } else if (command.name.starts_with("else") && !wide.empty()) {
          wide.back() = false;
        }
        const bool out = around.LeftOut() || left_out.contains(folder);
        if (command.name == "add_subdirectory" && out) {
          left_out.insert(folder + command.At(0) + "/");
        }
        if ((command.name != "add_executable" && command.name != "target_sources") || !command.function.empty()) {
          continue;
        }
        Program& program =
          programs
            .try_emplace(command.At(0), Program{file, command.line, out, std::ranges::count(wide, true) != 0, true, {}})
            .first->second;
        for (std::string source : words) {
          for (const std::string_view place : {"${CMAKE_CURRENT_LIST_DIR}/", "${CMAKE_CURRENT_SOURCE_DIR}/"}) {
            if (source.starts_with(place)) {
              source = folder + source.substr(place.size());
            }
          }
          for (const std::string_view root : {"${PROJECT_SOURCE_DIR}/", "${CMAKE_SOURCE_DIR}/"}) {
            if (source.starts_with(root)) {
              source.erase(0, root.size());
            }
          }
          if (source.starts_with("${")) {
            program.whole = false; // a list
          }
          const auto found = texts.contains(folder + source) ? texts.find(folder + source) : texts.find(source);
          if (found != texts.end()) {
            const Cases cases = CasesOf(found->second);
            program.cases.all += cases.all;
            program.cases.on_x86 += cases.on_x86;
          }
        }
      }
    }
    rules::Breaches breaches;
    int seen = 0;
    for (const auto& [name, program] : programs) {
      seen += program.cases.all != 0 ? 1 : 0;
      if (!program.out && program.whole && program.cases.all != 0 && program.cases.on_x86 == 0) {
        breaches.push_back(
          {program.file,
           program.line,
           name + " is built for x86, where it has no case",
           "a program without a case fails there, and hides what is really red",
           "Move it into the block `if(SCFA_ARCH_64BIT)`"}
        );
      } else if (program.wide && program.cases.on_x86 != 0) {
        breaches.push_back(
          {program.file,
           program.line,
           name + " is left out for x86, where it has a case",
           "the case runs on 64-bit alone, and nobody notices",
           "Take the program out of the block, or put the case into `#if SCFA_ARCH_64BIT`"}
        );
      }
    }
    if (seen < 100) {
      breaches.push_back(
        {"tests/CMakeLists.txt", 1, "this rule no longer sees the test programs", "it would refuse nothing", "Mend it"}
      );
    }
    return breaches;
  }

  /**
   * With the test files themselves.
   */
  const rules::Texts& WithTests()
  {
    static const rules::Texts texts = [] {
      rules::Texts all = rules::Checkout();
      rules::Read(all, "tests", std::regex(R"(tests/(?!launch/).*\.cpp)")); // whose texts are examples
      return all;
    }();
    return texts;
  }
} // namespace

TEST(
  PartRules,
  AProgramIsBuiltWhereItHasACase
)
{
  const rules::Breaches breaches = BuiltWhereNothingRuns(WithTests());
  EXPECT_TRUE(breaches.empty()) << rules::Tell(breaches);
}

TEST(
  PartRules,
  AProgramIsBuiltWhereItHasACase_FindsEachMistake
)
{
  const std::string list = "tests/CMakeLists.txt";
  const auto planted = [&](const std::string& code, const std::string& how) {
    rules::Texts texts = WithTests();
    texts["tests/sim/New.cpp"] = code;
    texts[list] += how + "add_executable(scfa_new_tests EXCLUDE_FROM_ALL sim/New.cpp)\n";
    return texts;
  };
  const std::string none = "scfa_new_tests is built for x86, where it has no case";
  const std::string missed = "scfa_new_tests is left out for x86, where it has a case";
  const std::string test = "TEST(New, Case) {}\n";
  for (const std::string condition :
       {"SCFA_ARCH_64BIT",
        "SCFA_ARCH_64BIT && SCFA_THING",
        "SCFA_ARCH_X64 || SCFA_ARCH_ARM64",
        "!SCFA_ARCH_X86",
        "SCFA_PLATFORM_LINUX /* or not */",
        "SCFA_ARCH_X86\n#else"}) {
    SCOPED_TRACE(condition);
    const std::string code = "#if " + condition + "\n" + test + "#endif\n";
    rules::ExpectFound(BuiltWhereNothingRuns, planted(code, ""), list, none);
    EXPECT_TRUE(BuiltWhereNothingRuns(planted(code + test, "")).empty());
    EXPECT_TRUE(BuiltWhereNothingRuns(planted(code + "// " + test, "if(SCFA_ARCH_64BIT)\n")).empty());
    rules::ExpectFound(BuiltWhereNothingRuns, planted(code + test, "if(SCFA_ARCH_64BIT)\n"), list, missed);
  }
  for (const std::string condition :
       {"SCFA_THING", "SCFA_ARCH_64BIT || SCFA_THING", "SCFA_ARCH_X86", "SCFA_ARCH_64BIT\n#else"}) {
    SCOPED_TRACE(condition);
    EXPECT_TRUE(BuiltWhereNothingRuns(planted("#if " + condition + "\n" + test + "#endif\n", "")).empty());
  }
  // One of the six that stood outside: https://github.com/Draiget/scfa-re/issues/1466
  const std::string moved = "add_executable(scfa_pose_queue_kept_tests ";
  rules::ExpectFound(
    BuiltWhereNothingRuns,
    rules::Planted(WithTests(), list, moved, "endif()\n" + moved),
    list,
    "scfa_pose_queue_kept_tests is built for x86"
  );
  const rules::Texts blind = rules::Planted(rules::Texts{{list, ""}}, list, "", "add_executable(a b.cpp)\n");
  rules::ExpectFound(BuiltWhereNothingRuns, blind, list, "no longer sees");
}
