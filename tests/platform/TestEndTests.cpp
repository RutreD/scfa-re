// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// tools/testwatch/TestEnd.cpp fails a test program that ends before its last test. This program plays both parts: with
// --planted it has two tests of its own, of which the first ends it in the way that is asked for.

#include "platform/PlatformDefines.h"

#include <cstdio>
#include <cstdlib>
#include <string>

#include <gtest/gtest.h>

#if SCFA_PLATFORM_WINDOWS
#define popen _popen
#define pclose _pclose
#else
#include <sys/wait.h>
#endif

namespace
{
  std::string gSelf;

  struct Ended
  {
    int status = -1;
    std::string text;
  };

  /**
   * Starts this program through scfa_test_end; `how` is what its first planted test does.
   */
  Ended Planted(
    const std::string& how,
    const std::string& program = gSelf
  )
  {
    const std::string words = std::string("\"") + SCFA_TEST_END + "\" \"" + program + "\" --planted " + how + " 2>&1";
#if SCFA_PLATFORM_WINDOWS
    std::FILE* const pipe = popen(("\"" + words + "\"").c_str(), "r");
#else
    std::FILE* const pipe = popen(words.c_str(), "r");
#endif
    Ended ended;
    if (pipe == nullptr) {
      return ended;
    }
    char part[4096];
    while (std::fgets(part, sizeof(part), pipe) != nullptr) {
      ended.text += part;
    }
    ended.status = pclose(pipe);
#if !SCFA_PLATFORM_WINDOWS
    ended.status = WIFEXITED(ended.status) ? WEXITSTATUS(ended.status) : 128 + WTERMSIG(ended.status);
#endif
    return ended;
  }

  constexpr const char* kSaid = "before its last test";

  TEST(
    TestEnd,
    AProgramThatEndsEarlyWithoutAFaultFails
  )
  {
    for (const char* const how : {"exit", "_Exit", "before"}) {
      const Ended ended = Planted(how);
      EXPECT_EQ(ended.status, 1) << how << '\n' << ended.text;
      EXPECT_TRUE(ended.text.contains(kSaid)) << how << '\n' << ended.text;
    }
  }

  TEST(
    TestEnd,
    TheResultOfAProgramThatReachesItsEndStays
  )
  {
    const Ended passes = Planted("nothing");
    EXPECT_EQ(passes.status, 0) << passes.text;
    EXPECT_TRUE(passes.text.contains("[  PASSED  ] 2 tests")) << passes.text;
    const Ended fails = Planted("fail");
    EXPECT_EQ(fails.status, 1) << fails.text;
    EXPECT_FALSE(fails.text.contains(kSaid)) << fails.text;
  }

  TEST(
    TestEnd,
    AFaultKeepsItsOwnStatus
  )
  {
    const Ended status = Planted("77");
    EXPECT_EQ(status.status, 77) << status.text;
    EXPECT_FALSE(status.text.contains(kSaid)) << status.text;
    const Ended aborted = Planted("abort");
    EXPECT_NE(aborted.status, 0) << aborted.text;
    EXPECT_FALSE(aborted.text.contains(kSaid)) << aborted.text;
  }

  TEST(
    TestEnd,
    AProgramThatIsNotThereIsNamed
  )
  {
    const Ended ended = Planted("nothing", gSelf + "-is-not-there");
    EXPECT_EQ(ended.status, 127) << ended.text;
    EXPECT_TRUE(ended.text.contains("does not start")) << ended.text;
  }

  TEST(
    TestEnd,
    TheWordsForTheProgramComeAsTheyAre
  )
  {
    const Ended ended = Planted("nothing \"two words\" \"\"");
    EXPECT_TRUE(ended.text.contains("<two words>\n<>\n")) << ended.text;
  }

  class PlantedTest : public testing::Test
  {
  public:
    explicit PlantedTest(
      std::string how
    )
      : mHow(std::move(how))
    {}

    void TestBody() override
    {
      std::fflush(stdout);
      if (mHow == "exit") {
        std::exit(0);
      }
      if (mHow == "_Exit") {
        std::_Exit(0);
      }
      if (mHow == "77") {
        std::_Exit(77);
      }
      if (mHow == "abort") {
        std::abort();
      }
      EXPECT_NE(mHow, "fail");
    }

  private:
    std::string mHow;
  };
} // namespace

int main(
  int count,
  char** arguments
)
{
  gSelf = arguments[0];
  const bool planted = count > 2 && std::string(arguments[1]) == "--planted";
  if (planted) {
    const std::string how = arguments[2];
    for (int word = 3; word < count; ++word) {
      std::printf("<%s>\n", arguments[word]);
    }
    std::fflush(stdout);
    if (how == "before") {
      return 0;
    }
    for (const std::string& what : {how, std::string()}) {
      testing::RegisterTest(
        "Planted",
        what.empty() ? "TheLastOne" : "TheFirstOne",
        nullptr,
        nullptr,
        __FILE__,
        __LINE__,
        [what]() -> PlantedTest* {
        return new PlantedTest(what);
      }
      );
    }
  }
  testing::InitGoogleTest(&count, arguments);
  if (planted) {
    GTEST_FLAG_SET(filter, "Planted.*");
  }
  return RUN_ALL_TESTS();
}
