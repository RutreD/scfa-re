// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "moho/core/PartSlab.h"
#include "scfa/core/containers/FastVector.h"
#include <cstddef>
#include <cstdint>

#include "moho/math/Vector3.h"
#include "scfa/core/reflection/Reflection.h"
#include "moho/lua/CScrLuaBinderFwd.h"
#include "moho/misc/WeakPtr.h"
#include "moho/script/CScriptEvent.h"
#include "moho/lua/CScrLuaObjectFactory.h"

struct lua_State;

namespace moho
{
  class CAniActor;
  class Entity;
  class Sim;
  class Unit;

  struct SAniManipBinding
  {
    /**
     * Saves this object's members.
     */
    void MemberSerialize(scfa::WriteArchive* archive, int version, const scfa::RRef& ownerRef) const;

    /**
     * Loads this object's members.
     */
    void MemberDeserialize(scfa::ReadArchive* archive, int version, const scfa::RRef& ownerRef);

    std::int32_t mBoneIndex;
    std::int32_t mFlags;

    static scfa::RType* sType;
  };

  // `IAniManipulator::mWatchBones` keeps two bindings inline before spilling to
  // the heap: {begin, end, capacityEnd, originalVec}, the two
  // inline bindings. `offsetof` cannot name the container's members,
  // so the size assert carries the layout.

  class IAniManipulator : public CScriptEvent
  {
  public:
    /**
     * Added in our engine implementation (sim_UnitParts, 64-bit): one made for a unit while its part scope is
     * open sits in the block behind the unit (moho/core/PartSlab.h).
     */
    SCFA_PART_SLAB_ALLOCATED
    /**
     * Builds script-event base state and initializes intrusive ordering links
     * plus inline watched-bone storage sentinels.
     */
    IAniManipulator();

    /**
     * Same as default construction but binds initial owning sim/actor pointers,
     * marks manipulator enabled, and sets precedence.
     */
    IAniManipulator(Sim* sim, CAniActor* ownerActor, int precedence);

    ~IAniManipulator() override;

    /**
     * Returns the cached reflection type for `IAniManipulator`, resolving it from RTTI on first use. Neither has a
     */
    [[nodiscard]] static scfa::RType* StaticGetClass();

    [[nodiscard]]
    scfa::RType* GetClass() const override;

    scfa::RRef GetDerivedObjectRef() override;

    virtual bool ManipulatorUpdate();

    /**
     * Appends one `{boneIndex, 0x8000}` watched-bone binding and returns its
     * insertion index.
     */
    int AddWatchBone(int boneIndex);

    /**
     * Loads `CScriptEvent` base state, the enabled flag, owner actor/sim
     * pointers, precedence, and the watch-bone fastvector.
     */
    void MemberDeserialize(scfa::ReadArchive* archive);

    /**
     * Saves `CScriptEvent` base state, the enabled flag, owner actor/sim
     * pointers, precedence, and the watch-bone fastvector.
     */
    void MemberSerialize(scfa::WriteArchive* archive) const;

  protected:
    void ResetWatchBoneStorage();

  public:
    static scfa::RType* sType;
    static scfa::RType* sPointerType;

    /**
     * Lazily resolves and caches the reflection descriptor for
     * `IAniManipulator*`.
     */
    [[nodiscard]] static scfa::RType* GetPointerType();

    /**
     * Added in our engine implementation (sim_PoseSteadySkip): `mPoseWriteKind` of a manipulator whose bone
     * writes are not known.
     */
    static constexpr std::uint8_t kPoseWriteUnknown = 0xFFu;

    /**
     * Added in our engine implementation (sim_PoseSteadySkip): a setter changed what the next update
     * writes into the pose.
     */
    void ForgetPoseWrites() noexcept
    {
#if SCFA_ARCH_64BIT // sim_PoseSteadySkip
      mPoseWriteKind = kPoseWriteUnknown;
#endif
    }

    /**
     * The view and its accessors are gone (2026-09-22); the addresses stay
     * here, on the fields they read.
     */
    TDatListItem<IAniManipulator, void> mActorOrderLink;
    bool mEnabled;
#if SCFA_ARCH_64BIT
    /**
     * Added in our engine implementation (sim_PoseSteadySkip, 64-bit), in the padding before mOwnerActor: this
     * manipulator's place among the enabled ones in its actor's last full pose update
     * (`CAniActor::mFullPoseUpdates` then, and the index), and what that update wrote into the pose (a type's
     * own code, kPoseWriteUnknown when not known).
     */
    std::uint8_t mPoseRunIndex = 0u;
    std::uint8_t mPoseWriteKind = kPoseWriteUnknown;
    std::uint32_t mPoseRunStamp = 0u;
#endif
    CAniActor* mOwnerActor;
    scfa::fastvector_n<SAniManipBinding, 2> mWatchBones;
    Sim* mOwnerSim;
    std::int32_t mPrecedence;
  };

  class CFootPlantManipulator : public IAniManipulator
  {
  public:
    static scfa::RType* sType;

    /**
     * Builds `IAniManipulator` base lanes then initializes foot-plant weak-link
     * and bone/stance tuning lanes to zero defaults.
     */
    CFootPlantManipulator();

    /**
     * Constructs one foot-plant manipulator owned by `unit`'s sim/actor pair, head-inserts an intrusive goal weak link
     * into the unit's weak chain, stores foot/knee/hip bone indices plus stance tuning fields.
     */
    CFootPlantManipulator(
      Unit* unit,
      int footBoneIndex,
      int kneeBoneIndex,
      int hipBoneIndex,
      bool straightLegs,
      float maxFootFall
    );

    /**
     * Solves the two-segment leg chain so the watched foot bone reaches the terrain (or raised-platform) height under
     * it: samples the height field beneath the foot.
     */
    bool ManipulatorUpdate() override;

    /**
     * Added in our engine implementation (sim_PoseSteadySkip): `mPoseWriteKind`
     * codes of this type.
     */
    static constexpr std::uint8_t kPoseWriteNone = 0u;
    static constexpr std::uint8_t kPoseWriteLegs = 1u;

    /**
     * Added in our engine implementation (sim_PoseSteadySkip): what this tick's update would write into the pose (a
     * code above, or `kPoseWriteUnknown` without a goal unit).
     */
    [[nodiscard]] std::uint8_t EvaluatePoseStep(bool& outSteady) const;

    /**
     * Added in our engine implementation (sim_PoseSteadySkip): the write code alone (`EvaluatePoseStep`
     * without the ground test).
     */
    [[nodiscard]] std::uint8_t PoseWriteKind() const;

    /**
     * Loads `IAniManipulator` base state, goal-unit weak pointer, foot/knee/
     * hip bones, straight-leg flag, and foot-fall tuning floats.
     */
    void MemberDeserialize(scfa::ReadArchive* archive);

    /**
     * Saves `IAniManipulator` base state, goal-unit weak pointer, foot/knee/
     * hip bones, straight-leg flag, and foot-fall tuning floats.
     */
    void MemberSerialize(scfa::WriteArchive* archive) const;

    WeakPtr<Unit> mGoalUnit;
    std::int32_t mHipBoneIndex;
    bool mStraightLegs;
    float mMaxFootFall;
    float mHalfLegSpan;
    std::int32_t mFootBoneIndex;
    std::int32_t mKneeBoneIndex;
#if SCFA_ARCH_64BIT
    /**
     * Added in our engine implementation (sim_PoseSteadySkip), never saved: the foot bone's position the last
     * update solved from (its composite before this manipulator's writes) and the ground height it sampled
     * there (height field plus the raised platform's distance); `mSteadyValid` false until an update with a
     * live goal unit ran.
     */
    moho::math::Vector3f mSteadyFootPos{};
    float mSteadyGround = 0.0f;
    bool mSteadyValid = false;
#endif
  };

  /**
   * This template instantiation fixes both defects; sibling
   * `CBoneEntityManipulatorSerializer` below already used the correct shape.
   */
  struct CFootPlantManipulatorSerializer : scfa::SerSaveLoadHelper<CFootPlantManipulator>
  {};

  class CBoneEntityManipulator : public IAniManipulator
  {
  public:
    static scfa::RType* sType;

    /**
     * Builds `IAniManipulator` base lanes then clears goal/target weak links,
     * resets reference-bone index, and zeroes pivot coordinates.
     */
    CBoneEntityManipulator();

    /**
     * Unlinks both goal/target weak-link lanes from owner chains, clears link
     * state, then forwards to `IAniManipulator` teardown.
     */
    ~CBoneEntityManipulator() override;

    /**
     * Builds one bone-attach manipulator owned by `goalUnit`'s sim/actor pair, head-inserts the goal-unit and
     * target-entity intrusive weak links, materializes the Lua binding object, registers the watched unit bone.
     */
    CBoneEntityManipulator(
      Entity* targetEntity,
      Unit* goalUnit,
      int watchedBoneIndex,
      int referenceBoneIndex,
      bool markSkipInterp
    );

    /**
     * `MoveManipulator` label is a family-wide proximity artifact - every sibling manipulator carries it on the body
     * that occupies this same slot. The constructor additionally calls it non-virtually for the initial solve.
     */
    bool ManipulatorUpdate() override;

    /**
     * Loads `IAniManipulator` base state, goal/target weak-pointer lanes,
     * reference-bone index, and pivot vector.
     */
    void MemberDeserialize(scfa::ReadArchive* archive);

    /**
     * Saves `IAniManipulator` base state, goal/target weak-pointer lanes,
     * reference-bone index, and pivot vector.
     */
    void MemberSerialize(scfa::WriteArchive* archive) const;

    WeakPtr<Unit> mGoalUnit;
    WeakPtr<Entity> mTargetEntity;
    std::int32_t mReferenceBoneIndex;
    moho::math::Vector3f mPivot;

  private:
    /**
     * Seeds `mPivot` with the center of the watched bone's skeleton-space
     * bounding box (per-component midpoint of the SAniSkelBone min/max bounds).
     */
    void InitPivotFromBoneBounds();
  };

  /**
   * This template instance fixes both: no more runtime-view duplicate layout,
   * and the global's own static initializer wires the callbacks
   * unconditionally.
   */
  struct CBoneEntityManipulatorSerializer : scfa::SerSaveLoadHelper<CBoneEntityManipulator>
  {};

  /**
   * Owns reflected metadata for `CFootPlantManipulator`.
   */
  class CFootPlantManipulatorTypeInfo final : public scfa::RType
  {
  public:
    /**
     * Preregisters the `CFootPlantManipulator` RTTI descriptor during startup.
     */
    CFootPlantManipulatorTypeInfo();

    /**
     * Defaulted in source: the compiler-generated `~RType()` reproduces this
     * behavior, matching every other manipulator TypeInfo dtor in this family.
     */
    ~CFootPlantManipulatorTypeInfo() override = default;

    [[nodiscard]] const char* GetName() const override;

    void Init() override;
  };

  /**
   * Constructs the startup-owned `CFootPlantManipulatorTypeInfo` singleton
   * and installs process-exit cleanup.
   */
  void register_CFootPlantManipulatorTypeInfo();

  /**
   * Owns reflected metadata for `CBoneEntityManipulator`.
   */
  class CBoneEntityManipulatorTypeInfo final : public scfa::RType
  {
  public:
    /**
     * Preregisters the `CBoneEntityManipulator` RTTI descriptor during startup.
     */
    CBoneEntityManipulatorTypeInfo();

    /**
     * Defaulted in source: the compiler-generated `~RType()` reproduces this
     * behavior, matching every other manipulator TypeInfo dtor in this family.
     */
    ~CBoneEntityManipulatorTypeInfo() override = default;

    [[nodiscard]] const char* GetName() const override;

    void Init() override;
  };

  /**
   * Constructs the startup-owned `CBoneEntityManipulatorTypeInfo` singleton
   * and installs process-exit cleanup.
   */
  void register_CBoneEntityManipulatorTypeInfo();

  using IAniManipulatorSetPrecedence_LuaFuncDef = ::moho::CScrLuaBinder;
  using IAniManipulatorEnable_LuaFuncDef = ::moho::CScrLuaBinder;
  using IAniManipulatorDisable_LuaFuncDef = ::moho::CScrLuaBinder;
  using IAniManipulatorDestroy_LuaFuncDef = ::moho::CScrLuaBinder;

  /**
   * Publishes the `IAniManipulator:SetPrecedence(integer)` Lua binder.
   */
  CScrLuaInitForm* func_IAniManipulatorSetPrecedence_LuaFuncDef();

  /**
   * Publishes the `IAniManipulator:Enable()` Lua binder.
   */
  CScrLuaInitForm* func_IAniManipulatorEnable_LuaFuncDef();

  /**
   * Publishes the `IAniManipulator:Disable()` Lua binder.
   */
  CScrLuaInitForm* func_IAniManipulatorDisable_LuaFuncDef();

  /**
   * Publishes the `IAniManipulator:Destroy()` Lua binder.
   */
  CScrLuaInitForm* func_IAniManipulatorDestroy_LuaFuncDef();

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_IAniManipulatorSetPrecedenceL`.
   */
  int cfunc_IAniManipulatorSetPrecedence(lua_State* luaContext);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_IAniManipulatorEnableL`.
   */
  int cfunc_IAniManipulatorEnable(lua_State* luaContext);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_IAniManipulatorDisableL`.
   */
  int cfunc_IAniManipulatorDisable(lua_State* luaContext);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_IAniManipulatorDestroyL`.
   */
  int cfunc_IAniManipulatorDestroy(lua_State* luaContext);

  /**
   * Reads `(manipulator, precedence)`, reorders the manipulator in owner-actor
   * precedence order, and returns the manipulator Lua object.
   */
  int cfunc_IAniManipulatorSetPrecedenceL(LuaPlus::LuaState* state);

  /**
   * Reads `(manipulator)`, marks it enabled, and returns no Lua values.
   */
  int cfunc_IAniManipulatorEnableL(LuaPlus::LuaState* state);

  /**
   * Reads `(manipulator)`, marks it disabled, and returns no Lua values.
   */
  int cfunc_IAniManipulatorDisableL(LuaPlus::LuaState* state);

  /**
   * Reads an optional manipulator object and destroys it when present.
   */
  int cfunc_IAniManipulatorDestroyL(LuaPlus::LuaState* state);

  /**
   * This template instantiation fixes both defects; sibling
   * `CBoneEntityManipulatorSerializer` in this same header already used the
   * correct shape.
   */
  struct IAniManipulatorSerializer : scfa::SerSaveLoadHelper<IAniManipulator>
  {};

  class IAniManipulatorTypeInfo : public scfa::RType
  {
  public:
    ~IAniManipulatorTypeInfo() override;

    [[nodiscard]] const char* GetName() const override;

    /**
     * Initializes reflection metadata for `IAniManipulator` (`sizeof = 0x80`) and
     * registers `CScriptEvent` as a base type.
     */
    void Init() override;
  };

#if SCFA_ARCH_64BIT
  static_assert(
    offsetof(IAniManipulator, mOwnerActor) == offsetof(IAniManipulator, mEnabled) + 8u,
    "sim_PoseSteadySkip's fields stay in the padding behind mEnabled"
  );
#endif

  /**
   * Constructs/preregisters startup RTTI storage for IAniManipulator.
   */
  [[nodiscard]] scfa::RType* register_IAniManipulatorTypeInfo_00();

  /**
   * Registers IAniManipulator RTTI startup ownership.
   */
  void register_IAniManipulatorTypeInfo();

  /**
   * Forces this translation unit's global `IAniManipulatorSerializer` instance to link into the reflection bootstrap
   * sequence.
   */
  void register_IAniManipulatorSerializer();
  /**
   * Metatable factory for `CBoneEntityManipulator`. Declared beside the type so every
   * translation unit naming `CScrLuaMetatableFactory<CBoneEntityManipulator>` uses this
   * specialization rather than instantiating the primary template.
   */
  template <>
  class CScrLuaMetatableFactory<CBoneEntityManipulator> final : public CScrLuaObjectFactory
  {
  public:
    static CScrLuaMetatableFactory& Instance();

  protected:
    LuaPlus::LuaObject Create(LuaPlus::LuaState* state) override;

  private:
    CScrLuaMetatableFactory();
    static CScrLuaMetatableFactory sInstance;
  };

  /**
   * Metatable factory for `CFootPlantManipulator`. Declared beside the type so every
   * translation unit naming `CScrLuaMetatableFactory<CFootPlantManipulator>` uses this
   * specialization rather than instantiating the primary template.
   */
  template <>
  class CScrLuaMetatableFactory<CFootPlantManipulator> final : public CScrLuaObjectFactory
  {
  public:
    static CScrLuaMetatableFactory& Instance();

  protected:
    LuaPlus::LuaObject Create(LuaPlus::LuaState* state) override;

  private:
    CScrLuaMetatableFactory();
    static CScrLuaMetatableFactory sInstance;
  };
} // namespace moho
