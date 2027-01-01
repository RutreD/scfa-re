// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation: the console's unknown-command handler and the sealed lines behind it.
#include <gtest/gtest.h>

#include <cstdlib>
#include <string>
#include <vector>

#include "moho/console/CConCommand.h"
#include "moho/core/Thread.h"
#include "moho/misc/IConOutputHandler.h"

namespace
{
  class CapturedLines final : public moho::IConOutputHandler
  {
  public:
    CapturedLines()
    {
      ListLinkBefore(&moho::CON_GetOutputHandlers());
    }

    void Handle(
      const char* const text
    ) override
    {
      lines.emplace_back(text != nullptr ? text : "");
    }

    std::vector<std::string> lines;
  };

  std::vector<std::string> gSeen;
  bool gTake = false;

  bool RecordingHandler(
    const fa::vector<fa::string>& tokens
  )
  {
    std::string line;
    for (const fa::string& token : tokens) {
      line += (line.empty() ? "" : " ") + std::string(token.c_str());
    }
    gSeen.push_back(line);
    return gTake;
  }

  [[nodiscard]] bool AnyLineContains(
    const std::vector<std::string>& lines,
    const std::string& part
  )
  {
    for (const std::string& line : lines) {
      if (line.find(part) != std::string::npos) {
        return true;
      }
    }
    return false;
  }

  struct HandlerScope
  {
    HandlerScope()
      : saved(moho::CON_GetUnknownCommandHandler())
    {
      moho::THREAD_InitInvoke();
    }
    ~HandlerScope()
    {
      moho::CON_SetUnknownCommandHandler(saved);
    }

    moho::UnknownCommandHandler saved;
  };
} // namespace

TEST(
  ConsoleTrailHook,
  UnknownCommandsReachTheHandler
)
{
  HandlerScope scope;
  moho::CON_SetUnknownCommandHandler(&RecordingHandler);
  CapturedLines out;
  gSeen.clear();

  gTake = true;
  moho::CON_Execute("nosuchthing one two");
  ASSERT_EQ(gSeen.size(), 1u);
  EXPECT_EQ(gSeen[0], "nosuchthing one two");
  EXPECT_FALSE(AnyLineContains(out.lines, "No such console command"));

  // The player id marker must survive the tokenizer, which ends a line at '#'.
  moho::CON_Execute("nosuchthing @12345");
  ASSERT_EQ(gSeen.size(), 2u);
  EXPECT_EQ(gSeen[1], "nosuchthing @12345");

  gTake = false;
  moho::CON_Execute("nosuchthing again");
  EXPECT_EQ(gSeen.size(), 3u);
  EXPECT_TRUE(AnyLineContains(out.lines, "No such console command \"nosuchthing\""));
}

TEST(
  ConsoleTrailHook,
  KnownCommandsAndTheOldWordSkipTheHandler
)
{
  HandlerScope scope;
  moho::CON_SetUnknownCommandHandler(&RecordingHandler);
  CapturedLines out;
  gSeen.clear();

  moho::CON_Execute("hockey");
  EXPECT_TRUE(gSeen.empty());
  EXPECT_TRUE(AnyLineContains(out.lines, "Go Tips"));
}

TEST(
  ConsoleTrailHook,
  WrongLinesPrintTheUsualMessage
)
{
  moho::THREAD_InitInvoke();
  ASSERT_NE(moho::CON_GetUnknownCommandHandler(), nullptr);
  CapturedLines out;
  // The engine's own handler (ConsoleTrail.cpp) is registered at static initialisation in this binary.
  moho::CON_Execute("certainly not an answer");
  EXPECT_TRUE(AnyLineContains(out.lines, "No such console command \"certainly\""));
}

/**
 * A line from the environment, for checking a real answer by hand without it ever being in the source.
 */
TEST(
  ConsoleTrailHook,
  ProbeLineFromEnvironment
)
{
  const char* const line = std::getenv("SCFA_TRAIL_PROBE_LINE");
  if (line == nullptr) {
    GTEST_SKIP() << "SCFA_TRAIL_PROBE_LINE not set";
  }
  moho::THREAD_InitInvoke();
  CapturedLines out;
  moho::CON_Execute(line);
  for (const std::string& printed : out.lines) {
    std::printf("trail> %s\n", printed.c_str());
  }
  EXPECT_FALSE(AnyLineContains(out.lines, "No such console command"));
}
