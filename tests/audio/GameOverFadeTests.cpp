// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The world's sounds fade out once the game is over (snd_GameOverFade). The manager runs with
// /nosound; the engine here writes down what the fade asks of XACT.
#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string_view>
#include <utility>
#include <vector>

#include "moho/audio/AudioEngine.h"
#include "moho/audio/CSndParams.h"
#include "moho/audio/CUserSoundManager.h"
#include "moho/audio/SAudioRequest.h"
#include "moho/misc/StartupHelpers.h"
#include "moho/sim/CWldSession.h"
#include "moho/sim/WldSessionState.h"

namespace
{
  constexpr std::uint16_t kGlobal = 0;
  constexpr std::uint16_t kWorld = 3;
  constexpr std::uint16_t kInterface = 9;

  class FakeXactEngine final : public moho::IXACTEngine
  {
  public:
    std::int32_t __stdcall QueryInterface(
      const void*,
      void**
    ) override
    {
      return -1;
    }
    std::uint32_t __stdcall AddRef() override
    {
      return 1;
    }
    std::uint32_t __stdcall Release() override
    {
      return 1;
    }
    std::int32_t __stdcall GetRendererCount(
      std::uint16_t*
    ) override
    {
      return -1;
    }
    std::int32_t __stdcall GetRendererDetails(
      std::uint16_t,
      void*
    ) override
    {
      return -1;
    }
    std::int32_t __stdcall GetFinalMixFormat(
      void*
    ) override
    {
      return -1;
    }
    std::int32_t __stdcall Initialize(
      const moho::AudioRuntimeParams*
    ) override
    {
      return -1;
    }
    void __stdcall ShutDown() override {}
    std::int32_t __stdcall DoWork() override
    {
      return 0;
    }
    std::int32_t __stdcall CreateSoundBank(
      const void*,
      std::int32_t,
      std::uint32_t,
      std::uint32_t,
      moho::IXACTSoundBank**
    ) override
    {
      return -1;
    }
    std::int32_t __stdcall CreateInMemoryWaveBank(
      const void*,
      std::int32_t,
      std::uint32_t,
      std::uint32_t,
      moho::IXACTWaveBank**
    ) override
    {
      return -1;
    }
    std::int32_t __stdcall CreateStreamingWaveBank(
      const void*,
      moho::IXACTWaveBank**
    ) override
    {
      return -1;
    }
    std::int32_t __stdcall PrepareWave(
      std::uint32_t,
      const char*,
      std::uint16_t,
      std::uint32_t,
      std::uint32_t,
      std::uint8_t,
      void**
    ) override
    {
      return -1;
    }
    std::int32_t __stdcall PrepareInMemoryWave(
      std::uint32_t,
      const void*,
      std::uint32_t*,
      std::uint8_t*,
      std::uint32_t,
      std::uint8_t,
      void**
    ) override
    {
      return -1;
    }
    std::int32_t __stdcall PrepareStreamingWave(
      std::uint32_t,
      const void*,
      const void*,
      std::uint32_t,
      std::uint32_t*,
      std::uint32_t,
      std::uint8_t,
      void**
    ) override
    {
      return -1;
    }
    std::int32_t __stdcall RegisterNotification(
      const moho::AudioNotificationDesc*
    ) override
    {
      return 0;
    }
    std::int32_t __stdcall UnRegisterNotification(
      const moho::AudioNotificationDesc*
    ) override
    {
      return 0;
    }
    std::uint16_t __stdcall GetCategory(
      const char* const name
    ) override
    {
      const std::string_view category(name);
      return category == "Global" ? kGlobal
        : category == "World"     ? kWorld
        : category == "Interface" ? kInterface
                                  : 0xFFFF;
    }
    void __stdcall Stop(
      const std::uint16_t category,
      const std::int32_t flags
    ) override
    {
      mStops.emplace_back(category, flags);
      if (category == kWorld) {
        mWorldVolumeAtStop = mWorldVolume;
      }
    }
    std::int32_t __stdcall SetVolume(
      const std::uint16_t category,
      const float volume
    ) override
    {
      if (category == kWorld) {
        mWorldVolume = volume;
      } else {
        ++mOtherVolumesSet;
      }
      return 0;
    }
    std::int32_t __stdcall Pause(
      std::uint16_t,
      std::int32_t
    ) override
    {
      return 0;
    }
    std::uint16_t __stdcall GetGlobalVariableIndex(
      const char*
    ) override
    {
      return 0xFFFF;
    }
    std::int32_t __stdcall SetGlobalVariable(
      std::uint16_t,
      float
    ) override
    {
      return 0;
    }
    std::int32_t __stdcall GetGlobalVariable(
      std::uint16_t,
      float*
    ) override
    {
      return -1;
    }

    /**
     * How often the world's sounds were stopped at once, without the fade-out their data asks for.
     */
    [[nodiscard]] int WorldStops() const
    {
      int stops = 0;
      for (const auto& [category, flags] : mStops) {
        stops += category == kWorld && flags == 1 ? 1 : 0;
      }
      return stops;
    }

    float mWorldVolume = -1.0f;
    float mWorldVolumeAtStop = -1.0f;
    int mOtherVolumesSet = 0;
    std::vector<std::pair<std::uint16_t, std::int32_t>> mStops;
  };

  class GameOverFade : public ::testing::Test
  {
  protected:
    void SetUp() override
    {
      moho::SND_Shutdown();
      moho::CFG_SetLaunchArgs({"/nosound"});
      mManager = std::make_unique<moho::CUserSoundManager>();

      // Built while no sound configuration exists, so AudioEngine::AudioEngine skips XACT.
      std::unique_ptr<moho::SoundConfiguration> configuration = std::move(moho::sSoundConfiguration);
      mEngine = std::make_shared<moho::AudioEngine>("test");
      moho::sSoundConfiguration = std::move(configuration);
      if (moho::sSoundConfiguration == nullptr) {
        moho::sSoundConfiguration = std::make_unique<moho::SoundConfiguration>();
      }
      moho::sSoundConfiguration->mNoSound = 0u;
      moho::sSoundConfiguration->mEngines.push_back(mEngine);
      mEngine->mImpl->mInstance = &mXact;
      mManager->mVoiceEngine = mEngine;
      mParams.mEngine = mEngine;
      mParams.mResolvePolicy = 1u; // resolved

      moho::gActiveWldSession = &Session();
      moho::snd_GameOverFade = 2.0f;
      mManager->SetVolume("World", 0.8f); // the player's, from the options
      mXact.mOtherVolumesSet = 0;
    }

    void TearDown() override
    {
      moho::snd_GameOverFade = 2.0f;
      moho::gActiveWldSession = nullptr;
      mEngine->mImpl->mInstance = nullptr;
      mManager.reset();
      moho::SND_Shutdown();
      mEngine.reset();
      moho::CFG_ClearLaunchArgs();
    }

    [[nodiscard]] moho::CWldSession& Session()
    {
      return *reinterpret_cast<moho::CWldSession*>(mSession);
    }

    void Frames(
      const int count,
      const float seconds
    )
    {
      for (int frame = 0; frame < count; ++frame) {
        mManager->Frame(0.0f, seconds);
      }
    }

    /**
     * Whether a beat that asks for a unit's one-shot sound gets as far as playing it.
     */
    [[nodiscard]] bool ABeatPlaysItsSounds()
    {
      mManager->mRecentOneShotKeys.Clear();
      scfa::fastvector<moho::SAudioRequest> requests;
      moho::SAudioRequest request{};
      request.params = &mParams;
      request.requestType = moho::EAudioRequestType::EntitySound;
      requests.PushBack(request);
      mManager->UpdateSoundRequests(requests);
      return mManager->mRecentOneShotKeys.Size() == 1;
    }

    FakeXactEngine mXact;
    moho::CSndParams mParams{"Test", "Shot", nullptr, nullptr, std::weak_ptr<moho::AudioEngine>{}};
    std::unique_ptr<moho::CUserSoundManager> mManager;
    std::shared_ptr<moho::AudioEngine> mEngine;
    alignas(moho::CWldSession) std::byte mSession[sizeof(moho::CWldSession)]{};
  };
} // namespace

TEST_F(
  GameOverFade,
  TheWorldGoesSilentOverTheFadeThenStopsAndTheVolumeReturns
)
{
  Frames(4, 0.5f);
  EXPECT_FLOAT_EQ(mXact.mWorldVolume, 0.8f); // the game still runs

  Session().IsGameOver = 1;
  Frames(2, 0.5f);
  EXPECT_FLOAT_EQ(mXact.mWorldVolume, 0.4f);
  EXPECT_EQ(mXact.WorldStops(), 0);
  Frames(1, 0.5f);
  EXPECT_FLOAT_EQ(mXact.mWorldVolume, 0.2f);
  Frames(1, 0.5f);
  EXPECT_EQ(mXact.WorldStops(), 1);
  EXPECT_FLOAT_EQ(mXact.mWorldVolumeAtStop, 0.0f);
  EXPECT_FLOAT_EQ(mXact.mWorldVolume, 0.0f); // for this frame, until the stop is through

  Frames(20, 0.5f);
  EXPECT_FLOAT_EQ(mXact.mWorldVolume, 0.8f); // sounds the interface plays in this category
  EXPECT_EQ(mXact.WorldStops(), 1);
  EXPECT_EQ(mXact.mOtherVolumesSet, 0);
  EXPECT_EQ(mXact.mStops.size(), 1u);
}

TEST_F(
  GameOverFade,
  ABeatAfterTheEndPlaysNothing
)
{
  EXPECT_TRUE(ABeatPlaysItsSounds());
  Session().IsGameOver = 1; // the last beat plays its sounds before this
  EXPECT_FALSE(ABeatPlaysItsSounds());
  Frames(10, 0.5f);
  EXPECT_FALSE(ABeatPlaysItsSounds()); // a single step or another focus army sends one
  Session().IsGameOver = 0;
  EXPECT_TRUE(ABeatPlaysItsSounds());
}

TEST_F(
  GameOverFade,
  ThePlayersVolumeIsKeptAndAChangeDuringTheFadeCounts
)
{
  Session().IsGameOver = 1;
  Frames(2, 0.5f);
  EXPECT_FLOAT_EQ(mManager->GetVolume("World"), 0.8f);
  EXPECT_FLOAT_EQ(mXact.mWorldVolume, 0.4f);

  mManager->SetVolume("World", 0.4f);
  Frames(1, 0.5f);
  EXPECT_FLOAT_EQ(mXact.mWorldVolume, 0.1f);
  Frames(2, 0.5f);
  EXPECT_FLOAT_EQ(mXact.mWorldVolume, 0.4f);
}

TEST_F(
  GameOverFade,
  AReplayThatSeeksBackGetsItsSoundsBack
)
{
  Session().IsGameOver = 1;
  Frames(3, 0.5f);
  ASSERT_FLOAT_EQ(mXact.mWorldVolume, 0.2f);

  mManager->StopAllSounds(); // as CWldSession::ResetForNewReplaySim does
  Session().IsGameOver = 0;
  EXPECT_FLOAT_EQ(mXact.mWorldVolume, 0.8f);
  Frames(20, 0.5f);
  EXPECT_FLOAT_EQ(mXact.mWorldVolume, 0.8f);
  EXPECT_EQ(mXact.WorldStops(), 0);
}

TEST_F(
  GameOverFade,
  ASeekThatEndsAtTheEndAgainWithinOneFrameFadesAgain
)
{
  Session().IsGameOver = 1;
  Frames(10, 0.5f);
  ASSERT_EQ(mXact.WorldStops(), 1);

  mManager->StopAllSounds(); // back, and forward to the end before the next frame
  Frames(2, 0.5f);
  EXPECT_FLOAT_EQ(mXact.mWorldVolume, 0.4f);
  Frames(2, 0.5f);
  EXPECT_EQ(mXact.WorldStops(), 2);
}

TEST_F(
  GameOverFade,
  ASessionThatIsGoneGivesTheVolumeBack
)
{
  Session().IsGameOver = 1;
  Frames(3, 0.5f);
  moho::gActiveWldSession = nullptr;
  Frames(1, 0.5f);
  EXPECT_FLOAT_EQ(mXact.mWorldVolume, 0.8f);
  EXPECT_EQ(mXact.WorldStops(), 0);
}

TEST_F(
  GameOverFade,
  ZeroKeepsTheOriginalsSounds
)
{
  moho::snd_GameOverFade = 0.0f;
  Session().IsGameOver = 1;
  Frames(20, 0.5f);
  EXPECT_FLOAT_EQ(mXact.mWorldVolume, 0.8f);
  EXPECT_EQ(mXact.WorldStops(), 0);
  EXPECT_TRUE(ABeatPlaysItsSounds());
}

TEST_F(
  GameOverFade,
  TurningItOffDuringTheFadeGivesTheVolumeBack
)
{
  Session().IsGameOver = 1;
  Frames(3, 0.5f);
  moho::snd_GameOverFade = 0.0f;
  Frames(1, 0.5f);
  EXPECT_FLOAT_EQ(mXact.mWorldVolume, 0.8f);
}
