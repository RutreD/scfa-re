// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The way of a quit from the window system to the program (src/platform/shell/app.h), issue #881: a player's request
// is the program's to answer, and one of the system ends its main loop.
#include "platform/Window.h"
#include "platform/shell/Shell.h"

#include <gtest/gtest.h>

namespace
{
  class CountingApp : public ShellApp
  {
  public:
    void ExitMainLoop() override
    {
      ++mExits;
    }

    void OnQuitRequested() override
    {
      ++mRequests;
    }

    int mExits = 0;
    int mRequests = 0;
  };

  platform::window::Event EventOf(
    const platform::window::EventType type
  )
  {
    platform::window::Event event;
    event.type = type;
    return event;
  }
} // namespace

TEST(
  ShellQuit,
  APlayersQuitIsTheProgramsToAnswer
)
{
  CountingApp app;
  ShellApp::Deliver(EventOf(platform::window::EventType::QuitRequested));
  EXPECT_EQ(app.mRequests, 1);
  EXPECT_EQ(app.mExits, 0);
}

TEST(
  ShellQuit,
  TheSystemsQuitEndsTheLoop
)
{
  CountingApp app;
  ShellApp::Deliver(EventOf(platform::window::EventType::Quit));
  EXPECT_EQ(app.mRequests, 0);
  EXPECT_EQ(app.mExits, 1);
}
