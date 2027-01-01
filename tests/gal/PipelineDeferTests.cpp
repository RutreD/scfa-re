// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The pending-pipeline helpers of scfa/gal/PipelineDefer.h (ren_AsyncPipelines): a finished build leaves the pending
// list as soon as the list is full, not only when a draw asks for its key again, and a build that threw becomes a
// null pipeline instead of an exception in the draw that takes it. ren_PipelineSettle: after the world's pipelines were
// all replaced, draws build in place for two frames, up to the time budget, with more builds at once past it.
// ren_PipelineWaitLog (scfa/gal/PipelineWaits.h): the time a draw was left out for want of its pipeline.

#include <gtest/gtest.h>

#include <chrono>
#include <future>
#include <stdexcept>
#include <string>
#include <thread>
#include <unordered_map>

#include "scfa/gal/PipelineDefer.h"
#include "scfa/gal/PipelineWaits.h"

namespace
{
  using Pending = std::unordered_map<std::string, std::future<int>>;
  using Built = std::unordered_map<std::string, int>;

  std::future<int> Ready(
    const int value
  )
  {
    std::promise<int> promise;
    promise.set_value(value);
    return promise.get_future();
  }

  std::future<int> Threw()
  {
    std::promise<int> promise;
    promise.set_exception(std::make_exception_ptr(std::runtime_error("memory is out")));
    return promise.get_future();
  }

  /**
   * Puts the settle state and the switches back after a test.
   */
  class SettleState
  {
  public:
    SettleState()
      : mAsync(scfa::gal::gAsyncPipelines)
      , mSettle(scfa::gal::gPipelineSettle)
    {
      Reset();
    }
    ~SettleState()
    {
      Reset();
      scfa::gal::gAsyncPipelines = mAsync;
      scfa::gal::gPipelineSettle = mSettle;
    }

  private:
    static void Reset()
    {
      scfa::gal::gPipelineSettleFramesLeft.store(0);
      scfa::gal::gPipelineSettleSpentUs = 0;
    }
    bool mAsync;
    bool mSettle;
  };
} // namespace

TEST(
  GalPipelineDefer,
  FinishedBuildsLeaveThePendingList
)
{
  std::promise<int> running;
  Pending pending;
  pending.emplace("done", Ready(7));
  pending.emplace("running", running.get_future());
  pending.emplace("threw", Threw());
  pending.emplace("taken", std::future<int>{}); // no shared state: dropped
  Built built;

  scfa::gal::CollectFinishedPipelines(pending, built);

  ASSERT_EQ(pending.size(), 1U);
  EXPECT_EQ(pending.count("running"), 1U);
  ASSERT_EQ(built.size(), 2U);
  EXPECT_EQ(built.at("done"), 7);
  EXPECT_EQ(built.at("threw"), 0); // kept as a failure
  running.set_value(1);
}

TEST(
  GalPipelineDefer,
  AFullListOfFinishedBuildsFreesEverySlot
)
{
  Pending pending;
  for (unsigned index = 0U; index < scfa::gal::kMaxPendingPipelines; ++index) {
    pending.emplace("key" + std::to_string(index), Ready(static_cast<int>(index) + 1));
  }
  Built built;

  scfa::gal::CollectFinishedPipelines(pending, built);

  EXPECT_TRUE(pending.empty());
  EXPECT_EQ(built.size(), scfa::gal::kMaxPendingPipelines);
}

TEST(
  GalPipelineDefer,
  ABuildThatThrewIsANullPipeline
)
{
  std::future<int> build = Threw();
  EXPECT_EQ(scfa::gal::TakeBuiltPipeline(build), 0);
}

TEST(
  GalPipelineDefer,
  SettlingBuildsInPlaceForTwoFrames
)
{
  const SettleState state;
  scfa::gal::gAsyncPipelines = true;
  scfa::gal::gPipelineSettle = true;
  const scfa::gal::PipelineDeferScope scope;
  EXPECT_TRUE(scfa::gal::PipelinesMayDefer());
  EXPECT_EQ(scfa::gal::MaxPendingPipelines(), scfa::gal::kMaxPendingPipelines);

  scfa::gal::SettlePipelines(); // an effect created, or HDR turned on
  EXPECT_FALSE(scfa::gal::PipelinesMayDefer());
  EXPECT_EQ(scfa::gal::MaxPendingPipelines(), scfa::gal::kMaxPendingPipelinesSettling);
  scfa::gal::EndPipelineSettleFrame();
  EXPECT_FALSE(scfa::gal::PipelinesMayDefer()) << "the frame after the change settles too";
  scfa::gal::EndPipelineSettleFrame();
  EXPECT_TRUE(scfa::gal::PipelinesMayDefer());
  EXPECT_EQ(scfa::gal::MaxPendingPipelines(), scfa::gal::kMaxPendingPipelines);
  scfa::gal::EndPipelineSettleFrame(); // stays at zero
  EXPECT_EQ(scfa::gal::gPipelineSettleFramesLeft.load(), 0);
}

/**
 * wld_GraphicsWait reads the draws that waited for their pipeline in the frame before.
 */
TEST(
  GalPipelineDefer,
  AFrameEndKeepsItsDeferredDrawsForTheNext
)
{
  const SettleState state;
  scfa::gal::gDeferredDraws = 3U;
  scfa::gal::EndPipelineSettleFrame();
  EXPECT_EQ(scfa::gal::gLastFrameDeferredDraws, 3U);
  EXPECT_EQ(scfa::gal::gDeferredDraws, 0U);
  scfa::gal::EndPipelineSettleFrame(); // a frame without any
  EXPECT_EQ(scfa::gal::gLastFrameDeferredDraws, 0U);
}

TEST(
  GalPipelineDefer,
  SettlingDefersAgainPastTheBudget
)
{
  const SettleState state;
  scfa::gal::gAsyncPipelines = true;
  scfa::gal::gPipelineSettle = true;
  const scfa::gal::PipelineDeferScope scope;
  scfa::gal::SettlePipelines();
  scfa::gal::gPipelineSettleSpentUs = scfa::gal::kPipelineSettleBudgetUs - 1;
  EXPECT_FALSE(scfa::gal::PipelinesMayDefer());
  scfa::gal::gPipelineSettleSpentUs = scfa::gal::kPipelineSettleBudgetUs; // a long uncached build used it up
  EXPECT_TRUE(scfa::gal::PipelinesMayDefer());
  EXPECT_EQ(scfa::gal::MaxPendingPipelines(), scfa::gal::kMaxPendingPipelinesSettling) << "more builds at once";
  scfa::gal::EndPipelineSettleFrame(); // the next frame gets its own budget
  EXPECT_FALSE(scfa::gal::PipelinesMayDefer());
}

TEST(
  GalPipelineDefer,
  SettleTimerCountsOnlyWhileSettling
)
{
  const SettleState state;
  scfa::gal::gPipelineSettle = true;
  {
    const scfa::gal::PipelineSettleTimer timer;
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
  EXPECT_EQ(scfa::gal::gPipelineSettleSpentUs, 0);
  scfa::gal::SettlePipelines();
  {
    const scfa::gal::PipelineSettleTimer timer;
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
  EXPECT_GE(scfa::gal::gPipelineSettleSpentUs, 1000);
}

TEST(
  GalPipelineDefer,
  SettleOffAndOutsideTheScopeChangeNothing
)
{
  const SettleState state;
  scfa::gal::gAsyncPipelines = true;
  scfa::gal::gPipelineSettle = false;
  scfa::gal::SettlePipelines();
  {
    const scfa::gal::PipelineDeferScope scope;
    EXPECT_TRUE(scfa::gal::PipelinesMayDefer()) << "ren_PipelineSettle 0: draws wait as before";
    EXPECT_EQ(scfa::gal::MaxPendingPipelines(), scfa::gal::kMaxPendingPipelines);
  }
  scfa::gal::gPipelineSettle = true;
  EXPECT_FALSE(scfa::gal::PipelinesMayDefer()) << "outside a scope nothing defers";
  scfa::gal::gAsyncPipelines = false;
  const scfa::gal::PipelineDeferScope scope;
  EXPECT_FALSE(scfa::gal::PipelinesMayDefer()) << "ren_AsyncPipelines 0 builds in place anyway";
}

namespace
{
  /**
   * `milliseconds` after the start, in frame `frame`.
   */
  scfa::gal::PipelineWaits::Moment At(
    const int milliseconds,
    const std::uint32_t frame
  )
  {
    return {scfa::gal::PipelineWaits::Clock::time_point{} + std::chrono::milliseconds(milliseconds), frame};
  }
} // namespace

TEST(
  GalPipelineWaits,
  CountFromTheFirstFrameWithoutToTheFirstWithThePipeline
)
{
  scfa::gal::PipelineWaits waits;
  EXPECT_FALSE(waits.Drawn("never missed", At(0, 0)).has_value());
  waits.LeftOut("tank", At(0, 0));
  waits.LeftOut("ship", At(10, 0));
  waits.LeftOut("tank", At(16, 1));
  waits.LeftOut("tank", At(32, 2));
  EXPECT_TRUE(waits.Any());
  EXPECT_DOUBLE_EQ(waits.Drawn("tank", At(48, 3)).value_or(-1.0), 48.0);
  EXPECT_FALSE(waits.Drawn("tank", At(64, 4)).has_value()) << "only its first draw had waited";
  EXPECT_DOUBLE_EQ(waits.Drawn("ship", At(30, 2)).value_or(-1.0), 20.0);
  EXPECT_FALSE(waits.Any());
  EXPECT_EQ(waits.Count(), 2U);
  EXPECT_DOUBLE_EQ(waits.Mean(), 34.0);
  EXPECT_DOUBLE_EQ(waits.Longest(), 48.0);
}

TEST(
  GalPipelineWaits,
  TimeOutOfViewIsNoWaitAndAStalledFrameIs
)
{
  scfa::gal::PipelineWaits waits;
  // the camera moved on, and the pipeline was there long before the draw came back
  waits.LeftOut("tank", At(0, 0));
  EXPECT_FALSE(waits.Drawn("tank", At(5000, 300)).has_value());
  EXPECT_EQ(waits.Count(), 0U);
  EXPECT_EQ(waits.OutOfView(), 1U);

  // back in view and still not built: the wait begins anew
  waits.LeftOut("ship", At(0, 0));
  waits.LeftOut("ship", At(5000, 300));
  EXPECT_DOUBLE_EQ(waits.Drawn("ship", At(5030, 302)).value_or(-1.0), 30.0);
  EXPECT_EQ(waits.OutOfView(), 2U);

  // one frame of three seconds: the player looked at the gap all the time
  waits.LeftOut("plane", At(0, 0));
  EXPECT_DOUBLE_EQ(waits.Drawn("plane", At(3000, 1)).value_or(-1.0), 3000.0);
}

TEST(
  GalPipelineWaits,
  AFailedBuildAndASwitchTurnedOffLeaveNothingBehind
)
{
  const bool before = scfa::gal::gPipelineWaitLog;
  scfa::gal::PipelineWaits waits;
  scfa::gal::gPipelineWaitLog = false;
  scfa::gal::NotePipelineMissing(waits, "tank");
  EXPECT_FALSE(waits.Any()) << "off: nothing is noted";

  scfa::gal::gPipelineWaitLog = true;
  scfa::gal::NotePipelineMissing(waits, "tank");
  scfa::gal::NotePipelineBuilt(waits, "tank", false, "test");
  EXPECT_FALSE(waits.Any());
  EXPECT_EQ(waits.Count(), 0U) << "nothing was drawn with it";

  scfa::gal::NotePipelineMissing(waits, "tank");
  scfa::gal::NotePipelineBuilt(waits, "tank", true, "test");
  EXPECT_EQ(waits.Count(), 1U);
  scfa::gal::gPipelineWaitLog = false;
  scfa::gal::NotePipelineBuilt(waits, "ship", true, "test");
  EXPECT_FALSE(waits.Any());
  EXPECT_EQ(waits.Count(), 0U) << "turned on again it counts anew";
  scfa::gal::gPipelineWaitLog = before;
}
