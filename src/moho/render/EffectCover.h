// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstdint>

// Added in our engine implementation: bright effects over the bright ground of the floating-point frame (`ren_Hdr`).
// Beams, explosions and shields cover part of the ground they shine on instead of only adding to it, and the bloom
// fills the room left up to white instead of passing it. All of it does nothing while the frame is the 8-bit one.
// The effect text is patched in EffectCoverPatch.h; this binds its parameters and picks the techniques.

namespace moho::effectcover
{
  /**
   * Whether the effect files get the patches at all (off with SCFA_NO_RENDER_ADDITIONS=1).
   */
  [[nodiscard]] bool Wanted() noexcept;

  /**
   * Set when particle.fx is built: whether the build has the `_HDR` techniques.
   */
  void SetTwinsBuilt(bool built) noexcept;

  /**
   * Binds this world view's strengths; `hdrView` when it draws into the floating-point frame with a tone curve.
   */
  void BindView(bool hdrView);

  /**
   * Whether an effect of this blend mode takes its technique's `_HDR` twin now.
   */
  [[nodiscard]] bool UsesTwin(std::int32_t blendMode) noexcept;

  /**
   * How much of the picture behind it a bright effect covers in this view, 0 to 1: 0 outside an HDR view.
   */
  [[nodiscard]] float Cover() noexcept;

  /**
   * `ren_HdrBloomRoom`: the most of the room left up to white that a bloom fills, 0 to 1; 0 adds it as it is.
   */
  [[nodiscard]] float BloomRoom() noexcept;

  /**
   * Set when frame.fx is built: whether the build has TScfaFrameAddRoom.
   */
  void SetBloomRoomBuilt(bool built) noexcept;

  /**
   * Binds the limit for TScfaFrameAddRoom; false when the bloom is to be added with TFrameAdd.
   */
  [[nodiscard]] bool BindBloomRoom(float room);
} // namespace moho::effectcover
