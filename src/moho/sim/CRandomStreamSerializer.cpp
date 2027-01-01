// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/sim/CRandomStreamSerializer.h"

#include <cstddef>
#include <cstdlib>
#include <new>
#include <typeinfo>

#include "scfa/core/utils/Global.h"
#include "moho/sim/CRandomStream.h"
#include "moho/sim/CRandomStreamTypeInfo.h"
#include "scfa/core/reflection/StaticInitPhase.h"

/**
 * Make CRandomStream type-info registration run before default-segment
 * bootstrap objects that query RTTI during static initialization. This is
 * orthogonal to CRandomStreamSerializer below: CRandomStreamTypeInfo derives
 * from scfa::RType directly (not scfa::SerHelperBase) and its own real ctor is
 * independently __xc_a-reachable.
 */
namespace
{
  [[nodiscard]] moho::CRandomStreamTypeInfo* AcquireCRandomStreamTypeInfo()
  {
    static moho::CRandomStreamTypeInfo sInstance;
    return &sInstance;
  }
} // namespace

namespace moho
{
  /**
   * Startup thunk that constructs the CRandomStream type-info object.
   */
  void register_CRandomStreamTypeInfo()
  {
    (void)AcquireCRandomStreamTypeInfo();
  }

} // namespace moho

namespace
{
} // namespace

// Phase-1 pre-registration: run these descriptor registrations ahead of
// every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
SCFA_PREREGISTER_INIT(
  register_CRandomStreamTypeInfo_f08a86,
  moho::register_CRandomStreamTypeInfo
)
