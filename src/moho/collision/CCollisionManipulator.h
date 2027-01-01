// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

#include "lua/LuaObject.h"
#include "moho/animation/IAniManipulator.h"
#include "moho/lua/CScrLuaBinderFwd.h"
#include "moho/lua/CScrLuaObjectFactory.h"

struct lua_State;

namespace moho
{
  class CScrLuaInitForm;
  class Unit;
  class Sim;

  class CCollisionManipulator : public IAniManipulator
  {
  public:
    /**
     * Constructs default collision-manipulator state used by RTTI allocation paths.
     */
    CCollisionManipulator();

    /**
     * Builds IAniManipulator base state for an owning unit, stores owner pointer,
     * and initializes runtime collision flags.
     */
    CCollisionManipulator(Unit* ownerUnit, Sim* sim);

    ~CCollisionManipulator() override;

    [[nodiscard]]
    scfa::RType* GetClass() const override;

    scfa::RRef GetDerivedObjectRef() override;

    /**
     * Evaluates watched pose bones, raising `(boneName, x, y, z)` script
     * callbacks for local-height (anim) / terrain collision state transitions.
     */
    bool ManipulatorUpdate() override;

    /**
     * Added in our engine implementation (sim_PoseSteadySkip): `mPoseWriteKind` code of this type,
     * which writes no bone.
     */
    static constexpr std::uint8_t kPoseWriteNone = 0u;

    /**
     * Added in our engine implementation (sim_PoseSteadySkip): what this tick's update would write into the pose
     * (`kPoseWriteNone`).
     */
    [[nodiscard]] std::uint8_t EvaluatePoseStep(bool& outSteady) const;

    /**
     * Allocates and initializes a collision manipulator for the given unit.
     */
    [[nodiscard]]
    static CCollisionManipulator* CreateCollisionDetector(Unit* ownerUnit);

    /**
     * Toggles terrain-based collision detection mode.
     */
    void SetTerrainCollisionCheckEnabled(bool enabled) noexcept;

    /**
     * Enables per-tick collision callback checks.
     */
    void EnableCollisionCallbacks() noexcept;

    /**
     * Disables per-tick collision checks and clears one-shot anim-collision bits.
     */
    void DisableCollisionCallbacks() noexcept;

    /**
     * Adds one watch-bone binding and returns its index.
     */
    int WatchBone(int boneIndex);

    /**
     * Loads `IAniManipulator` base state (via a freshly-zeroed owner `RRef`, not the caller's), then the owner-unit
     * pointer and the two collision mode booleans.
     */
    void MemberDeserialize(scfa::ReadArchive* archive);

    /**
     * Saves `IAniManipulator` base state (via a freshly-zeroed owner `RRef`, not the caller's), then the owner-unit
     * pointer and the two collision mode booleans.
     */
    void MemberSerialize(scfa::WriteArchive* archive) const;

  public:
    static scfa::RType* sType;

    Unit* mOwnerUnit;
    bool mCollisionCallbacksEnabled;
    bool mTerrainCollisionCheckEnabled;
#if SCFA_ARCH_64BIT
    /**
     * Added in our engine implementation (sim_PoseSteadySkip), never saved: the world position of each watch
     * bone the last update tested (bit i of `mSteadyBoneMask` for watch slot i), with `mSteadyWatchCount` watch
     * slots then. `mSteadyValid` is false when that update returned early, called a script, or had more slots
     * than kept here.
     */
    static constexpr std::uint32_t kSteadyBoneSlots = 8u;
    moho::math::Vector3f mSteadyBonePos[kSteadyBoneSlots]{};
    std::uint32_t mSteadyBoneMask = 0u;
    std::uint32_t mSteadyWatchCount = 0u;
    bool mSteadyValid = false;
#endif
  };

  using CreateCollisionDetector_LuaFuncDef = ::moho::CScrLuaBinder;

  using CCollisionManipulatorEnableTerrainCheck_LuaFuncDef = ::moho::CScrLuaBinder;

  using CCollisionManipulatorEnable_LuaFuncDef = ::moho::CScrLuaBinder;

  using CCollisionManipulatorDisable_LuaFuncDef = ::moho::CScrLuaBinder;

  using CCollisionManipulatorWatchBone_LuaFuncDef = ::moho::CScrLuaBinder;

  template <>
  class CScrLuaMetatableFactory<CCollisionManipulator> final : public CScrLuaObjectFactory
  {
  public:
    static CScrLuaMetatableFactory& Instance();
    explicit CScrLuaMetatableFactory(std::int32_t factoryObjectIndex);

  protected:
    /**
     * Builds the metatable used for `CCollisionManipulator` Lua userdata.
     */
    LuaPlus::LuaObject Create(LuaPlus::LuaState* state) override;
  };

  /**
   * This template instantiation fixes that.
   */
  struct CCollisionManipulatorSerializer : scfa::SerSaveLoadHelper<CCollisionManipulator>
  {};

  class CCollisionManipulatorTypeInfo : public scfa::RType
  {
  public:
    ~CCollisionManipulatorTypeInfo() override;

    [[nodiscard]]
    const char* GetName() const override;

    /**
     * Initializes reflection metadata for `CCollisionManipulator`
     * (`sizeof = 0x88`) and registers `IAniManipulator` as base metadata.
     */
    void Init() override;
  };

  /**
   * Resolves one cached `CCollisionManipulator` metatable object and writes it
   * into the caller-provided LuaObject slot.
   */
  [[nodiscard]] LuaPlus::LuaObject*
  func_CreateCollisionManipulatorObject(LuaPlus::LuaObject* object, LuaPlus::LuaState* state);

  /**
   * Unwraps the Lua callback context and dispatches the collision-detector
   * constructor binder.
   */
  int cfunc_CreateCollisionDetector(lua_State* luaContext);

  /**
   * Publishes the global `CreateCollisionDetector(unit)` Lua binder.
   */
  CScrLuaInitForm* func_CreateCollisionDetector_LuaFuncDef();

  /**
   * Unwraps the Lua callback context and dispatches the terrain-check enable
   * binder.
   */
  int cfunc_CCollisionManipulatorEnableTerrainCheck(lua_State* luaContext);

  /**
   * Publishes the `CCollisionManipulator:EnableTerrainCheck(bool)` Lua binder.
   */
  CScrLuaInitForm* func_CCollisionManipulatorEnableTerrainCheck_LuaFuncDef();

  /**
   * Unwraps the Lua callback context and dispatches the collision enable
   * binder.
   */
  int cfunc_CCollisionManipulatorEnable(lua_State* luaContext);

  /**
   * Publishes the `CCollisionManipulator:Enable()` Lua binder.
   */
  CScrLuaInitForm* func_CCollisionManipulatorEnable_LuaFuncDef();

  /**
   * Unwraps the Lua callback context and dispatches the collision disable
   * binder.
   */
  int cfunc_CCollisionManipulatorDisable(lua_State* luaContext);

  /**
   * Publishes the `CCollisionManipulator:Disable()` Lua binder.
   */
  CScrLuaInitForm* func_CCollisionManipulatorDisable_LuaFuncDef();

  /**
   * Unwraps the Lua callback context and dispatches the watch-bone binder.
   */
  int cfunc_CCollisionManipulatorWatchBone(lua_State* luaContext);

  /**
   * Publishes the `CCollisionManipulator:WatchBone(bone)` Lua binder.
   */
  CScrLuaInitForm* func_CCollisionManipulatorWatchBone_LuaFuncDef();
} // namespace moho

namespace scfa
{
} // namespace scfa
