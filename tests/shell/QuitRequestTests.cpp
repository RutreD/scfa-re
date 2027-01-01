// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Which ways to close the game ask first (src/platform/shell/QuitRequest.h), issue #881.

#include "platform/shell/QuitRequest.h"

#include <cstdint>
#include <initializer_list>
#include <optional>

#include <gtest/gtest.h>

using platform::shell::AnswerQuit;
using platform::shell::QuitAnswer;
using platform::shell::QuitBy;
using platform::shell::QuitByReason;

/**
 * Cmd+Q, Quit in the Dock, Alt+F4, the window's button and a taskbar's Close, minimized or not.
 */
TEST(
  QuitRequest,
  APlayerIsAskedInEveryMatch
)
{
  for (const QuitBy by : {QuitBy::Window, QuitBy::Program}) {
    for (const bool minimized : {false, true}) {
      EXPECT_EQ(AnswerQuit(by, true, minimized), QuitAnswer::Ask);
    }
  }
}

/**
 * A logout, a shutdown or a signal gets no question, whatever the game does.
 */
TEST(
  QuitRequest,
  TheSystemIsNeverAskedBack
)
{
  for (const bool inMatch : {false, true}) {
    for (const bool minimized : {false, true}) {
      EXPECT_EQ(AnswerQuit(QuitBy::System, inMatch, minimized), QuitAnswer::End);
    }
  }
}

TEST(
  QuitRequest,
  OutsideAMatchCmdQEndsTheGameAtOnce
)
{
  EXPECT_EQ(AnswerQuit(QuitBy::Program, false, false), QuitAnswer::End);
  EXPECT_EQ(AnswerQuit(QuitBy::Program, false, true), QuitAnswer::End);
}

/**
 * As before: the menu's own question, which nobody would see in a minimized window.
 */
TEST(
  QuitRequest,
  OutsideAMatchAWindowAsksWhenItIsSeen
)
{
  EXPECT_EQ(AnswerQuit(QuitBy::Window, false, false), QuitAnswer::Ask);
  EXPECT_EQ(AnswerQuit(QuitBy::Window, false, true), QuitAnswer::End);
}

TEST(
  QuitRequest,
  OnlyAReasonOfTheSystemIsTheSystem
)
{
  EXPECT_EQ(QuitByReason(std::nullopt), QuitBy::Program);
  EXPECT_EQ(QuitByReason(0x71756961), QuitBy::Program); // kAEQuitAll
  // kAEShutDown, kAERestart, kAEReallyLogOut, and one that Apple may add: a logout must not hang on it.
  for (const std::uint32_t reason : {0x73687574U, 0x72657374U, 0x726C676FU, 0U}) {
    EXPECT_EQ(QuitByReason(reason), QuitBy::System) << reason;
  }
}
