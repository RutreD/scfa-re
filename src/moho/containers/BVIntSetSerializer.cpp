// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/containers/BVIntSetSerializer.h"

#include <cstdlib>

#include "scfa/core/utils/Global.h"
#include "moho/containers/BVIntSet.h"
#include "moho/containers/BVIntSetTypeInfo.h"
#include "scfa/core/reflection/StaticInitPhase.h"

/**
 * Make BVIntSet registration run before default-segment bootstrap objects that
 * query BVIntSet RTTI during static initialization.
 */
namespace moho
{
  void register_BVIntSetTypeInfo();
  void register_BVIntSetSerializer();
} // namespace moho

namespace
{
  moho::BVIntSetSerializer gBVIntSetSerializer;

  struct BVIntSetReflectionRegistration
  {
    BVIntSetReflectionRegistration()
    {
      moho::register_BVIntSetTypeInfo();
      moho::register_BVIntSetSerializer();
    }
  };

  BVIntSetReflectionRegistration gBVIntSetReflectionRegistration;
} // namespace

namespace moho
{
  /**
   * Constructs the static `BVIntSetTypeInfo` object.
   */
  void register_BVIntSetTypeInfo()
  {
    static BVIntSetTypeInfo sInstance;
  }

  /**
   * Forces this translation unit's global `BVIntSetSerializer` instance to link into the reflection bootstrap sequence
   * ahead of default-segment consumers that query BVIntSet RTTI.
   */
  void register_BVIntSetSerializer()
  {
    (void)gBVIntSetSerializer;
  }
} // namespace moho

// Phase-1 pre-registration: run these descriptor registrations ahead of
// every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
SCFA_PREREGISTER_INIT(
  register_BVIntSetTypeInfo_180679,
  moho::register_BVIntSetTypeInfo
)
