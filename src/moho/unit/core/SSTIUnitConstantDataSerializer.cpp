// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/unit/core/SSTIUnitConstantDataSerializer.h"

#include <cstdint>
#include <cstdlib>
#include <new>
#include <typeinfo>
#include <utility>

#include "scfa/core/containers/ArchiveSerialization.h"
#include "scfa/core/reflection/SerializationError.h"
#include "scfa/core/utils/SharedPtrUtils.h"
#include "scfa/core/utils/Global.h"
#include "moho/misc/Stats.h"
#include "moho/unit/core/Unit.h"
#include "scfa/core/reflection/StaticInitPhase.h"
#include "scfa/core/reflection/Reflection.h"

namespace
{
  class SSTIUnitConstantDataTypeInfo final : public scfa::RType
  {
  public:
    [[nodiscard]] const char* GetName() const override
    {
      return "SSTIUnitConstantData";
    }

    /**
     * Sets the native object size and archive version 1, then finishes the descriptor.
     */
    void Init() override
    {
      size_ = sizeof(moho::SSTIUnitConstantData);
      scfa::RType::Init();
      Version(1);
      Finish();
    }
  };

  [[nodiscard]] scfa::RRef NullOwnerRef() noexcept
  {
    return scfa::RRef{};
  }

  [[nodiscard]] scfa::RRef MakeStatsStatItemRef(
    moho::Stats<moho::StatItem>* const value
  )
  {
    return scfa::RRef(value, scfa::RTypeOf<moho::Stats<moho::StatItem>>());
  }

} // namespace

namespace moho
{
  scfa::RType* SSTIUnitConstantData::sType = nullptr;

  /**
   * Constructs/preregisters RTTI metadata for `SSTIUnitConstantData`.
   */
  scfa::RType* preregister_SSTIUnitConstantDataTypeInfo()
  {
    static SSTIUnitConstantDataTypeInfo typeInfo;
    scfa::PreRegisterRType(typeid(SSTIUnitConstantData), &typeInfo);
    SSTIUnitConstantData::sType = &typeInfo;
    return &typeInfo;
  }

  /**
   * Initializes one unit constant-data payload and seeds a default
   * `Stats<StatItem>` shared root.
   */
  SSTIUnitConstantData::SSTIUnitConstantData()
    : mBuildStateTag(0u)
    , mStatsRoot()
    , mFake(0u)
  {
    // `delete` of the exact type, written here so the non-virtual-destructor warning is silenced where the delete is.
    mStatsRoot.reset(new moho::Stats<moho::StatItem>(), [](moho::Stats<moho::StatItem>* const root) {
      SCFA_NONVIRTUAL_DESTROY(delete root);
    });
  }

  /**
   * Added in our engine implementation: holds the given fields and allocates no stats root.
   */
  SSTIUnitConstantData::SSTIUnitConstantData(
    const std::uint8_t buildStateTag,
    std::shared_ptr<Stats<StatItem>> statsRoot,
    const std::uint8_t fake
  )
    : mBuildStateTag(buildStateTag)
    , mStatsRoot(std::move(statsRoot))
    , mFake(fake)
  {}

  /**
   * Loads build-state tag, stats root shared-pointer lane, and fake flag from
   * archive payload.
   */
  void SSTIUnitConstantData::MemberDeserialize(
    scfa::ReadArchive* const archive,
    const int version
  )
  {
    if (version < 1) {
      throw scfa::SerializationError("unrecognized version");
    }

    bool buildStateTag = false;
    archive->ReadBool(&buildStateTag);
    mBuildStateTag = static_cast<std::uint8_t>(buildStateTag ? 1u : 0u);

    const scfa::RRef ownerRef = NullOwnerRef();
    archive->ReadPointerShared(&mStatsRoot, &ownerRef);

    bool fake = false;
    archive->ReadBool(&fake);
    mFake = static_cast<std::uint8_t>(fake ? 1u : 0u);
  }

  /**
   * Saves build-state tag, stats root shared-pointer lane, and fake flag to
   * archive payload.
   */
  void SSTIUnitConstantData::MemberSerialize(
    scfa::WriteArchive* const archive,
    const int version
  ) const
  {
    if (version < 1) {
      throw scfa::SerializationError("unrecognized version");
    }

    archive->WriteBool(mBuildStateTag != 0u);
    scfa::WriteRawPointer(
      archive, MakeStatsStatItemRef(mStatsRoot.get()), scfa::TrackedPointerState::Shared, NullOwnerRef()
    );
    archive->WriteBool(mFake != 0u);
  }

} // namespace moho

// Phase-1 pre-registration: run these descriptor registrations ahead of
// every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
SCFA_PREREGISTER_INIT(
  preregister_SSTIUnitConstantDataTypeInfo_f5d847,
  moho::preregister_SSTIUnitConstantDataTypeInfo
)

namespace moho
{
  struct SSTIUnitConstantDataSerializer : scfa::SerSaveLoadHelper<SSTIUnitConstantData>
  {};
} // namespace moho

namespace
{
  moho::SSTIUnitConstantDataSerializer gSSTIUnitConstantDataSerializer;
} // namespace
