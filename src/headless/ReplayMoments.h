// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <map>
#include <set>
#include <string>
#include <utility>

// Added in our engine implementation (the replay viewer's hidden process, `--keyframe-prepare`): the replay's key
// moments, written as the hidden process plays ahead of the viewer, for the timeline (replay_events.lua). It reads only
// what each beat hands out (the unit records and the Lua `Sync`, decoded into headless's own Lua state), so the sim and
// the keyframes it saves are not touched. One line per record, a file other processes read while it grows:
//
//   # scfa replay moments 1
//   S <tick> <army> <cdrLost> <cdrKills> <expBuilt> <expLost> <massBuilt> <massLost>
//       an army's score, about every 2 s
//   U <tick> <army> <kind> <blueprint>
//       a unit finished building: t2 / t3 the army's first factory of that tech level, x an experimental, g an
//       experimental structure (a game ender). Units that come whole (given, captured, made by a script) are not
//       counted.
//   N <tick> <army> <x> <z>
//       a nuclear launch and its target ('-' when not known)
//   P <tick>
//       played this far
//   E <tick>
//       the replay's end: nothing follows
//
// Armies count from 1, as the score's do. A line is complete once its newline is written.

namespace LuaPlus
{
  class LuaState;
} // namespace LuaPlus

namespace moho
{
  struct SSyncData;
} // namespace moho

namespace scfa::headless
{
  class CReplayMoments
  {
  public:
    CReplayMoments() = default;
    ~CReplayMoments();
    CReplayMoments(const CReplayMoments&) = delete;
    CReplayMoments& operator=(const CReplayMoments&) = delete;

    /**
     * Starts the file at `path`, replacing one there. False when it can't be written.
     */
    [[nodiscard]] bool Open(const std::filesystem::path& path);

    /**
     * Main thread, for each beat's packet: its finished units, and its score and nuclear launches when it has them.
     */
    void OnPacket(moho::SSyncData& packet, LuaPlus::LuaState* state);

    /**
     * The last line, at the replay's end.
     */
    void Finish();

  private:
    enum class EKind : std::uint8_t
    {
      Tech2,
      Tech3,
      Experimental,
      GameEnder,
    };

    struct STracked
    {
      int army = 0;
      EKind kind = EKind::Experimental;
      std::string blueprint;
      bool building = false; // seen being built: a unit that comes whole makes no moment
    };

    void TrackNewUnits(const moho::SSyncData& packet);
    void Seen(std::uint32_t entityId, bool beingBuilt, bool dead, std::int32_t tick);
    void ReadSync(moho::SSyncData& packet, LuaPlus::LuaState* state, std::int32_t tick);

    std::FILE* mFile = nullptr;
    std::map<std::uint32_t, STracked> mTracked; // units being built that would make a moment when finished
    std::set<std::pair<int, int>> mTechReached; // (army, tech level) whose first factory is out
    std::int32_t mLastProgress = -1;
    std::int32_t mLastTick = 0;
    bool mWrote = false;
  };
} // namespace scfa::headless
