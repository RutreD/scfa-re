// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/particles/ParticleMerge.h"

#include <algorithm>
#include <utility>

namespace moho::particlemerge
{
  namespace
  {
    Techniques sBuilt;
    std::uint32_t sVersion = 0U;
  } // namespace

  void SetBuiltTechniques(
    Techniques techniques
  )
  {
    sBuilt = std::move(techniques);
    ++sVersion;
  }

  const Techniques& BuiltTechniques() noexcept
  {
    return sBuilt;
  }

  std::uint32_t BuiltVersion() noexcept
  {
    return sVersion;
  }

  const Variant* Techniques::Find(
    const std::string_view name
  ) const noexcept
  {
    const auto found = std::find_if(variants.begin(), variants.end(), [name](const Variant& variant) {
      return variant.name == name;
    });
    return found != variants.end() ? &*found : nullptr;
  }

  void MakeGroup(
    const std::span<const Candidate> candidates,
    const std::uint32_t first,
    Group& group
  ) noexcept
  {
    std::uint32_t textures = 0U; // the group's, with those of the candidate being looked at
    // The texture's place in the group's list, new at its end if it isn't there yet; kMaxTextures when that is full.
    const auto place = [&](const void* const texture, const TextureSource& source) {
      for (std::uint32_t at = 0U; at < textures; ++at) {
        const Candidate& from = candidates[group.sources[at].candidate];
        if ((group.sources[at].ramp ? from.texture1 : from.texture0) == texture) {
          return at;
        }
      }
      if (textures == kMaxTextures) {
        return kMaxTextures;
      }
      group.sources[textures] = source;
      return textures++;
    };

    group.first = first;
    group.end = first + 1U;
    group.family = candidates[first].family;
    group.count = 0U;
    group.runs = 0U;
    group.textures = 0U;
    for (std::size_t slot = 0U; slot < group.table.size(); slot += 2U) {
      group.table[slot] = kNoRun;
      group.table[slot + 1U] = 0.0F;
    }
    for (std::uint32_t index = first; index < candidates.size(); ++index) {
      const Candidate& candidate = candidates[index];
      if (index != first && (!candidate.joins || candidate.family != group.family || candidate.family < 0)) {
        break;
      }
      if (candidate.count != 0U) {
        const std::uint32_t texture0 = place(candidate.texture0, {index, false});
        const std::uint32_t texture1 = place(candidate.texture1, {index, true});
        if (group.runs == kMaxRuns || texture0 == kMaxTextures || texture1 == kMaxTextures) {
          break;
        }
        group.textures = textures;
        group.table[2U * group.runs] = static_cast<float>(group.count);
        group.table[2U * group.runs + 1U] = PackRun(texture0, texture1, candidate.flags);
        ++group.runs;
        group.count += candidate.count;
      }
      group.end = index + 1U;
    }
  }
} // namespace moho::particlemerge
