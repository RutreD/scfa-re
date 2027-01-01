// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/path/RDebugNavPathTypeInfo.h"

#include <typeinfo>

#include "moho/path/RDebugNavPath.h"
#include "moho/render/RDebugOverlay.h"
#include "scfa/core/reflection/NewObjectRef.h"

namespace
{
  [[nodiscard]] scfa::RRef MakeTypedRef(
    moho::RDebugNavPath* const object
  )
  {
    scfa::RRef out{};
    out.mObj = object;
    out.mType =
      moho::RDebugNavPath::sType ? moho::RDebugNavPath::sType : scfa::LookupRType(typeid(moho::RDebugNavPath));
    if (moho::RDebugNavPath::sType == nullptr) {
      moho::RDebugNavPath::sType = out.mType;
    }
    return out;
  }

  /**
   * Registers one debug-overlay descriptor pair for navigator-path rendering.
   */
  void RegisterRDebugNavPathOverlayClass(
    moho::RDebugOverlayClass* const typeInfo
  )
  {
    typeInfo->RegisterOverlayClass("Display the navigator paths", "NavPath");
  }
} // namespace

namespace moho
{
  RDebugNavPathTypeInfo::~RDebugNavPathTypeInfo() = default;

  const char* RDebugNavPathTypeInfo::GetName() const
  {
    return "RDebugNavPath";
  }

  void RDebugNavPathTypeInfo::Init()
  {
    size_ = sizeof(RDebugNavPath);
    (void)scfa::BindRTypeLifecycleCallbacks(
      this,
      &RDebugNavPathTypeInfo::NewRef,
      &RDebugNavPathTypeInfo::CtrRef,
      &RDebugNavPathTypeInfo::Delete,
      &RDebugNavPathTypeInfo::Destruct
    );
    AddBase_RDebugOverlay(this);
    scfa::RType::Init();
    RegisterRDebugNavPathOverlayClass(this);
    Finish();
  }

  scfa::RRef RDebugNavPathTypeInfo::NewRef()
  {
    return scfa::NewObjectRef<RDebugNavPath>();
  }

  scfa::RRef RDebugNavPathTypeInfo::CtrRef(
    void* const objectStorage
  )
  {
    auto* const object = scfa::ConstructInStorage<RDebugNavPath>(objectStorage);
    return MakeTypedRef(object);
  }

  void RDebugNavPathTypeInfo::Delete(
    void* const objectStorage
  )
  {
    auto* const object = static_cast<RDebugNavPath*>(objectStorage);
    delete object;
  }

  void RDebugNavPathTypeInfo::Destruct(
    void* const objectStorage
  )
  {
    scfa::DestructInStorage<RDebugNavPath>(objectStorage);
  }

  void RDebugNavPathTypeInfo::AddBase_RDebugOverlay(
    scfa::RType* const typeInfo
  )
  {
    scfa::AddReflectedBase<moho::RDebugOverlay>(typeInfo);
  }
} // namespace moho
