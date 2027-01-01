// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/path/PathTablesTypeInfo.h"

#include <cstdlib>
#include <new>
#include <typeinfo>

#include "moho/path/PathTables.h"
#include "scfa/core/reflection/StaticInitPhase.h"

/**
 * PathTables registration runs from the earliest C++ initializer segment (binary
 * __xc_a) so the descriptor is preregistered before default-segment bootstrap
 * objects query PathTables RTTI during static initialization.
 */
namespace
{
  [[nodiscard]] moho::PathTablesTypeInfo* AcquirePathTablesTypeInfo()
  {
    static moho::PathTablesTypeInfo sInstance;
    return &sInstance;
  }

} // namespace

namespace moho
{
  /**
   * Preregisters `PathTables` RTTI so lookup resolves to this type helper.
   */
  PathTablesTypeInfo::PathTablesTypeInfo()
    : scfa::RType()
  {
    scfa::PreRegisterRType(typeid(PathTables), this);
  }

  PathTablesTypeInfo::~PathTablesTypeInfo() = default;

  /**
   * Returns the reflection type name literal for PathTables.
   */
  const char* PathTablesTypeInfo::GetName() const
  {
    return "PathTables";
  }

  /**
   * Writes `size_` for PathTables, then performs base-init/finalization.
   */
  void PathTablesTypeInfo::Init()
  {
    size_ = sizeof(PathTables);
    scfa::RType::Init();
    Finish();
  }

  /**
   * Registers the `PathTables` type-info object and installs process-exit cleanup.
   */
  void register_PathTablesTypeInfo()
  {
    (void)AcquirePathTablesTypeInfo();
  }
} // namespace moho

namespace
{
  struct PathTablesTypeInfoRegistration
  {
    PathTablesTypeInfoRegistration()
    {
      (void)moho::register_PathTablesTypeInfo();
    }
  };

  [[maybe_unused]] PathTablesTypeInfoRegistration gPathTablesTypeInfoRegistration;
} // namespace

// Phase-1 pre-registration: run these descriptor registrations ahead of
// every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
SCFA_PREREGISTER_INIT(
  register_PathTablesTypeInfo_7db8da,
  moho::register_PathTablesTypeInfo
)
