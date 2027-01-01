// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <new>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <map>
#include <type_traits>
#include <initializer_list>
#include <typeinfo>
#include <vector>

#include "scfa/core/containers/DList.h"
#include "scfa/core/containers/ArchiveSerialization.h"
#include "scfa/core/containers/ReadArchive.h"
#include "scfa/core/containers/WriteArchive.h"
#include "scfa/core/containers/String.h"
#include "scfa/core/reflection/SerializationError.h"
#include "scfa/core/utils/Global.h"
#include "legacy/containers/String.h"
#include "legacy/containers/Vector.h"
#include "moho/containers/TDatList.h"

struct lua_State;
struct TString;
struct Table;
struct UpVal;
struct Proto;
struct CClosure;

namespace moho::math
{
  template <class Real>
  struct Box3;
  template <class Real>
  struct Sphere3;
  template <class Real>
  struct Vector3;
  using Vector3f = Vector3<float>;
} // namespace moho::math

namespace moho
{
  class CAiBrain;
  class CAiAttackerImpl;
  class IAiAttacker;
  class IAiSteering;
  class IAiCommandDispatch;
  class IAiReconDB;
  class CAiBuilderImpl;
  class IAiBuilder;
  class CAiNavigatorAir;
  class CAiNavigatorLand;
  class IAiNavigator;
  class CAiPathFinder;
  class CAiPathNavigator;
  class CAiPathSpline;
  struct ArmyLaunchInfo;
  struct UnitWeaponInfo;
  struct SOffsetInfo;
  class IAiSiloBuild;
  class IAiTransport;
  struct SAiReservedTransportBone;
  struct SAssignedLocInfo;
  struct SPickUpInfo;
  struct SAttachPoint;
  struct SSTIEntityAttachInfo;
  class IAiFormationDB;
  class IPathTraveler;
  class PathTables;
  class CTaskStage;
  class CAiPersonality;
  class CAiFormationInstance;
  class CAiFormationDBImpl;
  class CAiReconDBImpl;
  class CAiSteeringImpl;
  class CAiSiloBuildImpl;
  class CAiTransportImpl;
  class LAiAttackerImpl;
  class IAiCommandDispatchImpl;
  template <class TEvent>
  class Listener;
  template <class TEvent>
  class ManyToOneListener;
  template <class T>
  class Stats;
  class CAniActor;
  class CAniPose;
  class CAniPoseBone;
  struct SAniManipBinding;
  class IAniManipulator;
  class CFootPlantManipulator;
  class CRotateManipulator;
  class CStorageManipulator;
  class CThrustManipulator;
  class IFormationInstance;
  enum EEconResource : std::int32_t;
  enum EAlliance : std::int32_t;
  enum ETriggerOperator : std::int32_t;
  enum ECompareType : std::int32_t;
  enum ELayer : std::int32_t;
  enum class ENetProtocolType : std::int32_t;
  enum EReconFlags : std::int32_t;
  enum ECommandEvent : std::int32_t;
  enum EUnitCommandQueueStatus : std::int32_t;
  enum EAiAttackerEvent : std::int32_t;
  enum EAiNavigatorEvent : std::int32_t;
  enum EAiNavigatorStatus : std::int32_t;
  enum EAiPathNavigatorState : std::int32_t;
  enum EAiTransportEvent : std::int32_t;
  enum EPathType : std::int32_t;
  enum ESearchType : std::int32_t;
  enum ESiloBuildStage : std::int32_t;
  enum ESiloType : std::int32_t;
  enum EProjectileImpactEvent : int;
  enum class EAiTargetType : std::int32_t;
  enum class ESTITargetType : std::int32_t;
  enum EAiResult : std::int32_t;
  enum class ESquadClass : std::int32_t;
  enum EVisibilityMode : std::int32_t;
  enum EUnitState : std::int32_t;
  enum EFireState : std::int32_t;
  enum EMauiScrollAxis : std::int32_t;
  enum EMauiKeyCode : std::int32_t;
  enum EMauiEventType : std::int32_t;
  enum class EUnitCommandType : std::int32_t;
  enum EGenericIconType : std::int32_t;
  enum EIntel : std::int32_t;
  enum EThreatType : std::int32_t;
  enum ERuleBPUnitCommandCaps : std::int32_t;
  enum ERuleBPUnitToggleCaps : std::int32_t;
  enum ESpecialFileType : std::int32_t;
  class CPlatoon;
  class CSquad;
  class CTaskThread;
  struct SPhysConstants;
  struct SPhysBody;
  class SimArmy;
  class CAcquireTargetTask;
  class CFactoryBuildTask;
  class CUnitCaptureTask;
  class CUnitCarrierLand;
  class CUnitCarrierLaunch;
  class CUnitCarrierRetrieve;
  class CUnitGetBuiltTask;
  class CUnitGuardTask;
  class CUnitMobileBuildTask;
  class CUnitRepairTask;
  class CUnitSacrificeTask;
  class CUnitTeleportTask;
  class CUnitUpgradeTask;
  class CArmyStats;
  class CArmyImpl;
  class CArmyStatItem;
  class CLuaConOutputHandler;
  class CLuaTask;
  class CWaitForTask;
  class CFireWeaponTask;
  class CEconomyEvent;
  class CDecalBuffer;
  class CDecalHandle;
  class CUnitUnloadUnits;
  class CIntelCounterHandle;
  class CIntelPosHandle;
  class Prop;
  class CSndVar;
  class HSound;
  class ISoundManager;
  struct SAudioRequest;
  class CParticleTexture;
  class CUnitCommand;
  class CUnitCommandQueue;
  class CCommandDB;
  class CUnitMotion;
  class IEffect;
  class IEffectManager;
  class CEffectManagerImpl;
  class CEfxBeam;
  class CEfxEmitter;
  class CEfxTrailEmitter;
  class COGrid;
  class CInfluenceMap;
  class InfluenceGrid;
  struct SThreat;
  class RDebugCollision;
  class RDebugGrid;
  class RDebugRadar;
  class RDebugNavPath;
  class RDebugNavWaypoints;
  class RDebugNavSteering;
  class RDebugWeapons;
  class CColPrimitiveBase;
  class Motor;
  class Entity;
  class CollisionBeamEntity;
  class EntityDB;
  class EntitySetBase;
  template <class T>
  class EntitySetTemplate;
  class CIntel;
  class CScriptObject;
  class CScriptEvent;
  class CSndParams;
  class ISimResources;
  class CSimResources;
  class LaunchInfoNew;
  struct CPathPoint;
  struct HPathCell;
  struct SNavPath;
  class ReconBlip;
  struct SPerArmyReconInfo;
  class CRandomStream;
  class IdPool;
  struct PositionHistory;
  struct RBlueprint;
  struct RBeamBlueprint;
  struct ResourceDeposit;
  struct EntityCategoryHelper;
  struct RMeshBlueprint;
  struct RMeshBlueprintLOD;
  class RScmResource;
  struct RPropBlueprint;
  class REmitterCurveKey;
  class REmitterBlueprintCurve;
  struct REmitterBlueprint;
  class Projectile;
  struct RProjectileBlueprint;
  struct RTrailBlueprint;
  class RRuleGameRules;
  struct SOCellPos;
  struct SPointVector;
  struct SRuleFootprintsBlueprint;
  struct RUnitBlueprint;
  struct RUnitBlueprintWeapon;
  template <class T, class U>
  struct BVSet;
  using EntityCategorySet = BVSet<const RBlueprint*, EntityCategoryHelper>;
  struct SCondition;
  struct STrigger;
  struct SSessionSaveData;
  class IUnit;
  class Unit;
  class UnitWeapon;
  struct SEfxCurve;
  class Shield;
  template <class T>
  struct CountedPtr;
  template <class T>
  struct WeakPtr;
  template <class TShape>
  class CColPrimitive;
  class MotorSinkAway;
} // namespace moho

namespace LuaPlus
{
  class LuaState;
} // namespace LuaPlus

namespace scfa
{
  /**
   * Byte offset of the `Base` subobject inside `Derived`; defined below.
   */
  template <class Derived, class Base>
  [[nodiscard]] int BaseSubobjectOffset() noexcept;

  class RObject;
  class RRef;
  class RType;
  class RField;
  class REnumType;
  class RIndexed;
  class ReadArchive;
  class WriteArchive;
  class SerConstructResult;
  class SerSaveConstructArgsResult;
  /**
   * Base of every `Ser{Construct,SaveConstruct,SaveLoad}Helper_<T>` reflection
   * bootstrap singleton (`CIntelPosHandleConstruct`, `Rect2iSerializer`, the
   * per-file `...ConstructHelper`/`...Serializer` globals throughout
   * `src/ **`). Each of those helpers self-registers at static-init time,
   * waits on the process-global pending list below, then gets dispatched once
   * (via `Init()`) to bind its construct/delete or load/save callback(s) onto
   * a reflected `RType`.
   *
   * node and appends it to `sNewHelpers`.
   */
  struct SerHelperBase : public DListItem<SerHelperBase>
  {
    /**
     * Lazily creates the process-global pending-helper list (`sNewHelpers`), then appends this freshly self-linked node
     * to its tail so a later `InitNewHelpers` pass drains and dispatches helpers in construction order.
     */
    SerHelperBase();

    /**
     * Binds this helper's callback(s) onto the reflected `RType` it targets. Every leaf helper type overrides this with
     * its own binding logic; `InitNewHelpers` calls it once per helper when drained from the pending list.
     */
    virtual void Init() = 0;

    /**
     * Drains the pending serializer-helper intrusive list in FIFO order,
     * dispatching `Init()` on each helper, then releases the list root.
     */
    static void InitNewHelpers();

    static DList<SerHelperBase>* sNewHelpers;
  };

  /**
   * C-string comparator for map keys.
   */
  struct CStrLess
  {
    static bool operator()(
      const char* a,
      const char* b
    ) noexcept
    {
      if (a == b)
        return false;
      if (!a)
        return true;
      if (!b)
        return false;
      return std::strcmp(a, b) < 0;
    }
  };

  /**
   * type_info comparator used by the preregistration map.
   */
  struct TypeInfoLess
  {
    static bool operator()(
      const std::type_info* a,
      const std::type_info* b
    ) noexcept
    {
      if (a == b)
        return false;
      if (!a)
        return b != nullptr;
      if (!b)
        return false;
      return a->before(*b) != 0;
    }
  };

  // `RRefCompare` moved to ArchiveSerialization.h: `WriteArchive::mObjRefs` is
  // keyed on `RRef` and ordered by it, and that header sits below this one.

  using TypeMap = std::map<const char*, RType*, CStrLess>;
  using TypeVec = fa::vector<RType*>;
  using TypeInfoMap = std::map<const std::type_info*, RType*, TypeInfoLess>;

  class RObject
  {
  public:
    RObject() noexcept;

    [[nodiscard]]
    virtual RType* GetClass() const = 0;

    virtual RRef GetDerivedObjectRef() = 0;

    /**
     * Returns whether this object's dynamic reflected type is derived from one
     * requested target type lane.
     */
    [[nodiscard]] bool IsA(RType* type) const;

    /**
     * Owns deleting-dtor lane for RObject base and conditionally frees `this`.
     */
    virtual ~RObject() noexcept;
  };

  class RRef
  {
  public:
    void* mObj;
    RType* mType;

    /**
     * Initializes an empty reflection reference `{nullptr, nullptr}`.
     */
    RRef() noexcept;

    /**
     * Initializes a reflection reference from explicit object/type lanes.
     */
    RRef(void* ptr, scfa::RType* type) noexcept;

    /**
     * Initializes one reflection reference from a Lua `TString*` by routing
     * through the canonical `scfa::RRef_TString` helper lane.
     */
    explicit RRef(TString* value) noexcept;

    /**
     * Initializes one reflection reference from a Lua `Table*` by routing
     * through the canonical `scfa::RRef_Table` helper lane.
     */
    explicit RRef(Table* value) noexcept;

    /**
     * Initializes one reflection reference from a Lua `LClosure*` by routing
     * through the canonical `scfa::RRef_LClosure` helper lane.
     */
    explicit RRef(LClosure* value) noexcept;

    /**
     * Initializes one reflection reference from a Lua `UpVal*` by routing
     * through the canonical `scfa::RRef_UpVal` helper lane.
     */
    explicit RRef(UpVal* value) noexcept;

    /**
     * Initializes one reflection reference from a Lua `Proto*` by routing
     * through the canonical `scfa::RRef_Proto` helper lane.
     */
    explicit RRef(Proto* value) noexcept;

    /**
     * Initializes one reflection reference from a raw Lua `lua_State*` by
     * routing through `scfa::RRef_lua_State`.
     */
    explicit RRef(lua_State* value) noexcept;

    /**
     * Initializes one reflection reference from a Lua `Udata*` by routing
     * through the canonical `scfa::RRef_Udata` helper lane.
     */
    explicit RRef(Udata* value) noexcept;

    /**
     * Initializes one reflection reference from `scfa::ArchiveToken*` by
     * routing through `scfa::RRef_ArchiveToken`.
     */
    explicit RRef(ArchiveToken* value) noexcept;

    /**
     * Initializes one reflection reference from `moho::RUnitBlueprint*` by
     * routing through `scfa::RRef_RUnitBlueprint`.
     */
    explicit RRef(moho::RUnitBlueprint* value) noexcept;

    /**
     * Initializes one reflection reference from `char*` by routing through
     * `scfa::RRef_char`.
     */
    explicit RRef(char* value) noexcept;

    /**
     * Initializes one reflection reference from `short*` by routing through
     * `scfa::RRef_short`.
     */
    explicit RRef(short* value) noexcept;

    /**
     * Initializes one reflection reference from `long*` by routing through
     * `scfa::RRef_long`.
     */
    explicit RRef(long* value) noexcept;

    /**
     * Initializes one reflection reference from `signed char*` by routing
     * through `scfa::RRef_schar`.
     */
    explicit RRef(signed char* value) noexcept;

    /**
     * Initializes one reflection reference from `unsigned short*` by routing
     * through `scfa::RRef_ushort`.
     */
    explicit RRef(unsigned short* value) noexcept;

    /**
     * Returns the raw referenced object pointer lane.
     */
    [[nodiscard]] void* GetObject() const noexcept;

    /**
     * Reads the reference value as lexical text through the bound `RType`.
     */
    fa::string GetLexical() const;

    /**
     * Writes one lexical text value through the bound `RType`.
     */
    bool SetLexical(const char*) const;
    /**
     * Returns reflected type name for this reference, or `"null"` when untyped.
     */
    const char* GetName() const;

    const char* GetTypeName() const
    {
      return GetName();
    }
    /**
     * Returns the indexed child reference at `ind`.
     */
    RRef operator[](unsigned int ind) const;

    /**
     * Returns indexed element count for this reference, or zero when unindexed.
     */
    size_t GetCount() const;

    /**
     * Returns the bound runtime reflection type descriptor.
     */
    const RType* GetRType() const;

    /**
     * Returns indexed-view support for the bound type.
     */
    const RIndexed* IsIndexed() const;

    /**
     * Returns pointer-view support for the bound type.
     */
    const RIndexed* IsPointer() const;

    int GetNumBases() const;     // gpgcore.dll
    RRef GetBase(int ind) const; // gpgcore.dll

    /**
     * Returns reflected field count for the bound type.
     */
    int GetNumFields() const;

    RRef GetField(int ind) const;            // gpgcore.dll
    const char* GetFieldName(int ind) const; // gpgcore.dll
    void Delete();

    /**
     * This reference's object as a `T*` (`REF_UpcastPtr` to `T`'s type), or
     * null when it is not a `T`.
     */
    template <class T>
    [[nodiscard]] T* Upcast() const;

    /**
     * Upcasts this reflected reference to one raw `lua_State*` lane and throws
     * `scfa::BadRefCast` when the runtime type is incompatible.
     */
    [[nodiscard]] lua_State* TryUpcastLuaThreadState() const;

    /**
     * Upcasts this reflected reference to one `long*` lane and throws
     * `scfa::BadRefCast` when the runtime type is incompatible.
     */
    [[nodiscard]] long* TryUpcastLong() const;

    /**
     * Upcasts this reflected reference to one plain `char*` lane and throws `scfa::BadRefCast` when the runtime type is
     * incompatible. Plain `char` is a distinct reflected type from both `signed char` and `unsigned char`.
     */
    [[nodiscard]] char* TryUpcastChar() const;

    /**
     * Upcasts this reflected reference to one `short*` lane and throws
     * `scfa::BadRefCast` when the runtime type is incompatible.
     */
    [[nodiscard]] short* TryUpcastShort() const;

    /**
     * Upcasts this reflected reference to one `int*` lane and throws
     * `scfa::BadRefCast` when the runtime type is incompatible.
     */
    [[nodiscard]] int* TryUpcastInt() const;

    /**
     * Upcasts this reflected reference to one `signed char*` lane and throws
     * `scfa::BadRefCast` when the runtime type is incompatible.
     */
    [[nodiscard]] signed char* TryUpcastSignedChar() const;

    /**
     * Upcasts this reflected reference to one `unsigned char*` lane and throws
     * `scfa::BadRefCast` when the runtime type is incompatible.
     */
    [[nodiscard]] unsigned char* TryUpcastUnsignedChar() const;

    /**
     * Upcasts this reflected reference to one `unsigned short*` lane and throws
     * `scfa::BadRefCast` when the runtime type is incompatible.
     */
    [[nodiscard]] unsigned short* TryUpcastUnsignedShort() const;

    /**
     * Upcasts this reflected reference to one `unsigned int*` lane and throws
     * `scfa::BadRefCast` when the runtime type is incompatible.
     */
    [[nodiscard]] unsigned int* TryUpcastUnsignedInt() const;

    /**
     * Upcasts this reflected reference to one `unsigned long*` lane and throws
     * `scfa::BadRefCast` when the runtime type is incompatible.
     */
    [[nodiscard]] unsigned long* TryUpcastUnsignedLong() const;

    /**
     * Upcasts this reflected reference to one `RBlueprint*` pointer-slot lane
     * and throws `scfa::BadRefCast` when the runtime type is incompatible.
     */
    [[nodiscard]] moho::RBlueprint** TryUpcastRBlueprintPointerSlot() const;

    /**
     * Upcasts this reflected reference to one `IFormationInstance*`
     * pointer-slot lane and throws `scfa::BadRefCast` on type mismatch.
     */
    [[nodiscard]] moho::IFormationInstance** TryUpcastIFormationInstancePointerSlot() const;

    /**
     * Upcasts this reflected reference to one `RUnitBlueprint*` pointer-slot
     * lane and throws `scfa::BadRefCast` on type mismatch.
     */
    [[nodiscard]] moho::RUnitBlueprint** TryUpcastRUnitBlueprintPointerSlot() const;

    /**
     * Upcasts this reflected reference to one `ReconBlip*` pointer-slot lane
     * and throws `scfa::BadRefCast` on type mismatch.
     */
    [[nodiscard]] moho::ReconBlip** TryUpcastReconBlipPointerSlot() const;

    /**
     * Upcasts this reflected reference to one `UnitWeapon*` pointer-slot lane
     * and throws `scfa::BadRefCast` on type mismatch.
     */
    [[nodiscard]] moho::UnitWeapon** TryUpcastUnitWeaponPointerSlot() const;

    /**
     * Upcasts this reflected reference to one `CAcquireTargetTask*`
     * pointer-slot lane and throws `scfa::BadRefCast` on type mismatch.
     */
    [[nodiscard]] moho::CAcquireTargetTask** TryUpcastCAcquireTargetTaskPointerSlot() const;

    /**
     * Upcasts this reflected reference to one `IAniManipulator*` pointer-slot
     * lane and throws `scfa::BadRefCast` on type mismatch.
     */
    [[nodiscard]] moho::IAniManipulator** TryUpcastIAniManipulatorPointerSlot() const;

    /**
     * Upcasts this reflected reference to one `IEffect*` pointer-slot lane and
     * throws `scfa::BadRefCast` on type mismatch.
     */
    [[nodiscard]] moho::IEffect** TryUpcastIEffectPointerSlot() const;

    /**
     * Upcasts this reflected reference to one `Entity*` pointer-slot lane and
     * throws `scfa::BadRefCast` on type mismatch.
     */
    [[nodiscard]] moho::Entity** TryUpcastEntityPointerSlot() const;

    /**
     * Upcasts this reflected reference to one `CEconomyEvent*` pointer-slot
     * lane and throws `scfa::BadRefCast` on type mismatch.
     */
    [[nodiscard]] moho::CEconomyEvent** TryUpcastCEconomyEventPointerSlot() const;

    /**
     * Upcasts this reflected reference to one `CAniPose` object lane and
     * throws `scfa::BadRefCast` on type mismatch.
     */
    [[nodiscard]] moho::CAniPose* TryUpcastCAniPose() const;

    /**
     * Upcasts this reflected reference to one `PositionHistory` object lane
     * and throws `scfa::BadRefCast` on type mismatch.
     */
    [[nodiscard]] moho::PositionHistory* TryUpcastPositionHistory() const;

    /**
     * Upcasts this reflected reference to one `CUnitCommand*` pointer-slot lane
     * and throws `scfa::BadRefCast` on type mismatch.
     */
    [[nodiscard]] moho::CUnitCommand** TryUpcastCUnitCommandPointerSlot() const;

    /**
     * Upcasts this reflected reference to one `CArmyStatItem*` pointer-slot
     * lane and throws `scfa::BadRefCast` on type mismatch.
     */
    [[nodiscard]] moho::CArmyStatItem** TryUpcastCArmyStatItemPointerSlot() const;

    /**
     * Upcasts this reflected reference to one `SimArmy*` pointer-slot lane and
     * throws `scfa::BadRefCast` on type mismatch.
     */
    [[nodiscard]] moho::SimArmy** TryUpcastSimArmyPointerSlot() const;

    /**
     * Upcasts this reflected reference to one `Shield*` pointer-slot lane and
     * throws `scfa::BadRefCast` on type mismatch.
     */
    [[nodiscard]] moho::Shield** TryUpcastShieldPointerSlot() const;

    /**
     * Upcasts this reflected reference to one `CDecalHandle*` pointer-slot lane
     * and throws `scfa::BadRefCast` on type mismatch.
     */
    [[nodiscard]] moho::CDecalHandle** TryUpcastCDecalHandlePointerSlot() const;

    /**
     * Builds one reflected reference bound to the global UI state lane.
     */
    static RRef* CurrentUIState(RRef* out);
  };

  /**
   * Lazily constructs and returns the global RTTI registry map.
   */
  inline TypeMap& GetRTypeMap()
  {
    static TypeMap gMap;
    return gMap;
  }

  /**
   * Lazily constructs and returns the global reflection type-index vector.
   */
  inline TypeVec& GetRTypeVec()
  {
    static TypeVec gVec;
    return gVec;
  }

  /**
   * Lazily constructs and returns the global preregistered RTTI map.
   */
  inline TypeInfoMap& GetRTypePreregisteredMap()
  {
    static TypeInfoMap gMap;
    return gMap;
  }

  /**
   * type_info const & Resolves a preregistered type descriptor by RTTI and lazily finalizes registration (`Init` +
   * `RegisterType`) on first lookup.
   */
  RType* LookupRType(const std::type_info& typeInfo);

  /**
   * type_info const &, scfa::RType *
   *
   * Adds a type descriptor to the RTTI preregistration map.
   */
  void PreRegisterRType(const std::type_info& typeInfo, RType* type);

  /**
   * The reflected type of `T`, looked up once and kept in one cache slot per `T` for the whole program:
   * `RListType<SNamedFootprint>`'s `GetName`. Each read is the inlined `if (!slot) slot = LookupRType(typeid(T));`.
   */
  template <class T>
  [[nodiscard]] RType* RTypeOf()
  {
    if constexpr (std::is_pointer_v<T>) {
      return std::remove_pointer_t<T>::GetPointerType();
    } else {
      static RType* sType = nullptr;
      if (sType == nullptr) {
        sType = LookupRType(typeid(T));
      }
      return sType;
    }
  }

  /**
   * Copies the pointer into a `shared_ptr<void>`, looks up `T`'s type through
   * its cache slot, and hands both to the untyped `SetShared`.
   */
  template <class T>
  void SerConstructResult::SetShared(
    const std::shared_ptr<T>& object,
    const unsigned int flags
  )
  {
    using Object = std::remove_const_t<T>;
    SetShared(std::shared_ptr<void>(std::const_pointer_cast<Object>(object)), RTypeOf<Object>(), flags);
  }

  RRef REF_UpcastPtr(const RRef& source, const RType* targetType);

  template <class T>
  T* RRef::Upcast() const
  {
    return static_cast<T*>(REF_UpcastPtr(*this, RTypeOf<T>()).mObj);
  }

  /**
   * Preregisters the startup-owned pointer reflection descriptor for
   * `moho::CAcquireTargetTask*`.
   */
  [[nodiscard]] RType* preregister_CAcquireTargetTaskPointerTypeStartup();

  /**
   * Preregisters the startup-owned pointer reflection descriptor for
   * `moho::SimArmy*`.
   */
  [[nodiscard]] RType* preregister_SimArmyPointerTypeStartup();

  /**
   * Preregisters the startup-owned pointer reflection descriptor for
   * `moho::Shield*`.
   */
  [[nodiscard]] RType* preregister_ShieldPointerTypeStartup();

  /**
   * Preregisters the startup-owned pointer reflection descriptor for
   * `moho::CDecalHandle*`.
   */
  [[nodiscard]] RType* preregister_CDecalHandlePointerTypeStartup();

  /**
   * Constructs the startup-owned `scfa::RVectorType<moho::SimArmy*>` descriptor global (installing both vtables) and
   * preregisters it under `typeid(std::vector<moho::SimArmy*>)`.
   */
  [[nodiscard]] RType* preregister_SimArmyVectorTypeStartup();

  /**
   * Reads the element count, then reads that many tracked `moho::SimArmy*` pointers and installs them into the
   * destination `std::vector<moho::SimArmy*>` addressed by `vectorPtr`.
   */
  void DeserializeSimArmyPtrVector(ReadArchive* archive, void* vectorPtr, int version, RRef* ownerRef);

  /**
   * Writes the element count, then writes each `moho::SimArmy*` element as one unowned tracked raw pointer. Signature
   * matches `RType::save_func_t`; the trailing version/owner lanes are unused by this vector body.
   */
  void SerializeSimArmyPtrVector(WriteArchive* archive, void* vectorPtr, int version, RRef* ownerRef);

  /**
   * Forces lazy registration for all preregistered RTTI entries.
   */
  void REF_RegisterAllTypes();

  /**
   * int
   *
   * Returns the type descriptor at an index in the global registration vector.
   */
  const RType* REF_GetTypeIndexed(int index);

  /**
   * Returns the total reflected type count stored in the global type map.
   */
  std::size_t REF_GetTypeCount();

  /**
   * Returns registered reflection descriptor by exact type-name lookup. Changed in our engine implementation (#422): a
   * name that isn't registered is tried once more as `REF_CurrentTypeName` spells it.
   */
  RType* REF_FindTypeNamed(const char* name);

  /**
   * Added in our engine implementation (#422): `name` with every `boost::shared_ptr<` and `boost::weak_ptr<` in it
   * written as `shared_ptr<` / `weak_ptr<`, the names the engine registers those types under; anywhere in the name.
   */
  [[nodiscard]] fa::string REF_CurrentTypeName(const char* name);

  /**
   * Recursively walks base-type lanes and returns one upcasted reflected pointer
   * reference when a compatible base is found.
   */
  RRef REF_UpcastPtr(const RRef& source, const RType* targetType);

  /**
   * Added in our engine implementation: when this points at true, `REF_UpcastPtr` remembers on each
   * thread, per source and target type, the base offset a successful walk found (moho's
   * `lua_FastBindings` sets it).
   */
  extern const bool* REF_UpcastCacheEnabled;

  /**
   * Added in our engine implementation: when this points at true, `REnumType::SetLexical` remembers on each thread the
   * value a name parsed to, per enum type and exact text (moho's `lua_FastEnumNames` sets it).
   */
  extern const bool* REF_EnumNameCacheEnabled;

  /**
   * Builds one temporary `RRef_int` and copies its `(mObj,mType)` pair into
   * caller-owned output storage.
   */
  RRef* PackRRef_int(RRef* out, int* value);

  /**
   * Builds one temporary `RRef_bool` and copies its `(mObj,mType)` pair into
   * caller-owned output storage.
   */
  RRef* PackRRef_bool(RRef* out, bool* value);

  /**
   * Wrapper that assigns `RRef_uint` output lanes into the provided `RRef`.
   */
  RRef* AssignUIntRef(RRef* out, unsigned int* value);

  /**
   * Wrapper that assigns `RRef_ulong` output lanes into the provided `RRef`.
   */
  RRef* AssignULongRef(RRef* out, unsigned long* value);

  /**
   * Wrapper that assigns `RRef_ESTITargetType` output lanes into provided
   * `RRef`.
   */
  RRef* AssignESTITargetTypeRef(RRef* out, moho::ESTITargetType* value);

  /**
   * Wrapper that assigns `RRef_ESquadClass` output lanes into provided `RRef`.
   */
  RRef* AssignESquadClassRef(RRef* out, moho::ESquadClass* value);

  /**
   * Wrapper that materializes one temporary `RRef_EMauiScrollAxis` and copies
   * its object/type lanes into the destination ref.
   */
  RRef* AssignEMauiScrollAxisRef(RRef* out, moho::EMauiScrollAxis* value);

  /**
   * Wrapper that materializes one temporary `RRef_EMauiEventType` and copies
   * its object/type lanes into the destination ref.
   */
  RRef* AssignEMauiEventTypeRef(RRef* out, moho::EMauiEventType* value);

  /**
   * Primary wrapper that materializes one temporary `RRef_EUnitCommandType`
   * and copies its object/type lanes into the destination ref.
   */
  RRef* AssignEUnitCommandTypeRefPrimary(RRef* out, moho::EUnitCommandType* value);

  /**
   * Secondary wrapper that materializes one temporary `RRef_EUnitCommandType`
   * and copies its object/type lanes into the destination ref.
   */
  RRef* AssignEUnitCommandTypeRefSecondary(RRef* out, moho::EUnitCommandType* value);

  /**
   * Materializes one temporary `RRef_EUnitState` and copies `(mObj,mType)`
   * into caller-owned output storage.
   */
  RRef* PackRRef_EUnitState(RRef* out, moho::EUnitState* value);

  /**
   * Materializes one temporary `RRef_EFireState` and copies `(mObj,mType)`
   * into caller-owned output storage.
   */
  RRef* PackRRef_EFireState(RRef* out, moho::EFireState* value);

  /**
   * Materializes one temporary `RRef_ESpecialFileType` and copies
   * `(mObj,mType)` into caller-owned output storage.
   */
  RRef* AssignESpecialFileTypeRefAdapter(RRef* out, moho::ESpecialFileType* value);

  /**
   * Wrapper that materializes one temporary `RRef_EGenericIconType` and copies
   * its object/type lanes into the destination ref.
   */
  RRef* AssignEGenericIconTypeRef(RRef* out, moho::EGenericIconType* value);

  /**
   * Builds a reflected reference for one `moho::CFootPlantManipulator`
   * object pointer with derived-type normalization.
   */
  RRef* RRef_CFootPlantManipulator(RRef* out, moho::CFootPlantManipulator* value);

  /**
   * Wrapper lane that materializes one temporary `RRef_CFootPlantManipulator` and copies object/type fields into the
   * destination reference record.
   */
  RRef* AssignCFootPlantManipulatorRef(RRef* out, moho::CFootPlantManipulator* value);

  /**
   * Builds a reflected reference for one `moho::CRotateManipulator` object
   * pointer with derived-type normalization.
   */
  RRef* RRef_CRotateManipulator(RRef* out, moho::CRotateManipulator* value);

  /**
   * Builds a reflected reference for one `moho::CStorageManipulator` object
   * pointer with derived-type normalization.
   */
  RRef* RRef_CStorageManipulator(RRef* out, moho::CStorageManipulator* value);

  /**
   * Builds a reflected reference for one `moho::CThrustManipulator` object
   * pointer with derived-type normalization.
   */
  RRef* RRef_CThrustManipulator(RRef* out, moho::CThrustManipulator* value);

  /**
   * Packs one `RRef_CAcquireTargetTask_P` result into caller-owned output
   * storage.
   */
  RRef* PackRRef_CAcquireTargetTask_P(RRef* out, moho::CAcquireTargetTask** value);

  /**
   * Builds a reflected reference for a `moho::CEffectManagerImpl` object
   * pointer with derived-type normalization.
   */
  RRef* RRef_CEffectManagerImpl(RRef* out, moho::CEffectManagerImpl* value);

  /**
   * Builds one temporary `RRef_CEffectManagerImpl` and copies its
   * `(mObj,mType)` pair into caller-owned output storage.
   */
  RRef* PackRRef_CEffectManagerImpl(RRef* out, moho::CEffectManagerImpl* value);

  /**
   * Builds one temporary `RRef_IEffect` and copies its `(mObj,mType)` pair
   * into caller-owned output storage.
   */
  RRef* PackRRef_IEffect(RRef* out, moho::IEffect* value);

  /**
   * Builds one temporary `RRef_CEfxBeam` and copies its `(mObj,mType)` pair
   * into caller-owned output storage.
   */
  RRef* PackRRef_CEfxBeam(RRef* out, moho::CEfxBeam* value);

  /**
   * Builds one temporary `RRef_CountedPtr_CParticleTexture` and copies its
   * `(mObj,mType)` pair into caller-owned output storage.
   */
  RRef* PackRRef_CountedPtr_CParticleTexture(RRef* out, moho::CountedPtr<moho::CParticleTexture>* value);

  /**
   * Builds one temporary `RRef_SEfxCurve` and copies its `(mObj,mType)` pair
   * into caller-owned output storage.
   */
  RRef* PackRRef_SEfxCurve(RRef* out, moho::SEfxCurve* value);

  /**
   * Builds a reflected reference for one `moho::CEfxEmitter` object pointer
   * with derived-type normalization.
   */
  RRef* RRef_CEfxEmitter(RRef* out, moho::CEfxEmitter* value);

  /**
   * Builds one temporary `RRef_CEfxEmitter` and copies its `(mObj,mType)` pair
   * into caller-owned output storage.
   */
  RRef* PackRRef_CEfxEmitter(RRef* out, moho::CEfxEmitter* value);

  /**
   * Builds a reflected reference for one `moho::CEfxTrailEmitter` object
   * pointer with derived-type normalization.
   */
  RRef* RRef_CEfxTrailEmitter(RRef* out, moho::CEfxTrailEmitter* value);

  /**
   * Builds one temporary `RRef_CEfxTrailEmitter` and copies its `(mObj,mType)`
   * pair into caller-owned output storage.
   */
  RRef* PackRRef_CEfxTrailEmitter(RRef* out, moho::CEfxTrailEmitter* value);

  /**
   * Builds one temporary `RRef_IEffect_P` and copies its `(mObj,mType)` pair
   * into caller-owned output storage.
   */
  RRef* PackRRef_IEffect_P(RRef* out, moho::IEffect** value);

  /**
   * Materializes a temporary `RRef_CollisionBeamEntity` and copies its object
   * and type lanes into the destination reference.
   */
  RRef* AssignCollisionBeamEntityRef(RRef* out, moho::CollisionBeamEntity* value);

  /**
   * Packs one `RRef_Prop` result into caller-owned output storage.
   */
  RRef* PackRRef_Prop(RRef* out, moho::Prop* value);

  /**
   * Builds one temporary `RRef_Entity_P` and copies its `(mObj,mType)` pair
   * into caller-owned output storage.
   */
  RRef* PackRRef_Entity_P(RRef* out, moho::Entity** value);

  /**
   * Materializes one temporary `RRef_WeakPtr_Entity` and copies `(mObj,mType)`
   * into caller-owned output storage.
   */
  RRef* PackRRef_WeakPtr_Entity(RRef* out, moho::WeakPtr<moho::Entity>* value);

  /**
   * Wrapper that materializes one temporary `RRef_EntityDB` and copies its
   * object/type lanes into the destination ref.
   */
  RRef* AssignEntityDBRef(RRef* out, moho::EntityDB* value);

  /**
   * Builds one temporary `RRef_SPhysConstants` and copies its `(mObj,mType)`
   * pair into caller-owned output storage.
   */
  RRef* PackRRef_SPhysConstantsA(RRef* out, moho::SPhysConstants* value);

  /**
   * Secondary pack lane that builds one temporary `RRef_SPhysConstants` and
   * copies its `(mObj,mType)` pair into caller-owned output storage.
   */
  RRef* PackRRef_SPhysConstantsB(RRef* out, moho::SPhysConstants* value);

  /**
   * Wrapper that materializes one temporary `RRef_SPhysBody` and copies its
   * object/type lanes into the destination ref.
   */
  RRef* AssignSPhysBodyRef(RRef* out, moho::SPhysBody* value);

  /**
   * Materializes one temporary `RRef_Unit` and copies `(mObj,mType)` into
   * caller-owned output storage.
   */
  RRef* PackRRef_Unit(RRef* out, moho::Unit* value);

  /**
   * Builds one temporary `RRef_IUnit` and copies its `(mObj,mType)` pair into
   * caller-owned output storage.
   */
  RRef* PackRRef_IUnit(RRef* out, moho::IUnit* value);

  /**
   * Builds one temporary `RRef_WeakPtr_IUnit` and copies its `(mObj,mType)`
   * pair into caller-owned output storage.
   */
  RRef* PackRRef_WeakPtr_IUnit(RRef* out, moho::WeakPtr<moho::IUnit>* value);

  /**
   * Builds one temporary `RRef_PathQueue` and copies its `(mObj,mType)` pair
   * into caller-owned output storage.
   */
  RRef* PackRRef_PathQueue(RRef* out, moho::PathQueue* value);

  /**
   * Builds a reflected reference for one `moho::MotorSinkAway` object pointer
   * with derived-type normalization.
   */
  RRef* RRef_MotorSinkAway(RRef* out, moho::MotorSinkAway* value);

  /**
   * Builds one temporary `RRef_RBlueprint` and copies its `(mObj,mType)` pair
   * into caller-provided storage.
   */
  RRef* PackRRef_RBlueprint(RRef* out, moho::RBlueprint* value);

  /**
   * Thin adapter lane that forwards `{out,value}` into `RRef_RRuleGameRules`.
   */
  RRef* AssignRRuleGameRulesRef(RRef* out, moho::RRuleGameRules* value);

  /**
   * Materializes one temporary `RRef_SRuleFootprintsBlueprint` and copies
   * object/type lanes into `out`.
   */
  RRef* AssignSRuleFootprintsBlueprintRef(RRef* out, moho::SRuleFootprintsBlueprint* value);

  /**
   * Builds one temporary `RRef_ResourceDeposit` and copies its `(mObj,mType)`
   * pair into caller-provided storage.
   */
  RRef* PackRRef_ResourceDeposit(RRef* out, moho::ResourceDeposit* value);

  /**
   * Builds one temporary `RRef_REmitterBlueprint` and copies its
   * `(mObj,mType)` pair into caller-provided storage.
   */
  RRef* PackRRef_REmitterBlueprint(RRef* out, moho::REmitterBlueprint* value);

  /**
   * Builds one temporary `RRef_RBeamBlueprint` and copies its `(mObj,mType)`
   * pair into caller-provided storage.
   */
  RRef* PackRRef_RBeamBlueprint(RRef* out, moho::RBeamBlueprint* value);

  /**
   * Builds one temporary `RRef_RTrailBlueprint` and copies its `(mObj,mType)`
   * pair into caller-provided storage.
   */
  RRef* PackRRef_RTrailBlueprint(RRef* out, moho::RTrailBlueprint* value);

  /**
   * Materializes one temporary `RRef_EntityCategory` and copies object/type
   * lanes into `out`.
   */
  RRef* AssignEntityCategoryRef(RRef* out, moho::EntityCategorySet* value);

  /**
   * Wrapper that materializes one temporary `RRef_COGrid` and copies its
   * object/type lanes into the destination ref.
   */
  RRef* AssignCOGridRef(RRef* out, moho::COGrid* value);

  /**
   * Packs one `RRef_CArmyImpl` result into caller-owned output storage.
   */
  RRef* PackRRef_CArmyImpl(RRef* out, moho::CArmyImpl* value);

  /**
   * Packs one temporary `RRef_SimArmy_P` result into caller-owned output
   * storage by copying the `(mObj,mType)` lane pair.
   */
  RRef* PackRRef_SimArmy_P(RRef* out, moho::SimArmy** value);

  /**
   * Packs one temporary `RRef_SimArmy` result into caller-owned output storage
   * by copying the `(mObj,mType)` lane pair.
   */
  RRef* PackRRef_SimArmy(RRef* out, moho::SimArmy* value);

  /**
   * Builds one temporary `RRef_LaunchInfoNew` and copies its `(mObj,mType)`
   * pair into caller-owned output storage.
   */
  RRef* PackRRef_LaunchInfoNew(RRef* out, moho::LaunchInfoNew* value);

  /**
   * Builds a reflected reference for one `moho::ArmyLaunchInfo` value pointer.
   */
  RRef* RRef_ArmyLaunchInfo(RRef* out, moho::ArmyLaunchInfo* value);

  /**
   * Builds one temporary `RRef_ArmyLaunchInfo` and copies its `(mObj,mType)`
   * pair into caller-owned output storage.
   */
  RRef* PackRRef_ArmyLaunchInfo(RRef* out, moho::ArmyLaunchInfo* value);

  /**
   * Builds one temporary `RRef_CSimResources` and copies its `(mObj,mType)`
   * pair into caller-provided storage.
   */
  RRef* PackRRef_CSimResources(RRef* out, moho::CSimResources* value);

  /**
   * Builds one temporary `RRef_CAiBrain` and copies its `(mObj,mType)` pair
   * into caller-owned output storage.
   */
  RRef* PackRRef_CAiBrain(RRef* out, moho::CAiBrain* value);

  /**
   * Builds a reflected reference for one `moho::SAssignedLocInfo` value pointer.
   */
  RRef* RRef_SAssignedLocInfo(RRef* out, moho::SAssignedLocInfo* value);

  /**
   * Builds one temporary `RRef_SAssignedLocInfo` and copies its `(mObj,mType)`
   * pair into caller-owned output storage.
   */
  RRef* PackRRef_SAssignedLocInfo(RRef* out, moho::SAssignedLocInfo* value);

  /**
   * Builds a reflected reference for one `moho::SPickUpInfo` value pointer.
   */
  RRef* RRef_SPickUpInfo(RRef* out, moho::SPickUpInfo* value);

  /**
   * Packs one temporary `RRef_CUnitCommand` result into caller-owned output
   * storage.
   */
  RRef* PackRRef_CUnitCommand(RRef* out, moho::CUnitCommand* value);

  /**
   * Packs one temporary `RRef_CUnitCommand_P` result into caller-owned output
   * storage.
   */
  RRef* PackRRef_CUnitCommand_P(RRef* out, moho::CUnitCommand** value);

  /**
   * Packs one `RRef_WeakPtr_CUnitCommand` result into caller-owned output
   * storage.
   */
  RRef* PackRRef_WeakPtr_CUnitCommand(RRef* out, moho::WeakPtr<moho::CUnitCommand>* value);

  /**
   * Packs one `RRef_CUnitCommandQueue` result into caller-owned output
   * storage.
   */
  RRef* PackRRef_CUnitCommandQueue(RRef* out, moho::CUnitCommandQueue* value);

  /**
   * Packs one `RRef_UnitWeapon` result into caller-owned output storage.
   */
  RRef* PackRRef_UnitWeapon(RRef* out, moho::UnitWeapon* value);

  /**
   * Builds a reflected reference for one `moho::UnitWeaponInfo` value pointer.
   */
  RRef* RRef_UnitWeaponInfo(RRef* out, moho::UnitWeaponInfo* value);

  /**
   * Packs one `RRef_UnitWeapon_P` result into caller-owned output storage.
   */
  RRef* PackRRef_UnitWeapon_P(RRef* out, moho::UnitWeapon** value);

  /**
   * Wrapper that assigns `RRef_IdPool` output lanes into the provided `RRef`.
   */
  RRef* AssignIdPoolRef(RRef* out, moho::IdPool* value);

  /**
   * Builds a reflected reference for one `moho::SOffsetInfo` value pointer.
   */
  RRef* RRef_SOffsetInfo(RRef* out, moho::SOffsetInfo* value);

  /**
   * Builds one temporary `RRef_SOffsetInfo` and copies its `(mObj,mType)`
   * pair into caller-owned output storage.
   */
  RRef* PackRRef_SOffsetInfo(RRef* out, moho::SOffsetInfo* value);

  /**
   * Wrapper that materializes one temporary `RRef_HPathCell` and copies its
   * object/type lanes into the destination ref.
   */
  RRef* AssignHPathCellRef(RRef* out, moho::HPathCell* value);

  /**
   * Wrapper that materializes one temporary `RRef_CArmyStatItem_P` and copies
   * its object/type lanes into the destination ref.
   */
  RRef* AssignCArmyStatItemPointerRef(RRef* out, moho::CArmyStatItem** value);

  /**
   * Materializes one temporary `RRef_CEconomyEvent_P` and copies
   * `(mObj,mType)` into caller-owned output storage.
   */
  RRef* PackRRef_CEconomyEvent_P(RRef* out, moho::CEconomyEvent** value);

  /**
   * Wrapper that materializes one temporary `RRef_CEconomyEvent` and copies
   * its object/type lanes into the destination ref.
   */
  RRef* AssignCEconomyEventRef(RRef* out, moho::CEconomyEvent* value);

  /**
   * Materializes one temporary `RRef_CDecalBuffer` and copies
   * `(mObj,mType)` into caller-owned output storage.
   */
  RRef* PackRRef_CDecalBuffer(RRef* out, moho::CDecalBuffer* value);

  /**
   * Materializes one temporary `RRef_CDecalHandle_P` and copies
   * `(mObj,mType)` into caller-owned output storage.
   */
  RRef* PackRRef_CDecalHandle_P(RRef* out, moho::CDecalHandle** value);

  /**
   * Materializes one temporary `RRef_CDecalHandle` and copies
   * `(mObj,mType)` into caller-owned output storage.
   */
  RRef* PackRRef_CDecalHandle(RRef* out, moho::CDecalHandle* value);

  /**
   * Packs one `RRef_CAiAttackerImpl` result into caller-owned output storage.
   */
  RRef* PackRRef_CAiAttackerImpl(RRef* out, moho::CAiAttackerImpl* value);

  /**
   * Builds one temporary `RRef_CAiTransportImpl` and copies its `(mObj,mType)`
   * pair into caller-owned output storage.
   */
  RRef* PackRRef_CAiTransportImpl(RRef* out, moho::CAiTransportImpl* value);

  /**
   * Packs one `RRef_CAiSteeringImpl` result into caller-owned output storage.
   */
  RRef* PackRRef_CAiSteeringImpl(RRef* out, moho::CAiSteeringImpl* value);

  /**
   * Packs one `RRef_CAiSiloBuildImpl` result into caller-owned output storage.
   */
  RRef* PackRRef_CAiSiloBuildImpl(RRef* out, moho::CAiSiloBuildImpl* value);

  /**
   * Registers one reflected base on `typeInfo`, skipping silently when the base type has not been looked up yet.
   * Hoisted here because two TUs had already grown their own file-private copy.
   */
  void AddBaseIfPresent(RType* typeInfo, RType* baseType, std::int32_t offset);

  /**
   * Builds one temporary `RRef_SAiReservedTransportBone` and copies its
   * `(mObj,mType)` pair into caller-owned output storage.
   */
  RRef* PackRRef_SAiReservedTransportBone(RRef* out, moho::SAiReservedTransportBone* value);

  /**
   * Builds one temporary `RRef_SAttachPoint` and copies its `(mObj,mType)`
   * pair into caller-owned output storage.
   */
  RRef* PackRRef_SAttachPoint(RRef* out, moho::SAttachPoint* value);

  /**
   * Builds one temporary `RRef_SPointVector` and copies its `(mObj,mType)`
   * pair into caller-owned output storage.
   */
  RRef* PackRRef_SPointVector(RRef* out, moho::SPointVector* value);

  /**
   * Builds one temporary `RRef_RDebugNavPath` and copies its `(mObj,mType)`
   * pair into caller-owned output storage.
   */
  RRef* PackRRef_RDebugNavPath(RRef* out, moho::RDebugNavPath* value);

  /**
   * Builds one temporary `RRef_RDebugNavWaypoints` and copies its `(mObj,mType)`
   * pair into caller-owned output storage.
   */
  RRef* PackRRef_RDebugNavWaypoints(RRef* out, moho::RDebugNavWaypoints* value);

  /**
   * Builds one temporary `RRef_RDebugNavSteering` and copies its `(mObj,mType)`
   * pair into caller-owned output storage.
   */
  RRef* PackRRef_RDebugNavSteering(RRef* out, moho::RDebugNavSteering* value);

  /**
   * Builds one temporary `RRef_RDebugWeapons` and copies its `(mObj,mType)`
   * pair into caller-owned output storage.
   */
  RRef* PackRRef_RDebugWeapons(RRef* out, moho::RDebugWeapons* value);

  /**
   * Wrapper that materializes one temporary `RRef_CIntel` and copies its
   * object/type lanes into the destination ref.
   */
  RRef* AssignCIntelRef(RRef* out, moho::CIntel* value);

  /**
   * Wrapper that materializes one temporary `RRef_CIntelPosHandle` and copies
   * its object/type lanes into the destination ref.
   */
  RRef* AssignCIntelPosHandleRef(RRef* out, moho::CIntelPosHandle* value);

  /**
   * Wrapper that materializes one temporary `RRef_PositionHistory` and copies
   * its object/type lanes into the destination ref.
   */
  RRef* AssignPositionHistoryRef(RRef* out, moho::PositionHistory* value);

  /**
   * Materializes one temporary `RRef_CUnitMotion` and copies `(mObj,mType)`
   * into caller-owned output storage.
   */
  RRef* PackRRef_CUnitMotion(RRef* out, moho::CUnitMotion* value);

  /**
   * Packs one temporary `RRef_Shield` result into caller-owned output storage
   * by copying the `(mObj,mType)` lane pair.
   */
  RRef* PackRRef_Shield(RRef* out, moho::Shield* value);

  /**
   * Packs one temporary `RRef_Shield_P` result into caller-owned output
   * storage by copying the `(mObj,mType)` lane pair.
   */
  RRef* PackRRef_Shield_P(RRef* out, moho::Shield** value);

  /**
   * Wrapper that assigns `RRef_CRandomStream` output lanes into provided `RRef`.
   */
  RRef* AssignCRandomStreamRef(RRef* out, moho::CRandomStream* value);

  /**
   * Wrapper that materializes one temporary `RRef_CPlatoon` and copies its
   * object/type lanes into the destination ref.
   */
  RRef* AssignCPlatoonRef(RRef* out, moho::CPlatoon* value);

  /**
   * Wrapper that materializes one temporary `RRef_Table` and copies its
   * object/type lanes into the destination ref.
   */
  RRef* AssignTableRef(RRef* out, Table* value);

  class RField
  {
  public:
    const char* mName;
    RType* mType;
    int mOffset;
    /**
     * Access flags: the reference editor lets a field be edited when
     * `(mFlags & 3) == 3`. Blueprint ids and source paths are registered as 1,
     * tunables as 3.
     */
    int mFlags;
    const char* mDesc;

    RField();
    RField(const char* name, RType* type, int offset);
    RField(const char* name, RType* type, int offset, int v, const char* desc);
  };

  class RType : public RObject
  {
  public:
    /**
     * The two construct hooks are what let a type decide how its instances come
     * into being across an archive, instead of being default-built and then
     * filled in field by field. `CSndParams` is the clearest case: its save hook
     * writes an `SParamKey` and clears the write-members flag, and its load hook
     * reads that key back and returns the *shared* descriptor from
     * `FindOrCreateSndParamsByKey`, so both sides of a sync stream keep pointing
     * at one registered descriptor per (cue, bank, cutoff, rpc) tuple.
     */
    using save_construct_args_func_t =
      void (*)(WriteArchive* archive, void* object, int version, RRef* ownerRef, SerSaveConstructArgsResult* result);
    using save_func_t = void (*)(WriteArchive*, void*, int, RRef*);
    using construct_func_t = void (*)(ReadArchive* archive, int version, RRef* ownerRef, SerConstructResult* result);
    using load_func_t = void (*)(ReadArchive*, void*, int, RRef*);
    using new_ref_func_t = RRef (*)();
    using cpy_ref_func_t = RRef (*)(RRef*);
    using delete_func_t = void (*)(void*);
    using ctor_ref_func_t = RRef (*)(void*);
    using mov_ref_func_t = RRef (*)(void*, RRef*);
    using dtr_func_t = void (*)(void*);

    static RType* sType;

    /**
     * hosted directly on `RType` rather than on the served type itself.
     *
     * `LuaPlus::TObject` is a tightly `#pragma pack(push, 4)` tagged-value POD
     * reused inside `union Value`; the original engineers evidently chose not
     * to grow it with a reflection-owned static and centralized this one cache
     * on `RType` instead. Every other Lua runtime type (`Table`, `Proto`,
     * `Udata`, `LClosure`, `lua_State`) caches on its own `T::sType` as usual
     * -- this member is the sole confirmed exception.
     */
    static RType* TObject;

    /**
     * Initializes base reflection descriptor lanes to empty defaults:
     * no handlers, zero size/version, and empty base/field vectors.
     */
    RType();

    /**
     * Lazily resolves and caches the reflection descriptor for `scfa::RType`.
     */
    [[nodiscard]] static RType* StaticGetClass();

    /**
     * Returns the family descriptor (descriptor for scfa::RType).
     */
    [[nodiscard]]
    virtual RType* GetClass() const;

    /**
     * Packs { this, GetFamilyDescriptor() } into the provided handle.
     */
    [[nodiscard]]
    virtual RRef GetDerivedObjectRef();

    /**
     * Invokes the registered default-constructor callback and returns the produced reference, or throws `BadRefCast`
     * when no constructor callback is registered for this type.
     */
    [[nodiscard]] RRef NewRef() const;

    /**
     * Destructor.
     */
    virtual ~RType();

    /**
     * Abstract: provide a label/name string for a given instance pointer.
     * In base RType default ToString uses this label with "%s at 0x%p".
     */
    virtual const char* GetName() const = 0;

    /**
     * Default stringification: "<label> at 0x<ptr>".
     * Returns number of bytes appended.
     */
    virtual fa::string GetLexical(const RRef&) const;

    /**
     * Unknown (base: no-op/false).
     */
    virtual bool SetLexical(const RRef&, const char*) const;

    /**
     * Unknown (observed as zero in base).
     */
    [[nodiscard]]
    virtual const RIndexed* IsIndexed() const;

    /**
     * Unknown (observed as zero in base).
     */
    [[nodiscard]]
    virtual const RIndexed* IsPointer() const;

    /**
     * Unknown (observed as zero in base).
     */
    [[nodiscard]]
    virtual const REnumType* IsEnumType() const;

    /**
     * One-shot registration hook (called by lazy-init).
     */
    virtual void Init();

    /**
     * Finalization: builds indices over 20-byte member records.
     */
    virtual void Finish();

    /**
     * Sets RTTI version once (or verifies repeated assignments match).
     */
    void Version(int version);

    /**
     * Add a base-class reference and flatten its fields into this type. - Fails if initialization is already finished
     * (matches original assert). - Appends `base` into `bases_`. - For each field of `base.mType`.
     */
    void AddBase(const RField& field);

    /**
     * Register this type in global registries.
     */
    void RegisterType();

    /**
     * Appends six float fields for one axis-aligned-box payload
     * (`min0/min1/min2/max0/max1/max2`).
     */
    void AddBlueprintAxisAlignedBox3f();

    /**
     * Binary-search a field by its name. Preconditions: - `initFinished_` must be true (indices built, `fields_` sorted
     * by name). - `fields_` is sorted ascending by `RField::mName` (strcmp order).
     */
    const RField* GetFieldNamed(const char* name) const;

    /**
     * Check if `this` is (transitively) derived from `baseType`. If `outOffset` is provided and relation holds,
     * accumulates byte offset from `this` object start to the subobject of type `baseType`.
     */
    bool IsDerivedFrom(const RType* baseType, int32_t* outOffset) const;

  public:
    bool finished_;
    bool initFinished_;
    int size_;
    int version_;
    save_construct_args_func_t serSaveConstructArgsFunc_;
    save_func_t serSaveFunc_;
    construct_func_t serConstructFunc_;
    load_func_t serLoadFunc_;
    int v8;
    int v9;
    fa::vector<RField> bases_;
    fa::vector<RField> fields_;
    new_ref_func_t newRefFunc_;
    cpy_ref_func_t cpyRefFunc_;
    delete_func_t deleteFunc_;
    ctor_ref_func_t ctorRefFunc_;
    mov_ref_func_t movRefFunc_;
    dtr_func_t dtrFunc_;
    bool v24;

  public:
    /**
     * Appends one reflected field of type `T` at `offset`: asserts the type is still open (`"!mInitFinished"`,
     * reflection.h line 734), then pushes `{name, RTypeOf<T>(), offset}` and hands back the new entry.
     */
    template <class T>
    RField* AddField(
      const char* const name,
      const int offset
    )
    {
      SCFA_ASSERT(!initFinished_);
      fields_.push_back(RField{name, RTypeOf<T>(), offset});
      return &fields_.back();
    }

    /**
     * `AddField<T>(name, offset)`, then the entry's access flags and editor
     * description.
     */
    template <class T>
    RField* AddField(
      const char* const name,
      const int offset,
      const int flags,
      const char* const desc
    )
    {
      RField* const field = AddField<T>(name, offset);
      field->mFlags = flags;
      field->mDesc = desc;
      return field;
    }

    template <class T, class B>
    void AddBase()
    {
      RType* type = const_cast<RType*>(B::StaticGetClass());
      this->AddBase(RField{type->GetName(), type, scfa::BaseSubobjectOffset<T, B>()});
    }
  };

  class Rect2iTypeInfo final : public RType
  {
  public:
    ~Rect2iTypeInfo() override = default;

    /**
     * Constructs the Rect2<int> runtime type descriptor and preregisters it
     * with reflection registry using `typeid(Rect2i)`.
     */
    Rect2iTypeInfo();

    /**
     * Returns the reflection type label string for Rect2<int>.
     */
    [[nodiscard]]
    const char* GetName() const override;

    /**
     * Registers Rect2<int> field metadata (x0/y0/x1/y1) and finalizes the descriptor.
     */
    void Init() override;
  };

  class Rect2fTypeInfo final : public RType
  {
  public:
    ~Rect2fTypeInfo() override = default;

    /**
     * Constructs the Rect2<float> runtime type descriptor and preregisters it
     * with reflection registry using `typeid(Rect2f)`.
     */
    Rect2fTypeInfo();

    /**
     * Returns the reflection type label string for Rect2<float>.
     */
    [[nodiscard]]
    const char* GetName() const override;

    /**
     * Registers Rect2<float> field metadata (x0/y0/x1/y1) and finalizes the descriptor.
     */
    void Init() override;
  };

  namespace detail
  {
    inline constexpr char kSerializationHeaderPath[] = __FILE__;
  } // namespace detail

  /**
   * What `SerSaveLoadHelper<T>` runs to load one object: `T`'s own `MemberDeserialize`. A type that cannot have one
   * (`std::pair`) supplies an overload in its own namespace.
   */
  template <class T>
  void SerLoadMembers(
    ReadArchive* const archive,
    T& object
  )
  {
    object.MemberDeserialize(archive);
  }

  /**
   * What `SerSaveLoadHelper<T>` runs to save one object: `T`'s own
   * `MemberSerialize`, or an overload in `T`'s namespace.
   */
  template <class T>
  void SerSaveMembers(
    WriteArchive* const archive,
    const T& object
  )
  {
    object.MemberSerialize(archive);
  }

  /**
   * Installs `T`'s load/save hooks: the archive loads and saves a `T` through
   * `T::MemberDeserialize` / `T::MemberSerialize`.
   *
   * `Deserialize` / `Serialize` are out of line only where the member is, as a
   * `jmp` or a short forward; otherwise the member is inlined into them.
   * Members take `(archive)`, `(archive, version)` or
   * `(archive, version, ownerRef)`. The enum instantiations `vtable_writers`
   * also lists are unreferenced copies sharing a `PrimitiveSerHelper<E, int>`
   * global's storage, not uses of this template.
   */
  template <class T>
  class SerSaveLoadHelper : public SerHelperBase
  {
  public:
    SerSaveLoadHelper()
      : mLoadCallback(&SerSaveLoadHelper::Deserialize)
      , mSaveCallback(&SerSaveLoadHelper::Serialize)
    {}

    ~SerSaveLoadHelper() = default;

    /**
     * Installs this helper's load/save callbacks on `T`'s type (vtable slot 0, dispatched once by
     * `SerHelperBase::InitNewHelpers`), asserting neither was set (serialization.h lines 84 and 87).
     */
    void Init() override
    {
      RType* const type = RTypeOf<T>();
      if (type->serLoadFunc_ != nullptr) {
        HandleAssertFailure("invariant broken: !type->mSerLoadFunc", 84, detail::kSerializationHeaderPath);
      }
      type->serLoadFunc_ = mLoadCallback;
      if (type->serSaveFunc_ != nullptr) {
        HandleAssertFailure("invariant broken: !type->mSerSaveFunc", 87, detail::kSerializationHeaderPath);
      }
      type->serSaveFunc_ = mSaveCallback;
    }

    /**
     * Reflection load callback that forwards archive-load flow into `T::MemberDeserialize`.
     */
    static void Deserialize(
      ReadArchive* const archive,
      void* const objectPtr,
      const int version,
      RRef* const ownerRef
    )
    {
      T& object = *static_cast<T*>(objectPtr);
      if constexpr (requires { object.MemberDeserialize(archive, version, *ownerRef); }) {
        object.MemberDeserialize(archive, version, *ownerRef);
      } else if constexpr (requires { object.MemberDeserialize(archive, version); }) {
        object.MemberDeserialize(archive, version);
      } else if constexpr (requires { object.MemberDeserialize(archive); }) {
        object.MemberDeserialize(archive);
      } else {
        SerLoadMembers(archive, object);
      }
    }

    /**
     * Reflection save callback that forwards archive-save flow into `T::MemberSerialize`, with the version and the
     * owner reference when `T`'s takes them.
     */
    static void Serialize(
      WriteArchive* const archive,
      void* const objectPtr,
      const int version,
      RRef* const ownerRef
    )
    {
      T& object = *static_cast<T*>(objectPtr);
      if constexpr (requires { object.MemberSerialize(archive, version, *ownerRef); }) {
        object.MemberSerialize(archive, version, *ownerRef);
      } else if constexpr (requires { object.MemberSerialize(archive, version); }) {
        object.MemberSerialize(archive, version);
      } else if constexpr (requires { object.MemberSerialize(archive); }) {
        object.MemberSerialize(archive);
      } else {
        SerSaveMembers(archive, static_cast<const T&>(object));
      }
    }

  public:
    RType::load_func_t mLoadCallback;
    RType::save_func_t mSaveCallback;
  };

  /**
   * Installs `T`'s load-construct hook: the archive builds a `T` through
   * `T::MemberConstruct` instead of default-constructing it and loading the
   * members over it, and frees one it no longer owns with a plain `delete`.
   *
   * `Construct` is out of line only where `MemberConstruct` is, as a 5- or
   * 8-instruction forward (whole-program optimisation drops the arguments
   * `MemberConstruct` never reads, so a 5-instruction one pushes the result
   * alone); otherwise `MemberConstruct` is inlined into it. `Delete` is
   * `delete static_cast<T*>(object)`: the deleting destructor through the
   * vtable for a polymorphic `T`, the destructor and `operator delete`
   * otherwise, and `operator delete` alone for a trivially destructible one.
   */
  template <class T>
  struct SerConstructHelper : SerHelperBase
  {
    SerConstructHelper()
      : mConstructFunc(&SerConstructHelper::Construct)
      , mDeleteFunc(&SerConstructHelper::Delete)
    {}

    /**
     * Installs the construct and delete hooks on `T`'s type, asserting no construct hook was installed before
     * (serialization.h line 231). The delete hook is stored unchecked.
     */
    void Init() override
    {
      RType* const type = RTypeOf<T>();
      if (type->serConstructFunc_ != nullptr) {
        HandleAssertFailure("invariant broken: !type->mSerConstructFunc", 231, detail::kSerializationHeaderPath);
      }
      type->serConstructFunc_ = mConstructFunc;
      type->deleteFunc_ = mDeleteFunc;
    }

    static void Construct(
      ReadArchive* const archive,
      const int version,
      RRef* const ownerRef,
      SerConstructResult* const result
    )
    {
      T::MemberConstruct(*archive, version, *ownerRef, *result);
    }

    static void Delete(
      void* const object
    )
    {
      SCFA_NONVIRTUAL_DESTROY(delete static_cast<T*>(object));
    }

    RType::construct_func_t mConstructFunc;
    RType::delete_func_t mDeleteFunc;
  };

  /**
   * Installs `T`'s save-construct hook: before its members, the archive writes
   * what `T::MemberConstruct` will need to rebuild the object, through
   * `T::MemberSaveConstructArgs`, which also reports how the pointer is owned.
   * Paired with a `SerConstructHelper<T>`, and like it always derived into an
   * empty named struct (`moho::EntitySaveConstruct`) where the per-`T`
   * addresses are cited.
   */
  template <class T>
  struct SerSaveConstructHelper : SerHelperBase
  {
    SerSaveConstructHelper()
      : mSaveConstructArgsFunc(&SerSaveConstructHelper::SaveConstructArgs)
    {}

    /**
     * Installs the save-construct hook on `T`'s type, asserting none was
     * installed before (serialization.h line 189).
     */
    void Init() override
    {
      RType* const type = RTypeOf<T>();
      if (type->serSaveConstructArgsFunc_ != nullptr) {
        HandleAssertFailure(
          "invariant broken: !type->mSerSaveConstructArgsFunc", 189, detail::kSerializationHeaderPath
        );
      }
      type->serSaveConstructArgsFunc_ = mSaveConstructArgsFunc;
    }

    static void SaveConstructArgs(
      WriteArchive* const archive,
      void* const object,
      const int version,
      RRef* const ownerRef,
      SerSaveConstructArgsResult* const result
    )
    {
      static_cast<T*>(object)->MemberSaveConstructArgs(*archive, version, *ownerRef, *result);
    }

    RType::save_construct_args_func_t mSaveConstructArgsFunc;
  };

  /**
   * Canonical template for a `scfa::SerHelperBase`-derived serializer that reads/writes one enum (or other
   * integral-representable) value as a single `IntType` lane. Every instantiation's vtable-writer pair follows the same
   * two-address shape: a dead, `__xc_a`-reachable dynamic initializer at a high address in the 0x00BCxxxx-0x00BDxxxx
   * cluster -- e.g. for `EAlliance`.
   *
   * Each per-T real ctor's tail pushes a plain, unmangled `sub_XXXXXX` cleanup thunk as its `atexit` target. Modeled
   * here as the compiler's own implicit static-destructor registration for a global with a non-trivial destructor: this
   * template declares a real destructor and relies on the compiler to emit the matching registration at each
   * instantiation site, rather than reproducing an explicit `atexit` call.
   *
   * All of the above previously used a hand-rolled `{ mHelperNext, mHelperPrev, mDeserialize/mLoadCallback,
   * mSerialize/mSaveCallback }` raw-struct mimic (sometimes via a per-file or per-cluster generic template of the same
   * shape, e.g. `EnumPrimitiveSerializer<TEnum>` / `PrimitiveEnumSerializer<TEnum>`), each paired with a fabricated
   * eager `Init()`-equivalent call from a bootstrap struct or register_*() free function.
   */
  template <class T, class IntType = int>
  class PrimitiveSerHelper : public SerHelperBase
  {
  public:
    /**
     * Per-instantiation dynamic-initializer addresses (see the class-level comment above for the dead-low-vs-
     * real-high-address pattern each one follows): - See moho/ai/EEconResourceTypeInfo.h.
     */
    PrimitiveSerHelper()
      : mLoadCallback(&PrimitiveSerHelper::Deserialize)
      , mSaveCallback(&PrimitiveSerHelper::Serialize)
    {}

    ~PrimitiveSerHelper() = default;

    /**
     * Reads one `IntType` lane from the archive and stores it into the
     * reflected object as a `T` value.
     */
    static void Deserialize(
      ReadArchive* const archive,
      void* const objectPtr,
      const int,
      RRef* const
    )
    {
      IntType value{};
      archive->ReadInt(&value);
      *static_cast<T*>(objectPtr) = static_cast<T>(value);
    }

    /**
     * Writes the reflected object's `T` value as one `IntType` lane.
     */
    static void Serialize(
      WriteArchive* const archive,
      void* const objectPtr,
      const int,
      RRef* const
    )
    {
      const auto value = *static_cast<const T*>(objectPtr);
      archive->WriteInt(static_cast<int>(value));
    }

    /**
     * Lazily resolves `T`'s RTTI and installs load/save callbacks from this helper object into the type descriptor
     * (vtable slot 0, dispatched by `SerHelperBase::InitNewHelpers`).
     */
    void Init() override
    {
      if (sCachedType == nullptr) {
        sCachedType = LookupRType(typeid(T));
      }
      SCFA_ASSERT(sCachedType->serLoadFunc_ == nullptr);
      sCachedType->serLoadFunc_ = mLoadCallback;
      SCFA_ASSERT(sCachedType->serSaveFunc_ == nullptr);
      sCachedType->serSaveFunc_ = mSaveCallback;
    }

  public:
    RType::load_func_t mLoadCallback;
    RType::save_func_t mSaveCallback;

  private:
    static inline RType* sCachedType = nullptr;
  };

  class REnumType : public RType
  {
  public:
    struct ROptionValue
    {
      int mValue;
      const char* mName;
    };

    /**
     * Constructs enum-type reflection state, zeroes prefix/options lanes, and installs the `REnumType`
     * virtual surface.
     */
    REnumType();

    /**
     * Releases enum option storage and tears down inherited `RType` lanes.
     */
    ~REnumType() override;

    [[nodiscard]]
    fa::string GetLexical(const RRef& ref) const override;

    bool SetLexical(const RRef&, const char*) const override;

    const REnumType* IsEnumType() const override
    {
      return this;
    }

    const fa::vector<ROptionValue>& GetEnumOptions() const
    {
      return mEnumNames;
    }

    const char* StripPrefix(const char*) const;

    /**
     * Scans the enum option table and returns the numeric value for a
     * case-insensitive option-name match.
     */
    bool GetEnumValue(const char*, int*) const;

    void AddEnum(char const* name, int index);

  public:
    const char* mPrefix;
    fa::vector<ROptionValue> mEnumNames;
  };

  class RIndexed
  {
  public:
    virtual RRef SubscriptIndex(void* obj, int ind) const = 0;

    virtual size_t GetCount(void* obj) const = 0;

    /**
     * Base implementation rejects resize/count mutation for non-resizable indexed types.
     */
    virtual void SetCount(void* obj, int count) const;

    /**
     * Base implementation rejects pointer assignment for non-pointer indexed types.
     */
    virtual void AssignPointer(void* obj, const RRef& from) const;
  };

  template <class T>
  class RPointerType;

  /**
   * Common base for pointer-reflection wrappers (`T*`).
   *
   * Owns shared pointer-slot indexed semantics so per-type specializations only
   * recover the type-specific virtual surface from FA.
   */
  class RPointerTypeBase : public RType, public RIndexed
  {
  public:
    RRef SubscriptIndex(void* obj, int ind) const override;
    size_t GetCount(void* obj) const override;
    void SetCount(void* obj, int count) const override;
    void AssignPointer(void* obj, const RRef& from) const override;

    /**
     * Shared indexed-self helper used by specialization thunks.
     */
    [[nodiscard]]
    const RIndexed* AsIndexedSelf() const noexcept;

  protected:
    [[nodiscard]]
    virtual RType* GetPointeeType() const = 0;
  };

  template <>
  class RPointerType<moho::CTaskThread> final : public RPointerTypeBase
  {
  public:
    RPointerType();

    ~RPointerType() override;

    [[nodiscard]]
    const char* GetName() const override;

    [[nodiscard]]
    fa::string GetLexical(const RRef& ref) const override;

    [[nodiscard]]
    const RIndexed* IsIndexed() const override;

    [[nodiscard]]
    const RIndexed* IsPointer() const override;

    void Init() override;

  protected:
    [[nodiscard]]
    RType* GetPointeeType() const override;
  };

  template <>
  class RPointerType<moho::CAcquireTargetTask> final : public RPointerTypeBase
  {
  public:
    ~RPointerType() override;

    [[nodiscard]]
    const char* GetName() const override;

    [[nodiscard]]
    fa::string GetLexical(const RRef& ref) const override;

    [[nodiscard]]
    const RIndexed* IsIndexed() const override;

    [[nodiscard]]
    const RIndexed* IsPointer() const override;

    /**
     * Upcasts a reflected source reference to `CAcquireTargetTask*` and stores
     * it in the destination pointer slot.
     */
    void AssignPointer(void* obj, const RRef& from) const override;

    void Init() override;

  protected:
    [[nodiscard]]
    RType* GetPointeeType() const override;
  };

  template <>
  class RPointerType<moho::SimArmy> final : public RPointerTypeBase
  {
  public:
    ~RPointerType() override;

    [[nodiscard]]
    const char* GetName() const override;

    [[nodiscard]]
    fa::string GetLexical(const RRef& ref) const override;

    [[nodiscard]]
    const RIndexed* IsIndexed() const override;

    [[nodiscard]]
    const RIndexed* IsPointer() const override;

    [[nodiscard]]
    RRef SubscriptIndex(void* obj, int ind) const override;

    [[nodiscard]]
    size_t GetCount(void* obj) const override;

    /**
     * Upcasts a reflected source reference to `SimArmy*` and stores it in the
     * destination pointer slot.
     */
    void AssignPointer(void* obj, const RRef& from) const override;

    void Init() override;

  protected:
    [[nodiscard]]
    RType* GetPointeeType() const override;
  };

  template <>
  class RPointerType<moho::Shield> final : public RPointerTypeBase
  {
  public:
    ~RPointerType() override;

    [[nodiscard]]
    const char* GetName() const override;

    [[nodiscard]]
    fa::string GetLexical(const RRef& ref) const override;

    [[nodiscard]]
    const RIndexed* IsIndexed() const override;

    [[nodiscard]]
    const RIndexed* IsPointer() const override;

    [[nodiscard]]
    RRef SubscriptIndex(void* obj, int ind) const override;

    [[nodiscard]]
    size_t GetCount(void* obj) const override;

    /**
     * Upcasts a reflected source reference to `Shield*` and stores it in the
     * destination pointer slot.
     */
    void AssignPointer(void* obj, const RRef& from) const override;

    void Init() override;

  protected:
    [[nodiscard]]
    RType* GetPointeeType() const override;
  };

  template <>
  class RPointerType<moho::CDecalHandle> final : public RPointerTypeBase
  {
  public:
    ~RPointerType() override;

    [[nodiscard]]
    const char* GetName() const override;

    [[nodiscard]]
    fa::string GetLexical(const RRef& ref) const override;

    [[nodiscard]]
    const RIndexed* IsIndexed() const override;

    [[nodiscard]]
    const RIndexed* IsPointer() const override;

    [[nodiscard]]
    RRef SubscriptIndex(void* obj, int ind) const override;

    [[nodiscard]]
    size_t GetCount(void* obj) const override;

    /**
     * Upcasts a reflected source reference to `CDecalHandle*` and stores it in
     * the destination pointer slot.
     */
    void AssignPointer(void* obj, const RRef& from) const override;

    void Init() override;

  protected:
    [[nodiscard]]
    RType* GetPointeeType() const override;
  };

  template <>
  class RPointerType<moho::RBlueprint> final : public RPointerTypeBase
  {
  public:
    ~RPointerType() override;

    [[nodiscard]]
    const char* GetName() const override;

    [[nodiscard]]
    fa::string GetLexical(const RRef& ref) const override;

    [[nodiscard]]
    const RIndexed* IsIndexed() const override;

    [[nodiscard]]
    const RIndexed* IsPointer() const override;

    /**
     * Builds a reflected reference to the `ind`-th `RBlueprint` in the array
     * the pointer slot addresses (stride `sizeof(RBlueprint)`).
     */
    [[nodiscard]]
    RRef SubscriptIndex(void* obj, int ind) const override;

    /**
     * Returns 1 when the pointer slot is non-null, else 0 (a pointer type
     * holds at most one element).
     */
    [[nodiscard]]
    size_t GetCount(void* obj) const override;

    /**
     * Upcasts a reflected source reference to `RBlueprint*` and stores it in
     * the destination pointer slot.
     */
    void AssignPointer(void* obj, const RRef& from) const override;

    void Init() override;

  protected:
    [[nodiscard]]
    RType* GetPointeeType() const override;
  };

  template <>
  class RPointerType<moho::UnitWeapon> final : public RPointerTypeBase
  {
  public:
    ~RPointerType() override;

    [[nodiscard]]
    const char* GetName() const override;

    [[nodiscard]]
    fa::string GetLexical(const RRef& ref) const override;

    [[nodiscard]]
    const RIndexed* IsIndexed() const override;

    [[nodiscard]]
    const RIndexed* IsPointer() const override;

    /**
     * Builds a reflected reference to the `ind`-th `UnitWeapon` in the array
     * the pointer slot addresses (stride `sizeof(UnitWeapon)`).
     */
    [[nodiscard]]
    RRef SubscriptIndex(void* obj, int ind) const override;

    /**
     * Returns 1 when the pointer slot is non-null, else 0 (a pointer type
     * holds at most one element).
     */
    [[nodiscard]]
    size_t GetCount(void* obj) const override;

    /**
     * Upcasts a reflected source reference to `UnitWeapon*` and stores it in
     * the destination pointer slot.
     */
    void AssignPointer(void* obj, const RRef& from) const override;

    void Init() override;

  protected:
    [[nodiscard]]
    RType* GetPointeeType() const override;
  };

  template <>
  class RPointerType<moho::IAniManipulator> final : public RPointerTypeBase
  {
  public:
    ~RPointerType() override;

    [[nodiscard]]
    const char* GetName() const override;

    [[nodiscard]]
    fa::string GetLexical(const RRef& ref) const override;

    [[nodiscard]]
    const RIndexed* IsIndexed() const override;

    [[nodiscard]]
    const RIndexed* IsPointer() const override;

    /**
     * Upcasts a reflected source reference to `IAniManipulator*` and stores it
     * in the destination pointer slot.
     */
    void AssignPointer(void* obj, const RRef& from) const override;

    void Init() override;

  protected:
    [[nodiscard]]
    RType* GetPointeeType() const override;
  };

  template <>
  class RPointerType<moho::IEffect> final : public RPointerTypeBase
  {
  public:
    /**
     * Builds the descriptor and pre-registers it under `typeid(IEffect*)`. The
     * one instance is `IEffect::GetPointerType`'s function-local static.
     */
    RPointerType();

    ~RPointerType() override;

    [[nodiscard]]
    const char* GetName() const override;

    [[nodiscard]]
    fa::string GetLexical(const RRef& ref) const override;

    [[nodiscard]]
    const RIndexed* IsIndexed() const override;

    [[nodiscard]]
    const RIndexed* IsPointer() const override;

    /**
     * Upcasts a reflected source reference to `IEffect*` and stores it in the
     * destination pointer slot.
     */
    void AssignPointer(void* obj, const RRef& from) const override;

    void Init() override;

  protected:
    [[nodiscard]]
    RType* GetPointeeType() const override;
  };

  template <>
  class RPointerType<moho::CUnitCommand> final : public RPointerTypeBase
  {
  public:
    ~RPointerType() override;

    [[nodiscard]]
    const char* GetName() const override;

    [[nodiscard]]
    fa::string GetLexical(const RRef& ref) const override;

    [[nodiscard]]
    const RIndexed* IsIndexed() const override;

    [[nodiscard]]
    const RIndexed* IsPointer() const override;

    /**
     * Upcasts a reflected source reference to `CUnitCommand*` and stores it in
     * the destination pointer slot.
     */
    void AssignPointer(void* obj, const RRef& from) const override;

    void Init() override;

  protected:
    [[nodiscard]]
    RType* GetPointeeType() const override;
  };

  template <>
  class RPointerType<moho::Entity> final : public RPointerTypeBase
  {
  public:
    ~RPointerType() override;

    [[nodiscard]]
    const char* GetName() const override;

    [[nodiscard]]
    fa::string GetLexical(const RRef& ref) const override;

    [[nodiscard]]
    const RIndexed* IsIndexed() const override;

    [[nodiscard]]
    const RIndexed* IsPointer() const override;

    /**
     * Upcasts a reflected source reference to `Entity*` and stores it in the
     * destination pointer slot.
     */
    void AssignPointer(void* obj, const RRef& from) const override;

    void Init() override;

  protected:
    [[nodiscard]]
    RType* GetPointeeType() const override;
  };

  template <>
  class RPointerType<moho::CEconomyEvent> final : public RPointerTypeBase
  {
  public:
    ~RPointerType() override;

    [[nodiscard]]
    const char* GetName() const override;

    [[nodiscard]]
    fa::string GetLexical(const RRef& ref) const override;

    [[nodiscard]]
    const RIndexed* IsIndexed() const override;

    [[nodiscard]]
    const RIndexed* IsPointer() const override;

    /**
     * Upcasts a reflected source reference to `CEconomyEvent*` and stores it
     * in the destination pointer slot.
     */
    void AssignPointer(void* obj, const RRef& from) const override;

    void Init() override;

  protected:
    [[nodiscard]]
    RType* GetPointeeType() const override;
  };

  template <>
  class RPointerType<moho::CLuaConOutputHandler> final : public RPointerTypeBase
  {
  public:
    RPointerType();

    ~RPointerType() override;

    [[nodiscard]]
    const char* GetName() const override;

    [[nodiscard]]
    fa::string GetLexical(const RRef& ref) const override;

    [[nodiscard]]
    const RIndexed* IsIndexed() const override;

    [[nodiscard]]
    const RIndexed* IsPointer() const override;

    void Init() override;

  protected:
    [[nodiscard]]
    RType* GetPointeeType() const override;
  };

  template <>
  class RPointerType<moho::CScriptObject> final : public RPointerTypeBase
  {
  public:
    ~RPointerType() override;

    [[nodiscard]]
    const char* GetName() const override;

    [[nodiscard]]
    fa::string GetLexical(const RRef& ref) const override;

    [[nodiscard]]
    const RIndexed* IsIndexed() const override;

    [[nodiscard]]
    const RIndexed* IsPointer() const override;

    [[nodiscard]]
    RRef SubscriptIndex(void* obj, int ind) const override;

    [[nodiscard]]
    size_t GetCount(void* obj) const override;

    /**
     * Upcasts a reflected source reference to `CScriptObject*` and stores it
     * in the destination pointer slot.
     */
    void AssignPointer(void* obj, const RRef& from) const override;

    void Init() override;

  protected:
    [[nodiscard]]
    RType* GetPointeeType() const override;
  };

  template <>
  class RPointerType<moho::CSndParams> final : public RPointerTypeBase
  {
  public:
    ~RPointerType() override;

    [[nodiscard]]
    const char* GetName() const override;

    [[nodiscard]]
    fa::string GetLexical(const RRef& ref) const override;

    [[nodiscard]]
    const RIndexed* IsIndexed() const override;

    [[nodiscard]]
    const RIndexed* IsPointer() const override;

    [[nodiscard]]
    RRef SubscriptIndex(void* obj, int ind) const override;

    [[nodiscard]]
    size_t GetCount(void* obj) const override;

    void AssignPointer(void* obj, const RRef& from) const override;

    void Init() override;

  protected:
    [[nodiscard]]
    RType* GetPointeeType() const override;
  };

  template <>
  class RPointerType<moho::IFormationInstance> final : public RPointerTypeBase
  {
  public:
    ~RPointerType() override;

    [[nodiscard]]
    const char* GetName() const override;

    [[nodiscard]]
    fa::string GetLexical(const RRef& ref) const override;

    [[nodiscard]]
    const RIndexed* IsIndexed() const override;

    [[nodiscard]]
    const RIndexed* IsPointer() const override;

    /**
     * Upcasts a reflected source reference to `IFormationInstance*` and stores
     * it in the destination pointer slot.
     */
    void AssignPointer(void* obj, const RRef& from) const override;

    void Init() override;

  protected:
    [[nodiscard]]
    RType* GetPointeeType() const override;
  };

  template <>
  class RPointerType<moho::RUnitBlueprint> final : public RPointerTypeBase
  {
  public:
    ~RPointerType() override;

    [[nodiscard]]
    const char* GetName() const override;

    [[nodiscard]]
    fa::string GetLexical(const RRef& ref) const override;

    [[nodiscard]]
    const RIndexed* IsIndexed() const override;

    [[nodiscard]]
    const RIndexed* IsPointer() const override;

    /**
     * Builds a reflected reference to the `ind`-th `RUnitBlueprint` in the
     * array the pointer slot addresses (stride `sizeof(RUnitBlueprint)`).
     */
    [[nodiscard]]
    RRef SubscriptIndex(void* obj, int ind) const override;

    /**
     * Returns 1 when the pointer slot is non-null, else 0 (a pointer type
     * holds at most one element).
     */
    [[nodiscard]]
    size_t GetCount(void* obj) const override;

    /**
     * Upcasts a reflected source reference to `RUnitBlueprint*` and stores it
     * in the destination pointer slot.
     */
    void AssignPointer(void* obj, const RRef& from) const override;

    void Init() override;

  protected:
    [[nodiscard]]
    RType* GetPointeeType() const override;
  };

  template <>
  class RPointerType<moho::ReconBlip> final : public RPointerTypeBase
  {
  public:
    ~RPointerType() override;

    [[nodiscard]]
    const char* GetName() const override;

    [[nodiscard]]
    fa::string GetLexical(const RRef& ref) const override;

    [[nodiscard]]
    const RIndexed* IsIndexed() const override;

    [[nodiscard]]
    const RIndexed* IsPointer() const override;

    /**
     * Upcasts a reflected source reference to `ReconBlip*` and stores it in
     * the destination pointer slot.
     */
    void AssignPointer(void* obj, const RRef& from) const override;

    void Init() override;

  protected:
    [[nodiscard]]
    RType* GetPointeeType() const override;
  };

  template <>
  class RPointerType<moho::CArmyStatItem> final : public RPointerTypeBase
  {
  public:
    ~RPointerType() override;

    [[nodiscard]]
    const char* GetName() const override;

    [[nodiscard]]
    fa::string GetLexical(const RRef& ref) const override;

    [[nodiscard]]
    const RIndexed* IsIndexed() const override;

    [[nodiscard]]
    const RIndexed* IsPointer() const override;

    /**
     * Upcasts one reflected source reference to `CArmyStatItem*` and stores
     * it in the destination pointer slot.
     */
    void AssignPointer(void* obj, const RRef& from) const override;

    void Init() override;

  protected:
    [[nodiscard]]
    RType* GetPointeeType() const override;
  };

  template <class T>
  class RVectorType;

  /**
   * Common base for vector-reflection wrappers (`std::vector<T>`).
   *
   * Owns the shared indexed-container semantics for reflected
   * `std::vector<T>` descriptors so per-element specializations only add
   * the type-specific virtual surface (name/lexical/element (de)serializers).
   *
   * It has the same layout as `RPointerTypeBase` (bases `RType`/`RObject` (via RType)/`RIndexed`)
   * but its own vtables and RTTI: it is the vector base with its own vtable identity.
   */
  class RVectorTypeBase : public RType, public RIndexed
  {
  public:
    /**
     * Shared indexed-self helper used by specialization thunks (returns the
     * `RIndexed` subobject).
     */
    [[nodiscard]]
    const RIndexed* AsIndexedSelf() const noexcept;

  protected:
    [[nodiscard]]
    virtual RType* GetPointeeType() const = 0;
  };

  template <>
  class RVectorType<moho::SimArmy*> final : public RVectorTypeBase
  {
  public:
    /**
     * Frees the RType base's two `fa::vector<RField>` storage lanes (`bases_`, `fields_`), and conditionally deletes
     * `this`.
     */
    ~RVectorType() override;

    /**
     * Builds and caches `"vector<SimArmy*>"` from the element pointer-type name
     * (`moho::SimArmy::GetPointerType()->GetName()`).
     */
    [[nodiscard]]
    const char* GetName() const override;

    /**
     * Renders the reflected vector as `"<base RType lexical>, size=<count>"`.
     */
    [[nodiscard]]
    fa::string GetLexical(const RRef& ref) const override;

    /**
     * Returns the `RIndexed` subobject, or null for a null object.
     */
    [[nodiscard]]
    const RIndexed* IsIndexed() const override;

    /**
     * Wraps `&vec._Myfirst[ind]` (a `moho::SimArmy**` slot) as one
     * `scfa::RRef_SimArmy_P` reference.
     */
    [[nodiscard]]
    RRef SubscriptIndex(void* obj, int ind) const override;

    /**
     * Returns the vector element count `(_Mylast - _Myfirst) / sizeof(SimArmy*)`.
     */
    [[nodiscard]]
    size_t GetCount(void* obj) const override;

    /**
     * Resizes the underlying `std::vector<SimArmy*>` storage to `count`.
     */
    void SetCount(void* obj, int count) const override;

    /**
     * Records the element byte-size (16 = sizeof(std::vector<SimArmy*>)), version 1.
     */
    void Init() override;

  protected:
    [[nodiscard]]
    RType* GetPointeeType() const override;
  };

  /**
   * Writes one RType lifecycle callback lane set (`newRef`, `ctorRef`,
   * `delete`, `destruct`) into the destination type-info object.
   */
  [[nodiscard]] RType* BindRTypeLifecycleCallbacks(
    RType* typeInfo,
    RType::new_ref_func_t newRefFunc,
    RType::ctor_ref_func_t ctorRefFunc,
    RType::delete_func_t deleteFunc,
    RType::dtr_func_t dtrFunc
  ) noexcept;

  /**
   * Byte offset of the `Base` subobject inside `Derived`, for base-class
   * registrations (`RType::AddBase`).
   */
  template <class Derived, class Base>
  [[nodiscard]] inline int BaseSubobjectOffset() noexcept
  {
    static_assert(std::is_base_of_v<Base, Derived>, "Base must be a base of Derived");
    constexpr std::uintptr_t kProbeAddress = 0x1000u;
    auto* const derived = reinterpret_cast<Derived*>(kProbeAddress);
    return static_cast<int>(reinterpret_cast<std::uintptr_t>(static_cast<Base*>(derived)) - kProbeAddress);
  }
  /**
   * Reads one tracked pointer and stores its object as a `T*`: a null pointer reads as null, and an object that is not
   * a `T` throws `SerializationError`. Ownership is left as it is.
   */
  template <class T>
  ReadArchive* ReadArchive::ReadPointer(
    T** const outValue,
    const RRef* const ownerRef
  )
  {
    const TrackedPointerInfo& tracked = ReadRawPointer(this, *ownerRef);
    const RRef source{tracked.object, tracked.type};
    if (source.mObj == nullptr) {
      *outValue = nullptr;
      return this;
    }

    *outValue = source.Upcast<T>();
    if (*outValue == nullptr) {
      throw SerializationError(
        STR_Printf(
          "Archive read failure: expected a pointer to some object of type \"%s\", but found an object of type \"%s\" "
          "instead",
          RTypeOf<T>()->GetName(),
          source.GetTypeName()
        )
          .c_str()
      );
    }
    return this;
  }

  /**
   * `ReadPointer`, for a pointer whose object the reader takes ownership of: the pointer must still be unowned
   * (`"Ownership conflict while loading archive"` otherwise), and it is marked owned once the upcast succeeds.
   */
  template <class T>
  ReadArchive* ReadArchive::ReadPointerOwned(
    T** const outValue,
    const RRef* const ownerRef
  )
  {
    TrackedPointerInfo& tracked = ReadRawPointer(this, *ownerRef);
    if (tracked.object == nullptr) {
      *outValue = nullptr;
      return this;
    }

    if (tracked.state != TrackedPointerState::Unowned) {
      throw SerializationError("Ownership clash while loading an archive");
    }

    const RRef source{tracked.object, tracked.type};
    *outValue = source.Upcast<T>();
    if (*outValue == nullptr) {
      throw SerializationError(
        STR_Printf(
          "Archive read failure: expected a pointer to some object of type \"%s\", but found an object of type \"%s\" "
          "instead",
          RTypeOf<T>()->GetName(),
          source.GetTypeName()
        )
          .c_str()
      );
    }

    tracked.state = TrackedPointerState::Owned;
    return this;
  }

  /**
   * The `boost::shared_ptr<T>` members those bodies call out of line (all formerly per-type helpers in
   * scfa/core/containers/ArchiveSerialization.cpp): Reads one tracked pointer into `*outValue`.
   */
  template <class T>
  ReadArchive* ReadArchive::ReadPointerShared(
    std::shared_ptr<T>* const outValue,
    const RRef* const ownerRef
  )
  {
    using Object = std::remove_cv_t<T>;

    TrackedPointerInfo& tracked = ReadRawPointer(this, *ownerRef);
    if (tracked.object == nullptr) {
      outValue->reset();
      return this;
    }

    if (tracked.state == TrackedPointerState::Unowned) {
      if (tracked.type->deleteFunc_ == nullptr) {
        HandleAssertFailure(
          "invariant broken: ptrinfo.mObj.GetRType()->mDelete", 392, detail::kSerializationHeaderPath
        );
      }
      tracked.sharedPtr = std::shared_ptr<void>(tracked.object, tracked.type->deleteFunc_);
      tracked.state = TrackedPointerState::Shared;
    } else if (tracked.state != TrackedPointerState::Shared) {
      throw SerializationError("Ownership clash while loading an archive");
    } else if (!tracked.sharedPtr) {
      throw SerializationError("Can't tie boost::shared_ptr with other shared pointers.");
    }

    const RRef source{tracked.object, tracked.type};
    if (source.Upcast<Object>() == nullptr) {
      throw SerializationError(
        STR_Printf(
          "Archive read failure: expected a pointer to some object of type \"%s\", but found an object of type \"%s\" "
          "instead",
          RTypeOf<Object>()->GetName(),
          source.GetTypeName()
        )
          .c_str()
      );
    }

    *outValue = std::static_pointer_cast<T>(tracked.sharedPtr);
    return this;
  }
  /**
   * Declared ahead of its definition below: WritePointer names it with explicit template arguments, so it has to be
   * visible where WritePointer is defined, not only where it is instantiated.
   */
  template <class T>
  [[nodiscard]] RRef MakeRRef(T* value);

  /**
   * Writes `value` as a tracked pointer in `state`, owned by `ownerRef`: `WriteRawPointer` of `MakeRRef<T>(value)`.
   */
  template <class T>
  WriteArchive* WriteArchive::WritePointer(
    T* const value,
    const TrackedPointerState state,
    const RRef& ownerRef
  )
  {
    WriteRawPointer(this, MakeRRef<T>(value), state, ownerRef);
    return this;
  }

  namespace detail
  {
    /**
     * The last three dynamic types one `MakeRRef<T>` resolved, most recent
     * first: a `{type_info*, RType*}` table per `T` and per thread.
     */
    struct RecentRegisteredTypes
    {
      struct Entry
      {
        const std::type_info* typeInfo;
        RType* type;
      };

      Entry entries[3];

      /**
       * The reflected type of `info`, from the table when it is there and by `LookupRType` when it is not; either way
       * it moves to the front, pushing the oldest entry out.
       */
      [[nodiscard]] RType* Find(
        const std::type_info& info
      )
      {
        int slot = 0;
        while (slot < 3 &&
               !(entries[slot].typeInfo == &info || (entries[slot].typeInfo && *entries[slot].typeInfo == info))) {
          ++slot;
        }

        RType* type;
        if (slot == 3) {
          type = LookupRType(info);
          slot = 2;
        } else {
          type = entries[slot].type;
        }

        for (; slot > 0; --slot) {
          entries[slot] = entries[slot - 1];
        }
        entries[0] = Entry{&info, type};
        return type;
      }
    };
  } // namespace detail

  /**
   * Added in our engine implementation: fills a caller's type slot from the first lookup and returns it.
   */
  template <class T>
  [[nodiscard]] RType* CachedLookup(
    RType*& slot
  )
  {
    if (!slot) {
      slot = LookupRType(typeid(T));
    }
    return slot;
  }

  /**
   * Added in our engine implementation: as above, for a type the caller holds
   * as a `type_info`.
   */
  [[nodiscard]] inline RType* CachedLookup(
    RType*& slot,
    const std::type_info& typeInfo
  )
  {
    if (!slot) {
      slot = LookupRType(typeInfo);
    }
    return slot;
  }

  /**
   * Added in our engine implementation: the first registered type among several
   * spellings of a name.
   */
  [[nodiscard]] inline RType* REF_FindFirstTypeNamed(
    const std::initializer_list<const char*> names
  )
  {
    for (const char* const name : names) {
      if (!name) {
        continue;
      }
      if (RType* const type = REF_FindTypeNamed(name)) {
        return type;
      }
    }
    return nullptr;
  }

  /**
   * Added in our engine implementation: reads a tracked pointer and upcasts it
   * to `expectedType`.
   */
  template <typename TObject>
  [[nodiscard]] TObject* ReadPointerAs(
    ReadArchive* const archive,
    const RRef& owner,
    RType* const expectedType
  )
  {
    const TrackedPointerInfo tracked = ReadRawPointer(archive, owner);
    if (!tracked.object) {
      return nullptr;
    }

    RRef source{};
    source.mObj = tracked.object;
    source.mType = tracked.type;
    const RRef upcast = REF_UpcastPtr(source, expectedType);
    return static_cast<TObject*>(upcast.mObj);
  }

  /**
   * The object a reflection reference to `object` points at.
   */
  template <class TObject>
  [[nodiscard]] void* CompleteObject(
    TObject* const object,
    const std::int32_t baseOffset
  ) noexcept
  {
    auto* const mutableObject = const_cast<std::remove_cv_t<TObject>*>(object);
    if constexpr (std::is_polymorphic_v<TObject>) {
      if (baseOffset != 0) {
        return dynamic_cast<void*>(mutableObject);
      }
    }
    return mutableObject;
  }

  /**
   * Added in our engine implementation: the reference the code built by hand in each file. Asks the object for its
   * dynamic type and rebases the pointer to it.
   */
  template <class TObject>
  [[nodiscard]] RRef MakeDerivedRef(
    TObject* const object,
    RType* const baseType
  )
  {
    RRef out{};
    out.mObj = nullptr;
    out.mType = baseType;
    if (!object) {
      return out;
    }

    RType* dynamicType = baseType;
    try {
      dynamicType = LookupRType(typeid(*object));
    } catch (...) {
      dynamicType = baseType;
    }

    std::int32_t baseOffset = 0;
    const bool isDerived =
      dynamicType != nullptr && baseType != nullptr && dynamicType->IsDerivedFrom(baseType, &baseOffset);
    if (!isDerived) {
      out.mObj = object;
      out.mType = dynamicType;
      return out;
    }

    out.mObj = CompleteObject(object, baseOffset);
    out.mType = dynamicType;
    return out;
  }

  /**
   * Added in our engine implementation: a class's `GetDerivedObjectRef`: itself, under
   * the type it reports.
   */
  template <class T>
  [[nodiscard]] RRef MakeSelfRef(
    T* const self
  )
  {
    RRef out{};
    out.mObj = self;
    out.mType = self->GetClass();
    return out;
  }

  /**
   * Added in our engine implementation: an `RRef_*` function: `MakeDerivedRef` into `out`, unless
   * `out` is null. The type is looked up only then.
   */
  template <class TObject>
  RRef* WriteDerivedRef(
    RRef* const out,
    TObject* const value,
    RType* (*const baseType)()
  )
  {
    if (!out) {
      return nullptr;
    }

    *out = MakeDerivedRef(value, baseType());
    return out;
  }

  /**
   * Added in our engine implementation: as above, with the type `RTypeOf` finds for the
   * object's static type.
   */
  template <class TObject>
  RRef* WriteDerivedRef(
    RRef* const out,
    TObject* const value
  )
  {
    if (!out) {
      return nullptr;
    }

    *out = MakeDerivedRef(value, RTypeOf<TObject>());
    return out;
  }

  /**
   * Added in our engine implementation: an `RType` teardown lane: empties the field and base
   * lists, unless null.
   */
  template <class TType>
  void ClearTypeLists(
    TType* const typeInfo
  )
  {
    if (typeInfo == nullptr) {
      return;
    }

    typeInfo->fields_ = {};
    typeInfo->bases_ = {};
  }

  /**
   * Added in our engine implementation: the construct step of a TypeInfo's `CtrRef`:
   * default-constructs `T` in `storage` unless it is null, and returns it.
   */
  template <class T>
  T* ConstructInStorage(
    void* const storage
  )
  {
    auto* const object = static_cast<T*>(storage);
    if (object) {
      new (object) T();
    }
    return object;
  }

  /**
   * Added in our engine implementation: a TypeInfo's `Destruct`: destroys the `T` in `storage`
   * unless it is null.
   */
  template <class T>
  void DestructInStorage(
    void* const storage
  )
  {
    auto* const object = static_cast<T*>(storage);
    if (object) {
      SCFA_NONVIRTUAL_DESTROY(object->~T());
    }
  }

  /**
   * Added in our engine implementation: as MakeDerivedRef, for a type that must
   * derive from `staticType`, which it asserts.
   */
  template <class T>
  [[nodiscard]] RRef MakeTypedRef(
    T* object,
    RType* staticType
  )
  {
    RRef out{};
    out.mObj = nullptr;
    out.mType = staticType;
    if (!object) {
      return out;
    }

    RType* dynamicType = staticType;
    try {
      dynamicType = LookupRType(typeid(*object));
    } catch (...) {
      dynamicType = staticType;
    }

    std::int32_t baseOffset = 0;
    const bool derived = dynamicType->IsDerivedFrom(staticType, &baseOffset);
    SCFA_ASSERT(derived);
    if (!derived) {
      out.mObj = object;
      out.mType = dynamicType;
      return out;
    }

    out.mObj = CompleteObject(object, baseOffset);
    out.mType = dynamicType;
    return out;
  }

  /**
   * Added in our engine implementation: declares `Base` as a reflected base of `typeInfo`, the body of every
   * `AddBase_*`. `offset` is where the base sits in the object.
   */
  template <class Base>
  void AddReflectedBase(
    RType* const typeInfo,
    const int offset = 0
  )
  {
    RType* const baseType = RTypeOf<Base>();

    RField baseField{};
    baseField.mName = baseType->GetName();
    baseField.mType = baseType;
    baseField.mOffset = offset;
    baseField.mFlags = 0;
    baseField.mDesc = nullptr;
    typeInfo->AddBase(baseField);
  }

  /**
   * Added in our engine implementation: as AddReflectedBase, for a base type the
   * caller already has.
   */
  inline void AddReflectedBaseType(
    RType* const typeInfo,
    RType* const baseType,
    const int offset = 0
  )
  {
    RField baseField{};
    baseField.mName = baseType->GetName();
    baseField.mType = baseType;
    baseField.mOffset = offset;
    baseField.mFlags = 0;
    baseField.mDesc = nullptr;
    typeInfo->AddBase(baseField);
  }

  /**
   * Added in our engine implementation: as AddReflectedBase, for code that
   * fills `Base::sType` on the way, which RTypeOf doesn't.
   */
  template <class Base>
  void AddReflectedBaseViaSlot(
    RType* const typeInfo,
    const int offset = 0
  )
  {
    RType* baseType = Base::sType;
    if (!baseType) {
      baseType = LookupRType(typeid(Base));
      Base::sType = baseType;
    }

    RField baseField{};
    baseField.mName = baseType->GetName();
    baseField.mType = baseType;
    baseField.mOffset = offset;
    baseField.mFlags = 0;
    baseField.mDesc = nullptr;
    typeInfo->AddBase(baseField);
  }

  /**
   * A reference to `*value` as the object it really is. For a polymorphic `T` whose dynamic type is another, that type
   * is looked up (`detail::RecentRegisteredTypes`), asserted to derive from `T`, and the pointer moved back to the
   * start of the whole object. Otherwise it is `{value, RTypeOf<T>()}`, which for a pointer `T` is the reference to a
   * pointer slot.
   */
  template <class T>
  [[nodiscard]] RRef MakeRRef(
    T* const value
  )
  {
    using Object = std::remove_cv_t<T>;
    RType* const declared = RTypeOf<Object>();
    auto* const object = const_cast<Object*>(value);
    if constexpr (std::is_polymorphic_v<Object>) {
      if (object != nullptr && typeid(*object) != typeid(Object)) {
        thread_local detail::RecentRegisteredTypes sRecent{};
        RType* const runtime = sRecent.Find(typeid(*object));

        std::int32_t baseOffset = 0;
        if (!runtime->IsDerivedFrom(declared, &baseOffset)) {
          HandleAssertFailure("invariant broken: isDer", 458, __FILE__);
        }
        return RRef{CompleteObject(object, baseOffset), runtime};
      }
    }
    return RRef{object, declared};
  }

  /**
   * Reads one element of a reflected container: a value through its own
   * reflected type, owned by the container's owner.
   */
  template <class T>
  void ReadElement(
    ReadArchive* const archive,
    T& value,
    const RRef* const ownerRef
  )
  {
    archive->Read(RTypeOf<T>(), &value, *ownerRef);
  }

  /**
   * Reads one raw-pointer element: a tracked pointer the container does not own.
   */
  template <class T>
  void ReadElement(
    ReadArchive* const archive,
    T*& value,
    const RRef* const ownerRef
  )
  {
    archive->ReadPointer(&value, ownerRef);
  }

  /**
   * Reads one `boost::shared_ptr` element: a tracked pointer shared through the archive.
   */
  template <class T>
  void ReadElement(
    ReadArchive* const archive,
    std::shared_ptr<T>& value,
    const RRef* const ownerRef
  )
  {
    archive->ReadPointerShared(&value, ownerRef);
  }

  /**
   * Writes one element of a reflected container: a value through its own
   * reflected type, owned by the container's owner.
   */
  template <class T>
  void WriteElement(
    WriteArchive* const archive,
    const T& value,
    const RRef* const ownerRef
  )
  {
    archive->Write(RTypeOf<T>(), &value, *ownerRef);
  }

  /**
   * Writes one raw-pointer element as an unowned tracked pointer.
   */
  template <class T>
  void WriteElement(
    WriteArchive* const archive,
    T* const& value,
    const RRef* const ownerRef
  )
  {
    archive->WritePointer(value, TrackedPointerState::Unowned, *ownerRef);
  }

  /**
   * Writes one `boost::shared_ptr` element as a shared tracked pointer.
   */
  template <class T>
  void WriteElement(
    WriteArchive* const archive,
    const std::shared_ptr<T>& value,
    const RRef* const ownerRef
  )
  {
    archive->WritePointer(value.get(), TrackedPointerState::Shared, *ownerRef);
  }
} // namespace scfa
