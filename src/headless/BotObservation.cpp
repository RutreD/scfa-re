// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "headless/BotObservation.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <limits>
#include <unordered_set>
#include <utility>

#include "headless/BotObsText.h"
#include "headless/BotTeamView.h"
#include "lua/LuaObject.h"
#include "lua/LuaTableIterator.h"
#include "moho/ai/IAiReconDB.h"
#include "moho/command/ICommandSink.h"
#include "moho/command/SSTICommandConstantData.h"
#include "moho/command/SSTICommandVariableData.h"
#include "moho/entity/REntityBlueprint.h"
#include "moho/misc/CDecoder.h"
#include "moho/net/CMessage.h"
#include "moho/resource/blueprints/RUnitBlueprint.h"
#include "moho/sim/SSTIArmyVariableData.h"
#include "moho/sim/SimDriver.h"
#include "moho/unit/core/Unit.h"

// Added in our engine implementation: see BotObservation.h.

namespace scfa::headless
{
  namespace
  {
    constexpr std::uint32_t kBlipKind = 3u;         // top 4 bits of a recon blip's id (remote/client/ViewMerge.h)
    constexpr std::uint32_t kShownMapWide = 0x100u; // added to a contact's recon flags: visibility mode MapPlayableRect

    [[nodiscard]] constexpr std::uint32_t IdKind(
      const std::uint32_t id
    ) noexcept
    {
      return id >> 28u;
    }
    [[nodiscard]] constexpr std::uint32_t IdArmy(
      const std::uint32_t id
    ) noexcept
    {
      return (id >> 20u) & 0xFFu;
    }

    constexpr const char* kCommandTypeNames[] = {
      "None",
      "Stop",
      "Move",
      "Dive",
      "FormMove",
      "BuildSiloTactical",
      "BuildSiloNuke",
      "BuildFactory",
      "BuildMobile",
      "BuildAssist",
      "Attack",
      "FormAttack",
      "Nuke",
      "Tactical",
      "Teleport",
      "Guard",
      "Patrol",
      "Ferry",
      "FormPatrol",
      "Reclaim",
      "Repair",
      "Capture",
      "TransportLoadUnits",
      "TransportReverseLoadUnits",
      "TransportUnloadUnits",
      "TransportUnloadSpecificUnits",
      "DetachFromTransport",
      "Upgrade",
      "Script",
      "AssistCommander",
      "KillSelf",
      "DestroySelf",
      "Sacrifice",
      "Pause",
      "OverCharge",
      "AggressiveMove",
      "FormAggressiveMove",
      "AssistMove",
      "SpecialAction",
      "Dock",
    };

    [[nodiscard]] const char* CommandTypeName(
      const moho::EUnitCommandType type
    ) noexcept
    {
      const auto index = static_cast<std::size_t>(type);
      return index < std::size(kCommandTypeNames) ? kCommandTypeNames[index] : "Unknown";
    }

    using EntitySet = moho::BVSet<moho::EntId, moho::EntIdUniverse>;

    void AppendIds(
      std::string& out,
      const EntitySet& entities
    )
    {
      out += '[';
      bool first = true;
      entities.ForEachValue([&](const unsigned int id) {
        if (!first) {
          out += ',';
        }
        first = false;
        out += std::to_string(id);
      });
      out += ']';
    }

    void AppendTarget(
      std::string& out,
      const moho::SSTITarget& target
    )
    {
      switch (target.mType) {
      case moho::EAiTargetType::AITARGET_Entity:
        out += "{\"entity\":" + std::to_string(target.mEntityId) + '}';
        return;
      case moho::EAiTargetType::AITARGET_Ground:
        out += "{\"ground\":[";
        AppendFloat(out, target.mPos.x);
        out += ',';
        AppendFloat(out, target.mPos.y);
        out += ',';
        AppendFloat(out, target.mPos.z);
        out += "]}";
        return;
      default:
        out += "null";
        return;
      }
    }

    constexpr float kBeatsPerSecond = 10.0f;
    constexpr int kLuaDepth = 4;            // tables inside tables of an order's or a callback's data
    constexpr std::size_t kLuaEntries = 64; // entries written per table

    // A Lua value as JSON. A table becomes an object with its keys sorted, so the text doesn't depend on the
    // table's own order; what JSON has no form for (functions, entities) is null.
    void AppendLua(
      std::string& out,
      const LuaPlus::LuaObject& value,
      const int depth
    )
    {
      if (value.IsString()) {
        AppendEscaped(out, value.GetString());
      } else if (value.IsNumber()) {
        const double number = value.GetNumber();
        char text[40];
        std::snprintf(text, sizeof(text), "%.9g", number);
        out += std::isfinite(number) ? text : "null";
      } else if (value.IsBoolean()) {
        out += value.GetBoolean() ? "true" : "false";
      } else if (value.IsTable() && depth > 0) {
        std::vector<std::pair<std::string, std::string>> entries;
        for (LuaPlus::LuaTableIterator it(value, 1); !it.m_isDone; it.Next()) {
          const LuaPlus::LuaObject& key = it.GetKey();
          std::string name;
          if (key.IsString()) {
            name = key.GetString();
          } else if (key.IsNumber()) {
            char text[40];
            std::snprintf(text, sizeof(text), "%.9g", key.GetNumber());
            name = text;
          } else {
            continue;
          }
          std::string text;
          AppendLua(text, it.GetValue(), depth - 1);
          entries.emplace_back(std::move(name), std::move(text));
        }
        std::sort(entries.begin(), entries.end());
        entries.resize(std::min(entries.size(), kLuaEntries));
        out += '{';
        for (std::size_t i = 0; i < entries.size(); ++i) {
          out += i != 0u ? "," : "";
          AppendEscaped(out, entries[i].first.c_str());
          out += ':';
          out += entries[i].second;
        }
        out += '}';
      } else {
        out += "null";
      }
    }
  } // namespace

  /**
   * A command as JSON, the beat it runs in, and the entity it points at (0: none).
   */
  struct SBotCommand
  {
    int beat = 0;
    std::string json;
    std::uint32_t target = 0;
  };

  /**
   * The decisions half: a command sink fed by a decoder of its own. It keeps the commands of the
   * focus army's sources, as JSON, tagged with the beat they were sent in. Called on the sim's
   * thread; read on the packet thread.
   */
  class CBotCommandRecorder final : public moho::ICommandSink
  {
  public:
    CBotCommandRecorder(
      const int army,
      std::vector<std::uint32_t> sources
    )
      : mArmy(static_cast<std::uint32_t>(army))
      , mSources(std::move(sources))
    {}

    /**
     * Hands over the commands of beats up to `beat`, oldest first.
     */
    void Take(
      const int beat,
      std::vector<SBotCommand>& out
    )
    {
      const std::lock_guard<std::mutex> lock(mMutex);
      auto split = std::stable_partition(mCommands.begin(), mCommands.end(), [beat](const auto& entry) {
        return entry.beat <= beat;
      });
      out.insert(out.end(), std::make_move_iterator(mCommands.begin()), std::make_move_iterator(split));
      mCommands.erase(mCommands.begin(), split);
    }

    [[nodiscard]] std::uint64_t Recorded() const
    {
      const std::lock_guard<std::mutex> lock(mMutex);
      return mRecorded;
    }

    void SetCommandSource(
      const moho::CommandSourceId sourceId
    ) override
    {
      const auto source = static_cast<std::uint32_t>(sourceId);
      mOurs = std::find(mSources.begin(), mSources.end(), source) != mSources.end();
    }

    void AdvanceBeat(
      int
    ) override
    {
      ++mBeat;
    }

    void IssueCommand(
      const EntitySet& entities,
      const moho::SSTICommandIssueData& data,
      const bool clear
    ) override
    {
      Issue("issue", entities, data, clear);
    }

    void IssueFactoryCommand(
      const EntitySet& entities,
      const moho::SSTICommandIssueData& data,
      const bool clear
    ) override
    {
      Issue("factory", entities, data, clear);
    }

    void IncreaseCommandCount(
      const moho::CmdId id,
      const int count
    ) override
    {
      if (Foreign(id)) {
        return;
      }
      Record(
        "{\"op\":\"count\",\"cmd\":" + std::to_string(static_cast<std::int32_t>(id)) +
        ",\"delta\":" + std::to_string(count) + '}'
      );
    }

    void DecreaseCommandCount(
      const moho::CmdId id,
      const int count
    ) override
    {
      if (Foreign(id)) {
        return;
      }
      // A negative count empties the order in the sim (CUnitCommand::DecreaseCount), as the largest one does.
      const int taken = count >= 0 ? count : std::numeric_limits<std::int32_t>::max();
      Record(
        "{\"op\":\"count\",\"cmd\":" + std::to_string(static_cast<std::int32_t>(id)) +
        ",\"delta\":" + std::to_string(-taken) + '}'
      );
    }

    void SetCommandTarget(
      const moho::CmdId id,
      const moho::SSTITarget& target
    ) override
    {
      if (Foreign(id)) {
        return;
      }
      std::string json =
        "{\"op\":\"retarget\",\"cmd\":" + std::to_string(static_cast<std::int32_t>(id)) + ",\"target\":";
      AppendTarget(json, target);
      json += '}';
      Record(std::move(json));
    }

    void SetCommandType(
      const moho::CmdId id,
      const moho::EUnitCommandType type
    ) override
    {
      if (Foreign(id)) {
        return;
      }
      std::string json = "{\"op\":\"retype\",\"cmd\":" + std::to_string(static_cast<std::int32_t>(id)) + ",\"type\":";
      AppendEscaped(json, CommandTypeName(type));
      json += '}';
      Record(std::move(json));
    }

    void SetCommandCells(
      const moho::CmdId id,
      const scfa::core::FastVector<moho::SOCellPos>&,
      const moho::math::Vector3<float>& target
    ) override
    {
      if (Foreign(id)) {
        return;
      }
      std::string json = "{\"op\":\"cells\",\"cmd\":" + std::to_string(static_cast<std::int32_t>(id)) + ",\"pos\":[";
      AppendFloat(json, target.x);
      json += ',';
      AppendFloat(json, target.y);
      json += ',';
      AppendFloat(json, target.z);
      json += "]}";
      Record(std::move(json));
    }

    void RemoveCommandFromUnitQueue(
      const moho::CmdId id,
      const moho::EntId unitId
    ) override
    {
      if (!Own(static_cast<std::uint32_t>(unitId))) {
        return;
      }
      Record(
        "{\"op\":\"dequeue\",\"cmd\":" + std::to_string(static_cast<std::int32_t>(id)) +
        ",\"unit\":" + std::to_string(static_cast<std::uint32_t>(unitId)) + '}'
      );
    }

    void LuaSimCallback(
      const char* const fnName,
      const LuaPlus::LuaObject& arguments,
      const EntitySet& entities
    ) override
    {
      if (!mOurs) {
        return;
      }
      std::string json = "{\"op\":\"callback\",\"name\":";
      AppendEscaped(json, fnName);
      json += ",\"units\":";
      const EntitySet units = OwnUnits(entities);
      AppendIds(json, units);
      if (Any(units) && arguments.IsTable()) {
        json += ",\"args\":";
        AppendLua(json, arguments, kLuaDepth);
      }
      json += '}';
      Record(std::move(json));
    }

    void ProcessInfoPair(
      const moho::EntId entityId,
      const scfa::StrArg key,
      const scfa::StrArg value
    ) override
    {
      if (!Own(static_cast<std::uint32_t>(entityId))) {
        return;
      }
      std::string json =
        "{\"op\":\"info\",\"unit\":" + std::to_string(static_cast<std::uint32_t>(entityId)) + ",\"key\":";
      AppendEscaped(json, key);
      json += ",\"value\":";
      AppendEscaped(json, value);
      json += '}';
      Record(std::move(json));
    }

    /**
     * Not a player's decision (the client manager's own, cheats, or the end of the stream).
     */
    void OnCommandSourceTerminated() override {}
    void VerifyChecksum(
      const scfa::MD5Digest&,
      moho::CSeqNo
    ) override
    {}
    void RequestPause() override {}
    void Resume() override {}
    void SingleStep() override {}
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
      const EntitySet&
    ) override
    {}
    void EndGame() override {}

  private:
    /**
     * Units are filtered to the focus army's. The count, retarget, retype and cells ops name a command, not a unit;
     * they are dropped for a command whose issue was dropped as another army's, and kept otherwise.
     */
    [[nodiscard]] bool Foreign(
      const moho::CmdId id
    ) const
    {
      return mForeignCommands.contains(static_cast<std::int32_t>(id));
    }

    [[nodiscard]] bool Own(
      const std::uint32_t id
    ) const noexcept
    {
      return IdArmy(id) == mArmy && IdKind(id) != kBlipKind;
    }

    [[nodiscard]] EntitySet OwnUnits(
      const EntitySet& entities
    ) const
    {
      EntitySet units{};
      entities.ForEachValue([&](const unsigned int id) {
        if (Own(id)) {
          (void)units.Add(static_cast<moho::EntId>(id));
        }
      });
      return units;
    }

    [[nodiscard]] static bool Any(
      const EntitySet& units
    )
    {
      bool any = false;
      units.ForEachValue([&](unsigned int) {
        any = true;
      });
      return any;
    }

    void Issue(
      const char* const op,
      const EntitySet& entities,
      const moho::SSTICommandIssueData& data,
      const bool clear
    )
    {
      if (!mOurs) {
        return;
      }
      // Only the focus army's units: a source can also command another army's (shared control).
      const EntitySet units = OwnUnits(entities);
      if (!Any(units)) {
        // Later edits of this command (count, retarget, retype, cells) are another army's too.
        mForeignCommands.insert(data.nextCommandId);
        return;
      }
      // `nextCommandId`: the id the edit rows below name.
      std::string json = "{\"op\":\"";
      json += op;
      json += "\",\"cmd\":" + std::to_string(data.nextCommandId) + ",\"type\":";
      AppendEscaped(json, CommandTypeName(data.mCommandType));
      json += ",\"units\":";
      AppendIds(json, units);
      json += ",\"target\":";
      AppendTarget(json, data.mTarget);
      if (data.mBlueprint != nullptr) {
        json += ",\"bp\":";
        AppendEscaped(json, data.mBlueprint->mBlueprintId.c_str());
      }
      if (data.mCommandType == moho::EUnitCommandType::UNITCOMMAND_Script && data.mObject.IsTable()) {
        json += ",\"lua\":"; // the task and its data: TaskName, and an enhancement's name
        AppendLua(json, data.mObject, kLuaDepth);
      }
      json += ",\"clear\":";
      json += clear ? '1' : '0';
      json += '}';
      const bool entity = data.mTarget.mType == moho::EAiTargetType::AITARGET_Entity;
      Record(std::move(json), true, entity ? static_cast<std::uint32_t>(data.mTarget.mEntityId) : 0u);
    }

    void Record(
      std::string json,
      const bool checked = false,
      const std::uint32_t target = 0u
    )
    {
      if (!checked && !mOurs) {
        return;
      }
      const std::lock_guard<std::mutex> lock(mMutex);
      mCommands.push_back({mBeat, std::move(json), target});
      ++mRecorded;
    }

    std::uint32_t mArmy;
    std::vector<std::uint32_t> mSources;
    std::unordered_set<std::int32_t> mForeignCommands; // ids of issued commands that held none of the army's units
    bool mOurs = false;
    /**
     * The beat the next command runs in. The driver publishes beat 0 as its opening sync, before any Advance message
     * (CSimDriver, SimDriver.cpp: `FinalizeSyncDispatchLocked` ahead of the loop, `mDispatchBeat(1)`), and each Advance
     * then runs the next beat; so the commands before the first Advance run in beat 1, and so on.
     */
    int mBeat = 1;
    mutable std::mutex mMutex;
    std::vector<SBotCommand> mCommands;
    std::uint64_t mRecorded = 0;
  };

  CBotObservation::CBotObservation(
    moho::RRuleGameRules& rules,
    const int army,
    std::vector<std::uint32_t> sources,
    const int every
  )
    : mArmy(army)
    , mSources(std::move(sources))
    , mEvery(std::max(every, 1))
    , mRecorder(std::make_unique<CBotCommandRecorder>(mArmy, mSources))
    , mLuaState(new LuaPlus::LuaState(LuaPlus::LuaState::LIB_BASE))
    , mDecoder(std::make_unique<moho::CDecoder>(mRecorder.get(), mNoRecording, &rules, mLuaState.get()))
    , mTeam(std::make_unique<CBotTeamView>(mArmy, mEvery))
  {}

  CBotObservation::~CBotObservation()
  {
    Uninstall();
    if (mFile != nullptr) {
      std::fclose(mFile);
    }
  }

  bool CBotObservation::Open(
    const std::string& path,
    const std::string& replayPath
  )
  {
    if (fopen_s(&mFile, path.c_str(), "wb") != 0) {
      mFile = nullptr;
      return false;
    }
    std::string header = "{\"format\":\"scfa-bot-obs\",\"version\":5,\"replay\":";
    AppendEscaped(header, replayPath.c_str());
    header += ",\"army\":" + std::to_string(mArmy) + ",\"sources\":[";
    for (std::size_t i = 0; i < mSources.size(); ++i) {
      header += (i != 0u ? "," : "") + std::to_string(mSources[i]);
    }
    header += "],\"every\":" + std::to_string(mEvery) + "}\n";
    std::fputs(header.c_str(), mFile);
    return true;
  }

  void CBotObservation::Install()
  {
    moho::CDecoder::SetMessageObserver(&CBotObservation::Observe, this);
    mTeam->Install();
    mInstalled = true;
  }

  void CBotObservation::Uninstall()
  {
    if (mInstalled) {
      mTeam->Uninstall();
      moho::CDecoder::SetMessageObserver(nullptr, nullptr);
      mInstalled = false;
    }
  }

  void CBotObservation::Observe(
    const moho::CMessage& message,
    void* const context
  )
  {
    static_cast<CBotObservation*>(context)->OnMessage(message);
  }

  void CBotObservation::OnMessage(
    const moho::CMessage& message
  )
  {
    if (mInside) {
      return; // this observation's own decoder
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
    // Nothing this decoder throws may reach the sim's decoder, which calls this before its own decode.
    try {
      mDecoder->ReceiveMessage(const_cast<moho::CMessage*>(&message), nullptr);
    } catch (...) {
      ++mDecodeErrors;
    }
  }

  /**
   * Visibility modes: only MapPlayableRect and ReconGrid ever show a unit.
   */
  bool CBotObservation::TypeKnown(
    const SEntity& entity
  ) const noexcept
  {
    if (!entity.blip) {
      return true;
    }
    if (entity.visibilityMode == std::to_underlying(moho::EUserEntityVisibilityMode::MapPlayableRect)) {
      return true;
    }
    if (entity.visibilityMode != std::to_underlying(moho::EUserEntityVisibilityMode::ReconGrid)) {
      return false;
    }
    // As `UserUnit::UpdateVisibility` shows the mesh.
    const std::uint32_t needed =
      entity.mobile ? static_cast<std::uint32_t>(moho::RECON_LOSNow) : static_cast<std::uint32_t>(moho::RECON_LOSEver);
    return (entity.recon & needed) != 0u;
  }

  bool CBotObservation::InSightNow(
    const SEntity& entity
  ) const noexcept
  {
    // Health shows on intel bit 0x08 whatever the visibility mode (the icon's "health-valid" bit).
    return !entity.blip || (entity.recon & static_cast<std::uint32_t>(moho::RECON_LOSNow)) != 0u;
  }

  bool CBotObservation::IconKnown(
    const SEntity& entity
  ) const noexcept
  {
    // The strategic icon picks the blueprint's own icon, and the owner's colour, on intel bit 0x10 (RECON_LOSEver),
    // mobile or not (`PickUnitStrategicIconTexture`, `PlaceUnitIcon`, CWldSessionRender.cpp); else a generic icon.
    return !entity.blip || (entity.recon & static_cast<std::uint32_t>(moho::RECON_LOSEver)) != 0u || TypeKnown(entity);
  }

  bool CBotObservation::ContactShown(
    const SEntity& entity
  ) const noexcept
  {
    const bool shownMode =
      entity.visibilityMode == std::to_underlying(moho::EUserEntityVisibilityMode::MapPlayableRect) ||
      entity.visibilityMode == std::to_underlying(moho::EUserEntityVisibilityMode::ReconGrid);
    if (entity.dead || !shownMode) {
      return false;
    }
    if (TypeKnown(entity)) {
      return true;
    }
    // A known fake (jammer) has its strategic icon suppressed outright (intel bit 0x20, CWldSessionRender.cpp).
    if ((entity.recon & static_cast<std::uint32_t>(moho::RECON_KnownFake)) != 0u) {
      return false;
    }
    constexpr std::uint32_t kDetectedNow = static_cast<std::uint32_t>(moho::RECON_Radar) |
      static_cast<std::uint32_t>(moho::RECON_Sonar) | static_cast<std::uint32_t>(moho::RECON_Omni) |
      static_cast<std::uint32_t>(moho::RECON_LOSNow) | static_cast<std::uint32_t>(moho::RECON_LOSEver);
    return (entity.recon & kDetectedNow) != 0u;
  }

  const char* CBotObservation::GenericClass(
    const SEntity& entity
  ) noexcept
  {
    // The generic icon (`PickGenericStrategicIconTexture`): structure by the
    // blueprint's own IsMobile, else by the entity's layer.
    if (!entity.blueprintMobile) {
      return "structure";
    }
    switch (entity.layer) {
    case 1:
      return "land";
    case 2:
    case 4:
    case 8:
      return "naval";
    case 16:
      return "air";
    default:
      return "other";
    }
  }

  /**
   * As `CWldSession::DoBeat` keeps its command helpers from the same four lists.
   */
  void CBotObservation::TakeOrders(
    const moho::SSyncData& packet
  )
  {
    for (const moho::SSTICommandConstantData& descriptor : packet.mPublishedCommandDescriptors) {
      (void)mOrders.try_emplace(static_cast<std::int32_t>(descriptor.cmd));
    }
    for (const moho::SSyncPublishedCommandPacket& published : packet.mPublishedCommandPackets) {
      const auto found = mOrders.find(static_cast<std::int32_t>(published.commandId));
      if (found == mOrders.end()) {
        continue;
      }
      const moho::SSTICommandVariableData& data = published.variableData;
      found->second.type = static_cast<std::int32_t>(data.mCmdType);
      found->second.onGround = data.mTarget1.mType == moho::EAiTargetType::AITARGET_Ground;
      found->second.x = data.mTarget1.mPos.x;
      found->second.z = data.mTarget1.mPos.z;
    }
    for (const moho::CmdId id : packet.mPendingCommandEventRemovals) {
      mOrders.erase(static_cast<std::int32_t>(id));
    }
    for (const moho::CmdId id : packet.mPendingReleasedCommandIds) {
      mOrders.erase(static_cast<std::int32_t>(id));
    }
  }

  /**
   * The end of an own unit's row, `,{...}` with only the fields that are set; nothing when none is.
   */
  void CBotObservation::AppendOwnState(
    const SEntity& entity,
    const int cargo,
    std::string& line
  ) const
  {
    std::string state;
    const auto add = [&state](const char* const key, const std::string& value) {
      state += state.empty() ? "\"" : ",\"";
      state += key;
      state += "\":";
      state += value;
    };
    const auto ratio = [](const float value) {
      std::string text;
      AppendFloat(text, value, 2);
      return text;
    };
    if (!entity.commands.empty()) {
      const auto order = mOrders.find(entity.commands.front());
      if (order != mOrders.end()) {
        add("order", std::to_string(order->second.type));
        if (order->second.onGround) {
          std::string place = "[";
          AppendFloat(place, order->second.x);
          place += ',';
          AppendFloat(place, order->second.z);
          place += ']';
          add("dest", place);
        }
      }
      add("queue", std::to_string(entity.commands.size()));
    }
    if (entity.hasFocus) {
      add("focus", "1");
    }
    if (entity.paused) {
      add("paused", "1");
    }
    if (entity.repeatQueue) {
      add("repeat", "1");
    }
    if (entity.fireState != 0) {
      add("fire", std::to_string(entity.fireState));
    }
    if (entity.scriptBits != 0u) {
      add("bits", std::to_string(entity.scriptBits));
    }
    if (entity.shield > 0.0f) {
      add("shield", ratio(entity.shield));
    }
    if (entity.fuel >= 0.0f) {
      add("fuel", ratio(entity.fuel));
    }
    if (entity.tacticalMissiles > 0) {
      add("tml", std::to_string(entity.tacticalMissiles));
    }
    if (entity.nukes > 0) {
      add("nukes", std::to_string(entity.nukes));
    }
    if (cargo > 0) {
      add("cargo", std::to_string(cargo));
    }
    if (entity.mobile) {
      add("heading", ratio(entity.heading));
    }
    const auto addPair = [&add](const char* const key, const std::array<float, 2>& pair) {
      if (pair[0] != 0.0f || pair[1] != 0.0f) {
        std::string text;
        AppendPair(text, pair[0], pair[1]);
        add(key, text);
      }
    };
    addPair("made", entity.made);
    addPair("used", entity.used);
    if (!state.empty()) {
      line += ",{" + state + '}';
    }
  }

  void CBotObservation::OnPacket(
    const moho::SSyncData& packet
  )
  {
    TakeOrders(packet);
    mTeam->OnPacket(packet);
    auto addUnit = [this](const moho::SCreateEntityParams& params) {
      SEntity& entity = mEntities[params.mEntityId];
      entity = SEntity{};
      entity.blip = IdKind(params.mEntityId) == kBlipKind;
      if (params.mBlueprint != nullptr) {
        entity.blueprint = params.mBlueprint->mBlueprintId.c_str();
        // As `UserUnit::IsMobile`, which `UpdateVisibility` asks: motion types Land through AmphibiousFloating
        // move; None and Special don't (`RUnitBlueprint::IsMobile` counts Special as mobile).
        const moho::RUnitBlueprint* const unitBlueprint = params.mBlueprint->IsUnitBlueprint();
        const auto motionType =
          unitBlueprint != nullptr ? static_cast<std::uint32_t>(unitBlueprint->Physics.MotionType) : 0u;
        entity.mobile = (motionType - 1u) <= (static_cast<std::uint32_t>(moho::RULEUMT_AmphibiousFloating) - 1u);
        entity.blueprintMobile = params.mBlueprint->IsMobile();
        entity.icon = params.mBlueprint->mStrategicIconName.c_str();
      }
    };
    for (const moho::SCreateUnitParams& params : packet.mNewUnits) {
      addUnit(params);
    }

    for (const moho::SEntityVariableUpdateEntry& update : packet.mEntityUpdates) {
      const auto found = mEntities.find(static_cast<std::uint32_t>(update.mEntityId));
      if (found == mEntities.end()) {
        continue; // a prop, projectile or other plain entity: not in the view yet
      }
      const moho::SSTIEntityVariableData& data = update.mVariableData;
      SEntity& entity = found->second;
      entity.x = data.mCurTransform.pos_.x;
      entity.y = data.mCurTransform.pos_.y;
      entity.z = data.mCurTransform.pos_.z;
      entity.health = data.mHealth;
      entity.maxHealth = data.mMaxHealth;
      entity.fraction = data.mFractionComplete;
      entity.beingBuilt = data.mIsBeingBuilt != 0u;
      entity.dead = data.mIsDead != 0u;
      entity.visibilityMode = std::to_underlying(data.mVisibilityMode);
      entity.layer = std::to_underlying(data.mLayerMask);
      entity.carrier = data.mAttachmentParentRef;
      const moho::math::Quaternionf& turn = data.mCurTransform.orient_;
      entity.heading =
        std::atan2((turn.w * turn.y + turn.z * turn.x) * 2.0f, 1.0f - (turn.y * turn.y + turn.x * turn.x) * 2.0f);
    }

    for (const moho::SUnitVariableUpdateEntry& update : packet.mUnitUpdates) {
      const auto found = mEntities.find(static_cast<std::uint32_t>(update.mEntityId));
      if (found == mEntities.end()) {
        continue;
      }
      SEntity& entity = found->second;
      entity.recon = static_cast<std::uint32_t>(update.mReconFlags);
      const moho::SSTIUnitVariableData& data = update.mVariableData;
      entity.busy = data.mIsBusy != 0;
      entity.workProgress = data.mWorkProgress;
      if (entity.blip || IdArmy(static_cast<std::uint32_t>(update.mEntityId)) != static_cast<std::uint32_t>(mArmy)) {
        continue; // the rest is what a player sees of their own units only
      }
      entity.commands.clear();
      for (const moho::CmdId id : data.mCommands) {
        entity.commands.push_back(static_cast<std::int32_t>(id));
      }
      entity.scriptBits = data.mScriptbits;
      entity.fireState = data.mFireState;
      entity.tacticalMissiles = data.mTacticalSiloStorageCount;
      entity.nukes = data.mNukeSiloStorageCount;
      entity.fuel = data.mFuelRatio;
      entity.shield = data.mShieldRatio;
      entity.paused = data.mIsPaused;
      entity.repeatQueue = data.mRepeatQueue;
      entity.made = {data.mProduced.MASS * kBeatsPerSecond, data.mProduced.ENERGY * kBeatsPerSecond};
      entity.used = {data.mMaintainenceCost.MASS * kBeatsPerSecond, data.mMaintainenceCost.ENERGY * kBeatsPerSecond};
      entity.hasFocus = mEntities.contains(static_cast<std::uint32_t>(data.mFocusUnit));
    }

    for (const moho::EntId id : packet.mDeleteIds) {
      mEntities.erase(static_cast<std::uint32_t>(id));
    }
    for (const moho::EntId id : packet.mEraseIds) {
      mEntities.erase(static_cast<std::uint32_t>(id));
    }

    if (mArmy >= 0 && static_cast<std::size_t>(mArmy) < packet.mArmyUpdates.size()) {
      mEconomy.clear();
      AppendEconomy(mEconomy, packet.mArmyUpdates[static_cast<std::size_t>(mArmy)].mEconomyTotals);
    }

    if (!packet.mPlayableRectUpdates.empty()) {
      const scfa::Rect2i& rect = packet.mPlayableRectUpdates.back();
      mPlayableRect = "[" + std::to_string(rect.x0) + ',' + std::to_string(rect.z0) + ',' + std::to_string(rect.x1) +
        ',' + std::to_string(rect.z1) + ']';
    }

    if (mFile != nullptr && packet.mCurBeat >= 0 && packet.mCurBeat % mEvery == 0) {
      WriteSample(packet);
    }
  }

  void CBotObservation::WriteCommands(
    const int upToBeat,
    std::string& line
  )
  {
    std::vector<SBotCommand> commands;
    mRecorder->Take(upToBeat, commands);
    line += ",\"cmds\":[";
    for (std::size_t i = 0; i < commands.size(); ++i) {
      if (i != 0u) {
        line += ',';
      }
      // `{"b":<beat>,` in front of the command's own fields.
      line += "{\"b\":" + std::to_string(commands[i].beat) + ',';
      line.append(commands[i].json, 1u, std::string::npos);
      // Where the wreck, rock or tree is that the player clicked.
      if (const SBotPlace* const place = mTeam->PropPlace(commands[i].target); place != nullptr) {
        line.back() = ',';
        line += "\"at\":[";
        AppendFloat(line, place->x);
        line += ',';
        AppendFloat(line, place->z);
        line += "]}";
      }
    }
    line += ']';
    mCommandsWritten += commands.size();
  }

  void CBotObservation::WriteSample(
    const moho::SSyncData& packet
  )
  {
    std::vector<std::pair<std::uint32_t, const SEntity*>> sorted;
    sorted.reserve(mEntities.size());
    for (const auto& [id, entity] : mEntities) {
      sorted.emplace_back(id, &entity);
    }
    std::sort(sorted.begin(), sorted.end(), [](const auto& a, const auto& b) {
      return a.first < b.first;
    });

    std::string line = "{\"beat\":" + std::to_string(packet.mCurBeat) + ",\"tick\":" + std::to_string(packet.mCurTick);
    if (!mPlayableRect.empty()) {
      line += ",\"rect\":" + mPlayableRect;
      mPlayableRect.clear();
    }
    if (!mEconomy.empty()) {
      line += ",\"eco\":" + mEconomy;
    }

    std::unordered_map<std::uint32_t, int> cargo; // by carrier; a unit under construction is no cargo
    for (const auto& [id, entity] : sorted) {
      if (!entity->blip && !entity->dead && !entity->beingBuilt && entity->mobile) {
        ++cargo[entity->carrier];
      }
    }

    // Own units: [id, bp, x, y, z, health, maxHealth, fraction, busy, work, state?] (AppendOwnState)
    line += ",\"own\":[";
    bool first = true;
    for (const auto& [id, entity] : sorted) {
      if (entity->blip || entity->dead || IdArmy(id) != static_cast<std::uint32_t>(mArmy)) {
        continue;
      }
      line += first ? "[" : ",[";
      first = false;
      line += std::to_string(id) + ',';
      AppendEscaped(line, entity->blueprint.c_str());
      for (const float value : {entity->x, entity->y, entity->z, entity->health, entity->maxHealth}) {
        line += ',';
        AppendFloat(line, value);
      }
      line += ',';
      AppendFloat(line, entity->fraction, 2);
      line += entity->busy ? ",1," : ",0,";
      AppendFloat(line, entity->workProgress, 2);
      const auto carried = cargo.find(id);
      AppendOwnState(*entity, carried != cargo.end() ? carried->second : 0, line);
      line += ']';
      ++mOwnRows;
    }

    // Contacts (other armies' units as this player's UI shows them):
    // [id, bp or null, icon or null, generic class, x, y, z, recon flags, health or null, maxHealth or null,
    //  army or null]: the three levels the UI shows. The generic icon's class always; the unit's own strategic icon
    // and owner once seen (0x10); the mesh, and so the exact blueprint, by `UserUnit::UpdateVisibility`.
    line += "],\"contacts\":[";
    first = true;
    for (const auto& [id, entity] : sorted) {
      const bool otherArmyUnit = !entity->blip && IdArmy(id) != static_cast<std::uint32_t>(mArmy);
      if ((!entity->blip && !otherArmyUnit) || !ContactShown(*entity)) {
        continue;
      }
      const bool known = TypeKnown(*entity);
      const bool iconKnown = IconKnown(*entity);
      line += first ? "[" : ",[";
      first = false;
      line += std::to_string(id) + ',';
      if (known) {
        AppendEscaped(line, entity->blueprint.c_str());
      } else {
        line += "null";
      }
      line += ',';
      if (iconKnown) {
        AppendEscaped(line, entity->icon.c_str());
      } else {
        line += "null";
      }
      line += ',';
      AppendEscaped(line, GenericClass(*entity));
      for (const float value : {entity->x, entity->y, entity->z}) {
        line += ',';
        AppendFloat(line, value);
      }
      // The recon flags, plus kShownMapWide when the entity's visibility mode is MapPlayableRect: the UI then draws
      // its mesh whatever the intel (`UserUnit::UpdateVisibility`), as for civilians revealed at the start.
      std::uint32_t flags = entity->recon;
      if (entity->visibilityMode == std::to_underlying(moho::EUserEntityVisibilityMode::MapPlayableRect)) {
        flags |= kShownMapWide;
      }
      line += ',' + std::to_string(flags) + ',';
      // Health only while in sight now: a structure remembered from an earlier sighting
      // (RECON_LOSEver alone) keeps its type and owner, not its live health.
      if (known && InSightNow(*entity)) {
        AppendFloat(line, entity->health);
        line += ',';
        AppendFloat(line, entity->maxHealth);
      } else {
        line += "null,null";
      }
      line += iconKnown ? ',' + std::to_string(IdArmy(id)) : std::string(",null");
      line += ']';
      ++mContactRows;
      if (known) {
        ++mKnownContactRows;
      }
      if (iconKnown) {
        ++mIconContactRows;
      }
    }
    line += ']';

    mTeam->AppendSample(packet.mCurBeat, line);
    WriteCommands(packet.mCurBeat, line);
    line += "}\n";
    std::fputs(line.c_str(), mFile);
    ++mSamples;
  }

  void CBotObservation::Finish()
  {
    // The observer stays installed: the sim's thread may still be decoding, and the observer and its context are set
    // one after the other. The destructor takes it out, after the driver (declared later) has stopped that thread.
    if (mFile == nullptr) {
      return;
    }
    std::string line = "{\"end\":true";
    WriteCommands(INT32_MAX, line);
    line += "}\n";
    std::fputs(line.c_str(), mFile);
    std::fclose(mFile);
    mFile = nullptr;
  }

  std::string CBotObservation::Summary() const
  {
    return "bot-obs: army " + std::to_string(mArmy) + ", " + std::to_string(mSamples) + " samples, " +
      std::to_string(mOwnRows) + " own-unit rows, " + std::to_string(mContactRows) + " contact rows (" +
      std::to_string(mKnownContactRows) + " with blueprint, " + std::to_string(mIconContactRows) + " with icon), " +
      std::to_string(mRecorder->Recorded()) + " commands recorded, " + std::to_string(mCommandsWritten) + " written, " +
      std::to_string(mDecodeErrors.load()) + " decode errors, " + mTeam->Summary();
  }
} // namespace scfa::headless
