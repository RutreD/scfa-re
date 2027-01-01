// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "server/ServerNet.h"

// Added in our engine implementation (issue #720): a simulating player that serves players and the start of the game.
// Its seats begin as players who are away (`CServerNet::PrepareRecovery`), so what counts here is what each has done
// here.

namespace scfa::headless
{
  /**
   * The first beat waits for this served player: it is in the game, plays from here and hasn't said that it loaded.
   */
  [[nodiscard]] inline bool FirstBeatWaitsFor(
    const server::CServerNet::SSeatState& seat
  ) noexcept
  {
    return !seat.saysLoaded && !seat.checksOnly && !seat.gone;
  }

  /**
   * Whether a served player's time without a link counts. Not before the first beat, and not while its game may still
   * load: another simulating player's program can begin without one that it served, which then comes here.
   */
  [[nodiscard]] inline bool AbsenceCounts(
    const server::CServerNet::SSeatState& seat,
    const int shownBeat,
    const bool waitOver
  ) noexcept
  {
    return shownBeat >= 1 && (seat.gone || seat.saysLoaded || waitOver);
  }
} // namespace scfa::headless
