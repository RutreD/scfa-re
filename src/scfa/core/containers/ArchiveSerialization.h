// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>

#include <memory>

namespace moho
{
  class StatItem;
  template <class T>
  class Stats;
  class Sim;
  class CAniSkel;
  class CAniPose;
  class CIntelGrid;
  class ISimResources;
  class LaunchInfoBase;
  class RScaResource;
  class RScmResource;
  struct STrigger;
  struct SSessionSaveData;
} // namespace moho

namespace scfa
{
  class ReadArchive;
  class WriteArchive;
  class RRef;
  class RType;

  /**
   * Strict weak ordering for reflected references.
   */
  struct RRefCompare
  {
    /**
     * Orders two reflected references lexicographically by reflected type lane
     * and then by object pointer lane.
     */
    [[nodiscard]] bool operator()(const RRef& lhs, const RRef& rhs) const noexcept;
  };

  enum class ArchiveToken : int
  {
    ObjectTerminator = 0,
    NewObjectToken = 1,
    NullPointerToken = 2,
    ExistingPointerToken = 3,
    ObjectStart = 4,

    /**
     * Compatibility aliases used by existing call sites.
     */
    NewObject = NewObjectToken,
    NullPointer = NullPointerToken,
    ExistingPointer = ExistingPointerToken,
  };

  enum class TrackedPointerState : int
  {
    Reserved = 0,
    Unowned = 1,
    Owned = 2,
    Shared = 3,
  };

  /**
   * One entry in the archive's pointer-tracking table
   * (`ReadArchive::mTrackedPtrs`).
   *
   * So `{object, type}` was one embedded `RRef mObj`, and the construct result
   * it copied from releases its own count as it dies. `{object, type}` stays
   * flat because `RRef` is defined in Reflection.h, which includes this header.
   *
   * The trailing three fields start as 0, 0 and 2 (`Owned`), and the full
   * `sp_counted_base::release()` runs on the count as the temporary dies.
   */
  struct TrackedPointerInfo
  {
    void* object = nullptr;
    RType* type = nullptr;
    std::shared_ptr<void> sharedPtr;
    TrackedPointerState state = TrackedPointerState::Reserved;
  };

  /**
   * What a type's construct hook (`RType::serConstructFunc_`) hands back to
   * `ReadArchive` when it builds an object from the stream: the tracked pointer
   * the object becomes, and whether its members are still to be read.
   * `ReadArchive` makes one per pointer on the stack, reserved and with member
   * loading on, asserts the hook left it reserved no longer
   * (`"constructResult.mInfo.mState != RESERVED"`, serialization.cpp line 156),
   * copies `mInfo` into its tracked-pointer table and reads the members only
   * when `mLoadMembers` is still set.
   */
  class SerConstructResult
  {
  public:
    /**
     * Marks load-construct result ownership as `OWNED` and stores the
     * constructed reflected reference.
     */
    void SetOwned(const RRef& ref, unsigned int flags);

    /**
     * Marks load-construct result ownership as `UNOWNED` and stores the
     * constructed reflected reference.
     */
    void SetUnowned(const RRef& ref, unsigned int flags);

    /**
     * Marks load-construct result ownership as `SHARED` and stores one
     * reflected reference directly.
     */
    void SetShared(const RRef& ref, unsigned int flags);

    /**
     * Marks load-construct result ownership as `SHARED`, retains the shared
     * control block, and stores the reflected reference.
     */
    void SetShared(const std::shared_ptr<void>& object, RType* type, unsigned int flags);

    /**
     * `SetShared` for a typed pointer: shares `object` untyped with `T`'s
     * reflected type. Defined in Reflection.h, after `RTypeOf`.
     */
    template <class T>
    void SetShared(const std::shared_ptr<T>& object, unsigned int flags);

    TrackedPointerInfo mInfo{};
    bool mLoadMembers = true;
  };

  /**
   * What a type's save-construct hook (`RType::serSaveConstructArgsFunc_`)
   * reports to `WriteArchive` after writing the arguments its construct hook
   * will need: how the pointer is owned, and whether the members still follow.
   * `WriteRawPointer` starts it reserved with member writing on and asserts the
   * hook set an ownership (`"saveConstructArgsResult.mOwnership != RESERVED"`,
   * serialization.cpp line 319).
   */
  class SerSaveConstructArgsResult
  {
  public:
    /**
     * Marks save-construct ownership as `OWNED` from the reserved state.
     */
    void SetOwned(unsigned int flags);

    /**
     * Marks save-construct ownership as `UNOWNED` from the reserved state.
     */
    void SetUnowned(unsigned int flags);

    /**
     * Marks save-construct ownership as `SHARED` from the reserved state.
     */
    void SetShared(unsigned int flags);

    TrackedPointerState mOwnership = TrackedPointerState::Reserved;
    bool mWriteMembers = true;
  };

  struct TypeHandle
  {
    RType* type = nullptr;
    int version = 0;
  };

  /**
   * Reads pointer token payload and resolves one tracked-pointer table lane.
   */
  TrackedPointerInfo& ReadRawPointer(ReadArchive* archive, const RRef& ownerRef);

  /**
   * Writes tracked-pointer token payload and serializes newly seen pointees.
   */
  void WriteRawPointer(WriteArchive* archive, const RRef& objectRef, TrackedPointerState state, const RRef& ownerRef);

  /**
   * Wraps an ArchiveToken object in reflection reference form.
   */
  RRef RRef_ArchiveToken(ArchiveToken* token);

  /**
   * Wrapper that materializes one temporary `RRef_Sim` and copies its
   * object/type lanes into the destination ref.
   */
  RRef* AssignSimRef(RRef* outRef, moho::Sim* value);

  /**
   * Writes one contiguous `fastvector<UnitWeaponInfo>` payload as element count plus each reflected lane in order.
   */
  void SaveFastVectorUnitWeaponInfo(WriteArchive* archive, void* objectPtr, int version, RRef* ownerRef);

  /**
   * Writes one contiguous `vector<SPerArmyReconInfo>` payload by saving the element count and each reflected lane in
   * order.
   */
  void SaveVectorSPerArmyReconInfo(WriteArchive* archive, void* objectPtr, int version, RRef* ownerRef);

  /**
   * Reads one contiguous `vector<SPerArmyReconInfo>` payload by reading the element count and that many reflected lanes
   * into a fresh temporary vector, which replaces the destination vector's storage.
   */
  void LoadVectorSPerArmyReconInfo(ReadArchive* archive, void* objectPtr, int version, RRef* ownerRef);
} // namespace scfa
