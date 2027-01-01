// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "headless/SimProbeReplay.h"

#include <algorithm>
#include <cstdint>
#include <cstring>

namespace
{
  /**
   * What the map script does with the steps: ticks between spawning and measuring, measured ticks per step, forced
   * collections per step, and how many units a tick creates.
   */
  constexpr int kSettle = 30;
  constexpr int kMeasure = 80;
  constexpr int kForced = 2;
  constexpr int kChunk = 500;
  constexpr const char* kStock = "/maps/scmp_028/scmp_028";

  /**
   * The engine's Lua serialization of a replay header value (VCR reads it back).
   */
  class LuaBytes
  {
  public:
    std::string out;

    void Number(
      const double value
    )
    {
      out.push_back('\0');
      const float f = static_cast<float>(value);
      char bytes[4];
      std::memcpy(bytes, &f, 4);
      out.append(bytes, 4);
    }
    void String(
      const std::string_view value
    )
    {
      out.push_back('\x01');
      out.append(value);
      out.push_back('\0');
    }
    void Bool(
      const bool value
    )
    {
      out.push_back('\x03');
      out.push_back(value ? '\x01' : '\x00');
    }
    void Open()
    {
      out.push_back('\x04');
    }
    void Close()
    {
      out.push_back('\x05');
    }
    void Key(
      const std::string_view key,
      const std::string_view value
    )
    {
      String(key);
      String(value);
    }
    void Key(
      const std::string_view key,
      const double value
    )
    {
      String(key);
      Number(value);
    }
    void KeyBool(
      const std::string_view key,
      const bool value
    )
    {
      String(key);
      Bool(value);
    }
  };

  void PutInt(
    std::string& out,
    const std::int32_t value
  )
  {
    char bytes[4];
    std::memcpy(bytes, &value, 4);
    out.append(bytes, 4);
  }

  void PutSized(
    std::string& out,
    const LuaBytes& value
  )
  {
    PutInt(out, static_cast<std::int32_t>(value.out.size()));
    out += value.out;
  }
} // namespace

namespace scfa::headless
{
  int PROBE_ReplayBeats()
  {
    int ticks = 5 + kMeasure + 2;
    int placed = 0;
    for (const int target : kSimProbeSteps) {
      const int add = std::max(0, target - placed);
      placed = std::max(placed, target);
      ticks += add / kChunk + 2 + kSettle + kMeasure + 2;
    }
    return ticks + 40;
  }

  std::string PROBE_Replay(
    const std::string_view root
  )
  {
    std::string steps;
    for (const int s : kSimProbeSteps) {
      steps += (steps.empty() ? "" : ",") + std::to_string(s);
    }
    const std::string folder(root);
    const std::string stock = kStock;
    LuaBytes info;
    info.Open();
    info.Key("name", "scfa sim-speed probe");
    info.Key("description", "Sim-speed probe workload: units added in steps, ordered by the map script.");
    info.Key("type", "skirmish");
    info.KeyBool("starts", true);
    info.Key("preview", "");
    info.String("size");
    info.Open();
    info.Number(1);
    info.Number(2048);
    info.Number(2);
    info.Number(2048);
    info.Close();
    info.Key("map", stock + ".scmap");
    info.Key("save", stock + "_save.lua");
    info.Key("script", folder + "/scfa_probe_script.lua");
    info.Key("norushradius", 0.0);
    info.String("Configurations");
    info.Open();
    info.String("standard");
    info.Open();
    info.String("teams");
    info.Open();
    info.Number(1);
    info.Open();
    info.Key("name", "FFA");
    info.String("armies");
    info.Open();
    info.Number(1);
    info.String("ARMY_1");
    info.Number(2);
    info.String("ARMY_2");
    info.Close();
    info.Close();
    info.Close();
    info.String("customprops");
    info.Open();
    info.Close();
    info.Close();
    info.Close();
    info.String("Options");
    info.Open();
    info.Key("ScenarioFile", folder + "/scfa_probe_scenario.lua");
    info.Key("Victory", "sandbox");
    info.Key("UnitCap", "1000");
    info.Key("Share", "FullShare");
    info.Key("GameSpeed", "normal");
    info.Key("FogOfWar", "explored");
    info.Key("CheatsEnabled", "false");
    info.Key("CivilianAlliance", "enemy");
    info.Key("Timeouts", "3");
    info.Key("NoRushOption", "Off");
    info.Key("PrebuiltUnits", "Off");
    info.Key("RevealCivilians", "Yes");
    info.Key("TeamSpawn", "fixed");
    info.Key("TeamLock", "locked");
    info.Key("Score", "no");
    info.Key("Unranked", "Yes");
    info.Key("ProbeSteps", steps);
    info.Key("ProbeSettle", std::to_string(kSettle));
    info.Key("ProbeMeasure", std::to_string(kMeasure));
    info.Key("ProbeForced", std::to_string(kForced));
    info.Key("ProbeMix", "60,15,25");
    info.Key("ProbeChunk", std::to_string(kChunk));
    info.Close();
    info.Close();

    std::string out = "Supreme Commander v1.50.3841";
    out.push_back('\0');
    out += "\r\n";
    out.push_back('\0');
    out += "Replay v1.9\r\n" + stock + ".scmap";
    out.push_back('\0');
    out += "\r\n\x1a";
    out.push_back('\0');
    LuaBytes mods;
    mods.Open();
    mods.Close();
    PutSized(out, mods);
    PutSized(out, info);
    out.push_back('\x01'); // one command source: its name and timeouts
    out += "Probe";
    out.push_back('\0');
    PutInt(out, 3);
    out.push_back('\0');   // cheats off
    out.push_back('\x02'); // two armies
    for (int index = 1; index <= 2; ++index) {
      LuaBytes army;
      army.Open();
      army.Key("ArmyName", "ARMY_" + std::to_string(index));
      army.Key("PlayerName", "Probe" + std::to_string(index));
      army.KeyBool("Human", true);
      army.KeyBool("Civilian", false);
      army.Key("OwnerID", "1");
      army.Key("Faction", static_cast<double>(index));
      army.Key("Team", static_cast<double>(index + 1));
      army.Key("StartSpot", static_cast<double>(index));
      army.Key("PlayerColor", static_cast<double>(index));
      army.Key("ArmyColor", static_cast<double>(index));
      army.Key("MEAN", 1500.0);
      army.Key("DEV", 500.0);
      army.Key("PL", 0.0);
      army.Key("NG", 0.0);
      army.Key("DIV", "");
      army.Key("SUBDIV", "");
      army.Key("PlayerClan", "");
      army.Close();
      PutSized(out, army);
      out.push_back('\0'); // owned by command source 0
      out.push_back('\xff');
    }
    PutInt(out, 779); // the sim's seed
    auto message = [&out](const char kind, const std::string& payload) {
      out.push_back(kind);
      const auto size = static_cast<std::uint16_t>(3 + payload.size());
      out.push_back(static_cast<char>(size & 0xff));
      out.push_back(static_cast<char>(size >> 8));
      out += payload;
    };
    message('\x01', std::string(1, '\0')); // CMDST_SetCommandSource 0
    std::string advance;
    PutInt(advance, 1);
    for (int beat = PROBE_ReplayBeats(); beat > 0; --beat) {
      message('\x00', advance); // CMDST_Advance 1
    }
    return out;
  }
} // namespace scfa::headless
