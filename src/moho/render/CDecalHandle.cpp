// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/render/CDecalHandle.h"

#include <Windows.h>

#include <string>
#include <typeinfo>

#include "scfa/core/containers/ReadArchive.h"
#include "scfa/core/containers/WriteArchive.h"
#include "moho/misc/InstanceCounter.h"
#include "moho/misc/StatItem.h"
#include "moho/misc/Stats.h"
#include "moho/sim/SimArchiveMode.h"

namespace moho
{
  namespace
  {
  } // namespace

  scfa::RType* CDecalHandle::sType = nullptr;
  scfa::RType* CDecalHandle::sPointerType = nullptr;
  CScrLuaMetatableFactory<CDecalHandle> CScrLuaMetatableFactory<CDecalHandle>::sInstance{};

  CScrLuaMetatableFactory<CDecalHandle>::CScrLuaMetatableFactory()
    : CScrLuaObjectFactory(CScrLuaObjectFactory::AllocateFactoryObjectIndex())
  {}

  CScrLuaMetatableFactory<CDecalHandle>& CScrLuaMetatableFactory<CDecalHandle>::Instance()
  {
    return sInstance;
  }

  LuaPlus::LuaObject CScrLuaMetatableFactory<CDecalHandle>::Create(
    LuaPlus::LuaState* const state
  )
  {
    return SCR_CreateSimpleMetatable(state);
  }

  scfa::RType* CDecalHandle::StaticGetClass()
  {
    if (!sType) {
      sType = scfa::LookupRType(typeid(CDecalHandle));
    }
    return sType;
  }

  /**
   * Lazily resolves and caches the reflected pointer type for `CDecalHandle*` by driving the startup registrar
   * `preregister_CDecalHandlePointerTypeStartup`.
   */
  scfa::RType* CDecalHandle::GetPointerType()
  {
    (void)StaticGetClass();

    scfa::RType* cached = sPointerType;
    if (!cached) {
      cached = scfa::preregister_CDecalHandlePointerTypeStartup();
      if (!cached) {
        cached = scfa::LookupRType(typeid(CDecalHandle*));
      }
      sPointerType = cached;
    }

    return cached;
  }

  CDecalHandle::CDecalHandle()
    : mListNode()
    , mInfo()
    , mArmyVisibilityFlags(0)
    , mVisibleInFocus(0)
    , mCreatedAtTick(0)
  {}

  CDecalHandle::CDecalHandle(
    LuaPlus::LuaState* const state,
    const std::uint32_t objectId,
    const SDecalInfo& info,
    const std::uint32_t createdAtTick
  )
    : CScriptObject()
    , mListNode()
    , mInfo(info)
    , mArmyVisibilityFlags(0)
    , mVisibleInFocus(0)
    , mCreatedAtTick(createdAtTick)
  {
    LuaPlus::LuaObject arg3{};
    LuaPlus::LuaObject arg2{};
    LuaPlus::LuaObject arg1{};
    LuaPlus::LuaObject scriptFactory{};
    (void)func_CreateCDecalHandleObject(&scriptFactory, state);
    CreateLuaObject(scriptFactory, arg1, arg2, arg3);

    mInfo.mObj = objectId;
  }

  /**
   * Loads CScriptObject base lanes, then decal payload and decal visibility
   * tick fields from one archive stream.
   */
  void CDecalHandle::MemberDeserialize(
    scfa::ReadArchive* const archive
  )
  {
    const scfa::RRef baseOwnerRef{};
    archive->Read(scfa::RTypeOf<CScriptObject>(), static_cast<CScriptObject*>(this), baseOwnerRef);

    const scfa::RRef decalOwnerRef{};
    archive->Read(scfa::RTypeOf<SDecalInfo>(), &mInfo, decalOwnerRef);

    archive->ReadUInt(&mArmyVisibilityFlags);

    int createdAtTick = 0;
    archive->ReadInt(&createdAtTick);
    mCreatedAtTick = static_cast<std::uint32_t>(createdAtTick);

    // Added in our engine implementation: see MemberSerialize. An older save's decals count as walked over.
    mWalked = true;
    if (gSimExactArchive.load(std::memory_order_relaxed) && gSimArchiveHasLaneState.load()) {
      archive->ReadBool(&mWalked);
    }
  }

  /**
   * Saves CScriptObject base lanes, then serializes decal payload and decal
   * visibility/tick fields into one archive stream.
   */
  void CDecalHandle::MemberSerialize(
    scfa::WriteArchive* const archive
  ) const
  {
    const scfa::RRef baseOwnerRef{};
    archive->Write(scfa::RTypeOf<CScriptObject>(), static_cast<const CScriptObject*>(this), baseOwnerRef);

    const scfa::RRef decalOwnerRef{};
    archive->Write(scfa::RTypeOf<SDecalInfo>(), &mInfo, decalOwnerRef);

    archive->WriteUInt(mArmyVisibilityFlags);
    archive->WriteInt(static_cast<int>(mCreatedAtTick));
    // Added in our engine implementation: a decal that no walk has seen counts as new in the loaded game's next one.
    if (gSimExactArchive.load(std::memory_order_relaxed)) {
      archive->WriteBool(mWalked);
    }
  }

  scfa::RType* CDecalHandle::GetClass() const
  {
    return StaticGetClass();
  }

  scfa::RRef CDecalHandle::GetDerivedObjectRef()
  {
    return scfa::MakeSelfRef(this);
  }

  CDecalHandle::~CDecalHandle() = default;

  CDecalHandle* CDecalHandle::FromListNode(
    CDecalHandleListNode* const node
  ) noexcept
  {
    return CDecalHandleList::owner_from_member<CDecalHandle, CDecalHandleListNode, &CDecalHandle::mListNode>(node);
  }

  const CDecalHandle* CDecalHandle::FromListNode(
    const CDecalHandleListNode* const node
  ) noexcept
  {
    return CDecalHandleList::owner_from_member<CDecalHandle, CDecalHandleListNode, &CDecalHandle::mListNode>(node);
  }
} // namespace moho
