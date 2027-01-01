// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

#include "legacy/containers/List.h"
#include "legacy/containers/String.h"
#include "moho/lua/CScrLuaObjectFactory.h"
#include "moho/misc/WeakPtr.h"
#include "moho/script/CScriptObject.h"
#include "moho/math/Vector3.h"

namespace moho
{
  class Sim;
  class Entity;
  class Shield;

  enum CDamageMethod : std::int32_t
  {
    CDamage_SINGLE_TARGET = 0,
    CDamage_AREA_EFFECT = 1,
    CDamage_RING_EFFECT = 2,
  };

  class CDamage : public CScriptObject, public InstanceCounter<CDamage>
  {
  public:
    static scfa::RType* sType;

    /**
     * Returns cached reflection descriptor for `CDamage`.
     */
    [[nodiscard]] scfa::RType* GetClass() const override;

    /**
     * Packs `{this, GetClass()}` as a reflection reference handle.
     */
    scfa::RRef GetDerivedObjectRef() override;

    /**
     * Copy-constructs one detached damage payload and re-links its weak
     * instigator/target nodes into owner intrusive weak chains.
     */
    CDamage(const CDamage& other);

    /**
     * Constructs one script-backed damage payload for the owning Sim Lua state.
     */
    explicit CDamage(Sim* sim);

    /**
     * Unlinks weak links and releases string storage, then runs base
     * teardown (`InstanceCounter<CDamage>`, `CScriptObject`).
     */
    ~CDamage() override;

  public:
    CDamageMethod mMethod;
    WeakPtr<Entity> mInstigator;
    WeakPtr<Entity> mTarget;
    float mRadius;
    float mMaxRadius;
    moho::math::Vector3f mOrigin;
    float mAmount;
    fa::string mType;
    std::uint8_t mDamageFriendly;
    std::uint8_t mDamageNeutral;
    std::uint8_t mDamageSelf;
    moho::math::Vector3f mVector;
  };

  class CDamageTypeInfo final : public scfa::RType
  {
  public:
    /**
     * Releases reflected base/field vectors for `CDamage` type metadata.
     */
    ~CDamageTypeInfo() override;

    /**
     * Returns reflected type label `"CDamage"`.
     */
    [[nodiscard]] const char* GetName() const override;

    /**
     * Sets reflected `CDamage` size, wires `CScriptObject` base metadata, and
     * publishes `CDamage` field descriptors.
     */
    void Init() override;

  private:
    /**
     * Adds reflected `CScriptObject` base lane at offset zero.
     */
    static void AddBaseScriptObject(scfa::RType* typeInfo);

    /**
     * Publishes `CDamage` reflected field lanes in binary order.
     */
    static void AddFields(scfa::RType* typeInfo);
  };

  /**
   * Constructs/preregisters process-global `CDamageTypeInfo` descriptor.
   */
  [[nodiscard]] scfa::RType* preregister_CDamageTypeInfo();

  /**
   * Runs preregistration for `CDamageTypeInfo`.
   */
  void register_CDamageTypeInfo();

  /**
   * Applies one point-damage payload to a single target unit: optionally draws debug geometry, filters self-damage /
   * projectile-launcher loops, applies armor scaling and per-army handicap.
   */
  void SIM_DoDamagePoint(Sim* sim, const CDamage& damage);

  /**
   * One shield that a damage reaches, and how much of the damage the shield's script takes.
   */
  struct SShieldDamageEntry
  {
    Shield* shield;
    float absorption;
  };

  /**
   * Collects the shields that stand between `damage.mOrigin` and the outside world: for every live shield in
   * `sim->mShields` whose collision volume the damage sphere (mRadius, falling back to mMaxRadius for ring damage).
   */
  void SIM_DoDamage(Sim* sim, fa::list<SShieldDamageEntry>& absorbingShields, const CDamage& damage);

  /**
   * Applies one area-radius damage payload around `damage.mOrigin` to all in-range entities filtered by alliance,
   * friendly-fire, and the `NOSPLASHDAMAGE` category.
   */
  void SIM_DoDamageArea(Sim* sim, const CDamage& damage);

  /**
   * Applies one ring-radius damage payload around `damage.mOrigin` to all in-range entities, scaled by per-entity
   * distance from the outer ring radius.
   */
  void func_DoDamageRing(Sim* sim, const CDamage& damage);

  /**
   * Applies one typed `CDamage` payload through the core Sim damage pipeline: dispatches by `damage.mMethod` to
   * `SIM_DoDamagePoint`, `SIM_DoDamageArea`, or `func_DoDamageRing`.
   */
  void SIM_Damage(Sim* sim, const CDamage& damage);

  /**
   * Applies one area-impact pulse against entities matching the category lane
   * encoded in `damage`.
   */
  void SIM_MetaImpactArea(Sim* sim, const CDamage& damage);

  template <>
  class CScrLuaMetatableFactory<CDamage> final : public CScrLuaObjectFactory
  {
  public:
    static CScrLuaMetatableFactory& Instance();

  protected:
    /**
     * Builds the metatable object used for `CDamage` Lua userdata.
     */
    LuaPlus::LuaObject Create(LuaPlus::LuaState* state) override;

  private:
    CScrLuaMetatableFactory();
    static CScrLuaMetatableFactory sInstance;
  };
} // namespace moho
