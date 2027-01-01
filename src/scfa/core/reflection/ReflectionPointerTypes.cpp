// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "scfa/core/reflection/ReflectionPrivate.h"

namespace
{

  template <class TPointee>
  void AssignPointerSlotWithTypeCache(
    void* const obj,
    const scfa::RRef& from,
    scfa::RType*& typeCache
  )
  {
    auto* const slot = static_cast<TPointee**>(obj);
    if (!slot) {
      scfa::HandleAssertFailure("invariant broken: void_pptr", 663, kReflectionHeaderPath);
    }

    scfa::RType* pointeeType = typeCache;
    if (!pointeeType) {
      pointeeType = scfa::LookupRType(typeid(TPointee));
      typeCache = pointeeType;
    }

    const scfa::RRef upcast = scfa::REF_UpcastPtr(from, pointeeType);
    if (from.mObj && !upcast.mObj) {
      throw scfa::BadRefCast("wrong type");
    }

    *slot = static_cast<TPointee*>(upcast.mObj);
  }
  scfa::RType* gShieldRRefType = nullptr;

  template <class T>
  RRef MakePointerSlotRef(
    T** const slot
  )
  {
    RRef out{};
    out.mObj = slot;
    out.mType = T::GetPointerType();
    return out;
  }

  template <class T>
  T* const* TryUpcastPointerSlotOrThrow(
    const RRef& source
  )
  {
    const RRef upcast = scfa::REF_UpcastPtr(source, T::GetPointerType());
    if (!upcast.mObj) {
      throw scfa::BadRefCast("wrong type");
    }

    return static_cast<T* const*>(upcast.mObj);
  }

  /**
   * Upcasts `source` to a `T*` slot, or throws `BadRefCast` naming both types.
   */
  template <class T>
  T** TryUpcastPointerSlotWithTypeNameOrThrow(
    const RRef& source
  )
  {
    const RRef upcast = scfa::REF_UpcastPtr(source, T::GetPointerType());
    auto* const slot = static_cast<T**>(upcast.mObj);
    if (!slot) {
      RType* const targetType = T::GetPointerType();
      const char* const sourceName = source.mType ? source.mType->GetName() : "null";
      throw scfa::BadRefCast(nullptr, sourceName, targetType->GetName());
    }

    return slot;
  }

  template <class T>
  RRef MakePointeeRef(
    T* const object,
    RType* const baseType
  )
  {
    RRef out{};
    out.mObj = nullptr;
    out.mType = baseType;

    if (!object || !baseType) {
      return out;
    }

    RType* dynamicType = baseType;
    try {
      dynamicType = scfa::LookupRType(typeid(*object));
    } catch (...) {
      dynamicType = baseType;
    }

    std::int32_t baseOffset = 0;
    const bool isDerived = dynamicType->IsDerivedFrom(baseType, &baseOffset);
    SCFA_ASSERT(isDerived);
    if (!isDerived) {
      out.mObj = object;
      out.mType = dynamicType;
      return out;
    }

    out.mObj = scfa::CompleteObject(object, baseOffset);
    out.mType = dynamicType;
    return out;
  }

  template <class T>
  fa::string BuildPointerLexical(
    void* const slotObject,
    RType* const pointeeType
  )
  {
    auto* const slot = static_cast<T**>(slotObject);
    if (!slot || !*slot) {
      return fa::string("NULL");
    }

    const RRef pointeeRef = MakePointeeRef<T>(*slot, pointeeType);
    if (!pointeeRef.mObj) {
      return fa::string("NULL");
    }

    const fa::string inner = pointeeRef.GetLexical();
    return STR_Printf("[%s]", inner.c_str());
  }

  /**
   * Allocates one `T*` pointer-slot lane and wraps it as a reflected `RRef`.
   *
   * Confirm a new T's body matches before extending the list.
   */
  template <class T>
  RRef NewPointerSlotRef()
  {
    auto* const slot = static_cast<T**>(::operator new(sizeof(T*)));
    return MakePointerSlotRef<T>(slot);
  }

  /**
   * Allocates one `T*` pointer-slot lane, copies the upcast source slot value into it, and wraps the lane as a
   * reflected `RRef`.
   */
  template <class T>
  RRef CopyPointerSlotRef(
    RRef* const sourceRef
  )
  {
    auto* const slot = static_cast<T**>(::operator new(sizeof(T*)));
    *slot = nullptr;
    if (sourceRef) {
      T* const* const sourceSlot = TryUpcastPointerSlotOrThrow<T>(*sourceRef);
      *slot = sourceSlot ? *sourceSlot : nullptr;
    }
    return MakePointerSlotRef<T>(slot);
  }

  /**
   * Allocates one `ReconBlip*` slot, copies the source lane pointer, and wraps
   * it as `scfa::RRef_ReconBlip_P`.
   */
  RRef CopyReconBlipPointerSlotRef(
    RRef* const sourceRef
  )
  {
    moho::ReconBlip* const source = *sourceRef->TryUpcastReconBlipPointerSlot();
    auto* const slot = static_cast<moho::ReconBlip**>(::operator new(sizeof(moho::ReconBlip*)));
    *slot = source;

    RRef out{};
    out = scfa::MakeRRef<moho::ReconBlip*>(slot);
    return out;
  }

  /**
   * Wraps one existing `ReconBlip*` slot lane as `scfa::RRef_ReconBlip_P`.
   */
  RRef ConstructReconBlipPointerSlotRef(
    void* const slotObject
  )
  {
    RRef out{};
    out = scfa::MakeRRef<moho::ReconBlip*>(static_cast<moho::ReconBlip**>(slotObject));
    return out;
  }

  /**
   * Moves one reflected `ReconBlip*` source slot into one destination slot lane
   * and wraps the destination as one `scfa::RRef_ReconBlip_P` payload.
   */
  RRef MoveReconBlipPointerSlotRef(
    void* const slotObject,
    RRef* const sourceRef
  )
  {
    auto* slot = static_cast<moho::ReconBlip**>(slotObject);
    moho::ReconBlip** resolvedSlot = slot;
    if (slot != nullptr) {
      *slot = *sourceRef->TryUpcastReconBlipPointerSlot();
    } else {
      resolvedSlot = nullptr;
    }

    RRef out{};
    out = scfa::MakeRRef<moho::ReconBlip*>(resolvedSlot);
    return out;
  }

  /**
   * Allocates one `IEffect*` slot, copies the source lane pointer, and wraps it
   * as `scfa::RRef_IEffect_P`.
   */
  RRef CopyIEffectPointerSlotRef(
    RRef* const sourceRef
  )
  {
    moho::IEffect* const source = *sourceRef->TryUpcastIEffectPointerSlot();
    auto* const slot = static_cast<moho::IEffect**>(::operator new(sizeof(moho::IEffect*)));
    *slot = source;

    RRef out{};
    out = scfa::MakeRRef<moho::IEffect*>(slot);
    return out;
  }

  /**
   * Wraps one existing `IEffect*` slot lane as `scfa::RRef_IEffect_P`.
   */
  RRef ConstructIEffectPointerSlotRef(
    void* const slotObject
  )
  {
    RRef out{};
    out = scfa::MakeRRef<moho::IEffect*>(static_cast<moho::IEffect**>(slotObject));
    return out;
  }

  /**
   * Moves one reflected `IEffect*` source slot into one destination slot lane
   * and wraps the destination as one `scfa::RRef_IEffect_P` payload.
   */
  RRef MoveIEffectPointerSlotRef(
    void* const slotObject,
    RRef* const sourceRef
  )
  {
    auto* slot = static_cast<moho::IEffect**>(slotObject);
    moho::IEffect** resolvedSlot = slot;
    if (slot != nullptr) {
      *slot = *sourceRef->TryUpcastIEffectPointerSlot();
    } else {
      resolvedSlot = nullptr;
    }

    RRef out{};
    out = scfa::MakeRRef<moho::IEffect*>(resolvedSlot);
    return out;
  }

  /**
   * Allocates one `CEconomyEvent*` slot, copies the source lane pointer, and
   * wraps it as `scfa::RRef_CEconomyEvent_P`.
   */
  RRef CopyCEconomyEventPointerSlotRef(
    RRef* const sourceRef
  )
  {
    moho::CEconomyEvent* const source = *sourceRef->TryUpcastCEconomyEventPointerSlot();
    auto* const slot = static_cast<moho::CEconomyEvent**>(::operator new(sizeof(moho::CEconomyEvent*)));
    *slot = source;

    RRef out{};
    out = scfa::MakeRRef<moho::CEconomyEvent*>(slot);
    return out;
  }

  /**
   * Wraps one existing `CEconomyEvent*` slot lane as
   * `scfa::RRef_CEconomyEvent_P`.
   */
  RRef ConstructCEconomyEventPointerSlotRef(
    void* const slotObject
  )
  {
    RRef out{};
    out = scfa::MakeRRef<moho::CEconomyEvent*>(static_cast<moho::CEconomyEvent**>(slotObject));
    return out;
  }

  /**
   * Moves one reflected `CEconomyEvent*` source slot into one destination slot
   * lane and wraps the destination as one `scfa::RRef_CEconomyEvent_P` payload.
   */
  RRef MoveCEconomyEventPointerSlotRef(
    void* const slotObject,
    RRef* const sourceRef
  )
  {
    auto* slot = static_cast<moho::CEconomyEvent**>(slotObject);
    moho::CEconomyEvent** resolvedSlot = slot;
    if (slot != nullptr) {
      *slot = *sourceRef->TryUpcastCEconomyEventPointerSlot();
    } else {
      resolvedSlot = nullptr;
    }

    RRef out{};
    out = scfa::MakeRRef<moho::CEconomyEvent*>(resolvedSlot);
    return out;
  }

  // This file's NewCEfxTrailEmitterRef/ConstructCEfxTrailEmitterRefInPlace/
  // DeleteCEfxTrailEmitterStorage/DestructCEfxTrailEmitterStorage/
  // AddCEffectImplBaseField were unwired [[maybe_unused]] duplicates; removed
  // in favor of the single canonical, actually-called citations on the real
  // class.

  /**
   * Wraps existing `T*` pointer-slot storage as a reflected `RRef` without allocating. Confirm a new T's body matches
   * before extending the list.
   */
  template <class T>
  RRef ConstructPointerSlotRef(
    void* const slotObject
  )
  {
    return MakePointerSlotRef<T>(static_cast<T**>(slotObject));
  }

  /**
   * Writes the upcast source slot pointer value into the destination `T*` slot lane and wraps that lane as a reflected
   * `RRef`.
   */
  template <class T>
  RRef MovePointerSlotRef(
    void* const slotObject,
    RRef* const sourceRef
  )
  {
    auto* const slot = static_cast<T**>(slotObject);
    if (slot) {
      *slot = nullptr;
      if (sourceRef) {
        T* const* const sourceSlot = TryUpcastPointerSlotOrThrow<T>(*sourceRef);
        *slot = sourceSlot ? *sourceSlot : nullptr;
      }
    }
    return MakePointerSlotRef<T>(slot);
  }

  /**
   * Releases one allocated pointer-slot lane.
   */
  template <class T>
  void DeletePointerSlot(
    void* const slotObject
  )
  {
    ::operator delete(slotObject);
  }

  /**
   * Wraps a `CTaskThread*` slot pointer as reflected pointer-slot `RRef`.
   */
  RRef MakeCTaskThreadPointerSlotRef(
    moho::CTaskThread** const slot
  )
  {
    return MakePointerSlotRef<moho::CTaskThread>(slot);
  }

  /**
   * Attempts to upcast one reflected reference lane to `CTaskThread*` slot and
   * returns null on mismatch.
   */
  moho::CTaskThread** TryUpcastCTaskThreadPointerSlot(
    const RRef& source
  )
  {
    const RRef upcast = scfa::REF_UpcastPtr(source, moho::CTaskThread::GetPointerType());
    return static_cast<moho::CTaskThread**>(upcast.mObj);
  }

  /**
   * Upcasts one reflected reference lane to `CTaskThread*` slot and throws
   * `BadRefCast` on mismatch.
   */
  moho::CTaskThread** TryUpcastCTaskThreadPointerSlotOrThrow(
    const RRef& source
  )
  {
    moho::CTaskThread** const slot = TryUpcastCTaskThreadPointerSlot(source);
    if (!slot) {
      throw scfa::BadRefCast("wrong type");
    }
    return slot;
  }

  /**
   * Allocates one `CTaskThread*` slot and returns it as typed `RRef`.
   */
  RRef NewCTaskThreadPointerSlotRef()
  {
    auto* const slot = static_cast<moho::CTaskThread**>(::operator new(sizeof(moho::CTaskThread*)));
    return MakeCTaskThreadPointerSlotRef(slot);
  }

  /**
   * Allocates one `CTaskThread*` slot and copies pointer lane value from source.
   */
  RRef CopyCTaskThreadPointerSlotRef(
    RRef* const sourceRef
  )
  {
    auto* const slot = static_cast<moho::CTaskThread**>(::operator new(sizeof(moho::CTaskThread*)));
    *slot = nullptr;
    if (sourceRef) {
      moho::CTaskThread** const sourceSlot = TryUpcastCTaskThreadPointerSlotOrThrow(*sourceRef);
      *slot = sourceSlot ? *sourceSlot : nullptr;
    }
    return MakeCTaskThreadPointerSlotRef(slot);
  }

  /**
   * Wraps existing `CTaskThread*` slot storage as typed `RRef`.
   */
  RRef ConstructCTaskThreadPointerSlotRef(
    void* const slotObject
  )
  {
    return MakeCTaskThreadPointerSlotRef(static_cast<moho::CTaskThread**>(slotObject));
  }

  /**
   * Moves/copies pointer lane value into destination `CTaskThread*` slot.
   */
  RRef MoveCTaskThreadPointerSlotRef(
    void* const slotObject,
    RRef* const sourceRef
  )
  {
    auto* const slot = static_cast<moho::CTaskThread**>(slotObject);
    if (slot) {
      *slot = nullptr;
      if (sourceRef) {
        moho::CTaskThread** const sourceSlot = TryUpcastCTaskThreadPointerSlotOrThrow(*sourceRef);
        *slot = sourceSlot ? *sourceSlot : nullptr;
      }
    }
    return MakeCTaskThreadPointerSlotRef(slot);
  }

  /**
   * Binds new/construct callback lanes for `CTaskThread*` pointer reflection.
   */
  scfa::RPointerTypeBase* BindCTaskThreadPointerNewAndConstruct(
    scfa::RPointerTypeBase* const typeInfo
  )
  {
    typeInfo->newRefFunc_ = &NewCTaskThreadPointerSlotRef;
    typeInfo->ctorRefFunc_ = &ConstructCTaskThreadPointerSlotRef;
    return typeInfo;
  }

  /**
   * Binds copy/move callback lanes for `CTaskThread*` pointer reflection.
   */
  scfa::RPointerTypeBase* BindCTaskThreadPointerCopyAndMove(
    scfa::RPointerTypeBase* const typeInfo
  )
  {
    typeInfo->cpyRefFunc_ = &CopyCTaskThreadPointerSlotRef;
    typeInfo->movRefFunc_ = &MoveCTaskThreadPointerSlotRef;
    return typeInfo;
  }

  /**
   * Wraps one `CLuaConOutputHandler*` slot pointer as reflected pointer-slot `RRef`.
   */
  RRef MakeCLuaConOutputHandlerPointerSlotRef(
    moho::CLuaConOutputHandler** const slot
  )
  {
    return MakePointerSlotRef<moho::CLuaConOutputHandler>(slot);
  }

  /**
   * Upcasts one reflected reference lane to `CLuaConOutputHandler*` slot and
   * throws `BadRefCast` on mismatch.
   */
  moho::CLuaConOutputHandler** TryUpcastCLuaConOutputHandlerPointerSlotOrThrow(
    const RRef& source
  )
  {
    const RRef upcast = scfa::REF_UpcastPtr(source, moho::CLuaConOutputHandler::GetPointerType());
    auto* const slot = static_cast<moho::CLuaConOutputHandler**>(upcast.mObj);
    if (!slot) {
      throw scfa::BadRefCast("wrong type");
    }
    return slot;
  }

  /**
   * Allocates one `CLuaConOutputHandler*` slot and returns it as typed `RRef`.
   */
  RRef NewCLuaConOutputHandlerPointerSlotRef()
  {
    auto* const slot = static_cast<moho::CLuaConOutputHandler**>(::operator new(sizeof(moho::CLuaConOutputHandler*)));
    return MakeCLuaConOutputHandlerPointerSlotRef(slot);
  }

  /**
   * Allocates one `CLuaConOutputHandler*` slot and copies pointer lane value from source.
   */
  RRef CopyCLuaConOutputHandlerPointerSlotRef(
    RRef* const sourceRef
  )
  {
    auto* const slot = static_cast<moho::CLuaConOutputHandler**>(::operator new(sizeof(moho::CLuaConOutputHandler*)));
    *slot = nullptr;
    if (sourceRef) {
      moho::CLuaConOutputHandler** const sourceSlot = TryUpcastCLuaConOutputHandlerPointerSlotOrThrow(*sourceRef);
      *slot = sourceSlot ? *sourceSlot : nullptr;
    }
    return MakeCLuaConOutputHandlerPointerSlotRef(slot);
  }

  /**
   * Wraps existing `CLuaConOutputHandler*` slot storage as typed `RRef`.
   */
  RRef ConstructCLuaConOutputHandlerPointerSlotRef(
    void* const slotObject
  )
  {
    return MakeCLuaConOutputHandlerPointerSlotRef(static_cast<moho::CLuaConOutputHandler**>(slotObject));
  }

  /**
   * Moves/copies pointer lane value into destination `CLuaConOutputHandler*` slot.
   */
  RRef MoveCLuaConOutputHandlerPointerSlotRef(
    void* const slotObject,
    RRef* const sourceRef
  )
  {
    auto* const slot = static_cast<moho::CLuaConOutputHandler**>(slotObject);
    if (slot) {
      *slot = nullptr;
      if (sourceRef) {
        moho::CLuaConOutputHandler** const sourceSlot = TryUpcastCLuaConOutputHandlerPointerSlotOrThrow(*sourceRef);
        *slot = sourceSlot ? *sourceSlot : nullptr;
      }
    }
    return MakeCLuaConOutputHandlerPointerSlotRef(slot);
  }

  /**
   * Binds new/construct callback lanes for `CLuaConOutputHandler*` pointer reflection.
   */
  scfa::RPointerTypeBase* BindCLuaConOutputHandlerPointerNewAndConstruct(
    scfa::RPointerTypeBase* const typeInfo
  )
  {
    typeInfo->newRefFunc_ = &NewCLuaConOutputHandlerPointerSlotRef;
    typeInfo->ctorRefFunc_ = &ConstructCLuaConOutputHandlerPointerSlotRef;
    return typeInfo;
  }

  /**
   * Binds copy/move callback lanes for `CLuaConOutputHandler*` pointer reflection.
   */
  scfa::RPointerTypeBase* BindCLuaConOutputHandlerPointerCopyAndMove(
    scfa::RPointerTypeBase* const typeInfo
  )
  {
    typeInfo->cpyRefFunc_ = &CopyCLuaConOutputHandlerPointerSlotRef;
    typeInfo->movRefFunc_ = &MoveCLuaConOutputHandlerPointerSlotRef;
    return typeInfo;
  }

  /**
   * Applies full pointer-slot callback wiring and lane metadata for
   * `CLuaConOutputHandler*` reflection.
   */
  scfa::RPointerTypeBase* BindCLuaConOutputHandlerPointerAll(
    scfa::RPointerTypeBase* const typeInfo
  )
  {
    typeInfo->v24 = true;
    typeInfo->size_ = sizeof(moho::CLuaConOutputHandler*);
    BindCLuaConOutputHandlerPointerNewAndConstruct(typeInfo);
    BindCLuaConOutputHandlerPointerCopyAndMove(typeInfo);
    typeInfo->deleteFunc_ = &DeletePointerSlot<moho::CLuaConOutputHandler>;
    return typeInfo;
  }

  /**
   * Applies full pointer-slot callback wiring and lane metadata for
   * `CScriptObject*` reflection.
   */
  scfa::RPointerTypeBase* BindCScriptObjectPointerAll(
    scfa::RPointerTypeBase* const typeInfo
  )
  {
    typeInfo->v24 = true;
    typeInfo->size_ = sizeof(moho::CScriptObject*);
    typeInfo->newRefFunc_ = &NewCScriptObjectPointerSlotRef;
    typeInfo->ctorRefFunc_ = &ConstructCScriptObjectPointerSlotRef;
    typeInfo->cpyRefFunc_ = &CopyCScriptObjectPointerSlotRef;
    typeInfo->movRefFunc_ = &MoveCScriptObjectPointerSlotRef;
    typeInfo->deleteFunc_ = &DeletePointerSlot<moho::CScriptObject>;
    return typeInfo;
  }

  /**
   * Releases one allocated `CSndParams*` pointer-slot lane.
   */
  void DeleteCSndParamsPointerSlot(
    void* const slotObject
  )
  {
    ::operator delete(slotObject);
  }

  /**
   * Allocates one `CSndParams*` pointer-slot lane and wraps it as `RRef`.
   */
  RRef NewCSndParamsPointerSlotRef()
  {
    auto* const slot = static_cast<moho::CSndParams**>(::operator new(sizeof(moho::CSndParams*)));
    RRef out{};
    out = scfa::MakeRRef<moho::CSndParams*>(slot);
    return out;
  }

  /**
   * Allocates one `CSndParams*` pointer-slot lane and copies source slot value.
   */
  RRef CopyCSndParamsPointerSlotRef(
    RRef* const sourceRef
  )
  {
    auto* const slot = static_cast<moho::CSndParams**>(::operator new(sizeof(moho::CSndParams*)));
    if (slot) {
      const RRef upcast = scfa::REF_UpcastPtr(*sourceRef, moho::CSndParams::GetPointerType());
      auto* const sourceSlot = static_cast<moho::CSndParams**>(upcast.mObj);
      if (!sourceSlot) {
        throw scfa::BadRefCast("wrong type");
      }
      *slot = *sourceSlot;
    }

    RRef out{};
    out = scfa::MakeRRef<moho::CSndParams*>(slot);
    return out;
  }

  /**
   * Wraps existing `CSndParams*` pointer-slot storage as reflected `RRef`.
   */
  RRef ConstructCSndParamsPointerSlotRef(
    void* const slotObject
  )
  {
    RRef out{};
    out = scfa::MakeRRef<moho::CSndParams*>(static_cast<moho::CSndParams**>(slotObject));
    return out;
  }

  /**
   * Writes source slot pointer value into destination `CSndParams*` slot lane.
   */
  RRef MoveCSndParamsPointerSlotRef(
    void* const slotObject,
    RRef* const sourceRef
  )
  {
    auto* slot = static_cast<moho::CSndParams**>(slotObject);
    if (slot) {
      const RRef upcast = scfa::REF_UpcastPtr(*sourceRef, moho::CSndParams::GetPointerType());
      auto* const sourceSlot = static_cast<moho::CSndParams**>(upcast.mObj);
      if (!sourceSlot) {
        throw scfa::BadRefCast("wrong type");
      }
      *slot = *sourceSlot;
    } else {
      slot = nullptr;
    }

    RRef out{};
    out = scfa::MakeRRef<moho::CSndParams*>(slot);
    return out;
  }

  /**
   * Allocates one `RBlueprint*` pointer-slot lane and wraps it as `RRef`.
   */
  RRef NewRBlueprintPointerSlotRef()
  {
    auto* const slot = static_cast<moho::RBlueprint**>(::operator new(sizeof(moho::RBlueprint*)));
    RRef out{};
    out = scfa::MakeRRef<moho::RBlueprint*>(slot);
    return out;
  }

  /**
   * Allocates one `RBlueprint*` pointer-slot lane and copies the upcast source
   * slot value into it. Frees the new slot and rethrows if the upcast fails.
   */
  RRef CopyRBlueprintPointerSlotRef(
    RRef* const sourceRef
  )
  {
    auto* const slot = static_cast<moho::RBlueprint**>(::operator new(sizeof(moho::RBlueprint*)));
    if (slot) {
      try {
        *slot = *sourceRef->TryUpcastRBlueprintPointerSlot();
      } catch (...) {
        ::operator delete(slot);
        throw;
      }
    }

    RRef out{};
    out = scfa::MakeRRef<moho::RBlueprint*>(slot);
    return out;
  }

  /**
   * Wraps existing `RBlueprint*` pointer-slot storage as a reflected `RRef`.
   */
  RRef ConstructRBlueprintPointerSlotRef(
    void* const slotObject
  )
  {
    RRef out{};
    out = scfa::MakeRRef<moho::RBlueprint*>(static_cast<moho::RBlueprint**>(slotObject));
    return out;
  }

  /**
   * Writes the upcast source slot pointer value into the destination
   * `RBlueprint*` slot lane.
   */
  RRef MoveRBlueprintPointerSlotRef(
    void* const slotObject,
    RRef* const sourceRef
  )
  {
    auto* const slot = static_cast<moho::RBlueprint**>(slotObject);
    if (slot) {
      *slot = *sourceRef->TryUpcastRBlueprintPointerSlot();
    }

    RRef out{};
    out = scfa::MakeRRef<moho::RBlueprint*>(slot);
    return out;
  }

  /**
   * Allocates one `RUnitBlueprint*` pointer-slot lane and wraps it as `RRef`.
   */
  RRef NewRUnitBlueprintPointerSlotRef()
  {
    auto* const slot = static_cast<moho::RUnitBlueprint**>(::operator new(sizeof(moho::RUnitBlueprint*)));
    RRef out{};
    out = scfa::MakeRRef<moho::RUnitBlueprint*>(slot);
    return out;
  }

  /**
   * Allocates one `RUnitBlueprint*` pointer-slot lane and copies the upcast source slot value into it. Frees the new
   * slot and rethrows if the upcast fails.
   */
  RRef CopyRUnitBlueprintPointerSlotRef(
    RRef* const sourceRef
  )
  {
    auto* const slot = static_cast<moho::RUnitBlueprint**>(::operator new(sizeof(moho::RUnitBlueprint*)));
    if (slot) {
      try {
        *slot = *sourceRef->TryUpcastRUnitBlueprintPointerSlot();
      } catch (...) {
        ::operator delete(slot);
        throw;
      }
    }

    RRef out{};
    out = scfa::MakeRRef<moho::RUnitBlueprint*>(slot);
    return out;
  }

  /**
   * Wraps existing `RUnitBlueprint*` pointer-slot storage as a reflected
   * `RRef`.
   */
  RRef ConstructRUnitBlueprintPointerSlotRef(
    void* const slotObject
  )
  {
    RRef out{};
    out = scfa::MakeRRef<moho::RUnitBlueprint*>(static_cast<moho::RUnitBlueprint**>(slotObject));
    return out;
  }

  /**
   * Writes the upcast source slot pointer value into the destination
   * `RUnitBlueprint*` slot lane.
   */
  RRef MoveRUnitBlueprintPointerSlotRef(
    void* const slotObject,
    RRef* const sourceRef
  )
  {
    auto* const slot = static_cast<moho::RUnitBlueprint**>(slotObject);
    if (slot) {
      *slot = *sourceRef->TryUpcastRUnitBlueprintPointerSlot();
    }

    RRef out{};
    out = scfa::MakeRRef<moho::RUnitBlueprint*>(slot);
    return out;
  }

  /**
   * Allocates one `UnitWeapon*` pointer-slot lane and wraps it as `RRef`.
   */
  RRef NewUnitWeaponPointerSlotRef()
  {
    auto* const slot = static_cast<moho::UnitWeapon**>(::operator new(sizeof(moho::UnitWeapon*)));
    RRef out{};
    out = scfa::MakeRRef<moho::UnitWeapon*>(slot);
    return out;
  }

  /**
   * Allocates one `UnitWeapon*` pointer-slot lane and copies the upcast source
   * slot value into it. Frees the new slot and rethrows if the upcast fails.
   */
  RRef CopyUnitWeaponPointerSlotRef(
    RRef* const sourceRef
  )
  {
    auto* const slot = static_cast<moho::UnitWeapon**>(::operator new(sizeof(moho::UnitWeapon*)));
    if (slot) {
      try {
        *slot = *sourceRef->TryUpcastUnitWeaponPointerSlot();
      } catch (...) {
        ::operator delete(slot);
        throw;
      }
    }

    RRef out{};
    out = scfa::MakeRRef<moho::UnitWeapon*>(slot);
    return out;
  }

  /**
   * Wraps existing `UnitWeapon*` pointer-slot storage as a reflected `RRef`.
   */
  RRef ConstructUnitWeaponPointerSlotRef(
    void* const slotObject
  )
  {
    RRef out{};
    out = scfa::MakeRRef<moho::UnitWeapon*>(static_cast<moho::UnitWeapon**>(slotObject));
    return out;
  }

  /**
   * Writes the upcast source slot pointer value into the destination
   * `UnitWeapon*` slot lane.
   */
  RRef MoveUnitWeaponPointerSlotRef(
    void* const slotObject,
    RRef* const sourceRef
  )
  {
    auto* const slot = static_cast<moho::UnitWeapon**>(slotObject);
    if (slot) {
      *slot = *sourceRef->TryUpcastUnitWeaponPointerSlot();
    }

    RRef out{};
    out = scfa::MakeRRef<moho::UnitWeapon*>(slot);
    return out;
  }

  scfa::RPointerType<moho::CAcquireTargetTask> gCAcquireTargetTaskPointerType;
  scfa::RPointerType<moho::SimArmy> gSimArmyPointerType;
  scfa::RPointerType<moho::Shield> gShieldPointerType;
  scfa::RPointerType<moho::CDecalHandle> gCDecalHandlePointerType;
} // namespace

namespace scfa
{
  scfa::RType* preregister_CAcquireTargetTaskPointerTypeStartup()
  {
    scfa::PreRegisterRType(typeid(moho::CAcquireTargetTask*), &gCAcquireTargetTaskPointerType);
    return &gCAcquireTargetTaskPointerType;
  }

  /**
   * Preregisters the startup-owned pointer reflection descriptor for
   * `moho::SimArmy*` and returns it.
   */
  scfa::RType* preregister_SimArmyPointerTypeStartup()
  {
    scfa::PreRegisterRType(typeid(moho::SimArmy*), &gSimArmyPointerType);
    return &gSimArmyPointerType;
  }

  /**
   * Preregisters the startup-owned pointer reflection descriptor for
   * `moho::Shield*` and returns it.
   */
  scfa::RType* preregister_ShieldPointerTypeStartup()
  {
    scfa::PreRegisterRType(typeid(moho::Shield*), &gShieldPointerType);
    return &gShieldPointerType;
  }

  /**
   * Preregisters the startup-owned pointer reflection descriptor for
   * `moho::CDecalHandle*` and returns it.
   */
  scfa::RType* preregister_CDecalHandlePointerTypeStartup()
  {
    scfa::PreRegisterRType(typeid(moho::CDecalHandle*), &gCDecalHandlePointerType);
    return &gCDecalHandlePointerType;
  }

  /**
   * Upcasts this reflected reference to one `RBlueprint*` pointer-slot lane and
   * throws `BadRefCast` with source/target names on mismatch.
   */
  moho::RBlueprint** RRef::TryUpcastRBlueprintPointerSlot() const
  {
    return TryUpcastPointerSlotWithTypeNameOrThrow<moho::RBlueprint>(*this);
  }

  /**
   * Upcasts this reflected reference to one `IFormationInstance*` pointer-slot
   * lane and throws `BadRefCast` with source/target names on mismatch.
   */
  moho::IFormationInstance** RRef::TryUpcastIFormationInstancePointerSlot() const
  {
    return TryUpcastPointerSlotWithTypeNameOrThrow<moho::IFormationInstance>(*this);
  }

  /**
   * Upcasts this reflected reference to one `RUnitBlueprint*` pointer-slot lane
   * and throws `BadRefCast` with source/target names on mismatch.
   */
  moho::RUnitBlueprint** RRef::TryUpcastRUnitBlueprintPointerSlot() const
  {
    return TryUpcastPointerSlotWithTypeNameOrThrow<moho::RUnitBlueprint>(*this);
  }

  /**
   * Upcasts this reflected reference to one `ReconBlip*` pointer-slot lane and
   * throws `BadRefCast` with source/target names on mismatch.
   */
  moho::ReconBlip** RRef::TryUpcastReconBlipPointerSlot() const
  {
    return TryUpcastPointerSlotWithTypeNameOrThrow<moho::ReconBlip>(*this);
  }

  /**
   * Upcasts this reflected reference to one `UnitWeapon*` pointer-slot lane and
   * throws `BadRefCast` with source/target names on mismatch.
   */
  moho::UnitWeapon** RRef::TryUpcastUnitWeaponPointerSlot() const
  {
    return TryUpcastPointerSlotWithTypeNameOrThrow<moho::UnitWeapon>(*this);
  }

  /**
   * Upcasts this reflected reference to one `CAcquireTargetTask*` pointer-slot
   * lane and throws `BadRefCast` with source/target names on mismatch.
   */
  moho::CAcquireTargetTask** RRef::TryUpcastCAcquireTargetTaskPointerSlot() const
  {
    return TryUpcastPointerSlotWithTypeNameOrThrow<moho::CAcquireTargetTask>(*this);
  }

  /**
   * Upcasts this reflected reference to one `IAniManipulator*` pointer-slot lane
   * and throws `BadRefCast` with source/target names on mismatch.
   */
  moho::IAniManipulator** RRef::TryUpcastIAniManipulatorPointerSlot() const
  {
    return TryUpcastPointerSlotWithTypeNameOrThrow<moho::IAniManipulator>(*this);
  }

  /**
   * Upcasts this reflected reference to one `IEffect*` pointer-slot lane and
   * throws `BadRefCast` with source/target names on mismatch.
   */
  moho::IEffect** RRef::TryUpcastIEffectPointerSlot() const
  {
    return TryUpcastPointerSlotWithTypeNameOrThrow<moho::IEffect>(*this);
  }

  /**
   * Upcasts this reflected reference to one `Entity*` pointer-slot lane and
   * throws `BadRefCast` with source/target names on mismatch.
   */
  moho::Entity** RRef::TryUpcastEntityPointerSlot() const
  {
    return TryUpcastPointerSlotWithTypeNameOrThrow<moho::Entity>(*this);
  }

  /**
   * Upcasts this reflected reference to one `CEconomyEvent*` pointer-slot lane
   * and throws `BadRefCast` with source/target names on mismatch.
   */
  moho::CEconomyEvent** RRef::TryUpcastCEconomyEventPointerSlot() const
  {
    return TryUpcastPointerSlotWithTypeNameOrThrow<moho::CEconomyEvent>(*this);
  }

  /**
   * Upcasts this reflected reference to one `CUnitCommand*` pointer-slot lane
   * and throws `BadRefCast` with source/target names on mismatch.
   */
  moho::CUnitCommand** RRef::TryUpcastCUnitCommandPointerSlot() const
  {
    return TryUpcastPointerSlotWithTypeNameOrThrow<moho::CUnitCommand>(*this);
  }

  /**
   * Upcasts this reflected reference to one `CArmyStatItem*` pointer-slot lane
   * and throws `BadRefCast` with source/target names on mismatch.
   */
  moho::CArmyStatItem** RRef::TryUpcastCArmyStatItemPointerSlot() const
  {
    return TryUpcastPointerSlotWithTypeNameOrThrow<moho::CArmyStatItem>(*this);
  }

  /**
   * Upcasts this reflected reference to one `SimArmy*` pointer-slot lane and
   * throws `BadRefCast` with source/target names on mismatch.
   */
  moho::SimArmy** RRef::TryUpcastSimArmyPointerSlot() const
  {
    return TryUpcastPointerSlotWithTypeNameOrThrow<moho::SimArmy>(*this);
  }

  /**
   * Upcasts this reflected reference to one `Shield*` pointer-slot lane and
   * throws `BadRefCast` with source/target names on mismatch.
   */
  moho::Shield** RRef::TryUpcastShieldPointerSlot() const
  {
    return TryUpcastPointerSlotWithTypeNameOrThrow<moho::Shield>(*this);
  }

  /**
   * Upcasts this reflected reference to one `CDecalHandle*` pointer-slot lane
   * and throws `BadRefCast` with source/target names on mismatch.
   */
  moho::CDecalHandle** RRef::TryUpcastCDecalHandlePointerSlot() const
  {
    return TryUpcastPointerSlotWithTypeNameOrThrow<moho::CDecalHandle>(*this);
  }

  scfa::RPointerType<moho::CTaskThread>::RPointerType()
    : RPointerTypeBase()
  {
    scfa::PreRegisterRType(typeid(moho::CTaskThread*), this);
  }

  const char* scfa::RPointerType<moho::CTaskThread>::GetName() const
  {
    static const fa::string sName = fa::string(GetPointeeType()->GetName()) + "*";
    return sName.c_str();
  }

  fa::string scfa::RPointerType<moho::CTaskThread>::GetLexical(
    const RRef& ref
  ) const
  {
    return BuildPointerLexical<moho::CTaskThread>(ref.mObj, GetPointeeType());
  }

  const RIndexed* scfa::RPointerType<moho::CTaskThread>::IsIndexed() const
  {
    return AsIndexedSelf();
  }

  const RIndexed* scfa::RPointerType<moho::CTaskThread>::IsPointer() const
  {
    return AsIndexedSelf();
  }

  void scfa::RPointerType<moho::CTaskThread>::Init()
  {
    v24 = true;
    size_ = sizeof(moho::CTaskThread*);
    BindCTaskThreadPointerNewAndConstruct(this);
    BindCTaskThreadPointerCopyAndMove(this);
    deleteFunc_ = &DeletePointerSlot<moho::CTaskThread>;
  }

  RType* scfa::RPointerType<moho::CTaskThread>::GetPointeeType() const
  {
    return scfa::RTypeOf<moho::CTaskThread>();
  }

  const char* scfa::RPointerType<moho::CAcquireTargetTask>::GetName() const
  {
    static const fa::string sName = fa::string(GetPointeeType()->GetName()) + "*";
    return sName.c_str();
  }

  fa::string scfa::RPointerType<moho::CAcquireTargetTask>::GetLexical(
    const RRef& ref
  ) const
  {
    return BuildPointerLexical<moho::CAcquireTargetTask>(ref.mObj, GetPointeeType());
  }

  const RIndexed* scfa::RPointerType<moho::CAcquireTargetTask>::IsIndexed() const
  {
    return AsIndexedSelf();
  }

  const RIndexed* scfa::RPointerType<moho::CAcquireTargetTask>::IsPointer() const
  {
    return AsIndexedSelf();
  }

  /**
   * Upcasts a reflected source reference to `CAcquireTargetTask*` and stores it
   * in the destination pointer slot.
   */
  void scfa::RPointerType<moho::CAcquireTargetTask>::AssignPointer(
    void* const obj,
    const RRef& from
  ) const
  {
    AssignPointerSlotWithTypeCache<moho::CAcquireTargetTask>(obj, from, moho::CAcquireTargetTask::sType);
  }

  void scfa::RPointerType<moho::CAcquireTargetTask>::Init()
  {
    v24 = true;
    size_ = sizeof(moho::CAcquireTargetTask*);
    newRefFunc_ = &NewPointerSlotRef<moho::CAcquireTargetTask>;
    cpyRefFunc_ = &CopyPointerSlotRef<moho::CAcquireTargetTask>;
    deleteFunc_ = &DeletePointerSlot<moho::CAcquireTargetTask>;
    ctorRefFunc_ = &ConstructPointerSlotRef<moho::CAcquireTargetTask>;
    movRefFunc_ = &MovePointerSlotRef<moho::CAcquireTargetTask>;
  }

  RType* scfa::RPointerType<moho::CAcquireTargetTask>::GetPointeeType() const
  {
    return scfa::RTypeOf<moho::CAcquireTargetTask>();
  }

  /**
   * Builds and caches the `"SimArmy*"` pointer-type name lane from the pointee's
   * reflected name.
   */
  const char* scfa::RPointerType<moho::SimArmy>::GetName() const
  {
    static const fa::string sName = fa::string(GetPointeeType()->GetName()) + "*";
    return sName.c_str();
  }

  /**
   * Renders a reflected `SimArmy*` slot as `"[<pointee lexical>]"`, or `"NULL"`
   * when the slot is empty.
   */
  fa::string scfa::RPointerType<moho::SimArmy>::GetLexical(
    const RRef& ref
  ) const
  {
    return BuildPointerLexical<moho::SimArmy>(ref.mObj, GetPointeeType());
  }

  const RIndexed* scfa::RPointerType<moho::SimArmy>::IsIndexed() const
  {
    return AsIndexedSelf();
  }

  const RIndexed* scfa::RPointerType<moho::SimArmy>::IsPointer() const
  {
    return AsIndexedSelf();
  }

  /**
   * Builds a reflected reference to the `ind`-th `SimArmy` in the array the
   * pointer slot addresses (stride `sizeof(SimArmy)`).
   */
  RRef scfa::RPointerType<moho::SimArmy>::SubscriptIndex(
    void* const obj,
    const int ind
  ) const
  {
    auto* const slot = static_cast<moho::SimArmy**>(obj);
    RRef out{};
    out = scfa::MakeRRef<moho::SimArmy>((*slot) + ind);
    return out;
  }

  /**
   * Returns 1 when the pointer slot is non-null, else 0 (a pointer type holds at
   * most one element).
   */
  size_t scfa::RPointerType<moho::SimArmy>::GetCount(
    void* const obj
  ) const
  {
    auto* const slot = static_cast<moho::SimArmy* const*>(obj);
    return (*slot != nullptr) ? 1u : 0u;
  }

  /**
   * Upcasts a reflected source reference to `SimArmy*` and stores it in the
   * destination pointer slot.
   */
  void scfa::RPointerType<moho::SimArmy>::AssignPointer(
    void* const obj,
    const RRef& from
  ) const
  {
    AssignPointerSlotWithTypeCache<moho::SimArmy>(obj, from, moho::SimArmy::sType);
  }

  /**
   * Marks the descriptor active, records the pointer element size, and installs
   * the per-`SimArmy` slot new/copy/delete/construct/move operation handlers.
   */
  void scfa::RPointerType<moho::SimArmy>::Init()
  {
    v24 = true;
    size_ = sizeof(moho::SimArmy*);
    newRefFunc_ = &NewPointerSlotRef<moho::SimArmy>;
    cpyRefFunc_ = &CopyPointerSlotRef<moho::SimArmy>;
    deleteFunc_ = &DeletePointerSlot<moho::SimArmy>;
    ctorRefFunc_ = &ConstructPointerSlotRef<moho::SimArmy>;
    movRefFunc_ = &MovePointerSlotRef<moho::SimArmy>;
  }

  RType* scfa::RPointerType<moho::SimArmy>::GetPointeeType() const
  {
    return scfa::RTypeOf<moho::SimArmy>();
  }

  /**
   * Builds and caches the `"Shield*"` pointer-type name lane from the pointee's
   * reflected name.
   */
  const char* scfa::RPointerType<moho::Shield>::GetName() const
  {
    static const fa::string sName = fa::string(GetPointeeType()->GetName()) + "*";
    return sName.c_str();
  }

  /**
   * Renders a reflected `Shield*` slot as `"[<pointee lexical>]"`, or `"NULL"`
   * when the slot is empty.
   */
  fa::string scfa::RPointerType<moho::Shield>::GetLexical(
    const RRef& ref
  ) const
  {
    return BuildPointerLexical<moho::Shield>(ref.mObj, GetPointeeType());
  }

  const RIndexed* scfa::RPointerType<moho::Shield>::IsIndexed() const
  {
    return AsIndexedSelf();
  }

  const RIndexed* scfa::RPointerType<moho::Shield>::IsPointer() const
  {
    return AsIndexedSelf();
  }

  /**
   * Builds a reflected reference to the `ind`-th `Shield` in the array the
   * pointer slot addresses (stride `sizeof(Shield)`).
   */
  RRef scfa::RPointerType<moho::Shield>::SubscriptIndex(
    void* const obj,
    const int ind
  ) const
  {
    auto* const slot = static_cast<moho::Shield**>(obj);
    RRef out{};
    out = scfa::MakeRRef<moho::Shield>((*slot) + ind);
    return out;
  }

  /**
   * Returns 1 when the pointer slot is non-null, else 0 (a pointer type holds at
   * most one element).
   */
  size_t scfa::RPointerType<moho::Shield>::GetCount(
    void* const obj
  ) const
  {
    auto* const slot = static_cast<moho::Shield* const*>(obj);
    return (*slot != nullptr) ? 1u : 0u;
  }

  /**
   * Upcasts a reflected source reference to `Shield*` and stores it in the
   * destination pointer slot.
   */
  void scfa::RPointerType<moho::Shield>::AssignPointer(
    void* const obj,
    const RRef& from
  ) const
  {
    AssignPointerSlotWithTypeCache<moho::Shield>(obj, from, gShieldRRefType);
  }

  /**
   * Marks the descriptor active, records the pointer element size, and installs
   * the per-`Shield` slot new/copy/delete/construct/move operation handlers.
   */
  void scfa::RPointerType<moho::Shield>::Init()
  {
    v24 = true;
    size_ = sizeof(moho::Shield*);
    newRefFunc_ = &NewPointerSlotRef<moho::Shield>;
    cpyRefFunc_ = &CopyPointerSlotRef<moho::Shield>;
    deleteFunc_ = &DeletePointerSlot<moho::Shield>;
    ctorRefFunc_ = &ConstructPointerSlotRef<moho::Shield>;
    movRefFunc_ = &MovePointerSlotRef<moho::Shield>;
  }

  RType* scfa::RPointerType<moho::Shield>::GetPointeeType() const
  {
    if (gShieldRRefType == nullptr) {
      gShieldRRefType = scfa::LookupRType(typeid(moho::Shield));
    }
    return gShieldRRefType;
  }

  /**
   * Builds and caches the `"CDecalHandle*"` pointer-type name lane from the
   * pointee's reflected name.
   */
  const char* scfa::RPointerType<moho::CDecalHandle>::GetName() const
  {
    static const fa::string sName = fa::string(GetPointeeType()->GetName()) + "*";
    return sName.c_str();
  }

  /**
   * Renders a reflected `CDecalHandle*` slot as `"[<pointee lexical>]"`, or
   * `"NULL"` when the slot is empty.
   */
  fa::string scfa::RPointerType<moho::CDecalHandle>::GetLexical(
    const RRef& ref
  ) const
  {
    return BuildPointerLexical<moho::CDecalHandle>(ref.mObj, GetPointeeType());
  }

  const RIndexed* scfa::RPointerType<moho::CDecalHandle>::IsIndexed() const
  {
    return AsIndexedSelf();
  }

  const RIndexed* scfa::RPointerType<moho::CDecalHandle>::IsPointer() const
  {
    return AsIndexedSelf();
  }

  /**
   * Builds a reflected reference to the `ind`-th `CDecalHandle` in the array the
   * pointer slot addresses (stride `sizeof(CDecalHandle)`).
   */
  RRef scfa::RPointerType<moho::CDecalHandle>::SubscriptIndex(
    void* const obj,
    const int ind
  ) const
  {
    auto* const slot = static_cast<moho::CDecalHandle**>(obj);
    RRef out{};
    out = scfa::MakeRRef<moho::CDecalHandle>((*slot) + ind);
    return out;
  }

  /**
   * Returns 1 when the pointer slot is non-null, else 0 (a pointer type holds at
   * most one element).
   */
  size_t scfa::RPointerType<moho::CDecalHandle>::GetCount(
    void* const obj
  ) const
  {
    auto* const slot = static_cast<moho::CDecalHandle* const*>(obj);
    return (*slot != nullptr) ? 1u : 0u;
  }

  /**
   * Upcasts a reflected source reference to `CDecalHandle*` and stores it in the
   * destination pointer slot.
   */
  void scfa::RPointerType<moho::CDecalHandle>::AssignPointer(
    void* const obj,
    const RRef& from
  ) const
  {
    AssignPointerSlotWithTypeCache<moho::CDecalHandle>(obj, from, moho::CDecalHandle::sType);
  }

  /**
   * Marks the descriptor active, records the pointer element size, and installs the per-`CDecalHandle` slot
   * new/copy/delete/construct/move operation handlers.
   */
  void scfa::RPointerType<moho::CDecalHandle>::Init()
  {
    v24 = true;
    size_ = sizeof(moho::CDecalHandle*);
    newRefFunc_ = &NewPointerSlotRef<moho::CDecalHandle>;
    cpyRefFunc_ = &CopyPointerSlotRef<moho::CDecalHandle>;
    deleteFunc_ = &DeletePointerSlot<moho::CDecalHandle>;
    ctorRefFunc_ = &ConstructPointerSlotRef<moho::CDecalHandle>;
    movRefFunc_ = &MovePointerSlotRef<moho::CDecalHandle>;
  }

  RType* scfa::RPointerType<moho::CDecalHandle>::GetPointeeType() const
  {
    if (moho::CDecalHandle::sType == nullptr) {
      moho::CDecalHandle::sType = scfa::LookupRType(typeid(moho::CDecalHandle));
    }
    return moho::CDecalHandle::sType;
  }

  const char* scfa::RPointerType<moho::RBlueprint>::GetName() const
  {
    static const fa::string sName = fa::string(GetPointeeType()->GetName()) + "*";
    return sName.c_str();
  }

  fa::string scfa::RPointerType<moho::RBlueprint>::GetLexical(
    const RRef& ref
  ) const
  {
    return BuildPointerLexical<moho::RBlueprint>(ref.mObj, GetPointeeType());
  }

  const RIndexed* scfa::RPointerType<moho::RBlueprint>::IsIndexed() const
  {
    return AsIndexedSelf();
  }

  const RIndexed* scfa::RPointerType<moho::RBlueprint>::IsPointer() const
  {
    return AsIndexedSelf();
  }

  /**
   * Builds a reflected reference to the `ind`-th `RBlueprint` in the array the
   * pointer slot addresses (stride `sizeof(RBlueprint)`).
   */
  RRef scfa::RPointerType<moho::RBlueprint>::SubscriptIndex(
    void* const obj,
    const int ind
  ) const
  {
    auto* const slot = static_cast<moho::RBlueprint**>(obj);
    RRef out{};
    out = scfa::MakeRRef<moho::RBlueprint>((*slot) + ind);
    return out;
  }

  /**
   * Returns 1 when the pointer slot is non-null, else 0 (a pointer type holds
   * at most one element).
   */
  size_t scfa::RPointerType<moho::RBlueprint>::GetCount(
    void* const obj
  ) const
  {
    auto* const slot = static_cast<moho::RBlueprint* const*>(obj);
    return (*slot != nullptr) ? 1u : 0u;
  }

  /**
   * Upcasts a reflected source reference to `RBlueprint*` and stores it in the
   * destination pointer slot.
   */
  void scfa::RPointerType<moho::RBlueprint>::AssignPointer(
    void* const obj,
    const RRef& from
  ) const
  {
    static scfa::RType* sAssignPointeeType = nullptr;
    AssignPointerSlotWithTypeCache<moho::RBlueprint>(obj, from, sAssignPointeeType);
  }

  void scfa::RPointerType<moho::RBlueprint>::Init()
  {
    v24 = true;
    size_ = sizeof(moho::RBlueprint*);
    newRefFunc_ = &NewRBlueprintPointerSlotRef;
    cpyRefFunc_ = &CopyRBlueprintPointerSlotRef;
    deleteFunc_ = &DeletePointerSlot<moho::RBlueprint>;
    ctorRefFunc_ = &ConstructRBlueprintPointerSlotRef;
    movRefFunc_ = &MoveRBlueprintPointerSlotRef;
  }

  RType* scfa::RPointerType<moho::RBlueprint>::GetPointeeType() const
  {
    return scfa::RTypeOf<moho::RBlueprint>();
  }

  const char* scfa::RPointerType<moho::UnitWeapon>::GetName() const
  {
    static const fa::string sName = fa::string(GetPointeeType()->GetName()) + "*";
    return sName.c_str();
  }

  fa::string scfa::RPointerType<moho::UnitWeapon>::GetLexical(
    const RRef& ref
  ) const
  {
    return BuildPointerLexical<moho::UnitWeapon>(ref.mObj, GetPointeeType());
  }

  const RIndexed* scfa::RPointerType<moho::UnitWeapon>::IsIndexed() const
  {
    return AsIndexedSelf();
  }

  const RIndexed* scfa::RPointerType<moho::UnitWeapon>::IsPointer() const
  {
    return AsIndexedSelf();
  }

  /**
   * Builds a reflected reference to the `ind`-th `UnitWeapon` in the array the
   * pointer slot addresses (stride `sizeof(UnitWeapon)`).
   */
  RRef scfa::RPointerType<moho::UnitWeapon>::SubscriptIndex(
    void* const obj,
    const int ind
  ) const
  {
    auto* const slot = static_cast<moho::UnitWeapon**>(obj);
    RRef out{};
    out = scfa::MakeRRef<moho::UnitWeapon>((*slot) + ind);
    return out;
  }

  /**
   * Returns 1 when the pointer slot is non-null, else 0 (a pointer type holds
   * at most one element).
   */
  size_t scfa::RPointerType<moho::UnitWeapon>::GetCount(
    void* const obj
  ) const
  {
    auto* const slot = static_cast<moho::UnitWeapon* const*>(obj);
    return (*slot != nullptr) ? 1u : 0u;
  }

  /**
   * Upcasts a reflected source reference to `UnitWeapon*` and stores it in the
   * destination pointer slot.
   */
  void scfa::RPointerType<moho::UnitWeapon>::AssignPointer(
    void* const obj,
    const RRef& from
  ) const
  {
    AssignPointerSlotWithTypeCache<moho::UnitWeapon>(obj, from, moho::UnitWeapon::sType);
  }

  void scfa::RPointerType<moho::UnitWeapon>::Init()
  {
    v24 = true;
    size_ = sizeof(moho::UnitWeapon*);
    newRefFunc_ = &NewUnitWeaponPointerSlotRef;
    cpyRefFunc_ = &CopyUnitWeaponPointerSlotRef;
    deleteFunc_ = &DeletePointerSlot<moho::UnitWeapon>;
    ctorRefFunc_ = &ConstructUnitWeaponPointerSlotRef;
    movRefFunc_ = &MoveUnitWeaponPointerSlotRef;
  }

  RType* scfa::RPointerType<moho::UnitWeapon>::GetPointeeType() const
  {
    return scfa::RTypeOf<moho::UnitWeapon>();
  }

  const char* scfa::RPointerType<moho::IAniManipulator>::GetName() const
  {
    static const fa::string sName = fa::string(GetPointeeType()->GetName()) + "*";
    return sName.c_str();
  }

  fa::string scfa::RPointerType<moho::IAniManipulator>::GetLexical(
    const RRef& ref
  ) const
  {
    return BuildPointerLexical<moho::IAniManipulator>(ref.mObj, GetPointeeType());
  }

  const RIndexed* scfa::RPointerType<moho::IAniManipulator>::IsIndexed() const
  {
    return AsIndexedSelf();
  }

  const RIndexed* scfa::RPointerType<moho::IAniManipulator>::IsPointer() const
  {
    return AsIndexedSelf();
  }

  /**
   * Upcasts a reflected source reference to `IAniManipulator*` and stores it in
   * the destination pointer slot.
   */
  void scfa::RPointerType<moho::IAniManipulator>::AssignPointer(
    void* const obj,
    const RRef& from
  ) const
  {
    AssignPointerSlotWithTypeCache<moho::IAniManipulator>(obj, from, moho::IAniManipulator::sType);
  }

  void scfa::RPointerType<moho::IAniManipulator>::Init()
  {
    v24 = true;
    size_ = sizeof(moho::IAniManipulator*);
    newRefFunc_ = &NewPointerSlotRef<moho::IAniManipulator>;
    cpyRefFunc_ = &CopyPointerSlotRef<moho::IAniManipulator>;
    deleteFunc_ = &DeletePointerSlot<moho::IAniManipulator>;
    ctorRefFunc_ = &ConstructPointerSlotRef<moho::IAniManipulator>;
    movRefFunc_ = &MovePointerSlotRef<moho::IAniManipulator>;
  }

  RType* scfa::RPointerType<moho::IAniManipulator>::GetPointeeType() const
  {
    return scfa::RTypeOf<moho::IAniManipulator>();
  }

  scfa::RPointerType<moho::IEffect>::RPointerType()
    : RPointerTypeBase()
  {
    scfa::PreRegisterRType(typeid(moho::IEffect*), this);
  }

  const char* scfa::RPointerType<moho::IEffect>::GetName() const
  {
    static const fa::string sName = fa::string(GetPointeeType()->GetName()) + "*";
    return sName.c_str();
  }

  fa::string scfa::RPointerType<moho::IEffect>::GetLexical(
    const RRef& ref
  ) const
  {
    return BuildPointerLexical<moho::IEffect>(ref.mObj, GetPointeeType());
  }

  const RIndexed* scfa::RPointerType<moho::IEffect>::IsIndexed() const
  {
    return AsIndexedSelf();
  }

  const RIndexed* scfa::RPointerType<moho::IEffect>::IsPointer() const
  {
    return AsIndexedSelf();
  }

  /**
   * Upcasts a reflected source reference to `IEffect*` and stores it in the
   * destination pointer slot.
   */
  void scfa::RPointerType<moho::IEffect>::AssignPointer(
    void* const obj,
    const RRef& from
  ) const
  {
    AssignPointerSlotWithTypeCache<moho::IEffect>(obj, from, moho::IEffect::sType);
  }

  void scfa::RPointerType<moho::IEffect>::Init()
  {
    v24 = true;
    size_ = sizeof(moho::IEffect*);
    newRefFunc_ = &NewPointerSlotRef<moho::IEffect>;
    cpyRefFunc_ = &CopyIEffectPointerSlotRef;
    deleteFunc_ = &DeletePointerSlot<moho::IEffect>;
    ctorRefFunc_ = &ConstructIEffectPointerSlotRef;
    movRefFunc_ = &MoveIEffectPointerSlotRef;
  }

  RType* scfa::RPointerType<moho::IEffect>::GetPointeeType() const
  {
    return moho::IEffect::StaticGetClass();
  }

  const char* scfa::RPointerType<moho::CUnitCommand>::GetName() const
  {
    static const fa::string sName = fa::string(GetPointeeType()->GetName()) + "*";
    return sName.c_str();
  }

  fa::string scfa::RPointerType<moho::CUnitCommand>::GetLexical(
    const RRef& ref
  ) const
  {
    return BuildPointerLexical<moho::CUnitCommand>(ref.mObj, GetPointeeType());
  }

  const RIndexed* scfa::RPointerType<moho::CUnitCommand>::IsIndexed() const
  {
    return AsIndexedSelf();
  }

  const RIndexed* scfa::RPointerType<moho::CUnitCommand>::IsPointer() const
  {
    return AsIndexedSelf();
  }

  /**
   * Upcasts a reflected source reference to `CUnitCommand*` and stores it in
   * the destination pointer slot.
   */
  void scfa::RPointerType<moho::CUnitCommand>::AssignPointer(
    void* const obj,
    const RRef& from
  ) const
  {
    static scfa::RType* sAssignPointeeType = nullptr;
    AssignPointerSlotWithTypeCache<moho::CUnitCommand>(obj, from, sAssignPointeeType);
  }

  void scfa::RPointerType<moho::CUnitCommand>::Init()
  {
    v24 = true;
    size_ = sizeof(moho::CUnitCommand*);
    newRefFunc_ = &NewPointerSlotRef<moho::CUnitCommand>;
    cpyRefFunc_ = &CopyPointerSlotRef<moho::CUnitCommand>;
    deleteFunc_ = &DeletePointerSlot<moho::CUnitCommand>;
    ctorRefFunc_ = &ConstructPointerSlotRef<moho::CUnitCommand>;
    movRefFunc_ = &MovePointerSlotRef<moho::CUnitCommand>;
  }

  RType* scfa::RPointerType<moho::CUnitCommand>::GetPointeeType() const
  {
    return scfa::RTypeOf<moho::CUnitCommand>();
  }

  const char* scfa::RPointerType<moho::Entity>::GetName() const
  {
    static const fa::string sName = fa::string(GetPointeeType()->GetName()) + "*";
    return sName.c_str();
  }

  fa::string scfa::RPointerType<moho::Entity>::GetLexical(
    const RRef& ref
  ) const
  {
    return BuildPointerLexical<moho::Entity>(ref.mObj, GetPointeeType());
  }

  const RIndexed* scfa::RPointerType<moho::Entity>::IsIndexed() const
  {
    return AsIndexedSelf();
  }

  const RIndexed* scfa::RPointerType<moho::Entity>::IsPointer() const
  {
    return AsIndexedSelf();
  }

  /**
   * Upcasts a reflected source reference to `Entity*` and stores it in the
   * destination pointer slot.
   */
  void scfa::RPointerType<moho::Entity>::AssignPointer(
    void* const obj,
    const RRef& from
  ) const
  {
    static scfa::RType* sAssignPointeeType = nullptr;
    AssignPointerSlotWithTypeCache<moho::Entity>(obj, from, sAssignPointeeType);
  }

  void scfa::RPointerType<moho::Entity>::Init()
  {
    v24 = true;
    size_ = sizeof(moho::Entity*);
    newRefFunc_ = &NewPointerSlotRef<moho::Entity>;
    cpyRefFunc_ = &CopyPointerSlotRef<moho::Entity>;
    deleteFunc_ = &DeletePointerSlot<moho::Entity>;
    ctorRefFunc_ = &ConstructPointerSlotRef<moho::Entity>;
    movRefFunc_ = &MovePointerSlotRef<moho::Entity>;
  }

  RType* scfa::RPointerType<moho::Entity>::GetPointeeType() const
  {
    return scfa::RTypeOf<moho::Entity>();
  }

  const char* scfa::RPointerType<moho::CEconomyEvent>::GetName() const
  {
    static const fa::string sName = fa::string(GetPointeeType()->GetName()) + "*";
    return sName.c_str();
  }

  fa::string scfa::RPointerType<moho::CEconomyEvent>::GetLexical(
    const RRef& ref
  ) const
  {
    return BuildPointerLexical<moho::CEconomyEvent>(ref.mObj, GetPointeeType());
  }

  const RIndexed* scfa::RPointerType<moho::CEconomyEvent>::IsIndexed() const
  {
    return AsIndexedSelf();
  }

  const RIndexed* scfa::RPointerType<moho::CEconomyEvent>::IsPointer() const
  {
    return AsIndexedSelf();
  }

  /**
   * Upcasts a reflected source reference to `CEconomyEvent*` and stores it in
   * the destination pointer slot.
   */
  void scfa::RPointerType<moho::CEconomyEvent>::AssignPointer(
    void* const obj,
    const RRef& from
  ) const
  {
    AssignPointerSlotWithTypeCache<moho::CEconomyEvent>(obj, from, moho::CEconomyEvent::sType);
  }

  void scfa::RPointerType<moho::CEconomyEvent>::Init()
  {
    v24 = true;
    size_ = sizeof(moho::CEconomyEvent*);
    newRefFunc_ = &NewPointerSlotRef<moho::CEconomyEvent>;
    cpyRefFunc_ = &CopyCEconomyEventPointerSlotRef;
    deleteFunc_ = &DeletePointerSlot<moho::CEconomyEvent>;
    ctorRefFunc_ = &ConstructCEconomyEventPointerSlotRef;
    movRefFunc_ = &MoveCEconomyEventPointerSlotRef;
  }

  RType* scfa::RPointerType<moho::CEconomyEvent>::GetPointeeType() const
  {
    return scfa::RTypeOf<moho::CEconomyEvent>();
  }

  scfa::RPointerType<moho::CLuaConOutputHandler>::RPointerType()
    : RPointerTypeBase()
  {
    scfa::PreRegisterRType(typeid(moho::CLuaConOutputHandler*), this);
  }

  const char* scfa::RPointerType<moho::CLuaConOutputHandler>::GetName() const
  {
    static const fa::string sName = fa::string(GetPointeeType()->GetName()) + "*";
    return sName.c_str();
  }

  fa::string scfa::RPointerType<moho::CLuaConOutputHandler>::GetLexical(
    const RRef& ref
  ) const
  {
    return BuildPointerLexical<moho::CLuaConOutputHandler>(ref.mObj, GetPointeeType());
  }

  const RIndexed* scfa::RPointerType<moho::CLuaConOutputHandler>::IsIndexed() const
  {
    return AsIndexedSelf();
  }

  const RIndexed* scfa::RPointerType<moho::CLuaConOutputHandler>::IsPointer() const
  {
    return AsIndexedSelf();
  }

  void scfa::RPointerType<moho::CLuaConOutputHandler>::Init()
  {
    BindCLuaConOutputHandlerPointerAll(this);
  }

  RType* scfa::RPointerType<moho::CLuaConOutputHandler>::GetPointeeType() const
  {
    return scfa::RTypeOf<moho::CLuaConOutputHandler>();
  }

  const char* scfa::RPointerType<moho::CScriptObject>::GetName() const
  {
    static const fa::string sName = fa::string(GetPointeeType()->GetName()) + "*";
    return sName.c_str();
  }

  fa::string scfa::RPointerType<moho::CScriptObject>::GetLexical(
    const RRef& ref
  ) const
  {
    return BuildPointerLexical<moho::CScriptObject>(ref.mObj, GetPointeeType());
  }

  const RIndexed* scfa::RPointerType<moho::CScriptObject>::IsIndexed() const
  {
    return AsIndexedSelf();
  }

  const RIndexed* scfa::RPointerType<moho::CScriptObject>::IsPointer() const
  {
    return AsIndexedSelf();
  }

  RRef scfa::RPointerType<moho::CScriptObject>::SubscriptIndex(
    void* const obj,
    const int ind
  ) const
  {
    auto* const slot = static_cast<moho::CScriptObject**>(obj);
    return moho::SCR_MakeScriptObjectRef((*slot) + ind);
  }

  size_t scfa::RPointerType<moho::CScriptObject>::GetCount(
    void* const obj
  ) const
  {
    auto* const slot = static_cast<moho::CScriptObject* const*>(obj);
    return (*slot != nullptr) ? 1u : 0u;
  }

  /**
   * Upcasts a reflected source reference to `CScriptObject*` and stores it in
   * the destination pointer slot.
   */
  void scfa::RPointerType<moho::CScriptObject>::AssignPointer(
    void* const obj,
    const RRef& from
  ) const
  {
    AssignPointerSlotWithTypeCache<moho::CScriptObject>(obj, from, moho::CScriptObject::sType);
  }

  void scfa::RPointerType<moho::CScriptObject>::Init()
  {
    BindCScriptObjectPointerAll(this);
  }

  RType* scfa::RPointerType<moho::CScriptObject>::GetPointeeType() const
  {
    return scfa::RTypeOf<moho::CScriptObject>();
  }

  const char* scfa::RPointerType<moho::CSndParams>::GetName() const
  {
    static const fa::string sName = fa::string(GetPointeeType()->GetName()) + "*";
    return sName.c_str();
  }

  fa::string scfa::RPointerType<moho::CSndParams>::GetLexical(
    const RRef& ref
  ) const
  {
    return BuildPointerLexical<moho::CSndParams>(ref.mObj, GetPointeeType());
  }

  const RIndexed* scfa::RPointerType<moho::CSndParams>::IsIndexed() const
  {
    return AsIndexedSelf();
  }

  const RIndexed* scfa::RPointerType<moho::CSndParams>::IsPointer() const
  {
    return AsIndexedSelf();
  }

  RRef scfa::RPointerType<moho::CSndParams>::SubscriptIndex(
    void* const obj,
    const int ind
  ) const
  {
    auto* const slot = static_cast<moho::CSndParams**>(obj);
    RRef out{};
    out = scfa::MakeRRef<moho::CSndParams>((*slot) + ind);
    return out;
  }

  size_t scfa::RPointerType<moho::CSndParams>::GetCount(
    void* const obj
  ) const
  {
    auto* const slot = static_cast<moho::CSndParams* const*>(obj);
    return (*slot != nullptr) ? 1u : 0u;
  }

  void scfa::RPointerType<moho::CSndParams>::AssignPointer(
    void* const obj,
    const RRef& from
  ) const
  {
    auto* const slot = static_cast<moho::CSndParams**>(obj);
    if (!slot) {
      scfa::HandleAssertFailure("invariant broken: void_pptr", 663, kReflectionHeaderPath);
    }

    RType* pointeeType = moho::CSndParams::sType2;
    if (!pointeeType) {
      pointeeType = scfa::LookupRType(typeid(moho::CSndParams));
      moho::CSndParams::sType2 = pointeeType;
    }

    const RRef upcast = scfa::REF_UpcastPtr(from, pointeeType);
    if (from.mObj && !upcast.mObj) {
      throw BadRefCast("wrong type");
    }

    *slot = static_cast<moho::CSndParams*>(upcast.mObj);
  }

  void scfa::RPointerType<moho::CSndParams>::Init()
  {
    v24 = true;
    size_ = sizeof(moho::CSndParams*);
    newRefFunc_ = &NewCSndParamsPointerSlotRef;
    cpyRefFunc_ = &CopyCSndParamsPointerSlotRef;
    deleteFunc_ = &DeleteCSndParamsPointerSlot;
    ctorRefFunc_ = &ConstructCSndParamsPointerSlotRef;
    movRefFunc_ = &MoveCSndParamsPointerSlotRef;
  }

  RType* scfa::RPointerType<moho::CSndParams>::GetPointeeType() const
  {
    return scfa::RTypeOf<moho::CSndParams>();
  }

  const char* scfa::RPointerType<moho::IFormationInstance>::GetName() const
  {
    static const fa::string sName = fa::string(GetPointeeType()->GetName()) + "*";
    return sName.c_str();
  }

  fa::string scfa::RPointerType<moho::IFormationInstance>::GetLexical(
    const RRef& ref
  ) const
  {
    return BuildPointerLexical<moho::IFormationInstance>(ref.mObj, GetPointeeType());
  }

  const RIndexed* scfa::RPointerType<moho::IFormationInstance>::IsIndexed() const
  {
    return AsIndexedSelf();
  }

  const RIndexed* scfa::RPointerType<moho::IFormationInstance>::IsPointer() const
  {
    return AsIndexedSelf();
  }

  /**
   * Upcasts a reflected source reference to `IFormationInstance*` and stores it
   * in the destination pointer slot.
   */
  void scfa::RPointerType<moho::IFormationInstance>::AssignPointer(
    void* const obj,
    const RRef& from
  ) const
  {
    AssignPointerSlotWithTypeCache<moho::IFormationInstance>(obj, from, moho::IFormationInstance::sType);
  }

  void scfa::RPointerType<moho::IFormationInstance>::Init()
  {
    v24 = true;
    size_ = sizeof(moho::IFormationInstance*);
    newRefFunc_ = &NewPointerSlotRef<moho::IFormationInstance>;
    cpyRefFunc_ = &CopyPointerSlotRef<moho::IFormationInstance>;
    deleteFunc_ = &DeletePointerSlot<moho::IFormationInstance>;
    ctorRefFunc_ = &ConstructPointerSlotRef<moho::IFormationInstance>;
    movRefFunc_ = &MovePointerSlotRef<moho::IFormationInstance>;
  }

  RType* scfa::RPointerType<moho::IFormationInstance>::GetPointeeType() const
  {
    return scfa::RTypeOf<moho::IFormationInstance>();
  }

  const char* scfa::RPointerType<moho::RUnitBlueprint>::GetName() const
  {
    static const fa::string sName = fa::string(GetPointeeType()->GetName()) + "*";
    return sName.c_str();
  }

  fa::string scfa::RPointerType<moho::RUnitBlueprint>::GetLexical(
    const RRef& ref
  ) const
  {
    return BuildPointerLexical<moho::RUnitBlueprint>(ref.mObj, GetPointeeType());
  }

  const RIndexed* scfa::RPointerType<moho::RUnitBlueprint>::IsIndexed() const
  {
    return AsIndexedSelf();
  }

  const RIndexed* scfa::RPointerType<moho::RUnitBlueprint>::IsPointer() const
  {
    return AsIndexedSelf();
  }

  /**
   * Builds a reflected reference to the `ind`-th `RUnitBlueprint` in the array
   * the pointer slot addresses (stride `sizeof(RUnitBlueprint)`).
   */
  RRef scfa::RPointerType<moho::RUnitBlueprint>::SubscriptIndex(
    void* const obj,
    const int ind
  ) const
  {
    auto* const slot = static_cast<moho::RUnitBlueprint**>(obj);
    RRef out{};
    out = scfa::MakeRRef<moho::RUnitBlueprint>((*slot) + ind);
    return out;
  }

  /**
   * Returns 1 when the pointer slot is non-null, else 0 (a pointer type holds
   * at most one element).
   */
  size_t scfa::RPointerType<moho::RUnitBlueprint>::GetCount(
    void* const obj
  ) const
  {
    auto* const slot = static_cast<moho::RUnitBlueprint* const*>(obj);
    return (*slot != nullptr) ? 1u : 0u;
  }

  /**
   * Upcasts a reflected source reference to `RUnitBlueprint*` and stores it in
   * the destination pointer slot.
   */
  void scfa::RPointerType<moho::RUnitBlueprint>::AssignPointer(
    void* const obj,
    const RRef& from
  ) const
  {
    static scfa::RType* sAssignPointeeType = nullptr;
    AssignPointerSlotWithTypeCache<moho::RUnitBlueprint>(obj, from, sAssignPointeeType);
  }
  namespace
  {
    /**
     * Binds copy/move callback lanes for `RUnitBlueprint*` pointer reflection.
     */
    scfa::RPointerTypeBase* BindRUnitBlueprintPointerCopyAndMove(
      scfa::RPointerTypeBase* const typeInfo
    )
    {
      typeInfo->cpyRefFunc_ = &CopyRUnitBlueprintPointerSlotRef;
      typeInfo->movRefFunc_ = &MoveRUnitBlueprintPointerSlotRef;
      return typeInfo;
    }

    /**
     * Applies full pointer-slot callback wiring and lane metadata for
     * `RUnitBlueprint*` reflection.
     */
    scfa::RPointerTypeBase* BindRUnitBlueprintPointerAll(
      scfa::RPointerTypeBase* const typeInfo
    )
    {
      typeInfo->v24 = true;
      typeInfo->size_ = sizeof(moho::RUnitBlueprint*);
      typeInfo->newRefFunc_ = &NewRUnitBlueprintPointerSlotRef;
      typeInfo->ctorRefFunc_ = &ConstructRUnitBlueprintPointerSlotRef;
      (void)BindRUnitBlueprintPointerCopyAndMove(typeInfo);
      typeInfo->deleteFunc_ = &DeletePointerSlot<moho::RUnitBlueprint>;
      return typeInfo;
    }
  } // namespace

  void scfa::RPointerType<moho::RUnitBlueprint>::Init()
  {
    (void)BindRUnitBlueprintPointerAll(this);
  }

  RType* scfa::RPointerType<moho::RUnitBlueprint>::GetPointeeType() const
  {
    return scfa::RTypeOf<moho::RUnitBlueprint>();
  }

  const char* scfa::RPointerType<moho::ReconBlip>::GetName() const
  {
    static const fa::string sName = fa::string(GetPointeeType()->GetName()) + "*";
    return sName.c_str();
  }

  fa::string scfa::RPointerType<moho::ReconBlip>::GetLexical(
    const RRef& ref
  ) const
  {
    return BuildPointerLexical<moho::ReconBlip>(ref.mObj, GetPointeeType());
  }

  const RIndexed* scfa::RPointerType<moho::ReconBlip>::IsIndexed() const
  {
    return AsIndexedSelf();
  }

  const RIndexed* scfa::RPointerType<moho::ReconBlip>::IsPointer() const
  {
    return AsIndexedSelf();
  }

  /**
   * Upcasts a reflected source reference to `ReconBlip*` and stores it in the
   * destination pointer slot.
   */
  void scfa::RPointerType<moho::ReconBlip>::AssignPointer(
    void* const obj,
    const RRef& from
  ) const
  {
    AssignPointerSlotWithTypeCache<moho::ReconBlip>(obj, from, moho::ReconBlip::sType);
  }

  void scfa::RPointerType<moho::ReconBlip>::Init()
  {
    v24 = true;
    size_ = sizeof(moho::ReconBlip*);
    newRefFunc_ = &NewPointerSlotRef<moho::ReconBlip>;
    cpyRefFunc_ = &CopyReconBlipPointerSlotRef;
    deleteFunc_ = &DeletePointerSlot<moho::ReconBlip>;
    ctorRefFunc_ = &ConstructReconBlipPointerSlotRef;
    movRefFunc_ = &MoveReconBlipPointerSlotRef;
  }

  RType* scfa::RPointerType<moho::ReconBlip>::GetPointeeType() const
  {
    return scfa::RTypeOf<moho::ReconBlip>();
  }

  const char* scfa::RPointerType<moho::CArmyStatItem>::GetName() const
  {
    static const fa::string sName = fa::string(GetPointeeType()->GetName()) + "*";
    return sName.c_str();
  }

  fa::string scfa::RPointerType<moho::CArmyStatItem>::GetLexical(
    const RRef& ref
  ) const
  {
    return BuildPointerLexical<moho::CArmyStatItem>(ref.mObj, GetPointeeType());
  }

  const RIndexed* scfa::RPointerType<moho::CArmyStatItem>::IsIndexed() const
  {
    return AsIndexedSelf();
  }

  const RIndexed* scfa::RPointerType<moho::CArmyStatItem>::IsPointer() const
  {
    return AsIndexedSelf();
  }

  /**
   * Upcasts one reflected source reference to `CArmyStatItem*` and stores it in
   * the destination pointer slot.
   */
  void scfa::RPointerType<moho::CArmyStatItem>::AssignPointer(
    void* const obj,
    const RRef& from
  ) const
  {
    AssignPointerSlotWithTypeCache<moho::CArmyStatItem>(obj, from, moho::CArmyStatItem::sType);
  }

  void scfa::RPointerType<moho::CArmyStatItem>::Init()
  {
    v24 = true;
    size_ = sizeof(moho::CArmyStatItem*);
    newRefFunc_ = &NewPointerSlotRef<moho::CArmyStatItem>;
    cpyRefFunc_ = &CopyPointerSlotRef<moho::CArmyStatItem>;
    deleteFunc_ = &DeletePointerSlot<moho::CArmyStatItem>;
    ctorRefFunc_ = &ConstructPointerSlotRef<moho::CArmyStatItem>;
    movRefFunc_ = &MovePointerSlotRef<moho::CArmyStatItem>;
  }

  RType* scfa::RPointerType<moho::CArmyStatItem>::GetPointeeType() const
  {
    return scfa::RTypeOf<moho::CArmyStatItem>();
  }
} // namespace scfa
