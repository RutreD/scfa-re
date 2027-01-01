// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/animation/CAniPoseTypeInfo.h"

#include <cstdlib>
#include <new>
#include <typeinfo>

#include "scfa/core/reflection/BadRefCast.h"
#include "moho/animation/CAniPose.h"
#include "scfa/core/reflection/NewObjectRef.h"
#include "scfa/core/reflection/StaticInitPhase.h"

using namespace moho;

namespace
{

  [[nodiscard]] CAniPose* TryUpcastCAniPoseOrThrow(
    const scfa::RRef& sourceRef
  )
  {
    return sourceRef.TryUpcastCAniPose();
  }

  [[nodiscard]] scfa::RRef MakePoseRef(
    CAniPose* const pose
  )
  {
    scfa::RRef out{};
    out = scfa::MakeRRef<moho::CAniPose>(pose);
    return out;
  }

  /**
   * Installs all six `CAniPose` reflection reference lifecycle callbacks on one
   * `RType` lane.
   */
  [[nodiscard]] scfa::RType* InstallPoseTypeInfoAllRefCallbacks(
    scfa::RType* const result
  )
  {
    result->newRefFunc_ = &CAniPoseTypeInfo::NewRef;
    result->ctorRefFunc_ = &CAniPoseTypeInfo::CtrRef;
    result->cpyRefFunc_ = &CAniPoseTypeInfo::CpyRef;
    result->movRefFunc_ = &CAniPoseTypeInfo::MovRef;
    result->deleteFunc_ = &CAniPoseTypeInfo::Delete;
    result->dtrFunc_ = &CAniPoseTypeInfo::Destruct;
    return result;
  }

  void InitializeDefaultPoseStorage(
    CAniPose& pose
  )
  {
    // Both callers hand this raw, unconstructed storage -- `NewRef` straight
    // off `operator new`, `CtrRef` from the reflection layer's own buffer -- so
    // `mSkeleton` holds whatever bytes were already there. Copy-assigning
    // instead would call `shared_count::operator=`, which releases the garbage
    // control block those bytes decode to.
    ::new (static_cast<void*>(&pose.mSkeleton)) std::shared_ptr<const CAniSkel>();
    pose.mScale = 1.0f;

    pose.mLocalTransform.orient_.w = 1.0f;
    pose.mLocalTransform.orient_.x = 0.0f;
    pose.mLocalTransform.orient_.y = 0.0f;
    pose.mLocalTransform.orient_.z = 0.0f;
    pose.mLocalTransform.pos_.x = 0.0f;
    pose.mLocalTransform.pos_.y = 0.0f;
    pose.mLocalTransform.pos_.z = 0.0f;

    pose.mBones.mBegin = &pose.mBones.mInlineStorage;
    pose.mBones.mEnd = &pose.mBones.mInlineStorage;
    pose.mBones.mCapacity = &pose.mBones.mInlineStorage + 1;
    pose.mBones.mOriginal = &pose.mBones.mInlineStorage;

    pose.mMaxOffset = 0.0f;
#if SCFA_ARCH_64BIT // sim_PoseDeltaRest
    // The engine's own fields have no constructor here either: the load writes through mEditWatch (ForgetKnownState
    // -> NoteEdited), so a stale pointer in the raw storage is a crash.
    pose.mKnownState = 0u;
    pose.mVisibilityToken = 0u;
    pose.mEditCount = 0u;
    pose.mEditWatch = nullptr;
    pose.mWrittenBones = CAniPose::kAllBonesWritten;
#endif
  }

  [[nodiscard]] CAniPoseTypeInfo& AcquireCAniPoseTypeInfo()
  {
    static CAniPoseTypeInfo sInstance;
    return sInstance;
  }

  struct CAniPoseTypeInfoStartupBootstrap
  {
    CAniPoseTypeInfoStartupBootstrap()
    {
      moho::register_CAniPoseTypeInfoStartup();
    }
  };

  CAniPoseTypeInfoStartupBootstrap gCAniPoseTypeInfoStartupBootstrap;
} // namespace

/**
 * Preregisters `CAniPose` RTTI for this type-info helper.
 */
CAniPoseTypeInfo::CAniPoseTypeInfo()
  : scfa::RType()
{
  scfa::PreRegisterRType(typeid(CAniPose), this);
}

CAniPoseTypeInfo::~CAniPoseTypeInfo() = default;

const char* CAniPoseTypeInfo::GetName() const
{
  return "CAniPose";
}

/**
 * Sets size = 0x90, installs ref-management function pointers, then finalizes.
 */
void CAniPoseTypeInfo::Init()
{
  size_ = sizeof(CAniPose);
  scfa::RType::Init();
  (void)InstallPoseTypeInfoAllRefCallbacks(this);
  Finish();
}

/**
 * Allocates one default-initialized `CAniPose` and returns its typed
 * reflection reference.
 */
scfa::RRef CAniPoseTypeInfo::NewRef()
{
  auto* const pose = static_cast<CAniPose*>(::operator new(sizeof(CAniPose)));
  InitializeDefaultPoseStorage(*pose);

  return MakePoseRef(pose);
}

/**
 * Allocates one destination `CAniPose`, copy-constructs it from the source
 * reference, and returns the typed reflection reference.
 */
scfa::RRef CAniPoseTypeInfo::CpyRef(
  scfa::RRef* const sourceRef
)
{
  return scfa::CopyObjectRef(*TryUpcastCAniPoseOrThrow(*sourceRef));
}

/**
 * Destroys and frees one heap-owned `CAniPose`.
 */
void CAniPoseTypeInfo::Delete(
  void* const objectStorage
)
{
  delete static_cast<CAniPose*>(objectStorage);
}

/**
 * Placement-initializes one `CAniPose` in caller-provided storage and returns
 * its typed reflection reference.
 */
scfa::RRef CAniPoseTypeInfo::CtrRef(
  void* const objectStorage
)
{
  auto* const pose = static_cast<CAniPose*>(objectStorage);
  if (pose) {
    InitializeDefaultPoseStorage(*pose);
  }

  return MakePoseRef(pose);
}

/**
 * Placement-copy-constructs one `CAniPose` in caller-provided storage from the
 * source reflection reference.
 */
scfa::RRef CAniPoseTypeInfo::MovRef(
  void* const objectStorage,
  scfa::RRef* const sourceRef
)
{
  auto* const pose = static_cast<CAniPose*>(objectStorage);
  if (pose) {
    const CAniPose* const source = TryUpcastCAniPoseOrThrow(*sourceRef);
    new (pose) CAniPose(*source);
  }

  return MakePoseRef(pose);
}

/**
 * Runs the `CAniPose` destructor in place without freeing storage.
 */
void CAniPoseTypeInfo::Destruct(
  void* const objectStorage
)
{
  if (!objectStorage) {
    return;
  }

  static_cast<CAniPose*>(objectStorage)->~CAniPose();
}

void moho::register_CAniPoseTypeInfoStartup()
{
  (void)AcquireCAniPoseTypeInfo();
}

/**
 * Phase-1 pre-registration: run these descriptor registrations ahead of
 * every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
 */
SCFA_PREREGISTER_INIT(
  register_CAniPoseTypeInfoStartup_e9036b,
  moho::register_CAniPoseTypeInfoStartup
)
