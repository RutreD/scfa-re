// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation, server mode (plan WP11.6): `/sessionsummary` logs what a
// user session holds once a minute of game time and at game over: entities, units per army,
// orphans and the units' summed health. A replay watched through the remote driver (`/loopback`)
// and the same replay in the lockstep client give comparable lines. Without the flag it does
// nothing.

namespace moho
{
  class CWldSession;
  struct SSyncData;
} // namespace moho

namespace scfa::remote::client
{
  /**
   * Called by `CWldSession::DoBeat` once a beat's packet is applied.
   */
  void NoteSessionBeat(moho::CWldSession& session, const moho::SSyncData& beat);
} // namespace scfa::remote::client
