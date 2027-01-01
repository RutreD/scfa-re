// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

#include "scfa/core/reflection/Reflection.h"
#include "moho/entity/Motor.h"
#include "moho/lua/CScrLuaObjectFactory.h"
#include "moho/misc/InstanceCounter.h"
#include "moho/script/CScriptObject.h"

namespace LuaPlus
{
  class LuaState;
} // namespace LuaPlus

namespace scfa
{
  struct SerHelperBase;
} // namespace scfa

namespace scfa
{
  class ReadArchive;
  class RRef;
  class SerConstructResult;
} // namespace scfa

namespace moho
{
  class StatItem;

  /**
   * Motor implementation that integrates tree sway/fall state and applies
   * a pending entity transform each update.
   */
  class MotorFallDown final : public Motor, public CScriptObject, public InstanceCounter<MotorFallDown>
  {
  public:
    static scfa::RType* sType;

    MotorFallDown();

    explicit MotorFallDown(LuaPlus::LuaState* state);

    ~MotorFallDown() override;

    [[nodiscard]] scfa::RType* GetClass() const override;

    scfa::RRef GetDerivedObjectRef() override;

    void Update(Entity* entity) override;

  public:
    float mFallDirectionRadians;
    float mFallAngleRadians;
    float mFallDepth; // angular velocity lane
    bool mBreakOnWhack;
#if SCFA_ARCH_64BIT
    /**
     * Added in our engine implementation (sim_FallenTreeSleep): the entity it let sleep, which owns it. Never saved.
     */
    Entity* mSleeper = nullptr;
#endif

    /**
     * Builds a new `MotorFallDown` for an archive load and hands it back unowned; its
     * members are loaded over it afterwards.
     */
    static void MemberConstruct(
      scfa::ReadArchive& archive,
      int version,
      const scfa::RRef& ownerRef,
      scfa::SerConstructResult& result
    );

    /**
     * Loads the `Motor` and `CScriptObject` bases, then the fall direction,
     * angle and depth and the break-on-whack flag.
     */
    void MemberDeserialize(scfa::ReadArchive* archive);

    /**
     * Saves what `MemberDeserialize` loads.
     */
    void MemberSerialize(scfa::WriteArchive* archive) const;
  };

#if SCFA_ARCH_64BIT
  extern bool sim_FallenTreeSleep;

  /**
   * Added in our engine implementation (sim_FallenTreeSleep): whether the entity is a broken tree that lies on the
   * ground, with nothing attached, that every next tick would leave as it is.
   */
  [[nodiscard]] bool TREE_StaysDown(const Entity& entity);
  /**
   * Added in our engine implementation (sim_TaskSleepCheck): how many fallen trees had something to do without a wake.
   */
  [[nodiscard]] std::uint32_t& TREE_MissedWakes() noexcept;
#endif

  template <>
  class CScrLuaMetatableFactory<MotorFallDown> final : public CScrLuaObjectFactory
  {
  public:
    [[nodiscard]]
    static CScrLuaMetatableFactory& Instance();

  protected:
    LuaPlus::LuaObject Create(LuaPlus::LuaState* state) override;

  private:
    static CScrLuaMetatableFactory sInstance;
  };

  class MotorFallDownTypeInfo final : public scfa::RType
  {
  public:
    MotorFallDownTypeInfo();

    ~MotorFallDownTypeInfo() override;

    [[nodiscard]] const char* GetName() const override;

    void Init() override;

  private:
    static void AddBase_CScriptObject(scfa::RType* typeInfo);

    static void AddBase_Motor(scfa::RType* typeInfo);
  };

  void register_MotorFallDownTypeInfo();

  int register_CScrLuaMetatableFactory_MotorFallDown_Index();

  class CScrLuaInitForm;

  /**
   * Unwraps the raw `lua_State` callback context and forwards to
   * `cfunc_MotorFallDownWhackL`.
   */
  int cfunc_MotorFallDownWhack(struct lua_State* luaContext);

  /**
   * Parses `MotorFallDown:Whack(nx, ny, nz, force, dobreak)`; on the first whack captures the XZ-plane fall direction
   * `atan2(nx, nz)` and latches the `dobreak` flag into the motor's active-fall state.
   */
  int cfunc_MotorFallDownWhackL(LuaPlus::LuaState* state);

  /**
   * Publishes the `MotorFallDown:Whack(nx, ny, nz, force, dobreak)` binder
   * into the sim Lua init set.
   */
  CScrLuaInitForm* func_MotorFallDownWhack_LuaFuncDef();
} // namespace moho
