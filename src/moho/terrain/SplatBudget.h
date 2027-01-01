// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <new>
#include <string_view>

#include "scfa/core/containers/FastVector.h"
#include "moho/terrain/splat/CWldSplat.h"
#include "scfa/core/memory/MemoryRefusal.h"

namespace moho
{
  /**
   * Rendering-only preference. A collector snapshots it once per view.
   */
  extern int ren_SplatBudgetTier;

  struct SplatOutputBudget
  {
    std::size_t limit;
    std::size_t available;
  };

  template <std::size_t InlineVertices>
  SplatOutputBudget PrepareSplatOutput(
    scfa::core::FastVectorN<CWldSplat::SplatVertex, InlineVertices>& vertices,
    int tier
  )
  {
    static_assert(InlineVertices == 1000 || InlineVertices == 10000);
    constexpr std::size_t inlineQuads = InlineVertices / 4;
    // Invalid console/pref values must not increase the allocation budget.
    if (tier != 1 && tier != 2 && tier != 3) {
      vertices.ResetStorageToInline();
      return {inlineQuads - 1, inlineQuads - 1};
    }
    const std::size_t limit = inlineQuads * (tier == 1 ? 4 : tier == 2 ? 10 : 20);
    if (vertices.Capacity() / 4 > limit) {
      vertices.ResetStorageToInline();
    } else {
      vertices.Clear();
    }
    return {limit, std::min(limit, vertices.Capacity() / 4)};
  }

  namespace splat_detail
  {
    struct AllocationBackoff
    {
      std::size_t failedBytes = 0;
      unsigned skippedCalls = 0;

      bool Allow(
        std::size_t requestedBytes
      )
      {
        if (requestedBytes >= failedBytes && skippedCalls != 0) {
          --skippedCalls;
          return false;
        }
        return true;
      }
      void Failed(
        std::size_t requestedBytes
      )
      {
        failedBytes = requestedBytes;
        skippedCalls = 32;
      }
      void Succeeded(
        std::size_t requestedBytes
      )
      {
        // A smaller successful request must not erase a larger failure.
        if (requestedBytes >= failedBytes) {
          failedBytes = 0;
          skippedCalls = 0;
        }
      }
    };

    inline AllocationBackoff& Backoff()
    {
      // No terrain pointers or clocks. Shared by views/fidelities on this
      // render thread; accessed only when accepted output needs to grow.
      static thread_local AllocationBackoff state;
      return state;
    }
  } // namespace splat_detail

  template <std::size_t InlineVertices>
  bool TryGrowSplatOutput(
    scfa::core::FastVectorN<CWldSplat::SplatVertex, InlineVertices>& vertices,
    SplatOutputBudget& budget
  )
  {
    if (budget.available >= budget.limit) {
      return false;
    }
    const std::size_t target = std::min(budget.limit, vertices.Capacity() / 2);
    const std::size_t bytes = target * 4 * sizeof(CWldSplat::SplatVertex);
    auto& backoff = splat_detail::Backoff();
    if (!backoff.Allow(bytes)) {
      return false;
    }
    try {
      const scfa::MayBeRefused without(scfa::RefusableRequest::EffectBatch);
      // Use FastVectorN, not its base: it owns inline storage. Live vertices
      // are copied by the existing container; failure preserves that prefix.
      vertices.Reserve(target * 4);
    } catch (const std::bad_alloc&) {
      backoff.Failed(bytes);
      return false; // Caller must break, at most one failure per view.
    }
    backoff.Succeeded(bytes);
    budget.available = std::min(budget.limit, vertices.Capacity() / 4);
    return true;
  }

  /**
   * Added in our engine implementation (ren_SplatStack): a splat's box on the ground, the tick it starts to fade at,
   * and whether it counts (a temporary splat that has not faded far).
   */
  struct SplatFootprint
  {
    float minX;
    float minZ;
    float maxX;
    float maxZ;
    std::int32_t removeTick;
    bool counts;
  };

  /**
   * Added in our engine implementation (ren_SplatStack): of `count` footprints (`footprintAt`), the index of the one
   * lasting longest among those of at least half the added one's area whose inner half holds its middle, when at least
   * `limit` do; else -1. Smaller ones do not count, so a large scorch is not dropped for small marks under it.
   */
  template <typename FootprintAt>
  [[nodiscard]] std::ptrdiff_t FindSplatStackKeeper(
    const SplatFootprint& added,
    const std::size_t count,
    const int limit,
    FootprintAt&& footprintAt
  )
  {
    if (limit <= 0) {
      return -1;
    }
    const float x = (added.minX + added.maxX) * 0.5f;
    const float z = (added.minZ + added.maxZ) * 0.5f;
    const float addedArea = (added.maxX - added.minX) * (added.maxZ - added.minZ);
    int covering = 0;
    std::ptrdiff_t keeper = -1;
    std::int32_t keeperTick = 0;
    for (std::size_t i = 0; i < count; ++i) {
      const SplatFootprint f = footprintAt(i);
      if (!f.counts || (f.maxX - f.minX) * (f.maxZ - f.minZ) < addedArea * 0.5f) {
        continue;
      }
      // The inner half of the box: the pictures are round blots, and their corners are clear.
      const float halfX = (f.maxX - f.minX) * 0.25f;
      const float halfZ = (f.maxZ - f.minZ) * 0.25f;
      const float midX = (f.minX + f.maxX) * 0.5f;
      const float midZ = (f.minZ + f.maxZ) * 0.5f;
      const float dx = x - midX;
      const float dz = z - midZ;
      if ((dx < 0.0f ? -dx : dx) <= halfX && (dz < 0.0f ? -dz : dz) <= halfZ) {
        ++covering;
        if (keeper < 0 || f.removeTick > keeperTick) {
          keeper = static_cast<std::ptrdiff_t>(i);
          keeperTick = f.removeTick;
        }
      }
    }
    return covering >= limit ? keeper : -1;
  }

  /**
   * Added in our engine implementation (ren_SplatStack): whether two splat textures are the same kind of mark, their
   * paths equal with digits skipped and case ignored, so scorch_003 and scorch_007 match and a tread mark does not.
   */
  [[nodiscard]] inline bool SameSplatMark(
    const std::string_view a,
    const std::string_view b
  ) noexcept
  {
    const auto isDigit = [](const char c) {
      return c >= '0' && c <= '9';
    };
    const auto lower = [](const char c) {
      return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
    };
    std::size_t i = 0;
    std::size_t j = 0;
    for (;;) {
      while (i < a.size() && isDigit(a[i])) {
        ++i;
      }
      while (j < b.size() && isDigit(b[j])) {
        ++j;
      }
      if (i == a.size() || j == b.size()) {
        return i == a.size() && j == b.size();
      }
      if (lower(a[i]) != lower(b[j])) {
        return false;
      }
      ++i;
      ++j;
    }
  }
} // namespace moho
