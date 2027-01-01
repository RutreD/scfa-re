// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "remote/wire/ArmyLane.h"

// Added in our engine implementation, server mode (plan WP5.13): an army's variable data as the
// army lane carries it (remote/wire/ArmyLane.h) and back. The path preview's cells and footprint
// pointer are not carried; `FromWire` leaves them empty.

namespace moho
{
  class RRuleGameRules;
  struct SSTIArmyVariableData;
} // namespace moho

namespace scfa::remote
{
  [[nodiscard]] wire::SArmyRecord ArmyToWire(const moho::SSTIArmyVariableData& army);

  /**
   * Writes `record` into `army`; categories resolve through `rules` (the client's).
   */
  void ArmyFromWire(const wire::SArmyRecord& record, moho::SSTIArmyVariableData& army, moho::RRuleGameRules* rules);
} // namespace scfa::remote
