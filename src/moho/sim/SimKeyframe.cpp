// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/sim/SimKeyframe.h"

#include <algorithm>
#include <atomic>
#include <cstring>
#include <cctype>
#include <memory>
#include <new>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "scfa/core/streams/BinaryReader.h"
#include "scfa/core/streams/MemBufferStream.h"
#include "scfa/core/utils/Logging.h"
#include "lua/LuaGcSweepAfter.h"
#include "lua/LuaObject.h"
#include "lua/LuaTableIterator.h"
#include "moho/entity/EntityDb.h"
#include "moho/lua/CScrLuaObjectFactory.h"
#include "moho/sim/Sim.h"
#include "moho/unit/core/Unit.h"
#include "moho/sim/SimArchiveMode.h"
#include "moho/sim/SimBlockLane.h"

namespace moho
{
  namespace
  {
    std::vector<SSimFlatten> sFlattenLog;
#if SCFA_ARCH_64BIT // order/threads-and-memory#memory-that-comes-back
    std::vector<SimBlockLane::HeldNumber> sRestoredHeld;
#endif
    std::unique_ptr<SSimKeyframeHeader> sRestore;

    struct SFormationPointer
    {
      void** slot;
      std::uint64_t saved;
    };

    std::unordered_map<std::uint64_t, void*> sRestoredBlocks;
    std::vector<SFormationPointer> sRestoredFormationPointers;

    /**
     * An ACU upgrading when the keyframe was saved: the 'started' notify message its OnWorkBegin sent
     * before then (lua/sim/units/ACUUnit.lua, Unit:SendNotifyMessage), in that message's fields.
     */
    struct SRestoredEnhancement
    {
      std::string id;
      std::int32_t army = 0;
      std::string source;
      std::string category;
    };

    struct SRestoredUiData
    {
      std::int32_t x0 = 0;
      std::int32_t z0 = 0;
      std::int32_t x1 = 0;
      std::int32_t z1 = 0;
      scfa::MemBufferStream unitData{256u};
      scfa::MemBufferStream enhancements{256u};
      bool hasTables = false;
      std::vector<SRestoredEnhancement> enhancing;
    };

    std::atomic<SRestoredUiData*> sRestoredUiData{nullptr};

    /**
     * The ACUs upgrading in the restored sim. The UI's watcher of an upgrade (lua/ui/notify/notify.lua) starts on the
     * 'started' message, which the sim sent at the upgrade's start.
     */
    void CaptureEnhancing(
      Sim& sim,
      std::vector<SRestoredEnhancement>& enhancing
    )
    {
      for (const auto& [entityId, entity] : sim.mEntityDB->mAllUnits) {
        Unit* const unit = entity->IsUnit();
        if (unit == nullptr || !unit->IsUnitState(UNITSTATE_Enhancing) || !unit->IsInCategory("COMMAND")) {
          continue;
        }
        const LuaPlus::LuaObject& self = unit->mLuaObj;
        if (!self.IsTable()) {
          continue;
        }
        // Unit:OnWorkBegin sets WorkItem to the enhancement's blueprint (lua/sim/Unit.lua); its name is that
        // blueprint's key in the unit blueprint's Enhancements.
        const LuaPlus::LuaObject workItem = self["WorkItem"];
        const LuaPlus::LuaObject blueprint = self["Blueprint"];
        if (!workItem.IsTable() || !blueprint.IsTable()) {
          continue;
        }
        const LuaPlus::LuaObject enhancements = blueprint["Enhancements"];
        const LuaPlus::LuaObject faction = blueprint["FactionCategory"];
        if (!enhancements.IsTable() || !faction.IsString()) {
          continue;
        }
        for (LuaPlus::LuaTableIterator it(enhancements, 1); !it.m_isDone; it.Next()) {
          const LuaPlus::LuaObject key(it.GetKey());
          if (key.IsString() && LuaPlus::LuaObject(it.GetValue()) == workItem) {
            SRestoredEnhancement entry;
            entry.id = std::to_string(entityId);
            entry.army = unit->GetArmyIndex();
            entry.source = key.GetString();
            entry.category = faction.GetString();
            std::transform(
              entry.category.begin(), entry.category.end(), entry.category.begin(), [](const unsigned char c) {
              return static_cast<char>(std::tolower(c));
            }
            );
            enhancing.push_back(std::move(entry));
            break;
          }
        }
      }
    }

    void CaptureRestoredUiData(
      Sim& sim
    )
    {
      auto data = std::make_unique<SRestoredUiData>();
      const scfa::Rect2i& playable = sim.mMapData->mPlayableRect;
      data->x0 = playable.x0;
      data->z0 = playable.z0;
      data->x1 = playable.x1;
      data->z1 = playable.z1;

      // lua/simInit.lua loads lua/SimSync.lua with `doscript`, so these are globals of the sim's state.
      LuaPlus::LuaObject unitData = sim.mLuaState->GetGlobal("UnitData");
      LuaPlus::LuaObject enhancements = sim.mLuaState->GetGlobal("SimUnitEnhancements");
      if (unitData.IsTable() && enhancements.IsTable()) {
        (void)unitData.ToByteStream(data->unitData);
        (void)enhancements.ToByteStream(data->enhancements);
        data->hasTables = true;
      }
      CaptureEnhancing(sim, data->enhancing);
      delete sRestoredUiData.exchange(data.release());
    }

#if !SCFA_ARCH_64BIT // order/threads-and-memory#memory-that-comes-back
    constexpr std::size_t kUnheldBlockBytes = 2048u;
#endif
  } // namespace

  void SIM_ResetFlattenLog()
  {
    sFlattenLog.clear();
  }

  void SIM_NoteFlatten(
    const SSimFlatten& flatten
  )
  {
    sFlattenLog.push_back(flatten);
  }

  void SIM_CaptureKeyframeHeader(
    const Sim& sim,
    SSimKeyframeHeader& header
  )
  {
    header.beat = sim.mCurBeat;
    header.tick = sim.mCurTick;
    header.pausedBy = sim.mPausedByCommandSource;
    header.commandSource = sim.mCurCommandSource;
    header.singleStep = sim.mSingleStep;
    header.gameEnded = sim.mGameEnded;
    header.gameOver = sim.mGameOver;
    header.context = sim.mContext;
    std::copy(std::begin(sim.mSimHashes), std::end(sim.mSimHashes), std::begin(header.hashes));

    header.timeouts.clear();
    for (const SSTICommandSource& source : sim.mCommandSources) {
      header.timeouts.push_back(source.mTimeouts);
    }
    header.flattens = sFlattenLog;

    const global_State* const lua = sim.mLuaState->m_state->l_G;
    lua::FinishSweepAfter(lua);
    header.luaBlocks = lua->nblocks;
    header.luaThreshold = lua->GCthreshold;

    header.laneNumbers.clear();
    header.heldNumbers.clear();
    header.heldSizes.clear();
#if SCFA_ARCH_64BIT // order/threads-and-memory#memory-that-comes-back
    header.laneNumbers = SimBlockLane::FreeNumbers();
#endif
  }

  void SIM_BeginKeyframeRestore(
    SSimKeyframeHeader header
  )
  {
    gSimBeatOrigin.store(static_cast<std::int32_t>(header.beat) - 1);

    sRestoredBlocks.clear();
    sRestoredFormationPointers.clear();
#if SCFA_ARCH_64BIT // order/threads-and-memory#memory-that-comes-back
    SimBlockLane::SetFreeNumbers(std::move(header.laneNumbers));
    sRestoredHeld.clear();
    if (header.heldSizes.size() == header.heldNumbers.size()) {
      for (std::size_t i = 0; i < header.heldNumbers.size(); ++i) {
        SimBlockLane::NoteUsed(header.heldNumbers[i]);
        sRestoredHeld.push_back(
          SimBlockLane::HeldNumber{nullptr, static_cast<std::size_t>(header.heldSizes[i]), header.heldNumbers[i]}
        );
      }
    }
#endif
    header.laneNumbers.clear();
    header.heldNumbers.clear();
    header.heldSizes.clear();

    gSimArchiveHasLaneState.store(header.hasLaneState);
    sRestore = std::make_unique<SSimKeyframeHeader>(std::move(header));
    gSimExactArchive.store(true);
    gSimKeyframeRestoring.store(true);
  }

  void SIM_NoteKeyframeBlock(
    const std::uint64_t saved,
    void* const block
  )
  {
    sRestoredBlocks[saved] = block;
  }

  void SIM_NoteKeyframeFormationPointer(
    void** const slot,
    const std::uint64_t saved
  )
  {
    sRestoredFormationPointers.push_back(SFormationPointer{slot, saved});
  }

  void SIM_ResolveKeyframeFormationPointers()
  {
    for (const SFormationPointer& pointer : sRestoredFormationPointers) {
      if (pointer.saved == 0u) {
        *pointer.slot = nullptr;
        continue;
      }
#if SCFA_ARCH_64BIT // order/threads-and-memory#memory-that-comes-back
      // Null when the formation was gone in the saved game: the unit remembers only its number (SInfoCache).
      const auto found = sRestoredBlocks.find(pointer.saved);
      *pointer.slot = found != sRestoredBlocks.end() ? found->second : nullptr;
#else
      void*& block = sRestoredBlocks[pointer.saved];
      if (block == nullptr) {
        // The block went back to the general allocator in the saved game. `Unit::GetFormationVector`
        // reads through this pointer too, so it gets a whole block, with nothing in it.
        block = ::operator new(kUnheldBlockBytes);
        std::memset(block, 0, kUnheldBlockBytes);
      }
      *pointer.slot = block;
#endif
    }
    sRestoredFormationPointers.clear();
    sRestoredBlocks.clear();
#if SCFA_ARCH_64BIT // order/threads-and-memory#memory-that-comes-back
    SimBlockLane::AdoptHeldNumbers(std::move(sRestoredHeld));
    sRestoredHeld.clear();
#endif
  }

  const SSimKeyframeHeader* SIM_KeyframeRestore() noexcept
  {
    return sRestore.get();
  }

  void SIM_FinishKeyframeRestore(
    Sim& sim
  )
  {
    gSimExactArchive.store(false);
    gSimKeyframeRestoring.store(false);

    CaptureRestoredUiData(sim);

    const SSimKeyframeHeader& header = *sRestore;
    sim.mCurBeat = header.beat;
    sim.mPausedByCommandSource = header.pausedBy;
    sim.mCurCommandSource = header.commandSource;
    sim.mSingleStep = header.singleStep;
    sim.mGameEnded = header.gameEnded;
    sim.mGameOver = header.gameOver;
    sim.mContext = header.context;
    std::copy(std::begin(header.hashes), std::end(header.hashes), std::begin(sim.mSimHashes));

    const std::size_t sources = std::min(header.timeouts.size(), static_cast<std::size_t>(sim.mCommandSources.size()));
    for (std::size_t index = 0; index < sources; ++index) {
      sim.mCommandSources[index].mTimeouts = header.timeouts[index];
    }

    global_State* const heap = sim.mLuaState->m_state->l_G;
    heap->nblocks = static_cast<lu_mem>(header.luaBlocks);
    heap->GCthreshold = static_cast<lu_mem>(header.luaThreshold);
    (void)lua::MarkLoadedHeap(sim.mLuaState); // lua_GcMarkAtLoad

    sFlattenLog = header.flattens;
    sRestore.reset();
  }

  void SIM_DropKeyframeRestore()
  {
    if (sRestore == nullptr) {
      return;
    }
    scfa::Logf("A game left before it was restored from beat %u; the next one starts as its own", sRestore->beat);
    gSimExactArchive.store(false);
    gSimKeyframeRestoring.store(false);
    sRestoredBlocks.clear();
    sRestoredFormationPointers.clear();
#if SCFA_ARCH_64BIT // order/threads-and-memory#memory-that-comes-back
    sRestoredHeld.clear();
#endif
    sRestore.reset();
  }

  void SIM_AddRestoredUiData(
    LuaPlus::LuaObject& sync,
    LuaPlus::LuaState* const state,
    const bool replay
  )
  {
    std::unique_ptr<SRestoredUiData> data(sRestoredUiData.exchange(nullptr));
    if (!data) {
      return;
    }

    LuaPlus::LuaObject area;
    area.AssignNewTable(state, 4, 0);
    area.SetInteger(1, data->x0);
    area.SetInteger(2, data->z0);
    area.SetInteger(3, data->x1);
    area.SetInteger(4, data->z1);
    sync.SetObject("NewPlayableArea", area);

    // After this beat's own messages: lua/UserSync.lua hands each to /lua/ui/notify/notify.lua. Only for a replay:
    // in a game (a rejoin), notify.lua would tell the allies in chat again that the upgrade started.
    if (replay && !data->enhancing.empty()) {
      LuaPlus::LuaObject messages = sync["EnhanceMessage"];
      if (!messages.IsTable()) {
        messages.AssignNewTable(state, static_cast<std::int32_t>(data->enhancing.size()), 0);
        sync.SetObject("EnhanceMessage", messages);
      }
      const std::int32_t own = messages.GetN();
      // A message of this beat for the same ACU is newer than the restored state: an upgrade that completed or
      // was cancelled in it, or one that started (sent already). notify.lua must not see a 'started' after it.
      const auto hasOwnMessage = [&messages, own](const std::string& id) {
        for (std::int32_t i = 1; i <= own; ++i) {
          const LuaPlus::LuaObject message = messages[i];
          if (!message.IsTable()) {
            continue;
          }
          const LuaPlus::LuaObject messageId = message["id"];
          if (
            (messageId.IsString() && id == messageId.GetString()) ||
            (messageId.IsNumber() && id == std::to_string(static_cast<long long>(messageId.GetNumber())))
          ) {
            return true;
          }
        }
        return false;
      };
      std::int32_t index = own;
      for (const SRestoredEnhancement& entry : data->enhancing) {
        if (hasOwnMessage(entry.id)) {
          continue;
        }
        LuaPlus::LuaObject message;
        message.AssignNewTable(state, 0, 5);
        message.SetString("source", entry.source.c_str());
        message.SetString("trigger", "started");
        message.SetString("category", entry.category.c_str());
        message.SetString("id", entry.id.c_str());
        message.SetInteger("army", entry.army);
        messages.SetObject(++index, message);
      }
    }

    if (!data->hasTables) {
      scfa::Warnf("Keyframe restore: the sim's UnitData and SimUnitEnhancements tables were not found for the UI");
      return;
    }

    scfa::BinaryReader enhancementsReader(&data->enhancements);
    LuaPlus::LuaObject enhancements;
    enhancements.SCR_FromLocalByteStream(enhancements, state, &enhancementsReader);
    sync.SetObject("UserUnitEnhancements", enhancements);

    scfa::BinaryReader unitDataReader(&data->unitData);
    LuaPlus::LuaObject unitData;
    unitData.SCR_FromLocalByteStream(unitData, state, &unitDataReader);
    state->GetGlobals().SetObject("__RestoredUnitData", unitData);
    (void)SCR_LuaDoString(
      "local focus = GetFocusArmy() "
      "Sync.UnitData = Sync.UnitData or {} "
      "for id, entry in __RestoredUnitData do "
      "if entry.OwnerArmy == focus or focus == -1 then Sync.UnitData[id] = entry.Data end "
      "end "
      "__RestoredUnitData = nil",
      state
    );
  }
} // namespace moho
