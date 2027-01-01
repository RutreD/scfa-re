// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include "remote/client/BeatSynthesis.h"
#include "remote/client/InterpBuffer.h"
#include "remote/client/OwnUnitPredictor.h"
#include "remote/wire/Quantize.h"

// Engine-free offline replay harness for `COwnUnitPredictor`.
// Reads JSONL traces produced by `headless_x64 --predict-trace` (src/headless/PredictTrace.h),
// quantizes delivered views through the real wire quantizers (`wire/Quantize.h`), simulates network
// latency/jitter through the real `CInterpBuffer` and `NetworkSimDriver` lead controller, and
// evaluates three orthogonal axes: responsiveness, accuracy at each unit's `ShownLeadOf(id)`, and
// visual artifacts. Links only pure `src/remote/{client,wire,net}` sources (no `scfa_sim`).

namespace scfa::predict_replay
{
  struct STraceHeader
  {
    std::int32_t army = -1;
    std::vector<std::uint32_t> sources;
    float mapX = 0.0f;
    float mapZ = 0.0f;
    float beatSec = 0.1f;
    std::string replay;
    std::int32_t hmapW = 0;
    std::int32_t hmapH = 0;
    std::vector<float> hmap; // row-major [hmapH * hmapW], world heights
  };

  struct STraceUnitState
  {
    std::uint32_t id = 0;
    remote::client::SSynthTransform at;
    bool hasCmd = false;
    bool hasMotion = false;
    remote::client::SPredictMotion motion{};
  };

  struct STracePath
  {
    std::uint32_t id = 0;
    std::vector<std::array<std::int32_t, 2>> pts; // quarter-unit integer corners
  };

  struct STraceTarget
  {
    std::uint32_t id = 0;
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    float ext = 0.0f;
    bool dead = false;
  };

  struct STraceFirstTarget
  {
    bool present = false;
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    float r = 0.0f;
  };

  struct STraceCommand
  {
    std::int32_t beat = 0;
    std::uint64_t seq = 0;
    bool isIssue = false; // true: "issue", false: "other"
    std::int32_t ctype = 0;
    bool clear = false;
    std::int32_t tgtType = 0;
    std::uint32_t tgtId = 0;
    std::array<float, 3> p{};
    float bpExt = 0.0f;
    bool hasTgtFallback = false;
    std::array<float, 3> tgtP{};
    float tgtExt = 0.0f;
    std::vector<std::uint32_t> ids;
    std::vector<float> reach;
    std::vector<STraceFirstTarget> first;
  };

  struct STraceBeat
  {
    std::int32_t beat = 0;
    bool ticked = true;
    std::int32_t pausedBy = -1;
    std::vector<STraceUnitState> units;
    std::vector<std::uint32_t> deletedIds;
    std::vector<STracePath> paths;
    std::vector<STraceTarget> targets;
    std::vector<STraceCommand> commands;
  };

  struct STraceData
  {
    STraceHeader header;
    std::vector<STraceBeat> beats; // ascending beat order
  };

  struct SReplayRunConfig
  {
    std::int32_t mode = 0; // 0..4 matching `net_ClientPredictMode`
    double pingMs = 100.0; // simulated round-trip time (ms)
    double jitterMs = 0.0; // one-sided uniform jitter in [0, jitterMs] (ms)
    std::uint64_t seed = 1;
    std::int32_t maxExtrapolate = -1; // -1..30 (`net_ClientPredictMaxExtrapolate`; mode 3 forces 0)
    bool crowdDamp = true;            // `net_ClientPredictCrowdDamp`
    bool leadAircraft = true;         // `net_ClientPredictAir`
    std::uint32_t filterUnitId = 0;   // 0 = include all units in metrics/episodes (Display always runs for all)
    double frameSeconds = 1.0 / 60.0;
    std::int32_t maxLeadBeats = 8; // `net_ClientPredictMaxLead`
    std::int32_t smoothMs = 150;   // `net_ClientPredictSmoothMs`
    remote::client::SInterpConfig interpConfig{};
    /**
     * Diagnostic zero-latency baseline (only valid when pingMs == 0 && jitterMs == 0):
     * bypasses `CInterpBuffer` depth so displayBeat == newestReal and lead == 0.
     */
    bool leadZero = false;
    std::int32_t windowBeats = 10; // gap threshold for merging contiguous bad ticks into episodes
    // Optional per-frame dump window (disabled when dumpUnitId == 0).
    std::uint32_t dumpUnitId = 0;
    std::int32_t dumpFromBeat = -1;
    std::int32_t dumpToBeat = -1;
  };

  struct SReplayMetrics
  {
    /**
     * Axis 1: Responsiveness (from command send `S` to first visible reaction in `shown`).
     */
    std::uint64_t moveReactCount = 0;
    double moveReactP50Beats = 0.0;
    double moveReactP95Beats = 0.0;
    std::uint64_t stopReactCount = 0;
    double stopReactP50Beats = 0.0;
    double stopReactP95Beats = 0.0;
    double stopOvershootMean = 0.0;
    double stopOvershootMax = 0.0;

    /**
     * Axis 2: Accuracy evaluated at each unit's actual drawn lead (`displayBeat + ShownLeadOf(id)`).
     */
    double errDrawnMean = 0.0;
    double errDrawnP95 = 0.0;
    double errDrawnMax = 0.0;
    double errRawMean = 0.0;
    double errRawP95 = 0.0;
    double errDisplayMean = 0.0; // `shown` vs `truth(displayBeat)`
    double effectiveLeadMean = 0.0;

    /**
     * Axis 3: Visual artifacts (`snaps`, `correctionMost`, `answerOrderLost` are global predictor stats).
     */
    double backPct = 0.0;
    double slidePct = 0.0; // strictly `groundFollow && !hover && !reversing`
    double maxStep = 0.0;
    std::uint64_t snaps = 0;
    std::uint64_t turnViolations = 0; // strictly `turnRateDegrees > 0`, `|dYaw| > turnRate * dt + 0.5 deg`
    double correctionMost = 0.0;
    std::uint64_t answerOrderLost = 0;

    /**
     * Supporting counts & raw subsystem stats.
     */
    std::uint64_t samples = 0;
    std::uint64_t groundNonRevSamples = 0;
    std::uint64_t backCount = 0;
    std::uint64_t slideCount = 0;
    remote::client::SPredictStats predictStats{};
    remote::client::SInterpStats interpStats{};
  };

  struct SAnomalyEpisode
  {
    std::uint32_t unitId = 0;
    std::int32_t beatStart = 0;
    std::int32_t beatEnd = 0;
    double severity = 0.0;
    double maxErr = 0.0;
    double maxStep = 0.0;
    std::uint64_t slideCount = 0;
    std::uint64_t backCount = 0;
    std::uint64_t turnViolations = 0;
    std::int32_t lastCmdType = 0;
    double turnAngleDeg = 0.0;
    bool queued = false;
    bool inFormation = false;
    bool engages = false;
    bool approach = false;
    bool hasPath = false;
    std::uint32_t neighborsWithin4 = 0;
    bool isHover = false;
    bool isGroundFollow = false;
  };

  struct SDumpFrame
  {
    std::int32_t beat = 0;
    std::uint32_t unitId = 0;
    remote::client::SSynthTransform truth;
    remote::client::SSynthTransform raw;
    remote::client::SSynthTransform shown;
    bool hasTruth = false;
    bool hasRaw = false;
    float effLead = 0.0f;
    bool hasGoal = false;
    float goalX = 0.0f;
    float goalZ = 0.0f;
    bool hasPath = false;
    double err = 0.0;
    double dYawDeg = 0.0;
    double stepLen = 0.0;
  };

  struct SReplayResult
  {
    SReplayRunConfig config;
    SReplayMetrics metrics;
    std::vector<SAnomalyEpisode> episodes; // sorted descending by severity
    std::vector<SDumpFrame> dump;
  };

  /**
   * Round-trips a unit transform through wire quantization (`SPositionQuantizer` + `IsYawOnly ? QuantizeYaw /
   * YawToQuaternion : PackQuaternion / UnpackQuaternion`). Explicitly converts `SSynthTransform(qw, qx, qy, qz)` <->
   * wire `(qx, qy, qz, qw)`.
   */
  [[nodiscard]] remote::client::SSynthTransform QuantizeTransformForWire(
    const remote::client::SSynthTransform& at,
    const remote::wire::SPositionQuantizer& quantizer
  ) noexcept;

  /**
   * Parses a JSONL trace file produced by `headless_x64 --predict-trace`.
   * Invariant: `"t"` must be the first key in every JSONL record (as emitted by `PredictTrace.cpp`).
   */
  [[nodiscard]] bool LoadTraceJsonl(const std::string& path, STraceData& out, std::string& error);

  /**
   * Replays `trace` through `COwnUnitPredictor` with `cfg` and computes metrics + ranked anomaly episodes.
   */
  [[nodiscard]] SReplayResult RunPredictReplay(const STraceData& trace, const SReplayRunConfig& cfg);

  /**
   * Human-readable command name for a numeric `EUnitCommandType`.
   */
  [[nodiscard]] const char* CommandTypeName(std::int32_t ctype) noexcept;
} // namespace scfa::predict_replay
