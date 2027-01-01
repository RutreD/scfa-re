// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Synthetic end-to-end tests for the offline client prediction trace replayer (`scfa_predict_replay`).

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <numbers>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "PredictReplayCore.h"
#include "remote/client/OwnUnitPredictor.h"
#include "remote/wire/Quantize.h"

namespace
{
  using scfa::predict_replay::LoadTraceJsonl;
  using scfa::predict_replay::QuantizeTransformForWire;
  using scfa::predict_replay::RunPredictReplay;
  using scfa::predict_replay::SAnomalyEpisode;
  using scfa::predict_replay::SDumpFrame;
  using scfa::predict_replay::SReplayResult;
  using scfa::predict_replay::SReplayRunConfig;
  using scfa::predict_replay::STraceBeat;
  using scfa::predict_replay::STraceCommand;
  using scfa::predict_replay::STraceData;
  using scfa::predict_replay::STraceHeader;
  using scfa::predict_replay::STraceUnitState;
  using scfa::remote::client::SPredictMotion;
  using scfa::remote::client::SSynthTransform;
  using scfa::remote::wire::IsYawOnly;
  using scfa::remote::wire::SPositionQuantizer;

  constexpr std::uint32_t kUnit1 = 0x00100001u;
  constexpr std::uint32_t kUnit2 = 0x00100002u;
  constexpr std::uint32_t kTargetEntityId = 0x00200001u;
  constexpr std::int32_t kCmdStop = 0x1;
  constexpr std::int32_t kCmdMove = 0x2;
  constexpr std::int32_t kCmdAttack = 0xA;
  constexpr std::int32_t kTargetEntity = 0x1;
  constexpr std::int32_t kTargetGround = 0x2;
  constexpr double kPi = std::numbers::pi_v<double>;
  constexpr float kBeatSec = 0.1f;

  struct STempFile
  {
    std::filesystem::path path;

    explicit STempFile(
      const std::string& name,
      const std::string& contents
    )
      : path(std::filesystem::temp_directory_path() / ("scfa_predict_replay_test_" + name))
    {
      std::ofstream out(path, std::ios::binary | std::ios::trunc);
      out.write(contents.data(), static_cast<std::streamsize>(contents.size()));
    }

    ~STempFile()
    {
      std::error_code ec;
      std::filesystem::remove(path, ec);
    }

    STempFile(const STempFile&) = delete;
    STempFile& operator=(const STempFile&) = delete;
  };

  [[nodiscard]] std::string EncodeBase64(
    const void* data,
    const std::size_t size
  )
  {
    static constexpr char kTable[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    const auto* bytes = static_cast<const std::uint8_t*>(data);
    std::string out;
    out.reserve(((size + 2u) / 3u) * 4u);
    for (std::size_t i = 0; i < size; i += 3u) {
      const std::uint32_t b0 = bytes[i];
      const std::uint32_t b1 = (i + 1u < size) ? bytes[i + 1u] : 0u;
      const std::uint32_t b2 = (i + 2u < size) ? bytes[i + 2u] : 0u;
      const std::uint32_t triple = (b0 << 16u) | (b1 << 8u) | b2;
      out.push_back(kTable[(triple >> 18u) & 0x3Fu]);
      out.push_back(kTable[(triple >> 12u) & 0x3Fu]);
      out.push_back(i + 1u < size ? kTable[(triple >> 6u) & 0x3Fu] : '=');
      out.push_back(i + 2u < size ? kTable[triple & 0x3Fu] : '=');
    }
    return out;
  }

  [[nodiscard]] SPredictMotion MakeTankMotion(
    const float maxSpeed = 3.0f,
    const bool leads = true,
    const float turnRateDegrees = 0.0f
  )
  {
    SPredictMotion m;
    m.maxSpeed = maxSpeed;
    m.maxSpeedReverse = 0.0f;
    m.backUpDistance = 0.0f;
    m.rotatesOnSpot = false;
    m.acceleration = 30.0f;
    m.brake = 30.0f;
    m.turnRateDegrees = turnRateDegrees;
    m.groundFollow = true;
    m.hover = false;
    m.airborne = false;
    m.leads = leads;
    return m;
  }

  [[nodiscard]] SSynthTransform MakePose(
    const float x,
    const float y,
    const float z,
    const float yawRad
  )
  {
    SSynthTransform t;
    t.px = x;
    t.py = y;
    t.pz = z;
    t.qw = std::cos(yawRad * 0.5f);
    t.qx = 0.0f;
    t.qy = std::sin(yawRad * 0.5f);
    t.qz = 0.0f;
    return t;
  }

  [[nodiscard]] SSynthTransform MakeNormalizedQuatPose(
    const float x,
    const float y,
    const float z,
    const float axisX,
    const float axisY,
    const float axisZ,
    const float angleRad
  )
  {
    const float len = std::sqrt(axisX * axisX + axisY * axisY + axisZ * axisZ);
    const float s = std::sin(angleRad * 0.5f) / len;
    SSynthTransform t;
    t.px = x;
    t.py = y;
    t.pz = z;
    t.qw = std::cos(angleRad * 0.5f);
    t.qx = axisX * s;
    t.qy = axisY * s;
    t.qz = axisZ * s;
    return t;
  }

  [[nodiscard]] float QuatAbsDot(
    const SSynthTransform& a,
    const SSynthTransform& b
  )
  {
    return std::abs(a.qw * b.qw + a.qx * b.qx + a.qy * b.qy + a.qz * b.qz);
  }

  [[nodiscard]] STraceHeader MakeHeader()
  {
    STraceHeader h;
    h.army = 0;
    h.sources = {0u};
    h.mapX = 256.0f;
    h.mapZ = 256.0f;
    h.beatSec = kBeatSec;
    h.replay = "synthetic.fafreplay";
    h.hmapW = 2;
    h.hmapH = 2;
    h.hmap = {0.0f, 0.0f, 0.0f, 0.0f};
    return h;
  }

  [[nodiscard]] STraceCommand MakeMoveCmd(
    const std::int32_t beat,
    const std::uint64_t seq,
    const std::vector<std::uint32_t>& ids,
    const float tx,
    const float tz,
    const bool clear = true
  )
  {
    STraceCommand cmd;
    cmd.beat = beat;
    cmd.seq = seq;
    cmd.isIssue = true;
    cmd.ctype = kCmdMove;
    cmd.clear = clear;
    cmd.tgtType = kTargetGround;
    cmd.p = {tx, 0.0f, tz};
    cmd.ids = ids;
    return cmd;
  }

  [[nodiscard]] STraceCommand MakeStopCmd(
    const std::int32_t beat,
    const std::uint64_t seq,
    const std::vector<std::uint32_t>& ids
  )
  {
    STraceCommand cmd;
    cmd.beat = beat;
    cmd.seq = seq;
    cmd.isIssue = true;
    cmd.ctype = kCmdStop;
    cmd.clear = true;
    cmd.ids = ids;
    return cmd;
  }

  [[nodiscard]] STraceCommand MakeOtherCmd(
    const std::int32_t beat,
    const std::uint64_t seq
  )
  {
    STraceCommand cmd;
    cmd.beat = beat;
    cmd.seq = seq;
    cmd.isIssue = false;
    cmd.ctype = 0;
    cmd.clear = true;
    return cmd;
  }

  /**
   * Builds a multi-phase trace: straight +X, 90-deg turn to +Z, 180-deg turn to -Z, Stop, and optional 5-beat pause.
   */
  [[nodiscard]] STraceData BuildTurnStopPauseTrace(
    const bool withPause
  )
  {
    STraceData trace;
    trace.header = MakeHeader();

    const SPredictMotion motion = MakeTankMotion(3.0f, true, 0.0f);
    const float step = 3.0f * kBeatSec; // 0.3 u/beat
    float x = 20.0f;
    float z = 20.0f;
    float yaw = static_cast<float>(kPi * 0.5); // +X
    bool hasCmd = false;
    std::uint64_t seq = 1;

    constexpr std::int32_t kTotalBeats = 90;
    for (std::int32_t b = 0; b < kTotalBeats; ++b) {
      const bool paused = withPause && (b >= 30 && b < 35);
      STraceBeat row;
      row.beat = b;
      row.ticked = !paused;
      row.pausedBy = paused ? 0 : -1;

      if (b == 10) {
        row.commands.push_back(MakeMoveCmd(b, seq++, {kUnit1}, 120.0f, 20.0f));
        hasCmd = true;
      } else if (b == 40) {
        row.commands.push_back(MakeMoveCmd(b, seq++, {kUnit1}, x, 120.0f));
        hasCmd = true;
      } else if (b == 55) {
        row.commands.push_back(MakeMoveCmd(b, seq++, {kUnit1}, x, 0.0f));
        hasCmd = true;
      } else if (b == 70) {
        row.commands.push_back(MakeStopCmd(b, seq++, {kUnit1}));
        hasCmd = false;
      }

      if (!paused) {
        if (b > 10 && b <= 40) {
          x += step;
          yaw = static_cast<float>(kPi * 0.5);
        } else if (b > 40 && b <= 55) {
          z += step;
          yaw = 0.0f;
        } else if (b > 55 && b <= 70) {
          z -= step;
          yaw = static_cast<float>(kPi);
        }
      }

      STraceUnitState u;
      u.id = kUnit1;
      u.at = MakePose(x, 0.0f, z, yaw);
      u.hasCmd = hasCmd;
      u.hasMotion = (b == 0);
      u.motion = motion;
      row.units.push_back(u);
      trace.beats.push_back(std::move(row));
    }
    return trace;
  }

  /**
   * `trace` (beat == index) with `length` beats of pause put in before beat `at`, everything standing still.
   */
  [[nodiscard]] STraceData WithPause(
    STraceData trace,
    const std::int32_t at,
    const std::int32_t length
  )
  {
    STraceBeat still = trace.beats[static_cast<std::size_t>(at - 1)];
    still.ticked = false;
    still.pausedBy = 0;
    still.commands.clear();
    trace.beats.insert(trace.beats.begin() + at, static_cast<std::size_t>(length), still);
    std::int32_t beat = 0;
    for (STraceBeat& row : trace.beats) {
      row.beat = beat++;
      for (STraceCommand& cmd : row.commands) {
        cmd.beat = row.beat;
      }
    }
    return trace;
  }

  /**
   * A move at beat 10 and a Stop at beat 70, the unit coming to rest over the next ten beats (beat == index).
   */
  [[nodiscard]] STraceData BuildBrakingStopTrace()
  {
    STraceData trace;
    trace.header = MakeHeader();
    SPredictMotion motion = MakeTankMotion(3.0f, true, 0.0f);
    motion.brake = 3.0f; // over one second, as the trace does
    const float step = 3.0f * kBeatSec;
    float x = 20.0f;
    for (std::int32_t b = 0; b < 100; ++b) {
      STraceBeat row;
      row.beat = b;
      row.ticked = true;
      if (b == 10) {
        row.commands.push_back(MakeMoveCmd(b, 1, {kUnit1}, 120.0f, 20.0f));
      } else if (b == 70) {
        row.commands.push_back(MakeStopCmd(b, 2, {kUnit1}));
      }
      if (b > 10 && b <= 80) {
        x += b <= 70 ? step : step * static_cast<float>(80 - b) / 10.0f;
      }
      STraceUnitState u;
      u.id = kUnit1;
      u.at = MakePose(x, 0.0f, 20.0f, static_cast<float>(kPi * 0.5));
      u.hasCmd = b >= 10 && b < 70;
      u.hasMotion = (b == 0);
      u.motion = motion;
      row.units.push_back(u);
      trace.beats.push_back(std::move(row));
    }
    return trace;
  }

  /**
   * Builds a straight-line move trace with an optional 5-beat pause (`ticked=false`).
   */
  [[nodiscard]] STraceData BuildStraightPauseTrace(
    const bool withPause
  )
  {
    STraceData trace;
    trace.header = MakeHeader();
    const SPredictMotion motion = MakeTankMotion(3.0f, true, 0.0f);
    const float step = 3.0f * kBeatSec;
    float x = 20.0f;
    const float z = 20.0f;
    const float yaw = static_cast<float>(kPi * 0.5);
    bool hasCmd = false;

    for (std::int32_t b = 0; b < 70; ++b) {
      const bool paused = withPause && (b >= 30 && b < 35);
      STraceBeat row;
      row.beat = b;
      row.ticked = !paused;
      row.pausedBy = paused ? 0 : -1;
      if (b == 5) {
        row.commands.push_back(MakeMoveCmd(b, 1, {kUnit1}, 200.0f, z));
        hasCmd = true;
      }
      if (!paused && b > 5) {
        x += step;
      }
      STraceUnitState u;
      u.id = kUnit1;
      u.at = MakePose(x, 0.0f, z, yaw);
      u.hasCmd = hasCmd;
      u.hasMotion = (b == 0);
      u.motion = motion;
      row.units.push_back(u);
      trace.beats.push_back(std::move(row));
    }
    return trace;
  }

  /**
   * Builds a 6-unit tight crowd moving in mode 2.
   */
  [[nodiscard]] STraceData BuildCrowdTrace()
  {
    STraceData trace;
    trace.header = MakeHeader();
    const SPredictMotion motion = MakeTankMotion(3.0f, true, 90.0f);
    const float step = 3.0f * kBeatSec;
    constexpr int kCount = 6;
    std::array<std::uint32_t, kCount> ids{};
    std::vector<std::uint32_t> idVec;
    for (int i = 0; i < kCount; ++i) {
      ids[static_cast<std::size_t>(i)] = kUnit1 + static_cast<std::uint32_t>(i);
      idVec.push_back(ids[static_cast<std::size_t>(i)]);
    }

    for (std::int32_t b = 0; b < 55; ++b) {
      STraceBeat row;
      row.beat = b;
      row.ticked = true;
      if (b == 10) {
        row.commands.push_back(MakeMoveCmd(b, 1, idVec, 150.0f, 30.0f));
      }
      for (int i = 0; i < kCount; ++i) {
        STraceUnitState u;
        u.id = ids[static_cast<std::size_t>(i)];
        const float dx = b > 10 ? step * static_cast<float>(b - 10) : 0.0f;
        const float rowOff = static_cast<float>(i / 3) * 1.5f;
        const float colOff = static_cast<float>(i % 3) * 1.5f;
        u.at = MakePose(20.0f + colOff + dx, 0.0f, 20.0f + rowOff, static_cast<float>(kPi * 0.5));
        u.hasCmd = (b >= 10);
        u.hasMotion = (b == 0);
        u.motion = motion;
        row.units.push_back(u);
      }
      trace.beats.push_back(std::move(row));
    }
    return trace;
  }

  /**
   * Builds a JSONL string representing a straight-line move trace with distinct non-zero heightmap values.
   */
  [[nodiscard]] std::string BuildStraightMoveJsonl(
    const std::array<float, 4>& hmap
  )
  {
    const std::string hmapB64 = EncodeBase64(hmap.data(), sizeof(hmap));
    std::string out;
    out += "{\"t\":\"hdr\",\"army\":0,\"sources\":[0],\"mapX\":256,\"mapZ\":256,\"beatSec\":0.1,"
           "\"replay\":\"synth.fafreplay\",\"hmapW\":2,\"hmapH\":2,\"hmap_b64\":\"" +
      hmapB64 + "\"}\n";
    const float yaw = static_cast<float>(kPi * 0.5);
    const float qw = std::cos(yaw * 0.5f);
    const float qy = std::sin(yaw * 0.5f);
    for (std::int32_t b = 0; b < 45; ++b) {
      out += "{\"t\":\"beat\",\"b\":" + std::to_string(b) + ",\"ticked\":true,\"pausedBy\":-1}\n";
      const float x = b <= 5 ? 20.0f : 20.0f + 0.3f * static_cast<float>(b - 5);
      out += "{\"t\":\"unit\",\"b\":" + std::to_string(b) + ",\"id\":" + std::to_string(kUnit1) + ",\"p\":[" +
        std::to_string(x) + ",0,20],\"q\":[" + std::to_string(qw) + ",0," + std::to_string(qy) +
        ",0],\"hasCmd\":" + (b >= 5 ? "true" : "false");
      if (b == 0) {
        out += ",\"m\":{\"leads\":true,\"maxSpeed\":3,\"maxSpeedReverse\":0,\"backUpDistance\":0,"
               "\"rotatesOnSpot\":false,\"acceleration\":30,\"brake\":30,\"turnRateDegrees\":0,"
               "\"groundFollow\":true,\"hover\":false,\"airborne\":false,\"airMove\":0,\"airDamping\":0}";
      }
      out += "}\n";
      if (b == 5) {
        out += "{\"t\":\"cmd\",\"b\":5,\"seq\":1,\"kind\":\"issue\",\"ctype\":2,\"clear\":true,"
               "\"tgtType\":2,\"tgtId\":0,\"p\":[100,0,20],\"bpExt\":0,\"ids\":[" +
          std::to_string(kUnit1) + "]}\n";
      }
    }
    return out;
  }

  /**
   * Builds a JSONL trace with an `AITARGET_Entity` Attack command and optional `tgt` delivery before send time `S`.
   */
  [[nodiscard]] std::string BuildEntityTargetJsonl(
    const bool deliverTgtBeforeSend,
    const bool tgtDead
  )
  {
    std::string jsonl;
    jsonl += "{\"t\":\"hdr\",\"army\":0,\"sources\":[0],\"mapX\":256,\"mapZ\":256,\"beatSec\":0.1}\n";
    const float yaw = static_cast<float>(kPi * 0.5);
    const float qw = std::cos(yaw * 0.5f);
    const float qy = std::sin(yaw * 0.5f);
    for (std::int32_t b = 0; b < 35; ++b) {
      jsonl += "{\"t\":\"beat\",\"b\":" + std::to_string(b) + ",\"ticked\":true,\"pausedBy\":-1}\n";
      // Keep server position stationary so any forward displacement comes strictly from client prediction.
      jsonl += "{\"t\":\"unit\",\"b\":" + std::to_string(b) + ",\"id\":" + std::to_string(kUnit1) +
        ",\"p\":[20,0,20],\"q\":[" + std::to_string(qw) + ",0," + std::to_string(qy) +
        ",0],\"hasCmd\":" + (b >= 15 ? "true" : "false");
      if (b == 0) {
        jsonl += ",\"m\":{\"leads\":true,\"maxSpeed\":3,\"maxSpeedReverse\":0,\"backUpDistance\":0,"
                 "\"rotatesOnSpot\":false,\"acceleration\":30,\"brake\":30,\"turnRateDegrees\":0,"
                 "\"groundFollow\":true,\"hover\":false,\"airborne\":false,\"airMove\":0,\"airDamping\":0}";
      }
      jsonl += "}\n";
      if (deliverTgtBeforeSend && b == 5) {
        jsonl += "{\"t\":\"tgt\",\"b\":5,\"id\":" + std::to_string(kTargetEntityId) +
          ",\"p\":[20,0,80],\"ext\":1.0,\"dead\":" + (tgtDead ? "true" : "false") + "}\n";
      }
      if (b == 15) {
        jsonl += "{\"t\":\"cmd\",\"b\":15,\"seq\":1,\"kind\":\"issue\",\"ctype\":" + std::to_string(kCmdAttack) +
          ",\"clear\":true,\"tgtType\":" + std::to_string(kTargetEntity) +
          ",\"tgtId\":" + std::to_string(kTargetEntityId) +
          ",\"p\":[0,0,0],\"tgtP\":[60,0,20],\"tgtExt\":1.5,\"ids\":[" + std::to_string(kUnit1) +
          "],\"reach\":[4.0]}\n";
      }
    }
    return jsonl;
  }
} // namespace

TEST(
  PredictReplayTests,
  LeadZeroParserAndAuthExact
)
{
  const std::array<float, 4> expectedHmap{1.0f, 2.5f, -3.0f, 4.0f};
  const STempFile file("lead_zero.jsonl", BuildStraightMoveJsonl(expectedHmap));
  STraceData trace;
  std::string err;
  ASSERT_TRUE(LoadTraceJsonl(file.path.string(), trace, err)) << err;
  ASSERT_EQ(trace.header.hmap.size(), expectedHmap.size());
  for (std::size_t i = 0; i < expectedHmap.size(); ++i) {
    EXPECT_FLOAT_EQ(trace.header.hmap[i], expectedHmap[i]) << "index " << i;
  }
  ASSERT_EQ(trace.beats.size(), 45u);

  SReplayRunConfig cfg;
  cfg.mode = 0;
  cfg.pingMs = 0.0;
  cfg.jitterMs = 0.0;
  cfg.leadZero = true;

  const SReplayResult res = RunPredictReplay(trace, cfg);
  EXPECT_GT(res.metrics.samples, 20u);
  EXPECT_LT(res.metrics.errDrawnMax, 0.03);
  EXPECT_EQ(res.metrics.answerOrderLost, 0u);
  EXPECT_DOUBLE_EQ(res.metrics.backPct, 0.0);
  EXPECT_DOUBLE_EQ(res.metrics.slidePct, 0.0);
  EXPECT_EQ(res.metrics.turnViolations, 0u);
  EXPECT_TRUE(res.episodes.empty());
}

TEST(
  PredictReplayTests,
  NonZeroLeadInEveryMode
)
{
  const STraceData trace = BuildTurnStopPauseTrace(true);
  std::array<double, 5> effLead{};

  for (std::int32_t mode = 0; mode <= 4; ++mode) {
    SReplayRunConfig cfg;
    cfg.mode = mode;
    cfg.pingMs = 200.0;
    cfg.jitterMs = 0.0;
    cfg.seed = 42;

    const SReplayResult res = RunPredictReplay(trace, cfg);
    EXPECT_EQ(res.metrics.answerOrderLost, 0u) << "mode " << mode;
    EXPECT_EQ(res.metrics.moveReactCount, 3u) << "mode " << mode;
    EXPECT_EQ(res.metrics.stopReactCount, 1u) << "mode " << mode;
    EXPECT_LE(res.metrics.moveReactP50Beats, 6.0) << "mode " << mode;
    EXPECT_LE(res.metrics.stopReactP50Beats, 6.0) << "mode " << mode;
    EXPECT_LT(res.metrics.errDrawnMean, 0.5) << "mode " << mode;
    EXPECT_LT(res.metrics.errRawMean, 0.5) << "mode " << mode;
    EXPECT_LE(res.metrics.backPct, 15.0) << "mode " << mode;
    EXPECT_LE(res.metrics.slidePct, 15.0) << "mode " << mode;
    EXPECT_EQ(res.metrics.turnViolations, 0u) << "mode " << mode;
    EXPECT_EQ(res.metrics.snaps, 0u) << "mode " << mode;
    EXPECT_GT(res.metrics.samples, 30u) << "mode " << mode;
    effLead[static_cast<std::size_t>(mode)] = res.metrics.effectiveLeadMean;
  }

  // Mode 3 clamps horizon at newest view (`maxPast = 0`), strictly below mode 0's forward extrapolation.
  EXPECT_LT(effLead[3], effLead[0]);

  // Verify pause handling (`GameLeadToRealBeat` skips `ticked=false` beats) tightly on the pause window 26..36.
  // Mode 0 evaluates `displayBeat + effLead` in real beats (overshoots during pause), while modes 1..3 use
  // game-beat lead so their pause-window error stays strictly tighter than mode 0.
  const STraceData straightWithPause = BuildStraightPauseTrace(true);
  std::array<double, 5> pauseErrMaxByMode{};
  for (std::int32_t mode = 0; mode <= 4; ++mode) {
    SReplayRunConfig cfg;
    cfg.mode = mode;
    cfg.pingMs = 200.0;
    cfg.jitterMs = 0.0;
    cfg.dumpUnitId = kUnit1;
    cfg.dumpFromBeat = 26;
    cfg.dumpToBeat = 36;
    const SReplayResult rPause = RunPredictReplay(straightWithPause, cfg);
    EXPECT_EQ(rPause.metrics.answerOrderLost, 0u) << "mode " << mode;
    ASSERT_GT(rPause.dump.size(), 5u) << "mode " << mode;
    double pauseErrMax = 0.0;
    for (const SDumpFrame& df : rPause.dump) {
      if (df.hasTruth) {
        pauseErrMax = std::max(pauseErrMax, df.err);
      }
    }
    pauseErrMaxByMode[static_cast<std::size_t>(mode)] = pauseErrMax;
    const double bound = (mode == 0) ? 0.95 : 0.35;
    EXPECT_LT(pauseErrMax, bound) << "mode " << mode << " (pause window 26..36)";
  }
  EXPECT_LT(pauseErrMaxByMode[1], pauseErrMaxByMode[0]);
  EXPECT_LT(pauseErrMaxByMode[2], pauseErrMaxByMode[0]);
  EXPECT_LT(pauseErrMaxByMode[3], pauseErrMaxByMode[0]);
}

TEST(
  PredictReplayTests,
  FifoWithNonUnitCommands
)
{
  const STraceData baseline = BuildTurnStopPauseTrace(false);
  STraceData interleaved = baseline;

  // Interleave `kind:"other"` (factory/pause/callback) frames between Move and Stop orders.
  std::uint64_t nextSeq = 1;
  for (STraceBeat& row : interleaved.beats) {
    std::vector<STraceCommand> rebuilt;
    if (row.beat == 8 || row.beat == 22 || row.beat == 50 || row.beat == 65) {
      rebuilt.push_back(MakeOtherCmd(row.beat, nextSeq++));
    }
    for (STraceCommand& c : row.commands) {
      c.seq = nextSeq++;
      rebuilt.push_back(std::move(c));
      rebuilt.push_back(MakeOtherCmd(row.beat, nextSeq++));
    }
    row.commands = std::move(rebuilt);
  }

  SReplayRunConfig cfg;
  cfg.mode = 1;
  cfg.pingMs = 200.0;
  cfg.jitterMs = 0.0;
  cfg.seed = 7;

  const SReplayResult rBase = RunPredictReplay(baseline, cfg);
  const SReplayResult rInter = RunPredictReplay(interleaved, cfg);

  EXPECT_EQ(rBase.metrics.answerOrderLost, 0u);
  EXPECT_EQ(rInter.metrics.answerOrderLost, 0u);
  EXPECT_EQ(rBase.metrics.moveReactCount, 3u);
  EXPECT_EQ(rBase.metrics.stopReactCount, 1u);
  EXPECT_EQ(rInter.metrics.moveReactCount, rBase.metrics.moveReactCount);
  EXPECT_EQ(rInter.metrics.stopReactCount, rBase.metrics.stopReactCount);
  EXPECT_DOUBLE_EQ(rInter.metrics.moveReactP50Beats, rBase.metrics.moveReactP50Beats);
  EXPECT_DOUBLE_EQ(rInter.metrics.stopReactP50Beats, rBase.metrics.stopReactP50Beats);
  EXPECT_NEAR(rInter.metrics.effectiveLeadMean, rBase.metrics.effectiveLeadMean, 1e-6);
}

TEST(
  PredictReplayTests,
  DynamicMotionAndQueuedDeliveryLag
)
{
  const auto buildTrace = [](const bool alreadyHasCmdBeforeSend, const float speedMultAt20) {
    STraceData trace;
    trace.header = MakeHeader();
    const float yaw = static_cast<float>(kPi * 0.5);
    constexpr float x = 20.0f;

    for (std::int32_t b = 0; b < 55; ++b) {
      STraceBeat row;
      row.beat = b;
      row.ticked = true;

      // Queued move executed at beat 35: in the sim `hasCmd` is already true at beat 35,
      // while at client send time `S` (beat 34 for ping=200ms) the delivered snapshot still has
      // `alreadyHasCmdBeforeSend` (`false` in the lag case, `true` in the control case).
      if (b == 35) {
        row.commands.push_back(MakeMoveCmd(b, 1, {kUnit1}, 140.0f, 20.0f, /*clear=*/false));
      }

      // Keep server position stationary so the 1.5x speed difference between `resLagBuff`
      // and `resLagNoBuff` comes strictly from the client-delivered `motion` update at beat 20.
      STraceUnitState u;
      u.id = kUnit1;
      u.at = MakePose(x, 0.0f, 20.0f, yaw);
      u.hasCmd = alreadyHasCmdBeforeSend || (b >= 35);
      if (b == 0) {
        u.hasMotion = true;
        u.motion = MakeTankMotion(2.0f, /*leads=*/false, 0.0f);
      } else if (b == 10) {
        u.hasMotion = true;
        u.motion = MakeTankMotion(2.0f, /*leads=*/true, 0.0f);
      } else if (b == 20) {
        u.hasMotion = true;
        u.motion = MakeTankMotion(2.0f * speedMultAt20, /*leads=*/true, 0.0f);
        u.motion.acceleration = 30.0f * speedMultAt20;
        u.motion.brake = 30.0f * speedMultAt20;
      }
      row.units.push_back(u);
      trace.beats.push_back(std::move(row));
    }
    return trace;
  };

  SReplayRunConfig cfg;
  cfg.mode = 1;
  cfg.pingMs = 200.0;
  cfg.jitterMs = 0.0;
  cfg.dumpUnitId = kUnit1;
  cfg.dumpFromBeat = 0;
  cfg.dumpToBeat = 54;

  const SReplayResult resLagBuff = RunPredictReplay(buildTrace(false, 1.5f), cfg);
  const SReplayResult resLagNoBuff = RunPredictReplay(buildTrace(false, 1.0f), cfg);
  const SReplayResult resAlreadyBusy = RunPredictReplay(buildTrace(true, 1.5f), cfg);

  EXPECT_EQ(resLagBuff.metrics.answerOrderLost, 0u);
  EXPECT_EQ(resLagNoBuff.metrics.answerOrderLost, 0u);
  EXPECT_EQ(resAlreadyBusy.metrics.answerOrderLost, 0u);

  // Before beat 10 arrives on the client (`displayBeat <= 7` with 200ms ping), `leads=false` so `Display()` returns
  // false (no dump frames emitted) and once beat 10 flips `leads=true` the predictor begins leading.
  bool sawPre8 = false;
  bool sawPost10Lead = false;
  bool sawGoalLag = false;
  for (const SDumpFrame& df : resLagBuff.dump) {
    if (df.beat <= 7) {
      sawPre8 = true;
    } else if (df.beat >= 12 && df.beat < 30 && df.effLead > 0.0f) {
      sawPost10Lead = true;
    }
    if (df.beat >= 34 && df.beat <= 38 && df.hasGoal) {
      sawGoalLag = true;
      EXPECT_NEAR(df.goalX, 140.0f, 1e-2f);
      EXPECT_NEAR(df.goalZ, 20.0f, 1e-2f);
    }
  }
  EXPECT_FALSE(sawPre8);
  EXPECT_TRUE(sawPost10Lead);
  // Queued order MUST be accepted when delivered `hasCmd` at send time S is still false.
  EXPECT_TRUE(sawGoalLag);

  // Control: same window as `sawGoalLag`; when delivered `hasCmd` at S is already true, the queued order is skipped.
  bool sawGoalBusy = false;
  for (const SDumpFrame& df : resAlreadyBusy.dump) {
    if (df.beat >= 34 && df.beat <= 38 && df.hasGoal) {
      sawGoalBusy = true;
    }
  }
  EXPECT_FALSE(sawGoalBusy);

  // Verify the 1.5x speed buff applied at beat 20 produces strictly larger predicted displacement
  // than the unbuffed trace on identical stationary server views (isolating the dynamic motion delta).
  double lagBuffMaxX = 0.0;
  double lagNoBuffMaxX = 0.0;
  for (const SDumpFrame& df : resLagBuff.dump) {
    if (df.beat >= 34 && df.beat <= 42) {
      lagBuffMaxX = std::max(lagBuffMaxX, static_cast<double>(df.shown.px));
    }
  }
  for (const SDumpFrame& df : resLagNoBuff.dump) {
    if (df.beat >= 34 && df.beat <= 42) {
      lagNoBuffMaxX = std::max(lagNoBuffMaxX, static_cast<double>(df.shown.px));
    }
  }
  EXPECT_GT(lagBuffMaxX, lagNoBuffMaxX + 0.1);
}

TEST(
  PredictReplayTests,
  QuaternionOrderRoundTrip
)
{
  const SPositionQuantizer q = SPositionQuantizer::ForMap(256.0f, 256.0f);
  // `SAxisQuantizer::Encode` floors down, so per-axis error is bounded by 1/64 and 3D error by sqrt(3)/64.
  const float posTol = std::sqrt(3.0f) / 64.0f + 1e-5f;

  // 1. Tilted (non-yaw-only) quaternion: exercises PackQuaternion/UnpackQuaternion and (w,x,y,z) <-> (x,y,z,w).
  const SSynthTransform tilted = MakeNormalizedQuatPose(12.345f, 3.21f, 98.765f, 0.4f, 0.7f, -0.5f, 1.15f);
  ASSERT_FALSE(IsYawOnly({tilted.qx, tilted.qy, tilted.qz, tilted.qw}));
  const SSynthTransform tiltedOut = QuantizeTransformForWire(tilted, q);
  EXPECT_GT(QuatAbsDot(tilted, tiltedOut), 0.9999f);
  EXPECT_LE(
    std::sqrt(
      (tilted.px - tiltedOut.px) * (tilted.px - tiltedOut.px) +
      (tilted.py - tiltedOut.py) * (tilted.py - tiltedOut.py) + (tilted.pz - tiltedOut.pz) * (tilted.pz - tiltedOut.pz)
    ),
    posTol
  );

  // 2. Yaw-only quaternion: exercises QuantizeYaw/YawToQuaternion.
  const SSynthTransform yawOnly = MakePose(64.125f, 0.0f, 128.875f, 1.234f);
  ASSERT_TRUE(IsYawOnly({yawOnly.qx, yawOnly.qy, yawOnly.qz, yawOnly.qw}));
  const SSynthTransform yawOut = QuantizeTransformForWire(yawOnly, q);
  EXPECT_GT(QuatAbsDot(yawOnly, yawOut), 0.9999f);
}

TEST(
  PredictReplayTests,
  UnitFilterDoesNotAlterCrowdHorizon
)
{
  const STraceData crowd = BuildCrowdTrace();
  const std::uint32_t targetUnit = kUnit1 + 1u;

  SReplayRunConfig cfgAll;
  cfgAll.mode = 2;
  cfgAll.pingMs = 200.0;
  cfgAll.jitterMs = 0.0;
  cfgAll.filterUnitId = 0;
  cfgAll.dumpUnitId = targetUnit;
  cfgAll.dumpFromBeat = 0;
  cfgAll.dumpToBeat = 54;

  SReplayRunConfig cfgFiltered = cfgAll;
  cfgFiltered.filterUnitId = targetUnit;

  const SReplayResult resAll = RunPredictReplay(crowd, cfgAll);
  const SReplayResult resFiltered = RunPredictReplay(crowd, cfgFiltered);

  EXPECT_GT(resAll.metrics.samples, resFiltered.metrics.samples);
  EXPECT_EQ(resFiltered.metrics.answerOrderLost, 0u);
  ASSERT_EQ(resAll.dump.size(), resFiltered.dump.size());
  ASSERT_GT(resFiltered.dump.size(), 20u);

  double sumErr = 0.0;
  double sumLead = 0.0;
  std::size_t truthCount = 0;
  for (std::size_t i = 0; i < resAll.dump.size(); ++i) {
    const SDumpFrame& a = resAll.dump[i];
    const SDumpFrame& b = resFiltered.dump[i];
    EXPECT_EQ(a.beat, b.beat);
    EXPECT_FLOAT_EQ(a.shown.px, b.shown.px);
    EXPECT_FLOAT_EQ(a.shown.py, b.shown.py);
    EXPECT_FLOAT_EQ(a.shown.pz, b.shown.pz);
    EXPECT_FLOAT_EQ(a.effLead, b.effLead);
    EXPECT_DOUBLE_EQ(a.err, b.err);
    EXPECT_DOUBLE_EQ(a.dYawDeg, b.dYawDeg);
    EXPECT_DOUBLE_EQ(a.stepLen, b.stepLen);
    if (a.hasTruth) {
      sumErr += a.err;
      sumLead += a.effLead;
      ++truthCount;
    }
  }
  ASSERT_GT(truthCount, 0u);
  EXPECT_NEAR(resFiltered.metrics.errDrawnMean, sumErr / static_cast<double>(truthCount), 1e-9);
  EXPECT_NEAR(resFiltered.metrics.effectiveLeadMean, sumLead / static_cast<double>(truthCount), 1e-9);
}

TEST(
  PredictReplayTests,
  NegativeJsonlParserGuards
)
{
  STraceData out;
  std::string err;

  // Missing file.
  EXPECT_FALSE(
    LoadTraceJsonl((std::filesystem::temp_directory_path() / "does_not_exist_scfa.jsonl").string(), out, err)
  );
  EXPECT_FALSE(err.empty());

  // Missing hdr record.
  {
    const STempFile f("no_hdr.jsonl", "{\"t\":\"beat\",\"b\":0,\"ticked\":true}\n");
    EXPECT_FALSE(LoadTraceJsonl(f.path.string(), out, err));
  }

  // hmapW * hmapH overflow guard (must include non-empty hmap_b64 to enter dimension check).
  {
    const STempFile f(
      "hmap_overflow.jsonl",
      "{\"t\":\"hdr\",\"army\":0,\"mapX\":256,\"mapZ\":256,\"hmapW\":100000,\"hmapH\":100000,\"hmap_b64\":\"AAAA\"}\n"
    );
    EXPECT_FALSE(LoadTraceJsonl(f.path.string(), out, err));
    EXPECT_NE(err.find("limit"), std::string::npos) << err;
  }

  // int32 overflow.
  {
    const STempFile f(
      "int32_overflow.jsonl",
      "{\"t\":\"hdr\",\"army\":0,\"mapX\":256,\"mapZ\":256}\n"
      "{\"t\":\"beat\",\"b\":9999999999999,\"ticked\":true}\n"
    );
    EXPECT_FALSE(LoadTraceJsonl(f.path.string(), out, err));
  }

  // Deeply nested JSON (> 64 levels in SkipValue).
  {
    std::string nested = "{\"t\":\"hdr\",\"army\":0,\"extra\":";
    nested.append(70u, '[');
    nested += "1";
    nested.append(70u, ']');
    nested += "}\n";
    const STempFile f("deep_nest.jsonl", nested);
    EXPECT_FALSE(LoadTraceJsonl(f.path.string(), out, err));
  }

  // Broken base64 string.
  {
    const STempFile f(
      "bad_b64.jsonl",
      "{\"t\":\"hdr\",\"army\":0,\"mapX\":256,\"mapZ\":256,\"hmapW\":2,\"hmapH\":2,\"hmap_b64\":\"!!!invalid!!!\"}\n"
    );
    EXPECT_FALSE(LoadTraceJsonl(f.path.string(), out, err));
    EXPECT_NE(err.find("hmap_b64"), std::string::npos) << err;
  }

  // Valid base64 but wrong decoded byte count.
  {
    const STempFile f(
      "bad_b64_size.jsonl",
      "{\"t\":\"hdr\",\"army\":0,\"mapX\":256,\"mapZ\":256,\"hmapW\":2,\"hmapH\":2,\"hmap_b64\":\"AAAA\"}\n"
    );
    EXPECT_FALSE(LoadTraceJsonl(f.path.string(), out, err));
    EXPECT_NE(err.find("size mismatch"), std::string::npos) << err;
  }

  // Truncated JSON.
  {
    const STempFile f(
      "truncated.jsonl",
      "{\"t\":\"hdr\",\"army\":0,\"mapX\":256,\"mapZ\":256}\n"
      "{\"t\":\"beat\",\"b\":1,\"tick"
    );
    EXPECT_FALSE(LoadTraceJsonl(f.path.string(), out, err));
  }
}

TEST(
  PredictReplayTests,
  BackPctUnaffectedByEffLeadDrop
)
{
  // Unit walks steadily along +X and enters a cluster of stationary neighbors around beat 25
  // in mode 2 (`adaptiveCrowdHorizon`), forcing `effLead` to drop while truth keeps moving forward.
  STraceData trace;
  trace.header = MakeHeader();
  const SPredictMotion motion = MakeTankMotion(3.0f, true, 0.0f);
  const float step = 3.0f * kBeatSec;
  const float yaw = static_cast<float>(kPi * 0.5);

  for (std::int32_t b = 0; b < 60; ++b) {
    STraceBeat row;
    row.beat = b;
    row.ticked = true;
    if (b == 5) {
      row.commands.push_back(MakeMoveCmd(b, 1, {kUnit1}, 200.0f, 20.0f));
    }

    STraceUnitState mover;
    mover.id = kUnit1;
    const float x = b <= 5 ? 20.0f : 20.0f + step * static_cast<float>(b - 5);
    mover.at = MakePose(x, 0.0f, 20.0f, yaw);
    mover.hasCmd = (b >= 5);
    mover.hasMotion = (b == 0);
    mover.motion = motion;
    row.units.push_back(mover);

    // Place stationary neighbors straddling the mover's path around x = 27..30 (reached near beat 25..35).
    for (int i = 0; i < 4; ++i) {
      STraceUnitState n;
      n.id = kUnit1 + 10u + static_cast<std::uint32_t>(i);
      const float nx = 27.5f + static_cast<float>(i) * 1.2f;
      const float nz = (i % 2 == 0) ? 18.8f : 21.2f;
      n.at = MakePose(nx, 0.0f, nz, yaw);
      n.hasCmd = false;
      n.hasMotion = (b == 0);
      n.motion = motion;
      row.units.push_back(n);
    }
    trace.beats.push_back(std::move(row));
  }

  SReplayRunConfig cfg;
  cfg.mode = 2;
  cfg.pingMs = 300.0;
  cfg.jitterMs = 0.0;
  cfg.filterUnitId = kUnit1;
  cfg.dumpUnitId = kUnit1;
  cfg.dumpFromBeat = 0;
  cfg.dumpToBeat = 59;

  const SReplayResult res = RunPredictReplay(trace, cfg);
  ASSERT_GT(res.dump.size(), 20u);
  EXPECT_EQ(res.metrics.answerOrderLost, 0u);

  float maxLeadBefore = 0.0f;
  float minLeadAfter = std::numeric_limits<float>::max();
  for (const SDumpFrame& df : res.dump) {
    if (df.beat >= 10 && df.beat <= 20) {
      maxLeadBefore = std::max(maxLeadBefore, df.effLead);
    }
    if (df.beat >= 24 && df.beat <= 40) {
      minLeadAfter = std::min(minLeadAfter, df.effLead);
    }
  }
  EXPECT_GT(maxLeadBefore, minLeadAfter + 1.0f);
  EXPECT_DOUBLE_EQ(res.metrics.backPct, 0.0);
}

TEST(
  PredictReplayTests,
  EntityTargetFallbackUsedWhenTargetUndelivered
)
{
  const STempFile file("tgt_fallback.jsonl", BuildEntityTargetJsonl(/*deliverTgtBeforeSend=*/false, /*tgtDead=*/false));
  STraceData trace;
  std::string err;
  ASSERT_TRUE(LoadTraceJsonl(file.path.string(), trace, err)) << err;

  // Verify parsed fallback fields directly (note: `tgtExt` is currently unused/`(void)extent` in PredictReplayCore).
  bool foundCmd = false;
  for (const STraceBeat& b : trace.beats) {
    for (const STraceCommand& c : b.commands) {
      if (c.isIssue && c.ctype == kCmdAttack) {
        foundCmd = true;
        EXPECT_TRUE(c.hasTgtFallback);
        EXPECT_FLOAT_EQ(c.tgtP[0], 60.0f);
        EXPECT_FLOAT_EQ(c.tgtP[1], 0.0f);
        EXPECT_FLOAT_EQ(c.tgtP[2], 20.0f);
        EXPECT_FLOAT_EQ(c.tgtExt, 1.5f);
      }
    }
  }
  ASSERT_TRUE(foundCmd);

  SReplayRunConfig cfg;
  cfg.mode = 1;
  cfg.pingMs = 200.0;
  cfg.jitterMs = 0.0;
  cfg.dumpUnitId = kUnit1;
  cfg.dumpFromBeat = 0;
  cfg.dumpToBeat = 34;

  const SReplayResult res = RunPredictReplay(trace, cfg);
  EXPECT_EQ(res.metrics.answerOrderLost, 0u);

  bool sawFallbackGoal = false;
  bool movedTowardFallback = false;
  for (const SDumpFrame& df : res.dump) {
    if (df.hasGoal) {
      // Attack reach=4.0 stops 4 units short of target (60, 0, 20) -> goalX == 56.
      EXPECT_NEAR(df.goalX, 56.0f, 1e-2f);
      EXPECT_NEAR(df.goalZ, 20.0f, 1e-2f);
      sawFallbackGoal = true;
    }
    // Server stays stationary at x=20 for all beats, so any forward movement comes purely from prediction.
    if (df.beat >= 16 && df.shown.px > 20.5f) {
      movedTowardFallback = true;
    }
  }
  EXPECT_TRUE(sawFallbackGoal);
  EXPECT_TRUE(movedTowardFallback);
}

TEST(
  PredictReplayTests,
  EntityTargetDeliveredPriorityAndDeadFallback
)
{
  SReplayRunConfig cfg;
  cfg.mode = 1;
  cfg.pingMs = 200.0;
  cfg.jitterMs = 0.0;
  cfg.dumpUnitId = kUnit1;
  cfg.dumpFromBeat = 0;
  cfg.dumpToBeat = 34;

  // Live delivered target at (20, 0, 80) MUST override `tgtP` fallback (60, 0, 20).
  {
    const STempFile file("tgt_live.jsonl", BuildEntityTargetJsonl(/*deliverTgtBeforeSend=*/true, /*tgtDead=*/false));
    STraceData trace;
    std::string err;
    ASSERT_TRUE(LoadTraceJsonl(file.path.string(), trace, err)) << err;
    const SReplayResult res = RunPredictReplay(trace, cfg);
    EXPECT_EQ(res.metrics.answerOrderLost, 0u);
    bool sawDeliveredGoal = false;
    for (const SDumpFrame& df : res.dump) {
      if (df.hasGoal) {
        // Attack reach=4.0 stops 4 units short of live delivered target (20, 0, 80) -> goalZ == 76.
        EXPECT_NEAR(df.goalX, 20.0f, 1e-2f);
        EXPECT_NEAR(df.goalZ, 76.0f, 1e-2f);
        sawDeliveredGoal = true;
      }
    }
    EXPECT_TRUE(sawDeliveredGoal);
  }

  // Delivered target marked `dead=true` MUST fall back to `tgtP` (60, 0, 20) -> goalX == 56.
  {
    const STempFile file("tgt_dead.jsonl", BuildEntityTargetJsonl(/*deliverTgtBeforeSend=*/true, /*tgtDead=*/true));
    STraceData trace;
    std::string err;
    ASSERT_TRUE(LoadTraceJsonl(file.path.string(), trace, err)) << err;
    const SReplayResult res = RunPredictReplay(trace, cfg);
    EXPECT_EQ(res.metrics.answerOrderLost, 0u);
    bool sawFallbackGoal = false;
    for (const SDumpFrame& df : res.dump) {
      if (df.hasGoal) {
        EXPECT_NEAR(df.goalX, 56.0f, 1e-2f);
        EXPECT_NEAR(df.goalZ, 20.0f, 1e-2f);
        sawFallbackGoal = true;
      }
    }
    EXPECT_TRUE(sawFallbackGoal);
  }
}

TEST(
  PredictReplayTests,
  AnomalyEpisodesRankedAndAttributed
)
{
  // Two separated anomaly windows (> windowBeats=10 apart) on kUnit1 with turnRate=45 deg/s:
  // window 1 (beat 10): instant 180-deg yaw snap; window 2 (beat 35): instant 180-deg yaw snap + jump.
  STraceData trace;
  trace.header = MakeHeader();
  const SPredictMotion motion = MakeTankMotion(3.0f, true, 45.0f);
  float x = 20.0f;
  float yaw = static_cast<float>(kPi * 0.5);

  for (std::int32_t b = 0; b < 55; ++b) {
    STraceBeat row;
    row.beat = b;
    row.ticked = true;
    if (b == 5) {
      row.commands.push_back(MakeMoveCmd(b, 1, {kUnit1}, 120.0f, 20.0f));
    }
    if (b == 12) {
      yaw = static_cast<float>(-kPi * 0.5);
    } else if (b == 35) {
      yaw = static_cast<float>(kPi * 0.5);
      x += 6.0f; // unpredicted jump exceeding maxNormalStep -> higher severity episode
    }
    STraceUnitState u;
    u.id = kUnit1;
    u.at = MakePose(x, 0.0f, 20.0f, yaw);
    u.hasCmd = (b >= 5);
    u.hasMotion = (b == 0);
    u.motion = motion;
    row.units.push_back(u);
    trace.beats.push_back(std::move(row));
  }

  SReplayRunConfig cfg;
  cfg.mode = 0;
  cfg.pingMs = 0.0;
  cfg.jitterMs = 0.0;
  cfg.leadZero = true;
  cfg.windowBeats = 8;

  // Verify two separated anomaly episodes (> windowBeats=8 apart) with descending severity,
  // unit/command attribution, and real error/step/back counters. `COwnUnitPredictor` rate-limits
  // yaw strictly to `turnRateDegrees` (4.5 deg/beat), so `turnViolations` remains 0 even on a 180-deg flip.
  const SReplayResult res = RunPredictReplay(trace, cfg);
  ASSERT_GE(res.episodes.size(), 2u);
  EXPECT_EQ(res.metrics.turnViolations, 0u);
  EXPECT_EQ(res.metrics.answerOrderLost, 0u);

  double maxEpErr = 0.0;
  double maxEpStep = 0.0;
  std::uint64_t totalBack = 0;
  for (std::size_t i = 0; i < res.episodes.size(); ++i) {
    const SAnomalyEpisode& ep = res.episodes[i];
    EXPECT_EQ(ep.unitId, kUnit1);
    EXPECT_LE(ep.beatStart, ep.beatEnd);
    EXPECT_GT(ep.severity, 0.0);
    EXPECT_EQ(ep.lastCmdType, kCmdMove);
    maxEpErr = std::max(maxEpErr, ep.maxErr);
    maxEpStep = std::max(maxEpStep, ep.maxStep);
    totalBack += ep.backCount;
    if (i > 0u) {
      EXPECT_GE(res.episodes[i - 1u].severity, ep.severity);
    }
  }
  EXPECT_GT(maxEpErr, 1.0);
  EXPECT_GT(maxEpStep, 5.0);
  EXPECT_GT(totalBack, 0u);
}

TEST(
  PredictReplayTests,
  JsonlPathTgtDelAndJitterStability
)
{
  std::string jsonl;
  jsonl += "{\"t\":\"hdr\",\"army\":0,\"sources\":[0],\"mapX\":256,\"mapZ\":256,\"beatSec\":0.1}\n";
  const float yaw = static_cast<float>(kPi * 0.5);
  const float qw = std::cos(yaw * 0.5f);
  const float qy = std::sin(yaw * 0.5f);
  for (std::int32_t b = 0; b < 50; ++b) {
    jsonl += "{\"t\":\"beat\",\"b\":" + std::to_string(b) + ",\"ticked\":true,\"pausedBy\":-1}\n";
    const float x = b <= 5 ? 20.0f : 20.0f + 0.3f * static_cast<float>(b - 5);
    jsonl += "{\"t\":\"unit\",\"b\":" + std::to_string(b) + ",\"id\":" + std::to_string(kUnit1) + ",\"p\":[" +
      std::to_string(x) + ",0,20],\"q\":[" + std::to_string(qw) + ",0," + std::to_string(qy) +
      ",0],\"hasCmd\":" + (b >= 5 ? "true" : "false");
    if (b == 0) {
      jsonl += ",\"m\":{\"leads\":true,\"maxSpeed\":3,\"maxSpeedReverse\":0,\"backUpDistance\":0,"
               "\"rotatesOnSpot\":false,\"acceleration\":30,\"brake\":30,\"turnRateDegrees\":0,"
               "\"groundFollow\":true,\"hover\":false,\"airborne\":false,\"airMove\":0,\"airDamping\":0}";
    }
    jsonl += "}\n";
    if (b < 25) {
      jsonl += "{\"t\":\"unit\",\"b\":" + std::to_string(b) + ",\"id\":" + std::to_string(kUnit2) +
        ",\"p\":[40,0,40],\"q\":[1,0,0,0],\"hasCmd\":false";
      if (b == 0) {
        jsonl += ",\"m\":{\"leads\":true,\"maxSpeed\":3,\"maxSpeedReverse\":0,\"backUpDistance\":0,"
                 "\"rotatesOnSpot\":false,\"acceleration\":30,\"brake\":30,\"turnRateDegrees\":0,"
                 "\"groundFollow\":true,\"hover\":false,\"airborne\":false,\"airMove\":0,\"airDamping\":0}";
      }
      jsonl += "}\n";
    }
    if (b == 5) {
      jsonl += "{\"t\":\"cmd\",\"b\":5,\"seq\":1,\"kind\":\"issue\",\"ctype\":2,\"clear\":true,"
               "\"tgtType\":2,\"tgtId\":0,\"p\":[100,0,20],\"bpExt\":0,\"ids\":[" +
        std::to_string(kUnit1) + "]}\n";
      jsonl += "{\"t\":\"path\",\"b\":5,\"id\":" + std::to_string(kUnit1) + ",\"pts\":[[160,80],[400,80]]}\n";
      jsonl += "{\"t\":\"tgt\",\"b\":5,\"id\":" + std::to_string(kTargetEntityId) +
        ",\"p\":[50,0,20],\"ext\":1.0,\"dead\":false}\n";
    } else if (b == 20) {
      jsonl += "{\"t\":\"path\",\"b\":20,\"id\":" + std::to_string(kUnit1) + ",\"pts\":[]}\n";
      jsonl += "{\"t\":\"tgt\",\"b\":20,\"id\":" + std::to_string(kTargetEntityId) +
        ",\"p\":[50,0,20],\"ext\":1.0,\"dead\":true}\n";
    } else if (b == 25) {
      jsonl += "{\"t\":\"del\",\"b\":25,\"ids\":[" + std::to_string(kUnit2) + "]}\n";
    } else if (b == 35) {
      jsonl += "{\"t\":\"cmd\",\"b\":35,\"seq\":2,\"kind\":\"issue\",\"ctype\":1,\"clear\":true,\"ids\":[" +
        std::to_string(kUnit1) + "]}\n";
    }
  }

  const STempFile file("path_tgt_del_jitter.jsonl", jsonl);
  STraceData trace;
  std::string err;
  ASSERT_TRUE(LoadTraceJsonl(file.path.string(), trace, err)) << err;
  ASSERT_EQ(trace.beats.size(), 50u);

  // Verify parsed `path` (non-empty and empty), `tgt` (live and dead), and `del`.
  ASSERT_EQ(trace.beats[5].paths.size(), 1u);
  EXPECT_EQ(trace.beats[5].paths[0].id, kUnit1);
  ASSERT_EQ(trace.beats[5].paths[0].pts.size(), 2u);
  EXPECT_EQ(trace.beats[5].paths[0].pts[0][0], 160);
  EXPECT_EQ(trace.beats[5].paths[0].pts[0][1], 80);
  ASSERT_EQ(trace.beats[20].paths.size(), 1u);
  EXPECT_TRUE(trace.beats[20].paths[0].pts.empty());

  ASSERT_EQ(trace.beats[5].targets.size(), 1u);
  EXPECT_FALSE(trace.beats[5].targets[0].dead);
  ASSERT_EQ(trace.beats[20].targets.size(), 1u);
  EXPECT_TRUE(trace.beats[20].targets[0].dead);

  ASSERT_EQ(trace.beats[25].deletedIds.size(), 1u);
  EXPECT_EQ(trace.beats[25].deletedIds[0], kUnit2);

  SReplayRunConfig cfg;
  cfg.mode = 2;
  cfg.pingMs = 200.0;
  cfg.jitterMs = 40.0;
  cfg.seed = 123;

  const SReplayResult res = RunPredictReplay(trace, cfg);
  EXPECT_EQ(res.metrics.answerOrderLost, 0u);
  EXPECT_GT(res.metrics.samples, 20u);
  EXPECT_TRUE(std::isfinite(res.metrics.errDrawnMean));
  EXPECT_TRUE(std::isfinite(res.metrics.errDrawnMax));
  EXPECT_TRUE(std::isfinite(res.metrics.effectiveLeadMean));
}

TEST(
  PredictReplayTests,
  TransportUnloadAndIdReuseNoFakeErrorOrStep
)
{
  STraceData trace;
  trace.header.army = 0;
  trace.header.sources = {0};
  trace.header.mapX = 512.0f;
  trace.header.mapZ = 512.0f;
  trace.header.beatSec = kBeatSec;

  SPredictMotion ledMotion{};
  ledMotion.leads = true;
  ledMotion.maxSpeed = 3.0f;
  ledMotion.acceleration = 30.0f;
  ledMotion.brake = 30.0f;
  ledMotion.turnRateDegrees = 180.0f;
  ledMotion.groundFollow = true;

  SPredictMotion unledMotion = ledMotion;
  unledMotion.leads = false;

  for (std::int32_t b = 0; b < 50; ++b) {
    STraceBeat beat;
    beat.beat = b;
    beat.ticked = true;
    beat.pausedBy = -1;

    // kUnit1: loaded onto a transport at beat 10, flown +300 units, unloaded at beat 30.
    {
      STraceUnitState u;
      u.id = kUnit1;
      u.at.qw = 1.0f;
      u.at.pz = 40.0f;
      if (b < 10) {
        u.at.px = 20.0f;
        u.hasMotion = (b == 0);
        u.motion = ledMotion;
      } else if (b < 30) {
        u.at.px = 20.0f + 15.0f * static_cast<float>(b - 10);
        u.hasMotion = (b == 10);
        u.motion = unledMotion;
      } else {
        u.at.px = 320.0f;
        u.hasMotion = (b == 30);
        u.motion = ledMotion;
      }
      beat.units.push_back(u);
    }

    // kUnit2: deleted at beat 15, then its ID is reused +300 units away at beat 25.
    if (b < 15) {
      STraceUnitState u;
      u.id = kUnit2;
      u.at.qw = 1.0f;
      u.at.px = 50.0f;
      u.at.pz = 100.0f;
      u.hasMotion = (b == 0);
      u.motion = ledMotion;
      beat.units.push_back(u);
    } else if (b == 15) {
      beat.deletedIds.push_back(kUnit2);
    } else if (b >= 25) {
      STraceUnitState u;
      u.id = kUnit2;
      u.at.qw = 1.0f;
      u.at.px = 350.0f;
      u.at.pz = 100.0f;
      u.hasMotion = (b == 25);
      u.motion = ledMotion;
      beat.units.push_back(u);
    }

    trace.beats.push_back(std::move(beat));
  }

  SReplayRunConfig cfg;
  cfg.mode = 0;
  cfg.pingMs = 0.0;
  cfg.jitterMs = 0.0;
  cfg.leadZero = true;

  const SReplayResult res = RunPredictReplay(trace, cfg);
  EXPECT_EQ(res.metrics.answerOrderLost, 0u);
  EXPECT_LT(res.metrics.errDrawnMax, 0.05);
  EXPECT_LT(res.metrics.maxStep, 1.0);
  EXPECT_TRUE(res.episodes.empty());
}

TEST(
  PredictReplayTests,
  APauseIsNotGameTime
)
{
  const STraceData plain = BuildTurnStopPauseTrace(false);
  SReplayRunConfig cfg;
  cfg.pingMs = 200.0;
  const SReplayResult expected = RunPredictReplay(plain, cfg);
  ASSERT_GT(expected.metrics.moveReactCount, 0u);
  ASSERT_GT(expected.metrics.stopReactCount, 0u);

  // The orders of beats 40 and 70 are sent a beat earlier: a pause at the order's beat has it sent in the pause, one a
  // beat later right before it.
  for (const std::int32_t at : {40, 41, 70, 71}) {
    const SReplayResult res = RunPredictReplay(WithPause(plain, at, 20), cfg);
    EXPECT_EQ(res.metrics.samples, expected.metrics.samples) << "pause at " << at;
    EXPECT_EQ(res.metrics.moveReactCount, expected.metrics.moveReactCount) << "pause at " << at;
    EXPECT_EQ(res.metrics.stopReactCount, expected.metrics.stopReactCount) << "pause at " << at;
    EXPECT_NEAR(res.metrics.moveReactP50Beats, expected.metrics.moveReactP50Beats, 1.0) << "pause at " << at;
    EXPECT_NEAR(res.metrics.moveReactP95Beats, expected.metrics.moveReactP95Beats, 1.0) << "pause at " << at;
    EXPECT_NEAR(res.metrics.stopReactP50Beats, expected.metrics.stopReactP50Beats, 1.0) << "pause at " << at;
    EXPECT_NEAR(res.metrics.stopReactP95Beats, expected.metrics.stopReactP95Beats, 1.0) << "pause at " << at;
    // A Stop given while the game stands finds its unit already drawn past where it comes to rest: an overshoot the
    // game without a pause does not have.
    if (at != 70) {
      EXPECT_NEAR(res.metrics.stopOvershootMean, expected.metrics.stopOvershootMean, 0.05) << "pause at " << at;
    }
  }

  // A unit that brakes over ten beats: a pause while it does is not where it came to rest.
  const STraceData braking = BuildBrakingStopTrace();
  const SReplayResult rest = RunPredictReplay(braking, cfg);
  ASSERT_GT(rest.metrics.stopReactCount, 0u);
  for (const std::int32_t at : {71, 73}) {
    const SReplayResult res = RunPredictReplay(WithPause(braking, at, 20), cfg);
    EXPECT_EQ(res.metrics.stopReactCount, rest.metrics.stopReactCount) << "pause at " << at;
    EXPECT_NEAR(res.metrics.stopOvershootMean, rest.metrics.stopOvershootMean, 0.05) << "pause at " << at;
  }
}
