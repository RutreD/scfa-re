// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation (issue #977): `/ownserver <map> <AIs>`: a game against computer players that a
// server of the player's own runs, without a lobby, a sign-in or the master server. The game starts the server program
// beside itself as it does for a game hosted "On my PC" (online/HostedGame.h), but for this computer alone and at a
// port that the system chooses, and joins it like any player. The server ends with the game. `scfa play <how> server`
// starts the game so.

namespace moho
{
  enum class EOwnServer
  {
    NotRequested, // no `/ownserver`, or nothing new this frame
    Started,
    Failed, // the player has been told why; the caller ends the game
  };

  /**
   * The start: reads `/ownserver` and starts the server. The game joins it in OWNSERVER_Frame.
   */
  [[nodiscard]] EOwnServer OWNSERVER_StartFromCommandLine();
  /**
   * Each frame: joins the server once it listens, and ends it after the game.
   */
  [[nodiscard]] EOwnServer OWNSERVER_Frame();
  /**
   * The end of the program: ends the server.
   */
  void OWNSERVER_Stop();
} // namespace moho
