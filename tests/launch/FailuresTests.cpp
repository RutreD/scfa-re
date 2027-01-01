// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation: what the short output of scfa-re says after a failure
// (cmake/launch/failures.cmake), for the logs in tests/launch/logs. The program prints it; nothing writes a file.
#include "Rules.h"

namespace
{
  /**
   * What cmake/launch/failures.cmake prints for tests/launch/logs/`log`.
   */
  std::string Failures(
    const std::string& log,
    const std::string& settings = ""
  )
  {
    const std::string source = rules::kSource.generic_string();
    return rules::Prints(
      settings + "\"-DLOG=" + source + "/tests/launch/logs/" + log + "\" -P \"" + source +
      "/cmake/launch/failures.cmake\""
    );
  }
} // namespace

// Without the command lines and the warnings. Army.cpp stops at the same line of the header as Unit.cpp.
TEST(
  Failures,
  OfABuildAreWhatTheCompilerSaid
)
{
  EXPECT_EQ(Failures("build.txt"), R"text(FAILED: CMakeFiles/scfa_sim.dir/src/moho/unit/Unit.cpp.o
In file included from src/moho/unit/Unit.cpp:3:
src/moho/unit/Unit.h:7:9: error: unknown type name 'Strng'; did you mean 'String'?
    7 |   const Strng names[2] = {"a\\b", "c"};
      |         ^~~~~
1 error generated.

FAILED: scfa_lua_tests
Undefined symbols for architecture arm64:
  "operator new[](unsigned long)", referenced from:
      _main in main.o
clang++: error: linker command failed with exit code 1 (use -v to see invocation)

1 more failed at an error that stands above.
)text");
}

/**
 * The error itself stays, also between more lines than the output shows
 * (https://github.com/Draiget/scfa-re/issues/1340).
 */
TEST(
  Failures,
  OfALongFailureKeepTheError
)
{
  const auto lines = [](const std::string& before, const std::string& behind, const int from, const int to) {
    std::string text;
    for (int number = from; number <= to; ++number) {
      const std::string name = std::to_string(number);
      text += before + (behind.contains('[') ? name + behind + name + "]\n" : name + behind + '\n');
    }
    return text;
  };
  const std::string army = "src/moho/sim/Army.cpp:";
  EXPECT_EQ(
    Failures("long.txt"),
    "FAILED: CMakeFiles/scfa_sim.dir/src/moho/sim/Army.cpp.o\n" + lines(army, ":7: warning: unused variable [", 1, 35) +
      "(5 lines left out)\n" + army + "90:9: error: unknown type name 'Strng'\n(6 lines left out)\n" +
      lines(army, ":3: note: here [", 97, 110) + "1 error generated.\n\nFAILED: scfa_lua_tests\n" +
      lines("ld.lld: warning: symbol ", " is defined twice", 1, 35) +
      "ld.lld: error: undefined symbol: Entity::Destroy()\n(5 lines left out)\n" +
      lines(">>> referenced by main.o:(", ")", 6, 20)
  );
}

/**
 * The check that failed stays too, with what it found, between the lines that the test printed.
 */
TEST(
  Failures,
  OfALongTestKeepTheCheckThatFailed
)
{
  const auto drawn = [](const int from, const int to) {
    std::string text;
    for (int number = from; number <= to; ++number) {
      text += std::to_string(number) + " buckets: 100 pixels drawn, 0 differ\n";
    }
    return text;
  };
  const std::string check =
    R"(tests\particles\MergeTests.cpp(168): error: Expected: (largest) < (1.0F / 1024.0F), actual: 0.25 vs 0.0009765625)";
  EXPECT_EQ(
    Failures("long-test.txt"),
    "FAILED: test merge (Failed)\n[ RUN      ] Merge.SamePicture\n" + drawn(1, 34) + "(16 lines left out)\n" + check +
      "\nGoogle Test trace:\ntests\\particles\\MergeTests.cpp(254): soft particles\n" + drawn(51, 55) +
      "(23 lines left out)\n" + drawn(79, 90) +
      "[  FAILED  ] Merge.SamePicture (4535 ms)\n[  FAILED  ] 1 test, listed below:\n[  FAILED  ] Merge.SamePicture\n"
  );
}

/**
 * Of a program with a failed test only that one, of a crash the test it came in, and everything of a program that
 * failed though its tests passed: there a sanitizer has spoken. A skipped test did not fail.
 */
TEST(
  Failures,
  OfTestsAreTheOutputOfThoseThatFailed
)
{
  EXPECT_EQ(Failures("tests.txt"), R"text(FAILED: test lobby (Failed)
[ RUN      ] Lobby.Leaves
tests/lobby/LobbyTests.cpp:12: Failure
Value of: left
  Actual: false
Expected: true
[  FAILED  ] Lobby.Leaves (1 ms)
[  FAILED  ] 1 test, listed below:
[  FAILED  ] Lobby.Leaves

FAILED: test online (Exception: SegFault)
[ RUN      ] Online.Receives
received 3 bytes

FAILED: test remote_wire (Failed)
WARNING: ThreadSanitizer: data race (pid=1)
  Write of size 1 at 0x000104 by thread T1: src/net/Wire.cpp:8

1 more failed:
  test math_dump (Not Run)
)text");
}

/**
 * Each way in which ctest writes the end of a program that did not pass, on each system: with the seconds right behind
 * the word from 100 on, and on Windows with the code of an abort on a line of its own.
 */
TEST(
  Failures,
  NameEveryWayInWhichAProgramEnds
)
{
  EXPECT_EQ(Failures("endings.txt"), R"text(FAILED: test segfault (Exception: SegFault)
[ RUN      ] Links.Open

FAILED: test abort_windows (Exit code 0xc0000409)
[ RUN      ] Links.Close

FAILED: test abort_windows_late (Exit code 0xc0000374)
[ RUN      ] Links.Send

4 more failed:
  test abort (Subprocess aborted)
  test bus (Bus error)
  test illegal (Exception: Illegal)
  test timeout (Timeout)
)text");
}

/**
 * After a build that failed, the tests of what did not build are named with it already. One that did not run for
 * another reason is still a failure of its own.
 */
TEST(
  Failures,
  ATestThatDidNotRunSaysWhy
)
{
  // The first one prints itself what ctest says of another.
  const std::string prints = "prints (Failed): Unable to find executable: ffmpeg\n";
  const std::string others = "needs (Not Run: Unable to find required file: /checkout/data/golden.bin)\n"
                             "after (Not Run: Failed test dependencies: setup)\n";
  EXPECT_EQ(Failures("not-run.txt", "-DSCFA_FAILURES_BRIEF=10 -DSCFA_FAILURES_OF_BUILD=x "), prints + others);
  EXPECT_EQ(
    Failures("not-run.txt", "-DSCFA_FAILURES_BRIEF=10 "),
    prints + "gone (Not Run: Unable to find executable: /checkout/build/linux-x64-test/tests/gone_tests)\n" + others
  );
}
