// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "RDebugOverlay.h"

#include <typeinfo>

#include "scfa/core/utils/Global.h"

namespace moho
{
  scfa::RType* RDebugOverlay::sType = nullptr;

  /**
   * Initializes the debug-overlay base lane and seeds intrusive links as a
   * singleton ring.
   */
  RDebugOverlay::RDebugOverlay() = default;

  RDebugOverlay::~RDebugOverlay() = default;

  void RDebugOverlay::Tick(
    Sim* /*sim*/
  )
  {}

  /**
   * Changed in our engine implementation (issue #1415): a new object of `typeInfo`, a type of an overlay. Never without
   * one: a type that makes something else ends the game, and so does a refusal of the memory.
   */
  RDebugOverlay& RDebugOverlay::NewPtr(
    scfa::RType& typeInfo
  )
  {
    if (sType == nullptr) {
      sType = scfa::LookupRType(typeid(RDebugOverlay));
    }
    const scfa::RRef made = typeInfo.newRefFunc_ != nullptr ? typeInfo.newRefFunc_() : scfa::RRef{};
    const scfa::RRef overlay = scfa::REF_UpcastPtr(made, sType);
    if (overlay.mObj == nullptr) {
      scfa::Die("%s makes no debug overlay", typeInfo.GetName());
    }
    return *static_cast<RDebugOverlay*>(overlay.mObj);
  }
} // namespace moho
