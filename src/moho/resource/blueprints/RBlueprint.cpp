// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "RBlueprint.h"

#include <Windows.h>

#include <cstring>
#include <typeinfo>

#include "scfa/core/reflection/Reflection.h"
#include "lua/LuaObject.h"
#include "moho/lua/CScrLuaObjectFactory.h"
#include "moho/misc/InstanceCounter.h"
#include "moho/misc/StatItem.h"
#include "moho/misc/Stats.h"
#include "moho/resource/RResId.h"
#include "moho/sim/RRuleGameRules.h"
#include "scfa/core/reflection/StaticInitPhase.h"

namespace
{
  using TypeInfo = moho::RBlueprintTypeInfo;

  /**
   * Destroys the function-local `RBlueprintTypeInfo` static this accessor
   * owns, at process exit.
   */
  [[nodiscard]] TypeInfo& AcquireRBlueprintTypeInfo()
  {
    static TypeInfo sInstance;
    return sInstance;
  }

} // namespace

namespace moho
{
  scfa::RType* RBlueprint::sPointerType = nullptr;

  /**
   * Initializes a base `RBlueprint` from `(rules, resId)` (the `InstanceCounter<RBlueprint>` base counts it): captures
   * the owning rules.
   */
  RBlueprint::RBlueprint(
    RRuleGameRules* const owner,
    const RResId& resId
  )
    : mOwner(owner)
    , mBlueprintId()
    , mDescription()
    , mSource()
    , mBlueprintOrdinal(0)
  {
    // Added in our engine implementation: the default constructors of
    // `REntityBlueprint` and `RPropBlueprint` pass no rules; they get an empty
    // id and ordinal 0.
    if (owner != nullptr) {
      InitIdentity(owner, resId, mBlueprintId, mBlueprintOrdinal);
    }
  }

  void RBlueprint::InitIdentity(
    RRuleGameRules* const owner,
    const RResId& resId,
    fa::string& outBlueprintId,
    std::int32_t& outOrdinal
  )
  {
    // The original ctor reads the source-id buffer with `strlen`, so a string
    // containing embedded null bytes truncates exactly the same way.
    const char* const sourceData = resId.name.c_str();
    const std::size_t sourceLen = std::strlen(sourceData);
    outBlueprintId.assign(sourceData, sourceLen);

    outOrdinal = owner->AssignNextOrdinal();
  }

  /**
   * Releases base blueprint string lanes; the `InstanceCounter<RBlueprint>` base then takes the instance count back and
   * `scfa::RObject` restores its vtable lane.
   */
  RBlueprint::~RBlueprint()
  {
    mSource.tidy(true, 0U);
    mDescription.tidy(true, 0U);
    mBlueprintId.tidy(true, 0U);

    // That is the inlined base destructor, and the compiler emits it now that
    // RObject is a declared base rather than a hand-modelled word -- so there is
    // nothing to write here.
  }

  /**
   * Base blueprint post-load hook; default implementation is empty.
   */
  void RBlueprint::OnInitBlueprint() {}

  namespace
  {
    /**
     * Constructs the `RPointerType<RBlueprint>` descriptor once and
     * preregisters it under the `RBlueprint*` type-info key.
     */
    scfa::RType* PreregisterRBlueprintPointerType()
    {
      static scfa::RPointerType<moho::RBlueprint> sDescriptor;
      scfa::PreRegisterRType(typeid(moho::RBlueprint*), &sDescriptor);
      return &sDescriptor;
    }
  } // namespace

  /**
   * On first call, pre-registers the static `RPointerType<RBlueprint>` descriptor. After that, lazily caches the
   * `LookupRType(typeid(RBlueprint*))` result in `sPointerType` and returns it.
   */
  scfa::RType* RBlueprint::GetPointerType()
  {
    static const bool sOnceInit = (PreregisterRBlueprintPointerType(), true);
    (void)sOnceInit;

    scfa::RType* cached = sPointerType;
    if (!cached) {
      cached = scfa::LookupRType(typeid(RBlueprint*));
      sPointerType = cached;
    }
    return cached;
  }

  /**
   * Preregisters the `RBlueprint` RTTI instance at startup.
   */
  RBlueprintTypeInfo::RBlueprintTypeInfo()
    : scfa::RType()
  {
    scfa::PreRegisterRType(typeid(RBlueprint), this);
  }

  /**
   * Releases the startup-owned reflection descriptor and restores the base
   * `scfa::RObject` vtable.
   */
  RBlueprintTypeInfo::~RBlueprintTypeInfo() = default;

  /**
   * Returns the RTTI label for `RBlueprint`.
   */
  const char* RBlueprintTypeInfo::GetName() const
  {
    return "RBlueprint";
  }

  /**
   * Registers `scfa::RObject` as this type's reflected base at offset 0 -
   * RBlueprint derives from it singly.
   */
  void RBlueprintTypeInfo::AddBase_RObject(
    scfa::RType* const typeInfo
  )
  {
    scfa::AddReflectedBase<scfa::RObject>(typeInfo);
  }

  /**
   * Sets the reflected size, registers the `scfa::RObject` base lane, and
   * publishes the `RBlueprint` field metadata.
   */
  void RBlueprintTypeInfo::Init()
  {
    size_ = sizeof(RBlueprint);
    AddBase_RObject(this);
    scfa::RType::Init();
    AddFields(this);
    Finish();
  }

  /**
   * Returns `__blueprints[BlueprintOrdinal]` from the active Lua globals.
   */
  LuaPlus::LuaObject RBlueprint::GetLuaBlueprint(
    LuaPlus::LuaState* const state
  ) const
  {
    if (!state) {
      return LuaPlus::LuaObject{};
    }

    LuaPlus::LuaObject allBlueprints = state->GetGlobal("__blueprints");
    return allBlueprints[static_cast<int>(mBlueprintOrdinal)];
  }

  /**
   * Registers the base blueprint reflection fields and writes version/description
   * metadata for editor/runtime inspection lanes.
   */
  scfa::RField* RBlueprintTypeInfo::AddFields(
    scfa::RType* const typeInfo
  )
  {
    scfa::RField* field = typeInfo->AddField<fa::string>("BlueprintId", offsetof(RBlueprint, mBlueprintId));
    field->mFlags = 1;
    field->mDesc = "Blueprint Id";

    field = typeInfo->AddField<fa::string>("Description", offsetof(RBlueprint, mDescription));
    field->mFlags = 3;
    field->mDesc = "Generic type of unit (non-display name)";

    field = typeInfo->AddField<fa::string>("Source", offsetof(RBlueprint, mSource));
    field->mFlags = 1;
    field->mDesc = "File this blueprint was defined in";

    return typeInfo->AddField<int>("BlueprintOrdinal", offsetof(RBlueprint, mBlueprintOrdinal));
  }

  /**
   * Startup thunk that materializes `RBlueprintTypeInfo`.
   */
  void register_RBlueprintTypeInfo()
  {
    (void)AcquireRBlueprintTypeInfo();
  }
} // namespace moho

// Phase-1 pre-registration: run these descriptor registrations ahead of
// every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
SCFA_PREREGISTER_INIT(
  register_RBlueprintTypeInfo_c294bc,
  moho::register_RBlueprintTypeInfo
)

SCFA_PREREGISTER_INIT(
  PreregisterRBlueprintPointerType_c294bc,
  moho::PreregisterRBlueprintPointerType
)
