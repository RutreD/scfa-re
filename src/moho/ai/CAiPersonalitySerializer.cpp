// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/ai/CAiPersonalitySerializer.h"

#include <cstdint>
#include <cstdlib>
#include <new>
#include <typeinfo>

#include "moho/ai/CAiPersonality.h"
#include "scfa/core/reflection/StaticInitPhase.h"

using namespace moho;

namespace
{
  using SValuePair = moho::SAiPersonalityRange;

  class SValuePairTypeInfo final : public scfa::RType
  {
  public:
    /**
     * Tears down one `SValuePair` reflection type-info object and releases
     * inherited `scfa::RType` field/base vector storage.
     */
    ~SValuePairTypeInfo() override;

    [[nodiscard]] const char* GetName() const override
    {
      return "SValuePair";
    }

    void Init() override
    {
      size_ = sizeof(SValuePair);
      scfa::RType::Init();
      Finish();
    }
  };

  /**
   * Tears down one `SValuePair` reflection type-info object and releases
   * inherited `scfa::RType` field/base vector storage.
   */
  SValuePairTypeInfo::~SValuePairTypeInfo() = default;

  class SValuePairSerializer final : public scfa::SerHelperBase
  {
  public:
    /**
     * Default-constructs the `scfa::SerHelperBase` base (self-links `this` and splices it into the process-global
     * `sNewHelpers` pending list), then binds the load/save callback fields.
     */
    SValuePairSerializer();

    /**
     * -- unreferenced out-of-line copies of the same body. Unlinks this helper node from the serializer-helper list
     * (the `DListItem` base destructor).
     */
    ~SValuePairSerializer() = default;

    /**
     * Loads both `float` lanes of one `SValuePair`.
     */
    static void Deserialize(scfa::ReadArchive* archive, void* objectPtr, int version, scfa::RRef* ownerRef);

    /**
     * Saves both `float` lanes of one `SValuePair`.
     */
    static void Serialize(scfa::WriteArchive* archive, void* objectPtr, int version, scfa::RRef* ownerRef);

    /**
     * Binds `SValuePair` load/save callbacks into the reflected type descriptor. Dispatched by
     * `scfa::SerHelperBase::InitNewHelpers` when this helper is drained from the pending list (vtable slot 0).
     */
    void Init() override;

  public:
    scfa::RType::load_func_t mDeserialize;
    scfa::RType::save_func_t mSerialize;
  };

  [[nodiscard]] SValuePairTypeInfo* AcquireSValuePairTypeInfo()
  {
    static SValuePairTypeInfo sInstance;
    return &sInstance;
  }

  /**
   * Constructs and preregisters startup RTTI for `SValuePair`.
   */
  [[nodiscard]] scfa::RType* preregister_SValuePairTypeInfo()
  {
    SValuePairTypeInfo* const typeInfo = AcquireSValuePairTypeInfo();
    scfa::PreRegisterRType(typeid(SValuePair), typeInfo);
    return typeInfo;
  }

  /**
   * Registration splices this helper into scfa::SerHelperBase::sNewHelpers;
   * scfa::SerHelperBase::InitNewHelpers() later dispatches Init() on it from
   * within the first ReadArchive/ WriteArchive construction. Its destructor
   * (~SValuePairSerializer) runs at normal static-duration teardown.
   */
  SValuePairSerializer gSValuePairSerializer;

} // namespace

void SValuePairSerializer::Deserialize(
  scfa::ReadArchive* const archive,
  void* const objectPtr,
  const int,
  scfa::RRef* const
)
{
  if (!archive || objectPtr == 0) {
    return;
  }

  auto* const valuePair = static_cast<SValuePair*>(objectPtr);
  archive->ReadFloat(&valuePair->mMinValue);
  archive->ReadFloat(&valuePair->mMaxValue);
}

void SValuePairSerializer::Serialize(
  scfa::WriteArchive* const archive,
  void* const objectPtr,
  const int,
  scfa::RRef* const
)
{
  if (!archive || objectPtr == 0) {
    return;
  }

  const auto* const valuePair = static_cast<const SValuePair*>(objectPtr);
  archive->WriteFloat(valuePair->mMinValue);
  archive->WriteFloat(valuePair->mMaxValue);
}

/**
 * Default-constructs the `scfa::SerHelperBase` base (self-links and splices
 * into `sNewHelpers`) and binds the load/save callback fields.
 */
SValuePairSerializer::SValuePairSerializer()
  : mDeserialize(&SValuePairSerializer::Deserialize)
  , mSerialize(&SValuePairSerializer::Serialize)
{}

void SValuePairSerializer::Init()
{
  scfa::RType* const type = scfa::RTypeOf<SValuePair>();
  SCFA_ASSERT(type != nullptr);
  SCFA_ASSERT(type->serLoadFunc_ == nullptr || type->serLoadFunc_ == mDeserialize);
  SCFA_ASSERT(type->serSaveFunc_ == nullptr || type->serSaveFunc_ == mSerialize);
  type->serLoadFunc_ = mDeserialize;
  type->serSaveFunc_ = mSerialize;
}

/**
 * Preregisters startup RTTI for the legacy AI `SValuePair` lane and installs
 * process-exit cleanup.
 */
void moho::register_SValuePairTypeInfo()
{
  (void)preregister_SValuePairTypeInfo();
}

/**
 * Phase-1 pre-registration: run these descriptor registrations ahead of
 * every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
 */
SCFA_PREREGISTER_INIT(
  register_SValuePairTypeInfo_95b24f,
  moho::register_SValuePairTypeInfo
)

SCFA_PREREGISTER_INIT(
  preregister_SValuePairTypeInfo_95b24f,
  preregister_SValuePairTypeInfo
)
