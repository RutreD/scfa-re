// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation (see LongFrameLog.h).

#include "scfa/gal/LongFrameLog.h"

#include "scfa/core/memory/MemoryRefusal.h"
#include "scfa/core/utils/Logging.h"

namespace scfa::gal
{
  int gLongFrameLog = 33;

  namespace
  {
    using Clock = std::chrono::steady_clock;

    [[nodiscard]] double Milliseconds(
      const Clock::duration duration
    ) noexcept
    {
      return std::chrono::duration<double, std::milli>(duration).count();
    }

    /**
     * The frame thread's clock. Parts are entered on other threads too (a worker reads one); those don't count.
     */
    struct FrameClock
    {
      FramePartTimes parts{};
      FramePart current = FramePart::Other;
      Clock::time_point since{};
      Clock::time_point frameStart{};
      Clock::time_point lastStep{};
      LongFrameLines lines;

      void Switch(
        const FramePart to
      ) noexcept
      {
        const Clock::time_point now = Clock::now();
        parts[static_cast<std::size_t>(current)].milliseconds += Milliseconds(now - since);
        since = now;
        current = to;
      }
    };

    FrameClock sClock;
    thread_local bool tFrameThread = false;
  } // namespace

  FramePart BeginFramePart(
    const FramePart part
  ) noexcept
  {
    if (!tFrameThread) {
      return FramePart::Count;
    }
    const FramePart outer = sClock.current;
    sClock.Switch(part);
    ++sClock.parts[static_cast<std::size_t>(part)].calls;
    if (part == FramePart::SimStep) {
      sClock.lastStep = sClock.since;
    }
    return outer;
  }

  void EndFramePart(
    const FramePart outer
  ) noexcept
  {
    if (outer != FramePart::Count) {
      sClock.Switch(outer);
    }
  }

  void RestartLongFrame() noexcept
  {
    if (tFrameThread) {
      sClock.since = Clock::now();
      sClock.frameStart = sClock.since;
      sClock.parts = FramePartTimes{};
    }
  }

  void EndLongFrame() noexcept
  {
    if (!tFrameThread) {
      tFrameThread = true;
      sClock.since = Clock::now();
      sClock.frameStart = sClock.since;
      return;
    }
    sClock.Switch(sClock.current);
    const Clock::time_point now = sClock.since;
    // Menus and loading screens have long frames of their own; only a game that runs steps the sim.
    constexpr std::chrono::seconds kGameRuns{2};
    if (sClock.lastStep != Clock::time_point{} && now - sClock.lastStep < kGameRuns + (now - sClock.frameStart)) {
      try {
        const scfa::MayBeRefused without(scfa::RefusableRequest::LogLine);
        const std::optional<std::string> line = sClock.lines.Frame(
          Milliseconds(now - sClock.frameStart),
          static_cast<double>(gLongFrameLog),
          sClock.parts,
          std::chrono::duration<double>(now.time_since_epoch()).count()
        );
        if (line) {
          scfa::Logf("%s", line->c_str());
        }
      } catch (...) {
        // No memory for a log line: the frame goes unlogged.
      }
    }
    sClock.parts = FramePartTimes{};
    sClock.frameStart = now;
  }
} // namespace scfa::gal
