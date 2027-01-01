// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <algorithm>

/**
 * Added in our engine implementation: the colour grade of the finished world picture (`ren_Grade`), for each pass that
 * can apply it: moho's PostShader.h, and Fast enlarging's one pass (RenderScale.h).
 */
namespace scfa::gal
{
  /**
   * What the shader's ColourGrade takes; all 0 leaves the picture as it is.
   */
  struct ColourGradeValues
  {
    float vibrance = 0.0f;
    float contrast = 0.0f;
    float film = 0.0f; ///< the share of colour the film grade keeps; 0: not the film grade
  };

  /**
   * Film grade: dull colours lose this much of their saturation (strong ones, such as team colours, little).
   */
  inline constexpr float kFilmVibrance = -0.25f;

  /**
   * @brief The shader's values for the console's.
   * @param grade `ren_Grade`: 0 off, 2 film, else vibrance and contrast.
   */
  [[nodiscard]] inline ColourGradeValues ColourGradeFor(
    const int grade,
    const float vibrance,
    const float contrast,
    const float filmColour
  ) noexcept
  {
    if (grade == 0) {
      return {};
    }
    const bool film = grade == 2;
    return {
      film ? kFilmVibrance : std::clamp(vibrance, -1.0f, 1.0f),
      std::clamp(contrast, 0.0f, 1.0f),
      film ? std::clamp(filmColour, 0.01f, 1.5f) : 0.0f
    };
  }
} // namespace scfa::gal

// HLSL, a literal so that a shader's source takes it in by standing next to it. Vibrance raises the saturation of dull
// colours and leaves already strong ones, such as team colours, nearly alone; contrast mixes in an S-curve.
#define SCFA_COLOUR_GRADE_HLSL                                                                                         \
  R"hlsl(
float3 ColourGrade(float3 colour, float vibrance, float contrast, float film)
{
    if (vibrance != 0.0 || contrast != 0.0) {
        const float luma = dot(colour, float3(0.299, 0.587, 0.114));
        const float saturation = max(max(colour.r, colour.g), colour.b) - min(min(colour.r, colour.g), colour.b);
        colour = saturate(lerp(luma.xxx, colour, 1.0 + vibrance * (1.0 - saturation)));
        colour = lerp(colour, colour * colour * (3.0 - 2.0 * colour), contrast);
    }
    if (film > 0.0) {
        // Film: colour scaled by `film`, a third less again towards black and white, dark tones lifted a little
        // (pure black, such as the map's edge and the shroud, stays black).
        const float grey = dot(colour, float3(0.2126, 0.7152, 0.0722));
        const float nearEnds = smoothstep(0.5, 1.0, abs(grey * 2.0 - 1.0));
        colour = lerp(grey.xxx, colour, film * (1.0 - nearEnds / 3.0));
        colour = saturate(colour + (1.0 - colour) * (0.015 * saturate(grey * 40.0)));
    }
    return colour;
}
)hlsl"
