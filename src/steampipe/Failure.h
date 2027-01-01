// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation (issue #1355): why something with Steam didn't work.

#include <string>
#include <utility>

namespace scfa::steam
{
  /**
   * The kinds a player is told apart, each with its own text in the app's languages (SteamDownload.java).
   */
  enum class Problem
  {
    kNetwork,   ///< Steam or its content servers can't be reached
    kPassword,  ///< the name or the password is wrong
    kCode,      ///< the Steam Guard code is wrong
    kTooMany,   ///< too many tries; Steam wants a pause
    kExpired,   ///< the sign-in took too long, or was refused on the phone
    kNotOwned,  ///< the account doesn't own the game
    kNoRoom,    ///< the disk is full
    kDisk,      ///< a file can't be read or written
    kStopped,   ///< the caller asked to stop
    kRefused,   ///< Steam said no for another reason
    kMalformed, ///< an answer that makes no sense
  };

  struct Failure
  {
    Problem problem = Problem::kMalformed;
    std::string detail; ///< in English, for the console and the log; never holds a password or a token
  };

  /**
   * Steam's result number as a failure, `doing` saying what was asked.
   */
  [[nodiscard]] Failure FailureOf(int result, const std::string& doing);
} // namespace scfa::steam
