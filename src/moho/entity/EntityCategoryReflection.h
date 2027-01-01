// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

#include "scfa/core/reflection/Reflection.h"
#include "moho/containers/BVSet.h"

struct lua_State;

namespace LuaPlus
{
  class LuaObject;
  class LuaState;
} // namespace LuaPlus

namespace moho
{
  class RRuleGameRules;
  struct RBlueprint;
  struct REntityBlueprint;
  class CScrLuaInitForm;

  /**
   * Reflection helper value serialized ahead of category bitset payload.
   */
  struct EntityCategoryHelper
  {
    static scfa::RType* sType;

    RRuleGameRules* mRules{nullptr};

    void MemberDeserialize(scfa::ReadArchive* archive);

    void MemberSerialize(scfa::WriteArchive* archive) const;

    [[nodiscard]] static scfa::RType* StaticGetClass();
  };

  using EntityCategorySet = BVSet<const RBlueprint*, EntityCategoryHelper>;
#if SCFA_ARCH_X86
  /**
   * Lua memory accounting charges this payload at this size on every build (LuaMemAccounting.cpp).
   */
  static_assert(sizeof(EntityCategorySet) == 0x28);
#endif

  /**
   * Legacy iterator payload for category-word traversal; stores universe handle,
   * bitset owner, and one current bit index cursor.
   */
  struct EntityCategoryIterator
  {
    RRuleGameRules* mRules;
    BVIntSet* mSet;
    std::int32_t mCurBit;
  };

  class EntityCategory
  {
  public:
    /**
     * Serializes helper dword and BVIntSet payload.
     */
    static void SerSave(scfa::WriteArchive* archive, void* objectPtr, int unused, scfa::RRef* ownerRef);

    /**
     * Deserializes helper dword and BVIntSet payload.
     */
    static void SerLoad(scfa::ReadArchive* archive, void* objectPtr, int unused, scfa::RRef* ownerRef);

    /**
     * Iterates every set bit in `source` as a rules-ordinal lane, remaps that ordinal through
     * `GetBlueprintFromOrdinal()->mBlueprintOrdinal`, and sets the remapped bit in `out`.
     */
    static EntityCategorySet* Add(EntityCategorySet* out, const EntityCategorySet* source);

    /**
     * Returns whether one blueprint category-bit index is present in the given
     * category-set bitfield.
     */
    [[nodiscard]] static bool HasBlueprint(const REntityBlueprint* blueprint, const EntityCategorySet* categorySet);

    /**
     * Computes `lhs - rhs` into `out`.
     */
    static EntityCategorySet* Sub(EntityCategorySet* out, const EntityCategorySet* lhs, const EntityCategorySet* rhs);

    /**
     * Computes `lhs & rhs` into `out`.
     */
    static EntityCategorySet* Mul(EntityCategorySet* out, const EntityCategorySet* lhs, const EntityCategorySet* rhs);
  };

  class EntityCategoryHelperTypeInfo final : public scfa::RType
  {
  public:
    /**
     * Constructs and preregisters the reflection descriptor for
     * `EntityCategoryHelper`.
     */
    EntityCategoryHelperTypeInfo();

    ~EntityCategoryHelperTypeInfo() override;

    [[nodiscard]] const char* GetName() const override;

    void Init() override;
  };

  /**
   * See the reconstruction report.
   */
  struct EntityCategoryHelperSerializer : scfa::SerSaveLoadHelper<EntityCategoryHelper>
  {};

  /**
   * Materializes and startup-registers `EntityCategoryHelperTypeInfo`.
   */
  void register_EntityCategoryHelperTypeInfoStartup();

  /**
   * Resolves one Lua value/table to a reflected `EntityCategorySet*` userdata payload.
   */
  [[nodiscard]] EntityCategorySet* func_GetCObj_EntityCategory(const LuaPlus::LuaObject& valueObject);

  /**
   * Wraps one `EntityCategorySet*` in Lua userdata and applies the category metatable.
   */
  LuaPlus::LuaObject*
  func_NewEntityCategory(LuaPlus::LuaState* state, LuaPlus::LuaObject* out, EntityCategorySet* value);

  /**
   * Registers the class binder that publishes moho.EntityCategory, so Lua
   * save setup can export its native metatable methods by name.
   */
  CScrLuaInitForm* register_EntityCategory();

  /**
   * Computes `lhs | rhs` into `out`.
   */
  EntityCategorySet*
  func_EntityCategoryAdd(const EntityCategorySet* lhs, EntityCategorySet* out, const EntityCategorySet* rhs);

  /**
   * Unwraps raw Lua callback context and forwards to `cfunc_EntityCategory__addL`.
   */
  int cfunc_EntityCategory__add(lua_State* luaContext);

  /**
   * Builds one category union from `(cat1, cat2)` and returns a new Lua category userdata.
   */
  int cfunc_EntityCategory__addL(LuaPlus::LuaState* state);

  /**
   * Publishes the `EntityCategory.__add` Lua binder.
   */
  CScrLuaInitForm* func_EntityCategory__add_LuaFuncDef();

  /**
   * Startup thunk that forwards to `func_EntityCategory__add_LuaFuncDef`.
   */
  CScrLuaInitForm* register_EntityCategory__add_LuaFuncDef();

  /**
   * Unwraps raw Lua callback context and forwards to `cfunc_EntityCategory__subL`.
   */
  int cfunc_EntityCategory__sub(lua_State* luaContext);

  /**
   * Builds one category subtraction from `(cat1, cat2)` and returns a new Lua category userdata.
   */
  int cfunc_EntityCategory__subL(LuaPlus::LuaState* state);

  /**
   * Publishes the `EntityCategory.__sub` Lua binder.
   */
  CScrLuaInitForm* func_EntityCategory__sub_LuaFuncDef();

  /**
   * Startup thunk that forwards to `func_EntityCategory__sub_LuaFuncDef`.
   */
  CScrLuaInitForm* register_EntityCategory__sub_LuaFuncDef();

  /**
   * Unwraps raw Lua callback context and forwards to `cfunc_EntityCategory__mulL`.
   */
  int cfunc_EntityCategory__mul(lua_State* luaContext);

  /**
   * Builds one category intersection from `(cat1, cat2)` and returns a new Lua category userdata.
   */
  int cfunc_EntityCategory__mulL(LuaPlus::LuaState* state);

  /**
   * Publishes the `EntityCategory.__mul` Lua binder.
   */
  CScrLuaInitForm* func_EntityCategory__mul_LuaFuncDef();

  /**
   * Startup thunk that forwards to `func_EntityCategory__mul_LuaFuncDef`.
   */
  CScrLuaInitForm* register_EntityCategory__mul_LuaFuncDef();

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_EntityCategoryEmptyL`.
   */
  int cfunc_EntityCategoryEmpty(lua_State* luaContext);

  /**
   * Returns whether one entity-category set has no selected category bits.
   */
  int cfunc_EntityCategoryEmptyL(LuaPlus::LuaState* state);

  /**
   * Publishes the global Lua binder definition for `EntityCategoryEmpty`.
   */
  CScrLuaInitForm* func_EntityCategoryEmpty_LuaFuncDef();

  /**
   * Startup thunk that forwards to `func_EntityCategoryEmpty_LuaFuncDef`.
   */
  CScrLuaInitForm* register_EntityCategoryEmpty_LuaFuncDef();

  /**
   * Unwraps raw Lua callback context and forwards to `cfunc_SecondsPerTickL`.
   */
  int cfunc_SecondsPerTick(lua_State* luaContext);

  /**
   * Pushes the fixed simulation step duration (`0.1` seconds).
   */
  int cfunc_SecondsPerTickL(LuaPlus::LuaState* state);

  /**
   * Publishes the global Lua binder definition for `SecondsPerTick`.
   */
  CScrLuaInitForm* func_SecondsPerTick_LuaFuncDef();

  /**
   * Startup thunk that forwards to `func_SecondsPerTick_LuaFuncDef`.
   */
  CScrLuaInitForm* register_SecondsPerTick_LuaFuncDef();

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_EntityCategoryGetUnitListL`.
   */
  int cfunc_EntityCategoryGetUnitList(lua_State* luaContext);

  /**
   * Builds a Lua array of blueprint id strings for every category ordinal set in the argument `EntityCategory`,
   * resolving each ordinal to its blueprint through the owning game-rules `GetBlueprintFromOrdinal`.
   */
  int cfunc_EntityCategoryGetUnitListL(LuaPlus::LuaState* state);

  /**
   * Publishes the global Lua binder definition for `EntityCategoryGetUnitList`.
   */
  CScrLuaInitForm* func_EntityCategoryGetUnitList_LuaFuncDef();

  /**
   * Startup thunk that forwards to `func_EntityCategoryGetUnitList_LuaFuncDef`.
   */
  CScrLuaInitForm* register_EntityCategoryGetUnitList_LuaFuncDef();
} // namespace moho
