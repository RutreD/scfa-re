// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/audio/AudioEngine.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <map>
#include <mutex>
#include <new>
#include <set>
#include <stdexcept>
#include <string>
#include <system_error>
#include <thread>
#include <vector>
#include <Windows.h>
#include <mmreg.h>
#include <mmsystem.h>
#include <dsound.h>
#include "scfa/core/utils/SharedPtrUtils.h"
#if !SCFA_PLATFORM_WINDOWS
// The Linux client's XACT and X3DAudio: FAudio (issue #258).
#include <F3DAudio.h>
#include "platform/posix/XactOverFact.h"
#endif

#include "scfa/core/algorithms/MD5.h"
#include "scfa/core/streams/BinaryReader.h"
#include "scfa/core/utils/Logging.h"
#include "legacy/containers/Map.h"
#include "legacy/containers/Set.h"
#include "legacy/containers/String.h"
#include "moho/audio/AudioOutputWatch.h"
#include "moho/audio/IUserSoundManager.h"
#include "moho/audio/RecoverableCue.h"
#include "moho/audio/XAudioError.h"
#include "moho/audio/XactClock.h"
#include "moho/audio/CSimSoundManager.h"
#include "moho/app/CWaitHandleSet.h"
#include "moho/console/CConCommand.h"
#include "moho/misc/CVirtualFileSystem.h"
#include "moho/misc/FileWaitHandleSet.h"
#include "moho/misc/StartupHelpers.h"
#include "moho/render/camera/VTransform.h"

std::unique_ptr<moho::SoundConfiguration> moho::sSoundConfiguration;

namespace
{
  /**
   * Added in our engine implementation (dedicated-server plan WPL.4): sSoundEnabled (CSimSoundManager.h), the test
   * Sim::Sim made on sSoundConfiguration before it creates its sound manager.
   */
  bool IsSoundEnabled()
  {
    const moho::SoundConfiguration* const soundConfiguration = moho::sSoundConfiguration.get();
    return soundConfiguration != nullptr && !soundConfiguration->mEngines.empty() && soundConfiguration->mNoSound == 0;
  }

  [[maybe_unused]] const bool gSoundEnabledSet = (moho::sSoundEnabled = &IsSoundEnabled, true);
} // namespace

namespace
{
  /**
   * Added in our engine implementation (issue #316): X3DAudio is loaded at run time instead of being
   * imported from X3DAudio1_7.dll, which only the DirectX End-User Runtime of June 2010 installs.
   * Windows 10's xaudio2_9.dll exports the same two functions with the same structures
   * (X3DAUDIO_HANDLE_BYTESIZE 20, pack 1, __cdecl; its X3DAudioInitialize returns an HRESULT the engine
   * never read). X3DAudio1_7.dll stays the fallback for Windows before 10. Both come from System32
   * only. Without either, 3D audio fails to initialize and the game runs without sound, as for any
   * other sound start-up error.
   */
  struct X3DAudioFunctions
  {
    void(__cdecl* mInitialize)(std::uint32_t speakerChannelMask, float speedOfSound, void* instance) = nullptr;
    void(__cdecl* mCalculate)(
      const void* instance,
      const moho::Audio3DListener* listener,
      const moho::Audio3DEmitter* emitter,
      std::uint32_t flags,
      moho::Audio3DDspSettings* dspSettings
    ) = nullptr;
  };

  const X3DAudioFunctions& X3DAudio()
  {
#if !SCFA_PLATFORM_WINDOWS
    // The Linux client (issue #258): FAudio's F3DAudio, built in, with X3DAudio's structures.
    static const X3DAudioFunctions functions = [] {
      X3DAudioFunctions linked;
      linked.mInitialize = reinterpret_cast<decltype(linked.mInitialize)>(&F3DAudioInitialize);
      linked.mCalculate = reinterpret_cast<decltype(linked.mCalculate)>(&F3DAudioCalculate);
      return linked;
    }();
    return functions;
#else
    static const X3DAudioFunctions functions = [] {
      for (const wchar_t* const library : {L"xaudio2_9.dll", L"X3DAudio1_7.dll"}) {
        const HMODULE module = ::LoadLibraryExW(library, nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (module == nullptr) {
          continue;
        }
        X3DAudioFunctions loaded;
        loaded.mInitialize =
          reinterpret_cast<decltype(loaded.mInitialize)>(::GetProcAddress(module, "X3DAudioInitialize"));
        loaded.mCalculate =
          reinterpret_cast<decltype(loaded.mCalculate)>(::GetProcAddress(module, "X3DAudioCalculate"));
        if (loaded.mInitialize != nullptr && loaded.mCalculate != nullptr) {
          scfa::Logf("SND: 3D audio from %ls", library);
          return loaded;
        }
        ::FreeLibrary(module);
      }
      scfa::Warnf("SND: neither xaudio2_9.dll nor X3DAudio1_7.dll provides X3DAudio");
      return X3DAudioFunctions{};
    }();
    return functions;
#endif
  }
} // namespace

namespace moho
{
  const char* func_SoundErrorCodeToMsg(int errorCode);
}

namespace
{
  /**
   * XACTENGINE_E_INSTANCELIMITFAILTOPLAY: the cue's or its category's instance limit refused the play.
   */
  constexpr int kXactErrInstanceLimitFailToPlay = static_cast<int>(0x8AC70008u);
  constexpr int kHresultPointer = static_cast<int>(0x80004003u);
  constexpr int kHresultFail = static_cast<int>(0x80004005u);
  constexpr std::uint32_t kX3dCalculateFlags = 0x61u;
  constexpr std::uint16_t kInvalidCategoryId = 0xFFFFu;
  constexpr std::uint16_t kInvalidVariableId = 0xFFFFu;
  constexpr float kDefaultCategoryVolume = 1.0f;
  constexpr const char* kGlobalCategoryName = "Global";

  struct AudioDistanceCurvePoint
  {
    float mDistance;
    float mDspSetting;
  };

  struct AudioDistanceCurve
  {
    const AudioDistanceCurvePoint* mPoints;
    std::uint32_t mPointCount;
  };

  constexpr std::array<AudioDistanceCurvePoint, 2> kDefaultDistanceCurvePoints = {
    AudioDistanceCurvePoint{0.0f, 1.0f},
    AudioDistanceCurvePoint{1.0f, 1.0f},
  };

  constexpr AudioDistanceCurve kDefaultDistanceCurve = {kDefaultDistanceCurvePoints.data(), 2u};

  constexpr std::array<float, 2> kDefaultAzimuths2 = {4.71238899f, 1.57079637f};
  constexpr std::array<float, 3> kDefaultAzimuths3 = {4.71238899f, 1.57079637f, 6.28318548f};
  constexpr std::array<float, 4> kDefaultAzimuths4 = {5.49778748f, 0.785398185f, 3.92699075f, 2.3561945f};
  constexpr std::array<float, 5> kDefaultAzimuths5 = {5.49778748f, 0.785398185f, 6.28318548f, 3.92699075f, 2.3561945f};
  constexpr std::array<float, 6> kDefaultAzimuths6 = {
    5.49778748f,
    0.785398185f,
    0.0f,
    6.28318548f,
    3.92699075f,
    2.3561945f,
  };
  constexpr std::array<float, 8> kDefaultAzimuths8 = {
    5.49778748f,
    0.785398185f,
    0.0f,
    6.28318548f,
    3.92699075f,
    2.3561945f,
    4.71238899f,
    1.57079637f,
  };

#if SCFA_PLATFORM_WINDOWS
  /**
   * Added in our engine implementation (defined with its state below): keeps a
   * copy of a sound bank's bytes as read from its file.
   */
  void KeepSoundBankFile(const moho::AudioEngineImpl* engine, const void* loader, const char* begin, const char* end);
#endif

  struct AudioSoundBankLoader
  {
    scfa::MemBuffer<char> mBuffer;
    moho::IXACTSoundBank* mBank;
    fa::string mName;
    moho::AudioEngineImpl* mEngine;

    /**
     * Resolves one sound-bank path, reads the bank bytes, creates an XACT
     * sound bank, and stores the base filename for diagnostics.
     */
    bool Load(scfa::StrArg soundBankPath);
  };

  class AudioStreamingWaveBankLoader;
  class AudioInMemoryWaveBankLoader;

  class AudioWaveBankLoaderBase
  {
  public:
    explicit AudioWaveBankLoaderBase(
      moho::AudioEngineImpl* const engine
    )
      : mWaveBank(nullptr)
      , mName()
      , mEngine(engine)
    {}

    virtual ~AudioWaveBankLoaderBase() = default;

    [[nodiscard]] virtual bool Load(scfa::StrArg waveBankPath) = 0;

    moho::IXACTWaveBank* mWaveBank;
    fa::string mName;
    moho::AudioEngineImpl* mEngine;
  };

  class AudioStreamingWaveBankLoader final : public AudioWaveBankLoaderBase
  {
  public:
    explicit AudioStreamingWaveBankLoader(
      moho::AudioEngineImpl* const engine
    )
      : AudioWaveBankLoaderBase(engine)
      , mFileHandle(INVALID_HANDLE_VALUE)
    {}

    ~AudioStreamingWaveBankLoader() override;

    /**
     * Resolves one streaming wave-bank path, opens its backing file handle, creates one XACT streaming wave-bank
     * instance, stores base-name metadata, and registers the per-wavebank notification lane.
     */
    [[nodiscard]] bool Load(scfa::StrArg waveBankPath) override;

    HANDLE mFileHandle;
  };

  class AudioInMemoryWaveBankLoader final : public AudioWaveBankLoaderBase
  {
  public:
    explicit AudioInMemoryWaveBankLoader(
      moho::AudioEngineImpl* const engine
    )
      : AudioWaveBankLoaderBase(engine)
      , mMappedBuffer()
    {}

    ~AudioInMemoryWaveBankLoader() override;

    /**
     * Memory-maps one wave-bank file into the resource-owned buffer, creates
     * one in-memory XACT wave-bank lane, and stores the base filename.
     */
    [[nodiscard]] bool Load(scfa::StrArg waveBankPath) override;

    scfa::MemBuffer<const char> mMappedBuffer;
  };

  using AudioStreamingWaveBankCreateParams = XACT_STREAMING_PARAMETERS;
  static_assert(
    offsetof(AudioStreamingWaveBankCreateParams, packetSize) == sizeof(HANDLE) + 8,
    "XACT streaming packet size offset mismatch"
  );
  static_assert(
    sizeof(AudioStreamingWaveBankCreateParams) == (sizeof(void*) == 4 ? 0x10 : 0x18),
    "XACT streaming parameter size mismatch"
  );

  [[nodiscard]] bool IsCategoryArgValid(
    const scfa::StrArg category
  )
  {
    return category != nullptr && *category != '\0';
  }

  /**
   * Finds one category-volume slot by category id or inserts a defaulted slot (`1.0f`) and returns its volume lane.
   */
  [[nodiscard]] float* FindOrInsertCategoryVolume(
    fa::map<std::uint16_t, float>& map,
    const std::uint16_t category
  )
  {
    auto it = map.lower_bound(category);
    if (it != map.end() && it->first == category) {
      return &it->second;
    }

    it = map.insert(it, {category, kDefaultCategoryVolume});
    return &it->second;
  }

  [[nodiscard]] AudioSoundBankLoader* FindBankLoader(
    moho::AudioEngineImpl* impl,
    const std::uint16_t bankId
  )
  {
    if (impl == nullptr || impl->mBanks.empty()) {
      return nullptr;
    }

    const std::size_t bankCount = impl->mBanks.size();
    if (static_cast<std::size_t>(bankId) >= bankCount) {
      return nullptr;
    }

    return static_cast<AudioSoundBankLoader*>(impl->mBanks.begin()[bankId]);
  }

  [[nodiscard]] std::uint32_t ResolveDstChannelCount(
    const moho::SoundConfiguration* configuration
  )
  {
    if (configuration == nullptr) {
      return 2;
    }

    switch (configuration->mSpeakerConfiguration) {
    case 0x3F:
      return 6;
    case 0x0B:
      return 3;
    case 0xFF:
      return 7;
    case 0x03:
    case 0x33:
    case 0x107:
      return 2;
    default:
      scfa::Warnf("Bad speaker configuration given: %i", configuration->mSpeakerConfiguration);
      return 2;
    }
  }

  /**
   * Resolves one sound-bank path, reads the bank bytes, creates an XACT
   * sound bank, and stores the base filename for diagnostics.
   */
  bool AudioSoundBankLoader::Load(
    const scfa::StrArg soundBankPath
  )
  {
    moho::FWaitHandleSet* const waitHandleSet = moho::FILE_GetWaitHandleSet();
    fa::string mountedPath{};
    const fa::string* const resolvedPath = waitHandleSet->mHandle->FindFile(&mountedPath, soundBankPath, nullptr);

    mBuffer = moho::DISK_ReadFile(resolvedPath->c_str());
    if (mBuffer.mBegin == nullptr) {
      scfa::Warnf("Failed to load soundbank '%s'", soundBankPath);
      return false;
    }

    const int createResult = mEngine->mInstance->CreateSoundBank(
      mBuffer.mBegin, static_cast<std::int32_t>(mBuffer.mEnd - mBuffer.mBegin), 0u, 0u, &mBank
    );
    if (createResult < 0) {
      scfa::Warnf("Failed to load soundbank '%s': %s", soundBankPath, moho::func_SoundErrorCodeToMsg(createResult));
      return false;
    }

    mName = moho::FILE_Base(soundBankPath, true);
    scfa::Debugf("SND: SoundBank '%s' is now loaded", mName.c_str());
#if SCFA_PLATFORM_WINDOWS
    // Added in our engine implementation: the bank's bytes as read, to make it
    // again later.
    KeepSoundBankFile(mEngine, this, mBuffer.mBegin, mBuffer.mEnd);
#endif
    return true;
  }

  /**
   * Added in our engine implementation (issue #833): opens a path the file system resolved for reading. The path is
   * the engine's UTF-8 text, so Windows opens it wide.
   */
  [[nodiscard]] HANDLE OpenResolvedFile(
    const char* const path,
    const DWORD flags
  )
  {
#if SCFA_PLATFORM_WINDOWS
    return ::CreateFileW(
      scfa::STR_PathTextToWide(path).c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, flags, nullptr
    );
#else
    return ::CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, flags, nullptr);
#endif
  }

  constexpr DWORD kStreamingWaveBankOpenFlags = FILE_FLAG_OVERLAPPED | FILE_FLAG_NO_BUFFERING;
  static_assert(kStreamingWaveBankOpenFlags == 0x60000000u, "streaming wave-bank open flags must match retail");

  /**
   * An unbuffered read must start on a logical sector, and XACT starts each wave's reads at that wave's own offset in
   * the bank.
   */
  [[nodiscard]] DWORD ResolveStreamingWaveBankOpenFlags(
    const char* const resolvedPath,
    const scfa::StrArg waveBankPath
  )
  {
    const HANDLE file = OpenResolvedFile(resolvedPath, FILE_ATTRIBUTE_NORMAL);
    if (file == INVALID_HANDLE_VALUE) {
      return kStreamingWaveBankOpenFlags;
    }

    DWORD openFlags = kStreamingWaveBankOpenFlags;
    FILE_STORAGE_INFO storageInfo{};
    std::array<std::uint32_t, 4> headerWords{}; // 'WBND', version, header version, bank-data offset
    std::uint32_t alignment = 0u;
    DWORD bytesRead = 0u;
    LARGE_INTEGER alignmentOffset{};

    if (
      ::GetFileInformationByHandleEx(file, FileStorageInfo, &storageInfo, sizeof(storageInfo)) &&
      storageInfo.LogicalBytesPerSector != 0u &&
      ::ReadFile(file, headerWords.data(), sizeof(headerWords), &bytesRead, nullptr) &&
      bytesRead == sizeof(headerWords) && headerWords[0] == 0x444E4257u
    ) {
      alignmentOffset.QuadPart = static_cast<LONGLONG>(headerWords[3]) + 0x50;
      if (
        ::SetFilePointerEx(file, alignmentOffset, nullptr, FILE_BEGIN) &&
        ::ReadFile(file, &alignment, sizeof(alignment), &bytesRead, nullptr) && bytesRead == sizeof(alignment) &&
        alignment % storageInfo.LogicalBytesPerSector != 0u
      ) {
        openFlags = FILE_FLAG_OVERLAPPED;
        scfa::Logf(
          "SND: WaveBank '%s' is aligned to %u bytes and its drive reads %u-byte sectors; streaming it through the "
          "file cache",
          waveBankPath,
          alignment,
          static_cast<unsigned>(storageInfo.LogicalBytesPerSector)
        );
      }
    }

    (void)::CloseHandle(file);
    return openFlags;
  }

  /**
   * Resolves one streaming wave-bank path, opens its backing file handle, creates one XACT streaming wave-bank
   * instance, stores base-name metadata, and registers one wave-bank notification payload.
   */
  bool AudioStreamingWaveBankLoader::Load(
    const scfa::StrArg waveBankPath
  )
  {
    moho::FWaitHandleSet* const waitHandleSet = moho::FILE_GetWaitHandleSet();
    if (
      waitHandleSet == nullptr || waitHandleSet->mHandle == nullptr || mEngine == nullptr ||
      mEngine->mInstance == nullptr
    ) {
      scfa::Warnf("Failed to load WaveBank '%s'", waveBankPath);
      return false;
    }

    fa::string mountedPath{};
    const fa::string* const resolvedPath = waitHandleSet->mHandle->FindFile(&mountedPath, waveBankPath, nullptr);
    mFileHandle =
      OpenResolvedFile(resolvedPath->c_str(), ResolveStreamingWaveBankOpenFlags(resolvedPath->c_str(), waveBankPath));
    if (mFileHandle == INVALID_HANDLE_VALUE) {
      scfa::Warnf("Failed to load WaveBank '%s'", waveBankPath);
      return false;
    }

    AudioStreamingWaveBankCreateParams createParams{};
    createParams.file = mFileHandle;
    createParams.offset = 0u;
    createParams.flags = 0u;
    createParams.packetSize = 0x12u;

    const int createResult = mEngine->mInstance->CreateStreamingWaveBank(&createParams, &mWaveBank);
    if (createResult < 0) {
      scfa::Warnf("Failed to load WaveBank '%s'", waveBankPath);
      return false;
    }

    mName = moho::FILE_Base(waveBankPath, true);

    moho::AudioNotificationDesc notification{};
    notification.type = XACTNOTIFICATIONTYPE_WAVEBANKPREPARED;
    // The notification holds an opaque XACT interface identity. It never calls
    // through the SDK's XACT 3 vtable on this XACT 2 instance.
    notification.pWaveBank = reinterpret_cast<IXACT3WaveBank*>(mWaveBank);
    const int registerResult = mEngine->mInstance->RegisterNotification(&notification);
    if (registerResult < 0) {
      scfa::Warnf("SND: Failed to register the notification.\n%s", moho::func_SoundErrorCodeToMsg(registerResult));
    }

    scfa::Debugf("SND: Loaded WaveBank '%s' at %p", mName.c_str(), static_cast<void*>(mWaveBank));
    return true;
  }

  /**
   * Memory-maps one non-streaming wave-bank file, creates one in-memory XACT
   * wave-bank lane from the mapped bytes, and stores the base filename.
   */
  bool AudioInMemoryWaveBankLoader::Load(
    const scfa::StrArg waveBankPath
  )
  {
    moho::FWaitHandleSet* const waitHandleSet = moho::FILE_GetWaitHandleSet();
    if (
      waitHandleSet == nullptr || waitHandleSet->mHandle == nullptr || mEngine == nullptr ||
      mEngine->mInstance == nullptr
    ) {
      return false;
    }

    fa::string mountedPath{};
    const fa::string* const resolvedPath = waitHandleSet->mHandle->FindFile(&mountedPath, waveBankPath, nullptr);
    mMappedBuffer = moho::DISK_MemoryMapFile(resolvedPath->c_str());
    if (mMappedBuffer.mBegin == nullptr) {
      return false;
    }

    const int createResult = mEngine->mInstance->CreateInMemoryWaveBank(
      mMappedBuffer.mBegin, static_cast<std::int32_t>(mMappedBuffer.mEnd - mMappedBuffer.mBegin), 0u, 0u, &mWaveBank
    );
    if (createResult < 0) {
      scfa::Warnf("Failed to load WaveBank '%s': %s", waveBankPath, moho::func_SoundErrorCodeToMsg(createResult));
      return false;
    }

    mName = moho::FILE_Base(waveBankPath, true);
    scfa::Debugf("SND: Loaded WaveBank '%s' at %p", mName.c_str(), static_cast<void*>(mWaveBank));
    return true;
  }

  /**
   * Opens one resolved wave-bank file, reads the header and metadata lanes,
   * and returns whether the metadata streaming bit (`bit0`) is set.
   */
  [[nodiscard]] bool IsStreamingWaveBank(
    const scfa::StrArg waveBankPath
  )
  {
    moho::FWaitHandleSet* const waitHandleSet = moho::FILE_GetWaitHandleSet();
    if (waitHandleSet == nullptr || waitHandleSet->mHandle == nullptr || waveBankPath == nullptr) {
      return false;
    }

    fa::string mountedPath{};
    const fa::string* const resolvedPath = waitHandleSet->mHandle->FindFile(&mountedPath, waveBankPath, nullptr);

    fa::auto_ptr<scfa::Stream> openedStream = moho::DISK_OpenFileRead(resolvedPath->c_str());
    scfa::Stream* const stream = openedStream.get();
    if (stream == nullptr) {
      return false;
    }

    scfa::BinaryReader reader(stream);

    std::array<std::uint32_t, 13> waveBankHeaderWords{};
    reader.ReadExactArray(waveBankHeaderWords.data(), waveBankHeaderWords.size());

    const std::uint32_t metadataOffset = waveBankHeaderWords[3];
    (void)stream->VirtSeek(
      scfa::Stream::ModeReceive, scfa::Stream::OriginBegin, static_cast<std::int64_t>(metadataOffset)
    );

    std::array<std::uint8_t, 0x60> metadata{};
    reader.ReadExactArray(metadata.data(), metadata.size());
    return (metadata[0] & 0x01u) != 0u;
  }

  /**
   * Held around XACT's DoWork and Play, and while an engine is added, replaced or destroyed: other threads call DoWork
   * too (`SND_FrameExtraDoWorkTick` while a map loads, `SND_KeepAliveLoop`). `sSoundConfiguration`'s destructor takes
   * it at the program's end, after this file's later statics are gone.
   */
  [[clang::no_destroy]] std::mutex sAudioWorkLock;

  /**
   * Appends one shared engine reference into the global sound-configuration
   * engine vector, growing storage and retaining shared ownership as needed.
   */
  void RegisterEngineRef(
    moho::SoundConfiguration& configuration,
    const std::shared_ptr<moho::AudioEngine>& engineRef
  )
  {
    if (engineRef.get() == nullptr) {
      return;
    }
    const std::lock_guard<std::mutex> workGuard(sAudioWorkLock);
    configuration.mEngines.push_back(engineRef);
  }

  /**
   * Stores one replacement `AudioEngineImpl*` lane and destroys the previously
   * installed implementation object when present.
   */
  void ReplaceAudioEngineImplPointer(
    moho::AudioEngineImpl*& destination,
    moho::AudioEngineImpl* const replacement
  )
  {
    const std::lock_guard<std::mutex> workGuard(sAudioWorkLock);
    moho::AudioEngineImpl* const previous = destination;
    destination = replacement;
    if (previous == nullptr) {
      return;
    }

    previous->~AudioEngineImpl();
    operator delete(previous);
  }

  /**
   * Returns the process-global sound-configuration singleton lane.
   */
  [[nodiscard]] moho::SoundConfiguration* GetSoundConfigurationSingletonA() noexcept
  {
    return moho::sSoundConfiguration.get();
  }

  /**
   * Returns the process-global sound-configuration singleton lane.
   */
  [[nodiscard]] moho::SoundConfiguration* GetSoundConfigurationSingletonB() noexcept
  {
    return moho::sSoundConfiguration.get();
  }

  /**
   * Applies one mute/unmute transition for the `"Global"` category on one
   * active engine implementation and stores/restores the cached global volume.
   */
  void ApplyGlobalMuteToEngine(
    moho::AudioEngineImpl& impl,
    const bool doMute
  )
  {
    if (impl.mInstance == nullptr || impl.mEngine == nullptr) {
      return;
    }

    const float volume = doMute ? (impl.mGlobalCategoryVolume = impl.mEngine->GetVolume(kGlobalCategoryName), 0.0f)
                                : impl.mGlobalCategoryVolume;
    impl.mEngine->SetVolume(kGlobalCategoryName, volume);
  }

  /**
   * Tears down one `AudioSoundBankLoader` payload in place: destroys the active XACT sound-bank lane, resets the
   * filename string to empty SSO state, and releases the shared mem-buffer control lane.
   */
  void DestroyAudioSoundBankLoaderNoDelete(
    AudioSoundBankLoader* const loader
  ) noexcept
  {
    if (loader == nullptr) {
      return;
    }

    if (loader->mBank != nullptr) {
      loader->mBank->Destroy();
    }

    if (loader->mName.myRes >= 0x10u) {
      operator delete(loader->mName.bx.ptr);
    }
    loader->mName.myRes = 15u;
    loader->mName.mySize = 0u;
    loader->mName.bx.buf[0] = '\0';

    loader->mBuffer.mData.reset();
  }

  /**
   * Destroys one in-memory-wavebank payload in place: releases the active wave-bank runtime handle, clears the
   * mapped-file shared buffer lanes, and resets the stored bank-name string to empty SSO state.
   */
  void DestroyInMemoryWaveBankResourceNoDelete(
    AudioInMemoryWaveBankLoader* const inMemoryResource
  ) noexcept
  {
    if (inMemoryResource == nullptr) {
      return;
    }

    if (inMemoryResource->mWaveBank != nullptr) {
      inMemoryResource->mWaveBank->Destroy();
      inMemoryResource->mWaveBank = nullptr;
    }

    inMemoryResource->mMappedBuffer.Reset();
    inMemoryResource->mName.tidy(true, 0u);
  }

  /**
   * Destroys one streaming-wavebank payload in place: releases the active wave-bank runtime handle, closes the Win32
   * file handle when valid, and resets the stored bank-name string to empty SSO state.
   */
  void DestroyStreamingWaveBankResourceNoDelete(
    AudioStreamingWaveBankLoader* const streamingResource
  ) noexcept
  {
    if (streamingResource == nullptr) {
      return;
    }

    if (streamingResource->mWaveBank != nullptr) {
      streamingResource->mWaveBank->Destroy();
      streamingResource->mWaveBank = nullptr;
    }
    if (streamingResource->mFileHandle != INVALID_HANDLE_VALUE) {
      (void)::CloseHandle(streamingResource->mFileHandle);
      streamingResource->mFileHandle = INVALID_HANDLE_VALUE;
    }

    streamingResource->mName.tidy(true, 0u);
  }

  AudioInMemoryWaveBankLoader::~AudioInMemoryWaveBankLoader()
  {
    DestroyInMemoryWaveBankResourceNoDelete(this);
  }

  AudioStreamingWaveBankLoader::~AudioStreamingWaveBankLoader()
  {
    DestroyStreamingWaveBankResourceNoDelete(this);
  }

  /**
   * Destroys one contiguous range of audio sound-bank loader pointers.
   */
  void DeleteSoundBankLoaders(
    void** const first,
    void** const last
  ) noexcept
  {
    if (first == nullptr || last == nullptr) {
      return;
    }

    for (void** cursor = first; cursor != last; ++cursor) {
      auto* const loader = static_cast<AudioSoundBankLoader*>(*cursor);
      if (loader == nullptr) {
        continue;
      }

      DestroyAudioSoundBankLoaderNoDelete(loader);
      operator delete(loader);
      *cursor = nullptr;
    }
  }

  /**
   * Deletes every wave-bank loader in a range. `mHandles` only ever receives `AudioWaveBankLoaderBase*` -- and that
   * base declares `virtual ~AudioWaveBankLoaderBase()`.
   */
  void DeleteWaveBankLoaders(
    void** const first,
    void** const last
  ) noexcept
  {
    if (first == nullptr || last == nullptr) {
      return;
    }

    for (void** cursor = first; cursor != last; ++cursor) {
      delete static_cast<AudioWaveBankLoaderBase*>(*cursor);
    }
  }

  [[nodiscard]] moho::math::Vector3f NormalizeOrDefault(
    moho::math::Vector3f value,
    const moho::math::Vector3f& fallback
  )
  {
    if (moho::math::Vector3f::LengthSq(value) <= 1.0e-8f) {
      return fallback;
    }

    moho::math::Vector3f::Normalize(&value);
    return value;
  }

  [[nodiscard]] moho::math::Quaternionf QuaternionFromBasis(
    const moho::math::Vector3f& right,
    const moho::math::Vector3f& up,
    const moho::math::Vector3f& forward
  )
  {
    const float m00 = right.x;
    const float m01 = up.x;
    const float m02 = forward.x;
    const float m10 = right.y;
    const float m11 = up.y;
    const float m12 = forward.y;
    const float m20 = right.z;
    const float m21 = up.z;
    const float m22 = forward.z;
    const float trace = m00 + m11 + m22;

    moho::math::Quaternionf out{};
    if (trace > 0.0f) {
      const float s = std::sqrt(trace + 1.0f) * 2.0f;
      out.w = 0.25f * s;
      out.x = (m21 - m12) / s;
      out.y = (m02 - m20) / s;
      out.z = (m10 - m01) / s;
    } else if (m00 > m11 && m00 > m22) {
      const float s = std::sqrt(1.0f + m00 - m11 - m22) * 2.0f;
      out.w = (m21 - m12) / s;
      out.x = 0.25f * s;
      out.y = (m01 + m10) / s;
      out.z = (m02 + m20) / s;
    } else if (m11 > m22) {
      const float s = std::sqrt(1.0f + m11 - m00 - m22) * 2.0f;
      out.w = (m02 - m20) / s;
      out.x = (m01 + m10) / s;
      out.y = 0.25f * s;
      out.z = (m12 + m21) / s;
    } else {
      const float s = std::sqrt(1.0f + m22 - m00 - m11) * 2.0f;
      out.w = (m10 - m01) / s;
      out.x = (m02 + m20) / s;
      out.y = (m12 + m21) / s;
      out.z = 0.25f * s;
    }

    out.Normalize();
    return out;
  }

  [[nodiscard]] moho::math::Quaternionf BuildListenerOrientation(
    const moho::Audio3DListener& listener
  )
  {
    moho::math::Vector3f forward{listener.mOrientFront.x, listener.mOrientFront.y, listener.mOrientFront.z};
    moho::math::Vector3f top{listener.mOrientTop.x, listener.mOrientTop.y, listener.mOrientTop.z};

    forward = NormalizeOrDefault(forward, moho::math::Vector3f{0.0f, 0.0f, 1.0f});

    moho::math::Vector3f up{-top.x, -top.y, -top.z};
    up = NormalizeOrDefault(up, moho::math::Vector3f{0.0f, 1.0f, 0.0f});

    moho::math::Vector3f right = moho::math::Vector3f::Cross(up, forward);
    right = NormalizeOrDefault(right, moho::math::Vector3f{1.0f, 0.0f, 0.0f});
    up = moho::math::Vector3f::Cross(forward, right);
    up = NormalizeOrDefault(up, moho::math::Vector3f{0.0f, 1.0f, 0.0f});

    return QuaternionFromBasis(right, up, forward);
  }

#if SCFA_PLATFORM_WINDOWS
  /**
   * Added in our engine implementation (see `SND_RecoverOutput`): what an
   * engine needs, besides its fields, to come back on a new sound output.
   */
  struct AudioOutputRecovery
  {
    std::set<moho::RecoverableCue*> mCues;           // the cues `AudioEngine::Play` handed out, live
    std::map<std::uint16_t, float> mGlobalVariables; // what `SND_SetGlobalVariable` set
    // Each sound bank's bytes as read from its file, by loader. XACT keeps a bank's run-time state
    // in the buffer it was made from, so a bank that played can't be made again from that buffer
    // (it fails with "Invalid data"); the rebuild copies these back first.
    std::map<const void*, std::vector<char>> mSoundBankFiles;
    bool mCuesPending = false; // cues to make again after a rebuild
    ULONGLONG mCuesPendingSince = 0;
  };

  /**
   * Guards OutputRecovery(): sounds are played on the main thread, and on the sound build thread
   * while it makes the engines (USER_StartSoundEarly).
   * Never destroyed either: engines that `sSoundConfiguration`'s exit-time destructor deletes lock
   * it, and that destructor runs after this file's later statics are gone.
   */
  std::mutex& sOutputRecoveryLock = *new std::mutex();

  /**
   * One entry per engine with cues or global variables. Never destroyed, so engines that
   * `sSoundConfiguration`'s exit-time destructor deletes still find it.
   */
  std::map<const moho::AudioEngineImpl*, AudioOutputRecovery>& OutputRecovery()
  {
    static auto* const recovery = new std::map<const moho::AudioEngineImpl*, AudioOutputRecovery>();
    return *recovery;
  }

  void KeepSoundBankFile(
    const moho::AudioEngineImpl* const engine,
    const void* const loader,
    const char* const begin,
    const char* const end
  )
  {
    if (engine == nullptr || begin == nullptr || end <= begin) {
      return;
    }
    const std::lock_guard<std::mutex> guard(sOutputRecoveryLock);
    OutputRecovery()[engine].mSoundBankFiles[loader].assign(begin, end);
  }

  /**
   * Set by `SND_Frame` when a DoWork result says the output is gone; read by `SND_RecoverOutput`.
   */
  std::atomic<bool> sOutputLost{false};

  /**
   * XACT's "no audio device" (XACTENGINE_E_NOAUDIODEVICE) and WASAPI's AUDCLNT_E_DEVICE_INVALIDATED.
   */
  [[nodiscard]] bool IsOutputLostResult(
    const int result
  )
  {
    const auto code = static_cast<std::uint32_t>(result);
    return code == 0x8AC70017u || code == 0x88890004u;
  }

  /**
   * SND_Shutdown stops the thread. The program can also end without that: then `~SoundConfiguration` keeps it away from
   * the engines, and nothing waits for it, so what it works with is never destroyed.
   */
  [[clang::no_destroy]] std::mutex sKeepAliveLifecycleLock;
  [[clang::no_destroy]] std::mutex sKeepAliveWakeLock;
  [[clang::no_destroy]] std::condition_variable sKeepAliveWakeCv;
  bool sKeepAliveRunning = false;
  [[clang::no_destroy]] std::thread sKeepAliveThread;

  bool KeepAliveRuns()
  {
    const std::lock_guard<std::mutex> wakeGuard(sKeepAliveWakeLock);
    return sKeepAliveRunning;
  }

  /**
   * After this the thread uses no engine any more. It ends by itself; the caller doesn't hold `sAudioWorkLock`.
   */
  void KeepAliveLeavesTheEngines()
  {
    {
      const std::lock_guard<std::mutex> wakeGuard(sKeepAliveWakeLock);
      sKeepAliveRunning = false;
    }
    sKeepAliveWakeCv.notify_all();
    const std::lock_guard<std::mutex> workGuard(sAudioWorkLock); // a DoWork under way comes to its end
  }

  /**
   * Does XACT's work for the launcher's music while the main thread is busy, such as with loading the menu battle.
   */
  void SND_KeepAliveLoop()
  {
    const HRESULT comResult = ::CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const bool comInitialized = SUCCEEDED(comResult);
    for (;;) {
      {
        std::unique_lock<std::mutex> wakeGuard(sKeepAliveWakeLock);
        if (sKeepAliveWakeCv.wait_for(wakeGuard, std::chrono::milliseconds(25), [] {
          return !sKeepAliveRunning;
        })) {
          break;
        }
      }
      const std::lock_guard<std::mutex> workGuard(sAudioWorkLock);
      if (!KeepAliveRuns()) {
        break; // stopped while it waited for the lock: the engines may be gone
      }
      moho::SoundConfiguration* const configuration = moho::sSoundConfiguration.get();
      if (configuration == nullptr || configuration->mTime.ElapsedMilliseconds() <= 40.0f) {
        continue;
      }
      for (std::uint32_t index = 0; index < configuration->EngineCount(); ++index) {
        if (
          moho::AudioEngineImpl* const impl = configuration->EngineImplAt(index);
          impl != nullptr && impl->mInstance != nullptr
        ) {
          const int workResult = impl->mInstance->DoWork();
          if (IsOutputLostResult(workResult)) {
            sOutputLost.store(true, std::memory_order_release);
          }
        }
      }
    }
    if (comInitialized) {
      ::CoUninitialize();
    }
  }
#endif
} // namespace

namespace moho
{
  namespace
  {
#if SCFA_PLATFORM_WINDOWS
    /**
     * XACT's COM class and interface ids, for CoCreateInstance; the Linux client has FAudio (#258).
     */
    const IID kXactAuditionComInterfaceClsid =
      {0xcedde475u, 0x50b5u, 0x47efu, {0x91u, 0xa7u, 0x3bu, 0x49u, 0xa0u, 0xe8u, 0xe5u, 0x88u}};
    const IID kXactDebugComInterfaceClsid =
      {0x3cbb606bu, 0x06f1u, 0x473eu, {0x9du, 0xd5u, 0x0eu, 0x4au, 0x3bu, 0x47u, 0x14u, 0x13u}};
    const IID kXactComInterfaceClsid =
      {0x343e68e6u, 0x8f82u, 0x4a8du, {0xa2u, 0xdau, 0x6eu, 0x9au, 0x94u, 0x4bu, 0x37u, 0x8cu}};
    const IID kXactComInterfaceRiid =
      {0x893ff2e4u, 0x8d03u, 0x4d5fu, {0xb0u, 0xaau, 0x36u, 0x3au, 0x9cu, 0xbbu, 0xf4u, 0x37u}};
#endif
  } // namespace

  /**
   * Chooses XACT engine CLSID from debug/audition mode + optional `HKLM\\Software\\Microsoft\\XACT\\DebugEngine`,
   * creates the COM instance.
   */
  int func_CreateXACTinstance(
    const std::uint32_t mode,
    void** const outEngine,
    const GUID** const outEngineClass
  )
  {
    *outEngineClass = nullptr;
#if !SCFA_PLATFORM_WINDOWS
    // The Linux client (issue #258): XACT on FAudio's FACT; it has no debug or audition engine.
    (void)mode;
    return platform::posix::CreateXactEngineOverFact(outEngine);
#else
    std::uint32_t debug = (mode >> 1u) & 1u;
    const std::uint32_t audition = mode & 1u;
    const std::uint32_t auditionMode = audition;

    DWORD type = REG_DWORD;
    DWORD cbData = sizeof(DWORD);
    DWORD data = 0u;

    const IID* selectedClsid = nullptr;
    if (debug != 0u) {
      selectedClsid = (audition != 0u) ? &kXactAuditionComInterfaceClsid : &kXactDebugComInterfaceClsid;
    } else if (audition != 0u) {
      selectedClsid = &kXactAuditionComInterfaceClsid;
    } else {
      HKEY openedKey = nullptr;
      if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"Software\\Microsoft\\XACT", 0u, 0x20019u, &openedKey) != ERROR_SUCCESS) {
        selectedClsid = &kXactComInterfaceClsid;
      } else {
        if (
          RegQueryValueExW(openedKey, L"DebugEngine", nullptr, &type, reinterpret_cast<LPBYTE>(&data), &cbData) ==
          ERROR_SUCCESS
        ) {
          debug = (data != 0u) ? 1u : 0u;
        }
        RegCloseKey(openedKey);
        selectedClsid = (debug != 0u) ? &kXactDebugComInterfaceClsid : &kXactComInterfaceClsid;
      }
    }

    int result = CoCreateInstance(*selectedClsid, nullptr, CLSCTX_INPROC_SERVER, kXactComInterfaceRiid, outEngine);
    if (result < 0 && debug != 0u && auditionMode == 0u) {
      selectedClsid = &kXactComInterfaceClsid;
      result = CoCreateInstance(*selectedClsid, nullptr, CLSCTX_INPROC_SERVER, kXactComInterfaceRiid, outEngine);
    }
    *outEngineClass = selectedClsid;
    return result;
#endif
  }

  void func_RetreiveXACTCOMInterface(AudioEngineImpl* impl);
  void func_LoadSoundPath(AudioEngineImpl* impl, scfa::StrArg voicePath, bool onlyNew = false);
  fa::string SND_GetVariableName(int variableId);

  /**
   * Maps common HRESULT/XACT failure codes to stable diagnostic text.
   */
  const char* func_SoundErrorCodeToMsg(int errorCode);

  /**
   * What `IXACTEngine::GetFinalMixFormat` writes is a `WAVEFORMATEXTENSIBLE`,
   * and `<mmreg.h>` is already included above, so this is the platform's own
   * struct rather than a local restatement of it.
   *
   * XACT wrote the trailing GUID sixteen bytes past the end of the stack
   * object, and `/RTC` stopped startup on "Run-Time Check Failure #2 - Stack
   * around the variable 'finalMixFormat' was corrupted". The asserts below are
   * kept because that is the failure they catch.
   */
  static_assert(
    offsetof(WAVEFORMATEXTENSIBLE, dwChannelMask) == 0x14,
    "WAVEFORMATEXTENSIBLE::dwChannelMask offset must be 0x14"
  );
  static_assert(
    offsetof(WAVEFORMATEXTENSIBLE, SubFormat) == 0x18,
    "WAVEFORMATEXTENSIBLE::SubFormat offset must be 0x18"
  );
  static_assert(sizeof(WAVEFORMATEXTENSIBLE) == 0x28, "WAVEFORMATEXTENSIBLE size must be 0x28");

  /**
   * Added in our engine implementation (issue #488): 3D sound as the original game played it, on the X3DAudio
   * this engine loads (xaudio2_9.dll; the original imports X3DAudio1_2.dll). Two things differ there:
   *
   * - The subwoofer. X3DAudio1_2.dll sends every sound to an output's LFE channel at the LFE curve's
   *   level (the engine's flat curve: full); X3DAudio 2.9 does only with X3DAUDIO_CALCULATE_REDIRECT_TO_LFE.
   *   With that flag its matrices equal 1_2's on 5.1 and 7.1 (both DLLs called with the engine's inputs);
   *   on an output without LFE the flag must not be passed (2.9 then writes past the matrix).
   * - The distance fade on outputs the speaker setting doesn't describe. The original sized the 3D
   *   settings from DirectSound's speaker setting (ResolveDstChannelCount); when the output had another
   *   channel count (7.1 or 5.1 "surround", which it read as stereo), SetMatrixCoefficients refused
   *   the matrix, the apply stopped before `Distance` (SND_Apply3DSettingsToCue) and every 3D sound played at
   *   full volume wherever it was; FAF's patch only logs that once ("SND: XACT3DApply failed").
   *   This engine sizes them from the real output (ConfigureEngineForOutput), so the apply works and
   *   the sound data's distance fade applies. With the switch on, the apply is skipped in that case,
   *   as it failed in the original, without its write past the buffer. `snd_DistantSounds` above 0
   *   applies its own fade there too (the matrix is sized from the real output, so XACT takes it).
   *
   * 0 keeps the fade on every output and no LFE send.
   */
  bool snd_RetailSpatial = true;
  TConVar<bool> gTConVar_snd_RetailSpatial(
    "snd_RetailSpatial",
    "3D sound as the original game: subwoofer send on 5.1/7.1, and no distance fade when the output's channels "
    "differ from the Windows speaker setting (1, the default); or the distance fade on every output (0). "
    "/nosndretailspatial sets 0 at startup.",
    &snd_RetailSpatial
  );

  [[nodiscard]] bool RetailSpatialOn()
  {
    static const bool startupOff = CFG_GetArgOption("/nosndretailspatial", 0u, nullptr);
    return snd_RetailSpatial && !startupOff;
  }

  float snd_DistantSounds = 0.0f;
  TConVar<float> gTConVar_snd_DistantSounds(
    "snd_DistantSounds",
    "Minimum distance-attenuation gain in [0.0, 1.0] for 3D sounds outside camera LOD cutoff (still gated by "
    "fog-of-war/LOS), or 0.0 for retail distance culling (default).",
    &snd_DistantSounds
  );

  /**
   * X3DAudio's SPEAKER_LOW_FREQUENCY and X3DAUDIO_CALCULATE_REDIRECT_TO_LFE.
   */
  constexpr std::uint32_t kSpeakerLowFrequency = 0x8u;
  constexpr std::uint32_t kX3dCalculateRedirectToLfe = 0x20000u;

  /**
   * Whether the output X3DAudio was last initialized for has an LFE channel (func_AudioInitialize).
   * Every engine of the game shares the one output.
   */
  std::atomic<bool> sX3dOutputHasLfe{false};

  /**
   * Reads XACT global `SpeedOfSound`, fetches final mix speaker-channel mask,
   * and initializes the 3D-audio handle with those two lanes.
   */
  int func_AudioInitialize(
    IXACTEngine* const engine,
    void* const audioHandle
  )
  {
    if (engine == nullptr) {
      return kHresultPointer;
    }

    const std::uint16_t speedOfSoundVariable = engine->GetGlobalVariableIndex("SpeedOfSound");
    float speedOfSound = 0.0f;
    int result = engine->GetGlobalVariable(speedOfSoundVariable, &speedOfSound);
    if (result < 0) {
      return result;
    }

    WAVEFORMATEXTENSIBLE finalMixFormat{};
    result = engine->GetFinalMixFormat(&finalMixFormat);
    if (result < 0) {
      return result;
    }

    if (X3DAudio().mInitialize == nullptr) {
      return kHresultFail;
    }
    X3DAudio().mInitialize(finalMixFormat.dwChannelMask, speedOfSound, audioHandle);
    sX3dOutputHasLfe.store((finalMixFormat.dwChannelMask & kSpeakerLowFrequency) != 0u);
    return result;
  }

  /**
   * Applies default channel azimuth/curve lanes for multi-channel emitters
   * and forwards one 3D-audio solve call into `X3DAudioCalculate`.
   */
  int func_X3DAudioCalculate(
    Audio3DEmitter* emitter,
    const Audio3DListener* listener,
    Audio3DDspSettings* settings,
    const void* audioHandle
  );

  /**
   * Chooses XACT creation mode from `/xactdebug` + audition settings, creates
   * the engine COM instance, and throws `XAudioError` on failure.
   */
  void func_RetreiveXACTCOMInterface(
    AudioEngineImpl* const impl
  )
  {
    if (impl == nullptr) {
      return;
    }

    std::uint32_t mode = 0u;
    if (CFG_GetArgOption("/xactdebug", 0, nullptr)) {
      mode = 2u;
    } else if (sSoundConfiguration && sSoundConfiguration->mAudition != 0u) {
      mode = 1u;
    }

    const GUID* engineClass = nullptr;
    const int errorCode = func_CreateXACTinstance(mode, reinterpret_cast<void**>(&impl->mInstance), &engineClass);
    if (errorCode < 0) {
      const char* const errorMessage = func_SoundErrorCodeToMsg(errorCode);
      const fa::string fullMessage = scfa::STR_Printf(
        "SND: Failed to obtain the XACT COM interface. %s", errorMessage ? errorMessage : "Unrecognised XACT Error"
      );
      throw XAudioError(fullMessage.c_str());
    }

    // Added in our engine implementation: XACT 2.9 stops working after 24.86
    // days of Windows uptime; give it a clock that starts with the game.
    if (impl->mInstance != nullptr) {
      SND_InstallXactClock(engineClass);
    }
  }

  bool snd_ReadAhead = true;
  TConVar<bool> gTConVar_snd_ReadAhead(
    "snd_ReadAhead",
    "Loading sound banks reads the start of each file with several threads first (1, the default), or leaves every "
    "read to the loader, one file at a time (0). Same bytes. /nosndreadahead turns it off at startup.",
    &snd_ReadAhead
  );

  /**
   * Added in our engine implementation (`snd_ReadAhead`): reads the start of each bank file under one voice path with
   * several threads, so the loader finds them in the system's file cache.
   */
  void ReadSoundBanksAhead(
    CVirtualFileSystem& fileSystem,
    const scfa::StrArg voicePath
  )
  {
    static const bool startupOff = CFG_GetArgOption("/nosndreadahead", 0u, nullptr);
    if (!snd_ReadAhead || startupOff) {
      return;
    }

    std::vector<std::string> diskPaths{};
    for (const char* const pattern : {"*.xwb", "*.xsb"}) {
      fa::vector<fa::string> mountedPaths{};
      fileSystem.EnumerateFiles(voicePath, pattern, false, &mountedPaths);
      for (const fa::string& mountedPath : mountedPaths) {
        fa::string resolved{};
        if (const fa::string* const found = fileSystem.FindFile(&resolved, mountedPath.c_str(), nullptr)) {
          diskPaths.emplace_back(found->c_str());
        }
      }
    }

    std::atomic<std::size_t> nextPath{0u};
    const auto readFiles = [&diskPaths, &nextPath] {
      std::vector<char> buffer(64u * 1024u);
      for (std::size_t index = nextPath++; index < diskPaths.size(); index = nextPath++) {
        const HANDLE file = OpenResolvedFile(diskPaths[index].c_str(), FILE_FLAG_SEQUENTIAL_SCAN);
        if (file != INVALID_HANDLE_VALUE) {
          DWORD bytesRead = 0u;
          (void)::ReadFile(file, buffer.data(), static_cast<DWORD>(buffer.size()), &bytesRead, nullptr);
          ::CloseHandle(file);
        }
      }
    };

    std::vector<std::thread> readers{};
    if (diskPaths.size() > 1u) {
      try {
        for (int reader = 0; reader < 7; ++reader) {
          readers.emplace_back(readFiles);
        }
      } catch (const std::system_error&) {
        // Fewer readers is only slower: this thread reads what is left.
      }
    }
    readFiles();
    for (std::thread& reader : readers) {
      reader.join();
    }
  }

  /**
   * Enumerates wave-bank (`*.xwb`) and sound-bank (`*.xsb`) files under one voice-path lane, constructs the
   * corresponding loader objects, loads each bank, and appends successful resources into `mHandles`/`mBanks`.
   */
  void func_LoadSoundPath(
    AudioEngineImpl* const impl,
    const scfa::StrArg voicePath,
    const bool onlyNew
  )
  {
    if (impl == nullptr || voicePath == nullptr) {
      return;
    }

    // Added in our engine implementation (`onlyNew`): whether a bank of the file's name is among `loaders`.
    const auto isOpen =
      [onlyNew]<typename Loader>(const AudioPointerVectorStorage& loaders, const fa::string& path, Loader*) {
      if (!onlyNew) {
        return false;
      }
      const fa::string name = FILE_Base(path.c_str(), true);
      for (std::size_t index = 0; index < loaders.size(); ++index) {
        const auto* const loader = static_cast<const Loader*>(loaders.begin()[index]);
        if (loader != nullptr && ::_stricmp(loader->mName.c_str(), name.c_str()) == 0) {
          return true;
        }
      }
      return false;
    };

    FWaitHandleSet* waitHandleSet = FILE_GetWaitHandleSet();
    if (waitHandleSet == nullptr || waitHandleSet->mHandle == nullptr) {
      return;
    }

    if (!onlyNew) {
      ReadSoundBanksAhead(*waitHandleSet->mHandle, voicePath);
    }

    fa::vector<fa::string> waveBankPaths{};
    waitHandleSet->mHandle->EnumerateFiles(voicePath, "*.xwb", false, &waveBankPaths);

    for (const fa::string& waveBankPath : waveBankPaths) {
      if (isOpen(impl->mHandles, waveBankPath, static_cast<AudioWaveBankLoaderBase*>(nullptr))) {
        continue;
      }
      const bool streamingWaveBank = IsStreamingWaveBank(waveBankPath.c_str());
      scfa::Logf("IsStreamingWaveBank(\"%s\") => %s", waveBankPath.c_str(), streamingWaveBank ? "true" : "false");

      AudioWaveBankLoaderBase* waveBankLoader = nullptr;
      if (streamingWaveBank) {
        waveBankLoader = new AudioStreamingWaveBankLoader(impl);
      } else {
        waveBankLoader = new AudioInMemoryWaveBankLoader(impl);
      }

      if (waveBankLoader->Load(waveBankPath.c_str())) {
        impl->mHandles.push_back(waveBankLoader);
        waveBankLoader = nullptr;
      }

      delete waveBankLoader;
    }

    waitHandleSet = FILE_GetWaitHandleSet();
    if (waitHandleSet == nullptr || waitHandleSet->mHandle == nullptr) {
      return;
    }

    fa::vector<fa::string> soundBankPaths{};
    waitHandleSet->mHandle->EnumerateFiles(voicePath, "*.xsb", false, &soundBankPaths);

    for (const fa::string& soundBankPath : soundBankPaths) {
      if (isOpen(impl->mBanks, soundBankPath, static_cast<AudioSoundBankLoader*>(nullptr))) {
        continue;
      }
      auto* soundBankLoader = new AudioSoundBankLoader{};
      soundBankLoader->mEngine = impl;

      if (soundBankLoader->Load(soundBankPath.c_str())) {
        impl->mBanks.push_back(soundBankLoader);
        soundBankLoader = nullptr;
      }

      if (soundBankLoader != nullptr) {
        DestroyAudioSoundBankLoaderNoDelete(soundBankLoader);
        operator delete(soundBankLoader);
      }
    }
  }

  /**
   * Translates XACT/HRESULT error codes into user-facing warning strings.
   */
  const char* func_SoundErrorCodeToMsg(
    const int errorCode
  )
  {
    const std::uint32_t code = static_cast<std::uint32_t>(errorCode);
    switch (code) {
    case 0x8007000Eu:
      return "Memory exhausted";
    case 0x80004001u:
      return "Unimplemented";
    case 0x80004005u:
      return "Unrecognised error";
    case 0x80070057u:
      return "Bad argument";

    case 0x8AC70001u:
      return "The engine has already been set up";
    case 0x8AC70002u:
      return "The engine was never set up";
    case 0x8AC70003u:
      return "The engine has expired (demo or pre-release version)";
    case 0x8AC70004u:
      return "Missing notification callback";
    case 0x8AC70005u:
      return "Notification was registered before";
    case 0x8AC70006u:
      return "Incorrect usage";
    case 0x8AC70007u:
      return "Bad data";
    case 0x8AC70008u:
      return "Playback refused because of the instance limit";
    case 0x8AC70009u:
      return "Global Settings were not loaded";
    case 0x8AC7000Au:
      return "Bad variable index";
    case 0x8AC7000Bu:
      return "Bad category";
    case 0x8AC7000Cu:
      return "Bad cue index";
    case 0x8AC7000Du:
      return "Bad wave index";
    case 0x8AC7000Eu:
      return "Bad track index";
    case 0x8AC7000Fu:
      return "Bad sound offset or index";
    case 0x8AC70010u:
      return "Failed reading a file";
    case 0x8AC70011u:
      return "Unrecognised event type";
    case 0x8AC70012u:
      return "Bad call of a method or function from a callback";
    case 0x8AC70013u:
      return "There is no wavebank for the requested operation";
    case 0x8AC70014u:
      return "Could not pick a variation";
    case 0x8AC70015u:
      return "Only a single audition engine may exist";
    case 0x8AC70016u:
      return "The wavebank has not been prepared";
    case 0x8AC70017u:
      return "No audio device was found.";
    case 0x8AC70018u:
      return "Bad entry count for channel maps";

    case 0x8AC70101u:
      return "Failed writing a file during auditioning";
    case 0x8AC70102u:
      return "A soundbank is missing";
    case 0x8AC70103u:
      return "An RPC curve is missing";
    case 0x8AC70104u:
      return "Data is missing for an audition command";
    case 0x8AC70105u:
      return "Unrecognised command";
    case 0x8AC70106u:
      return "A DSP parameter is missing";

    default:
      return "Unrecognised XACT Error";
    }
  }

  /**
   * Validates listener/emitter/settings pointers, injects default azimuth layouts for common channel counts when
   * missing, applies default flat distance curves, and dispatches one `X3DAudioCalculate` solve.
   */
  int func_X3DAudioCalculate(
    Audio3DEmitter* const emitter,
    const Audio3DListener* const listener,
    Audio3DDspSettings* const settings,
    const void* const audioHandle
  )
  {
    if (listener == nullptr || emitter == nullptr || settings == nullptr) {
      return kHresultPointer;
    }

    if (emitter->mChannelCount > 1u && emitter->mChannelAzimuths == nullptr) {
      emitter->mChannelRadius = 1.0f;
      switch (emitter->mChannelCount) {
      case 2u:
        emitter->mChannelAzimuths = const_cast<float*>(kDefaultAzimuths2.data());
        break;
      case 3u:
        emitter->mChannelAzimuths = const_cast<float*>(kDefaultAzimuths3.data());
        break;
      case 4u:
        emitter->mChannelAzimuths = const_cast<float*>(kDefaultAzimuths4.data());
        break;
      case 5u:
        emitter->mChannelAzimuths = const_cast<float*>(kDefaultAzimuths5.data());
        break;
      case 6u:
        emitter->mChannelAzimuths = const_cast<float*>(kDefaultAzimuths6.data());
        break;
      case 8u:
        emitter->mChannelAzimuths = const_cast<float*>(kDefaultAzimuths8.data());
        break;
      default:
        return kHresultFail;
      }
    }

    if (emitter->mVolumeCurve == nullptr) {
      emitter->mVolumeCurve = const_cast<AudioDistanceCurve*>(&kDefaultDistanceCurve);
    }
    if (emitter->mLfeCurve == nullptr) {
      emitter->mLfeCurve = const_cast<AudioDistanceCurve*>(&kDefaultDistanceCurve);
    }

    if (X3DAudio().mCalculate == nullptr) {
      return kHresultFail;
    }
    // snd_RetailSpatial: X3DAudio1_2's LFE send (see the switch).
    const std::uint32_t flags =
      kX3dCalculateFlags | (RetailSpatialOn() && sX3dOutputHasLfe.load() ? kX3dCalculateRedirectToLfe : 0u);
    X3DAudio().mCalculate(audioHandle, listener, emitter, flags, settings);
    return 0;
  }

  namespace
  {
    void RegisterNotificationOrWarn(
      AudioEngineImpl* const impl,
      const std::uint8_t notificationType
    )
    {
      if (impl == nullptr || impl->mInstance == nullptr) {
        return;
      }

      AudioNotificationDesc notification{};
      notification.type = notificationType;
      notification.flags = 1u;

      const int result = impl->mInstance->RegisterNotification(&notification);
      if (result < 0) {
        scfa::Warnf("SND: Failed to register the notification.\n%s", func_SoundErrorCodeToMsg(result));
      }
    }

    /**
     * The engine's set-up after its XACT instance is initialized. X3DAudio is initialized from XACT's real output
     * channel mask (GetFinalMixFormat).
     */
    void ConfigureEngineForOutput(
      AudioEngineImpl& impl
    )
    {
      WAVEFORMATEXTENSIBLE finalMixFormat{};
      if (impl.mInstance->GetFinalMixFormat(&finalMixFormat) >= 0) {
        const std::uint32_t realDstChannels = finalMixFormat.Format.nChannels;
        // Issue #488: which case of snd_RetailSpatial a player's output is in (once per output).
        static std::uint32_t sLoggedChannels = 0u;
        if (realDstChannels != sLoggedChannels) {
          sLoggedChannels = realDstChannels;
          const std::uint32_t settingChannels = ResolveDstChannelCount(sSoundConfiguration.get());
          scfa::Logf(
            "SND: output has %u channels (mask 0x%X), the speaker setting %u%s",
            realDstChannels,
            static_cast<unsigned>(finalMixFormat.dwChannelMask),
            settingChannels,
            settingChannels != realDstChannels && RetailSpatialOn()
              ? "; 3D sound plays without the distance fade, as in the original (snd_RetailSpatial)"
              : ""
          );
        }
        if (realDstChannels != 0u && realDstChannels != impl.mSettings.mDstChannelCount) {
          delete[] impl.mSettings.mDelayTimes;
          delete[] impl.mSettings.mMatrixCoefficients;
          impl.mSettings.mDstChannelCount = realDstChannels;
          impl.mSettings.mDelayTimes = new float[realDstChannels]();
          impl.mSettings.mMatrixCoefficients = new float[realDstChannels * impl.mSettings.mSrcChannelCount]();
        }
      }

      RegisterNotificationOrWarn(&impl, 10u);
      RegisterNotificationOrWarn(&impl, 11u);
      RegisterNotificationOrWarn(&impl, 17u);
      RegisterNotificationOrWarn(&impl, 18u);
    }
  } // namespace

  /**
   * Default-initializes a freshly allocated `SoundConfiguration`: default-constructs the embedded `scfa::time::Timer`,
   * zeros the engine-pointer vector lanes, zeros the global settings memory buffer lanes.
   */
  SoundConfiguration::SoundConfiguration() noexcept
    : mTime{}
    , mEngines{}
    , mGlobalSettingsBuffer{}
    , mNoSound(0u)
    , mSpeakerConfiguration(3u)
    , mAudioModule(nullptr)
    , mRuntimeParams{}
    , mAudition(0u)
  {}

  /**
   * Clears all active `AudioEngineImpl` lanes, unloads optional audio runtime
   * module state, and releases retained shared engine references.
   */
  SoundConfiguration::~SoundConfiguration()
  {
#if SCFA_PLATFORM_WINDOWS
    KeepAliveLeavesTheEngines();
#endif
    for (const std::shared_ptr<AudioEngine>& entry : mEngines) {
      AudioEngine* const engine = entry.get();
      if (engine == nullptr) {
        continue;
      }

      AudioEngineImpl* const impl = engine->mImpl;
      engine->mImpl = nullptr;
      if (impl != nullptr) {
        impl->~AudioEngineImpl();
        operator delete(impl);
      }
    }

    if (mAudioModule != nullptr) {
      (void)::FreeLibrary(static_cast<HMODULE>(mAudioModule));
      mAudioModule = nullptr;
    }

    // The engine references are released, and the storage freed, by `mEngines`' own destructor.
  }

  std::uint32_t SoundConfiguration::EngineCount() const
  {
    return static_cast<std::uint32_t>(mEngines.size());
  }

  AudioEngineImpl* SoundConfiguration::EngineImplAt(
    const std::uint32_t index
  ) const
  {
    const std::uint32_t engineCount = EngineCount();
    if (index >= engineCount) {
      return nullptr;
    }

    AudioEngine* const engine = mEngines[index].get();
    if (engine == nullptr) {
      return nullptr;
    }

    return engine->mImpl;
  }

  /**
   * Handles XACT notification event payloads and emits diagnostics for variable-value changes, GUI connect/disconnect
   * signals, and wavebank streaming state changes.
   */
  void __stdcall func_HandleSoundEvent(
    const AudioNotification* const eventDataBytes
  )
  {
    if (eventDataBytes == nullptr) {
      return;
    }

    const auto& eventData = *eventDataBytes;
    switch (eventData.type) {
    case 0x08:
      scfa::Logf(
        "SND: Local variable %i changed to %f", eventData.variable.variableIndex, eventData.variable.variableValue
      );
      break;

    case 0x09: {
      const fa::string variableName = SND_GetVariableName(static_cast<int>(eventData.variable.variableIndex));
      scfa::Logf("SND: Global variable [%s] changed to %f", variableName.c_str(), eventData.variable.variableValue);
      break;
    }

    case 0x0A:
      scfa::Logf("SND: GUI attached");
      break;

    case 0x0B:
      scfa::Logf("SND: GUI detached");
      break;

    case 0x11:
      scfa::Debugf("Wavebank prepared: %p", static_cast<void*>(eventData.waveBank.pWaveBank));
      break;

    case 0x12:
      scfa::Logf("Error streaming from wavebank %p, invalid content", static_cast<void*>(eventData.waveBank.pWaveBank));
      break;

    default:
      break;
    }
  }

  /**
   * Allocates and initializes a fresh `SoundConfiguration` slot, replaces any existing global, parses the `/audition`
   * and `/nosound` CLI flags.
   */
  void func_InitSound()
  {
    sSoundConfiguration.reset(new SoundConfiguration());

    sSoundConfiguration->mAudition =
      static_cast<std::uint8_t>(moho::CFG_GetArgOption("/audition", 0u, nullptr) ? 1u : 0u);
    sSoundConfiguration->mNoSound =
      static_cast<std::uint8_t>(moho::CFG_GetArgOption("/nosound", 0u, nullptr) ? 1u : 0u);

    if (sSoundConfiguration->mNoSound == 0u) {
      sSoundConfiguration->mRuntimeParams.lookAheadTime = 250u;
      sSoundConfiguration->mRuntimeParams.fnNotificationCallback = &moho::func_HandleSoundEvent;
      sSoundConfiguration->mRuntimeParams.globalSettingsFlags = 0u;

      moho::FWaitHandleSet* const waitHandleSet = moho::FILE_GetWaitHandleSet();
      fa::string mountedPath{};
      const fa::string* const resolvedPath =
        waitHandleSet->mHandle->FindFile(&mountedPath, "/sounds/SupCom.xgs", nullptr);

      scfa::MemBuffer<char> loadedBuffer = moho::DISK_ReadFile(resolvedPath->c_str());
      sSoundConfiguration->mGlobalSettingsBuffer = loadedBuffer;

      if (sSoundConfiguration->mGlobalSettingsBuffer.mBegin != nullptr) {
        sSoundConfiguration->mRuntimeParams.globalSettingsBufferSize = static_cast<std::uint32_t>(
          sSoundConfiguration->mGlobalSettingsBuffer.mEnd - sSoundConfiguration->mGlobalSettingsBuffer.mBegin
        );
        sSoundConfiguration->mRuntimeParams.pGlobalSettingsBuffer = sSoundConfiguration->mGlobalSettingsBuffer.mBegin;
      }
    }

#if !SCFA_PLATFORM_WINDOWS
    // The Linux client (issue #258) has no DirectSound to ask: stereo, the default the Windows
    // code falls back to as well. The cues' matrices follow FAudio's final mix format.
    sSoundConfiguration->mSpeakerConfiguration = 3u;
#else
    LPDIRECTSOUND directSound = nullptr;
    if (::DirectSoundCreate(nullptr, &directSound, nullptr) >= 0) {
      DWORD speakerConfig = 0;
      directSound->GetSpeakerConfig(&speakerConfig);
      switch (static_cast<std::uint8_t>(speakerConfig)) {
      case 0u:
      case 1u:
      case 2u:
      case 3u:
      case 4u:
      case 5u:
      case 7u:
        sSoundConfiguration->mSpeakerConfiguration = 3u;
        break;
      case 6u:
        sSoundConfiguration->mSpeakerConfiguration = 63u;
        break;
      default:
        scfa::Warnf(
          "Unrecognised DirectSound speaker configuration %i. Falling back to Stereo.",
          static_cast<unsigned>(static_cast<std::uint8_t>(speakerConfig))
        );
        sSoundConfiguration->mSpeakerConfiguration = 3u;
        break;
      }
      directSound->Release();
    } else {
      scfa::Warnf("Could not create DirectSound.");
    }
#endif
  }

  /**
   * Clears and destroys the process-global sound configuration singleton.
   */
  void SND_Shutdown()
  {
    SND_SetMusicKeepAlive(false);
    sSoundConfiguration.reset();
  }

  /**
   * Advances XACT engine work queues for each configured audio engine and
   * resets the global sound-configuration frame timer.
   */
  void SND_Frame()
  {
    SND_UpdateMute(
      std::chrono::steady_clock::now()
    ); // Added in our engine implementation: a lifted mute (SND_LiftMute) comes back
    SoundConfiguration* configuration = GetSoundConfigurationSingletonB();
    if (configuration == nullptr) {
      return;
    }

#if SCFA_PLATFORM_WINDOWS
    // Added in our engine implementation: no DoWork while SND_RecoverOutput
    // replaces an engine.
    const std::lock_guard<std::mutex> workGuard(sAudioWorkLock);
#endif
    for (std::uint32_t index = 0;; ++index) {
      if (index >= configuration->EngineCount()) {
        break;
      }

      if (
        AudioEngineImpl* const impl = configuration->EngineImplAt(index); impl != nullptr && impl->mInstance != nullptr
      ) {
        const int workResult = impl->mInstance->DoWork();
#if SCFA_PLATFORM_WINDOWS
        if (IsOutputLostResult(workResult)) {
          sOutputLost.store(true, std::memory_order_release);
        }
#else
        (void)workResult;
#endif
        configuration = GetSoundConfigurationSingletonB();
      }
    }

    configuration->mTime.Reset();
  }

  /**
   * Issues one additional SND frame pass when `snd_ExtraDoWorkCalls` is
   * enabled and the sound frame timer exceeded 100ms.
   */
  void SND_FrameExtraDoWorkTick()
  {
    SoundConfiguration* const configuration = GetSoundConfigurationSingletonA();
    if (configuration == nullptr) {
      return;
    }

    if (moho::snd_ExtraDoWorkCalls && configuration->mTime.ElapsedMilliseconds() > 100.0f) {
      SND_Frame();
    }
  }

  void SND_SetMusicKeepAlive(
    const bool active
  )
  {
#if SCFA_PLATFORM_WINDOWS
    const std::lock_guard<std::mutex> guard(sKeepAliveLifecycleLock);
    if (active) {
      {
        const std::lock_guard<std::mutex> wakeGuard(sKeepAliveWakeLock);
        if (sKeepAliveRunning) {
          return;
        }
      }
      if (sKeepAliveThread.joinable()) {
        sKeepAliveThread.join();
      }
      {
        const std::lock_guard<std::mutex> wakeGuard(sKeepAliveWakeLock);
        sKeepAliveRunning = true;
      }
      sKeepAliveThread = std::thread(&SND_KeepAliveLoop);
    } else {
      {
        const std::lock_guard<std::mutex> wakeGuard(sKeepAliveWakeLock);
        sKeepAliveRunning = false;
      }
      sKeepAliveWakeCv.notify_all();
      if (sKeepAliveThread.joinable()) {
        sKeepAliveThread.join();
      }
    }
#else
    (void)active;
#endif
  }

  /**
   * Stores/restores per-engine "Global" category volume while applying
   * process-wide mute transitions.
   */
  void SND_Mute(
    const bool doMute
  )
  {
    SND_MuteFor(kSndMuteMinimized, doMute);
  }

  namespace
  {
    std::uint32_t sMuteReasons = 0;
    std::uint32_t sMuteTransitions = 0;
    bool sMuteApplied = false; ///< the engines' "Global" volume is saved and silenced now
    std::chrono::steady_clock::time_point sMuteLiftedUntil{}; ///< SND_LiftMute: no mute before this

    /**
     * Muted while any reason holds and no lift (SND_LiftMute) runs.
     */
    void ApplyMuteState(
      const std::chrono::steady_clock::time_point now
    )
    {
      const bool doMute = sMuteReasons != 0 && now >= sMuteLiftedUntil;
      if (doMute == sMuteApplied) {
        return;
      }
      sMuteApplied = doMute;
      ++sMuteTransitions;
      SoundConfiguration* configuration = GetSoundConfigurationSingletonB();
      if (configuration == nullptr) {
        return;
      }

      for (std::uint32_t index = 0;; ++index) {
        if (index >= configuration->EngineCount()) {
          break;
        }

        AudioEngineImpl* const impl = configuration->EngineImplAt(index);
        if (impl == nullptr || impl->mInstance == nullptr) {
          continue;
        }

        ApplyGlobalMuteToEngine(*impl, doMute);
        configuration = GetSoundConfigurationSingletonB();
      }
    }
  } // namespace

  std::uint32_t SND_MuteReasons()
  {
    return sMuteReasons;
  }

  std::uint32_t SND_MuteTransitions()
  {
    return sMuteTransitions;
  }

  bool SND_MuteApplied()
  {
    return sMuteApplied;
  }

  void SND_MuteFor(
    const std::uint32_t reason,
    const bool on
  )
  {
    sMuteReasons = on ? (sMuteReasons | reason) : (sMuteReasons & ~reason);
    ApplyMuteState(std::chrono::steady_clock::now());
  }

  void SND_LiftMute(
    const float seconds,
    const std::chrono::steady_clock::time_point now
  )
  {
    const auto until = now +
      std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                         std::chrono::duration<float>(std::max(seconds, 0.0f))
      );
    sMuteLiftedUntil = std::max(sMuteLiftedUntil, until);
    ApplyMuteState(now);
  }

  void SND_UpdateMute(
    const std::chrono::steady_clock::time_point now
  )
  {
    if (sMuteLiftedUntil != std::chrono::steady_clock::time_point{} && now >= sMuteLiftedUntil) {
      sMuteLiftedUntil = {}; // over: what comes later (a minimize) mutes at once
    }
    if (sMuteReasons != 0) {
      ApplyMuteState(now);
    }
  }

  /**
   * Resolves one global XACT variable index from the active primary engine.
   */
  bool SND_GetGlobalVarIndex(
    const scfa::StrArg variableName,
    std::uint16_t* const outVarIndex
  )
  {
    if (outVarIndex == nullptr) {
      return false;
    }

    const SoundConfiguration* const configuration = sSoundConfiguration.get();
    if (configuration == nullptr || configuration->mEngines.empty() || configuration->mNoSound != 0u) {
      return false;
    }

    AudioEngine* const engine = configuration->mEngines[0].get();
    if (engine == nullptr || engine->mImpl == nullptr || engine->mImpl->mInstance == nullptr) {
      return false;
    }

    const std::uint16_t variableId = engine->mImpl->mInstance->GetGlobalVariableIndex(variableName);
    *outVarIndex = variableId;
    return variableId != kInvalidVariableId;
  }

  /**
   * Reads one global XACT variable value from the active primary engine.
   */
  float SND_GetGlobalFloat(
    const std::uint16_t varIndex
  )
  {
    const SoundConfiguration* const configuration = sSoundConfiguration.get();
    if (configuration == nullptr || configuration->mEngines.empty() || configuration->mNoSound != 0u) {
      return scfa::NaN;
    }

    AudioEngine* const engine = configuration->mEngines[0].get();
    if (engine == nullptr || engine->mImpl == nullptr || engine->mImpl->mInstance == nullptr) {
      return scfa::NaN;
    }

    float value = scfa::NaN;
    if (engine->mImpl->mInstance->GetGlobalVariable(varIndex, &value) < 0) {
      return scfa::NaN;
    }
    return value;
  }

  /**
   * std::uint16_t varIndex, float value
   *
   * Writes one global XACT variable value on the active primary engine.
   */
  void SND_SetGlobalFloat(
    const std::uint16_t varIndex,
    const float value
  )
  {
    const SoundConfiguration* const configuration = sSoundConfiguration.get();
    if (configuration == nullptr || configuration->mEngines.empty() || configuration->mNoSound != 0u) {
      return;
    }

    AudioEngine* const engine = configuration->mEngines[0].get();
    if (engine == nullptr || engine->mImpl == nullptr || engine->mImpl->mInstance == nullptr) {
      return;
    }

    if (engine->mImpl->mInstance->SetGlobalVariable(varIndex, value) < 0) {
      scfa::Warnf("SND: Failed to set global variable [index:%i]", varIndex);
    }
#if SCFA_PLATFORM_WINDOWS
    // Added in our engine implementation: a rebuilt engine starts from the
    // defaults again.
    const std::lock_guard<std::mutex> guard(sOutputRecoveryLock);
    OutputRecovery()[engine->mImpl].mGlobalVariables[varIndex] = value;
#endif
  }

  /**
   * Finds one loaded `AudioEngine` that owns a bank matching the supplied
   * bank name.
   */
  std::shared_ptr<AudioEngine> SND_FindEngine(
    const scfa::StrArg bankName
  )
  {
    SoundConfiguration* const configuration = sSoundConfiguration.get();
    if (configuration == nullptr || bankName == nullptr || configuration->mEngines.empty()) {
      return {};
    }

    const std::size_t engineCount = configuration->mEngines.size();
    for (std::size_t engineIndex = 0; engineIndex < engineCount; ++engineIndex) {
      const std::shared_ptr<AudioEngine>& engineRef = configuration->mEngines[engineIndex];
      AudioEngine* const engine = engineRef.get();
      if (engine == nullptr || engine->mImpl == nullptr || engine->mImpl->mBanks.empty()) {
        continue;
      }

      const std::size_t bankCount = engine->mImpl->mBanks.size();
      for (std::size_t bankIndex = 0; bankIndex < bankCount; ++bankIndex) {
        auto* const loader = static_cast<AudioSoundBankLoader*>(engine->mImpl->mBanks.begin()[bankIndex]);
        if (loader == nullptr || ::_stricmp(bankName, loader->mName.c_str()) != 0) {
          continue;
        }
        return engineRef;
      }
    }

    return {};
  }

  /**
   * Allocates and binds `AudioEngineImpl`, initializes XACT + 3D audio lanes,
   * loads voice/sound path data, and applies startup listener/category state.
   */
  AudioEngine::AudioEngine(
    const scfa::StrArg voicePath
  )
    : mImpl(nullptr)
  {
    SoundConfiguration* const configuration = sSoundConfiguration.get();
    ReplaceAudioEngineImplPointer(mImpl, new AudioEngineImpl(this, configuration));

    if (configuration == nullptr || configuration->mNoSound != 0u || mImpl == nullptr) {
      return;
    }

    func_RetreiveXACTCOMInterface(mImpl);
    if (mImpl->mInstance == nullptr) {
      return;
    }

    scfa::MD5Context md5Context{};
    md5Context.Reset();
    md5Context.Update(
      configuration->mRuntimeParams.pGlobalSettingsBuffer, configuration->mRuntimeParams.globalSettingsBufferSize
    );
    const fa::string globalSettingsDigest = md5Context.Digest().ToString();
    scfa::Logf("MD5 of the global settings: %s", globalSettingsDigest.c_str());

    // Typed callback fields grow and align natively on x64.
    const int initializeResult = mImpl->mInstance->Initialize(&configuration->mRuntimeParams);
    if (initializeResult < 0) {
      // The HRESULT too (added in our engine implementation): "Unknown XACT Error" alone
      // doesn't say which.
      scfa::Warnf(
        "SND: Error initializing audio engine.\n%s (0x%08X)",
        func_SoundErrorCodeToMsg(initializeResult),
        static_cast<unsigned>(initializeResult)
      );
      configuration->mNoSound = 1u;
      return;
    }

    const int audio3dResult = func_AudioInitialize(mImpl->mInstance, mImpl->mAudioHandle);
    if (audio3dResult < 0) {
      scfa::Warnf("SND: Failed to initialise 3D audio.\n%s", func_SoundErrorCodeToMsg(audio3dResult));
      configuration->mNoSound = 1u;
      return;
    }

    // The 3D settings sized for the real output, and the notifications (see
    // ConfigureEngineForOutput).
    ConfigureEngineForOutput(*mImpl);

    scfa::Logf("MEM: %i bytes used by SND", 0);
    func_LoadSoundPath(mImpl, voicePath);

    if (CFG_GetArgOption("/nomusic", 0, nullptr)) {
      SetVolume("Music", 0.0f);
    }

    VTransform listenerTransform{};
    listenerTransform.pos_.x = 0.0f;
    listenerTransform.pos_.y = 0.0f;
    listenerTransform.pos_.z = 0.0f;
    SetListenerTransform(listenerTransform);
  }

  /**
   * Ensures global audio configuration exists, creates one `AudioEngine` object through the constructor lane, and
   * registers it into the process-global engine lane used by `SND_Frame`/`SND_Mute`.
   */
  std::shared_ptr<AudioEngine> AudioEngine::Create(
    const scfa::StrArg voicePath
  )
  {
    // This used to call a local EnsureSoundConfigurationForCreate() helper that
    // allocated a bare SoundConfiguration with mNoSound = 1 and
    // mHandleSoundEvent = nullptr, so the engine came up permanently muted with
    // no notification sink - zero "Wavebank prepared" lines.
    if (!sSoundConfiguration) {
      func_InitSound();
    }

    AudioEngine* const createdEngine = new AudioEngine(voicePath);

    std::shared_ptr<AudioEngine> result(createdEngine);
    if (sSoundConfiguration && createdEngine != nullptr) {
      RegisterEngineRef(*sSoundConfiguration, result);
    }

    return result;
  }

  /**
   * Detaches and destroys the current implementation object.
   */
  void AudioEngine::Shutdown()
  {
    const std::lock_guard<std::mutex> workGuard(sAudioWorkLock);
    AudioEngineImpl* const impl = mImpl;
    mImpl = nullptr;
    if (impl == nullptr) {
      return;
    }

    impl->~AudioEngineImpl();
    operator delete(impl);
  }

  void AudioEngine::LoadNewBanks(
    const scfa::StrArg voicePath
  )
  {
    if (mImpl != nullptr && mImpl->mInstance != nullptr) {
      func_LoadSoundPath(mImpl, voicePath, true);
    }
  }

  /**
   * Releases the active implementation object when present.
   */
  AudioEngine::~AudioEngine()
  {
    const std::lock_guard<std::mutex> workGuard(sAudioWorkLock);
    if (mImpl == nullptr) {
      return;
    }

    mImpl->~AudioEngineImpl();
    operator delete(mImpl);
  }

  /**
   * Reconstructs the listener transform from stored 3D listener axes.
   */
  VTransform AudioEngine::GetListenerTransform()
  {
    VTransform out{};
    if (mImpl == nullptr) {
      return out;
    }

    out.pos_.x = mImpl->mListener.mPosition.x;
    out.pos_.y = mImpl->mListener.mPosition.y;
    out.pos_.z = mImpl->mListener.mPosition.z;
    out.orient_ = BuildListenerOrientation(mImpl->mListener);
    return out;
  }

  /**
   * Initializes map/vector sentinels, 3D emitter/listener state, and DSP buffers.
   */
  AudioEngineImpl::AudioEngineImpl(
    AudioEngine* const engine,
    SoundConfiguration* const configuration
  )
    : mConfigs(configuration)
    , mEngine(engine)
    , mBanks{}
    , mHandles{}
    , mPausedCategoryNames{}
    , mInstance(nullptr)
    , mListener{}
    , mCategoryVolumes{}
    , mGlobalCategoryVolume(0.0f)
    , mSettings{}
    , mEmitter{}
    , mAudioHandle{}
  {

    // mPausedCategoryNames (fa::set<fa::string>) and mCategoryVolumes
    // (fa::map<std::uint16_t, float>) both construct themselves via their
    // own member initializers above -- see RbTree.h's `rb_tree()` ctor
    // citations for both instantiations.
    mGlobalCategoryVolume = 0.0f;

    std::memset(&mSettings, 0, sizeof(mSettings));
    mSettings.mSrcChannelCount = 1u;
    mSettings.mDstChannelCount = ResolveDstChannelCount(configuration);
    mSettings.mDelayTimes = new float[mSettings.mDstChannelCount];
    mSettings.mMatrixCoefficients = new float[mSettings.mDstChannelCount * mSettings.mSrcChannelCount];

    std::memset(&mEmitter, 0, sizeof(mEmitter));
    mEmitter.mChannelCount = 1u;
    mEmitter.mCone = nullptr;
    mEmitter.mPosition.x = 0.0f;
    mEmitter.mPosition.y = 0.0f;
    mEmitter.mPosition.z = 0.0f;
    mEmitter.mVelocity.x = 0.0f;
    mEmitter.mVelocity.y = 0.0f;
    mEmitter.mVelocity.z = 0.0f;
    mEmitter.mCurveDistanceScaler = 1.0f;
    mEmitter.mOrientFront.z = 1.0f;
    mEmitter.mOrientTop.y = 1.0f;

    std::memset(&mListener, 0, sizeof(mListener));
    std::memset(mAudioHandle, 0, sizeof(mAudioHandle));
  }

  /**
   * Releases banks/maps/3D buffers and the active XACT engine instance.
   */
  AudioEngineImpl::~AudioEngineImpl()
  {
#if SCFA_PLATFORM_WINDOWS
    {
      const std::lock_guard<std::mutex> guard(sOutputRecoveryLock);
      if (const auto found = OutputRecovery().find(this); found != OutputRecovery().end()) {
        for (RecoverableCue* const cue : found->second.mCues) {
          cue->Detach(true);
        }
        OutputRecovery().erase(found);
      }
    }
#endif
    // The banks and wave banks go first, while `mInstance` is still alive:
    // every loader's dtor calls `Destroy()` on an `IXACTSoundBank` /
    // `IXACTWaveBank` that the engine instance owns, so shutting the engine
    // down ahead of them leaves those dtors dispatching through freed vtables.
    DeleteSoundBankLoaders(mBanks.begin(), mBanks.end());
    mBanks.clear();

    DeleteWaveBankLoaders(mHandles.begin(), mHandles.end());
    mHandles.clear();

    if (mInstance != nullptr) {
      mInstance->ShutDown();
      mInstance->Release();
      mInstance = nullptr;
    }

    delete[] mSettings.mDelayTimes;
    mSettings.mDelayTimes = nullptr;
    delete[] mSettings.mMatrixCoefficients;
    mSettings.mMatrixCoefficients = nullptr;

    // The storage behind mBanks/mHandles is released by their own implicit
    // member destructors -- by then both ranges are empty.
    //
    // mCategoryVolumes (fa::map<std::uint16_t, float>) and mPausedCategoryNames
    // (fa::set<fa::string>) both tear themselves down via their own implicit
    // member destructors, which run AFTER this point in reverse declaration
    // order: mCategoryVolumes (declared later in AudioEngineImpl) destructs
    // before mPausedCategoryNames (declared earlier). See RbTree.h's
    // `~rb_tree()` citations for both instantiations.
  }

  /**
   * std::uint16_t bankId, IXACTCue**, AudioEngine*, std::uint16_t cueId, std::int32_t preloadOnly
   *
   * Dispatches cue playback through the current engine/bank selection.
   */
  int AudioEngine::Play(
    const std::uint16_t bankId,
    IXACTCue** const outCue,
    AudioEngine* const engine,
    const std::uint16_t cueId,
    const std::int32_t preloadOnly
  )
  {
    if (engine == nullptr || engine->mImpl == nullptr || engine->mImpl->mInstance == nullptr) {
      return 1;
    }

    AudioSoundBankLoader* const loader = FindBankLoader(engine->mImpl, bankId);
    if (loader == nullptr || loader->mBank == nullptr) {
      if (outCue != nullptr) {
        *outCue = nullptr;
      }
      return static_cast<int>(0x80004003u);
    }

    const std::lock_guard<std::mutex> workGuard(sAudioWorkLock);
    const int result =
      preloadOnly != 0 ? loader->mBank->Prepare(cueId, 0u, 0u, outCue) : loader->mBank->Play(cueId, 0u, 0u, outCue);
    if (result >= 0) {
#if SCFA_PLATFORM_WINDOWS
      // Added in our engine implementation: the caller keeps a cue that outlives a rebuild of this
      // engine on another output (SND_RecoverOutput). A play with no cue back has nothing to keep.
      if (outCue != nullptr && *outCue != nullptr) {
        std::set<RecoverableCue*>* registry = nullptr;
        {
          const std::lock_guard<std::mutex> guard(sOutputRecoveryLock);
          registry = &OutputRecovery()[engine->mImpl].mCues; // map nodes don't move
        }
        *outCue = new RecoverableCue(*registry, &sOutputRecoveryLock, *outCue, bankId, cueId, preloadOnly == 0);
      }
#endif
      return result;
    }

    // Every failure clears the cue, a play the instance limit refused too; only that one isn't
    // logged.
    if (outCue != nullptr) {
      *outCue = nullptr;
    }
    if (result == kXactErrInstanceLimitFailToPlay) {
      return result;
    }

    scfa::Warnf(
      "SND: Failed to play cue %i on bank %i [%s]\nXACT: %s",
      cueId,
      bankId,
      loader->mName.c_str(),
      func_SoundErrorCodeToMsg(result)
    );
    return result;
  }

  /**
   * Finds one loaded sound-bank index by case-insensitive bank name.
   */
  bool AudioEngine::GetBankIndex(
    const scfa::StrArg bankName,
    std::uint16_t* const outBankId
  )
  {
    if (bankName == nullptr || outBankId == nullptr || mImpl == nullptr || mImpl->mBanks.empty()) {
      return false;
    }

    const std::size_t bankCount = mImpl->mBanks.size();
    for (std::size_t bankIndex = 0; bankIndex < bankCount; ++bankIndex) {
      auto* const loader = static_cast<AudioSoundBankLoader*>(mImpl->mBanks.begin()[bankIndex]);
      if (loader == nullptr || ::_stricmp(loader->mName.c_str(), bankName) != 0) {
        continue;
      }

      *outBankId = static_cast<std::uint16_t>(bankIndex);
      return true;
    }

    return false;
  }

  /**
   * scfa::StrArg cueName, std::uint16_t bankId, std::uint16_t* outCueId
   *
   * Resolves one cue index from one loaded sound bank.
   */
  bool AudioEngine::GetCueIndex(
    const scfa::StrArg cueName,
    const std::uint16_t bankId,
    std::uint16_t* const outCueId
  )
  {
    if (cueName == nullptr || outCueId == nullptr || mImpl == nullptr || mImpl->mBanks.empty()) {
      return false;
    }

    const std::size_t bankCount = mImpl->mBanks.size();
    if (static_cast<std::size_t>(bankId) >= bankCount) {
      return false;
    }

    auto* const loader = static_cast<AudioSoundBankLoader*>(mImpl->mBanks.begin()[bankId]);
    if (loader == nullptr || loader->mBank == nullptr) {
      return false;
    }

    const std::uint16_t cueId = loader->mBank->GetCueIndex(cueName);
    *outCueId = cueId;
    return cueId != 0xFFFFu;
  }

  /**
   * scfa::StrArg category, bool paused Pauses or unpauses one named sound category and updates the paused category
   * tracking map on success.
   */
  void AudioEngine::SetPaused(
    const scfa::StrArg category,
    const bool paused
  )
  {
    if (mImpl == nullptr || mImpl->mInstance == nullptr || !IsCategoryArgValid(category)) {
      return;
    }

    const std::uint16_t categoryId = mImpl->mInstance->GetCategory(category);
    if (categoryId == kInvalidCategoryId) {
      scfa::Warnf("SND: SetPaused - Unknown Category [%s]", category);
      return;
    }

    const int result = mImpl->mInstance->Pause(categoryId, paused ? 1 : 0);
    if (result < 0) {
      scfa::Warnf("SND: Failed to pause category %s\n%s", category, func_SoundErrorCodeToMsg(result));
      return;
    }

    if (paused) {
      mImpl->mPausedCategoryNames.insert(category);
    } else {
      mImpl->mPausedCategoryNames.erase(category);
    }
  }

  /**
   * Stops all playing cues in one resolved XACT category.
   */
  void AudioEngine::StopAllSounds(
    const scfa::StrArg category,
    const bool immediately
  )
  {
    if (mImpl == nullptr || mImpl->mInstance == nullptr || !IsCategoryArgValid(category)) {
      return;
    }

    const std::uint16_t categoryId = mImpl->mInstance->GetCategory(category);
    if (categoryId == kInvalidCategoryId) {
      scfa::Warnf("SND: StopAllSounds - Unknown Category [%s]", category);
      return;
    }

    mImpl->mInstance->Stop(categoryId, immediately ? 1 : 0);
  }

  /**
   * Sets volume scalar for the named sound category.
   */
  void AudioEngine::SetVolume(
    const scfa::StrArg category,
    const float value
  )
  {
    if (mImpl == nullptr || mImpl->mInstance == nullptr || !IsCategoryArgValid(category)) {
      return;
    }

    const std::uint16_t categoryId = mImpl->mInstance->GetCategory(category);
    if (categoryId == kInvalidCategoryId) {
      scfa::Debugf("SND: SetVolume - UnknownCategory [%s]", category);
      return;
    }

    const int result = mImpl->mInstance->SetVolume(categoryId, value);
    if (result < 0) {
      scfa::Warnf("SND: Failed to set volume for category %s\n%s", category, func_SoundErrorCodeToMsg(result));
    }

    *FindOrInsertCategoryVolume(mImpl->mCategoryVolumes, categoryId) = value;
  }

  /**
   * Returns effective volume scalar for a category. Not a pure read: the real binary calls the same find-or-insert
   * helper `SetVolume` uses.
   */
  float AudioEngine::GetVolume(
    const scfa::StrArg category
  )
  {
    if (mImpl == nullptr || mImpl->mInstance == nullptr || !IsCategoryArgValid(category)) {
      return kDefaultCategoryVolume;
    }

    const std::uint16_t categoryId = mImpl->mInstance->GetCategory(category);
    if (categoryId == kInvalidCategoryId) {
      scfa::Debugf("SND: GetVolume - Unknown Category [%s]", category);
      return kDefaultCategoryVolume;
    }

    return *FindOrInsertCategoryVolume(mImpl->mCategoryVolumes, categoryId);
  }

  void AudioEngine::ScaleVolume(
    const scfa::StrArg category,
    const float scale
  )
  {
    if (mImpl == nullptr || mImpl->mInstance == nullptr || !IsCategoryArgValid(category)) {
      return;
    }

    const std::uint16_t categoryId = mImpl->mInstance->GetCategory(category);
    if (categoryId != kInvalidCategoryId) {
      (void)mImpl->mInstance->SetVolume(categoryId, GetVolume(category) * scale);
    }
  }

  /**
   * Updates listener transform for 3D cue calculations.
   */
  void AudioEngine::SetListenerTransform(
    const VTransform& transform
  )
  {
    if (mImpl == nullptr) {
      return;
    }

    mImpl->mListener.mPosition.x = transform.pos_.x;
    mImpl->mListener.mPosition.y = transform.pos_.y - 4.0f;
    mImpl->mListener.mPosition.z = transform.pos_.z;

    const float x = transform.orient_.x;
    const float y = transform.orient_.y;
    const float z = transform.orient_.z;
    const float w = transform.orient_.w;

    // Listener basis, scalar-first. Front is column 2 of the rotation matrix
    // (the local Z axis) and top is column 1 (the local Y axis).
    mImpl->mListener.mOrientFront.x = ((x * z) + (w * y)) * 2.0f;
    mImpl->mListener.mOrientFront.y = ((y * z) - (w * x)) * 2.0f;
    mImpl->mListener.mOrientFront.z = 1.0f - (((x * x) + (y * y)) * 2.0f);

    mImpl->mListener.mOrientTop.x = ((x * y) - (w * z)) * 2.0f;
    mImpl->mListener.mOrientTop.y = 1.0f - (((x * x) + (z * z)) * 2.0f);
    mImpl->mListener.mOrientTop.z = ((y * z) + (w * x)) * 2.0f;
  }

  float SND_ComputeDistantSoundGain(
    const float distance,
    const float minGain
  )
  {
    const float clampedMin = std::clamp(minGain, 0.0f, 1.0f);
    constexpr float kDistantFadeStart = 50.0f;
    constexpr float kDistantFadeEnd = 300.0f;
    if (distance <= kDistantFadeStart) {
      return 1.0f;
    }
    if (distance >= kDistantFadeEnd) {
      return clampedMin;
    }
    const float t = (distance - kDistantFadeStart) / (kDistantFadeEnd - kDistantFadeStart);
    return 1.0f - t * (1.0f - clampedMin);
  }

  /**
   * Applies one X3DAudio matrix and per-cue runtime variables (`Distance`, `DopplerPitchScalar`, `OrientationAngle`) to
   * the target cue.
   */
  int SND_Apply3DSettingsToCue(
    const Audio3DDspSettings* const settings,
    IXACTCue* const cue,
    const float distantSoundMinGain
  )
  {
    if (settings == nullptr || cue == nullptr) {
      return static_cast<int>(0x80004003u);
    }

    const bool distantEnabled = distantSoundMinGain > 0.0f;
    int result = 0;
    if (!distantEnabled) {
      result = cue->SetMatrixCoefficients(
        settings->mSrcChannelCount, settings->mDstChannelCount, settings->mMatrixCoefficients
      );
    } else if (
      settings->mMatrixCoefficients != nullptr && settings->mSrcChannelCount > 0u && settings->mDstChannelCount > 0u
    ) {
      const float gain = SND_ComputeDistantSoundGain(settings->mEmitterToListenerDistance, distantSoundMinGain);
      const std::size_t coeffCount =
        static_cast<std::size_t>(settings->mSrcChannelCount) * static_cast<std::size_t>(settings->mDstChannelCount);
      std::array<float, 64> stackScaled{};
      std::vector<float> heapScaled;
      float* scaledPtr = stackScaled.data();
      if (coeffCount > stackScaled.size()) {
        heapScaled.resize(coeffCount);
        scaledPtr = heapScaled.data();
      }
      for (std::size_t i = 0; i < coeffCount; ++i) {
        scaledPtr[i] = settings->mMatrixCoefficients[i] * gain;
      }
      result = cue->SetMatrixCoefficients(settings->mSrcChannelCount, settings->mDstChannelCount, scaledPtr);
    } else {
      result = cue->SetMatrixCoefficients(
        settings->mSrcChannelCount, settings->mDstChannelCount, settings->mMatrixCoefficients
      );
    }

    if (result < 0) {
      return result;
    }

    const std::uint16_t distanceVariable = cue->GetVariableIndex("Distance");
    const float xactDistance = distantEnabled ? 0.0f : settings->mEmitterToListenerDistance;
    result = cue->SetVariable(distanceVariable, xactDistance);
    if (result < 0) {
      return result;
    }

    const std::uint16_t dopplerVariable = cue->GetVariableIndex("DopplerPitchScalar");
    result = cue->SetVariable(dopplerVariable, settings->mDopplerFactor);
    if (result < 0) {
      return result;
    }

    const std::uint16_t orientationVariable = cue->GetVariableIndex("OrientationAngle");
    return cue->SetVariable(orientationVariable, settings->mEmitterToListenerAngle * 57.295776f);
  }

  /**
   * Applies 3D listener/emitter transform to an active cue. A failed apply is
   * warned about once per process (FAF hot-patch, see the body).
   */
  void AudioEngine::Calculate3D(
    const moho::math::Vector3f* const worldPos,
    AudioEngine* const engine,
    IXACTCue* const cue
  )
  {
    AudioEngineImpl* const impl = engine->mImpl;
    if (impl->mInstance == nullptr) {
      return;
    }

    std::memset(&impl->mEmitter, 0, sizeof(impl->mEmitter));
    impl->mEmitter.mChannelCount = 1;
    impl->mEmitter.mCone = nullptr;
    impl->mEmitter.mPosition.x = worldPos->x;
    impl->mEmitter.mPosition.y = worldPos->y;
    impl->mEmitter.mPosition.z = worldPos->z;
    impl->mEmitter.mVelocity.x = 0.0f;
    impl->mEmitter.mVelocity.y = 0.0f;
    impl->mEmitter.mVelocity.z = 0.0f;
    impl->mEmitter.mCurveDistanceScaler = 1.0f;
    impl->mEmitter.mOrientFront.z = 1.0f;
    impl->mEmitter.mOrientTop.y = 1.0f;

    const int calculateResult = func_X3DAudioCalculate(
      &impl->mEmitter, &impl->mListener, &impl->mSettings, static_cast<const void*>(impl->mAudioHandle)
    );
    if (calculateResult < 0) {
      scfa::Warnf("SND: XACT3DCalculate did not succeed.\n%s", func_SoundErrorCodeToMsg(calculateResult));
      return;
    }

    // snd_RetailSpatial: where the original's settings, sized from the speaker setting, didn't fit the
    // output, its SetMatrixCoefficients refused them with E_INVALIDARG and nothing was applied (see the
    // switch). The same refusal here, without passing XACT a matrix of the wrong size.
    constexpr int kHresultInvalidArg = static_cast<int>(0x80070057u);
    const bool distantEnabled = snd_DistantSounds > 0.0f;
    const bool retailRefuses = !distantEnabled && RetailSpatialOn() &&
      ResolveDstChannelCount(sSoundConfiguration.get()) != impl->mSettings.mDstChannelCount;
    const int applyResult =
      retailRefuses ? kHresultInvalidArg : SND_Apply3DSettingsToCue(&impl->mSettings, cue, snd_DistantSounds);
    if (applyResult < 0) {
      // The error-text lookup still runs before the test. The XACT3DCalculate warning
      // above keeps logging every time.
      static bool sApplyFailureLogged = false;
      const char* const errorText = func_SoundErrorCodeToMsg(applyResult);
      if (!sApplyFailureLogged) {
        scfa::Warnf("SND: XACT3DApply did not succeed.\n%s", errorText);
        sApplyFailureLogged = true;
      }
    }
  }

  /**
   * Queries one cue state through `IXACTCue::GetState` and returns true when
   * the state equals `0x20` (stopped).
   */
  bool AudioEngine::IsStopped(
    IXACTCue* const cue
  ) const
  {
    // This output local is reserved here; it is not a
    // pointer-valued cue state. Successful GetState calls overwrite it.
    int cueState = 0;
    if (mImpl->mInstance == nullptr || cue == nullptr) {
      return false;
    }

    const bool queryFailed = cue->GetState(&cueState) < 0;
    if (queryFailed) {
      const char* const errorText = func_SoundErrorCodeToMsg(static_cast<int>(queryFailed));
      scfa::Warnf("SND: %s", errorText);
    }

    return cueState == 0x20;
  }

#if SCFA_PLATFORM_WINDOWS
  namespace
  {
    /**
     * A rebuild waits this long after the last change Windows reported: one change of the default
     * arrives as several notifications (one per role), an unplugged device as two.
     */
    constexpr ULONGLONG kOutputSettleMs = 300u;
    /**
     * A rebuild that failed (no output left, or the new one refused) is tried again this often.
     */
    constexpr ULONGLONG kOutputRetryMs = 2000u;
    /**
     * Cues whose streaming wave bank is still being prepared are tried this long, then given up.
     */
    constexpr ULONGLONG kCueRestoreMs = 10000u;

    AudioOutputWatch* sOutputWatch = nullptr;
    bool sOutputWatchTried = false;
    std::uint32_t sOutputChangesSeen = 0u;
    bool sRebuildPending = false;
    bool sRebuildAll = false; // false: a retry, only for engines a failed rebuild left without one
    ULONGLONG sRebuildAt = 0u;

    /**
     * Makes the XACT instance on a thread in the multithreaded apartment, as the startup does
     * (USER_StartSoundEarly); the main thread's apartment is single-threaded (WinApp.cpp).
     */
    void CreateXactInstance(
      AudioEngineImpl& impl
    )
    {
      std::thread creator([&impl] {
        (void)::CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        try {
          func_RetreiveXACTCOMInterface(&impl);
        } catch (const XAudioError& error) {
          scfa::Warnf("%s", error.what());
          impl.mInstance = nullptr;
        }
      });
      creator.join();
    }

    /**
     * Brings one engine back on the current default output: destroys its cues' XACT cues, its banks and its XACT
     * instance, makes a new instance, sets it up as the constructor does.
     */
    bool RebuildEngineForOutput(
      AudioEngineImpl& impl,
      SoundConfiguration& configuration
    )
    {
      {
        const std::lock_guard<std::mutex> guard(sOutputRecoveryLock);
        if (const auto found = OutputRecovery().find(&impl); found != OutputRecovery().end()) {
          for (RecoverableCue* const cue : found->second.mCues) {
            cue->Detach();
          }
        }
      }
      for (std::size_t index = 0; index < impl.mBanks.size(); ++index) {
        auto* const loader = static_cast<AudioSoundBankLoader*>(impl.mBanks.begin()[index]);
        if (loader != nullptr && loader->mBank != nullptr) {
          loader->mBank->Destroy();
          loader->mBank = nullptr;
        }
      }
      for (std::size_t index = 0; index < impl.mHandles.size(); ++index) {
        auto* const loader = static_cast<AudioWaveBankLoaderBase*>(impl.mHandles.begin()[index]);
        if (loader != nullptr && loader->mWaveBank != nullptr) {
          loader->mWaveBank->Destroy();
          loader->mWaveBank = nullptr;
        }
      }
      if (impl.mInstance != nullptr) {
        impl.mInstance->ShutDown();
        impl.mInstance->Release();
        impl.mInstance = nullptr;
      }

      CreateXactInstance(impl);
      if (impl.mInstance == nullptr) {
        return false;
      }
      // XACT opens the default output (pRendererID is null), as at startup.
      const int initializeResult = impl.mInstance->Initialize(&configuration.mRuntimeParams);
      if (initializeResult < 0) {
        scfa::Warnf(
          "SND: Error initializing audio engine on the new output.\n%s (0x%08X)",
          func_SoundErrorCodeToMsg(initializeResult),
          static_cast<unsigned>(initializeResult)
        );
        impl.mInstance->Release();
        impl.mInstance = nullptr;
        return false;
      }
      const int audio3dResult = func_AudioInitialize(impl.mInstance, impl.mAudioHandle);
      if (audio3dResult < 0) {
        scfa::Warnf("SND: Failed to initialise 3D audio.\n%s", func_SoundErrorCodeToMsg(audio3dResult));
      }
      ConfigureEngineForOutput(impl);

      // Wave banks first, then sound banks, the order func_LoadSoundPath loads them in.
      for (std::size_t index = 0; index < impl.mHandles.size(); ++index) {
        auto* const loader = static_cast<AudioWaveBankLoaderBase*>(impl.mHandles.begin()[index]);
        if (loader == nullptr) {
          continue;
        }
        int result = 0;
        if (auto* const streaming = dynamic_cast<AudioStreamingWaveBankLoader*>(loader); streaming != nullptr) {
          // The same parameters as AudioStreamingWaveBankLoader::Load, on the file it kept open.
          AudioStreamingWaveBankCreateParams createParams{};
          createParams.file = streaming->mFileHandle;
          createParams.offset = 0u;
          createParams.flags = 0u;
          createParams.packetSize = 0x12u;
          result = impl.mInstance->CreateStreamingWaveBank(&createParams, &loader->mWaveBank);
          if (result >= 0) {
            AudioNotificationDesc notification{};
            notification.type = XACTNOTIFICATIONTYPE_WAVEBANKPREPARED;
            notification.pWaveBank = reinterpret_cast<IXACT3WaveBank*>(loader->mWaveBank);
            (void)impl.mInstance->RegisterNotification(&notification);
          }
        } else if (auto* const inMemory = dynamic_cast<AudioInMemoryWaveBankLoader*>(loader); inMemory != nullptr) {
          result = impl.mInstance->CreateInMemoryWaveBank(
            inMemory->mMappedBuffer.mBegin,
            static_cast<std::int32_t>(inMemory->mMappedBuffer.mEnd - inMemory->mMappedBuffer.mBegin),
            0u,
            0u,
            &loader->mWaveBank
          );
        }
        if (result < 0) {
          scfa::Warnf(
            "SND: Error loading WaveBank '%s' on the new output: %s (0x%08X)",
            loader->mName.c_str(),
            func_SoundErrorCodeToMsg(result),
            static_cast<unsigned>(result)
          );
          loader->mWaveBank = nullptr;
        }
      }
      std::size_t changedBanks = 0;
      for (std::size_t index = 0; index < impl.mBanks.size(); ++index) {
        auto* const loader = static_cast<AudioSoundBankLoader*>(impl.mBanks.begin()[index]);
        if (loader == nullptr) {
          continue;
        }
        {
          // The bank's bytes as read: XACT changed the buffer while the old bank played from it.
          const std::lock_guard<std::mutex> guard(sOutputRecoveryLock);
          const AudioOutputRecovery& recovery = OutputRecovery()[&impl];
          const auto file = recovery.mSoundBankFiles.find(loader);
          const std::size_t size = static_cast<std::size_t>(loader->mBuffer.mEnd - loader->mBuffer.mBegin);
          if (file != recovery.mSoundBankFiles.end() && file->second.size() == size && size != 0) {
            if (std::memcmp(loader->mBuffer.mBegin, file->second.data(), size) != 0) {
              std::memcpy(loader->mBuffer.mBegin, file->second.data(), size);
              ++changedBanks;
            }
          }
        }
        const int result = impl.mInstance->CreateSoundBank(
          loader->mBuffer.mBegin,
          static_cast<std::int32_t>(loader->mBuffer.mEnd - loader->mBuffer.mBegin),
          0u,
          0u,
          &loader->mBank
        );
        if (result < 0) {
          scfa::Warnf(
            "SND: Error loading SoundBank '%s' on the new output: %s (0x%08X, %u bytes)",
            loader->mName.c_str(),
            func_SoundErrorCodeToMsg(result),
            static_cast<unsigned>(result),
            static_cast<unsigned>(loader->mBuffer.mEnd - loader->mBuffer.mBegin)
          );
          loader->mBank = nullptr;
        }
      }
      if (changedBanks != 0) {
        scfa::Debugf("SND: %u sound banks made again from their file's bytes", static_cast<unsigned>(changedBanks));
      }

      // What the game set on the old instance: category volumes (the mute too, SND_Mute sets the
      // Global category's), paused categories, and global variables.
      for (const auto& [category, volume] : impl.mCategoryVolumes) {
        (void)impl.mInstance->SetVolume(category, volume);
      }
      for (const fa::string& category : impl.mPausedCategoryNames) {
        const std::uint16_t categoryId = impl.mInstance->GetCategory(category.c_str());
        if (categoryId != kInvalidCategoryId) {
          (void)impl.mInstance->Pause(categoryId, 1);
        }
      }
      const std::lock_guard<std::mutex> guard(sOutputRecoveryLock);
      AudioOutputRecovery& recovery = OutputRecovery()[&impl];
      for (const auto& [variable, value] : recovery.mGlobalVariables) {
        (void)impl.mInstance->SetGlobalVariable(variable, value);
      }
      recovery.mCuesPending = !recovery.mCues.empty();
      recovery.mCuesPendingSince = ::GetTickCount64();
      return true;
    }

    /**
     * Makes again, from the rebuilt sound banks, the cues the game still holds. A cue whose streaming wave bank is
     * still being prepared fails and is tried on the next frame, up to kCueRestoreMs; then the game sees it stopped.
     */
    void RestoreCues(
      AudioEngineImpl& impl
    )
    {
      const std::lock_guard<std::mutex> guard(sOutputRecoveryLock);
      const auto found = OutputRecovery().find(&impl);
      if (found == OutputRecovery().end() || !found->second.mCuesPending || impl.mInstance == nullptr) {
        return;
      }
      AudioOutputRecovery& recovery = found->second;
      const bool giveUp = ::GetTickCount64() - recovery.mCuesPendingSince > kCueRestoreMs;
      bool pending = false;
      std::size_t abandoned = 0;
      for (RecoverableCue* const cue : recovery.mCues) {
        AudioSoundBankLoader* const loader = FindBankLoader(&impl, cue->BankId());
        if (cue->Restore(loader != nullptr ? loader->mBank : nullptr)) {
          continue;
        }
        if (giveUp) {
          cue->Abandon();
          ++abandoned;
        } else {
          pending = true;
        }
      }
      recovery.mCuesPending = pending;
      if (abandoned != 0) {
        scfa::Warnf("SND: %u sounds didn't come back on the new output", static_cast<unsigned>(abandoned));
      }
    }
  } // namespace

  void SND_RecoverOutput()
  {
    SoundConfiguration* const configuration = sSoundConfiguration.get();
    if (configuration == nullptr || configuration->mNoSound != 0u || USER_SoundBuildPending()) {
      return;
    }
    if (!sOutputWatchTried) {
      sOutputWatchTried = true;
      sOutputWatch = AudioOutputWatch::Start();
      if (sOutputWatch != nullptr) {
        sOutputChangesSeen = sOutputWatch->Changes();
      }
    }

    const ULONGLONG now = ::GetTickCount64();
    if (sOutputWatch != nullptr && sOutputWatch->Changes() != sOutputChangesSeen) {
      sOutputChangesSeen = sOutputWatch->Changes();
      sRebuildPending = true;
      sRebuildAll = true;
      sRebuildAt = now + kOutputSettleMs;
    }
    if (sOutputLost.exchange(false, std::memory_order_acq_rel) && !sRebuildPending) {
      sRebuildPending = true;
      sRebuildAll = true;
      sRebuildAt = now;
    }

    const std::lock_guard<std::mutex> workGuard(sAudioWorkLock);
    if (sRebuildPending && now >= sRebuildAt) {
      sRebuildPending = false;
      std::size_t rebuilt = 0;
      std::size_t failed = 0;
      for (std::uint32_t index = 0; index < configuration->EngineCount(); ++index) {
        AudioEngineImpl* const impl = configuration->EngineImplAt(index);
        if (impl == nullptr || (!sRebuildAll && impl->mInstance != nullptr)) {
          continue;
        }
        if (RebuildEngineForOutput(*impl, *configuration)) {
          ++rebuilt;
        } else {
          ++failed;
        }
      }
      const bool retrying = !sRebuildAll;
      if (failed != 0) {
        sRebuildPending = true;
        sRebuildAll = false;
        sRebuildAt = now + kOutputRetryMs;
      }
      // A retry that failed again isn't logged: with no output left it fails every 2 s.
      if (!retrying || failed == 0) {
        scfa::Logf(
          "SND: the sound output changed; %u audio engines rebuilt on the default output, %u failed%s",
          static_cast<unsigned>(rebuilt),
          static_cast<unsigned>(failed),
          failed != 0 ? " (trying again every 2 s)" : ""
        );
      }
    }
    for (std::uint32_t index = 0; index < configuration->EngineCount(); ++index) {
      if (AudioEngineImpl* const impl = configuration->EngineImplAt(index); impl != nullptr) {
        RestoreCues(*impl);
      }
    }
  }
#else
  void SND_RecoverOutput() {}
#endif
} // namespace moho
