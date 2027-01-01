// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/lua/ScrLuaUserData.h"
#include "moho/entity/EntityCategoryReflection.h"

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <new>
#include <typeinfo>

#include "scfa/core/reflection/BadRefCast.h"
#include "scfa/core/utils/Global.h"
#include "lua/LuaObject.h"
#include "lua/LuaRuntimeTypes.h"
#include "moho/console/CConCommand.h"
#include "moho/containers/BVIntSet.h"
#include "moho/lua/CScrLuaBinder.h"
#include "moho/lua/CScrLuaClassBinder.h"
#include "moho/lua/CScrLuaInitForm.h"
#include "moho/lua/CScrLuaObjectFactory.h"
#include "moho/entity/REntityBlueprint.h"
#include "moho/resource/blueprints/RBlueprint.h"
#include "moho/sim/RRuleGameRules.h"

#include "scfa/core/reflection/StaticInitPhase.h"

namespace
{
  constexpr const char* kEntityCategoryLuaClassName = "EntityCategory";
  constexpr const char* kEntityCategoryAddHelpText = "Generate a category list that is the sum of both categories";
  constexpr const char* kEntityCategorySubHelpText =
    "Generate a category list of units that is of cat1 but not of cat2";
  constexpr const char* kEntityCategoryMulHelpText =
    "Generate a category list that is an intersection of cat1 and cat2";
  constexpr const char* kEntityCategoryEmptyHelpText = "Test for an empty category";
  constexpr const char* kSecondsPerTickHelpText = "SecondsPerTick() - Return how many seconds in a tick";
  constexpr const char* kEntityCategoryGetUnitListHelpText = "Get a list of units blueprint names from a category";

  [[nodiscard]] const scfa::RRef& NullOwnerRef()
  {
    static const scfa::RRef kNullOwner{nullptr, nullptr};
    return kNullOwner;
  }

  class EntityCategoryLuaMetatableFactory final : public moho::CScrLuaObjectFactory
  {
  public:
    [[nodiscard]] static EntityCategoryLuaMetatableFactory& Instance()
    {
      static EntityCategoryLuaMetatableFactory sInstance;
      return sInstance;
    }

  protected:
    LuaPlus::LuaObject Create(
      LuaPlus::LuaState* const state
    ) override
    {
      return moho::SCR_CreateSimpleMetatable(state);
    }

  private:
    EntityCategoryLuaMetatableFactory()
      : moho::CScrLuaObjectFactory(moho::CScrLuaObjectFactory::AllocateFactoryObjectIndex())
    {}
  };

  /**
   * Allocates the startup factory-object index used by entity-category Lua
   * metatable objects and stores it on the singleton factory.
   */
  int register_EntityCategoryLuaMetatableFactoryIndexStartup()
  {
    const int index = moho::CScrLuaObjectFactory::AllocateFactoryObjectIndex();
    EntityCategoryLuaMetatableFactory::Instance().SetFactoryObjectIndexForRecovery(index);
    return index;
  }

  [[nodiscard]] moho::RRuleGameRulesImpl* ResolveCategoryRules(
    const moho::EntityCategorySet& categorySet
  ) noexcept
  {
    return static_cast<moho::RRuleGameRulesImpl*>(categorySet.mUniverse.mRules);
  }

  /**
   * Walks source category ordinals in `[position, endOrdinalExclusive)`, remaps each ordinal via
   * `GetBlueprintFromOrdinal()->mBlueprintOrdinal`, then sets the mapped bit in `out`.
   */
  void AddMappedBlueprintOrdinalBits(
    moho::EntityCategorySet* const out,
    moho::RRuleGameRulesImpl* const rules,
    const moho::BVIntSet& sourceBits,
    unsigned int position,
    const unsigned int endOrdinalExclusive
  )
  {
    if (position == endOrdinalExclusive) {
      return;
    }

    moho::BVIntSet& outBits = out->mBits;
    do {
      moho::RBlueprint* const blueprint = rules->GetBlueprintFromOrdinal(static_cast<int>(position));
      const auto mappedOrdinal = static_cast<unsigned int>(blueprint->mBlueprintOrdinal);

      (void)outBits.Add(mappedOrdinal);

      position = sourceBits.GetNext(position);
    } while (position != endOrdinalExclusive);
  }

  /**
   * Upcasts one reflected reference to `EntityCategorySet*` and throws
   * `BadRefCast` with source/target type names on mismatch.
   */
  [[nodiscard]] moho::EntityCategorySet* TryUpcastEntityCategoryOrThrow(
    const scfa::RRef& source
  )
  {
    scfa::RType* const entityCategoryType = scfa::RTypeOf<moho::EntityCategorySet>();
    const scfa::RRef upcast = scfa::REF_UpcastPtr(source, entityCategoryType);
    auto* const categorySet = static_cast<moho::EntityCategorySet*>(upcast.mObj);
    if (!categorySet) {
      const char* const sourceName = source.mType ? source.mType->GetName() : "null";
      const char* const targetName = entityCategoryType->GetName();
      throw scfa::BadRefCast(nullptr, sourceName, targetName);
    }

    return categorySet;
  }

  moho::EntityCategoryHelperSerializer gEntityCategoryHelperSerializer;

  [[nodiscard]] moho::EntityCategoryHelperTypeInfo& AcquireEntityCategoryHelperTypeInfo()
  {
    static moho::EntityCategoryHelperTypeInfo sInstance;
    return sInstance;
  }

  struct EntityCategoryHelperRegistration
  {
    EntityCategoryHelperRegistration()
    {
      (void)register_EntityCategoryLuaMetatableFactoryIndexStartup();
      (void)moho::register_EntityCategoryHelperTypeInfoStartup();
    }
  };

  EntityCategoryHelperRegistration gEntityCategoryHelperRegistration;
} // namespace

namespace moho
{
  scfa::RType* EntityCategoryHelper::sType = nullptr;

  /**
   * Lazily resolves and caches RTTI metadata for `EntityCategoryHelper`.
   */
  scfa::RType* EntityCategoryHelper::StaticGetClass()
  {
    if (!sType) {
      sType = scfa::LookupRType(typeid(EntityCategoryHelper));
    }
    return sType;
  }

  EntityCategorySet* func_GetCObj_EntityCategory(
    const LuaPlus::LuaObject& valueObject
  )
  {
    LuaPlus::LuaObject payload(valueObject);
    if (payload.IsTable()) {
      payload = moho::SCR_GetLuaTableField(payload.GetActiveState(), payload, "_c_object");
    }

    const scfa::RRef userDataRef = moho::SCR_UserDataRef(payload);
    return TryUpcastEntityCategoryOrThrow(userDataRef);
  }

  LuaPlus::LuaObject* func_NewEntityCategory(
    LuaPlus::LuaState* const state,
    LuaPlus::LuaObject* const out,
    EntityCategorySet* const value
  )
  {
    LuaPlus::LuaObject metatable = EntityCategoryLuaMetatableFactory::Instance().Get(state);
    scfa::RRef categoryRef{};
    categoryRef = scfa::MakeRRef<moho::EntityCategorySet>(value);
    out->AssignNewUserData(state, categoryRef);
    out->SetMetaTable(metatable);
    return out;
  }

  /**
   * Links the class binder that publishes the shared entity-category
   * metatable as moho.EntityCategory into the Core Lua init-form set.
   */
  CScrLuaInitForm* register_EntityCategory()
  {
    static CScrLuaClassBinder binder(
      moho::SCR_CoreLuaInitSet(),
      "moho.EntityCategory",
      &EntityCategoryLuaMetatableFactory::Instance(),
      kEntityCategoryLuaClassName,
      ""
    );
    return &binder;
  }

  EntityCategorySet* func_EntityCategoryAdd(
    const EntityCategorySet* const lhs,
    EntityCategorySet* const out,
    const EntityCategorySet* const rhs
  )
  {
    out->mUniverse = lhs->mUniverse;
    BVIntSet unionBits{};
    (void)lhs->mBits.Union(&unionBits, &rhs->mBits);
    out->mBits = unionBits;
    return out;
  }

  /**
   * Iterates each source category ordinal and ORs the corresponding
   * `RBlueprint::mBlueprintOrdinal` bit into `out`.
   */
  EntityCategorySet* EntityCategory::Add(
    EntityCategorySet* const out,
    const EntityCategorySet* const source
  )
  {
    const unsigned int endOrdinalExclusive = source->mBits.Max();
    const unsigned int firstOrdinal = source->mBits.GetNext(std::numeric_limits<unsigned int>::max());

    AddMappedBlueprintOrdinalBits(out, ResolveCategoryRules(*source), source->mBits, firstOrdinal, endOrdinalExclusive);
    return out;
  }

  /**
   * Returns whether one blueprint category-bit index is present in the given
   * category-set bitfield.
   */
  bool EntityCategory::HasBlueprint(
    const REntityBlueprint* const blueprint,
    const EntityCategorySet* const categorySet
  )
  {
    return blueprint != nullptr && categorySet != nullptr && categorySet->mBits.Contains(blueprint->mBlueprintOrdinal);
  }

  EntityCategorySet* EntityCategory::Sub(
    EntityCategorySet* const out,
    const EntityCategorySet* const lhs,
    const EntityCategorySet* const rhs
  )
  {
    out->mUniverse = lhs->mUniverse;
    BVIntSet subtractionBits{};
    (void)lhs->mBits.Subtract(&subtractionBits, &rhs->mBits);
    out->mBits = subtractionBits;
    return out;
  }

  EntityCategorySet* EntityCategory::Mul(
    EntityCategorySet* const out,
    const EntityCategorySet* const lhs,
    const EntityCategorySet* const rhs
  )
  {
    out->mUniverse = lhs->mUniverse;
    BVIntSet intersectionBits{};
    (void)lhs->mBits.Intersect(&intersectionBits, &rhs->mBits);
    out->mBits = intersectionBits;
    return out;
  }

  bool lua_QuickCategories = true;
  TConVar<bool> gTConVar_lua_QuickCategories(
    "lua_QuickCategories",
    "The sum, difference or intersection of two categories in a script goes straight into the new category, without "
    "copies in between (the same categories).",
    &lua_QuickCategories
  );

  /**
   * Added in our engine implementation (lua_QuickCategories): pushes the category that `operation` makes of the two:
   * an empty one is made for the script first and gets the words itself.
   */
  static void PushCategoryOperation(
    LuaPlus::LuaState* const state,
    const EntityCategorySet* const lhs,
    const EntityCategorySet* const rhs,
    BVIntSet* (BVIntSet::* const operation)(BVIntSet*, const BVIntSet*) const
  )
  {
    EntityCategorySet result{};
    result.mUniverse = lhs->mUniverse;
    LuaPlus::LuaObject out;
    if (lua_QuickCategories) {
      (void)func_NewEntityCategory(state, &out, &result);
      auto* const made = static_cast<EntityCategorySet*>(static_cast<Udata*>(out.m_object.value.p)->Payload());
      (void)(lhs->mBits.*operation)(&made->mBits, &rhs->mBits);
    } else {
      BVIntSet bits{};
      (void)(lhs->mBits.*operation)(&bits, &rhs->mBits);
      result.mBits = bits;
      (void)func_NewEntityCategory(state, &out, &result);
    }
    out.PushStack(state);
  }

  int cfunc_EntityCategory__add(
    lua_State* const luaContext
  )
  {
    return cfunc_EntityCategory__addL(moho::SCR_ResolveBindingState(luaContext));
  }

  int cfunc_EntityCategory__addL(
    LuaPlus::LuaState* const state
  )
  {
    moho::SCR_ExpectExactArgs(state, 2, kEntityCategoryAddHelpText);

    const LuaPlus::LuaObject lhsObject(LuaPlus::LuaStackObject(state, 1));
    EntityCategorySet* const lhs = func_GetCObj_EntityCategory(lhsObject);

    const LuaPlus::LuaObject rhsObject(LuaPlus::LuaStackObject(state, 2));
    EntityCategorySet* const rhs = func_GetCObj_EntityCategory(rhsObject);

    PushCategoryOperation(state, lhs, rhs, &BVIntSet::Union);
    return 1;
  }

  CScrLuaInitForm* func_EntityCategory__add_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_CoreLuaInitSet(),
      "__add",
      &moho::cfunc_EntityCategory__add,
      &EntityCategoryLuaMetatableFactory::Instance(),
      kEntityCategoryLuaClassName,
      kEntityCategoryAddHelpText
    );
    return &binder;
  }

  CScrLuaInitForm* register_EntityCategory__add_LuaFuncDef()
  {
    return func_EntityCategory__add_LuaFuncDef();
  }

  int cfunc_EntityCategory__sub(
    lua_State* const luaContext
  )
  {
    return cfunc_EntityCategory__subL(moho::SCR_ResolveBindingState(luaContext));
  }

  int cfunc_EntityCategory__subL(
    LuaPlus::LuaState* const state
  )
  {
    moho::SCR_ExpectExactArgs(state, 2, kEntityCategorySubHelpText);

    const LuaPlus::LuaObject lhsObject(LuaPlus::LuaStackObject(state, 1));
    EntityCategorySet* const lhs = func_GetCObj_EntityCategory(lhsObject);

    const LuaPlus::LuaObject rhsObject(LuaPlus::LuaStackObject(state, 2));
    EntityCategorySet* const rhs = func_GetCObj_EntityCategory(rhsObject);

    PushCategoryOperation(state, lhs, rhs, &BVIntSet::Subtract);
    return 1;
  }

  CScrLuaInitForm* func_EntityCategory__sub_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_CoreLuaInitSet(),
      "__sub",
      &moho::cfunc_EntityCategory__sub,
      &EntityCategoryLuaMetatableFactory::Instance(),
      kEntityCategoryLuaClassName,
      kEntityCategorySubHelpText
    );
    return &binder;
  }

  CScrLuaInitForm* register_EntityCategory__sub_LuaFuncDef()
  {
    return func_EntityCategory__sub_LuaFuncDef();
  }

  int cfunc_EntityCategory__mul(
    lua_State* const luaContext
  )
  {
    return cfunc_EntityCategory__mulL(moho::SCR_ResolveBindingState(luaContext));
  }

  int cfunc_EntityCategory__mulL(
    LuaPlus::LuaState* const state
  )
  {
    moho::SCR_ExpectExactArgs(state, 2, kEntityCategoryMulHelpText);

    const LuaPlus::LuaObject lhsObject(LuaPlus::LuaStackObject(state, 1));
    EntityCategorySet* const lhs = func_GetCObj_EntityCategory(lhsObject);

    const LuaPlus::LuaObject rhsObject(LuaPlus::LuaStackObject(state, 2));
    EntityCategorySet* const rhs = func_GetCObj_EntityCategory(rhsObject);

    PushCategoryOperation(state, lhs, rhs, &BVIntSet::Intersect);
    return 1;
  }

  CScrLuaInitForm* func_EntityCategory__mul_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_CoreLuaInitSet(),
      "__mul",
      &moho::cfunc_EntityCategory__mul,
      &EntityCategoryLuaMetatableFactory::Instance(),
      kEntityCategoryLuaClassName,
      kEntityCategoryMulHelpText
    );
    return &binder;
  }

  CScrLuaInitForm* register_EntityCategory__mul_LuaFuncDef()
  {
    return func_EntityCategory__mul_LuaFuncDef();
  }

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_EntityCategoryEmptyL`.
   */
  int cfunc_EntityCategoryEmpty(
    lua_State* const luaContext
  )
  {
    return cfunc_EntityCategoryEmptyL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Returns whether one entity-category set has no selected category bits.
   */
  int cfunc_EntityCategoryEmptyL(
    LuaPlus::LuaState* const state
  )
  {
    moho::SCR_ExpectExactArgs(state, 1, kEntityCategoryEmptyHelpText);

    const LuaPlus::LuaObject categoryObject(LuaPlus::LuaStackObject(state, 1));
    EntityCategorySet* const categorySet = func_GetCObj_EntityCategory(categoryObject);
    const bool isEmpty = (categorySet->mBits.mWords.start_ == categorySet->mBits.mWords.end_);
    lua_pushboolean(state->m_state, isEmpty ? 1 : 0);
    (void)lua_gettop(state->m_state);
    return 1;
  }

  /**
   * Publishes the global Lua binder definition for `EntityCategoryEmpty`.
   */
  CScrLuaInitForm* func_EntityCategoryEmpty_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_CoreLuaInitSet(),
      "EntityCategoryEmpty",
      &moho::cfunc_EntityCategoryEmpty,
      nullptr,
      "<global>",
      kEntityCategoryEmptyHelpText
    );
    return &binder;
  }

  /**
   * Startup thunk that forwards to `func_EntityCategoryEmpty_LuaFuncDef`.
   */
  CScrLuaInitForm* register_EntityCategoryEmpty_LuaFuncDef()
  {
    return func_EntityCategoryEmpty_LuaFuncDef();
  }

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_SecondsPerTickL`.
   */
  int cfunc_SecondsPerTick(
    lua_State* const luaContext
  )
  {
    return cfunc_SecondsPerTickL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Pushes the fixed simulation step duration (`0.1` seconds).
   */
  int cfunc_SecondsPerTickL(
    LuaPlus::LuaState* const state
  )
  {
    moho::SCR_ExpectExactArgs(state, 0, kSecondsPerTickHelpText);

    lua_pushnumber(state->m_state, 0.1f);
    (void)lua_gettop(state->m_state);
    return 1;
  }

  /**
   * Publishes the global Lua binder definition for `SecondsPerTick`.
   */
  CScrLuaInitForm* func_SecondsPerTick_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_CoreLuaInitSet(),
      "SecondsPerTick",
      &moho::cfunc_SecondsPerTick,
      nullptr,
      "<global>",
      kSecondsPerTickHelpText
    );
    return &binder;
  }

  /**
   * Startup thunk that forwards to `func_SecondsPerTick_LuaFuncDef`.
   */
  CScrLuaInitForm* register_SecondsPerTick_LuaFuncDef()
  {
    return func_SecondsPerTick_LuaFuncDef();
  }

  /**
   * Unwraps the raw Lua callback context (`lua_State`) into its owning
   * `LuaState` wrapper and forwards to the typed worker.
   */
  int cfunc_EntityCategoryGetUnitList(
    lua_State* const luaContext
  )
  {
    return cfunc_EntityCategoryGetUnitListL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Validates a single `EntityCategory` argument, then walks every set ordinal in its bitset.
   */
  int cfunc_EntityCategoryGetUnitListL(
    LuaPlus::LuaState* const state
  )
  {
    moho::SCR_ExpectExactArgs(state, 1, kEntityCategoryGetUnitListHelpText);

    const LuaPlus::LuaObject categoryObject(LuaPlus::LuaStackObject(state, 1));
    EntityCategorySet* const categorySet = func_GetCObj_EntityCategory(categoryObject);

    LuaPlus::LuaObject resultTable;
    resultTable.AssignNewTable(state, 0, 0);

    const BVIntSet& bits = categorySet->mBits;
    moho::RRuleGameRulesImpl* const rules = ResolveCategoryRules(*categorySet);
    const unsigned int endOrdinalExclusive = bits.Max();

    int insertIndex = 1;
    for (unsigned int ordinal = bits.GetNext(std::numeric_limits<unsigned int>::max()); ordinal != endOrdinalExclusive;
         ordinal = bits.GetNext(ordinal)) {
      RBlueprint* const blueprint = rules->GetBlueprintFromOrdinal(static_cast<int>(ordinal));

      LuaPlus::LuaObject nameObject;
      nameObject.AssignString(state, blueprint->mBlueprintId.c_str());
      resultTable.Insert(insertIndex++, nameObject);
    }

    resultTable.PushStack(state);
    return 1;
  }

  /**
   * Publishes the `EntityCategoryGetUnitList` global Lua binder into the core
   * init-form set.
   */
  CScrLuaInitForm* func_EntityCategoryGetUnitList_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_CoreLuaInitSet(),
      "EntityCategoryGetUnitList",
      &moho::cfunc_EntityCategoryGetUnitList,
      nullptr,
      "<global>",
      kEntityCategoryGetUnitListHelpText
    );
    return &binder;
  }

  /**
   * Startup thunk that forwards to `func_EntityCategoryGetUnitList_LuaFuncDef`.
   */
  CScrLuaInitForm* register_EntityCategoryGetUnitList_LuaFuncDef()
  {
    return func_EntityCategoryGetUnitList_LuaFuncDef();
  }

  void EntityCategory::SerSave(
    scfa::WriteArchive* archive,
    void* const objectPtr,
    const int,
    scfa::RRef* ownerRef
  )
  {
    auto* const set = static_cast<EntityCategorySet*>(objectPtr);
    SCFA_ASSERT(set != nullptr);
    if (!set) {
      return;
    }

    auto* const helper = &set->mUniverse;
    const scfa::RRef owner = ownerRef ? *ownerRef : NullOwnerRef();

    archive->Write(EntityCategoryHelper::StaticGetClass(), helper, owner);
    archive->Write(scfa::RTypeOf<moho::BVIntSet>(), &set->mBits, NullOwnerRef());
  }

  void EntityCategory::SerLoad(
    scfa::ReadArchive* archive,
    void* const objectPtr,
    const int,
    scfa::RRef* ownerRef
  )
  {
    auto* const set = static_cast<EntityCategorySet*>(objectPtr);
    SCFA_ASSERT(set != nullptr);
    if (!set) {
      return;
    }

    auto* const helper = &set->mUniverse;
    const scfa::RRef owner = ownerRef ? *ownerRef : NullOwnerRef();

    archive->Read(EntityCategoryHelper::StaticGetClass(), helper, owner);
    archive->Read(scfa::RTypeOf<moho::BVIntSet>(), &set->mBits, NullOwnerRef());
  }

  EntityCategoryHelperTypeInfo::EntityCategoryHelperTypeInfo()
    : scfa::RType()
  {
    scfa::PreRegisterRType(typeid(EntityCategoryHelper), this);
  }

  EntityCategoryHelperTypeInfo::~EntityCategoryHelperTypeInfo() = default;

  const char* EntityCategoryHelperTypeInfo::GetName() const
  {
    return "EntityCategoryHelper";
  }

  void EntityCategoryHelperTypeInfo::Init()
  {
    size_ = sizeof(EntityCategoryHelper);
    scfa::RType::Init();
    Finish();
  }

  void EntityCategoryHelper::MemberDeserialize(
    scfa::ReadArchive* const archive
  )
  {
    const scfa::RRef ownerRef{};
    archive->ReadPointer(&mRules, &ownerRef);
  }

  void EntityCategoryHelper::MemberSerialize(
    scfa::WriteArchive* const archive
  ) const
  {
    archive->WritePointer(mRules, scfa::TrackedPointerState::Unowned, scfa::RRef{});
  }

  void register_EntityCategoryHelperTypeInfoStartup()
  {
    (void)AcquireEntityCategoryHelperTypeInfo();
  }

} // namespace moho

// Phase-1 pre-registration: run these descriptor registrations ahead of
// every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
SCFA_PREREGISTER_INIT(
  register_EntityCategoryHelperTypeInfoStartup_887a87,
  moho::register_EntityCategoryHelperTypeInfoStartup
)

namespace
{
  /**
   * Drives this file's Lua binder registrations.
   *
   * Nothing in this tree reproduces that array, so a thunk that no source line
   * names is simply never run - the binder is never constructed, the form never
   * joins its init-form set, and the global it publishes is missing at runtime
   * with no diagnostic beyond FAF's own "access to nonexistent global
   * variable".
   *
   * This object is that call, and it is also the source-level invocation
   * that keeps the thunks out of the linker's dead-strip.
   */
  struct EntityCategoryReflectionLuaBinderBootstrap
  {
    EntityCategoryReflectionLuaBinderBootstrap()
    {
      (void)::moho::register_EntityCategory();
      (void)::moho::register_EntityCategory__add_LuaFuncDef();
      (void)::moho::register_EntityCategory__sub_LuaFuncDef();
      (void)::moho::register_EntityCategory__mul_LuaFuncDef();
      (void)::moho::register_EntityCategoryEmpty_LuaFuncDef();
      (void)::moho::register_SecondsPerTick_LuaFuncDef();
      (void)::moho::register_EntityCategoryGetUnitList_LuaFuncDef();
    }
  };

  const EntityCategoryReflectionLuaBinderBootstrap gEntityCategoryReflectionLuaBinderBootstrap{};
} // namespace
