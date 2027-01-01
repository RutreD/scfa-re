// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/unit/tasks/CUnitSacrificeTaskTypeInfo.h"

#include <cstdint>
#include <new>
#include <typeinfo>

#include "moho/misc/Listener.h"
#include "moho/task/CCommandTask.h"
#include "moho/unit/ECommandEvent.h"
#include "moho/unit/tasks/CUnitSacrificeTask.h"
#include "scfa/core/reflection/NewObjectRef.h"

#include "scfa/core/reflection/Reflection.h"
#include "scfa/core/reflection/StaticInitPhase.h"

namespace
{
  using TypeInfo = moho::CUnitSacrificeTaskTypeInfo;

  [[nodiscard]] TypeInfo& AcquireTypeInfo()
  {
    static TypeInfo sInstance;
    return sInstance;
  }

} // namespace

namespace moho
{
  /**
   * Preregisters `CUnitSacrificeTask` RTTI into the reflection lookup table.
   */
  CUnitSacrificeTaskTypeInfo::CUnitSacrificeTaskTypeInfo()
    : scfa::RType()
  {
    scfa::PreRegisterRType(typeid(CUnitSacrificeTask), this);
  }

  CUnitSacrificeTaskTypeInfo::~CUnitSacrificeTaskTypeInfo() = default;

  const char* CUnitSacrificeTaskTypeInfo::GetName() const
  {
    return "CUnitSacrificeTask";
  }

  /**
   * Sets the reflected size (0x4C) and wires base / allocator callbacks.
   */
  void CUnitSacrificeTaskTypeInfo::Init()
  {
    size_ = sizeof(moho::CUnitSacrificeTask);
    (void)scfa::BindRTypeLifecycleCallbacks(
      this,
      &CUnitSacrificeTaskTypeInfo::NewRef,
      &CUnitSacrificeTaskTypeInfo::CtrRef,
      &CUnitSacrificeTaskTypeInfo::Delete,
      &CUnitSacrificeTaskTypeInfo::Destruct
    );
    scfa::RType::Init();
    AddBase_CCommandTask(this);
    AddBase_Listener_ECommandEvent(this);
    Finish();
  }

  /**
   * Registers `CCommandTask` as the primary reflection base for
   * `CUnitSacrificeTask`.
   */
  void __stdcall CUnitSacrificeTaskTypeInfo::AddBase_CCommandTask(
    scfa::RType* const typeInfo
  )
  {
    scfa::AddReflectedBase<moho::CCommandTask>(typeInfo);
  }

  /**
   * Registers `Listener<ECommandEvent>` as the secondary reflection base for
   * `CUnitSacrificeTask`.
   */
  void __stdcall CUnitSacrificeTaskTypeInfo::AddBase_Listener_ECommandEvent(
    scfa::RType* const typeInfo
  )
  {
    scfa::AddReflectedBase<moho::Listener<moho::ECommandEvent>>(
      typeInfo, scfa::BaseSubobjectOffset<CUnitSacrificeTask, Listener<ECommandEvent>>()
    );
  }

  /**
   * Allocates and initializes one `CUnitSacrificeTask` for reflection use,
   * then returns its typed reflection reference.
   */
  scfa::RRef CUnitSacrificeTaskTypeInfo::NewRef()
  {
    return scfa::NewObjectRef<CUnitSacrificeTask>(nullptr, nullptr);
  }

  /**
   * Constructs one `CUnitSacrificeTask` in caller-provided storage and
   * returns its typed reflection reference.
   */
  scfa::RRef CUnitSacrificeTaskTypeInfo::CtrRef(
    void* const objectStorage
  )
  {
    auto* const task = static_cast<CUnitSacrificeTask*>(objectStorage);
    if (task) {
      new (task) CUnitSacrificeTask(nullptr, nullptr);
    }

    scfa::RRef ref{};
    ref = scfa::MakeRRef<moho::CUnitSacrificeTask>(task);
    return ref;
  }

  /**
   * Deletes a `CUnitSacrificeTask` through its deleting-destructor path.
   */
  void CUnitSacrificeTaskTypeInfo::Delete(
    void* const objectStorage
  )
  {
    delete static_cast<CUnitSacrificeTask*>(objectStorage);
  }

  /**
   * Runs the non-deleting `CUnitSacrificeTask` destructor body on placement
   * storage.
   */
  void CUnitSacrificeTaskTypeInfo::Destruct(
    void* const objectStorage
  )
  {
    if (!objectStorage) {
      return;
    }

    static_cast<CUnitSacrificeTask*>(objectStorage)->~CUnitSacrificeTask();
  }

  /**
   * Constructs the global type-info owner.
   */
  void register_CUnitSacrificeTaskTypeInfo()
  {
    (void)AcquireTypeInfo();
  }
} // namespace moho

// Phase-1 pre-registration: run these descriptor registrations ahead of
// every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
SCFA_PREREGISTER_INIT(
  register_CUnitSacrificeTaskTypeInfo_c94ae0,
  moho::register_CUnitSacrificeTaskTypeInfo
)
