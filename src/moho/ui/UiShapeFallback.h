// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation: a bitmap whose shape layers (Bitmap:SetShapes) can't be drawn any more - the
// renderer lost the instanced interface pass, or the bitmap is drawn with another technique - drops them and is told
// so with Lua `OnShapesUnavailable(self)`, which puts a picture back. The call is made from the UI tick, never while
// drawing, because Lua may build or destroy controls.

namespace moho
{
  class CMauiBitmap;

  /**
   * Drops `bitmap`'s layers and queues its `OnShapesUnavailable` call.
   */
  void UI_ShapesUnavailable(CMauiBitmap* bitmap);

  /**
   * Makes the queued `OnShapesUnavailable` calls; once per UI tick.
   */
  void UI_RunShapeFallbacks();
} // namespace moho
