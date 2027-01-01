// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation.
//
// Where and when lightning strikes in a storm, how bright it is from moment to moment, and the shape of a bolt
// (docs/modding/MAP_ENVIRONMENT.md, "Lightning"). Strikes come from the map's seed and game time alone, so a
// bolt that two players or a replay show is the same one, though each camera leaves out others. How a strike flickers
// and fades runs on the wall clock, so a fast replay doesn't turn it into a strobe. Pure arithmetic:
// tests/environment/LightningTests.cpp runs it without a game.

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace moho::lightning
{
  /**
   * Strikes alight at once, at most; the drawing keeps a piece of its buffer for each.
   */
  constexpr std::size_t kMaxStrikes = 3U;
  /**
   * The shortest wait between two strikes, in seconds of the wall clock: at any speed at most this many flashes.
   */
  constexpr float kShortestGap = 0.7f;
  /**
   * Seconds of the wall clock after which nothing of a strike is left.
   */
  constexpr float kStrikeSeconds = 1.1f;

  /**
   * A strike the sky holds ready: where, when, and what it is made from.
   */
  struct Strike
  {
    std::uint32_t seed = 0U; // of this strike: its shape and its flicker
    float x = 0.0f;
    float z = 0.0f;
    double due = 0.0;     // seconds of game time
    bool toGround = true; // false: a glow in the clouds, no bolt
    float age = 0.0f;     // seconds of the wall clock since it began
  };

  /**
   * What a strike shows at an age.
   */
  struct Glow
  {
    float bolt = 0.0f;   // the channel's brightness, 0 to 1
    float reach = 1.0f;  // how far down the bolt has come, 0 to 1: under 1 only while its first faint path grows
    float ground = 0.0f; // the light on the land around it, 0 to 1
    float sky = 0.0f;    // the light over the whole picture, 0 to 1: one soft rise and fall, never a flicker
  };

  [[nodiscard]] Glow GlowAt(const Strike& strike) noexcept;

  /**
   * Where the camera looks, and how much of the land it shows.
   */
  struct View
  {
    float x = 0.0f;
    float z = 0.0f;
    float zoom = 100.0f; // the camera's distance to its focus
    float mapWidth = 0.0f;
    float mapDepth = 0.0f;
  };

  /**
   * The storm's lightning over time.
   */
  class Storm
  {
  public:
    /**
     * Once a frame: `wall` seconds pass on the wall clock and the game's clock reads `gameSeconds`.
     */
    void Advance(float wall, double gameSeconds) noexcept;

    /**
     * The strikes due near `view` since the last frame begin, those of `seed`'s storm. A view that shows more land
     * leaves some of them out, always the same ones, so bolts come about as often at every zoom.
     */
    void Watch(std::uint32_t seed, const View& view) noexcept;

    /**
     * Forgets everything: the storm is over, or another game began.
     */
    void Reset() noexcept;

    [[nodiscard]] const std::array<Strike, kMaxStrikes>& Strikes() const noexcept
    {
      return mStrikes;
    }
    [[nodiscard]] bool Alight(
      const std::size_t index
    ) const noexcept
    {
      return mAlight[index];
    }
    [[nodiscard]] bool AnyAlight() const noexcept
    {
      return mAlight[0] || mAlight[1] || mAlight[2];
    }

    /**
     * The light of all strikes over the whole picture of `view`, 0 to 1: less from far away.
     */
    [[nodiscard]] float SkyLight(const View& view) const noexcept;

  private:
    void Begin(const Strike& strike) noexcept;

    std::array<Strike, kMaxStrikes> mStrikes{};
    std::array<bool, kMaxStrikes> mAlight{};
    double mFrom = -1.0; // the game's clock at the last frame and at this one; before the first frame below 0
    double mTo = -1.0;
    float mSinceLast = kShortestGap;
    float mStood = 0.0f; // seconds of the wall clock since the game's clock moved
  };

  /**
   * A corner of a bolt's path, as the shader reads it.
   */
  struct Point
  {
    float position[3];
    float halfWidth; // world units
    float bright;    // 0 to 1
    float reach;     // when the first faint path gets here, 0 (the cloud) to 1 (the ground)
    float kind;      // 0: the channel; 1: the soft glow round it; 2: a round glow, drawn from this one point
    float last;      // 1 at the end of a run: nothing is drawn from this point to the next
  };
  static_assert(sizeof(Point) == 32U, "Point matches the shader's");

  /**
   * The points of one bolt, at most: LightningShader.h's draw covers no more.
   */
  constexpr std::size_t kMaxPoints = 448U;

  /**
   * The path of a bolt from the clouds to (`x`, `groundY`, `z`), with its branches, always the same for one seed.
   */
  void BuildBolt(std::uint32_t seed, float x, float groundY, float z, std::vector<Point>& out);
} // namespace moho::lightning
