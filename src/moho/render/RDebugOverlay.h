// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>

#include "scfa/core/reflection/Reflection.h"
#include "scfa/core/containers/DList.h"

namespace moho
{
  class Sim;

  /**
   * `Sim::mDebugOverlays`.
   */
  class RDebugOverlay : public scfa::RObject, public scfa::DListItem<RDebugOverlay>
  {
  public:
    /**
     * Initializes the debug-overlay base lane and seeds intrusive links as a
     * singleton ring.
     */
    RDebugOverlay();

    /**
     * Nothing of its own; the base destructor takes the overlay off
     * `Sim::mDebugOverlays`.
     */
    ~RDebugOverlay() override;

    /**
     * Default per-tick debug overlay hook. Base implementation is a no-op.
     */
    virtual void Tick(Sim* sim);

    /**
     * A new object of `typeInfo`, a type of an overlay, and never null: a refusal of its memory ends the game or
     * throws, by the thread's RefusalRule.
     */
    [[nodiscard]] static RDebugOverlay& NewPtr(scfa::RType& typeInfo);

  public:
    static scfa::RType* sType;
  };
} // namespace moho
