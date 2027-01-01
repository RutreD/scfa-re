// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

#include "moho/animation/IAniManipulator.h"
#include "moho/lua/CScrLuaBinderFwd.h"
#include "moho/lua/CScrLuaObjectFactory.h"
#include "moho/math/Quaternion.h"

namespace LuaPlus
{
  class LuaState;
} // namespace LuaPlus

namespace moho
{
  class CScrLuaInitForm;
  class CAniActor;
  class Sim;
  class CSlaveManipulator : public IAniManipulator
  {
  public:
    /**
     * Builds detached/default slave-manipulator state for reflection
     * construction paths.
     */
    CSlaveManipulator();

    /**
     * Initializes a slave manipulator bound to one owner actor, one watched
     * bone, and one source bone index.
     */
    CSlaveManipulator(Sim* sim, CAniActor* ownerActor, int watchedBoneIndex, int sourceBoneIndex);

    /**
     * `CSlaveManipulator` adds no data members needing separate teardown, so the vtable-slot-2 scalar deleting
     * destructor just tail-calls `IAniManipulator::~IAniManipulator` then conditionally frees the object.
     */
    ~CSlaveManipulator() override = default;

    /**
     * Updates destination-bone orientation from the configured source bone and
     * marks the task-event signaled state.
     */
    bool ManipulatorUpdate() override;

    /**
     * Added in our engine implementation (sim_PoseSteadySkip): `mPoseWriteKind`
     * codes of this type.
     */
    static constexpr std::uint8_t kPoseWriteNone = 0u;
    static constexpr std::uint8_t kPoseWriteTurn = 1u;

    /**
     * Added in our engine implementation (sim_PoseSteadySkip): what this tick's update would write into the pose (a
     * code above), and in `outSteady` whether it would leave this manipulator as it is.
     */
    [[nodiscard]] std::uint8_t EvaluatePoseStep(bool& outSteady) const;

  private:
    /**
     * The rotation and signal one update step leaves; `mValid` false where the update returns before any write.
     */
    struct SSlaveStep
    {
      moho::math::Quaternionf mRotation;
      bool mSignal;
      bool mValid;
    };

    /**
     * Engine refactor: the step of `ManipulatorUpdate` without its stores, the
     * source bone read from `sourcePose`.
     */
    [[nodiscard]] SSlaveStep NextSlaveStep(CAniPose* sourcePose) const;

  public:
    /**
     * Loads `IAniManipulator` base state, then this type's source-bone index,
     * current rotation quaternion, and max-rate fields.
     */
    void MemberDeserialize(scfa::ReadArchive* archive);

    /**
     * Saves `IAniManipulator` base state, then this type's source-bone index,
     * current rotation quaternion, and max-rate fields.
     */
    void MemberSerialize(scfa::WriteArchive* archive) const;

    static scfa::RType* sType;

    std::int32_t mSourceBoneIndex = -1;
    moho::math::Quaternionf mCurrentRotation{};
    float mMaxRate = -1.0f;
  };

  /**
   * This template instantiation fixes both defects.
   */
  struct CSlaveManipulatorSerializer : scfa::SerSaveLoadHelper<CSlaveManipulator>
  {};

  class CSlaveManipulatorTypeInfo : public scfa::RType
  {
  public:
    /**
     * Returns the literal type name "CSlaveManipulator" for reflection.
     */
    [[nodiscard]] const char* GetName() const override;

    /**
     * Sets reflected size/callback lanes for `CSlaveManipulator`, registers
     * `IAniManipulator` base metadata, then finalizes type initialization.
     */
    void Init() override;

    /**
     * Allocates one `CSlaveManipulator`, runs detached default construction,
     * and returns its typed reflection reference.
     */
    static scfa::RRef NewRef();

    /**
     * Constructs one detached `CSlaveManipulator` in caller-owned storage and
     * returns its typed reflection reference.
     */
    static scfa::RRef CtrRef(void* objectStorage);

    /**
     * Deletes one heap-owned `CSlaveManipulator`.
     */
    static void Delete(void* objectStorage);

    /**
     * Runs non-deleting in-place destructor logic for `CSlaveManipulator`.
     */
    static void Destruct(void* objectStorage);

    /**
     * Registers `IAniManipulator` as reflected base at offset `0`.
     */
    static void AddBase_IAniManipulator(scfa::RType* typeInfo);

    /**
     * Installs all reflection lifecycle callbacks on one type-info instance.
     */
    static CSlaveManipulatorTypeInfo* ConfigureLifecycleCallbacks(CSlaveManipulatorTypeInfo* typeInfo);

    /**
     * Installs allocation and placement-construction callback lanes.
     */
    static CSlaveManipulatorTypeInfo* ConfigureCtorCallbacks(CSlaveManipulatorTypeInfo* typeInfo);

    /**
     * Installs deletion and in-place destruction callback lanes.
     */
    static CSlaveManipulatorTypeInfo* ConfigureDtorCallbacks(CSlaveManipulatorTypeInfo* typeInfo);
  };

  using CSlaveManipulatorSetMaxRate_LuaFuncDef = ::moho::CScrLuaBinder;

  template <>
  class CScrLuaMetatableFactory<CSlaveManipulator> final : public CScrLuaObjectFactory
  {
  public:
    static CScrLuaMetatableFactory& Instance();

  protected:
    /**
     * Builds the metatable object used for `CSlaveManipulator` Lua userdata.
     */
    LuaPlus::LuaObject Create(LuaPlus::LuaState* state) override;

  private:
    CScrLuaMetatableFactory();
    static CScrLuaMetatableFactory sInstance;
  };

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CSlaveManipulatorSetMaxRateL`.
   */
  int cfunc_CSlaveManipulatorSetMaxRate(lua_State* luaContext);

  /**
   * Publishes the `CSlaveManipulator:SetMaxRate(self, degrees_per_second)` Lua
   * binder.
   */
  CScrLuaInitForm* func_CSlaveManipulatorSetMaxRate_LuaFuncDef();

  /**
   * Unwraps raw Lua callback context and forwards to `cfunc_CreateSlaverL`.
   */
  int cfunc_CreateSlaver(lua_State* luaContext);

  /**
   * Builds one `CSlaveManipulator` from `(unit, dest_bone, src_bone)`.
   */
  int cfunc_CreateSlaverL(LuaPlus::LuaState* state);

  /**
   * Publishes the global `CreateSlaver(unit, dest_bone, src_bone)` Lua binder.
   */
  CScrLuaInitForm* func_CreateSlaver_LuaFuncDef();

  /**
   * Resolves one `CSlaveManipulator`, converts degrees/second to radians, and
   * updates the manipulator max-rate lane.
   */
  int cfunc_CSlaveManipulatorSetMaxRateL(LuaPlus::LuaState* state);
} // namespace moho

namespace scfa
{
  /**
   * Builds one typed reflection reference for `moho::CSlaveManipulator*`,
   * preserving dynamic-derived ownership and base-offset adjustment.
   */
  scfa::RRef* RRef_CSlaveManipulator(scfa::RRef* outRef, moho::CSlaveManipulator* value);
} // namespace scfa
