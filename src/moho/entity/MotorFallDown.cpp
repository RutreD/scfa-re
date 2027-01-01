// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/entity/MotorFallDown.h"
#include "legacy/math/X87Math.h"

#include <cmath>
#include <cstdint>
#include <cstring>
#include <new>
#include <string>
#include <typeinfo>

#include "scfa/core/utils/Global.h"
#include "moho/console/CConCommand.h"
#include "moho/entity/Entity.h"
#include "moho/lua/CScrLuaBinder.h"
#include "moho/lua/CScrLuaInitForm.h"
#include "moho/lua/CScrLuaObjectFactory.h"
#include "moho/math/QuaternionMath.h"
#include "moho/script/CScriptEvent.h"
#include "lua/LuaObject.h"
#include "lua/LuaRuntimeTypes.h"
#include "moho/misc/StatItem.h"
#include "moho/misc/Stats.h"
#include "moho/sim/CSimConVarBase.h"
#include "moho/sim/Sim.h"
#include "moho/sim/SimStartupRegistrations.h"
#include "moho/sim/STIMap.h"

#include "scfa/core/reflection/StaticInitPhase.h"
#include "scfa/core/containers/ArchiveSerialization.h"
#include "platform/NanSign.h"

namespace
{
  [[maybe_unused]] constexpr float kPi = 3.1415927f;
  [[maybe_unused]] constexpr float kHalfPi = 1.5707964f;
  constexpr float kQuarterPi = 0.78539819f;
  constexpr float kFourOverPi = 1.2732395f;
  constexpr float kQuatUpdateThreshold = 0.0001f;

  [[maybe_unused]] std::int32_t gRecoveredCScrLuaMetatableFactoryMotorFallDownIndex = 0;

  /**
   * Resolves and caches RTTI for one `MotorFallDown` lane.
   */
  [[nodiscard]] scfa::RType* CachedMotorFallDownType()
  {
    if (!moho::MotorFallDown::sType) {
      moho::MotorFallDown::sType = scfa::LookupRType(typeid(moho::MotorFallDown));
    }

    SCFA_ASSERT(moho::MotorFallDown::sType != nullptr);
    return moho::MotorFallDown::sType;
  }

  [[nodiscard]] scfa::RType* CachedMotorType()
  {
    if (!moho::Motor::sType) {
      moho::Motor::sType = scfa::LookupRType(typeid(moho::Motor));
    }

    SCFA_ASSERT(moho::Motor::sType != nullptr);
    return moho::Motor::sType;
  }

  [[nodiscard]] scfa::RType* CachedCScriptObjectType()
  {
    if (!moho::CScriptObject::sType) {
      moho::CScriptObject::sType = scfa::LookupRType(typeid(moho::CScriptObject));
    }

    SCFA_ASSERT(moho::CScriptObject::sType != nullptr);
    return moho::CScriptObject::sType;
  }

  [[nodiscard]] float ReadSimConVarFloat(
    moho::Sim* const sim,
    moho::CSimConVarBase* const conVar,
    const float fallback
  )
  {
    if (!sim || !conVar) {
      return fallback;
    }

    moho::CSimConVarInstanceBase* const instance = sim->GetSimVar(conVar);
    if (!instance) {
      return fallback;
    }

    void* const valueStorage = instance->GetValueStorage();
    if (!valueStorage) {
      return fallback;
    }

    return *static_cast<float*>(valueStorage);
  }

  [[nodiscard]] moho::math::Vector3f BuildCurrentFallAxis(
    const moho::math::Quaternionf& orientation
  ) noexcept
  {
    return moho::math::Vector3f{
      // Column 1 - the local up axis - scalar-first:
      // (2(xy-wz), 1-2(x*x+z*z), 2(yz+xw)). The previous spelling carried a
      // `w*w` diagonal term, which no matrix expansion in this binary computes.
      ((orientation.y * orientation.x) - (orientation.w * orientation.z)) * 2.0f,
      1.0f - ((orientation.z * orientation.z + orientation.x * orientation.x) * 2.0f),
      ((orientation.z * orientation.y) + (orientation.w * orientation.x)) * 2.0f,
    };
  }

  /**
   * The shortest turn that brings the up axis of `orientation` to a fall of `angle` in `direction`.
   */
  [[nodiscard]] moho::math::Quaternionf BuildFallDelta(
    const float direction,
    const float angle,
    const moho::math::Quaternionf& orientation
  )
  {
    // The horizontal lanes multiply the unrounded fsin/fcos results; only
    // -sin(elevation) is stored straight.
    const float elevationAngle = angle - kHalfPi;
    const moho::math::Vector3f targetAxis{
      fa::SinTimesCos(direction, elevationAngle),
      -fa::sin(elevationAngle),
      fa::CosTimesCos(direction, elevationAngle),
    };

    const moho::math::Vector3f currentAxis = BuildCurrentFallAxis(orientation);
    moho::math::Quaternionf delta{};
    (void)moho::BuildTiltShortestArcDelta(targetAxis, &delta, currentAxis);
    return delta;
  }

  /**
   * Whether that turn is too little to move the entity.
   */
  [[nodiscard]] bool IsAlreadyTilted(
    const moho::math::Quaternionf& delta
  )
  {
    return platform::Abs(platform::Abs(delta.w) - 1.0f) <= kQuatUpdateThreshold;
  }

#if SCFA_ARCH_64BIT // sim_FallenTreeSleep
  /**
   * The next update of a broken motor gives the angle and the speed it has now.
   */
  [[nodiscard]] bool IsDownForGood(
    const moho::MotorFallDown& motor,
    moho::Sim* const sim
  )
  {
    if (!motor.mBreakOnWhack || motor.mFallAngleRadians != kHalfPi || motor.mFallDepth != 0.0f) {
      return false;
    }
    const float accelFactor = ReadSimConVarFloat(sim, &moho::gSimConVar_tree_AccelFactor, 0.1f);
    return ((accelFactor * kHalfPi) + motor.mFallDepth) + kHalfPi > kHalfPi;
  }

  /**
   * Nothing but the motor gives the entity's tick work, and it stands still: an aim at it is led by no speed.
   */
  [[nodiscard]] bool IsLeftAlone(
    const moho::Entity& entity
  )
  {
    const moho::SSTIEntityVariableData& data = entity.mVarDat;
    return entity.mScroller == nullptr && entity.mAttachedEntities.empty() &&
      entity.mShooters.mVec.begin() == entity.mShooters.mVec.end() && !entity.mAttachInfo.HasAttachTarget() &&
      std::memcmp(&data.mCurTransform, &entity.mPendingTransform, sizeof(moho::VTransform)) == 0 &&
      std::memcmp(&data.mCurTransform, &data.mLastTransform, sizeof(moho::VTransform)) == 0;
  }
#endif

  [[nodiscard]] LuaPlus::LuaObject GetMotorFallDownLuaFactoryObject(
    LuaPlus::LuaState* const state
  )
  {
    return moho::CScrLuaMetatableFactory<moho::MotorFallDown>::Instance().Get(state);
  }

  int InitializeMotorFallDownLuaFactoryIndex()
  {
    const int index = moho::CScrLuaObjectFactory::AllocateFactoryObjectIndex();
    moho::CScrLuaMetatableFactory<moho::MotorFallDown>::Instance().SetFactoryObjectIndexForRecovery(index);
    gRecoveredCScrLuaMetatableFactoryMotorFallDownIndex = index;
    return index;
  }

} // namespace

namespace moho
{
#if SCFA_ARCH_64BIT
  bool sim_FallenTreeSleep = true;
  TConVar<bool> gTConVar_sim_FallenTreeSleep(
    "sim_FallenTreeSleep",
    "With sim_TaskSleep: a broken tree that lies on the ground leaves the walk of the entities' ticks until something "
    "moves, hits, attaches to or targets it (same order, same results).",
    &sim_FallenTreeSleep
  );
#endif

  scfa::RType* MotorFallDown::sType = nullptr;
  CScrLuaMetatableFactory<MotorFallDown> CScrLuaMetatableFactory<MotorFallDown>::sInstance{};

  CScrLuaMetatableFactory<MotorFallDown>& CScrLuaMetatableFactory<MotorFallDown>::Instance()
  {
    return sInstance;
  }

  LuaPlus::LuaObject CScrLuaMetatableFactory<MotorFallDown>::Create(
    LuaPlus::LuaState* const state
  )
  {
    return SCR_CreateSimpleMetatable(state);
  }

  MotorFallDown::MotorFallDown()
    : Motor()
    , CScriptObject()
    , mFallDirectionRadians(0.0f)
    , mFallAngleRadians(0.0f)
    , mFallDepth(0.0f)
    , mBreakOnWhack(false)
  {}

  MotorFallDown::MotorFallDown(
    LuaPlus::LuaState* const state
  )
    : Motor()
    , CScriptObject(
        GetMotorFallDownLuaFactoryObject(state),
        LuaPlus::LuaObject{},
        LuaPlus::LuaObject{},
        LuaPlus::LuaObject{}
      )
    , mFallDirectionRadians(0.0f)
    , mFallAngleRadians(0.0f)
    , mFallDepth(0.0f)
    , mBreakOnWhack(false)
  {}

  MotorFallDown::~MotorFallDown() {}

  scfa::RType* MotorFallDown::GetClass() const
  {
    return CachedMotorFallDownType();
  }

  scfa::RRef MotorFallDown::GetDerivedObjectRef()
  {
    return scfa::MakeSelfRef(this);
  }

  /**
   * Advances the fall/spring angle, aims the entity's up axis at the fall direction through the shortest-arc delta,
   * uproots past 45 degrees, and composes `delta * orientation` into the pending transform.
   */
  void MotorFallDown::Update(
    Entity* const entity
  )
  {
    if (!entity || !entity->SimulationRef) {
      return;
    }

    Sim* const sim = entity->SimulationRef;
    if (mBreakOnWhack) {
      const float accelFactor = ReadSimConVarFloat(sim, &moho::gSimConVar_tree_AccelFactor, 0.1f);
      const float previousAngle = mFallAngleRadians;
      const float nextDepth = (accelFactor * previousAngle) + mFallDepth;
      mFallDepth = nextDepth;
      mFallAngleRadians = nextDepth + previousAngle;
    } else {
      const float springFactor = ReadSimConVarFloat(sim, &moho::gSimConVar_tree_SpringFactor, 0.5f);
      const float previousAngle = mFallAngleRadians;
      const float nextDepth = mFallDepth - (previousAngle * springFactor);
      mFallDepth = nextDepth;
      mFallAngleRadians = nextDepth + previousAngle;

      const float dampFactor = ReadSimConVarFloat(sim, &moho::gSimConVar_tree_DampFactor, 0.5f);
      mFallDepth = (1.0f - dampFactor) * mFallDepth;
    }

    if (mFallAngleRadians < 0.0f) {
      mFallAngleRadians = platform::Minus(mFallAngleRadians);
      mFallDepth = platform::Minus(mFallDepth);
      mFallDirectionRadians = NormalizeAngleSignedRadians(mFallDirectionRadians + kPi);
    }

    if (mFallAngleRadians > kHalfPi) {
      mFallAngleRadians = kHalfPi;
      mFallDepth = 0.0f;
    }

    VTransform pendingTransform = entity->mVarDat.mCurTransform;
    const moho::math::Quaternionf delta =
      BuildFallDelta(mFallDirectionRadians, mFallAngleRadians, pendingTransform.orient_);
    if (IsAlreadyTilted(delta)) {
#if SCFA_ARCH_64BIT // sim_FallenTreeSleep
      if (sim_FallenTreeSleep && IsDownForGood(*this, sim) && IsLeftAlone(*entity)) {
        mSleeper = entity;
        entity->SleepUntilInput();
      }
#endif
      return;
    }

    if (mBreakOnWhack && mFallAngleRadians > kQuarterPi) {
      const STIMap* const mapData = sim->mMapData;
      const CHeightField* const heightField = mapData ? mapData->mHeightField.get() : nullptr;
      if (heightField) {
        const float groundElevation = heightField->GetElevation(pendingTransform.pos_.x, pendingTransform.pos_.z);
        const float uprootFactor = ReadSimConVarFloat(sim, &moho::gSimConVar_tree_UprootFactor, 0.1f);
        const float sizeLane = entity->BluePrint ? entity->BluePrint->mSizeX : 0.0f;
        const float uprootTargetY = groundElevation + (sizeLane * uprootFactor);
        pendingTransform.pos_.y +=
          (uprootTargetY - pendingTransform.pos_.y) * (mFallAngleRadians - kQuarterPi) * kFourOverPi;
      }
    }

    // `delta * orientation`, the same lane grouping as CAniPoseBone::Rotate's
    // product.
    pendingTransform.orient_ = MultiplyQuat(delta, pendingTransform.orient_);
    NormalizeQuatInPlace(&pendingTransform.orient_);
    entity->SetPendingTransform(pendingTransform, 1.0f);
  }

#if SCFA_ARCH_64BIT // sim_FallenTreeSleep
  std::uint32_t& TREE_MissedWakes() noexcept
  {
    static std::uint32_t sCount = 0u;
    return sCount;
  }

  bool TREE_StaysDown(
    const Entity& entity
  )
  {
    const auto* const motor = dynamic_cast<const MotorFallDown*>(entity.mMotor);
    return motor != nullptr && IsDownForGood(*motor, entity.SimulationRef) && IsLeftAlone(entity) &&
      IsAlreadyTilted(BuildFallDelta(
        motor->mFallDirectionRadians, motor->mFallAngleRadians, entity.mVarDat.mCurTransform.orient_
      ));
  }
#endif

  MotorFallDownTypeInfo::MotorFallDownTypeInfo()
    : scfa::RType()
  {
    scfa::PreRegisterRType(typeid(MotorFallDown), this);
  }

  /**
   * Clears reflected base/field vector lanes for one `MotorFallDownTypeInfo`
   * instance while preserving outer storage ownership.
   */
  void DestroyMotorFallDownTypeInfoBody(
    MotorFallDownTypeInfo* const typeInfo
  ) noexcept
  {
    scfa::ClearTypeLists(typeInfo);
  }

  MotorFallDownTypeInfo::~MotorFallDownTypeInfo()
  {
    DestroyMotorFallDownTypeInfoBody(this);
  }

  const char* MotorFallDownTypeInfo::GetName() const
  {
    return "MotorFallDown";
  }

  void MotorFallDownTypeInfo::AddBase_CScriptObject(
    scfa::RType* const typeInfo
  )
  {
    scfa::RType* const baseType = CachedCScriptObjectType();
    scfa::AddReflectedBaseType(typeInfo, baseType, scfa::BaseSubobjectOffset<MotorFallDown, CScriptObject>());
  }

  void MotorFallDownTypeInfo::AddBase_Motor(
    scfa::RType* const typeInfo
  )
  {
    scfa::RType* const baseType = CachedMotorType();
    scfa::AddReflectedBaseType(typeInfo, baseType);
  }

  void MotorFallDownTypeInfo::Init()
  {
    size_ = sizeof(MotorFallDown);
    AddBase_CScriptObject(this);
    scfa::RType::Init();
    AddBase_Motor(this);
    Finish();
  }

  void register_MotorFallDownTypeInfo()
  {
    static MotorFallDownTypeInfo sInstance;
    (void)sInstance;
  }

  int register_CScrLuaMetatableFactory_MotorFallDown_Index()
  {
    return InitializeMotorFallDownLuaFactoryIndex();
  }

  namespace
  {
    constexpr const char* kMotorFallDownLuaClassName = "MotorFallDown";
    constexpr const char* kMotorFallDownWhackName = "Whack";
    constexpr const char* kMotorFallDownWhackHelpText = "MotorFallDown:Whack(nx,ny,nz,f,dobreak)";

    [[nodiscard]] CScrLuaInitFormSet& MotorFallDownSimLuaInitSet()
    {
      if (CScrLuaInitFormSet* const set = SCR_FindLuaInitFormSet("Sim"); set != nullptr) {
        return *set;
      }

      static CScrLuaInitFormSet fallbackSet("Sim");
      return fallbackSet;
    }

    [[nodiscard]] float ReadLuaNumberArg(
      LuaPlus::LuaState* const state,
      const int stackIndex
    )
    {
      LuaPlus::LuaStackObject arg(state, stackIndex);
      if (lua_type(state->m_state, stackIndex) != LUA_TNUMBER) {
        LuaPlus::LuaStackObject::TypeError(&arg, "number");
      }
      return static_cast<float>(lua_tonumber(state->m_state, stackIndex));
    }

    /**
     * Applies one whack impulse lane to `MotorFallDown`: initializes `mFallDirectionRadians`/`mBreakOnWhack` from the
     * first XZ normal pair and accumulates force into `mFallDepth`.
     */
    bool ApplyMotorFallDownWhackImpulse(
      const float* const normalXYZ,
      MotorFallDown* const motor,
      const float force,
      const bool doBreak
    )
    {
#if SCFA_ARCH_64BIT // sim_FallenTreeSleep
      if (motor->mSleeper != nullptr) {
        motor->mSleeper->WakeIfAsleep();
      }
#endif
      if (!motor->mBreakOnWhack) {
        motor->mFallDirectionRadians = fa::atan2(normalXYZ[0], normalXYZ[2]);
        motor->mBreakOnWhack = doBreak;
      }

      motor->mFallDepth += force;
      return doBreak;
    }
  } // namespace

  /**
   * Unwraps the raw `lua_State` callback context and forwards to
   * `cfunc_MotorFallDownWhackL`.
   */
  int cfunc_MotorFallDownWhack(
    lua_State* const luaContext
  )
  {
    return cfunc_MotorFallDownWhackL(SCR_ResolveBindingState(luaContext));
  }

  /**
   * Parses `MotorFallDown:Whack(nx, ny, nz, force, dobreak)`. On the first whack the motor captures the XZ-plane fall
   * direction from `atan2(nx, nz)` and latches the `dobreak` flag into `mBreakOnWhack`.
   */
  int cfunc_MotorFallDownWhackL(
    LuaPlus::LuaState* const state
  )
  {
    if (!state || !state->m_state) {
      return 0;
    }

    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 6, kMotorFallDownWhackHelpText);

    const LuaPlus::LuaObject selfObject(LuaPlus::LuaStackObject(state, 1));
    MotorFallDown* const motor = SCR_FromLua_MotorFallDown(selfObject, state);
    if (!motor) {
      return 0;
    }

    const float normalX = ReadLuaNumberArg(state, 2);
    (void)ReadLuaNumberArg(state, 3); // ny: hit-normal vertical — unused for XZ fall direction.
    const float normalZ = ReadLuaNumberArg(state, 4);
    const float force = ReadLuaNumberArg(state, 5);

    LuaPlus::LuaStackObject dobreakArg(state, 6);
    const bool dobreak = LuaPlus::LuaStackObject::GetBoolean(&dobreakArg);

    const float hitNormal[3]{normalX, 0.0f, normalZ};
    (void)ApplyMotorFallDownWhackImpulse(hitNormal, motor, force, dobreak);

    lua_settop(rawState, 1);
    return 1;
  }

  /**
   * Publishes the `MotorFallDown:Whack(nx,ny,nz,f,dobreak)` Lua binder into
   * the sim Lua init set.
   */
  CScrLuaInitForm* func_MotorFallDownWhack_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      MotorFallDownSimLuaInitSet(),
      kMotorFallDownWhackName,
      &cfunc_MotorFallDownWhack,
      &CScrLuaMetatableFactory<MotorFallDown>::Instance(),
      kMotorFallDownLuaClassName,
      kMotorFallDownWhackHelpText
    );
    return &binder;
  }
} // namespace moho

namespace
{
  struct MotorFallDownBootstrap
  {
    MotorFallDownBootstrap()
    {
      moho::register_MotorFallDownTypeInfo();
      (void)moho::register_CScrLuaMetatableFactory_MotorFallDown_Index();
    }
  };

  [[maybe_unused]] MotorFallDownBootstrap gMotorFallDownBootstrap;
} // namespace

// Phase-1 pre-registration: run these descriptor registrations ahead of
// every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
SCFA_PREREGISTER_INIT(
  register_MotorFallDownTypeInfo_920782,
  moho::register_MotorFallDownTypeInfo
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
  struct MotorFallDownLuaFuncDefBootstrap
  {
    MotorFallDownLuaFuncDefBootstrap()
    {
      (void)::moho::func_MotorFallDownWhack_LuaFuncDef();
    }
  };

  const MotorFallDownLuaFuncDefBootstrap gMotorFallDownLuaFuncDefBootstrap{};
} // namespace

namespace moho
{
  void MotorFallDown::MemberDeserialize(
    scfa::ReadArchive* const archive
  )
  {
    const scfa::RRef owner{};
    archive->Read(CachedMotorType(), static_cast<Motor*>(this), owner);
    archive->Read(CachedCScriptObjectType(), static_cast<CScriptObject*>(this), owner);
    archive->ReadFloat(&mFallDirectionRadians);
    archive->ReadFloat(&mFallAngleRadians);
    archive->ReadFloat(&mFallDepth);
    archive->ReadBool(&mBreakOnWhack);
  }

  void MotorFallDown::MemberSerialize(
    scfa::WriteArchive* const archive
  ) const
  {
    const scfa::RRef owner{};
    archive->Write(CachedMotorType(), static_cast<const Motor*>(this), owner);
    archive->Write(CachedCScriptObjectType(), static_cast<const CScriptObject*>(this), owner);
    archive->WriteFloat(mFallDirectionRadians);
    archive->WriteFloat(mFallAngleRadians);
    archive->WriteFloat(mFallDepth);
    archive->WriteBool(mBreakOnWhack);
  }
} // namespace moho

namespace moho
{
  void MotorFallDown::MemberConstruct(
    scfa::ReadArchive&,
    const int,
    const scfa::RRef&,
    scfa::SerConstructResult& result
  )
  {
    result.SetUnowned(scfa::MakeRRef(new MotorFallDown()), 0u);
  }

  struct MotorFallDownConstruct : scfa::SerConstructHelper<MotorFallDown>
  {};

  struct MotorFallDownSerializer : scfa::SerSaveLoadHelper<MotorFallDown>
  {};
} // namespace moho

namespace
{
  moho::MotorFallDownConstruct gMotorFallDownConstruct;

  moho::MotorFallDownSerializer gMotorFallDownSerializer;
} // namespace
