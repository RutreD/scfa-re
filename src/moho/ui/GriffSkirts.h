// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation (issue #480): the ground each building takes, as FAF's build mode shows it, for
// Griff's draft (docs/playing/TOUCH_CONTROLS.md, "The draft"). While FAF's build mode is armed, the map's view draws
// the skirt of each building the selection's orders will build, of each structure in view, brighter beside a building
// placed that gains adjacency from it, and of each building placed (CUIWorldView.cpp DrawCommandGraph). The draft ends
// FAF's build mode, as a finger's tap makes a plan there, not an order, so the map's view draws the same for the
// draft's plans (CUIWorldView.cpp), the line a finger draws and the plan it aims, which Griff gives
// (src/moho/ui/Griff.cpp). The range renderer gives them the rings FAF's build mode draws around the building under the
// cursor, its weapons' reach and its intel's (RangeRenderer.cpp RenderDraftRings).

#include <cstdint>
#include <vector>

namespace moho
{
  struct RMeshBlueprint;
  struct RUnitBlueprint;
} // namespace moho

namespace moho::griff::skirts
{
  /**
   * FAF's build preview's colours (CWldSessionTypes.cpp SelectBuildPreviewColor): a place it takes, which is also the
   * colour of a structure's skirt, and one it refuses; and a building's that gains adjacency, and of the structure it
   * gains it from (CUIWorldView.cpp DrawBuildDragAdjacencyHighlights).
   */
  constexpr std::uint32_t kFree = 0xD800D800u;
  constexpr std::uint32_t kRefused = 0xD8D80000u;
  constexpr std::uint32_t kAdjacent = 0xFF00FF00u;

  /**
   * A building of the draft's: its blueprint, its place in the world and its colour, kFree or kRefused, kAdjacent once
   * a structure lit it (Light).
   */
  struct Building
  {
    const moho::RUnitBlueprint* blueprint = nullptr;
    float x = 0;
    float y = 0;
    float z = 0;
    std::uint32_t color = kFree;
  };

  /**
   * The draft as the map's view draws it: the mesh of the building picked, as far out as which a structure shows its
   * skirt, as for the building of FAF's build mode; and the draft's buildings.
   */
  struct Draft
  {
    const moho::RMeshBlueprint* mesh = nullptr;
    std::vector<Building> buildings;
  };

  /**
   * The colour of a structure's skirt beside the draft's buildings, by the rule FAF's build mode colours it with
   * beside its build drag's meshes (DrawBuildDragAdjacencyHighlights): bright where it lights a building.
   */
  template <typename Gains>
  [[nodiscard]] std::uint32_t Light(
    std::vector<Building>& buildings,
    Gains&& gains
  )
  {
    for (Building& building : buildings) {
      if (building.color == kFree && gains(building)) {
        building.color = kAdjacent;
        return kAdjacent;
      }
    }
    return kFree;
  }

  /**
   * What Griff gives of its draft as the map's view and the range renderer draw, on the game's thread: false without a
   * draft.
   */
  inline bool (*gDraft)(Draft& draft) = nullptr;
} // namespace moho::griff::skirts
