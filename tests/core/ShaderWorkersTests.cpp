// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// scfa/gal/effects/ShaderWorkers.h: the end of the game waits for the shader that is being compiled, and for no other.

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <thread>

#include "scfa/gal/effects/ShaderWorkers.h"

using scfa::gal::effects::ShaderTurn;
using scfa::gal::effects::ShaderWorkers;

TEST(
  ShaderWorkersEnd,
  StopWaitsForTheJobUnderWayAndDropsTheRest
)
{
  ShaderWorkers workers(1U);
  std::atomic<bool> running{false};
  std::atomic<bool> ended{false};
  std::atomic<int> others{0};
  workers.Submit(ShaderTurn::Rest, [&] {
    running = true;
    while (!workers.Stopping()) {
      std::this_thread::yield();
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    ended = true;
  });
  while (!running) {
    std::this_thread::yield();
  }
  workers.Submit(ShaderTurn::CacheRead, [&] {
    ++others;
  });
  EXPECT_FALSE(workers.Stopping());

  workers.Stop();
  EXPECT_TRUE(ended) << "a compile that outlives Stop would use a compiler that is gone";
  EXPECT_EQ(others, 0);

  workers.Submit(ShaderTurn::Awaited, [&] {
    ++others;
  });
  workers.Stop(); // a second time does no harm
  EXPECT_EQ(others, 0) << "after Stop a job is dropped";
}

TEST(
  ShaderWorkersEnd,
  StopWithoutAJobStartsNoThread
)
{
  ShaderWorkers workers(4U);
  workers.Stop();
  EXPECT_TRUE(workers.Stopping());
}
