// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation (issue #1413): how many finished pictures may wait for the display with vertical
// sync, and when a drawn picture is shown. The system lets three wait, and each is a refresh between the mouse and what
// it moves on the screen. The main loop waits for the display, then takes the mouse's messages, draws and shows. No
// graphics header, so the tests give the times (tests/gal/DisplayPaceTests.cpp).

#include <algorithm>
#include <bit>
#include <chrono>
#include <cstdint>
#include <utility>

namespace scfa::gal
{
  /**
   * `ren_FramesAhead`: 1 or 2 pictures wait for the display at most; 0 chooses, one in the menus and two in a match,
   * and one more where refreshes are missed. 3 or more: the frames do not follow the display (FollowsDisplay).
   */
  inline int gFramesAhead = 0;

  /**
   * What the main loop tells the device once a frame.
   */
  struct ShownScene
  {
    bool world = false;     ///< a match, a replay or the editor's map is on the screen, not a menu
    double refreshMs = 0.0; ///< between two pictures of the display; 0: not known
  };
  inline ShownScene gShownScene;

  /**
   * When the main loop last took the mouse's messages: what the picture drawn next shows of it.
   */
  inline std::chrono::steady_clock::time_point gInputTaken{};

  /**
   * What the system allows by itself.
   */
  inline constexpr int kFramesAheadMost = 3;

  /**
   * @brief Whether the frames wait for the display. Otherwise the system's queue paces them, and every picture is shown
   * when the next frame starts: the way it was before.
   */
  [[nodiscard]] constexpr bool FollowsDisplay(
    const int setting
  ) noexcept
  {
    return setting < kFramesAheadMost;
  }

  /**
   * @brief Whether a picture is shown as soon as it is drawn. Otherwise the next frame shows it at its start, before it
   * takes the mouse's messages.
   *
   * A match keeps its picture: the draw thread and the card work on it beside the interface and the simulation's news,
   * and where a limit spaces the frames, the pictures come at even times. A menu has little to do in between.
   */
  [[nodiscard]] constexpr bool ShowsWhenDrawn(
    const ShownScene scene,
    const bool vsync,
    const int setting
  ) noexcept
  {
    return !scene.world && vsync && FollowsDisplay(setting);
  }

  /**
   * @brief How many pictures may wait for the display.
   *
   * With one, the next picture is begun when the display has taken the last, so that both the processor's and the
   * card's work on it have to fit into one refresh. A match has two: the card draws one picture while the processor
   * prepares the next. Where refreshes are missed with these, one more is allowed for a while. A match then has the
   * three of the system, so it is never drawn slower than by the system's own queue, and never shown later.
   */
  class DisplayPace
  {
  public:
    [[nodiscard]] int Allowed(
      const int setting,
      const bool world
    ) const noexcept
    {
      if (setting > 0) {
        return std::min(setting, kFramesAheadMost);
      }
      return (world ? 2 : 1) + (mAnotherFor > 0 ? 1 : 0);
    }

    /**
     * @brief A picture was shown and the display waited for.
     *
     * @param frameMs From the end of the last wait to the end of this one.
     * @param waitMs The part of it that was the wait. None: something else holds the frames, and pictures that wait
     * would not come sooner.
     * @param scene What was shown, and how long the display takes between two pictures.
     */
    void Note(
      const double frameMs,
      const double waitMs,
      const ShownScene scene
    ) noexcept
    {
      if (mAnotherFor > 0) {
        if (--mAnotherFor == 0) {
          mMissed = 0U;
          mOften = 0.0;
          mGood = 0;
        }
        return;
      }
      const bool missed = scene.refreshMs > 0.0 && frameMs > 1.5 * scene.refreshMs && waitMs > 0.25;
      mMissed = (mMissed << 1U) | (missed ? 1U : 0U);
      mOften = missed ? mOften + kMissWeighs : std::max(mOften - frameMs / 1000.0, 0.0);
      if (scene.world ? mOften >= kOftenInAMatch : std::popcount(mMissed) >= kMissedInMenus) {
        mAnotherFor = mNextFor;
        mNextFor = std::min(mNextFor * 2, kLongest);
      } else if (++mGood >= kShortest) {
        mGood = 0;
        mNextFor = std::max(mNextFor / 2, kShortest);
      }
    }

  private:
    static constexpr int kMissedInMenus = 4;
    // In a match, by time, so that it holds for every display: two in half a second, as with a card that needs a little
    // more than a refresh, or one a second for three seconds, as with another program on the card. Menus keep to the
    // mouse: one a second is hardly seen there, a picture more is.
    static constexpr double kMissWeighs = 2.0; // seconds in time that make up for one
    static constexpr double kOftenInAMatch = 3.4;
    static constexpr int kShortest = 600;
    static constexpr int kLongest = 9600;

    std::uint32_t mMissed = 0U; ///< of the last 32 pictures, those that missed a refresh
    double mOften = 0.0;        ///< more with each missed refresh, less with the time of those that did not
    int mAnotherFor = 0;        ///< pictures left with one more allowed
    int mNextFor = kShortest;
    int mGood = 0; ///< pictures since the last step back towards the shortest
  };

  /**
   * @brief How many shown pictures the display has not taken yet. The system raises one signal for each it takes.
   */
  class PicturesOut
  {
  public:
    void Shown() noexcept
    {
      ++mOut;
    }
    /**
     * A signal came. One that no picture is out for belongs to a time before the count.
     */
    void Taken() noexcept
    {
      mOut = std::max(mOut - 1, 0);
    }
    /**
     * Whether the next picture has to wait for a signal when at most `allowed` wait for the display.
     */
    [[nodiscard]] bool MustWait(
      const int allowed
    ) const noexcept
    {
      return mOut >= allowed;
    }
    [[nodiscard]] bool None() const noexcept
    {
      return mOut == 0;
    }

  private:
    int mOut = 0;
  };

  /**
   * @brief Whether the display takes pictures at all. One that is off and a hidden window take none, and a wait for
   * each would hold every frame to its time limit.
   *
   * A picture it takes is no proof that it takes them in time again: a window under another one can get each of its
   * pictures shown only after some newer ones. So a silent display rests, and then one wait decides. Each time that
   * wait fails too, the next rest is twice as long.
   */
  class SilentDisplay
  {
  public:
    static constexpr std::chrono::milliseconds kLongestWait{100};
    static constexpr int kShortestRest = 60; ///< pictures taken before it is waited for again
    static constexpr int kLongestRest = 480;
    static constexpr int kTrial = 600; ///< pictures in time after which a rest is forgotten

    [[nodiscard]] bool Silent() const noexcept
    {
      return mLeft > 0;
    }
    /**
     * @brief A wait ended without an answer.
     *
     * @return Whether the display counts as silent from now on, and did not just before.
     */
    [[nodiscard]] bool Unanswered() noexcept
    {
      const bool trial = mTrial > 0;
      if (Silent() || (!trial && ++mUnanswered < kMost)) {
        return false;
      }
      mUnanswered = 0;
      mTrial = 0;
      mRest = trial ? std::min(mRest * 2, kLongestRest) : kShortestRest;
      mLeft = mRest;
      return !trial;
    }
    /**
     * It took a picture.
     */
    void Answered() noexcept
    {
      mUnanswered = 0;
      if (mLeft > 0) {
        if (--mLeft == 0) {
          mTrial = kTrial;
        }
      } else if (mTrial > 0) {
        --mTrial;
      }
    }

  private:
    static constexpr int kMost = 3;

    int mUnanswered = 0; ///< waits in a row
    int mRest = kShortestRest;
    int mLeft = 0;  ///< of the rest; none: it is not silent
    int mTrial = 0; ///< pictures left in which one wait without an answer is enough
  };

  /**
   * @brief The pictures a swap chain has out, by the signals the system raises for them.
   *
   * `signal(longest)` waits that long for the next one and says whether it came. A signal that is late still comes:
   * another program can hold the card or the display for longer than any wait here. So a wait that ends without one
   * leaves the count as it is. Begun at zero then, it would stay too low by the pictures that come later, and each of
   * them would be a refresh between the mouse and the screen for as long as the swap chain lives.
   */
  class DisplaySignals
  {
  public:
    using Milliseconds = std::chrono::milliseconds;

    enum class Followed
    {
      Yes,
      No,
      WentSilent, ///< not, and the display counts as silent from now on
    };

    /**
     * A picture went to the display.
     */
    void Shown() noexcept
    {
      mOut.Shown();
    }

    /**
     * Pictures that were out are gone, as with a new size: the next picture begins the count anew.
     */
    void Gone() noexcept
    {
      mGone = true;
    }

    [[nodiscard]] bool Silent() const noexcept
    {
      return mSilent.Silent();
    }

    /**
     * Before a picture is shown, whose own signal counts.
     */
    template <class Signal>
    void BeforePicture(
      Signal&& signal
    )
    {
      if (std::exchange(mGone, false)) {
        CountAnew(signal, false);
      } else if (mDoubt > 0 && !Silent() && --mDoubt == 0) {
        CountAnew(signal, true);
      } else {
        Take(signal);
      }
    }

    template <class Signal>
    [[nodiscard]] bool MustWait(
      const int allowed,
      Signal&& signal
    )
    {
      if (Silent()) {
        return false;
      }
      Take(signal);
      return mOut.MustWait(allowed);
    }

    /**
     * Returns once at most `allowed` pictures are out, or after the longest wait. A silent display is not waited for.
     */
    template <class Signal>
    [[nodiscard]] Followed WaitFor(
      const int allowed,
      Signal&& signal
    )
    {
      if (Silent()) {
        Gone(); // counted anew once it takes pictures again
        return Followed::No;
      }
      Take(signal);
      while (mOut.MustWait(allowed)) {
        if (!signal(SilentDisplay::kLongestWait)) {
          return mSilent.Unanswered() ? Followed::WentSilent : Followed::No;
        }
        mOut.Taken();
      }
      mSilent.Answered();
      return Followed::Yes;
    }

    template <class Signal>
    void Take(
      Signal&& signal
    )
    {
      while (signal(Milliseconds{0})) {
        mOut.Taken();
      }
    }

  private:
    /**
     * Takes the signals of what is out first, or each would later stand for a newer picture. A display that is silent
     * is only asked; once it answers it has the whole time for each.
     *
     * Those that do not come may be gone or only late. So it counts from zero, and once more after some pictures, then
     * also waiting for signals that nothing is out for.
     */
    template <class Signal>
    void CountAnew(
      Signal&& signal,
      const bool again
    )
    {
      const Milliseconds longest = Silent() ? SilentDisplay::kLongestWait : Milliseconds{50};
      while (signal((mOut.None() && !again) || Silent() ? Milliseconds{0} : longest)) {
        mSilent.Answered(); // a display that was off is back
        mOut.Taken();
      }
      if (!Silent()) { // else what it was given may still come
        mDoubt = mOut.None() ? 0 : kDoubtFor;
        mOut = {};
      }
    }

    static constexpr int kDoubtFor = 30;

    PicturesOut mOut;
    SilentDisplay mSilent;
    bool mGone = false;
    int mDoubt = 0; ///< pictures until the count is checked
  };

  /**
   * @brief A device's wait for the display: what is allowed, and the clock that DisplayPace reads.
   */
  class DisplayWait
  {
  public:
    /**
     * A picture went to the display.
     */
    void Shown() noexcept
    {
      mShown = true;
    }

    /**
     * @brief Runs `wait(allowed)` when a picture was shown since the last call.
     *
     * @param wait Returns once at most `allowed` pictures wait for the display; false when nothing could be waited
     * for, as with a hidden window.
     */
    template <class Wait>
    void Run(
      Wait&& wait
    )
    {
      if (!std::exchange(mShown, false)) {
        return;
      }
      if (!FollowsDisplay(gFramesAhead)) {
        mLastEnd = {};
        return;
      }
      using Clock = std::chrono::steady_clock;
      const ShownScene scene = gShownScene;
      if (scene.world != std::exchange(mWorld, scene.world)) {
        mPace = DisplayPace{};
      }
      const Clock::time_point begin = Clock::now();
      const bool waited = wait(mPace.Allowed(gFramesAhead, scene.world));
      const Clock::time_point end = waited ? Clock::now() : Clock::time_point{};
      if (waited && mLastEnd != Clock::time_point{} && gFramesAhead <= 0) {
        const auto ms = [](const Clock::duration time) {
          return std::chrono::duration<double, std::milli>(time).count();
        };
        mPace.Note(ms(end - mLastEnd), ms(end - begin), scene);
      }
      mLastEnd = end;
    }

  private:
    DisplayPace mPace;
    std::chrono::steady_clock::time_point mLastEnd{};
    bool mShown = false;
    bool mWorld = false;
  };
} // namespace scfa::gal
