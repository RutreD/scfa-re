// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// What headless's --bot-obs tells of a team (headless/BotTeamView.h): what its own armies share and its sight shows,
// and nothing of the enemy's.

#include <cstdint>
#include <limits>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "headless/BotObsText.h"
#include "headless/BotTeamView.h"
#include "lua/LuaObject.h"
#include "moho/lua/CScrLuaObjectFactory.h"
#include "moho/sim/SSTIArmyVariableData.h"
#include "moho/sim/SimDriver.h"
#include "remote/client/GridSnapshots.h"
#include "scfa/core/streams/MemBufferStream.h"

namespace
{
  using scfa::headless::CBotTeamView;
  using scfa::remote::client::CGridSnapshots;
  using scfa::remote::wire::SGridSlot;

  constexpr std::int32_t kOwn = 0;
  constexpr std::uint8_t kAlly = 2;
  constexpr std::uint32_t kMapSize = 256;

  constexpr std::uint32_t kWreck = 0x20000001u;
  constexpr std::uint32_t kSunken = 0x20000002u;

  /**
   * Army 0 of three, whose ally is army 2, as the recorder meets it beat by beat.
   */
  class BotTeamView : public testing::Test
  {
  protected:
    /**
     * One beat with that Lua `Sync` table, and its sample.
     */
    std::string Sample(
      const int beat,
      const std::string& sync,
      const std::vector<SGridSlot>& sight,
      const std::vector<std::uint32_t>& underwater = {}
    )
    {
      moho::SSyncData packet;
      packet.mCurBeat = beat;
      packet.mArmyUpdates.resize(3u);
      (void)packet.mArmyUpdates[kOwn].mAllies.Add(kAlly);
      for (std::size_t army = 0; army < 3u; ++army) {
        packet.mArmyUpdates[army].mEconomyTotals.mStored.MASS = 100.0f * static_cast<float>(army + 1u);
      }
      for (const std::uint32_t id : underwater) {
        moho::SSTIEntityVariableData data;
        data.mLayerMask = static_cast<moho::ELayer>(moho::kUserEntityUnderwaterLayerMaskBits);
        packet.mEntityUpdates.push_back({static_cast<moho::EntId>(id), data});
      }
      EXPECT_TRUE(moho::SCR_LuaDoString(("Sync = " + sync).c_str(), &mLua));
      LuaPlus::LuaObject table = mLua.GetGlobal("Sync");
      auto* const stream = new scfa::MemBufferStream(1024u);
      EXPECT_TRUE(table.ToByteStream(*stream));
      packet.mStream = stream; // the packet deletes it
      mView.OnPacket(packet);

      std::string line;
      mView.AppendSample(beat, &sight, line);
      return line;
    }

    /**
     * A grid that covers the cell of (x, z) only; none when x is negative.
     */
    static SGridSlot Grid(
      const std::uint8_t kind,
      const int x,
      const int z,
      const int army = kOwn
    )
    {
      SGridSlot slot;
      slot.army = static_cast<std::uint8_t>(army);
      slot.kind = kind;
      slot.gridSize = kind == 0u ? 2u : 4u;
      slot.bits.width = slot.bits.height = kMapSize / slot.gridSize;
      slot.bits.cells.resize(static_cast<std::size_t>(slot.bits.width) * slot.bits.height);
      if (x >= 0) {
        slot.bits.cells[static_cast<std::size_t>(z / slot.gridSize) * slot.bits.width + x / slot.gridSize] = 1u;
      }
      return slot;
    }

    static std::string Reclaim(
      const std::uint32_t id,
      const char* const value
    )
    {
      return "{Reclaim = {['" + std::to_string(id) + "'] = " + value + "}}";
    }

    LuaPlus::LuaState mLua{LuaPlus::LuaState::LIB_BASE};
    CBotTeamView mView{kOwn, 10};
  };

  [[nodiscard]] bool Has(
    const std::string& line,
    const std::string& text
  )
  {
    return line.find(text) != std::string::npos;
  }
} // namespace

TEST_F(
  BotTeamView,
  OnlyTheTeamsEconomyTargetsAndPingsAreTold
)
{
  const std::string line = Sample(
    10,
    "{NukeLaunchData = {{army = 0, location = {11, 0, 12}}, {army = 1, location = {21, 0, 22}}, "
    "{army = 2, location = {31, 0, 32}}}, "
    "Ping = {{Owner = 0, Type = 'move', Location = {1, 0, 1}}, {Owner = 1, Type = 'alert', Location = {2, 0, 2}}, "
    "{Owner = 2, Type = 'attack', Location = {3, 0, 4}}, {Owner = 2, Action = 'delete', Location = {5, 0, 6}}}}",
    {Grid(0u, -1, 0)}
  );
  EXPECT_TRUE(Has(line, "\"team\":[0,2]")) << line;
  EXPECT_TRUE(Has(line, "\"nuke\":[[0,11.0,12.0],[1],[2,31.0,32.0]]")) << line;
  EXPECT_TRUE(Has(line, "\"pings\":[[2,\"attack\",3.0,4.0]]")) << line;
  EXPECT_TRUE(Has(line, "\"allies\":{\"2\":{\"stored\":[300.0,")) << line;
  EXPECT_FALSE(Has(line, "200.0")) << "the enemy's economy: " << line;

  // Told once: neither the launches and pings nor the team come again.
  const std::string next = Sample(20, "{}", {Grid(0u, -1, 0)});
  EXPECT_FALSE(Has(next, "\"nuke\"") || Has(next, "\"pings\"") || Has(next, "\"team\"")) << next;
}

TEST_F(
  BotTeamView,
  AWreckIsToldOnceTheTeamSeesItsPlace
)
{
  (void)Sample(10, "{}", {Grid(0u, -1, 0)}); // the start is over
  const std::string made = Reclaim(kWreck, "{mass = 50, position = {100, 0, 40}}");
  EXPECT_FALSE(Has(Sample(20, made, {Grid(0u, 0, 0)}), "\"props\""));
  const std::string seen = Sample(30, "{}", {Grid(0u, -1, 0), Grid(0u, 100, 40, kAlly)}); // an ally's sight counts
  EXPECT_TRUE(Has(seen, "\"props\":{\"add\":[[" + std::to_string(kWreck) + ",100.0,40.0,50.0]]}")) << seen;

  EXPECT_FALSE(Has(Sample(40, Reclaim(kWreck, "false"), {Grid(0u, -1, 0)}), "\"props\""));
  const std::string gone = Sample(50, "{}", {Grid(0u, 100, 40)});
  EXPECT_TRUE(Has(gone, "\"props\":{\"gone\":[" + std::to_string(kWreck) + "]}")) << gone;
}

TEST_F(
  BotTeamView,
  AWreckOfTheStartIsKnownUnseen
)
{
  const std::string line = Sample(10, Reclaim(kWreck, "{mass = 50, position = {100, 0, 40}}"), {Grid(0u, -1, 0)});
  EXPECT_TRUE(Has(line, "\"props\":{\"add\"")) << line;
}

TEST_F(
  BotTeamView,
  ASunkenWreckNeedsTheSightUnderWater
)
{
  (void)Sample(10, "{}", {Grid(0u, -1, 0)});
  const std::string made = Reclaim(kSunken, "{mass = 50, position = {100, 0, 40}}");
  EXPECT_FALSE(Has(Sample(20, made, {Grid(0u, 100, 40), Grid(1u, -1, 0)}, {kSunken}), "\"props\""));
  // A water cell is twice as wide as a vision cell: the place a vision cell's number gives there doesn't count.
  EXPECT_FALSE(Has(Sample(30, "{}", {Grid(0u, -1, 0), Grid(1u, 200, 80)}), "\"props\""));
  const std::string seen = Sample(40, "{}", {Grid(0u, -1, 0), Grid(1u, 100, 40)});
  EXPECT_TRUE(Has(seen, "[" + std::to_string(kSunken) + ",100.0,40.0,50.0,1]")) << seen;
}

TEST_F(
  BotTeamView,
  EachGridIsWrittenWhenItChanges
)
{
  std::vector<SGridSlot> sight{
    Grid(0u, 0, 0),
    Grid(1u, -1, 0),
    Grid(CGridSnapshots::kRadar, 4, 0),
    Grid(CGridSnapshots::kSonar, -1, 0),
    Grid(CGridSnapshots::kOmni, 252, 252)
  };
  const std::string first = Sample(10, "{}", sight);
  EXPECT_TRUE(Has(first, "\"size\":[256,256]")) << first;
  EXPECT_TRUE(Has(first, "\"vision\":\"8000")) << first;
  EXPECT_TRUE(Has(first, "\"water\":\"0000")) << first;
  EXPECT_TRUE(Has(first, "\"radar\":\"4000")) << first;
  EXPECT_TRUE(Has(first, "0001\"")) << first;
  EXPECT_FALSE(Has(first, "\"fog\"")) << first;

  sight[2] = Grid(CGridSnapshots::kRadar, 0, 0);
  const std::string second = Sample(20, "{}", sight);
  EXPECT_TRUE(Has(second, "\"radar\":\"8000")) << second;
  EXPECT_FALSE(Has(second, "\"vision\"") || Has(second, "\"omni\"") || Has(second, "\"size\"")) << second;
}

TEST_F(
  BotTeamView,
  AGameWithoutFogSaysSo
)
{
  const std::string line = Sample(10, "{}", {Grid(CGridSnapshots::kRadar, -1, 0)}); // the sim then has no vision grid
  EXPECT_TRUE(Has(line, "\"fog\":false")) << line;
  EXPECT_FALSE(Has(line, "\"vision\"")) << line;
}

TEST(
  BotObsText,
  AValueThatIsNoNumberIsZero
)
{
  std::string text;
  scfa::headless::AppendPair(text, -std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity());
  EXPECT_EQ(text, "[0.0,0.0]");
  text.clear();
  scfa::headless::AppendFloat(text, 0.13f, 2);
  scfa::headless::AppendFloat(text, -2.5f);
  EXPECT_EQ(text, "0.13-2.5");
}
