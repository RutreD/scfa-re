// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <array>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "remote/client/GridSnapshots.h"
#include "remote/wire/ArmyLane.h"

// Added in our engine implementation (neural bot), server mode: the part of headless's `--bot-obs` that comes from the
// player's team and the Lua `Sync` table (BotObservation.h has the rest). A sample line's fields, each left out when
// it has nothing to say:
//
// - "props": {"add":[[id, x, z, mass, 1 when under water]..], "gone":[id..]}: the wrecks and rocks, as changes. The
//   game sends every one to every player, and draws them through the fog; here only those on the map at the start are
//   known from the first line. A later one, a new mass, and that one is gone are written once the team sees the place.
// - "vision", "water", "radar", "sonar", "omni": what the team's sight (above and under water) and its radar, sonar and
//   omni sensors cover, each when it changed: kPictureCells rows from the map's top, each kPictureCells bits from the
//   left, four to a hex digit (the leftmost the highest). A bit says that some of the cell is covered. "size", once:
//   the map's width and height.
// - "fog": false, once, in a game without fog of war: its player saw the whole map, and there is no "vision".
// - "team": the player's army and its allies, when that changed.
// - "allies": {army: economy as in "eco"}, which the score panel shows for allies only.
// - "out": the armies out of the game.
// - "nuke": [[army, x, z] | [army]..] launched since the last line. Everyone hears of a launch; the target is given
//   for the team's own.
// - "pings": [[army, type, x, z]..] of allies since the last line. The text a player gave a marker is left out.

namespace LuaPlus
{
  class LuaObject;
  class LuaState;
} // namespace LuaPlus

namespace moho
{
  struct SSyncData;
}

namespace scfa::headless
{
  struct SBotPlace
  {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;

    [[nodiscard]] bool operator==(const SBotPlace&) const noexcept = default;
  };

  class CBotTeamView
  {
  public:
    static constexpr std::uint32_t kPictureCells = 64;

    /**
     * `every`: the beats between two samples, the only ones whose sight is copied.
     */
    CBotTeamView(int army, int every);
    ~CBotTeamView();

    CBotTeamView(const CBotTeamView&) = delete;
    CBotTeamView& operator=(const CBotTeamView&) = delete;

    /**
     * Copies the team's sight on the sim's thread from now on (the sim's one sync observer).
     */
    void Install();
    void Uninstall();

    /**
     * One published beat, on the thread that takes packets off the driver.
     */
    void OnPacket(const moho::SSyncData& packet);
    /**
     * Adds `,"props":..` and the other fields for the beat of the last packet, which must be a sample's.
     */
    void AppendSample(int beat, std::string& line);
    /**
     * The same with that beat's grids given; null: there are none.
     */
    void AppendSample(int beat, const std::vector<remote::wire::SGridSlot>* sight, std::string& line);

    /**
     * Where the prop with this id stands or last stood; null for anything else.
     */
    [[nodiscard]] const SBotPlace* PropPlace(std::uint32_t id) const noexcept;

    [[nodiscard]] std::string Summary() const;

  private:
    struct SProp
    {
      SBotPlace place;
      float mass = 0.0f;
      bool underwater = false;
      bool fromStart = false;
    };

    /**
     * The grid's columns or rows that one of the picture's covers, `to` not included.
     */
    struct SCellRange
    {
      std::uint32_t from = 0;
      std::uint32_t to = 0;
    };

    void TakeArmies(const moho::SSyncData& packet);
    void TakeSync(const moho::SSyncData& packet);
    void TakeProps(const LuaPlus::LuaObject& reclaim, int beat);
    void TakeAlerts(const LuaPlus::LuaObject& sync);
    [[nodiscard]] bool OnTeam(int army) const noexcept;
    [[nodiscard]] bool Sees(const SProp& prop) const;
    [[nodiscard]] bool CoversAny(std::uint8_t kind, SCellRange columns, SCellRange rows) const noexcept;
    [[nodiscard]] static SCellRange CellsOf(std::uint32_t part, std::uint32_t cells) noexcept;
    void AppendProps(std::string& line);
    void AppendTeam(std::string& line);
    void AppendPictures(std::string& line);

    int mArmy;
    remote::client::CGridSnapshots mGrids;
    std::vector<remote::wire::SGridSlot> mSight;  // of the beat being written
    std::unique_ptr<LuaPlus::LuaState> mLuaState; // the table's own, apart from the decoder's

    std::map<std::uint32_t, SProp> mProps;                // all there are
    std::map<std::uint32_t, SProp> mKnown;                // as the team last saw them, which the file says
    std::unordered_map<std::uint32_t, SBotPlace> mPlaces; // of every prop, trees too, by the engine
    std::unordered_set<std::uint32_t> mUnderwater;        // props the engine holds on the sea bed
    std::vector<bool> mTeam;                              // by army: itself and its allies
    std::map<int, std::string> mAllies;                   // by army: its last economy, as JSON
    std::string mOut;
    bool mStartWritten = false; // the props of the start are in the file
    std::string mTeamWritten;
    std::array<std::string, remote::client::CGridSnapshots::kAllKinds> mPictures; // by grid kind, as last written
    bool mFogWritten = false;
    bool mSizeWritten = false;
    std::string mNukes;
    std::string mPings;

    std::uint64_t mPropsAll = 0;
    std::uint64_t mPropsKnown = 0;
    std::uint64_t mPropsGone = 0;
    std::uint64_t mSamplesWithoutSight = 0; // samples whose beat the sim's thread left no copy of
  };
} // namespace scfa::headless
