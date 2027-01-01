// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation (`ren_RayRoofs`): how high the ray-traced scene reaches, in cells over the map, so
// the kernels of ambient and bounce light can leave out the rays that can't meet anything (RayRoofsShader.h). A cell
// keeps the highest place of whatever is traced over it, ground and meshes apart. Everything is rounded up: a ray above
// the cells it crosses has nothing in its way, one that isn't is traced as ever.
//
// Two levels of cells, the second twice as wide, for short and for long rays; the meshes can have a third below them,
// for a second look at the rays that the first one doesn't rule out (`ren_RayRoofsCloser`). A cell also holds what its
// neighbours towards larger x and z do, so one read covers any square no wider than a cell whose low corner is in it.
//
// Heights are the height field's: 1/128 of a world unit in 16 bits, two cells an element, the first in the low half.
// 65535 is "higher than any ray".

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace moho
{
  /**
   * One level of one of the two maps, as the shader takes it.
   */
  struct RayRoofGrid
  {
    float place[4]{}; // x and z of the first cell's corner, cells a world unit, the first cell's element
    float size[4]{};  // cells across and down, parts a world unit of a ray needs, 1 when the map can be trusted
  };

  /**
   * The ground's and the meshes' level for one kernel.
   */
  struct RayRoofGrids
  {
    RayRoofGrid ground;
    RayRoofGrid meshes;
  };

  /**
   * Where a mesh piece's vertices lie, in its own space.
   */
  struct RayPieceBounds
  {
    float low[3]{};
    float high[3]{};
  };

  class RayRoofs
  {
  public:
    /**
     * The most cells of the meshes' first level each way; wider cells cover a larger scene.
     */
    static constexpr int kMeshCells = 256;
    /**
     * The most cells of the ground's first level each way: the traced ground has no more, unless a switch asks.
     */
    static constexpr int kGroundCells = 1280;

    /**
     * A new traced ground of `across` x `down` squares, `side` world units wide. Nothing is known of it yet.
     */
    void StartGround(int across, int down, float side);

    /**
     * The squares of one tile: `corners` holds the raw heights of its (across + 1) x (down + 1) corners, by rows.
     */
    void SetGround(int firstX, int firstZ, int across, int down, const std::uint16_t* corners);

    /**
     * The scene has no ground this frame, or has the one of StartGround.
     */
    void TraceGround(
      const bool traced
    ) noexcept
    {
      mGroundTraced = traced;
    }

    /**
     * Starts the frame's meshes over.
     */
    void ClearMeshes() noexcept;

    /**
     * A mesh piece with `bounds`, placed by the row-major 3x4 `transform`.
     */
    void AddMesh(const float (&transform)[3][4], const RayPieceBounds& bounds);

    /**
     * Lays the frame's meshes out in cells, the first level `narrowest` wide (a half or 1) or more.
     */
    void FinishMeshes(float narrowest = 1.0f);

    /**
     * Elements of the buffer: the meshes' room, then the ground's.
     */
    [[nodiscard]] std::uint32_t Capacity() const noexcept;

    /**
     * The elements the meshes fill, from the buffer's start on.
     */
    [[nodiscard]] const std::vector<std::uint16_t>& Meshes() const noexcept
    {
      return mMeshes.halves;
    }

    /**
     * A run of the buffer's elements to write anew.
     */
    struct Run
    {
      std::uint32_t first = 0U;
      std::uint32_t count = 0U;
      const std::uint16_t* data = nullptr;
    };

    /**
     * The ground's elements that changed since the last call, or all of them. One run a level.
     */
    [[nodiscard]] std::array<Run, 2> TakeGround(bool all);

    /**
     * The maps for rays up to `reach` world units long.
     */
    [[nodiscard]] RayRoofGrids For(float reach) const noexcept;

    /**
     * Those with cells half as wide, for rays that For's don't rule out; marked unknown where there are none.
     */
    [[nodiscard]] RayRoofGrids Closer(float reach) const noexcept;

  private:
    struct Level
    {
      int across = 0; // squares of the traced scene
      int down = 0;
      int stride = 0; // cells a row, even
      int rows = 0;
      std::size_t first = 0U;             // the level's first half in its map
      std::vector<std::uint16_t> highest; // per square, without its neighbours
    };
    struct Map
    {
      std::array<Level, 3> levels;
      std::size_t count = 2U;            // levels in use: a third where the first is half a unit wide
      std::vector<std::uint16_t> halves; // the levels as the shader reads them
      float corner[2]{};
      float side = 1.0f;

      /**
       * Sizes the levels for `across` x `down` squares of `side`, each holding `height`.
       */
      void Shape(int across, int down, std::uint16_t height);
      /**
       * The wider levels and the shader's cells of the first level's rows `from` to `to`.
       */
      void Refresh(int from, int to);
      /**
       * The level for rays up to `reach` long, or the one below it (`closer`).
       */
      [[nodiscard]] RayRoofGrid Grid(float reach, std::uint32_t firstElement, bool closer) const noexcept;
    };
    struct Box
    {
      float low[2]{};
      float high[2]{};
      std::uint16_t height = 0U;
    };

    [[nodiscard]] RayRoofGrids Grids(float reach, bool closer) const noexcept;

    Map mGround;
    Map mMeshes;
    std::vector<Box> mBoxes;
    bool mGroundKnown = false; // the ground fits the map
    bool mGroundTraced = false;
    bool mMeshesKnown = false;
    int mChangedFrom = 0; // the ground's rows to refresh: none while from > to
    int mChangedTo = -1;
  };
} // namespace moho
