// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <numeric>
#include <vector>

// Added in our engine implementation: the light of many beams that end at one place, as twenty engineers on one
// building have them. Each beam is a light of its own, so their sum lit the place twenty times as bright as one beam
// does, and everything round it showed one flat colour. Here each keeps a share of its light, so that n beams on one
// spot light it like the square root of n. Pure functions, no engine headers (tests/lights).

namespace moho::lights
{
  /**
   * Where a beam ends, how far its light reaches and how strong it is.
   */
  struct BeamEnd
  {
    float p[3];
    float radius;
    float strength;
  };

  /**
   * A beam counts no more beams beside it than this, which bounds the work when hundreds end in one place.
   */
  constexpr float kMostBeams = 64.0f;

  /**
   * The share of its light each beam keeps, 0 to 1. Beams count less the farther apart they end, not at all from the
   * light's reach on, and a weaker beam counts only as its part of the strength: build beams do not dim a laser.
   */
  inline void SharesOfBeams(
    const std::vector<BeamEnd>& ends,
    std::vector<float>& shares
  )
  {
    static thread_local std::vector<std::size_t> order; // kept from step to step: no allocation after the first
    order.resize(ends.size());
    std::iota(order.begin(), order.end(), std::size_t{0});
    std::sort(order.begin(), order.end(), [&ends](const std::size_t a, const std::size_t b) {
      return ends[a].p[0] != ends[b].p[0] ? ends[a].p[0] < ends[b].p[0] : a < b;
    });
    shares.assign(ends.size(), 1.0f); // how many beams each counts, itself first
    float reach = 0.0f;
    for (const BeamEnd& end : ends) {
      reach = std::max(reach, end.radius);
    }
    for (std::size_t i = 0; i < order.size(); ++i) {
      const BeamEnd& a = ends[order[i]];
      float& counted = shares[order[i]];
      for (std::size_t j = i + 1; j < order.size() && ends[order[j]].p[0] - a.p[0] < reach; ++j) {
        if (counted >= kMostBeams) {
          break;
        }
        const BeamEnd& b = ends[order[j]];
        const float dx = b.p[0] - a.p[0], dy = b.p[1] - a.p[1], dz = b.p[2] - a.p[2];
        const float away = std::sqrt(dx * dx + dy * dy + dz * dz);
        counted += std::max(0.0f, 1.0f - away / std::max(a.radius, 0.001f)) *
          std::min(1.0f, b.strength / std::max(a.strength, 0.001f));
        shares[order[j]] += std::max(0.0f, 1.0f - away / std::max(b.radius, 0.001f)) *
          std::min(1.0f, a.strength / std::max(b.strength, 0.001f));
      }
    }
    for (float& share : shares) {
      share = 1.0f / std::sqrt(share);
    }
  }

  /**
   * A beam's share moves this part of the way to its new value in a simulation step: when one of many beams stops, the
   * rest do not flare up at once.
   */
  constexpr float kShareStep = 0.3f;
} // namespace moho::lights
