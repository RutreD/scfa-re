// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <future>
#include <memory>
#include <unordered_map>
#include <vector>

namespace scfa::gal
{
  class Device;
  class GpuBuffer;
  class GpuProgram;
  class RenderTarget;
} // namespace scfa::gal

namespace moho
{
  struct GeomCamera3;
  struct SDecalInfo;
  class STIMap;

  extern int ren_HitMarks;

  /**
   * Added in our engine implementation: the middle of a decal's square on the map, x and z. A decal is stored by one
   * corner, its sizes and its turn about the vertical, so a large one's corner is far from where it was laid.
   */
  [[nodiscard]] inline std::array<float, 2> DecalMiddle(
    const float cornerX,
    const float cornerZ,
    const float sizeX,
    const float sizeZ,
    const float turn
  )
  {
    const float c = std::cos(turn);
    const float s = std::sin(turn);
    return {cornerX + 0.5f * (sizeX * c - sizeZ * s), cornerZ + 0.5f * (sizeX * s + sizeZ * c)};
  }

  /**
   * What a scorch leaves: the radius of its crater, and of burnt ground with no crater round that (0: none).
   */
  struct HitMarkSize
  {
    float crater;
    float burnt;
  };

  /**
   * Added in our engine implementation: the marks of a scorch `across` world units wide. A nuke's or a commander's
   * scorch spans what burnt, far more than the blast dug: past a bomb's size the crater grows slowly.
   */
  [[nodiscard]] inline HitMarkSize HitMarkSizeOf(
    const float across,
    const bool death
  )
  {
    constexpr float kPlain = 2.0f;     // up to this a hit digs as wide as it burns the ground
    constexpr float kLargest = 4.5f;   // the crater of one hit, however wide its scorch
    constexpr float kSootReach = 1.6f; // how far a mark's soot goes at most, in its radii
    const float burnt = across * (death ? 0.23f : 0.25f);
    if (burnt <= kPlain) {
      return {std::max(burnt, 0.12f), 0.0f};
    }
    return {std::min(kPlain + 0.3f * (burnt - kPlain), kLargest), 0.5f * across / kSootReach};
  }

  /**
   * No snow lies anywhere at a smaller amount than this (WeatherSnowCover in WeatherSnow.h).
   */
  inline constexpr float kHitMarkSnowLies = 0.25f;

  /**
   * Whether a mark last hit at the snow amount `snowAt` lies on the snow, and not on the ground under it.
   */
  [[nodiscard]] inline bool HitMarkOnSnow(
    const float snowAt
  )
  {
    return snowAt >= kHitMarkSnowLies;
  }

  /**
   * Added in our engine implementation: how much of a mark still shows through the snow that fell on it, 1 to 0. Snow
   * that builds up buries a mark on it; at full cover, where no more is counted, a mark thins out by its age.
   */
  [[nodiscard]] inline float HitMarkThroughSnow(
    const float snow,
    const float snowAt,
    const float calmTicks
  )
  {
    if (!HitMarkOnSnow(snowAt)) {
      return 1.0f; // the snow is drawn over it
    }
    const float buried = std::clamp((snow - snowAt) / 0.5f, 0.0f, 1.0f);
    return (1.0f - buried) * (1.0f - 0.85f * snow * std::clamp((calmTicks - 300.0f) / 600.0f, 0.0f, 1.0f));
  }

  /**
   * How coarsely a layer of marks is shaded.
   */
  enum class HitMarkShading : std::uint8_t
  {
    EveryPixel,
    AsTheGround, ///< by the tiles of ShadingRate.h, as the ground's own colour and decals are
    InBlocks,    ///< one pixel of a block of 2x2, the one whose snow was worked out (SnowBlocks.h)
  };

  /**
   * Added in our engine implementation (`ren_HitMarksRate`): `setting` is the switch, `tiles` whether ShadingRate has
   * tiles this frame, `snowInBlocks` whether the snow was drawn in blocks, which the anti-aliasing then knows.
   */
  [[nodiscard]] constexpr HitMarkShading HitMarkShadingOf(
    const int setting,
    const bool onSnow,
    const bool tiles,
    const bool snowInBlocks
  ) noexcept
  {
    if (setting <= 0 || !tiles) {
      return HitMarkShading::EveryPixel;
    }
    if (!onSnow) {
      return HitMarkShading::AsTheGround; // whole snow falls on them after
    }
    return snowInBlocks ? HitMarkShading::InBlocks : HitMarkShading::EveryPixel;
  }

  enum class HitMarkShaders : std::uint8_t;

  /**
   * Added in our engine implementation (`ren_HitMarks`): craters and burnt ground where weapons hit, kept for minutes.
   * The game lays a scorch splat at each hit that fades within seconds; each one the player gets to see leaves a mark
   * here. Client only: nothing of it is in the sim. Direct3D 12 and Vulkan.
   */
  class HitMarks
  {
  public:
    /**
     * Which marks a pass draws: on the ground, before the snow covers it, or those made on snow that lay already.
     */
    enum class Layer
    {
      Ground,
      Snow
    };

    [[nodiscard]] static HitMarks& Get();

    [[nodiscard]] bool IsActive();

    /**
     * Whether `Render` takes the bound colour target itself for the ground's colour (`ren_HitMarksLean`).
     */
    [[nodiscard]] static bool ReadsFrame();

    /**
     * Whether the grass sees the marks on the ground among the decals and keeps off them (`ren_HitMarksGrass`).
     */
    [[nodiscard]] bool ClearsGrass() const;

    /**
     * A splat or decal came from the sim (CDecalManager::AddDecals); what is no scorch mark is left out. True when
     * the mark stands in for the game's scorch (`ren_HitMarksReplace`), which is then not laid.
     */
    bool Add(const SDecalInfo& decal);

    /**
     * Whether the view may show marks on the ground: Collect finds none where this is false.
     */
    [[nodiscard]] bool MayShowOnGround(const GeomCamera3& camera, const STIMap& map, int height) const;

    /**
     * Picks the layer's marks the view shows; false when there is none, and nothing needs to be copied or drawn.
     */
    [[nodiscard]] bool Collect(Layer layer, const GeomCamera3& camera, const STIMap& map, int width, int height);

    /**
     * Draws the collected marks into the bound colour target on the ground the bound depth target shows, before the
     * grass. `frame`: that colour target itself where ReadsFrame(), else a copy, for the ground's colour under them.
     */
    void Render(
      const GeomCamera3& camera,
      const STIMap& map,
      scfa::gal::RenderTarget& frame,
      scfa::gal::GpuBuffer* sunOnGround,
      int x,
      int y,
      int width,
      int height
    );

  private:
    struct Record
    {
      float at[2];
      float radius;
      float pit;
      float burn;
      std::int32_t madeAt;  // game ticks
      std::int32_t freshAt; // of the last hit
      std::int32_t goneAt;
      float low = 0.0f; // the heights of the ground it lies on, once looked up (high under low until then)
      float high = -1.0f;
      float snowAt = 0.0f;     // how much snow lay when it was last hit
      std::uint32_t born = 0U; // which mark this is: its place in mRecords is taken again once it is gone
      bool live = false;
    };

    /**
     * Which marks' ground overlaps (HitMarkOverlaps), by place in mRecords, and which mark each place held then.
     */
    struct Lists
    {
      std::vector<std::uint32_t> born;
      std::vector<std::uint32_t> starts;
      std::vector<std::uint32_t> listed;
    };

    /**
     * A way the shaders are built (HitMarkShaders), made when it is first drawn with.
     */
    struct Programs
    {
      std::shared_ptr<scfa::gal::GpuProgram> draw;
      std::shared_ptr<scfa::gal::GpuProgram> fill; // of mDepth
      bool tried = false;
    };

    /**
     * Picks the shaders by `ren_HitMarksLean` and what the device can do, the plain ones if those don't build.
     */
    [[nodiscard]] bool ChoosePrograms();

    /**
     * Whether one way's programs are there; the first call for it makes them.
     */
    [[nodiscard]] bool Build(HitMarkShaders shaders);

    /**
     * Drops the marks whose time is over, those of another game, and those a rewound replay hasn't made yet.
     */
    void Tidy();

    void Remove(std::size_t index);

    /**
     * Keeps one more mark; with all places taken the crater longest unhit makes room.
     */
    void Keep(const Record& made);

    scfa::gal::Device* mDevice = nullptr;
    bool mSupported = false;
    std::array<Programs, 4> mPrograms; // by HitMarkShaders
    HitMarkShaders mShaders{};         // this frame's
    std::shared_ptr<scfa::gal::GpuBuffer> mMarks;
    std::shared_ptr<scfa::gal::GpuBuffer> mDepth; // the view's depth per pixel (if not read in the draw), the colours
    std::uint32_t mDepthCapacity = 0U;
    std::vector<Record> mRecords; // a mark keeps its place while it lives; places of marks gone are in mFree
    std::vector<std::uint32_t> mFree;
    std::size_t mLive = 0U;
    std::uint32_t mBorn = 0U;
    Lists mLists;                    // the last search that finished
    std::future<Lists> mListsComing; // a search running on another thread, from a copy of the marks
    bool mListsStale = true;         // a mark was added, widened or taken out since the last search started
    std::unordered_map<std::uint64_t, std::int32_t> mSeen; // where a scorch was laid, until the tick it is gone
    std::int32_t mTidiedAt = -1;
    const void* mSession = nullptr;
    Layer mLayer = Layer::Ground; // of the marks collected last
    std::size_t mInView = 0U;     // marks drawn this frame; entries of their neighbours follow them in mMarks
  };
} // namespace moho
