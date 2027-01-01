// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation: what the long frame log says and how often (src/scfa/gal/LongFrameLog.h), and the
// thread that runs driver calls behind the frames (src/scfa/gal/backends/common/BackgroundWorker.h).

#include <atomic>
#include <chrono>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

#include "scfa/gal/backends/common/BackgroundWorker.h"
#include "scfa/gal/LongFrameLog.h"

namespace
{
  using scfa::gal::FramePart;
  using scfa::gal::FramePartTimes;
  using scfa::gal::LongFrameLines;
  using scfa::gal::backend::BackgroundWorker;

  FramePartTimes Parts(
    const double other,
    const double textures,
    const double step
  )
  {
    FramePartTimes parts{};
    parts[static_cast<std::size_t>(FramePart::Other)] = {other, 0U};
    parts[static_cast<std::size_t>(FramePart::TextureLoad)] = {textures, 3U};
    parts[static_cast<std::size_t>(FramePart::SimStep)] = {step, 1U};
    return parts;
  }

  TEST(
    LongFrameLines,
    NamesTheLargestPartFirstAndLeavesSmallOnesOut
  )
  {
    LongFrameLines lines;
    const auto line = lines.Frame(48.0, 33.0, Parts(9.0, 38.6, 0.4), 100.0);
    ASSERT_TRUE(line.has_value());
    EXPECT_EQ(*line, "long frame, 48.0 ms: textures loaded 38.6 ms (3), other 9.0 ms");
  }

  TEST(
    LongFrameLines,
    SaysNothingBelowTheLimitOrWhenOff
  )
  {
    LongFrameLines lines;
    EXPECT_FALSE(lines.Frame(33.0, 33.0, Parts(33.0, 0.0, 0.0), 1.0).has_value());
    EXPECT_FALSE(lines.Frame(500.0, 0.0, Parts(500.0, 0.0, 0.0), 2.0).has_value());
  }

  TEST(
    LongFrameLines,
    CountsWhatIsOverAMinutesShare
  )
  {
    LongFrameLines lines;
    std::uint32_t written = 0U;
    EXPECT_FALSE(lines.Frame(10.0, 33.0, Parts(10.0, 0.0, 0.0), 9.0).has_value());
    for (int frame = 0; frame < 25; ++frame) {
      for (int quick = 0; quick < 20; ++quick) {
        EXPECT_FALSE(lines.Frame(10.0, 33.0, Parts(10.0, 0.0, 0.0), 10.0 + frame).has_value());
      }
      written += lines.Frame(40.0 + frame, 33.0, Parts(40.0, 0.0, 0.0), 10.0 + frame).has_value() ? 1U : 0U;
    }
    EXPECT_EQ(written, LongFrameLines::kLinesPerMinute);
    // The first frame after the minute tells of the rest, a short one too, and only once.
    const auto rest = lines.Frame(10.0, 33.0, Parts(10.0, 0.0, 0.0), 71.0);
    ASSERT_TRUE(rest.has_value());
    EXPECT_EQ(*rest, "15 more long frames in that minute, the longest 64.0 ms");
    EXPECT_FALSE(lines.Frame(10.0, 33.0, Parts(10.0, 0.0, 0.0), 72.0).has_value());
    EXPECT_TRUE(lines.Frame(40.0, 33.0, Parts(40.0, 0.0, 0.0), 73.0).has_value());
  }

  TEST(
    LongFrameLines,
    AGameHeldAtThirtyFramesHasLongOnesOnlyAboveItsUsual
  )
  {
    LongFrameLines lines;
    EXPECT_TRUE(lines.Frame(33.4, 33.0, Parts(33.4, 0.0, 0.0), 0.0).has_value()); // the first has nothing to go by
    for (int frame = 1; frame < 300; ++frame) {
      EXPECT_FALSE(lines.Frame(33.4 + frame % 3, 33.0, Parts(33.4, 0.0, 0.0), frame / 30.0).has_value());
    }
    EXPECT_TRUE(lines.Frame(70.0, 33.0, Parts(70.0, 0.0, 0.0), 10.1).has_value());
  }

  TEST(
    BackgroundWorker,
    RunsEveryJobInOrderBeforeItStops
  )
  {
    BackgroundWorker worker;
    std::vector<int> order; // read after Stop, which joins the thread
    for (int round = 0; round < 2; ++round) {
      for (int job = 0; job < 50; ++job) {
        worker.Give([&order, job] {
          if (job == 0) {
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
          }
          order.push_back(job);
        });
      }
      worker.Stop();
      EXPECT_TRUE(worker.Idle());
      ASSERT_EQ(order.size(), 50U);
      for (int job = 0; job < 50; ++job) {
        EXPECT_EQ(order[static_cast<std::size_t>(job)], job);
      }
      order.clear(); // and once more: Give starts the thread again
    }
  }

  TEST(
    BackgroundWorker,
    LetsGoOfWhatAJobHoldsOnItsOwnThread
  )
  {
    std::atomic<bool> elsewhere{false};
    const std::thread::id here = std::this_thread::get_id();
    auto held = std::shared_ptr<int>(new int(1), [&elsewhere, here](int* const value) {
      elsewhere = std::this_thread::get_id() != here;
      delete value;
    });
    BackgroundWorker worker;
    worker.Give([kept = std::move(held)] {
      static_cast<void>(kept);
    });
    worker.Stop();
    EXPECT_TRUE(elsewhere);
  }

  /**
   * A job as small as a std::function keeps inside itself, and copies when it is moved (libc++).
   */
  struct SmallJob
  {
    struct Record
    {
      std::atomic<bool> ran{false};
      std::atomic<bool> giving{false};
      std::atomic<bool> outlived{false}; ///< a copy was let go in Give after the job had run
      std::thread::id giver = std::this_thread::get_id();
    };
    Record* record;

    explicit SmallJob(
      Record& where
    ) noexcept
      : record(&where)
    {}
    SmallJob(const SmallJob&) noexcept = default;
    ~SmallJob()
    {
      if (!record->giving || std::this_thread::get_id() != record->giver) {
        return;
      }
      for (int i = 0; i < 100 && !record->ran; ++i) { // time for the thread to take the job, if it can
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
      }
      if (record->ran) {
        record->outlived = true;
      }
    }
    void operator()() const
    {
      record->ran = true;
    }
  };

  TEST(
    BackgroundWorker,
    NoCopyOfAJobStaysBehindWithItsGiver
  )
  {
    SmallJob::Record record;
    BackgroundWorker worker;
    BackgroundWorker::Job job = SmallJob(record);
    record.giving = true;
    worker.Give(std::move(job));
    record.giving = false;
    worker.Stop();
    EXPECT_TRUE(record.ran);
    EXPECT_FALSE(record.outlived);
  }
} // namespace
