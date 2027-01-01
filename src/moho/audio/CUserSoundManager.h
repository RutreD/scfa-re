// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include "legacy/containers/Set.h"
#include <cstdint>
#include <type_traits>

#include <memory>
#include "scfa/core/containers/FastVector.h"
#include "scfa/core/containers/String.h"
#include "legacy/containers/Set.h"
#include "legacy/containers/String.h"
#include "moho/audio/CSndParams.h"
#include "moho/misc/WeakPtr.h"
#include "moho/audio/CSndVar.h"
#include "moho/audio/HSound.h"
#include "moho/audio/IUserSoundManager.h"
#include "moho/containers/BVIntSet.h"
#include "moho/containers/TDatList.h"
#include "moho/math/Vector3.h"

struct lua_State;

namespace moho
{
  class AudioEngine;
  class CScrLuaInitForm;
  class UserArmy;
  class VTransform;
  class IXACTCue;

  struct SoundHandleIdPool
  {
    /**
     * Initializes the free-id bitset runtime lanes and resets next-id to zero.
     */
    SoundHandleIdPool();

    BVIntSet mFreeIds;
    std::uint32_t mNextId;
  };

  /**
   * The tracked-entity set the record carries.
   */
  using TrackedEntitySet = fa::set<std::int32_t>;

  /**
   * One looping-sound slot of `CUserSoundManager::mSoundHandles`.
   *
   * The copy constructor and destructor are the implicit ones:
   */
  struct SoundHandleRecord
  {
    /**
     * An idle slot: no loop, no cue, no params, loop index -1, an empty tracked-entity set and zero playing time. The
     * angle index is not written; `BindSoundHandleRecord` sets it when the slot starts playing.
     */
    SoundHandleRecord();

    WeakPtr<HSndEntityLoop> mLoop; // the handle this slot plays for
    IXACTCue* mCue;
    CSndParams* mParams;
    std::uint16_t mAngleVariableIndex; // 0xFFFF => no angle variable
    std::int32_t mLoopIndex;           // -1 when inactive
    TrackedEntitySet mTrackedEntities;
    float mPlayingSeconds;
  };

  /**
   * Added in our engine implementation: seconds the world's sounds take to fade out once the game is over. 0 lets them
   * play on, as the original does.
   */
  extern float snd_GameOverFade;

  class CUserSoundManager final : public IUserSoundManager
  {
  public:
    enum class EFilterType : std::int32_t
    {
      Pass = 0,
      MissingParams = 1,
      DistanceCulled = 2,
      LosCulled = 3,
    };

    /**
     * Initializes default sound-handle pools, per-category vars, and primary
     * voice-engine ownership for user audio playback.
     */
    CUserSoundManager();

    /**
     * Unhooks intrusive listener/list entries and releases owned user-audio
     * resources.
     */
    ~CUserSoundManager();

    /**
     * Consumes sim-produced audio requests and starts/stops one-shot and loop
     * cues after camera/visibility filtering.
     */
    void UpdateSoundRequests(const scfa::fastvector<SAudioRequest>& requests) override;

    /**
     * float simDeltaSeconds, float frameSeconds Updates listener transform and active handles, runs ducking updates,
     * and destroys finished cues.
     */
    void Frame(float simDeltaSeconds, float frameSeconds) override;

    /**
     * Rebinds the listener-army hook used for LOS audio filtering.
     */
    void SetListenerArmy(UserArmy* listenerArmy) override;

    /**
     * fa::string const&, fa::string const&
     *
     * Resolves/plays a one-shot cue by bank+cue string names.
     */
    void Play(const fa::string& bankName, const fa::string& cueName) override;

    /**
     * Plays a 2D cue from a pre-resolved parameter block.
     */
    void Play2D(const CSndParams& params) override;

    /**
     * Writes listener transform into the active voice audio engine.
     */
    void SetListenerTransform(const VTransform& transform) override;

    /**
     * Stops all active cues/loops and resets ducking state.
     */
    void StopAllSounds() override;

    /**
     * Applies category volume to active audio engines and clears ducking.
     */
    void SetVolume(scfa::StrArg category, float value) override;

    /**
     * Reads category volume from the active voice audio engine.
     */
    float GetVolume(scfa::StrArg category) override;

    /**
     * bool enabled
     *
     * Toggles world-sound request processing for this user sound manager.
     */
    void EnableWorldSounds(bool enabled);

    /**
     * Increments active ducking sound count and starts duck fade-in when this
     * is the first active duck request.
     */
    void PushDuck();

    /**
     * bool immediate Decrements or clears active ducking sound count and starts/forces duck fade-out depending on stop
     * mode.
     */
    void PopDuck(bool immediate);

    /**
     * Plays one script-triggered cue, wraps it in `HSound`, and links it to
     * the active loop list when cue creation succeeds.
     */
    [[nodiscard]] HSound* ScriptPlaySound(AudioEngine* engine, CSndParams* params, bool preloadOnly);

    /**
     * Stops one script-created cue (immediate or deferred) and destroys the
     * `HSound` handle when no deferred cue remains active.
     */
    void ScriptStopSound(HSound* sound, bool immediate);

    /**
     * Dumps one line per sound-handle slot, including active
     * `bank.cue` and optional stopping-seconds suffix.
     */
    void DumpActiveLoops();

  private:
    friend struct ScriptSoundTestAccess;

    /**
     * Creates the script sound handle for a cue just played on `engine` and links it to the active script sounds. Added
     * in our engine implementation: keeps `engine`, the one the cue plays on, for the frame's check.
     */
    HSound* CreateScriptSound(CSndParams* params, AudioEngine* engine, IXACTCue* cue);

    /**
     * Added in our engine implementation: AudioSetLanguage shuts the voice engines down under the script sounds that
     * play on them, and the engine's cues go with it.
     */
    void ReleaseOrphanedScriptSound(HSound* sound);

    /**
     * Ends the ducking one released script sound handle held.
     */
    void EndScriptSoundDucking(const HSound& sound);

    /**
     * Stops and destroys one script sound handle's cue, ends the ducking it
     * holds, and deletes the handle.
     */
    void ReleaseScriptSound(HSound* sound);

    /**
     * Starts one entity-loop cue instance, binds a sound-handle slot, and
     * seeds initial spatialization from the tracked entity.
     */
    void StartEntityLoop(const std::int32_t& entityId, HSndEntityLoop* loopHandle);

    /**
     * Starts/reuses one RPC entity-loop cue and publishes active tracked-entity
     * count into the RPC loop global variable lane.
     */
    void StartRPCEntityLoop(const std::int32_t& entityId, HSndEntityLoop* loopHandle);

    /**
     * Publishes `(tracked_count - 1)` to the record RPC loop variable and
     * stops the cue when this call removes the last tracked entity.
     */
    [[nodiscard]] bool StopRPCEntityLoop(SoundHandleRecord* record);

    /**
     * float deltaSeconds
     *
     * Advances current duck interpolation and writes "Duck" global variable.
     */
    void UpdateDuck(float deltaSeconds);

    /**
     * Added in our engine implementation: fades the world's sounds out once the active session is over, then stops
     * them. `seconds` is the real time since the last frame.
     */
    void UpdateGameOverFade(float seconds);

    /**
     * Ends the fade wherever it is and gives the world its volume back.
     */
    void ResetGameOverFade();

    /**
     * Returns pass/cull reason based on distance and LOS checks.
     */
    EFilterType FilterSound(const CSndParams* params, ELayer layer, const moho::math::Vector3f* worldPos) const;

  public:
    scfa::fastvector_n<std::uint32_t, 64> mRecentOneShotKeys; // 8-aligned behind the vfptr
    SoundHandleIdPool mLoopHandleIdPool;
    scfa::fastvector_n<SoundHandleRecord, 256> mSoundHandles;

    fa::set<IXACTCue*> mPendingDestroyCues;
    WeakPtr<UserArmy> mListenerArmy; // the army whose recon filters positional sounds
    TDatList<HSound, void> mActiveLoops;

    std::shared_ptr<AudioEngine> mAmbientEngine;
    std::shared_ptr<AudioEngine> mTutorialEngine;
    std::shared_ptr<AudioEngine> mVoiceEngine;

    CSndVar mCameraDistanceVar;
    CSndVar mZoomPercentVar;
    float mCurrentCameraDistanceMetric;
    std::uint8_t mWorldSoundsEnabled;
    fa::string mLanguageTag;

    CSndVar mDuckLengthVar;
    CSndVar mDuckVar;
    std::int32_t mDuckMode;
    float mDuckElapsedSeconds;
    std::int32_t mActiveDuckingSounds;

    enum class EGameOverFade : std::uint8_t
    {
      None,
      Fading,
      Stopped, ///< silent for one more frame, so the stopped sounds aren't heard at the volume that returns
      Done,
    };
    EGameOverFade mGameOverFade = EGameOverFade::None;
    float mGameOverFadeSeconds = 0.0f;
  };

  static_assert(std::is_polymorphic<CUserSoundManager>::value, "CUserSoundManager must remain polymorphic");

  /**
   * Unwraps Lua callback context and forwards to `cfunc_PlaySoundL`.
   */
  int cfunc_PlaySound(lua_State* luaContext);

  /**
   * Publishes the global Lua binder definition for `PlaySound`.
   */
  CScrLuaInitForm* func_PlaySound_LuaFuncDef();

  /**
   * Resolves one `CSndParams` Lua object, plays one voice-engine cue, and
   * returns an `HSound` Lua object or nil.
   */
  int cfunc_PlaySoundL(LuaPlus::LuaState* state);

  int cfunc_PauseSound(lua_State* luaContext);

  CScrLuaInitForm* func_PauseSound_LuaFuncDef();

  int cfunc_PauseSoundL(LuaPlus::LuaState* state);

  int cfunc_PauseVoice(lua_State* luaContext);

  CScrLuaInitForm* func_PauseVoice_LuaFuncDef();

  int cfunc_PauseVoiceL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback context and forwards to `cfunc_SoundIsPreparedL`.
   */
  int cfunc_SoundIsPrepared(lua_State* luaContext);

  /**
   * Publishes the global Lua binder definition for `SoundIsPrepared`.
   */
  CScrLuaInitForm* func_SoundIsPrepared_LuaFuncDef();

  /**
   * Returns whether an optional script `HSound` handle still has an active cue
   * state (`true` for nil/missing handles).
   */
  int cfunc_SoundIsPreparedL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback context and forwards to `cfunc_StartSoundL`.
   */
  int cfunc_StartSound(lua_State* luaContext);

  /**
   * Publishes the global Lua binder definition for `StartSound`.
   */
  CScrLuaInitForm* func_StartSound_LuaFuncDef();

  /**
   * Resolves optional script `HSound` handle and triggers cue playback when a
   * loop cue instance exists.
   */
  int cfunc_StartSoundL(LuaPlus::LuaState* state);

  /**
   * Runs one console helper that dumps currently active loop handles.
   */
  void Con_DumpActiveLoops();

  /**
   * Unwraps Lua callback context and forwards to `cfunc_SetVolumeL`.
   */
  int cfunc_SetVolume(lua_State* luaContext);

  /**
   * Publishes the global Lua binder definition for `SetVolume`.
   */
  CScrLuaInitForm* func_SetVolume_LuaFuncDef();

  /**
   * Parses `(category, volume)` and applies category volume on user audio
   * manager.
   */
  int cfunc_SetVolumeL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback context and forwards to `cfunc_GetVolumeL`.
   */
  int cfunc_GetVolume(lua_State* luaContext);

  /**
   * Publishes the global Lua binder definition for `GetVolume`.
   */
  CScrLuaInitForm* func_GetVolume_LuaFuncDef();

  /**
   * Parses one category string, queries user audio manager volume, and pushes
   * one Lua number result.
   */
  int cfunc_GetVolumeL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback context and forwards to `cfunc_StopSoundL`.
   */
  int cfunc_StopSound(lua_State* luaContext);

  /**
   * Publishes the global Lua binder definition for `StopSound`.
   */
  CScrLuaInitForm* func_StopSound_LuaFuncDef();

  /**
   * Resolves optional script `HSound` handle and stops one cue immediately or
   * deferred based on the second Lua argument.
   */
  int cfunc_StopSoundL(LuaPlus::LuaState* state);

  /**
   * Validates no-arg Lua call and stops all currently active user sounds.
   */
  int cfunc_StopAllSounds(lua_State* luaContext);

  /**
   * Publishes the global Lua binder definition for `StopAllSounds`.
   */
  CScrLuaInitForm* func_StopAllSounds_LuaFuncDef();

  /**
   * Validates no-arg Lua call and disables world-sound playback requests.
   */
  int cfunc_DisableWorldSounds(lua_State* luaContext);

  /**
   * Publishes the global Lua binder definition for `DisableWorldSounds`.
   */
  CScrLuaInitForm* func_DisableWorldSounds_LuaFuncDef();

  /**
   * Validates no-arg Lua call and enables world-sound playback requests.
   */
  int cfunc_EnableWorldSounds(lua_State* luaContext);

  /**
   * Publishes the global Lua binder definition for `EnableWorldSounds`.
   */
  CScrLuaInitForm* func_EnableWorldSounds_LuaFuncDef();

  /**
   * Unwraps Lua callback context and forwards to `cfunc_PlayTutorialVOL`.
   */
  int cfunc_PlayTutorialVO(lua_State* luaContext);

  /**
   * Publishes the global Lua binder definition for `PlayTutorialVO`.
   */
  CScrLuaInitForm* func_PlayTutorialVO_LuaFuncDef();

  /**
   * Plays one tutorial VO cue, returning an `HSound` Lua object or nil.
   */
  int cfunc_PlayTutorialVOL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback context and forwards to `cfunc_PlayVoiceL`.
   */
  int cfunc_PlayVoice(lua_State* luaContext);

  /**
   * Publishes the global Lua binder definition for `PlayVoice`.
   */
  CScrLuaInitForm* func_PlayVoice_LuaFuncDef();

  /**
   * Plays one voice cue, optionally flags ducking behavior, and returns an
   * `HSound` Lua object or nil.
   */
  int cfunc_PlayVoiceL(LuaPlus::LuaState* state);
} // namespace moho
