// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <array>
#include <cstdint>
#include <span>
#include <vector>

#include "moho/render/lights/LightFieldHistory.h"

/**
 * Added in our engine implementation (ren_LightFieldLean): which tiles of the light field a frame works out, and the
 * lights and shadow casters near each. A tile is 8 x 8 cells of one layer, a thread group of the field's pass. A tile
 * no light reaches holds the heights, the sun and zeroes: once it is written it stays until one of them changes or the
 * window moves. A tile the view doesn't show isn't read, so it can wait until it is shown.
 *
 * Pure C++, so the choice is tested without a device.
 */
namespace moho::lights
{
  inline constexpr std::uint32_t kFieldLayers = 5U;
  inline constexpr std::uint32_t kFieldTileCells = 8U;
  inline constexpr std::uint32_t kFieldMaxTiles = 64U; // per side of the window
  inline constexpr std::uint32_t kFieldBlockTiles =
    4U; // per side of a block, which has its lists of lights and casters
  inline constexpr std::uint32_t kFieldMaxBlocks = kFieldMaxTiles / kFieldBlockTiles;
  /**
   * The work list: four words for each block (first light, lights, first caster, casters), then a word a group.
   */
  inline constexpr std::uint32_t kFieldWorkItems = kFieldMaxBlocks * kFieldMaxBlocks * 4U;
  /**
   * Heights of the layers over the ground (the first) and over the surface: kLH of the field's HLSL.
   */
  inline constexpr float kFieldLayerHeights[kFieldLayers] = {0.5f, 0.3f, 3.0f, 10.0f, 30.0f};
  /**
   * World units round the view in which lit tiles are kept up to date, every other frame: the least the window has
   * round it. What enters the view has a shadow that came to rest, and a mirrored unit beside the view finds its light.
   */
  inline constexpr float kFieldViewMargin = 24.0f;
  /**
   * The field runs once for each large view of a frame. A shadow outlives this many runs for views that don't show it.
   */
  inline constexpr std::uint8_t kFieldRunsAway = 3U;

  /**
   * Runs without a change to the lights that reach a tile and the casters near it after which its shadows, averaged
   * over their turns, are final and it rests: first the old shadow goes, then 48 turns count alike.
   */
  inline constexpr std::uint8_t kFieldRunsToRest = kFieldFramesSettling + 96;

  /**
   * How much of ren_LightFieldLean a frame does.
   */
  enum FieldLean : int
  {
    kFieldLeanOff = 0,
    kFieldLeanTiles = 1,   // the tiles that changed or hold light
    kFieldLeanLists = 2,   // and lists of lights and casters by blocks
    kFieldLeanHeights = 3, // and no light for the layers it is too low or too high for
    kFieldLeanView = 4,    // and only what the view shows
    kFieldLeanRest = 5,    // and nothing whose lights and casters stay as they were
  };

  /**
   * The lowest and highest ground of any rectangle of the map, from squares of 8 samples and of 2, 4, .. of those.
   */
  class HeightBounds
  {
  public:
    /**
     * `words`: raw heights (1 / 128 world unit), two to a word, row by row.
     */
    void Build(std::span<const std::uint32_t> words, std::uint32_t width, std::uint32_t height);

    struct Range
    {
      float low = 0.0f;
      float high = 0.0f;
    };
    /**
     * Bounds of the ground, bilinear between the samples and held at the map's edges, over a rectangle.
     */
    [[nodiscard]] Range Over(float x0, float z0, float x1, float z1) const;

  private:
    struct Level
    {
      std::uint32_t width = 0;
      std::uint32_t height = 0;
      std::vector<std::uint16_t> low;
      std::vector<std::uint16_t> high;
    };
    std::vector<Level> mLevels;
    std::uint32_t mWidth = 0;
    std::uint32_t mHeight = 0;
  };

  /**
   * The rays through the view's corners, one corner after the other round the view.
   */
  struct FieldView
  {
    float pos[4][3] = {};
    float dir[4][3] = {};
  };

  struct FieldWindow
  {
    float originX = 0.0f; // a multiple of a tile, as originZ
    float originZ = 0.0f;
    float cellSize = 1.0f;
    std::uint32_t cells = 0;
  };

  using FieldTileRows = std::array<std::uint64_t, kFieldMaxTiles>; // a bit a tile, a word a row

  /**
   * The tiles whose column, from `low` up, comes within `margin` world units of what the view shows; every tile when
   * the view can't be told.
   */
  [[nodiscard]] FieldTileRows
  FieldTilesInView(const FieldView& view, const FieldWindow& window, float low, float margin);

  struct FieldPlanInput
  {
    FieldWindow window;
    std::span<const float> lights;  // twelve floats each, the data layout of LightGrid.h
    std::span<const float> casters; // sixteen floats each
    const HeightBounds* heights = nullptr;
    float waterLow = -10000.0f;  // the surface is nowhere lower than this,
    float waterHigh = -10000.0f; // and no water is higher
    const FieldView* view = nullptr;
    float viewLow = 0.0f; // nothing the view shows is lower
    std::uint32_t frame = 0;
    SunWork sun = SunWork::March;
    bool sunOn = false;
    bool shadows = false;
    bool groundChanged = false; // the heights, the water, the sun's place in the field
    int lean = kFieldLeanRest;
  };

  class FieldPlan
  {
  public:
    /**
     * Everything has to be worked out again: the field didn't run, or what it wrote is gone.
     */
    void Forget() noexcept;

    /**
     * Fills the work list for a frame that will run it; returns the number of groups.
     */
    std::uint32_t Make(const FieldPlanInput& in);

    [[nodiscard]] std::span<const std::uint32_t> Words() const noexcept
    {
      return mWords;
    }
    /**
     * Where the window's first cell is in the memory of the visibility: a cell keeps its place as the window moves.
     */
    [[nodiscard]] std::uint32_t HomeX() const noexcept
    {
      return mHomeX * kFieldTileCells;
    }
    [[nodiscard]] std::uint32_t HomeZ() const noexcept
    {
      return mHomeZ * kFieldTileCells;
    }

  private:
    struct Tile // of the world, at its place in the memory
    {
      std::int32_t x = 0;
      std::int32_t z = 0;
      bool owned = false;
      std::uint8_t history = 0;           // a bit a layer: its visibility was found lately
      std::uint8_t sun = 0;               // a bit for each of the two lowest layers: its sun is the present one
      std::uint8_t away = kFieldRunsAway; // how many runs, the last ones, were for views it isn't near
      std::uint8_t beside = 0;            // how many, the last ones, were for a view it is near
    };

    void PutLights(const FieldPlanInput& in);
    void PutCasters(const FieldPlanInput& in);
    void PutLists();
    /**
     * For how many runs, this one included, a layer of a tile near the view has had the same lights and casters.
     */
    std::uint8_t CountRest(std::size_t place, bool same);

    std::array<Tile, kFieldMaxTiles * kFieldMaxTiles> mTiles{};
    std::array<std::uint8_t, kFieldMaxTiles * kFieldMaxTiles> mDark{}; // by place in the window: layers without light
    std::array<HeightBounds::Range, kFieldMaxBlocks * kFieldMaxBlocks> mGround{};
    std::array<FieldTileRows, kFieldLayers> mLit{};
    FieldTileRows mWanted{}; // tiles of the view and round it
    std::array<std::vector<std::uint32_t>, kFieldMaxBlocks * kFieldMaxBlocks> mLights;
    std::array<std::vector<std::uint32_t>, kFieldMaxBlocks * kFieldMaxBlocks> mCasters;
    std::array<std::uint64_t, kFieldMaxBlocks * kFieldMaxBlocks> mCastersHeld{}; // the values of the casters near each
    struct Rest // of a layer of a tile, by place in the window
    {
      std::uint64_t held = 0; // the values of the lights that reach it, and of the casters of its block
      std::uint64_t last = 0; // those of the run before
      std::uint8_t runs = 0;  // how many runs they are the same
    };
    std::vector<Rest> mRest = std::vector<Rest>(kFieldMaxTiles * kFieldMaxTiles * kFieldLayers);
    std::vector<std::uint32_t> mWords;
    std::uint32_t mCells = 0;
    float mCellSize = 0.0f;
    std::int32_t mFirstX = 0;
    std::int32_t mFirstZ = 0;
    std::uint32_t mHomeX = 0;
    std::uint32_t mHomeZ = 0;
    std::uint32_t mTilesPerSide = 0;
    std::uint32_t mBlocks = 0;
    bool mGroundKnown = false;
    bool mShadowsLast = false;
    bool mSunLast = false;
  };
} // namespace moho::lights
