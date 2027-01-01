// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The manager runs with /nosound; a test that needs an engine adds one that no audio device
// backs.
#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

#include "moho/audio/AudioEngine.h"
#include "moho/audio/CSndParams.h"
#include "moho/audio/CUserSoundManager.h"
#include "moho/audio/HSound.h"
#include "moho/misc/StartupHelpers.h"
#include "moho/task/CTask.h"
#include "moho/task/CTaskThread.h"

namespace moho
{
  struct ScriptSoundTestAccess
  {
    static HSound* CreateScriptSound(
      CUserSoundManager& manager,
      CSndParams* const params,
      AudioEngine* const engine,
      IXACTCue* const cue
    )
    {
      return manager.CreateScriptSound(params, engine, cue);
    }
  };
} // namespace moho

namespace
{
  using LoopNode = moho::TDatListItem<moho::HSound, void>;

  struct CueLog
  {
    int stops = 0;
    std::int32_t lastStopFlags = -1;
    int destroys = 0;
    std::int32_t state = 0x20; // XACT_CUESTATE_STOPPED; 0x08 is XACT_CUESTATE_PLAYING
  };

  class FakeCue final : public moho::IXACTCue
  {
  public:
    explicit FakeCue(
      CueLog& log
    )
      : mLog(log)
    {}

    std::int32_t __stdcall Play() override
    {
      return 0;
    }
    void __stdcall Stop(
      const std::int32_t stopFlags
    ) override
    {
      ++mLog.stops;
      mLog.lastStopFlags = stopFlags;
    }
    std::int32_t __stdcall GetState(
      std::int32_t* const outState
    ) override
    {
      *outState = mLog.state;
      return 0;
    }
    std::int32_t __stdcall Destroy() override
    {
      ++mLog.destroys;
      delete this;
      return 0;
    }
    void __stdcall Reserved10() override {}
    void __stdcall Reserved14() override {}
    void __stdcall Reserved18() override {}
    void __stdcall Reserved1C() override {}
    std::int32_t __stdcall SetMatrixCoefficients(
      std::uint32_t,
      std::uint32_t,
      const float*
    ) override
    {
      return 0;
    }
    std::uint16_t __stdcall GetVariableIndex(
      const char*
    ) override
    {
      return 0u;
    }
    std::int32_t __stdcall SetVariable(
      std::uint16_t,
      float
    ) override
    {
      return 0;
    }

  private:
    CueLog& mLog;
  };

  /**
   * The script a Lua thread runs: a handle's signal resumes it; deleting the handle unsignalled
   * destroys its thread, which pops this task (CTaskEvent::~CTaskEvent).
   */
  class WaitingScript final : public moho::CTask
  {
  public:
    explicit WaitingScript(
      moho::CTaskThread* const thread
    )
      : CTask(thread, false)
    {}

    int Execute() override
    {
      return 0;
    }
  };

  class ScriptSoundReap : public ::testing::Test
  {
  protected:
    void SetUp() override
    {
      moho::SND_Shutdown();
      moho::CFG_SetLaunchArgs({"/nosound"});
      mManager = std::make_unique<moho::CUserSoundManager>();
    }

    void TearDown() override
    {
      for (const std::shared_ptr<moho::AudioEngine>& engine : mEngines) {
        if (engine->mImpl != nullptr) {
          engine->mImpl->mInstance = nullptr;
        }
      }
      mManager.reset();
      moho::SND_Shutdown();
      mEngines.clear();
      moho::CFG_ClearLaunchArgs();
    }

    /**
     * An engine the sound parameters resolve to, with no audio device: built while no sound configuration exists, so
     * AudioEngine::AudioEngine skips XACT.
     */
    std::shared_ptr<moho::AudioEngine> AddEngine()
    {
      std::unique_ptr<moho::SoundConfiguration> configuration = std::move(moho::sSoundConfiguration);
      auto engine = std::make_shared<moho::AudioEngine>("test");
      moho::sSoundConfiguration = std::move(configuration);
      if (moho::sSoundConfiguration == nullptr) {
        moho::sSoundConfiguration = std::make_unique<moho::SoundConfiguration>();
      }
      moho::sSoundConfiguration->mNoSound = 0u;
      moho::sSoundConfiguration->mEngines.push_back(engine);
      engine->mImpl->mInstance = reinterpret_cast<decltype(moho::AudioEngineImpl::mInstance)>(&mUnusedInstance);
      mEngines.push_back(engine);

      mParams.mEngine = engine;
      mParams.mResolvePolicy = 1u; // resolved
      return engine;
    }

    /**
     * A handle as ScriptPlaySound makes it for a cue played on `engine`.
     */
    moho::HSound* AddSound(
      moho::IXACTCue* const cue,
      const bool ducks,
      const std::shared_ptr<moho::AudioEngine>& engine = {}
    )
    {
      moho::HSound* const sound =
        moho::ScriptSoundTestAccess::CreateScriptSound(*mManager, &mParams, engine.get(), cue);
      sound->mAffectsDucking = ducks ? 1u : 0u;
      return sound;
    }

    /**
     * A shut-down engine took its cues; on Windows their wrappers stay, for the handle to destroy
     * (RecoverableCue::Detach). The fake outlives the engine that would have freed a real cue.
     */
    static void ExpectOrphanedCueReleased(
      const CueLog& log,
      moho::IXACTCue* const cue
    )
    {
#if SCFA_PLATFORM_WINDOWS
      (void)cue;
      EXPECT_EQ(log.destroys, 1);
#else
      EXPECT_EQ(log.destroys, 0);
      (void)cue->Destroy();
#endif
    }

    std::size_t ActiveCount() const
    {
      const auto* const sentinel = static_cast<const LoopNode*>(&mManager->mActiveLoops);
      std::size_t count = 0;
      for (const LoopNode* node = mManager->mActiveLoops.mNext; node != sentinel; node = node->mNext) {
        ++count;
      }
      return count;
    }

    moho::CSndParams mParams{"Music", "Battle", nullptr, nullptr, std::weak_ptr<moho::AudioEngine>{}};
    std::unique_ptr<moho::CUserSoundManager> mManager;
    std::vector<std::shared_ptr<moho::AudioEngine>> mEngines;
    alignas(std::max_align_t) unsigned char mUnusedInstance[64]{};
  };
} // namespace

TEST_F(
  ScriptSoundReap,
  AHandleWithoutACueIsSignalledOnce
)
{
  moho::HSound sound(&mParams);
  EXPECT_TRUE(sound.UpdateLoopCompletionState({}));
  EXPECT_TRUE(sound.mTriggered);
  EXPECT_FALSE(sound.UpdateLoopCompletionState({}));
}

TEST_F(
  ScriptSoundReap,
  AFrameReleasesEachFinishedHandleAndTheDuckingItHolds
)
{
  const std::shared_ptr<moho::AudioEngine> engine = AddEngine();
  CueLog log;
  (void)AddSound(new FakeCue(log), true, engine);
  (void)AddSound(nullptr, false);
  mManager->mActiveDuckingSounds = 1;
  mManager->mDuckMode = 1;
  mManager->mDuckElapsedSeconds = 1.5f;
  mManager->mDuckLengthVar.mResolved = 1u; // DuckLength found
  mManager->mDuckLengthVar.mState = 0u;

  mManager->Frame(0.0f, 0.0f);

  EXPECT_EQ(ActiveCount(), 0u);
  EXPECT_EQ(log.stops, 1);
  EXPECT_EQ(log.lastStopFlags, 1);
  EXPECT_EQ(log.destroys, 1);
  EXPECT_EQ(mManager->mActiveDuckingSounds, 0);
  EXPECT_EQ(mManager->mDuckMode, 2); // the music fades back in
  EXPECT_EQ(mManager->mDuckElapsedSeconds, 0.0f);
}

TEST_F(
  ScriptSoundReap,
  AFrameKeepsTheDuckingWhileAnotherDuckingCueStillPlays
)
{
  const std::shared_ptr<moho::AudioEngine> engine = AddEngine();
  CueLog finished;
  CueLog playing;
  playing.state = 0x08;
  (void)AddSound(new FakeCue(finished), true, engine);
  (void)AddSound(new FakeCue(playing), true, engine);
  mManager->mActiveDuckingSounds = 2;
  mManager->mDuckMode = 1;
  mManager->mDuckLengthVar.mResolved = 1u; // DuckLength found
  mManager->mDuckLengthVar.mState = 0u;

  mManager->Frame(0.0f, 0.0f);

  ASSERT_EQ(ActiveCount(), 1u);
  EXPECT_EQ(mManager->mActiveDuckingSounds, 1);
  EXPECT_EQ(mManager->mDuckMode, 1); // the music stays down

  playing.state = 0x20;
  mManager->Frame(0.0f, 0.0f);

  EXPECT_EQ(ActiveCount(), 0u);
  EXPECT_EQ(mManager->mActiveDuckingSounds, 0);
  EXPECT_EQ(mManager->mDuckMode, 2); // and fades back in after the last one
}

TEST_F(
  ScriptSoundReap,
  AFrameKeepsAHandleAlreadySignalled
)
{
  const std::shared_ptr<moho::AudioEngine> engine = AddEngine();
  CueLog log;
  moho::HSound* const sound = AddSound(new FakeCue(log), false, engine);
  sound->EventSetSignaled(true);

  mManager->Frame(0.0f, 0.0f);

  ASSERT_EQ(ActiveCount(), 1u);
  EXPECT_EQ(log.stops, 0);
  mManager->ScriptStopSound(sound, true);
  EXPECT_EQ(ActiveCount(), 0u);
  EXPECT_EQ(log.destroys, 1);
}

TEST_F(
  ScriptSoundReap,
  AFrameKeepsAPlayingHandleAndReleasesItOnceItsCueStops
)
{
  const std::shared_ptr<moho::AudioEngine> engine = AddEngine();
  CueLog log;
  log.state = 0x08;
  moho::HSound* const sound = AddSound(new FakeCue(log), false, engine);
  moho::CTaskStage stage;
  auto* const waiter = new moho::CTaskThread(&stage); // a Lua thread in WaitFor(sound)
  WaitingScript script(waiter);
  (void)sound->EventWait(waiter);

  mManager->Frame(0.0f, 0.0f);

  ASSERT_EQ(ActiveCount(), 1u);
  EXPECT_FALSE(sound->mTriggered);
  EXPECT_TRUE(waiter->mStaged);
  EXPECT_EQ(log.stops, 0);

  log.state = 0x20;
  mManager->Frame(0.0f, 0.0f);

  EXPECT_EQ(ActiveCount(), 0u);
  EXPECT_FALSE(waiter->mStaged);
  EXPECT_EQ(waiter->mTaskTop, &script); // resumed, not destroyed
  EXPECT_EQ(log.stops, 1);
  EXPECT_EQ(log.destroys, 1);
  stage.Teardown();
}

TEST_F(
  ScriptSoundReap,
  AFrameReleasesAHandleWhoseEngineWasShutDownWithoutTouchingItsCue
)
{
  const std::shared_ptr<moho::AudioEngine> engine = AddEngine();
  CueLog log;
  auto* const cue = new FakeCue(log);
  moho::HSound* const sound = AddSound(cue, true, engine);
  moho::CTaskStage stage;
  auto* const waiter = new moho::CTaskThread(&stage); // a Lua thread in WaitFor(sound)
  WaitingScript script(waiter);
  (void)sound->EventWait(waiter);
  mManager->mActiveDuckingSounds = 1;
  engine->mImpl->mInstance = nullptr;
  engine->Shutdown(); // as AudioSetLanguage does to a voice engine; its cues go with it

  mManager->Frame(0.0f, 0.0f);

  EXPECT_EQ(ActiveCount(), 0u);
  EXPECT_FALSE(waiter->mStaged);
  EXPECT_EQ(waiter->mTaskTop, &script); // resumed, not destroyed
  EXPECT_EQ(log.stops, 0);
  EXPECT_EQ(mManager->mActiveDuckingSounds, 0);
  ExpectOrphanedCueReleased(log, cue);
  stage.Teardown();
}

TEST_F(
  ScriptSoundReap,
  AFrameReleasesAHandleWhoseEngineWasShutDownWhenNoEngineStartsAfterIt
)
{
  const std::shared_ptr<moho::AudioEngine> engine = AddEngine();
  CueLog log;
  auto* const cue = new FakeCue(log);
  (void)AddSound(cue, false, engine);
  engine->mImpl->mInstance = nullptr;
  engine->Shutdown();
  moho::sSoundConfiguration->mNoSound = 1u; // as when the next engine fails to start

  mManager->Frame(0.0f, 0.0f);

  EXPECT_EQ(ActiveCount(), 0u);
  EXPECT_EQ(log.stops, 0);
  ExpectOrphanedCueReleased(log, cue);
}

TEST_F(
  ScriptSoundReap,
  AFrameAsksTheEngineAHandlePlaysOnNotTheOneItsParametersResolveTo
)
{
  const std::shared_ptr<moho::AudioEngine> oldEngine = AddEngine();
  const std::shared_ptr<moho::AudioEngine> newEngine = AddEngine();
  mParams.mEngine = oldEngine; // resolved before AudioSetLanguage replaced it
  oldEngine->mImpl->mInstance = nullptr;
  oldEngine->Shutdown();
  CueLog log;
  log.state = 0x08;
  moho::HSound* const sound = AddSound(new FakeCue(log), false, newEngine);

  mManager->Frame(0.0f, 0.0f);

  ASSERT_EQ(ActiveCount(), 1u);
  EXPECT_FALSE(sound->mTriggered);
  EXPECT_EQ(log.stops, 0);

  log.state = 0x20;
  mManager->Frame(0.0f, 0.0f);

  EXPECT_EQ(ActiveCount(), 0u);
  EXPECT_EQ(log.stops, 1);
  EXPECT_EQ(log.destroys, 1);
}

TEST_F(
  ScriptSoundReap,
  StoppingAHandleWhoseEngineWasShutDownLeavesItsCueAlone
)
{
  const std::shared_ptr<moho::AudioEngine> engine = AddEngine();
  CueLog log;
  auto* const cue = new FakeCue(log);
  moho::HSound* const sound = AddSound(cue, false, engine);
  engine->mImpl->mInstance = nullptr;
  engine->Shutdown();

  mManager->ScriptStopSound(sound, true);

  EXPECT_EQ(ActiveCount(), 0u);
  EXPECT_EQ(log.stops, 0);
  ExpectOrphanedCueReleased(log, cue);
}

TEST_F(
  ScriptSoundReap,
  StoppingAHandleWhoseEngineWasShutDownWithADelayLeavesItForTheFrame
)
{
  const std::shared_ptr<moho::AudioEngine> engine = AddEngine();
  CueLog log;
  auto* const cue = new FakeCue(log);
  moho::HSound* const sound = AddSound(cue, false, engine);
  engine->mImpl->mInstance = nullptr;
  engine->Shutdown();

  mManager->ScriptStopSound(sound, false); // as the music script does before its WaitFor

  ASSERT_EQ(ActiveCount(), 1u);
  EXPECT_EQ(log.stops, 0);

  mManager->Frame(0.0f, 0.0f);

  EXPECT_EQ(ActiveCount(), 0u);
  EXPECT_EQ(log.stops, 0);
  ExpectOrphanedCueReleased(log, cue);
}

TEST_F(
  ScriptSoundReap,
  StopAllSoundsLeavesTheCueOfAHandleWhoseEngineWasShutDownAlone
)
{
  const std::shared_ptr<moho::AudioEngine> engine = AddEngine();
  CueLog orphanedLog;
  auto* const orphanedCue = new FakeCue(orphanedLog);
  (void)AddSound(orphanedCue, true, engine);
  const std::shared_ptr<moho::AudioEngine> liveEngine = AddEngine();
  CueLog liveLog;
  liveLog.state = 0x08;
  (void)AddSound(new FakeCue(liveLog), false, liveEngine);
  mManager->mActiveDuckingSounds = 1;
  engine->mImpl->mInstance = nullptr;
  engine->Shutdown();

  mManager->StopAllSounds();

  EXPECT_EQ(ActiveCount(), 0u);
  EXPECT_EQ(orphanedLog.stops, 0);
  ExpectOrphanedCueReleased(orphanedLog, orphanedCue);
  EXPECT_EQ(mManager->mActiveDuckingSounds, 0);
  EXPECT_EQ(liveLog.stops, 1);
  EXPECT_EQ(liveLog.destroys, 1);
}
