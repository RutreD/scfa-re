// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <algorithm>

namespace moho::lights
{
  /**
   * How many of its turns (every other frame) a cell's visibility is averaged over at most: while units move, and while
   * none does (a paused game).
   */
  inline constexpr float kFieldFramesMoving = 12.0f;
  inline constexpr float kFieldFramesStill = 255.0f;
  /**
   * How long after a unit moved, died or stopped the short average goes on: until the old shadow has left it.
   */
  inline constexpr int kFieldFramesSettling = 72;

  /**
   * What a frame does with the sun visibility of the cells the last one had (the numbers are FieldKeepsSun's).
   */
  enum class SunWork : int
  {
    March = 0, // all of it anew
    Keep = 1,
    Refresh = 2, // an eighth of the tiles anew
  };
  inline constexpr int kSunRefreshFrames = 8;

  /**
   * The sun's march depends on the sun, the ground and the water's level. New heights and a sun that moves a little
   * (the time of day) are followed an eighth of the tiles a frame; anything else works all of it out at once.
   */
  struct SunRefresh
  {
    int left = 0; // frames in which tiles are still brought up to date

    // `turned`: the cosine of the angle the sun moved by since the last frame.
    [[nodiscard]] SunWork Next(
      const bool otherwiseSame,
      const bool sunMoved,
      const float turned
    ) noexcept
    {
      left = sunMoved ? kSunRefreshFrames : left;
      const SunWork work = !otherwiseSame || turned < 0.999f ? SunWork::March
        : left > 0                                           ? SunWork::Refresh
                                                             : SunWork::Keep;
      left = std::max(left - 1, 0);
      return work;
    }
  };

  /**
   * HLSL of the light field's memory. A frame tests four lights a cell, picked at random, so one frame's answer is
   * noise; with a fixed share of each new frame the cell never came to rest, and units flickered in a paused game.
   * The mean over the frames does. The more the cell's light changed, the fewer of them it keeps: a shot is not late.
   * Light is held against the light the mean was made in, not the last frame's, so a slow change counts as well.
   *
   * A word a cell: the visibility in 16 bits, the cell's light in sixteenths of an octave in 8, the frames in 8.
   */
  inline constexpr char kFieldHistorySource[] = R"HLSL(
uint FieldLightStep(float light)
{
    return light > 0.0009765625 ? (uint)clamp(log2(light) * 16.0 + 161.5, 1.0, 255.0) : 0u;
}

float FieldKeptVisibility(uint kept)
{
    return (float)(kept & 0xFFFFu) / 65535.0;
}

// Whether a cell tests its lights in this frame: on its turn, and at once when it was dark or its light is twice as
// strong or weak as the one its visibility was found in (a flash begins or ends).
bool FieldTestsNow(uint kept, float light, bool turn)
{
    uint was = (kept >> 16) & 0xFFu;
    return turn || was == 0u || abs((float)FieldLightStep(light) - (float)was) > 16.0;
}

// Whether a cell the last frame knew keeps its sun. `tile`: its place in the world, so a moving window skips none.
bool FieldKeepsSun(float work, uint2 tile, uint frame)
{
    return work > 0.5 && (work < 1.5 || ((tile.x + tile.y * 3u + frame) & 7u) != 0u);
}

// The word of a cell that doesn't: as it was, and forgotten with its light, or the next one would start in its shadow.
uint FieldUntested(uint kept, float light)
{
    return FieldLightStep(light) != 0u ? kept : 0xFFFFu;
}

// `kept`: the cell's word of the last frame, when `known`; `vis`: what this frame found; `most`: frames at most.
uint KeepFieldVisibility(uint kept, bool known, float vis, float light, float most)
{
    uint now = FieldLightStep(light);
    uint was = (kept >> 16) & 0xFFu;
    float frames = 0.0;
    if (known && was != 0u)
    {
        float counted = (float)(kept >> 24);
        float octaves = max(abs((float)now - (float)was) - 1.0, 0.0) / 16.0;
        // light that moves past keeps three frames, light twice as strong or weak and more none of them
        frames = max(min(counted, most) * saturate(1.0 - 4.0 * octaves), min(counted, 3.0 * saturate(2.0 - octaves)));
        vis = lerp(FieldKeptVisibility(kept), vis, 1.0 / (frames + 1.0));
        now = octaves > 0.0 ? now : was;
    }
    return (uint)(saturate(vis) * 65535.0 + 0.5) | (now << 16) | ((uint)min(frames + 1.5, 255.0) << 24);
}
)HLSL";
} // namespace moho::lights
