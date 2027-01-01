// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "remote/client/ServerViewClient.h"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <mutex>
#include <system_error>
#include <thread>
#include <utility>

#include "moho/audio/HSound.h"
#include "moho/audio/SAudioRequest.h"
#include "moho/core/ThreadPlacement.h"
#include "moho/render/CDecalTypes.h"
#include "moho/sim/RRuleGameRules.h"
#include "moho/sim/SimDriver.h"
#include "moho/sim/SimWorkerPool.h"
#include "remote/ContentTables.h"
#include "remote/ViewLanes.h"
#include "remote/net/Datagram.h"
#include "remote/net/GameLinks.h"
#include "remote/wire/BeatState.h"
#include "remote/wire/BitStream.h"
#include "platform/NanSign.h"
#include "scfa/core/profiling/Profiler.h"
#include "scfa/core/utils/Logging.h"

// Added in our engine implementation, server mode: see ServerViewClient.h.

namespace scfa::remote::client
{
  bool ReadGameInfo(
    const std::span<const std::uint8_t> message,
    SServerGameInfo& out
  )
  {
    constexpr std::size_t kSize = 1u + 2u * sizeof(float) + 2u * sizeof(std::int32_t);
    // A server before the fog byte sends kSize; with it, one byte more.
    if (
      (message.size() != kSize && message.size() != kSize + 1u) ||
      message[0] != static_cast<std::uint8_t>(net::ESeatMessage::GameInfo)
    ) {
      return false;
    }
    std::size_t at = 1;
    std::memcpy(&out.mapSizeX, message.data() + at, sizeof(float));
    at += sizeof(float);
    std::memcpy(&out.mapSizeZ, message.data() + at, sizeof(float));
    at += sizeof(float);
    out.mapSizeX = platform::NanFromPc(out.mapSizeX);
    out.mapSizeZ = platform::NanFromPc(out.mapSizeZ);
    std::memcpy(&out.army, message.data() + at, sizeof(std::int32_t));
    at += sizeof(std::int32_t);
    std::memcpy(&out.source, message.data() + at, sizeof(std::uint32_t));
    at += sizeof(std::uint32_t);
    out.fogOfWar = message.size() > at ? message[at] != 0u : true;
    return true;
  }

  bool ReadViewMessage(
    const std::span<const std::uint8_t> message,
    SViewMessage& out
  )
  {
    if (message.empty() || message[0] != static_cast<std::uint8_t>(net::ESeatMessage::View)) {
      return false;
    }
    net::ByteReader reader(message.data() + 1, message.size() - 1u);
    out.beat = static_cast<std::uint32_t>(reader.Varint());
    out.ownEntities = reader.Varint();
    out.teamEntities = reader.Varint();
    std::span<const std::uint8_t>* const lanes[] = {&out.own, &out.team, &out.armies, &out.grids, &out.lua};
    for (std::span<const std::uint8_t>* const lane : lanes) {
      const std::uint64_t size = reader.Varint();
      const std::uint8_t* const bytes = reader.Bytes(static_cast<std::size_t>(size));
      if (!reader.Ok()) {
        return false;
      }
      *lane = std::span<const std::uint8_t>(bytes, static_cast<std::size_t>(size));
    }
    // Plan WP8.1: a server that sends poses adds them as a sixth lane; plan WP9.1 step 3: the effect ops as a seventh;
    // plan WP5.14: the command records as an eighth. Any lane after those is a newer server's, skipped.
    out.poses = {};
    out.hasPoses = false;
    out.effects = {};
    out.commands = {};
    out.hasCommands = false;
    out.decals = {};
    out.sounds = {};
    out.pausedBy = -1;
    out.ticked = -1;
    out.stood = -1;
    out.paths = {};
    out.movement = {};
    out.lanesSkipped = 0;
    for (std::size_t lane = 0; !reader.AtEnd(); ++lane) {
      const std::uint64_t size = reader.Varint();
      const std::uint8_t* const bytes = reader.Bytes(static_cast<std::size_t>(size));
      if (!reader.Ok()) {
        return false;
      }
      const std::span<const std::uint8_t> span(bytes, static_cast<std::size_t>(size));
      if (lane == 0u) {
        out.poses = span;
        out.hasPoses = true;
      } else if (lane == 1u) {
        out.effects = span;
      } else if (lane == 2u) {
        out.commands = span;
        out.hasCommands = true;
      } else if (lane == 3u) {
        out.decals = span;
      } else if (lane == 4u) {
        out.sounds = span;
      } else if (lane == 5u) {
        wire::SBeatState state;
        if (!wire::ReadBeatState(span, state)) {
          return false;
        }
        out.pausedBy = state.pausedBy;
        out.ticked = state.ticked;
        out.stood = state.stood;
      } else if (lane == 6u) {
        out.paths = span;
      } else if (lane == 7u) {
        out.movement = span;
      } else {
        ++out.lanesSkipped;
      }
    }
    return true;
  }

  bool ReadTablesMessage(
    const std::span<const std::uint8_t> message,
    STablesMessage& out
  )
  {
    if (message.empty() || message[0] != static_cast<std::uint8_t>(net::ESeatMessage::SessionTables)) {
      return false;
    }
    net::ByteReader reader(message.data() + 1, message.size() - 1u);
    out.beat = static_cast<std::uint32_t>(reader.Varint());
    const std::uint8_t flags = reader.Byte();
    if (!reader.Ok() || flags > 1u) {
      return false;
    }
    out.reset = flags == 1u;
    const std::size_t at = message.size() - reader.Remaining();
    out.record = message.subspan(at);
    return !out.reset || out.record.empty();
  }

  struct CServerViewClient::SAsyncDecoder
  {
    static constexpr std::size_t kMaxSpareFrames = 4u;

    struct SJob
    {
      std::uint32_t beat = 0;
      std::vector<std::uint8_t> own;
      std::vector<std::uint8_t> team;
    };

    struct SResult
    {
      std::uint32_t beat = 0;
      bool ok = false;
      wire::SViewFrame merged;
      std::uint64_t blipsLeftOut = 0;
      double decodeMs = 0.0;
      std::optional<SFrameHashes> held; // after a view that a server checks
    };

    std::mutex mutex;
    std::condition_variable jobReady;
    std::condition_variable resultReady;
    bool stop = false;
    bool busy = false;
    std::deque<SJob> jobs;
    std::deque<SResult> results;
    std::vector<wire::SViewFrame> spareFrames;
    std::thread thread;
  };

  CServerViewClient::CServerViewClient(
    moho::RRuleGameRules& rules,
    const SServerGameInfo& info
  )
    : mInfo(info)
    , mCodec(MakeViewCodec(info.mapSizeX, info.mapSizeZ))
  {
    // The client's own tables from its own rules, as the server builds its (WP7.2: both sides build them at load).
    const wire::SContentTables tables = BuildContentTables(rules);
    mContentHash = tables.Hash();
    std::vector<const moho::REntityBlueprint*> blueprints = ResolveBlueprints(rules, tables);
    for (const moho::REntityBlueprint* const blueprint : blueprints) {
      mStats.blueprintsKnown += blueprint != nullptr ? 1u : 0u;
    }
    mCommands = std::make_unique<CCommandLaneApplier>(blueprints); // plan WP5.14: build orders name them
    mRebuilder = std::make_unique<CSyncRebuilder>(mCodec, std::move(blueprints), ResolveMeshes(rules, tables));
    mRebuilder->SetRules(&rules);
    mRebuilder->SetNoSim();
    mTables = std::make_unique<wire::CSessionTableReaders>();
    mRebuilder->SetSessionTables(mTables.get());
    mMerger.SetArmy(info.army);
    // Plan WP9.3: the effects lane, applied against this client's frames and rules.
    mEffectTarget = std::make_unique<SEffectTarget>([this](const std::int32_t id, const bool orRemoved) {
      return HoldsEntity(id, orRemoved);
    }, [&rules](const moho::EEffectOp op, const std::string& name) {
      return HasEffectBlueprint(rules, op, name);
    });
    mEffects = std::make_unique<CEffectLaneApplier>(*mEffectTarget);
    mEffects->SetHorizon(kCountedEffectBeats);
  }

  bool CServerViewClient::UseServerContent(
    moho::RRuleGameRules& rules,
    const wire::SContentTables& tables
  )
  {
    if (tables.Hash() == mContentHash) {
      return false;
    }
    mContentHash = tables.Hash();
    std::vector<const moho::REntityBlueprint*> blueprints = ResolveBlueprints(rules, tables);
    std::vector<moho::RMeshBlueprint*> meshes = ResolveMeshes(rules, tables);
    mStats.serverContent = true;
    mStats.blueprintsKnown = 0;
    mStats.blueprintsMissing = 0;
    mStats.missingExamples.clear();
    for (std::uint32_t ordinal = 0; ordinal < blueprints.size(); ++ordinal) {
      if (blueprints[ordinal] != nullptr) {
        ++mStats.blueprintsKnown;
        continue;
      }
      if (++mStats.blueprintsMissing <= 8u) {
        mStats.missingExamples += mStats.missingExamples.empty() ? "" : ", ";
        mStats.missingExamples += tables.blueprints.Name(ordinal);
      }
    }
    mStats.meshesMissing = 0;
    for (const moho::RMeshBlueprint* const mesh : meshes) {
      mStats.meshesMissing += mesh == nullptr ? 1u : 0u;
    }
    mCommands->SetBlueprints(blueprints);
    mRebuilder->SetContent(std::move(blueprints), std::move(meshes));
    return true;
  }

  bool CServerViewClient::HoldsEntity(
    const std::int32_t id,
    const bool orRemoved
  ) const
  {
    if (id < 0) {
      return false;
    }
    const auto key = static_cast<std::uint32_t>(id);
    if (mRebuilder->HasEntity(key)) {
      return true;
    }
    return orRemoved && std::binary_search(mPreviousIds.begin(), mPreviousIds.end(), key);
  }

  bool CServerViewClient::ApplyTables(
    const STablesMessage& tables
  )
  {
    if (tables.reset) {
      // Every record follows from the first, before the next view. The ids come out as before (the server's never
      // change); deposits past those applied are added (`CSyncRebuilder::ApplyDeposits` counts them); the terrain
      // edits are applied again in order, which leaves the heights the last of them left.
      ++mStats.tableResets;
      mTables = std::make_unique<wire::CSessionTableReaders>();
      mRebuilder->SetSessionTables(mTables.get());
      return true;
    }
    ++mStats.tableRecords;
    wire::BitReader reader(tables.record);
    if (!mTables->Read(reader)) {
      ++mStats.tableFailures;
      return false;
    }
    return true;
  }

  void CServerViewClient::QueueDecode(
    const std::uint32_t beat,
    const std::span<const std::uint8_t> own,
    const std::span<const std::uint8_t> team
  )
  {
    if (mDecoderRefused) {
      return; // `Apply` decodes the view
    }
    if (!mDecoder) {
      auto started = std::make_unique<SAsyncDecoder>();
      SAsyncDecoder* const decoder = started.get();
      const auto decode = [this, decoder] {
        SCFA_PROFILE_SET_THREAD_NAME("ViewDecode");
        moho::PlaceNetworkThread();
        for (;;) {
          SAsyncDecoder::SJob job;
          wire::SViewFrame target;
          {
            std::unique_lock<std::mutex> lock(decoder->mutex);
            decoder->jobReady.wait(lock, [decoder] {
              return decoder->stop || !decoder->jobs.empty();
            });
            if (decoder->stop) {
              return;
            }
            job = std::move(decoder->jobs.front());
            decoder->jobs.pop_front();
            decoder->busy = true;
            if (!decoder->spareFrames.empty()) {
              target = std::move(decoder->spareFrames.back());
              decoder->spareFrames.pop_back();
            }
          }
          bool ok = false;
          const auto start = std::chrono::steady_clock::now();
          {
            SCFA_PROFILE_ZONE_NAMED("AsyncDecode::MergeDecode");
            ok = mMerger.Decode(job.own, job.team, mCodec, target);
          }
          const std::uint64_t blips = mMerger.BlipsLeftOut();
          // Also after a view that didn't decode: the frames held then differ from the server's.
          std::optional<SFrameHashes> held;
          if (
            wire::PeekFrameBaseline(job.own) == wire::kNoBaseline ||
            ChecksBeat(job.beat, kCarriedCheckEveryBeats, mMerger.HeldRecords())
          ) {
            held = mMerger.HeldHashes();
          }
          const double decodeMs =
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
          {
            const std::lock_guard<std::mutex> lock(decoder->mutex);
            decoder->busy = false;
            decoder->results.push_back(SAsyncDecoder::SResult{job.beat, ok, std::move(target), blips, decodeMs, held});
          }
          decoder->resultReady.notify_one();
        }
      };
      try {
        moho::CheckWorkerStartLimit(0u);
        decoder->thread = std::thread(decode);
      } catch (const std::system_error& error) {
        scfa::Warnf("server views: no thread to decode them (%s); the main thread does it", error.what());
        mDecoderRefused = true;
        return;
      }
      mDecoder = std::move(started);
    }
    SAsyncDecoder::SJob job;
    job.beat = beat;
    job.own.assign(own.begin(), own.end());
    job.team.assign(team.begin(), team.end());
    {
      const std::lock_guard<std::mutex> lock(mDecoder->mutex);
      // shortcut: unbounded queue if the main thread stalls far behind a fast server; normal play drains every beat.
      mDecoder->jobs.push_back(std::move(job));
    }
    mDecoder->jobReady.notify_one();
  }

  bool CServerViewClient::IsDecodeReady(
    const std::uint32_t beat
  ) const noexcept
  {
    if (!mDecoder) {
      return true;
    }
    const std::lock_guard<std::mutex> lock(mDecoder->mutex);
    if (mDecoder->jobs.empty() && !mDecoder->busy) {
      return true;
    }
    return std::any_of(
      mDecoder->results.begin(), mDecoder->results.end(), [beat](const SAsyncDecoder::SResult& result) {
      return result.beat == beat;
    }
    );
  }

  void CServerViewClient::StopDecoder() noexcept
  {
    if (!mDecoder) {
      return;
    }
    {
      const std::lock_guard<std::mutex> lock(mDecoder->mutex);
      mDecoder->stop = true;
    }
    mDecoder->jobReady.notify_all();
    if (mDecoder->thread.joinable()) {
      mDecoder->thread.join();
    }
    mDecoder.reset();
  }

  bool CServerViewClient::Apply(
    const SViewMessage& view,
    moho::SSyncData& packet
  )
  {
    SCFA_PROFILE_ZONE_NAMED("ServerViewClient::Apply");
    ++mStats.views;
    // Army lane: every army's record, each against the one this client holds.
    if (!view.armies.empty()) {
      SCFA_PROFILE_ZONE_NAMED("Apply::Armies");
      ++mStats.armyLanes;
      wire::BitReader reader(view.armies);
      std::vector<wire::SArmyRecord> decoded;
      if (wire::DecodeArmyLane(reader, mHaveArmies ? &mArmies : nullptr, decoded)) {
        mArmies = std::move(decoded);
        mHaveArmies = true;
      } else {
        ++mStats.armyFailures;
      }
    }
    // Grid lane: the view's intel grids, each a delta against the copy this client holds.
    if (!view.grids.empty()) {
      SCFA_PROFILE_ZONE_NAMED("Apply::Grids");
      ++mStats.gridLanes;
      wire::BitReader reader(view.grids);
      if (!wire::DecodeGridLane(reader, mGrids)) {
        ++mStats.gridFailures;
      }
    }
    // Pose lane (plan WP8.1): the bones the rebuilder puts on the units' client poses.
    mPoses.clear();
    if (view.hasPoses) {
      SCFA_PROFILE_ZONE_NAMED("Apply::Poses");
      ++mStats.poseLanes;
      mStats.poseBytes += view.poses.size();
      wire::BitReader reader(view.poses);
      if (!wire::DecodePoseLane(reader, mPoses)) {
        ++mStats.poseFailures;
        mPoses.clear();
      }
    }
    mRebuilder->SetPoseLane(view.hasPoses ? &mPoses : nullptr);
    // Plan WP9.3: an emitter placed at an entity may name one this view removes; the ids shown before it answer that.
    mPreviousIds.clear();
    if (const wire::SViewFrame* const shown = mRebuilder->Baseline(); shown != nullptr && !view.effects.empty()) {
      mPreviousIds.reserve(shown->entities.size());
      for (const wire::SEntityRecord& record : shown->entities) {
        mPreviousIds.push_back(record.id);
      }
    }
    const auto recycle = [&](wire::SViewFrame&& frame) {
      if (frame.entities.capacity() != 0u && mDecoder->spareFrames.size() < SAsyncDecoder::kMaxSpareFrames) {
        mDecoder->spareFrames.push_back(std::move(frame));
      }
    };
    bool mergedOk = false;
    bool recycledMerged = false;
    mDecodeMs = 0.0;
    mAsyncHeld.reset();
    if (mDecoder) {
      SCFA_PROFILE_ZONE_NAMED("Apply::WaitDecode");
      std::unique_lock<std::mutex> lock(mDecoder->mutex);
      for (;;) {
        mDecoder->resultReady.wait(lock, [this] {
          return !mDecoder->results.empty() || (mDecoder->jobs.empty() && !mDecoder->busy);
        });
        if (mDecoder->results.empty()) {
          break;
        }
        // Leave newer beats queued so an out-of-order/unqueued `Apply` cannot discard valid pending work.
        if (mDecoder->results.front().beat > view.beat) {
          break;
        }
        SAsyncDecoder::SResult result = std::move(mDecoder->results.front());
        mDecoder->results.pop_front();
        mAsyncBlipsLeftOut = result.blipsLeftOut;
        if (result.beat == view.beat) {
          recycle(std::move(mMerged));
          mMerged = std::move(result.merged);
          mergedOk = result.ok;
          recycledMerged = true;
          mDecodeMs = result.decodeMs;
          mAsyncHeld = result.held;
          break;
        }
        recycle(std::move(result.merged));
      }
    } else {
      SCFA_PROFILE_ZONE_NAMED("Apply::MergeDecode");
      mergedOk = mMerger.Decode(view.own, view.team, mCodec, mMerged);
    }
    bool applied = false;
    if (mergedOk) {
      SCFA_PROFILE_ZONE_NAMED("Apply::SwapInFrame");
      applied = mRebuilder->SwapInFrame(mMerged, view.own.size() + view.team.size(), packet);
    }
    if (recycledMerged && mDecoder) {
      // `SwapInFrame` swapped `mMerged` with `mShown`, so `mMerged` now holds the old frame buffer: reuse it.
      const std::lock_guard<std::mutex> lock(mDecoder->mutex);
      recycle(std::move(mMerged));
      mMerged = {};
    }
    mRebuilder->SetPoseLane(nullptr);
    if (!applied) {
      ++mStats.frameFailures;
      return false;
    }
    ++mStats.applied;
    if (mFrameApplied) {
      SCFA_PROFILE_ZONE_NAMED("Apply::FrameApplied");
      mFrameApplied(view, packet);
    }
    // The effects lane, after the frames whose entities it names. A view whose own frame came against nothing is
    // whole: the server takes this client to hold no effect then.
    const bool whole = wire::PeekFrameBaseline(view.own) == wire::kNoBaseline;
    if (mHosted) {
      SCFA_PROFILE_ZONE_NAMED("Apply::EffectsBeginBeat");
      // Plan WP9.3: the entities hosted effects follow, as this frame left them, before the lane's ops.
      mHosted->BeginBeat(static_cast<std::uint32_t>(packet.mCurTick), view.beat, packet.mFocusArmy, mGrids);
    }
    {
      SCFA_PROFILE_ZONE_NAMED("Apply::EffectsApply");
      if (!mEffects->Apply(view.effects, whole, view.movement)) {
        ++mStats.effectFailures;
      }
    }
    if (mHosted) {
      SCFA_PROFILE_ZONE_NAMED("Apply::EffectsEndBeat");
      // One tick of every effect, as the sim's manager ticks once a beat; its particles go with this view's packet.
      mHosted->EndBeat(&packet);
    }
    // Plan WP5.14: the beat's command records into the packet's command lists. `DoBeat` makes the helpers from the
    // descriptors before the units' updates resolve their queues, as a lockstep sim's beat does; the applier drops (and
    // counts) any record of a command this client wasn't sent.
    mStats.commandBytes += view.commands.size();
    {
      SCFA_PROFILE_ZONE_NAMED("Apply::Commands");
      (void)mCommands->Apply(view.commands, packet);
    }
    {
      SCFA_PROFILE_ZONE_NAMED("Apply::DecalsAndSounds");
      ApplyDecalsAndSounds(view, packet);
    }
    return true;
  }

  CServerViewClient::~CServerViewClient()
  {
    StopDecoder();
    for (const auto& [id, sound] : mLoops) {
      (void)sound->Destroy(1u);
    }
    for (const auto& [beat, sound] : mStoppedLoops) {
      (void)sound->Destroy(1u);
    }
  }

  void CServerViewClient::ApplyDecalsAndSounds(
    const SViewMessage& view,
    moho::SSyncData& packet
  )
  {
    const auto name = [this](const std::uint32_t id) {
      const std::string* const found = mTables != nullptr ? mTables->Names().Find(id) : nullptr;
      if (found == nullptr) {
        ++mStats.decalSoundFailures;
        return fa::string();
      }
      return fa::string(found->c_str());
    };
    wire::SDecalLane decals;
    if (!wire::DecodeDecalLane(view.decals, decals)) {
      ++mStats.decalSoundFailures;
    } else if (!decals.Empty()) {
      std::vector<std::uint32_t> removed;
      std::vector<const wire::SDecalRecord*> added;
      mDecals.Apply(decals, removed, added);
      for (const std::uint32_t object : removed) {
        packet.mRemoveDecals.push_back(object);
      }
      for (const wire::SDecalRecord* const record : added) {
        moho::SDecalInfo info;
        info.mPos = moho::math::Vector3f(record->position[0], record->position[1], record->position[2]);
        info.mSize = moho::math::Vector3f(record->size[0], record->size[1], record->size[2]);
        info.mRot = moho::math::Vector3f(record->rotation[0], record->rotation[1], record->rotation[2]);
        info.mTexName1 = name(record->texture1);
        info.mTexName2 = name(record->texture2);
        info.mType = name(record->type);
        info.mIsSplat = record->splat ? 1u : 0u;
        info.mLODParam = record->lod;
        // The sim's end tick (0: none), which the session's tick runs on the clock of (GameTick.h). One not later than
        // this client's tick (an older server's game joined again, its clock ahead) is left out: the lane's removal
        // ends the mark.
        info.mStartTick = static_cast<std::int64_t>(record->startTick) > packet.mCurTick ? record->startTick : 0u;
        info.mObj = record->object;
        info.mArmy = record->army;
        info.mFidelity = record->fidelity;
        packet.mAddDecals.push_back(info);
        mStats.splatsAdded += record->splat ? 1u : 0u;
      }
      mStats.decalsRemoved += removed.size();
      mStats.decalsAdded += added.size();
    }

    // Loops stopped long enough ago that no beat still queued names them.
    constexpr std::uint32_t kStoppedLoopBeats = 300;
    std::erase_if(mStoppedLoops, [&view](const std::pair<std::uint32_t, moho::HSound*>& stopped) {
      if (view.beat - stopped.first < kStoppedLoopBeats) {
        return false;
      }
      (void)stopped.second->Destroy(1u);
      return true;
    });
    wire::SSoundLane sounds;
    if (!wire::DecodeSoundLane(view.sounds, sounds)) {
      ++mStats.decalSoundFailures;
      return;
    }
    const auto stop = [this, &packet, &view](const std::uint32_t id) {
      const auto loop = mLoops.find(id);
      if (loop == mLoops.end()) {
        return;
      }
      moho::SAudioRequest request{};
      request.layer = static_cast<moho::ELayer>(0);
      request.sound = loop->second;
      request.requestType = moho::EAudioRequestType::StopLoop;
      packet.mAudioRequests.PushBack(request);
      mStoppedLoops.emplace_back(view.beat, loop->second);
      mLoops.erase(loop);
    };
    if (sounds.whole) {
      std::vector<std::uint32_t> held;
      held.reserve(mLoops.size());
      for (const auto& [id, sound] : mLoops) {
        held.push_back(id);
      }
      for (const std::uint32_t id : held) {
        stop(id);
      }
    }
    for (const std::uint32_t id : sounds.loopStops) {
      stop(id);
    }
    for (const wire::SLoopStart& start : sounds.loopStarts) {
      moho::CSndParams* const params = mRebuilder->ResolveSound(start.sound);
      if (params == nullptr || mLoops.contains(start.loop)) {
        ++mStats.decalSoundFailures;
        continue;
      }
      auto* const sound = new moho::HSound(params);
      mLoops.emplace(start.loop, sound);
      moho::SAudioRequest request{};
      request.layer = static_cast<moho::ELayer>(0);
      request.params = params;
      request.sound = sound;
      request.requestType = moho::EAudioRequestType::StartLoop;
      packet.mAudioRequests.PushBack(request);
      ++mStats.loopStarts;
    }
    for (const wire::SOneShotSound& oneShot : sounds.oneShots) {
      moho::CSndParams* const params = mRebuilder->ResolveSound(oneShot.sound);
      if (params == nullptr) {
        ++mStats.decalSoundFailures;
        continue;
      }
      moho::SAudioRequest request{};
      request.position = moho::math::Vector3f(oneShot.position[0], oneShot.position[1], oneShot.position[2]);
      request.layer = static_cast<moho::ELayer>(oneShot.layer);
      request.params = params;
      request.sound = nullptr;
      request.requestType = moho::EAudioRequestType::EntitySound;
      packet.mAudioRequests.PushBack(request);
      ++mStats.oneShots;
    }
  }

  void CServerViewClient::HostEffects(
    moho::RRuleGameRules& rules,
    SEffectHostWorld world
  )
  {
    mRebuilder->KeepRemoved(true); // an impact placed at an entity this view removed reads its last state
    mHosted = std::make_unique<CClientEffects>(rules, *mRebuilder, [this](const std::int32_t id, const bool orRemoved) {
      return HoldsEntity(id, orRemoved);
    }, std::move(world));
    mEffects = std::make_unique<CEffectLaneApplier>(*mHosted); // effects end by themselves: no horizon
    mHosted->SetEndedHandler([this](const std::uint32_t id) {
      mEffects->Ended(id);
    });
    mHosted->SetLead(mEffectLead);
  }

  void CServerViewClient::SetEffectLead(
    CClientEffects::LeadFn lead
  )
  {
    mEffectLead = std::move(lead);
    if (mHosted) {
      mHosted->SetLead(mEffectLead);
    }
  }
} // namespace scfa::remote::client
