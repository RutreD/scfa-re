// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "CarryMatch.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string_view>
#include <utility>
#include <vector>

#include "lua/LuaObject.h"
#include "lua/LuaTableIterator.h"
#include "moho/lua/CScrLuaObjectFactory.h"
#include "moho/lua/SCR_String.h"
#include "platform/NanSign.h"

// Added in our engine implementation: see CarryMatch.h.

namespace moho
{
  namespace
  {
    constexpr int kMaxDepth = 24;

    void AppendQuoted(
      std::string& out,
      const char* const text
    )
    {
      out += '\'';
      for (const char* at = text; *at != 0; ++at) {
        const auto byte = static_cast<unsigned char>(*at);
        if (byte == '\\' || byte == '\'') {
          out += '\\';
          out += static_cast<char>(byte);
        } else if (byte == '\n') {
          out += "\\n";
        } else if (byte == '\r') {
          out += "\\r";
        } else if (byte < 0x20u) {
          char escape[8];
          std::snprintf(escape, sizeof(escape), "\\%03u", static_cast<unsigned>(byte));
          out += escape;
        } else {
          out += static_cast<char>(byte);
        }
      }
      out += '\'';
    }

    void AppendNumber(
      std::string& out,
      const double value
    )
    {
      char text[40];
      if (value == std::floor(value) && platform::Abs(value) < 1.0e15) {
        std::snprintf(text, sizeof(text), "%.0f", value);
      } else {
        // Nine digits bring a 32-bit number back as it was.
        std::snprintf(text, sizeof(text), "%.9g", value);
      }
      out += text;
    }

    void AppendValue(std::string& out, const LuaPlus::LuaObject& value, int depth);

    void AppendTable(
      std::string& out,
      const LuaPlus::LuaObject& table,
      const int depth
    )
    {
      struct SEntry
      {
        bool numeric = false;
        double number = 0.0;
        std::string text;
        LuaPlus::LuaObject value;
      };
      std::vector<SEntry> entries;
      LuaPlus::LuaObject copy = table;
      for (LuaPlus::LuaTableIterator it(&copy, 1); !it.m_isDone; it.Next()) {
        const LuaPlus::LuaObject key = it.GetKey();
        SEntry entry;
        if (key.IsNumber()) {
          entry.numeric = true;
          entry.number = key.GetNumber();
        } else if (key.IsString()) {
          entry.text = key.GetString();
        } else {
          continue;
        }
        entry.value = it.GetValue();
        if (!entry.value.IsNumber() && !entry.value.IsString() && !entry.value.IsBoolean() && !entry.value.IsTable()) {
          continue;
        }
        entries.push_back(std::move(entry));
      }
      std::ranges::sort(entries, [](const SEntry& a, const SEntry& b) {
        if (a.numeric != b.numeric) {
          return a.numeric;
        }
        return a.numeric ? a.number < b.number : a.text < b.text;
      });
      out += "{";
      for (const SEntry& entry : entries) {
        out += "[";
        if (entry.numeric) {
          AppendNumber(out, entry.number);
        } else {
          AppendQuoted(out, entry.text.c_str());
        }
        out += "]=";
        AppendValue(out, entry.value, depth + 1);
        out += ",";
      }
      out += "}";
    }

    void AppendValue(
      std::string& out,
      const LuaPlus::LuaObject& value,
      const int depth
    )
    {
      if (value.IsBoolean()) {
        out += value.GetBoolean() ? "true" : "false";
      } else if (value.IsNumber()) {
        AppendNumber(out, value.GetNumber());
      } else if (value.IsString()) {
        AppendQuoted(out, value.GetString());
      } else if (value.IsTable() && depth < kMaxDepth) {
        AppendTable(out, value, depth);
      } else {
        out += "nil";
      }
    }
  } // namespace

  std::string LuaSourceText(
    const LuaPlus::LuaObject& value
  )
  {
    std::string out;
    AppendValue(out, value, 0);
    return out;
  }

  std::string CarryMatchText(
    const LuaPlus::LuaObject& config,
    const std::int32_t seed,
    const SCarryPlan& plan
  )
  {
    std::string out =
      "-- The match of a lobby game with carried players, written by the game for its simulating program.\n";
    out += "MatchSeed = " + std::to_string(seed) + "\n";
    out += "MatchConfig = " + LuaSourceText(config) + "\n";
    out += "MatchCarried = {";
    for (const SCarryAssignment& entry : plan.carried) {
      out += "[" + std::to_string(entry.uid) + "]=" + std::to_string(entry.hostUid) + ",";
    }
    out += "}\n";
    out += "MatchTokens = {";
    for (const auto& [uid, token] : plan.tokens) {
      out += "['" + std::to_string(uid) + "']=";
      AppendQuoted(out, token.c_str());
      out += ",";
    }
    out += "}\n";
    return out;
  }

  LuaPlus::LuaObject WithLonePlayersId(
    const LuaPlus::LuaObject& config,
    SCarryPlan& plan
  )
  {
    constexpr std::int32_t kId = 1;
    for (SCarryPlanHost& host : plan.simulating) {
      host.uid = host.uid == 0 ? kId : host.uid;
    }
    if (auto token = plan.tokens.extract(0); !token.empty()) {
      token.key() = kId;
      plan.tokens.insert(std::move(token));
    }
    LuaPlus::LuaObject copy;
    SCR_FromString(&copy, SCR_ToString(config), config.m_state);
    LuaPlus::LuaObject players = copy.IsTable() ? copy["PlayerOptions"] : LuaPlus::LuaObject{};
    if (players.IsTable()) {
      for (LuaPlus::LuaTableIterator it(&players, 1); !it.m_isDone; it.Next()) {
        LuaPlus::LuaObject options = it.GetValue();
        if (options.IsTable()) {
          const LuaPlus::LuaObject owner = options["OwnerID"]; // computer players have their host's
          if (
            (owner.IsString() && std::string_view(owner.GetString()) == "0") ||
            (owner.IsNumber() && owner.GetNumber() == 0)
          ) {
            options.SetString("OwnerID", std::to_string(kId).c_str());
          }
        }
      }
    }
    return copy;
  }
} // namespace moho
