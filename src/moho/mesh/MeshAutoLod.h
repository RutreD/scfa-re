// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <atomic>
#include <cstdint>
#include <memory>
#include <string_view>
#include <vector>

namespace moho
{
  struct SScmVertex;
}

/**
 * Added in our engine implementation: coarser triangle lists for a model, made from its own
 * triangles. Every level indexes the model's original vertices, so texture coordinates, tangent
 * space and bone bindings are the ones the artist made. Render-only.
 */
namespace moho::autolod
{
  /**
   * Raise when the triangles `Generate` returns can change; stored results from before are dropped.
   */
  inline constexpr std::uint32_t kAlgorithmVersion = 1U;

  struct Options
  {
    /**
     * Each level aims at this share of the previous level's triangles.
     */
    float levelRatio = 0.5f;
    /**
     * A level is kept only when it has at most this share of the previous level's triangles.
     */
    float minimumGain = 0.8f;
    /**
     * No level goes below this many triangles.
     */
    std::uint32_t minimumTriangles = 12U;
    std::uint32_t maximumLevels = 6U;
    /**
     * How much a normal's and a texture coordinate's change counts against a position's, the
     * model's extent being 1.
     */
    float normalWeight = 0.5f;
    float texCoordWeight = 1.0f;
    /**
     * Parts that share no vertex with the rest (antennas, bolts) may go as a whole.
     */
    bool pruneLooseParts = true;
    /**
     * A level's error counts a normal's or texture coordinate's change no higher than the
     * position change beside it, so levels are chosen by how far the surface moved.
     */
    bool clampAttributeError = true;
  };

  /**
   * One level's triangles in `LevelSet::indices` and how far its surface is from the original's,
   * in model units.
   */
  struct Level
  {
    std::uint32_t firstIndex = 0U;
    std::uint32_t indexCount = 0U;
    float error = 0.0f;
  };

  /**
   * The coarser levels of one model, finest first. The original triangles are not repeated here.
   */
  struct LevelSet
  {
    std::vector<std::uint16_t> indices;
    std::vector<Level> levels;
  };

  /**
   * The coarser levels of a model. Seams of texture coordinates and normals stay where they are, and
   * a triangle's corners never move to another bone.
   */
  [[nodiscard]] LevelSet Generate(
    const SScmVertex* vertices,
    std::uint32_t vertexCount,
    const std::uint16_t* indices,
    std::uint32_t indexCount,
    const Options& options
  );

  /**
   * Levels on their way: `levels` may be read once `ready` is true.
   */
  struct ComingLevels
  {
    std::atomic<bool> ready = false;
    LevelSet levels;
  };

  /**
   * `Generate` on another thread, from a copy of the model. One thread works through every model asked for.
   * Render thread only, and so is `TendBackground`, which whoever waits for a result calls now and then.
   */
  [[nodiscard]] std::shared_ptr<const ComingLevels> GenerateInBackground(
    const SScmVertex* vertices,
    std::uint32_t vertexCount,
    const std::uint16_t* indices,
    std::uint32_t indexCount,
    const Options& options
  );

  /**
   * Starts the models that were asked for while the thread was busy with others.
   */
  void TendBackground();

  /**
   * The vertices `Generate` keeps in place so that no triangle's corner changes its bone: 1 for each.
   */
  [[nodiscard]] std::vector<std::uint8_t> BoneBoundaryLocks(
    const SScmVertex* vertices,
    std::uint32_t vertexCount,
    const std::uint16_t* indices,
    std::uint32_t indexCount
  );

  /**
   * The level to draw: the coarsest whose error covers at most `pixelThreshold` pixels at
   * `distance`, or -1 for the original triangles. `pixelsPerUnitAtDistanceOne` is the height in
   * pixels of one world unit seen from one unit away.
   */
  [[nodiscard]] int SelectLevel(
    const LevelSet& levels,
    float distance,
    float scale,
    float pixelsPerUnitAtDistanceOne,
    float pixelThreshold
  ) noexcept;

  /**
   * The pixels a sphere is across, with `distance` and `pixelsPerUnitAtDistanceOne` as in `SelectLevel`.
   */
  [[nodiscard]] float PixelsAcross(float radius, float distance, float pixelsPerUnitAtDistanceOne) noexcept;

  /**
   * A wreck's model: by the shader or the name FAF gives the wreck of a unit (its see-through parts have another
   * shader), or by the folder of the wreckage that maps place.
   */
  [[nodiscard]] bool IsWreckModel(std::string_view shader, std::string_view blueprintId) noexcept;
} // namespace moho::autolod
