// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <string>

// Added in our engine implementation (neural bot): the JSON text of headless's `--bot-obs` file, shared by its writers
// (BotObservation.cpp, BotTeamView.cpp).

namespace moho
{
  struct SEconTotals;
}

namespace scfa::headless
{
  void AppendEscaped(std::string& out, const char* text);
  /**
   * One decimal unless told: a tenth of a map cell, or of a unit of mass. A value that is no number, as a script can
   * leave a unit's production, is 0, as JSON has no form for it.
   */
  void AppendFloat(std::string& out, float value, int decimals = 1);
  void AppendPair(std::string& out, float mass, float energy);
  /**
   * An army's economy as an object of [mass, energy] pairs; the rates are per tick.
   */
  void AppendEconomy(std::string& out, const moho::SEconTotals& economy);
} // namespace scfa::headless
