// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "remote/ViewLanes.h"

#include <algorithm>
#include <chrono>
#include <string>
#include <utility>

#include "scfa/core/utils/Logging.h"
#include "moho/entity/Entity.h"
#include "moho/entity/EntityDb.h"
#include "moho/entity/EntityId.h"
#include "moho/entity/REntityBlueprint.h"
#include "moho/sim/CArmyImpl.h"
#include "moho/sim/CIntelGrid.h"
#include "moho/sim/Sim.h"
#include "moho/sim/SimWorkerPool.h"
#include "remote/ArmyRecords.h"
#include "remote/VisibilityOracle.h"

namespace scfa::remote
{
  wire::SFrameCodec MakeViewCodec(
    const float mapSizeX,
    const float mapSizeZ
  )
  {
    wire::SFrameCodec codec{};
    codec.position = wire::SPositionQuantizer::ForMap(mapSizeX, mapSizeZ);
    codec.maxEntities = 1u << 20;
    return codec;
  }

  CViewLanes::CViewLanes(
    const wire::SContentTables& tables,
    const float mapSizeX,
    const float mapSizeZ
  )
    : CViewFrames(tables, MakeViewCodec(mapSizeX, mapSizeZ))
    , mTables(tables)
  {
    // Plan WP6.9: read once, with the game's views, so the views' work never sees the audit come or go.
    if (ViewAuditSwitchOn()) {
      mAudit = std::make_unique<CViewAudit>();
      scfa::Logf("view audit: on (srv_ViewAudit)");
    }
  }

  void CViewLanes::OnBeatStarting()
  {
    CViewFrames::OnBeatStarting(); // the last beat's views are done
    AuditHeldIds();
  }

  void CViewLanes::AuditHeldIds()
  {
    if (mAudit) {
      mAudit->CheckHeldIds([this](const std::size_t view, const std::uint32_t simId) {
        return view < ViewCount() && ViewHoldsEntity(view, simId);
      });
    }
  }

  std::string CViewLanes::FinishViewAudit()
  {
    if (!mAudit) {
      return {};
    }
    AuditHeldIds();
    std::string summary = mAudit->Summary();
    scfa::Logf("%s", summary.c_str());
    return summary;
  }

  void CViewLanes::AuditLua(
    moho::Sim& sim
  )
  {
    const auto beat = static_cast<std::uint32_t>(sim.mCurBeat);
    mAudit->NoteUnroutedWrites(beat, mRouter->UnknownKeyWrites(), mRouter->UnknownKeys());
    for (std::size_t view = 0; view < mRouter->ViewCount() && view < static_cast<std::size_t>(ArmyCount()); ++view) {
      if (!HasView(static_cast<std::int32_t>(view))) {
        continue; // no client gets it
      }
      const std::int32_t army = mRouter->ViewArmy(view);
      const CViewIdMap* const ids =
        IdMapsOn() && view < ViewCount() ? &IdMap(static_cast<std::int32_t>(view)) : nullptr;
      const auto find = [&sim](const std::uint32_t id) -> const moho::Entity* {
        return sim.mEntityDB != nullptr ? sim.mEntityDB->FindEntityById(id) : nullptr;
      };
      SViewAuditLuaFacts facts;
      facts.entity = [&find, ids](const std::uint32_t id) {
        SAuditEntity out;
        const moho::Entity* const entity = find(id);
        out.exists = entity != nullptr;
        // A dead unit's id still says whose it was.
        out.owner = entity != nullptr                                       ? entity->GetArmyIndex()
          : moho::ClassifyEntityIdFamily(id) == moho::EEntityIdFamily::Unit ? moho::ExtractEntityIdSourceIndex(id)
                                                                            : -1;
        out.renumbered = entity != nullptr && ids != nullptr && ids->MapsEntity(id);
        return out;
      };
      facts.allied = [this, &sim, view](const std::int32_t other) {
        return mRouter->Allied(sim, view, other);
      };
      facts.labelSeen = [&sim, &find, army](const std::uint32_t id) {
        // The map's first labels go to everyone; a label's end may name an id the sim has since given another prop.
        const moho::Entity* const entity = find(id);
        if (sim.mCurBeat <= 1u || entity == nullptr) {
          return true;
        }
        const moho::math::Vector3f position = entity->GetCurrentPosition();
        return ViewCanSeePoint(sim, army, position, false) || ViewCanSeePoint(sim, army, position, true);
      };
      facts.wroteUnderFocus = [this, view](const std::string_view key) {
        return mRouter->WroteUnderFocus(view, std::string(key).c_str());
      };
      mAudit->CheckLuaPayload(beat, view, army, mRouter->Payload(view), facts);
    }
  }

  CViewLanes::~CViewLanes()
  {
    StopCommandWaits(); // before the views' jobs are waited for (CViewFrames)
  }

  void CViewLanes::UninstallRouting()
  {
    moho::Sim::SetSyncRouting(nullptr);
  }

  void CViewLanes::StopCommandWaits()
  {
    {
      const std::scoped_lock lock(mCommandLock);
      mCommandWaitsStopped = true;
    }
    mCommandReady.notify_all();
  }

  void CViewLanes::OnCommandsPublished(
    moho::Sim& sim,
    const moho::SSyncData& packet
  )
  {
    if (!mCommandBook) {
      return;
    }
    const auto beat = static_cast<std::uint32_t>(sim.mCurBeat);
    if (PipelineOn() && beat != ViewBeat()) {
      // No views this beat: the last beat's may still read the book (their records came long since).
      (void)FinishViews();
    }
    // On the sim thread; this beat's views, if any, wait for `mCommandBeat` before they read the book.
    mCommandBook->TakeBeat(packet, [&sim](const std::uint32_t unit) -> std::uint8_t {
      const moho::Entity* const entity = sim.mEntityDB != nullptr ? sim.mEntityDB->FindEntityById(unit) : nullptr;
      if (entity == nullptr || entity->ArmyRef == nullptr) {
        return CCommandBook::kNoArmy;
      }
      const std::int32_t army = entity->ArmyRef->mConstDat.mArmyIndex;
      return army >= 0 && army < CCommandBook::kNoArmy ? static_cast<std::uint8_t>(army) : CCommandBook::kNoArmy;
    }, [this](const moho::REntityBlueprint* const blueprint) {
      return CommandBlueprint(blueprint);
    });
    {
      const std::scoped_lock lock(mCommandLock);
      mCommandBeat = beat;
      mCommandBeatSet = true;
    }
    mCommandReady.notify_all();
    if (std::exchange(mSendAfterCommands, false)) {
      SendAll(); // without a pipeline the views' lanes waited for this
    }
  }

  std::uint32_t CViewLanes::CommandBlueprint(
    const moho::REntityBlueprint* const blueprint
  ) const
  {
    if (blueprint == nullptr) {
      return 0u;
    }
    const std::uint32_t ordinal = mTables.blueprints.Ordinal(blueprint->mBlueprintId.c_str());
    return ordinal == wire::COrdinalTable::kNone ? 0u : ordinal + 1u;
  }

  void CViewLanes::WriteCommandLane(
    const std::size_t army,
    SClient& client,
    const bool fresh
  )
  {
    client.commandLane.Clear();
    client.commandBytes.clear();
    bool ready = false;
    {
      // With a pipeline this is the view's job, which may run before the sim has published the beat's records (they
      // come after the walk the views were built from); that is a short wait on a beat's last steps.
      std::unique_lock lock(mCommandLock);
      const auto have = [this] {
        return mCommandBeatSet && mCommandBeat == ViewBeat();
      };
      (void)mCommandReady.wait_for(lock, std::chrono::seconds(30), [&] {
        return have() || mCommandWaitsStopped;
      });
      ready = have();
    }
    if (!ready) {
      // The beat's records never came (the sim stopped): its client gets them whole once they do.
      mCommandTimeouts.fetch_add(mCommandWaitsStopped ? 0u : 1u, std::memory_order_relaxed);
      client.commandsWhole = true;
      return;
    }
    if (!client.commandRoute) {
      client.commandRoute = std::make_unique<CCommandViewRoute>();
    }
    const auto view = static_cast<std::int32_t>(army);
    const bool everything = army < 32u && ((mCommandWatching >> army) & 1u) != 0u;
    const CViewIdMap::OwnCommandTest isOwn = OwnCommandsOf(army);
    const bool idMaps = IdMapsOn() && army < ViewCount();
    CViewIdMap* const ids = idMaps ? &IdMapForWork(view) : nullptr;
    CCommandViewRoute::STranslate translate;
    translate.isOwn = isOwn;
    translate.command = [ids, &isOwn](const std::uint32_t simId) {
      return ids != nullptr ? ids->CommandId(simId, isOwn) : simId;
    };
    translate.entity = [this, ids, army](const std::uint32_t simId) -> std::uint32_t {
      // A renumbered entity (a blip, another army's projectile): the id the view's id map gave the client, live or
      // retired within the grace, whether or not the client holds its record now; else none. No new id is handed out.
      // A kept id: the entity when the client holds its record (now, or lately), else none, as its frames name an
      // entity they hold no record of (plan WP5.12).
      if (ids != nullptr && ids->MapsEntity(simId)) {
        std::uint32_t viewId = 0;
        return ids->EntityToHeldView(simId, viewId) ? viewId : wire::kNoCommandEntity;
      }
      if (HeldFramesOn() && !ViewHoldsEntity(army, simId)) {
        return wire::kNoCommandEntity;
      }
      return simId;
    };
    client.commandRoute->Write(
      *mCommandBook,
      view,
      everything,
      fresh || std::exchange(client.commandsWhole, false),
      translate,
      client.commandLane,
      idMaps && HeldFramesOn() ? RecognisedContacts(army) : std::span<const std::uint32_t>()
    );
    wire::EncodeCommandLane(client.commandLane, client.commandBytes);
    client.bytes += static_cast<std::uint32_t>(client.commandBytes.size());
  }

  void CViewLanes::SendAll()
  {
    const auto armyCount = static_cast<std::size_t>(ArmyCount());
    if (Parallel() && armyCount > 1u) {
      moho::CSimWorkerPool::Get().ParallelFor(armyCount, 1u, [this](const std::size_t begin, const std::size_t end) {
        for (std::size_t army = begin; army < end; ++army) {
          Send(army);
        }
      });
    } else {
      for (std::size_t army = 0; army < armyCount; ++army) {
        Send(army);
      }
    }
  }

  void CViewLanes::OnViewFrames(
    moho::Sim& sim
  )
  {
    const auto armyCount = static_cast<std::size_t>(ArmyCount());
    if (mClients.size() < ViewSlots()) {
      mClients.resize(ViewSlots());
      for (const std::size_t army : std::exchange(mFreshBeforeViews, {})) {
        if (army < mClients.size()) {
          mClients[army].fresh = true;
        }
      }
    }
    if (wire::CSessionTableWriters* const session = SessionTables(); session != nullptr) {
      mBeatEdits.Clear();
      (void)session->WriteEdits(mBeatEdits);
    }
    if (mLuaRouting && mRouter == nullptr) {
      mRouter = std::make_unique<CSyncRouter>(armyCount);
      mRouter->SetIdTranslator([this](const std::size_t view, const std::uint32_t simId) {
        return ViewEntityId(view, simId);
      });
      mRouter->SetDumpPrefix(mLuaRoutingDump);
      if (mAudit) {
        mRouter->SetPayloadAudit([this](moho::Sim& routed) {
          AuditLua(routed);
        });
      }
      OnLuaRouterMade(*mRouter);
      moho::Sim::SetSyncRouting(mRouter.get());
    }
    if (mRouter != nullptr) {
      OnLuaRouterBeat(sim, *mRouter);
    }
    // The grids were encoded with the frames (`PrepareSideJobs`).
    MarkPhase(EViewPhase::Grids);

    // Lua lane. `Sim::Sync` writes the `Sync` table after its entity walk, so these are the last
    // beat's, and it writes them again once this returns: a real server sends them when the beat's
    // sync is over.
    if (mRouter != nullptr && !mLuaSeparately) {
      for (std::size_t army = 0; army < armyCount && army < mRouter->ViewCount(); ++army) {
        SClient& client = mClients[army];
        client.lua.Clear();
        if (
          HasView(static_cast<std::int32_t>(army)) &&
          !wire::EncodeLuaSyncLane(mRouter->Payload(army), mRouter->Prints(army), client.lua)
        ) {
          ++client.failures;
        }
      }
    }
    MarkPhase(EViewPhase::Lua);

    // Plan WP5.14: who watches everything, as this beat's views have it, for their command records (read by their
    // work, which this beat's next call waits for).
    mCommandWatching = 0u;
    for (std::size_t army = 0; army < armyCount && army < 32u; ++army) {
      mCommandWatching |= WatchesEverything(army) ? std::uint32_t{1} << army : 0u;
    }
    if (!PipelineOn()) {
      if (mCommandBook) {
        mSendAfterCommands = true; // the beat's command records come after this walk (`OnCommandsPublished`)
      } else {
        SendAll();
      }
    }
  }

  std::size_t CViewLanes::PrepareSideJobs(
    moho::Sim& sim
  )
  {
    // Every army's grids, encoded once for all the views that receive them, on the workers with the
    // frames: the grids mostly wait on memory (a vision cell is 2 map units), the frames mostly compute.
    const auto armyCount = static_cast<std::size_t>(ArmyCount());
    std::size_t slots = 0;
    for (std::size_t index = 0; index < sim.mArmiesList.size(); ++index) {
      const moho::CArmyImpl* const army = sim.mArmiesList[index];
      if (army == nullptr) {
        continue;
      }
      moho::CIntelGrid* const kinds[2] = {
        army->mConstDat.mVisionReconGrid.get(), army->mConstDat.mWaterReconGrid.get()
      };
      for (std::uint8_t kind = 0; kind < 2u; ++kind) {
        moho::CIntelGrid* const grid = kinds[kind];
        if (grid == nullptr) {
          continue;
        }
        if (mBeatGrids.size() <= slots) {
          mBeatGrids.emplace_back();
        }
        SBeatGrid& beatGrid = mBeatGrids[slots++];
        wire::SGridSlot& slot = beatGrid.slot;
        slot.army = static_cast<std::uint8_t>(index);
        slot.kind = kind;
        slot.gridSize = grid->mGridSize;
        slot.bits.width = grid->mWidth;
        slot.bits.height = grid->mHeight;
        const std::size_t words = wire::GridSeenWords(static_cast<std::size_t>(grid->mWidth) * grid->mHeight);
        beatGrid.fresh = beatGrid.source != grid || beatGrid.seen.size() != words || beatGrid.skipped;
        if (beatGrid.fresh) {
          beatGrid.seen.assign(words, 0u);
        }
        beatGrid.source = grid;
        beatGrid.key = static_cast<std::uint16_t>(index * 2u + kind);
        // The view army's grids and those of every army that counts it as an ally
        // (`UserArmy::CanSeeCell`).
        beatGrid.receivers = 0u;
        for (std::size_t view = 0; view < armyCount && view < 32u; ++view) {
          if (view == index || army->mVarDat.mAllies.Contains(static_cast<unsigned int>(view))) {
            beatGrid.receivers |= std::uint32_t{1} << view;
          }
        }
      }
    }
    mBeatGrids.resize(slots);
    MarkPhase(EViewPhase::GridSetup);
    return slots;
  }

  void CViewLanes::RunSideJob(
    const std::size_t index
  )
  {
    SBeatGrid& beatGrid = mBeatGrids[index];
    moho::CIntelGrid* const grid = beatGrid.source;
    beatGrid.delta.Clear();
    // A grid no view receives (a civilian army's, mostly) isn't read; whoever gets it later gets it whole.
    beatGrid.skipped = beatGrid.receivers == 0u;
    if (beatGrid.skipped) {
      return;
    }
    wire::WriteGridSlotHeader(beatGrid.slot, beatGrid.delta);
    // Only the chunks the sim may have rastered since last beat (a vision cell is 2 map units, so a
    // grid is up to a megabyte); a grid the clients get whole is read whole.
    wire::EncodeGridDeltaInPlace(
      grid->mWidth,
      grid->mHeight,
      grid->mGrid.get(),
      beatGrid.seen.data(),
      beatGrid.delta,
      grid->ChangedChunks(),
      moho::CIntelGrid::kChangeChunkCells,
      beatGrid.fresh
    );
  }

  void CViewLanes::SetCameras(
    const std::size_t army,
    std::vector<SCameraReport> cameras
  )
  {
    const std::scoped_lock lock(mCamerasLock);
    if (army >= mCameras.size()) {
      mCameras.resize(army + 1u);
    }
    mCameras[army] = std::move(cameras);
  }

  void CViewLanes::CheckPoses(
    const std::size_t view,
    SClient& client,
    const wire::BitWriter& lane
  )
  {
    // Plan WP8.2's check. As a client applies the lane: a whole unit's bones replace what it held (none: it drops
    // the unit), a change adds each bone's difference and takes its flags.
    thread_local std::vector<wire::SUnitPose> units;
    wire::BitReader reader(lane.Bytes());
    if (!wire::DecodePoseLane(reader, units)) {
      ++client.failures;
      return;
    }
    for (const wire::SUnitPose& unit : units) {
      if (unit.whole) {
        if (unit.bones.empty()) {
          client.poseCopy.erase(unit.id);
          client.coveredCopy.erase(unit.id);
        } else {
          client.poseCopy[unit.id] = unit.bones;
          // Plan WP8.5: 1 covered now, 2 covered since the whole (the client's value is its own playback's, which
          // this copy doesn't play): those bones' values aren't compared.
          std::vector<std::uint8_t>& covered = client.coveredCopy[unit.id];
          covered.assign(unit.bones.size(), 0u);
          for (const std::uint16_t index : unit.covered) {
            if (index < covered.size()) {
              covered[index] = 1u;
            }
          }
        }
        continue;
      }
      if (!unit.covered.empty()) {
        // Plan WP8.5: the bones whose covered flag flips.
        std::vector<std::uint8_t>& covered = client.coveredCopy[unit.id];
        if (const auto held = client.poseCopy.find(unit.id); held != client.poseCopy.end()) {
          covered.resize(held->second.size(), 0u);
        }
        for (const std::uint16_t index : unit.covered) {
          if (index < covered.size()) {
            covered[index] = covered[index] == 1u ? 2u : 1u;
          } else {
            mPoseCheckOrphanChanges.fetch_add(1u, std::memory_order_relaxed);
          }
        }
      }
      const auto held = client.poseCopy.find(unit.id);
      for (std::size_t i = 0; i < unit.indices.size(); ++i) {
        if (held == client.poseCopy.end() || unit.indices[i] >= held->second.size()) {
          mPoseCheckOrphanChanges.fetch_add(1u, std::memory_order_relaxed);
          continue;
        }
        wire::SPoseBone& bone = held->second[unit.indices[i]];
        const wire::SPoseBone& difference = unit.bones[i];
        for (std::size_t c = 0; c < 3; ++c) {
          bone.position[c] += difference.position[c];
        }
        for (std::size_t c = 0; c < 4; ++c) {
          bone.rotation[c] += difference.rotation[c];
        }
        bone.visible = difference.visible;
        bone.skipInterp = difference.skipInterp;
      }
    }
    // The copy keeps only units the client still holds; every one it isn't owed must equal what the server sent.
    std::uint64_t compared = 0;
    std::uint64_t differ = 0;
    for (auto it = client.poseCopy.begin(); it != client.poseCopy.end();) {
      if (!std::ranges::binary_search(client.poseUnitsNext, it->first, {}, &CPoseTracker::SHeldPose::id)) {
        client.coveredCopy.erase(it->first);
        it = client.poseCopy.erase(it);
      } else {
        ++it;
      }
    }
    std::size_t owedAt = 0;
    for (const CPoseTracker::SHeldPose& entry : client.poseUnitsNext) {
      const std::uint32_t id = entry.id;
      while (owedAt < client.owedPoses.size() && client.owedPoses[owedAt].id < id) {
        ++owedAt;
      }
      if (owedAt < client.owedPoses.size() && client.owedPoses[owedAt].id == id) {
        continue; // owed: the client may be behind until the unit goes whole
      }
      const std::span<const wire::SPoseBone> sent = Poses().SentPose(view, entry);
      if (sent.empty() && !entry.seen) {
        continue; // a mobile unit out of sight: what its client holds of it no longer matters
      }
      const auto held = client.poseCopy.find(id);
      bool same = held == client.poseCopy.end() ? sent.empty() : sent.size() == held->second.size();
      if (same && held != client.poseCopy.end()) {
        // Every bone the client never played since the whole: the server's value. Plan WP8.5: the bones it plays
        // are the server's covered ones (no list: none covered).
        const std::span<const std::uint8_t> serverCovered = Poses().SentCovered(view, entry);
        const auto clientCovered = client.coveredCopy.find(id);
        const auto stateAt = [](const auto& list, const std::size_t i) -> std::uint8_t {
          return i < list.size() ? list[i] : 0u;
        };
        for (std::size_t i = 0; same && i < sent.size(); ++i) {
          const std::uint8_t onClient =
            clientCovered != client.coveredCopy.end() ? stateAt(clientCovered->second, i) : 0u;
          same =
            (onClient == 1u) == (stateAt(serverCovered, i) != 0u) && (onClient != 0u || sent[i] == held->second[i]);
        }
      }
      ++compared;
      differ += same ? 0u : 1u;
    }
    mPoseCheckUnits.fetch_add(compared, std::memory_order_relaxed);
    mPoseCheckDiffers.fetch_add(differ, std::memory_order_relaxed);
  }

  std::string CViewLanes::PoseCheckReport() const
  {
    return std::to_string(mPoseCheckUnits.load()) + " unit-beats compared, " +
      std::to_string(mPoseCheckDiffers.load()) + " differ, " + std::to_string(mPoseCheckOrphanChanges.load()) +
      " changes to a unit the client held no pose of";
  }

  std::size_t CViewLanes::OwedPoses() const
  {
    std::size_t owed = 0;
    for (const SClient& client : mClients) {
      owed += client.owedPoses.size();
    }
    return owed;
  }

  void CViewLanes::SendTables(
    const std::size_t army
  )
  {
    const wire::CClientTables* const tables = ClientTables(army);
    wire::BitWriter record;
    if (tables != nullptr && tables->WriteRecord(mClients[army].tablesHeld, mBeatEdits, record)) {
      OnTablesRecord(army, record);
    }
  }

  void CViewLanes::Send(
    const std::size_t army
  )
  {
    SClient& client = mClients[army];
    client.bytes = static_cast<std::uint32_t>(client.lua.Bytes().size());
    const auto view = static_cast<std::int32_t>(army);
    if (!HasView(view)) {
      client.grids.clear();
      if (army < static_cast<std::size_t>(ArmyCount())) {
        SendTables(army);
      }
      return; // no client, or one that gets its view later
    }
    wire::CClientTables* const tables = ClientTables(army);
    if (army >= static_cast<std::size_t>(ArmyCount())) {
      // A team's view: its frame, once, for its players' messages. Not the observer view's: whoever watches it has
      // tables of their own (`ClientTables`).
      if (IsObserverSlot(army)) {
        return;
      }
      client.teamFrame.Clear();
      if (!EncodeHeldFrame(view, client.teamFrame, tables)) {
        ++client.failures;
      }
      // Any of its players whose frames are few enough together for a check finds the hash made.
      client.teamHash.reset();
      if (ChecksBeat(ViewBeat(), mCheckEvery, HeldCount(view))) {
        client.teamHash = HeldFrameHash(view, tables);
      }
      return;
    }
    bool ok = true;
    const bool fresh = std::exchange(client.fresh, false);
    if (fresh) {
      client.haveArmies = false;
      client.grids.clear();
    }

    // Entity lanes: the view's frame against the one its client holds.
    wire::BitWriter frameWriter;
    if (fresh ? EncodeWholeHeldFrame(view, frameWriter, tables) : EncodeHeldFrame(view, frameWriter, tables)) {
      client.bytes += static_cast<std::uint32_t>(frameWriter.Bytes().size());
    } else {
      ++client.failures;
      ok = false;
    }

    // Army lane: every army's record as the view gets it.
    const moho::SSyncData& packet = Packet(view);
    std::vector<wire::SArmyRecord> records;
    records.reserve(packet.mArmyUpdates.size());
    for (std::size_t index = 0; index < packet.mArmyUpdates.size(); ++index) {
      records.push_back(ArmyToWire(ArmyRecordForView(packet.mArmyUpdates[index], index, view, packet.mCurBeat == 0)));
    }
    wire::BitWriter armyWriter;
    if (wire::EncodeArmyLane(records, client.haveArmies ? &client.armies : nullptr, armyWriter)) {
      client.bytes += static_cast<std::uint32_t>(armyWriter.Bytes().size());
    } else {
      ++client.failures;
      ok = false;
    }
    if (mAudit) {
      mAudit->CheckArmyRecords(ViewBeat(), army, records);
    }
    client.armies = std::move(records);
    client.haveArmies = true;

    // Grid lane.
    client.gridsNext.clear();
    for (const SBeatGrid& beatGrid : mBeatGrids) {
      if ((beatGrid.receivers & (std::uint32_t{1} << army)) != 0u && client.gridsNext.size() < wire::kMaxGridSlots) {
        client.gridsNext.push_back(beatGrid.key);
      }
    }
    wire::BitWriter gridWriter;
    gridWriter.WriteVarUint(static_cast<std::uint32_t>(client.gridsNext.size()));
    bool gridsOk = true;
    for (const std::uint16_t key : client.gridsNext) {
      const SBeatGrid& beatGrid = *std::find_if(mBeatGrids.begin(), mBeatGrids.end(), [key](const SBeatGrid& other) {
        return other.key == key;
      });
      if (!beatGrid.fresh && std::find(client.grids.begin(), client.grids.end(), key) != client.grids.end()) {
        gridWriter.Append(beatGrid.delta);
      } else {
        // A client new to this grid gets it whole, which is rare enough to make its cells here.
        wire::SGridSlot whole = beatGrid.slot;
        whole.bits.cells.resize(static_cast<std::size_t>(whole.bits.width) * whole.bits.height);
        for (std::size_t cell = 0; cell < whole.bits.cells.size(); ++cell) {
          whole.bits.cells[cell] = static_cast<std::uint8_t>((beatGrid.seen[cell / 64u] >> (cell % 64u)) & 1u);
        }
        gridsOk = wire::EncodeGridSlot(whole, nullptr, gridWriter) && gridsOk;
      }
    }
    if (gridsOk) {
      client.bytes += static_cast<std::uint32_t>(gridWriter.Bytes().size());
    } else {
      ++client.failures;
      ok = false;
    }
    client.grids.swap(client.gridsNext);

    // Pose lane (plan WP8.1): the bones of the units its client holds, against what it was sent; with a budget
    // (WP8.2) the units nearest its cameras first, and the ones left out owed whole.
    wire::BitWriter poseWriter;
    if (PosesOn()) {
      HeldPoses(army, client.poseUnitsNext);
      const std::size_t blipView = CutFromTeam(army) ? army : TeamSlotOf(army);
      bool posesOk = true;
      if (mPoseBudgetBytes != 0u) {
        std::vector<SCameraReport> cameras;
        {
          const std::scoped_lock lock(mCamerasLock);
          if (army < mCameras.size()) {
            cameras = mCameras[army];
          }
        }
        HeldPoseKeys(army, client.poseUnitsNext, cameras, client.poseKeys);
        posesOk = Poses().EncodeViewBudgeted(
          blipView,
          client.poseUnitsNext,
          client.poseUnits,
          fresh,
          mPoseBudgetBytes,
          client.poseKeys,
          client.poseBeat++,
          client.owedPoses,
          poseWriter,
          tables
        );
      } else {
        posesOk = Poses().EncodeView(blipView, client.poseUnitsNext, client.poseUnits, fresh, poseWriter, tables);
      }
      if (posesOk && mPoseCheck) {
        CheckPoses(blipView, client, poseWriter);
      }
      if (posesOk) {
        client.bytes += static_cast<std::uint32_t>(poseWriter.Bytes().size());
      } else {
        ++client.failures;
        ok = false;
      }
      client.poseUnits.swap(client.poseUnitsNext);
    }

    // Command-records lane (plan WP5.14): what its client holds of them, against the beat's records.
    if (mCommandBook) {
      WriteCommandLane(army, client, fresh);
      if (mAudit) {
        // Plan WP6.9: every entity a record names is one its client knows (plan §6, command events: "units known to
        // a"); its frames are done (this is its own work). A unit, prop or own projectile keeps its sim id: a record
        // its frames hold, now or lately. A blip or another army's projectile goes by the view id its frames gave it,
        // live or retired within the grace, as `WriteCommandLane` names it (`EntityToHeldView`): a lockstep client's
        // target names that blip too, whether or not its user world still shows it, and the client learns no new id.
        const CViewIdMap* const ids = IdMapsOn() && army < ViewCount() ? &IdMapForWork(view) : nullptr;
        mAudit->CheckCommandLane(
          ViewBeat(), army, client.commandLane, [this, ids, army](const std::uint32_t viewId, std::string& why) {
          std::uint32_t simId = viewId;
          if (ids != nullptr && ids->MapsEntity(viewId)) {
            if (ids->EntityToSim(viewId, simId)) {
              return true;
            }
            why = "a renumbered id the view's id map never gave";
            return false;
          }
          if (!HeldFramesOn() || ViewHoldsEntity(army, simId)) {
            return true;
          }
          why = "a sim id the view's frames hold no record of";
          return false;
        }
        );
      }
    }

    SLanes lanes{frameWriter, armyWriter, gridWriter, client.lua, ok};
    lanes.poses = PosesOn() ? &poseWriter : nullptr;
    lanes.fresh = fresh;
    if (mCommandBook) {
      lanes.commands = &client.commandBytes;
      lanes.commandLane = &client.commandLane;
    }
    // The team's frame goes once for all its players, except to one who holds none of it or watches everything.
    const std::size_t teamSlot = TeamSlotOf(army);
    const bool withTeam = teamSlot != army && !CutFromTeam(army);
    lanes.teamEntities = withTeam ? HeldCount(static_cast<std::int32_t>(teamSlot)) : 0u;
    // A whole view carries its check, so a client that asked for one knows at once that it holds the right frames.
    lanes.check = fresh || ChecksBeat(ViewBeat(), mCheckEvery, HeldCount(view) + lanes.teamEntities);
    lanes.frameHash = lanes.check ? HeldFrameHash(view, tables) : 0u;
    wire::BitWriter ownTeamFrame;
    if (withTeam) {
      const auto team = static_cast<std::int32_t>(teamSlot);
      const bool watches = IsObserverSlot(teamSlot);
      lanes.team = &mClients[teamSlot].teamFrame;
      if (fresh || watches) {
        if (!(fresh ? EncodeWholeHeldFrame(team, ownTeamFrame, tables) : EncodeHeldFrame(team, ownTeamFrame, tables))) {
          ++client.failures;
          lanes.ok = false;
        }
        lanes.team = &ownTeamFrame;
      }
      // A whole view between two checks, or one who watches everything, finds no hash of the team's.
      if (lanes.check) {
        const std::optional<std::uint64_t>& made = mClients[teamSlot].teamHash;
        lanes.teamHash = made && !watches ? *made : HeldFrameHash(team, tables);
      }
      client.bytes += static_cast<std::uint32_t>(lanes.team->Bytes().size());
    }
    SendTables(army);
    OnLanesEncoded(army, lanes);
  }
} // namespace scfa::remote
