// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "remote/ViewLanes.h"
#include "remote/wire/DecalSoundLanes.h"
#include "remote/wire/PathLane.h"
#include "server/EffectOpEncoder.h"
#include "server/EffectOpRouter.h"

namespace moho
{
  class RRuleGameRules;
}

// Added in our engine implementation, dedicated server (plan WP5, WP10.4): each player's view of the
// game, every beat, on its way to them. Views are built only for armies with a player, with ids of their
// own, on threads of their own so the sim goes on to its next beat meanwhile.
//
// A frame is encoded against the one before it, so the player must have received that one: they go on
// the reliable stream. A lost datagram then costs a resend's wait, never a wrong picture. Sending frames
// unreliably against the newest acknowledged one would cost no wait, and needs the held frames to encode
// against an older frame, which they don't do.
//
// A player back from a lost connection holds none of that, so their next view is whole: its frames carry
// every record they'd hold, against nothing, and its army and grid lanes are whole too (plan WP14.1). The
// Lua lane can't be: what the UI built from earlier beats' `Sync` needs the client's resync (WP6.8).

namespace LuaPlus
{
  class LuaObject;
}

namespace scfa::server
{
  class CServerNet;
  class CEffectOpRecorder;

  /**
   * The `GameInfo` message for a player (remote/net/GameLinks.h).
   */
  [[nodiscard]] std::vector<std::uint8_t>
  MakeGameInfo(float mapSizeX, float mapSizeZ, std::int32_t army, std::uint32_t source, bool fogOfWar);

  /**
   * Plan WPR.55: the `LaunchInfo` message, the match's configuration in the lobby's Lua byte form: a player's game
   * makes its session from it. Empty when it can't be written or is too large for one message's 16-bit size.
   */
  [[nodiscard]] std::vector<std::uint8_t> MakeLaunchInfo(LuaPlus::LuaObject& config);

  /**
   * Plan WP15.4 (#200): the pauses each player has been granted, by command source: the match's `Timeouts`, plus what
   * the organiser added; -1 is unlimited. Only the main thread writes it and the numbers only grow, so the views, which
   * count the pauses they see on the sim thread, show `granted - seen` whatever the two threads' order (the main thread
   * spends its own count when it sees a pause, which may be before or after the views read this).
   */
  class CPauseBook
  {
  public:
    void SetGranted(
      const std::uint32_t source,
      const int granted
    )
    {
      const std::scoped_lock lock(mLock);
      mGranted[source] = granted;
    }
    [[nodiscard]] std::optional<int> Granted(
      const std::uint32_t source
    ) const
    {
      const std::scoped_lock lock(mLock);
      const auto found = mGranted.find(source);
      return found == mGranted.end() ? std::nullopt : std::optional<int>(found->second);
    }

  private:
    mutable std::mutex mLock;
    std::map<std::uint32_t, int> mGranted;
  };

  class CServerViews final : public remote::CViewLanes
  {
  public:
    /**
     * `players`: army to uid. `teams`: one view per team and each player's own units (remote/ViewPackets.h).
     */
    CServerViews(
      const remote::wire::SContentTables& tables,
      moho::RRuleGameRules& rules,
      float mapSizeX,
      float mapSizeZ,
      CServerNet& net,
      std::map<std::size_t, std::int32_t> players,
      unsigned int threads,
      bool teams
    );
    ~CServerViews() override;

    void Install();
    /**
     * Added in our engine implementation: a test tool; every view message's beat, army, size and hash go to this
     * file as CSV, so two hosts of one game can be compared.
     */
    [[nodiscard]] bool WriteViewDigests(const std::string& path);
    /**
     * Added in our engine implementation: a test tool; the frames carry the beat's time instead of this host's
     * clock, the one field of a view that differs between two hosts of one game.
     */
    void UseBeatClock() noexcept
    {
      mBeatClock = true;
    }
    /**
     * Plan WP13.6, before `Install`, with team views: a player whose command source leaves every army (defeated, the
     * whole team out, observers allowed) watches everything from then on.
     */
    void EnableObserverViews()
    {
      mObserverViews = true;
      EnableObserverView();
    }
    /**
     * Plan WP9.1 step 3, before `Install`: the sim's effect operations (moho/effects/rendering/EffectOps.h) are
     * recorded from now on (this sets `gEffectOpHook`).
     */
    void EnableEffectOps(bool route = true);
    /**
     * Call with the sim stopped.
     */
    void Uninstall();
    /**
     * What the effects lanes carried, for the console; empty without `EnableEffectOps`. After `Uninstall`.
     */
    [[nodiscard]] std::string EffectReport() const;
    /**
     * Plan WP5.14: what the command-records lanes carried; empty without `EnableCommandRecords`. After `Uninstall`.
     */
    [[nodiscard]] std::string CommandReport() const;

    [[nodiscard]] std::uint64_t Failures() const noexcept
    {
      return mFailures;
    }
    /**
     * #178: the game speed the frames carry (the requested sim rate), from any thread.
     */
    void SetFrameSimRate(
      const int rate
    ) noexcept
    {
      mFrameSimRate.store(rate, std::memory_order_relaxed);
    }
    /**
     * Plan WP15.4: the pause counts to show the players; before `Install`.
     */
    void SetPauseBook(
      std::shared_ptr<const CPauseBook> book
    )
    {
      mPauseBook = std::move(book);
    }
    /**
     * What the views have been made of so far, for the console.
     */
    [[nodiscard]] std::string LaneReport() const;
    /**
     * Issue #190, from any thread: player `uid`'s view gets the game's score history at the next beat's sync
     * (`CSyncRouter::SendScoreHistory`), for the score screen of a player the server is about to let go.
     */
    void SendScoreHistory(std::int32_t uid);
    /**
     * Issue #538, from any thread: the next beat's `Sync` ends the game for every player
     * (`CSyncRouter::RequestGameEnd`: `GameResult` with these `{army, result}` pairs, armies from 1, and `GameEnded`).
     */
    [[nodiscard]] bool EndGame(std::vector<std::pair<std::int32_t, std::string>> results);
    /**
     * Issue #723, before `Install`: `army`'s views are not built until `WakeArmy`. Its player simulates the game
     * itself and may become a carried one later.
     */
    void SleepArmy(std::size_t army);
    /**
     * Issue #723, on the sim's thread (the beat hook): `army`'s views are built from this beat on, the first whole.
     */
    void WakeArmy(std::size_t army);
    /**
     * Issue #723, before `Install`: called on the sim's thread with each beat, before the beat's views are built.
     */
    void SetBeatHook(
      std::function<void(std::uint32_t beat)> hook
    )
    {
      mBeatHook = std::move(hook);
    }

  protected:
    void OnBeatChanges(moho::Sim& sim, const moho::SSyncData& packet) override;
    /**
     * Last beat's views are over, so the id maps are quiet: the players' commands go in, and whoever left loses their
     * view.
     */
    void OnBeatStarting() override;
    void OnLanesEncoded(std::size_t army, const SLanes& lanes) override;
    /**
     * Plan WP11: each beat's Lua lane goes as its own `LuaSync` message once `Sim::Sync` has routed the beat's table.
     */
    void OnLuaRouterMade(remote::CSyncRouter& router) override;
    void OnLuaRouterBeat(moho::Sim& sim, remote::CSyncRouter& router) override;
    /**
     * Plan WP11 step 4: a player's new session-table entries go before the beat's view that names them.
     */
    void OnTablesRecord(std::size_t army, const remote::wire::BitWriter& record) override;
    void OnViewFrames(moho::Sim& sim) override;
    void OnViewsFinished() override;

  private:
    /**
     * The beat's decals and sounds lanes for each player (wire/DecalSoundLanes.h), on the sim thread.
     */
    void GatherDecalsAndSounds(moho::Sim& sim);
    /**
     * #795: each player's own land units with a planned path (wire/PathLane.h), on the sim thread.
     */
    void GatherOwnPaths(moho::Sim& sim);

    std::shared_ptr<const CPauseBook> mPauseBook;
    std::int32_t mPausedSeen = -1;            // on the sim thread: the source the game was paused by last beat
    std::map<std::uint32_t, int> mPausesSeen; // likewise: the pauses each source took (each one the server let through)
    std::optional<int> mPauseShown;           // the pauses left the pausing player is shown during this pause
    moho::RRuleGameRules& mRules;
    CServerNet& mNet;
    std::map<std::size_t, std::int32_t> mPlayers;
    std::vector<std::size_t> mLuaResyncs; // plan WP14.1: returning players' views, for the next `OnLuaRouterBeat`
    std::mutex mScoreLock;
    std::vector<std::int32_t> mScoreHistories; // issue #190: players owed the score history (`SendScoreHistory`)
    /**
     * Issue #538, under mScoreLock: the game's end for the next `OnLuaRouterBeat` (`EndGame`).
     */
    std::optional<std::vector<std::pair<std::int32_t, std::string>>> mGameEnd;
    std::uint32_t mViewMask = 0u;
    std::uint32_t mAsleep = 0u; // `SleepArmy`: registered armies whose views are not built yet
    std::function<void(std::uint32_t beat)> mBeatHook;
    std::uint64_t mFailures = 0;
    std::atomic<std::uint64_t> mFrameBytes{0};
    std::atomic<std::uint64_t> mArmyBytes{0};
    std::atomic<std::uint64_t> mGridBytes{0};
    std::atomic<std::uint64_t> mLuaBytes{0};
    std::atomic<std::uint64_t> mPoseBytes{0};
    std::atomic<std::uint64_t> mCommandBytes{0}; // plan WP5.14: summed over the views
    std::atomic<std::uint64_t> mCommandLanes{0}; // lanes with any record
    std::atomic<int> mFrameSimRate{0};
    std::chrono::steady_clock::time_point mStart = std::chrono::steady_clock::now();
    std::atomic<std::uint64_t> mTableBytes{0}; // summed over the players
    std::atomic<std::uint64_t> mTableRecords{0};
    remote::wire::CSessionTableWriters mSessionTables; // what every view's records name (`EnableSessionTables`)
    /**
     * Plan WP9.1 step 3 (`EnableEffectOps`). `mEffectBeat` is written on the sim thread in `OnViewFrames`, before the
     * beat's views start, and only read by them; each player's names and lane are its own job's.
     */
    struct SEffectReceiver
    {
      CEffectLaneNames names; // every op to every view
      CEffectViewRoute route; // plan WP9.2: routed
      std::vector<std::uint8_t> lane;
      std::uint64_t bytes = 0; // its lanes, summed
    };
    std::unique_ptr<CEffectOpRecorder> mEffects;
    std::unique_ptr<CEffectRoutes> mEffectRoutes; // plan WP9.2: null when every view gets every op
    std::uint32_t mPlayerViews = 0u;              // every player's army, a bit each (under 32)
    SEffectBeat mEffectBeat;
    std::map<std::size_t, SEffectReceiver> mEffectReceivers; // by army, one per player, made before `Install`
    std::atomic<std::uint64_t> mEffectBytes{0};              // summed over the views
    std::atomic<std::uint64_t> mEffectLanes{0};              // lanes with any op, summed over the views
    std::uint64_t mEffectBeats = 0;                          // on the sim thread: beats taken
    std::uint64_t mEffectBeatsWithOps = 0;
    std::uint64_t mEffectOpsTaken = 0;
    std::uint64_t mEffectOpBytes = 0; // the beats' ops once (without names), as every view gets them
    std::uint32_t mEffectMaxBeatBytes = 0;
    /**
     * The decals and sounds lanes: written on the sim thread in `OnViewFrames`, before the beat's views start, and
     * only read by them, as the effects lane.
     */
    struct SDecalCache
    {
      std::uint32_t created = 0;
      std::uint64_t seen = 0; // the gather that last found it
      remote::wire::SDecalRecord record;
    };
    remote::wire::CDecalRoutes mDecalRoutes;
    std::unordered_map<std::uint32_t, SDecalCache> mDecalCache; // by object id: the sim's decals as records
    std::vector<remote::wire::SLiveDecal> mLiveDecals;
    std::array<remote::wire::SDecalLane, remote::wire::CDecalRoutes::kArmies> mDecalLaneData;
    std::array<std::vector<std::uint8_t>, remote::wire::CDecalRoutes::kArmies> mDecalLanes;
    std::array<std::vector<std::uint8_t>, remote::wire::CDecalRoutes::kArmies> mSoundLanes;
    struct SLoop
    {
      std::uint32_t id = 0;
      std::uint32_t sound = 0;
    };
    std::unordered_map<const void*, SLoop> mLoops; // the sim's playing loops (`HSound`), by handle
    void NoteQueued(char kind, std::size_t army, std::uint32_t beat, bool fresh, std::span<const std::uint8_t> bytes);
    std::FILE* mDigestFile = nullptr; // `WriteViewDigests`
    bool mBeatClock = false;          // `UseBeatClock`
    std::mutex mDigestLock;
    std::uint32_t mNextLoop = 1;
    std::uint64_t mGathers = 0;
    std::atomic<std::uint32_t> mWholeDecalsAndSounds{0}; // players whose client got a fresh view: next lanes whole
    std::atomic<std::uint64_t> mDecalBytes{0};           // summed over the views
    std::atomic<std::uint64_t> mSoundBytes{0};
    std::uint64_t mDecalsAdded = 0; // on the sim thread: summed over the players
    std::uint64_t mSplatsAdded = 0;
    std::uint64_t mSplatsMade = 0;   // by the sim, once each
    std::int32_t mBeatPausedBy = -1; // the beat's `Sim::mPausedByCommandSource`, as the decals
    bool mBeatTicked = true;         // whether the sim ticked in the beat, for its state lane
    std::int32_t mBeatStood = 0;     // beats so far the sim didn't tick (`mCurBeat - mCurTick`), likewise
    // #795, the path lane: the paths are gathered on the sim thread in `OnViewFrames`, as the decals; each player's
    // sender (what its client holds) is its own job's.
    std::array<std::vector<remote::wire::SUnitPath>, remote::wire::CDecalRoutes::kArmies> mOwnPaths;
    std::array<remote::wire::CPathLaneSender, remote::wire::CDecalRoutes::kArmies> mPathSenders;
    std::vector<remote::wire::SPathPoint> mPathRoute; // on the sim thread: scratch for one unit's cells
    std::atomic<std::uint64_t> mPathBytes{0};         // summed over the views
    std::uint64_t mOneShots = 0;
    std::uint64_t mLoopStarts = 0;
    bool mInstalled = false;
    bool mObserverViews = false;
  };
} // namespace scfa::server
