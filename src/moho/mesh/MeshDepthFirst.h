// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <span>
#include <string_view>

/**
 * Added in our engine implementation (ren_TreeDepthFirst, ren_UnitDepthFirst): which batches of models are drawn with
 * the depth-first copy of their technique (MeshDepthFirstPatch.h). The copy sends the triangles twice to light fewer
 * pixels, so it is for models that are large on the screen.
 *
 * ren_MeshDepthAhead: the largest batches of units write their depth before the ground is drawn, so the ground, its
 * decals and splats aren't worked out where a unit or a building covers them. Such a batch is then drawn with its own
 * technique, as the depth is there.
 */
namespace moho
{
  class CD3DEffect;
}

namespace moho::depthfirst
{
  /**
   * What the choice asks of a batch: how many models, how many pixels one is across, the triangles of one.
   */
  struct BatchSize
  {
    std::size_t models = 0U;
    float pixelsAcross = 0.0f;
    std::uint32_t triangles = 0U;
  };

  /**
   * Squared pixels across a whole batch needs, for its extra draw, and a model needs for each of its triangles.
   */
  inline constexpr float kBatchPixels = 40000.0f;
  inline constexpr float kTrianglePixels = 16.0f;

  /**
   * Whether fewer lit pixels are worth sending the batch's triangles twice.
   */
  [[nodiscard]] constexpr bool Pays(
    const BatchSize& batch
  ) noexcept
  {
    const float square = batch.pixelsAcross * batch.pixelsAcross;
    return batch.triangles != 0U && square * static_cast<float>(batch.models) >= kBatchPixels &&
      square >= kTrianglePixels * static_cast<float>(batch.triangles);
  }

  /**
   * A switch's answer for a batch: 0 never, 1 where it pays, 2 always.
   */
  [[nodiscard]] constexpr bool Applies(
    const int setting,
    const BatchSize& batch
  ) noexcept
  {
    return setting >= 2 || (setting == 1 && Pays(batch));
  }

  /**
   * The copy of `technique` to draw a batch with, or null to draw it as it is, as below high graphics and while
   * `effect`, the loaded mesh.fx, has no copy or its shaders are not ready.
   */
  [[nodiscard]] const char* TechniqueFor(CD3DEffect& effect, std::string_view technique, const BatchSize& batch);

  /**
   * Batches drawn ahead of the ground at most: each is one more draw to prepare.
   */
  inline constexpr std::size_t kMostAhead = 16U;

  /**
   * About how many pixels a batch covers.
   */
  [[nodiscard]] constexpr float Area(
    const BatchSize& batch
  ) noexcept
  {
    return batch.pixelsAcross * batch.pixelsAcross * static_cast<float>(batch.models);
  }

  /**
   * The least area of the `most` largest ones in `areas`, which is reordered; 0 when there are no more than that.
   */
  [[nodiscard]] inline float LeastOfLargest(
    const std::span<float> areas,
    const std::size_t most
  )
  {
    if (most == 0U || areas.size() <= most) {
      return 0.0f;
    }
    const auto last = areas.begin() + static_cast<std::ptrdiff_t>(most - 1U);
    std::nth_element(areas.begin(), last, areas.end(), std::greater<>{});
    return *last;
  }

  /**
   * Whether a batch's own pass was drawn whole before, by what its pipeline depends on. A pass whose pipeline is still
   * being built is left out, and without the ground under it the unit would be a hole. Two views may differ.
   */
  class OwnPassDrawn
  {
  public:
    void Note(
      const std::uint64_t key
    ) noexcept
    {
      if (!Has(key)) {
        mKeys[1] = mKeys[0];
        mKeys[0] = key;
      }
    }
    [[nodiscard]] bool Has(
      const std::uint64_t key
    ) const noexcept
    {
      return key != 0U && (mKeys[0] == key || mKeys[1] == key);
    }

  private:
    std::array<std::uint64_t, 2> mKeys{};
  };

  /**
   * Whether batches may be drawn ahead of the ground in this frame: the switch, high graphics, pipelines at rest.
   */
  [[nodiscard]] bool AheadWanted();

  /**
   * The technique that writes the depth of a batch of `technique` ahead of the ground, or null to leave it in its
   * place, as TechniqueFor and while the shaders of `technique` itself aren't ready.
   */
  [[nodiscard]] const char* AheadFor(CD3DEffect& effect, std::string_view technique, const BatchSize& batch);

  /**
   * OwnPassDrawn's key for `effect` as it is loaded now and a colour target of format `format`; never 0.
   */
  [[nodiscard]] std::uint64_t OwnPassKey(CD3DEffect& effect, std::uint32_t format);
} // namespace moho::depthfirst
