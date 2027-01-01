// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "PredictReplayCore.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <fstream>
#include <limits>
#include <map>
#include <numbers>
#include <optional>
#include <random>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "remote/client/DisplayClock.h"
#include "remote/wire/PathLane.h"

namespace scfa::predict_replay
{
  namespace
  {
    using remote::client::CDisplayClock;
    using remote::client::CGameTick;
    using remote::client::CInterpBuffer;
    using remote::client::COwnUnitPredictor;
    using remote::client::EBeatKind;
    using remote::client::SBeatStamp;
    using remote::client::SPredictConfig;
    using remote::client::SPredictMotion;
    using remote::client::SSynthTransform;

    constexpr double kPi = std::numbers::pi_v<double>;
    constexpr double kRadToDeg = 180.0 / kPi;
    /**
     * Matches `DisplayModel.cpp` / `wld_SkewRateAdjustBase` / `wld_SkewRateAdjustMax`.
     */
    constexpr double kSkewBase = 1.03;
    constexpr double kSkewMax = 1.15;
    /**
     * Matches `NetworkSimDriver.h:372` and `NetworkSimDriver.cpp:906-907`.
     */
    constexpr std::size_t kLeadWindow = 32;
    constexpr std::int32_t kLeadSettleTicks = 5;
    constexpr std::int32_t kLeadFarBeats = 3;

    /**
     * Numeric enum values matching `src/moho/command/SSTICommandIssueData.h` and `src/moho/ai/EAiTargetType.h`.
     */
    constexpr std::int32_t kTargetEntity = 0x1;
    constexpr std::int32_t kTargetGround = 0x2;

    constexpr std::int32_t kCmdStop = 0x1;
    constexpr std::int32_t kCmdMove = 0x2;
    constexpr std::int32_t kCmdFormMove = 0x4;
    constexpr std::int32_t kCmdBuildMobile = 0x8;
    constexpr std::int32_t kCmdAttack = 0xA;
    constexpr std::int32_t kCmdFormAttack = 0xB;
    constexpr std::int32_t kCmdPatrol = 0x10;
    constexpr std::int32_t kCmdFormPatrol = 0x12;
    constexpr std::int32_t kCmdReclaim = 0x13;
    constexpr std::int32_t kCmdRepair = 0x14;
    constexpr std::int32_t kCmdCapture = 0x15;
    constexpr std::int32_t kCmdAggressiveMove = 0x23;
    constexpr std::int32_t kCmdFormAggressiveMove = 0x24;

    /**
     * Reaction & artifact thresholds (documented here for reproducibility).
     * - Move reaction: from command send time `S` to first advancing display tick where a stationary unit
     *   (`baseSpeed < 0.05 u/beat`) moves >= 0.08 u or turns >= 5 deg toward the target, or an already-moving
     *   unit changes velocity vector by >= max(0.05, 0.2 * baseSpeed) or turns >= 8 deg toward the target.
     * - Stop reaction: for units moving at >= 0.05 u/beat at send time `S`, first advancing display tick where
     *   displayed speed drops to <= 0.75 * baseSpeed (or < 0.02 u/beat).
     * - Slide: strictly `groundFollow && !hover && !reversing` with step >= 0.03 u and |angle(step, fwd)| > 20 deg.
     * - Back: step >= 0.03 u moving opposite to truth velocity (`dot < -0.2`) or reversing direction against prior
     *   displayed step (`dot < -0.3`) while truth did not reverse.
     * - Turn violation: strictly `turnRateDegrees > 0` with `|dYawDeg| > turnRate * dt + 0.5 deg`.
     */
    constexpr double kStationarySpeed = 0.05;
    constexpr double kMoveReactDisp = 0.08;
    constexpr double kMoveReactYawDeg = 5.0;
    constexpr double kMoveRedirectYawDeg = 8.0;
    constexpr double kStopReactFactor = 0.75;
    constexpr double kStopRestSpeed = 0.02;
    constexpr double kReactTimeoutBeats = 30.0;
    constexpr double kMinArtifactStep = 0.03;
    constexpr double kSlideAngleDeg = 20.0;
    constexpr double kTurnToleranceDeg = 0.5;
    constexpr double kTeleportDist = 50.0;

    [[nodiscard]] bool IsApproachCmd(
      const std::int32_t ctype
    ) noexcept
    {
      return ctype == kCmdAttack || ctype == kCmdFormAttack || ctype == kCmdBuildMobile || ctype == kCmdReclaim ||
        ctype == kCmdRepair || ctype == kCmdCapture;
    }

    // --- Minimal dependency-free JSONL parser ------------------------------------------------

    [[nodiscard]] int Base64Value(
      const unsigned char c
    ) noexcept
    {
      if (c >= 'A' && c <= 'Z') {
        return c - 'A';
      }
      if (c >= 'a' && c <= 'z') {
        return c - 'a' + 26;
      }
      if (c >= '0' && c <= '9') {
        return c - '0' + 52;
      }
      if (c == '+') {
        return 62;
      }
      if (c == '/') {
        return 63;
      }
      return -1;
    }

    [[nodiscard]] bool DecodeBase64(
      const std::string_view input,
      std::vector<std::uint8_t>& out
    )
    {
      out.clear();
      if (input.empty()) {
        return true;
      }
      out.reserve((input.size() / 4u) * 3u);
      std::uint32_t buf = 0;
      int bits = 0;
      for (const char ch : input) {
        if (ch == '=') {
          break;
        }
        const int v = Base64Value(static_cast<unsigned char>(ch));
        if (v < 0) {
          if (ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n') {
            continue;
          }
          return false;
        }
        buf = (buf << 6u) | static_cast<std::uint32_t>(v);
        bits += 6;
        if (bits >= 8) {
          bits -= 8;
          out.push_back(static_cast<std::uint8_t>((buf >> static_cast<unsigned>(bits)) & 0xFFu));
        }
      }
      return true;
    }

    void AppendUtf8(
      std::string& out,
      const std::uint32_t cp
    )
    {
      if (cp <= 0x7Fu) {
        out.push_back(static_cast<char>(cp));
      } else if (cp <= 0x7FFu) {
        out.push_back(static_cast<char>(0xC0u | (cp >> 6u)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
      } else if (cp <= 0xFFFFu) {
        out.push_back(static_cast<char>(0xE0u | (cp >> 12u)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6u) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
      } else {
        out.push_back(static_cast<char>(0xF0u | (cp >> 18u)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 12u) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6u) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
      }
    }

    class CJsonCursor
    {
    public:
      explicit CJsonCursor(
        const std::string_view text
      ) noexcept
        : mText(text)
      {}

      void SkipWs() noexcept
      {
        while (mPos < mText.size()) {
          const char c = mText[mPos];
          if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
            ++mPos;
          } else {
            break;
          }
        }
      }

      [[nodiscard]] char Peek() noexcept
      {
        SkipWs();
        return mPos < mText.size() ? mText[mPos] : '\0';
      }

      [[nodiscard]] bool Consume(
        const char expected
      ) noexcept
      {
        SkipWs();
        if (mPos < mText.size() && mText[mPos] == expected) {
          ++mPos;
          return true;
        }
        return false;
      }

      [[nodiscard]] bool ParseString(
        std::string& out
      )
      {
        out.clear();
        if (!Consume('"')) {
          return false;
        }
        while (mPos < mText.size()) {
          const char c = mText[mPos++];
          if (c == '"') {
            return true;
          }
          if (c == '\\') {
            if (mPos >= mText.size()) {
              return false;
            }
            const char e = mText[mPos++];
            switch (e) {
            case '"':
            case '\\':
            case '/':
              out.push_back(e);
              break;
            case 'b':
              out.push_back('\b');
              break;
            case 'f':
              out.push_back('\f');
              break;
            case 'n':
              out.push_back('\n');
              break;
            case 'r':
              out.push_back('\r');
              break;
            case 't':
              out.push_back('\t');
              break;
            case 'u': {
              if (mPos + 4u > mText.size()) {
                return false;
              }
              std::uint32_t code = 0;
              const auto res = std::from_chars(mText.data() + mPos, mText.data() + mPos + 4u, code, 16);
              if (res.ec != std::errc{}) {
                return false;
              }
              mPos += 4u;
              AppendUtf8(out, code);
              break;
            }
            default:
              return false;
            }
          } else {
            out.push_back(c);
          }
        }
        return false;
      }

      [[nodiscard]] bool ParseBool(
        bool& out
      ) noexcept
      {
        SkipWs();
        if (mText.substr(mPos, 4u) == "true") {
          mPos += 4u;
          out = true;
          return true;
        }
        if (mText.substr(mPos, 5u) == "false") {
          mPos += 5u;
          out = false;
          return true;
        }
        return false;
      }

      [[nodiscard]] bool ParseNull() noexcept
      {
        SkipWs();
        if (mText.substr(mPos, 4u) == "null") {
          mPos += 4u;
          return true;
        }
        return false;
      }

      [[nodiscard]] bool ParseDouble(
        double& out
      ) noexcept
      {
        SkipWs();
        const std::size_t start = mPos;
        if (mPos < mText.size() && mText[mPos] == '-') {
          ++mPos;
        }
        while (mPos < mText.size() && mText[mPos] >= '0' && mText[mPos] <= '9') {
          ++mPos;
        }
        if (mPos < mText.size() && mText[mPos] == '.') {
          ++mPos;
          while (mPos < mText.size() && mText[mPos] >= '0' && mText[mPos] <= '9') {
            ++mPos;
          }
        }
        if (mPos < mText.size() && (mText[mPos] == 'e' || mText[mPos] == 'E')) {
          ++mPos;
          if (mPos < mText.size() && (mText[mPos] == '+' || mText[mPos] == '-')) {
            ++mPos;
          }
          while (mPos < mText.size() && mText[mPos] >= '0' && mText[mPos] <= '9') {
            ++mPos;
          }
        }
        if (mPos == start) {
          return false;
        }
        std::string tmp(mText.substr(start, mPos - start));
        char* endPtr = nullptr;
        out = std::strtod(tmp.c_str(), &endPtr);
        return endPtr == tmp.c_str() + tmp.size();
      }

      [[nodiscard]] bool ParseFloat(
        float& out
      ) noexcept
      {
        double v = 0.0;
        if (!ParseDouble(v)) {
          return false;
        }
        out = static_cast<float>(v);
        return true;
      }

      [[nodiscard]] bool ParseInt64(
        std::int64_t& out
      ) noexcept
      {
        SkipWs();
        const std::size_t start = mPos;
        if (mPos < mText.size() && mText[mPos] == '-') {
          ++mPos;
        }
        while (mPos < mText.size() && mText[mPos] >= '0' && mText[mPos] <= '9') {
          ++mPos;
        }
        if (mPos == start) {
          return false;
        }
        const auto res = std::from_chars(mText.data() + start, mText.data() + mPos, out, 10);
        return res.ec == std::errc{} && res.ptr == mText.data() + mPos;
      }

      [[nodiscard]] bool ParseUInt64(
        std::uint64_t& out
      ) noexcept
      {
        SkipWs();
        const std::size_t start = mPos;
        while (mPos < mText.size() && mText[mPos] >= '0' && mText[mPos] <= '9') {
          ++mPos;
        }
        if (mPos == start) {
          return false;
        }
        const auto res = std::from_chars(mText.data() + start, mText.data() + mPos, out, 10);
        return res.ec == std::errc{} && res.ptr == mText.data() + mPos;
      }

      [[nodiscard]] bool ParseInt32(
        std::int32_t& out
      ) noexcept
      {
        std::int64_t v = 0;
        if (!ParseInt64(v)) {
          return false;
        }
        if (v < std::numeric_limits<std::int32_t>::min() || v > std::numeric_limits<std::int32_t>::max()) {
          return false;
        }
        out = static_cast<std::int32_t>(v);
        return true;
      }

      [[nodiscard]] bool ParseUInt32(
        std::uint32_t& out
      ) noexcept
      {
        std::uint64_t v = 0;
        if (!ParseUInt64(v)) {
          return false;
        }
        if (v > std::numeric_limits<std::uint32_t>::max()) {
          return false;
        }
        out = static_cast<std::uint32_t>(v);
        return true;
      }

      [[nodiscard]] bool SkipValue(
        const int depth = 0
      )
      {
        if (depth > 64) {
          return false;
        }
        const char c = Peek();
        if (c == '"') {
          std::string dummy;
          return ParseString(dummy);
        }
        if (c == 't' || c == 'f') {
          bool dummy = false;
          return ParseBool(dummy);
        }
        if (c == 'n') {
          return ParseNull();
        }
        if (c == '[') {
          ++mPos;
          if (Consume(']')) {
            return true;
          }
          for (;;) {
            if (!SkipValue(depth + 1)) {
              return false;
            }
            if (Consume(',')) {
              continue;
            }
            return Consume(']');
          }
        }
        if (c == '{') {
          ++mPos;
          if (Consume('}')) {
            return true;
          }
          std::string key;
          for (;;) {
            if (!ParseString(key) || !Consume(':') || !SkipValue(depth + 1)) {
              return false;
            }
            if (Consume(',')) {
              continue;
            }
            return Consume('}');
          }
        }
        double dummy = 0.0;
        return ParseDouble(dummy);
      }

      template <typename Fn>
      [[nodiscard]] bool ForEachObjectField(
        Fn&& fn
      )
      {
        if (!Consume('{')) {
          return false;
        }
        if (Consume('}')) {
          return true;
        }
        std::string key;
        for (;;) {
          if (!ParseString(key) || !Consume(':')) {
            return false;
          }
          if (!fn(key)) {
            return false;
          }
          if (Consume(',')) {
            continue;
          }
          return Consume('}');
        }
      }

      template <typename Fn>
      [[nodiscard]] bool ForEachArrayItem(
        Fn&& fn
      )
      {
        if (!Consume('[')) {
          return false;
        }
        if (Consume(']')) {
          return true;
        }
        for (;;) {
          if (!fn()) {
            return false;
          }
          if (Consume(',')) {
            continue;
          }
          return Consume(']');
        }
      }

    private:
      std::string_view mText;
      std::size_t mPos = 0;
    };

    [[nodiscard]] bool ParseVec3(
      CJsonCursor& c,
      std::array<float, 3>& out
    )
    {
      int idx = 0;
      return c.ForEachArrayItem([&]() {
        float v = 0.0f;
        if (!c.ParseFloat(v) || idx >= 3) {
          return false;
        }
        out[static_cast<std::size_t>(idx++)] = v;
        return true;
      }) &&
        idx == 3;
    }

    [[nodiscard]] bool ParseQuatWXYZ(
      CJsonCursor& c,
      SSynthTransform& out
    )
    {
      std::array<float, 4> q{1.0f, 0.0f, 0.0f, 0.0f};
      int idx = 0;
      if (
        !c.ForEachArrayItem([&]() {
        float v = 0.0f;
        if (!c.ParseFloat(v) || idx >= 4) {
          return false;
        }
        q[static_cast<std::size_t>(idx++)] = v;
        return true;
      }) ||
        idx != 4
      ) {
        return false;
      }
      out.qw = q[0];
      out.qx = q[1];
      out.qy = q[2];
      out.qz = q[3];
      return true;
    }

    [[nodiscard]] bool ParseMotion(
      CJsonCursor& c,
      SPredictMotion& m
    )
    {
      return c.ForEachObjectField([&](const std::string& k) {
        if (k == "leads") {
          return c.ParseBool(m.leads);
        }
        if (k == "maxSpeed") {
          return c.ParseFloat(m.maxSpeed);
        }
        if (k == "maxSpeedReverse") {
          return c.ParseFloat(m.maxSpeedReverse);
        }
        if (k == "backUpDistance") {
          return c.ParseFloat(m.backUpDistance);
        }
        if (k == "rotatesOnSpot") {
          return c.ParseBool(m.rotatesOnSpot);
        }
        if (k == "acceleration") {
          return c.ParseFloat(m.acceleration);
        }
        if (k == "brake") {
          return c.ParseFloat(m.brake);
        }
        if (k == "turnRateDegrees") {
          return c.ParseFloat(m.turnRateDegrees);
        }
        if (k == "turnRadius") {
          return c.ParseFloat(m.turnRadius);
        }
        if (k == "groundFollow") {
          return c.ParseBool(m.groundFollow);
        }
        if (k == "hover") {
          return c.ParseBool(m.hover);
        }
        if (k == "airborne") {
          return c.ParseBool(m.airborne);
        }
        if (k == "airMove") {
          return c.ParseFloat(m.airMove);
        }
        if (k == "airDamping") {
          return c.ParseFloat(m.airDamping);
        }
        if (k == "onGround") {
          return c.ParseBool(m.onGround);
        }
        if (k == "floats") {
          return c.ParseBool(m.floats);
        }
        if (k == "idle") {
          return c.ParseBool(m.idle);
        }
        if (k == "waits") {
          return c.ParseBool(m.waits);
        }
        if (k == "steered") {
          return c.ParseBool(m.steered);
        }
        if (k == "facesSlowly") {
          return c.ParseBool(m.facesSlowly);
        }
        if (k == "wideTurns") {
          return c.ParseBool(m.wideTurns);
        }
        if (k == "steerForce") {
          return c.ParseFloat(m.steerForce);
        }
        if (k == "turnFacingDegrees") {
          return c.ParseFloat(m.turnFacingDegrees);
        }
        if (k == "rotateOnSpotBelow") {
          return c.ParseFloat(m.rotateOnSpotBelow);
        }
        if (k == "fullSpeed") {
          return c.ParseFloat(m.fullSpeed);
        }
        if (k == "hardestBrake") {
          return c.ParseFloat(m.hardestBrake);
        }
        if (k == "sizeX") {
          return c.ParseInt32(m.sizeX);
        }
        if (k == "sizeZ") {
          return c.ParseInt32(m.sizeZ);
        }
        return c.SkipValue();
      });
    }

    [[nodiscard]] STraceBeat& EnsureBeat(
      STraceData& data,
      std::unordered_map<std::int32_t, std::size_t>& indexByBeat,
      const std::int32_t beat
    )
    {
      const auto found = indexByBeat.find(beat);
      if (found != indexByBeat.end()) {
        return data.beats[found->second];
      }
      const std::size_t idx = data.beats.size();
      STraceBeat row;
      row.beat = beat;
      data.beats.push_back(std::move(row));
      indexByBeat.emplace(beat, idx);
      return data.beats.back();
    }

    // --- Math & quaternion helpers -----------------------------------------------------------

    [[nodiscard]] double Dist3D(
      const SSynthTransform& a,
      const SSynthTransform& b
    ) noexcept
    {
      const double dx = static_cast<double>(a.px) - b.px;
      const double dy = static_cast<double>(a.py) - b.py;
      const double dz = static_cast<double>(a.pz) - b.pz;
      return std::sqrt(dx * dx + dy * dy + dz * dz);
    }

    [[nodiscard]] SSynthTransform LerpSlerp(
      const SSynthTransform& a,
      const SSynthTransform& b,
      const double t
    ) noexcept
    {
      if (t <= 0.0) {
        return a;
      }
      if (t >= 1.0) {
        return b;
      }
      SSynthTransform out;
      out.px = static_cast<float>(a.px + (b.px - a.px) * t);
      out.py = static_cast<float>(a.py + (b.py - a.py) * t);
      out.pz = static_cast<float>(a.pz + (b.pz - a.pz) * t);

      double aw = a.qw, ax = a.qx, ay = a.qy, az = a.qz;
      double bw = b.qw, bx = b.qx, by = b.qy, bz = b.qz;
      double dot = aw * bw + ax * bx + ay * by + az * bz;
      if (dot < 0.0) {
        dot = -dot;
        bw = -bw;
        bx = -bx;
        by = -by;
        bz = -bz;
      }
      double rw, rx, ry, rz;
      if (dot > 0.9995) {
        rw = aw + (bw - aw) * t;
        rx = ax + (bx - ax) * t;
        ry = ay + (by - ay) * t;
        rz = az + (bz - az) * t;
      } else {
        const double theta0 = std::acos(std::clamp(dot, -1.0, 1.0));
        const double theta = theta0 * t;
        const double sinTheta0 = std::sin(theta0);
        const double s0 = std::cos(theta) - dot * std::sin(theta) / sinTheta0;
        const double s1 = std::sin(theta) / sinTheta0;
        rw = s0 * aw + s1 * bw;
        rx = s0 * ax + s1 * bx;
        ry = s0 * ay + s1 * by;
        rz = s0 * az + s1 * bz;
      }
      const double norm = std::sqrt(rw * rw + rx * rx + ry * ry + rz * rz);
      if (norm > 1e-12 && std::isfinite(norm)) {
        out.qw = static_cast<float>(rw / norm);
        out.qx = static_cast<float>(rx / norm);
        out.qy = static_cast<float>(ry / norm);
        out.qz = static_cast<float>(rz / norm);
      } else {
        out.qw = 1.0f;
        out.qx = 0.0f;
        out.qy = 0.0f;
        out.qz = 0.0f;
      }
      return out;
    }

    /**
     * Forward XZ vector from quaternion (w, x, y, z) matching Moho/FA (+Z forward).
     */
    [[nodiscard]] std::array<double, 2> ForwardXZ(
      const SSynthTransform& at
    ) noexcept
    {
      const double x = 2.0 * (static_cast<double>(at.qx) * at.qz + static_cast<double>(at.qw) * at.qy);
      const double z = 1.0 - 2.0 * (static_cast<double>(at.qx) * at.qx + static_cast<double>(at.qy) * at.qy);
      const double len = std::sqrt(x * x + z * z);
      if (len < 1e-6) {
        return {0.0, 1.0};
      }
      return {x / len, z / len};
    }

    [[nodiscard]] double YawDeg(
      const SSynthTransform& at
    ) noexcept
    {
      const auto f = ForwardXZ(at);
      return std::atan2(f[0], f[1]) * kRadToDeg;
    }

    [[nodiscard]] double WrapAngleDeg(
      double deg
    ) noexcept
    {
      while (deg > 180.0) {
        deg -= 360.0;
      }
      while (deg < -180.0) {
        deg += 360.0;
      }
      return deg;
    }

    [[nodiscard]] double Percentile(
      std::vector<double> values,
      const double q
    )
    {
      if (values.empty()) {
        return 0.0;
      }
      std::sort(values.begin(), values.end());
      const double idx = std::clamp(q, 0.0, 1.0) * static_cast<double>(values.size());
      const std::size_t pos = std::min(values.size() - 1u, static_cast<std::size_t>(idx));
      return values[pos];
    }

    [[nodiscard]] double Mean(
      const std::vector<double>& values
    ) noexcept
    {
      if (values.empty()) {
        return 0.0;
      }
      double sum = 0.0;
      for (const double v : values) {
        sum += v;
      }
      return sum / static_cast<double>(values.size());
    }

    [[nodiscard]] float SampleHeightmap(
      const STraceHeader& hdr,
      const float x,
      const float z
    ) noexcept
    {
      if (hdr.hmapW <= 0 || hdr.hmapH <= 0 || hdr.hmap.empty()) {
        return 0.0f;
      }
      const float maxX = hdr.mapX > 0.0f ? hdr.mapX : static_cast<float>(std::max(1, hdr.hmapW - 1));
      const float maxZ = hdr.mapZ > 0.0f ? hdr.mapZ : static_cast<float>(std::max(1, hdr.hmapH - 1));
      const float u = std::clamp(x / maxX * static_cast<float>(hdr.hmapW - 1), 0.0f, static_cast<float>(hdr.hmapW - 1));
      const float v = std::clamp(z / maxZ * static_cast<float>(hdr.hmapH - 1), 0.0f, static_cast<float>(hdr.hmapH - 1));
      const int x0 = static_cast<int>(std::floor(u));
      const int z0 = static_cast<int>(std::floor(v));
      const int x1 = std::min(x0 + 1, hdr.hmapW - 1);
      const int z1 = std::min(z0 + 1, hdr.hmapH - 1);
      const float tx = u - static_cast<float>(x0);
      const float tz = v - static_cast<float>(z0);
      const auto at = [&](const int gx, const int gz) {
        return hdr
          .hmap[static_cast<std::size_t>(gz) * static_cast<std::size_t>(hdr.hmapW) + static_cast<std::size_t>(gx)];
      };
      const float h00 = at(x0, z0);
      const float h10 = at(x1, z0);
      const float h01 = at(x0, z1);
      const float h11 = at(x1, z1);
      const float hx0 = h00 + (h10 - h00) * tx;
      const float hx1 = h01 + (h11 - h01) * tx;
      return hx0 + (hx1 - hx0) * tz;
    }

    // --- Ground-truth timeline ---------------------------------------------------------------

    struct STruthPoint
    {
      std::int32_t beat = 0;
      SSynthTransform at;
      SPredictMotion motion{};
      bool hasCmd = false;
      bool dead = false;
    };

    using TruthTimeline = std::unordered_map<std::uint32_t, std::vector<STruthPoint>>;

    [[nodiscard]] TruthTimeline BuildTruthTimeline(
      const STraceData& trace
    )
    {
      TruthTimeline timeline;
      std::unordered_map<std::uint32_t, STruthPoint> last;
      for (const STraceBeat& b : trace.beats) {
        for (const STraceUnitState& u : b.units) {
          STruthPoint pt;
          const auto prev = last.find(u.id);
          if (prev != last.end()) {
            pt = prev->second;
          }
          pt.beat = b.beat;
          pt.at = u.at;
          pt.hasCmd = u.hasCmd;
          if (u.hasMotion) {
            pt.motion = u.motion;
          }
          pt.dead = false;
          last[u.id] = pt;
          timeline[u.id].push_back(pt);
        }
        for (const std::uint32_t delId : b.deletedIds) {
          const auto prev = last.find(delId);
          if (prev != last.end()) {
            STruthPoint pt = prev->second;
            pt.beat = b.beat;
            pt.dead = true;
            last[delId] = pt;
            timeline[delId].push_back(pt);
          }
        }
      }
      return timeline;
    }

    [[nodiscard]] bool SampleTruthInt(
      const TruthTimeline& timeline,
      const std::uint32_t id,
      const std::int32_t beat,
      STruthPoint& out
    ) noexcept
    {
      const auto found = timeline.find(id);
      if (found == timeline.end() || found->second.empty()) {
        return false;
      }
      const auto& vec = found->second;
      const auto it = std::upper_bound(vec.begin(), vec.end(), beat, [](const std::int32_t b, const STruthPoint& p) {
        return b < p.beat;
      });
      if (it == vec.begin()) {
        return false;
      }
      const STruthPoint& p = *std::prev(it);
      if (p.dead) {
        return false;
      }
      out = p;
      return true;
    }

    [[nodiscard]] bool SampleTruth(
      const TruthTimeline& timeline,
      const std::uint32_t id,
      const double beatF,
      STruthPoint& out
    ) noexcept
    {
      const auto b0 = static_cast<std::int32_t>(std::floor(beatF));
      const auto b1 = static_cast<std::int32_t>(std::ceil(beatF));
      STruthPoint p0;
      if (!SampleTruthInt(timeline, id, b0, p0)) {
        return false;
      }
      if (b1 == b0) {
        out = p0;
        return true;
      }
      const double frac = beatF - static_cast<double>(b0);
      STruthPoint p1;
      if (!SampleTruthInt(timeline, id, b1, p1)) {
        out = p0;
        return true;
      }
      if (Dist3D(p0.at, p1.at) > kTeleportDist) {
        out = frac < 0.5 ? p0 : p1;
        return true;
      }
      out = p0;
      out.at = LerpSlerp(p0.at, p1.at, frac);
      return true;
    }

    // --- Replay simulation state -------------------------------------------------------------

    struct SScheduledView
    {
      std::size_t beatIndex = 0;
      std::int32_t beat = 0;
      double serverSec = 0.0;
      double arrivalSec = 0.0;
    };

    struct SScheduledSend
    {
      std::size_t beatIndex = 0;
      std::size_t cmdIndex = 0;
      std::uint64_t seq = 0;
      std::int32_t execBeat = 0;
      double sendSec = 0.0;
    };

    struct SScheduledAnswer
    {
      std::uint64_t seq = 0;
      std::int32_t execBeat = 0;
      double arrivalSec = 0.0;
    };

    struct SDeliveredTarget
    {
      float x = 0.0f;
      float y = 0.0f;
      float z = 0.0f;
      float ext = 0.0f;
      bool dead = false;
    };

    struct SLastUnitCmd
    {
      std::int32_t ctype = 0;
      double turnAngleDeg = 0.0;
      bool queued = false;
      bool inFormation = false;
      bool engages = false;
      bool approach = false;
    };

    struct SReactProbe
    {
      bool isMove = true;
      double sentSec = 0.0;
      std::int32_t execBeat = 0;
      double baseX = 0.0;
      double baseZ = 0.0;
      double baseYawDeg = 0.0;
      double baseVx = 0.0;
      double baseVz = 0.0;
      double baseSpeed = 0.0;
      double dirX = 0.0;
      double dirZ = 0.0;
      double targetX = 0.0;
      double targetZ = 0.0;
      double maxAlong = 0.0;
      bool reacted = false;
      bool overshootDone = false;
      double truthStopAlong = 0.0;
    };

    struct SUnitTrack
    {
      bool hasPrev = false;
      SSynthTransform prevShown;
      std::int32_t prevGameTick = 0;
      double prevStepX = 0.0;
      double prevStepZ = 0.0;
      double prevStepLen = 0.0;
      double prevDBeats = 1.0;
      double prevYawDeg = 0.0;
      bool hasPrevTruthVel = false;
      double prevTruthStepX = 0.0;
      double prevTruthStepZ = 0.0;
      double prevTruthStepLen = 0.0;
      bool hasOpenEpisode = false;
      std::size_t openEpisodeIdx = 0;
      std::int32_t openEpisodeTick = 0; // the game tick of its last bad tick
      std::optional<SReactProbe> moveProbe;
      std::optional<SReactProbe> stopProbe;
    };

    [[nodiscard]] double GameLeadToRealBeat(
      const std::unordered_map<std::int32_t, bool>& tickedByBeat,
      const std::int32_t displayBeat,
      const double gameLead,
      const std::int32_t lastBeat
    ) noexcept
    {
      if (gameLead <= 0.0) {
        return static_cast<double>(displayBeat);
      }
      std::int32_t cur = displayBeat;
      double rem = gameLead;
      while (rem > 0.0 && cur < lastBeat) {
        const auto it = tickedByBeat.find(cur + 1);
        const bool ticked = (it == tickedByBeat.end()) ? true : it->second;
        if (!ticked) {
          ++cur;
          continue;
        }
        if (rem >= 1.0) {
          ++cur;
          rem -= 1.0;
        } else {
          return static_cast<double>(cur) + rem;
        }
      }
      return static_cast<double>(cur) + rem;
    }

    /**
     * Same conversion using ONLY pause history the predictor already received (`predictor.GameBeat`), so querying
     * `predictor.RawAt` never jumps across an unreceived future pause and accidentally extrapolates hundreds of beats.
     */
    [[nodiscard]] double GameLeadToPredictorRealBeat(
      const COwnUnitPredictor& predictor,
      const std::int32_t displayBeat,
      const double gameLead
    ) noexcept
    {
      if (gameLead <= 0.0) {
        return static_cast<double>(displayBeat);
      }
      const std::int32_t newest = predictor.NewestBeat();
      std::int32_t cur = displayBeat;
      double rem = gameLead;
      while (rem > 0.0 && cur < newest) {
        if (predictor.GameBeat(cur + 1) == predictor.GameBeat(cur)) {
          ++cur;
          continue;
        }
        if (rem >= 1.0) {
          ++cur;
          rem -= 1.0;
        } else {
          return static_cast<double>(cur) + rem;
        }
      }
      return static_cast<double>(cur) + rem;
    }

    [[nodiscard]] double ComputeTruthStopAlong(
      const TruthTimeline& timeline,
      const std::uint32_t id,
      const std::int32_t execBeat,
      const double baseX,
      const double baseZ,
      const double dirX,
      const double dirZ,
      const std::unordered_map<std::int32_t, bool>& tickedByBeat,
      const std::int32_t lastBeat
    ) noexcept
    {
      double maxAlong = 0.0;
      STruthPoint prev{};
      bool havePrev = false;
      std::int32_t ticks = 0; // since `execBeat`; a pause right after the Stop is no rest
      for (std::int32_t b = execBeat; b <= lastBeat && ticks <= 25; ++b) {
        const auto it = tickedByBeat.find(b);
        if (it != tickedByBeat.end() && !it->second) {
          continue;
        }
        STruthPoint cur;
        if (!SampleTruthInt(timeline, id, b, cur)) {
          break;
        }
        const double along =
          (static_cast<double>(cur.at.px) - baseX) * dirX + (static_cast<double>(cur.at.pz) - baseZ) * dirZ;
        maxAlong = std::max(maxAlong, along);
        if (havePrev) {
          const double step = std::hypot(cur.at.px - prev.at.px, cur.at.pz - prev.at.pz);
          if (ticks > 1 && step < kStopRestSpeed) {
            return along;
          }
        }
        prev = cur;
        havePrev = true;
        ++ticks;
      }
      return maxAlong;
    }

    [[nodiscard]] double SampleJitterSec(
      std::mt19937_64& rng,
      const double jitterMs
    )
    {
      if (jitterMs <= 0.0) {
        return 0.0;
      }
      std::uniform_real_distribution<double> dist(0.0, jitterMs * 0.001);
      return dist(rng);
    }
  } // namespace

  SSynthTransform QuantizeTransformForWire(
    const SSynthTransform& at,
    const remote::wire::SPositionQuantizer& quantizer
  ) noexcept
  {
    SSynthTransform out;
    out.px = quantizer.x.Decode(quantizer.x.Encode(at.px));
    out.py = quantizer.y.Decode(quantizer.y.Encode(at.py));
    out.pz = quantizer.z.Decode(quantizer.z.Encode(at.pz));

    // Explicit conversion: SSynthTransform (qw, qx, qy, qz) -> wire (qx, qy, qz, qw).
    const std::array<float, 4> wireIn{at.qx, at.qy, at.qz, at.qw};
    const std::array<float, 4> wireOut = remote::wire::IsYawOnly(wireIn)
      ? remote::wire::YawToQuaternion(remote::wire::QuantizeYaw(wireIn))
      : remote::wire::UnpackQuaternion(remote::wire::PackQuaternion(wireIn));
    // Explicit conversion: wire (qx, qy, qz, qw) -> SSynthTransform (qw, qx, qy, qz).
    out.qx = wireOut[0];
    out.qy = wireOut[1];
    out.qz = wireOut[2];
    out.qw = wireOut[3];
    return out;
  }

  const char* CommandTypeName(
    const std::int32_t ctype
  ) noexcept
  {
    switch (ctype) {
    case 0x0:
      return "None";
    case kCmdStop:
      return "Stop";
    case kCmdMove:
      return "Move";
    case kCmdFormMove:
      return "FormMove";
    case kCmdBuildMobile:
      return "BuildMobile";
    case kCmdAttack:
      return "Attack";
    case kCmdFormAttack:
      return "FormAttack";
    case kCmdPatrol:
      return "Patrol";
    case kCmdFormPatrol:
      return "FormPatrol";
    case kCmdReclaim:
      return "Reclaim";
    case kCmdRepair:
      return "Repair";
    case kCmdCapture:
      return "Capture";
    case kCmdAggressiveMove:
      return "AttackMove";
    case kCmdFormAggressiveMove:
      return "FormAttackMove";
    default:
      return "Other";
    }
  }

  bool LoadTraceJsonl(
    const std::string& path,
    STraceData& out,
    std::string& error
  )
  {
    // Invariant: `"t"` must be the first key in every JSONL line (as emitted by `PredictTrace.cpp`).
    out = {};
    error.clear();
    std::ifstream file(path);
    if (!file.is_open()) {
      error = "failed to open trace file: " + path;
      return false;
    }

    std::unordered_map<std::int32_t, std::size_t> indexByBeat;
    std::string line;
    std::size_t lineNo = 0;
    bool hasHeader = false;
    while (std::getline(file, line)) {
      ++lineNo;
      if (line.empty()) {
        continue;
      }
      if (!line.empty() && line.back() == '\r') {
        line.pop_back();
      }
      if (line.empty()) {
        continue;
      }
      CJsonCursor cursor(line);
      std::string type;
      STraceHeader hdr;
      std::string hmapB64;
      std::int32_t beat = 0;
      bool ticked = true;
      std::int32_t pausedBy = -1;
      STraceUnitState unit;
      std::vector<std::uint32_t> deletedIds;
      STracePath pathRec;
      STraceTarget tgtRec;
      STraceCommand cmdRec;
      std::string kindStr;
      bool ok = cursor.ForEachObjectField([&](const std::string& key) {
        if (key == "t") {
          return cursor.ParseString(type);
        }
        if (type == "hdr") {
          if (key == "army") {
            return cursor.ParseInt32(hdr.army);
          }
          if (key == "sources") {
            return cursor.ForEachArrayItem([&]() {
              std::uint32_t s = 0;
              if (!cursor.ParseUInt32(s)) {
                return false;
              }
              hdr.sources.push_back(s);
              return true;
            });
          }
          if (key == "mapX") {
            return cursor.ParseFloat(hdr.mapX);
          }
          if (key == "mapZ") {
            return cursor.ParseFloat(hdr.mapZ);
          }
          if (key == "beatSec") {
            return cursor.ParseFloat(hdr.beatSec);
          }
          if (key == "replay") {
            return cursor.ParseString(hdr.replay);
          }
          if (key == "hmapW") {
            return cursor.ParseInt32(hdr.hmapW);
          }
          if (key == "hmapH") {
            return cursor.ParseInt32(hdr.hmapH);
          }
          if (key == "hmap_b64") {
            return cursor.ParseString(hmapB64);
          }
          return cursor.SkipValue();
        }
        if (key == "b") {
          return cursor.ParseInt32(beat);
        }
        if (type == "beat") {
          if (key == "ticked") {
            return cursor.ParseBool(ticked);
          }
          if (key == "pausedBy") {
            return cursor.ParseInt32(pausedBy);
          }
          return cursor.SkipValue();
        }
        if (type == "unit") {
          if (key == "id") {
            return cursor.ParseUInt32(unit.id);
          }
          if (key == "p") {
            std::array<float, 3> p{};
            if (!ParseVec3(cursor, p)) {
              return false;
            }
            unit.at.px = p[0];
            unit.at.py = p[1];
            unit.at.pz = p[2];
            return true;
          }
          if (key == "q") {
            return ParseQuatWXYZ(cursor, unit.at);
          }
          if (key == "hasCmd") {
            return cursor.ParseBool(unit.hasCmd);
          }
          if (key == "m") {
            unit.hasMotion = true;
            return ParseMotion(cursor, unit.motion);
          }
          return cursor.SkipValue();
        }
        if (type == "del") {
          if (key == "ids") {
            return cursor.ForEachArrayItem([&]() {
              std::uint32_t id = 0;
              if (!cursor.ParseUInt32(id)) {
                return false;
              }
              deletedIds.push_back(id);
              return true;
            });
          }
          return cursor.SkipValue();
        }
        if (type == "path") {
          if (key == "id") {
            return cursor.ParseUInt32(pathRec.id);
          }
          if (key == "pts") {
            return cursor.ForEachArrayItem([&]() {
              std::array<std::int32_t, 2> pt{};
              int idx = 0;
              if (
                !cursor.ForEachArrayItem([&]() {
                std::int32_t v = 0;
                if (!cursor.ParseInt32(v) || idx >= 2) {
                  return false;
                }
                pt[static_cast<std::size_t>(idx++)] = v;
                return true;
              }) ||
                idx != 2
              ) {
                return false;
              }
              pathRec.pts.push_back(pt);
              return true;
            });
          }
          return cursor.SkipValue();
        }
        if (type == "tgt") {
          if (key == "id") {
            return cursor.ParseUInt32(tgtRec.id);
          }
          if (key == "p") {
            std::array<float, 3> p{};
            if (!ParseVec3(cursor, p)) {
              return false;
            }
            tgtRec.x = p[0];
            tgtRec.y = p[1];
            tgtRec.z = p[2];
            return true;
          }
          if (key == "ext") {
            return cursor.ParseFloat(tgtRec.ext);
          }
          if (key == "dead") {
            return cursor.ParseBool(tgtRec.dead);
          }
          return cursor.SkipValue();
        }
        if (type == "cmd") {
          if (key == "seq") {
            return cursor.ParseUInt64(cmdRec.seq);
          }
          if (key == "kind") {
            if (!cursor.ParseString(kindStr)) {
              return false;
            }
            cmdRec.isIssue = (kindStr == "issue");
            return true;
          }
          if (key == "ctype") {
            return cursor.ParseInt32(cmdRec.ctype);
          }
          if (key == "clear") {
            return cursor.ParseBool(cmdRec.clear);
          }
          if (key == "tgtType") {
            return cursor.ParseInt32(cmdRec.tgtType);
          }
          if (key == "tgtId") {
            return cursor.ParseUInt32(cmdRec.tgtId);
          }
          if (key == "p") {
            return ParseVec3(cursor, cmdRec.p);
          }
          if (key == "bpExt") {
            return cursor.ParseFloat(cmdRec.bpExt);
          }
          if (key == "tgtP") {
            cmdRec.hasTgtFallback = true;
            return ParseVec3(cursor, cmdRec.tgtP);
          }
          if (key == "tgtExt") {
            return cursor.ParseFloat(cmdRec.tgtExt);
          }
          if (key == "ids") {
            return cursor.ForEachArrayItem([&]() {
              std::uint32_t id = 0;
              if (!cursor.ParseUInt32(id)) {
                return false;
              }
              cmdRec.ids.push_back(id);
              return true;
            });
          }
          if (key == "reach") {
            return cursor.ForEachArrayItem([&]() {
              float r = -1.0f;
              if (!cursor.ParseFloat(r)) {
                return false;
              }
              cmdRec.reach.push_back(r);
              return true;
            });
          }
          if (key == "first") {
            return cursor.ForEachArrayItem([&]() {
              STraceFirstTarget f;
              if (cursor.Peek() == 'n') {
                if (!cursor.ParseNull()) {
                  return false;
                }
                cmdRec.first.push_back(f);
                return true;
              }
              f.present = true;
              if (!cursor.ForEachObjectField([&](const std::string& fk) {
                if (fk == "x") {
                  return cursor.ParseFloat(f.x);
                }
                if (fk == "y") {
                  return cursor.ParseFloat(f.y);
                }
                if (fk == "z") {
                  return cursor.ParseFloat(f.z);
                }
                if (fk == "r") {
                  return cursor.ParseFloat(f.r);
                }
                return cursor.SkipValue();
              })) {
                return false;
              }
              cmdRec.first.push_back(f);
              return true;
            });
          }
          return cursor.SkipValue();
        }
        return cursor.SkipValue();
      });

      if (!ok) {
        error = "JSON parse error at line " + std::to_string(lineNo);
        return false;
      }

      if (type == "hdr") {
        if (!hmapB64.empty() && hdr.hmapW > 0 && hdr.hmapH > 0) {
          constexpr std::int32_t kMaxHmapDim = 8192;
          if (hdr.hmapW > kMaxHmapDim || hdr.hmapH > kMaxHmapDim) {
            error = "hmap dimensions exceed limit at line " + std::to_string(lineNo);
            return false;
          }
          std::vector<std::uint8_t> raw;
          if (!DecodeBase64(hmapB64, raw)) {
            error = "invalid hmap_b64 at line " + std::to_string(lineNo);
            return false;
          }
          const std::uint64_t expectedU64 =
            static_cast<std::uint64_t>(hdr.hmapW) * static_cast<std::uint64_t>(hdr.hmapH) * sizeof(float);
          if (
            expectedU64 > std::numeric_limits<std::size_t>::max() || raw.size() != static_cast<std::size_t>(expectedU64)
          ) {
            error = "hmap_b64 size mismatch at line " + std::to_string(lineNo);
            return false;
          }
          const auto expected = static_cast<std::size_t>(expectedU64);
          hdr.hmap.resize(expected / sizeof(float));
          std::memcpy(hdr.hmap.data(), raw.data(), expected);
        }
        out.header = std::move(hdr);
        hasHeader = true;
      } else if (type == "beat") {
        STraceBeat& row = EnsureBeat(out, indexByBeat, beat);
        row.ticked = ticked;
        row.pausedBy = pausedBy;
      } else if (type == "unit") {
        EnsureBeat(out, indexByBeat, beat).units.push_back(std::move(unit));
      } else if (type == "del") {
        auto& dst = EnsureBeat(out, indexByBeat, beat).deletedIds;
        dst.insert(dst.end(), deletedIds.begin(), deletedIds.end());
      } else if (type == "path") {
        EnsureBeat(out, indexByBeat, beat).paths.push_back(std::move(pathRec));
      } else if (type == "tgt") {
        EnsureBeat(out, indexByBeat, beat).targets.push_back(std::move(tgtRec));
      } else if (type == "cmd") {
        cmdRec.beat = beat;
        EnsureBeat(out, indexByBeat, beat).commands.push_back(std::move(cmdRec));
      }
    }

    if (!hasHeader) {
      error = "trace missing hdr record: " + path;
      return false;
    }
    std::sort(out.beats.begin(), out.beats.end(), [](const STraceBeat& a, const STraceBeat& b) {
      return a.beat < b.beat;
    });
    for (STraceBeat& b : out.beats) {
      std::sort(b.commands.begin(), b.commands.end(), [](const STraceCommand& a, const STraceCommand& b2) {
        return a.seq < b2.seq;
      });
    }
    return true;
  }

  SReplayResult RunPredictReplay(
    const STraceData& trace,
    const SReplayRunConfig& cfg
  )
  {
    SReplayResult result;
    result.config = cfg;
    if (trace.beats.empty()) {
      return result;
    }

    const double beatSec = trace.header.beatSec > 0.0f ? static_cast<double>(trace.header.beatSec) : 0.1;
    const double frameSec = cfg.frameSeconds > 0.0 ? cfg.frameSeconds : (1.0 / 60.0);
    const std::int32_t mode = std::clamp<std::int32_t>(cfg.mode, 0, 4);
    const bool leadZero = cfg.leadZero && cfg.pingMs == 0.0 && cfg.jitterMs == 0.0;
    const double oneWaySec = std::max(0.0, cfg.pingMs) * 0.0005;
    const auto oneWayBeats = static_cast<std::int32_t>(std::llround(oneWaySec / beatSec));
    const std::int32_t firstBeat = trace.beats.front().beat;
    const std::int32_t lastBeat = trace.beats.back().beat;

    // 1. Configure COwnUnitPredictor strictly matching `NetworkSimDriver::ConfigurePredictor()`.
    COwnUnitPredictor predictor;
    SPredictConfig pcfg;
    pcfg.enabled = true;
    pcfg.maxLeadBeats = std::clamp<std::int32_t>(cfg.maxLeadBeats, 0, 30);
    pcfg.smoothSeconds = static_cast<float>(std::clamp<std::int32_t>(cfg.smoothMs, 0, 2000)) / 1000.0f;
    pcfg.beatSeconds = static_cast<float>(beatSec);
    pcfg.leadAircraft = cfg.leadAircraft;
    pcfg.dampCrowdOscillation = cfg.crowdDamp;
    pcfg.perUnitLead = (mode == 1 || mode == 2);
    pcfg.strictStepFloor = (mode >= 1 && mode <= 3);
    pcfg.adaptiveCrowdHorizon = (mode == 2);
    pcfg.steerAsServer = (mode == 4);
    predictor.SetConfig(pcfg);
    if (!trace.header.hmap.empty() && trace.header.hmapW > 0 && trace.header.hmapH > 0) {
      predictor.SetHeights([&trace](const float x, const float z) {
        return SampleHeightmap(trace.header, x, z);
      });
    }

    const remote::wire::SPositionQuantizer quantizer =
      remote::wire::SPositionQuantizer::ForMap(trace.header.mapX, trace.header.mapZ);
    const TruthTimeline truth = BuildTruthTimeline(trace);
    std::unordered_map<std::int32_t, bool> tickedByBeat;
    tickedByBeat.reserve(trace.beats.size());
    for (const STraceBeat& b : trace.beats) {
      tickedByBeat.emplace(b.beat, b.ticked);
    }

    // 2. Build deterministic schedules for views, command sends, and command answers.
    std::mt19937_64 rng(cfg.seed);
    std::vector<SScheduledView> views;
    views.reserve(trace.beats.size());
    std::vector<SScheduledSend> sends;
    std::vector<SScheduledAnswer> answers;

    double prevViewArrival = 0.0;
    double prevAnswerArrival = 0.0;
    for (std::size_t bi = 0; bi < trace.beats.size(); ++bi) {
      const STraceBeat& b = trace.beats[bi];
      const double serverSec = static_cast<double>(b.beat - firstBeat) * beatSec;
      double viewArrival = serverSec + oneWaySec + (leadZero ? 0.0 : SampleJitterSec(rng, cfg.jitterMs));
      viewArrival = std::max({serverSec, prevViewArrival, viewArrival});
      prevViewArrival = viewArrival;
      views.push_back(SScheduledView{bi, b.beat, serverSec, viewArrival});

      for (std::size_t ci = 0; ci < b.commands.size(); ++ci) {
        const STraceCommand& cmd = b.commands[ci];
        const std::int32_t sendBeat = std::max(firstBeat, b.beat - oneWayBeats);
        const double sendSec = leadZero ? serverSec : static_cast<double>(sendBeat - firstBeat) * beatSec;
        double ansArrival = serverSec + oneWaySec + (leadZero ? 0.0 : SampleJitterSec(rng, cfg.jitterMs));
        ansArrival = std::max({sendSec, prevAnswerArrival, ansArrival});
        prevAnswerArrival = ansArrival;
        sends.push_back(SScheduledSend{bi, ci, cmd.seq, b.beat, sendSec});
        answers.push_back(SScheduledAnswer{cmd.seq, b.beat, ansArrival});
      }
    }
    // Keep sends ordered by (sendSec, seq) and answers strictly FIFO by seq.
    std::stable_sort(sends.begin(), sends.end(), [](const SScheduledSend& a, const SScheduledSend& b) {
      if (a.sendSec != b.sendSec) {
        return a.sendSec < b.sendSec;
      }
      return a.seq < b.seq;
    });
    std::stable_sort(answers.begin(), answers.end(), [](const SScheduledAnswer& a, const SScheduledAnswer& b) {
      return a.seq < b.seq;
    });
    for (std::size_t i = 1; i < answers.size(); ++i) {
      answers[i].arrivalSec = std::max(answers[i].arrivalSec, answers[i - 1].arrivalSec);
    }

    // 3. Client-side delivered state (no future knowledge!).
    std::unordered_map<std::uint32_t, SPredictMotion> deliveredMotion;
    std::unordered_map<std::uint32_t, bool> deliveredHasCmd;
    std::unordered_map<std::uint32_t, SDeliveredTarget> deliveredTargets;
    std::unordered_map<std::uint32_t, bool> deliveredHasPath;
    std::unordered_map<std::uint32_t, SLastUnitCmd> lastUnitCmd;
    std::unordered_map<std::uint32_t, SSynthTransform> currentShown;
    std::unordered_map<std::uint32_t, SUnitTrack> tracks;
    std::vector<std::uint32_t> unitIdsScratch;
    std::vector<std::array<float, 2>> pathCornersScratch;

    std::int32_t lastDeliveredBeat = -1;
    std::deque<std::int32_t> sentAtShown;
    std::deque<std::int32_t> recentLeads;
    std::int32_t leadHeld = -1;
    std::int32_t leadDrift = 0;

    const auto predictLead = [&]() -> std::int32_t {
      const std::vector<std::int32_t> leads(recentLeads.begin(), recentLeads.end());
      return COwnUnitPredictor::LeadFromAnswers(leads);
    };

    // Metric accumulators.
    std::vector<double> moveReacts;
    std::vector<double> stopReacts;
    std::vector<double> stopOvershoots;
    std::vector<double> errDrawnVec;
    std::vector<double> errRawVec;
    std::vector<double> errDisplayVec;
    std::vector<double> effLeadVec;
    std::uint64_t samples = 0;
    std::uint64_t groundNonRevSamples = 0;
    std::uint64_t backCount = 0;
    std::uint64_t slideCount = 0;
    std::uint64_t turnViolations = 0;
    double maxStep = 0.0;

    CInterpBuffer buffer;
    buffer.Configure(cfg.interpConfig);
    buffer.SetBeatSeconds(beatSec);

    const auto applyView = [&](const SScheduledView& sv) {
      const STraceBeat& b = trace.beats[sv.beatIndex];
      for (const STraceUnitState& u : b.units) {
        SPredictMotion motion;
        if (u.hasMotion) {
          motion = u.motion;
          deliveredMotion[u.id] = u.motion;
        } else {
          const auto found = deliveredMotion.find(u.id);
          if (found != deliveredMotion.end()) {
            motion = found->second;
          }
        }
        deliveredHasCmd[u.id] = u.hasCmd;
        const SSynthTransform qAt = QuantizeTransformForWire(u.at, quantizer);
        predictor.OnServerTransform(b.beat, u.id, qAt, motion);
      }
      for (const STracePath& p : b.paths) {
        pathCornersScratch.clear();
        pathCornersScratch.reserve(p.pts.size());
        for (const auto& pt : p.pts) {
          pathCornersScratch.push_back({remote::wire::PathPointWorld(pt[0]), remote::wire::PathPointWorld(pt[1])});
        }
        predictor.OnServerPath(b.beat, p.id, pathCornersScratch);
        deliveredHasPath[p.id] = !p.pts.empty();
      }
      for (const STraceTarget& t : b.targets) {
        deliveredTargets[t.id] = SDeliveredTarget{t.x, t.y, t.z, t.ext, t.dead};
      }
      for (const std::uint32_t delId : b.deletedIds) {
        predictor.Forget(delId);
        deliveredMotion.erase(delId);
        deliveredHasCmd.erase(delId);
        deliveredHasPath.erase(delId);
        currentShown.erase(delId);
        tracks.erase(delId);
      }
      predictor.EndServerBeat(b.beat, b.ticked);
      lastDeliveredBeat = b.beat;
    };

    const auto applySend = [&](const SScheduledSend& ss, const double nowSec) {
      const STraceCommand& cmd = trace.beats[ss.beatIndex].commands[ss.cmdIndex];
      const std::int32_t shownAtSending = lastDeliveredBeat < 0 ? 0 : lastDeliveredBeat;
      sentAtShown.push_back(shownAtSending);

      COwnUnitPredictor::SSentCommand order;
      if (cmd.isIssue) {
        const bool ground = (cmd.tgtType == kTargetGround);
        const bool moves = cmd.ctype == kCmdMove || cmd.ctype == kCmdFormMove || cmd.ctype == kCmdAggressiveMove ||
          cmd.ctype == kCmdFormAggressiveMove;
        const bool patrol = cmd.ctype == kCmdPatrol || cmd.ctype == kCmdFormPatrol;
        bool havePoint = false;
        float extent = 0.0f;
        if (ground) {
          havePoint = true;
          order.x = cmd.p[0];
          order.y = cmd.p[1];
          order.z = cmd.p[2];
          extent = (cmd.ctype == kCmdBuildMobile) ? cmd.bpExt : 0.0f;
        } else if (cmd.tgtType == kTargetEntity) {
          const auto found = deliveredTargets.find(cmd.tgtId);
          if (found != deliveredTargets.end() && !found->second.dead) {
            havePoint = true;
            order.x = found->second.x;
            order.y = found->second.y;
            order.z = found->second.z;
            extent = found->second.ext;
          } else if (cmd.hasTgtFallback) {
            havePoint = true;
            order.x = cmd.tgtP[0];
            order.y = cmd.tgtP[1];
            order.z = cmd.tgtP[2];
            extent = cmd.tgtExt;
          }
        }
        order.move = (moves || patrol) && ground;
        order.guess = patrol;
        order.engages = cmd.ctype == kCmdAggressiveMove || cmd.ctype == kCmdFormAggressiveMove;
        order.inFormation =
          cmd.ctype == kCmdFormMove || cmd.ctype == kCmdFormAggressiveMove || cmd.ctype == kCmdFormPatrol;
        order.queued = !cmd.clear;
        order.stop = cmd.clear && cmd.ctype == kCmdStop;
        order.approach = !order.move && havePoint && IsApproachCmd(cmd.ctype);
        order.other = cmd.clear && !order.move && !order.stop && !order.approach;
        (void)extent;

        if (order.move || order.stop || order.approach || order.other) {
          const bool hasFirst = !cmd.first.empty();
          for (std::size_t i = 0; i < cmd.ids.size(); ++i) {
            const std::uint32_t id = cmd.ids[i];
            if (!cmd.clear) {
              const auto held = deliveredHasCmd.find(id);
              if (held == deliveredHasCmd.end() || held->second) {
                order.behind.push_back(id);
                continue;
              }
            }
            order.ids.push_back(id);
            if (order.approach) {
              order.reach.push_back(i < cmd.reach.size() ? cmd.reach[i] : -1.0f);
            }
            if (order.move && hasFirst) {
              if (i < cmd.first.size() && cmd.first[i].present) {
                order.first.push_back(
                  COwnUnitPredictor::SSentCommand::SFirstTarget{
                    cmd.first[i].x, cmd.first[i].y, cmd.first[i].z, cmd.first[i].r
                  }
                );
              } else {
                order.first.push_back(std::nullopt);
              }
            }
          }
          if (!order.ids.empty() || !order.behind.empty()) {
            order.expectedBeat = shownAtSending + predictLead();
            for (const std::uint32_t id : order.ids) {
              double turnAngle = 0.0;
              const auto shownIt = currentShown.find(id);
              if (shownIt != currentShown.end() && havePoint) {
                const double dx = static_cast<double>(order.x) - shownIt->second.px;
                const double dz = static_cast<double>(order.z) - shownIt->second.pz;
                if (std::hypot(dx, dz) > 0.1) {
                  const double targetYaw = std::atan2(dx, dz) * kRadToDeg;
                  turnAngle = std::abs(WrapAngleDeg(targetYaw - YawDeg(shownIt->second)));
                }
              }
              lastUnitCmd[id] =
                SLastUnitCmd{cmd.ctype, turnAngle, order.queued, order.inFormation, order.engages, order.approach};

              // Arm responsiveness probes (always tracked, filtered strictly on metric push).
              if (shownIt != currentShown.end()) {
                SUnitTrack& tr = tracks[id];
                if (order.move) {
                  SReactProbe probe;
                  probe.isMove = true;
                  probe.sentSec = nowSec;
                  probe.execBeat = ss.execBeat;
                  probe.baseX = shownIt->second.px;
                  probe.baseZ = shownIt->second.pz;
                  probe.baseYawDeg = YawDeg(shownIt->second);
                  probe.baseVx = tr.prevStepX / tr.prevDBeats;
                  probe.baseVz = tr.prevStepZ / tr.prevDBeats;
                  probe.baseSpeed = tr.prevStepLen / tr.prevDBeats;
                  probe.targetX = order.x;
                  probe.targetZ = order.z;
                  tr.moveProbe = probe;
                } else if (order.stop && (tr.prevStepLen / tr.prevDBeats) >= kStationarySpeed) {
                  SReactProbe probe;
                  probe.isMove = false;
                  probe.sentSec = nowSec;
                  probe.execBeat = ss.execBeat;
                  probe.baseX = shownIt->second.px;
                  probe.baseZ = shownIt->second.pz;
                  probe.baseSpeed = tr.prevStepLen / tr.prevDBeats;
                  const double len = tr.prevStepLen;
                  probe.dirX = tr.prevStepX / len;
                  probe.dirZ = tr.prevStepZ / len;
                  probe.truthStopAlong = ComputeTruthStopAlong(
                    truth, id, ss.execBeat, probe.baseX, probe.baseZ, probe.dirX, probe.dirZ, tickedByBeat, lastBeat
                  );
                  tr.stopProbe = probe;
                }
              }
            }
          } else {
            order = {};
          }
        } else {
          order = {};
        }
      }
      // Always feed `OnCommandSent` for every command frame to preserve FIFO 1:1 pairing with `OnCommandAnswered`.
      predictor.OnCommandSent(std::move(order));
    };

    const auto applyAnswer = [&](const SScheduledAnswer& sa) {
      if (sentAtShown.empty()) {
        return;
      }
      const std::int32_t shownAtSending = sentAtShown.front();
      sentAtShown.pop_front();
      predictor.OnCommandAnswered(std::optional<std::int32_t>(sa.execBeat));
      const std::int32_t lead = sa.execBeat - shownAtSending;
      recentLeads.push_back(lead);
      if (recentLeads.size() > kLeadWindow) {
        recentLeads.pop_front();
      }
    };

    // `nowSec` is game time: the clock less what the game has stood.
    const auto renderDisplayTick = [&](const CDisplayClock::SItem& item, const double nowSec) {
      const SBeatStamp& stamp = item.stamp;
      const std::int32_t displayBeat = stamp.kind == EBeatKind::Synthesized ? stamp.beat + stamp.ahead : stamp.beat;
      std::int32_t lead = 0;
      if (!leadZero) {
        // Strictly mirrors `NetworkSimDriver.cpp:896-919`.
        const std::int32_t behind = predictor.NewestBeat() >= displayBeat ? predictor.NewestBeat() - displayBeat : 0;
        const std::int32_t rawWanted = behind + predictLead() + predictor.ReactionBeats();
        const std::int32_t maxPast = mode == 3 ? 0 : std::clamp<std::int32_t>(cfg.maxExtrapolate, -1, 30);
        const std::int32_t wanted = maxPast >= 0 ? std::min(rawWanted, behind + maxPast) : rawWanted;
        if (leadHeld < 0 || std::abs(wanted - leadHeld) > kLeadFarBeats) {
          leadHeld = wanted;
          leadDrift = 0;
        } else if (stamp.advanced) {
          const std::int32_t way = wanted > leadHeld ? 1 : (wanted < leadHeld ? -1 : 0);
          leadDrift = way == 0 ? 0 : (leadDrift * way > 0 ? leadDrift + way : way);
          if (std::abs(leadDrift) >= kLeadSettleTicks) {
            leadHeld += way;
            leadDrift = 0;
          }
        }
        lead = leadHeld;
      }

      predictor.BeginDisplay(displayBeat, lead, stamp.advanced);
      unitIdsScratch.clear();
      predictor.ForEachUnit([&](const std::uint32_t id) {
        unitIdsScratch.push_back(id);
      });
      std::sort(unitIdsScratch.begin(), unitIdsScratch.end());

      // Always call `Display()` for EVERY known unit before applying `cfg.filterUnitId`.
      for (const std::uint32_t id : unitIdsScratch) {
        SSynthTransform last;
        SSynthTransform cur;
        if (!predictor.Display(id, last, cur)) {
          // Non-led unit (e.g. loaded into a transport or under construction): drop stale shown/track state so it
          // neither freezes at its old position nor emits a fake step when it becomes led again.
          currentShown.erase(id);
          tracks.erase(id);
          continue;
        }
        currentShown[id] = cur;
      }

      if (!item.game.advanced) {
        return;
      }

      // Evaluate metrics & episodes on every advancing display tick.
      const auto dispTickIt = tickedByBeat.find(displayBeat);
      const bool displayBeatTicked = dispTickIt == tickedByBeat.end() ? true : dispTickIt->second;
      for (const std::uint32_t id : unitIdsScratch) {
        const auto curIt = currentShown.find(id);
        if (curIt == currentShown.end()) {
          continue;
        }
        const SSynthTransform& cur = curIt->second;
        const bool wantMetric = (cfg.filterUnitId == 0u || id == cfg.filterUnitId);
        const bool wantDump = (cfg.dumpUnitId != 0u && id == cfg.dumpUnitId) &&
          (cfg.dumpFromBeat < 0 || displayBeat >= cfg.dumpFromBeat) &&
          (cfg.dumpToBeat < 0 || displayBeat <= cfg.dumpToBeat);

        SUnitTrack& tr = tracks[id];
        const auto mIt = deliveredMotion.find(id);
        const SPredictMotion motion = mIt != deliveredMotion.end() ? mIt->second : SPredictMotion{};
        const float effLead = predictor.ShownLeadOf(id);
        // `ShownLeadOf` returns game beats for `perUnitLead` (`mode 1/2`), `mode 4` and hover aircraft, and real beats
        // for `mode 0/3` non-hover units.
        const double evalBeatF = (motion.hover || pcfg.perUnitLead || pcfg.steerAsServer)
          ? GameLeadToRealBeat(tickedByBeat, displayBeat, static_cast<double>(effLead), lastBeat)
          : (static_cast<double>(displayBeat) + static_cast<double>(effLead));
        STruthPoint truthEval;
        const bool hasTruthEval = SampleTruth(truth, id, evalBeatF, truthEval);
        STruthPoint truthDisp;
        const bool hasTruthDisp = SampleTruthInt(truth, id, displayBeat, truthDisp);

        // Compute displayed step & yaw delta.
        double stepX = 0.0;
        double stepZ = 0.0;
        double stepLen = 0.0;
        double step3D = 0.0;
        const double curYaw = YawDeg(cur);
        double dYaw = 0.0;
        double dBeats = 1.0;
        if (tr.hasPrev) {
          stepX = static_cast<double>(cur.px) - tr.prevShown.px;
          stepZ = static_cast<double>(cur.pz) - tr.prevShown.pz;
          stepLen = std::hypot(stepX, stepZ);
          step3D = Dist3D(cur, tr.prevShown);
          dYaw = std::abs(WrapAngleDeg(curYaw - tr.prevYawDeg));
          dBeats = std::max(1.0, static_cast<double>(item.game.tick - tr.prevGameTick));
        }
        const double velX = stepX / dBeats;
        const double velZ = stepZ / dBeats;
        const double speedPerBeat = stepLen / dBeats;

        // Check move / stop responsiveness probes.
        if (tr.moveProbe) {
          SReactProbe& p = *tr.moveProbe;
          const double ageBeats = (nowSec - p.sentSec) / beatSec;
          if (ageBeats > kReactTimeoutBeats) {
            tr.moveProbe.reset();
          } else if (tr.hasPrev && nowSec >= p.sentSec) {
            const double dx = static_cast<double>(cur.px) - p.baseX;
            const double dz = static_cast<double>(cur.pz) - p.baseZ;
            const double disp = std::hypot(dx, dz);
            const double toTx = p.targetX - p.baseX;
            const double toTz = p.targetZ - p.baseZ;
            const double toTLen = std::hypot(toTx, toTz);
            const double targetYaw = toTLen > 1e-3 ? std::atan2(toTx, toTz) * kRadToDeg : p.baseYawDeg;
            const double yawTurn = std::abs(WrapAngleDeg(curYaw - p.baseYawDeg));
            const double yawToward =
              std::abs(WrapAngleDeg(targetYaw - p.baseYawDeg)) - std::abs(WrapAngleDeg(targetYaw - curYaw));
            bool reacted = false;
            if (p.baseSpeed < kStationarySpeed) {
              reacted = disp >= kMoveReactDisp || (yawTurn >= kMoveReactYawDeg && yawToward > 1.0);
            } else {
              const double dv = std::hypot(velX - p.baseVx, velZ - p.baseVz);
              reacted = dv >= std::max(kStationarySpeed, 0.2 * p.baseSpeed) ||
                (yawTurn >= kMoveRedirectYawDeg && yawToward > 1.0);
            }
            if (reacted) {
              if (wantMetric) {
                moveReacts.push_back(std::max(0.0, ageBeats));
              }
              tr.moveProbe.reset();
            }
          }
        }
        if (tr.stopProbe) {
          SReactProbe& p = *tr.stopProbe;
          const double ageBeats = (nowSec - p.sentSec) / beatSec;
          const double along =
            (static_cast<double>(cur.px) - p.baseX) * p.dirX + (static_cast<double>(cur.pz) - p.baseZ) * p.dirZ;
          p.maxAlong = std::max(p.maxAlong, along);
          if (!p.reacted && tr.hasPrev && nowSec >= p.sentSec) {
            if (speedPerBeat <= p.baseSpeed * kStopReactFactor || speedPerBeat < kStopRestSpeed) {
              p.reacted = true;
              if (wantMetric) {
                stopReacts.push_back(std::max(0.0, ageBeats));
              }
            }
          }
          if (ageBeats > kReactTimeoutBeats || (p.reacted && speedPerBeat < kStopRestSpeed)) {
            if (wantMetric) {
              stopOvershoots.push_back(std::max(0.0, p.maxAlong - p.truthStopAlong));
            }
            tr.stopProbe.reset();
          }
        }

        // Fixed forward window centered at `evalBeatF` so drops in `effLead` never flip truth velocity backwards.
        double tStepX = 0.0;
        double tStepZ = 0.0;
        double tStepLen = 0.0;
        bool hasTruthVel = false;
        if (hasTruthEval) {
          STruthPoint tv0;
          STruthPoint tv1;
          hasTruthVel = SampleTruth(truth, id, evalBeatF - 0.5, tv0) && SampleTruth(truth, id, evalBeatF + 0.5, tv1);
          if (!hasTruthVel) {
            hasTruthVel = SampleTruth(truth, id, evalBeatF, tv0) && SampleTruth(truth, id, evalBeatF + 1.0, tv1);
          }
          if (!hasTruthVel) {
            hasTruthVel = SampleTruth(truth, id, evalBeatF - 1.0, tv0) && SampleTruth(truth, id, evalBeatF, tv1);
          }
          if (hasTruthVel) {
            tStepX = static_cast<double>(tv1.at.px) - tv0.at.px;
            tStepZ = static_cast<double>(tv1.at.pz) - tv0.at.pz;
            tStepLen = std::hypot(tStepX, tStepZ);
          }
        }

        double errDrawn = 0.0;
        bool isBack = false;
        bool isSlide = false;
        bool isTurnViolation = false;

        const double rawEvalBeatF = (motion.hover || pcfg.perUnitLead || pcfg.steerAsServer)
          ? GameLeadToPredictorRealBeat(predictor, displayBeat, static_cast<double>(effLead))
          : (static_cast<double>(displayBeat) + static_cast<double>(effLead));
        bool hasRawAt = false;
        SSynthTransform rawAt{};
        if ((wantMetric && hasTruthEval) || wantDump) {
          const double floorD = std::floor(rawEvalBeatF);
          const auto b0 = static_cast<std::int32_t>(floorD);
          const auto frac = static_cast<float>(rawEvalBeatF - floorD);
          SSynthTransform r0;
          SSynthTransform r1;
          const bool gotRaw = (frac <= 1e-4f || b0 == std::numeric_limits<std::int32_t>::max())
            ? predictor.RawAt(id, b0, r0)
            : (predictor.RawAt(id, b0, r0) && predictor.RawAt(id, b0 + 1, r1));
          if (gotRaw) {
            rawAt = (frac <= 1e-4f) ? r0 : LerpSlerp(r0, r1, frac);
            hasRawAt = true;
          }
        }
        if (wantMetric && hasTruthEval) {
          errDrawn = Dist3D(cur, truthEval.at);
          errDrawnVec.push_back(errDrawn);
          effLeadVec.push_back(static_cast<double>(effLead));
          if (hasRawAt) {
            errRawVec.push_back(Dist3D(rawAt, truthEval.at));
          }
        }
        if (wantMetric && hasTruthDisp) {
          errDisplayVec.push_back(Dist3D(cur, truthDisp.at));
        }

        if (wantMetric && tr.hasPrev) {
          ++samples;
          maxStep = std::max(maxStep, step3D);
          const bool isTeleport = step3D > static_cast<double>(remote::client::kMaxSynthStep);

          const auto fwd = ForwardXZ(cur);
          const double fwdDot = stepLen > 1e-6 ? (fwd[0] * stepX + fwd[1] * stepZ) / stepLen : 1.0;
          const bool reversing = stepLen >= kMinArtifactStep && fwdDot < -0.1;

          if (!isTeleport && stepLen >= kMinArtifactStep) {
            if (hasTruthVel && tStepLen >= kMinArtifactStep) {
              const double dotTruth = (stepX * tStepX + stepZ * tStepZ) / (stepLen * tStepLen);
              if (dotTruth < -0.2) {
                isBack = true;
              }
            }
            if (!isBack && tr.prevStepLen >= kMinArtifactStep) {
              const double dotPrev = (stepX * tr.prevStepX + stepZ * tr.prevStepZ) / (stepLen * tr.prevStepLen);
              const double truthDot = (hasTruthVel && tr.hasPrevTruthVel && tStepLen >= kMinArtifactStep &&
                                       tr.prevTruthStepLen >= kMinArtifactStep)
                ? (tStepX * tr.prevTruthStepX + tStepZ * tr.prevTruthStepZ) / (tStepLen * tr.prevTruthStepLen)
                : 1.0;
              if (dotPrev < -0.3 && truthDot >= 0.0) {
                isBack = true;
              }
            }
            if (isBack) {
              ++backCount;
            }
          }

          if (!isTeleport && motion.groundFollow && !motion.hover && !reversing) {
            ++groundNonRevSamples;
            if (stepLen >= kMinArtifactStep) {
              const double angleDeg = std::acos(std::clamp(fwdDot, -1.0, 1.0)) * kRadToDeg;
              if (angleDeg > kSlideAngleDeg) {
                isSlide = true;
                ++slideCount;
              }
            }
          }

          if (!isTeleport && motion.turnRateDegrees > 0.0f) {
            constexpr double kRadToDeg = 180.0 / 3.14159265358979323846;
            const double rateLimit = static_cast<double>(motion.turnRateDegrees) * dBeats * beatSec;
            const double physStep = motion.maxSpeed > 0.0f
              ? std::min(stepLen, static_cast<double>(motion.maxSpeed) * dBeats * beatSec)
              : stepLen;
            const double radiusLimit =
              motion.turnRadius > 0.0f ? (physStep / static_cast<double>(motion.turnRadius)) * kRadToDeg : 0.0;
            const double maxTurn = std::max(rateLimit, radiusLimit) + kTurnToleranceDeg;
            if (dYaw > maxTurn) {
              isTurnViolation = true;
              ++turnViolations;
            }
          }

          // Episode merging.
          const double maxNormalStep =
            std::max(2.0, static_cast<double>(motion.maxSpeed) * dBeats * beatSec * 2.5 + 0.5);
          const bool badTick =
            displayBeatTicked && (errDrawn > 0.5 || step3D > maxNormalStep || isBack || isSlide || isTurnViolation);
          if (badTick) {
            const double tickSeverity = errDrawn + (isSlide ? 1.5 : 0.0) + (isBack ? 2.5 : 0.0) +
              (isTurnViolation ? 2.0 : 0.0) + (step3D > maxNormalStep ? step3D : 0.0);
            std::uint32_t neighbors = 0;
            for (const auto& [oid, opos] : currentShown) {
              if (oid == id) {
                continue;
              }
              const double dx = static_cast<double>(opos.px) - cur.px;
              const double dz = static_cast<double>(opos.pz) - cur.pz;
              if (dx * dx + dz * dz <= 16.0) {
                ++neighbors;
              }
            }
            const auto cmdIt = lastUnitCmd.find(id);
            const SLastUnitCmd lc = cmdIt != lastUnitCmd.end() ? cmdIt->second : SLastUnitCmd{};
            const bool hasPath = deliveredHasPath.contains(id) && deliveredHasPath[id];
            if (tr.hasOpenEpisode && item.game.tick - tr.openEpisodeTick <= std::max(0, cfg.windowBeats)) {
              SAnomalyEpisode& ep = result.episodes[tr.openEpisodeIdx];
              ep.beatEnd = displayBeat;
              ep.severity += tickSeverity;
              ep.maxErr = std::max(ep.maxErr, errDrawn);
              ep.maxStep = std::max(ep.maxStep, step3D);
              ep.slideCount += isSlide ? 1u : 0u;
              ep.backCount += isBack ? 1u : 0u;
              ep.turnViolations += isTurnViolation ? 1u : 0u;
              ep.neighborsWithin4 = std::max(ep.neighborsWithin4, neighbors);
              ep.hasPath = ep.hasPath || hasPath;
            } else {
              SAnomalyEpisode ep;
              ep.unitId = id;
              ep.beatStart = displayBeat;
              ep.beatEnd = displayBeat;
              ep.severity = tickSeverity;
              ep.maxErr = errDrawn;
              ep.maxStep = step3D;
              ep.slideCount = isSlide ? 1u : 0u;
              ep.backCount = isBack ? 1u : 0u;
              ep.turnViolations = isTurnViolation ? 1u : 0u;
              ep.lastCmdType = lc.ctype;
              ep.turnAngleDeg = lc.turnAngleDeg;
              ep.queued = lc.queued;
              ep.inFormation = lc.inFormation;
              ep.engages = lc.engages;
              ep.approach = lc.approach;
              ep.hasPath = hasPath;
              ep.neighborsWithin4 = neighbors;
              ep.isHover = motion.hover;
              ep.isGroundFollow = motion.groundFollow;
              tr.openEpisodeIdx = result.episodes.size();
              tr.hasOpenEpisode = true;
              result.episodes.push_back(ep);
            }
            tr.openEpisodeTick = item.game.tick;
          }
        }

        if (wantDump) {
          SDumpFrame df;
          df.beat = displayBeat;
          df.unitId = id;
          df.shown = cur;
          df.hasTruth = hasTruthEval;
          if (hasTruthEval) {
            df.truth = truthEval.at;
          }
          df.hasRaw = hasRawAt;
          df.raw = rawAt;
          df.effLead = effLead;
          df.hasGoal = predictor.NewestGoal(id, df.goalX, df.goalZ);
          df.hasPath = deliveredHasPath.contains(id) && deliveredHasPath[id];
          df.err = hasTruthEval ? Dist3D(cur, truthEval.at) : 0.0;
          df.dYawDeg = dYaw;
          df.stepLen = step3D;
          result.dump.push_back(df);
        }

        tr.prevShown = cur;
        tr.prevGameTick = item.game.tick;
        tr.prevStepX = stepX;
        tr.prevStepZ = stepZ;
        tr.prevStepLen = stepLen;
        tr.prevDBeats = dBeats;
        tr.prevYawDeg = curYaw;
        tr.hasPrev = true;
        if (hasTruthVel) {
          tr.prevTruthStepX = tStepX;
          tr.prevTruthStepZ = tStepZ;
          tr.prevTruthStepLen = tStepLen;
          tr.hasPrevTruthVel = true;
        } else {
          tr.hasPrevTruthVel = false;
        }
      }
    };

    // 4. Main event loop.
    std::size_t nextView = 0;
    std::size_t nextSend = 0;
    std::size_t nextAnswer = 0;
    double stood = 0.0; // seconds the game has stood on the screen

    if (leadZero) {
      CGameTick gameTicks;
      // Exact zero-latency diagnostic mode: deliver each view and command at its beat with displayBeat == newestReal,
      // lead == 0 (bypassing CInterpBuffer depth).
      while (nextView < views.size() || nextSend < sends.size() || nextAnswer < answers.size()) {
        double nextSec = std::numeric_limits<double>::infinity();
        if (nextView < views.size()) {
          nextSec = std::min(nextSec, views[nextView].arrivalSec);
        }
        if (nextSend < sends.size()) {
          nextSec = std::min(nextSec, sends[nextSend].sendSec);
        }
        if (nextAnswer < answers.size()) {
          nextSec = std::min(nextSec, answers[nextAnswer].arrivalSec);
        }
        while (nextView < views.size() && views[nextView].arrivalSec <= nextSec) {
          const SScheduledView& sv = views[nextView++];
          applyView(sv);
          const bool ticked = trace.beats[sv.beatIndex].ticked;
          gameTicks.OnView(sv.beat, ticked, -1);
          const SBeatStamp stamp{EBeatKind::Real, sv.beat, sv.beat, true, 0};
          const CGameTick::SStamp game = gameTicks.Stamp(stamp.tick, stamp.advanced);
          stood += game.advanced ? 0.0 : beatSec;
          renderDisplayTick(CDisplayClock::SItem{stamp, game, sv.serverSec, ticked}, nextSec - stood);
        }
        while (nextSend < sends.size() && sends[nextSend].sendSec <= nextSec) {
          applySend(sends[nextSend++], nextSec - stood);
        }
        while (nextAnswer < answers.size() && answers[nextAnswer].arrivalSec <= nextSec) {
          applyAnswer(answers[nextAnswer++]);
        }
      }
    } else {
      double now = std::min(views.front().arrivalSec, sends.empty() ? views.front().arrivalSec : sends.front().sendSec);
      double end = views.back().arrivalSec;
      if (!answers.empty()) {
        end = std::max(end, answers.back().arrivalSec);
      }
      end += beatSec * 0.5;
      bool started = false;
      CDisplayClock display{buffer};
      const auto take = [&](const CDisplayClock::SItem& item) {
        renderDisplayTick(item, now - stood);
      };

      while (now <= end) {
        while (nextView < views.size() && views[nextView].arrivalSec <= now) {
          const SScheduledView& sv = views[nextView++];
          applyView(sv);
          display.OnView(sv.beat, sv.serverSec, sv.arrivalSec, trace.beats[sv.beatIndex].ticked);
        }
        while (nextSend < sends.size() && sends[nextSend].sendSec <= now) {
          applySend(sends[nextSend++], now - stood);
        }
        while (nextAnswer < answers.size() && answers[nextAnswer].arrivalSec <= now) {
          applyAnswer(answers[nextAnswer++]);
        }

        if (!started) {
          started = display.Start(now, true, take);
        } else {
          const double speed = buffer.Skew(now);
          const double pace = buffer.ServerPace();
          const double rate = std::clamp(std::pow(kSkewBase, -speed), 1.0 / kSkewMax, kSkewMax) * pace;
          (void)display.Frame(now, rate * frameSec / beatSec, take);
        }
        stood += display.Standing() ? frameSec : 0.0;
        now += frameSec;
      }
    }

    // 5. Finalize 3-axis metrics & sort episodes.
    SReplayMetrics& m = result.metrics;
    m.moveReactCount = moveReacts.size();
    m.moveReactP50Beats = Percentile(moveReacts, 0.50);
    m.moveReactP95Beats = Percentile(moveReacts, 0.95);
    m.stopReactCount = stopReacts.size();
    m.stopReactP50Beats = Percentile(stopReacts, 0.50);
    m.stopReactP95Beats = Percentile(stopReacts, 0.95);
    m.stopOvershootMean = Mean(stopOvershoots);
    if (!stopOvershoots.empty()) {
      m.stopOvershootMax = *std::max_element(stopOvershoots.begin(), stopOvershoots.end());
    }

    m.errDrawnMean = Mean(errDrawnVec);
    m.errDrawnP95 = Percentile(errDrawnVec, 0.95);
    if (!errDrawnVec.empty()) {
      m.errDrawnMax = *std::max_element(errDrawnVec.begin(), errDrawnVec.end());
    }
    m.errRawMean = Mean(errRawVec);
    m.errRawP95 = Percentile(errRawVec, 0.95);
    m.errDisplayMean = Mean(errDisplayVec);
    m.effectiveLeadMean = Mean(effLeadVec);

    m.samples = samples;
    m.groundNonRevSamples = groundNonRevSamples;
    m.backCount = backCount;
    m.slideCount = slideCount;
    m.backPct = samples > 0u ? (100.0 * static_cast<double>(backCount) / static_cast<double>(samples)) : 0.0;
    m.slidePct = groundNonRevSamples > 0u
      ? (100.0 * static_cast<double>(slideCount) / static_cast<double>(groundNonRevSamples))
      : 0.0;
    m.maxStep = maxStep;
    m.turnViolations = turnViolations;

    m.predictStats = predictor.Stats();
    m.interpStats = buffer.Stats();
    m.snaps = m.predictStats.snaps;
    m.correctionMost = m.predictStats.correctionMost;
    m.answerOrderLost = m.predictStats.answerOrderLost;

    std::sort(result.episodes.begin(), result.episodes.end(), [](const SAnomalyEpisode& a, const SAnomalyEpisode& b) {
      return a.severity > b.severity;
    });
    return result;
  }
} // namespace scfa::predict_replay
