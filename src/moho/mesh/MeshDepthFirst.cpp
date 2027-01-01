// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/mesh/MeshDepthFirst.h"

#include <memory>
#include <string>
#include <vector>

#include "moho/console/CConCommand.h"
#include "moho/misc/StartupHelpers.h"
#include "moho/render/d3d/CD3DEffectTechnique.h"
#include "scfa/gal/Effect.hpp"
#include "scfa/gal/PipelineDefer.h"

namespace moho::depthfirst
{
  namespace
  {
    int ren_TreeDepthFirst = 1;
    TConVar<int> gTConVar_ren_TreeDepthFirst(
      "ren_TreeDepthFirst",
      "Direct3D 12 / Vulkan: near trees write the depth of their leaves first and light only the pixels that are seen "
      "(1, the default, where they are large enough on the screen for it to pay; 2 always), or light every pixel of "
      "the leaf cards and cut them out afterwards (0). The picture is the same. Read at each batch.",
      &ren_TreeDepthFirst
    );

    int ren_UnitDepthFirst = 1;
    TConVar<int> gTConVar_ren_UnitDepthFirst(
      "ren_UnitDepthFirst",
      "Direct3D 12 / Vulkan: units and buildings write their depth first and light few of the parts that others hide "
      "(1, the default, where they are large enough on the screen for it to pay; 2 always), or light their parts in "
      "the order of the model (0). The picture is the same. Read at each batch.",
      &ren_UnitDepthFirst
    );

    int ren_MeshDepthAhead = 1;
    TConVar<int> gTConVar_ren_MeshDepthAhead(
      "ren_MeshDepthAhead",
      "Direct3D 12 / Vulkan: large units and buildings write their depth before the ground is drawn, so the ground and "
      "its decals are not worked out under them (1, the default, for the largest batches; 2 whatever their size), or "
      "after it (0). Not in a view that shows range rings or craters on the ground. Read at each view.",
      &ren_MeshDepthAhead
    );

    using State = scfa::gal::Effect::TechniqueState;

    struct Copy
    {
      std::string_view technique;
      const char* copy;
      const char* built; // the copy's name in the effect file
      const int* setting;
      State state = State::Preparing;
    };

    Copy gCopies[] = {
      {"NormalMappedAlpha",
       "NormalMappedAlphaDepthFirst",
       "NormalMappedAlphaDepthFirst_HighFidelity",
       &ren_TreeDepthFirst},
      {"UndulatingNormalMappedAlpha",
       "UndulatingNormalMappedAlphaDepthFirst",
       "UndulatingNormalMappedAlphaDepthFirst_HighFidelity",
       &ren_TreeDepthFirst},
      {"Unit", "UnitDepthFirst", "UnitDepthFirst_HighFidelity", &ren_UnitDepthFirst},
      {"Metal", "MetalDepthFirst", "MetalDepthFirst_HighFidelity", &ren_UnitDepthFirst},
      {"Insect", "InsectDepthFirst", "InsectDepthFirst_HighFidelity", &ren_UnitDepthFirst},
      {"Aeon", "AeonDepthFirst", "AeonDepthFirst_HighFidelity", &ren_UnitDepthFirst},
      {"Seraphim", "SeraphimDepthFirst", "SeraphimDepthFirst_HighFidelity", &ren_UnitDepthFirst},
      {"AeonCZAR", "AeonCZARDepthFirst", "AeonCZARDepthFirst_HighFidelity", &ren_UnitDepthFirst},
      {"UEFNavy", "UEFNavyDepthFirst", "UEFNavyDepthFirst_HighFidelity", &ren_UnitDepthFirst},
      {"CybranNavy", "CybranNavyDepthFirst", "CybranNavyDepthFirst_HighFidelity", &ren_UnitDepthFirst},
      {"AeonNavy", "AeonNavyDepthFirst", "AeonNavyDepthFirst_HighFidelity", &ren_UnitDepthFirst},
      {"SeraphimNavy", "SeraphimNavyDepthFirst", "SeraphimNavyDepthFirst_HighFidelity", &ren_UnitDepthFirst},
      {"NomadsUnit", "NomadsUnitDepthFirst", "NomadsUnitDepthFirst_HighFidelity", &ren_UnitDepthFirst},
    };
    std::weak_ptr<scfa::gal::Effect> gEffect; // the one the states are of
    std::uint32_t gEffects = 0U;              // counts them

    /**
     * A unit's technique and its twin that is drawn ahead of the ground.
     */
    struct Ahead
    {
      explicit Ahead(
        const std::string_view technique
      )
        : name(technique)
        , depth(name + "DepthAhead")
        , depthBuilt(depth + "_HighFidelity")
        , ownBuilt(name + "_HighFidelity")
      {}
      std::string name;
      std::string depth;
      std::string depthBuilt; // the names in the effect file
      std::string ownBuilt;
      State state = State::Preparing;
    };

    std::vector<Ahead>& AheadTechniques()
    {
      static std::vector<Ahead> sAhead = [] {
        std::vector<Ahead> all;
        for (const Copy& copy : gCopies) {
          if (copy.setting == &ren_UnitDepthFirst) {
            all.emplace_back(copy.technique);
          }
        }
        return all;
      }();
      return sAhead;
    }

    /**
     * The effect as it is loaded now; nothing is known yet of one that wasn't seen before.
     */
    std::shared_ptr<scfa::gal::Effect> Loaded(
      CD3DEffect& effect
    )
    {
      std::shared_ptr<scfa::gal::Effect> loaded = effect.GetBaseEffect();
      if (loaded != nullptr && gEffect.lock() != loaded) {
        gEffect = loaded;
        ++gEffects;
        for (Copy& copy : gCopies) {
          copy.state = State::Preparing;
        }
        for (Ahead& ahead : AheadTechniques()) {
          ahead.state = State::Preparing;
        }
      }
      return loaded;
    }
  } // namespace

  const char* TechniqueFor(
    CD3DEffect& effect,
    const std::string_view technique,
    const BatchSize& batch
  )
  {
    // The copies are of the high-fidelity techniques only.
    if (graphics_Fidelity != 2) {
      return nullptr;
    }
    for (Copy& copy : gCopies) {
      if (copy.technique != technique) {
        continue;
      }
      if (!Applies(*copy.setting, batch)) {
        return nullptr;
      }
      const std::shared_ptr<scfa::gal::Effect> loaded = Loaded(effect);
      if (loaded == nullptr) {
        return nullptr;
      }
      if (copy.state == State::Preparing) {
        copy.state = loaded->CheckTechnique(copy.built);
      }
      return copy.state == State::Ready ? copy.copy : nullptr;
    }
    return nullptr;
  }

  bool AheadWanted()
  {
    return ren_MeshDepthAhead > 0 && graphics_Fidelity == 2 && !scfa::gal::PipelinesSettling();
  }

  const char* AheadFor(
    CD3DEffect& effect,
    const std::string_view technique,
    const BatchSize& batch
  )
  {
    if (!Applies(ren_MeshDepthAhead, batch)) {
      return nullptr;
    }
    for (Ahead& ahead : AheadTechniques()) {
      if (ahead.name != technique) {
        continue;
      }
      const std::shared_ptr<scfa::gal::Effect> loaded = Loaded(effect);
      if (loaded == nullptr) {
        return nullptr;
      }
      if (ahead.state == State::Preparing) {
        const State depth = loaded->CheckTechnique(ahead.depthBuilt.c_str());
        const State own = loaded->CheckTechnique(ahead.ownBuilt.c_str());
        if (depth == State::Missing || own == State::Missing) {
          ahead.state = State::Missing;
        } else if (depth == State::Ready && own == State::Ready) {
          ahead.state = State::Ready;
        }
      }
      return ahead.state == State::Ready ? ahead.depth.c_str() : nullptr;
    }
    return nullptr;
  }

  std::uint64_t OwnPassKey(
    CD3DEffect& effect,
    const std::uint32_t format
  )
  {
    (void)Loaded(effect);
    return (static_cast<std::uint64_t>(gEffects) + 1U) << 32U | format;
  }
} // namespace moho::depthfirst
