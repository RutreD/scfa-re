// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation (`ren_UnitReadAhead`): the first unit of a kind had its textures read, unpacked
// and sent to the card in the frame that first drew it. An order to build it reaches every client before the unit
// does, so its files are read by the resource manager's worker from then on, and its textures go to the card one a
// frame.

namespace moho
{
  class CWldSession;
  struct REntityBlueprint;

  extern bool ren_UnitReadAhead;

  namespace unit_read_ahead
  {
    /**
     * An order that builds `blueprint` became known (frame thread). Anything but a unit is ignored.
     */
    void NoteOrder(const CWldSession& session, REntityBlueprint* blueprint);

    /**
     * Once a frame: sends at most one texture that has been read to the card, and forgets old orders.
     */
    void OnFrame();

    /**
     * The session ends: lets go of everything.
     */
    void Clear();
  } // namespace unit_read_ahead
} // namespace moho
