// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/animation/CAniPoseBoneTypeInfo.h"

#include <cstdlib>
#include <new>
#include <typeinfo>

#include "scfa/core/containers/ArchiveSerialization.h"
#include "scfa/core/containers/String.h"
#include "scfa/core/reflection/StaticInitPhase.h"

namespace
{
  using CAniPoseBoneTypeInfo = moho::CAniPoseBoneTypeInfo;
  using FastVectorCAniPoseBoneType = scfa::RFastVectorType<moho::CAniPoseBone>;

  [[nodiscard]] CAniPoseBoneTypeInfo* AcquireCAniPoseBoneTypeInfo()
  {
    static CAniPoseBoneTypeInfo sInstance;
    return &sInstance;
  }

  [[nodiscard]] FastVectorCAniPoseBoneType* AcquireFastVectorCAniPoseBoneType()
  {
    static FastVectorCAniPoseBoneType sInstance;
    return &sInstance;
  }

  [[nodiscard]] moho::CAniPoseBone MakeDefaultCAniPoseBone()
  {
    moho::CAniPoseBone fill{};
    fill.mCompositeTransform.orient_.w = 1.0f;
    fill.mCompositeTransform.orient_.x = 0.0f;
    fill.mCompositeTransform.orient_.y = 0.0f;
    fill.mCompositeTransform.orient_.z = 0.0f;
    fill.mCompositeTransform.pos_.x = 0.0f;
    fill.mCompositeTransform.pos_.y = 0.0f;
    fill.mCompositeTransform.pos_.z = 0.0f;
    fill.mCompositeDirty = 0u;
    fill.mCompositeIsLocal = 0u;

    fill.mLocalTransform.orient_.w = 1.0f;
    fill.mLocalTransform.orient_.x = 0.0f;
    fill.mLocalTransform.orient_.y = 0.0f;
    fill.mLocalTransform.orient_.z = 0.0f;
    fill.mLocalTransform.pos_.x = 0.0f;
    fill.mLocalTransform.pos_.y = 0.0f;
    fill.mLocalTransform.pos_.z = 0.0f;
    fill.mIdx = 0;
    fill.mPose = nullptr;
    fill.mParent = nullptr;
    fill.mVisible = 0u;
    fill.mSkipNextInterp = 0u;
    return fill;
  }

  /**
   * Deserializes one `fastvector<CAniPoseBone>` count and element payload lanes.
   */
  void LoadFastVectorCAniPoseBone(
    scfa::ReadArchive* const archive,
    void* const objectPtr,
    const int,
    scfa::RRef* const ownerRef
  )
  {
    if (!archive || objectPtr == 0) {
      return;
    }

    unsigned int count = 0;
    archive->ReadCount(&count);

    auto& vec = *static_cast<moho::CAniPoseBoneArray*>(objectPtr);
    const moho::CAniPoseBone fill = MakeDefaultCAniPoseBone();
    vec.resize(static_cast<std::size_t>(count), fill);

    scfa::RType* const elementType = scfa::RTypeOf<moho::CAniPoseBone>();
    if (!elementType) {
      return;
    }

    const scfa::RRef owner = ownerRef ? *ownerRef : scfa::RRef{};
    for (unsigned int i = 0; i < count; ++i) {
      archive->Read(elementType, &vec[i], owner);
    }
  }

  /**
   * Serializes one `fastvector<CAniPoseBone>` count and element payload lanes.
   */
  void SaveFastVectorCAniPoseBone(
    scfa::WriteArchive* const archive,
    void* const objectPtr,
    const int,
    scfa::RRef* const ownerRef
  )
  {
    if (!archive || objectPtr == 0) {
      return;
    }

    auto& vec = *static_cast<scfa::core::FastVectorInline<moho::CAniPoseBone>*>(objectPtr);
    const unsigned int count = static_cast<unsigned int>(vec.size());
    archive->WriteUInt(count);

    scfa::RType* const elementType = scfa::RTypeOf<moho::CAniPoseBone>();
    if (!elementType) {
      return;
    }

    const scfa::RRef owner = ownerRef ? *ownerRef : scfa::RRef{};
    for (unsigned int i = 0; i < count; ++i) {
      archive->Write(elementType, &vec[i], owner);
    }
  }

  struct CAniPoseBoneReflectionBootstrap
  {
    CAniPoseBoneReflectionBootstrap()
    {
      moho::register_CAniPoseBoneTypeInfo();
      moho::register_FastVectorCAniPoseBoneType();
    }
  };

  CAniPoseBoneReflectionBootstrap gCAniPoseBoneReflectionBootstrap;
} // namespace

namespace moho
{
  CAniPoseBoneTypeInfo::~CAniPoseBoneTypeInfo() = default;

  const char* CAniPoseBoneTypeInfo::GetName() const
  {
    return "CAniPoseBone";
  }

  void CAniPoseBoneTypeInfo::Init()
  {
    size_ = sizeof(CAniPoseBone);
    scfa::RType::Init();
    Finish();
  }

  scfa::RType* preregister_CAniPoseBoneTypeInfo()
  {
    CAniPoseBoneTypeInfo* const typeInfo = AcquireCAniPoseBoneTypeInfo();
    scfa::PreRegisterRType(typeid(CAniPoseBone), typeInfo);
    return typeInfo;
  }

  void register_CAniPoseBoneTypeInfo()
  {
    (void)preregister_CAniPoseBoneTypeInfo();
  }

  scfa::RType* preregister_FastVectorCAniPoseBoneType()
  {
    FastVectorCAniPoseBoneType* const typeInfo = AcquireFastVectorCAniPoseBoneType();
    scfa::PreRegisterRType(typeid(scfa::fastvector<CAniPoseBone>), typeInfo);
    return typeInfo;
  }

  void register_FastVectorCAniPoseBoneType()
  {
    (void)preregister_FastVectorCAniPoseBoneType();
  }
} // namespace moho

namespace scfa
{
  RFastVectorType<moho::CAniPoseBone>::~RFastVectorType() = default;

  /**
   * Builds `fastvector<CAniPoseBone>` once and returns it.
   */
  const char* RFastVectorType<moho::CAniPoseBone>::GetName() const
  {
    static const fa::string sName = scfa::STR_Printf("fastvector<%s>", scfa::RTypeOf<moho::CAniPoseBone>()->GetName());
    return sName.c_str();
  }

  fa::string RFastVectorType<moho::CAniPoseBone>::GetLexical(
    const scfa::RRef& ref
  ) const
  {
    const fa::string base = scfa::RType::GetLexical(ref);
    return scfa::STR_Printf("%s, size=%d", base.c_str(), static_cast<int>(GetCount(ref.mObj)));
  }

  const scfa::RIndexed* RFastVectorType<moho::CAniPoseBone>::IsIndexed() const
  {
    return this;
  }

  void RFastVectorType<moho::CAniPoseBone>::Init()
  {
    size_ = sizeof(scfa::core::FastVectorInline<moho::CAniPoseBone>);
    version_ = 1;
    serLoadFunc_ = &LoadFastVectorCAniPoseBone;
    serSaveFunc_ = &SaveFastVectorCAniPoseBone;
  }

  scfa::RRef RFastVectorType<moho::CAniPoseBone>::SubscriptIndex(
    void* const obj,
    const int ind
  ) const
  {
    scfa::RRef out{};
    out.mObj = nullptr;
    out.mType = scfa::RTypeOf<moho::CAniPoseBone>();

    if (!obj || ind < 0) {
      return out;
    }

    auto& vec = *static_cast<scfa::core::FastVectorInline<moho::CAniPoseBone>*>(obj);
    if (vec.Data() == nullptr || static_cast<std::size_t>(ind) >= GetCount(obj)) {
      return out;
    }

    out = scfa::MakeRRef<moho::CAniPoseBone>(&vec[ind]);
    return out;
  }

  size_t RFastVectorType<moho::CAniPoseBone>::GetCount(
    void* const obj
  ) const
  {
    if (!obj) {
      return 0u;
    }

    auto& vec = *static_cast<scfa::core::FastVectorInline<moho::CAniPoseBone>*>(obj);
    if (vec.Data() == nullptr) {
      return 0u;
    }
    return static_cast<size_t>(vec.size());
  }

  void RFastVectorType<moho::CAniPoseBone>::SetCount(
    void* const obj,
    const int count
  ) const
  {
    if (!obj || count < 0) {
      return;
    }

    auto& vec = *static_cast<scfa::core::FastVectorInline<moho::CAniPoseBone>*>(obj);
    const moho::CAniPoseBone fill = MakeDefaultCAniPoseBone();
    vec.resize(static_cast<std::size_t>(count), fill);
  }
} // namespace scfa

// Phase-1 pre-registration: run these descriptor registrations ahead of
// every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
SCFA_PREREGISTER_INIT(
  preregister_CAniPoseBoneTypeInfo_af44d4,
  moho::preregister_CAniPoseBoneTypeInfo
)
SCFA_PREREGISTER_INIT(
  preregister_FastVectorCAniPoseBoneType_af44d4,
  moho::preregister_FastVectorCAniPoseBoneType
)
SCFA_PREREGISTER_INIT(
  register_FastVectorCAniPoseBoneType_af44d4,
  moho::register_FastVectorCAniPoseBoneType
)
