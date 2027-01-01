// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <chrono>
#include <cstddef>
#include "legacy/containers/Vector.h"
#include <cstdint>
#include <Windows.h>
#include <mmreg.h>
#include <mmsystem.h>
#include <xact3.h>

#include "scfa/core/containers/String.h"
#include "scfa/core/streams/MemBufferStream.h"
#include "scfa/core/time/Timer.h"
#include "legacy/containers/Map.h"
#include "legacy/containers/Set.h"
#include "legacy/containers/String.h"
#include "moho/math/Vector3.h"
#include <memory>

namespace moho
{
  class AudioEngine;
  class VTransform;
  class IXACTCue;
  class IXACTWaveBank;
  struct AudioEngineImpl;

  /**
   * XACT 2.5 and XACT 3 use these same packed notification data contracts. The
   * SDK's interface pointers are opaque here; engine calls still use the XACT 2
   * interfaces below.
   */
  using AudioNotificationDesc = ::XACT_NOTIFICATION_DESCRIPTION;
  using AudioNotification = ::XACT_NOTIFICATION;
  static_assert(sizeof(AudioNotificationDesc) == 6 + 5 * sizeof(void*), "XACT notification descriptor size mismatch");
  static_assert(
    offsetof(AudioNotificationDesc, pWaveBank) == 2 + sizeof(void*),
    "XACT wave-bank field offset mismatch"
  );
  static_assert(sizeof(AudioNotification) == 9 + 5 * sizeof(void*), "XACT notification size mismatch");
  static_assert(
    offsetof(AudioNotification, waveBank) == 5 + sizeof(void*),
    "XACT notification payload offset mismatch"
  );

  /**
   * XACT 2.5's runtime parameters end at pRendererID. The June 2010 SDK's
   * XACT_RUNTIME_PARAMETERS adds two XAudio2 pointers, so it cannot replace
   * this embedded object without changing the original x86 layout.
   */
  struct AudioRuntimeParams
  {
    DWORD lookAheadTime;
    void* pGlobalSettingsBuffer;
    DWORD globalSettingsBufferSize;
    DWORD globalSettingsFlags;
    DWORD globalSettingsAllocAttributes;
    XACT_FILEIO_CALLBACKS fileIOCallbacks;
    XACT_NOTIFICATION_CALLBACK fnNotificationCallback;
    PWSTR pRendererID;
  };
  static_assert(sizeof(AudioRuntimeParams) == (sizeof(void*) == 4 ? 0x24 : 0x40), "AudioRuntimeParams size mismatch");
  static_assert(
    offsetof(AudioRuntimeParams, fnNotificationCallback) == offsetof(XACT_RUNTIME_PARAMETERS, fnNotificationCallback),
    "XACT runtime callback offset mismatch"
  );
  static_assert(
    offsetof(AudioRuntimeParams, pRendererID) == offsetof(XACT_RUNTIME_PARAMETERS, pRendererID),
    "XACT runtime renderer offset mismatch"
  );

  class [[clang::lto_visibility_public]] IXACTSoundBank
  {
  public:
    /**
     * VTable slot 0.
     */
    virtual std::uint16_t __stdcall GetCueIndex(const char* cueName) = 0;

    virtual std::int32_t __stdcall Reserved04() = 0;
    virtual std::int32_t __stdcall Reserved08() = 0;

    /**
     * VTable slot 3.
     */
    virtual std::int32_t __stdcall
    Prepare(std::uint16_t cueIndex, std::uint32_t flags, std::uint32_t timeOffset, IXACTCue** outCue) = 0;

    /**
     * VTable slot 4.
     */
    virtual std::int32_t __stdcall
    Play(std::uint16_t cueIndex, std::uint32_t flags, std::uint32_t timeOffset, IXACTCue** outCue) = 0;

    virtual std::int32_t __stdcall Reserved14() = 0;

    /**
     * VTable slot 6.
     */
    virtual void __stdcall Destroy() = 0;
  };

  class [[clang::lto_visibility_public]] IXACTCue
  {
  public:
    /**
     * VTable slot 0.
     */
    virtual std::int32_t __stdcall Play() = 0;

    /**
     * VTable slot 1.
     */
    virtual void __stdcall Stop(std::int32_t stopFlags) = 0;

    /**
     * VTable slot 2.
     */
    virtual std::int32_t __stdcall GetState(std::int32_t* outState) = 0;

    /**
     * VTable slot 3.
     */
    virtual std::int32_t __stdcall Destroy() = 0;

    virtual void __stdcall Reserved10() = 0;
    virtual void __stdcall Reserved14() = 0;
    virtual void __stdcall Reserved18() = 0;
    virtual void __stdcall Reserved1C() = 0;

    /**
     * VTable slot 8.
     */
    virtual std::int32_t __stdcall SetMatrixCoefficients(
      std::uint32_t srcChannelCount,
      std::uint32_t dstChannelCount,
      const float* matrixCoefficients
    ) = 0;

    /**
     * VTable slot 9.
     */
    virtual std::uint16_t __stdcall GetVariableIndex(const char* variableName) = 0;

    /**
     * VTable slot 10.
     */
    virtual std::int32_t __stdcall SetVariable(std::uint16_t variableIndex, float value) = 0;
  };

  class [[clang::lto_visibility_public]] IXACTWaveBank
  {
  public:
    /**
     * VTable slot 0.
     */
    virtual void __stdcall Destroy() = 0;
  };

  class [[clang::lto_visibility_public]] IXACTEngine
  {
  public:
    /**
     * Slot map from AudioEngine ctor/dtor, bank loaders, and CUserSoundManager
     * callsites.
     */
    virtual std::int32_t __stdcall QueryInterface(const void* riid, void** outObject) = 0;
    virtual std::uint32_t __stdcall AddRef() = 0;
    virtual std::uint32_t __stdcall Release() = 0;
    virtual std::int32_t __stdcall GetRendererCount(std::uint16_t* outRendererCount) = 0;
    virtual std::int32_t __stdcall GetRendererDetails(std::uint16_t rendererIndex, void* outRendererDetails) = 0;
    virtual std::int32_t __stdcall GetFinalMixFormat(void* outWaveFormatExtensible) = 0;
    virtual std::int32_t __stdcall Initialize(const AudioRuntimeParams* runtimeParams) = 0;
    virtual void __stdcall ShutDown() = 0;
    virtual std::int32_t __stdcall DoWork() = 0;
    virtual std::int32_t __stdcall CreateSoundBank(
      const void* data,
      std::int32_t sizeBytes,
      std::uint32_t flags,
      std::uint32_t allocAttributes,
      IXACTSoundBank** outSoundBank
    ) = 0;
    virtual std::int32_t __stdcall CreateInMemoryWaveBank(
      const void* data,
      std::int32_t sizeBytes,
      std::uint32_t flags,
      std::uint32_t allocAttributes,
      IXACTWaveBank** outWaveBank
    ) = 0;
    virtual std::int32_t __stdcall
    CreateStreamingWaveBank(const void* streamingParams, IXACTWaveBank** outWaveBank) = 0;
    virtual std::int32_t __stdcall PrepareWave(
      std::uint32_t flags,
      const char* wavePath,
      std::uint16_t streamingPacketSize,
      std::uint32_t alignment,
      std::uint32_t playOffset,
      std::uint8_t loopCount,
      void** outWave
    ) = 0;
    virtual std::int32_t __stdcall PrepareInMemoryWave(
      std::uint32_t flags,
      const void* waveBankEntry,
      std::uint32_t* seekTable,
      std::uint8_t* waveData,
      std::uint32_t playOffset,
      std::uint8_t loopCount,
      void** outWave
    ) = 0;
    virtual std::int32_t __stdcall PrepareStreamingWave(
      std::uint32_t flags,
      const void* waveBankEntry,
      const void* streamingParams,
      std::uint32_t alignment,
      std::uint32_t* seekTable,
      std::uint32_t playOffset,
      std::uint8_t loopCount,
      void** outWave
    ) = 0;
    virtual std::int32_t __stdcall RegisterNotification(const AudioNotificationDesc* notificationDesc) = 0;
    virtual std::int32_t __stdcall UnRegisterNotification(const AudioNotificationDesc* notificationDesc) = 0;

    /**
     * VTable slot 17.
     */
    virtual std::uint16_t __stdcall GetCategory(const char* categoryName) = 0;

    /**
     * VTable slot 18.
     */
    virtual void __stdcall Stop(std::uint16_t category, std::int32_t flags) = 0;

    /**
     * VTable slot 19.
     */
    virtual std::int32_t __stdcall SetVolume(std::uint16_t category, float volume) = 0;

    virtual std::int32_t __stdcall Pause(std::uint16_t category, std::int32_t pause) = 0;
    virtual std::uint16_t __stdcall GetGlobalVariableIndex(const char* variableName) = 0;

    /**
     * VTable slot 22.
     */
    virtual std::int32_t __stdcall SetGlobalVariable(std::uint16_t variableIndex, float value) = 0;

    virtual std::int32_t __stdcall GetGlobalVariable(std::uint16_t variableIndex, float* outValue) = 0;
  };

  /**
   * The storage is `fa::vector<void*>` itself: the
   * bank and handle vectors hold opaque loader/handle pointers that the engine
   * destroys through their own vtables before the storage is freed.
   */
  using AudioPointerVectorStorage = fa::vector<void*>;

  struct Audio3DVector
  {
    float x;
    float y;
    float z;
  };

  struct Audio3DListener
  {
    Audio3DVector mOrientFront;
    Audio3DVector mOrientTop;
    Audio3DVector mPosition;
    Audio3DVector mVelocity;
    void* mCone;
  };

  struct Audio3DDspSettings
  {
    float* mMatrixCoefficients;
    float* mDelayTimes;
    std::uint32_t mSrcChannelCount;
    std::uint32_t mDstChannelCount;
    float mLpfDirectCoefficient;
    float mLpfReverbCoefficient;
    float mReverbLevel;
    float mDopplerFactor;
    float mEmitterToListenerAngle;
    float mEmitterToListenerDistance;
    float mEmitterVelocityComponent;
    float mListenerVelocityComponent;
  };

  struct Audio3DEmitter
  {
    void* mCone;
    Audio3DVector mOrientFront;
    Audio3DVector mOrientTop;
    Audio3DVector mPosition;
    Audio3DVector mVelocity;
    float mInnerRadius;
    float mInnerRadiusAngle;
    std::uint32_t mChannelCount;
    float mChannelRadius;
    float* mChannelAzimuths;
    void* mVolumeCurve;
    void* mLfeCurve;
    void* mLpfDirectCurve;
    void* mLpfReverbCurve;
    void* mReverbCurve;
    float mCurveDistanceScaler;
    float mDopplerScaler;
  };

  struct SoundConfiguration
  {
    /**
     * Default-initializes one freshly allocated `SoundConfiguration`: default-constructs the embedded timer, zeros the
     * engine vector lanes, zeros the global settings memory buffer lanes.
     */
    SoundConfiguration() noexcept;

    scfa::time::Timer mTime;
    /**
     * `fa::vector<boost::shared_ptr<AudioEngine>>` members; formerly hand-written over an `AudioEngineRef`
     * `{engine, control block}` pair in AudioEngine.cpp.
     */
    fa::vector<std::shared_ptr<AudioEngine>> mEngines;
    scfa::MemBuffer<char> mGlobalSettingsBuffer;
    std::uint8_t mNoSound;
    std::uint32_t mSpeakerConfiguration;
    void* mAudioModule; // `HMODULE`
    AudioRuntimeParams mRuntimeParams;
    std::uint8_t mAudition;

    /**
     * Tears down engine implementation lanes, unloads optional runtime module,
     * and releases shared engine ownership slots.
     */
    ~SoundConfiguration();

    [[nodiscard]] std::uint32_t EngineCount() const;
    [[nodiscard]] AudioEngineImpl* EngineImplAt(std::uint32_t index) const;
  };

  struct AudioEngineImpl
  {
    /**
     * Initializes map/vector sentinels, 3D emitter/listener state, and DSP buffers.
     */
    AudioEngineImpl(AudioEngine* engine, SoundConfiguration* configuration);

    /**
     * Releases banks/maps/3D buffers and the active XACT engine instance.
     */
    ~AudioEngineImpl();

    SoundConfiguration* mConfigs;
    AudioEngine* mEngine;
    AudioPointerVectorStorage mBanks;
    AudioPointerVectorStorage mHandles;

    /**
     * Set of currently-paused category names.
     *
     * Real `fa::set<fa::string>` instantiation (`rb_tree<rb_set_traits<
     * fa::string, Less>>`; `value_type == fa::string`, no separate
     * mapped value -- see `Set.h`). Was previously modelled as a hand-rolled,
     * hand-walked `AudioMapStorage`/`AudioMap1CategoryNode` tree whose insert
     * path had no rebalancing step at all -- see RbTree.h's
     * `insert_unique`/`insert_at` citations for this instantiation and
     * `.memory/project_audiomap1_missing_rebalance_bug.md`.
     */
    fa::set<fa::string> mPausedCategoryNames;
    IXACTEngine* mInstance;
    Audio3DListener mListener;

    /**
     * Per-category volume overrides, defaulting a category to full volume
     * (`1.0f`) the first time it is touched by either `AudioEngine::
     * SetVolume` or `AudioEngine::GetVolume`.
     *
     * Real `fa::map<std::uint16_t, float>` instantiation (`rb_tree<
     * rb_map_traits<std::uint16_t, float, Less>>`; key = XACT category id,
     * mapped value = volume scalar -- see `Map.h`). Was previously modelled
     * as a hand-rolled, hand-walked `AudioMapStorage`/`AudioCategoryVolumeNode`
     * tree whose insert path had no rebalancing step at all -- see RbTree.h's
     * `insert_hint`/`insert_at`/`insert_unique` citations for this
     * instantiation and `.memory/project_handrolled_rbtrees_are_the_wall.md`.
     */
    fa::map<std::uint16_t, float> mCategoryVolumes;
    float mGlobalCategoryVolume;
    Audio3DDspSettings mSettings;
    Audio3DEmitter mEmitter;
    std::uint8_t mAudioHandle[0x14];
  };

  static_assert(sizeof(IXACTCue) == sizeof(void*), "IXACTCue interface size must be pointer-sized");
  static_assert(sizeof(IXACTSoundBank) == sizeof(void*), "IXACTSoundBank interface size must be pointer-sized");
  static_assert(sizeof(IXACTEngine) == sizeof(void*), "IXACTEngine interface size must be pointer-sized");
  static_assert(sizeof(Audio3DVector) == 0x0C, "Audio3DVector size must be 0x0C");

  /**
   * AudioEngine ABI surface used by CUserSoundManager and sound-bank paths.
   */
  class AudioEngine
  {
  public:
    AudioEngineImpl* mImpl;

    /**
     * Allocates/binds `AudioEngineImpl`, initializes XACT runtime state, loads sound banks from the supplied voice
     * path, and applies startup listener / category settings.
     */
    explicit AudioEngine(scfa::StrArg voicePath);

    /**
     * Ensures global sound-configuration ownership is available, creates an
     * `AudioEngine` instance, and registers it into the global engine lane.
     */
    [[nodiscard]] static std::shared_ptr<AudioEngine> Create(scfa::StrArg voicePath);

    /**
     * Releases the active implementation object when present.
     */
    ~AudioEngine();

    /**
     * Detaches and destroys the current implementation object.
     */
    void Shutdown();

    /**
     * Added in our engine implementation (a change of the featured mod while the game runs): opens the banks below
     * `voicePath` that this engine doesn't have yet, by their names. The open ones stay, as sounds may play from them.
     */
    void LoadNewBanks(scfa::StrArg voicePath);

    /**
     * std::uint16_t bankId, IXACTCue**, AudioEngine*, std::uint16_t cueId, std::int32_t preloadOnly
     *
     * Dispatches cue playback through the current engine/bank selection.
     */
    static int
    Play(std::uint16_t bankId, IXACTCue** outCue, AudioEngine* engine, std::uint16_t cueId, std::int32_t preloadOnly);

    /**
     * Finds one loaded sound-bank index by case-insensitive bank name.
     */
    bool GetBankIndex(scfa::StrArg bankName, std::uint16_t* outBankId);

    /**
     * scfa::StrArg cueName, std::uint16_t bankId, std::uint16_t* outCueId
     *
     * Resolves one cue index from one loaded sound bank.
     */
    bool GetCueIndex(scfa::StrArg cueName, std::uint16_t bankId, std::uint16_t* outCueId);

    /**
     * scfa::StrArg category, bool paused Pauses or unpauses one named sound category and updates the paused category
     * tracking map on success.
     */
    void SetPaused(scfa::StrArg category, bool paused);

    /**
     * Stops all sounds in one named category when the category resolves in
     * the XACT engine. Added in our engine implementation: `immediately` cuts them off, without the fade-out their data
     * asks for.
     */
    void StopAllSounds(scfa::StrArg category, bool immediately = false);

    /**
     * Sets volume scalar for the named sound category.
     */
    void SetVolume(scfa::StrArg category, float value);

    /**
     * Returns effective volume scalar for a category. Not a pure read: the real binary reaches the same find-or-insert
     * helper `SetVolume` uses.
     */
    float GetVolume(scfa::StrArg category);

    /**
     * Added in our engine implementation: plays a category at `scale` of its volume. `GetVolume` keeps answering the
     * volume itself, and the next `SetVolume` ends the scaling.
     */
    void ScaleVolume(scfa::StrArg category, float scale);

    /**
     * Updates listener transform for 3D cue calculations.
     */
    void SetListenerTransform(const VTransform& transform);

    /**
     * Reconstructs the listener transform from stored 3D listener axes.
     */
    [[nodiscard]] VTransform GetListenerTransform();

    /**
     * Applies 3D listener/emitter transform to an active cue.
     */
    static void Calculate3D(const moho::math::Vector3f* worldPos, AudioEngine* engine, IXACTCue* cue);

    /**
     * Queries one cue state and returns true when the XACT state mask equals
     * the stopped flag value (`0x20`).
     */
    [[nodiscard]] bool IsStopped(IXACTCue* cue) const;
  };

  extern std::unique_ptr<SoundConfiguration> sSoundConfiguration;

  /**
   * Finds one loaded `AudioEngine` that owns a bank matching the supplied
   * bank name.
   */
  std::shared_ptr<AudioEngine> SND_FindEngine(scfa::StrArg bankName);

  /**
   * Resolves one global XACT variable index from the active primary engine.
   */
  bool SND_GetGlobalVarIndex(scfa::StrArg variableName, std::uint16_t* outVarIndex);

  /**
   * Reads one global XACT variable value from the active primary engine.
   */
  float SND_GetGlobalFloat(std::uint16_t varIndex);

  /**
   * std::uint16_t varIndex, float value
   *
   * Writes one global XACT variable value on the active primary engine.
   */
  void SND_SetGlobalFloat(std::uint16_t varIndex, float value);

  /**
   * int variableId
   *
   * Returns the registered name for one global sound variable id.
   */
  fa::string SND_GetVariableName(int variableId);

  /**
   * Handles XACT notification events and emits diagnostic logs for variable
   * changes, GUI connection state, and wavebank preparation failures.
   */
  void __stdcall func_HandleSoundEvent(const AudioNotification* eventData);

  /**
   * Builds and installs the process-global `SoundConfiguration` singleton: allocates a fresh slot, runs the default
   * ctor, replaces any existing global, parses the `/audition` and `/nosound` CLI flags.
   */
  void func_InitSound();

  /**
   * Destroys the process-global sound configuration singleton and clears the
   * global pointer.
   */
  void SND_Shutdown();

  /**
   * Advances XACT engine work queues for each configured audio engine and
   * resets the global sound-configuration frame timer.
   */
  void SND_Frame();

  /**
   * Issues one extra sound-engine work frame when the debug convar gate is
   * enabled and more than 100ms elapsed on the global sound timer.
   */
  void SND_FrameExtraDoWorkTick();

  /**
   * Starts or stops a lightweight background thread that pumps XACT DoWork()
   * while launcher music is active whenever the main thread stalls (>40 ms).
   */
  void SND_SetMusicKeepAlive(bool active);

  /**
   * Added in our engine implementation: when Windows' default sound output changed, or the output in use is gone,
   * rebuilds every audio engine on the current default output and brings back the sounds that were playing.
   */
  void SND_RecoverOutput();

  /**
   * Stores/restores per-engine "Global" category volume while applying process-wide mute transitions. Changed in our
   * engine implementation: it is the minimized window's reason (kSndMuteMinimized) of SND_MuteFor.
   */
  void SND_Mute(bool doMute);

  /**
   * Added in our engine implementation: why the sound is muted; it is while any reason holds.
   */
  constexpr std::uint32_t kSndMuteMinimized = 1u << 0;
  /**
   * The map editor: its window isn't the one in front.
   */
  constexpr std::uint32_t kSndMuteUnfocused = 1u << 1;

  /**
   * Added in our engine implementation: sets or clears one mute reason. The "Global" volume is saved and silenced when
   * the first reason starts, and given back when the last one ends.
   */
  void SND_MuteFor(std::uint32_t reason, bool doMute);

  /**
   * Added in our engine implementation: the sound plays for `seconds` from `now` whatever mutes it, so an alert (the
   * in-game launcher's match found) is heard with the window minimized.
   */
  void SND_LiftMute(float seconds, std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now());

  /**
   * Added in our engine implementation: the mute back once a lift is over (SND_Frame
   * calls it each frame).
   */
  void SND_UpdateMute(std::chrono::steady_clock::time_point now);

  /**
   * Added in our engine implementation: whether the engines' "Global" volume is silenced now (a reason holds
   * and no lift runs).
   */
  [[nodiscard]] bool SND_MuteApplied();

  /**
   * Added in our engine implementation: the mute reasons holding now (0: sound on);
   * `SND_MuteFor` keeps them.
   */
  [[nodiscard]] std::uint32_t SND_MuteReasons();

  /**
   * Added in our engine implementation: how many times `SND_MuteFor` has changed the engines' muted state
   * (save-and-silence or give back), for tests: muting twice for two reasons must not save the first one's zero.
   */
  [[nodiscard]] std::uint32_t SND_MuteTransitions();

  /**
   * Added in our engine implementation: minimum distance-attenuation gain in [0.0,
   * 1.0] for 3D sounds. When > 0.0, 3D sounds outside the camera LOD cutoff remain
   * audible (still gated by LOS/fog-of-war) with attenuation floored at this value.
   */
  extern float snd_DistantSounds;

  /**
   * Added in our engine implementation: computes the distance attenuation
   * multiplier in [minGain, 1.0] used when `snd_DistantSounds` > 0.
   */
  [[nodiscard]] float SND_ComputeDistantSoundGain(float distance, float minGain);

  /**
   * Applies X3DAudio DSP settings to `cue`. Added in our engine implementation: when `distantSoundMinGain` > 0, the
   * matrix is scaled by `SND_ComputeDistantSoundGain` and XACT `Distance` is set to 0.
   */
  int SND_Apply3DSettingsToCue(const Audio3DDspSettings* settings, IXACTCue* cue, float distantSoundMinGain);

} // namespace moho
