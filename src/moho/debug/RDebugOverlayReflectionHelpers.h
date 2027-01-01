// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <new>
#include <typeinfo>

#include "scfa/core/reflection/Reflection.h"
#include "scfa/core/reflection/NewObjectRef.h"

namespace moho::debug_reflection
{
  [[nodiscard]]
  inline scfa::RType* ResolveCachedType(
    scfa::RType*& cachedType,
    const std::type_info& typeInfo
  )
  {
    return scfa::CachedLookup(cachedType, typeInfo);
  }

  [[nodiscard]]
  scfa::RRef MakeRef(void* object, scfa::RType* typeInfo);

  void AddBase(scfa::RType* owner, scfa::RType* baseType);
  void AddBaseRDebugOverlay(scfa::RType* owner);
  void AddBaseRType(scfa::RType* owner);
  void AddBaseRObject(scfa::RType* owner);
  void AddBaseCScriptObject(scfa::RType* owner);

  template <typename TObject>
  [[nodiscard]]
  scfa::RType* ResolveObjectType(
    scfa::RType*& cachedType
  )
  {
    return cachedType ? cachedType : ResolveCachedType(cachedType, typeid(TObject));
  }

  template <typename TObject>
  [[nodiscard]]
  scfa::RRef NewRef()
  {
    return scfa::NewObjectRef<TObject>();
  }

  template <typename TObject>
  [[nodiscard]]
  scfa::RRef CtrRef(
    void* objectStorage,
    scfa::RType*& cachedType
  )
  {
    auto* const object = static_cast<TObject*>(objectStorage);
    if (object != nullptr) {
      new (object) TObject();
    }
    return MakeRef(object, ResolveObjectType<TObject>(cachedType));
  }

  template <typename TObject>
  void Delete(
    void* objectStorage
  )
  {
    delete static_cast<TObject*>(objectStorage);
  }

  template <typename TObject>
  void Destruct(
    void* objectStorage
  )
  {
    auto* const object = static_cast<TObject*>(objectStorage);
    if (object != nullptr) {
      object->~TObject();
    }
  }
} // namespace moho::debug_reflection
