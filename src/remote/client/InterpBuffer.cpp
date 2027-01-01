// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "remote/client/InterpBuffer.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <vector>

// Added in our engine implementation, server mode: see InterpBuffer.h.

namespace scfa::remote::client
{
  namespace
  {
    std::atomic<double> sSessionDisplayPace{1.0};
    std::atomic<std::int32_t> sSessionCatchUpBeats{0};
  } // namespace

  double SessionDisplayPace() noexcept
  {
    return sSessionDisplayPace.load(std::memory_order_relaxed);
  }

  void SetSessionDisplayPace(
    const double pace
  ) noexcept
  {
    sSessionDisplayPace.store(pace, std::memory_order_relaxed);
  }

  std::int32_t SessionCatchUpBeats() noexcept
  {
    return sSessionCatchUpBeats.load(std::memory_order_relaxed);
  }

  void SetSessionCatchUpBeats(
    const std::int32_t beats
  ) noexcept
  {
    sSessionCatchUpBeats.store(beats, std::memory_order_relaxed);
  }

  void CInterpBuffer::Configure(
    const SInterpConfig& config
  ) noexcept
  {
    mConfig = config;
    mConfig.floorBeats = std::max<std::int32_t>(mConfig.floorBeats, 0);
    mConfig.maxBeats = std::max(mConfig.maxBeats, mConfig.floorBeats);
    mConfig.synthBeats = std::max<std::int32_t>(mConfig.synthBeats, 0);
    mConfig.catchUpBeats = std::max<std::int32_t>(mConfig.catchUpBeats, 0);
    if (!mConfig.enabled) {
      mTarget = 0;
    } else if (!mConfig.adaptive) {
      mTarget = mConfig.floorBeats;
    } else {
      mTarget = std::clamp(mTarget, mConfig.floorBeats, mConfig.maxBeats);
    }
    mStats.mostTarget = std::max(mStats.mostTarget, mTarget);
  }

  void CInterpBuffer::SetBeatSeconds(
    const double seconds
  ) noexcept
  {
    if (seconds > 0.0) {
      if (std::abs(seconds - mBeatSeconds) > 1e-9) {
        // Another game speed: the gaps measured at the old one say nothing about the pace at this one.
        mPaceGaps.clear();
        mPaceBeats = 0.0;
        mPaceSeconds = 0.0;
      }
      mBeatSeconds = seconds;
    }
  }

  SBeatStamp CInterpBuffer::OnView(
    const std::int32_t beat,
    const double serverSeconds,
    const double arrived,
    const bool stamped,
    const double readGap
  )
  {
    ++mStats.views;
    const double now = mStats.views > 1u ? std::max(arrived, mLastViewAt) : arrived;
    if (beat <= mWantedTick) {
      ++mStats.lateViews; // the display asked for this tick before it came
    }
    SBeatStamp stamp;
    stamp.beat = beat;
    if (beat <= mSynthUntil) {
      // A made-up beat took this display tick: the real one is applied at the tick already shown, with no time of its
      // own, and the next beat that gets display time starts from what the screen showed.
      stamp.kind = EBeatKind::CatchUp;
      stamp.tick = std::max(mLastTick, 0);
      stamp.advanced = false;
      ++mStats.catchUps;
    } else {
      stamp.kind = EBeatKind::Real;
      stamp.tick = std::max(beat, mLastTick + 1);
      stamp.advanced = true;
    }
    mLastTick = stamp.tick;
    mFirstBeat = mFirstBeat < 0 ? beat : mFirstBeat;
    mLastRealBeat = std::max(mLastRealBeat, beat);

    // An outage (no view at all for longer than `kOutageSeconds`: a cut, the server's own pause in sending) isn't
    // jitter: no depth would have covered it, so neither its first view nor those that come in the burst behind it size
    // it. The burst lasts while views come faster than half a beat apart (the held-back views, as fast as the link
    // delivers them); the first view after a normal gap is a sample again. A gap in reading the link is the same: the
    // views found after it came at some time within it.
    const double gap = now - mLastViewAt;
    if (mStats.views > 1u && gap > kOutageSeconds) {
      ++mStats.outages;
      mInOutageBurst = true;
    } else if (readGap > kReadGapBeats * mBeatSeconds) {
      mInOutageBurst = true;
    } else if (mInOutageBurst && gap >= kBurstGapBeats * mBeatSeconds) {
      mInOutageBurst = false;
    }
    mLastViewAt = now;
    // The server's own pace, from its stamps alone (the link's jitter isn't in them): a server that runs under the
    // game speed (a loaded machine, a host that waits for its players) sends fewer beats a second than the display
    // shows. A gap the server stood in (a pause, a hitch an outage long past the beats' own time) is no pace, and
    // neither is one that ends or begins at a view without the server's stamp, nor one with far more beats than its
    // time holds (views missed, a whole view after a reconnect). After an outage on this side the views may be another
    // host's, stamped by another clock (a reconnect, a change of host): the gap across it measures nothing. What was
    // measured before stays until the next views replace it, as after most outages the server is the same.
    // The transits measured before stay as well, but the views after it are a stretch of their own (`Resize`).
    if (gap > kOutageSeconds + mBeatSeconds) {
      mPaceBeat = -1;
      ++mStretch;
    }
    if (stamped && mPaceBeat >= 0 && beat > mPaceBeat && serverSeconds > mPaceServerSeconds) {
      const SPaceGap gap{static_cast<double>(beat - mPaceBeat), serverSeconds - mPaceServerSeconds};
      if (std::abs(gap.seconds - gap.beats * mBeatSeconds) <= kOutageSeconds) {
        mPaceGaps.push_back(gap);
        mPaceBeats += gap.beats;
        mPaceSeconds += gap.seconds;
        while (mPaceGaps.size() > kPaceWindow) {
          mPaceBeats -= mPaceGaps.front().beats;
          mPaceSeconds -= mPaceGaps.front().seconds;
          mPaceGaps.pop_front();
        }
      }
    }
    mPaceBeat = stamped ? beat : -1;
    mPaceServerSeconds = stamped ? serverSeconds : 0.0;
    mStats.serverPace = ServerPace();
    // Nor do the views held before the display took its first beat: they came while the game loaded on both sides, and
    // the display starts from what is held then.
    if (!mInOutageBurst && mShownTick >= 0) {
      mTransits.push_back({now - serverSeconds, mStretch});
      while (mTransits.size() > kWindow) {
        mTransits.pop_front();
      }
    }
    Resize(now);
    return stamp;
  }

  void CInterpBuffer::Resize(
    const double now
  )
  {
    // The views' lateness: each one's transit (arrival minus the server's stamp) against the quickest of its stretch in
    // the window, so neither clock's start matters. Across a silence the server's clock may be another host's: against
    // one quickest view for both, the step between the two clocks would read as lateness, and orders would show late
    // by it. Lost datagrams show here too: a view behind one waits for its resend.
    if (mTransits.size() >= 2u) {
      std::vector<double> lateness;
      lateness.reserve(mTransits.size());
      for (auto first = mTransits.begin(); first != mTransits.end();) {
        const auto last = std::find_if(first, mTransits.end(), [&first](const STransit& transit) {
          return transit.stretch != first->stretch;
        });
        const double quickest = std::min_element(first, last, [](const STransit& a, const STransit& b) {
          return a.seconds < b.seconds;
        })->seconds;
        for (; first != last; ++first) {
          lateness.push_back(first->seconds - quickest);
        }
      }
      std::sort(lateness.begin(), lateness.end());
      const std::size_t n = lateness.size();
      const double median = lateness[n / 2u];
      const std::size_t at95 =
        std::min(n - 1u, static_cast<std::size_t>(std::ceil(0.95 * static_cast<double>(n))) - 1u);
      const double p95 = lateness[at95];
      mStats.latenessMedianMs = median * 1000.0;
      mStats.lateness95Ms = p95 * 1000.0;

      if (mConfig.enabled && mConfig.adaptive && n >= kWarmup) {
        // One beat, and the margin by which the slowest views (the 95th percentile) come later than the usual ones,
        // with a little slack: the plan's "1 tick plus a jitter margin measured from arrival times", the floor below
        // it.
        const double margin = (p95 - median) / mBeatSeconds;
        std::int32_t need = std::max<std::int32_t>(1, static_cast<std::int32_t>(std::ceil(margin + kSlackBeats)));
        need = std::clamp(need, mConfig.floorBeats, mConfig.maxBeats);
        if (need > mTarget) {
          mTarget = need; // at once: a late view would stall the picture
          ++mStats.raised;
          mShorterSince = -1.0;
        } else if (need < mTarget) {
          // Slowly: each beat less is a beat of display time taken back, and the views' lateness comes in bursts.
          if (mShorterSince < 0.0) {
            mShorterSince = now;
          } else if (now - mShorterSince >= (mTarget - need >= 2 ? kShrinkFastSeconds : kShrinkSeconds)) {
            --mTarget;
            ++mStats.lowered;
            mShorterSince = now;
          }
        } else {
          mShorterSince = -1.0;
        }
      }
    }
    if (!mConfig.enabled) {
      mTarget = 0;
    } else if (!mConfig.adaptive) {
      mTarget = mConfig.floorBeats;
    } else {
      mTarget = std::clamp(mTarget, mConfig.floorBeats, mConfig.maxBeats);
    }
    mStats.mostTarget = std::max(mStats.mostTarget, mTarget);
  }

  std::optional<SBeatStamp> CInterpBuffer::OnUnderrun(
    const double now,
    const bool mayMakeUp
  )
  {
    if (mLastRealBeat < 0) {
      return std::nullopt; // nothing shown yet: the session isn't playing
    }
    const std::int32_t wanted = mLastTick + 1;
    const bool newTick = wanted > mWantedTick;
    if (newTick) {
      mWantedTick = wanted;
      ++mStats.underruns;
    }
    const std::int32_t ahead = wanted - mLastRealBeat;
    if (mConfig.enabled && mayMakeUp && ahead >= 1 && ahead <= mConfig.synthBeats) {
      SBeatStamp stamp;
      stamp.kind = EBeatKind::Synthesized;
      stamp.beat = mLastRealBeat;
      stamp.tick = wanted;
      stamp.advanced = true;
      stamp.ahead = ahead;
      mLastTick = wanted;
      mSynthUntil = wanted;
      ++mStats.synthesized;
      return stamp;
    }
    if (newTick) {
      ++mStats.stalls;
    }
    if (!mStalled) {
      mStalled = true;
      mStallStart = now;
    }
    return std::nullopt;
  }

  void CInterpBuffer::OnLoaded() noexcept
  {
    mTransits.clear();
    mShorterSince = -1.0;
    mTarget = mConfig.enabled ? mConfig.floorBeats : 0;
  }

  void CInterpBuffer::OnTaken(
    const SBeatStamp& stamp,
    const double now
  ) noexcept
  {
    if (!stamp.advanced) {
      return; // a catch-up beat: the display stays where it was
    }
    mShownTick = stamp.tick;
    mShownAt = now;
    if (Depth(now) - static_cast<double>(mTarget) <= kRepayBeats) {
      mBehindSince = -1.0;
    } else if (mBehindSince < 0.0) {
      mBehindSince = now;
    }
    if (mStalled) {
      mStalled = false;
      const double stalled = now - mStallStart;
      mStats.stallSeconds += stalled;
      mStats.longestStall = std::max(mStats.longestStall, stalled);
    }
  }

  double CInterpBuffer::Depth(
    const double now
  ) const noexcept
  {
    if (mLastRealBeat < 0 || mShownTick < 0) {
      return static_cast<double>(mTarget);
    }
    // Both ends move on between their steps: the newest view as the next is due, the display through its tick. Each
    // goes at most one beat past its last step (a late view; a display waiting at the end of its tick).
    const double sinceView = std::clamp((now - mLastViewAt) / mBeatSeconds, 0.0, 1.0);
    const double sinceShown = std::clamp((now - mShownAt) / mBeatSeconds, 0.0, 1.0);
    return (static_cast<double>(mLastRealBeat) + sinceView) - (static_cast<double>(mShownTick) + sinceShown);
  }

  double CInterpBuffer::Skew(
    const double now
  ) const noexcept
  {
    if (mLastRealBeat < 0 || mShownTick < 0) {
      return 0.0;
    }
    double off = static_cast<double>(mTarget) - Depth(now);
    if (off < -kRepayBeats && (mBehindSince < 0.0 || now - mBehindSince < kRepaySeconds)) {
      off = -kRepayBeats; // a long frame's time is still being made up for by the session's clock
    }
    // The depth's error alone: the server's pace reaches the display as a rate of its own (`ServerPace`). Steered by
    // the error only, the display kept a server 7 % under the game speed by standing over two beats ahead of it (3 %
    // a beat of error): past the newest view at any target under three, every beat on the screen made up.
    return std::clamp(off * kSkewPerBeat, -kMaxSkew, kMaxSkew);
  }

  double CInterpBuffer::ServerPace() const noexcept
  {
    if (!mConfig.enabled || mPaceGaps.size() < kPaceWarmup || mPaceSeconds <= 0.0) {
      return 1.0;
    }
    return std::clamp(mPaceBeats / mPaceSeconds * mBeatSeconds, kLeastPace, kMostPace);
  }

  std::int32_t CInterpBuffer::TargetDepth() const noexcept
  {
    return mTarget;
  }
} // namespace scfa::remote::client
