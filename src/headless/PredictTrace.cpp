// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "headless/PredictTrace.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <optional>
#include <string_view>
#include <utility>

#include "lua/LuaObject.h"
#include "moho/command/ICommandSink.h"
#include "moho/entity/Entity.h"
#include "moho/entity/EntityDb.h"
#include "moho/entity/EntityId.h"
#include "moho/entity/REntityBlueprint.h"
#include "moho/misc/CDecoder.h"
#include "moho/net/CMessage.h"
#include "moho/resource/blueprints/RPropBlueprint.h"
#include "moho/resource/blueprints/RUnitBlueprint.h"
#include "moho/sim/CArmyImpl.h"
#include "moho/sim/CSimArmyEconomyInfo.h"
#include "moho/sim/SSTIArmyVariableData.h"
#include "moho/sim/STIMap.h"
#include "moho/sim/SimDriver.h"
#include "moho/unit/core/Unit.h"
#include "remote/OwnPathGather.h"
#include "remote/client/PredictMotion.h"

// Added in our engine implementation, server mode: see PredictTrace.h.

namespace scfa::headless
{
  namespace
  {
    constexpr float kHeightSampleToWorld = 0.0078125f; // 1/128, exact in IEEE-754 float (STIMap.cpp)
    constexpr float kBeatSeconds = 0.1f;
    constexpr float kTargetPosDelta = 0.01f; // < 1/64 wire quantization (0.015625)
    constexpr float kTargetExtDelta = 0.001f;

    void AppendEscaped(
      std::string& out,
      const char* const text
    )
    {
      out += '"';
      for (const char* at = text != nullptr ? text : ""; *at != '\0'; ++at) {
        const auto c = static_cast<unsigned char>(*at);
        if (c == '"' || c == '\\') {
          out += '\\';
          out += static_cast<char>(c);
        } else if (c < 0x20u) {
          char escaped[8];
          std::snprintf(escaped, sizeof(escaped), "\\u%04x", static_cast<unsigned>(c));
          out += escaped;
        } else {
          out += static_cast<char>(c);
        }
      }
      out += '"';
    }

    void AppendFloat(
      std::string& out,
      float value
    )
    {
      if (!std::isfinite(value)) {
        out += '0';
        return;
      }
      if (value == 0.0f) {
        out += '0'; // normalize -0.0f
        return;
      }
      char buffer[32];
      const auto result = std::to_chars(buffer, buffer + sizeof(buffer), value);
      if (result.ec == std::errc{}) {
        out.append(buffer, static_cast<std::size_t>(result.ptr - buffer));
      } else {
        std::snprintf(buffer, sizeof(buffer), "%.9g", static_cast<double>(value));
        out += buffer;
      }
    }

    void AppendVec3(
      std::string& out,
      const float x,
      const float y,
      const float z
    )
    {
      out += '[';
      AppendFloat(out, x);
      out += ',';
      AppendFloat(out, y);
      out += ',';
      AppendFloat(out, z);
      out += ']';
    }

    void AppendQuatWXYZ(
      std::string& out,
      const float w,
      const float x,
      const float y,
      const float z
    )
    {
      out += '[';
      AppendFloat(out, w);
      out += ',';
      AppendFloat(out, x);
      out += ',';
      AppendFloat(out, y);
      out += ',';
      AppendFloat(out, z);
      out += ']';
    }

    void AppendMotion(
      std::string& out,
      const remote::client::SPredictMotion& m
    )
    {
      out += "{\"leads\":";
      out += m.leads ? "true" : "false";
      out += ",\"maxSpeed\":";
      AppendFloat(out, m.maxSpeed);
      out += ",\"maxSpeedReverse\":";
      AppendFloat(out, m.maxSpeedReverse);
      out += ",\"backUpDistance\":";
      AppendFloat(out, m.backUpDistance);
      out += ",\"rotatesOnSpot\":";
      out += m.rotatesOnSpot ? "true" : "false";
      out += ",\"acceleration\":";
      AppendFloat(out, m.acceleration);
      out += ",\"brake\":";
      AppendFloat(out, m.brake);
      out += ",\"turnRateDegrees\":";
      AppendFloat(out, m.turnRateDegrees);
      out += ",\"turnRadius\":";
      AppendFloat(out, m.turnRadius);
      out += ",\"groundFollow\":";
      out += m.groundFollow ? "true" : "false";
      out += ",\"hover\":";
      out += m.hover ? "true" : "false";
      out += ",\"airborne\":";
      out += m.airborne ? "true" : "false";
      out += ",\"airMove\":";
      AppendFloat(out, m.airMove);
      out += ",\"airDamping\":";
      AppendFloat(out, m.airDamping);
      out += ",\"onGround\":";
      out += m.onGround ? "true" : "false";
      out += ",\"floats\":";
      out += m.floats ? "true" : "false";
      out += ",\"idle\":";
      out += m.idle ? "true" : "false";
      out += ",\"waits\":";
      out += m.waits ? "true" : "false";
      out += ",\"steered\":";
      out += m.steered ? "true" : "false";
      out += ",\"facesSlowly\":";
      out += m.facesSlowly ? "true" : "false";
      out += ",\"wideTurns\":";
      out += m.wideTurns ? "true" : "false";
      out += ",\"steerForce\":";
      AppendFloat(out, m.steerForce);
      out += ",\"turnFacingDegrees\":";
      AppendFloat(out, m.turnFacingDegrees);
      out += ",\"rotateOnSpotBelow\":";
      AppendFloat(out, m.rotateOnSpotBelow);
      out += ",\"fullSpeed\":";
      AppendFloat(out, m.fullSpeed);
      out += ",\"hardestBrake\":";
      AppendFloat(out, m.hardestBrake);
      out += ",\"sizeX\":";
      out += std::to_string(m.sizeX);
      out += ",\"sizeZ\":";
      out += std::to_string(m.sizeZ);
      out += '}';
    }

    void AppendBase64(
      std::string& out,
      const std::uint8_t* const data,
      const std::size_t size
    )
    {
      static constexpr char kAlphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
      out.reserve(out.size() + ((size + 2u) / 3u) * 4u);
      std::size_t i = 0;
      while (i + 3u <= size) {
        const std::uint32_t triple = (static_cast<std::uint32_t>(data[i]) << 16u) |
          (static_cast<std::uint32_t>(data[i + 1u]) << 8u) | static_cast<std::uint32_t>(data[i + 2u]);
        out += kAlphabet[(triple >> 18u) & 0x3Fu];
        out += kAlphabet[(triple >> 12u) & 0x3Fu];
        out += kAlphabet[(triple >> 6u) & 0x3Fu];
        out += kAlphabet[triple & 0x3Fu];
        i += 3u;
      }
      if (i < size) {
        const std::uint32_t b0 = data[i];
        const std::uint32_t b1 = (i + 1u < size) ? data[i + 1u] : 0u;
        const std::uint32_t triple = (b0 << 16u) | (b1 << 8u);
        out += kAlphabet[(triple >> 18u) & 0x3Fu];
        out += kAlphabet[(triple >> 12u) & 0x3Fu];
        out += (i + 1u < size) ? kAlphabet[(triple >> 6u) & 0x3Fu] : '=';
        out += '=';
      }
    }

    [[nodiscard]] bool HasCategory(
      const moho::REntityBlueprint& blueprint,
      const std::string_view category
    )
    {
      return std::ranges::any_of(blueprint.mCategories, [category](const auto& name) {
        return std::string_view{name.c_str(), name.size()} == category;
      });
    }

    [[nodiscard]] bool SearchesOnWay(
      const moho::REntityBlueprint& blueprint,
      const moho::EUnitCommandType type
    )
    {
      if (!HasCategory(blueprint, "PATROLHELPER") || !HasCategory(blueprint, "RECLAIM")) {
        return false;
      }
      return type != moho::EUnitCommandType::UNITCOMMAND_AggressiveMove ||
        (!HasCategory(blueprint, "COMMAND") && !HasCategory(blueprint, "SACU_BEHAVIOR"));
    }

    [[nodiscard]] bool IsFirstTargetOrder(
      const moho::EUnitCommandType type
    ) noexcept
    {
      return type == moho::EUnitCommandType::UNITCOMMAND_AggressiveMove ||
        type == moho::EUnitCommandType::UNITCOMMAND_FormAggressiveMove ||
        type == moho::EUnitCommandType::UNITCOMMAND_Patrol || type == moho::EUnitCommandType::UNITCOMMAND_FormPatrol;
    }

    [[nodiscard]] bool NearFull(
      const float stored,
      const std::uint64_t most
    ) noexcept
    {
      return stored > static_cast<float>(most) * 0.75f;
    }

    [[nodiscard]] bool SameFloat(
      const float a,
      const float b
    ) noexcept
    {
      return std::memcmp(&a, &b, sizeof(float)) == 0;
    }

    [[nodiscard]] std::vector<remote::client::SReclaimable> GatherReclaimables(
      const moho::Sim& sim,
      const int army
    )
    {
      std::vector<remote::client::SReclaimable> out;
      if (sim.mEntityDB == nullptr || army < 0 || static_cast<std::size_t>(army) >= sim.mArmiesList.size()) {
        return out;
      }
      const moho::CArmyImpl* const ownArmy = sim.mArmiesList[static_cast<std::size_t>(army)];
      if (ownArmy == nullptr) {
        return out;
      }
      const moho::SSTIArmyVariableData& own = ownArmy->mVarDat;
      const moho::STIMap* const map = sim.mMapData;
      for (const auto& [id, entity] : sim.mEntityDB->mAllUnits) {
        if (
          entity == nullptr || entity->mOnDestroyDispatched != 0u || entity->mVarDat.mIsDead != 0u ||
          entity->BluePrint == nullptr
        ) {
          continue;
        }
        const bool prop = moho::ClassifyEntityIdFamily(id) == moho::EEntityIdFamily::Prop;
        const bool isUnit = entity->IsUnit() != nullptr;
        if (isUnit == prop) {
          continue;
        }
        const moho::math::Vector3f& pos = entity->mVarDat.mCurTransform.pos_;
        if (!prop) {
          const auto entityArmy = static_cast<unsigned int>((id >> 20u) & 0xFFu);
          if (
            !own.mEnemies.Contains(entityArmy) || entity->mVarDat.mLastTransform.pos_ != pos ||
            entity->mVarDat.mLayerMask == moho::LAYER_Air
          ) {
            continue;
          }
        }
        if (map != nullptr && !map->IsWithin(pos, 1.0f, own.mUseWholeMap != 0u)) {
          continue;
        }
        const float fromCentreX = own.mArmyStart.x + own.mNoRushOffset.x - pos.x;
        const float fromCentreZ = own.mArmyStart.y + own.mNoRushOffset.y - pos.z;
        if (
          own.mNoRushTimer > 0 &&
          fromCentreX * fromCentreX + fromCentreZ * fromCentreZ > own.mNoRushRadius * own.mNoRushRadius
        ) {
          continue;
        }
        if (!HasCategory(*entity->BluePrint, "RECLAIMABLE")) {
          continue;
        }
        remote::client::SReclaimable at{
          pos.x,
          pos.y,
          pos.z,
          remote::client::TargetExtentOf(entity->BluePrint, !prop),
          prop,
          0.0f,
          0.0f,
        };
        if (prop) {
          const auto& economy = static_cast<const moho::RPropBlueprint*>(entity->BluePrint)->Economy;
          at.mass = economy.ReclaimMassMax;
          at.energy = economy.ReclaimEnergyMax;
        }
        out.push_back(at);
      }
      return out;
    }

    struct SRecordedCommand
    {
      int beat = 0;
      bool isIssue = false;
      std::int32_t ctype = 0;
      bool clear = false;
      std::int32_t tgtType = 0;
      std::uint32_t tgtId = 0;
      float px = 0.0f;
      float py = 0.0f;
      float pz = 0.0f;
      float bpExt = 0.0f;
      std::vector<std::uint32_t> ids;
    };
  } // namespace

  /**
   * Command sink fed by `CPredictTrace`'s private decoder. Records every command source message
   * belonging to the focus army's command sources so FIFO `mPending` alignment matches 1:1.
   */
  class CPredictCommandRecorder final : public moho::ICommandSink
  {
  public:
    CPredictCommandRecorder(
      const int army,
      std::vector<std::uint32_t> sources
    )
      : mArmy(army)
      , mSources(std::move(sources))
    {}

    void Take(
      const int upToBeat,
      std::vector<SRecordedCommand>& out
    )
    {
      const std::lock_guard<std::mutex> lock(mMutex);
      auto split = std::stable_partition(mCommands.begin(), mCommands.end(), [upToBeat](const SRecordedCommand& entry) {
        return entry.beat <= upToBeat;
      });
      out.insert(out.end(), std::make_move_iterator(mCommands.begin()), std::make_move_iterator(split));
      mCommands.erase(mCommands.begin(), split);
    }

    void SetCommandSource(
      const moho::CommandSourceId sourceId
    ) override
    {
      const auto source = static_cast<std::uint32_t>(sourceId);
      mOurs = std::find(mSources.begin(), mSources.end(), source) != mSources.end();
    }

    void AdvanceBeat(
      const int beats
    ) override
    {
      mBeat += beats > 0 ? beats : 1;
    }

    void IssueCommand(
      const moho::BVSet<moho::EntId, moho::EntIdUniverse>& entities,
      const moho::SSTICommandIssueData& data,
      const bool clear
    ) override
    {
      if (!mOurs) {
        return;
      }
      SRecordedCommand rec;
      rec.beat = mBeat;
      rec.clear = clear;
      rec.ctype = static_cast<std::int32_t>(data.mCommandType);
      rec.tgtType = static_cast<std::int32_t>(data.mTarget.mType);
      if (data.mTarget.mType == moho::EAiTargetType::AITARGET_Entity) {
        rec.tgtId = static_cast<std::uint32_t>(data.mTarget.mEntityId);
      } else if (data.mTarget.mType == moho::EAiTargetType::AITARGET_Ground) {
        rec.px = data.mTarget.mPos.x;
        rec.py = data.mTarget.mPos.y;
        rec.pz = data.mTarget.mPos.z;
      }
      if (data.mCommandType == moho::EUnitCommandType::UNITCOMMAND_BuildMobile && data.mBlueprint != nullptr) {
        rec.bpExt = remote::client::TargetExtentOf(data.mBlueprint, true);
      }
      entities.ForEachValue([&](const unsigned int id) {
        if (remote::client::IsArmyUnitId(id, mArmy)) {
          rec.ids.push_back(id);
        }
      });
      std::sort(rec.ids.begin(), rec.ids.end());
      // Keep every frame from this army's command sources so FIFO `OnCommandAnswered` stays aligned.
      rec.isIssue = !rec.ids.empty();
      Push(std::move(rec));
    }

    void IssueFactoryCommand(
      const moho::BVSet<moho::EntId, moho::EntIdUniverse>&,
      const moho::SSTICommandIssueData&,
      const bool
    ) override
    {
      PushOther();
    }

    void IncreaseCommandCount(
      moho::CmdId,
      int
    ) override
    {
      PushOther();
    }

    void DecreaseCommandCount(
      moho::CmdId,
      int
    ) override
    {
      PushOther();
    }

    void SetCommandTarget(
      moho::CmdId,
      const moho::SSTITarget&
    ) override
    {
      PushOther();
    }

    void SetCommandType(
      moho::CmdId,
      moho::EUnitCommandType
    ) override
    {
      PushOther();
    }

    void SetCommandCells(
      moho::CmdId,
      const scfa::core::FastVector<moho::SOCellPos>&,
      const moho::math::Vector3<float>&
    ) override
    {
      PushOther();
    }

    void RemoveCommandFromUnitQueue(
      moho::CmdId,
      moho::EntId
    ) override
    {
      PushOther();
    }

    void LuaSimCallback(
      const char*,
      const LuaPlus::LuaObject&,
      const moho::BVSet<moho::EntId, moho::EntIdUniverse>&
    ) override
    {
      PushOther();
    }

    void ProcessInfoPair(
      moho::EntId,
      scfa::StrArg,
      scfa::StrArg
    ) override
    {
      PushOther();
    }

    void RequestPause() override
    {
      PushOther();
    }

    void Resume() override
    {
      PushOther();
    }

    void SingleStep() override
    {
      PushOther();
    }

    /**
     * Stream / host / cheat messages that are not player command frames answered through `OnCommandAnswered`.
     */
    void OnCommandSourceTerminated() override {}
    void VerifyChecksum(
      const scfa::MD5Digest&,
      moho::CSeqNo
    ) override
    {}
    void CreateUnit(
      uint32_t,
      const moho::RResId&,
      const moho::SCoordsVec2&,
      float
    ) override
    {}
    void CreateProp(
      const char*,
      const moho::math::Vector3f&
    ) override
    {}
    void DestroyEntity(
      moho::EntId
    ) override
    {}
    void WarpEntity(
      moho::EntId,
      const moho::VTransform&
    ) override
    {}
    void ExecuteLuaInSim(
      const char*,
      const LuaPlus::LuaObject&
    ) override
    {}
    void ExecuteDebugCommand(
      const char*,
      const moho::math::Vector3<float>&,
      uint32_t,
      const moho::BVSet<moho::EntId, moho::EntIdUniverse>&
    ) override
    {}
    void EndGame() override {}

  private:
    void PushOther()
    {
      if (!mOurs) {
        return;
      }
      SRecordedCommand rec;
      rec.beat = mBeat;
      rec.isIssue = false;
      Push(std::move(rec));
    }

    void Push(
      SRecordedCommand rec
    )
    {
      const std::lock_guard<std::mutex> lock(mMutex);
      mCommands.push_back(std::move(rec));
    }

    int mArmy = -1;
    std::vector<std::uint32_t> mSources;
    bool mOurs = false;
    /**
     * SimDriver publishes beat 0 before any Advance (`mDispatchBeat(1)`), so commands before the first Advance
     * belong to beat 1 (matching CBotCommandRecorder).
     */
    int mBeat = 1;
    std::mutex mMutex;
    std::vector<SRecordedCommand> mCommands;
  };

  CPredictTrace::CPredictTrace(
    moho::RRuleGameRules& rules,
    const int army,
    std::vector<std::uint32_t> sources,
    const float mapSizeX,
    const float mapSizeZ,
    const int fromBeat,
    const int toBeat
  )
    : mArmy(army)
    , mSources(std::move(sources))
    , mMapSizeX(mapSizeX)
    , mMapSizeZ(mapSizeZ)
    , mFromBeat(fromBeat)
    , mToBeat(toBeat)
    , mRecorder(std::make_unique<CPredictCommandRecorder>(mArmy, mSources))
    , mLuaState(new LuaPlus::LuaState(LuaPlus::LuaState::LIB_BASE))
    , mDecoder(std::make_unique<moho::CDecoder>(mRecorder.get(), mNoRecording, &rules, mLuaState.get()))
  {}

  CPredictTrace::~CPredictTrace()
  {
    Uninstall();
    const std::lock_guard<std::mutex> lock(mMutex);
    mStopped.store(true, std::memory_order_release);
    if (mFile != nullptr) {
      std::fflush(mFile);
      std::fclose(mFile);
      mFile = nullptr;
    }
  }

  bool CPredictTrace::Open(
    const std::string& path,
    const std::string& replayPath
  )
  {
    const std::lock_guard<std::mutex> lock(mMutex);
    if (fopen_s(&mFile, path.c_str(), "wb") != 0 || mFile == nullptr) {
      mFile = nullptr;
      return false;
    }
    mReplayPath = replayPath;
    return true;
  }

  void CPredictTrace::Install()
  {
    moho::CDecoder::SetMessageObserver(&CPredictTrace::Observe, this);
    moho::Sim::SetSyncObserver(this);
    mInstalled = true;
  }

  void CPredictTrace::Uninstall()
  {
    if (mInstalled) {
      moho::Sim::SetSyncObserver(nullptr);
      moho::CDecoder::SetMessageObserver(nullptr, nullptr);
      mInstalled = false;
    }
  }

  void CPredictTrace::Finish(
    const bool closeFile
  )
  {
    const std::lock_guard<std::mutex> lock(mMutex);
    mStopped.store(true, std::memory_order_release);
    if (mFile != nullptr) {
      std::fflush(mFile);
      if (closeFile) {
        std::fclose(mFile);
        mFile = nullptr;
      }
    }
  }

  std::string CPredictTrace::Summary() const
  {
    const std::lock_guard<std::mutex> lock(mMutex);
    const std::uint64_t errors = mDecodeErrors.load(std::memory_order_relaxed);
    std::string text = "predict-trace: beats=" + std::to_string(mBeatsWritten) + " units=" + std::to_string(mUnitRows) +
      " paths=" + std::to_string(mPathRows) + " targets=" + std::to_string(mTargetRows) +
      " cmds=" + std::to_string(mIssueCmds) + " otherCmds=" + std::to_string(mOtherCmds) +
      " bytes=" + std::to_string(mBytesWritten);
    if (errors > 0u) {
      text += " decodeErrors=" + std::to_string(errors);
    }
    return text;
  }

  void CPredictTrace::Observe(
    const moho::CMessage& message,
    void* const context
  )
  {
    static_cast<CPredictTrace*>(context)->OnMessage(message);
  }

  void CPredictTrace::OnMessage(
    const moho::CMessage& message
  )
  {
    if (mStopped.load(std::memory_order_acquire) || mInside) {
      return;
    }
    struct SInside
    {
      bool& inside;
      explicit SInside(
        bool& flag
      )
        : inside(flag)
      {
        inside = true;
      }
      ~SInside()
      {
        inside = false;
      }
    } const guard(mInside);
    try {
      mDecoder->ReceiveMessage(const_cast<moho::CMessage*>(&message), nullptr);
    } catch (...) {
      ++mDecodeErrors;
    }
  }

  void CPredictTrace::WriteLineLocked(
    const std::string& line
  )
  {
    if (mFile == nullptr) {
      return;
    }
    std::fwrite(line.data(), 1u, line.size(), mFile);
    std::fputc('\n', mFile);
    mBytesWritten += line.size() + 1u;
  }

  void CPredictTrace::WriteHeaderLocked(
    const moho::Sim& sim
  )
  {
    int hmapW = 0;
    int hmapH = 0;
    std::string hmapB64;
    if (
      sim.mMapData != nullptr && sim.mMapData->mHeightField != nullptr && sim.mMapData->mHeightField->data != nullptr &&
      sim.mMapData->mHeightField->width > 0 && sim.mMapData->mHeightField->height > 0
    ) {
      const moho::CHeightField& hf = *sim.mMapData->mHeightField;
      hmapW = hf.width;
      hmapH = hf.height;
      const std::size_t count = static_cast<std::size_t>(hmapW) * static_cast<std::size_t>(hmapH);
      std::vector<float> heights(count);
      for (std::size_t i = 0; i < count; ++i) {
        heights[i] = static_cast<float>(hf.data[i]) * kHeightSampleToWorld;
      }
      // Target platform is little-endian (Windows x64 / Linux x64/arm64).
      AppendBase64(hmapB64, reinterpret_cast<const std::uint8_t*>(heights.data()), count * sizeof(float));
    }

    std::string header = "{\"t\":\"hdr\",\"army\":" + std::to_string(mArmy) + ",\"sources\":[";
    for (std::size_t i = 0; i < mSources.size(); ++i) {
      if (i != 0u) {
        header += ',';
      }
      header += std::to_string(mSources[i]);
    }
    header += "],\"mapX\":";
    AppendFloat(header, mMapSizeX);
    header += ",\"mapZ\":";
    AppendFloat(header, mMapSizeZ);
    header += ",\"beatSec\":";
    AppendFloat(header, kBeatSeconds);
    header += ",\"replay\":";
    AppendEscaped(header, mReplayPath.c_str());
    header += ",\"hmapW\":" + std::to_string(hmapW) + ",\"hmapH\":" + std::to_string(hmapH) + ",\"hmap_b64\":\"";
    header += hmapB64;
    header += "\"}";
    WriteLineLocked(header);
    mHeaderWritten = true;
  }

  void CPredictTrace::OnCommandsPublished(
    moho::Sim& sim,
    const moho::SSyncData&
  )
  {
    if (mStopped.load(std::memory_order_acquire)) {
      return;
    }

    const int beat = static_cast<int>(sim.mCurBeat);
    std::vector<SRecordedCommand> beatCommands;
    mRecorder->Take(beat, beatCommands);
    if (mToBeat >= 0 && beat > mToBeat) {
      return;
    }

    // Track any entity referenced by this army's AITARGET_Entity commands so non-units (props/wrecks)
    // are captured as `tgt` records too.
    for (const SRecordedCommand& cmd : beatCommands) {
      if (
        cmd.isIssue && cmd.tgtType == static_cast<std::int32_t>(moho::EAiTargetType::AITARGET_Entity) && cmd.tgtId != 0u
      ) {
        mReferencedTargets.insert(cmd.tgtId);
      }
    }

    const bool inRange = (mFromBeat < 0 || beat >= mFromBeat) && (mToBeat < 0 || beat <= mToBeat);
    const bool firstEmit = inRange && !mEmitStarted;
    if (firstEmit) {
      mEmitStarted = true;
    }

    std::vector<std::string> lines;
    std::uint64_t unitRows = 0;
    std::uint64_t pathRows = 0;
    std::uint64_t targetRows = 0;
    std::uint64_t issueCmds = 0;
    std::uint64_t otherCmds = 0;

    if (inRange) {
      std::string beatLine = "{\"t\":\"beat\",\"b\":" + std::to_string(beat) + ",\"ticked\":";
      beatLine += sim.mAdvancedThisTick ? "true" : "false";
      beatLine += ",\"pausedBy\":" + std::to_string(sim.mPausedByCommandSource) + '}';
      lines.push_back(std::move(beatLine));
    }

    // 1. Scan live entities (own units + tracked target entities) in deterministic id order.
    std::map<std::uint32_t, SUnitState> curOwnUnits;
    std::map<std::uint32_t, STargetState> curTargets;
    if (sim.mEntityDB != nullptr) {
      for (const auto& [id, entity] : sim.mEntityDB->mAllUnits) {
        if (entity == nullptr || entity->mOnDestroyDispatched != 0u || entity->mVarDat.mIsDead != 0u) {
          continue;
        }
        const moho::Unit* const unit = entity->IsUnit();
        if (remote::client::IsArmyUnitId(id, mArmy)) {
          if (unit == nullptr) {
            continue;
          }
          const remote::client::SMotionMults mults{
            unit->mUnitVarDat.mAttributes.moveSpeedMult,
            unit->mUnitVarDat.mAttributes.accelerationMult,
            unit->mUnitVarDat.mAttributes.turnMult,
          };
          const auto& tr = unit->mVarDat.mCurTransform;
          SUnitState state;
          state.px = tr.pos_.x;
          state.py = tr.pos_.y;
          state.pz = tr.pos_.z;
          state.qw = tr.orient_.w;
          state.qx = tr.orient_.x;
          state.qy = tr.orient_.y;
          state.qz = tr.orient_.z;
          state.hasCmd = !unit->mUnitVarDat.mCommands.empty();
          state.motion = remote::client::PredictMotionOf(unit->BluePrint, true, unit->mVarDat, mults);
          state.motion.idle = !state.hasCmd;
          state.motion.waits = remote::client::HeldInPlace(unit->mUnitVarDat.mUnitStates, unit->mUnitVarDat.mStunTicks);
          curOwnUnits.emplace(id, state);
        } else if (unit != nullptr || mReferencedTargets.contains(id)) {
          const auto& pos = entity->mVarDat.mCurTransform.pos_;
          const bool isUnit = unit != nullptr;
          STargetState target;
          target.x = pos.x;
          target.y = pos.y;
          target.z = pos.z;
          target.ext = remote::client::TargetExtentOf(entity->BluePrint, isUnit);
          target.dead = false;
          target.isUnit = isUnit;
          curTargets.emplace(id, target);
        }
      }
    }

    // 2. Own unit deltas & deletions.
    std::vector<std::uint32_t> deletedIds;
    for (const auto& [id, _] : mKnownOwnUnits) {
      if (!curOwnUnits.contains(id)) {
        deletedIds.push_back(id);
      }
    }
    if (inRange) {
      for (const auto& [id, cur] : curOwnUnits) {
        const auto prevIt = mKnownOwnUnits.find(id);
        const bool isNew = prevIt == mKnownOwnUnits.end();
        const bool motionChanged = isNew || cur.motion != prevIt->second.motion;
        const bool poseChanged = isNew || !SameFloat(cur.px, prevIt->second.px) ||
          !SameFloat(cur.py, prevIt->second.py) || !SameFloat(cur.pz, prevIt->second.pz) ||
          !SameFloat(cur.qw, prevIt->second.qw) || !SameFloat(cur.qx, prevIt->second.qx) ||
          !SameFloat(cur.qy, prevIt->second.qy) || !SameFloat(cur.qz, prevIt->second.qz) ||
          cur.hasCmd != prevIt->second.hasCmd;
        if (!firstEmit && !isNew && !motionChanged && !poseChanged) {
          continue;
        }
        std::string line =
          "{\"t\":\"unit\",\"b\":" + std::to_string(beat) + ",\"id\":" + std::to_string(id) + ",\"p\":";
        AppendVec3(line, cur.px, cur.py, cur.pz);
        line += ",\"q\":";
        AppendQuatWXYZ(line, cur.qw, cur.qx, cur.qy, cur.qz);
        line += ",\"hasCmd\":";
        line += cur.hasCmd ? "true" : "false";
        if (firstEmit || motionChanged) {
          line += ",\"m\":";
          AppendMotion(line, cur.motion);
        }
        line += '}';
        lines.push_back(std::move(line));
        ++unitRows;
      }
      if (!deletedIds.empty()) {
        std::string line = "{\"t\":\"del\",\"b\":" + std::to_string(beat) + ",\"ids\":[";
        for (std::size_t i = 0; i < deletedIds.size(); ++i) {
          if (i != 0u) {
            line += ',';
          }
          line += std::to_string(deletedIds[i]);
        }
        line += "]}";
        lines.push_back(std::move(line));
      }
    }
    mKnownOwnUnits = std::move(curOwnUnits);

    // 3. Navigator corner paths via shared GatherArmyPaths + CPathLaneSender delta tracking.
    if (mArmy >= 0 && mArmy < static_cast<int>(remote::wire::CDecalRoutes::kArmies)) {
      const auto armyIdx = static_cast<std::size_t>(mArmy);
      remote::GatherArmyPaths(sim, std::uint32_t{1} << armyIdx, mScratchRoute, mArmyPaths);
      auto& gathered = mArmyPaths[armyIdx];
      std::sort(gathered.begin(), gathered.end(), [](const auto& a, const auto& b) {
        return a.id < b.id;
      });
      mPathSender.Beat(gathered, false, mPathLane);
      if (inRange) {
        const auto emitPaths = [&](const std::vector<remote::wire::SUnitPath>& paths) {
          for (const remote::wire::SUnitPath& path : paths) {
            std::string line =
              "{\"t\":\"path\",\"b\":" + std::to_string(beat) + ",\"id\":" + std::to_string(path.id) + ",\"pts\":[";
            for (std::size_t i = 0; i < path.points.size(); ++i) {
              if (i != 0u) {
                line += ',';
              }
              line += '[';
              line += std::to_string(path.points[i][0]);
              line += ',';
              line += std::to_string(path.points[i][1]);
              line += ']';
            }
            line += "]}";
            lines.push_back(std::move(line));
            ++pathRows;
          }
        };
        if (firstEmit) {
          emitPaths(gathered);
        } else {
          emitPaths(mPathLane.paths);
        }
      }
    }

    // 4. Target entity deltas (all non-own units + any AITARGET_Entity prop/wreck ever referenced).
    if (inRange) {
      for (const auto& [id, cur] : curTargets) {
        const auto prevIt = mTrackedTargets.find(id);
        const bool isNew = prevIt == mTrackedTargets.end();
        const bool changed = isNew || std::abs(cur.x - prevIt->second.x) >= kTargetPosDelta ||
          std::abs(cur.y - prevIt->second.y) >= kTargetPosDelta ||
          std::abs(cur.z - prevIt->second.z) >= kTargetPosDelta ||
          std::abs(cur.ext - prevIt->second.ext) >= kTargetExtDelta || cur.dead != prevIt->second.dead;
        if (!firstEmit && !changed) {
          continue;
        }
        std::string line = "{\"t\":\"tgt\",\"b\":" + std::to_string(beat) + ",\"id\":" + std::to_string(id) + ",\"p\":";
        AppendVec3(line, cur.x, cur.y, cur.z);
        line += ",\"ext\":";
        AppendFloat(line, cur.ext);
        line += ",\"dead\":false}";
        lines.push_back(std::move(line));
        ++targetRows;
      }
      for (const auto& [id, prev] : mTrackedTargets) {
        if (!curTargets.contains(id)) {
          std::string line =
            "{\"t\":\"tgt\",\"b\":" + std::to_string(beat) + ",\"id\":" + std::to_string(id) + ",\"p\":";
          AppendVec3(line, prev.x, prev.y, prev.z);
          line += ",\"ext\":";
          AppendFloat(line, prev.ext);
          line += ",\"dead\":true}";
          lines.push_back(std::move(line));
          ++targetRows;
        }
      }
    }
    for (const auto& [id, prev] : mTrackedTargets) {
      if (!prev.isUnit && !curTargets.contains(id)) {
        mReferencedTargets.erase(id);
      }
    }
    mTrackedTargets = std::move(curTargets);

    // 5. Commands (FIFO order matching command decoder stream).
    if (inRange && !beatCommands.empty()) {
      std::optional<std::vector<remote::client::SReclaimable>> reclaimables;
      bool energyFull = false;
      bool massFull = false;
      if (
        mArmy >= 0 && static_cast<std::size_t>(mArmy) < sim.mArmiesList.size() &&
        sim.mArmiesList[static_cast<std::size_t>(mArmy)] != nullptr
      ) {
        const moho::SEconTotals& econ = sim.mArmiesList[static_cast<std::size_t>(mArmy)]->mVarDat.mEconomyTotals;
        energyFull = NearFull(econ.mStored.ENERGY, econ.mMaxStorage.ENERGY);
        massFull = NearFull(econ.mStored.MASS, econ.mMaxStorage.MASS);
      }

      for (const SRecordedCommand& cmd : beatCommands) {
        const std::uint64_t seq = mCmdSeq++;
        std::string line = "{\"t\":\"cmd\",\"b\":" + std::to_string(beat) + ",\"seq\":" + std::to_string(seq) +
          ",\"kind\":\"" + (cmd.isIssue ? "issue" : "other") + "\",\"ctype\":" + std::to_string(cmd.ctype) +
          ",\"clear\":" + (cmd.clear ? "true" : "false") + ",\"tgtType\":" + std::to_string(cmd.tgtType) +
          ",\"tgtId\":" + std::to_string(cmd.tgtId) + ",\"p\":";
        AppendVec3(line, cmd.px, cmd.py, cmd.pz);
        line += ",\"bpExt\":";
        AppendFloat(line, cmd.bpExt);
        if (
          cmd.isIssue && cmd.tgtType == static_cast<std::int32_t>(moho::EAiTargetType::AITARGET_Entity) &&
          cmd.tgtId != 0u && sim.mEntityDB != nullptr
        ) {
          const auto foundTarget = sim.mEntityDB->mAllUnits.find(cmd.tgtId);
          if (foundTarget != sim.mEntityDB->mAllUnits.end() && foundTarget->second != nullptr) {
            moho::Entity* const targetEntity = foundTarget->second;
            const auto& tp = targetEntity->mVarDat.mCurTransform.pos_;
            const float targetExt =
              remote::client::TargetExtentOf(targetEntity->BluePrint, targetEntity->IsUnit() != nullptr);
            line += ",\"tgtP\":";
            AppendVec3(line, tp.x, tp.y, tp.z);
            line += ",\"tgtExt\":";
            AppendFloat(line, targetExt);
          }
        }
        line += ",\"ids\":[";
        for (std::size_t i = 0; i < cmd.ids.size(); ++i) {
          if (i != 0u) {
            line += ',';
          }
          line += std::to_string(cmd.ids[i]);
        }
        line += "],\"reach\":[";

        if (cmd.isIssue && sim.mEntityDB != nullptr) {
          const auto type = static_cast<moho::EUnitCommandType>(cmd.ctype);
          if (remote::client::IsApproachOrder(type)) {
            float targetExtent = cmd.bpExt;
            if (cmd.tgtType == static_cast<std::int32_t>(moho::EAiTargetType::AITARGET_Entity)) {
              const auto foundTarget = sim.mEntityDB->mAllUnits.find(cmd.tgtId);
              if (foundTarget != sim.mEntityDB->mAllUnits.end() && foundTarget->second != nullptr) {
                moho::Entity* const targetEntity = foundTarget->second;
                targetExtent =
                  remote::client::TargetExtentOf(targetEntity->BluePrint, targetEntity->IsUnit() != nullptr);
              } else {
                targetExtent = 0.0f;
              }
            } else if (type != moho::EUnitCommandType::UNITCOMMAND_BuildMobile) {
              targetExtent = 0.0f;
            }
            for (std::size_t i = 0; i < cmd.ids.size(); ++i) {
              if (i != 0u) {
                line += ',';
              }
              const auto foundUnit = sim.mEntityDB->mAllUnits.find(cmd.ids[i]);
              moho::Entity* const unitEntity =
                foundUnit != sim.mEntityDB->mAllUnits.end() ? foundUnit->second : nullptr;
              const bool isUnit = unitEntity != nullptr && unitEntity->IsUnit() != nullptr;
              const float reach = remote::client::PredictReachOf(
                unitEntity != nullptr ? unitEntity->BluePrint : nullptr, isUnit, type, targetExtent
              );
              AppendFloat(line, reach);
            }
          }
        }
        line += "],\"first\":[";

        if (
          cmd.isIssue && sim.mEntityDB != nullptr &&
          cmd.tgtType == static_cast<std::int32_t>(moho::EAiTargetType::AITARGET_Ground)
        ) {
          const auto type = static_cast<moho::EUnitCommandType>(cmd.ctype);
          if (IsFirstTargetOrder(type)) {
            std::vector<std::optional<remote::client::COwnUnitPredictor::SSentCommand::SFirstTarget>> firsts;
            bool anyFirst = false;
            for (std::size_t i = 0; i < cmd.ids.size(); ++i) {
              const auto foundUnit = sim.mEntityDB->mAllUnits.find(cmd.ids[i]);
              moho::Entity* const unitEntity =
                foundUnit != sim.mEntityDB->mAllUnits.end() ? foundUnit->second : nullptr;
              if (
                unitEntity == nullptr || unitEntity->IsUnit() == nullptr || unitEntity->BluePrint == nullptr ||
                !SearchesOnWay(*unitEntity->BluePrint, type)
              ) {
                continue;
              }
              if (!reclaimables) {
                reclaimables = GatherReclaimables(sim, mArmy);
              }
              const auto& from = unitEntity->mVarDat.mCurTransform.pos_;
              const float radius = static_cast<const moho::RUnitBlueprint*>(unitEntity->BluePrint)->AI.GuardScanRadius;
              const remote::client::SReclaimable* const first = remote::client::FirstToReclaim(
                *reclaimables, from.x, from.y, from.z, cmd.px, cmd.pz, radius, energyFull, massFull
              );
              if (first != nullptr) {
                if (!anyFirst) {
                  firsts.resize(cmd.ids.size());
                  anyFirst = true;
                }
                firsts[i] = remote::client::COwnUnitPredictor::SSentCommand::SFirstTarget{
                  first->x,
                  first->y,
                  first->z,
                  remote::client::PredictReachOf(
                    unitEntity->BluePrint, true, moho::EUnitCommandType::UNITCOMMAND_Reclaim, first->extent
                  ),
                };
              }
            }
            if (anyFirst) {
              for (std::size_t i = 0; i < firsts.size(); ++i) {
                if (i != 0u) {
                  line += ',';
                }
                if (!firsts[i]) {
                  line += "null";
                } else {
                  line += "{\"x\":";
                  AppendFloat(line, firsts[i]->x);
                  line += ",\"y\":";
                  AppendFloat(line, firsts[i]->y);
                  line += ",\"z\":";
                  AppendFloat(line, firsts[i]->z);
                  line += ",\"r\":";
                  AppendFloat(line, firsts[i]->reach);
                  line += '}';
                }
              }
            }
          }
        }
        line += "]}";
        lines.push_back(std::move(line));
        if (cmd.isIssue) {
          ++issueCmds;
        } else {
          ++otherCmds;
        }
      }
    }

    const std::lock_guard<std::mutex> lock(mMutex);
    if (mStopped.load(std::memory_order_relaxed) || mFile == nullptr) {
      return;
    }
    if (!mHeaderWritten) {
      WriteHeaderLocked(sim);
    }
    for (const std::string& line : lines) {
      WriteLineLocked(line);
    }
    if (inRange) {
      ++mBeatsWritten;
      mUnitRows += unitRows;
      mPathRows += pathRows;
      mTargetRows += targetRows;
      mIssueCmds += issueCmds;
      mOtherCmds += otherCmds;
    }
  }
} // namespace scfa::headless
