// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "headless/BotObsText.h"

#include <cmath>
#include <cstdio>

#include "moho/sim/CSimArmyEconomyInfo.h"

// Added in our engine implementation: see BotObsText.h.

namespace scfa::headless
{
  void AppendEscaped(
    std::string& out,
    const char* const text
  )
  {
    out += '"';
    for (const char* at = text != nullptr ? text : ""; *at != '\0'; ++at) {
      const auto c = static_cast<unsigned char>(*at);
      if (c == '"' || c == '\\') {
        out += '\\';
        out += static_cast<char>(c);
      } else if (c < 0x20u) {
        char escaped[8];
        std::snprintf(escaped, sizeof(escaped), "\\u%04x", static_cast<unsigned>(c));
        out += escaped;
      } else {
        out += static_cast<char>(c);
      }
    }
    out += '"';
  }

  void AppendFloat(
    std::string& out,
    const float value,
    const int decimals
  )
  {
    char text[64];
    std::snprintf(text, sizeof(text), "%.*f", decimals, std::isfinite(value) ? static_cast<double>(value) : 0.0);
    out += text;
  }

  void AppendPair(
    std::string& out,
    const float mass,
    const float energy
  )
  {
    out += '[';
    AppendFloat(out, mass);
    out += ',';
    AppendFloat(out, energy);
    out += ']';
  }

  void AppendEconomy(
    std::string& out,
    const moho::SEconTotals& economy
  )
  {
    out += "{\"stored\":";
    AppendPair(out, economy.mStored.MASS, economy.mStored.ENERGY);
    out += ",\"income\":";
    AppendPair(out, economy.mIncome.MASS, economy.mIncome.ENERGY);
    out += ",\"requested\":";
    AppendPair(out, economy.mLastUseRequested.MASS, economy.mLastUseRequested.ENERGY);
    out += ",\"spent\":";
    AppendPair(out, economy.mLastUseActual.MASS, economy.mLastUseActual.ENERGY);
    out += ",\"max\":";
    AppendPair(out, static_cast<float>(economy.mMaxStorage.MASS), static_cast<float>(economy.mMaxStorage.ENERGY));
    out += ",\"reclaimed\":";
    AppendPair(out, economy.mReclaimed.MASS, economy.mReclaimed.ENERGY);
    out += '}';
  }
} // namespace scfa::headless
