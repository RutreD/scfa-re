// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "remote/UnknownContacts.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <string_view>
#include <utility>

#include "moho/ai/IAiReconDB.h"
#include "moho/entity/SSTIEntityVariableData.h"
#include "moho/resource/blueprints/RUnitBlueprint.h"
#include "moho/sim/RRuleGameRules.h"
#include "remote/FrameBuilder.h"

// Added in our engine implementation, server mode: see UnknownContacts.h.

namespace scfa::remote
{
  namespace
  {
    constexpr std::uint32_t kFamilyReconBlip = 3u;
    constexpr std::uint8_t kUnitBusy = 8u; // `SUnitFields::unitFlags`

    /**
     * The group of `look`: blueprints of one group can't be told apart while unknown.
     */
    [[nodiscard]] constexpr std::size_t Group(
      const SUnknownLook& look
    ) noexcept
    {
      return (look.mobile ? 1u : 0u) | (look.icon ? 2u : 0u) | (look.pickable ? 4u : 0u);
    }
    constexpr std::size_t kGroups = 8u;

    /**
     * How the client shows it (`SEntityRecord::flags`, FrameBuilder.cpp).
     */
    [[nodiscard]] moho::EUserEntityVisibilityMode Mode(
      const wire::SEntityRecord& record
    ) noexcept
    {
      return static_cast<moho::EUserEntityVisibilityMode>((record.flags >> 2u) & 7u);
    }

    [[nodiscard]] bool HasCategory(
      const moho::RUnitBlueprint& blueprint,
      const std::string_view name
    )
    {
      return std::any_of(
        blueprint.mCategories.begin(), blueprint.mCategories.end(), [name](const fa::string& category) {
        return category.view() == name;
      }
      );
    }
  } // namespace

  void CContactStandIns::Build(
    const std::span<const SUnknownLook> looks
  )
  {
    constexpr std::uint32_t kNone = wire::COrdinalTable::kNone;
    std::array<std::uint32_t, kGroups> ordinary;
    std::array<std::uint32_t, kGroups> grounded;
    std::array<std::uint32_t, kGroups> any;
    ordinary.fill(kNone);
    grounded.fill(kNone);
    any.fill(kNone);
    std::uint32_t last = 0;
    for (const SUnknownLook& look : looks) {
      if (look.blueprint == kNone) {
        continue;
      }
      const std::size_t group = Group(look);
      any[group] = std::min(any[group], look.blueprint);
      if (!look.flies) {
        grounded[group] = std::min(grounded[group], look.blueprint);
        if (look.ordinary) {
          ordinary[group] = std::min(ordinary[group], look.blueprint);
        }
      }
      last = std::max(last, look.blueprint + 1u);
    }
    mStandIns.assign(last, kNone);
    mFlies.assign(last, false);
    for (const SUnknownLook& look : looks) {
      if (look.blueprint != kNone) {
        const std::size_t group = Group(look);
        mStandIns[look.blueprint] = ordinary[group] != kNone ? ordinary[group]
          : grounded[group] != kNone                         ? grounded[group]
                                                             : any[group];
        mFlies[look.blueprint] = look.flies;
      }
    }
    mBuilt = true;
  }

  void CContactStandIns::Build(
    moho::RRuleGameRules& rules,
    const wire::SContentTables& tables
  )
  {
    std::vector<SUnknownLook> looks;
    for (const auto& [id, entry] : rules.GetUnitBlueprints()) {
      const auto* const blueprint = static_cast<const moho::RUnitBlueprint*>(entry);
      if (blueprint == nullptr) {
        continue;
      }
      SUnknownLook& look = looks.emplace_back();
      look.blueprint = tables.blueprints.Ordinal(blueprint->mBlueprintId.c_str());
      look.mobile = blueprint->IsMobile();
      look.icon = !blueprint->mStrategicIconName.empty();
      // As the world view's hover test (`CUIWorldViewEvents.cpp`).
      look.pickable = HasCategory(*blueprint, "SELECTABLE") || HasCategory(*blueprint, "FERRYBEACON") ||
        !HasCategory(*blueprint, "UNTARGETABLE");
      look.ordinary = !HasCategory(*blueprint, "COMMAND") && !HasCategory(*blueprint, "SUBCOMMANDER") &&
        !HasCategory(*blueprint, "EXPERIMENTAL") && HasCategory(*blueprint, "RECLAIMABLE") &&
        blueprint->mStrategicIconSortPriority >= static_cast<std::uint8_t>('A'); // no sign drawn over the others
      look.flies = blueprint->Air.CanFly != 0u;
    }
    Build(looks);
    mBlank = BlankUnitFields(tables);
  }

  bool ViewMayKnow(
    const wire::SEntityRecord& record,
    const std::uint32_t allies
  ) noexcept
  {
    if (!record.isUnit || (record.id >> 28u) != kFamilyReconBlip) {
      return true;
    }
    const std::uint32_t source = (record.id >> 20u) & 0xFFu;
    if (source < 32u && ((allies >> source) & 1u) != 0u) {
      return true;
    }
    return Mode(record) == moho::EUserEntityVisibilityMode::MapPlayableRect ||
      (static_cast<std::uint32_t>(record.unit.detail->reconFlags) & static_cast<std::uint32_t>(moho::RECON_LOSEver)) !=
      0u;
  }

  void HideUnknownContact(
    wire::SEntityRecord& record,
    const CContactStandIns& standIns
  )
  {
    wire::SEntityRecord shown;
    shown.id = record.id;
    shown.isUnit = record.isUnit;
    shown.blueprint = standIns.For(record.blueprint);
    shown.army = record.army;
    // Where it is and how it moves.
    shown.position = record.position;
    shown.farPosition = record.farPosition;
    shown.farValue = record.farValue;
    shown.jumped = record.jumped;
    shown.jumpStarts = record.jumpStarts;
    shown.jumpStart = record.jumpStart;
    shown.velocity = record.velocity;
    shown.verticalAcceleration = record.verticalAcceleration;
    shown.anchorBeat = record.anchorBeat;
    shown.followsGround = record.followsGround;
    // Which sign it has: its layer, being built, lost.
    shown.yawOnly = true;
    shown.flags = record.flags;
    shown.unit = standIns.Blank();
    shown.unit.unitFlags = record.unit.unitFlags & kUnitBusy; // the cursor doesn't find it
    wire::SUnitDetail detail = *shown.unit.detail;
    detail.reconFlags = record.unit.detail->reconFlags;
    if (standIns.Flies(record.blueprint) && (record.unit.unitFlags & kUnitBusy) != 0u) {
      // The game draws no sign of a busy aircraft, but goes by the blueprint: with the stand-in's, this bit hides it.
      detail.reconFlags = static_cast<decltype(detail.reconFlags)>(
        static_cast<std::uint32_t>(detail.reconFlags) | static_cast<std::uint32_t>(moho::RECON_KnownFake)
      );
    }
    detail.stunTicks = record.unit.detail->stunTicks != 0 ? 1 : 0; // drawn on the sign
    detail.attributes.flags = {1u, 1u, 0u, 0u};                    // as most units: can be reclaimed and captured
    (void)shown.unit.detail.Assign(detail);
    record = std::move(shown);
  }
} // namespace scfa::remote
