// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <atomic>

namespace scfa::gal
{
  /**
   * Dynamic lights (docs/graphics/DYNAMIC_LIGHTS.md): the effect patch marks every technique that carries a light pass
   * with the annotation `int dynLightPasses = N;` (its last N passes). While this flag is false - no light on screen,
   * lights off
   * - the effect runtime does not report those passes, so the draw loops of the engine skip them and the lit effects
   * cost what they did without the patch. Written by the light system once per rendered frame
   * (moho::lights::BeginFrame), read by the effect runtimes.
   */
  inline std::atomic<bool> gDynLightPassActive{false};
} // namespace scfa::gal
