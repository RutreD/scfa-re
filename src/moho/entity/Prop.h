// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

#include "Entity.h"
#include "moho/lua/CScrLuaObjectFactory.h"

namespace scfa
{
  class ReadArchive;
  class WriteArchive;
  class RType;
} // namespace scfa

namespace scfa
{
  class ReadArchive;
  class RRef;
  class SerConstructResult;
} // namespace scfa

namespace moho
{
  struct RPropBlueprint;
  class Sim;
  class VTransform;

  struct SPropPriorityInfo
  {
    /**
     * Saves this object's members. Inlined into
     * `scfa::SerSaveLoadHelper<SPropPriorityInfo>::Serialize`.
     */
    void MemberSerialize(scfa::WriteArchive* archive) const;

    /**
     * Loads this object's members. Inlined into
     * `scfa::SerSaveLoadHelper<SPropPriorityInfo>::Deserialize`.
     */
    void MemberDeserialize(scfa::ReadArchive* archive);

    std::int32_t mPriority;
    std::int32_t mBoundedTick;

    static scfa::RType* sType;
  };

  /**
   * Prop concrete entity type (size 0x288) initialized by Prop constructor.
   * This layout currently captures fields touched by constructor/materialize paths.
   *
   * - Parent/attach ownership is inherited from `Entity::mAttachInfo`
   *   (`SEntAttachInfo` + `WeakPtr<Entity>` intrusive owner chain).
   */
  class Prop final : public Entity, public InstanceCounter<Prop>
  {
  public:
    static scfa::RType* sType;

    /**
     * Serialization constructor lane used by Prop construct callback paths.
     */
    explicit Prop(Sim* sim);

    /**
     * Constructs Prop from resolved blueprint/transform and performs initial
     * layer/mesh/reclaim setup.
     */
    Prop(Sim* sim, const RPropBlueprint* blueprint, const VTransform& transform);

    /**
     * Auto-unregisters this Prop from the EntityDB bounded-reclaim priority queue when registered, releases the
     * reclaim-area occupancy footprint on the COGrid when tracked.
     */
    ~Prop() override;

    /**
     * Allocates Prop and dispatches to Prop ctor path.
     */
    static Prop* CreateFromBlueprintResolved(Sim* sim, const RPropBlueprint* blueprint, const VTransform&);

    /**
     * Returns cached reflection descriptor for Prop.
     */
    [[nodiscard]]
    scfa::RType* GetClass() const override;

    /**
     * Packs `{this, GetClass()}` as a reflected object reference.
     */
    scfa::RRef GetDerivedObjectRef() override;

    Prop* IsProp() override;

    void Sync(SSyncData*) override;

    /**
     * Whether its last step left it in place: such a prop leaves the dirty list once it is synced.
     */
    [[nodiscard]] bool IsAtRest() const noexcept;

    float GetUniformScale() const override;

    bool IsMobile() const override;

    float Materialize(float) override;

    void Kill(Entity*, scfa::StrArg, float) override;

    /**
     * Builds a new `Prop` for an archive load and hands it back unowned; its
     * members are loaded over it afterwards.
     */
    static void MemberConstruct(
      scfa::ReadArchive& archive,
      int version,
      const scfa::RRef& ownerRef,
      scfa::SerConstructResult& result
    );

    /**
     * Loads Prop reclaim/priority state after deserializing Entity base lanes.
     */
    void MemberDeserialize(scfa::ReadArchive* archive, int version);

    /**
     * Saves Prop reclaim/priority state after serializing Entity base lanes.
     */
    void MemberSerialize(scfa::WriteArchive* archive, int version) const;

  public:
    float mReclaimMass;
    float mReclaimEnergy;
    bool mTracksReclaimArea; // set when reclaim mass/energy > 0
    bool mReclaimTerminated; // a destroyed prop goes to the sync's mEraseIds when set, mDeleteIds otherwise
    SPropPriorityInfo mPriorityInfo;
    std::int32_t mHandleIndex;
  };

  template <>
  class CScrLuaMetatableFactory<Prop> final : public CScrLuaObjectFactory
  {
  public:
    [[nodiscard]]
    static CScrLuaMetatableFactory& Instance();

  protected:
    LuaPlus::LuaObject Create(LuaPlus::LuaState* state) override;

  private:
    static CScrLuaMetatableFactory sInstance;
  };

  /**
   * Returns cached `Prop` metatable object from Lua object-factory storage.
   */
  LuaPlus::LuaObject* func_GetPropFactory(LuaPlus::LuaObject* object, LuaPlus::LuaState* state);

  /**
   * Assigns startup factory-object index for `CScrLuaMetatableFactory<Prop>::sInstance`.
   */
  int register_CScrLuaMetatableFactory_Prop_Index();

  /**
   * Normalizes the prop blueprint id string, resolves the `RPropBlueprint` from
   * game rules, and creates the prop at the given transform (defined in Sim.cpp).
   */
  Prop* PROP_Create(Sim* sim, const VTransform& transform, const char* blueprintId);
} // namespace moho
