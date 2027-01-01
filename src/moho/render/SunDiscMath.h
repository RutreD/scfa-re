// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation (ren_SunDisc): where in the sky the sun or the moon is drawn and how it looks
// there: its disc, the tight corona round it and the wide, weak halo, by its height, the map's sun colour, the hour
// and the weather. Header only, no device.
//
// The game's camera never looks higher than about 14 degrees over the horizon (its lowest pitch, and half the height
// of a wide screen), and the sun of nearly every map stands higher than that, 34 degrees on half of them. So the disc
// is drawn lower than the light comes from: the sky's whole height is squeezed under `ren_SunDiscLow` degrees. Its
// compass direction stays true, a higher sun stays higher, and a sun at the horizon stays there.

#include <algorithm>
#include <array>
#include <cmath>

namespace moho::sundisc
{
  using Triple = std::array<float, 3>;

  inline constexpr float kRadians = 3.14159265f / 180.0f;
  /**
   * The moon's size against the sun's.
   */
  inline constexpr float kMoonSize = 0.7f;

  [[nodiscard]] inline float Mix(
    const float a,
    const float b,
    const float share
  ) noexcept
  {
    return a + (b - a) * share;
  }

  /**
   * 0 up to `low`, 1 from `high` on, smooth between.
   */
  [[nodiscard]] inline float Smooth(
    const float low,
    const float high,
    const float at
  ) noexcept
  {
    const float share = std::clamp((at - low) / (high - low), 0.0f, 1.0f);
    return share * share * (3.0f - 2.0f * share);
  }

  /**
   * Where the disc of a light from `towards` (length 1, y up) is drawn: no higher than `top` degrees; 0: where it is.
   */
  [[nodiscard]] inline Triple Lowered(
    const Triple& towards,
    const float top
  ) noexcept
  {
    const float flat = std::hypot(towards[0], towards[2]);
    if (!(top > 0.0f) || !(towards[1] > 0.0f) || !(flat > 1.0e-4f)) {
      return towards;
    }
    const float height = std::atan2(towards[1], flat);
    const float most = top * kRadians;
    const float drawn = most * (1.0f - std::exp(-height / most)); // as it is near the horizon, then ever slower
    const float across = std::cos(drawn) / flat;
    return {towards[0] * across, std::sin(drawn), towards[2] * across};
  }

  /**
   * What the air leaves of white light from a height (its sine), as display values with red at 1: orange at the
   * horizon, a little warm high up.
   */
  [[nodiscard]] inline Triple AirTint(
    const float sine
  ) noexcept
  {
    const float height = std::asin(std::clamp(sine, 0.0f, 1.0f)) / kRadians;
    const float air = std::min(1.0f / (std::max(sine, 0.0f) + 0.15f * std::pow(height + 3.885f, -1.253f)), 12.0f);
    return {1.0f, std::exp(-0.045f * air), std::exp(-0.15f * air)};
  }

  /**
   * The light whose disc is drawn.
   */
  struct Source
  {
    float sine = 1.0f;               // of its own height over the horizon, not of the disc's
    Triple colour{1.0f, 1.0f, 1.0f}; // the map's sun colour, its brightest channel 1
    float strength = 1.0f;           // against the map's own sun: falls to 0 where sun and moon change places
    bool moon = false;
  };

  /**
   * What the weather has put in front of it, each 0 to 1 (WeatherClock).
   */
  struct Veil
  {
    float overcast = 0.0f;
    float gloom = 0.0f;
    float storm = 0.0f;
  };

  struct Look
  {
    float disc = 0.0f;                   // how much of the disc's light shows, 0 to 1
    float corona = 0.0f;                 // how much of the room to white the corona fills at the rim, 0 to 1
    float halo = 0.0f;                   // and the halo in its middle
    float fall = 1.1f * kRadians;        // the corona gets weaker by e over this angle
    float reach = 11.0f * kRadians;      // the halo ends here
    Triple light{1.0f, 1.0f, 1.0f};      // the disc's colour, display values
    Triple coronaTint{1.0f, 1.0f, 1.0f}; // display values too
    Triple haloTint{1.0f, 1.0f, 1.0f};
  };

  [[nodiscard]] inline Look LookOf(
    const Source& source,
    const Veil& veil
  ) noexcept
  {
    Look look;
    if (source.moon) {
      look.disc = Smooth(0.01f, 0.08f, source.strength);
      look.corona = 0.1f * look.disc;
      look.halo = 0.03f * look.disc;
      look.light = look.coronaTint = look.haloTint = {0.76f, 0.86f, 1.0f};
    } else {
      look.disc = Smooth(0.02f, 0.25f, source.strength);
      const float low = 1.0f - Smooth(0.1f, 0.5f, source.sine);
      look.corona = Mix(0.5f, 0.55f, low) * look.disc;
      look.halo = Mix(0.18f, 0.3f, low) * look.disc;
      look.reach = Mix(11.0f, 16.0f, low) * kRadians;
      const Triple air = AirTint(source.sine);
      for (std::size_t k = 0U; k < 3U; ++k) {
        look.light[k] = air[k] * std::clamp(source.colour[k], 0.0f, 1.0f);
        look.coronaTint[k] = std::sqrt(look.light[k]);
        look.haloTint[k] = look.light[k];
      }
    }

    // Thick air takes the disc and the corona and leaves a wide pale smear; the dark clouds of rain take the last of
    // the disc, and a storm takes all.
    const float open = 1.0f - veil.overcast;
    const float left = (1.0f - veil.storm);
    look.disc *= Mix(0.12f * (1.0f - veil.gloom), 1.0f, open * open) * left;
    look.corona *= Mix(0.1f * (1.0f - veil.gloom), 1.0f, open * open) * left;
    look.halo *= Mix(0.75f - 0.15f * veil.gloom, 1.0f, open) * left;
    const float pale = 0.75f * veil.overcast;
    constexpr Triple kPale{0.84f, 0.86f, 0.88f};
    for (std::size_t k = 0U; k < 3U; ++k) {
      look.haloTint[k] = Mix(look.haloTint[k], kPale[k], pale);
      look.coronaTint[k] = Mix(look.coronaTint[k], kPale[k], pale);
    }
    return look;
  }

  /**
   * Whether a ring of `radius` radians round `towards` reaches into the view of `m`, a world-to-clip matrix row by row:
   * the view's four sides are planes through the eye. May say so of a ring just past a corner.
   */
  [[nodiscard]] inline bool InView(
    const float* const m,
    const Triple& towards,
    const float radius
  ) noexcept
  {
    const float least = -std::sin(std::min(radius, 1.5f));
    for (const int axis : {0, 1}) {
      for (const float side : {-1.0f, 1.0f}) {
        float along = 0.0f;
        float length = 0.0f;
        for (int i = 0; i < 3; ++i) {
          const float n = m[4 * i + 3] + side * m[4 * i + axis];
          along += n * towards[static_cast<std::size_t>(i)];
          length += n * n;
        }
        if (along < least * std::sqrt(length)) {
          return false;
        }
      }
    }
    return true;
  }
} // namespace moho::sundisc
