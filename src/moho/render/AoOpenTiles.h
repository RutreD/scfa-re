// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation (`ren_AoOpenTiles`): the standard ambient occlusion (AmbientOcclusionShader.h) is
// put only on the parts of the picture that it darkens.
//
// Its blur multiplies a pixel with the average of the 4x4 points around it. Where all of them keep all of the light, as
// on open ground, that average is 1 and the pixel stays as it is. So the kernel marks which parts of the view, 8x8
// pixels each, a point with less light reaches, and the blur is drawn as one rectangle for each 16x16 pixels, round the
// marked parts in them; a tile without a mark is no triangle, so no pixel of it is shaded or blended.
//
// A mark is the number of the draw that set it. The marks lie behind the points in the same buffer and nothing clears
// them: what an earlier draw or another view left there has another number. Should a left-over value ever be the same
// number, a part is drawn that needn't be, which changes nothing.

#include <cstdint>

namespace moho
{
  /**
   * Marks across or down for `points` points: one for four of them, which are eight pixels.
   */
  [[nodiscard]] constexpr std::uint32_t AoMarks(
    const std::uint32_t points
  ) noexcept
  {
    return (points + 3U) / 4U;
  }

  /**
   * The marks of a view with `across` by `down` points, an element each behind the points' own.
   */
  [[nodiscard]] constexpr std::uint32_t AoMarkElements(
    const std::uint32_t across,
    const std::uint32_t down
  ) noexcept
  {
    return AoMarks(across) * AoMarks(down);
  }

  /**
   * The vertices of the draw: six for each tile of 2x2 marks.
   */
  [[nodiscard]] constexpr std::uint32_t AoTileVertices(
    const std::uint32_t across,
    const std::uint32_t down
  ) noexcept
  {
    return 6U * ((AoMarks(across) + 1U) / 2U) * ((AoMarks(down) + 1U) / 2U);
  }

  /**
   * Numbers the draws: from 1 to the last whole number that a float tells from the next one, then from 1 again.
   */
  class AoMarkCount
  {
  public:
    static constexpr std::uint32_t kLast = (1U << 24U) - 1U;

    constexpr explicit AoMarkCount(
      const std::uint32_t last = 0U
    ) noexcept
      : mNow(last)
    {}

    [[nodiscard]] constexpr float Next() noexcept
    {
      mNow = mNow >= kLast ? 1U : mNow + 1U;
      return static_cast<float>(mNow);
    }

  private:
    std::uint32_t mNow;
  };
} // namespace moho
