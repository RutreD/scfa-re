// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <iterator>
#include <optional>

#include "scfa/gal/backends/common/RenderScale.h"

/**
 * Added in our engine implementation: a render resolution that follows the frame rate. The world is already drawn at
 * a share of the view and rebuilt to full size by the temporal resolve (RenderScale.h, `ren_RenderScale`); here that
 * share is chosen frame by frame so the card keeps a frame rate the player asked for. The share goes down only when
 * the frame is late and the frame thread spent part of it waiting for the card, so a frame the processor made late
 * never costs sharpness, and it goes back up as soon as the card has time to spare. A smaller share that does not
 * shorten the frame (a display's refresh paces it) is taken back.
 */
namespace scfa::gal
{
  /**
   * What the last presented frame took: written by the device when it presents, read by whoever paces the picture.
   * `gpuWaitMs` is how long the frame thread stood waiting for the card, to free a frame slot or to finish the picture
   * that the display takes next (a wait for the display itself is not counted); below 0 the device does not measure it.
   */
  struct FramePacing
  {
    float frameMs = 0.0f;
    float gpuWaitMs = -1.0f;
    std::uint32_t frame = 0U;
  };
  inline FramePacing gFramePacing;

  /**
   * The device presented a frame and has its next frame slot: `waitStart` is when it began to wait for that slot.
   * Frame thread only.
   */
  inline void NoteFramePresented(
    const std::chrono::steady_clock::time_point waitStart
  ) noexcept
  {
    static std::chrono::steady_clock::time_point sLast{};
    const std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now();
    const auto milliseconds = [](const std::chrono::steady_clock::duration span) {
      return std::chrono::duration<float, std::milli>(span).count();
    };
    gFramePacing.gpuWaitMs = milliseconds(now - waitStart);
    gFramePacing.frameMs = sLast == std::chrono::steady_clock::time_point{} ? 0.0f : milliseconds(now - sLast);
    sLast = now;
    ++gFramePacing.frame;
  }

  /**
   * The frame rate Adaptive holds: the player's own, 0 for none, but no more than the frame rate limit (0: none).
   */
  [[nodiscard]] inline float DynamicResolutionTargetFps(
    const float own,
    const float limitFps
  ) noexcept
  {
    if (!(own > 0.0f)) {
      return 0.0f;
    }
    return limitFps > 0.0f ? std::min(own, limitFps) : own;
  }

  /**
   * The fewest pixels Adaptive draws by itself: 960x540, half of each side of Full HD.
   */
  inline constexpr float kFewestAdaptivePixels = 960.0f * 540.0f;

  /**
   * The smallest share Adaptive draws a picture of this size at: the window, or the smaller one chosen for it. `own` is
   * the player's (`ren_RenderScaleFpsFloor`); below kSmallestRenderShare, or no number, it is what leaves
   * kFewestAdaptivePixels, between kSmallestRenderShare and a half:
   *
   * | Picture | Smallest share | Pixels |
   * |---|---|---|
   * | 1920x1080 and smaller | 50 % | 960x540 |
   * | 2560x1440 | 37.5 % | 960x540 |
   * | 3840x2160 | 33 % | 1280x720 |
   */
  [[nodiscard]] inline float DynamicResolutionFloorFor(
    const float own,
    const float width,
    const float height
  ) noexcept
  {
    if (own >= 0.33f) { // 0.33 stands for a third, as in the option
      return std::clamp(own, kSmallestRenderShare, 1.0f);
    }
    if (!(width > 0.0f && height > 0.0f)) {
      return 0.5f;
    }
    return std::clamp(std::sqrt(kFewestAdaptivePixels / (width * height)), kSmallestRenderShare, 0.5f);
  }

  /**
   * The share of a display for the share that was chosen under another display's ceiling: both go equally far below
   * what they may have. `floor` is the smallest share, and a ceiling below it stands.
   */
  [[nodiscard]] inline float DynamicResolutionShareFor(
    const float share,
    const float itsCeiling,
    const float ceiling,
    const float floor
  ) noexcept
  {
    const float part = itsCeiling > 0.0f ? std::min(share / itsCeiling, 1.0f) : 1.0f;
    return share == itsCeiling ? ceiling : std::clamp(part * ceiling, std::min(floor, ceiling), ceiling);
  }

  class DynamicResolution
  {
  public:
    struct Settings
    {
      float targetFps = 0.0f; ///< the frame rate to hold; 0 or less: the ceiling, always
      float floor = 0.5f;     ///< the smallest share
      float ceiling = 1.0f;   ///< the largest share: what the player set
    };

    static constexpr std::uint32_t kHoldFrames = 8U;   ///< frames a new share is kept before it is judged
    static constexpr std::uint32_t kFirstProbe = 120U; ///< frames at rest before a larger share is tried
    static constexpr std::uint32_t kIdleRaise = 30U;   ///< the same while the card is not the limit
    static constexpr float kRaise = 1.03f;             ///< what is tried then
    /**
     * The same after StartAt, as long as no frame was late: a display's refresh hides that the share is too small.
     */
    static constexpr float kStartRaise = 1.05f;
    static constexpr std::uint32_t kLongestBackoff = 16U; ///< a try that did not fit doubles the rest, up to this
    static constexpr float kLate = 1.02f;                 ///< a frame this many targets long is late
    static constexpr std::uint32_t kLateFrames = 5U;      ///< late frames in a row before the share goes down
    static constexpr float kSpare = 0.88f;                ///< under this many targets the card has time to spare
    /**
     * The same for the steady pace of the last kRecentFrames: uneven frames around a display's refresh are not late.
     */
    static constexpr float kSteadyLate = 1.03f;
    /**
     * Frames for which the steady pace is that late before the share goes down, whatever each of them is: where every
     * third frame is a short one, there never are kLateFrames in a row. A display's refresh is not late for so long.
     */
    static constexpr std::uint32_t kSteadyLateFrames = 8U;
    /**
     * A smaller share must shorten the frame by this much of the pixels it cut, or it is taken back; a larger one
     * tried after that may lengthen it by no more than this much of the pixels it added. Near the pace asked for, a
     * card whose work hardly follows the pixels gains 0.3 of them, and a frame that a display paces nothing.
     */
    static constexpr float kGainShare = 0.1f;
    static constexpr float kSmallestCut =
      0.95f; ///< a smaller share is at most this much of the last one: a cut that shows
    /**
     * The largest ceiling: a world drawn twice as wide and high as the view (RenderScale.h, kLargestRenderShare).
     */
    static constexpr float kLargestShare = 2.0f;
    /**
     * Frames whose typical one stands for the pace before a change, and the last of the hold that stand for it after.
     */
    static constexpr std::uint32_t kRecentFrames = 16U;
    static constexpr std::uint32_t kJudgedFrames = 5U;
    /**
     * Where those few frames differ by more than kEven of the frame time, a change is judged this many frames later,
     * by all kRecentFrames.
     */
    static constexpr std::uint32_t kMoreFrames = 10U;
    static constexpr float kEven = 0.01f;

    /**
     * One presented frame of `frameMs`, `gpuWaitMs` of it spent waiting for the card (below 0: not measured, the
     * ceiling is returned). Returns the share of the view's width and height the next frame draws the world at.
     */
    [[nodiscard]] float Frame(
      const Settings& settings,
      const float frameMs,
      const float gpuWaitMs
    ) noexcept
    {
      // The ceiling is the player's own setting: a floor above it gives way.
      const float ceiling = std::clamp(settings.ceiling, 0.1f, kLargestShare);
      const float floor = std::clamp(settings.floor, 0.1f, ceiling);
      if (!(settings.targetFps > 0.0f) || gpuWaitMs < 0.0f || !(frameMs > 0.0f)) {
        Reset();
        return ceiling;
      }
      if (!mRunning) {
        mRunning = true;
        mShare = mStart > 0.0f ? mStart : ceiling;
        mStartHolds = mStart > 0.0f;
        mFrameMs = 0.0f;
      }
      mShare = std::clamp(mShare, floor, ceiling);

      // A stall (a load, another program) counts as three targets at most, so one long frame moves the share little.
      const float target = 1000.0f / settings.targetFps;
      const float sample = std::min(frameMs, 3.0f * target);
      const float wait = std::min(gpuWaitMs, sample);
      if (mFrameMs <= 0.0f) {
        mFrameMs = sample;
        mWaitMs = wait;
      } else {
        mFrameMs += 0.25f * (sample - mFrameMs);
        mWaitMs += 0.25f * (wait - mWaitMs);
      }
      // The gain of a change is read from whole frame times, which may be many targets long.
      mRecent[mRecentAt++ % kRecentFrames] = frameMs;
      ++mSinceChange;
      mLateRun = sample > target * kLate ? mLateRun + 1U : 0U;
      const float steadyMs = SteadyRecent();
      mSteadyLateRun = steadyMs > target * kSteadyLate ? mSteadyLateRun + 1U : 0U;
      mNoGainRest -= mNoGainRest > 0U ? 1U : 0U;
      if (mHold > 0U) {
        --mHold;
        return mShare;
      }
      if (mJudge != Judge::None && !mJudgeAll && SpreadOfJudged() > kEven * mAnchorMs) {
        mJudgeAll = true;
        mHold = kMoreFrames;
        return mShare;
      }
      const float judgedMs = mJudgeAll ? steadyMs : TypicalRecent(kJudgedFrames);
      if (mJudge == Judge::Smaller) {
        // A smaller share that did not shorten the frame: the card's pixel work is not what paces it (a display's
        // refresh can hold the card's fence back just as a slow card does). Taken back, and not tried for a while.
        mJudge = Judge::None;
        const float cut = 1.0f - (mShare * mShare) / (mAnchorShare * mAnchorShare);
        if (judgedMs > mAnchorMs * (1.0f - kGainShare * cut)) {
          mNoGainRest = kFirstProbe * mNoGainBackoff;
          mNoGainBackoff = std::min(mNoGainBackoff * 2U, kLongestBackoff);
          mLargerCosts = false;
          Set(std::clamp(mAnchorShare, floor, ceiling), false);
          return mShare;
        }
        mNoGainBackoff = 1U;
      } else if (mJudge == Judge::Larger) {
        // A larger share tried while smaller ones gain nothing: kept unless the frame grew with it.
        mJudge = Judge::None;
        const float added = (mShare * mShare) / (mAnchorShare * mAnchorShare) - 1.0f;
        if (judgedMs > mAnchorMs * (1.0f + kGainShare * added)) {
          mLargerCosts = true;
          Set(std::clamp(mAnchorShare, floor, ceiling), false);
          return mShare;
        }
      }

      // Late for kLateFrames frames in a row, and on the whole: one long frame is a hitch, not the card's pace.
      const bool lateInARow = mFrameMs > target * kLate && mLateRun >= kLateFrames &&
        steadyMs > target * (SpreadOfJudged() > kEven * mFrameMs ? kSteadyLate : kLate);
      const bool late = lateInARow || mSteadyLateRun >= kSteadyLateFrames;
      const bool cardIsLimit = mWaitMs > std::max(0.5f, 0.12f * mFrameMs);
      mCard = !cardIsLimit || mFrameMs < target * kSpare ? Card::Room : (late ? Card::Late : Card::Full);
      mStartHolds = mStartHolds && !(late && cardIsLimit);
      if (late && cardIsLimit && mNoGainRest == 0U) {
        if (mShare > floor) {
          // The card's work follows the pixel count, the square of the share; aim a little under the target.
          const float factor = std::clamp(std::sqrt(0.96f * target / mFrameMs), 0.8f, kSmallestCut);
          if (mProbed && mSinceChange < 4U * kHoldFrames) {
            mBackoff = std::min(mBackoff * 2U, kLongestBackoff); // the larger share did not fit: try later
            if (mShare * factor < mBeforeProbe && factor == kSmallestCut) {
              mJudge = Judge::None; // the one before it did
              Set(std::clamp(mBeforeProbe, floor, mShare), false);
              return mShare;
            }
          }
          mJudge = Judge::Smaller;
          mAnchorShare = mShare;
          mAnchorMs = PaceOfNow(steadyMs);
          mJudgeAll = false;
          Set(std::max(floor, mShare * factor), false);
        }
        return mShare;
      }
      if (mShare >= ceiling) {
        return mShare;
      }
      if (mProbed && mSinceChange >= 4U * kHoldFrames) {
        mProbed = false; // the larger share held
        mBackoff = 1U;
      }
      if (mFrameMs < target * kSpare) {
        const float factor = std::clamp(std::sqrt(target * 0.94f / mFrameMs), 1.01f, 1.05f);
        mBackoff = 1U;
        mJudge = Judge::None;
        Set(std::min(ceiling, mShare * factor), false);
      } else if (late && cardIsLimit) {
        // Late, and smaller gained nothing: sharpness that costs no time is given back, a tenth at a time. Not past the
        // view's size: each step may cost a little that adds up, and late frames are no time for a larger world.
        const float most = std::min(ceiling, 1.0f);
        if (!mLargerCosts && mShare < most) {
          mJudge = Judge::Larger;
          mAnchorShare = mShare;
          mAnchorMs = PaceOfNow(steadyMs);
          mJudgeAll = false;
          Set(std::min(most, mShare * 1.1f), false);
        }
      } else if (
        mSinceChange >= (cardIsLimit && mNoGainRest == 0U && !mStartHolds ? kFirstProbe : kIdleRaise) * mBackoff
      ) {
        // Inside the band the frame time says nothing about spare time (a frame limit pins it): try a little more.
        mJudge = Judge::None;
        mBeforeProbe = mShare;
        Set(std::min(ceiling, mShare * (mStartHolds ? kStartRaise : kRaise)), true);
      }
      return mShare;
    }

    /**
     * The share the last Frame returned.
     */
    [[nodiscard]] float Share() const noexcept
    {
      return mShare;
    }

    /**
     * The smoothed frame time the last decision used, ms.
     */
    [[nodiscard]] float SmoothedFrameMs() const noexcept
    {
      return mFrameMs;
    }

    /**
     * The pace of the last frames, ms: a single long one does not change it.
     */
    [[nodiscard]] float SteadyFrameMs() const noexcept
    {
      return SteadyRecent();
    }

    /**
     * How the card did with the last frames, as of the last one that was judged.
     */
    enum class Card : std::uint8_t
    {
      Late, // it held the frames up, over the time they have
      Full, // in time, and the frame thread still waited for it: no room to be seen
      Room, // in time with room for more
    };
    [[nodiscard]] Card CardPace() const noexcept
    {
      return mCard;
    }

    /**
     * After Reset: the next Frame starts at this share, where the ceiling and the floor allow it. 0: at the ceiling.
     */
    void StartAt(
      const float share
    ) noexcept
    {
      mStart = share;
    }

    /**
     * Forgets what was measured: the next Frame starts at the ceiling.
     */
    void Reset() noexcept
    {
      mRunning = false;
      mStart = 0.0f;
      mStartHolds = false;
      mCard = Card::Full;
      mShare = 1.0f;
      mFrameMs = 0.0f;
      mWaitMs = 0.0f;
      mRecentAt = 0U;
      mHold = 0U;
      mSinceChange = 0U;
      mLateRun = 0U;
      mSteadyLateRun = 0U;
      mBackoff = 1U;
      mProbed = false;
      mJudge = Judge::None;
      mNoGainRest = 0U;
      mNoGainBackoff = 1U;
      mLargerCosts = false;
      mJudgeAll = false;
    }

  private:
    enum class Judge : std::uint8_t
    {
      None,
      Smaller, // a smaller share whose gain is still to be seen
      Larger,  // a larger share tried while smaller ones gain nothing
    };

    /**
     * The middle one of the last `count` frame times: a stall, and the short frames that catch up after it, stay
     * out of it.
     */
    [[nodiscard]] float TypicalRecent(
      const std::uint32_t count
    ) const noexcept
    {
      const std::uint32_t have = std::min(std::min(count, mRecentAt), kRecentFrames);
      if (have == 0U) {
        return mFrameMs;
      }
      float sorted[kRecentFrames];
      for (std::uint32_t back = 1U; back <= have; ++back) {
        sorted[back - 1U] = mRecent[(mRecentAt - back) % kRecentFrames];
      }
      std::sort(sorted, sorted + have);
      return sorted[have / 2U];
    }

    /**
     * The mean of the last kRecentFrames without the three shortest and the three longest: half as uneven as the middle
     * one, and what a display's early and late frames come to is its refresh.
     */
    [[nodiscard]] float SteadyRecent() const noexcept
    {
      constexpr std::uint32_t kLeftOut = 3U;
      if (mRecentAt < kRecentFrames) {
        return TypicalRecent(kRecentFrames);
      }
      float sorted[kRecentFrames];
      std::copy(std::begin(mRecent), std::end(mRecent), sorted);
      std::sort(std::begin(sorted), std::end(sorted));
      float sum = 0.0f;
      for (std::uint32_t index = kLeftOut; index < kRecentFrames - kLeftOut; ++index) {
        sum += sorted[index];
      }
      return sum / static_cast<float>(kRecentFrames - 2U * kLeftOut);
    }

    /**
     * The pace that a change is measured against. The mean still holds the frames of before a sudden load: once each of
     * the last few is longer than it, they are the pace, or the gain of the smaller share would look like none.
     */
    [[nodiscard]] float PaceOfNow(
      const float steadyMs
    ) const noexcept
    {
      float shortest = mRecent[(mRecentAt - 1U) % kRecentFrames];
      for (std::uint32_t back = 2U; back <= kJudgedFrames; ++back) {
        shortest = std::min(shortest, mRecent[(mRecentAt - back) % kRecentFrames]);
      }
      return shortest > steadyMs ? TypicalRecent(kJudgedFrames) : steadyMs;
    }

    /**
     * How far the judged frames lie apart, without the shortest and the longest.
     */
    [[nodiscard]] float SpreadOfJudged() const noexcept
    {
      float sorted[kJudgedFrames];
      for (std::uint32_t back = 1U; back <= kJudgedFrames; ++back) {
        sorted[back - 1U] = mRecent[(mRecentAt - back) % kRecentFrames];
      }
      std::sort(std::begin(sorted), std::end(sorted));
      return sorted[kJudgedFrames - 2U] - sorted[1];
    }

    void Set(
      const float share,
      const bool probe
    ) noexcept
    {
      mShare = share;
      mHold = kHoldFrames;
      mSinceChange = 0U;
      mProbed = probe;
    }

    bool mRunning = false;
    float mStart = 0.0f;      // the first share, 0: the ceiling
    bool mStartHolds = false; // it was given, and no frame was late since
    Card mCard = Card::Full;
    float mShare = 1.0f;
    float mFrameMs = 0.0f; // smoothed
    float mWaitMs = 0.0f;  // smoothed
    std::uint32_t mHold = 0U;
    std::uint32_t mSinceChange = 0U;
    std::uint32_t mLateRun = 0U;
    std::uint32_t mSteadyLateRun = 0U;
    std::uint32_t mBackoff = 1U;
    float mBeforeProbe = 1.0f;      // the share before the last try at a larger one
    bool mProbed = false;           // the last change was a try at a larger share
    Judge mJudge = Judge::None;     // the change whose effect on the frame time is still to be seen
    float mRecent[kRecentFrames]{}; // the last whole frame times, a ring
    std::uint32_t mRecentAt = 0U;
    float mAnchorShare = 1.0f; // the share and the typical frame time the judged change started from
    float mAnchorMs = 0.0f;
    bool mJudgeAll = false;         // its few frames were uneven: judged by all the recent ones
    std::uint32_t mNoGainRest = 0U; // frames in which the share is not lowered
    std::uint32_t mNoGainBackoff = 1U;
    bool mLargerCosts = false; // in that rest: a larger share made the frame longer
  };

  /**
   * Whether a world larger than the view is worth its targets while a frame rate is held. They cost time at any share
   * (passes over the whole of them), so a card that has to go to about the view's size or below is faster, and
   * sharper, without them. Then the ceiling is the view's size, until that has held the rate for a while.
   */
  class LargerWorld
  {
  public:
    /**
     * A tenth more pixels: less is not seen. Under a ceiling that allows less than twice that, half the way to it.
     */
    static constexpr float kWorthShare = 1.05f;
    static constexpr float kGiveUpMs = 5000.0f;           ///< at that share or below for this long: not worth it
    static constexpr float kTryMs = 10000.0f;             ///< the view's size held for this long: tried again
    static constexpr float kKeptMs = 10000.0f;            ///< above that share for this long: the try succeeded
    static constexpr std::uint32_t kLongestBackoff = 32U; ///< a try that failed doubles the wait, up to this
    static constexpr float kLongestFrameMs = 100.0f;      ///< a stall counts as this much time
    /**
     * A late frame takes this many times its length off the time held: a hitch now and then does not start it anew.
     */
    static constexpr float kLateCosts = 4.0f;

    /**
     * `worthIt`: what is assumed at first.
     */
    explicit LargerWorld(
      const bool worthIt = true
    ) noexcept
      : mStartsWorthIt(worthIt)
      , mWorthIt(worthIt)
    {}

    /**
     * One presented frame of `frameMs`, after which the world is drawn at `share`, at most `ceiling`.
     */
    void Frame(
      const float share,
      const float ceiling,
      const DynamicResolution::Card card,
      const float frameMs
    ) noexcept
    {
      const float ms = std::clamp(frameMs, 0.0f, kLongestFrameMs);
      const bool larger = share > std::min(kWorthShare, 0.5f * (1.0f + ceiling));
      if (mWorthIt) {
        mSmallMs = larger ? 0.0f : mSmallMs + ms;
        mLargeMs = larger ? mLargeMs + ms : 0.0f;
        if (mLargeMs >= kKeptMs) {
          mWait = 1U;
        }
        if (mSmallMs >= kGiveUpMs) {
          GiveUp();
        }
        return;
      }
      if (share < 1.0f || card == DynamicResolution::Card::Late) {
        mHeldMs = share < 1.0f ? 0.0f : std::max(0.0f, mHeldMs - kLateCosts * ms);
        return;
      }
      // A display that paces the frames hides the room there is, so a card that shows none is asked too, later.
      mHeldMs += card == DynamicResolution::Card::Room ? ms : 0.25f * ms;
      if (mHeldMs >= kTryMs * static_cast<float>(mWait)) {
        mWait = std::min(mWait * 2U, kLongestBackoff);
        mWorthIt = true;
        mSmallMs = 0.0f;
        mLargeMs = 0.0f;
      }
    }

    [[nodiscard]] bool WorthIt() const noexcept
    {
      return mWorthIt;
    }

    /**
     * The view's size from the next frame on, whatever the times above say.
     */
    void GiveUp() noexcept
    {
      mWorthIt = false;
      mHeldMs = 0.0f;
    }

    /**
     * Another setting, or no frame rate to hold: what was learned is forgotten.
     */
    void Reset() noexcept
    {
      *this = LargerWorld{mStartsWorthIt};
    }

  private:
    bool mStartsWorthIt = true;
    bool mWorthIt = true;
    float mSmallMs = 0.0f; // at kWorthShare or below, in one go
    float mLargeMs = 0.0f; // above it, in one go
    float mHeldMs = 0.0f;  // since it was given up: the view's size in time, in one go
    std::uint32_t mWait = 1U;
  };

  /**
   * Adaptive, the 3D resolution that goes by the frame time (docs/graphics/RESOLUTION_AND_SIZE.md): below the view's
   * size it holds the target frame rate. At the view's size, spare time first becomes more frames, up to the limit;
   * only a card that holds the limit too draws the world larger, up to the player's highest resolution.
   */
  class AdaptiveResolution
  {
  public:
    struct Settings
    {
      float targetFps = 0.0f; ///< the frame rate to hold (DynamicResolutionTargetFps); 0 or less: the ceiling, always
      float limitFps = 0.0f;  ///< the frame rate limit; 0: none, so the world is never drawn larger than the view
      float floor = 0.5f;     ///< the smallest share
      float ceiling = 1.0f;   ///< the largest one for this frame: above 1 only while Larger()
      float highest = 1.0f;   ///< the largest one the player allows
    };

    /**
     * One presented frame, as DynamicResolution::Frame.
     */
    [[nodiscard]] float Frame(
      const Settings& settings,
      const float frameMs,
      const float gpuWaitMs
    ) noexcept
    {
      const bool mayBeLarger = settings.highest > 1.0f && settings.limitFps > 0.0f;
      const bool larger = mayBeLarger && mLarger.WorthIt() && settings.ceiling > 1.0f;
      DynamicResolution::Settings frame;
      frame.targetFps = larger ? settings.limitFps : settings.targetFps;
      frame.floor = larger ? 1.0f : settings.floor;
      frame.ceiling = larger ? settings.ceiling : std::min(settings.ceiling, 1.0f);
      const float share = mController.Frame(frame, frameMs, gpuWaitMs);
      if (!mayBeLarger || !(settings.targetFps > 0.0f) || gpuWaitMs < 0.0f) {
        mLarger.Reset();
        return share;
      }
      const float smoothedMs = mController.SmoothedFrameMs();
      const float missed = share > 1.0f ? kFarFromIt : DynamicResolution::kLate;
      if (
        larger && mController.CardPace() == DynamicResolution::Card::Late &&
        smoothedMs > 1000.0f / settings.targetFps * missed
      ) {
        mLarger.GiveUp(); // not even the frame rate to hold: the view's size at most, in one step
        return share;
      }
      // Nor does a larger world stay that misses the limit all the time: at any share it costs frames then.
      const bool holdsLimit = mController.SteadyFrameMs() <= 1000.0f / settings.limitFps * DynamicResolution::kLate;
      mLarger.Frame(
        larger && !holdsLimit ? std::min(share, 1.0f) : share,
        frame.ceiling,
        larger || holdsLimit ? mController.CardPace() : DynamicResolution::Card::Late,
        frameMs
      );
      return share;
    }

    /**
     * Whether the next frame may draw the world larger than the view.
     */
    [[nodiscard]] bool Larger() const noexcept
    {
      return mLarger.WorthIt();
    }

    [[nodiscard]] float Share() const noexcept
    {
      return mController.Share();
    }

    /**
     * After Reset: the next Frame starts at this share, the view's size at most. 0: at the ceiling.
     */
    void StartAt(
      const float share
    ) noexcept
    {
      mController.StartAt(std::min(share, 1.0f));
    }

    /**
     * Forgets what was measured: the next Frame starts at the ceiling, and at the view's size at most.
     */
    void Reset() noexcept
    {
      mController.Reset();
      mLarger.Reset();
    }

  private:
    /**
     * A larger world with frames this many targets long goes at once. Nearer to it, it shrinks step by step.
     */
    static constexpr float kFarFromIt = 1.25f;

    DynamicResolution mController;
    LargerWorld mLarger{false};
  };

  /**
   * The share a game begins with: what the last one rested at soon after its start, once the first size had been
   * corrected and before the armies grew. A battle's share would begin the next game softer than it has to be. A game
   * that climbs from the share it was given tells only that the share was too small: the next one starts at the
   * ceiling.
   */
  class StartShare
  {
  public:
    static constexpr float kFromMs = 10000.0f; ///< from here on the frames count
    static constexpr float kToMs = 15000.0f;   ///< up to here
    static constexpr float kLongestFrameMs = 100.0f;
    static constexpr float kClimbed = 1.04f; ///< this many times the given share at the end: it was too small

    /**
     * A game began, `given` the share it starts at, 0 for the ceiling.
     */
    void Begin(
      const float given
    ) noexcept
    {
      *this = StartShare{};
      mLearns = true;
      mGiven = given;
    }

    /**
     * No start any more: nothing is learned from the frames that follow.
     */
    void Stop() noexcept
    {
      mLearns = false;
    }

    /**
     * One presented frame of `frameMs`, drawn at `share`. In the frame that ends the start: the share for the next
     * game, 0 for the ceiling.
     */
    [[nodiscard]] std::optional<float> Frame(
      const float share,
      const float frameMs
    ) noexcept
    {
      if (!mLearns) {
        return std::nullopt;
      }
      const float ms = std::clamp(frameMs, 0.0f, kLongestFrameMs);
      mPassedMs += ms;
      if (mPassedMs > kFromMs) {
        mSum += share * ms;
        mSumMs += ms;
      }
      if (mPassedMs < kToMs) {
        return std::nullopt;
      }
      mLearns = false;
      const float learned = mSum / mSumMs; // kLongestFrameMs is shorter than the part that counts
      return mGiven > 0.0f && learned > mGiven * kClimbed ? 0.0f : learned;
    }

  private:
    bool mLearns = false;
    float mGiven = 0.0f;
    float mPassedMs = 0.0f;
    float mSum = 0.0f;
    float mSumMs = 0.0f;
  };
} // namespace scfa::gal
