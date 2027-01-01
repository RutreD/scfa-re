// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

#include "moho/ai/EEconResourceTypeInfo.h"
#include "moho/animation/IAniManipulator.h"
#include "moho/math/Vector3.h"

namespace scfa
{
  class ReadArchive;
  class RType;
  class WriteArchive;
} // namespace scfa

namespace moho
{
  class Unit;
  struct SPoseJobInputs;

  /**
   * Keeps one watched bone offset between two configured extremes in step with
   * how full its army's mass or energy storage is, so a storage structure's
   * silo visibly fills and empties.
   */
  class CStorageManipulator : public IAniManipulator
  {
  public:
    /**
     * Builds detached/default storage-manipulator state for the reflection construction paths
     * (`CStorageManipulatorTypeInfo::NewRef`/`CtrRef`): no bound unit, all three offsets zeroed.
     */
    CStorageManipulator();

    /**
     * Builds a storage manipulator bound to `unit`'s actor and sim, watching `watchedBoneIndex`, interpolating between
     * `maxOffset` (empty) and `minOffset` (full) for `resourceType`.
     */
    CStorageManipulator(
      Unit* unit,
      int watchedBoneIndex,
      const moho::math::Vector3f& minOffset,
      const moho::math::Vector3f& maxOffset,
      EEconResource resourceType
    );

    /**
     * `CStorageManipulator` owns no member that needs teardown -- exactly what
     * a defaulted destructor produces.
     */
    ~CStorageManipulator() override = default;

    /**
     * Eases the current offset one tenth of the way toward the offset the army's stored/max ratio for `mResourceType`
     * calls for, then applies it to the watched bone and signals the task event.
     */
    bool ManipulatorUpdate() override;

    /**
     * Added in our engine implementation (sim_PoseSteadySkip): `mPoseWriteKind`
     * codes of this type.
     */
    static constexpr std::uint8_t kPoseWriteNone = 0u;
    static constexpr std::uint8_t kPoseWriteOffset = 1u;

    /**
     * Added in our engine implementation (sim_PoseSteadySkip): what this tick's update would write into the pose (a
     * code above), and in `outSteady` whether it would leave this manipulator as it is.
     */
    [[nodiscard]] std::uint8_t EvaluatePoseStep(bool& outSteady) const;

  private:
    /**
     * Engine refactor: the blend of `ManipulatorUpdate` without its store.
     */
    [[nodiscard]] moho::math::Vector3f BlendedOffset(const SPoseJobInputs* jobInputs) const;

  public:
    /**
     * Reads the `IAniManipulator` base payload, the owning unit as a tracked pointer, `mMax`/`mMin`/`mCur` as
     * `moho::math::Vector3f` values and `mResourceType` as an `EEconResource`.
     */
    void MemberDeserialize(scfa::ReadArchive* archive);

    /**
     * Writes the same five payloads `MemberDeserialize` reads, the unit as an
     * unowned raw-pointer reference.
     */
    void MemberSerialize(scfa::WriteArchive* archive) const;

    /**
     * Resolves and caches this class's reflected type descriptor.
     */
    [[nodiscard]] static scfa::RType* StaticGetClass();

    /**
     * The same cached lookup as `StaticGetClass`, reached virtually.
     */
    [[nodiscard]] scfa::RType* GetClass() const override;

    /**
     * Cached reflected type descriptor.
     */
    static scfa::RType* sType;

    /**
     * The unit whose army economy drives the offset. Null on an instance
     * built by the reflection construction paths, until deserialization
     * binds one.
     */
    Unit* mUnit;
    /**
     * The offset used when the tracked storage is empty.
     */
    moho::math::Vector3f mMax;
    /**
     * The offset used when the tracked storage is full.
     */
    moho::math::Vector3f mMin;
    /**
     * The offset actually applied this tick, eased toward the target.
     */
    moho::math::Vector3f mCur;
    EEconResource mResourceType;
  };
} // namespace moho
