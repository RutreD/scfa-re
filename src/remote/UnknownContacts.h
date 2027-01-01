// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstdint>
#include <span>
#include <vector>

#include "remote/wire/EntityFrame.h"
#include "remote/wire/OrdinalTable.h"

namespace moho
{
  class RRuleGameRules;
}

// Added in our engine implementation, server mode: what a view's client gets of a contact its army has on radar or
// sonar and has never seen. The game shows such a contact as a grey sign for a building or for a land, naval or air
// unit, and its rollover says "unknown". The sim's blip knows more: the unit's blueprint, whether it is a jammer's
// decoy, the unit's vision range, its strategic underlay, whether it can be captured (a commander can't), which way it
// faces. None of that goes to the client: its record has what the screen shows, and the rest is a blank unit's.
//
// A client makes its unit from the blueprint in the record that creates it, so an unknown contact goes out with a
// stand-in: one fixed blueprint for all units that look and behave the same while unknown. Once its army has seen the
// unit, the record leaves the client's frame and comes back under a new view id with the unit's own blueprint
// (`CViewIdMap::NoteContact`).

namespace scfa::remote
{
  /**
   * What a client's screen tells of a unit it doesn't know, by blueprint.
   */
  struct SUnknownLook
  {
    std::uint32_t blueprint = wire::COrdinalTable::kNone; // ordinal into SContentTables::blueprints
    bool mobile = false;                                  // the sign of a unit, not of a building
    bool icon = false;                                    // it has a strategic icon: else no sign is drawn
    bool pickable = false;                                // the cursor finds it
    bool ordinary = false; // no commander, experimental or the like: better as a stand-in
    bool flies = false;    // its sign goes while it is busy; no stand-in, whose sign would go with a ground unit's
  };

  /**
   * Per unit blueprint, the one sent in its place while a contact is unknown.
   */
  class CContactStandIns
  {
  public:
    /**
     * Each group of blueprints that look the same gets its first ordinary one by ordinal (else its first).
     */
    void Build(std::span<const SUnknownLook> looks);
    void Build(moho::RRuleGameRules& rules, const wire::SContentTables& tables);

    /**
     * The unit part of every unknown contact's record, but for what the screen shows.
     */
    [[nodiscard]] const wire::SUnitFields& Blank() const noexcept
    {
      return mBlank;
    }
    [[nodiscard]] bool Built() const noexcept
    {
      return mBuilt;
    }

    /**
     * `kNone` for a blueprint the rules don't have as a unit's: the client then shows nothing.
     */
    [[nodiscard]] std::uint32_t For(
      const std::uint32_t blueprint
    ) const noexcept
    {
      return blueprint < mStandIns.size() ? mStandIns[blueprint] : wire::COrdinalTable::kNone;
    }
    [[nodiscard]] bool Flies(
      const std::uint32_t blueprint
    ) const noexcept
    {
      return blueprint < mFlies.size() && mFlies[blueprint];
    }

  private:
    std::vector<std::uint32_t> mStandIns; // by ordinal
    std::vector<bool> mFlies;             // by ordinal
    wire::SUnitFields mBlank;
    bool mBuilt = false;
  };

  /**
   * Whether the view may know what a unit's `record` (the sim's ids) is of: no contact's, one of an army of `allies` (a
   * bit per army), or one the game shows: one its army has seen, or that a script shows to everyone.
   */
  [[nodiscard]] bool ViewMayKnow(const wire::SEntityRecord& record, std::uint32_t allies) noexcept;

  /**
   * Leaves in an unknown contact's record what the game shows of it, with its stand-in's blueprint. It takes over what
   * may go field by field: a field added to the record later stays out until it is added here.
   */
  void HideUnknownContact(wire::SEntityRecord& record, const CContactStandIns& standIns);
} // namespace scfa::remote
