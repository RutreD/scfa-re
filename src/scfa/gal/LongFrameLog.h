// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation (`ren_LongFrameLog`): a frame that took long is written to the log with what the
// frame thread did in it, so a player's log says what a stutter was made of. It is on for everyone, so it only reads
// the clock where one of a few parts begins and ends, and writes at most a few lines a minute.

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>

namespace scfa::gal
{
  /**
   * `ren_LongFrameLog`: a frame longer than this many milliseconds is logged; 0 logs none.
   */
  extern int gLongFrameLog;

  enum class FramePart : std::uint8_t
  {
    Other, ///< everything outside the parts below
    SimStep,
    Interface,
    ScriptCleanup,
    ModelLoad,
    TextureLoad,
    DrawThread,
    Present,
    CardWait,
    Count,
  };

  inline constexpr std::size_t kFrameParts = static_cast<std::size_t>(FramePart::Count);

  struct FramePartTime
  {
    double milliseconds = 0.0;
    std::uint32_t calls = 0U;
  };

  using FramePartTimes = std::array<FramePartTime, kFrameParts>;

  /**
   * What the log says about long frames, and how often: at most kLinesPerMinute lines, the rest as one count. A frame
   * is long over the limit and half as long again as the frames usually are: a game held at 30 FPS has none in that.
   */
  class LongFrameLines
  {
  public:
    static constexpr std::uint32_t kLinesPerMinute = 10U;

    /**
     * The line for one frame that ended at `now` (seconds), or nothing to write.
     */
    [[nodiscard]] std::optional<std::string>
    Frame(double wallMilliseconds, double limitMilliseconds, const FramePartTimes& parts, double now);

  private:
    double mUsual = 0.0; // milliseconds, a running mean
    double mMinuteStart = -1.0e9;
    std::uint32_t mLines = 0U;
    std::uint32_t mLeftOut = 0U;
    double mLongestLeftOut = 0.0;
  };

  /**
   * The frame thread enters a part, and `EndFramePart` leaves it; one inside another stops the outer one's clock.
   */
  [[nodiscard]] FramePart BeginFramePart(FramePart part) noexcept;
  void EndFramePart(FramePart outer) noexcept;

  /**
   * The frame thread ends a frame: writes a line when it was long and a game is running.
   */
  void EndLongFrame() noexcept;

  /**
   * The window is minimised and nothing drawn: the time until the next frame is no frame.
   */
  void RestartLongFrame() noexcept;

  class FramePartScope
  {
  public:
    explicit FramePartScope(
      const FramePart part
    ) noexcept
      : mOuter(BeginFramePart(part))
    {}

    ~FramePartScope()
    {
      EndFramePart(mOuter);
    }

    FramePartScope(const FramePartScope&) = delete;
    FramePartScope& operator=(const FramePartScope&) = delete;

  private:
    FramePart mOuter;
  };
} // namespace scfa::gal
