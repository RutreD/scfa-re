// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

namespace moho::lighting
{
  /**
   * Remembers the ground colour of a map preview as it loads (the preview's DDS bytes), against the texture sheet the
   * preview made, so the game's map and a lobby's previews of other maps each keep their own.
   */
  void NoteMapPreviewColour(const void* sheet, const std::uint8_t* dds, std::size_t size);

  /**
   * The ground colour of the map the active game plays on (linear); false when it is not known.
   */
  bool ActiveMapGroundColour(float (&out)[3]);
} // namespace moho::lighting
