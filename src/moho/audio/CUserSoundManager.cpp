// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/lua/CScrLuaInitForm.h"
#include "moho/audio/CUserSoundManager.h"
#include "moho/lua/CScrLuaObjectFactory.h"

#include <Windows.h>
#include <objbase.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

#include "scfa/core/utils/SharedPtrUtils.h"
#include "scfa/core/utils/Global.h"
#include "scfa/core/utils/Logging.h"
#include "lua/LuaObject.h"
#include "moho/audio/AudioEngine.h"
#include "moho/console/CConCommand.h"
#include "moho/entity/Entity.h"
#include "moho/lua/CScrLuaBinder.h"
#include "moho/misc/StartupHelpers.h"
#include "moho/misc/StatItem.h"
#include "moho/misc/Stats.h"
#include "moho/render/RCamManager.h"
#include "moho/render/camera/CameraImpl.h"
#include "moho/render/camera/VTransform.h"
#include "moho/sim/CWldSession.h"
#include "moho/sim/UserArmy.h"
#include "moho/entity/UserEntity.h"

namespace moho
{
  extern bool snd_SpewSound;
  extern bool snd_CheckDistance;
  extern bool snd_CheckLOS;
  extern int snd_index;

  float SND_GetGlobalFloat(std::uint16_t varIndex);
  void SND_SetGlobalFloat(std::uint16_t varIndex, float value);
  void SND_StopEntityLoop(SoundHandleRecord* record);
  void SND_DestroyEntityLoop(SoundHandleRecord* record);
  const char* func_SoundErrorCodeToMsg(int errorCode);
} // namespace moho

namespace
{
  using LoopNode = moho::TDatListItem<moho::HSound, void>;
  using LoopList = moho::TDatList<moho::HSound, void>;

  /**
   * XACTENGINE_E_INSTANCELIMITFAILTOPLAY: the cue's or its category's instance limit refused the play.
   */
  constexpr int kXactErrInstanceLimitFailToPlay = static_cast<int>(0x8AC70008u);
  constexpr int kCueStatePlaying = 16;
  constexpr int kCueStateStopped = 32;
  constexpr float kHalfPi = 1.5707964f;
  constexpr float kRadToDeg = 57.29578f;
  constexpr moho::ELayer kLayerSeabed = static_cast<moho::ELayer>(2);
  constexpr moho::ELayer kLayerSub = static_cast<moho::ELayer>(4);
  constexpr const char* kWorldCameraName = "WorldCamera";
  /**
   * Units, weapons, explosions, and ambience; not the interface, the music, or voices.
   */
  constexpr const char* kWorldCategory = "World";

  /**
   * Above this listener metric no entity loop is started.
   */
  constexpr float kEntityLoopListenerCutoff = 200.0f;
  constexpr const char* kAngleVariableName = "Angle";
  constexpr const char* kLuaExpectedArgsRangeWarning = "%s\n  accepts %d to %d arguments, but received %d";
  constexpr const char* kPlaySoundHelpText = "handle = PlaySound(sndParams,prepareOnly)";
  constexpr const char* kPauseSoundHelpText = "PauseSound(categoryString,bPause)";
  constexpr const char* kPauseVoiceHelpText = "PauseVoice(categoryString,bPause)";
  constexpr const char* kSoundIsPreparedHelpText = "bool = SoundIsPrepared(handle)";
  constexpr const char* kStartSoundHelpText = "StartSound(handle)";
  constexpr const char* kSetVolumeHelpText = "SetVolume(category, volume)";
  constexpr const char* kGetVolumeHelpText = "float GetVolume(category)";
  constexpr const char* kStopSoundHelpText = "StopSound(handle,[immediate=false])";
  constexpr const char* kStopAllSoundsHelpText = "StopAllSounds";
  constexpr const char* kDisableWorldSoundsHelpText = "DisableWorldSounds";
  constexpr const char* kEnableWorldSoundsHelpText = "EnableWorldSounds";
  constexpr const char* kPlayTutorialVOHelpText = "PlayTutorialVO(params)";
  constexpr const char* kPlayVoiceHelpText = "PlayVoice(params,duck)";
  constexpr const char* kCueStateQueryFailedWarning = "SND: IXACTCUE::GetState did not succeed.";
  constexpr std::int32_t kCueStateStoppedBit = 0x02;

  /**
   * Whether the active session is over and its sounds are to fade out (snd_GameOverFade). A replay that seeks back is
   * not over any more.
   */
  [[nodiscard]] bool GameOverFadeWanted()
  {
    const moho::CWldSession* const session = moho::WLD_GetActiveSession();
    return moho::snd_GameOverFade > 0.0f && session != nullptr && session->IsGameOver != 0u;
  }

  moho::CUserSoundManager* gUserSoundManager = nullptr;
  moho::StatItem* gEngineStatSoundLimitedLoop = nullptr;
  moho::StatItem* gEngineStatSoundStartEntityLoop = nullptr;
  moho::StatItem* gEngineStatSoundStopEntityLoop = nullptr;
  moho::StatItem* gEngineStatSoundActiveEntityLoops = nullptr;
  moho::StatItem* gEngineStatSoundPendingDestroy = nullptr;

  /**
   * Returns one resolved sound-variable state lane.
   */
  [[nodiscard]] std::uint16_t ReadSndVarState(
    const moho::CSndVar& value
  ) noexcept
  {
    return value.mState;
  }

  /**
   * Returns one resolved bank id from a sound-parameter descriptor.
   */
  [[nodiscard]] std::uint16_t ReadSndParamsBankId(
    const moho::CSndParams& params
  ) noexcept
  {
    return params.mBankId;
  }

  /**
   * Returns one resolved cue id from a sound-parameter descriptor.
   */
  [[nodiscard]] std::uint16_t ReadSndParamsCueId(
    const moho::CSndParams& params
  ) noexcept
  {
    return params.mCueId;
  }

  /**
   * Returns one script-loop owner context pointer from a script sound handle.
   */
  [[nodiscard]] moho::CSndParams* ReadSoundLoopOwnerContext(
    moho::HSound& sound
  ) noexcept
  {
    return sound.mLoopOwnerContext;
  }

  /**
   * Writes one loop-cue pointer into a script sound handle and returns the
   * same handle.
   */
  [[nodiscard]] moho::HSound* WriteSoundLoopCue(
    moho::HSound* const sound,
    moho::IXACTCue* const cue
  ) noexcept
  {
    sound->mLoopCue = cue;
    return sound;
  }

  /**
   * Returns one loop-cue pointer from a script sound handle.
   */
  [[nodiscard]] moho::IXACTCue* ReadSoundLoopCue(
    moho::HSound& sound
  ) noexcept
  {
    return sound.mLoopCue;
  }

  /**
   * Returns one ducking-flag byte from a script sound handle.
   */
  [[nodiscard]] std::uint8_t ReadSoundAffectsDuckingFlag(
    const moho::HSound& sound
  ) noexcept
  {
    return sound.mAffectsDucking;
  }

  /**
   * Returns one RPC-loop variable pointer from a sound-parameter descriptor.
   */
  [[nodiscard]] moho::CSndVar* ReadSndParamsRpcLoopVariable(
    moho::CSndParams& params
  ) noexcept
  {
    return params.mRpcLoopVariable;
  }

  /**
   * Packs one `(bankId, cueId)` pair into a 32-bit lookup key.
   */
  [[nodiscard]] std::uint32_t PackSndBankCueKey(
    const std::uint16_t bankId,
    const std::uint16_t cueId
  ) noexcept
  {
    return static_cast<std::uint32_t>(cueId) | (static_cast<std::uint32_t>(bankId) << 16u);
  }

  /**
   * Destroys one loop cue attached to a script sound handle when present and
   * returns that cue pointer.
   */
  [[nodiscard]] moho::IXACTCue* DestroySoundLoopCueIfPresent(
    moho::HSound& sound
  )
  {
    moho::IXACTCue* const cue = ReadSoundLoopCue(sound);
    if (cue != nullptr) {
      cue->Destroy();
    }
    return cue;
  }

  /**
   * Queries the loop cue state for one script sound handle and returns true when cue state does not carry the stopped
   * bit; null cues are treated as prepared.
   */
  [[nodiscard]] bool SoundHandleCueIsPrepared(
    moho::HSound* const sound
  )
  {
    std::int32_t cueState = 0;
    moho::IXACTCue* const cue = (sound != nullptr) ? ReadSoundLoopCue(*sound) : nullptr;
    if (cue == nullptr) {
      return true;
    }

    if (cue->GetState(&cueState) >= 0) {
      return (cueState & kCueStateStoppedBit) == 0;
    }

    scfa::Warnf(kCueStateQueryFailedWarning);
    return false;
  }

  void EnsureSoundCounterStat(moho::StatItem*& slot, const char* statPath);

  /**
   * Binds cue/owner lanes for one active sound-handle slot, inserts the
   * tracked entity id into that slot tree, and increments active-loop stats.
   */
  void BindSoundHandleRecord(
    moho::SoundHandleRecord* const record,
    moho::IXACTCue* const cue,
    const std::int32_t loopIndex,
    moho::HSndEntityLoop* const ownerHandle,
    const std::int32_t entityId
  )
  {
    if (record == nullptr) {
      return;
    }

    record->mLoopIndex = loopIndex;
    (void)record->mTrackedEntities.insert(entityId);
    record->mCue = cue;
    record->mAngleVariableIndex = cue != nullptr ? cue->GetVariableIndex(kAngleVariableName) : 0xFFFFu;

    record->mLoop.Set(ownerHandle);

    if (ownerHandle != nullptr) {
      record->mParams = ownerHandle->mParams;
      ownerHandle->mLoopIndex = loopIndex;
    } else {
      record->mParams = nullptr;
    }

    EnsureSoundCounterStat(gEngineStatSoundActiveEntityLoops, "Sound_ActiveEntityLoops");
    if (gEngineStatSoundActiveEntityLoops != nullptr) {
      (void)gEngineStatSoundActiveEntityLoops->AddPrimaryBits(1);
    }
  }

  /**
   * Returns one reusable loop-handle id from the free-id bitset, or allocates
   * the next monotonic id when the free-id set is empty.
   */
  [[nodiscard]] std::uint32_t AcquireSoundHandleIndex(
    moho::SoundHandleIdPool* const idPool
  )
  {
    if (idPool == nullptr) {
      return 0u;
    }

    if (idPool->mFreeIds.Count() == 0u) {
      const std::uint32_t next = idPool->mNextId;
      idPool->mNextId = next + 1u;
      return next;
    }

    const std::uint32_t next = idPool->mFreeIds.GetNext(0xFFFFFFFFu);
    (void)idPool->mFreeIds.Remove(next);
    return next;
  }

  moho::HSound* LoopOwnerFromNode(
    LoopNode* node
  )
  {
    return LoopList::owner_from_member_node<moho::HSound, &moho::HSound::mSimLoopLink>(node);
  }

  /**
   * Added in our engine implementation: the engine each script sound handle's cue plays on
   * (CUserSoundManager::CreateScriptSound). Only the user thread, which plays and releases script
   * sounds, uses it; never destroyed, as a manager may outlive static destruction.
   */
  using PlaybackEngineMap = std::unordered_map<const moho::HSound*, std::weak_ptr<moho::AudioEngine>>;

  [[nodiscard]] PlaybackEngineMap& PlaybackEngines()
  {
    static auto* const engines = new PlaybackEngineMap();
    return *engines;
  }

  struct ScriptSoundPlayback
  {
    std::shared_ptr<moho::AudioEngine> engine;
    /**
     * The handle has a cue but its engine has none left: it was shut down (AudioSetLanguage)
     * or is gone, and its cues went with it.
     */
    bool orphaned = false;
  };

  /**
   * Added in our engine implementation: the engine to ask whether a script sound handle's cue has
   * finished, the one it plays on.
   */
  [[nodiscard]] ScriptSoundPlayback ScriptSoundEngine(
    const moho::HSound& sound
  )
  {
    ScriptSoundPlayback playback;
    if (const auto found = PlaybackEngines().find(&sound); found != PlaybackEngines().end()) {
      playback.engine = found->second.lock();
    }
    playback.orphaned = sound.mLoopCue != nullptr && (playback.engine == nullptr || playback.engine->mImpl == nullptr);
    return playback;
  }

  /**
   * Added in our engine implementation: an orphaned handle's cue went with its engine, so it is neither stopped nor
   * destroyed through FACT or XACT.
   */
  void DestroyOrphanedCue(
    [[maybe_unused]] moho::IXACTCue* const cue
  )
  {
#if SCFA_PLATFORM_WINDOWS
    (void)cue->Destroy();
#endif
  }

  bool IsSndVarReady(
    const moho::CSndVar& value
  )
  {
    if (value.mResolved != 0u) {
      return ReadSndVarState(value) != 0xFFFFu;
    }
    return value.DoResolve();
  }

  bool ParamsHasResolvedEngine(
    const moho::CSndParams& params
  )
  {
    std::shared_ptr<moho::AudioEngine> resolvedEngine;
    return params.GetEngine(&resolvedEngine)->get() != nullptr;
  }

  void StopAndDestroyCue(
    moho::IXACTCue* cue
  )
  {
    cue->Stop(1);
    cue->Destroy();
  }

  void WarnCuePlayFailure(
    const int xactResult,
    const std::uint16_t cueId,
    const std::uint16_t bankId,
    const fa::string& bankName
  )
  {
    if (xactResult >= 0 || xactResult == kXactErrInstanceLimitFailToPlay) {
      return;
    }

    const char* const xactMessage = moho::func_SoundErrorCodeToMsg(xactResult);
    scfa::Warnf("SND: Failed to play cue %i on bank %i [%s]\nXACT: %s", cueId, bankId, bankName.c_str(), xactMessage);
  }

  void EnsureSoundCounterStat(
    moho::StatItem*& slot,
    const char* const statPath
  )
  {
    if (slot != nullptr) {
      return;
    }

    moho::EngineStats* const engineStats = moho::GetEngineStats();
    if (engineStats == nullptr) {
      return;
    }

    slot = engineStats->GetIntItem(statPath);
    if (slot != nullptr) {
      (void)slot->Release(0);
    }
  }

  void StoreSoundCounter(
    moho::StatItem* const slot,
    const std::int32_t value
  )
  {
    if (slot == nullptr) {
      return;
    }

    slot->StorePrimaryBits(value);
  }

  /**
   * The cue's `Angle` variable: degrees between straight down from the listener and the emitter (0 = right under the
   * camera, 90 = on the horizon). Both callers call `COORDS_Pitch` on `emitter - listener`, which reads Y as up.
   */
  [[nodiscard]] float ComputeCueAngleDegrees(
    const moho::math::Vector3f& worldPos,
    const moho::math::Vector3f& listenerPos
  )
  {
    const moho::math::Vector3f delta{
      worldPos.x - listenerPos.x,
      worldPos.y - listenerPos.y,
      worldPos.z - listenerPos.z,
    };
    return (kHalfPi - moho::COORDS_Pitch(delta)) * kRadToDeg;
  }

  [[nodiscard]] moho::UserEntity* FindUserSessionEntityById(
    moho::CWldSession* const session,
    const std::int32_t entityId
  ) noexcept
  {
    if (session == nullptr) {
      return nullptr;
    }

    return session->LookupEntityId(entityId);
  }

  /**
   * Resolves one representative entity from the loop's tracked-entity set, updates cue 3D emitter placement from
   * interpolated entity transform, and writes optional angle variable when configured.
   */
  void UpdateEntityLoopSpatialization(
    moho::SoundHandleRecord* const record,
    moho::AudioEngine* const engine,
    const float interpolationAlpha
  )
  {
    if (record == nullptr || engine == nullptr || record->mTrackedEntities.empty()) {
      return;
    }

    // The first tracked entity spatialises the whole loop.
    const std::int32_t entityId = *record->mTrackedEntities.begin();

    moho::CWldSession* const session = moho::WLD_GetActiveSession();
    moho::UserEntity* const entity = FindUserSessionEntityById(session, entityId);
    if (entity == nullptr) {
      return;
    }

    (void)entity->GetInterpolatedTransform(0.0f);
    const moho::VTransform transform = entity->GetInterpolatedTransform(interpolationAlpha);
    const moho::math::Vector3f emitterPosition{transform.pos_.x, transform.pos_.y, transform.pos_.z};
    moho::AudioEngine::Calculate3D(&emitterPosition, engine, record->mCue);

    if (record->mAngleVariableIndex == 0xFFFFu || record->mCue == nullptr) {
      return;
    }

    const moho::VTransform listenerTransform = engine->GetListenerTransform();
    const float angleDegrees = ComputeCueAngleDegrees(emitterPosition, listenerTransform.pos_);
    (void)record->mCue->SetVariable(record->mAngleVariableIndex, angleDegrees);
  }

  /**
   * Layout of the 12-byte intrusive tree-node the original MSVC8-era
   * `fa::set<IXACTCue*>` allocates for each insertion.
   */
  struct PendingDestroyCueNodeLinks
  {
    void* leftOrValue;
    void* parent;
    void* right;
  };

  /**
   * Writes the three leading link pointers into an already-allocated 12-byte pending-destroy cue tree-node:
   * `{leftOrValue, parent, right}`.
   */
  PendingDestroyCueNodeLinks* StorePendingDestroyCueNodeLinks(
    PendingDestroyCueNodeLinks* const node,
    void* const leftOrValue,
    void* const parent,
    void* const right
  ) noexcept
  {
    if (node == nullptr) {
      return nullptr;
    }

    node->leftOrValue = leftOrValue;
    node->parent = parent;
    node->right = right;
    return node;
  }

  /**
   * Inserts one cue pointer into the pending-destroy set using the same node-layout contract the release binary records
   * via `StorePendingDestroyCueNodeLinks`.
   */
  void EnqueuePendingDestroyCue(
    fa::set<moho::IXACTCue*>& pendingCues,
    moho::IXACTCue* const cue
  )
  {
    PendingDestroyCueNodeLinks stagedLinks{};
    (void)StorePendingDestroyCueNodeLinks(&stagedLinks, cue, cue, nullptr);

    pendingCues.insert(cue);
  }

  [[nodiscard]] int DrainFinishedPendingCues(
    fa::set<moho::IXACTCue*>& pendingCues,
    moho::AudioEngine* const voiceEngine
  )
  {
    const bool canQueryCueState =
      voiceEngine != nullptr && voiceEngine->mImpl != nullptr && voiceEngine->mImpl->mInstance != nullptr;

    int pendingCount = 0;
    for (auto cueIt = pendingCues.begin(); cueIt != pendingCues.end();) {
      moho::IXACTCue* const cue = *cueIt;
      if (!canQueryCueState || cue == nullptr) {
        ++pendingCount;
        ++cueIt;
        continue;
      }

      std::int32_t cueState = 0;
      const int stateResult = cue->GetState(&cueState);
      if (stateResult < 0) {
        scfa::Warnf("SND: %s", moho::func_SoundErrorCodeToMsg(stateResult));
      }

      if (cueState == kCueStateStopped) {
        cue->Destroy();
        cueIt = pendingCues.erase(cueIt);
        continue;
      }

      ++pendingCount;
      ++cueIt;
    }

    return pendingCount;
  }
} // namespace

namespace moho
{
  /**
   * Initializes the free-id bitset runtime lanes and resets next-id to zero.
   */
  SoundHandleIdPool::SoundHandleIdPool()
    : mFreeIds()
    , mNextId(0u)
  {}

  /**
   * An idle slot; the angle index is left unwritten.
   */
  SoundHandleRecord::SoundHandleRecord()
    : mLoop()
    , mCue(nullptr)
    , mParams(nullptr)
    , mLoopIndex(-1)
    , mTrackedEntities()
    , mPlayingSeconds(0.0f)
  {}

  float snd_GameOverFade = 2.0f;
  TConVar<float> gTConVar_snd_GameOverFade(
    "snd_GameOverFade",
    "Seconds the world's sounds take to fade out once a game or replay is over (2, the default), or 0 to let them play "
    "on, as in the original.",
    &snd_GameOverFade
  );

  /**
   * Initializes user-audio runtime containers, cue vars, and the primary
   * voice engine.
   */
  CUserSoundManager::CUserSoundManager()
    : mRecentOneShotKeys()
    , mLoopHandleIdPool()
    , mSoundHandles()
    , mPendingDestroyCues()
    , mActiveLoops()
    , mAmbientEngine()
    , mTutorialEngine()
    , mVoiceEngine(AudioEngine::Create("/sounds"))
    , mCameraDistanceVar("CameraDistance")
    , mZoomPercentVar("ZoomPercent")
    , mCurrentCameraDistanceMetric(0.0f)
    , mWorldSoundsEnabled(1u)
    , mLanguageTag()
    , mDuckLengthVar("DuckLength")
    , mDuckVar("Duck")
    , mDuckMode(0)
    , mDuckElapsedSeconds(0.0f)
    , mActiveDuckingSounds(0)
  {
    mSoundHandles.resize(0x100u, SoundHandleRecord());
    snd_SpewSound = CFG_GetArgOption("/spewsound", 0, nullptr);
  }

  namespace
  {
    /**
     * The launcher's music. It outlives the UI's Lua state, which each start and end of the menu battle makes anew.
     */
    struct SLauncherMusicState
    {
      std::mutex lock;
      std::weak_ptr<moho::AudioEngine> engine;
      moho::IXACTCue* cue = nullptr;
      bool keepOnNextStop = false;
    };

    SLauncherMusicState& LauncherMusic()
    {
      static SLauncherMusicState state;
      return state;
    }

    void StopLauncherMusicLocked(
      SLauncherMusicState& state
    )
    {
      if (state.cue != nullptr) {
        if (!state.engine.expired()) {
          state.cue->Stop(1);
          state.cue->Destroy();
        }
        state.cue = nullptr;
      }
      state.engine.reset();
      state.keepOnNextStop = false;
    }
  } // namespace

  /**
   * Nothing of its own: the members go in reverse order, the duck and camera `CSndVar`s, the language tag, the three
   * engines, `mActiveLoops`, `mListenerArmy`, `mPendingDestroyCues`.
   */
  CUserSoundManager::~CUserSoundManager()
  {
    moho::SND_SetMusicKeepAlive(false);
    SLauncherMusicState& music = LauncherMusic();
    const std::lock_guard<std::mutex> guard(music.lock);
    StopLauncherMusicLocked(music);
  }

  bool snd_CreateEarly = true;

  TConVar<bool> gTConVar_snd_CreateEarly(
    "snd_CreateEarly",
    "Build the audio engine on a helper thread while the window and graphics device are created (1, the default), or "
    "on the main thread when the user scripts first need it (0). Read at startup, before /con: /nosndearly sets 0.",
    &snd_CreateEarly
  );

  namespace
  {
    /**
     * Added in our engine implementation (snd_CreateEarly): the build USER_StartSoundEarly started,
     * and the work queued for it. Never destroyed: a builder still joinable at exit would terminate
     * the process.
     */
    struct SEarlySound
    {
      std::mutex lock;
      std::mutex joinLock; // one thread joins the builder; the builder never takes it
      std::thread builder;
      bool accepting = false; // USER_WithSound queues work for the builder
      std::vector<std::function<void(IUserSoundManager*)>> queued;
    };

    SEarlySound& EarlySound()
    {
      static auto* const early = new SEarlySound();
      return *early;
    }

    std::atomic<bool> gEarlySoundPending{false}; // the builder has not been joined
    thread_local bool tBuildingSound = false;
  } // namespace

  void USER_StartSoundEarly()
  {
    SEarlySound& early = EarlySound();
    const std::lock_guard<std::mutex> guard(early.lock);
    if (CFG_GetArgOption("/nosndearly", 0, nullptr)) {
      snd_CreateEarly = false;
    }
    if (!snd_CreateEarly || gUserSoundManager != nullptr || gEarlySoundPending.load()) {
      return;
    }
    early.accepting = true;
    gEarlySoundPending = true;
    early.builder = std::thread([&early] {
      scfa::SetThreadName(0xFFFFFFFFu, "Sound init");
      // The XACT engine is a free-threaded ("Both") COM object, made here in the process's
      // multithreaded apartment. The thread ends without CoUninitialize, so its hold keeps the
      // apartment up after it, for as long as the engines are used.
      (void)::CoInitializeEx(nullptr, COINIT_MULTITHREADED);
      tBuildingSound = true;
      IUserSoundManager* manager = nullptr;
      try {
        manager = USER_GetSound();
      } catch (const std::exception& error) {
        scfa::Warnf("SND: building the sound manager failed: %s", error.what());
      } catch (...) {
        scfa::Warnf("SND: building the sound manager failed");
      }
      for (;;) {
        std::vector<std::function<void(IUserSoundManager*)>> work;
        {
          const std::lock_guard<std::mutex> workGuard(early.lock);
          if (early.queued.empty()) {
            early.accepting = false;
            break;
          }
          work.swap(early.queued);
        }
        for (const auto& item : work) {
          try {
            item(manager);
          } catch (const std::exception& error) {
            scfa::Warnf("SND: %s", error.what());
          } catch (...) {
            scfa::Warnf("SND: queued sound work failed");
          }
        }
      }
    });
  }

  void USER_FinishSoundEarly()
  {
    if (!gEarlySoundPending.load() || tBuildingSound) {
      return;
    }
    SEarlySound& early = EarlySound();
    const std::lock_guard<std::mutex> guard(early.joinLock);
    if (early.builder.joinable()) {
      early.builder.join();
    }
    gEarlySoundPending = false;
  }

  bool USER_SoundBuildPending()
  {
    return gEarlySoundPending.load(std::memory_order_acquire);
  }

  void USER_WithSound(
    std::function<void(IUserSoundManager*)> work
  )
  {
    {
      SEarlySound& early = EarlySound();
      const std::lock_guard<std::mutex> guard(early.lock);
      if (early.accepting && !tBuildingSound) {
        early.queued.push_back(std::move(work));
        return;
      }
    }
    work(USER_GetSound());
  }

  void USER_OpenNewSoundBanks()
  {
    USER_WithSound([](IUserSoundManager* const sound) {
      auto* const userSound = static_cast<CUserSoundManager*>(sound);
      if (userSound == nullptr) {
        return;
      }
      if (AudioEngine* const engine = userSound->mVoiceEngine.get(); engine != nullptr) {
        engine->LoadNewBanks("/sounds");
      }
      // The voices, as AudioSetLanguage opened them; it does nothing when it is asked for the same language again.
      const fa::string voices = scfa::STR_Printf("/sounds/voice/%s", userSound->mLanguageTag.c_str());
      if (AudioEngine* const engine = userSound->mTutorialEngine.get(); engine != nullptr) {
        engine->LoadNewBanks(voices.c_str());
      }
      if (AudioEngine* const engine = userSound->mAmbientEngine.get(); engine != nullptr) {
        engine->LoadNewBanks((voices + "/tutorials").c_str());
      }
    });
  }

  /**
   * Returns the process-global user sound manager and lazily creates it.
   */
  IUserSoundManager* USER_GetSound()
  {
    if (gEarlySoundPending.load(std::memory_order_acquire) && !tBuildingSound) {
      USER_FinishSoundEarly();
    }
    if (gUserSoundManager == nullptr) {
      CUserSoundManager* const created = new CUserSoundManager();
      if (created != gUserSoundManager) {
        CUserSoundManager* const previous = gUserSoundManager;
        if (previous != nullptr) {
          previous->~CUserSoundManager();
          operator delete(previous);
        }
      }
      gUserSoundManager = created;
    }

    return gUserSoundManager;
  }

  /**
   * Stops one active entity-loop cue when it is not currently in the playing
   * state, with optional debug spew.
   */
  void SND_StopEntityLoop(
    SoundHandleRecord* const record
  )
  {
    if (record == nullptr || record->mCue == nullptr) {
      return;
    }

    std::int32_t cueState = 0;
    record->mCue->GetState(&cueState);
    if (cueState == kCueStatePlaying) {
      return;
    }

    if (snd_SpewSound) {
      scfa::Debugf(
        "SND: StopEntityLoop[Cue name: %s] [Bank name: %s]",
        record->mParams->mCue.c_str(),
        record->mParams->mBank.c_str()
      );
    }

    record->mCue->Stop(0);
  }

  /**
   * Destroys one entity-loop cue handle, unlinks owner-chain state, returns loop index to free-id pool, clears
   * per-record entity-set tree lanes, and decrements `Sound_ActiveEntityLoops` stat.
   */
  void SND_DestroyEntityLoop(
    SoundHandleRecord* const record
  )
  {
    if (record == nullptr) {
      return;
    }

    if (snd_SpewSound && record->mParams != nullptr) {
      scfa::Debugf(
        "SND: DestroyEntityLoop    [Cue name: %s] [Bank name: %s] %i",
        record->mParams->mCue.c_str(),
        record->mParams->mBank.c_str(),
        snd_index
      );
    }

    if (record->mCue != nullptr) {
      (void)record->mCue->Destroy();
      record->mCue = nullptr;
    }

    if (HSndEntityLoop* const loop = record->mLoop.GetObjectPtr(); loop != nullptr) {
      loop->mLoopIndex = -1;
    }
    record->mLoop.UnlinkFromOwnerChain();

    if (gUserSoundManager != nullptr && record->mLoopIndex >= 0) {
      (void)gUserSoundManager->mLoopHandleIdPool.mFreeIds.Add(static_cast<std::uint32_t>(record->mLoopIndex));
    }
    record->mLoopIndex = -1;
    record->mParams = nullptr;

    record->mTrackedEntities.clear();

    record->mPlayingSeconds = 0.0f;

    if (gEngineStatSoundActiveEntityLoops == nullptr) {
      EngineStats* const engineStats = GetEngineStats();
      if (engineStats != nullptr) {
        gEngineStatSoundActiveEntityLoops = engineStats->GetIntItem("Sound_ActiveEntityLoops");
        if (gEngineStatSoundActiveEntityLoops != nullptr) {
          (void)gEngineStatSoundActiveEntityLoops->Release(0);
        }
      }
    }

    if (gEngineStatSoundActiveEntityLoops != nullptr) {
      (void)gEngineStatSoundActiveEntityLoops->AddPrimaryBits(-1);
    }
  }

  /**
   * Destroys one entity-loop record when its cue is in stopped state, or
   * updates per-record playing-seconds when the cue remains in playing state.
   */
  int UpdateEntityLoopPlayingSecondsOrDestroy(
    SoundHandleRecord* const record,
    AudioEngine* const voiceEngine,
    const float frameSeconds
  )
  {
    if (record == nullptr || voiceEngine == nullptr || record->mCue == nullptr) {
      return 0;
    }

    if (voiceEngine->IsStopped(record->mCue)) {
      SND_DestroyEntityLoop(record);
      return 0;
    }

    std::int32_t cueState = 0;
    const int getStateResult = record->mCue->GetState(&cueState);
    if (cueState == kCueStatePlaying) {
      record->mPlayingSeconds += frameSeconds;
    }

    return getStateResult;
  }

  /**
   * Consumes audio requests, updates camera-linked global sound vars, plays one-shot/loop cues, and schedules transient
   * cues for deferred destroy.
   */
  void CUserSoundManager::UpdateSoundRequests(
    const scfa::fastvector<SAudioRequest>& requests
  )
  {
    EnsureSoundCounterStat(gEngineStatSoundLimitedLoop, "Sound_LimitedLoop");
    EnsureSoundCounterStat(gEngineStatSoundStartEntityLoop, "Sound_StartEntityLoop");
    EnsureSoundCounterStat(gEngineStatSoundStopEntityLoop, "Sound_StopEntityLoop");
    StoreSoundCounter(gEngineStatSoundLimitedLoop, 0);
    StoreSoundCounter(gEngineStatSoundStartEntityLoop, 0);
    StoreSoundCounter(gEngineStatSoundStopEntityLoop, 0);

    // Added in our engine implementation: a beat after the game's end (a single step, another focus army) would start
    // the loops near the camera again, and no later beat would stop them.
    if (mWorldSoundsEnabled == 0u || GameOverFadeWanted()) {
      return;
    }

    mRecentOneShotKeys.Clear();

    CameraImpl* worldCamera = nullptr;
    if (RCamManager* const camManager = CAM_GetManager(); camManager != nullptr) {
      worldCamera = camManager->GetCamera(kWorldCameraName);
      if (CameraImpl* const camera = worldCamera; camera != nullptr) {
        if (IsSndVarReady(mCameraDistanceVar)) {
          const float lodMetric = camera->LODMetric(camera->CameraGetOffset());
          if (lodMetric != mCurrentCameraDistanceMetric) {
            mCurrentCameraDistanceMetric = lodMetric;
            SND_SetGlobalFloat(mCameraDistanceVar.mState, lodMetric);
          }
        }

        if (IsSndVarReady(mZoomPercentVar)) {
          const float maxZoom = camera->GetMaxZoom();
          if (maxZoom > 0.0f) {
            const float zoomPercent = (camera->CameraGetTargetZoom() / maxZoom) * 100.0f;
            SND_SetGlobalFloat(mZoomPercentVar.mState, zoomPercent);
          }
        }
      }
    }

    AudioEngine* const voiceEngine = mVoiceEngine.get();
    const std::size_t requestCount = requests.Size();
    for (std::size_t requestIndex = 0; requestIndex < requestCount; ++requestIndex) {
      const SAudioRequest& request = requests.start_[requestIndex];

      switch (request.requestType) {
      case EAudioRequestType::StartLoop: {
        HSound* const sound = request.sound;
        CSndParams* params = request.params;
        if (params == nullptr && sound != nullptr) {
          params = ReadSoundLoopOwnerContext(*sound);
        }

        if (sound == nullptr || params == nullptr || voiceEngine == nullptr) {
          break;
        }
        if (!ParamsHasResolvedEngine(*params)) {
          break;
        }

        IXACTCue* cue = nullptr;
        if (
          AudioEngine::Play(ReadSndParamsBankId(*params), &cue, voiceEngine, ReadSndParamsCueId(*params), 0) >= 0 &&
          cue != nullptr
        ) {
          (void)WriteSoundLoopCue(sound, cue);
          AudioEngine::Calculate3D(&request.position, voiceEngine, cue);
        }
        break;
      }

      case EAudioRequestType::StopLoop: {
        HSound* const sound = request.sound;
        IXACTCue* const cue = sound != nullptr ? ReadSoundLoopCue(*sound) : nullptr;
        if (cue == nullptr) {
          scfa::Warnf("SND: No cue given for the stop loop request.");
          break;
        }

        cue->Stop(0);
        EnqueuePendingDestroyCue(mPendingDestroyCues, cue);
        break;
      }

      case EAudioRequestType::EntitySound: {
        const CSndParams* const params = request.params;
        if (params == nullptr || voiceEngine == nullptr) {
          break;
        }
        if (!ParamsHasResolvedEngine(*params)) {
          break;
        }
        if (FilterSound(params, request.layer, &request.position) != EFilterType::Pass) {
          break;
        }

        const std::uint32_t cueKey = PackSndBankCueKey(ReadSndParamsBankId(*params), ReadSndParamsCueId(*params));

        bool seenCueKey = false;
        const std::size_t recentKeyCount = mRecentOneShotKeys.Size();
        for (std::size_t keyIndex = 0; keyIndex < recentKeyCount; ++keyIndex) {
          if (mRecentOneShotKeys.start_[keyIndex] == cueKey) {
            seenCueKey = true;
            break;
          }
        }
        if (seenCueKey) {
          break;
        }

        mRecentOneShotKeys.PushBack(cueKey);

        if (snd_SpewSound) {
          scfa::Debugf(
            "SND: 1shot   [Cue name: %s] [Bank name: %s] %i", params->mCue.c_str(), params->mBank.c_str(), snd_index
          );
        }

        IXACTCue* cue = nullptr;
        if (
          AudioEngine::Play(ReadSndParamsBankId(*params), &cue, voiceEngine, ReadSndParamsCueId(*params), 0) < 0 ||
          cue == nullptr
        ) {
          break;
        }

        EnqueuePendingDestroyCue(mPendingDestroyCues, cue);
        AudioEngine::Calculate3D(&request.position, voiceEngine, cue);

        const std::uint16_t angleVariable = cue->GetVariableIndex(kAngleVariableName);
        if (angleVariable != 0xFFFFu) {
          const VTransform listenerTransform = voiceEngine->GetListenerTransform();
          const float angleDegrees = ComputeCueAngleDegrees(request.position, listenerTransform.pos_);
          cue->SetVariable(angleVariable, angleDegrees);
        }
        break;
      }

      default:
        break;
      }
    }

    // Second pass over the live handle table: every entity loop re-filters the
    // entities it is tracking and drops the ones the sound filter no longer
    // accepts.
    const std::size_t handleCount = mSoundHandles.Size();
    for (std::size_t handleIndex = 0; handleIndex < handleCount; ++handleIndex) {
      SoundHandleRecord& record = mSoundHandles.start_[handleIndex];
      if (record.mLoopIndex == -1) {
        continue;
      }

      moho::TrackedEntitySet& trackedSet = record.mTrackedEntities;
      const CSndVar* const rpcLoopVariable = ReadSndParamsRpcLoopVariable(*record.mParams);

      if (rpcLoopVariable == nullptr || rpcLoopVariable->mState == 0xFFFFu) {
        // Ambient (non-RPC) loop: the first tracked entity alone decides
        // whether the whole loop keeps playing.
        UserEntity* const entity = FindUserSessionEntityById(WLD_GetActiveSession(), *trackedSet.begin());
        const CSndParams* const ambientParams = entity != nullptr ? entity->mAmbientLoop.mParams : nullptr;

        EFilterType filterResult = EFilterType::Pass;
        if (ambientParams != nullptr && record.mParams == ambientParams) {
          filterResult = FilterSound(
            record.mParams,
            static_cast<ELayer>(entity->mVariableData.mLayerMask),
            &entity->mVariableData.mCurTransform.pos_
          );
          if (filterResult == EFilterType::Pass) {
            continue;
          }
        }

        EnsureSoundCounterStat(gEngineStatSoundStopEntityLoop, "Sound_StopEntityLoop");
        if (gEngineStatSoundStopEntityLoop != nullptr) {
          (void)gEngineStatSoundStopEntityLoop->AddPrimaryBits(1);
        }

        if (filterResult == EFilterType::DistanceCulled) {
          SND_DestroyEntityLoop(&record);
        } else {
          SND_StopEntityLoop(&record);
        }
        continue;
      }

      // RPC loop: each tracked entity is filtered on its own and culled from
      // the set individually.
      for (auto node = trackedSet.begin(); node != trackedSet.end();) {
        UserEntity* const entity = FindUserSessionEntityById(WLD_GetActiveSession(), *node);
        const HSndEntityLoop* const entityLoop = entity != nullptr ? entity->mRumbleLoopHandle : nullptr;

        const bool keepEntity = entityLoop != nullptr && record.mParams == entityLoop->mParams &&
          FilterSound(
            record.mParams,
            static_cast<ELayer>(entity->mVariableData.mLayerMask),
            &entity->mVariableData.mCurTransform.pos_
          ) == EFilterType::Pass;

        if (keepEntity) {
          ++node;
          continue;
        }

        if (entity != nullptr) {
          entity->mHasInitialUpdate = 0u;
        }

        if (StopRPCEntityLoop(&record)) {
          // That was the final tracked entity: the cue is stopped and the whole
          // tracked-entity set is released in one shot.
          trackedSet.clear();
          break;
        }

        node = trackedSet.erase(node);
      }
    }

    // Third pass: start the loops that are not playing yet. Nothing else in the
    // engine starts an entity's ambient or rumble loop, so without this pass
    // `StartEntityLoop` / `StartRPCEntityLoop` are never reached and no unit is
    // ever audible.
    //
    // The candidate set is whatever the world camera currently has in frustum
    // (`CacheCameraFrustumUnits` refreshes it a few times a second), walked as
    // weak references so an entity destroyed since the last refresh drops out on
    // its own, null slot and sentinel included.
    if (worldCamera == nullptr) {
      return;
    }
    // Added in our engine implementation: with snd_DistantSounds on, loops start at any zoom (the LOS
    // check still applies).
    if (snd_DistantSounds <= 0.0f && mCurrentCameraDistanceMetric > kEntityLoopListenerCutoff) {
      return;
    }

    for (const WeakPtr<UserEntity>& audible : worldCamera->GetAllSoundEntitiesInFrustum()) {
      UserEntity* const entity = audible.GetObjectPtr();
      if (entity == nullptr) {
        continue;
      }

      const auto layer = static_cast<ELayer>(entity->mVariableData.mLayerMask);
      const moho::math::Vector3f& position = entity->mVariableData.mCurTransform.pos_;

      // Ambient loop: the entity's own inline HSndEntityLoop, started once and
      // then held down by its mLoopIndex leaving -1.
      CSndParams* const ambientParams = entity->mAmbientLoop.mParams;
      if (
        ambientParams != nullptr && ParamsHasResolvedEngine(*ambientParams) && entity->mAmbientLoop.mLoopIndex == -1
      ) {
        if (FilterSound(ambientParams, layer, &position) == EFilterType::Pass) {
          const std::int32_t entityId = static_cast<std::int32_t>(entity->mParams.mEntityId);
          StartEntityLoop(entityId, &entity->mAmbientLoop);
        }
      }

      // Rumble loop: a shared handle, so the "already started for this entity"
      // latch lives on the entity instead, set right after the start
      // call and cleared by the cull pass above.
      HSndEntityLoop* const rumbleLoop = entity->mRumbleLoopHandle;
      CSndParams* const rumbleParams = rumbleLoop != nullptr ? rumbleLoop->mParams : nullptr;
      if (rumbleParams != nullptr && ParamsHasResolvedEngine(*rumbleParams) && entity->mHasInitialUpdate == 0u) {
        if (FilterSound(rumbleParams, layer, &position) == EFilterType::Pass) {
          const std::int32_t entityId = static_cast<std::int32_t>(entity->mParams.mEntityId);
          StartRPCEntityLoop(entityId, rumbleLoop);
          entity->mHasInitialUpdate = 1u;
        }
      }
    }
  }

  /**
   * Writes `(tracked_count - 1)` into the record RPC loop global variable and
   * stops the cue when this call removes the final tracked entity.
   */
  bool CUserSoundManager::StopRPCEntityLoop(
    SoundHandleRecord* const record
  )
  {
    const float trackedCountMinusOne =
      static_cast<float>(static_cast<std::int32_t>(record->mTrackedEntities.size()) - 1);
    SND_SetGlobalFloat(ReadSndParamsRpcLoopVariable(*record->mParams)->mState, trackedCountMinusOne);
    if (record->mTrackedEntities.size() != 1u) {
      return false;
    }

    SND_StopEntityLoop(record);
    return true;
  }

  /**
   * Starts one entity-loop cue, allocates/binds one sound-handle record, and
   * seeds initial 3D placement from the referenced entity.
   */
  void CUserSoundManager::StartEntityLoop(
    const std::int32_t& entityId,
    HSndEntityLoop* const loopHandle
  )
  {
    if (loopHandle == nullptr || loopHandle->mParams == nullptr) {
      return;
    }

    CSndParams* const params = loopHandle->mParams;
    AudioEngine* const voiceEngine = mVoiceEngine.get();
    if (voiceEngine == nullptr) {
      return;
    }

    IXACTCue* cue = nullptr;
    if (AudioEngine::Play(ReadSndParamsBankId(*params), &cue, voiceEngine, ReadSndParamsCueId(*params), 0) < 0) {
      EnsureSoundCounterStat(gEngineStatSoundLimitedLoop, "Sound_LimitedLoop");
      if (gEngineStatSoundLimitedLoop != nullptr) {
        (void)gEngineStatSoundLimitedLoop->AddPrimaryBits(1);
      }
      return;
    }

    EnsureSoundCounterStat(gEngineStatSoundStartEntityLoop, "Sound_StartEntityLoop");
    if (gEngineStatSoundStartEntityLoop != nullptr) {
      (void)gEngineStatSoundStartEntityLoop->AddPrimaryBits(1);
    }

    if (snd_SpewSound) {
      scfa::Debugf("SND: Loop    [Cue name: %s] [Bank name: %s]", params->mCue.c_str(), params->mBank.c_str());
    }

    std::uint32_t handleIndex = AcquireSoundHandleIndex(&mLoopHandleIdPool);
    if (handleIndex >= mSoundHandles.Size()) {
      scfa::Warnf("SND: Handle count passed MAX_SOUND_HANDLES [%i/%i]", handleIndex, 256);
      std::uint32_t expandedCount = static_cast<std::uint32_t>(mSoundHandles.Size()) + 128u;
      if (expandedCount <= handleIndex) {
        expandedCount = handleIndex + 1u;
      }
      mSoundHandles.resize(expandedCount, SoundHandleRecord());
    }

    SoundHandleRecord& record = mSoundHandles.start_[handleIndex];
    BindSoundHandleRecord(&record, cue, static_cast<std::int32_t>(handleIndex), loopHandle, entityId);
    UpdateEntityLoopSpatialization(&record, voiceEngine, 0.0f);
  }

  /**
   * Starts/reuses one RPC loop cue and writes tracked-entity count to the
   * RPC loop variable lane.
   */
  void CUserSoundManager::StartRPCEntityLoop(
    const std::int32_t& entityId,
    HSndEntityLoop* const loopHandle
  )
  {
    if (
      loopHandle == nullptr || loopHandle->mParams == nullptr ||
      ReadSndParamsRpcLoopVariable(*loopHandle->mParams) == nullptr
    ) {
      return;
    }

    CSndParams* const params = loopHandle->mParams;
    const std::uint16_t rpcLoopVariable = ReadSndParamsRpcLoopVariable(*params)->mState;

    if (loopHandle->mLoopIndex == -1) {
      IXACTCue* cue = nullptr;
      AudioEngine* const voiceEngine = mVoiceEngine.get();
      if (
        voiceEngine == nullptr ||
        AudioEngine::Play(ReadSndParamsBankId(*params), &cue, voiceEngine, ReadSndParamsCueId(*params), 0) < 0
      ) {
        return;
      }

      if (snd_SpewSound) {
        scfa::Debugf("SND: LoopRPC [Cue name: %s] [Bank name: %s]", params->mCue.c_str(), params->mBank.c_str());
      }

      std::uint32_t handleIndex = AcquireSoundHandleIndex(&mLoopHandleIdPool);
      if (handleIndex >= mSoundHandles.Size()) {
        scfa::Warnf("SND: Handle count passed MAX_SOUND_HANDLES [%i/%i]", handleIndex, 256);
        std::uint32_t expandedCount = static_cast<std::uint32_t>(mSoundHandles.Size()) + 128u;
        if (expandedCount <= handleIndex) {
          expandedCount = handleIndex + 1u;
        }
        mSoundHandles.resize(expandedCount, SoundHandleRecord());
      }

      SoundHandleRecord& record = mSoundHandles.start_[handleIndex];
      BindSoundHandleRecord(&record, cue, static_cast<std::int32_t>(handleIndex), loopHandle, entityId);
      SND_SetGlobalFloat(rpcLoopVariable, static_cast<float>(record.mTrackedEntities.size()));
      return;
    }

    if (loopHandle->mLoopIndex < 0 || static_cast<std::size_t>(loopHandle->mLoopIndex) >= mSoundHandles.Size()) {
      return;
    }

    SoundHandleRecord& record = mSoundHandles.start_[loopHandle->mLoopIndex];
    (void)record.mTrackedEntities.insert(entityId);
    SND_SetGlobalFloat(rpcLoopVariable, static_cast<float>(record.mTrackedEntities.size()));
  }

  /**
   * Dumps one line per sound-handle slot, including active `bank.cue` label
   * and optional stopping-seconds suffix.
   */
  void CUserSoundManager::DumpActiveLoops()
  {
    const std::size_t handleCount = mSoundHandles.Size();
    for (std::size_t handleIndex = 0; handleIndex < handleCount; ++handleIndex) {
      const SoundHandleRecord& record = mSoundHandles.start_[handleIndex];
      if (record.mLoopIndex == -1) {
        scfa::Logf("%4i: <empty>", static_cast<int>(handleIndex));
        continue;
      }

      const fa::string baseLine = scfa::STR_Printf(
        "%4i: %s.%s", static_cast<int>(handleIndex), record.mParams->mBank.c_str(), record.mParams->mCue.c_str()
      );

      if (record.mPlayingSeconds > 0.0f) {
        const fa::string stoppingLine =
          scfa::STR_Printf("%s (stopping %2.2f)", baseLine.c_str(), record.mPlayingSeconds);
        scfa::Logf("%s", stoppingLine.c_str());
        continue;
      }

      // The bank and cue names are data (mods name them), not a format.
      scfa::Logf("%s", baseLine.c_str());
    }
  }

  /**
   * float simDeltaSeconds, float frameSeconds Updates listener transform and active loop handles, runs duck
   * interpolation, and destroys transient cues that reached stopped state.
   */
  void CUserSoundManager::Frame(
    const float simDeltaSeconds,
    const float frameSeconds
  )
  {
    if (RCamManager* const camManager = CAM_GetManager(); camManager != nullptr) {
      if (CameraImpl* const camera = camManager->GetCamera(kWorldCameraName); camera != nullptr) {
        VTransform listenerTransform = camera->CameraGetView().tranform;
        const float targetZoom = camera->CameraGetTargetZoom();
        const moho::math::Vector3f& cameraOffset = camera->CameraGetOffset();
        listenerTransform.pos_.x = cameraOffset.x;
        listenerTransform.pos_.y = cameraOffset.y + targetZoom;
        listenerTransform.pos_.z = cameraOffset.z;
        SetListenerTransform(listenerTransform);
      }
    }

    if (mDuckMode != 0) {
      UpdateDuck(frameSeconds);
    }
    UpdateGameOverFade(frameSeconds);

    // Each script sound handle whose cue has finished is signalled, so a Lua
    // `WaitFor` on it returns, and released.
    auto* const loopSentinel = static_cast<LoopNode*>(&mActiveLoops);
    for (LoopNode* node = mActiveLoops.mNext; node != loopSentinel;) {
      LoopNode* const next = node->mNext;
      HSound* const sound = LoopOwnerFromNode(node);
      const ScriptSoundPlayback playback = ScriptSoundEngine(*sound);
      if (playback.orphaned) {
        if (!sound->mTriggered) {
          sound->EventSetSignaled(true);
        }
        ReleaseOrphanedScriptSound(sound);
      } else if (sound->UpdateLoopCompletionState(playback.engine)) {
        ReleaseScriptSound(sound);
      }
      node = next;
    }

    const AudioEngine* const voiceEngine = mVoiceEngine.get();
    const std::size_t handleCount = mSoundHandles.Size();
    for (std::size_t handleIndex = 0; handleIndex < handleCount; ++handleIndex) {
      SoundHandleRecord& record = mSoundHandles.start_[handleIndex];
      if (record.mLoopIndex == -1) {
        continue;
      }

      const CSndVar* const rpcLoopVariable =
        record.mParams != nullptr ? ReadSndParamsRpcLoopVariable(*record.mParams) : nullptr;
      if (rpcLoopVariable == nullptr || rpcLoopVariable->mState == 0xFFFFu) {
        UpdateEntityLoopSpatialization(&record, mVoiceEngine.get(), simDeltaSeconds);
      }

      if (voiceEngine == nullptr || voiceEngine->mImpl == nullptr || voiceEngine->mImpl->mInstance == nullptr) {
        continue;
      }
      if (record.mCue == nullptr) {
        continue;
      }

      std::int32_t cueState = 0;
      const int firstStateResult = record.mCue->GetState(&cueState);
      if (firstStateResult < 0) {
        scfa::Warnf("SND: %s", func_SoundErrorCodeToMsg(firstStateResult));
      }

      if (cueState == kCueStateStopped) {
        SND_DestroyEntityLoop(&record);
        continue;
      }

      (void)UpdateEntityLoopPlayingSecondsOrDestroy(&record, mVoiceEngine.get(), frameSeconds);
    }

    const int pendingDestroyCount = DrainFinishedPendingCues(mPendingDestroyCues, mVoiceEngine.get());
    EnsureSoundCounterStat(gEngineStatSoundPendingDestroy, "Sound_PendingDestroy");
    StoreSoundCounter(gEngineStatSoundPendingDestroy, pendingDestroyCount);
  }

  /**
   * fa::string const&, fa::string const& Builds transient cue params from bank+cue names and plays a one-shot on the
   * voice engine.
   */
  void CUserSoundManager::Play(
    const fa::string& bankName,
    const fa::string& cueName
  )
  {
    CSndParams params(bankName, cueName, nullptr, nullptr, mVoiceEngine);
    if (!ParamsHasResolvedEngine(params)) {
      return;
    }

    if (snd_SpewSound) {
      scfa::Debugf(
        "SND: Play    [Cue name: %s] [Bank name: %s] %i", params.mCue.c_str(), params.mBank.c_str(), snd_index
      );
    }

    const std::uint16_t bankId = ReadSndParamsBankId(params);
    const std::uint16_t cueId = ReadSndParamsCueId(params);
    const int xactResult = AudioEngine::Play(bankId, nullptr, mVoiceEngine.get(), cueId, 0);
    WarnCuePlayFailure(xactResult, cueId, bankId, params.mBank);
  }

  /**
   * Plays a one-shot from resolved cue parameters.
   */
  void CUserSoundManager::Play2D(
    const CSndParams& params
  )
  {
    if (!ParamsHasResolvedEngine(params)) {
      return;
    }

    if (snd_SpewSound) {
      scfa::Debugf(
        "SND: Play2D  [Cue name: %s] [Bank name: %s] %i", params.mCue.c_str(), params.mBank.c_str(), snd_index
      );
    }

    const std::uint16_t bankId = ReadSndParamsBankId(params);
    const std::uint16_t cueId = ReadSndParamsCueId(params);
    const int xactResult = AudioEngine::Play(bankId, nullptr, mVoiceEngine.get(), cueId, 0);
    WarnCuePlayFailure(xactResult, cueId, bankId, params.mBank);
  }

  /**
   * Rebinds listener-army intrusive hook to the new army visibility anchor.
   */
  void CUserSoundManager::SetListenerArmy(
    UserArmy* listenerArmy
  )
  {
    mListenerArmy.Set(listenerArmy);
  }

  /**
   * Forwards listener transform to the primary voice engine.
   */
  void CUserSoundManager::SetListenerTransform(
    const VTransform& transform
  )
  {
    if (AudioEngine* const voiceEngine = mVoiceEngine.get(); voiceEngine != nullptr) {
      voiceEngine->SetListenerTransform(transform);
    }
  }

  /**
   * Writes world-sound enable lane used by `UpdateSoundRequests`.
   */
  void CUserSoundManager::EnableWorldSounds(
    const bool enabled
  )
  {
    mWorldSoundsEnabled = enabled ? 1u : 0u;
  }

  /**
   * Adds one active ducking request and starts duck fade-in when transitioning
   * from zero active duckers.
   */
  void CUserSoundManager::PushDuck()
  {
    if (mActiveDuckingSounds == 0 && IsSndVarReady(mDuckLengthVar)) {
      ++mActiveDuckingSounds;
      mDuckElapsedSeconds = 0.0f;
      mDuckMode = 1;
      return;
    }

    ++mActiveDuckingSounds;
  }

  /**
   * Removes one active ducking request (or all requests for immediate mode),
   * and transitions duck mode/values to stop ducking.
   */
  void CUserSoundManager::PopDuck(
    const bool immediate
  )
  {
    if (immediate) {
      mActiveDuckingSounds = 0;
      mDuckMode = 0;
      if (IsSndVarReady(mDuckVar)) {
        SND_SetGlobalFloat(mDuckVar.mState, 0.0f);
      }
      return;
    }

    if (mActiveDuckingSounds == 0) {
      return;
    }

    --mActiveDuckingSounds;
    if (mActiveDuckingSounds != 0) {
      return;
    }

    if (IsSndVarReady(mDuckLengthVar)) {
      mDuckElapsedSeconds = 0.0f;
      mDuckMode = 2;
    }
  }

  /**
   * Plays one script-triggered cue and wraps it into one intrusive `HSound`
   * node owned by `mActiveLoops`.
   */
  HSound* CUserSoundManager::ScriptPlaySound(
    AudioEngine* const engine,
    CSndParams* const params,
    const bool preloadOnly
  )
  {
    if (params == nullptr || !ParamsHasResolvedEngine(*params)) {
      return nullptr;
    }

    IXACTCue* cue = nullptr;
    if (snd_SpewSound) {
      scfa::Debugf(
        "SND: Play2D  [Cue name: %s] [Bank name: %s] %i", params->mCue.c_str(), params->mBank.c_str(), snd_index
      );
    }

    if (
      AudioEngine::Play(ReadSndParamsBankId(*params), &cue, engine, ReadSndParamsCueId(*params), preloadOnly ? 1 : 0) <
        0 ||
      cue == nullptr
    ) {
      return nullptr;
    }

    return CreateScriptSound(params, engine, cue);
  }

  /**
   * Creates the script sound handle for a cue just played on `engine` and links it to the active script sounds. Added
   * in our engine implementation: keeps `engine`, the one the cue plays on, for the frame's check (PlaybackEngines).
   */
  HSound* CUserSoundManager::CreateScriptSound(
    CSndParams* const params,
    AudioEngine* const engine,
    IXACTCue* const cue
  )
  {
    HSound* const sound = new HSound(params);
    sound->mSimLoopLink.ListLinkBefore(static_cast<LoopNode*>(&mActiveLoops));
    (void)WriteSoundLoopCue(sound, cue);
    // Added in our engine implementation: the engine this cue plays on, for the frame's check of
    // a shut-down engine.
    if (const SoundConfiguration* const configuration = sSoundConfiguration.get(); configuration != nullptr) {
      for (const std::shared_ptr<AudioEngine>& registered : configuration->mEngines) {
        if (registered.get() == engine) {
          PlaybackEngines()[sound] = registered;
          break;
        }
      }
    }
    return sound;
  }

  /**
   * Stops one script-driven cue and destroys the sound handle immediately when
   * no deferred stop path remains.
   */
  void CUserSoundManager::ScriptStopSound(
    HSound* const sound,
    const bool immediate
  )
  {
    if (sound == nullptr) {
      return;
    }

    IXACTCue* const cue = ReadSoundLoopCue(*sound);
    if (cue != nullptr) {
      // Added in our engine implementation: a cue whose engine AudioSetLanguage shut down went
      // with it; only its wrapper is left, and the next frame signals and releases a handle
      // stopped without delay.
      const bool orphaned = ScriptSoundEngine(*sound).orphaned;
      if (!immediate) {
        if (!orphaned) {
          cue->Stop(0);
        }
        return;
      }

      if (orphaned) {
        DestroyOrphanedCue(cue);
      } else {
        cue->Stop(1);
        (void)DestroySoundLoopCueIfPresent(*sound);
      }
      const bool hadDuck = ReadSoundAffectsDuckingFlag(*sound) != 0u;
      (void)WriteSoundLoopCue(sound, nullptr);
      if (hadDuck) {
        PopDuck(false);
      }
    }

    (void)PlaybackEngines().erase(sound); // Added in our engine implementation
    (void)sound->Destroy(1u);
  }

  /**
   * Added in our engine implementation: AudioSetLanguage shuts the voice engines down under the script sounds that play
   * on them, and the engine's cues go with it.
   */
  void CUserSoundManager::ReleaseOrphanedScriptSound(
    HSound* const sound
  )
  {
    if (IXACTCue* const cue = ReadSoundLoopCue(*sound); cue != nullptr) {
      DestroyOrphanedCue(cue);
      (void)WriteSoundLoopCue(sound, nullptr);
      EndScriptSoundDucking(*sound);
    }

    (void)PlaybackEngines().erase(sound);
    sound->Destroy(1u);
  }

  /**
   * Ends the ducking one released script sound handle held.
   */
  void CUserSoundManager::EndScriptSoundDucking(
    const HSound& sound
  )
  {
    if (ReadSoundAffectsDuckingFlag(sound) != 0u && mActiveDuckingSounds > 0) {
      --mActiveDuckingSounds;
      if (mActiveDuckingSounds == 0 && IsSndVarReady(mDuckLengthVar)) {
        mDuckElapsedSeconds = 0.0f;
        mDuckMode = 2;
      }
    }
  }

  /**
   * Stops and destroys one script sound handle's cue, ends the ducking it
   * holds, and deletes the handle.
   */
  void CUserSoundManager::ReleaseScriptSound(
    HSound* const sound
  )
  {
    if (ReadSoundLoopCue(*sound) != nullptr) {
      StopAndDestroyCue(ReadSoundLoopCue(*sound));
      (void)WriteSoundLoopCue(sound, nullptr);
      EndScriptSoundDucking(*sound);
    }

    (void)PlaybackEngines().erase(sound);
    sound->Destroy(1u);
  }

  /**
   * Destroys active entity loops, drains transient loop handles, and stops the
   * global category on the active voice engine.
   */
  void CUserSoundManager::StopAllSounds()
  {
    bool keepMusic = false;
    {
      SLauncherMusicState& music = LauncherMusic();
      const std::lock_guard<std::mutex> guard(music.lock);
      keepMusic = std::exchange(music.keepOnNextStop, false);
    }
    if (!keepMusic) {
      SND_SetMusicKeepAlive(false);
      SLauncherMusicState& music = LauncherMusic();
      const std::lock_guard<std::mutex> guard(music.lock);
      StopLauncherMusicLocked(music);
    }

    const std::size_t handleCount = mSoundHandles.Size();
    for (std::size_t handleIndex = 0; handleIndex < handleCount; ++handleIndex) {
      SoundHandleRecord& record = mSoundHandles.start_[handleIndex];
      if (record.mLoopIndex != -1) {
        SND_DestroyEntityLoop(&record);
      }
    }

    auto* const sentinel = static_cast<LoopNode*>(&mActiveLoops);
    while (mActiveLoops.mNext != sentinel) {
      HSound* const sound = LoopOwnerFromNode(mActiveLoops.mNext);
      if (ScriptSoundEngine(*sound).orphaned) { // Added in our engine implementation: its cue went with its engine
        ReleaseOrphanedScriptSound(sound);
      } else {
        ReleaseScriptSound(sound);
      }
    }

    if (AudioEngine* const engine = mVoiceEngine.get(); engine != nullptr && engine->mImpl != nullptr) {
      if (IXACTEngine* const xactEngine = engine->mImpl->mInstance; xactEngine != nullptr) {
        if (!keepMusic) {
          const std::uint16_t categoryId = xactEngine->GetCategory("Global");
          if (categoryId == 0xFFFFu) {
            scfa::Warnf("SND: StopAllSounds - Unknown Category [%s]", "Global");
          } else {
            xactEngine->Stop(categoryId, 0);
          }
        } else {
          // Keep the launcher's Music cue running while closing a background menu battle.
          for (const char* const name : {"Default", "World", "VO", "Interface", "Ambient"}) {
            const std::uint16_t categoryId = xactEngine->GetCategory(name);
            if (categoryId != 0xFFFFu) {
              xactEngine->Stop(categoryId, 0);
            }
          }
        }
      }
    }

    mActiveDuckingSounds = 0;
    mDuckMode = 0;

    if (IsSndVarReady(mDuckVar)) {
      SND_SetGlobalFloat(mDuckVar.mState, 0.0f);
    }

    // A seek stops all sounds and can reach the end again before the next frame, which then has to fade anew.
    ResetGameOverFade();
  }

  void CUserSoundManager::UpdateGameOverFade(
    const float seconds
  )
  {
    if (!GameOverFadeWanted()) {
      ResetGameOverFade();
      return;
    }
    AudioEngine* const engine = mVoiceEngine.get();
    if (engine == nullptr) {
      return;
    }

    switch (mGameOverFade) {
    case EGameOverFade::None:
      mGameOverFade = EGameOverFade::Fading;
      mGameOverFadeSeconds = 0.0f;
      [[fallthrough]];
    case EGameOverFade::Fading: {
      mGameOverFadeSeconds += seconds;
      const float scale = std::max(0.0f, 1.0f - (mGameOverFadeSeconds / snd_GameOverFade));
      engine->ScaleVolume(kWorldCategory, scale); // each frame: the options menu or a new output sets the full volume
      if (scale <= 0.0f) {
        engine->StopAllSounds(kWorldCategory, true);
        mGameOverFade = EGameOverFade::Stopped;
      }
      break;
    }
    case EGameOverFade::Stopped:
      engine->ScaleVolume(kWorldCategory, 1.0f);
      mGameOverFade = EGameOverFade::Done;
      break;
    case EGameOverFade::Done:
      break;
    }
  }

  void CUserSoundManager::ResetGameOverFade()
  {
    if (mGameOverFade == EGameOverFade::Fading || mGameOverFade == EGameOverFade::Stopped) {
      if (AudioEngine* const engine = mVoiceEngine.get(); engine != nullptr) {
        engine->ScaleVolume(kWorldCategory, 1.0f);
      }
    }
    mGameOverFade = EGameOverFade::None;
  }

  /**
   * Clears ducking state, resets "Duck" global variable, then pushes category
   * volume to active engines.
   */
  void CUserSoundManager::SetVolume(
    const scfa::StrArg category,
    const float value
  )
  {
    mActiveDuckingSounds = 0;
    mDuckMode = 0;

    if (IsSndVarReady(mDuckVar)) {
      SND_SetGlobalFloat(mDuckVar.mState, 0.0f);
    }

    if (AudioEngine* const voiceEngine = mVoiceEngine.get(); voiceEngine != nullptr) {
      voiceEngine->SetVolume(category, value);
    }

    if (AudioEngine* const tutorialEngine = mTutorialEngine.get(); tutorialEngine != nullptr) {
      tutorialEngine->SetVolume(category, value);
    }
    if (AudioEngine* const ambientEngine = mAmbientEngine.get(); ambientEngine != nullptr) {
      ambientEngine->SetVolume(category, value);
    }
  }

  /**
   * Returns category volume from the primary voice engine.
   */
  float CUserSoundManager::GetVolume(
    const scfa::StrArg category
  )
  {
    if (AudioEngine* const voiceEngine = mVoiceEngine.get(); voiceEngine != nullptr) {
      return voiceEngine->GetVolume(category);
    }

    return 1.0f;
  }

  /**
   * float deltaSeconds
   *
   * Integrates ducking progress and writes the resulting duck scalar.
   */
  void CUserSoundManager::UpdateDuck(
    const float deltaSeconds
  )
  {
    if (!IsSndVarReady(mDuckVar)) {
      return;
    }
    if (!IsSndVarReady(mDuckLengthVar)) {
      return;
    }

    const float duckLengthSeconds = SND_GetGlobalFloat(mDuckLengthVar.mState);
    float nextElapsed = mDuckElapsedSeconds + deltaSeconds;
    if (duckLengthSeconds <= nextElapsed) {
      nextElapsed = duckLengthSeconds;
    }
    mDuckElapsedSeconds = nextElapsed;

    const float normalized = nextElapsed / duckLengthSeconds;
    float duckValue = normalized;
    if (mDuckMode == 2) {
      duckValue = 1.0f - normalized;
    }

    if (snd_SpewSound) {
      scfa::Debugf("ducking time %f", duckValue);
    }

    SND_SetGlobalFloat(mDuckVar.mState, duckValue);
    if (mDuckElapsedSeconds == duckLengthSeconds) {
      mDuckMode = 0;
    }
  }

  /**
   * Applies distance and LOS filtering for candidate sounds.
   */
  CUserSoundManager::EFilterType CUserSoundManager::FilterSound(
    const CSndParams* const params,
    const ELayer layer,
    const moho::math::Vector3f* const worldPos
  ) const
  {
    if (params == nullptr) {
      return EFilterType::MissingParams;
    }

    // Added in our engine implementation: with snd_DistantSounds on, no sound is culled by
    // the camera's zoom.
    if (snd_DistantSounds <= 0.0f && snd_CheckDistance && params->mLodCutoff != nullptr) {
      const float lodCutoff = SND_GetGlobalFloat(params->mLodCutoff->mState);
      if (lodCutoff > -1.0f && mCurrentCameraDistanceMetric > lodCutoff) {
        return EFilterType::DistanceCulled;
      }
    }

    if (!snd_CheckLOS) {
      return EFilterType::Pass;
    }

    UserArmy::EReconGridMask reconMask = UserArmy::EReconGridMask::Explored;
    if (layer == kLayerSeabed || layer == kLayerSub) {
      reconMask = UserArmy::EReconGridMask::Fog;
    }

    UserArmy* const listenerArmy = mListenerArmy.GetObjectPtr();

    if (listenerArmy == nullptr) {
      return EFilterType::Pass;
    }
    if (listenerArmy->CanSeePoint(*worldPos, reconMask)) {
      return EFilterType::Pass;
    }

    return EFilterType::LosCulled;
  }

  /**
   * Unwraps Lua callback context and forwards to `cfunc_PlaySoundL`.
   */
  int cfunc_PlaySound(
    lua_State* const luaContext
  )
  {
    return cfunc_PlaySoundL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Publishes the global Lua binder definition for `PlaySound`.
   */
  CScrLuaInitForm* func_PlaySound_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_UserLuaInitSet(), "PlaySound", &cfunc_PlaySound, nullptr, "<global>", kPlaySoundHelpText
    );
    return &binder;
  }

  /**
   * Resolves one `CSndParams` Lua object, plays one voice-engine cue, and
   * returns an `HSound` Lua object or nil.
   */
  int cfunc_PlaySoundL(
    LuaPlus::LuaState* const state
  )
  {
    lua_State* const rawState = state->m_state;
    const int argumentCount = lua_gettop(rawState);
    if (argumentCount < 1 || argumentCount > 2) {
      LuaPlus::LuaState::Error(state, kLuaExpectedArgsRangeWarning, kPlaySoundHelpText, 1, 2, argumentCount);
    }

    const LuaPlus::LuaObject paramsObject(LuaPlus::LuaStackObject(state, 1));
    CSndParams* const params = *func_GetCObj_CSndParams(paramsObject);
    CUserSoundManager* const userSound = static_cast<CUserSoundManager*>(USER_GetSound());

    bool preloadOnly = false;
    if (lua_gettop(rawState) >= 2) {
      preloadOnly = LuaPlus::LuaStackObject(state, 2).GetBoolean();
    }

    HSound* const sound = userSound->ScriptPlaySound(userSound->mVoiceEngine.get(), params, preloadOnly);
    if (sound != nullptr) {
      func_CreateLuaHSoundObject(state, sound);
      sound->mLuaObj.PushStack(state);
    } else {
      lua_pushnil(rawState);
      (void)lua_gettop(rawState);
    }

    return 1;
  }

  /**
   * Unwraps Lua callback context and forwards to `cfunc_PauseSoundL`.
   */
  int cfunc_PauseSound(
    lua_State* const luaContext
  )
  {
    return cfunc_PauseSoundL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Publishes the global Lua binder definition for `PauseSound(category, bPause)`.
   */
  CScrLuaInitForm* func_PauseSound_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_UserLuaInitSet(), "PauseSound", &cfunc_PauseSound, nullptr, "<global>", kPauseSoundHelpText
    );
    return &binder;
  }

  /**
   * Resolves `(categoryString, bPause)` from Lua and forwards the pause request to the user sound manager's
   * voice-engine instance when present.
   */
  int cfunc_PauseSoundL(
    LuaPlus::LuaState* const state
  )
  {
    if (!state || !state->m_state) {
      return 0;
    }

    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 2, kPauseSoundHelpText);

    LuaPlus::LuaStackObject categoryArg(state, 1);
    const char* const categoryPtr = lua_tostring(rawState, 1);
    if (!categoryPtr) {
      LuaPlus::LuaStackObject::TypeError(&categoryArg, "string");
    }
    const fa::string category(categoryPtr);

    LuaPlus::LuaStackObject pausedArg(state, 2);
    const bool paused = LuaPlus::LuaStackObject::GetBoolean(&pausedArg);

    auto* const userSound = static_cast<CUserSoundManager*>(USER_GetSound());
    if (userSound != nullptr) {
      if (AudioEngine* const voiceEngine = userSound->mVoiceEngine.get(); voiceEngine != nullptr) {
        voiceEngine->SetPaused(scfa::StrArg{category.c_str()}, paused);
      }
    }

    return 0;
  }

  /**
   * Unwraps Lua callback context and forwards to `cfunc_PauseVoiceL`.
   */
  int cfunc_PauseVoice(
    lua_State* const luaContext
  )
  {
    return cfunc_PauseVoiceL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Publishes the global Lua binder definition for `PauseVoice(category, bPause)`.
   */
  CScrLuaInitForm* func_PauseVoice_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_UserLuaInitSet(), "PauseVoice", &cfunc_PauseVoice, nullptr, "<global>", kPauseVoiceHelpText
    );
    return &binder;
  }

  /**
   * Resolves `(categoryString, bPause)` from Lua and forwards the pause request to the user sound manager's
   * tutorial-engine instance when present.
   */
  int cfunc_PauseVoiceL(
    LuaPlus::LuaState* const state
  )
  {
    if (!state || !state->m_state) {
      return 0;
    }

    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 2, kPauseVoiceHelpText);

    LuaPlus::LuaStackObject categoryArg(state, 1);
    const char* const categoryPtr = lua_tostring(rawState, 1);
    if (!categoryPtr) {
      LuaPlus::LuaStackObject::TypeError(&categoryArg, "string");
    }
    const fa::string category(categoryPtr);

    LuaPlus::LuaStackObject pausedArg(state, 2);
    const bool paused = LuaPlus::LuaStackObject::GetBoolean(&pausedArg);

    auto* const userSound = static_cast<CUserSoundManager*>(USER_GetSound());
    if (userSound != nullptr) {
      if (AudioEngine* const tutorialEngine = userSound->mTutorialEngine.get(); tutorialEngine != nullptr) {
        tutorialEngine->SetPaused(scfa::StrArg{category.c_str()}, paused);
      }
    }

    return 0;
  }

  /**
   * Unwraps Lua callback context and forwards to `cfunc_SoundIsPreparedL`.
   */
  int cfunc_SoundIsPrepared(
    lua_State* const luaContext
  )
  {
    return cfunc_SoundIsPreparedL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Publishes the global Lua binder definition for `SoundIsPrepared`.
   */
  CScrLuaInitForm* func_SoundIsPrepared_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_UserLuaInitSet(),
      "SoundIsPrepared",
      &cfunc_SoundIsPrepared,
      nullptr,
      "<global>",
      kSoundIsPreparedHelpText
    );
    return &binder;
  }

  /**
   * Returns whether an optional script `HSound` handle still has an active cue
   * state (`true` for nil/missing handles).
   */
  int cfunc_SoundIsPreparedL(
    LuaPlus::LuaState* const state
  )
  {
    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 1, kSoundIsPreparedHelpText);

    bool isPrepared = true;
    if (lua_type(rawState, 1) != LUA_TNIL) {
      const LuaPlus::LuaObject soundObject(LuaPlus::LuaStackObject(state, 1));
      if (HSound* const sound = SCR_FromLua_HSoundOpt(soundObject, state); sound != nullptr) {
        (void)USER_GetSound();
        isPrepared = SoundHandleCueIsPrepared(sound);
      }
    }

    lua_pushboolean(rawState, isPrepared ? 1 : 0);
    (void)lua_gettop(rawState);
    return 1;
  }

  /**
   * Unwraps Lua callback context and forwards to `cfunc_StartSoundL`.
   */
  int cfunc_StartSound(
    lua_State* const luaContext
  )
  {
    return cfunc_StartSoundL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Publishes the global Lua binder definition for `StartSound`.
   */
  CScrLuaInitForm* func_StartSound_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_UserLuaInitSet(), "StartSound", &cfunc_StartSound, nullptr, "<global>", kStartSoundHelpText
    );
    return &binder;
  }

  /**
   * Resolves optional script `HSound` handle and triggers cue playback when a
   * loop cue instance exists.
   */
  int cfunc_StartSoundL(
    LuaPlus::LuaState* const state
  )
  {
    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 1, kStartSoundHelpText);

    if (lua_type(rawState, 1) != LUA_TNIL) {
      const LuaPlus::LuaObject soundObject(LuaPlus::LuaStackObject(state, 1));
      if (HSound* const sound = SCR_FromLua_HSoundOpt(soundObject, state); sound != nullptr) {
        (void)USER_GetSound();
        if (ReadSoundLoopCue(*sound) != nullptr) {
          ReadSoundLoopCue(*sound)->Play();
        }
      }
    }

    return 0;
  }

  /**
   * Runs one console helper that dumps active loop handles from the current
   * user sound manager when available.
   */
  void Con_DumpActiveLoops()
  {
    if (CUserSoundManager* const userSound = static_cast<CUserSoundManager*>(USER_GetSound()); userSound != nullptr) {
      userSound->DumpActiveLoops();
    }
  }

  /**
   * Unwraps Lua callback context and forwards to `cfunc_SetVolumeL`.
   */
  int cfunc_SetVolume(
    lua_State* const luaContext
  )
  {
    return cfunc_SetVolumeL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Publishes the global Lua binder definition for `SetVolume`.
   */
  CScrLuaInitForm* func_SetVolume_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_UserLuaInitSet(), "SetVolume", &cfunc_SetVolume, nullptr, "<global>", kSetVolumeHelpText
    );
    return &binder;
  }

  /**
   * Parses `(category, volume)` and applies category volume on user audio
   * manager.
   */
  int cfunc_SetVolumeL(
    LuaPlus::LuaState* const state
  )
  {
    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 2, kSetVolumeHelpText);

    CUserSoundManager* const userSound = static_cast<CUserSoundManager*>(USER_GetSound());
    if (userSound != nullptr) {
      LuaPlus::LuaStackObject volumeArg(state, 2);
      if (lua_type(rawState, 2) != LUA_TNUMBER) {
        LuaPlus::LuaStackObject::TypeError(&volumeArg, "number");
      }
      const float volume = static_cast<float>(lua_tonumber(rawState, 2));

      LuaPlus::LuaStackObject categoryArg(state, 1);
      const char* const category = lua_tostring(rawState, 1);
      if (category == nullptr) {
        LuaPlus::LuaStackObject::TypeError(&categoryArg, "string");
      }

      userSound->SetVolume(category, volume);
    }

    return 0;
  }

  /**
   * Unwraps Lua callback context and forwards to `cfunc_GetVolumeL`.
   */
  int cfunc_GetVolume(
    lua_State* const luaContext
  )
  {
    return cfunc_GetVolumeL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Publishes the global Lua binder definition for `GetVolume`.
   */
  CScrLuaInitForm* func_GetVolume_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_UserLuaInitSet(), "GetVolume", &cfunc_GetVolume, nullptr, "<global>", kGetVolumeHelpText
    );
    return &binder;
  }

  /**
   * Parses one category string, queries user audio manager volume, and pushes
   * one Lua number result.
   */
  int cfunc_GetVolumeL(
    LuaPlus::LuaState* const state
  )
  {
    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 1, kGetVolumeHelpText);

    CUserSoundManager* const userSound = static_cast<CUserSoundManager*>(USER_GetSound());
    if (userSound != nullptr) {
      LuaPlus::LuaStackObject categoryArg(state, 1);
      const char* const category = lua_tostring(rawState, 1);
      if (category == nullptr) {
        LuaPlus::LuaStackObject::TypeError(&categoryArg, "string");
      }

      lua_pushnumber(rawState, userSound->GetVolume(category));
      (void)lua_gettop(rawState);
    }

    return 1;
  }

  /**
   * Unwraps Lua callback context and forwards to `cfunc_StopSoundL`.
   */
  int cfunc_StopSound(
    lua_State* const luaContext
  )
  {
    return cfunc_StopSoundL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Publishes the global Lua binder definition for `StopSound`.
   */
  CScrLuaInitForm* func_StopSound_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_UserLuaInitSet(), "StopSound", &cfunc_StopSound, nullptr, "<global>", kStopSoundHelpText
    );
    return &binder;
  }

  /**
   * Resolves optional script `HSound` handle and stops one cue immediately or
   * deferred based on the second Lua argument.
   */
  int cfunc_StopSoundL(
    LuaPlus::LuaState* const state
  )
  {
    lua_State* const rawState = state->m_state;
    const int argumentCount = lua_gettop(rawState);
    if (argumentCount < 1 || argumentCount > 2) {
      LuaPlus::LuaState::Error(state, kLuaExpectedArgsRangeWarning, kStopSoundHelpText, 1, 2, argumentCount);
    }

    if (lua_type(rawState, 1) != LUA_TNIL) {
      const LuaPlus::LuaObject soundObject(LuaPlus::LuaStackObject(state, 1));
      HSound* const sound = SCR_FromLua_HSoundOpt(soundObject, state);
      if (sound != nullptr) {
        bool immediate = false;
        if (lua_gettop(rawState) > 1) {
          immediate = LuaPlus::LuaStackObject(state, 2).GetBoolean();
        }

        if (
          CUserSoundManager* const userSound = static_cast<CUserSoundManager*>(USER_GetSound()); userSound != nullptr
        ) {
          userSound->ScriptStopSound(sound, immediate);
        }
      }
    }

    return 0;
  }

  /**
   * Validates no-arg Lua call and stops all currently active user sounds.
   */
  int cfunc_StopAllSounds(
    lua_State* const luaContext
  )
  {
    LuaPlus::LuaState* const state = moho::SCR_ResolveBindingState(luaContext);
    moho::SCR_ExpectExactArgs(state, 0, kStopAllSoundsHelpText);

    if (CUserSoundManager* const userSound = static_cast<CUserSoundManager*>(USER_GetSound()); userSound != nullptr) {
      userSound->StopAllSounds();
    }

    return 0;
  }

  /**
   * Publishes the global Lua binder definition for `StopAllSounds`.
   */
  CScrLuaInitForm* func_StopAllSounds_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_UserLuaInitSet(), "StopAllSounds", &cfunc_StopAllSounds, nullptr, "<global>", kStopAllSoundsHelpText
    );
    return &binder;
  }

  /**
   * Validates no-arg Lua call and disables world-sound playback requests.
   */
  int cfunc_DisableWorldSounds(
    lua_State* const luaContext
  )
  {
    LuaPlus::LuaState* const state = moho::SCR_ResolveBindingState(luaContext);
    moho::SCR_ExpectExactArgs(state, 0, kDisableWorldSoundsHelpText);

    if (CUserSoundManager* const userSound = static_cast<CUserSoundManager*>(USER_GetSound()); userSound != nullptr) {
      userSound->EnableWorldSounds(false);
    }

    return 0;
  }

  /**
   * Publishes the global Lua binder definition for `DisableWorldSounds`.
   */
  CScrLuaInitForm* func_DisableWorldSounds_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_UserLuaInitSet(),
      "DisableWorldSounds",
      &cfunc_DisableWorldSounds,
      nullptr,
      "<global>",
      kDisableWorldSoundsHelpText
    );
    return &binder;
  }

  /**
   * Validates no-arg Lua call and enables world-sound playback requests.
   */
  int cfunc_EnableWorldSounds(
    lua_State* const luaContext
  )
  {
    LuaPlus::LuaState* const state = moho::SCR_ResolveBindingState(luaContext);
    moho::SCR_ExpectExactArgs(state, 0, kEnableWorldSoundsHelpText);

    if (CUserSoundManager* const userSound = static_cast<CUserSoundManager*>(USER_GetSound()); userSound != nullptr) {
      userSound->EnableWorldSounds(true);
    }

    return 0;
  }

  /**
   * Publishes the global Lua binder definition for `EnableWorldSounds`.
   */
  CScrLuaInitForm* func_EnableWorldSounds_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_UserLuaInitSet(),
      "EnableWorldSounds",
      &cfunc_EnableWorldSounds,
      nullptr,
      "<global>",
      kEnableWorldSoundsHelpText
    );
    return &binder;
  }

  /**
   * Unwraps Lua callback context and forwards to `cfunc_PlayTutorialVOL`.
   */
  int cfunc_PlayTutorialVO(
    lua_State* const luaContext
  )
  {
    return cfunc_PlayTutorialVOL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Publishes the global Lua binder definition for `PlayTutorialVO`.
   */
  CScrLuaInitForm* func_PlayTutorialVO_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_UserLuaInitSet(), "PlayTutorialVO", &cfunc_PlayTutorialVO, nullptr, "<global>", kPlayTutorialVOHelpText
    );
    return &binder;
  }

  /**
   * Plays one tutorial VO cue, returning an `HSound` Lua object or nil.
   */
  int cfunc_PlayTutorialVOL(
    LuaPlus::LuaState* const state
  )
  {
    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 1, kPlayTutorialVOHelpText);

    const LuaPlus::LuaObject paramsObject(LuaPlus::LuaStackObject(state, 1));
    CSndParams* const params = *func_GetCObj_CSndParams(paramsObject);

    bool preloadOnly = false;
    if (lua_gettop(rawState) >= 2) {
      preloadOnly = LuaPlus::LuaStackObject(state, 2).GetBoolean();
    }

    HSound* sound = nullptr;
    if (CUserSoundManager* const userSound = static_cast<CUserSoundManager*>(USER_GetSound()); userSound != nullptr) {
      sound = userSound->ScriptPlaySound(userSound->mAmbientEngine.get(), params, preloadOnly);
    }

    if (sound != nullptr) {
      func_CreateLuaHSoundObject(state, sound);
      sound->mLuaObj.PushStack(state);
    } else {
      lua_pushnil(rawState);
      (void)lua_gettop(rawState);
    }

    return 1;
  }

  /**
   * Unwraps Lua callback context and forwards to `cfunc_PlayVoiceL`.
   */
  int cfunc_PlayVoice(
    lua_State* const luaContext
  )
  {
    return cfunc_PlayVoiceL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Publishes the global Lua binder definition for `PlayVoice`.
   */
  CScrLuaInitForm* func_PlayVoice_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_UserLuaInitSet(), "PlayVoice", &cfunc_PlayVoice, nullptr, "<global>", kPlayVoiceHelpText
    );
    return &binder;
  }

  /**
   * Plays one voice cue, optionally flags ducking behavior, and returns an
   * `HSound` Lua object or nil.
   */
  int cfunc_PlayVoiceL(
    LuaPlus::LuaState* const state
  )
  {
    lua_State* const rawState = state->m_state;
    const int argumentCount = lua_gettop(rawState);
    if (argumentCount < 1 || argumentCount > 3) {
      LuaPlus::LuaState::Error(state, kLuaExpectedArgsRangeWarning, kPlayVoiceHelpText, 1, 3, argumentCount);
    }

    const LuaPlus::LuaObject paramsObject(LuaPlus::LuaStackObject(state, 1));
    CSndParams* const params = *func_GetCObj_CSndParams(paramsObject);

    bool duck = false;
    if (lua_gettop(rawState) >= 2) {
      duck = LuaPlus::LuaStackObject(state, 2).GetBoolean();
    }

    bool preloadOnly = false;
    if (lua_gettop(rawState) >= 3) {
      preloadOnly = LuaPlus::LuaStackObject(state, 3).GetBoolean();
    }

    HSound* sound = nullptr;
    CUserSoundManager* const userSound = static_cast<CUserSoundManager*>(USER_GetSound());
    if (userSound != nullptr) {
      sound = userSound->ScriptPlaySound(userSound->mTutorialEngine.get(), params, preloadOnly);
    }

    if (sound != nullptr) {
      if (duck && userSound != nullptr) {
        userSound->PushDuck();
        sound->mAffectsDucking = 1u;
      }

      func_CreateLuaHSoundObject(state, sound);
      sound->mLuaObj.PushStack(state);
    } else {
      lua_pushnil(rawState);
      (void)lua_gettop(rawState);
    }

    return 1;
  }
} // namespace moho

namespace
{
  /**
   * ScfaAudio_SetLauncherMusic: starts the music when it isn't playing, or stops it.
   */
  int cfunc_SetLauncherMusic(
    lua_State* const luaContext
  )
  {
    LuaPlus::LuaState* const state = moho::SCR_ResolveBindingState(luaContext);
    if (state == nullptr || state->m_state == nullptr) {
      return 0;
    }
    const bool play = lua_gettop(state->m_state) >= 1 && lua_toboolean(state->m_state, 1) != 0 &&
      !moho::CFG_GetArgOption("/nomusic", 0, nullptr);
    moho::SLauncherMusicState& music = moho::LauncherMusic();
    if (!play) {
      moho::SND_SetMusicKeepAlive(false);
      {
        const std::lock_guard<std::mutex> guard(music.lock);
        moho::StopLauncherMusicLocked(music);
      }
      lua_pushboolean(state->m_state, 1);
      return 1;
    }
    auto* const userSound = static_cast<moho::CUserSoundManager*>(moho::USER_GetSound());
    if (userSound == nullptr || !userSound->mVoiceEngine) {
      lua_pushboolean(state->m_state, 0);
      return 1;
    }
    bool started = false;
    {
      const std::lock_guard<std::mutex> guard(music.lock);
      if (music.cue != nullptr && music.engine.lock() == userSound->mVoiceEngine) {
        std::int32_t cueState = 0;
        if (music.cue->GetState(&cueState) >= 0 && (cueState & (kCueStatePlaying | kCueStateStopped)) == 0) {
          started = true;
        }
      }
    }
    if (!started) {
      moho::SND_SetMusicKeepAlive(false);
      const std::lock_guard<std::mutex> guard(music.lock);
      moho::StopLauncherMusicLocked(music);
      moho::CSndParams params(
        fa::string("Music", 5u), fa::string("Main_Menu", 9u), nullptr, nullptr, userSound->mVoiceEngine
      );
      if (ParamsHasResolvedEngine(params)) {
        moho::IXACTCue* cue = nullptr;
        if (
          moho::AudioEngine::Play(
            ReadSndParamsBankId(params), &cue, userSound->mVoiceEngine.get(), ReadSndParamsCueId(params), 0
          ) >= 0 &&
          cue != nullptr
        ) {
          music.engine = userSound->mVoiceEngine;
          music.cue = cue;
          started = true;
        }
      }
    }
    moho::SND_SetMusicKeepAlive(started);
    lua_pushboolean(state->m_state, started ? 1 : 0);
    return 1;
  }

  /**
   * ScfaAudio_KeepLauncherMusicOnExit: whether the next StopAllSounds leaves the music on.
   */
  int cfunc_KeepLauncherMusicOnExit(
    lua_State* const luaContext
  )
  {
    LuaPlus::LuaState* const state = moho::SCR_ResolveBindingState(luaContext);
    if (state == nullptr || state->m_state == nullptr) {
      return 0;
    }
    const bool keep = lua_gettop(state->m_state) >= 1 && lua_toboolean(state->m_state, 1) != 0;
    moho::SLauncherMusicState& music = moho::LauncherMusic();
    const std::lock_guard<std::mutex> guard(music.lock);
    music.keepOnNextStop = keep;
    return 0;
  }

  /**
   * Drives this file's Lua binder definitions.
   *
   * Each `func_*_LuaFuncDef` builds a function-local `CScrLuaBinder` and links
   * it into its init-form set.
   *
   * This object is that call, and the source-level invocation that keeps these
   * definitions off the linker's dead-strip list.
   */
  struct CUserSoundManagerLuaFuncDefBootstrap
  {
    CUserSoundManagerLuaFuncDefBootstrap()
    {
      (void)::moho::func_PlaySound_LuaFuncDef();
      (void)::moho::func_PauseSound_LuaFuncDef();
      (void)::moho::func_PauseVoice_LuaFuncDef();
      (void)::moho::func_SoundIsPrepared_LuaFuncDef();
      (void)::moho::func_StartSound_LuaFuncDef();
      (void)::moho::func_SetVolume_LuaFuncDef();
      (void)::moho::func_GetVolume_LuaFuncDef();
      (void)::moho::func_StopSound_LuaFuncDef();
      (void)::moho::func_StopAllSounds_LuaFuncDef();
      (void)::moho::func_DisableWorldSounds_LuaFuncDef();
      (void)::moho::func_EnableWorldSounds_LuaFuncDef();
      (void)::moho::func_PlayTutorialVO_LuaFuncDef();
      (void)::moho::func_PlayVoice_LuaFuncDef();
      static moho::CScrLuaBinder setLauncherMusic(
        moho::SCR_UserLuaInitSet(),
        "ScfaAudio_SetLauncherMusic",
        &cfunc_SetLauncherMusic,
        nullptr,
        "<global>",
        "bool ScfaAudio_SetLauncherMusic(on) - starts (idempotent) or stops the launcher menu music outside Lua VM "
        "lifetime."
      );
      static moho::CScrLuaBinder keepLauncherMusicOnExit(
        moho::SCR_UserLuaInitSet(),
        "ScfaAudio_KeepLauncherMusicOnExit",
        &cfunc_KeepLauncherMusicOnExit,
        nullptr,
        "<global>",
        "void ScfaAudio_KeepLauncherMusicOnExit(keep) - keeps launcher menu music alive across the next StopAllSounds "
        "call."
      );
    }
  };

  const CUserSoundManagerLuaFuncDefBootstrap gCUserSoundManagerLuaFuncDefBootstrap{};
} // namespace
