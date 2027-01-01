// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

#include "scfa/core/reflection/Reflection.h"
#include "legacy/containers/String.h"
#include "moho/misc/InstanceCounter.h"

namespace scfa
{
  class RField;
  class RType;
} // namespace scfa

namespace LuaPlus
{
  class LuaObject;
  class LuaState;
} // namespace LuaPlus

namespace moho
{
  class RRuleGameRules;
  struct RResId;

  /**
   * Reflection type init for the common blueprint base (`sizeof = 0x60`).
   */
  struct RBlueprint : public scfa::RObject, public InstanceCounter<RBlueprint>
  {
    static scfa::RType* sPointerType;

    /**
     * Is scfa::RObject's vptr.
     */
    fa::string mBlueprintId;
    std::int32_t mBlueprintOrdinal;
    RRuleGameRules* mOwner;
    fa::string mDescription;
    fa::string mSource;

    /**
     * Initializes a base `RBlueprint` from a (rules, resource id) pair (its `InstanceCounter` base counts it): captures
     * the owning `RRuleGameRules` pointer, copies the resource id string into `mBlueprintId`.
     */
    RBlueprint(RRuleGameRules* owner, const RResId& resId);

    /**
     * Performs the base-blueprint construction every blueprint receives: copies the resource id into the id string and
     * claims the next blueprint ordinal from the owning rules.
     */
    static void
    InitIdentity(RRuleGameRules* owner, const RResId& resId, fa::string& outBlueprintId, std::int32_t& outOrdinal);

    /**
     * Releases base blueprint string lanes; the `InstanceCounter<RBlueprint>`
     * base then takes the count back.
     */
    ~RBlueprint() override;

    /**
     * Base blueprint post-load hook; default implementation is empty. Virtual, which is where a first derived virtual
     * lands above scfa::RObject's three.
     */
    virtual void OnInitBlueprint();

    /**
     * Lazily resolves and caches the reflection descriptor for `RBlueprint*`.
     */
    [[nodiscard]] static scfa::RType* GetPointerType();

    /**
     * Returns `__blueprints[BlueprintOrdinal]` from the active Lua globals.
     */
    [[nodiscard]] LuaPlus::LuaObject GetLuaBlueprint(LuaPlus::LuaState* state) const;
  };

  /**
   * Materializes the runtime reflection descriptor for `RBlueprint`.
   */
  class RBlueprintTypeInfo final : public scfa::RType
  {
  public:
    /**
     * Preregisters the `RBlueprint` RTTI instance at startup.
     */
    RBlueprintTypeInfo();

    /**
     * Releases the startup-owned reflection descriptor and restores the base
     * `scfa::RObject` vtable.
     */
    ~RBlueprintTypeInfo() override;

    /**
     * Returns the RTTI label for `RBlueprint`.
     */
    [[nodiscard]] const char* GetName() const override;

    /**
     * Sets the reflected size, registers the `scfa::RObject` base lane, and
     * publishes the `RBlueprint` field metadata.
     */
    void Init() override;

    /**
     * Registers `scfa::RObject` as this type's reflected base at offset 0.
     */
    static void AddBase_RObject(scfa::RType* typeInfo);

    /**
     * Registers reflected field lanes for the base `RBlueprint` layout.
     */
    static scfa::RField* AddFields(scfa::RType* typeInfo);
  };

  /**
   * Startup thunk that materializes `RBlueprintTypeInfo` and hooks process-exit
   * cleanup.
   */
  void register_RBlueprintTypeInfo();
} // namespace moho
