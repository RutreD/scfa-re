// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_set>
#include <vector>

#include "legacy/containers/AutoPtr.h"
#include "moho/sim/Sim.h"
#include "remote/client/OwnUnitPredictor.h"
#include "remote/wire/DecalSoundLanes.h"
#include "remote/wire/PathLane.h"

// Added in our engine implementation, server mode: headless's `--predict-trace`.
// Records one army's ground-truth unit transforms, dynamic `SPredictMotion`, navigator corner paths,
// terrain heightmap, target poses/extents, and every player command source frame as deterministic JSONL
// for offline replay through `COwnUnitPredictor` (`tools/predict-replay`).
//
// Invariants:
// - Reads live `Sim` strictly on the sim thread inside `OnCommandsPublished`.
// - Never mutates simulation state and never calls checksum-folding accessors (`GetTargetPos`).
// - For `AITARGET_Entity` commands (`tgtId != 0`), `cmd` embeds `"tgtP":[x,y,z]` and `"tgtExt":R`
//   from `sim.mEntityDB` at execution beat `B` when present as a fallback for non-unit props/wrecks
//   when the client sends at `S = B - oneWay` (before the prop's `tgt` record may exist). Moving
//   units should still prefer the client-delivered `tgt` snapshot at `S`.
// - Guards file writes under a mutex with `mStopped`; when the runner exits without tearing down the
//   driver, call `Finish(false)` and `.release()` so the sim thread never touches a closed `FILE*`.

namespace moho
{
  class CDecoder;
  class RRuleGameRules;
  struct CMessage;
  struct SSyncData;
} // namespace moho

namespace LuaPlus
{
  class LuaState;
}

namespace scfa
{
  class Stream;
}

namespace scfa::headless
{
  class CPredictCommandRecorder;

  class CPredictTrace final : public moho::CSyncObserver
  {
  public:
    CPredictTrace(
      moho::RRuleGameRules& rules,
      int army,
      std::vector<std::uint32_t> sources,
      float mapSizeX,
      float mapSizeZ,
      int fromBeat,
      int toBeat
    );
    ~CPredictTrace() override;

    CPredictTrace(const CPredictTrace&) = delete;
    CPredictTrace& operator=(const CPredictTrace&) = delete;

    /**
     * Opens `path` for writing (header is emitted on the first sim beat when heightmap is available).
     */
    [[nodiscard]] bool Open(const std::string& path, const std::string& replayPath);
    /**
     * Installs both the `CDecoder` message observer and `Sim::SetSyncObserver`.
     */
    void Install();
    /**
     * Removes both observers if installed. Call only after the sim thread has stopped.
     */
    void Uninstall();

    /**
     * Stops recording and flushes the file. Closes the file only when `closeFile` is true.
     */
    void Finish(bool closeFile);

    [[nodiscard]] std::string Summary() const;

    void OnCommandsPublished(moho::Sim& sim, const moho::SSyncData& packet) override;

  private:
    struct STargetState
    {
      float x = 0.0f;
      float y = 0.0f;
      float z = 0.0f;
      float ext = 0.0f;
      bool dead = false;
      bool isUnit = false;
    };

    struct SUnitState
    {
      float px = 0.0f;
      float py = 0.0f;
      float pz = 0.0f;
      float qw = 1.0f;
      float qx = 0.0f;
      float qy = 0.0f;
      float qz = 0.0f;
      bool hasCmd = false;
      remote::client::SPredictMotion motion{};
    };

    static void Observe(const moho::CMessage& message, void* context);
    void OnMessage(const moho::CMessage& message);

    void WriteHeaderLocked(const moho::Sim& sim);
    void WriteLineLocked(const std::string& line);

    int mArmy = -1;
    std::vector<std::uint32_t> mSources;
    float mMapSizeX = 0.0f;
    float mMapSizeZ = 0.0f;
    int mFromBeat = -1;
    int mToBeat = -1;
    std::string mReplayPath;

    mutable std::mutex mMutex;
    std::FILE* mFile = nullptr;
    std::atomic<bool> mStopped{false};
    bool mHeaderWritten = false;
    bool mEmitStarted = false;
    bool mInside = false;
    bool mInstalled = false;

    std::unique_ptr<CPredictCommandRecorder> mRecorder;
    std::unique_ptr<LuaPlus::LuaState> mLuaState;
    fa::auto_ptr<scfa::Stream> mNoRecording;
    std::unique_ptr<moho::CDecoder> mDecoder;

    /**
     * Sim-thread-only tracking state (accessed inside OnCommandsPublished).
     */
    std::map<std::uint32_t, SUnitState> mKnownOwnUnits;
    std::map<std::uint32_t, STargetState> mTrackedTargets;
    std::unordered_set<std::uint32_t> mReferencedTargets;
    std::vector<remote::wire::SPathPoint> mScratchRoute;
    std::array<std::vector<remote::wire::SUnitPath>, remote::wire::CDecalRoutes::kArmies> mArmyPaths;
    remote::wire::CPathLaneSender mPathSender;
    remote::wire::SPathLane mPathLane;
    std::uint64_t mCmdSeq = 0;

    /**
     * Counters (protected by mMutex for Summary()).
     */
    std::uint64_t mBeatsWritten = 0;
    std::uint64_t mUnitRows = 0;
    std::uint64_t mPathRows = 0;
    std::uint64_t mIssueCmds = 0;
    std::uint64_t mOtherCmds = 0;
    std::uint64_t mTargetRows = 0;
    std::uint64_t mBytesWritten = 0;
    std::atomic<std::uint64_t> mDecodeErrors{0};
  };
} // namespace scfa::headless
