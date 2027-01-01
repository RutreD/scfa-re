// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/sim/CEconStorage.h"

#include <new>
#include <typeinfo>

#include "legacy/math/X87Math.h"
#include "scfa/core/containers/ArchiveSerialization.h"
#include "scfa/core/containers/WriteArchive.h"
#include "scfa/core/reflection/Reflection.h"
#include "scfa/core/utils/Global.h"
#include "moho/sim/CEconomy.h"

namespace
{
} // namespace

namespace moho
{
  scfa::RType* CEconStorage::sType = nullptr;

  /**
   * Binds one economy owner pointer, copies amount lanes, and applies this
   * storage lane into economy max-storage totals.
   */
  CEconStorage::CEconStorage(
    const SEconValue& amount,
    CEconomy* const economy
  )
  {
    mEconomy = economy;
    mAmt = amount;
    Chng(1);
  }

  /**
   * Removes previous amount contribution, copies new amount lanes, then
   * reapplies contribution to economy max-storage totals.
   */
  void CEconStorage::ChangeAmt(
    const SEconValue& amount
  )
  {
    Chng(-1);
    mAmt = amount;
    Chng(1);
  }

  CEconStorage::~CEconStorage()
  {
    if (mEconomy != nullptr) {
      Chng(-1);
    }
  }

  /**
   * Allocates one `CEconStorage`, zero-initializes owner/value lanes, and
   * publishes the object as an unowned construct result.
   */
  void CEconStorage::MemberConstruct(
    scfa::ReadArchive&,
    const int,
    const scfa::RRef&,
    scfa::SerConstructResult& result
  )
  {
    result.SetUnowned(scfa::MakeRRef(new CEconStorage()), 0u);
  }

  /**
   * Applies this storage lane as a signed delta (`direction` is typically
   * `+1` or `-1`) into owning economy max-storage counters.
   */
  void CEconStorage::Chng(
    const std::int32_t direction
  )
  {
    SEconStoragePair& maxStorage = mEconomy->mTotals.mMaxStorage;
    maxStorage.ENERGY += fa::TruncateToInt64(mAmt.energy) * direction;
    maxStorage.MASS += fa::TruncateToInt64(mAmt.mass) * direction;
  }

  /**
   * Deserializes referenced economy owner pointer, then reads one reflected
   * `SEconValue` payload lane.
   */
  void CEconStorage::MemberDeserialize(
    scfa::ReadArchive* const archive
  )
  {
    if (archive == nullptr) {
      return;
    }

    const scfa::RRef nullOwner{};

    (void)archive->ReadPointer(&mEconomy, &nullOwner);

    scfa::RType* const econValueType = scfa::RTypeOf<moho::SEconValue>();
    SCFA_ASSERT(econValueType != nullptr);
    archive->Read(econValueType, &mAmt, nullOwner);
  }

  /**
   * Serializes referenced economy owner as an unowned pointer, then writes
   * one reflected `SEconValue` payload lane.
   */
  void CEconStorage::MemberSerialize(
    scfa::WriteArchive* const archive
  ) const
  {
    if (archive == nullptr) {
      return;
    }

    const scfa::RRef nullOwner{};

    archive->WritePointer(mEconomy, scfa::TrackedPointerState::Unowned, nullOwner);

    scfa::RType* const econValueType = scfa::RTypeOf<moho::SEconValue>();
    SCFA_ASSERT(econValueType != nullptr);
    archive->Write(econValueType, &mAmt, nullOwner);
  }

} // namespace moho

namespace moho
{
  struct CEconStorageConstruct : scfa::SerConstructHelper<CEconStorage>
  {};

  struct CEconStorageSerializer : scfa::SerSaveLoadHelper<CEconStorage>
  {};
} // namespace moho

namespace
{
  moho::CEconStorageConstruct gCEconStorageConstruct;

  moho::CEconStorageSerializer gCEconStorageSerializer;
} // namespace
