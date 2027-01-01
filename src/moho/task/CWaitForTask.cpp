// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "CWaitForTask.h"

#include <cstddef>
#include <cstdlib>
#include <string>
#include <typeinfo>

#include "scfa/core/utils/Global.h"
#include "moho/misc/InstanceCounter.h"
#include "moho/misc/StatItem.h"
#include "moho/misc/Stats.h"
#include "moho/script/CScriptEvent.h"
#include "scfa/core/reflection/StaticInitPhase.h"
#include "scfa/core/containers/ArchiveSerialization.h"
#include "scfa/core/reflection/Reflection.h"

using namespace moho;

namespace
{

  /**
   * Materializes the startup `CWaitForTaskTypeInfo` object and pre-registers
   * reflected metadata for `typeid(CWaitForTask)`.
   */
  [[nodiscard]] scfa::RType* PreRegisterCWaitForTaskTypeInfo()
  {
    static moho::CWaitForTaskTypeInfo sInstance;
    scfa::PreRegisterRType(typeid(CWaitForTask), &sInstance);
    return &sInstance;
  }

  /**
   * Adds reflected `CTask` base metadata at subobject offset `0x00`.
   */
  void AddCTaskBaseToTypeInfo(
    scfa::RType* const typeInfo
  )
  {
    scfa::AddReflectedBase<CTask>(typeInfo);
  }

} // namespace

CWaitForTask::CWaitForTask()
  : CTask(nullptr, false)
  , mEventLinkRef()
  , mEventObject()
{}

CWaitForTask::CWaitForTask(
  const LuaPlus::LuaObject& payload
)
  : CTask(nullptr, false)
  , mEventLinkRef()
  , mEventObject(payload)
{}

/**
 * Releases active event linkage (if any), then clears this task's weak-link
 * node from owner chains before base task teardown.
 */
CWaitForTask::~CWaitForTask()
{
  if (mEventLinkRef.HasValue()) {
    STaskEventLinkage* const linkage = mEventLinkRef.GetObjectPtr();
    if (linkage != nullptr) {
      delete linkage;
    }
  }

  mEventLinkRef.ResetFromObject(nullptr);
}

int CWaitForTask::Execute()
{
  CScriptEvent* const event = SCR_GetScriptEventFromLuaObject(mEventObject);
  if (event) {
    STaskEventLinkage* const linkage = event->EventWait(mOwnerThread);
    mEventLinkRef.ResetFromObject(linkage);
    if (mEventLinkRef.HasValue()) {
      return 0;
    }
  }

  return -1;
}

void CWaitForTask::MemberDeserialize(
  scfa::ReadArchive* const archive
)
{
  scfa::RType* luaObjectType = LuaPlus::LuaObject::sType;
  if (!luaObjectType) {
    luaObjectType = scfa::LookupRType(typeid(LuaPlus::LuaObject));
    LuaPlus::LuaObject::sType = luaObjectType;
  }

  scfa::RRef ownerRef{};
  moho::ReadCTaskBase(archive, this, ownerRef);
  WeakPtr_STaskEventLinkage::Read(archive, &mEventLinkRef, ownerRef);
  archive->Read(luaObjectType, &mEventObject, ownerRef);
}

void CWaitForTask::MemberSerialize(
  scfa::WriteArchive* const archive
) const
{
  scfa::RType* luaObjectType = LuaPlus::LuaObject::sType;
  if (!luaObjectType) {
    luaObjectType = scfa::LookupRType(typeid(LuaPlus::LuaObject));
    LuaPlus::LuaObject::sType = luaObjectType;
  }

  scfa::RRef ownerRef{};
  moho::WriteCTaskBase(archive, this, ownerRef);
  WeakPtr_STaskEventLinkage::Write(archive, &mEventLinkRef, ownerRef);
  archive->Write(luaObjectType, &mEventObject, ownerRef);
}

/**
 * Pre-registers `CWaitForTask` reflected type descriptor.
 */
void moho::register_CWaitForTaskTypeInfo()
{
  (void)PreRegisterCWaitForTaskTypeInfo();
}

CWaitForTaskTypeInfo::~CWaitForTaskTypeInfo() = default;

const char* CWaitForTaskTypeInfo::GetName() const
{
  return "CWaitForTask";
}

void CWaitForTaskTypeInfo::Init()
{
  size_ = sizeof(CWaitForTask);
  scfa::RType::Init();
  AddCTaskBaseToTypeInfo(this);
  Finish();
}

/**
 * Phase-1 pre-registration: run these descriptor registrations ahead of
 * every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
 */
SCFA_PREREGISTER_INIT(
  register_CWaitForTaskTypeInfo_30426d,
  moho::register_CWaitForTaskTypeInfo
)

SCFA_PREREGISTER_INIT(
  PreRegisterCWaitForTaskTypeInfo_30426d,
  PreRegisterCWaitForTaskTypeInfo
)

namespace moho
{
  void CWaitForTask::MemberConstruct(
    scfa::ReadArchive&,
    const int,
    const scfa::RRef&,
    scfa::SerConstructResult& result
  )
  {
    result.SetUnowned(scfa::MakeRRef(new CWaitForTask()), 0u);
  }

  struct CWaitForTaskConstruct : scfa::SerConstructHelper<CWaitForTask>
  {};
} // namespace moho

namespace
{
  moho::CWaitForTaskConstruct gCWaitForTaskConstruct;
} // namespace

namespace moho
{
  struct CWaitForTaskSerializer : scfa::SerSaveLoadHelper<CWaitForTask>
  {};
} // namespace moho

namespace
{
  moho::CWaitForTaskSerializer gCWaitForTaskSerializer;
} // namespace
