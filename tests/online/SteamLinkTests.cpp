// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
//
// online::SteamLink (issue #560) against a stand-in steamclient (FakeSteamClient.cpp) and overlay
// (FakeSteamOverlay.cpp): the ids in the environment, the connection and its refusals, Steam's messages, letting go.

#include <gtest/gtest.h>

#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "FakeSteamClient.h"
#include "online/SteamInterfaces.h"
#include "online/SteamLink.h"
#include "platform/PlatformDefines.h"

#if SCFA_PLATFORM_WINDOWS
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#else
#include <dlfcn.h>
#endif

namespace
{
  using scfa::online::SteamClientFiles;
  using scfa::online::SteamLink;
  namespace steamapi = scfa::online::steamapi;

  void* Symbol(
    const char* const library,
    const char* const name
  )
  {
#if SCFA_PLATFORM_WINDOWS
    const HMODULE module = ::LoadLibraryA(library);
    return module != nullptr ? reinterpret_cast<void*>(::GetProcAddress(module, name)) : nullptr;
#else
    void* const module = ::dlopen(library, RTLD_NOW | RTLD_LOCAL);
    return module != nullptr ? ::dlsym(module, name) : nullptr;
#endif
  }

  bool Loaded(
    const char* const library
  )
  {
#if SCFA_PLATFORM_WINDOWS
    HMODULE module = nullptr;
    const std::string name = std::string(library).substr(std::string(library).find_last_of("/\\") + 1);
    module = ::GetModuleHandleA(name.c_str());
    return module != nullptr;
#else
    void* const module = ::dlopen(library, RTLD_NOW | RTLD_NOLOAD);
    if (module != nullptr) {
      (void)::dlclose(module);
    }
    return module != nullptr;
#endif
  }

  std::string Env(
    const char* const name
  )
  {
#if SCFA_PLATFORM_WINDOWS
    char value[64] = {};
    (void)::GetEnvironmentVariableA(name, value, sizeof(value) - 1);
    return value;
#else
    const char* const value = std::getenv(name);
    return value != nullptr ? value : "";
#endif
  }

  class SteamLinkTest : public ::testing::Test
  {
  protected:
    void SetUp() override
    {
      const auto control = reinterpret_cast<FakeSteamControlFn>(Symbol(SCFA_FAKE_STEAMCLIENT, "FakeSteam_Control"));
      ASSERT_NE(control, nullptr) << SCFA_FAKE_STEAMCLIENT;
      fake = control();
      *fake = FakeSteamControl{};
      files.clientLibrary = SCFA_FAKE_STEAMCLIENT;
    }

    void Queue(
      const int callback,
      const std::uint8_t firstByte = 0
    )
    {
      fake->queued[fake->queuedCount] = callback;
      fake->queuedFirstByte[fake->queuedCount] = firstByte;
      ++fake->queuedCount;
    }

    FakeSteamControl* fake = nullptr;
    SteamClientFiles files;
    std::vector<std::string> log;
  };

  TEST_F(
    SteamLinkTest,
    ConnectsAsForgedAllianceWithItsIdsInTheEnvironment
  )
  {
    SteamLink link(scfa::online::kForgedAllianceSteamAppId);
    link.SetLog([this](const char* line) {
      log.emplace_back(line);
    });
    link.PrepareEnvironment(true);
    EXPECT_EQ(Env("SteamAppId"), "9420");
    EXPECT_EQ(Env("SteamGameId"), "9420");
    EXPECT_EQ(Env("SteamOverlayGameId"), "9420");
    EXPECT_EQ(Env("ENABLE_VK_LAYER_VALVE_steam_overlay_1"), "1");

    EXPECT_EQ(link.Connect(files), SteamLink::State::Connected);
    EXPECT_EQ(link.GetState(), SteamLink::State::Connected);
    // The Steam client saw the ids when the pipe was made, and was asked about this game's licence.
    EXPECT_STREQ(fake->appIdAtPipe, "9420");
    EXPECT_STREQ(fake->gameIdAtPipe, "9420");
    EXPECT_EQ(fake->askedApp, 9420u);
    EXPECT_EQ(fake->pipesOpen, 1);
    EXPECT_EQ(fake->usersConnected, 1);
    // Connecting again while connected changes nothing.
    EXPECT_EQ(link.Connect(files), SteamLink::State::Connected);
    EXPECT_EQ(fake->pipesCreated, 1);
  }

  TEST_F(
    SteamLinkTest,
    ASteamThatRefusesIsAskedOnlyAFewTimes
  )
  {
    SteamLink link(scfa::online::kForgedAllianceSteamAppId);
    link.SetLog([this](const char* line) {
      log.emplace_back(line);
    });
    files.process = 100;
    fake->refusePipe = true;
    for (int i = 0; i < 20; ++i) {
      EXPECT_EQ(link.GaveUpOn(files), i >= scfa::online::kSteamPipeTries) << i;
      EXPECT_EQ(link.Connect(files), SteamLink::State::NoSteam) << i;
    }
    EXPECT_EQ(fake->pipesRefused, scfa::online::kSteamPipeTries);
    int told = 0;
    for (const std::string& line : log) {
      told += line.find("not tried again") != std::string::npos ? 1 : 0;
    }
    EXPECT_EQ(told, 1);
    // Steam started again is another process: asked again, and connected once it answers.
    files.process = 200;
    EXPECT_FALSE(link.GaveUpOn(files));
    EXPECT_EQ(link.Connect(files), SteamLink::State::NoSteam);
    EXPECT_EQ(fake->pipesRefused, scfa::online::kSteamPipeTries + 1);
    fake->refusePipe = false;
    EXPECT_EQ(link.Connect(files), SteamLink::State::Connected);
  }

  TEST_F(
    SteamLinkTest,
    ASteamOfUnknownProcessIsAskedUntilItAnswers
  )
  {
    // Linux and macOS: no process id, and a refusal is the usual answer while Steam is closed.
    SteamLink link(scfa::online::kForgedAllianceSteamAppId);
    fake->refusePipe = true;
    for (int i = 0; i < 20; ++i) {
      EXPECT_EQ(link.Connect(files), SteamLink::State::NoSteam);
    }
    EXPECT_EQ(fake->pipesRefused, 20);
    fake->refusePipe = false;
    EXPECT_EQ(link.Connect(files), SteamLink::State::Connected);
  }

  TEST_F(
    SteamLinkTest,
    AnAccountWithoutTheGameIsLetGo
  )
  {
    fake->owned = false;
    SteamLink link(scfa::online::kForgedAllianceSteamAppId);
    EXPECT_EQ(link.Connect(files), SteamLink::State::NotOwned);
    EXPECT_EQ(fake->pipesOpen, 0);
    EXPECT_EQ(fake->usersReleased, 1);
    EXPECT_EQ(fake->shutdownChecks, 1);
    // Steam that can't tell whether the account owns it is no yes, but may be asked again.
    fake->owned = true;
    fake->noApps = true;
    EXPECT_EQ(link.Connect(files), SteamLink::State::NoSteam);
    EXPECT_EQ(fake->pipesOpen, 0);
    fake->noApps = false;
    EXPECT_EQ(link.Connect(files), SteamLink::State::Connected);
  }

  TEST_F(
    SteamLinkTest,
    NoSignedInAccountGivesThePipeBack
  )
  {
    fake->noUser = true;
    SteamLink link(scfa::online::kForgedAllianceSteamAppId);
    EXPECT_EQ(link.Connect(files), SteamLink::State::NoAccount);
    EXPECT_EQ(fake->pipesOpen, 0);
    // Signed in later: the next try connects.
    fake->noUser = false;
    EXPECT_EQ(link.Connect(files), SteamLink::State::Connected);
    EXPECT_EQ(fake->pipesOpen, 1);
  }

  TEST_F(
    SteamLinkTest,
    NoPipeOrNoLibraryIsNoSteam
  )
  {
    fake->refusePipe = true;
    SteamLink link(scfa::online::kForgedAllianceSteamAppId);
    EXPECT_EQ(link.Connect(files), SteamLink::State::NoSteam);

    SteamLink missing(scfa::online::kForgedAllianceSteamAppId);
    SteamClientFiles nowhere;
    nowhere.clientLibrary = files.clientLibrary + ".missing";
    EXPECT_EQ(missing.Connect(nowhere), SteamLink::State::NoSteam);
    // A library without the Steam client's functions (the overlay stand-in) is none either.
    SteamClientFiles other;
    other.clientLibrary = SCFA_FAKE_STEAMOVERLAY;
    EXPECT_EQ(missing.Connect(other), SteamLink::State::NoSteam);
  }

  TEST_F(
    SteamLinkTest,
    RetriesLogOnlyWhatChanged
  )
  {
    fake->noUser = true;
    SteamLink link(scfa::online::kForgedAllianceSteamAppId);
    link.SetLog([this](const char* line) {
      log.emplace_back(line);
    });
    (void)link.Connect(files);
    (void)link.Connect(files);
    (void)link.Connect(files);
    int noAccount = 0;
    for (const std::string& line : log) {
      noAccount += line.find("no account") != std::string::npos ? 1 : 0;
    }
    EXPECT_EQ(noAccount, 1);
    EXPECT_EQ(fake->pipesOpen, 0);
  }

  TEST_F(
    SteamLinkTest,
    TheOverlayOpeningAndClosingIsFollowed
  )
  {
    SteamLink link(scfa::online::kForgedAllianceSteamAppId);
    ASSERT_EQ(link.Connect(files), SteamLink::State::Connected);
    Queue(steamapi::kGameOverlayActivated, 1);
    Queue(12345); // something else Steam sends
    link.Poll();
    EXPECT_TRUE(link.OverlayOpen());
    Queue(steamapi::kGameOverlayActivated, 0);
    link.Poll();
    EXPECT_FALSE(link.OverlayOpen());
    // Every message taken was given back before the next.
    EXPECT_EQ(fake->callbacksTaken, 3);
    EXPECT_EQ(fake->callbacksFreed, 3);
    EXPECT_FALSE(fake->takenWithoutFree);
    EXPECT_EQ(link.GetState(), SteamLink::State::Connected);
  }

  TEST_F(
    SteamLinkTest,
    AFloodOfMessagesIsTakenInBatches
  )
  {
    SteamLink link(scfa::online::kForgedAllianceSteamAppId);
    ASSERT_EQ(link.Connect(files), SteamLink::State::Connected);
    for (int i = 0; i < 100; ++i) {
      Queue(12345);
    }
    link.Poll();
    EXPECT_EQ(fake->callbacksFreed, 64);
    link.Poll();
    EXPECT_EQ(fake->callbacksFreed, 100);
    EXPECT_EQ(fake->queuedCount, 0);
  }

  TEST_F(
    SteamLinkTest,
    SteamClosingEndsTheConnection
  )
  {
    SteamLink link(scfa::online::kForgedAllianceSteamAppId);
    ASSERT_EQ(link.Connect(files), SteamLink::State::Connected);
    Queue(steamapi::kGameOverlayActivated, 1);
    Queue(steamapi::kSteamShutdown);
    Queue(12345); // never reached: the pipe is gone
    link.Poll();
    EXPECT_EQ(link.GetState(), SteamLink::State::Lost);
    EXPECT_FALSE(link.OverlayOpen());
    EXPECT_EQ(fake->pipesOpen, 0);
    EXPECT_EQ(fake->callbacksFreed, 2);
    // Nothing more is taken, and letting go has nothing left to give back.
    link.Poll();
    link.Disconnect();
    EXPECT_EQ(fake->callbacksFreed, 2);
    EXPECT_EQ(fake->pipesOpen, 0);
    // Steam back: a new connection.
    EXPECT_EQ(link.Connect(files), SteamLink::State::Connected);
    EXPECT_EQ(fake->pipesOpen, 1);
  }

  TEST_F(
    SteamLinkTest,
    DisconnectAndTheEndGiveEverythingBack
  )
  {
    {
      SteamLink link(scfa::online::kForgedAllianceSteamAppId);
      ASSERT_EQ(link.Connect(files), SteamLink::State::Connected);
      link.Disconnect();
      EXPECT_EQ(link.GetState(), SteamLink::State::Off);
      EXPECT_EQ(fake->pipesOpen, 0);
      EXPECT_EQ(fake->usersReleased, 1);
      EXPECT_EQ(fake->shutdownChecks, 1);
      // Turned on again.
      ASSERT_EQ(link.Connect(files), SteamLink::State::Connected);
    }
    // Destroyed while connected.
    EXPECT_EQ(fake->pipesOpen, 0);
    EXPECT_EQ(fake->usersReleased, 2);
  }

  TEST_F(
    SteamLinkTest,
    TheOverlayIsLoadedOnce
  )
  {
    SteamLink link(scfa::online::kForgedAllianceSteamAppId);
    link.SetLog([this](const char* line) {
      log.emplace_back(line);
    });
    EXPECT_FALSE(link.LoadOverlay(SteamClientFiles{files.clientLibrary, {}})); // none on this platform
    EXPECT_FALSE(link.OverlayLoaded());

    SteamClientFiles withOverlay{files.clientLibrary, SCFA_FAKE_STEAMOVERLAY};
    SteamClientFiles badOverlay{files.clientLibrary, std::string(SCFA_FAKE_STEAMOVERLAY) + ".missing"};
    EXPECT_FALSE(link.LoadOverlay(badOverlay));

    EXPECT_TRUE(link.LoadOverlay(withOverlay));
    EXPECT_TRUE(link.OverlayLoaded());
    EXPECT_TRUE(Loaded(SCFA_FAKE_STEAMOVERLAY));
    EXPECT_TRUE(link.LoadOverlay(withOverlay));

    // Another link finds it in the process already (as when Steam started the game).
    SteamLink second(scfa::online::kForgedAllianceSteamAppId);
    std::vector<std::string> secondLog;
    second.SetLog([&](const char* line) {
      secondLog.emplace_back(line);
    });
    EXPECT_TRUE(second.LoadOverlay(withOverlay));
    ASSERT_FALSE(secondLog.empty());
    EXPECT_NE(secondLog.back().find("already"), std::string::npos);
  }

  TEST(
    SteamStateNames,
    EveryStateHasOne
  )
  {
    for (const auto state :
         {SteamLink::State::Off,
          SteamLink::State::NoSteam,
          SteamLink::State::NoAccount,
          SteamLink::State::NotOwned,
          SteamLink::State::Connected,
          SteamLink::State::Lost}) {
      EXPECT_STRNE(scfa::online::SteamStateName(state), "?");
    }
  }
} // namespace
