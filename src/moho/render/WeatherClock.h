// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation.
//
// The weather's time (Weather.h): how far what falls has fallen, how wet the ground is and how much snow lies, and how
// far each part of the weather has come: the thick air, the dimmed light, the rain, the snow and the storm. They come
// and go one after the other. All of it runs in real seconds, whatever the speed of the game, and stands while the game
// is paused; a storm's lightning has a time of its own (lightning/LightningModel.h). Pure arithmetic, so
// tests/environment/WeatherClockTests.cpp can run it without a game.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace moho
{
  /**
   * How many drops or flakes to draw: those under `count`. The one numbered n shows by (shown - n) / band, so more or
   * less rain adds or takes single drops where they are in their fall and none of them appears at once.
   */
  struct FallingDrops
  {
    std::uint32_t count = 0U;
    float shown = 0.0f;
    float band = 1.0f;
  };

  /**
   * The drops for `wanted` of them in all, the fading ones counted by how much they show.
   */
  [[nodiscard]] inline FallingDrops DropsFor(
    const float wanted
  ) noexcept
  {
    FallingDrops drops{};
    if (!(wanted > 0.0f)) {
      return drops;
    }
    drops.shown = wanted / 0.975f + 0.2f * std::min(wanted, 1000.0f); // what the faint ones lack
    drops.band = 400.0f + 0.05f * drops.shown;
    drops.count = static_cast<std::uint32_t>(std::ceil(drops.shown));
    return drops;
  }

  /**
   * How much the drop numbered `index` shows, 0 to 1, as the shader works it out.
   */
  [[nodiscard]] inline float DropShows(
    const FallingDrops& drops,
    const std::uint32_t index
  ) noexcept
  {
    return std::clamp((drops.shown - static_cast<float>(index)) / drops.band, 0.0f, 1.0f);
  }

  class WeatherClock
  {
  public:
    static constexpr int kNone = 0;
    static constexpr int kRain = 1;
    static constexpr int kSnow = 2;
    static constexpr int kStorm = 3;

    /**
     * The weather is gone: what comes next starts with a frame of no time and nothing in the air.
     */
    void Reset() noexcept
    {
      mLast = -1.0;
      mStep = 0.0f;
      mAir = mGloom = mRain = mSnowing = mStorm = Track{};
      mKind = kNone;
      mChanging = false;
    }

    /**
     * Moves to the wall clock's `now`, once per frame, towards weather `kind`. A storm takes `change` seconds to come
     * out of a clear sky or to go, rain and snow about 0.7 of it; 0 at once. The ground gets wet or snowed over in
     * `ramp` seconds of full rain or snow. In a pause weather chosen meanwhile still comes in; the rest stands.
     */
    void Advance(
      const double now,
      const bool paused,
      const int kind,
      const float change,
      const float ramp
    )
    {
      if (mLast < 0.0) {
        mLast = now;
      }
      const double elapsed = std::clamp(now - mLast, 0.0, kLongestFrame);
      mStep = static_cast<float>(elapsed);
      if (elapsed <= 0.0) {
        return; // the first frame, or the second view of one
      }
      mLast = now;
      mChanging = paused && (mChanging || kind != mKind);
      mKind = kind;
      if (!paused || mChanging) {
        MoveAir(mStep, kind, change);
        MoveGround(mStep, kind, ramp);
        mChanging = mChanging && !Settled(kind);
      }
      if (!paused) {
        mSeconds += elapsed;
        const std::array<float, 3> rain = RainFall();
        for (std::size_t axis = 0U; axis < rain.size(); ++axis) {
          mRainFallen[axis] += static_cast<double>(rain[axis]) * elapsed;
          mSnowFallen[axis] += static_cast<double>(kSnowFall[axis]) * elapsed;
        }
      }
    }

    /**
     * Seconds of falling so far: everything that moves in the weather goes by it.
     */
    [[nodiscard]] double Seconds() const noexcept
    {
      return mSeconds;
    }

    [[nodiscard]] float Wetness() const noexcept
    {
      return mWetness;
    }

    [[nodiscard]] float Snow() const noexcept
    {
      return mSnow;
    }

    /**
     * How much is in the air, 0 to 1: rain or snow, whichever is more.
     */
    [[nodiscard]] float Falling() const noexcept
    {
      return std::max(Rain(), Snowing());
    }

    /**
     * How thick the air of any weather has become, 0 to 1. It comes first and goes last.
     */
    [[nodiscard]] float Overcast() const noexcept
    {
      return mAir.Value();
    }

    /**
     * How much rain is in the air, 0 to 1, a storm's too.
     */
    [[nodiscard]] float Rain() const noexcept
    {
      return mRain.Value();
    }

    /**
     * How much snow is in the air, 0 to 1 (Snow() is the snow that lies).
     */
    [[nodiscard]] float Snowing() const noexcept
    {
      return mSnowing.Value();
    }

    /**
     * How far rain has grown into a storm, 0 to 1.
     */
    [[nodiscard]] float Storm() const noexcept
    {
      return mStorm.Value();
    }

    /**
     * How dark the clouds of rain or a storm are, 0 to 1; snow has none of it.
     */
    [[nodiscard]] float Gloom() const noexcept
    {
      return mGloom.Value();
    }

    /**
     * The part of the light that those clouds take.
     */
    [[nodiscard]] float Dimming() const noexcept
    {
      return 0.12f * Gloom() + 0.1f * Storm();
    }

    /**
     * How hard rain falls on units and ground, 0 to 1: 0.7 is full rain, 1 a full storm.
     */
    [[nodiscard]] float RainForce() const noexcept
    {
      return Rain() * (0.7f + 0.3f * Storm());
    }

    /**
     * Nothing of any weather is left, in the air or on the ground.
     */
    [[nodiscard]] bool Gone() const noexcept
    {
      return mAir.at <= 0.0f && mGloom.at <= 0.0f && mRain.at <= 0.0f && mSnowing.at <= 0.0f && mStorm.at <= 0.0f &&
        mWetness <= 0.0f && mSnow <= 0.0f;
    }

    /**
     * The speed of drops now, in world units a second: a storm's wind drives them aslant.
     */
    [[nodiscard]] std::array<float, 3> RainFall() const noexcept
    {
      const float storm = Storm();
      return {1.5f + 2.5f * storm, -32.0f, 0.6f + 0.9f * storm};
    }

    [[nodiscard]] static constexpr std::array<float, 3> SnowFall() noexcept
    {
      return kSnowFall;
    }

    /**
     * How far drops or flakes have fallen since the start, wrapped into a box of `size`. It is added up frame by frame,
     * so a new speed moves no drop from its place.
     */
    [[nodiscard]] std::array<float, 3> Fallen(
      const bool snow,
      const float size
    ) const noexcept
    {
      const std::array<double, 3>& way = snow ? mSnowFallen : mRainFallen;
      std::array<float, 3> wrapped{};
      for (std::size_t axis = 0U; axis < way.size(); ++axis) {
        wrapped[axis] = static_cast<float>(std::fmod(way[axis], static_cast<double>(std::max(size, 1.0e-3f))));
      }
      return wrapped;
    }

    /**
     * Seconds of the wall clock the last Advance moved on by, in a pause too: what fades by itself goes by it.
     */
    [[nodiscard]] float Step() const noexcept
    {
      return mStep;
    }

  private:
    static constexpr double kLongestFrame = 0.25;

    static constexpr std::array<float, 3> kSnowFall{0.6f, -2.2f, 0.3f};

    /**
     * One part of the weather on its way between 0 and 1. It may turn round anywhere without a jump, and starts and
     * ends slowly.
     */
    struct Track
    {
      float at = 0.0f;

      /**
       * Towards `goal` by `share` of the whole way.
       */
      void Move(
        const float goal,
        const float share
      ) noexcept
      {
        at = goal > at ? std::min(at + share, goal) : std::max(at - share, goal);
      }

      [[nodiscard]] float Value() const noexcept
      {
        return at * at * (3.0f - 2.0f * at);
      }
    };

    /**
     * What each part comes to once `kind` has come in full.
     */
    struct Goals
    {
      float air = 0.0f;
      float rain = 0.0f; // the gloom's and the wet ground's too
      float snow = 0.0f;
      float storm = 0.0f;
    };

    [[nodiscard]] static Goals GoalsOf(
      const int kind
    ) noexcept
    {
      Goals goals{};
      goals.air = kind != kNone ? 1.0f : 0.0f;
      goals.rain = kind == kRain || kind == kStorm ? 1.0f : 0.0f;
      goals.snow = kind == kSnow ? 1.0f : 0.0f;
      goals.storm = kind == kStorm ? 1.0f : 0.0f;
      return goals;
    }

    /**
     * Each part waits for the one before it: dark and thick air, then drops, then a storm out of the rain; and back
     * the storm, the drops, the light, the air.
     */
    void MoveAir(
      const float step,
      const int kind,
      const float change
    ) noexcept
    {
      const Goals goals = GoalsOf(kind);
      if (change <= 0.0f) {
        mAir.at = goals.air;
        mGloom.at = mRain.at = goals.rain;
        mSnowing.at = goals.snow;
        mStorm.at = goals.storm;
        return;
      }
      const float share = step / change;
      if (goals.storm > 0.0f) {
        if (mRain.at >= 0.6f) {
          mStorm.Move(1.0f, share / 0.5f);
        }
      } else {
        mStorm.Move(0.0f, share / 0.35f);
      }
      if (goals.rain > 0.0f ? mAir.at >= 0.5f : mStorm.at <= 0.5f) {
        mRain.Move(goals.rain, share / 0.5f);
      }
      if (goals.snow <= 0.0f || mAir.at >= 0.5f) {
        mSnowing.Move(goals.snow, share / 0.5f);
      }
      if (goals.rain > 0.0f) {
        mGloom.Move(1.0f, share / 0.4f);
      } else if (mRain.at <= 0.4f) {
        mGloom.Move(0.0f, share / 0.35f);
      }
      if (goals.air > 0.0f) {
        mAir.Move(1.0f, share / 0.4f);
      } else if (mRain.at <= 0.4f && mSnowing.at <= 0.4f && mGloom.at <= 0.5f) {
        mAir.Move(0.0f, share / 0.35f);
      }
    }

    /**
     * What lies builds up over `ramp` seconds of full rain or snow and goes over twice that without any.
     */
    void MoveGround(
      const float step,
      const int kind,
      const float ramp
    ) noexcept
    {
      const Goals goals = GoalsOf(kind);
      if (ramp <= 0.0f) {
        mWetness = goals.rain;
        mSnow = goals.snow;
        return;
      }
      const auto gain = [step, ramp](const float falls) {
        return step / ramp * (falls - 0.5f * (1.0f - falls));
      };
      mWetness = std::clamp(mWetness + gain(Rain()), 0.0f, 1.0f);
      mSnow = std::clamp(mSnow + gain(Snowing()), 0.0f, 1.0f);
    }

    /**
     * The picture shows `kind` in full: a change made in a pause is over.
     */
    [[nodiscard]] bool Settled(
      const int kind
    ) const noexcept
    {
      const Goals goals = GoalsOf(kind);
      return mAir.at == goals.air && mGloom.at == goals.rain && mRain.at == goals.rain && mSnowing.at == goals.snow &&
        mStorm.at == goals.storm && mWetness == goals.rain && mSnow == goals.snow;
    }

    double mLast = -1.0; // the wall clock at the last frame, or -1 before the first
    double mSeconds = 0.0;
    float mWetness = 0.0f;
    float mSnow = 0.0f;
    Track mAir;
    Track mGloom;
    Track mRain;
    Track mSnowing;
    Track mStorm;
    std::array<double, 3> mRainFallen{};
    std::array<double, 3> mSnowFallen{};
    float mStep = 0.0f;
    int mKind = kNone;
    bool mChanging = false; // the weather was changed in this pause and is still coming in
  };
} // namespace moho
