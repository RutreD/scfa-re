// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/unit/tasks/CUnitCarrierLandTypeInfo.h"

#include <cstddef>
#include <cstdint>
#include <typeinfo>

#include "scfa/core/containers/ReadArchive.h"
#include "scfa/core/containers/WriteArchive.h"
#include "moho/ai/IAiTransport.h"
#include "moho/entity/Entity.h"
#include "moho/task/CCommandTask.h"
#include "moho/unit/CUnitMotion.h"
#include "moho/unit/core/Unit.h"
#include "moho/unit/tasks/CUnitCarrierLand.h"
#include "moho/math/Vector3.h"

#include <limits>

#include "scfa/core/reflection/Reflection.h"
#include "scfa/core/reflection/StaticInitPhase.h"
#include "moho/sim/SimSharedField.h"
#include "scfa/core/reflection/NewObjectRef.h"

namespace
{
  using TypeInfo = moho::CUnitCarrierLandTypeInfo;

  [[nodiscard]] TypeInfo& AcquireTypeInfo()
  {
    static TypeInfo sInstance;
    return sInstance;
  }

  [[nodiscard]] scfa::RRef MakeCUnitCarrierLandRef(
    moho::CUnitCarrierLand* const object
  )
  {
    scfa::RRef ref{};
    ref = scfa::MakeRRef<moho::CUnitCarrierLand>(object);
    return ref;
  }
} // namespace

namespace moho
{
  CUnitCarrierLandTypeInfo::CUnitCarrierLandTypeInfo()
    : scfa::RType()
  {
    scfa::PreRegisterRType(typeid(CUnitCarrierLand), this);
  }

  CUnitCarrierLandTypeInfo::~CUnitCarrierLandTypeInfo() = default;

  const char* CUnitCarrierLandTypeInfo::GetName() const
  {
    return "CUnitCarrierLand";
  }

  void CUnitCarrierLandTypeInfo::Init()
  {
    size_ = sizeof(CUnitCarrierLand);
    (void)scfa::BindRTypeLifecycleCallbacks(
      this,
      &CUnitCarrierLandTypeInfo::NewRef,
      &CUnitCarrierLandTypeInfo::CtrRef,
      &CUnitCarrierLandTypeInfo::Delete,
      &CUnitCarrierLandTypeInfo::Destruct
    );
    scfa::RType::Init();
    AddBase_CCommandTask(this);
    Finish();
  }

  void __stdcall CUnitCarrierLandTypeInfo::AddBase_CCommandTask(
    scfa::RType* const typeInfo
  )
  {
    scfa::AddReflectedBase<moho::CCommandTask>(typeInfo);
  }

  scfa::RRef CUnitCarrierLandTypeInfo::NewRef()
  {
    return scfa::NewObjectRef<moho::CUnitCarrierLand>();
  }

  /**
   * Placement-constructs one carrier-land task runtime lane in caller storage
   * and returns typed reflection reference.
   */
  scfa::RRef CUnitCarrierLandTypeInfo::CtrRef(
    void* const objectStorage
  )
  {
    auto* const object = scfa::ConstructInStorage<moho::CUnitCarrierLand>(objectStorage);
    return MakeCUnitCarrierLandRef(object);
  }

  void CUnitCarrierLandTypeInfo::Delete(
    void* const objectStorage
  )
  {
    delete static_cast<moho::CUnitCarrierLand*>(objectStorage);
  }

  void CUnitCarrierLandTypeInfo::Destruct(
    void* const objectStorage
  )
  {
    auto* const object = static_cast<moho::CUnitCarrierLand*>(objectStorage);
    if (!object) {
      return;
    }

    object->~CUnitCarrierLand();
  }

  /**
   * Deserializes base command-task state, target transport weak pointer, and
   * carrier-landing reservation payload lanes.
   */
  void CUnitCarrierLand::MemberDeserialize(
    scfa::ReadArchive* const archive
  )
  {
    if (!archive) {
      return;
    }

    const scfa::RRef ownerRef{};
    archive->Read(scfa::RTypeOf<moho::CCommandTask>(), static_cast<CCommandTask*>(this), ownerRef);
    archive->Read(scfa::RTypeOf<moho::WeakPtr<moho::Unit>>(), &mTargetCarrier, ownerRef);
    archive->ReadBool(&mHasLoadedIntoCarrier);
    archive->ReadInt(&mReservationResult);
    archive->ReadFloat(&mCarrierHeight);
    archive->Read(scfa::RTypeOf<moho::math::Vector3f>(), &mCarrierAttachPos, ownerRef);
    archive->Read(scfa::RTypeOf<moho::math::Vector3f>(), &mCarrierAttachDir, ownerRef);
    archive->Read(scfa::RTypeOf<moho::math::Vector3f>(), &mCarrierApproachPos, ownerRef);
  }

  /**
   * Serializes base command-task state, target transport weak pointer, and
   * carrier-landing reservation payload lanes.
   */
  void CUnitCarrierLand::MemberSerialize(
    scfa::WriteArchive* const archive
  ) const
  {
    if (!archive) {
      return;
    }

    const scfa::RRef ownerRef{};
    archive->Write(scfa::RTypeOf<moho::CCommandTask>(), static_cast<const CCommandTask*>(this), ownerRef);
    archive->Write(scfa::RTypeOf<moho::WeakPtr<moho::Unit>>(), &mTargetCarrier, ownerRef);
    archive->WriteBool(mHasLoadedIntoCarrier);
    archive->WriteInt(mReservationResult);
    archive->WriteFloat(mCarrierHeight);
    archive->Write(scfa::RTypeOf<moho::math::Vector3f>(), &mCarrierAttachPos, ownerRef);
    archive->Write(scfa::RTypeOf<moho::math::Vector3f>(), &mCarrierAttachDir, ownerRef);
    archive->Write(scfa::RTypeOf<moho::math::Vector3f>(), &mCarrierApproachPos, ownerRef);
  }

  /**
   * Aborts an in-progress carrier landing: clears the unit's carrier motion event and the carrier-landing state bit,
   * releases the focus-entity weak link, and — unless the unit already loaded.
   */
  CUnitCarrierLand::~CUnitCarrierLand()
  {
    Unit* const unit = mUnit;

    if (CUnitMotion* const motion = unit->UnitMotion) {
      motion->mCarrierEvent = static_cast<EUnitMotionCarrierEvent>(0);
    }
    SIM_SharedWrite(unit->mUnitVarDat.mUnitStates, unit->mUnitVarDat.mUnitStates & ~static_cast<std::uint64_t>(0x100u));

    // Release the focus-entity weak link this carrier-land task established.
    unit->FocusEntityRef.UnlinkFromOwnerChain();
    unit->NeedSyncGameData = true;

    if (!mHasLoadedIntoCarrier) {
      if (CUnitMotion* const motion = unit->UnitMotion) {
        motion->mHeight = scfa::pInf;
        motion->mLayer = LAYER_Air;
      }
      if (Unit* const targetCarrier = mTargetCarrier.GetObjectPtr()) {
        if (!targetCarrier->IsDead() && targetCarrier->AiTransport != nullptr) {
          targetCarrier->AiTransport->TransportClearReservation(unit);
        }
      }
    }

    *mDispatchResult = static_cast<EAiResult>(2 - static_cast<int>(mHasLoadedIntoCarrier));

    mTargetCarrier.UnlinkFromOwnerChain();
  }

  void register_CUnitCarrierLandTypeInfo()
  {
    (void)AcquireTypeInfo();
  }
} // namespace moho

namespace
{

} // namespace

// Phase-1 pre-registration: run these descriptor registrations ahead of
// every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
SCFA_PREREGISTER_INIT(
  register_CUnitCarrierLandTypeInfo_f5d39f,
  moho::register_CUnitCarrierLandTypeInfo
)

namespace moho
{
  struct CUnitCarrierLandSerializer : scfa::SerSaveLoadHelper<CUnitCarrierLand>
  {};
} // namespace moho

namespace
{
  moho::CUnitCarrierLandSerializer gCUnitCarrierLandSerializer;
} // namespace
