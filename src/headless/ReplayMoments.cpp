// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "headless/ReplayMoments.h"

#include <algorithm>
#include <cctype>
#include <string_view>

#include "headless/SessionLoad.h"
#include "lua/LuaObject.h"
#include "lua/LuaTableIterator.h"
#include "moho/entity/EntityId.h"
#include "moho/entity/REntityBlueprint.h"
#include "moho/sim/SimDriver.h"
#include "moho/unit/core/Unit.h"
#include "platform/OpenFile.h"
#include "scfa/core/streams/Stream.h"

namespace scfa::headless
{
  namespace
  {
    constexpr std::int32_t kProgressEveryTicks = 50;

    [[nodiscard]] bool HasCategory(
      const moho::REntityBlueprint& blueprint,
      const std::string_view name
    )
    {
      return std::any_of(blueprint.mCategories.begin(), blueprint.mCategories.end(), [name](const fa::string& c) {
        return std::string_view(c.c_str()) == name;
      });
    }

    /**
     * The unit's id as the UI's `__blueprints` names it: `uel0401` for `/units/UEL0401/UEL0401_unit.bp`.
     */
    [[nodiscard]] std::string ShortBlueprintId(
      const moho::REntityBlueprint& blueprint
    )
    {
      std::string id = blueprint.mBlueprintId.c_str();
      if (const std::size_t slash = id.find_last_of("/\\"); slash != std::string::npos) {
        id = id.substr(slash + 1);
      }
      if (const std::size_t suffix = id.find("_unit.bp"); suffix != std::string::npos) {
        id.resize(suffix);
      }
      std::transform(id.begin(), id.end(), id.begin(), [](const unsigned char c) {
        return static_cast<char>(std::tolower(c));
      });
      return id.empty() ? "-" : id;
    }

    [[nodiscard]] double Field(
      const LuaPlus::LuaObject& table,
      const char* const name
    )
    {
      if (!table.IsTable()) {
        return 0.0;
      }
      const LuaPlus::LuaObject value = table[name];
      return value.IsNumber() ? value.GetNumber() : 0.0;
    }

    [[nodiscard]] LuaPlus::LuaObject Sub(
      const LuaPlus::LuaObject& table,
      const char* const name
    )
    {
      return table.IsTable() ? table[name] : LuaPlus::LuaObject{};
    }
  } // namespace

  CReplayMoments::~CReplayMoments()
  {
    if (mFile != nullptr) {
      std::fclose(mFile);
    }
  }

  bool CReplayMoments::Open(
    const std::filesystem::path& path
  )
  {
    mFile = platform::OpenSharedFile(path, "wb"); // the viewer reads it meanwhile
    if (mFile == nullptr) {
      return false;
    }
    std::fputs("# scfa replay moments 1\n", mFile);
    std::fflush(mFile);
    return true;
  }

  void CReplayMoments::OnPacket(
    moho::SSyncData& packet,
    LuaPlus::LuaState* const state
  )
  {
    if (mFile == nullptr) {
      return;
    }
    const std::int32_t tick = packet.mCurTick;
    mLastTick = std::max(mLastTick, tick);
    TrackNewUnits(packet);
    if (!mTracked.empty()) {
      for (const moho::SEntityVariableUpdateEntry& update : packet.mEntityUpdates) {
        Seen(update.mEntityId, update.mVariableData.mIsBeingBuilt != 0u, update.mVariableData.mIsDead != 0u, tick);
      }
#if SCFA_ARCH_64BIT
      for (const moho::SEntityHotUpdateEntry& update : packet.mEntityHotUpdates) {
        Seen(update.mEntityId, update.mData.mIsBeingBuilt != 0u, update.mData.mIsDead != 0u, tick);
      }
#endif
      for (const moho::EntId id : packet.mDeleteIds) {
        mTracked.erase(static_cast<std::uint32_t>(id));
      }
    }
    ReadSync(packet, state, tick);
    if (tick >= mLastProgress + kProgressEveryTicks) {
      mLastProgress = tick;
      std::fprintf(mFile, "P %d\n", tick);
      mWrote = true;
    }
    if (mWrote) {
      std::fflush(mFile);
      mWrote = false;
    }
  }

  void CReplayMoments::Finish()
  {
    if (mFile != nullptr) {
      std::fprintf(mFile, "E %d\n", mLastTick);
      std::fflush(mFile);
    }
  }

  void CReplayMoments::TrackNewUnits(
    const moho::SSyncData& packet
  )
  {
    for (const moho::SCreateUnitParams& created : packet.mNewUnits) {
      if (
        created.mBlueprint == nullptr || moho::ClassifyEntityIdFamily(created.mEntityId) != moho::EEntityIdFamily::Unit
      ) {
        continue;
      }
      const moho::REntityBlueprint& blueprint = *created.mBlueprint;
      const int army = static_cast<int>(moho::ExtractEntityIdSourceIndex(created.mEntityId)) + 1;
      STracked tracked;
      tracked.army = army;
      // a Novax's satellite is a unit of its own, and a Quantum Gateway is a factory, of no tech level a player reaches
      if (HasCategory(blueprint, "EXPERIMENTAL") && !HasCategory(blueprint, "SATELLITE")) {
        tracked.kind = HasCategory(blueprint, "STRUCTURE") ? EKind::GameEnder : EKind::Experimental;
      } else if (
        HasCategory(blueprint, "FACTORY") && HasCategory(blueprint, "STRUCTURE") && !HasCategory(blueprint, "GATE")
      ) {
        const int level = HasCategory(blueprint, "TECH3") ? 3 : HasCategory(blueprint, "TECH2") ? 2 : 0;
        if (level == 0 || mTechReached.contains({army, level})) {
          continue;
        }
        tracked.kind = level == 3 ? EKind::Tech3 : EKind::Tech2;
      } else {
        continue;
      }
      tracked.blueprint = ShortBlueprintId(blueprint);
      mTracked[created.mEntityId] = std::move(tracked);
    }
  }

  void CReplayMoments::Seen(
    const std::uint32_t entityId,
    const bool beingBuilt,
    const bool dead,
    const std::int32_t tick
  )
  {
    const auto found = mTracked.find(entityId);
    if (found == mTracked.end()) {
      return;
    }
    if (beingBuilt) {
      found->second.building = true;
      return;
    }
    // made whole (an army's units given to an ally, a capture, a script's or the map's units) or gone: no moment
    if (dead || !found->second.building) {
      mTracked.erase(found);
      return;
    }
    const STracked tracked = std::move(found->second);
    mTracked.erase(found);
    const char* kind = "x";
    switch (tracked.kind) {
    case EKind::Tech2:
    case EKind::Tech3: {
      const int level = tracked.kind == EKind::Tech3 ? 3 : 2;
      if (!mTechReached.insert({tracked.army, level}).second) {
        return;
      }
      kind = level == 3 ? "t3" : "t2";
      break;
    }
    case EKind::GameEnder:
      kind = "g";
      break;
    case EKind::Experimental:
      break;
    }
    std::fprintf(mFile, "U %d %d %s %s\n", tick, tracked.army, kind, tracked.blueprint.c_str());
    mWrote = true;
  }

  void CReplayMoments::ReadSync(
    moho::SSyncData& packet,
    LuaPlus::LuaState* const state,
    const std::int32_t tick
  )
  {
    LuaPlus::LuaObject sync;
    const bool decoded = ReadSyncNaming(packet, state, {"Score", "NukeLaunchData"}, sync);
    // a decoding, also one that failed, read the stream on, and the beat's other readers start from its start
    if (packet.mStream != nullptr) {
      (void)packet.mStream->VirtSeek(scfa::Stream::ModeReceive, scfa::Stream::OriginBegin, 0);
    }
    if (!decoded || !sync.IsTable()) {
      return;
    }
    const LuaPlus::LuaObject score = sync["Score"];
    if (score.IsTable()) {
      for (LuaPlus::LuaTableIterator it(score, 1); !it.m_isDone; it.Next()) {
        const LuaPlus::LuaObject& army = it.GetValue();
        if (!it.GetKey().IsNumber() || !army.IsTable() || !Sub(army, "general").IsTable()) {
          continue;
        }
        const LuaPlus::LuaObject general = Sub(army, "general");
        const LuaPlus::LuaObject units = Sub(army, "units");
        const LuaPlus::LuaObject cdr = Sub(units, "cdr");
        const LuaPlus::LuaObject experimental = Sub(units, "experimental");
        std::fprintf(
          mFile,
          "S %d %d %.0f %.0f %.0f %.0f %.0f %.0f\n",
          tick,
          static_cast<int>(it.GetKey().GetNumber()),
          Field(cdr, "lost"),
          Field(cdr, "kills"),
          Field(experimental, "built"),
          Field(experimental, "lost"),
          Field(Sub(general, "built"), "mass"),
          Field(Sub(general, "lost"), "mass")
        );
        mWrote = true;
      }
    }
    const LuaPlus::LuaObject nukes = sync["NukeLaunchData"];
    if (nukes.IsTable()) {
      for (LuaPlus::LuaTableIterator it(nukes, 1); !it.m_isDone; it.Next()) {
        const LuaPlus::LuaObject& launch = it.GetValue();
        if (!launch.IsTable() || !launch["army"].IsNumber()) {
          continue;
        }
        const LuaPlus::LuaObject location = launch["location"];
        const int army = static_cast<int>(launch["army"].GetNumber()) + 1;
        if (location.IsTable() && location[1].IsNumber() && location[3].IsNumber()) {
          std::fprintf(mFile, "N %d %d %.0f %.0f\n", tick, army, location[1].GetNumber(), location[3].GetNumber());
        } else {
          std::fprintf(mFile, "N %d %d - -\n", tick, army);
        }
        mWrote = true;
      }
    }
  }
} // namespace scfa::headless
