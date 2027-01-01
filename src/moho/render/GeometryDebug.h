// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation: the geometry debug view. With `ren_GeometryDebug 1` (console), or
// Ctrl+Shift+F10, every model's team colour shows the triangle list it is drawn with (ren_MeshAutoLod's levels), the
// ground is tinted by the width of its mesh cells (ren_TerrainNearDetail, ren_TerrainFarDetail) with the cells'
// edges drawn, the strategic icons are hidden so the models show, and a panel on the left explains the colours and
// says what the frame drew: models by level, triangles drawn and saved, draws, how the bones reach the shaders
// (ren_MeshBoneTexture) and the ground's cells by width. The same five colours serve both: white is the finest
// (a model's own triangles, a ground cell one height sample wide), then green, yellow, orange and red for each
// coarser step. The counts cost nothing while the view is off.

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace moho
{
  class CD3DPrimBatcher;
  struct GeomCamera3;
} // namespace moho

namespace moho::geomdebug
{
  extern bool ren_GeometryDebug;

  /**
   * Levels with a colour of their own: the model's own triangles, then generated levels 1 to 4 (4 and coarser).
   */
  inline constexpr std::size_t kLevelColors = 5;

  /**
   * What one frame drew, as the panel shows it.
   */
  struct FrameStats
  {
    std::uint32_t meshDraws = 0;                            // draw calls of models
    std::uint32_t meshRecords = 0;                          // models drawn, once for each pass and shadow tile
    std::uint64_t trianglesDrawn = 0;                       // of models
    std::uint64_t trianglesFull = 0;                        // had every model drawn its own triangle list
    std::array<std::uint32_t, kLevelColors> levelRecords{}; // of meshRecords, by level
    std::uint32_t boneModels = 0;                           // models whose bones the bone palette texture took
    std::uint32_t bonesWritten = 0;                         // their bones
    std::uint32_t boneReuses = 0;                           // times a pass found a model's bones already there
    std::uint32_t groundDraws = 0;                          // passes that drew the ground's mesh
    std::uint32_t groundTriangles = 0;                      // in the ground's mesh
    std::uint32_t groundVertices = 0;                       // at its last rebuild
    std::array<std::uint32_t, kLevelColors> groundCells{};  // its cells 1, 2, 4, 8, and 16 or more height samples wide
    bool groundMadeCoarser = false;                         // the detail asked for did not fit its vertices
  };

  /**
   * The switches the panel names, as they are when it is drawn.
   */
  struct Settings
  {
    bool autoLod = false;
    float autoLodPixels = 1.0f;
    bool wreckLod = false;
    bool boneTextureWanted = false;
    bool boneTextureInUse = false;
    float groundNearDetail = 1.0f;
    float groundFarDetail = 1.0f;
    bool wireframe = false;
  };

  /**
   * One row of the panel: its text and, when not 0, the colour of the square drawn before it.
   */
  struct Line
  {
    std::string text;
    std::uint32_t swatch = 0;
  };

  /**
   * The team colour of a model drawn at `level` (0: its own triangles), also the legend's squares.
   */
  [[nodiscard]] std::uint32_t LevelColor(std::size_t level) noexcept;

  /**
   * One cell of the ground's mesh: its corner on the height map, its width in height samples, and its corners' heights
   * (at x and z, then x + size, then both, then z + size).
   */
  struct GroundCell
  {
    std::uint16_t x = 0;
    std::uint16_t z = 0;
    std::uint16_t size = 1;
    std::array<float, 4> heights{};
  };

  /**
   * The colour step of a ground cell `size` height samples wide: 0 for 1, then 2, 4, 8, and 4 for 16 or more.
   */
  [[nodiscard]] std::size_t GroundCellLevel(std::uint32_t size) noexcept;

  /**
   * The panel's rows: the legend, then what `stats` counted under `settings`.
   */
  [[nodiscard]] std::vector<Line> BuildLines(const FrameStats& stats, const Settings& settings);

  /**
   * The frame being counted; only written while the view is on.
   */
  extern FrameStats gFrame;

  inline void NoteMeshDraw(
    const std::int32_t records,
    const std::int32_t trianglesEach,
    const std::int32_t fullTrianglesEach,
    const std::size_t level
  ) noexcept
  {
    if (!ren_GeometryDebug || records <= 0) {
      return;
    }
    ++gFrame.meshDraws;
    gFrame.meshRecords += static_cast<std::uint32_t>(records);
    gFrame.trianglesDrawn += static_cast<std::uint64_t>(records) * static_cast<std::uint64_t>(trianglesEach);
    gFrame.trianglesFull += static_cast<std::uint64_t>(records) * static_cast<std::uint64_t>(fullTrianglesEach);
    gFrame.levelRecords[level < kLevelColors ? level : kLevelColors - 1] += static_cast<std::uint32_t>(records);
  }

  inline void NoteBones(
    const std::uint32_t bones
  ) noexcept
  {
    if (ren_GeometryDebug) {
      ++gFrame.boneModels;
      gFrame.bonesWritten += bones;
    }
  }

  inline void NoteBoneReuse() noexcept
  {
    if (ren_GeometryDebug) {
      ++gFrame.boneReuses;
    }
  }

  inline void NoteGroundDraw(
    const std::uint32_t triangles
  ) noexcept
  {
    if (ren_GeometryDebug) {
      ++gFrame.groundDraws;
      gFrame.groundTriangles = triangles;
    }
  }

  /**
   * The ground's mesh was made again: its vertices, and whether the detail asked for had to give way to fit them.
   */
  void NoteGroundMesh(std::uint32_t vertices, bool madeCoarser) noexcept;

  /**
   * The ground's mesh for `camera` is being made again: its cells follow through NoteGroundCell. Forgets every
   * camera's cells while the view is off.
   */
  void BeginGroundCells(const GeomCamera3* camera);

  void AddGroundCell(const GroundCell& cell);

  inline void NoteGroundCell(
    const GroundCell& cell
  )
  {
    if (ren_GeometryDebug) {
      AddGroundCell(cell);
    }
  }

  /**
   * Tints the ground by its cells' widths and draws their edges, over the finished view: the cells made for
   * `meshCamera`, the camera the view's world passes used, as `camera` sees them.
   */
  void DrawGround(CD3DPrimBatcher* batcher, const GeomCamera3* meshCamera, const GeomCamera3& camera);

  /**
   * Hides the strategic icons while the view is on and puts them back when it goes off; called every frame.
   */
  void SyncIcons() noexcept;

  /**
   * Flips the view; the hotkey's and the console's.
   */
  void Toggle();

  /**
   * Draws the panel, its top left corner at (`left`, `top`) and its text `scale` times 10 points, and begins the next
   * frame's counts.
   */
  void Draw(CD3DPrimBatcher* batcher, float left, float top, float scale);
} // namespace moho::geomdebug
