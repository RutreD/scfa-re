// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// A stand-in for the Steam client's steamclient library (issue #560, online::SteamLink): the same exports
// (CreateInterface "SteamClient020", Steam_BGetCallback, Steam_FreeLastCallback) and one more, FakeSteam_Control,
// that hands the tests what it saw and what it should answer.
//
// Invites between two running games: SCFA_FAKE_STEAM_INVITES names a folder where the stand-in of the account
// SCFA_FAKE_STEAM_ID leaves an invite for another account and picks up its own, as if the player had clicked Join at
// once. The accounts 1 to 9 are then friends of each other, those with a game running in the game.

#include <cstdint>

struct FakeSteamControl
{
  /**
   * What it answers.
   */
  bool refusePipe = false; ///< CreateSteamPipe gives 0 (no Steam)
  bool noUser = false;     ///< ConnectToGlobalUser gives 0 (no account signed in)
  bool owned = true;       ///< BIsSubscribedApp
  bool noApps = false;     ///< GetISteamApps gives nullptr: nothing to ask about the ownership
  int queued[128] = {};    ///< callbacks waiting, by id
  std::uint8_t queuedFirstByte[128] = {};
  int queuedCount = 0;
  char joinText[256] = {};      ///< the text of a queued kGameJoinRequested
  std::uint64_t joinFriend = 0; ///< and whose it is
  int joinSize = 264;           ///< the size it says it has
  int friendCount = 0;          ///< the account's friends, in Steam's order; -1: nobody signed in
  std::uint64_t friends[8] = {};
  const char* friendNames[8] = {};
  int friendStates[8] = {};          ///< EPersonaState
  std::uint64_t friendGames[8] = {}; ///< the game each plays, 0 none
  bool refuseInvite = false;

  /**
   * What it saw.
   */
  int pipesCreated = 0;
  int pipesRefused = 0;
  int pipesOpen = 0;
  int usersConnected = 0;
  int usersReleased = 0;
  int shutdownChecks = 0; ///< BShutdownIfAllPipesClosed
  int callbacksTaken = 0;
  int callbacksFreed = 0;
  bool takenWithoutFree = false; ///< Steam_BGetCallback again before Steam_FreeLastCallback
  std::uint32_t askedApp = 0;
  int invites = 0;
  std::uint64_t invited = 0; ///< the last invite's friend
  char inviteText[256] = {}; ///< and its text
  int presenceCalls = 0;
  char presence[8][2][256] = {}; ///< rich presence: key and value, an empty key is free
  char appIdAtPipe[32] = {};     ///< SteamAppId when the pipe was made
  char gameIdAtPipe[32] = {};    ///< SteamGameId when the pipe was made
};

using FakeSteamControlFn = FakeSteamControl* (*)();
