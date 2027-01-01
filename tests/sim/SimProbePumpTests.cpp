// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The window events belong to the main thread, also while the sim-speed probe ends its sim on a thread of its own
// (moho/misc/EventPump.h). The client's pump is a counter here, so no window is needed.

#include <thread>
#include <gtest/gtest.h>

#include "moho/core/Thread.h"
#include "moho/misc/EventPump.h"

namespace
{
  int gPumped = 0;

  /**
   * Runs each test on the main thread of a client whose event pump only counts its runs.
   */
  class SimProbePump : public ::testing::Test
  {
  protected:
    void SetUp() override
    {
      moho::THREAD_InitInvoke(); // what the client's start does on its main thread
      gPumped = 0;
      moho::APP_SetEventPump([] {
        ++gPumped;
      });
    }

    void TearDown() override
    {
      moho::APP_SetEventPump(nullptr);
    }
  };
} // namespace

TEST_F(
  SimProbePump,
  AnotherThreadDoesNotPump
)
{
  std::thread probe(&moho::APP_PumpEvents);
  probe.join();
  EXPECT_EQ(gPumped, 0);
}

TEST_F(
  SimProbePump,
  TheMainThreadPumps
)
{
  moho::APP_PumpEvents();
  EXPECT_EQ(gPumped, 1);
}

TEST_F(
  SimProbePump,
  AProgramWithoutAClientPumpsNothing
)
{
  moho::APP_SetEventPump(nullptr);
  moho::APP_PumpEvents();
  EXPECT_EQ(gPumped, 0);
}
