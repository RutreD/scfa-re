// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/effects/rendering/CEfxEmitterTypeInfo.h"

#include <cstdlib>
#include <new>
#include <typeinfo>

#include "moho/effects/rendering/CEfxEmitter.h"
#include "scfa/core/reflection/NewObjectRef.h"

#include "scfa/core/reflection/StaticInitPhase.h"

namespace
{
  [[nodiscard]] moho::CEfxEmitterTypeInfo* AcquireCEfxEmitterTypeInfo()
  {
    static moho::CEfxEmitterTypeInfo sInstance;
    return &sInstance;
  }

  struct CEfxEmitterTypeInfoBootstrap
  {
    CEfxEmitterTypeInfoBootstrap()
    {
      (void)moho::register_CEfxEmitterTypeInfoStartup();
    }
  };

  [[maybe_unused]] CEfxEmitterTypeInfoBootstrap gCEfxEmitterTypeInfoBootstrap;
} // namespace

namespace moho
{
  /**
   * Constructs base `RType` and preregisters the `CEfxEmitter` RTTI descriptor.
   */
  CEfxEmitterTypeInfo::CEfxEmitterTypeInfo()
    : scfa::RType()
  {
    scfa::PreRegisterRType(typeid(CEfxEmitter), this);
  }

  /**
   * Releases reflected base/field vectors for `CEfxEmitterTypeInfo`.
   */
  CEfxEmitterTypeInfo::~CEfxEmitterTypeInfo() = default;

  const char* CEfxEmitterTypeInfo::GetName() const
  {
    return "CEfxEmitter";
  }

  /**
   * Sets size, lifetime callbacks, initializes base reflection chain, adds CEffectImpl as reflected base, and finishes
   * type registration.
   */
  void CEfxEmitterTypeInfo::Init()
  {
    size_ = sizeof(CEfxEmitter);
    (void)scfa::BindRTypeLifecycleCallbacks(
      this,
      &CEfxEmitterTypeInfo::NewRef,
      &CEfxEmitterTypeInfo::CtrRef,
      &CEfxEmitterTypeInfo::Delete,
      &CEfxEmitterTypeInfo::Destruct
    );
    scfa::RType::Init();
    AddBase_CEffectImpl(this);
    Finish();
  }

  /**
   * Allocates one `CEfxEmitter` instance via the heap, default-constructs it, and returns a typed reflection reference
   * wrapping the new object.
   */
  scfa::RRef CEfxEmitterTypeInfo::NewRef()
  {
    return scfa::NewObjectRef<CEfxEmitter>();
  }

  /**
   * Placement-constructs one `CEfxEmitter` instance in caller-provided storage and returns a typed reflection
   * reference.
   */
  scfa::RRef CEfxEmitterTypeInfo::CtrRef(
    void* const objectStorage
  )
  {
    auto* const object = (objectStorage != nullptr) ? new (objectStorage) CEfxEmitter() : nullptr;
    scfa::RRef ref{};
    scfa::RRef_CEfxEmitter(&ref, object);
    return ref;
  }

  /**
   * Releases one heap-owned `CEfxEmitter` by invoking the virtual scalar-deleting destructor (vtable slot for
   * `~CEfxEmitter`), which runs the destructor body and frees the storage block.
   */
  void CEfxEmitterTypeInfo::Delete(
    void* const objectStorage
  )
  {
    if (objectStorage != nullptr) {
      delete static_cast<CEfxEmitter*>(objectStorage);
    }
  }

  /**
   * Runs one in-place `CEfxEmitter` destructor through the virtual dtor slot without freeing the backing storage. Used
   * by the reflection system when caller-owned storage must be retained after destruction.
   */
  void CEfxEmitterTypeInfo::Destruct(
    void* const objectStorage
  )
  {
    if (objectStorage != nullptr) {
      static_cast<CEfxEmitter*>(objectStorage)->~CEfxEmitter();
    }
  }

  /**
   * Looks up the CEffectImpl reflection type and registers it as a base class
   * at offset 0 for this type.
   */
  void CEfxEmitterTypeInfo::AddBase_CEffectImpl(
    scfa::RType* const typeInfo
  )
  {
    scfa::AddReflectedBaseType(typeInfo, CEffectImpl::StaticGetClass());
  }

  /**
   * Constructs/preregisters startup RTTI metadata for `moho::CEfxEmitter`.
   */
  scfa::RType* register_CEfxEmitterTypeInfo_00()
  {
    CEfxEmitterTypeInfo* const typeInfo = AcquireCEfxEmitterTypeInfo();
    scfa::PreRegisterRType(typeid(CEfxEmitter), typeInfo);
    return typeInfo;
  }

  /**
   * Registers `CEfxEmitter` RTTI bootstrap and installs process-exit cleanup.
   */
  void register_CEfxEmitterTypeInfoStartup()
  {
    (void)register_CEfxEmitterTypeInfo_00();
  }
} // namespace moho

// Phase-1 pre-registration: run these descriptor registrations ahead of
// every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
SCFA_PREREGISTER_INIT(
  register_CEfxEmitterTypeInfo_00_e6e4eb,
  moho::register_CEfxEmitterTypeInfo_00
)
