// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "headless/LiveLockstep.h"

// Added in our engine implementation (issue #720, docs/network/CARRIED_PLAYERS_LOBBY.md): a simulating PC's simulating
// part on threads of the game's own process (net_CarryInProcess, `/simulateinprocess`), in place of the game's exe
// started a second time. It is the same live lockstep player, `RunReplay` with the same options, read from the same
// arguments. This thread runs its frames; the sim, its workers, the views' network and the links have their own, as in
// the program. The window keeps its views and joins over the loopback address as it joins the program.
//
// What both would share is kept apart where it is used, asking moho/sim/EmbeddedSim.h. A crash here ends the game too.

#if SCFA_HEADLESS_LIVE

#include <float.h>

#include <atomic>
#include <exception>
#include <expected>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "headless/LiveOptions.h"
#include "headless/ReplayRunner.h"
#include "lua/LuaObject.h"
#include "moho/app/SimulateStart.h"
#include "moho/core/ThreadPlacement.h"
#include "moho/effects/rendering/CEffectManagerImpl.h"
#include "moho/misc/SessionStartup.h"
#include "moho/misc/StartupHelpers.h"
#include "moho/sim/CWldSessionLoaderImpl.h"
#include "moho/sim/EmbeddedSim.h"
#include "moho/sim/Sim.h"
#include "moho/sim/SimBlockLane.h"
#include "moho/sim/SimDriver.h"
#include "online/SimulatingProgram.h"
#include "platform/SimulationThread.h"
#include "scfa/core/utils/Global.h"
#include "scfa/core/utils/Logging.h"
#include "update/Utf8Path.h"

namespace
{
  /**
   * What the run changes for the whole process, put back when it ends. The game's version and fixes stay: the window
   * plays the same game, and any other sets its own.
   */
  class CProcessState
  {
  public:
    CProcessState()
      : mLeadOnSchedule(moho::sim_LeadOnSchedule)
      , mIssueWhilePaused(moho::SIM_IssueWhilePaused())
      , mPacing(moho::SIM_GetSessionPacing())
      // The client's hooks for a sim reach the UI's Lua and the renderer from the thread that calls them.
      , mClientName(std::exchange(moho::sReplayLocalClientName, nullptr))
      , mSimCreated(std::exchange(moho::sSimCreatedRenderHook, nullptr))
#if SCFA_ARCH_64BIT
      // The sim's list of numbers is game state: this game's starts empty, as on every other simulating PC.
      , mFreeNumbers(moho::SimBlockLane::TakeFreeNumbers())
#endif
    {
      moho::SIM_SetIssueWhilePaused(false);
      moho::EFFECT_SetSimLifetimeOnly(true); // nothing draws this sim's effects
    }

    ~CProcessState()
    {
      scfa::headless::LIVE_Forget();
      moho::EFFECT_SetSimLifetimeOnly(false);
#if SCFA_ARCH_64BIT
      moho::SimBlockLane::SetFreeNumbers(std::move(mFreeNumbers));
#endif
      moho::sSimCreatedRenderHook = mSimCreated;
      moho::sReplayLocalClientName = mClientName;
      moho::SIM_SetSessionPacing(mPacing);
      moho::SIM_SetIssueWhilePaused(mIssueWhilePaused);
      moho::sim_LeadOnSchedule = mLeadOnSchedule;
    }

    CProcessState(const CProcessState&) = delete;
    CProcessState& operator=(const CProcessState&) = delete;

  private:
    int mLeadOnSchedule;
    bool mIssueWhilePaused;
    moho::ESimSessionPacing mPacing;
    moho::ReplayLocalClientNameHook mClientName;
    moho::SimCreatedRenderHook mSimCreated;
#if SCFA_ARCH_64BIT
    std::vector<moho::SimBlockLane::Number> mFreeNumbers;
#endif
  };

  /**
   * Plays the game to its end; returns how it ended, for the log and the player.
   */
  [[nodiscard]] std::string Play(
    scfa::headless::SReplayOptions options
  )
  {
    // A map the lobby loaded ahead may still have its sim Lua state in the making.
    moho::SIM_FinishPreparingLuaState();
    moho::CWldSessionLoaderImpl loader;
    loader.mBackground = true; // the window loads the same map for itself with the game's loader
    options.loader = &loader;
    const CProcessState state;
    const scfa::headless::SReplayResult result = scfa::headless::RunReplay(options);
    if (!result.error.empty()) {
      return result.error;
    }
    const std::string at = " at beat " + std::to_string(result.lastBeat);
    if (result.crashed) {
      return "its sim failed" + at;
    }
    if (result.timedOut) {
      return "its time limit passed" + at;
    }
    if (result.stopped) {
      return "this game stopped it" + at;
    }
    return (result.gameOver ? "the game was over" : "it left the game") + at;
  }

  class CSimulateInGame;
  /**
   * The last one made, for `gStopEmbeddedSim`. Main thread only.
   */
  CSimulateInGame* sPart = nullptr;

  /**
   * The simulating part on threads of this process. Every call comes from the main thread.
   */
  class CSimulateInGame final : public scfa::online::ISimulatingPart
  {
  public:
    explicit CSimulateInGame(
      scfa::headless::SReplayOptions options
    )
      : mOptions(std::move(options))
    {
      mOptions.tearDown = true; // the process goes on
      mOptions.stop = &mInGame.stop;
      mOptions.live.inGame = &mInGame;
      moho::gEmbeddedSimRuns.store(true, std::memory_order_release);
      sPart = this;
      StartWhenLoaderIdle();
    }

    ~CSimulateInGame() override
    {
      Finish();
      if (sPart == this) { // the next game's part is made before this one goes
        sPart = nullptr;
      }
    }

    [[nodiscard]] bool Running() override
    {
      StartWhenLoaderIdle();
      return !mEnded.load(std::memory_order_acquire);
    }

    [[nodiscard]] bool Serving() override
    {
      StartWhenLoaderIdle();
      return mInGame.serving.load(std::memory_order_acquire) && !mEnded.load(std::memory_order_acquire);
    }

    [[nodiscard]] std::string OutputFile() const override
    {
      return "this game's log";
    }

    [[nodiscard]] std::string LastOutputLine() const override
    {
      const std::lock_guard lock(mLock);
      return mEnd.empty() ? "it runs on threads of this game" : mEnd;
    }

    void Stop() override
    {
      Finish();
    }

  private:
    /**
     * Starts the thread once the game's loader has nothing in hand: a map the lobby still loads ahead shares the sim's
     * prepared Lua state with this load.
     */
    void StartWhenLoaderIdle()
    {
      if (mThread.joinable() || mEnded.load(std::memory_order_acquire)) {
        return;
      }
      if (moho::CWldSessionLoaderImpl* const loader = moho::GetWldSessionLoader(); loader != nullptr) {
        loader->Update();
        if (loader->mActiveLoadScenario != nullptr) {
          if (!mWaitSaid) {
            mWaitSaid = true;
            scfa::Logf("SIMULATE: simulating on threads of this game waits for the map the lobby loads.");
          }
          return;
        }
      }
      mThread = std::thread([this] {
        Run();
      });
    }

    void Run()
    {
      platform::SetUpSimulationThread();
      scfa::SetThreadName(0xFFFFFFFFu, "Simulating part");
      // The class the program's main thread has, without its core: that one is the window's main thread's.
      moho::PlaceNetworkThread();
      moho::tEmbeddedRunner = true;
      std::string end;
      try {
        end = Play(mOptions);
      } catch (const std::exception& error) {
        end = std::string("it failed: ") + error.what();
      }
      End(std::move(end));
    }

    void End(
      std::string text
    )
    {
      scfa::Logf("SIMULATE: simulating on threads of this game ended: %s.", text.c_str());
      {
        const std::lock_guard lock(mLock);
        mEnd = std::move(text);
      }
      moho::gEmbeddedSimRuns.store(false, std::memory_order_release);
      mEnded.store(true, std::memory_order_release);
    }

    void Finish()
    {
      mInGame.stop.store(true, std::memory_order_relaxed);
      if (mThread.joinable()) {
        mThread.join();
      } else if (!mEnded.load(std::memory_order_acquire)) {
        End("it was stopped before it started");
      }
    }

    scfa::headless::SReplayOptions mOptions;
    scfa::headless::SLiveInGame mInGame;
    mutable std::mutex mLock;
    std::string mEnd; // how it ended; empty while it runs
    std::atomic<bool> mEnded{false};
    bool mWaitSaid = false;
    std::thread mThread;
  };

  /**
   * The options the program would read from its command line for `spec`.
   */
  [[nodiscard]] std::expected<scfa::headless::SReplayOptions, std::string> OptionsOf(
    const scfa::online::SimulatingProgramSpec& spec
  )
  {
    const scfa::headless::ArgReader args = scfa::headless::ReadArgsFrom(scfa::online::SimulatingProgramArgs(spec));
    scfa::headless::SReplayOptions options;
    bool bad = false;
    (void)scfa::headless::ReadTextOption(args, "--label", options.label);
    (void)scfa::headless::ReadNumberOption(args, "--pace", options.paceMs, bad);
    (void)scfa::headless::ReadNumberOption(args, "--timeout", options.timeoutMinutes, bad);
    if (auto read = scfa::headless::ReadLiveOptions(args, options.live, bad); !read) {
      return std::unexpected(read.error());
    }
    if (bad) {
      return std::unexpected(std::string("its options don't read as numbers"));
    }
    try {
      // A program gets its command line in the system's code page, which the player opens these two with.
      options.live.matchPath = moho::PathFromUtf8(options.live.matchPath).string();
      options.live.signalDir = moho::PathFromUtf8(options.live.signalDir).string();
    } catch (const std::exception&) {
      return std::unexpected("its folder " + spec.folder + " has a name this system's code page lacks");
    }
    if (LuaPlus::LuaState* const user = moho::USER_GetLuaState(); user != nullptr) {
      if (const LuaPlus::LuaObject language = user->GetGlobal("__language"); language.IsString()) {
        options.language = language.GetString();
      }
    }
    return options;
  }

  [[nodiscard]] std::expected<std::unique_ptr<scfa::online::ISimulatingPart>, std::string> StartInGame(
    const scfa::online::SimulatingProgramSpec& spec
  )
  {
    if (auto prepared = scfa::online::PrepareSimulatingPart(spec); !prepared) {
      return std::unexpected(prepared.error());
    }
    if (moho::gStopBackgroundSim != nullptr) {
      moho::gStopBackgroundSim(); // the sim-speed probe's sim
    }
    // One sim at a time in the process. A part that has ended is no matter: its game may still hold it.
    if (moho::SIM_EmbeddedRuns()) {
      return std::unexpected(std::string("another game's simulating part still runs in it"));
    }
    if (moho::Sim::sInstance != nullptr) {
      return std::unexpected(std::string("it already runs a game's sim"));
    }
    auto options = OptionsOf(spec);
    if (!options) {
      return std::unexpected(options.error());
    }
    return std::make_unique<CSimulateInGame>(std::move(*options));
  }

  void StopInGame()
  {
    if (sPart != nullptr) {
      sPart->Stop();
    }
  }

  const bool sRegistered = (moho::SIMULATE_SetInProcessStart(&StartInGame), moho::gStopEmbeddedSim = &StopInGame, true);
} // namespace

#endif // SCFA_HEADLESS_LIVE
