// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/entity/HealthMath.h"
#include "moho/unit/MotionPrepass.h"
#include "legacy/math/X87Math.h"
#include "moho/sim/SimSharedField.h"
#include "moho/sim/SimThreadRole.h"
#include "moho/lua/ScrLuaUserData.h"
#include "moho/effects/rendering/EffectSteps.h"
#include "moho/entity/EntityPrivate.h"
#include "moho/entity/EntityMemoryManager.h"
#include "moho/entity/EntityPool.h"
#include "moho/entity/MotorFallDown.h"
#include "moho/sim/SimConVarAccess.h"
#include "moho/unit/UnitTickAhead.h"
#include "platform/NanSign.h"
#include <utility>

namespace moho
{
  /**
   * Added in our engine implementation: see CScriptModuleExistenceCache below. Same
   * answers either way.
   */
  bool sim_CacheScriptModuleLookups = true;

  TConVar<bool> gTConVar_sim_CacheScriptModuleLookups(
    "sim_CacheScriptModuleLookups",
    "Remember which blueprint script modules exist instead of asking the file system for every new entity.",
    &sim_CacheScriptModuleLookups
  );
} // namespace moho

namespace
{
  constexpr std::uint32_t kEntityAttributeRangeMask = 0x7FFFFFFFu;
  constexpr std::uint32_t kEntityAttributeEnabledMask = 0x80000000u;

  [[nodiscard]] constexpr std::uint32_t EncodeIntelRangeLane(
    const std::uint32_t range
  ) noexcept
  {
    return (range != 0u) ? (range | kEntityAttributeEnabledMask) : 0u;
  }

  /**
   * Appends one create-entity payload to the sync queue, growing the backing vector as needed and returning a pointer
   * to the stored record.
   */
  [[nodiscard]] moho::SCreateEntityParams* QueueCreateEntityParams(
    moho::SSyncData* const syncData,
    const moho::SCreateEntityParams& params
  )
  {
    syncData->mNewEntities.push_back(params);
    return &syncData->mNewEntities.back();
  }

  void ApplyWorldImpulseToBody(
    moho::SPhysBody& body,
    const moho::math::Vector3f& impulse,
    const moho::math::Vector3f& applicationPoint
  ) noexcept
  {
    const float mass = body.mMass;
    float impulseXOverMass = std::numeric_limits<float>::max();
    float impulseYOverMass = std::numeric_limits<float>::max();
    float impulseZOverMass = std::numeric_limits<float>::max();
    if (mass != 0.0f) {
      const float invMass = 1.0f / mass;
      impulseXOverMass = impulse.x * invMass;
      impulseYOverMass = impulse.y * invMass;
      impulseZOverMass = impulse.z * invMass;
    }

    body.mVelocity.x += impulseXOverMass;
    body.mVelocity.y += impulseYOverMass;
    body.mVelocity.z += impulseZOverMass;

    const float deltaX = applicationPoint.x - body.mPos.x;
    const float deltaY = applicationPoint.y - body.mPos.y;
    const float deltaZ = applicationPoint.z - body.mPos.z;

    body.mWorldImpulse.x += (deltaY * impulse.z) - (deltaZ * impulse.y);
    body.mWorldImpulse.y += (deltaZ * impulse.x) - (deltaX * impulse.z);
    body.mWorldImpulse.z += (deltaX * impulse.y) - (deltaY * impulse.x);
  }

  enum class BlueprintKind : std::uint8_t
  {
    Unknown = 0,
    Unit,
    Projectile,
    Prop
  };

  [[nodiscard]] BlueprintKind GuessBlueprintKind(
    const moho::REntityBlueprint* blueprint
  )
  {
    if (!blueprint) {
      return BlueprintKind::Unknown;
    }

    // `dynamic_cast` answers a similar question over a different hierarchy;
    // this asks the one the engine actually indexes its script factories by.
    //
    // The name-sniffing below is a fallback for blueprints whose concrete type
    // is not one of the three - it used to be the *only* test, which meant a
    // unit whose blueprint named neither "unit" nor its script class exactly
    // "Unit" fell through to "can't tell the type of blueprint id '<x>'. No
    // scripts for you", and then every GetWeaponClass on it returned nil.
    scfa::RRef blueprintRef{};
    // The RRef builder takes a mutable pointer because an RRef models a mutable
    // reflected reference; nothing here writes through it.
    blueprintRef = scfa::MakeRRef<moho::REntityBlueprint>(const_cast<moho::REntityBlueprint*>(blueprint));

    if (scfa::REF_UpcastPtr(blueprintRef, moho::RUnitBlueprint::StaticGetClass()).mObj != nullptr) {
      return BlueprintKind::Unit;
    }

    scfa::RType* projectileType = moho::RProjectileBlueprint::sType;
    if (!projectileType) {
      projectileType = scfa::LookupRType(typeid(moho::RProjectileBlueprint));
      moho::RProjectileBlueprint::sType = projectileType;
    }
    if (scfa::REF_UpcastPtr(blueprintRef, projectileType).mObj != nullptr) {
      return BlueprintKind::Projectile;
    }

    if (func_CastRPropBlueprint(blueprintRef) != nullptr) {
      return BlueprintKind::Prop;
    }

    const std::string scriptModule = blueprint->mScriptModule.to_std();
    if (scfa::STR_ContainsNoCase(scriptModule.c_str(), "projectile")) {
      return BlueprintKind::Projectile;
    }
    if (scfa::STR_ContainsNoCase(scriptModule.c_str(), "unit")) {
      return BlueprintKind::Unit;
    }
    if (scfa::STR_ContainsNoCase(scriptModule.c_str(), "prop")) {
      return BlueprintKind::Prop;
    }

    const std::string scriptClass = blueprint->mScriptClass.to_std();
    if (scfa::STR_EqualsNoCase(scriptClass.c_str(), "Projectile")) {
      return BlueprintKind::Projectile;
    }
    if (scfa::STR_EqualsNoCase(scriptClass.c_str(), "Unit")) {
      return BlueprintKind::Unit;
    }
    if (scfa::STR_EqualsNoCase(scriptClass.c_str(), "Prop")) {
      return BlueprintKind::Prop;
    }

    const std::string id = blueprint->mBlueprintId.to_std();
    if (scfa::STR_ContainsNoCase(id.c_str(), "/projectiles/")) {
      return BlueprintKind::Projectile;
    }
    if (scfa::STR_ContainsNoCase(id.c_str(), "/units/")) {
      return BlueprintKind::Unit;
    }
    if (scfa::STR_ContainsNoCase(id.c_str(), "/props/")) {
      return BlueprintKind::Prop;
    }

    return BlueprintKind::Unknown;
  }

  struct ScriptFallbackSpec
  {
    const char* module;
    const char* className;
  };

  [[nodiscard]] ScriptFallbackSpec GetScriptFallbackSpec(
    const BlueprintKind kind
  )
  {
    switch (kind) {
    case BlueprintKind::Unit:
      return {"/lua/sim/unit.lua", "Unit"};
    case BlueprintKind::Projectile:
      return {"/lua/sim/projectile.lua", "Projectile"};
    case BlueprintKind::Prop:
      return {"/lua/sim/prop.lua", "Prop"};
    default:
      return {nullptr, nullptr};
    }
  }

  /**
   * The earlier revision of this helper read `mBlueprintId` and searched from the start, which can never match a short
   * id like "uel0001" (zero underscores) and silently produced an always-empty result.
   */
  [[nodiscard]] std::string BuildBlueprintScriptModuleFromId(
    const moho::REntityBlueprint* blueprint
  )
  {
    if (!blueprint) {
      return {};
    }

    std::string id = blueprint->mSource.to_std();
    if (id.empty()) {
      return {};
    }

    scfa::STR_NormalizeFilenameLowerSlash(id);

    std::size_t start = 0;
    if (!id.empty() && id.front() == '/') {
      start = 1;
    }
    const std::size_t underscorePos = id.rfind('_');
    if (underscorePos == std::string::npos || underscorePos <= start) {
      return {};
    }

    return "/" + id.substr(start, underscorePos - start) + "_script.lua";
  }

  /**
   * Returns cached `Entity` metatable object from Lua object-factory storage.
   */
  [[nodiscard]] LuaPlus::LuaObject GetEntityFactory(
    LuaPlus::LuaState* const state
  )
  {
    return moho::CScrLuaMetatableFactory<moho::Entity>::Instance().Get(state);
  }

  /**
   * Added in our engine implementation (`sim_CacheScriptModuleLookups`): whether each blueprint
   * script module exists, so the VFS stat below (a `GetFileAttributesExW` on loose mounts) runs
   * once per module rather than once per entity created - every projectile asked again.
   *
   * The answer is the VFS's, kept until it can change: any Lua file event the disk watch reports
   * (hot reload, a mod edited on disk) or a new `Sim` (new mounts) clears it. Only the sim thread
   * creates entities; the disk watch reports on the main thread, so it only bumps a counter.
   */
  class CScriptModuleExistenceCache final : public moho::CDiskWatchListener
  {
  public:
    CScriptModuleExistenceCache()
      : CDiskWatchListener("*.lua")
    {}

    void OnDiskWatchEvent(
      const moho::SDiskWatchEvent& /*event*/
    ) override
    {
      mChanges.fetch_add(1u, std::memory_order_relaxed);
    }

    [[nodiscard]] bool Exists(
      const moho::Sim* const sim,
      moho::CVirtualFileSystem& vfs,
      const char* const path
    )
    {
      const std::uint64_t changes = mChanges.load(std::memory_order_relaxed);
      if (sim != mSim || changes != mSeenChanges) {
        mSim = sim;
        mSeenChanges = changes;
        mExists.clear();
      }
      const auto [it, inserted] = mExists.try_emplace(path, false);
      if (inserted) {
        it->second = vfs.GetFileInfo(path, nullptr);
      }
      return it->second;
    }

  private:
    std::atomic<std::uint64_t> mChanges{0u};
    std::uint64_t mSeenChanges = ~std::uint64_t{0};
    const moho::Sim* mSim = nullptr;
    std::unordered_map<std::string, bool> mExists;
  };

  /**
   * Never destroyed: the disk watch it registers with may already be gone at exit.
   */
  [[nodiscard]] CScriptModuleExistenceCache& ScriptModuleExistence()
  {
    static CScriptModuleExistenceCache* const sCache = new CScriptModuleExistenceCache();
    return *sCache;
  }

  /**
   * Resolves blueprint script factory tables by trying blueprint-specific module/class
   * first, then falling back to type-default `unit/projectile/prop` script modules.
   */
  [[nodiscard]] LuaPlus::LuaObject ResolveBlueprintScriptFactory(
    moho::Sim* sim,
    const moho::REntityBlueprint* blueprint
  )
  {
    if (!sim || !sim->mLuaState) {
      return {};
    }

    const BlueprintKind kind = GuessBlueprintKind(blueprint);
    const ScriptFallbackSpec fallback = GetScriptFallbackSpec(kind);
    if (!fallback.module || !fallback.className) {
      const char* id = (blueprint && !blueprint->mBlueprintId.empty()) ? blueprint->mBlueprintId.c_str() : "<unknown>";
      scfa::Warnf("Can't find the type of blueprint id '%s'.  No scripts for you -- one year.", id);
      return GetEntityFactory(sim->mLuaState);
    }

    LuaPlus::LuaObject defaultFactory{};
    switch (kind) {
    case BlueprintKind::Unit:
      (void)moho::func_GetUnitFactory(&defaultFactory, sim->mLuaState);
      break;
    case BlueprintKind::Projectile:
      (void)moho::func_GetProjectileFactory(&defaultFactory, sim->mLuaState);
      break;
    case BlueprintKind::Prop:
      (void)moho::func_GetPropFactory(&defaultFactory, sim->mLuaState);
      break;
    default:
      break;
    }

    const char* requestedClass = "TypeClass";
    if (blueprint && !blueprint->mScriptClass.empty()) {
      requestedClass = blueprint->mScriptClass.c_str();
    }

    std::string requestedModuleStorage;
    const char* requestedModule = nullptr;
    if (blueprint && !blueprint->mScriptModule.empty()) {
      requestedModule = blueprint->mScriptModule.c_str();
    } else {
      requestedModuleStorage = BuildBlueprintScriptModuleFromId(blueprint);
      if (!requestedModuleStorage.empty()) {
        requestedModule = requestedModuleStorage.c_str();
      }
    }

    // That guard was missing here, and its absence is expensive rather than
    // cosmetic. `mScriptModule` is empty for every stock blueprint, so every
    // entity falls into the synthesised `<id>_script.lua` path above; for props
    // that file genuinely does not exist. Lua's `import` does not cache a
    // failed module (`modules[name] = nil` in LoadModule's error arm), so each
    // of the 5182 props on SCMP_009 re-ran the whole failure: a WARN, a
    // `LuaState::Error`, and a C++ throw unwound back through `Prop::Prop`'s
    // `RunScript`. dbgrun counted 3000 first-chance throws inside `Sim::Setup`.
    const moho::FWaitHandleSet* const waitHandleSet = moho::FILE_GetWaitHandleSet();
    const bool moduleFileExists = requestedModule != nullptr && *requestedModule != '\0' && waitHandleSet != nullptr &&
      waitHandleSet->mHandle != nullptr &&
      (moho::sim_CacheScriptModuleLookups
         ? ScriptModuleExistence().Exists(sim, *waitHandleSet->mHandle, requestedModule)
         : waitHandleSet->mHandle->GetFileInfo(requestedModule, nullptr));

    // Both modules load through SCR_Import: its
    // `catch (const std::runtime_error&)` turns a script error into an "Error
    // importing" warning and a nil module, so a broken module degrades to the
    // fallback rather than unwinding into the entity constructor. The module
    // must be a table (`IsTable`) and the class a raw non-nil field of it
    // (`GetByName` + `IsNil`); every outcome is reported with Logf, not Warnf.
    if (moduleFileExists) {
      const LuaPlus::LuaObject requestedModuleObj = moho::SCR_Import(sim->mLuaState, requestedModule);
      if (requestedModuleObj.IsTable()) {
        LuaPlus::LuaObject factoryObj = requestedModuleObj.GetByName(requestedClass);
        if (!factoryObj.IsNil()) {
          return factoryObj;
        }

        scfa::Logf(
          "Script module '%s' exists but '%s' is not defined.\nFalling back on '%s' in module '%s'.",
          requestedModule,
          requestedClass,
          fallback.className,
          fallback.module
        );
      } else {
        scfa::Logf(
          "Problems loading module '%s'.  Falling back on '%s' in '%s'.",
          requestedModule,
          fallback.className,
          fallback.module
        );
      }
    }

    // The fallback module gets the same VFS existence check before it is
    // imported.
    const bool fallbackFileExists = waitHandleSet != nullptr && waitHandleSet->mHandle != nullptr &&
      waitHandleSet->mHandle->GetFileInfo(fallback.module, nullptr);
    if (!fallbackFileExists) {
      scfa::Logf("Cannot find module '%s'. No scripts for you -- one year.", fallback.module);
      return defaultFactory;
    }

    const LuaPlus::LuaObject fallbackModuleObj = moho::SCR_Import(sim->mLuaState, fallback.module);
    if (fallbackModuleObj.IsTable()) {
      LuaPlus::LuaObject fallbackFactory = fallbackModuleObj.GetByName(fallback.className);
      if (!fallbackFactory.IsNil()) {
        return fallbackFactory;
      }

      scfa::Logf(
        "Script module '%s' exists but '%s' is not defined.\nNo scripts for you -- one year.",
        fallback.module,
        fallback.className
      );
    } else {
      scfa::Logf("Problems opening module '%s'.  No scripts for you -- one year.", fallback.module);
    }

    return defaultFactory;
  }

  [[nodiscard]] moho::CArmyImpl* ResolveEntityArmyFromEntityId(
    moho::Sim* sim,
    const moho::EntId entityId
  ) noexcept
  {
    if (!sim) {
      return nullptr;
    }

    const std::uint8_t sourceIndex = moho::ExtractEntityIdSourceIndex(static_cast<std::uint32_t>(entityId));
    if (sourceIndex == moho::kEntityIdSourceIndexInvalid) {
      return nullptr;
    }

    if (sourceIndex >= sim->mArmiesList.size()) {
      return nullptr;
    }

    return sim->mArmiesList[sourceIndex];
  }

  [[nodiscard]] moho::EntityOccupationManager* ResolveEntityCollisionGrid(
    moho::Sim* sim
  ) noexcept
  {
    if (!sim || !sim->mOGrid) {
      return nullptr;
    }

    return &sim->mOGrid->mEntityOccupationManager;
  }

  [[nodiscard]] moho::math::Vector3f RotateVectorByQuaternion(
    const moho::math::Quaternionf& quaternion,
    const moho::math::Vector3f& v
  ) noexcept
  {
    moho::math::Vector3f out{};
    moho::MultQuadVec(&out, &v, &quaternion);
    return out;
  }

  [[nodiscard]] std::uint8_t LayerToOccupancyBit(
    const moho::ELayer layer
  ) noexcept
  {
    switch (layer) {
    case moho::LAYER_Land:
      return std::to_underlying(moho::EOccupancyCaps::OC_LAND);
    case moho::LAYER_Seabed:
      return std::to_underlying(moho::EOccupancyCaps::OC_SEABED);
    case moho::LAYER_Sub:
      return std::to_underlying(moho::EOccupancyCaps::OC_SUB);
    case moho::LAYER_Water:
      return std::to_underlying(moho::EOccupancyCaps::OC_WATER);
    case moho::LAYER_Air:
      return std::to_underlying(moho::EOccupancyCaps::OC_AIR);
    case moho::LAYER_Orbit:
      return std::to_underlying(moho::EOccupancyCaps::OC_ORBIT);
    default:
      return 0u;
    }
  }

  [[nodiscard]] bool HasOccupancyBit(
    const moho::EOccupancyCaps caps,
    const std::uint8_t bit
  ) noexcept
  {
    return (std::to_underlying(caps) & bit) != 0u;
  }

  void RefreshCollisionBoundsSnapshot(
    moho::Entity& entity
  )
  {
    entity.UpdateAABox();
  }

  /**
   * Replaces collision primitive pointer, relinks span as needed, and keeps
   * cached collision bounds in sync.
   */
  void InstallCollisionPrimitiveAndRefresh(
    moho::Entity& entity,
    moho::CColPrimitiveBase* replacement
  )
  {
    moho::UNIT_NoteShape(entity); // the old shape goes
    moho::CColPrimitiveBase* const old = entity.CollisionExtents;
    entity.CollisionExtents = replacement;
    ::operator delete(old);

    if (!entity.CollisionExtents) {
      entity.UpdateRect(static_cast<const moho::CColPrimitiveBase*>(nullptr));
      return;
    }

    entity.CollisionExtents->SetTransform(entity.mVarDat.mCurTransform);
    entity.UpdateRect(entity.CollisionExtents);
    RefreshCollisionBoundsSnapshot(entity);
  }

  [[nodiscard]] moho::math::Box3f BuildBlueprintCollisionBox(
    const moho::REntityBlueprint& blueprint
  )
  {
    moho::math::Box3f localBox{};
    localBox.Center[0] = blueprint.mCollisionOffsetX;
    localBox.Center[1] = blueprint.mCollisionOffsetY + blueprint.mSizeY * 0.5f;
    localBox.Center[2] = blueprint.mCollisionOffsetZ;

    localBox.Axis[0][0] = 1.0f;
    localBox.Axis[0][1] = 0.0f;
    localBox.Axis[0][2] = 0.0f;
    localBox.Axis[1][0] = 0.0f;
    localBox.Axis[1][1] = 1.0f;
    localBox.Axis[1][2] = 0.0f;
    localBox.Axis[2][0] = 0.0f;
    localBox.Axis[2][1] = 0.0f;
    localBox.Axis[2][2] = 1.0f;

    localBox.Extent[0] = blueprint.mSizeX * 0.5f;
    localBox.Extent[1] = blueprint.mSizeY * 0.5f;
    localBox.Extent[2] = blueprint.mSizeZ * 0.5f;
    return localBox;
  }

  [[nodiscard]] std::uint32_t ReadBlueprintCategoryBitIndex(
    const moho::REntityBlueprint* blueprint
  ) noexcept
  {
    return blueprint ? blueprint->mBlueprintOrdinal : 0u;
  }

  /**
   * Applies attach-link/local transform from `src` into `dst`, including
   * intrusive weak-chain rewire when attach owner changes.
   */
  void ApplyAttachInfo(
    moho::SEntAttachInfo& dst,
    const moho::SEntAttachInfo& src
  )
  {
    moho::WeakPtr<moho::Entity>& dstWeak = dst.TargetWeakLink();
    const moho::WeakPtr<moho::Entity>& srcWeak = src.TargetWeakLink();

    // `WeakPtr::operator=`: nothing when both already name one chain.
    dstWeak = srcWeak;

    dst.mParentBoneIndex = src.mParentBoneIndex;
    dst.mChildBoneIndex = src.mChildBoneIndex;
    dst.mRelativeTransform = src.mRelativeTransform;
  }

  /**
   * Solves owner-world transform from child-bone local transform and already composed parent-bone world transform. The
   * product then reduces exactly to `parent * conj(child)`.
   */
  [[nodiscard]] moho::VTransform SolveAttachedWorldTransformFromChildLocal(
    const moho::VTransform& childLocalTransform,
    const moho::VTransform& parentComposedTransform
  ) noexcept
  {
    moho::VTransform out{};
    out.orient_.w = 1.0f;
    out.orient_.x = 0.0f;
    out.orient_.y = 0.0f;
    out.orient_.z = 0.0f;
    out.pos_.x = 0.0f;
    out.pos_.y = 0.0f;
    out.pos_.z = 0.0f;

    const float parentW = parentComposedTransform.orient_.w;
    const float parentX = parentComposedTransform.orient_.x;
    const float parentY = parentComposedTransform.orient_.y;
    const float parentZ = parentComposedTransform.orient_.z;

    const float childW = childLocalTransform.orient_.w;
    const float childX = childLocalTransform.orient_.x;
    const float childY = childLocalTransform.orient_.y;
    const float childZ = childLocalTransform.orient_.z;

    // Float addition does not associate; a near-cancelling lane (a factory-held
    // unit's yaw/tilt residual) otherwise lands on a different tiny value.
    const float negChildX = platform::Minus(childX);
    const float negChildY = platform::Minus(childY);
    const float negChildZ = platform::Minus(childZ);
    const float outW = (((parentW * childW) + (parentX * childX)) + (parentY * childY)) + (parentZ * childZ);
    const float outX = (((parentY * negChildZ) + (parentW * negChildX)) + (parentX * childW)) + (parentZ * childY);
    const float outY = (((parentZ * negChildX) + (parentW * negChildY)) + (parentY * childW)) + (parentX * childZ);
    const float outZ = (((parentX * negChildY) + (parentW * negChildZ)) + (parentZ * childW)) + (parentY * childX);

    out.orient_.w = outW;
    out.orient_.x = outX;
    out.orient_.y = outY;
    out.orient_.z = outZ;

    const moho::math::Vector3f negChildPos{
      platform::Minus(childLocalTransform.pos_.x),
      platform::Minus(childLocalTransform.pos_.y),
      platform::Minus(childLocalTransform.pos_.z),
    };

    moho::math::Vector3f rotatedNegChildPos{};
    moho::MultQuadVec(&rotatedNegChildPos, &negChildPos, &out.orient_);
    out.pos_.x = rotatedNegChildPos.x + parentComposedTransform.pos_.x;
    out.pos_.y = rotatedNegChildPos.y + parentComposedTransform.pos_.y;
    out.pos_.z = rotatedNegChildPos.z + parentComposedTransform.pos_.z;
    return out;
  }
} // namespace

namespace moho
{

  /**
   * Returns the masked range magnitude for intel-bearing lanes and zero for
   * the non-range field lanes.
   */
  std::uint32_t EntityAttributes::GetRange(
    const EEntityAttribute attribute
  ) const noexcept
  {
    switch (attribute) {
    case ENTATTR_Vision:
      return vision & kEntityAttributeRangeMask;
    case ENTATTR_WaterVision:
      return waterVision & kEntityAttributeRangeMask;
    case ENTATTR_Radar:
      return radar & kEntityAttributeRangeMask;
    case ENTATTR_Sonar:
      return sonar & kEntityAttributeRangeMask;
    case ENTATTR_Omni:
      return omni & kEntityAttributeRangeMask;
    case ENTATTR_RadarStealthField:
    case ENTATTR_SonarStealthField:
    case ENTATTR_CloakField:
    case ENTATTR_Jammer:
    case ENTATTR_Spoof:
      return 0u;
    case ENTATTR_Cloak:
      return cloak & kEntityAttributeRangeMask;
    case ENTATTR_RadarStealth:
      return radarStealth & kEntityAttributeRangeMask;
    case ENTATTR_SonarStealth:
      return sonarStealth & kEntityAttributeRangeMask;
    }
    return 0u;
  }

  /**
   * Writes one high-bit enable flag into the selected range-bearing intel lane
   * while preserving its lower 31-bit radius payload.
   */
  void EntityAttributes::SetEnabled(
    const EEntityAttribute attribute,
    const bool enabled
  ) noexcept
  {
    const std::uint32_t enabledBit = enabled ? kEntityAttributeEnabledMask : 0u;

    switch (attribute) {
    case ENTATTR_Vision:
      vision = (vision & kEntityAttributeRangeMask) | enabledBit;
      return;
    case ENTATTR_WaterVision:
      waterVision = (waterVision & kEntityAttributeRangeMask) | enabledBit;
      return;
    case ENTATTR_Radar:
      radar = (radar & kEntityAttributeRangeMask) | enabledBit;
      return;
    case ENTATTR_Sonar:
      sonar = (sonar & kEntityAttributeRangeMask) | enabledBit;
      return;
    case ENTATTR_Omni:
      omni = (omni & kEntityAttributeRangeMask) | enabledBit;
      return;
    case ENTATTR_RadarStealthField:
    case ENTATTR_SonarStealthField:
    case ENTATTR_CloakField:
    case ENTATTR_Jammer:
    case ENTATTR_Spoof:
      return;
    case ENTATTR_Cloak:
      cloak = (cloak & kEntityAttributeRangeMask) | enabledBit;
      return;
    case ENTATTR_RadarStealth:
      radarStealth = (radarStealth & kEntityAttributeRangeMask) | enabledBit;
      return;
    case ENTATTR_SonarStealth:
      sonarStealth = (sonarStealth & kEntityAttributeRangeMask) | enabledBit;
      return;
    }
  }

  /**
   * Writes one new intel radius magnitude into the matching payload lane while
   * preserving the lane's sign bit. The non-radius field lanes are left alone.
   */
  void EntityAttributes::SetIntelRadius(
    const EEntityAttribute attribute,
    const int radius
  ) noexcept
  {
    const std::uint32_t newRadius = static_cast<std::uint32_t>(radius);

    switch (attribute) {
    case ENTATTR_Vision:
      vision = newRadius | (vision & kEntityAttributeEnabledMask);
      return;
    case ENTATTR_WaterVision:
      waterVision = newRadius | (waterVision & kEntityAttributeEnabledMask);
      return;
    case ENTATTR_Radar:
      radar = newRadius | (radar & kEntityAttributeEnabledMask);
      return;
    case ENTATTR_Sonar:
      sonar = newRadius | (sonar & kEntityAttributeEnabledMask);
      return;
    case ENTATTR_Omni:
      omni = newRadius | (omni & kEntityAttributeEnabledMask);
      return;
    case ENTATTR_RadarStealthField:
    case ENTATTR_SonarStealthField:
    case ENTATTR_CloakField:
    case ENTATTR_Jammer:
    case ENTATTR_Spoof:
      return;
    case ENTATTR_Cloak:
      cloak = newRadius | (cloak & kEntityAttributeEnabledMask);
      return;
    case ENTATTR_RadarStealth:
      radarStealth = newRadius | (radarStealth & kEntityAttributeEnabledMask);
      return;
    case ENTATTR_SonarStealth:
      sonarStealth = newRadius | (sonarStealth & kEntityAttributeEnabledMask);
      return;
    }
  }

  /**
   * Loads all eight intel payload lanes from archive storage in field order.
   */
  void EntityAttributes::MemberDeserialize(
    scfa::ReadArchive* const archive
  )
  {
    archive->ReadUInt(&vision);
    archive->ReadUInt(&waterVision);
    archive->ReadUInt(&radar);
    archive->ReadUInt(&sonar);
    archive->ReadUInt(&omni);
    archive->ReadUInt(&radarStealth);
    archive->ReadUInt(&sonarStealth);
    archive->ReadUInt(&cloak);
  }

  /**
   * Stores all eight intel payload lanes to archive storage in field order.
   */
  void EntityAttributes::MemberSerialize(
    scfa::WriteArchive* const archive
  ) const
  {
    archive->WriteUInt(vision);
    archive->WriteUInt(waterVision);
    archive->WriteUInt(radar);
    archive->WriteUInt(sonar);
    archive->WriteUInt(omni);
    archive->WriteUInt(radarStealth);
    archive->WriteUInt(sonarStealth);
    archive->WriteUInt(cloak);
  }

  /**
   * Seeds intel lanes from unit-blueprint intel radii, setting the enable
   * sign bit for non-zero ranges.
   */
  void EntityAttributes::Initialize(
    const RUnitBlueprint* const blueprint
  )
  {
    vision = EncodeIntelRangeLane(blueprint->Intel.VisionRadius);
    waterVision = EncodeIntelRangeLane(blueprint->Intel.WaterVisionRadius);
    radar = EncodeIntelRangeLane(blueprint->Intel.RadarRadius);
    sonar = EncodeIntelRangeLane(blueprint->Intel.SonarRadius);
    omni = EncodeIntelRangeLane(blueprint->Intel.OmniRadius);
    radarStealth = EncodeIntelRangeLane(blueprint->Intel.RadarStealthFieldRadius);
    sonarStealth = EncodeIntelRangeLane(blueprint->Intel.SonarStealthFieldRadius);
    cloak = EncodeIntelRangeLane(blueprint->Intel.CloakFieldRadius);
  }

  /**
   * Added in our engine implementation (sim_EntityPool, sim_EntityPools): see EntityPool and EntityMemoryManager. With
   * sim_EntityPools on, a size that has a slab pool comes from a 64 KB slab; everything else goes through EntityPool.
   */
  void* Entity::operator new(
    std::size_t size
  )
  {
    if (void* const block = EntityMemoryManager::Instance().TryAllocateSlab(size)) {
      return block;
    }
    return EntityPool::sInstance->Allocate(size);
  }

  void Entity::operator delete(
    void* ptr,
    std::size_t size
  ) noexcept
  {
    if (EntityMemoryManager::OwnsBlock(ptr)) {
      EntityMemoryManager::Instance().Deallocate(ptr, size);
      return;
    }
    EntityPool::sInstance->Dellocate(ptr, size);
  }

  /**
   * Returns cached reflection descriptor for Entity.
   */
  scfa::RType* Entity::GetClass() const
  {
    static scfa::RType* sEntityType = nullptr;
    if (!sEntityType) {
      sEntityType = scfa::LookupRType(typeid(Entity));
    }
    return sEntityType;
  }
  namespace
  {

  }

  /**
   * Reflection LOAD serializer, the exact mirror of `MemberSerialize`: reads every persisted lane back in the same
   * order, restoring each tracked pointer's OWNED/UNOWNED state.
   */
  void Entity::MemberDeserialize(
    scfa::ReadArchive* const archive
  )
  {
    SCFA_ASSERT(archive != nullptr);
    if (archive == nullptr) {
      return;
    }
#if SCFA_ARCH_64BIT
    NoteEntityColdChanged(); // sim_SyncEntityDelta: the loaded record goes out whole first
#endif

    const scfa::RRef owner{};

    // Through a real block: Entity's flat lanes need not have its spacing (see MemberSerialize).
    SSTIEntityConstantData constantData{};
    archive->Read(scfa::RTypeOf<SSTIEntityConstantData>(), &constantData, owner);
    id_ = static_cast<EntId>(constantData.mEntityId);
    BluePrint = constantData.mBlueprint;
    mTickCreated = constantData.mTickCreated;
    archive->Read(scfa::RTypeOf<CScriptObject>(), static_cast<CScriptObject*>(this), owner);
    archive->Read(scfa::CachedLookup<CTask>(CTask::sType), static_cast<CTask*>(this), owner);
    archive->Read(scfa::RTypeOf<SSTIEntityVariableData>(), &mVarDat, owner);

    // Owning army (UNOWNED).
    auto* army = static_cast<SimArmy*>(ArmyRef);
    (void)archive->ReadPointer(&army, &owner);
    ArmyRef = static_cast<CArmyImpl*>(army);

    archive->Read(scfa::RTypeOf<VTransform>(), &mPendingTransform, owner);

    (void)archive->ReadPointerOwned(&mPositionHistory, &owner);

    archive->ReadFloat(&mPendingVelocityScale);

    int lastTickProcessed = 0;
    archive->ReadInt(&lastTickProcessed);
    mLastTickProcessed = static_cast<std::uint32_t>(lastTickProcessed);

    (void)archive->ReadPointerOwned(&CollisionExtents, &owner);

    archive->Read(scfa::RTypeOf<fa::vector<Entity*>>(), &mAttachedEntities, owner);
    archive->Read(scfa::RTypeOf<SEntAttachInfo>(), &mAttachInfo, owner);

    bool queueRelinkBlocked = false;
    bool destroyQueued = false;
    bool onDestroyDispatched = false;
    archive->ReadBool(&queueRelinkBlocked);
    archive->ReadBool(&destroyQueued);
    archive->ReadBool(&onDestroyDispatched);
    mQueueRelinkBlocked = queueRelinkBlocked ? 1u : 0u;
    DestroyQueuedFlag = destroyQueued ? 1u : 0u;
    mOnDestroyDispatched = onDestroyDispatched ? 1u : 0u;

    archive->Read(scfa::RTypeOf<RResId>(), &mResId, owner);

    (void)archive->ReadPointerOwned(&mIntelManager, &owner);

    scfa::RType* const visibilityType = scfa::RTypeOf<EVisibilityMode>();
    archive->Read(visibilityType, &mVizToFocusPlayer, owner);
    archive->Read(visibilityType, &mVizToAllies, owner);
    archive->Read(visibilityType, &mVizToEnemies, owner);
    archive->Read(visibilityType, &mVizToNeutrals, owner);

    (void)archive->ReadPointerOwned(&mScroller, &owner);
    (void)archive->ReadPointerOwned(&mPhysBody, &owner);

    bool realtimeStatsEnabled = false;
    archive->ReadBool(&realtimeStatsEnabled);
    RealtimeStatsEnabled = realtimeStatsEnabled ? 1u : 0u;

    archive->ReadString(&mUniqueName);

    archive->Read(scfa::RTypeOf<EntitySetTemplate<Entity>>(), &mShooters, owner);
#if SCFA_ARCH_64BIT
    SetTaskHint(
      kHintShooters | kHintScroller | kHintAttached | kHintChildren
    ); // sim_HotHints and the like: anything loaded
#endif

    (void)archive->ReadPointerOwned(&mMotor, &owner);

    archive->Read(scfa::RTypeOf<moho::math::AxisAlignedBox3f>(), &mAABox, owner);

    // Added in our engine implementation (replay keyframes): Entity:GetPosition() returns this one
    // table and updates it in place, so Lua holding it keeps seeing the entity move.
    if (gSimExactArchive.load(std::memory_order_relaxed)) {
      archive->Read(scfa::LookupRType(typeid(LuaPlus::LuaObject)), &mLuaPositionCache, owner);
    }

    // The grid buckets are not saved; this puts the entity back in them.
    UpdateRect(CollisionExtents);
  }

  /**
   * Reflection SAVE serializer. Writes every persisted `Entity` lane to the archive in exact binary field order,
   * preserving each tracked pointer's original OWNED/UNOWNED state: 1.
   */
  void Entity::MemberSerialize(
    scfa::WriteArchive* const archive
  ) const
  {
    const scfa::RRef owner{};

    // Constant-data sub-object. The three lanes (id/blueprint/tick) are modeled
    // flat because they are referenced across the engine.
    const SSTIEntityConstantData constantData{static_cast<std::int32_t>(id_), BluePrint, mTickCreated};
    archive->Write(scfa::RTypeOf<SSTIEntityConstantData>(), &constantData, owner);

    // CScriptObject base subobject.
    archive->Write(scfa::RTypeOf<CScriptObject>(), static_cast<const CScriptObject*>(this), owner);

    // CTask base subobject.
    archive->Write(scfa::CachedLookup<CTask>(CTask::sType), static_cast<const CTask*>(this), owner);

    // Variable-data sub-object.
    archive->Write(scfa::RTypeOf<SSTIEntityVariableData>(), &mVarDat, owner);

    // Owning army pointer (UNOWNED). CArmyImpl derives from SimArmy.
    archive->WritePointer<moho::SimArmy>(static_cast<SimArmy*>(ArmyRef), scfa::TrackedPointerState::Unowned, owner);

    // Pending world transform, logically a VTransform payload.
    archive->Write(scfa::RTypeOf<VTransform>(), &mPendingTransform, owner);

    // Position-history pointer (OWNED).
    archive->WritePointer<moho::PositionHistory>(mPositionHistory, scfa::TrackedPointerState::Owned, owner);

    archive->WriteFloat(mPendingVelocityScale);
#if SCFA_ARCH_64BIT // sim_FallenTreeSleep
    archive->WriteInt(static_cast<int>(LastTickProcessed()));
#else
    archive->WriteInt(static_cast<int>(mLastTickProcessed));
#endif

    // Collision-primitive pointer (OWNED).
    archive->WritePointer<moho::CColPrimitiveBase>(CollisionExtents, scfa::TrackedPointerState::Owned, owner);

    // Attached-entity vector.
    archive->Write(scfa::RTypeOf<fa::vector<Entity*>>(), &mAttachedEntities, owner);

    // Attach-info payload.
    archive->Write(scfa::RTypeOf<SEntAttachInfo>(), &mAttachInfo, owner);

    archive->WriteBool(mQueueRelinkBlocked != 0u);
    archive->WriteBool(DestroyQueuedFlag != 0u);
    archive->WriteBool(mOnDestroyDispatched != 0u);

    // Resource id.
    archive->Write(scfa::RTypeOf<RResId>(), &mResId, owner);

    // Intel-manager pointer (OWNED).
    archive->WritePointer<moho::CIntel>(mIntelManager, scfa::TrackedPointerState::Owned, owner);

    // Four visibility-mode lanes.
    scfa::RType* const visibilityType = scfa::RTypeOf<EVisibilityMode>();
    archive->Write(visibilityType, &mVizToFocusPlayer, owner);
    archive->Write(visibilityType, &mVizToAllies, owner);
    archive->Write(visibilityType, &mVizToEnemies, owner);
    archive->Write(visibilityType, &mVizToNeutrals, owner);

    // Texture-scroller pointer (OWNED).
    archive->WritePointer<moho::CTextureScroller>(mScroller, scfa::TrackedPointerState::Owned, owner);

    // Physics-body pointer (OWNED).
    archive->WritePointer<moho::SPhysBody>(mPhysBody, scfa::TrackedPointerState::Owned, owner);

    archive->WriteBool(RealtimeStatsEnabled != 0u);
    archive->WriteString(const_cast<fa::string*>(&mUniqueName));

    // Shooter set: EntitySetBase IS-A EntitySetTemplate<Entity>.
    archive->Write(scfa::RTypeOf<EntitySetTemplate<Entity>>(), &mShooters, owner);

    // Motor pointer (OWNED).
    archive->WritePointer<moho::Motor>(mMotor, scfa::TrackedPointerState::Owned, owner);

    // Collision AABB: min/max modeled split, first field is min.
    archive->Write(scfa::RTypeOf<moho::math::AxisAlignedBox3f>(), &mAABox, owner);

    // Added in our engine implementation (replay keyframes): see
    // MemberDeserialize.
    if (gSimExactArchive.load(std::memory_order_relaxed)) {
      archive->Write(scfa::LookupRType(typeid(LuaPlus::LuaObject)), &mLuaPositionCache, owner);
    }
  }
  namespace
  {
    scfa::RType* PreregisterEntityPointerType()
    {
      static scfa::RPointerType<moho::Entity> sDescriptor;
      scfa::PreRegisterRType(typeid(moho::Entity*), &sDescriptor);
      return &sDescriptor;
    }
  } // namespace

  /**
   * On first call, pre-registers the static `RPointerType<Entity>` descriptor. After that, lazily caches the
   * `LookupRType(typeid(Entity*))` result in `sPointerType` and returns it.
   */
  scfa::RType* Entity::GetPointerType()
  {
    static const bool sOnceInit = (PreregisterEntityPointerType(), true);
    (void)sOnceInit;

    if (!sPointerType) {
      sPointerType = scfa::LookupRType(typeid(Entity*));
    }
    return sPointerType;
  }

  /**
   * Packs {this, GetClass()} as a reflection reference handle.
   */
  scfa::RRef Entity::GetDerivedObjectRef()
  {
    return scfa::MakeSelfRef(this);
  }

  /**
   * Saves construct payload (`Sim*`) as an unowned tracked-pointer lane.
   */
  void Entity::MemberSaveConstructArgs(
    scfa::WriteArchive& archive,
    const int,
    const scfa::RRef&,
    scfa::SerSaveConstructArgsResult& result
  )
  {
    archive.WritePointer(SimulationRef, scfa::TrackedPointerState::Unowned, scfa::RRef{});
    result.SetUnowned(0u);
  }

  /**
   * Reads construct payload (`Sim*`) and allocates one `Entity` with
   * default entity collision-bucket flags (`0x800`).
   */
  void Entity::MemberConstruct(
    scfa::ReadArchive& archive,
    const int,
    const scfa::RRef&,
    scfa::SerConstructResult& result
  )
  {
    Sim* sim = nullptr;
    const scfa::RRef owner{};
    archive.ReadPointer(&sim, &owner);
    result.SetUnowned(scfa::MakeRRef(new Entity(sim, 0x800u)), 0u);
  }

  /**
   * Releases entity id ownership, tears down runtime-owned collision/intel/ attach helper lanes, and unlinks local
   * intrusive nodes before base/member destructor lanes run.
   */
  Entity::~Entity()
  {
#if SCFA_SERVER_MODE
    scfa::remote::ForgetUnderlayPath(static_cast<std::uint32_t>(id_));
#endif
    if (SimulationRef != nullptr && SimulationRef->mEntityDB != nullptr) {
      (void)SimulationRef->mEntityDB->ReleaseId(static_cast<std::uint32_t>(id_));
    }
    CEffectSteps::EntityGone(SimulationRef, this); // Added in our engine implementation (sim_EffectStepsTarget)

    delete mMotor;
    mMotor = nullptr;

    // Binary lane explicitly tears down the cached Lua position object before
    // remaining runtime-owned members.
    mLuaPositionCache = LuaPlus::LuaObject{};

    mShooters.Clear();
    mUniqueName = fa::string{};

    delete mPhysBody;
    mPhysBody = nullptr;

    delete mScroller;
    mScroller = nullptr;

    delete mIntelManager;
    mIntelManager = nullptr;

    if (Entity* const parent = mAttachInfo.GetAttachTargetEntity(); parent != nullptr) {
      fa::vector<Entity*>& siblings = parent->GetAttachedEntities();
      for (Entity** it = siblings.begin(); it != siblings.end(); ++it) {
        if (*it == this) {
          siblings.erase(it);
          break;
        }
      }
    }

    mAttachInfo.TargetWeakLink().UnlinkFromOwnerChain();
    mAttachInfo = SEntAttachInfo();
    mAttachedEntities.clear();

    ::operator delete(CollisionExtents);
    CollisionExtents = nullptr;

    delete mPositionHistory;
    mPositionHistory = nullptr;

    UnlinkDirty(); // Added in our engine implementation (sim_DirtyEntityOrder): the array too

    // mVarDat's member destructor releases the attachment vector and shared
    // resources, before the base destructors below.

    // Leaving Sim::mCoordEntities is the dirty-list base's own `~TDatListItem`,
    // after InstanceCounter<Entity>'s -1 and ~CTask. `mShooters` leaves the
    // entity DB's set ring the same way, as a member (then its unlink).

    // The collision shape leaves the grid in ~CollisionShapeBase, which runs
    // after this body and ~CTask.
  }

  /**
   * Initializes Entity storage for serializer-owned construction paths and
   * links the entity node into `Sim::mCoordEntities`.
   */
  Entity::Entity(
    Sim* sim,
    const std::uint32_t collisionBucketFlags
  )
    : CollisionShape<Entity>(ResolveEntityCollisionGrid(sim), collisionBucketFlags)
    , CTask(nullptr, false)
  {
    RealtimeStatsEnabled = 0u;

    id_ = static_cast<EntId>(moho::ToRaw(moho::EEntityIdSentinel::Invalid));
    BluePrint = nullptr;
    mTickCreated = 0u;

    // Is `mVarDat`, and its own constructor writes every default this
    // body used to write by hand -- the unit scale, the 1.0f interpolation and
    // fraction-complete lanes, the invalid attachment-parent sentinel, the
    // inline auxiliary-id vector, `MapPlayableRect` and the zeroed intel lanes.

    SimulationRef = sim;
    ArmyRef = nullptr;

    mPositionHistory = nullptr;
    mPendingVelocityScale = 0.0f;
    mLastTickProcessed = 0u;
    CollisionExtents = nullptr;

    mAttachedEntities.clear();

    mQueueRelinkBlocked = 0u;
    DestroyQueuedFlag = 0u;
    mOnDestroyDispatched = 0u;
    mIntelManager = nullptr;
    mVizToFocusPlayer = 2;
    mVizToAllies = 2;
    mVizToEnemies = 2;
    mVizToNeutrals = 2;
    mInterfaceCreated = 0u;
    mScroller = nullptr;
    mPhysBody = nullptr;
    mAABox.Min = {0.0f, 0.0f, 0.0f};
    mAABox.Max = {0.0f, 0.0f, 0.0f};
    mMotor = nullptr;

    if (sim != nullptr) {
      LinkDirty(*sim);
    }
  }

  /**
   * Initializes the entity's base state, applies the caller's collision bucket flags, and finalizes ownership through
   * `StandardInit`. `CTask`'s constructor pushes onto a thread only when it is given one.
   */
  Entity::Entity(
    Sim* sim,
    const EntId entityId,
    const std::uint32_t collisionBucketFlags
  )
    : CollisionShape<Entity>(ResolveEntityCollisionGrid(sim), collisionBucketFlags)
    , CTask(nullptr, false)
  {
    RealtimeStatsEnabled = 0u;

    id_ = static_cast<EntId>(moho::ToRaw(moho::EEntityIdSentinel::Invalid));
    BluePrint = nullptr;
    mTickCreated = 0u;

    // Is `mVarDat`, and its own constructor writes every default this
    // body used to write by hand -- the unit scale, the 1.0f interpolation and
    // fraction-complete lanes, the invalid attachment-parent sentinel, the
    // inline auxiliary-id vector, `MapPlayableRect` and the zeroed intel lanes.

    SimulationRef = nullptr;
    ArmyRef = nullptr;

    mPositionHistory = nullptr;
    mPendingVelocityScale = 1.0f;
    mLastTickProcessed = 0u;
    CollisionExtents = nullptr;

    mQueueRelinkBlocked = 0u;
    DestroyQueuedFlag = 0u;
    mOnDestroyDispatched = 0u;
    mIntelManager = nullptr;
    mVizToFocusPlayer = 2;
    mVizToAllies = 2;
    mVizToEnemies = 4;
    mVizToNeutrals = 2;
    mInterfaceCreated = 0u;
    mScroller = nullptr;
    mPhysBody = nullptr;
    mAABox.Min = {0.0f, 0.0f, 0.0f};
    mAABox.Max = {0.0f, 0.0f, 0.0f};
    mMotor = nullptr;

    StandardInit(sim, entityId);
  }

  /**
   * Initializes Entity base state blocks, binds script object from blueprint module,
   * seeds collision/grid metadata, and dispatches `StandardInit`.
   */
  Entity::Entity(
    REntityBlueprint* blueprint,
    Sim* sim,
    const EntId entityId,
    const std::uint32_t collisionBucketFlags
  )
    : CollisionShape<Entity>(ResolveEntityCollisionGrid(sim), collisionBucketFlags)
    , CTask(nullptr, false)
  {
    RealtimeStatsEnabled = 0u;

    LuaPlus::LuaObject arg1{};
    LuaPlus::LuaObject arg2{};
    LuaPlus::LuaObject arg3{};
    LuaPlus::LuaObject scriptFactory = ResolveBlueprintScriptFactory(sim, blueprint);
    CreateLuaObject(scriptFactory, arg1, arg2, arg3);

    id_ = static_cast<EntId>(moho::ToRaw(moho::EEntityIdSentinel::Invalid));
    BluePrint = nullptr;
    mTickCreated = 0u;

    // Is `mVarDat`, and its own constructor writes every default this
    // body used to write by hand -- the unit scale, the 1.0f interpolation and
    // fraction-complete lanes, the invalid attachment-parent sentinel, the
    // inline auxiliary-id vector, `MapPlayableRect` and the zeroed intel lanes.

    SimulationRef = nullptr;
    ArmyRef = nullptr;

    mPositionHistory = nullptr;
    mPendingVelocityScale = 1.0f;
    mLastTickProcessed = 0u;
    CollisionExtents = nullptr;

    mQueueRelinkBlocked = 0u;
    DestroyQueuedFlag = 0u;
    mOnDestroyDispatched = 0u;
    mIntelManager = nullptr;
    mVizToFocusPlayer = 2;
    mVizToAllies = 2;
    mVizToEnemies = 4;
    mVizToNeutrals = 2;
    mInterfaceCreated = 0u;
    mScroller = nullptr;
    mPhysBody = nullptr;
    mAABox.Min = {0.0f, 0.0f, 0.0f};
    mAABox.Max = {0.0f, 0.0f, 0.0f};
    mMotor = nullptr;

    BluePrint = blueprint;
    StandardInit(sim, entityId);
  }

  /**
   * Initializes Entity base state for Lua-side spawned entities, applies the
   * default collision bucket mask `0x800`, then binds the provided Lua object.
   */
  Entity::Entity(
    const LuaPlus::LuaObject& luaObject,
    Sim* sim,
    const EntId entityId
  )
    : CollisionShape<Entity>(ResolveEntityCollisionGrid(sim), 0x800u)
    , CTask(nullptr, false)
  {
    RealtimeStatsEnabled = 0u;

    id_ = static_cast<EntId>(moho::ToRaw(moho::EEntityIdSentinel::Invalid));
    BluePrint = nullptr;
    mTickCreated = 0u;

    // Is `mVarDat`, and its own constructor writes every default this
    // body used to write by hand -- the unit scale, the 1.0f interpolation and
    // fraction-complete lanes, the invalid attachment-parent sentinel, the
    // inline auxiliary-id vector, `MapPlayableRect` and the zeroed intel lanes.

    SimulationRef = nullptr;
    ArmyRef = nullptr;

    mPositionHistory = nullptr;
    mPendingVelocityScale = 1.0f;
    mLastTickProcessed = 0u;
    CollisionExtents = nullptr;

    mQueueRelinkBlocked = 0u;
    DestroyQueuedFlag = 0u;
    mOnDestroyDispatched = 0u;
    mIntelManager = nullptr;
    mVizToFocusPlayer = 2;
    mVizToAllies = 2;
    mVizToEnemies = 4;
    mVizToNeutrals = 2;
    mInterfaceCreated = 0u;
    mScroller = nullptr;
    mPhysBody = nullptr;
    mAABox.Min = {0.0f, 0.0f, 0.0f};
    mAABox.Max = {0.0f, 0.0f, 0.0f};
    mMotor = nullptr;

    StandardInit(sim, entityId);
    SetLuaObject(luaObject);
  }

  /**
   * Applies runtime identity ownership (sim/army/id), initializes interface/visibility
   * defaults, registers entity in sim db/lists, and initializes collision shape.
   */
  void Entity::StandardInit(
    Sim* sim,
    const EntId entityId
  )
  {
    SimulationRef = sim;
    ArmyRef = ResolveEntityArmyFromEntityId(sim, entityId);
    id_ = entityId;
    mTickCreated = sim ? sim->mCurTick : 0u;

    mVarDat.mIsDead = 0u;
    mVarDat.mLayerMask = LAYER_None;
    mPendingVelocityScale = 1.0f;
    mLastTickProcessed = 0u;
    mQueueRelinkBlocked = 0u;
    DestroyQueuedFlag = 0u;
    mOnDestroyDispatched = 0u;
    mScroller = nullptr;
    mPhysBody = nullptr;
    mInterfaceCreated = 0u;

    mVizToFocusPlayer = 2;
    mVizToAllies = 2;
    mVizToEnemies = 4;
    mVizToNeutrals = 2;

    // `std::map_EntId_Entity::find(&node, sim->mEntityDB, &id); node->second = this;`
    // -- the id node was inserted (null payload) by `EntityDB::DoReserveId`.
    sim->mEntityDB->StoreEntity(static_cast<std::uint32_t>(entityId), this);

    // This is what makes an entity run at all. Without it nothing ever calls
    // Entity::Execute, so TaskTick/MotionTick never run and no unit is
    // simulated.
    if (sim != nullptr) {
      (void)CTask::CreateTaskThread(static_cast<CTask*>(this), &sim->mTaskStageA, false);
    }

    RevertCollisionShape();

    if (SimulationRef) {
      LinkDirty(*SimulationRef);
    }

    // Unique name = blueprint id, then "(%s)" of the blueprint label
    // when it is non-empty, then "-%d" of the entity id's low 16 bits. No
    // blueprint -> "".
    if (BluePrint != nullptr) {
      const char* const blueprintId = BluePrint->mBlueprintId.c_str();
      mUniqueName.assign(blueprintId, std::strlen(blueprintId));
      if (!BluePrint->mDescription.empty()) {
        mUniqueName += scfa::STR_Printf("(%s)", BluePrint->mDescription.c_str());
      }
      mUniqueName +=
        scfa::STR_Printf("-%d", static_cast<int>(static_cast<std::uint16_t>(static_cast<std::uint32_t>(entityId))));
    } else {
      mUniqueName.assign("", 0);
    }
  }

  /**
   * Chooses initial simulation layer from footprint occupancy, category hints,
   * map water elevation and terrain elevation at spawn coordinates.
   */
  ELayer Entity::GetStartingLayer(
    const moho::math::Vector3f& worldPos,
    const ELayer desiredLayer
  ) const
  {
    const SFootprint& footprint = GetFootprint();

    // `(pos.x - SizeX*0.5, pos.z - SizeZ*0.5)` (the `SFootprint::ToCellPos`
    // computation, inlined), then `OCCUPY_FootprintFits(*sim->mOGrid, cell,
    // footprint, -1)` -- the live occupancy test against the terrain/water
    // bit arrays, not the footprint's static caps.
    const SOCellPos originCell = footprint.ToCellPos(worldPos);
    const std::uint8_t occupancyMask =
      std::to_underlying(OCCUPY_FootprintFits(*SimulationRef->mOGrid, originCell, footprint, EOccupancyCaps::OC_ANY));

    const bool isExperimental = IsInCategory("EXPERIMENTAL");
    const bool isBeacon = IsInCategory("FERRYBEACON");

    const std::uint8_t desiredMaskBit = LayerToOccupancyBit(desiredLayer);
    if ((occupancyMask & desiredMaskBit) != 0u) {
      return desiredLayer;
    }

    if ((occupancyMask & std::to_underlying(EOccupancyCaps::OC_AIR)) != 0u) {
      return isExperimental ? LAYER_Land : LAYER_Air;
    }

    const STIMap* const mapData = SimulationRef->mMapData;
    const float waterElevation =
      mapData->GetWaterElevationAt(worldPos.x, worldPos.z); // Added in our engine implementation: per position
    // `CHeightField::GetElevation(x, z)` on the map's height field.
    const float terrainElevation = mapData->GetHeightField()->GetElevation(worldPos.x, worldPos.z);

    // `fcompi` + `jbe` -- unordered also takes the Land exit.
    if (!(waterElevation > terrainElevation)) {
      return LAYER_Land;
    }

    if (HasOccupancyBit(footprint.mOccupancyCaps, std::to_underlying(EOccupancyCaps::OC_SUB)) && !isExperimental) {
      return LAYER_Sub;
    }

    if (HasOccupancyBit(footprint.mOccupancyCaps, std::to_underlying(EOccupancyCaps::OC_WATER)) || isBeacon) {
      return LAYER_Water;
    }

    return LAYER_Seabed;
  }

  /**
   * Names this entity in script-error warnings as `Entity <blueprintId> at <address>` (`%08x` of `this`); a
   * blueprint-less entity prints an empty id.
   */
  fa::string Entity::GetErrorDescription()
  {
    return scfa::STR_Printf("Entity %s at %p", GetBlueprintId(), static_cast<const void*>(this));
  }

  Unit* Entity::IsUnit()
  {
    return nullptr;
  }

  Prop* Entity::IsProp()
  {
    return nullptr;
  }

  Projectile* Entity::IsProjectile()
  {
    return nullptr;
  }

  ReconBlip* Entity::IsReconBlip()
  {
    return nullptr;
  }

  CollisionBeamEntity* Entity::IsCollisionBeam()
  {
    return nullptr;
  }

  Shield* Entity::IsShield()
  {
    return nullptr;
  }

  /**
   * Resolves the mesh resource's skeleton and returns its bone count, or 0 when either is absent. The bone vector
   * belongs to `CAniSkel`, reached through `RScmResource::GetSkeleton`.
   */
  int Entity::GetBoneCount() const
  {
    auto* const scmResource = mVarDat.mScmResource.get();
    if (scmResource == nullptr) {
      return 0;
    }

    const std::shared_ptr<const CAniSkel> skeleton = scmResource->GetSkeleton();
    const CAniSkel* const skel = skeleton.get();
    if (skel == nullptr) {
      return 0;
    }

    return static_cast<int>(skel->mBones.size());
  }

  /**
   * Resolves one bone index through the current mesh skeleton and returns the
   * bone-name pointer, or null when the mesh/skeleton lane is unavailable.
   */
  const char* Entity::GetBoneName(
    const std::uint32_t boneIndex
  ) const
  {
    auto* const scmResource = mVarDat.mScmResource.get();
    if (scmResource == nullptr) {
      return nullptr;
    }

    const std::shared_ptr<const CAniSkel> skeleton = scmResource->GetSkeleton();
    const CAniSkel* const skel = skeleton.get();
    if (skel == nullptr) {
      return nullptr;
    }

    const SAniSkelBone* const bone = skel->GetBone(boneIndex);
    return (bone != nullptr) ? bone->mBoneName : nullptr;
  }

  /**
   * Returns this entity's mesh resource.
   */
  std::shared_ptr<RScmResource> Entity::GetMesh() const
  {
    return mVarDat.mScmResource;
  }

  /**
   * Tests this entity's current transform position against simulation map
   * bounds with caller-selected whole-map border semantics.
   */
  bool Entity::IsInBounds(
    const bool wholeMap,
    const float border
  ) const
  {
    return SimulationRef->mMapData->IsWithin(mVarDat.mCurTransform.pos_, border, wholeMap);
  }

  /**
   * Returns the owning army id when present, otherwise `-1`.
   */
  int Entity::GetArmyIndex() const
  {
    return (ArmyRef != nullptr) ? ArmyRef->mConstDat.mArmyIndex : -1;
  }

  /**
   * Resolves one bone-name token through the current SCM skeleton, returning
   * `-1` when the mesh/skeleton lane is missing.
   */
  int Entity::ResolveBoneIndex(
    const char* const boneName
  ) const
  {
    auto* const scmResource = mVarDat.mScmResource.get();
    if (scmResource == nullptr) {
      return -1;
    }

    const std::shared_ptr<const CAniSkel> skeleton = scmResource->GetSkeleton();
    const CAniSkel* const skel = skeleton.get();
    if (skel == nullptr) {
      return -1;
    }

    return skel->FindBoneIndex(boneName);
  }

  bool Entity::IsBeingBuilt() const
  {
    return mVarDat.mIsBeingBuilt != 0u;
  }

  /**
   * Updates visibility + interface sync state and clears dirty-sync marker.
   */
  void Entity::Sync(
    SSyncData* syncData
  )
  {
    UpdateVisibility();

    if (mOnDestroyDispatched != 0u || mVarDat.mVisibilityHidden == 0u) {
      if (mInterfaceCreated != 0u) {
        DestroyInterface(syncData);
      }
    } else {
      if (mInterfaceCreated == 0u) {
        CreateInterface(syncData);
      }
      SyncInterface(syncData);
    }

    mVarDat.mRequestRefreshUI = 0u;

    if (mQueueRelinkBlocked == 0u) {
      UnlinkDirty();
    }
  }

  /**
   * Resolves mesh resource id (or explicit placeholder) and updates mesh binding. When `meshResId.name` is empty,
   * releases the existing mesh shared-resource lane and clears the mesh blueprint slot.
   */
  void Entity::SetMesh(
    const RResId& meshResId,
    RMeshBlueprint* const explicitPlaceholder,
    const bool allowExplicitPlaceholder
  )
  {
    static_cast<void>(allowExplicitPlaceholder);

#if SCFA_ARCH_64BIT
    NoteEntityColdChanged(); // sim_SyncEntityDelta
#endif
    if (meshResId.name.empty()) {
      mVarDat.mScmResource.reset();
      mVarDat.mMeshBlueprint = nullptr;
      return;
    }

    RMeshBlueprint* const meshBlueprint = SimulationRef->mRules->GetMeshBlueprint(meshResId);
    if (meshBlueprint == nullptr) {
      return;
    }

    mVarDat.mScmResource = meshBlueprint->GetMesh();

    if (mVarDat.mScmResource.get() != nullptr) {
      mVarDat.mMeshBlueprint = meshBlueprint;
      return;
    }

    if (explicitPlaceholder != nullptr) {
      mVarDat.mScmResource = explicitPlaceholder->GetMesh();

      if (mVarDat.mScmResource.get() != nullptr) {
        mVarDat.mMeshBlueprint = explicitPlaceholder;
        return;
      }

      scfa::Warnf("Could not load ExplicitPlaceholder %s", explicitPlaceholder->mBlueprintId.raw_data_unsafe());
      return;
    }

    scfa::Warnf("Could not load mesh for blueprint %s", meshResId.name.raw_data_unsafe());
  }

  /**
   * Creates the entity's texture scroller on first use, then installs `definition` on it. Every `Entity:Add*Scroller` /
   * `RemoveScroller` Lua binding inlines this whole body, after reading its arguments.
   */
  void Entity::ChangeScroller(
    const SScroller& definition
  )
  {
    if (mScroller == nullptr) {
      delete std::exchange(mScroller, new CTextureScroller(this));
    }
#if SCFA_ARCH_64BIT
    SetTaskHint(kHintScroller); // sim_TaskTickHint
#endif

    mScroller->SetScroller(definition);
  }

  /**
   * Collapses scroll motion by snapping current lane to previous lane.
   */
  void Entity::StopScroll()
  {
    mVarDat.mScrollBeatEnd = mVarDat.mScrollBeatStart;
  }

  float Entity::GetUniformScale() const
  {
    return 1.0f;
  }

  /**
   * Returns frame velocity from current/previous positions scaled by mVelocityScale.
   */
  moho::math::Vector3f Entity::GetVelocity() const
  {
    moho::math::Vector3f velocity{};
    velocity.x = (mVarDat.mCurTransform.pos_.x - mVarDat.mLastTransform.pos_.x) * mVarDat.mCurImpactValue;
    velocity.y = (mVarDat.mCurTransform.pos_.y - mVarDat.mLastTransform.pos_.y) * mVarDat.mCurImpactValue;
    velocity.z = (mVarDat.mCurTransform.pos_.z - mVarDat.mLastTransform.pos_.z) * mVarDat.mCurImpactValue;
    return velocity;
  }

  bool Entity::IsMobile() const
  {
    return true;
  }

#if SCFA_ARCH_64BIT // sim_FallenTreeSleep
  void Entity::SleepUntilInput() noexcept
  {
    if ((!sim_TaskSleep && !sim_TaskSleepCheck) || mOwnerThread == nullptr) {
      return;
    }
    TaskSleepRequest(mOwnerThread);
    // The sim's tick and the stage's walk go up together: from here the walks tell how far the tick would be.
    mLastTickProcessed -= mOwnerThread->mStage->mWalkCount;
    std::atomic_ref<std::uint8_t>(mShootersHint).fetch_or(kHintAsleep, std::memory_order_relaxed);
  }

  std::uint32_t Entity::LastTickProcessed() const noexcept
  {
    const std::uint8_t hints =
      std::atomic_ref<std::uint8_t>(const_cast<Entity*>(this)->mShootersHint).load(std::memory_order_relaxed);
    if ((hints & kHintAsleep) == 0u || mOwnerThread == nullptr) {
      return mLastTickProcessed;
    }
    return mLastTickProcessed + mOwnerThread->mStage->LastWalkPast(mOwnerThread);
  }

  [[gnu::noinline]] void Entity::WakeFromSleep() noexcept
  {
    mLastTickProcessed = LastTickProcessed();
    ClearTaskHint(kHintAsleep);
    TaskSleepWake(mOwnerThread);
  }

  /**
   * The first tick after a sleep. In check mode every tick of a sleeper comes here, and finds what nobody woke it for.
   */
  [[gnu::noinline]] static void EndSleepAtTick(
    Entity& entity
  ) noexcept
  {
    if ((entity.mShootersHint & Entity::kHintAsleep) == 0u) {
      return; // sim_TaskTickHint is off
    }
    CTaskThread* const thread = entity.mOwnerThread;
    const bool checked = thread->mCheckAsleep;
    // This walk is at its place, but the tick it stands for has only begun.
    entity.mLastTickProcessed += thread->mStage->mWalkCount - 1u;
    entity.ClearTaskHint(Entity::kHintAsleep);
    thread->mCheckAsleep = false;
    if (!checked || (TREE_StaysDown(entity) && entity.mLastTickProcessed + 1u == entity.SimulationRef->mCurTick)) {
      return;
    }
    if (++TREE_MissedWakes() <= 20u) {
      scfa::Warnf(
        "TASKSLEEP-CHECK: fallen tree 0x%08x has something to do without a wake (tick %u after %u)",
        static_cast<unsigned>(entity.id_),
        static_cast<unsigned>(entity.SimulationRef->mCurTick),
        static_cast<unsigned>(entity.mLastTickProcessed)
      );
    }
  }
#endif

  /**
   * The original secondary vtable invokes TaskTick directly through the CTask
   * subobject.
   */
  int Entity::Execute()
  {
    return TaskTick();
  }

  /**
   * Ticks texture-scroller runtime, advances attach-follow pending transform,
   * updates last-processed tick, prunes invalid shooters, then executes motion.
   */
  int Entity::TaskTick()
  {
#if SCFA_ARCH_64BIT
    if (tUnitTicksAhead != EUnitTicksAhead::Off) [[unlikely]] {
      if (int result = 0; UNIT_TickAhead(*this, result)) {
        return result;
      }
    }
    // sim_TaskTickHint: the scroller and the attachment target (a line each) are read only when a bit says the entity
    // may have one; a bit seen empty is cleared.
    const bool taskHints = sim_TaskTickHint;
    const std::uint8_t hints =
      taskHints ? std::atomic_ref<std::uint8_t>(mShootersHint).load(std::memory_order_relaxed) : std::uint8_t{0xFFu};
    if ((hints & kHintAsleep) != 0u) [[unlikely]] {
      EndSleepAtTick(*this); // sim_FallenTreeSleep
    }
#else
    constexpr bool taskHints = false;
    constexpr std::uint8_t hints = 0xFFu;
#endif
    if ((hints & 2u) != 0u) {
      if (CTextureScroller* const scroller = mScroller; scroller != nullptr) {
        scroller->Tick();
      } else if (taskHints) {
#if SCFA_ARCH_64BIT // sim_TaskTickHint
        ClearTaskHint(kHintScroller);
#endif
      }
    }

    if ((hints & 4u) != 0u) {
      if (Entity* const attachTarget = mAttachInfo.GetAttachTargetEntity(); attachTarget != nullptr) {
        if (attachTarget->mLastTickProcessed == mLastTickProcessed) {
          return -4;
        }

        const VTransform attachedTransform = CalculateAttachedTransform();
        SetPendingTransform(attachedTransform, 1.0f);
      } else if (taskHints) {
#if SCFA_ARCH_64BIT // sim_TaskTickHint
        std::atomic_ref<std::uint8_t>(mShootersHint)
          .fetch_and(static_cast<std::uint8_t>(~kHintAttached), std::memory_order_seq_cst);
        if (mAttachInfo.GetAttachTargetEntity() != nullptr) {
          SetTaskHint(kHintAttached); // attached meanwhile: keep the bit (the next tick follows it)
        }
#endif
      }
    }

    mLastTickProcessed = SimulationRef->mCurTick;
#if SCFA_ARCH_64BIT
    // sim_HotHints: no shooter was added since the set was last seen empty, so the prune walk has nothing to do.
    if (!sim_HotHints || (hints & kHintShooters) != 0u || !taskHints) {
      ProcessEntitiesShootingAtMe();
      if (mShooters.mVec.begin() == mShooters.mVec.end()) {
        ClearTaskHint(kHintShooters);
      }
    }
#else
    ProcessEntitiesShootingAtMe();
#endif
    return MotionTick();
  }

  /**
   * this body; Unit and CollisionBeamEntity override it. Returns one bone's world transform: - `boneIndex >= 0`: the
   * bone's entity-space transform from the virtual `GetBoneLocalTransform` (slot 19).
   */
  VTransform Entity::GetBoneWorldTransform(
    const int boneIndex
  ) const
  {
    const VTransform& curTransform = mVarDat.mCurTransform;
    if (boneIndex >= 0) {
      return VTransform::Compose(GetBoneLocalTransform(boneIndex), curTransform);
    }

    if (boneIndex == -1 && BluePrint != nullptr) {
      const moho::math::Vector3f localAnchor{
        BluePrint->mCollisionOffsetX,
        BluePrint->mCollisionOffsetY + BluePrint->mSizeY * 0.5f,
        BluePrint->mCollisionOffsetZ,
      };
      const moho::math::Vector3f rotatedAnchor = RotateVectorByQuaternion(curTransform.orient_, localAnchor);

      VTransform anchorTransform = curTransform;
      anchorTransform.pos_.x += rotatedAnchor.x;
      anchorTransform.pos_.y += rotatedAnchor.y;
      anchorTransform.pos_.z += rotatedAnchor.z;
      return anchorTransform;
    }

    return curTransform;
  }

  /**
   * `GetBoneWorldTransform`'s `boneIndex >= 0` dispatch reaches for Entity, Prop, Projectile, ReconBlip and Shield.
   * Unit and CollisionBeamEntity override it.
   */
  VTransform Entity::GetBoneLocalTransform(
    const int boneIndex
  ) const
  {
    return ENTITY_BoneLocalTransform(mVarDat.mScmResource.get(), mVarDat.mScale, BluePrint, boneIndex);
  }

  VTransform ENTITY_BoneLocalTransform(
    RScmResource* const mesh,
    const moho::math::Vector3f& scale,
    const REntityBlueprint* const blueprint,
    const int boneIndex
  )
  {
    if (boneIndex >= 0) {
      if (RScmResource* const scmResource = mesh; scmResource != nullptr) {
        const CAniSkel* const skeleton = scmResource->GetSkeleton().get();
        if (skeleton != nullptr) {
          const SAniSkelBone* const bone = skeleton->GetBone(static_cast<std::uint32_t>(boneIndex));
          if (bone != nullptr) {
            VTransform boneTransform = bone->mBoneTransform.Inverse();
            boneTransform.pos_.x *= scale.x;
            boneTransform.pos_.y *= scale.y;
            boneTransform.pos_.z *= scale.z;
            return boneTransform;
          }
        }
      }
    }

    VTransform result{};
    if (boneIndex == -1 && blueprint != nullptr) {
      result.pos_.x = blueprint->mCollisionOffsetX;
      result.pos_.y = blueprint->mCollisionOffsetY + blueprint->mSizeY * 0.5f;
      result.pos_.z = blueprint->mCollisionOffsetZ;
    }

    return result;
  }

  /**
   * Calculates entity world transform that satisfies current attach-relative
   * payload against parent/child bone transforms.
   */
  VTransform Entity::CalculateAttachedTransform()
  {
    const VTransform childLocalTransform = GetBoneLocalTransform(mAttachInfo.mChildBoneIndex);
    Entity* const parentEntity = mAttachInfo.GetAttachTargetEntity();
    if (parentEntity == nullptr) {
      return {};
    }

    const VTransform parentBoneTransform = parentEntity->GetBoneWorldTransform(mAttachInfo.mParentBoneIndex);
    const VTransform parentComposedTransform = VTransform::Compose(mAttachInfo.mRelativeTransform, parentBoneTransform);
    VTransform attachedTransform =
      SolveAttachedWorldTransformFromChildLocal(childLocalTransform, parentComposedTransform);
    NormalizeQuatInPlace(&attachedTransform.orient_);
    return attachedTransform;
  }

  /**
   * Inserts one shooter entry into this entity's shooter ownership set when
   * the shooter pointer is non-null.
   */
  void Entity::AddShooter(
    Entity* const shooter
  )
  {
    if (shooter == nullptr) {
      return;
    }

    (void)mShooters.Add(shooter);
#if SCFA_ARCH_64BIT
    SetTaskHint(kHintShooters); // sim_HotHints
#endif
  }

  /**
   * Removes `shooter` from this entity's shooter set -- the mirror of `AddShooter`. The set that shrinks is `this`'s.
   * The previous body removed `this` from the argument's set instead.
   */
  void Entity::RemoveShooter(
    Entity* const shooter
  )
  {
    if (shooter == nullptr) {
      return;
    }

    (void)mShooters.Remove(shooter);
    UNIT_NoteOwnInput(*this);
  }

  /**
   * Returns the shooter set size from the contiguous pointer lane.
   */
  int Entity::GetNumShooters() const
  {
    return static_cast<int>(mShooters.mVec.end() - mShooters.mVec.begin());
  }

  /**
   * Removes null/destroyed/dead shooter entries from the shooter container.
   */
#if SCFA_ARCH_64BIT
  bool sim_HotHints = true;
  TConVar<bool> gTConVar_sim_HotHints(
    "sim_HotHints",
    "64-bit: per-step checks of a unit's shooter set, guarded-by set and reclaim/capture flags read hint bytes on a "
    "line every walk reads anyway, and skip the other line while the hint says there is nothing to do (same sim).",
    &sim_HotHints
  );

  bool sim_SyncAttachHint = true;
  TConVar<bool> gTConVar_sim_SyncAttachHint(
    "sim_SyncAttachHint",
    "64-bit, with sim_TaskTickHint: an entity's sync record reads its attachment target, attached entities and "
    "attachment ids only when hint bits say it may be attached or may have children (same packet).",
    &sim_SyncAttachHint
  );

  bool sim_TaskTickHint = true;
  TConVar<bool> gTConVar_sim_TaskTickHint(
    "sim_TaskTickHint",
    "64-bit: an entity's task tick reads its texture scroller and attachment target only when a hint bit (set when "
    "either is given, and on a load) says it may have one (same sim).",
    &sim_TaskTickHint
  );
#endif

  void Entity::ProcessEntitiesShootingAtMe()
  {
    auto& shooters = mShooters.mVec;
    for (Entity** it = shooters.begin(); it != shooters.end();) {
      Entity* const shooter = *it;
      if (shooter == nullptr || shooter->DestroyQueuedFlag != 0u || shooter->mVarDat.mIsDead != 0u) {
        it = shooters.erase(it, it + 1);
      } else {
        ++it;
      }
    }
  }

  /**
   * Pushes current world position (with +1 Y probe offset) into intel manager
   * update path for the current simulation tick.
   */
  void Entity::UpdateIntel()
  {
    if (!mIntelManager || !SimulationRef) {
      return;
    }

    const moho::math::Vector3f probePosition{
      mVarDat.mCurTransform.pos_.x,
      mVarDat.mCurTransform.pos_.y + 1.0f,
      mVarDat.mCurTransform.pos_.z,
    };
    mIntelManager->Update(probePosition, static_cast<std::int32_t>(SimulationRef->mCurTick));
  }

  /**
   * Returns cached physics body, lazily constructing it from blueprint-derived
   * mass/inertia/collision-offset lanes and current entity transform when absent.
   */
  SPhysBody* Entity::GetPhysBody(
    const bool unusedFlag
  )
  {
    (void)unusedFlag;

    SPhysBody*& cachedBody = mPhysBody;
    if (cachedBody != nullptr) {
      return cachedBody;
    }

    SPhysBodyParams physicsParams{
      1.0f,
      moho::math::Vector3f{1.0f, 1.0f, 1.0f},
      moho::math::Vector3f{0.0f, 0.0f, 0.0f},
    };
    if (BluePrint != nullptr) {
      physicsParams.collisionOffset.x = BluePrint->mCollisionOffsetX;
      physicsParams.collisionOffset.y = (BluePrint->mSizeY * 0.5f) + BluePrint->mCollisionOffsetY;
      physicsParams.collisionOffset.z = BluePrint->mCollisionOffsetZ;
      physicsParams.mass = (BluePrint->mAverageDensity * BluePrint->mSizeZ) * BluePrint->mSizeX * BluePrint->mSizeY;
      physicsParams.inertiaTensor.x = BluePrint->mInertiaTensorX;
      physicsParams.inertiaTensor.y = BluePrint->mInertiaTensorY;
      physicsParams.inertiaTensor.z = BluePrint->mInertiaTensorZ;
    }

    SPhysConstants* const constants = SimulationRef ? SimulationRef->mPhysConstants : nullptr;
    SPhysBody* const newBody = new SPhysBody(constants, physicsParams);

    SPhysBody* const oldBody = cachedBody;
    cachedBody = newBody;
    delete oldBody;

    cachedBody->SetTransform(mVarDat.mCurTransform);

    return cachedBody;
  }

  /**
   * Applies one world-space impulse at one world-space application point into
   * this entity's cached physics-body lane when present.
   */
  void Entity::AddWorldImpulse(
    const moho::math::Vector3f& impulse,
    const moho::math::Vector3f& worldPoint
  )
  {
    SPhysBody* const body = mPhysBody;
    if (body == nullptr) {
      return;
    }

    ApplyWorldImpulseToBody(*body, impulse, worldPoint);
  }

  /**
   * Forwards one local impulse + local-point payload into the cached physics
   * body lane when present.
   */
  void Entity::AddLocalImpulse(
    const moho::math::Vector3f& localImpulse,
    const moho::math::Vector3f& localPoint
  )
  {
    SPhysBody* const body = mPhysBody;
    if (body == nullptr) {
      return;
    }

    body->AddLocalImpulse(localImpulse, localPoint);
  }

  /**
   * Writes pending transform, advances twice, then updates entity intel manager.
   */
  void Entity::Warp(
    const VTransform& transform
  )
  {
    SetPendingTransform(transform, 1.0f);
    AdvanceCoords();
    AdvanceCoords();

    if (mIntelManager && SimulationRef) {
      const moho::math::Vector3f& position = mVarDat.mCurTransform.pos_;
      const moho::math::Vector3f probePosition{
        position.x,
        position.y + 1.0f,
        position.z,
      };
      mIntelManager->Update(probePosition, static_cast<std::int32_t>(SimulationRef->mCurTick));
    }
  }

  /**
   * Stores pending transform/scalar and links the coord-node into Sim list
   * when it is currently detached.
   */
  void Entity::SetPendingTransform(
    const VTransform& transform,
    const float pendingVelocityScale
  )
  {
#if SCFA_ARCH_64BIT // sim_FallenTreeSleep
    WakeIfAsleep();
#endif
    mPendingTransform = transform;
    mPendingVelocityScale = pendingVelocityScale;

    if (SimulationRef && ListIsSingleton()) {
      LinkDirty(*SimulationRef);
    }
  }

  /**
   * Advances the active motor when not attached; returns engine task status code.
   */
  int Entity::MotionTick()
  {
    if (!mAttachInfo.HasAttachTarget()) {
      if (!mMotor) {
        return -2;
      }

      mMotor->Update(this);
    }

    return 1;
  }

  /**
   * Replaces entity motor from auto_ptr handoff storage, then wakes the task
   * thread so the new motor actually gets ticked.
   */
  void Entity::SetMotor(
    fa::auto_ptr<Motor>& motor
  )
  {
    Motor* const newMotor = motor.release();
    Motor* oldMotor = mMotor;
    mMotor = newMotor;

    if (oldMotor) {
      delete oldMotor;
    }

    if (mMotor) {
      mMotor->BindEntity(this);
    }

    // Without it an entity that gains a motor after creation never runs it.
    // `Entity::MotionTick` returns -2 while `mMotor` is null, and -2 makes the
    // scheduler stage the thread, so every prop parks itself on its first beat.
    // `Entity:FallDown()` then installed a `MotorFallDown` onto a thread
    // nothing would step again: trees took their hit and stayed bolt upright,
    // and wreckage never sank.
    TaskResume(false, 0);
  }

  fa::vector<Entity*>& Entity::GetAttachedEntities()
  {
    return mAttachedEntities;
  }

  /**
   * Packs the entity identity snapshot into the sync payload's create queue
   * and marks the interface lane created.
   */
  void Entity::CreateInterface(
    SSyncData* const syncData
  )
  {
    SCreateEntityParams createParams{};
    createParams.mEntityId = id_;
    createParams.mBlueprint = BluePrint;
    createParams.mTickCreated = static_cast<std::uint32_t>(mTickCreated);
    (void)QueueCreateEntityParams(syncData, createParams);
    mInterfaceCreated = 1u;
#if SCFA_ARCH_64BIT
    NoteEntityColdChanged(); // sim_SyncEntityDelta: a new client entity gets a whole record first
#endif
  }

  /**
   * Queues this entity's id (`id_`) onto the sync packet's delete-id lane (`SSyncData::mDeleteIds`) --
   * then clears the interface-created flag (`mInterfaceCreated`).
   */
  void Entity::DestroyInterface(
    SSyncData* const syncData
  )
  {
    syncData->mDeleteIds.push_back(id_);
    mInterfaceCreated = 0u;
  }

  /**
   * Snapshots this entity's replicated attachment state into its variable-data block, then queues a `{ id_, mVarDat }`
   * record onto the sync packet's entity-update lane (`SSyncData::mEntityUpdates`). 1.
   */
  void Entity::SyncInterface(
    SSyncData* const syncData
  )
  {
    SyncEntityRecord(syncData, true);
  }

  bool Entity::RefreshAttachmentIds()
  {
    constexpr std::uint32_t kInvalidEntityId = ToRaw(EEntityIdSentinel::Invalid);

#if SCFA_ARCH_64BIT
    // sim_SyncAttachHint: no attachment target and no children or ids since the bits were last seen clear: the record
    // gets the invalid parent id and an empty id list without reading the two lines that hold them.
    const std::uint8_t attachHints = sim_SyncAttachHint && sim_TaskTickHint
      ? static_cast<std::uint8_t>(
          std::atomic_ref<std::uint8_t>(mShootersHint).load(std::memory_order_relaxed) & (kHintAttached | kHintChildren)
        )
      : static_cast<std::uint8_t>(kHintAttached | kHintChildren);
    const bool attachLines = attachHints != 0u;
#else
    constexpr bool attachLines = true;
#endif
    Entity* const parent = attachLines ? mAttachInfo.GetAttachTargetEntity() : nullptr;
    mVarDat.mAttachmentParentRef = parent ? parent->id_ : kInvalidEntityId;

    // sim_SyncEntityDelta: no children and no ids to clear leaves the id list as it is.
    if (attachLines && (!sim_SyncEntityDelta || !mAttachedEntities.empty() || !mVarDat.mAuxValueVector.empty())) {
      mVarDat.mAuxValueVector.resize(
        mAttachedEntities.size(), SSTIEntityAttachInfo{std::bit_cast<std::int32_t>(kInvalidEntityId)}
      );
      for (std::size_t i = 0; i < mAttachedEntities.size(); ++i) {
        Entity* const child = mAttachedEntities[i];
        mVarDat.mAuxValueVector[i].mAttachedEntityId =
          std::bit_cast<std::int32_t>(child ? child->id_ : kInvalidEntityId);
      }
    }
#if SCFA_ARCH_64BIT
    // sim_SyncEntityDelta: nothing the short record leaves out has changed since the last whole one.
    if (attachLines && sim_SyncAttachHint && mAttachedEntities.empty() && mVarDat.mAuxValueVector.empty()) {
      ClearTaskHint(kHintChildren); // sim_SyncAttachHint: seen empty
    }
#endif
    return attachLines && !mAttachedEntities.empty();
  }

  void Entity::SyncEntityRecord(
    SSyncData* const syncData,
    [[maybe_unused]] const bool mayBeShort // read by the 64-bit short record only
  )
  {
    [[maybe_unused]] const bool noIds = !RefreshAttachmentIds();
#if SCFA_ARCH_64BIT // sim_SyncEntityDelta
    if (syncData != nullptr && SyncEntityDeltaForPacket()) {
      if (mayBeShort && noIds && mEntityColdSent != 0u) {
        QueueEntityHotUpdate(syncData, id_, mVarDat, mVarDat.mRequestRefreshUI);
        return;
      }
      mEntityColdSent = (mayBeShort && noIds) ? 1u : 0u;
      if (mEntityColdSent != 0u) {
        CheckSyncEntityDelta(id_, mVarDat, true);
      }
    }
#endif
    // The whole block goes to the client verbatim.
    // sim_ParallelEntitySync finishes the copy on workers after the walk; otherwise the serial queue.
    if (QueueEntityVariableUpdateDeferred(syncData, id_, mVarDat) == nullptr) {
      (void)QueueEntityVariableUpdate(syncData, id_, mVarDat);
    }
  }

  /**
   * Validates parent attach chain, appends this entity to parent attached-list, repairs queued runtime-link state, then
   * applies attach payload into `mAttachInfo`.
   */
  bool Entity::AttachTo(
    const SEntAttachInfo& attachInfo
  )
  {
    if (mAttachInfo.HasAttachTarget()) {
      return false;
    }

    Entity* const parent = attachInfo.GetAttachTargetEntity();
    if (!parent) {
      return false;
    }

    for (Entity* ancestor = parent; ancestor != nullptr; ancestor = ancestor->mAttachInfo.GetAttachTargetEntity()) {
      if (ancestor == this) {
        return false;
      }
      if (!ancestor->mAttachInfo.HasAttachTarget()) {
        break;
      }
    }

    fa::vector<Entity*>& parentChildren = parent->GetAttachedEntities();
    if (std::find(parentChildren.begin(), parentChildren.end(), this) != parentChildren.end()) {
      return false;
    }

    parentChildren.push_back(this);
#if SCFA_ARCH_64BIT
    parent->SetTaskHint(kHintChildren); // sim_SyncAttachHint
#endif

    // This reads the `CTask` base's `mOwnerThread`, the same field `SetMotor`
    // wakes, and what follows the hoisted `mStaged` test is
    // `CTask::TaskResume(false, 0)` inlined - null check, pending-frame
    // counter zeroed, unlink from the staged list, relink before the stage's
    // active sentinel, flag cleared.
    //
    // It matters because an entity with no motor stages itself on its first
    // beat (`Entity::MotionTick` returns -2 while `mMotor` is null), and
    // `TaskTick`'s attach-follow arm is what keeps an attached entity glued to
    // its parent's transform every beat. On a thread nobody resumes, that arm
    // never runs again.
    //
    // This was previously modelled as a list-repair pass over a
    // `{next, prev, owner, pendingValue, queuedFlag}` node read out of
    // `mSubtask`. That read the wrong field and did the wrong
    // thing; the two only lined up because a task thread and the invented
    // node happened to share a shape.
    if (mOwnerThread != nullptr && mOwnerThread->mStaged) {
      TaskResume(false, 0);
    }
#if SCFA_ARCH_64BIT // sim_FallenTreeSleep
    WakeIfAsleep();
#endif

    ApplyAttachInfo(mAttachInfo, attachInfo);
#if SCFA_ARCH_64BIT
    // sim_TaskTickHint: set after the target is in place; a tick that clears the bit reads the target again.
    std::atomic_ref<std::uint8_t>(mShootersHint).fetch_or(kHintAttached, std::memory_order_seq_cst);
#endif
    UNIT_NoteOwnInput(*this);
    return true;
  }

  /**
   * Removes this entity from parent attached-list and applies detached defaults
   * to the local attach-info block.
   */
  bool Entity::DetachFrom(
    Entity* parent,
    bool
  )
  {
    if (!parent) {
      return false;
    }

    fa::vector<Entity*>& parentChildren = parent->GetAttachedEntities();
    for (Entity** it = parentChildren.begin(); it != parentChildren.end(); ++it) {
      if (*it != this) {
        continue;
      }

      parentChildren.erase(it);

      SEntAttachInfo detached;
      ApplyAttachInfo(mAttachInfo, detached);
      UNIT_NoteOwnInput(*this);

      return true;
    }

    return false;
  }

  void Entity::AttachedEntityDestroyed(
    Entity* const attached
  )
  {
    RunScriptEntity("OnAttachedDestroyed", attached);
  }

  void Entity::AttachedEntityKilled(
    Entity* const attached
  )
  {
    RunScriptEntity("OnAttachedKilled", attached);
  }

  void Entity::ParentEntityDestroyed(
    Entity* const parent
  )
  {
    RunScriptEntity("OnParentDestroyed", parent);
  }

  void Entity::ParentEntityKilled(
    Entity* const parent
  )
  {
    RunScriptEntity("OnParentKilled", parent);
  }

  float Entity::Materialize(
    float
  )
  {
    return 0.0f;
  }

  /**
   * Returns the cached intel manager pointer lane.
   */
  CIntel* Entity::GetIntelManager() const noexcept
  {
    return mIntelManager;
  }

  /**
   * Accumulates completion fraction by `delta`, enforces binary clamp rules
   * and health-derived floor, then returns the applied fraction delta.
   */
  float Entity::UpdateFractionComplete(
    const float delta
  )
  {
    if (delta == 0.0f) {
      return 0.0f;
    }

    const float previousFraction = mVarDat.mFractionComplete;
    float nextFraction = previousFraction + delta;
    float healthFloor = 0.0f;

    // `comiss delta, 0` / `jbe`: an unordered delta takes the non-positive
    // branch. Both max clamps are `comiss 1.0, next` / `ja` -- keep `next` only
    // when strictly below 1.0.
    if (!(delta > 0.0f)) {
      if (!(1.0f > nextFraction)) {
        nextFraction = 1.0f;
      }
    } else {
      if (!(1.0f > nextFraction)) {
        nextFraction = 1.0f;
      }
      if (nextFraction < 0.0f) {
        nextFraction = 0.0f;
      }
      healthFloor = mVarDat.mHealth / mVarDat.mMaxHealth;
    }

    if (healthFloor > nextFraction) {
      nextFraction = healthFloor;
    }

    mVarDat.mFractionComplete = nextFraction;
    return nextFraction - previousFraction;
  }

  /**
   * Sets absolute health, logs the change, fires the "OnHealthChanged" script callback with the new and previous
   * quantized (0.25-step) health fractions when the bucket changes.
   */
  void Entity::SetHealth(
    const float newHealth
  )
  {
    // The two health fractions are quantized to 0.25 steps via floor().
    const float invMaxHealth = 1.0f / mVarDat.mMaxHealth;
    const float nextBucket = health_math::Quarter(invMaxHealth, newHealth);
    const float prevBucket = health_math::Quarter(invMaxHealth, mVarDat.mHealth);

    mVarDat.mHealth = newHealth;

    SimulationRef->Logf(
      "Entity[0x%08x]->SetHealth(%.1f [0x%08x])\n",
      static_cast<std::uint32_t>(id_),
      newHealth,
      std::bit_cast<std::uint32_t>(newHealth)
    );

    if (nextBucket != prevBucket) {
      RunScriptNum2("OnHealthChanged", nextBucket, prevBucket);
    }

    // Unlink from the current list and re-insert immediately after the Sim
    // coord-dirty list sentinel (front).
    LinkDirty(*SimulationRef);
  }

  /**
   * Logs the requested delta, then applies it clamped to [0, MaxHealth] unless the "NoDamage" sim cheat blocks a
   * negative delta or the entity is dead and the delta would heal it. The (unused) first parameter is the instigator.
   */
  void Entity::AdjustHealth(
    Entity*,
    const float delta
  )
  {
    SimulationRef->Logf("Entity[0x%08x]->AdjustHealth(%.5f)\n", static_cast<std::uint32_t>(id_), delta);

    // Only an exact-zero delta short-circuits (`ucomiss`/`jnp`); a NaN delta
    // passes. It does not reach SetHealth as NaN, though: the max clamp below
    // treats an unordered compare as "not below max" and writes MaxHealth.
    if (delta == 0.0f) {
      return;
    }

    // The "NoDamage" sim convar blocks all damage (negative deltas); a dead
    // entity cannot be healed (positive delta).
    const bool noDamage = ReadSimConVar(SimulationRef, moho::gSimConVar_NoDamage);
    if ((noDamage && delta < 0.0f) || (mVarDat.mIsDead && delta > 0.0f)) {
      return;
    }

    const float next = health_math::Adjusted(mVarDat.mHealth, mVarDat.mMaxHealth, delta);
    if (next != mVarDat.mHealth) {
      SetHealth(next);
    }
  }

  /**
   * Dispatches attached/parent killed notifications and marks entity dead/dirty.
   */
  void Entity::Kill(
    Entity*,
    scfa::StrArg,
    float
  )
  {
    Entity* const parent = mAttachInfo.GetAttachTargetEntity();
    if (parent) {
      parent->AttachedEntityKilled(this);
    }

    // The cursor is loaded once from `_Myfirst` - for the entry test and again
    // for the loop-back test. That reload is load bearing, not a missed
    // optimisation: `ParentEntityKilled` runs the `OnParentKilled` script, and a
    // script that detaches or destroys a sibling reaches `Entity::DetachFrom`,
    // which erases from this very vector. A cached `end()` then walks one slot
    // past the live range and dereferences the stale copy the erase left behind
    // - which is a freed `Entity` whenever the sibling was being destroyed.
    // Re-reading `end()` stops at the shortened range, exactly as the shipped
    // loop does.
    for (Entity** child = mAttachedEntities.begin(); child != mAttachedEntities.end(); ++child) {
      if (*child) {
        (*child)->ParentEntityKilled(this);
      }
    }

    mVarDat.mRequestRefreshUI = 1;
    mVarDat.mIsDead = 1;
    UNIT_NoteGone(*this);
  }

  /**
   * Marks destroy dispatch, appends this entity to the entity DB's pending-destroy list
   * (`SimulationRef->mEntityDB->mEntList`, no null checks), emits the script callback, detaches from the parent.
   */
  void Entity::OnDestroy()
  {
    mOnDestroyDispatched = 1;
    SimulationRef->mEntityDB->mEntList.push_back(this);
    CallbackStr("OnDestroy");

    Entity* const parent = mAttachInfo.GetAttachTargetEntity();
    if (parent) {
      parent->AttachedEntityDestroyed(this);
      (void)DetachFrom(parent, false);
    }

    // The same reload-`_Mylast`-every-iteration shape as `Kill` above, and load
    // bearing for the same reason: `ParentEntityDestroyed` runs the
    // `OnParentDestroyed` script, whose own `Destroy` calls re-enter this
    // function on a sibling and erase it from this vector.
    for (Entity** child = mAttachedEntities.begin(); child != mAttachedEntities.end(); ++child) {
      if (*child) {
        (*child)->ParentEntityDestroyed(this);
      }
    }
  }

  /**
   * Marks this entity as destroy-queued once, enqueues it into `Sim::mDeletionQueue`, logs the queue event, and
   * re-inserts the coord node at the front of the sim coord list (unlink + ListLinkAfter the sentinel).
   */
  void Entity::Destroy()
  {
    if (DestroyQueuedFlag != 0u) {
      return;
    }

    DestroyQueuedFlag = 1u;
    UNIT_NoteGone(*this);
    SimulationRef->mDeletionQueue.push_back(this);
    SimulationRef->Logf("Entity 0x%08x queued for delete.\n", static_cast<unsigned int>(id_));

    LinkDirty(*SimulationRef);
  }

  /**
   * Reads one world-space AABB from the active collision primitive into
   * `mAABox`.
   */
  void Entity::UpdateAABox()
  {
    if (CollisionExtents == nullptr) {
      return;
    }

    mAABox = CollisionExtents->GetBoundingBox();
#if SCFA_ARCH_64BIT
    if (mSpatialGrid != nullptr) {
      mSpatialGrid->mUnitCells.SetBounds(*this, mAABox); // sim_GridUnitCells
    }
    // Added in our engine implementation (sim_MotionPrepass): a unit's or prop's bounds changed. Workers only get
    // here while the beat's coordinates advance, outside any prepass.
    if ((mBucketFlags & 0x300u) != 0u && !IsSimWorkerThread()) {
      ++gCollidePlacesVersion;
      if (mSpatialGrid != nullptr) {
        mSpatialGrid->StampAreaOf(*this); // sim_GatherAreaStamps
      }
    }
    UNIT_NoteShape(*this); // every relink into the grid during the units' turns ends here too
#endif
  }

  /**
   * Pushes current transform to collision primitive, relinks collision-cell
   * bucket membership, and refreshes cached world-space bounds.
   */
  void Entity::UpdateCollision()
  {
    if (!CollisionExtents) {
      return;
    }

    auto* collision = CollisionExtents;
    collision->SetTransform(mVarDat.mCurTransform);
    UpdateRect(collision);
    UpdateAABox();
  }

  /**
   * Tests one world sphere against this entity's active collision primitive.
   * On hit, stamps this entity as the collision source lane in `outResult`.
   */
  bool Entity::Intersects(
    const moho::math::Sphere3f& sphere,
    CollisionResult* const outResult
  )
  {
    CColPrimitiveBase* const collision = CollisionExtents;
    if (collision == nullptr || !collision->CollideSphere(&sphere, outResult)) {
      return false;
    }

    outResult->sourceEntity = this;
    return true;
  }

  /**
   * Tests one world-space box against this entity's active collision primitive.
   * On hit, stamps this entity as the collision source lane in `outResult`.
   */
  bool Entity::Intersects(
    const moho::math::Box3f& box,
    CollisionResult* const outResult
  )
  {
    CColPrimitiveBase* const collision = CollisionExtents;
    if (collision == nullptr || !collision->CollideBox(&box, outResult)) {
      return false;
    }

    outResult->sourceEntity = this;
    return true;
  }

  /**
   * Tests one world line segment against this entity's active collision primitive. On hit, stamps this entity as the
   * collision source lane in `outResult`.
   */
  bool Entity::Intersects(
    const moho::math::Vector3f& lineStart,
    const moho::math::Vector3f& lineEnd,
    CollisionSegmentResult* const outResult
  )
  {
    CColPrimitiveBase* const collision = CollisionExtents;
    if (collision == nullptr || !collision->CollideLine(&lineStart, &lineEnd, outResult)) {
      return false;
    }

    outResult->sourceEntity = this;
    return true;
  }

  /**
   * Builds a box collision primitive from supplied local box and installs it.
   */
  void Entity::SetCollisionBoxShape(
    const moho::math::Box3f& localBox
  )
  {
    InstallCollisionPrimitiveAndRefresh(*this, new CColPrimitive<moho::math::Box3f>(localBox));
  }

  /**
   * Builds a sphere collision primitive from local center/radius and installs it.
   */
  void Entity::SetCollisionSphereShape(
    const moho::math::Vector3f& localCenter,
    const float radius
  )
  {
    InstallCollisionPrimitiveAndRefresh(*this, new CColPrimitive<moho::math::Sphere3f>(localCenter, radius));
  }

  /**
   * Clears active collision primitive and resets collision-cell span to zero.
   */
  void Entity::SetCollisionShapeNone()
  {
    InstallCollisionPrimitiveAndRefresh(*this, nullptr);
  }

  /**
   * Recreates the collision primitive from the blueprint shape descriptor. A null blueprint tail-jumps to
   * `SetCollisionShapeNone`, and `mCollisionShape` then selects between that same clear (0).
   */
  void Entity::RevertCollisionShape()
  {
    if (!BluePrint) {
      SetCollisionShapeNone();
      return;
    }

    switch (BluePrint->mCollisionShape) {
    case COLSHAPE_None:
      SetCollisionShapeNone();
      break;
    case COLSHAPE_Box:
      SetCollisionBoxShape(BuildBlueprintCollisionBox(*BluePrint));
      break;
    case COLSHAPE_Sphere: {
      // The sphere's radius is `mSizeX * 0.5`, and it is that same radius --
      // not `mSizeY * 0.5` -- that is added to `mCollisionOffsetY` to lift the
      // centre off the ground.
      const float radius = BluePrint->mSizeX * 0.5f;
      const moho::math::Vector3f localCenter{
        BluePrint->mCollisionOffsetX,
        BluePrint->mCollisionOffsetY + radius,
        BluePrint->mCollisionOffsetZ,
      };
      SetCollisionSphereShape(localCenter, radius);
      break;
    }
    default:
      break;
    }
  }

  void Entity::MarkNeedsSyncGameData() noexcept
  {
    mVarDat.mRequestRefreshUI = 1;
  }

  /**
   * Copies this entity's draw-scale triple `(x,y,z)` into caller storage.
   */
  moho::math::Vector3f* CopyEntityDrawScaleToVector(
    moho::math::Vector3f* const outScale,
    const Entity* const entity
  ) noexcept
  {
    outScale->x = entity->mVarDat.mScale.x;
    outScale->y = entity->mVarDat.mScale.y;
    outScale->z = entity->mVarDat.mScale.z;
    return outScale;
  }

  /**
   * Stores one draw-scale triple and relinks this entity's coord node before
   * the simulation coord-entities head.
   */
  TDatListItem<Entity, EntityDirtyList>* SetEntityDrawScaleAndRelinkCoordNode(
    Entity* const entity,
    const moho::math::Vector3f* const drawScale
  ) noexcept
  {
    entity->mVarDat.mScale.x = drawScale->x;
    entity->mVarDat.mScale.y = drawScale->y;
    entity->mVarDat.mScale.z = drawScale->z;

    entity->LinkDirty(*entity->SimulationRef);
    return entity;
  }

  /**
   * Returns the entity's unique runtime name string.
   */
  fa::string Entity::GetUniqueName() const
  {
    return fa::string(mUniqueName.data(), mUniqueName.size());
  }

  /**
   * Returns whether per-entity realtime-stats accounting is currently enabled
   * for this entity (gates the shots-fired / hit-miss / fire-range stat lanes).
   */
  bool Entity::IsRealtimeStatsEnabled() const noexcept
  {
    return RealtimeStatsEnabled != 0u;
  }

  /**
   * Returns the bound blueprint id text lane, or process-static empty string
   * when this entity has no blueprint.
   */
  const char* Entity::GetBlueprintId() const noexcept
  {
    return ResolveEntityBlueprintId(this);
  }

  /**
   * Returns active footprint (default or alt footprint).
   * Throws when blueprint pointer is missing.
   */
  const SFootprint& Entity::GetFootprint() const
  {
    if (!BluePrint) {
      throw std::runtime_error("Tried to get footprint of an unnamed entity");
    }

    // Read by path searches running ahead on sim workers while the sim thread may write it (SimSharedField.h).
    const bool useAlt =
      (SIM_SharedRead(mVarDat.mUsingAltFootprint) != 0u) || (SIM_SharedRead(mVarDat.mUsingAltFootprintSecondary) != 0u);
    return useAlt ? BluePrint->mAltFootprint : BluePrint->mFootprint;
  }

  /**
   * Updates current layer and issues `OnLayerChange(new, old)` callback.
   */
  void Entity::SetCurrentLayer(
    const ELayer newLayer
  )
  {
    const ELayer oldLayer = mVarDat.mLayerMask;
    mVarDat.mLayerMask = newLayer;
    if (newLayer == oldLayer) {
      return;
    }
    UNIT_NoteSeenInput(*this);

    const char* oldName = LayerToString(oldLayer);
    const char* newName = LayerToString(newLayer);
    const char* newNameArg = newName;
    const char* oldNameArg = oldName;
    CallbackStr("OnLayerChange", &newNameArg, &oldNameArg);
  }

  /**
   * Resolves category text through Sim rules and tests the blueprint category bit.
   */
  bool Entity::IsInCategory(
    const char* categoryName
  ) const noexcept
  {
    if (!categoryName || !BluePrint || !SimulationRef || !SimulationRef->mRules) {
      return false;
    }

    const EntityCategorySet* const range = SimulationRef->mRules->GetEntityCategory(categoryName);
    if (!range) {
      return false;
    }

    const std::uint32_t bitIndex = ReadBlueprintCategoryBitIndex(BluePrint);
    const auto wordIt = range->FindWord(bitIndex >> 5u);
    if (wordIt == range->WordEnd()) {
      return false;
    }

    return (((*wordIt) >> (bitIndex & 0x1Fu)) & 1u) != 0u;
  }

  /**
   * Resolves one strategic underlay icon id into `/textures/ui/common/game/strategicicons/<icon>_rest.dds`, updates the
   * underlay texture pointer, and relinks this entity in the coord-entities update list.
   */
  void Entity::SetStrategicUnderlay(
    const RResId& underlayId
  )
  {
#if SCFA_ARCH_64BIT
    NoteEntityColdChanged(); // sim_SyncEntityDelta
#endif
    if (underlayId.name.empty()) {
      mVarDat.mUnderlayTexture.reset();
#if SCFA_SERVER_MODE
      scfa::remote::SetUnderlayPath(static_cast<std::uint32_t>(id_), std::string());
#endif
      return;
    }

    const char* const underlayName = underlayId.name.c_str();
    if (FILE_IsAbsolute(underlayName)) {
      return;
    }

    std::string underlayPath("/textures/ui/common/game/strategicicons/");
    underlayPath.append(underlayName, std::strlen(underlayName));
    underlayPath.append("_rest.dds", 9u);

    // Added in our engine implementation (plan WPL.4): the texture is the
    // client's (CD3DBatchTexture.h sBatchTextureFromFile); without a client there
    // is none.
    mVarDat.mUnderlayTexture = sBatchTextureFromFile != nullptr ? sBatchTextureFromFile(underlayPath.c_str(), 0u)
                                                                : std::shared_ptr<CD3DBatchTexture>{};
#if SCFA_SERVER_MODE
    // Added in our engine implementation, server mode: the path, for the frames
    // (remote/UnderlayPaths.h).
    scfa::remote::SetUnderlayPath(static_cast<std::uint32_t>(id_), underlayPath);
#endif

    LinkDirty(*SimulationRef);
  }

  /**
   * Updates strategic-underlay texture pointer/control lanes from one by-value
   * shared handle when the incoming raw texture pointer differs.
   */
  void Entity::SetStrategicUnderlay(
    std::shared_ptr<CD3DBatchTexture> underlayTexture
  )
  {
    if (mVarDat.mUnderlayTexture.get() == underlayTexture.get()) {
      return;
    }

#if SCFA_ARCH_64BIT
    NoteEntityColdChanged(); // sim_SyncEntityDelta
#endif
    mVarDat.mUnderlayTexture = underlayTexture;
  }

  /**
   * Returns one retained shared strategic-underlay texture handle.
   */
  std::shared_ptr<CD3DBatchTexture> Entity::GetStrategicUnderlay() const
  {
    return mVarDat.mUnderlayTexture;
  }

  moho::math::Vector3f const& Entity::GetCurrentPosition() const noexcept
  {
    return mVarDat.mCurTransform.pos_;
  }

  VTransform const& Entity::GetCurrentTransform() const noexcept
  {
    return mVarDat.mCurTransform;
  }

  /**
   * Rebuilds the rolling position-history ring with identity/default samples.
   */
  void Entity::InitPositionHistory()
  {
    PositionHistory* const rebuiltHistory = new PositionHistory;

    delete mPositionHistory;
    mPositionHistory = rebuiltHistory;
  }

  /**
   * Maps one requested tick to the rolling 25-entry position-history ring and
   * returns the selected sample as a `VTransform` view.
   */
  VTransform const& Entity::GetPositionHistory(
    const int tick
  ) const
  {
    const PositionHistory* const positionHistory = mPositionHistory;
    const std::int32_t delta = positionHistory->cursor - tick;
    const std::int32_t historyIndex = (delta < 0)
      ? (((delta + 1) % PositionHistory::kSampleCount) + (PositionHistory::kSampleCount - 1))
      : (delta % PositionHistory::kSampleCount);
    return positionHistory->samples[static_cast<std::size_t>(historyIndex)];
  }

  /**
   * Commits pending transform to current, archives previous/current snapshots, updates collision when movement changed,
   * runs intel force-update pass, then relinks coord node into Sim's coord-entities list when needed.
   */
  void Entity::AdvanceCoords()
  {
    ++gUnitPlacesVersion; // Added in our engine implementation, sim_ParallelTargetGather

    UNIT_NoteSeenInput(*this); // a warp in the middle of the units' turns
    mVarDat.mLastTransform = mVarDat.mCurTransform;
    mVarDat.mCurTransform = mPendingTransform;
    mVarDat.mCurImpactValue = mPendingVelocityScale;

    if (mPositionHistory) {
      mPositionHistory->samples[mPositionHistory->cursor] = mVarDat.mLastTransform;
      mPositionHistory->cursor = (mPositionHistory->cursor + 1) % PositionHistory::kSampleCount;
      mPositionHistory->samples[mPositionHistory->cursor] = mVarDat.mCurTransform;
    }

    if (
      CollisionExtents &&
      (mVarDat.mLastTransform.pos_ != mVarDat.mCurTransform.pos_ ||
       mVarDat.mLastTransform.orient_ != mVarDat.mCurTransform.orient_)
    ) {
      UpdateCollision();
    }

    if (mIntelManager && SimulationRef) {
      const moho::math::Vector3f& position = mVarDat.mCurTransform.pos_;
      const moho::math::Vector3f probePosition{
        position.x,
        position.y + 1.0f,
        position.z,
      };
      mIntelManager->ForceUpdate(probePosition, static_cast<std::int32_t>(SimulationRef->mCurTick));
    }

    if (SimulationRef && ListIsSingleton()) {
      LinkDirty(*SimulationRef);
    }
  }

  void Entity::LinkDirty(
    Sim& sim
  )
  {
    TDatListItem<Entity, EntityDirtyList>::ListLinkBefore(&sim.mCoordEntities);
#if SCFA_ARCH_64BIT // sim_DirtyEntityOrder
    sim.mDirtyOrder.Append(this, mDirtyPlace);
#endif
  }

#if SCFA_ARCH_64BIT // sim_SyncWalkWide
  void Entity::PrepareEntitySyncWalk(
    SSyncWalkResult& result
  )
  {
    result.mKind = SSyncWalkResult::EKind::Serial;
    Entity::UpdateVisibility();
    const bool published = mOnDestroyDispatched == 0u && mVarDat.mVisibilityHidden != 0u;
    if (published != (mInterfaceCreated != 0u)) {
      return; // the client's entity is made or removed first
    }
    if (published) {
      result.mKind = SSyncWalkResult::EKind::EntityOnly;
      result.mEntityHasIds = RefreshAttachmentIds();
      result.mEntityHot = !result.mEntityHasIds && mEntityColdSent != 0u && SyncEntityDeltaForPacket();
      result.mRequestRefreshUI = mVarDat.mRequestRefreshUI;
      result.mEntityId = id_;
      result.mEntityData = &mVarDat;
    } else {
      result.mKind = SSyncWalkResult::EKind::Nothing;
    }
    mVarDat.mRequestRefreshUI = 0u;
  }
#endif

  void Entity::UnlinkDirty() noexcept
  {
    TDatListItem<Entity, EntityDirtyList>::ListUnlink();
#if SCFA_ARCH_64BIT // sim_DirtyEntityOrder
    if (mDirtyPlace != 0u && SimulationRef != nullptr) {
      SimulationRef->mDirtyOrder.Remove(mDirtyPlace);
    }
#endif
  }

  void Entity::SettleUnsynced()
  {
    if (mQueueRelinkBlocked != 0u) {
      return; // units, projectiles and blips stay in it for life
    }
    if (const Prop* const prop = IsProp(); prop != nullptr && !prop->IsAtRest()) {
      return;
    }
    UnlinkDirty();
  }

  void Entity::AdvanceCoordsOwn(
    CollisionShapeBase::DeferredRelink& relink
  )
  {
    mVarDat.mLastTransform = mVarDat.mCurTransform;
    mVarDat.mCurTransform = mPendingTransform;
    mVarDat.mCurImpactValue = mPendingVelocityScale;

    if (mPositionHistory) {
      mPositionHistory->samples[mPositionHistory->cursor] = mVarDat.mLastTransform;
      mPositionHistory->cursor = (mPositionHistory->cursor + 1) % PositionHistory::kSampleCount;
      mPositionHistory->samples[mPositionHistory->cursor] = mVarDat.mCurTransform;
    }

    relink = CollisionShapeBase::DeferredRelink{};
    if (
      CollisionExtents &&
      (mVarDat.mLastTransform.pos_ != mVarDat.mCurTransform.pos_ ||
       mVarDat.mLastTransform.orient_ != mVarDat.mCurTransform.orient_)
    ) {
      CollisionShapeBase::SetDeferredRelinkSlot(&relink);
      UpdateCollision();
      CollisionShapeBase::SetDeferredRelinkSlot(nullptr);
    }
  }

  void Entity::AdvanceCoordsIntel()
  {
    if (mIntelManager && SimulationRef) {
      const moho::math::Vector3f& position = mVarDat.mCurTransform.pos_;
      const moho::math::Vector3f probePosition{
        position.x,
        position.y + 1.0f,
        position.z,
      };
      mIntelManager->ForceUpdate(probePosition, static_cast<std::int32_t>(SimulationRef->mCurTick));
    }
  }

  void Entity::AdvanceCoordsShared(
    const CollisionShapeBase::DeferredRelink& relink,
    const bool withIntel
  )
  {
    CollisionShapeBase::ApplyDeferredRelink(relink);

    if (withIntel) {
      AdvanceCoordsIntel();
    }

    if (SimulationRef && ListIsSingleton()) {
      LinkDirty(*SimulationRef);
    }
  }

  /**
   * Resolves this entity's current visibility mode (`mFootprintLayer`) and its not-hidden flag (`mVisibilityState`)
   * for the active sync focus army.
   */
  void Entity::UpdateVisibility()
  {
    // No owning army: resolve to the neutral channel and flag it VISIBLE.
    // Unowned entities are always published; only the army-relative arms below
    // can suppress one.
    //
    // This comment used to say "flagged not-visible" while the code beside it
    // set 1. The code was right.
    if (ArmyRef == nullptr) {
      mVarDat.mVisibilityMode = static_cast<EUserEntityVisibilityMode>(mVizToNeutrals);
      mVarDat.mVisibilityHidden = 1;
      return;
    }

    const std::int32_t focusArmy = SimulationRef->mSyncFilter.focusArmy;

    std::int32_t viz;
    if (focusArmy == GetArmyIndex() || focusArmy == -1) {
      // The sync focus is this entity's own army (or unfocused): use the
      // focus-player channel directly.
      viz = mVizToFocusPlayer;
    } else {
      // Otherwise pick the channel by the alliance relation between this
      // entity's army and the focus army.
      CArmyImpl* focusArmyImpl = nullptr;
      const fa::vector<CArmyImpl*>& armies = SimulationRef->mArmiesList;
      if (static_cast<std::uint32_t>(focusArmy) < armies.size()) {
        focusArmyImpl = armies[static_cast<std::size_t>(focusArmy)];
      }

      switch (ArmyRef->GetAllianceWith(focusArmyImpl)) {
      case ALLIANCE_Neutral:
        mVarDat.mVisibilityMode = static_cast<EUserEntityVisibilityMode>(mVizToNeutrals);
        mVarDat.mVisibilityHidden = static_cast<std::uint8_t>(mVizToNeutrals != VIZMODE_Never);
        return;
      case ALLIANCE_Ally:
        mVarDat.mVisibilityMode = static_cast<EUserEntityVisibilityMode>(mVizToAllies);
        mVarDat.mVisibilityHidden = static_cast<std::uint8_t>(mVizToAllies != VIZMODE_Never);
        return;
      case ALLIANCE_Enemy:
        viz = mVizToEnemies;
        break;
      default:
        scfa::HandleAssertFailure("invariant broken: Reached the supposably unreachable.", 354, __FILE__);
        viz = mVizToEnemies;
        break;
      }
    }

    mVarDat.mVisibilityMode = static_cast<EUserEntityVisibilityMode>(viz);
    mVarDat.mVisibilityHidden = static_cast<std::uint8_t>(viz != VIZMODE_Never);
  }

  /**
   * Updates focus-player visibility mode, refreshes derived visibility state,
   * and queues this entity in Sim coord-visibility refresh list when needed.
   */
  void Entity::SetVizToFocusPlayer(
    const EVisibilityMode mode
  )
  {
    mVizToFocusPlayer = std::to_underlying(mode);
    UpdateVisibility();
    if (SimulationRef != nullptr && ListIsSingleton()) {
      LinkDirty(*SimulationRef);
    }
  }

  /**
   * Updates enemy visibility mode, refreshes derived visibility state,
   * and queues this entity in Sim coord-visibility refresh list when needed.
   */
  void Entity::SetVizToEnemies(
    const EVisibilityMode mode
  )
  {
    mVizToEnemies = std::to_underlying(mode);
    UpdateVisibility();
    if (SimulationRef != nullptr && ListIsSingleton()) {
      LinkDirty(*SimulationRef);
    }
  }

  /**
   * Updates allied visibility mode, refreshes derived visibility state,
   * and queues this entity in Sim coord-visibility refresh list when needed.
   */
  void Entity::SetVizToAllies(
    const EVisibilityMode mode
  )
  {
    mVizToAllies = std::to_underlying(mode);
    UpdateVisibility();
    if (SimulationRef != nullptr && ListIsSingleton()) {
      LinkDirty(*SimulationRef);
    }
  }

  /**
   * Updates neutral visibility mode, refreshes derived visibility state,
   * and queues this entity in Sim coord-visibility refresh list when needed.
   */
  void Entity::SetVizToNeutrals(
    const EVisibilityMode mode
  )
  {
    mVizToNeutrals = std::to_underlying(mode);
    UpdateVisibility();
    if (SimulationRef != nullptr && ListIsSingleton()) {
      LinkDirty(*SimulationRef);
    }
  }

  /**
   * Resolves one Lua bone identifier (integer index, string name, or optional
   * nil lane) into one validated entity bone index.
   */
  int ENTSCR_ResolveBoneIndex(
    Entity* const entity,
    LuaPlus::LuaStackObject& boneIdentifier,
    const bool allowNilAndSpecialIndices
  )
  {
    if (!entity || !boneIdentifier.m_state || !boneIdentifier.m_state->m_state) {
      return -1;
    }

    LuaPlus::LuaState* const state = boneIdentifier.m_state;
    lua_State* const rawState = state->m_state;
    const int stackIndex = boneIdentifier.m_stackIndex;

    if (lua_type(rawState, stackIndex) == LUA_TNUMBER) {
      if (lua_type(rawState, stackIndex) != LUA_TNUMBER) {
        boneIdentifier.TypeError("integer");
      }

      const int boneIndex = fa::TruncateToInt(lua_tonumber(rawState, stackIndex));
      const int minBoneIndex = allowNilAndSpecialIndices ? -2 : 0;
      const int boneCount = entity->GetBoneCount();
      if (boneIndex < minBoneIndex || boneIndex >= boneCount) {
        LuaPlus::LuaState::Error(
          state,
          "Bone index %d is invalid; usable from %d (inclusive) up to and excluding %d",
          boneIndex,
          minBoneIndex,
          boneCount
        );
      }
      return boneIndex;
    }

    if (lua_isstring(rawState, stackIndex) != 0) {
      const char* boneName = lua_tostring(rawState, stackIndex);
      if (!boneName) {
        boneIdentifier.TypeError("string");
        boneName = "";
      }

      const int boneIndex = entity->ResolveBoneIndex(boneName);
      if (boneIndex < 0) {
        LuaPlus::LuaState::Error(state, "Bone name \"%s\" unknown.", boneIdentifier.GetString());
      }
      return boneIndex;
    }

    if (allowNilAndSpecialIndices) {
      if (lua_type(rawState, stackIndex) == LUA_TNIL) {
        return -1;
      }

      LuaPlus::LuaState::Error(state, "Bone identifier is invalid; use a string or integer.");
      return -1;
    }

    LuaPlus::LuaState::Error(state, "Bone identifier is invalid; use a string, integer, or nil.");
    return -1;
  }

  /**
   * Builds a heading/pitch orientation quaternion from half-angle sine/cosine products, preserving the original lane
   * order used by camera/weapon code.
   */
  moho::math::Quaternionf COORDS_Orient(
    const float heading,
    const float pitch
  ) noexcept
  {
    const float halfHeading = heading * 0.5f;
    const float halfPitch = pitch * 0.5f;

    const float cosHeading = fa::cos(halfHeading);
    const float sinHeading = fa::sin(halfHeading);
    const float cosPitch = fa::cos(halfPitch);
    const float sinPitch = fa::sin(halfPitch);

    moho::math::Quaternionf orientation{};
    orientation.w = cosHeading * cosPitch;
    orientation.x = sinPitch * cosHeading;
    orientation.y = sinHeading * cosPitch;
    orientation.z = platform::Minus(sinHeading * sinPitch);
    return orientation;
  }

  /**
   * Builds an orientation quaternion whose forward axis follows `direction`,
   * with fixed fallback quaternions for zero-length and vertical vectors.
   */
  moho::math::Quaternionf COORDS_Orient(
    const moho::math::Vector3f& direction
  ) noexcept
  {
    moho::math::Vector3f forward = direction;
    if (moho::math::Vector3f::Normalize(&forward) == 0.0f) {
      return moho::math::Quaternionf::Identity();
    }

    moho::math::Vector3f right{forward.z, 0.0f, platform::Minus(forward.x)};
    if (moho::math::Vector3f::Normalize(&right) == 0.0f) {
      // Straight up / straight down: a quarter turn about X, whose sign follows
      // the vertical direction. Memory lanes are {kHalfSqrtTwo, +-kHalfSqrtTwo,
      // 0, 0} - scalar first. The previous form put the scalar in lane 1, which
      // reads back as a 180-degree turn about (1, +-1, 0) and sends forward to
      // -forward instead of up/down.
      constexpr float kHalfSqrtTwo = 0.70710677f;
      const float pitchLane = direction.y > 0.0f ? -kHalfSqrtTwo : kHalfSqrtTwo;
      return moho::math::Quaternionf{kHalfSqrtTwo, pitchLane, 0.0f, 0.0f};
    }

    const moho::math::Vector3f up{
      (forward.y * right.z) - (forward.z * right.y),
      (forward.z * right.x) - (right.z * forward.x),
      (right.y * forward.x) - (forward.y * right.x),
    };

    // The previous inline trace conversion used the column-vector signs and
    // produced the conjugate, so every unit faced the mirror of its path
    // heading while walking.
    const moho::math::Vector3f rows[3] = {right, up, forward};
    moho::math::Quaternionf orientation{};
    (void)MatrixToQuat(rows, &orientation);
    return orientation;
  }

  /**
   * Computes the negative fast-asin pitch approximation used by the engine's
   * aim and sound lanes from a 3D velocity vector.
   */
  [[nodiscard]] float COORDS_Pitch(
    const moho::math::Vector3f& velocity
  ) noexcept
  {
    const float length = std::sqrt((velocity.x * velocity.x) + (velocity.y * velocity.y) + (velocity.z * velocity.z));
    const float normalizedY = velocity.y / length;
    const float rootTerm = std::sqrt(1.0f - normalizedY);
    const float polynomial =
      normalizedY * (((normalizedY * -0.018729299f) + 0.074261002f) * normalizedY - 0.21211439f) + 1.5707288f;
    return (rootTerm * polynomial) - kHalfPi;
  }

  [[nodiscard]] float COORDS_Pitch(
    const moho::math::Quaternionf& orientation
  ) noexcept
  {
    float clamped = ((orientation.w * orientation.z) - (orientation.y * orientation.x)) * -2.0f;
    if (clamped > 1.0f) {
      clamped = 1.0f;
    }
    if (clamped < -1.0f) {
      clamped = -1.0f;
    }

    const float rootTerm = std::sqrt(1.0f - clamped);
    const float polynomial =
      clamped * (((clamped * -0.018729299f) + 0.074261002f) * clamped - 0.21211439f) + 1.5707288f;
    return kHalfPi - (rootTerm * polynomial);
  }

  /**
   * Tilts one orientation so its local up-axis aligns to `surfaceNormal`, preserving heading by pre-multiplying one
   * shortest-arc delta quaternion. Same pattern as `cfunc_EntityPushOverL`, which shares this helper.
   */
  void COORDS_Tilt(
    moho::math::Quaternionf* const orientation,
    moho::math::Vector3f surfaceNormal
  ) noexcept
  {
    if (orientation == nullptr) {
      return;
    }

    // `moho::math::Vector3::Normalize`.
    if (!(moho::math::Vector3f::Normalize(&surfaceNormal) > 0.0f)) {
      return;
    }

    const moho::math::Quaternionf oldOrientation = *orientation;
    const moho::math::Vector3f currentUp{
      ((oldOrientation.y * oldOrientation.x) - (oldOrientation.w * oldOrientation.z)) * 2.0f,
      1.0f - (((oldOrientation.z * oldOrientation.z) + (oldOrientation.x * oldOrientation.x)) * 2.0f),
      ((oldOrientation.z * oldOrientation.y) + (oldOrientation.w * oldOrientation.x)) * 2.0f,
    };

    moho::math::Quaternionf tiltDelta{};
    (void)BuildTiltShortestArcDelta(surfaceNormal, &tiltDelta, currentUp);

    // Float addition does not associate, so the grouping is kept exactly.
    const moho::math::Quaternionf& d = tiltDelta;
    const moho::math::Quaternionf& q = oldOrientation;
    moho::math::Quaternionf tilted{};
    tilted.w = ((q.w * d.w - q.x * d.x) - q.y * d.y) - q.z * d.z;
    tilted.x = ((q.z * d.y + q.x * d.w) + q.w * d.x) - q.y * d.z;
    tilted.y = ((q.w * d.y + q.x * d.z) + q.y * d.w) - q.z * d.x;
    tilted.z = ((q.w * d.z + q.z * d.w) + q.y * d.x) - q.x * d.y;
    *orientation = tilted;
  }

  /**
   * Maps canonical layer text names to enum lanes and returns `LAYER_None`
   * when no supported name matches.
   */
  ELayer COORDS_StringToLayer(
    const char* const layerName
  ) noexcept
  {
    if (_stricmp(layerName, "Land") == 0) {
      return LAYER_Land;
    }
    if (_stricmp(layerName, "Seabed") == 0) {
      return LAYER_Seabed;
    }
    if (_stricmp(layerName, "Sub") == 0) {
      return LAYER_Sub;
    }
    if (_stricmp(layerName, "Water") == 0) {
      return LAYER_Water;
    }
    if (_stricmp(layerName, "Air") == 0) {
      return LAYER_Air;
    }
    return _stricmp(layerName, "Orbit") == 0 ? LAYER_Orbit : LAYER_None;
  }

  /**
   * Computes the axis-aligned integer grid rectangle that a footprint of dimensions `sizeX × sizeZ` occupies when
   * centered at world coordinates `centerXZ`. The corners are rounded to nearest by `fistp`, then narrowed to `int16`.
   */
  scfa::Rect2i* COORDS_ToGridRect(
    scfa::Rect2i* const result,
    const SCoordsVec2& centerXZ,
    const int sizeX,
    const int sizeZ
  )
  {
    const std::int16_t halfSizeX =
      static_cast<std::int16_t>(fa::RoundToInt(centerXZ.x - (static_cast<float>(sizeX) * 0.5f)));
    const std::int16_t halfSizeZ =
      static_cast<std::int16_t>(fa::RoundToInt(centerXZ.z - (static_cast<float>(sizeZ) * 0.5f)));
    result->x0 = halfSizeX;
    result->z0 = halfSizeZ;
    result->x1 = sizeX + halfSizeX;
    result->z1 = sizeZ + halfSizeZ;
    return result;
  }

  /**
   * Footprint-typed overload of `COORDS_ToGridRect`: delegates to the raw
   * integer-dimensions overload using the footprint's `mSizeX`/`mSizeZ`.
   */
  scfa::Rect2i* COORDS_ToGridRect(
    scfa::Rect2i* const result,
    const SCoordsVec2& centerXZ,
    const SFootprint& footprint
  )
  {
    return COORDS_ToGridRect(result, centerXZ, static_cast<int>(footprint.mSizeX), static_cast<int>(footprint.mSizeZ));
  }

  /**
   * Converts one footprint-origin cell position into world center position and
   * samples terrain/water elevation by requested layer.
   */
  moho::math::Vector3f COORDS_ToWorldPos(
    const STIMap* const map,
    const SOCellPos& cellPos,
    const ELayer layer,
    const int sizeX,
    const int sizeZ
  ) noexcept
  {
    moho::math::Vector3f outPos{};
    const float worldX = static_cast<float>(cellPos.x) + (static_cast<float>(sizeX) * 0.5f);
    const float worldZ = static_cast<float>(cellPos.z) + (static_cast<float>(sizeZ) * 0.5f);
    outPos.x = worldX;
    outPos.z = worldZ;

    const CHeightField* const field = map->mHeightField.get();
    const float terrainElevation = field->GetElevation(worldX, worldZ);
    // Added in our engine implementation (water bodies): the level at the cell's position;
    // -10000 without water.
    const float waterElevation = map->GetWaterElevationAt(worldX, worldZ);
    if ((std::to_underlying(layer) & std::to_underlying(LAYER_Seabed)) != 0) {
      outPos.y = terrainElevation;
    } else {
      outPos.y = (waterElevation > terrainElevation) ? waterElevation : terrainElevation;
    }

    return outPos;
  }

  /**
   * Convenience overload that converts one cell position using a footprint's
   * layer and dimensions.
   */
  moho::math::Vector3f COORDS_ToWorldPos(
    const STIMap* const map,
    const SOCellPos& cellPos,
    const SFootprint& footprint
  ) noexcept
  {
    return COORDS_ToWorldPos(
      map,
      cellPos,
      static_cast<ELayer>(std::to_underlying(footprint.mOccupancyCaps)),
      static_cast<int>(footprint.mSizeX),
      static_cast<int>(footprint.mSizeZ)
    );
  }

  /**
   * Builds one world-space vector from raw XZ coordinates and samples
   * elevation using footprint occupancy and water rules.
   */
  moho::math::Vector3f COORDS_ToWorldPos(
    const STIMap* const map,
    const SCoordsVec2& worldPos,
    const SFootprint& footprint
  ) noexcept
  {
    moho::math::Vector3f outPos{};
    outPos.x = worldPos.x;
    outPos.z = worldPos.z;

    const CHeightField* const field = map->mHeightField.get();
    const float terrainElevation = field->GetElevation(worldPos.x, worldPos.z);
    const bool seabedOnly =
      (std::to_underlying(footprint.mOccupancyCaps) & static_cast<std::uint8_t>(LAYER_Seabed)) != 0u;
    // Added in our engine implementation (water bodies): the level at the position;
    // -10000 without water.
    const float waterElevation = map->GetWaterElevationAt(worldPos.x, worldPos.z);
    // No water at all keeps the terrain even when it is NaN, as the single-level test did.
    if (seabedOnly || (map->mWaterEnabled == 0u && !map->HasWaterBodies()) || waterElevation <= terrainElevation) {
      outPos.y = terrainElevation;
    } else {
      outPos.y = waterElevation;
    }

    return outPos;
  }

  /**
   * Snaps one world XZ center to footprint-origin cell coordinates and returns
   * the corresponding world-aligned snapped position.
   */
  moho::math::Vector3f COORDS_GridSnap(
    const STIMap* const map,
    const SCoordsVec2& worldPos,
    const SFootprint& footprint,
    ELayer layer
  ) noexcept
  {
    if (layer == LAYER_None) {
      layer = static_cast<ELayer>(std::to_underlying(footprint.mOccupancyCaps));
    }

    SOCellPos cellPos{};
    cellPos.x = static_cast<std::int16_t>(
      static_cast<int>(std::lrintf(worldPos.x - (static_cast<float>(footprint.mSizeX) * 0.5f)))
    );
    cellPos.z = static_cast<std::int16_t>(
      static_cast<int>(std::lrintf(worldPos.z - (static_cast<float>(footprint.mSizeZ) * 0.5f)))
    );
    return COORDS_ToWorldPos(
      map, cellPos, layer, static_cast<int>(footprint.mSizeX), static_cast<int>(footprint.mSizeZ)
    );
  }

  /**
   * Maps canonical single-layer enum values to their text names and returns an
   * empty string for mixed-bit layer masks.
   */
  const char* Entity::LayerToString(
    const ELayer layer
  ) noexcept
  {
    switch (layer) {
    case LAYER_None:
      return "None";
    case LAYER_Land:
      return "Land";
    case LAYER_Seabed:
      return "Seabed";
    case LAYER_Sub:
      return "Sub";
    case LAYER_Water:
      return "Water";
    case LAYER_Air:
      return "Air";
    case LAYER_Orbit:
      return "Orbit";
    default:
      return "";
    }
  }
} // namespace moho

// Phase-1 pre-registration: run these descriptor registrations ahead of
// every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
SCFA_PREREGISTER_INIT(
  PreregisterEntityPointerType_26ac7a,
  moho::PreregisterEntityPointerType
)

namespace
{
  /**
   * Drives this file's Lua binder definitions.
   *
   * Each `func_*_LuaFuncDef` builds a function-local `CScrLuaBinder` and links
   * it into its init-form set.
   *
   * This object is that call, and the source-level invocation that keeps these
   * definitions off the linker's dead-strip list.
   */
  struct EntityLuaFuncDefBootstrap
  {
    EntityLuaFuncDefBootstrap()
    {
      (void)::moho::func_EntityCreateProjectile_LuaFuncDef();
      (void)::moho::func_EntityCreateProjectileAtBone_LuaFuncDef();
      (void)::moho::func_EntityShakeCamera_LuaFuncDef();
      (void)::moho::func_GetBlueprintSim_LuaFuncDef();
      (void)::moho::func__c_CreateEntity_LuaFuncDef();
      (void)::moho::func_EntityGetAIBrain_LuaFuncDef();
      (void)::moho::func_EntityGetBlueprint_LuaFuncDef();
      (void)::moho::func_EntityGetArmy_LuaFuncDef();
      (void)::moho::func_EntityGetBoneDirection_LuaFuncDef();
      (void)::moho::func_EntityIsValidBone_LuaFuncDef();
      (void)::moho::func_EntityGetBoneCount_LuaFuncDef();
      (void)::moho::func_EntityGetBoneName_LuaFuncDef();
      (void)::moho::func_EntityRequestRefreshUI_LuaFuncDef();
      (void)::moho::func_EntityAttachBoneTo_LuaFuncDef();
      (void)::moho::func_EntitySetParentOffset_LuaFuncDef();
      (void)::moho::func_EntityDetachFrom_LuaFuncDef();
      (void)::moho::func_EntityGetParent_LuaFuncDef();
      (void)::moho::func_EntityGetCollisionExtents_LuaFuncDef();
      (void)::moho::func_EntityPlaySound_LuaFuncDef();
      (void)::moho::func_EntitySetAmbientSound_LuaFuncDef();
      (void)::moho::func_EntityGetFractionComplete_LuaFuncDef();
      (void)::moho::func_EntityAdjustHealth_LuaFuncDef();
      (void)::moho::func_EntityGetHealth_LuaFuncDef();
      (void)::moho::func_EntityGetMaxHealth_LuaFuncDef();
      (void)::moho::func_EntitySetHealth_LuaFuncDef();
      (void)::moho::func_EntitySetMaxHealth_LuaFuncDef();
      (void)::moho::func_EntitySetVizToFocusPlayer_LuaFuncDef();
      (void)::moho::func_EntitySetVizToEnemies_LuaFuncDef();
      (void)::moho::func_EntitySetVizToAllies_LuaFuncDef();
      (void)::moho::func_EntitySetVizToNeutrals_LuaFuncDef();
      (void)::moho::func_EntityGetEntityId_LuaFuncDef();
      (void)::moho::func_EntityDetachAll_LuaFuncDef();
      (void)::moho::func_EntitySetCollisionShape_LuaFuncDef();
      (void)::moho::func_EntityReachedMaxShooters_LuaFuncDef();
      (void)::moho::func_EntityGetOrientation_LuaFuncDef();
      (void)::moho::func_EntityGetHeading_LuaFuncDef();
      (void)::moho::func_EntityGetScale_LuaFuncDef();
      (void)::moho::func_EntityAddLocalImpulse_LuaFuncDef();
      (void)::moho::func_EntityAddWorldImpulse_LuaFuncDef();
      (void)::moho::func_EntitySetMesh_LuaFuncDef();
      (void)::moho::func_EntitySetScale_LuaFuncDef();
      (void)::moho::func_EntityAddManualScroller_LuaFuncDef();
      (void)::moho::func_EntityAddThreadScroller_LuaFuncDef();
      (void)::moho::func_EntityAddPingPongScroller_LuaFuncDef();
      (void)::moho::func_EntityRemoveScroller_LuaFuncDef();
      (void)::moho::func_EntityDestroy_LuaFuncDef();
      (void)::moho::func_EntityBeenDestroyed_LuaFuncDef();
      (void)::moho::func_EntityKill_LuaFuncDef();
      (void)::moho::func_EntitySetDrawScale_LuaFuncDef();
      (void)::moho::func_EntityFallDown_LuaFuncDef();
      (void)::moho::func_EntitySinkAway_LuaFuncDef();
      (void)::moho::func_EntityPushOver_LuaFuncDef();
    }
  };

  const EntityLuaFuncDefBootstrap gEntityLuaFuncDefBootstrap{};
} // namespace
namespace moho
{
  struct EntitySerializer : scfa::SerSaveLoadHelper<Entity>
  {};
} // namespace moho

namespace
{
  moho::EntitySerializer gEntitySerializer;
} // namespace
