// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace moho
{
  struct GeomCamera3;
  struct SParticleBuffer;
  class CWorldParticles;

  namespace movementdust
  {
    void View(float zoom, float maxZoom);
    void Draw(const GeomCamera3& camera, int tick, std::size_t freeBuffers, std::size_t capacity);
    void Clear();
    void BreakTrail(std::uint32_t id);
    bool FreeDustBuffers();
    std::vector<std::uint32_t> ReplacedIndices(const SParticleBuffer& batch);
    void Submit(CWorldParticles& world, const SParticleBuffer& batch, std::size_t first, std::size_t end);

    /**
     * The simulation's units under the ids they are drawn by. `drawnAs(id)` gives -1 for one that isn't drawn: its
     * particles are left alone.
     */
    void NameAsDrawn(
      auto& sources,
      auto&& drawnAs
    )
    {
      std::unordered_map<std::int32_t, std::int32_t> known;
      for (auto& source : sources) {
        const auto [entry, isNew] = known.try_emplace(source.entity, -1);
        if (isNew)
          entry->second = drawnAs(source.entity);
        source.entity = entry->second;
      }
      const auto notDrawn = [](const auto& source) {
        return source.entity < 0;
      };
      sources.erase(std::remove_if(sources.begin(), sources.end(), notDrawn), sources.end());
    }

    /**
     * This is a candidate, never a reason on its own to hide a particle.
     */
    constexpr int GroundGroup(
      std::string_view path
    ) noexcept
    {
      if (path.starts_with("/effects/emitters/"))
        path.remove_prefix(sizeof("/effects/emitters/") - 1);
      if (!path.starts_with("tt_") || path.contains('/'))
        return 0;
      if (path.ends_with("_emit.bp"))
        path.remove_suffix(8);
      else if (path.ends_with("_emit"))
        path.remove_suffix(5);
      constexpr std::string_view token = "_groundkickup0";
      const auto at = path.rfind(token);
      if (at == path.npos || at < 4)
        return 0;
      const auto suffix = path.substr(at + token.size());
      if (suffix.size() != 4 || !suffix.substr(1).starts_with("_0") || suffix[3] < '1' || suffix[3] > '3')
        return 0;
      return suffix[0] >= '1' && suffix[0] <= '4' ? suffix[0] - '0' : 0;
    }
  } // namespace movementdust
} // namespace moho
