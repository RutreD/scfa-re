// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <algorithm>
#include <cstdint>

/**
 * Added in our engine implementation: where the time of a slow frame went, worked out from the moments a device notes
 * for each frame. All moments are milliseconds on one clock, the graphics card's included. Used by the slow frame log
 * (`d3d_SlowFrameLog`).
 */
namespace scfa::gal
{
  /**
   * The moments of one frame.
   */
  struct FrameMoments
  {
    std::uint64_t number = 0U;
    double begin = 0.0;        ///< the frame thread starts it: the wait of the frame before is over
    double displayWait = 0.0;  ///< how long it waited for the display before it took the mouse's messages
    double earlyCardWait = 0.0; ///< before that: how long it waited for the card to finish the picture due
    double submitted = 0.0;    ///< its commands have reached the card's queue
    double presentBegin = 0.0; ///< into the swap chain's Present
    double presentEnd = 0.0;
    double waitBegin = 0.0; ///< the wait for the next frame slot
    double waitEnd = 0.0;   ///< that slot is free: the frame thread starts the next frame
    double cardBegin = 0.0; ///< the card starts on its commands
    double cardEnd = 0.0;   ///< the card has done them
  };

  enum class SlowFrameCause : std::uint8_t
  {
    FrameThread, ///< the frame thread was busy with its own work
    Present,     ///< Present itself did not return
    CardHeld,    ///< the card stood still although the commands it was to run were queued
    CardStarved, ///< the card stood still because its next commands came late
    FenceLate,   ///< the card had finished the frame waited for, but the queue said so late
    CardBusy,    ///< the card worked all the time
  };

  [[nodiscard]] constexpr const char* SlowFrameCauseName(
    const SlowFrameCause cause
  ) noexcept
  {
    switch (cause) {
    case SlowFrameCause::FrameThread:
      return "frame thread's own work";
    case SlowFrameCause::Present:
      return "inside Present";
    case SlowFrameCause::CardHeld:
      return "card still with work queued";
    case SlowFrameCause::CardStarved:
      return "card still, no work queued";
    case SlowFrameCause::FenceLate:
      return "card done, queue late";
    case SlowFrameCause::CardBusy:
      return "card at work";
    }
    return "";
  }

  /**
   * The parts of one slow frame, in milliseconds.
   */
  struct SlowFrameParts
  {
    double wall = 0.0;        ///< start of the frame to the start of the next
    double ownWork = 0.0;     ///< of it, outside Present and the wait
    double present = 0.0;     ///< of it, inside Present and waiting for the display
    double wait = 0.0;        ///< of it, waiting for the card: for the frame slot and for the picture due
    double cardHeld = 0.0;    ///< the card still before the frame waited for, with that frame's commands queued
    double cardStarved = 0.0; ///< the card still before the frame waited for, without them
    double fenceLate = 0.0;   ///< from the card's end of the frame waited for to the end of the wait
    SlowFrameCause cause = SlowFrameCause::CardBusy;
  };

  /**
   * `slow` waited for `waitedFor` (an earlier frame), and `before` is the one the card ran just before that. The cause
   * is the largest of the parts that make a frame late; a card that was never still leaves CardBusy.
   */
  [[nodiscard]] constexpr SlowFrameParts ExplainSlowFrame(
    const FrameMoments& slow,
    const FrameMoments& waitedFor,
    const FrameMoments& before
  ) noexcept
  {
    SlowFrameParts parts;
    parts.wall = slow.waitEnd - slow.begin;
    parts.present = slow.presentEnd - slow.presentBegin + slow.displayWait;
    parts.wait = slow.waitEnd - slow.waitBegin + slow.earlyCardWait;
    parts.ownWork = parts.wall - parts.present - parts.wait;
    // Only what falls into this frame counts: a pause of the card before it began belongs to an earlier frame.
    const double free = std::max(before.cardEnd, slow.begin);
    const double queued = std::max(free, waitedFor.submitted);
    parts.cardHeld = std::max(0.0, waitedFor.cardBegin - queued);
    parts.cardStarved = std::max(0.0, std::min(waitedFor.cardBegin, waitedFor.submitted) - free);
    // A wait that found the slot free ends at once and says nothing about the queue.
    parts.fenceLate = std::max(0.0, slow.waitEnd - std::max(waitedFor.cardEnd, slow.waitBegin));

    struct Candidate
    {
      double time;
      SlowFrameCause cause;
    };
    const Candidate candidates[] = {
      {parts.cardHeld, SlowFrameCause::CardHeld},
      {parts.cardStarved, SlowFrameCause::CardStarved},
      {parts.fenceLate, SlowFrameCause::FenceLate},
      {parts.present, SlowFrameCause::Present},
    };
    // Smaller pauses than this are the ordinary gaps between two frames.
    constexpr double kOrdinaryGap = 3.0;
    double most = kOrdinaryGap;
    for (const Candidate& candidate : candidates) {
      if (candidate.time > most) {
        most = candidate.time;
        parts.cause = candidate.cause;
      }
    }
    if (parts.ownWork > parts.present + parts.wait) {
      parts.cause = SlowFrameCause::FrameThread;
    }
    return parts;
  }
} // namespace scfa::gal
