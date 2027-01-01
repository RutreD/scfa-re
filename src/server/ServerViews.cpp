// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "server/ServerViews.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <memory>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

#include "lua/LuaObject.h"
#include "scfa/core/utils/Logging.h"
#include "remote/OwnPathGather.h"
#include "moho/audio/HSound.h"
#include "moho/audio/SAudioRequest.h"
#include "moho/render/CDecalBuffer.h"
#include "moho/render/CDecalHandle.h"
#include "moho/sim/Sim.h"
#include "moho/sim/SimDriver.h"
#include "moho/entity/EntityDb.h"
#include "moho/net/CMessage.h"
#include "moho/net/CMessageStream.h"
#include "moho/net/MatchLobbyMsg.h"
#include "moho/sim/CArmyImpl.h"
#include "moho/unit/core/Unit.h"
#include "remote/FrameBuilder.h"
#include "remote/net/Datagram.h"
#include "remote/net/GameLinks.h"
#include "remote/SyncRouting.h"
#include "remote/ViewCheck.h"
#include "remote/VisibilityOracle.h"
#include "remote/wire/BeatState.h"
#include "remote/wire/BitStream.h"
#include "remote/wire/LuaSyncLane.h"
#include "server/EffectOpRecorder.h"
#include "server/RoomScriptData.h"
#include "server/ServerNet.h"
#include "platform/NanSign.h"

namespace scfa::server
{
  namespace
  {
    void WriteLane(
      remote::net::ByteWriter& writer,
      const remote::wire::BitWriter& lane
    )
    {
      const auto bytes = lane.Bytes();
      writer.Varint(bytes.size());
      writer.Bytes(bytes.data(), bytes.size());
    }
  } // namespace

  std::vector<std::uint8_t> MakeGameInfo(
    const float mapSizeX,
    const float mapSizeZ,
    const std::int32_t army,
    const std::uint32_t source,
    const bool fogOfWar
  )
  {
    // The fog byte last: a client that reads only the first fields still takes the message (ReadGameInfo).
    std::vector<std::uint8_t> message(1u + 2u * sizeof(float) + sizeof(army) + sizeof(source) + 1u);
    message[0] = static_cast<std::uint8_t>(remote::net::ESeatMessage::GameInfo);
    std::uint8_t* out = message.data() + 1;
    const float sizes[2] = {platform::NanToPc(mapSizeX), platform::NanToPc(mapSizeZ)};
    std::memcpy(out, sizes, sizeof(sizes));
    out += sizeof(sizes);
    std::memcpy(out, &army, sizeof(army));
    out += sizeof(army);
    std::memcpy(out, &source, sizeof(source));
    out += sizeof(source);
    *out = fogOfWar ? 1u : 0u;
    return message;
  }

  std::vector<std::uint8_t> MakeLaunchInfo(
    LuaPlus::LuaObject& config
  )
  {
    moho::CMessage message(moho::EMatchLobbyMsg::LOBMSG_DirectScriptData);
    bool written = false;
    {
      moho::CMessageStream stream(message, moho::CMessageStream::Access::kReadWrite);
      written = config.ToByteStream(stream);
    }
    constexpr std::size_t kHeaderBytes = 3u; // type, 16-bit size
    const std::size_t size = message.mBuff.Size();
    if (!written || size <= kHeaderBytes || size > 0xFFFFu) {
      return {};
    }
    const auto* const bytes = reinterpret_cast<const std::uint8_t*>(message.mBuff.start_);
    std::vector<std::uint8_t> out;
    out.reserve(1u + size - kHeaderBytes);
    out.push_back(static_cast<std::uint8_t>(remote::net::ESeatMessage::LaunchInfo));
    out.insert(out.end(), bytes + kHeaderBytes, bytes + size);
    return out;
  }

  CServerViews::CServerViews(
    const remote::wire::SContentTables& tables,
    moho::RRuleGameRules& rules,
    const float mapSizeX,
    const float mapSizeZ,
    CServerNet& net,
    std::map<std::size_t, std::int32_t> players,
    const unsigned int threads,
    const bool teams
  )
    : CViewLanes(tables, mapSizeX, mapSizeZ)
    , mRules(rules)
    , mNet(net)
    , mPlayers(std::move(players))
  {
#if SCFA_ARCH_64BIT
    moho::BlockSyncUnitDelta(); // sim_SyncUnitDelta: the views read whole unit records
#endif
    EnableIdMaps();
    SkipCivilianViews();
    for (const auto& [army, uid] : mPlayers) {
      if (army < 32u) {
        mViewMask |= std::uint32_t{1} << army;
      }
      mNet.Intake().SetArmy(uid, static_cast<std::int32_t>(army));
    }
    SetViewArmies(mViewMask);
    mPlayerViews = mViewMask;
    // A sleeping army's too (`SleepArmy`): its player's view, once it is built, shows a building as they saw it last.
    SetSightArmies(mPlayerViews);
    EnableHeldFrames(false);
    SetParallel(true);
    EnablePipeline(threads);
    if (teams) {
      EnableTeamViews();
    }
    EnableLuaRouting({});
    SendLuaSeparately(); // `LuaSync` (OnLuaRouterMade)
    EnableSessionTables(mSessionTables);
    EnablePoses();
  }

  CServerViews::~CServerViews()
  {
    Uninstall();
    if (mDigestFile != nullptr) {
      std::fclose(mDigestFile);
    }
    if (mEffects) {
      moho::gEffectOpHook = nullptr; // enabled but never installed
    }
  }

  bool CServerViews::WriteViewDigests(
    const std::string& path
  )
  {
    mDigestFile = std::fopen(path.c_str(), "wb");
    if (mDigestFile == nullptr) {
      return false;
    }
    std::fputs("beat,army,kind,fresh,bytes,hash\n", mDigestFile);
    return true;
  }

  void CServerViews::NoteQueued(
    const char kind,
    const std::size_t army,
    const std::uint32_t beat,
    const bool fresh,
    const std::span<const std::uint8_t> bytes
  )
  {
    if (mDigestFile == nullptr) {
      return;
    }
    std::uint64_t hash = 0xcbf29ce484222325ull;
    for (const std::uint8_t byte : bytes) {
      hash = (hash ^ byte) * 0x100000001b3ull;
    }
    const std::scoped_lock lock(mDigestLock); // views are encoded on several threads
    std::fprintf(
      mDigestFile,
      "%u,%zu,%c,%d,%zu,%016llx\n",
      beat,
      army,
      kind,
      fresh ? 1 : 0,
      bytes.size(),
      static_cast<unsigned long long>(hash)
    );
  }

  void CServerViews::Install()
  {
    moho::Sim::SetSyncObserver(this);
    mInstalled = true;
  }

  void CServerViews::EnableEffectOps(
    const bool route
  )
  {
    if (mEffects) {
      return;
    }
    if (route) {
      mEffectRoutes = std::make_unique<CEffectRoutes>();
    }
    for (const auto& [army, uid] : mPlayers) {
      mEffectReceivers.try_emplace(army);
    }
    mEffects = std::make_unique<CEffectOpRecorder>();
    mEffects->Attach();
    moho::gEffectOpHook = &CEffectOpRecorder::Hook;
  }

  void CServerViews::Uninstall()
  {
    if (!mInstalled) {
      return;
    }
    mInstalled = false;
    StopCommandWaits(); // the sim stopped: no beat's command records are still to come
    (void)FinishViews();
    UninstallRouting();
    moho::Sim::SetSyncObserver(nullptr);
    if (mEffects) {
      moho::gEffectOpHook = nullptr;
      mEffects->Detach();
    }
  }

  std::string CServerViews::EffectReport() const
  {
    if (!mEffects) {
      return {};
    }
    const CEffectOpEncoder& encoder = mEffects->Encoder();
    std::uint64_t namesSent = 0;
    for (const auto& [army, receiver] : mEffectReceivers) {
      namesSent += receiver.names.NamesSent() + receiver.route.Names().NamesSent();
    }
    char line[512];
    std::snprintf(
      line,
      sizeof(line),
      "effects lane: %llu ops in %llu of %llu beats, %.1f KB of ops (%.1f bytes a beat, the most %u), %llu KB to "
      "the %zu players with %llu names; %llu destroys a client derives left out, %llu SetFloat coalesced, %llu ops "
      "on effects never seen created dropped, %zu blueprint and %zu texture names",
      static_cast<unsigned long long>(mEffectOpsTaken),
      static_cast<unsigned long long>(mEffectBeatsWithOps),
      static_cast<unsigned long long>(mEffectBeats),
      static_cast<double>(mEffectOpBytes) / 1024.0,
      mEffectBeats != 0u ? static_cast<double>(mEffectOpBytes) / static_cast<double>(mEffectBeats) : 0.0,
      mEffectMaxBeatBytes,
      static_cast<unsigned long long>(mEffectBytes.load(std::memory_order_relaxed) / 1024u),
      mEffectReceivers.size(),
      static_cast<unsigned long long>(namesSent),
      static_cast<unsigned long long>(encoder.DerivedDestroys()),
      static_cast<unsigned long long>(encoder.Coalesced()),
      static_cast<unsigned long long>(encoder.DroppedTotal()),
      encoder.BlueprintNames(),
      encoder.TextureNames()
    );
    std::string report = line;
    if (!mEffectRoutes) {
      return report + "\neffects routing: off (--effect-ops-all), every player gets every op";
    }
    // Plan WP9.2: what each player's view was sent of them.
    for (const auto& [army, receiver] : mEffectReceivers) {
      const CEffectViewRoute& route = receiver.route;
      std::snprintf(
        line,
        sizeof(line),
        "\neffects routing, army index %zu: %llu ops (%llu KB), %llu lights; %llu creates held at their beat, %llu "
        "effects sent whole later, %llu dropped with their entity; entities as the client's ids %llu, held under none "
        "%llu; %zu effects its client holds at the end",
        army,
        static_cast<unsigned long long>(route.OpsSent()),
        static_cast<unsigned long long>(receiver.bytes / 1024u),
        static_cast<unsigned long long>(route.Lights()),
        static_cast<unsigned long long>(route.Held()),
        static_cast<unsigned long long>(route.Released()),
        static_cast<unsigned long long>(route.Withdrawn()),
        static_cast<unsigned long long>(route.Translated()),
        static_cast<unsigned long long>(route.Untranslated()),
        mEffectRoutes->HeldBy(army)
      );
      report += line;
    }
    std::snprintf(
      line,
      sizeof(line),
      "\neffects routing: %llu effects ended without reaching a player (summed over the players), %zu live at the "
      "end (%zu kept, %.1f KB), %llu creates past the cap not kept",
      static_cast<unsigned long long>(mEffectRoutes->Dropped()),
      mEffectRoutes->Live(),
      mEffectRoutes->Kept(),
      static_cast<double>(mEffectRoutes->KeptBytes()) / 1024.0,
      static_cast<unsigned long long>(mEffectRoutes->NotKept())
    );
    return report + line;
  }

  void CServerViews::SleepArmy(
    const std::size_t army
  )
  {
    if (army >= 32u || mPlayers.find(army) == mPlayers.end()) {
      return;
    }
    const std::uint32_t bit = std::uint32_t{1} << army;
    mAsleep |= bit;
    mViewMask &= ~bit;
    SetViewArmies(mViewMask);
  }

  void CServerViews::WakeArmy(
    const std::size_t army
  )
  {
    const std::uint32_t bit = army < 32u ? std::uint32_t{1} << army : 0u;
    if ((mAsleep & bit) == 0u) {
      return;
    }
    mAsleep &= ~bit;
    mViewMask |= bit;
    SetViewArmies(mViewMask);
    RequestFresh(army);
    mLuaResyncs.push_back(army);
  }

  void CServerViews::OnBeatChanges(
    moho::Sim& sim,
    const moho::SSyncData& packet
  )
  {
    if (mBeatHook) {
      mBeatHook(static_cast<std::uint32_t>(sim.mCurBeat));
    }
    CViewLanes::OnBeatChanges(sim, packet);
  }

  void CServerViews::OnBeatStarting()
  {
    CViewLanes::OnBeatStarting();

    for (const std::int32_t uid : mNet.TakeGone()) {
      for (const auto& [army, player] : mPlayers) {
        if (player == uid && army < 32u) {
          mViewMask &= ~(std::uint32_t{1} << army);
          SetViewArmies(mViewMask);
        }
      }
    }
    // Plan WP14.1: a returning player's client holds nothing, so this beat's view goes to them whole, and its Lua
    // lane gets what loading a saved game sends for the UI's state (WP6.8, `OnLuaRouterBeat`).
    for (const std::int32_t uid : mNet.TakeReturned()) {
      for (const auto& [army, player] : mPlayers) {
        if (player == uid) {
          RequestFresh(army);
          mLuaResyncs.push_back(army);
        }
      }
    }

    mNet.Intake().Drain(&mRules, [this](const std::int32_t army) -> const remote::CViewIdMap* {
      return army >= 0 && static_cast<std::size_t>(army) < ViewCount() ? &IdMap(army) : nullptr;
    }, [this](const std::int32_t army, const std::uint32_t id) {
      return army >= 0 && ViewHoldsEntity(static_cast<std::size_t>(army), id);
    }, [this](const std::int32_t uid, std::vector<std::uint8_t> message) {
      mNet.QueueView(uid, std::move(message));
    });
  }

  void CServerViews::OnLanesEncoded(
    const std::size_t army,
    const SLanes& lanes
  )
  {
    const auto player = mPlayers.find(army);
    if (player == mPlayers.end()) {
      return;
    }
    static const remote::wire::BitWriter noFrame;
    const remote::wire::BitWriter& teamFrame = lanes.team != nullptr ? *lanes.team : noFrame;
    mFrameBytes.fetch_add(lanes.frame.Bytes().size() + teamFrame.Bytes().size(), std::memory_order_relaxed);
    mArmyBytes.fetch_add(lanes.armies.Bytes().size(), std::memory_order_relaxed);
    mGridBytes.fetch_add(lanes.grids.Bytes().size(), std::memory_order_relaxed);
    std::vector<std::uint8_t> message;
    message.reserve(
      30u + lanes.frame.Bytes().size() + teamFrame.Bytes().size() + lanes.armies.Bytes().size() +
      lanes.grids.Bytes().size() + (lanes.poses != nullptr ? lanes.poses->Bytes().size() : 0u)
    );
    remote::net::ByteWriter writer(message);
    writer.Byte(static_cast<std::uint8_t>(remote::net::ESeatMessage::View));
    writer.Varint(ViewBeat());
    writer.Varint(HeldCount(static_cast<std::int32_t>(army)));
    writer.Varint(lanes.teamEntities);
    WriteLane(writer, lanes.frame);
    WriteLane(writer, teamFrame);
    WriteLane(writer, lanes.armies);
    WriteLane(writer, lanes.grids);
    WriteLane(writer, noFrame); // the Lua lane goes as `LuaSync`, once the beat's `Sync` is routed (OnLuaRouterMade)
    if (lanes.poses != nullptr) {
      // Plan WP8.1: the sixth lane, the units' bones (a client reads it when the message goes on past the Lua lane).
      mPoseBytes.fetch_add(lanes.poses->Bytes().size(), std::memory_order_relaxed);
      WriteLane(writer, *lanes.poses);
      // Plan WP9.1 step 3: the seventh, the beat's effect ops (remote/wire/EffectLane.h). It needs the pose lane before
      // it, which the server always sends; a client that doesn't know it skips it.
      std::vector<std::uint8_t> movement;
      bool effectsWritten = false;
      if (const auto receiver = mEffectReceivers.find(army); mEffects && receiver != mEffectReceivers.end()) {
        effectsWritten = true;
        std::vector<std::uint8_t>& lane = receiver->second.lane;
        if (mEffectRoutes) {
          // Plan WP9.2: the effects whose place this client holds (its frame and its team's, as just encoded); plan
          // WP9.3: their entities by the ids this client holds them under (its view's id map, read on its own job).
          const remote::CViewIdMap& ids = IdMap(static_cast<std::int32_t>(army));
          receiver->second.route.Write(
            mEffectBeat, *mEffectRoutes, army, lanes.fresh, [this, army](const std::int32_t entity, const bool orLeft) {
            return ViewHoldsEntityNow(army, static_cast<std::uint32_t>(entity), orLeft);
          }, lane, [&ids](const std::int32_t entity, std::int32_t& clientId) {
            std::uint32_t viewId = 0;
            if (!ids.EntityToHeldView(static_cast<std::uint32_t>(entity), viewId)) {
              return false;
            }
            clientId = static_cast<std::int32_t>(viewId);
            return true;
          }, &movement
          );
        } else {
          if (lanes.fresh) {
            receiver->second.names.Reset(); // its client holds nothing: the names its ops need go again
          }
          receiver->second.names.Write(mEffectBeat, lane);
          for (std::size_t i = 0; i < mEffectBeat.list.size(); ++i) {
            if (mEffectBeat.list[i].landMovement)
              MarkLandMovement(movement, i);
          }
        }
        receiver->second.bytes += lane.size() + movement.size();
        writer.Varint(lane.size());
        writer.Bytes(lane.data(), lane.size());
        mEffectBytes.fetch_add(lane.size() + movement.size(), std::memory_order_relaxed);
        mEffectLanes.fetch_add(lane.empty() ? 0u : 1u, std::memory_order_relaxed);
      }
      // The lanes after the effects: the eighth, the command records of the units its army has (plan WP5.14,
      // remote/wire/CommandLane.h); the ninth and tenth, the decals and the sounds its army may see and hear
      // (remote/wire/DecalSoundLanes.h); the eleventh, the beat's state: who paused the game and whether the sim
      // ticked and how many beats it has stood (remote/wire/BeatState.h), in any beat that isn't a plain running one
      // and in a whole view of a game that has stood before; the twelfth, #795, the planned
      // paths of its army's land units (remote/wire/PathLane.h), as changes. A lane absent before one that goes is
      // written empty (no change), the effects lane too, so the client finds each where it looks.
      const std::vector<std::uint8_t>* const decals = army < mDecalLanes.size() ? &mDecalLanes[army] : nullptr;
      const std::vector<std::uint8_t>* const sounds = army < mSoundLanes.size() ? &mSoundLanes[army] : nullptr;
      std::vector<std::uint8_t> state;
      remote::wire::WriteBeatState(mBeatPausedBy, mBeatTicked, mBeatStood, lanes.fresh, state);
      const auto span = [](const std::vector<std::uint8_t>* const bytes) {
        return bytes != nullptr ? std::span<const std::uint8_t>(*bytes) : std::span<const std::uint8_t>();
      };
      std::vector<std::uint8_t> paths;
      if (army < mPathSenders.size()) {
        remote::wire::SPathLane pathLane;
        mPathSenders[army].Beat(mOwnPaths[army], lanes.fresh, pathLane);
        remote::wire::WritePathLane(pathLane, paths);
        mPathBytes.fetch_add(paths.size(), std::memory_order_relaxed);
      }
      const std::span<const std::uint8_t> later[] = {
        span(lanes.commands), span(decals), span(sounds), state, paths, movement
      };
      const bool present[] = {
        lanes.commands != nullptr,
        !later[1].empty(),
        !later[2].empty(),
        !state.empty(),
        !paths.empty(),
        !movement.empty()
      };
      std::size_t lanesAfter = 0;
      for (std::size_t lane = 0; lane < std::size(present); ++lane) {
        lanesAfter = present[lane] ? lane + 1u : lanesAfter;
      }
      if (lanesAfter != 0u && !effectsWritten) {
        writer.Varint(0u);
      }
      for (std::size_t lane = 0; lane < lanesAfter; ++lane) {
        writer.Varint(later[lane].size());
        writer.Bytes(later[lane].data(), later[lane].size());
      }
      if (lanes.commands != nullptr) {
        mCommandBytes.fetch_add(lanes.commands->size(), std::memory_order_relaxed);
        mCommandLanes.fetch_add(lanes.commands->empty() ? 0u : 1u, std::memory_order_relaxed);
      }
      if (mDigestFile != nullptr) {
        // The lanes one by one, so a difference between two hosts names its lane.
        const std::uint32_t beat = ViewBeat();
        NoteQueued('F', army, beat, lanes.fresh, lanes.frame.Bytes());
        NoteQueued('A', army, beat, lanes.fresh, lanes.armies.Bytes());
        NoteQueued('G', army, beat, lanes.fresh, lanes.grids.Bytes());
        NoteQueued('P', army, beat, lanes.fresh, lanes.poses->Bytes());
        if (const auto receiver = mEffectReceivers.find(army); effectsWritten && receiver != mEffectReceivers.end()) {
          NoteQueued('E', army, beat, lanes.fresh, receiver->second.lane);
        }
        NoteQueued('K', army, beat, lanes.fresh, later[0]);
        NoteQueued('D', army, beat, lanes.fresh, later[1]);
        NoteQueued('S', army, beat, lanes.fresh, later[2]);
        NoteQueued('H', army, beat, lanes.fresh, later[4]);
      }
      mDecalBytes.fetch_add(later[1].size(), std::memory_order_relaxed);
      mSoundBytes.fetch_add(later[2].size(), std::memory_order_relaxed);
      if (lanes.fresh && army < mDecalLanes.size()) {
        // Its client holds nothing: the next beat's decals and sounds lanes go whole.
        mWholeDecalsAndSounds.fetch_or(std::uint32_t{1} << army, std::memory_order_relaxed);
      }
    }
    NoteQueued('v', army, ViewBeat(), lanes.fresh, message);
    mNet.QueueView(player->second, std::move(message), lanes.fresh);
    if (lanes.check) {
      std::vector<std::uint8_t> check =
        remote::EncodeViewCheck(remote::SViewCheck{ViewBeat(), remote::SFrameHashes{lanes.frameHash, lanes.teamHash}});
      NoteQueued('c', army, ViewBeat(), lanes.fresh, check);
      mNet.QueueView(player->second, std::move(check));
    }
  }

  void CServerViews::OnTablesRecord(
    const std::size_t army,
    const remote::wire::BitWriter& record
  )
  {
    const auto player = mPlayers.find(army);
    if (player == mPlayers.end()) {
      return;
    }
    std::vector<std::uint8_t> message;
    message.reserve(8u + record.Bytes().size());
    remote::net::ByteWriter writer(message);
    writer.Byte(static_cast<std::uint8_t>(remote::net::ESeatMessage::SessionTables));
    writer.Varint(ViewBeat());
    writer.Byte(0u); // no reset
    writer.Bytes(record.Bytes().data(), record.Bytes().size());
    mTableBytes.fetch_add(message.size(), std::memory_order_relaxed);
    mTableRecords.fetch_add(1u, std::memory_order_relaxed);
    NoteQueued('t', army, ViewBeat(), false, message);
    mNet.QueueView(player->second, std::move(message));
  }

  void CServerViews::OnViewFrames(
    moho::Sim& sim
  )
  {
    // #178: the frames' headers carry the game speed and the server's clock for the clients' beat clocks.
    SetFrameClock(
      mFrameSimRate.load(std::memory_order_relaxed),
      mBeatClock
        ? static_cast<std::uint32_t>(sim.mCurBeat) * 100u
        : static_cast<std::uint32_t>(
            std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - mStart).count()
          )
    );
    // Plan WP9.1 step 3: the beat's effect ops, for its views' effects lanes. Ops the sim makes from here on (the next
    // beat's, while these views are built) go into the next beat's.
    if (mEffects) {
      // Plan WP9.5: a beat the sim didn't tick (paused) goes as the unticked lane, so clients hold their effects too.
      mEffectBeat = mEffects->EndBeat(sim.mAdvancedThisTick);
      ++mEffectBeats;
      mEffectBeatsWithOps += mEffectBeat.opCount != 0u ? 1u : 0u;
      mEffectOpsTaken += mEffectBeat.opCount;
      mEffectOpBytes += mEffectBeat.ops.size();
      mEffectMaxBeatBytes = std::max(mEffectMaxBeatBytes, static_cast<std::uint32_t>(mEffectBeat.ops.size()));
      if (mEffectRoutes) {
        // Plan WP9.2: the live effects and the beat's lights, with the sight of each player's army as the sim has it
        // now (the frames' own test for a point, `ViewCanSeePoint`). A player watching everything sees every point.
        std::uint32_t watching = 0u;
        for (const auto& [army, uid] : mPlayers) {
          if (army < 32u && WatchesEverything(army)) {
            watching |= std::uint32_t{1} << army;
          }
        }
        mEffectRoutes->TakeBeat(mEffectBeat, mPlayerViews, watching, [this, &sim](const std::array<float, 3>& at) {
          std::uint32_t views = 0u;
          const moho::math::Vector3f point(at[0], at[1], at[2]);
          for (const auto& [army, uid] : mPlayers) {
            if (army < 32u && remote::ViewCanSeePoint(sim, static_cast<std::int32_t>(army), point, false)) {
              views |= std::uint32_t{1} << army;
            }
          }
          return views;
        }, [this, &sim](const std::int32_t entity, CEffectRoutes::SBlips& blips) {
          // Another army's unit: those who draw its blip (a unit is published to its own army only), and which blip.
          return remote::ViewsShowingUnitBlips(sim, mPlayerViews, static_cast<std::uint32_t>(entity), &blips);
        });
      }
    }
    GatherDecalsAndSounds(sim);
    GatherOwnPaths(sim);
    mBeatPausedBy = sim.mPausedByCommandSource; // for the beat's state lane
    mBeatTicked = sim.mAdvancedThisTick;
    mBeatStood = std::max(0, static_cast<std::int32_t>(sim.mCurBeat - sim.mCurTick));
    CViewLanes::OnViewFrames(sim);
  }

  void CServerViews::GatherOwnPaths(
    moho::Sim& sim
  )
  {
    std::uint32_t armyMask = 0u;
    for (const auto& [army, uid] : mPlayers) {
      if (army < mOwnPaths.size()) {
        armyMask |= std::uint32_t{1} << army;
      }
    }
    remote::GatherArmyPaths(sim, armyMask, mPathRoute, mOwnPaths);
  }

  void CServerViews::GatherDecalsAndSounds(
    moho::Sim& sim
  )
  {
    ++mGathers;
    const std::uint32_t whole = mWholeDecalsAndSounds.exchange(0u, std::memory_order_relaxed);
    std::uint32_t watching = 0u;
    for (const auto& [army, uid] : mPlayers) {
      if (army < 32u && WatchesEverything(army)) {
        watching |= std::uint32_t{1} << army;
      }
    }

    // Decals: the ones each player's army may see, by the sim's own per-army flags (`CDecalBuffer::CleanupTick`,
    // keeps them; a lockstep client gets those of its focus army).
    mLiveDecals.clear();
    if (moho::CDecalBuffer* const buffer = sim.mDecalBuffer; buffer != nullptr) {
      moho::CDecalHandleListNode* const head = &buffer->mHandleListHead;
      for (moho::CDecalHandleListNode* node = buffer->mHandleListHead.mNext; node != head; node = node->mNext) {
        const moho::CDecalHandle* const handle = moho::CDecalHandle::FromListNode(node);
        const moho::SDecalInfo& info = handle->mInfo;
        SDecalCache& cached = mDecalCache[info.mObj];
        if (cached.seen == 0u || cached.created != handle->mCreatedAtTick) {
          mSplatsMade += info.mIsSplat != 0u ? 1u : 0u;
          cached.created = handle->mCreatedAtTick;
          remote::wire::SDecalRecord& record = cached.record;
          record.object = info.mObj;
          record.position = {info.mPos.x, info.mPos.y, info.mPos.z};
          record.size = {info.mSize.x, info.mSize.y, info.mSize.z};
          record.rotation = {info.mRot.x, info.mRot.y, info.mRot.z};
          record.texture1 = mSessionTables.Name(info.mTexName1.c_str());
          record.texture2 = mSessionTables.Name(info.mTexName2.c_str());
          record.type = mSessionTables.Name(info.mType.c_str());
          record.splat = info.mIsSplat != 0u;
          record.lod = info.mLODParam;
          record.startTick = info.mStartTick;
          record.army = info.mArmy;
          record.fidelity = info.mFidelity;
        }
        cached.seen = mGathers;
        mLiveDecals.push_back(
          {info.mObj, handle->mCreatedAtTick, (handle->mArmyVisibilityFlags | watching) & mPlayerViews, &cached.record}
        );
      }
    }
    std::erase_if(mDecalCache, [this](const auto& entry) {
      return entry.second.seen != mGathers;
    });
    std::sort(
      mLiveDecals.begin(),
      mLiveDecals.end(),
      [](const remote::wire::SLiveDecal& lhs, const remote::wire::SLiveDecal& rhs) {
      return lhs.object < rhs.object;
    }
    );
    mDecalRoutes.Beat(mLiveDecals, mPlayerViews, whole, mDecalLaneData);

    // Sounds: a one-shot to each player whose army sees the spot (under water, by sonar), as the client's
    // `CUserSoundManager::FilterSound` would filter it; the sim's loops to everyone, as lockstep gives them.
    std::array<remote::wire::SSoundLane, remote::wire::CDecalRoutes::kArmies> soundLanes;
    std::vector<remote::wire::SLoopStart> starts;
    std::vector<std::uint32_t> stops;
    if (const moho::SSyncData* const packet = SyncPacket(); packet != nullptr) {
      for (const moho::SAudioRequest& request : packet->mAudioRequests) {
        switch (request.requestType) {
        case moho::EAudioRequestType::EntitySound: {
          const std::uint32_t sound = remote::SessionSoundId(request.params, &mSessionTables);
          if (sound == remote::wire::COrdinalTable::kNone) {
            break;
          }
          const auto layer = static_cast<std::int32_t>(request.layer);
          const bool underwater = layer == 2 || layer == 4; // seabed, sub: `FilterSound` tests the water grid
          for (const auto& [army, uid] : mPlayers) {
            if (army >= 32u) {
              continue;
            }
            const bool hears = ((watching >> army) & 1u) != 0u ||
              remote::ViewCanSeePoint(sim, static_cast<std::int32_t>(army), request.position, underwater);
            if (hears) {
              soundLanes[army].oneShots.push_back(
                {sound, {request.position.x, request.position.y, request.position.z}, static_cast<std::uint32_t>(layer)}
              );
              ++mOneShots;
            }
          }
          break;
        }
        case moho::EAudioRequestType::StartLoop: {
          if (request.sound == nullptr) {
            break;
          }
          const std::uint32_t sound = remote::SessionSoundId(request.sound->mLoopOwnerContext, &mSessionTables);
          if (sound == remote::wire::COrdinalTable::kNone) {
            break;
          }
          SLoop& loop = mLoops[request.sound];
          if (loop.id != 0u) {
            stops.push_back(loop.id); // the same handle again: the old one ends
          }
          loop = SLoop{mNextLoop++, sound};
          starts.push_back({loop.id, sound});
          ++mLoopStarts;
          break;
        }
        case moho::EAudioRequestType::StopLoop: {
          if (const auto loop = mLoops.find(request.sound); loop != mLoops.end()) {
            stops.push_back(loop->second.id);
            mLoops.erase(loop);
          }
          break;
        }
        }
      }
    }

    for (std::size_t army = 0; army < remote::wire::CDecalRoutes::kArmies; ++army) {
      mDecalLanes[army].clear();
      mSoundLanes[army].clear();
      if (((mPlayerViews >> army) & 1u) == 0u) {
        continue;
      }
      mDecalsAdded += mDecalLaneData[army].added.size();
      for (const remote::wire::SDecalRecord& added : mDecalLaneData[army].added) {
        mSplatsAdded += added.splat ? 1u : 0u;
      }
      remote::wire::CClientTables* const tables = ClientTables(army);
      remote::wire::EncodeDecalLane(mDecalLaneData[army], mDecalLanes[army], tables);
      remote::wire::SSoundLane& lane = soundLanes[army];
      lane.loopStarts = starts;
      lane.loopStops = stops;
      if (((whole >> army) & 1u) != 0u) {
        // The beat's new sounds are numbered by its changes here too, as in `EncodeWholeHeldFrame`: a loop that starts
        // and stops within the beat is in those alone.
        std::vector<std::uint8_t> unsent;
        remote::wire::EncodeSoundLane(lane, unsent, tables);
        lane.whole = true;
        lane.loopStarts.clear();
        lane.loopStops.clear();
        for (const auto& [handle, loop] : mLoops) {
          lane.loopStarts.push_back({loop.id, loop.sound});
        }
        // By the loops' own numbers: the map's order follows the handles' addresses, which differ from run to run.
        std::ranges::sort(lane.loopStarts, {}, &remote::wire::SLoopStart::loop);
      }
      remote::wire::EncodeSoundLane(lane, mSoundLanes[army], tables);
    }
  }

  void CServerViews::OnLuaRouterBeat(
    moho::Sim& sim,
    remote::CSyncRouter& router
  )
  {
    (void)sim;
    // The same beat's `Sync` (`CSyncRouter::OnSyncTable` applies the request before it routes the table).
    for (const std::size_t view : mLuaResyncs) {
      if (view < router.ViewCount()) {
        router.RequestResync(view);
        if (const auto player = mPlayers.find(view); player != mPlayers.end()) {
          scfa::Logf("views: uid %d is back; the UI's state goes to them again (army index %zu)", player->second, view);
        }
      }
    }
    mLuaResyncs.clear();
    std::vector<std::int32_t> scoreHistories;
    std::optional<std::vector<std::pair<std::int32_t, std::string>>> gameEnd;
    {
      const std::scoped_lock lock(mScoreLock);
      scoreHistories.swap(mScoreHistories);
      gameEnd.swap(mGameEnd);
    }
    if (gameEnd) {
      router.RequestGameEnd(std::move(*gameEnd));
    }
    for (const std::int32_t uid : scoreHistories) {
      for (const auto& [view, player] : mPlayers) {
        if (player == uid && view < router.ViewCount()) {
          router.SendScoreHistory(view);
          scfa::Logf("views: uid %d gets the game's score history (army index %zu)", uid, view);
        }
      }
    }
  }

  void CServerViews::SendScoreHistory(
    const std::int32_t uid
  )
  {
    const std::scoped_lock lock(mScoreLock);
    mScoreHistories.push_back(uid);
  }

  bool CServerViews::EndGame(
    std::vector<std::pair<std::int32_t, std::string>> results
  )
  {
    if (!LuaRouting()) {
      return false;
    }
    const std::scoped_lock lock(mScoreLock);
    mGameEnd = std::move(results);
    return true;
  }

  void CServerViews::OnLuaRouterMade(
    remote::CSyncRouter& router
  )
  {
    // On the sim's thread, at the end of `Sim::Sync` (SimTick.cpp), after the beat's views were encoded: the same
    // beat's `Sync` for each player, in the order queued after that beat's view unless the views' pipeline is late.
    if (mObserverViews) {
      router.SetSourceGoneHandler([this, &router](const std::size_t view) {
        if (WatchEverything(view)) {
          router.MoveView(view, -1); // its `Sync` as focus -1's, with `NoteFocusArmyChanged`
          if (const auto player = mPlayers.find(view); player != mPlayers.end()) {
            scfa::Logf(
              "views: the player of army index %zu (uid %d) has left every army; they watch everything from now on",
              view,
              player->second
            );
          }
        }
      });
    }
    router.SetPayloadObserver([this, &router](moho::Sim& sim) {
      const auto beat = static_cast<std::uint64_t>(sim.mCurBeat);
      // Plan WP15.4: the sim's own timeouts are unlimited (the server keeps them), so its `TimeoutsRemaining` reads -1.
      // FAF's pause button takes the count from the first paused beat (UserSync.lua OnPause, tabs.lua): from then on
      // each player's `Sync` carries what the pausing player has left after this pause, as the server counts it.
      const std::int32_t pausedBy = sim.mPausedByCommandSource;
      if (pausedBy != mPausedSeen) {
        mPausedSeen = pausedBy;
        mPauseShown.reset();
        if (pausedBy >= 0 && mPauseBook) {
          const auto source = static_cast<std::uint32_t>(pausedBy);
          const int seen = ++mPausesSeen[source];
          const std::optional<int> granted = mPauseBook->Granted(source);
          if (granted && *granted >= 0) {
            mPauseShown = std::max(*granted - seen, 0);
          }
          scfa::Logf(
            "server views: beat %d paused by source %d: granted %d, seen %d, shown %d",
            static_cast<int>(sim.mCurBeat),
            static_cast<int>(pausedBy),
            granted ? *granted : -99,
            seen,
            mPauseShown ? *mPauseShown : -99
          );
        }
      }
      static constexpr std::string_view kTimeoutsKey = "TimeoutsRemaining";
      std::vector<std::uint8_t> rewritten;
      for (const auto& [army, uid] : mPlayers) {
        if (army >= router.ViewCount()) {
          continue;
        }
        std::span<const std::uint8_t> payload = router.Payload(army);
        if (
          mPauseShown &&
          std::search(payload.begin(), payload.end(), kTimeoutsKey.begin(), kTimeoutsKey.end()) != payload.end() &&
          SetTableNumber(payload, kTimeoutsKey, static_cast<float>(*mPauseShown), rewritten)
        ) {
          payload = rewritten;
        }
        remote::wire::BitWriter lane;
        if (!remote::wire::EncodeLuaSyncLane(payload, router.Prints(army), lane)) {
          continue;
        }
        mLuaBytes.fetch_add(lane.Bytes().size(), std::memory_order_relaxed);
        std::vector<std::uint8_t> message;
        message.reserve(12u + lane.Bytes().size());
        remote::net::ByteWriter writer(message);
        writer.Byte(static_cast<std::uint8_t>(remote::net::ESeatMessage::LuaSync));
        writer.Varint(beat);
        writer.Varint(lane.Bytes().size());
        writer.Bytes(lane.Bytes().data(), lane.Bytes().size());
        NoteQueued('l', army, static_cast<std::uint32_t>(beat), false, message);
        mNet.QueueView(uid, std::move(message));
      }
    });
  }

  std::string CServerViews::LaneReport() const
  {
    const auto megabytes = [](const std::atomic<std::uint64_t>& bytes) {
      return std::to_string(bytes.load(std::memory_order_relaxed) / (1024u * 1024u));
    };
    return "views so far: entities " + megabytes(mFrameBytes) + " MB, armies " + megabytes(mArmyBytes) + " MB, grids " +
      megabytes(mGridBytes) + " MB, Lua " + megabytes(mLuaBytes) + " MB, poses " + megabytes(mPoseBytes) +
      (mEffects ? " MB, effects " + megabytes(mEffectBytes) : std::string()) +
      (CommandRecordsOn()
         ? " MB, commands " + std::to_string(mCommandBytes.load(std::memory_order_relaxed) / 1024u) + " KB"
         : std::string(" MB")) +
      ", decals " + std::to_string(mDecalBytes.load(std::memory_order_relaxed) / 1024u) + " KB (" +
      std::to_string(mDecalsAdded) + " sent, " + std::to_string(mDecalCache.size()) +
      " live; splats: " + std::to_string(mSplatsMade) + " made, " + std::to_string(mSplatsAdded) + " sent), sounds " +
      std::to_string(mSoundBytes.load(std::memory_order_relaxed) / 1024u) + " KB (" + std::to_string(mOneShots) +
      " one-shots, " + std::to_string(mLoopStarts) + " loops), paths " +
      std::to_string(mPathBytes.load(std::memory_order_relaxed) / 1024u) + " KB, session tables " +
      std::to_string(mTableBytes.load(std::memory_order_relaxed) / 1024u) + " KB in " +
      std::to_string(mTableRecords.load(std::memory_order_relaxed)) + " records";
  }

  std::string CServerViews::CommandReport() const
  {
    const remote::CCommandBook* const book = CommandBook();
    if (book == nullptr) {
      return {};
    }
    char line[512];
    std::snprintf(
      line,
      sizeof(line),
      "command records: %llu beats, %llu descriptors, %llu packets, %llu removals, %llu releases from the sim, %zu "
      "commands live at the end; %llu KB in %llu lanes to the %zu players; %llu packets without a descriptor, %llu "
      "units of no army, %llu waits for a beat's records timed out",
      static_cast<unsigned long long>(book->Beats()),
      static_cast<unsigned long long>(book->Descriptors()),
      static_cast<unsigned long long>(book->Packets()),
      static_cast<unsigned long long>(book->Removals()),
      static_cast<unsigned long long>(book->Releases()),
      book->Live(),
      static_cast<unsigned long long>(mCommandBytes.load(std::memory_order_relaxed) / 1024u),
      static_cast<unsigned long long>(mCommandLanes.load(std::memory_order_relaxed)),
      mPlayers.size(),
      static_cast<unsigned long long>(book->Orphans()),
      static_cast<unsigned long long>(book->UnitsWithoutArmy()),
      static_cast<unsigned long long>(CommandWaitsTimedOut())
    );
    std::string report = line;
    for (const auto& [army, uid] : mPlayers) {
      const remote::CCommandViewRoute* const route = CommandRoute(army);
      if (route == nullptr) {
        continue;
      }
      const remote::CCommandViewRoute::SCounts& counts = route->Counts();
      std::snprintf(
        line,
        sizeof(line),
        "\ncommand records, army index %zu: %llu descriptors, %llu updates (%llu with no change), %llu removals, %llu "
        "releases (%llu of its own never shown), %llu whole; %llu units of other armies left out, %llu targets it "
        "holds "
        "no record of sent as none, %llu under its own ids; %zu shown at the end",
        army,
        static_cast<unsigned long long>(counts.descriptors),
        static_cast<unsigned long long>(counts.updates),
        static_cast<unsigned long long>(counts.emptyUpdates),
        static_cast<unsigned long long>(counts.removals),
        static_cast<unsigned long long>(counts.releases + counts.ownReleases),
        static_cast<unsigned long long>(counts.ownReleases),
        static_cast<unsigned long long>(counts.wholes),
        static_cast<unsigned long long>(counts.unitsLeftOut),
        static_cast<unsigned long long>(counts.targetsWithheld),
        static_cast<unsigned long long>(counts.targetsRenumbered),
        route->Shown()
      );
      report += line;
    }
    return report;
  }

  void CServerViews::OnViewsFinished()
  {
    for (const auto& [army, uid] : mPlayers) {
      mFailures += TakeClientFailures(army);
    }
  }
} // namespace scfa::server
