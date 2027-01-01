// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/unit/core/UserUnitPrivate.h"
#include "moho/command/SSTICommandIssueData.h"
#include "moho/resource/CSimResources.h"
#include "moho/net/CClientManagerImpl.h"
#include "moho/net/PeerFeatures.h"
#include "moho/sim/ISTIDriver.h"
#include "moho/sim/PlannedFactoryProxy.h"
#include "moho/ui/BuildSnap.h"
#include "moho/ui/UserWaypointFollowers.h"

#include <algorithm>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

/**
 * Added in our engine implementation (`ui_TransportPreOrders`): orders for units inside a transport, sent
 * when they leave it.
 */
bool moho::ui_TransportPreOrders = false;

/**
 * Added in our engine implementation (`ui_QueueOverReclaim`): a structure that one of this client's queued reclaim
 * orders targets doesn't block building placement, so a replacement can be queued behind the reclaim.
 */
bool moho::ui_QueueOverReclaim = false;

/**
 * Added in our engine implementation (`ui_QueueOverDying`): a dead structure whose body is still there doesn't block
 * building placement, so its replacement can be queued while it falls.
 */
bool moho::ui_QueueOverDying = false;

namespace
{
  /**
   * Client-side transport pre-order state, keyed by entity id so `sizeof(UserUnit)` stays 0x3E8.
   */
  std::unordered_map<std::uint32_t, std::vector<moho::SSTICommandIssueData>> sTransportPreOrders;
  std::unordered_map<std::uint32_t, moho::math::Vector3f> sSelectionBracketPositionOverrides;
  std::unordered_map<std::int32_t, std::uint32_t> sDispatchedPreOrderBuilders;
  std::unordered_map<std::uint32_t, std::int32_t> sDisembarkedWaitStartTick; // game tick the unit began to wait
  // Carried units the player picked through their drop hologram, until they land: SelectUnits keeps
  // these selected (FAF's UI restores a saved selection through it) and sends any other carried unit's
  // selection to its transport.
  std::unordered_set<std::uint32_t> sPickedCargo;

  /**
   * Added in our engine implementation (`ui_QueueOverDying`): a unit on the ground whose orders in
   * `sTransportPreOrders` wait for a place, not for a transport: a dying structure still stands where the first one is
   * to build.
   */
  struct SPlaceWait
  {
    std::int32_t mOrderId{0}; // the first order and its place when this wait began
    moho::math::Vector3f mPlace{0.0f, 0.0f, 0.0f};
    std::int32_t mSinceTick{0};
    bool mWalked{false};                                 // it was sent to the place, which happens once
    moho::WeakPtr<moho::UserCommandIssueHelper> mWalk{}; // that move, as long as it is in the queue
  };
  std::unordered_map<std::uint32_t, SPlaceWait> sPlaceWaits;

  /**
   * Drops what `ui_TransportPreOrders` keeps for carried units; the orders that wait for a place stay.
   */
  void ClearCargoPreOrderState()
  {
    sPickedCargo.clear();
    std::erase_if(sTransportPreOrders, [](const auto& entry) {
      return !sPlaceWaits.contains(entry.first);
    });
    sSelectionBracketPositionOverrides.clear();
    sDispatchedPreOrderBuilders.clear();
    sDisembarkedWaitStartTick.clear();
  }

  /**
   * Pre-orders whose order carries no usable command id get one from here. UI Lua numbers are floats
   * (`LUA_NUMBER=float`), exact only up to 2^24, and `GetCommandQueue` / `DeleteCommand` pass ids
   * through them, so these ids count down from 0x00FFFFFF: exact in a float, and far above the ids
   * command source 0 hands out (source << 24 | counter) before a game ends.
   */
  constexpr std::int32_t kFirstPreOrderCommandId = 0x00FFFFFF;
  std::int32_t sNextPreOrderCommandId = kFirstPreOrderCommandId;

  void AssignPreOrderCommandId(
    moho::SSTICommandIssueData& order
  )
  {
    const auto commandId = static_cast<std::uint32_t>(order.nextCommandId);
    if (order.nextCommandId <= 0 || (commandId & 0xFF000000u) == 0xFF000000u) {
      order.nextCommandId = sNextPreOrderCommandId--;
    }
  }

  /**
   * True when both queues hold the same command ids in the same order, i.e. the units got the same orders.
   */
  [[nodiscard]] bool SamePreOrderChain(
    const std::vector<moho::SSTICommandIssueData>& lhs,
    const std::vector<moho::SSTICommandIssueData>& rhs
  )
  {
    return std::equal(lhs.begin(), lhs.end(), rhs.begin(), rhs.end(), [](const auto& left, const auto& right) {
      return left.nextCommandId == right.nextCommandId;
    });
  }

  void WarnFocusArmyUnitDamagedCallbackError(const std::exception& exception) noexcept;
  constexpr const char* kOverlayCategoryAntiAir = "OVERLAYANTIAIR";
  constexpr const char* kOverlayCategoryDirectFire = "OVERLAYDIRECTFIRE";
  constexpr const char* kOverlayCategoryAntiNavy = "OVERLAYANTINAVY";

  enum class UserUnitIntelLane : std::int32_t
  {
    None = 0,
    Vision = 1,
    WaterVision = 2,
    Radar = 3,
    Sonar = 4,
    Omni = 5,
    RadarStealthField = 6,
    SonarStealthField = 7,
    CloakField = 8,
    Jammer = 9,
    Spoof = 10,
    Cloak = 11,
    RadarStealth = 12,
    SonarStealth = 13,
  };

  constexpr std::uint32_t kIntelRangeMagnitudeMask = 0x7FFFFFFFu;
  constexpr std::uint8_t kToggleCapJamming = 0x04u;
  constexpr std::uint8_t kToggleCapIntel = 0x08u;
  constexpr std::uint8_t kToggleCapStealth = 0x20u;
  constexpr std::int32_t kRangeCategoryAll = 6;

  // The weapon snapshot the client reads here is the very `UnitWeaponInfo` the
  // sim publishes into `SSTIUnitVariableData::mWeaponInfo` (Unit.h), so it is
  // named directly rather than re-declared.

  // The factory build-queue row type and the published queue itself are owned by
  // `moho/ui/UiRuntimeTypes.{h,cpp}` (`moho::FactoryQueueDisplayItem`,
  // `moho::sCurrentBuildQueue`).

  // UserCommandQueue and its two sub-runs are real types now, declared in
  // moho/command/UserCommandQueue.h so the layout is stated once instead of
  // living as a reinterpret view over an opaque forward declaration.

} // namespace

namespace moho
{
  const IUnit* GetIUnitBridge(
    const UserUnit* const self
  ) noexcept
  {
    return self;
  }

  IUnit* GetIUnitBridge(
    UserUnit* const self
  ) noexcept
  {
    return self;
  }
} // namespace moho

namespace
{

  /**
   * Tests one unit-state bit in the `UserUnit` IUnit-bridge state mask.
   */
  [[nodiscard]] bool IUnitBridgeIsUnitState(
    const IUnit* const bridge,
    const EUnitState state
  ) noexcept
  {
    if (bridge == nullptr) {
      return false;
    }

    const std::uint32_t stateIndex = static_cast<std::uint32_t>(state);
    if (stateIndex >= 64u) {
      return false;
    }

    // The bridge is `UserUnit`'s `IUnit` base; the state bits are the owning
    // unit's `mUnitVarDat.mUnitStates`.
    const auto* const unit = static_cast<const UserUnit*>(bridge);
    const std::uint64_t stateMask = (std::uint64_t{1} << stateIndex);
    return (unit->mUnitVarDat.mUnitStates & stateMask) != 0u;
  }

  /**
   * `UserEntity::mVisionHandle`, reached from a `UserUnit*`.
   */
  [[nodiscard]] VisionDB::Handle*& GetUserUnitVisionHandle(
    UserUnit* const self
  ) noexcept
  {
    return self->mVisionHandle;
  }

  /**
   * Takes one entity out of the player's current selection. Works on a copy of the session selection and only
   * republishes when the entity really was selected, so a unit going busy off-screen never disturbs the selection.
   */
  void DeselectFromSessionSelection(
    UserEntity* const entity
  ) noexcept
  {
    if (entity == nullptr || entity->mSession == nullptr) {
      return;
    }

    WeakSet<UserEntity> selection(entity->mSession->mSelection);
    if (selection.Find(entity) == selection.end()) {
      return;
    }

    (void)selection.Remove(entity);
    entity->mSession->SetSelection(selection);
  }

  /**
   * Files one unit into its army's quick-select avatar run. The scan skips lanes whose weak reference has already gone
   * stale and inserts before the first surviving avatar that outranks the new unit, appending when none does.
   */
  void AddArmyAvatar(
    UserArmy* const army,
    UserUnit* const unit
  )
  {
    if (unit == nullptr) {
      return;
    }

    const IUnit* const unitBridge = unit;
    fa::vector<WeakPtr<UserUnit>>& avatars = army->mAvatars;
    for (WeakPtr<UserUnit>* it = avatars.begin(); it != avatars.end(); ++it) {
      const UserUnit* const avatar = it->GetObjectPtr();
      if (avatar == nullptr) {
        continue;
      }

      const std::int32_t unitPriority = unitBridge->GetBlueprint()->General.QuickSelectPriority;
      const IUnit* const avatarBridge = avatar;
      if (avatarBridge->GetBlueprint()->General.QuickSelectPriority > unitPriority) {
        avatars.insert(it, WeakPtr<UserUnit>(unit));
        return;
      }
    }

    avatars.push_back(WeakPtr<UserUnit>(unit));
  }

  /**
   * Inserts one `UserUnit` into the owning army idle-engineer weak set.
   */
  [[nodiscard]] bool InsertIdleEngineerWeakSetEntry(
    UserUnit* const unit,
    UserArmy* const army
  ) noexcept
  {
    if (unit == nullptr || army == nullptr) {
      return false;
    }

    return army->mEngineers.Add(unit).second;
  }

  /**
   * Inserts one `UserUnit` into the owning army idle-factory weak set.
   */
  [[nodiscard]] bool InsertIdleFactoryWeakSetEntry(
    UserUnit* const unit,
    UserArmy* const army
  ) noexcept
  {
    if (unit == nullptr || army == nullptr) {
      return false;
    }

    return army->mFactories.Add(unit).second;
  }

  /**
   * Erases `unit`'s record from the army's quick-select avatar run (`UserArmy::mAvatars`):
   * finds the first `WeakPtr<UserUnit>` naming it, then `erase`s it.
   */
  void UnregisterUserArmyPrioritySelectionSlot(
    UserUnit* const unit,
    UserArmy* const army
  ) noexcept
  {
    if (army == nullptr || unit == nullptr) {
      return;
    }

    fa::vector<WeakPtr<UserUnit>>& avatars = army->mAvatars;
    for (auto it = avatars.begin(); it != avatars.end(); ++it) {
      if (it->GetObjectPtr() == unit) {
        (void)avatars.erase(it);
        return;
      }
    }
  }

  /**
   * Resolves one command-manager active range and returns whether it is empty.
   */
  [[nodiscard]] bool IsUserCommandManagerQueueEmpty(
    const UserCommandQueue* const manager
  ) noexcept
  {
    const scfa::fastvector_n<WeakPtr<UserCommandIssueHelper>, 2>* const queueRange =
      ResolveUserCommandQueueRange(manager);
    return queueRange == nullptr || queueRange->empty();
  }

  /**
   * Returns whether one `UserUnit` is currently idle enough for dock-target
   * candidate selection (not busy and no pending command queue entries).
   */
  [[nodiscard]] bool IsDockTargetQueueIdle(
    const UserUnit* const unit
  ) noexcept
  {
    if (unit == nullptr || unit->mUnitVarDat.mIsBusy != 0u) {
      return false;
    }

    const scfa::fastvector_n<WeakPtr<UserCommandIssueHelper>, 2>* const queueRange =
      ResolveUserCommandQueueRange(unit->GetCommandQueue());
    return queueRange != nullptr && queueRange->empty();
  }

  /**
   * Consumes pending command-issue slots whose due sequence is <= `seqNo`, marks resolved links dirty, then rebuilds
   * resolved-link storage back to inline mode when any slot was consumed.
   */
  void AdvanceUserCommandManagerBySeq(
    UserCommandQueue* const managerPtr,
    const std::int32_t seqNo
  ) noexcept
  {
    while (!managerPtr->issueQueue.empty() && (managerPtr->issueQueue.front().mCommandId - seqNo) <= 0) {
      managerPtr->issueQueue.pop_front();
      managerPtr->resolvedLinksDirty = 1u;
    }

    if (managerPtr->resolvedLinksDirty == 0u) {
      return;
    }

    managerPtr->resolvedLinks.ResetStorageToInline();
  }
} // namespace

namespace moho
{
  /**
   * Resolves one command-target entity owner when target type is `Entity` (`1`) and the weak-owner slot is non-null;
   * returns null otherwise.
   */
  [[nodiscard]] UserEntity* DecodeEntityFromCommandTargetIfEntity(
    const UserTarget* const target
  ) noexcept
  {
    return target->targetType == UserTargetType::Entity ? target->targetEntity.GetObjectPtr() : nullptr;
  }
  /**
   * Resolves one command-target world position: returns entity position when target type is `Entity` and weak owner
   * resolves, returns inline target position for `Position`, otherwise returns `Invalid<moho::math::Vector3f>()`.
   */
  [[nodiscard]] moho::math::Vector3<float> ResolvePositionFromTarget(
    const UserTarget& target
  ) noexcept
  {
    if (target.targetType == UserTargetType::Position) {
      return target.position;
    }

    if (target.targetType == UserTargetType::Entity) {
      if (UserEntity* const targetEntity = target.targetEntity.GetObjectPtr(); targetEntity != nullptr) {
        return targetEntity->mVariableData.mCurTransform.pos_;
      }
    }

    return InvalidCommandQueuePosition();
  }
} // namespace moho

namespace
{

  /**
   * The intel lanes the sim replicates into every entity. The pad-struct that used to stand here declared these eight
   * `uint32`s over a `UserUnit*`.
   */
  [[nodiscard]] const SSTIIntelAttributes& GetIntelRanges(
    const UserUnit* const self
  ) noexcept
  {
    return self->mVariableData.mIntelAttributes;
  }

  [[nodiscard]] std::uint32_t GetIntelRangeMagnitude(
    const UserUnit* const self,
    const UserUnitIntelLane intel
  ) noexcept
  {
    const SSTIIntelAttributes& ranges = GetIntelRanges(self);

    switch (intel) {
    case UserUnitIntelLane::None:
      return ranges.vision & kIntelRangeMagnitudeMask;
    case UserUnitIntelLane::Vision:
      return ranges.waterVision & kIntelRangeMagnitudeMask;
    case UserUnitIntelLane::WaterVision:
      return ranges.radar & kIntelRangeMagnitudeMask;
    case UserUnitIntelLane::Radar:
      return ranges.sonar & kIntelRangeMagnitudeMask;
    case UserUnitIntelLane::Sonar:
      return ranges.omni & kIntelRangeMagnitudeMask;
    case UserUnitIntelLane::Spoof:
      return ranges.cloak & kIntelRangeMagnitudeMask;
    case UserUnitIntelLane::Cloak:
      return ranges.radarStealth & kIntelRangeMagnitudeMask;
    case UserUnitIntelLane::RadarStealth:
      return ranges.sonarStealth & kIntelRangeMagnitudeMask;
    case UserUnitIntelLane::Omni:
    case UserUnitIntelLane::RadarStealthField:
    case UserUnitIntelLane::SonarStealthField:
    case UserUnitIntelLane::CloakField:
    case UserUnitIntelLane::Jammer:
    case UserUnitIntelLane::SonarStealth:
      return 0u;
    }
    return 0u;
  }

  [[nodiscard]] float GetIntelRangeAsFloat(
    const UserUnit* const self,
    const UserUnitIntelLane intel
  ) noexcept
  {
    return static_cast<float>(GetIntelRangeMagnitude(self, intel));
  }

  [[nodiscard]] const UnitWeaponInfo* GetWeaponInfoBegin(
    const UserUnit* const self
  ) noexcept
  {
    return self->mUnitVarDat.mWeaponInfo.data();
  }

  [[nodiscard]] const UnitWeaponInfo* GetWeaponInfoEnd(
    const UserUnit* const self
  ) noexcept
  {
    return self->mUnitVarDat.mWeaponInfo.data() + self->mUnitVarDat.mWeaponInfo.size();
  }

  [[nodiscard]] bool ContainsBlueprintCategory(
    const EntityCategorySet& categorySet,
    const REntityBlueprint* const blueprint
  ) noexcept
  {
    return blueprint != nullptr && categorySet.Bits().Contains(blueprint->mBlueprintOrdinal);
  }

  [[nodiscard]] bool WeaponAllowsBlueprint(
    const UnitWeaponInfo& weaponInfo,
    const REntityBlueprint* const blueprint
  ) noexcept
  {
    if (!weaponInfo.mCat1.Bits().mWords.empty() && ContainsBlueprintCategory(weaponInfo.mCat1, blueprint)) {
      return false;
    }
    if (!weaponInfo.mCat2.Bits().mWords.empty() && !ContainsBlueprintCategory(weaponInfo.mCat2, blueprint)) {
      return false;
    }
    return true;
  }

  [[nodiscard]] bool IsUnitInOverlayCategory(
    const UserUnit* const unit,
    const char* const categoryName
  )
  {
    fa::string category{};
    category.assign_owned(categoryName != nullptr ? categoryName : "");
    const UserEntity* const entityView = unit;
    return entityView != nullptr && entityView->IsInCategory(category);
  }

  [[nodiscard]] bool CanReuseSharedPoseForSkeleton(
    const std::shared_ptr<CAniPose>& sharedPose,
    const std::shared_ptr<const CAniSkel>& skeleton
  )
  {
    if (!sharedPose || !skeleton) {
      return false;
    }

    return sharedPose->GetSkeleton().get() == skeleton.get();
  }

  [[nodiscard]] float PlanarDistanceXZ(
    const moho::math::Vector3<float>& from,
    const moho::math::Vector3<float>& to
  ) noexcept
  {
    const float dx = to.x - from.x;
    const float dz = to.z - from.z;
    return std::sqrt((dx * dx) + (dz * dz));
  }

} // namespace

namespace moho
{
  /**
   * Bridge exposing the file-local ResolveHelperBuildCount to the `cfunc_DecreaseBuildCountInQueueL` worker in Sim.cpp.
   * The worker holds command-issue helpers as the canonical `UserCommandIssueHelper`.
   */
  std::int32_t QueuedBuildCommandCount(
    const UserCommandIssueHelper& helper
  ) noexcept
  {
    return ResolveHelperBuildCount(helper);
  }

  /**
   * Bridge exposing the file-local `IsDockTargetQueueIdle` to the `cfunc_IssueDockCommandL` worker in
   * CCommandLuaFunctionRegistrations.cpp.
   */
  bool USERUNIT_IsDockTargetIdle(
    const UserUnit* const unit
  ) noexcept
  {
    return IsDockTargetQueueIdle(unit);
  }

  /**
   * Bridge exposing the file-local `GetLastQueuedUserCommandHelper` to the `cfunc_IssueDockCommandL` worker.
   */
  const UserCommandIssueHelper* GetLastQueuedUserCommandAnchor(
    const UserUnit* const unit
  ) noexcept
  {
    if (unit == nullptr) {
      return nullptr;
    }

    UserCommandQueue* const manager = const_cast<UserUnit*>(unit)->GetCommandQueue();
    if (manager == nullptr) {
      return nullptr;
    }

    return GetLastQueuedUserCommandHelper(manager);
  }

  /**
   * Walks one unit's active command queue and collects the target unit blueprints referenced by every pending `Upgrade`
   * command into `out`.
   */
  void CollectUpgradeCommandTargetBlueprints(
    UserUnit* const unit,
    fa::list<const RUnitBlueprint*>& out
  )
  {
    scfa::fastvector_n<WeakPtr<UserCommandIssueHelper>, 2>* const queue =
      RebuildAndGetUserUnitManagerQueue(unit->mManager);
    if (queue == nullptr) {
      return;
    }

    for (const WeakPtr<UserCommandIssueHelper>& link : *queue) {
      UserCommandIssueHelper* const helper = link.GetObjectPtr();
      if (helper == nullptr) {
        continue;
      }

      if (ResolveHelperCommandType(*helper) != EUnitCommandType::UNITCOMMAND_Upgrade) {
        continue;
      }

      scfa::RRef entityRef{};
      entityRef = scfa::MakeRRef<moho::REntityBlueprint>(helper->mConstantData.blueprint);
      // The reference `RRef_REntityBlueprint` builds describes the blueprint
      // *object*, and `upcast.mObj` is used as one below, so the target is the
      // class descriptor. `GetPointerType()` is the descriptor for
      // `RUnitBlueprint*`; `REF_UpcastPtr` would walk the object's base list
      // looking for it, never find it, and hand back a null `mObj`.
      const scfa::RRef upcast = scfa::REF_UpcastPtr(entityRef, RUnitBlueprint::StaticGetClass());
      if (upcast.mObj != nullptr) {
        out.push_back(static_cast<const RUnitBlueprint*>(upcast.mObj));
      }
    }
  }
} // namespace moho

namespace
{

  /**
   * Emits one fixed warning when the focus-army-damaged Lua callback throws.
   */
  void WarnFocusArmyUnitDamagedCallbackError(
    const std::exception& exception
  ) noexcept
  {
    const char* const message = exception.what() != nullptr ? exception.what() : "";
    scfa::Warnf("Failure while running '/lua/ui/game/gamemain.lua:OnFocusArmyUnitDamaged': %s", message);
  }
} // namespace

CScrLuaMetatableFactory<UserUnit> CScrLuaMetatableFactory<UserUnit>::sInstance{};
namespace moho
{

  UserCommandIssueHelper* ResolveUserUnitFrontCommandIssueHelper(
    UserCommandQueue* const manager
  ) noexcept
  {
    if (manager == nullptr) {
      return nullptr;
    }

    const scfa::fastvector_n<WeakPtr<UserCommandIssueHelper>, 2>* const queueVector =
      RebuildAndGetUserUnitManagerQueue(manager);
    if (queueVector == nullptr) {
      return nullptr;
    }

    for (const WeakPtr<UserCommandIssueHelper>& link : *queueVector) {
      if (link.GetObjectPtr() != nullptr) {
        return link.GetObjectPtr();
      }
    }

    return nullptr;
  }

  /**
   * Returns cached `UserUnit` metatable object from Lua object-factory
   * storage.
   */
  LuaPlus::LuaObject* func_GetUserUnitFactory(
    LuaPlus::LuaObject* const object,
    LuaPlus::LuaState* const state
  )
  {
    return SCR_WriteMetatable<UserUnit>(object, state);
  }
} // namespace moho

namespace
{
  /**
   * The metatable the `CScriptObject` sub-object is built against, fetched
   * through the factory accessor.
   */
  [[nodiscard]] LuaPlus::LuaObject MakeUserUnitScriptMetatable(
    moho::CWldSession* const session
  )
  {
    LuaPlus::LuaObject metatable;
    (void)moho::func_GetUserUnitFactory(&metatable, session != nullptr ? session->mState : nullptr);
    return metatable;
  }
} // namespace

/**
 * Builds one client-side unit from a sim create packet: runs the UserEntity, IUnit and CScriptObject sub-objects,
 * copies the constant data, allocates the primary command queue (and a second one for factories).
 */
UserUnit::UserUnit(
  CWldSession* const session,
  const SCreateUnitParams& params
)
  : UserEntity(*session, params)
  , IUnit()
  , CScriptObject(
      MakeUserUnitScriptMetatable(session),
      LuaPlus::LuaObject(),
      LuaPlus::LuaObject(),
      LuaPlus::LuaObject()
    )
  , mUnitConstDat(params.mConstDat)
  , mUnitVarDat()
  , mCreator()
  , mManager(nullptr)
  , mFactoryManager(nullptr)
  , mSelectionSets()
  , mQueueEmptyCached(false)
  , mIsEngineer(false)
  , mIsFactory(false)
  , mPlannedFactoryChecked(false)
{
  mManager = new UserCommandQueue(this);

  // Factories carry a second queue for what they are building.
  if (IsInCategory(fa::string("FACTORY", 7u))) {
    mFactoryManager = new UserCommandQueue(this);

    // Only a factory that is also a structure counts as one for the
    // idle-factory registry; mobile factories are handled as engineers.
    if (IsInCategory(fa::string("STRUCTURE", 9u))) {
      mIsFactory = true;
    }
  }

  // A unit the blueprint gives a quick-select priority goes into the army's
  // avatar run; everything else is a candidate for the idle engineer registry
  // instead.
  const auto* const unitBlueprint = static_cast<const RUnitBlueprint*>(mParams.mBlueprint);
  if (
    mArmy != nullptr && unitBlueprint != nullptr && unitBlueprint->General.QuickSelectPriority > 0 &&
    !PlannedFactoryManager::IsPlannedProxyUnit(this) // Added in our engine implementation (`ui_FactoryPreOrders`)
  ) {
    AddArmyAvatar(mArmy, this);
    return;
  }

  mIsEngineer = IsInCategory(fa::string("ENGINEER", 8u)) && !IsInCategory(fa::string("COMMAND", 7u)) &&
    !IsInCategory(fa::string("SCOUT", 5u)) && !IsInCategory(fa::string("UNTARGETABLE", 12u));
}

/**
 * Drops the unit from its army's registries, hands its selection to the successor named by
 * `mUnitVarDat.mSelectionInheritorId`, and tears down the per-unit command queues.
 */
UserUnit::~UserUnit()
{
  ClearTransportPreOrders();
  ClearSelectionBracketPositionOverride();
  if (mIsEngineer) {
    // Its id may be given to another unit, which must not follow in its place.
    WAYPOINT_OnOrdered(*this);
  }

  UserEntity* const entityView = this;
  UserArmy* const army = this->mArmy;
  const IUnit* const iunitBridge = GetIUnitBridge(this);

  if (army != nullptr && iunitBridge != nullptr) {
    const RUnitBlueprint* const blueprint = iunitBridge->GetBlueprint();
    if (blueprint != nullptr && blueprint->General.QuickSelectPriority > 0) {
      // Binary lane: `QuickSelectPriority > 0` units are tracked in the
      // UserArmy high-priority selection registry (not in the idle weak-sets).
      UnregisterUserArmyPrioritySelectionSlot(this, army);
    } else if (mQueueEmptyCached) {
      if (mIsFactory) {
        (void)army->mFactories.Remove(this);
      }
      if (mIsEngineer) {
        (void)army->mEngineers.Remove(this);
      }
    }
  }

  // A unit that names a successor hands its selection over on the way out. The
  // successor only joins the selection if this unit was itself selected, so an
  // off-screen death never steals the player's current selection.
  if (static_cast<std::uint32_t>(mUnitVarDat.mSelectionInheritorId) != ToRaw(EEntityIdSentinel::Invalid)) {
    WeakSet<UserEntity> selectionSnapshot(entityView->mSession->mSelection);
    if (selectionSnapshot.Find(entityView) != selectionSnapshot.end()) {
      UserEntity* const inheritor =
        entityView->mSession->LookupEntityId(static_cast<EntId>(mUnitVarDat.mSelectionInheritorId));
      if (inheritor != nullptr) {
        (void)selectionSnapshot.Add(inheritor);
        entityView->mSession->SetSelection(selectionSnapshot);

        if (UserUnit* const inheritorUnit = inheritor->IsUserUnit(); inheritorUnit != nullptr) {
          UserUnit::AddToSelectionSet(inheritorUnit, this);
        }
      }
    }
  }

  mSelectionSets.clear();
  ClearSelectionBracketPositionOverride();

  delete mFactoryManager;
  mFactoryManager = nullptr;
  delete mManager;
  mManager = nullptr;

  if (VisionDB::Handle* const handle = GetUserUnitVisionHandle(this); handle != nullptr) {
    delete handle;
    GetUserUnitVisionHandle(this) = nullptr;
  }
}

void UserUnit::QueueTransportPreOrders(
  const scfa::fastvector<UserUnit*>& units,
  const SSTICommandIssueData& order,
  const bool clearQueue
)
{
  if (!ui_TransportPreOrders || units.empty()) {
    return;
  }
  SSTICommandIssueData groupOrder = order;
  AssignPreOrderCommandId(groupOrder);
  for (UserUnit* const unit : units) {
    if (unit != nullptr) {
      unit->QueueTransportPreOrder(groupOrder, clearQueue);
    }
  }
}

void UserUnit::QueueTransportPreOrder(
  const SSTICommandIssueData& order,
  const bool clearQueue
)
{
  if (!ui_TransportPreOrders) {
    return;
  }
  const std::uint32_t entityId = this->mParams.mEntityId;
  if (order.mCommandType == EUnitCommandType::UNITCOMMAND_Stop) {
    sTransportPreOrders.erase(entityId);
    return;
  }
  SSTICommandIssueData finalOrder = order;
  AssignPreOrderCommandId(finalOrder);

  // Placement is checked before the queue is touched: a rejected build keeps the queue as it was and
  // leaves no empty entry behind (an empty entry would make `HasAnyTransportPreOrders` true).
  if (finalOrder.mCommandType == EUnitCommandType::UNITCOMMAND_BuildMobile && finalOrder.mBlueprint != nullptr) {
    CWldSession* const session = this->mSession != nullptr ? this->mSession : WLD_GetActiveSession();
    if (session != nullptr) {
      const SCoordsVec2 buildPos{finalOrder.mTarget.mPos.x, finalOrder.mTarget.mPos.z};
      SOccupationResult buildInfo{};
      const bool placeable = USERUNIT_CanBeBuiltAt(
        *session, finalOrder.mBlueprint, buildPos, false, &buildInfo, nullptr, 0, finalOrder.nextCommandId
      );
      if (!placeable) {
        scfa::Warnf(
          "TransportPreOrders: Pre-order build rejected (cannot be built at %.1f, %.1f)",
          finalOrder.mTarget.mPos.x,
          finalOrder.mTarget.mPos.z
        );
        return;
      }
      finalOrder.mTarget.mPos = buildInfo.pos;
    }
  }

  auto& queue = sTransportPreOrders[entityId];
  if (clearQueue) {
    queue.clear();
  }
  queue.push_back(finalOrder);
}

void UserUnit::ClearTransportPreOrders()
{
  sPickedCargo.erase(this->mParams.mEntityId);
  sTransportPreOrders.erase(this->mParams.mEntityId);
  sPlaceWaits.erase(this->mParams.mEntityId);
  sDisembarkedWaitStartTick.erase(this->mParams.mEntityId);
  if (sTransportPreOrders.empty()) {
    sDispatchedPreOrderBuilders.clear();
    sDisembarkedWaitStartTick.clear();
  }
}

bool UserUnit::RemoveTransportPreOrderById(
  const std::int32_t commandId
)
{
  bool removed = false;
  for (auto it = sTransportPreOrders.begin(); it != sTransportPreOrders.end();) {
    auto& orders = it->second;
    for (auto orderIt = orders.begin(); orderIt != orders.end();) {
      if (orderIt->nextCommandId == commandId) {
        orderIt = orders.erase(orderIt);
        removed = true;
      } else {
        ++orderIt;
      }
    }
    if (orders.empty()) {
      it = sTransportPreOrders.erase(it);
    } else {
      ++it;
    }
  }
  sDispatchedPreOrderBuilders.erase(commandId);
  return removed;
}

bool UserUnit::UpdateTransportPreOrderPositionById(
  const std::int32_t commandId,
  const moho::math::Vector3f& newPos
)
{
  bool updated = false;
  CWldSession* const session = WLD_GetActiveSession();

  for (auto& entry : sTransportPreOrders) {
    for (SSTICommandIssueData& order : entry.second) {
      if (order.nextCommandId == commandId) {
        moho::math::Vector3f targetPos = newPos;

        if (
          order.mCommandType == EUnitCommandType::UNITCOMMAND_BuildMobile && order.mBlueprint != nullptr &&
          session != nullptr
        ) {
          const SCoordsVec2 buildPos{newPos.x, newPos.z};
          SOccupationResult buildInfo{};
          const bool placeable = USERUNIT_CanBeBuiltAt(
            *session, order.mBlueprint, buildPos, false, &buildInfo, nullptr, commandId, commandId
          );
          if (!placeable) {
            return false;
          }
          targetPos = buildInfo.pos;
        }

        order.mTarget.mPos = targetPos;
        updated = true;
      }
    }
  }
  return updated;
}

void UserUnit::SetSelectionBracketPositionOverride(
  const moho::math::Vector3f& pos
)
{
  sSelectionBracketPositionOverrides[this->mParams.mEntityId] = pos;
}

void UserUnit::ClearSelectionBracketPositionOverride()
{
  sSelectionBracketPositionOverrides.erase(this->mParams.mEntityId);
}

bool UserUnit::HasSelectionBracketPositionOverride() const
{
  if (!ui_TransportPreOrders) {
    return false;
  }
  const auto it = sSelectionBracketPositionOverrides.find(this->mParams.mEntityId);
  return it != sSelectionBracketPositionOverrides.end();
}

moho::math::Vector3f UserUnit::GetSelectionBracketPositionOverride() const
{
  const auto it = sSelectionBracketPositionOverrides.find(this->mParams.mEntityId);
  if (it != sSelectionBracketPositionOverrides.end()) {
    return it->second;
  }
  return moho::math::Vector3f::ZERO;
}

const std::unordered_map<std::uint32_t, moho::math::Vector3f>& UserUnit::GetAllSelectionBracketPositionOverrides()
{
  return sSelectionBracketPositionOverrides;
}

std::vector<SSTICommandIssueData> UserUnit::GetTransportPreOrders() const
{
  if (!ui_TransportPreOrders && !HoldsOrders()) {
    return {};
  }
  const auto it = sTransportPreOrders.find(this->mParams.mEntityId);
  if (it != sTransportPreOrders.end()) {
    return it->second;
  }
  return {};
}

bool UserUnit::HasTransportPreOrders() const
{
  if (!ui_TransportPreOrders && !HoldsOrders()) {
    return false;
  }
  const auto it = sTransportPreOrders.find(this->mParams.mEntityId);
  return it != sTransportPreOrders.end() && !it->second.empty();
}

bool UserUnit::HasAnyTransportPreOrders()
{
  if (!ui_TransportPreOrders && sPlaceWaits.empty()) {
    return false;
  }
  return !sTransportPreOrders.empty();
}

const std::unordered_map<std::uint32_t, std::vector<moho::SSTICommandIssueData>>& UserUnit::GetAllTransportPreOrders()
{
  return sTransportPreOrders;
}

void UserUnit::MarkCargoPicked(
  const std::uint32_t entityId
)
{
  sPickedCargo.insert(entityId);
}

bool UserUnit::IsCargoPicked(
  const std::uint32_t entityId
)
{
  return sPickedCargo.find(entityId) != sPickedCargo.end();
}

void UserUnit::ClearAllTransportPreOrderState()
{
  sPlaceWaits.clear();
  ClearCargoPreOrderState();
}

bool UserUnit::HaveSameTransportPreOrders(
  const std::uint32_t lhsEntityId,
  const std::uint32_t rhsEntityId
)
{
  const auto lhs = sTransportPreOrders.find(lhsEntityId);
  const auto rhs = sTransportPreOrders.find(rhsEntityId);
  return lhs != sTransportPreOrders.end() && rhs != sTransportPreOrders.end() &&
    SamePreOrderChain(lhs->second, rhs->second);
}

bool UserUnit::IsAttachmentParentRef(
  const std::uint32_t parentRef
)
{
  return parentRef != 0u && parentRef != ToRaw(EEntityIdSentinel::Invalid);
}

bool UserUnit::IsDetachTransition(
  const std::uint32_t oldParentRef,
  const std::uint32_t newParentRef
)
{
  return IsAttachmentParentRef(oldParentRef) && !IsAttachmentParentRef(newParentRef);
}

namespace
{
  [[nodiscard]] bool IsAttachedToSomething(
    moho::UserEntity& entity
  )
  {
    return entity.GetAttachmentParent() != nullptr ||
      moho::UserUnit::IsAttachmentParentRef(entity.mVariableData.mAttachmentParentRef);
  }
} // namespace

UserUnit::SPreOrderDispatchPlan UserUnit::PlanTransportPreOrderDispatch(
  const std::uint32_t ownEntityId,
  const bool controlledByPlayer,
  const std::int32_t gameTick,
  const PreOrderUnitLookup& lookup
)
{
  SPreOrderDispatchPlan plan{};
  const auto own = sTransportPreOrders.find(ownEntityId);
  if (own == sTransportPreOrders.end() || own->second.empty()) {
    return plan;
  }

  // Orders go out from this client only for units its player controls. A unit given to another army
  // while it was in the transport, or a focus switch to another army or to observer, drops them.
  if (!controlledByPlayer) {
    sTransportPreOrders.erase(own);
    sDisembarkedWaitStartTick.erase(ownEntityId);
    plan.mDrop = true;
    return plan;
  }

  const std::vector<SSTICommandIssueData> preOrders = own->second;
  const std::int32_t groupCommandId = preOrders[0].nextCommandId;

  // Counted in game ticks, not calls: both `Tick` and `UpdateEntityData` come here in one beat.
  constexpr std::int32_t kMaxWaitTicks = 30; // about 3 seconds
  const auto waitStart = sDisembarkedWaitStartTick.try_emplace(ownEntityId, gameTick).first;
  const bool timedOut = (gameTick - waitStart->second) >= kMaxWaitTicks;

  // Wait while a living unit that got exactly these orders is still in a transport, so the group gets
  // one command, or while an entity an order targets (Guard/Assist on other cargo) is still carried.
  if (!timedOut) {
    if (groupCommandId > 0) {
      for (const auto& [peerEntityId, peerOrders] : sTransportPreOrders) {
        if (peerEntityId == ownEntityId || !SamePreOrderChain(peerOrders, preOrders)) {
          continue;
        }
        const SPreOrderUnitState peer = lookup(peerEntityId);
        if (peer.mKnown && !peer.mDead && peer.mAttached) {
          plan.mWait = true;
          return plan;
        }
      }
    }
    for (const SSTICommandIssueData& order : preOrders) {
      if (order.mTarget.mType != EAiTargetType::AITARGET_Entity) {
        continue;
      }
      const SPreOrderUnitState target = lookup(static_cast<std::uint32_t>(order.mTarget.mEntityId));
      if (target.mKnown && !target.mDead && target.mAttached) {
        plan.mWait = true;
        return plan;
      }
    }
  }

  // Every detached living unit of the same army with the same order chain gets the orders as one group
  // command. Units that only share the first order (one of them got more orders later) dispatch alone.
  if (groupCommandId > 0) {
    for (const auto& [peerEntityId, peerOrders] : sTransportPreOrders) {
      if (peerEntityId == ownEntityId || !SamePreOrderChain(peerOrders, preOrders)) {
        continue;
      }
      const SPreOrderUnitState peer = lookup(peerEntityId);
      if (peer.mKnown && !peer.mDead && peer.mSameArmy && !peer.mAttached) {
        plan.mGroup.push_back(peerEntityId);
      }
    }
  }
  plan.mGroup.push_back(ownEntityId);

  for (const std::uint32_t entityId : plan.mGroup) {
    sTransportPreOrders.erase(entityId);
    sDisembarkedWaitStartTick.erase(entityId);
  }

  plan.mOrders = preOrders;
  for (SSTICommandIssueData& order : plan.mOrders) {
    if (order.mCommandType != EUnitCommandType::UNITCOMMAND_BuildMobile || order.nextCommandId <= 0) {
      continue;
    }
    // Units of the squad that landed late assist the one that already started this building, while
    // that builder lives; otherwise they build it themselves and become its builder.
    const auto builder = sDispatchedPreOrderBuilders.find(order.nextCommandId);
    const bool builderAlive = builder != sDispatchedPreOrderBuilders.end() && builder->second != ownEntityId &&
      lookup(builder->second).mKnown && !lookup(builder->second).mDead;
    if (builderAlive) {
      order.mCommandType = EUnitCommandType::UNITCOMMAND_Guard;
      order.mTarget.mType = EAiTargetType::AITARGET_Entity;
      order.mTarget.mEnt = builder->second;
      order.mTarget.mEntityId = builder->second;
      order.mBlueprint = nullptr;
    } else {
      sDispatchedPreOrderBuilders[order.nextCommandId] = ownEntityId;
    }
  }
  return plan;
}

void UserUnit::DispatchDisembarkedPreOrders()
{
  if (!ui_TransportPreOrders || !HasTransportPreOrders() || HoldsOrders()) {
    return;
  }
  CWldSession* const session = this->mSession != nullptr ? this->mSession : WLD_GetActiveSession();
  const bool controlledByPlayer =
    session != nullptr && this->mArmy != nullptr && this->mArmy == session->GetFocusUserArmy();
  const std::int32_t gameTick = session != nullptr ? session->mGameTick : 0;

  const PreOrderUnitLookup lookup = [session, this](const std::uint32_t entityId) {
    SPreOrderUnitState state{};
    UserEntity* const entity = session != nullptr ? session->LookupEntityId(static_cast<EntId>(entityId)) : nullptr;
    if (entity != nullptr) {
      state.mKnown = true;
      state.mDead = entity->mVariableData.mIsDead != 0;
      state.mAttached = IsAttachedToSomething(*entity);
      state.mSameArmy = entity->IsUserUnit() != nullptr && entity->mArmy == this->mArmy;
    }
    return state;
  };

  const auto ownEntityId = static_cast<std::uint32_t>(this->mParams.mEntityId);
  const SPreOrderDispatchPlan plan = PlanTransportPreOrderDispatch(ownEntityId, controlledByPlayer, gameTick, lookup);
  if (plan.mDrop || plan.mWait || plan.mOrders.empty()) {
    return;
  }

  scfa::fastvector<UserUnit*> groupUnits;
  for (const std::uint32_t entityId : plan.mGroup) {
    if (entityId == ownEntityId) {
      groupUnits.push_back(this);
    } else if (UserEntity* const entity = session->LookupEntityId(static_cast<EntId>(entityId))) {
      if (UserUnit* const unit = entity->IsUserUnit()) {
        groupUnits.push_back(unit);
      }
    }
  }

  scfa::Logf(
    "TransportPreOrders: dispatching %zu pre-orders to %zu units (cmdId %d)",
    plan.mOrders.size(),
    groupUnits.size(),
    plan.mOrders[0].nextCommandId
  );
  for (std::size_t i = 0; i < plan.mOrders.size(); ++i) {
    moho::ISSUE_Command(groupUnits, plan.mOrders[i], /*clearQueue=*/i == 0);
  }
}

/**
 * Samples this unit's current world XZ position and writes the resolved
 * blueprint skirt rectangle into `outSkirtRect`.
 */
scfa::Rect2f* UserUnit::GetSkirt(
  scfa::Rect2f* const outSkirtRect
) const
{
  const UserEntity* const entityView = this;
  const SCoordsVec2 currentPosition{
    entityView->mVariableData.mCurTransform.pos_.x, entityView->mVariableData.mCurTransform.pos_.z
  };
  const RUnitBlueprint* const blueprint = GetIUnitBridge(this)->GetBlueprint();
  *outSkirtRect = blueprint->GetSkirtRect(currentPosition);
  return outSkirtRect;
}

/**
 * Updates mesh hidden-state from replicated visibility mode/intel bits and
 * toggles mesh-pose lock lane for non-mobile units in recon-grid mode.
 */
void UserUnit::UpdateVisibility()
{
  UserEntity* const entityView = this;
  MeshInstance* const meshInstance = entityView->mMeshInstance;
  if (meshInstance == nullptr) {
    return;
  }
  // Drawing only.
  if (ed_HideUserUnits) {
    meshInstance->isHidden = 1u;
    return;
  }

  switch (entityView->mVariableData.mVisibilityMode) {
  case EUserEntityVisibilityMode::Hidden:
    meshInstance->isHidden = 1u;
    break;
  case EUserEntityVisibilityMode::MapPlayableRect:
    meshInstance->isHidden = 0u;
    // Added in our engine implementation: an army that remembered this building may have been viewed before, and an
    // ally of its owner sees the same mesh, which must move again.
    meshInstance->LockPose(false);
    break;
  case EUserEntityVisibilityMode::ReconGrid:
    if (GetIUnitBridge(this)->IsMobile()) {
      meshInstance->isHidden = ((mIntelStateFlags & 0x08u) == 0u) ? 1u : 0u;
      return;
    }

    // A structure shows on RECON_LOSEver (bit 0x10) and freezes its pose
    // whenever it is not currently in LOS.
    //
    // LockPose holds the last seen pose while out of sight and restarts
    // interpolation only on the transition back into sight.
    meshInstance->isHidden = ((mIntelStateFlags & 0x10u) == 0u) ? 1u : 0u;
    meshInstance->LockPose((mIntelStateFlags & 0x08u) == 0u);
    break;
  }
}

/**
 * Applies one replicated variable-data payload from a sync beat: assigns the payload wholesale, records the intel mask,
 * re-seats both shared poses.
 */
void UserUnit::UpdateUnitData(
  const SSTIUnitVariableData& payload,
  const std::uint32_t intelStateFlags
)
{
  const bool wasBusy = ApplyUnitPayload(payload, intelStateFlags);

  if (!wasBusy && mUnitVarDat.mIsBusy) {
    DeselectFromSessionSelection(this);
  }

  ApplyUnitPoses();
  FinishUnitDataLinks();
}

#if SCFA_ARCH_64BIT // sim_SyncUnitDelta
void UserUnit::UpdateUnitHotData(
  const SSTIUnitHotData& payload,
  const std::uint32_t intelStateFlags
)
{
  const bool wasBusy = mUnitVarDat.mIsBusy;
  payload.ApplyTo(mUnitVarDat);
  mIntelStateFlags = intelStateFlags;
  if (!wasBusy && mUnitVarDat.mIsBusy) {
    DeselectFromSessionSelection(this);
  }
  ApplyUnitPoses();
  FinishUnitDataLinks();
}
#endif

bool UserUnit::ApplyUnitPayload(
  const SSTIUnitVariableData& payload,
  const std::uint32_t intelStateFlags
)
{
  const bool wasBusy = mUnitVarDat.mIsBusy;
  mUnitVarDat.AssignFrom(payload);
  mIntelStateFlags = intelStateFlags;
  return wasBusy;
}

void UserUnit::ApplyUnitPoses()
{
  mPosePrimary = mUnitVarDat.mPriorSharedPose;
  mPoseSecondary = mUnitVarDat.mSharedPose;
}

bool UserUnit::UnitDataUpdateRunsLua(
  const SSTIUnitVariableData& payload
) const
{
  if (!mUnitVarDat.mIsBusy && payload.mIsBusy) {
    return true;
  }

  const EntId replicatedCreator = payload.mCreator;
  if ((replicatedCreator & 0xF0000000u) == 0xF0000000u) {
    return false;
  }
  const UserEntity* const heldCreator = mCreator.GetObjectPtr();
  if (heldCreator != nullptr && heldCreator->mParams.mEntityId == static_cast<std::uint32_t>(replicatedCreator)) {
    return false;
  }
  const UserEntity* const creator = WLD_GetActiveSession()->LookupEntityId(static_cast<EntId>(replicatedCreator));
  return creator != nullptr && creator->IsInCategory(fa::string("FACTORY", 7u));
}

void UserUnit::FinishUnitDataLinks()
{
  const EntId replicatedCreator = mUnitVarDat.mCreator;
  if ((replicatedCreator & 0xF0000000u) == 0xF0000000u) {
    // The sentinel id means "no creator"; drop whatever we held.
    mCreator.UnlinkFromOwnerChain();
  } else {
    const UserEntity* const heldCreator = mCreator.GetObjectPtr();
    if (heldCreator == nullptr || heldCreator->mParams.mEntityId != static_cast<std::uint32_t>(replicatedCreator)) {
      mCreator.ResetFromObject(WLD_GetActiveSession()->LookupEntityId(static_cast<EntId>(replicatedCreator)));

      UserEntity* const creator = mCreator.GetObjectPtr();
      if (creator != nullptr && creator->IsInCategory(fa::string("FACTORY", 7u))) {
        // A unit rolling off a factory inherits that factory's selection-set
        // membership.
        UserUnit::AddToSelectionSet(this, creator->IsUserUnit());
      }
    }
  }

  if (mUnitVarDat.mDidRefresh) {
    if (mManager != nullptr) {
      if (mIsEngineer) { // Added in our engine implementation (ui_EngineersFollowWaypoint)
        WAYPOINT_OnQueue(*this, mUnitVarDat.mCommands.start_, mUnitVarDat.mCommands.end_);
      }
      ResyncUserCommandQueueLinks(mManager, mUnitVarDat.mCommands.start_, mUnitVarDat.mCommands.end_);
    }
    if (mFactoryManager != nullptr) {
      ResyncUserCommandQueueLinks(mFactoryManager, mUnitVarDat.mBuildQueue.start_, mUnitVarDat.mBuildQueue.end_);
    }
  }
}

scfa::RType* UserUnit::sType = nullptr;

/**
 * IUnit slot 4.
 */
EntId UserUnit::GetEntityId() const
{
  return static_cast<EntId>(mParams.mEntityId);
}

/**
 * IUnit slot 5.
 */
const moho::math::Vector3f& UserUnit::GetPosition() const
{
  return mVariableData.mCurTransform.pos_;
}

/**
 * IUnit slot 6.
 */
const VTransform& UserUnit::GetTransform() const
{
  return mVariableData.mCurTransform;
}

/**
 * IUnit slot 7. Hands back the entity blueprint the unit was created with, narrowed to the unit blueprint it is known
 * to be - `SCreateUnitParams` only ever carries one.
 */
const RUnitBlueprint* UserUnit::GetBlueprint() const
{
  return static_cast<const RUnitBlueprint*>(mParams.mBlueprint);
}

/**
 * IUnit slot 8.
 */
LuaPlus::LuaObject UserUnit::GetLuaObject()
{
  return mLuaObj;
}

/**
 * IUnit slot 9.
 */
float UserUnit::CalcTransportLoadFactor() const
{
  return 1.0f;
}

/**
 * IUnit slot 10.
 */
bool UserUnit::IsDead() const
{
  return mVariableData.mIsDead != 0u;
}

/**
 * IUnit slot 11.
 */
bool UserUnit::DestroyQueued() const
{
  return false;
}

/**
 * IUnit slot 12. One unsigned range test over the blueprint's motion type: everything from `Land` through
 * `AmphibiousFloating` moves, `None` and `Special` do not.
 */
bool UserUnit::IsMobile() const
{
  const auto motionType = static_cast<std::uint32_t>(GetBlueprint()->Physics.MotionType);
  return (motionType - 1u) <= (static_cast<std::uint32_t>(RULEUMT_AmphibiousFloating) - 1u);
}

/**
 * IUnit slot 14.
 */
bool UserUnit::IsNavigatorIdle() const
{
  return false;
}

/**
 * IUnit slot 15.
 *
 * Tests one bit of the replicated state mask.
 */
bool UserUnit::IsUnitState(
  const EUnitState state
) const
{
  const auto stateIndex = static_cast<std::uint32_t>(state);
  if (stateIndex >= 64u) {
    return false;
  }
  return (mUnitVarDat.mUnitStates & (std::uint64_t{1} << stateIndex)) != 0u;
}

/**
 * IUnit slot 16.
 */
UnitAttributes& UserUnit::GetAttributes()
{
  return mUnitVarDat.mAttributes;
}

/**
 * IUnit slot 17.
 */
const UnitAttributes& UserUnit::GetAttributes() const
{
  return mUnitVarDat.mAttributes;
}

/**
 * Tests the sign-extended script flags with the original 64-bit shift semantics.
 */
bool UserUnit::HasScriptBit(
  const std::uint8_t bitIndex
) const
{
  const auto scriptBits =
    static_cast<std::uint64_t>(static_cast<std::int64_t>(static_cast<std::int32_t>(mUnitVarDat.mScriptbits)));
  return bitIndex < 64u && (scriptBits & (std::uint64_t{1} << bitIndex)) != 0u;
}

/**
 * IUnit slot 18. The default value only picks the lane: a string default routes to the string-typed stat under this
 * unit's stats root.
 */
StatItem* UserUnit::GetStat(
  const scfa::StrArg statPath,
  const std::string& defaultValue
)
{
  (void)defaultValue;
  return mUnitConstDat.mStatsRoot->GetStringItem(statPath);
}

/**
 * IUnit slot 19.
 */
StatItem* UserUnit::GetStat(
  const scfa::StrArg statPath,
  const float& defaultValue
)
{
  (void)defaultValue;
  return mUnitConstDat.mStatsRoot->GetFloatItem(statPath);
}

/**
 * IUnit slot 20. The int-defaulted lane is the only one that creates the stat when it is missing.
 */
StatItem* UserUnit::GetStat(
  const scfa::StrArg statPath,
  const int& defaultValue
)
{
  (void)defaultValue;
  return mUnitConstDat.mStatsRoot->GetItem(statPath, true);
}

/**
 * IUnit slot 21.
 */
StatItem* UserUnit::GetStat(
  const scfa::StrArg statPath
)
{
  return mUnitConstDat.mStatsRoot->GetItem(statPath, false);
}

/**
 * CScriptObject slot 0.
 */
scfa::RType* UserUnit::GetClass() const
{
  return CachedUserUnitType();
}

/**
 * CScriptObject slot 1. Pairs the whole-object pointer with the reflected type. There is no dynamic walk here -
 * `UserUnit` is the most-derived type by construction.
 */
scfa::RRef UserUnit::GetDerivedObjectRef()
{
  return scfa::MakeSelfRef(this);
}

/**
 * Advances command-manager queue state, updates idle engineer/factory weak-set
 * membership, and maintains the vision-handle lane for fog/recon tracking.
 */
void UserUnit::Tick(
  const std::int32_t seqNo
)
{
  AdvanceUserCommandManagerBySeq(mManager, seqNo);
  if (mFactoryManager != nullptr) {
    AdvanceUserCommandManagerBySeq(mFactoryManager, seqNo);
  }

  // Added in our engine implementation (`ui_FactoryPreOrders`): a unit's first beat, when its blueprint
  // and position are in, tells the planned factories it exists; one of them may be what it is.
  if (!mPlannedFactoryChecked) {
    mPlannedFactoryChecked = true;
    PlannedFactoryManager::Get().NoteNewUnit(*this);
  }
  // A planned factory's own unit stops here: the rest is for units the sim has, the idle-factory registry
  // and a vision handle among them.
  if (PlannedFactoryManager::IsPlannedProxyUnit(this)) {
    return;
  }

  if (IsBeingBuilt()) {
    return;
  }

  UserEntity* const entityView = this;
  const IUnit* const iunitBridge = GetIUnitBridge(this);
  UserArmy* const army = this->mArmy;
  if (iunitBridge->IsDead()) {
    ClearTransportPreOrders();
    if (army != nullptr) {
      const RUnitBlueprint* const blueprint = iunitBridge->GetBlueprint();
      if (blueprint != nullptr && blueprint->General.QuickSelectPriority > 0) {
        UnregisterUserArmyPrioritySelectionSlot(this, army);
      } else if (mQueueEmptyCached) {
        if (mIsFactory) {
          (void)army->mFactories.Remove(this);
        }
        if (mIsEngineer) {
          (void)army->mEngineers.Remove(this);
        }
      }
    }

    if (VisionDB::Handle* const handle = GetUserUnitVisionHandle(this); handle != nullptr) {
      delete handle;
      GetUserUnitVisionHandle(this) = nullptr;
    }
    return;
  }

  // The detach hook in `UpdateEntityData` is skipped for updates `wld_ParallelSync` applies on workers,
  // so the beat tick is what reliably sends the orders of a unit that has left its transport.
  if (!ui_TransportPreOrders) {
    // Switched off: drop every queued pre-order, so turning it on again later sends nothing stale. The orders that
    // wait for a place (`ui_QueueOverDying`) are no cargo's and stay; each of their units has an entry in
    // `sPlaceWaits`.
    if (
      sTransportPreOrders.size() > sPlaceWaits.size() || !sSelectionBracketPositionOverrides.empty() ||
      !sPickedCargo.empty()
    ) {
      ClearCargoPreOrderState();
    }
  } else if (!IsAttachmentParentRef(mVariableData.mAttachmentParentRef)) {
    if (!sSelectionBracketPositionOverrides.empty()) {
      ClearSelectionBracketPositionOverride();
    }
    if (!sPickedCargo.empty()) {
      sPickedCargo.erase(static_cast<std::uint32_t>(this->mParams.mEntityId));
    }
    if (HasTransportPreOrders()) {
      DispatchDisembarkedPreOrders();
    }
  }

  // A unit that waits for a place with an order (`ui_QueueOverDying`) has something to do.
  const bool isQueueEmpty =
    this->mUnitVarDat.mIsBusy == 0u && IsUserCommandManagerQueueEmpty(mManager) && !HoldsOrders();
  if (isQueueEmpty != mQueueEmptyCached) {
    if (army != nullptr) {
      if (mIsEngineer) {
        if (isQueueEmpty) {
          (void)InsertIdleEngineerWeakSetEntry(this, army);
        } else {
          (void)army->mEngineers.Remove(this);
        }
      }
      if (mIsFactory) {
        if (isQueueEmpty) {
          (void)InsertIdleFactoryWeakSetEntry(this, army);
        } else {
          (void)army->mFactories.Remove(this);
        }
      }
    }
    mQueueEmptyCached = isQueueEmpty;
  }

  // With fog of war off the vision handle is left untouched.
  if (!console::RenderFogOfWarEnabled()) {
    return;
  }

  CWldSession* const session = WLD_GetActiveSession();
  if (session == nullptr) {
    return;
  }

  const std::uint32_t visionRange = GetIntelRangeMagnitude(this, UserUnitIntelLane::None);
  VisionDB::Handle*& visionHandle = GetUserUnitVisionHandle(this);
  if (visionRange != 0u && visionHandle == nullptr && !mUnitConstDat.mFake) {
    const moho::math::Vector2f zero(0.0f, 0.0f);
    // `CWldSession::mVisionDb` is that same lane, already declared.
    visionHandle = session->mVisionDb.NewHandle(zero, zero);
  }

  if (visionHandle == nullptr) {
    return;
  }

  if (mUnitConstDat.mFake) {
    delete visionHandle;
    visionHandle = nullptr;
    return;
  }

  bool isAlly = false;
  const UserArmy* const focusArmy = session->GetFocusUserArmy();
  if (focusArmy != nullptr && army != nullptr) {
    isAlly = focusArmy->IsAlly(army->mArmyIndex);
  }

  const moho::math::Vector2f currentPos(
    entityView->mVariableData.mCurTransform.pos_.x, entityView->mVariableData.mCurTransform.pos_.z
  );
  const moho::math::Vector2f previousPos(
    entityView->mVariableData.mLastTransform.pos_.x, entityView->mVariableData.mLastTransform.pos_.z
  );
  visionHandle->Update(currentPos, previousPos, static_cast<float>(visionRange), isAlly);
}

/**
 * For UserUnit instances, forwards replicated variable-data updates to the
 * shared UserEntity implementation for mesh/visibility/vision refresh.
 */
void UserUnit::UpdateEntityData(
  const SSTIEntityVariableData& variableData
)
{
  const std::uint32_t oldParent = mVariableData.mAttachmentParentRef;
  const std::uint32_t newParent = variableData.mAttachmentParentRef;
  UserEntity::UpdateEntityData(variableData);

  if (IsDetachTransition(oldParent, newParent)) {
    ClearSelectionBracketPositionOverride();
    if (HasTransportPreOrders()) {
      DispatchDisembarkedPreOrders();
    }
  }
}

/**
 * Returns this object as the const UserUnit identity view.
 */
const UserUnit* UserUnit::IsUserUnit() const
{
  return this;
}

/**
 * Returns this object as the mutable UserUnit identity view.
 */
UserUnit* UserUnit::IsUserUnit()
{
  return this;
}

/**
 * Calls IUnit::GetBlueprint through the embedded `IUnit` subobject and reads
 * blueprint uniform scale.
 */
float UserUnit::GetUniformScale() const
{
  const IUnit* const iunitBridge = GetIUnitBridge(this);
  const RUnitBlueprint* const blueprint = iunitBridge->GetBlueprint();
  return blueprint->Display.UniformScale;
}

/**
 * Returns the current user command-queue handle (mutable view slot).
 */
const UserCommandQueue* UserUnit::GetCommandQueue() const
{
  return mManager;
}

/**
 * Returns the current user command-queue handle (const view slot).
 */
UserCommandQueue* UserUnit::GetCommandQueue()
{
  return mManager;
}

/**
 * Returns the current factory command-queue handle (mutable view slot).
 */
const UserCommandQueue* UserUnit::GetFactoryCommandQueue() const
{
  return mFactoryManager;
}

/**
 * Returns the current factory command-queue handle (const view slot).
 */
UserCommandQueue* UserUnit::GetFactoryCommandQueue()
{
  return mFactoryManager;
}

/**
 * Returns replicated UI-dirty state from UserEntity variable-data bytes.
 */
bool UserUnit::RequiresUIRefresh() const
{
  return mVariableData.mRequestRefreshUI != 0;
}

/**
 * Returns replicated "being built" state from UserEntity variable-data bytes.
 */
bool UserUnit::IsBeingBuilt() const
{
  return mVariableData.mIsBeingBuilt != 0;
}

/**
 * Evaluates whether this user unit is currently selectable by UI selectors.
 */
bool UserUnit::IsSelectable() const
{
  const IUnit* const iunitBridge = GetIUnitBridge(this);
  if (iunitBridge == nullptr) {
    return false;
  }

  const UserEntity* const entityView = this; // base conversion, not a reinterpretation

  const fa::string podCategory("POD", 3u);
  if (mUnitVarDat.mIsBusy && iunitBridge->IsMobile() && !entityView->IsInCategory(podCategory)) {
    return false;
  }

  if (IUnitBridgeIsUnitState(iunitBridge, UNITSTATE_UnSelectable)) {
    return false;
  }

  if (iunitBridge->IsDead()) {
    return false;
  }

  if (IsBeingBuilt()) {
    const fa::string queueMoveCategory("CQUEMOV", 7u);
    const fa::string factoryCategory("FACTORY", 7u);
    if (!entityView->IsInCategory(queueMoveCategory) && !entityView->IsInCategory(factoryCategory)) {
      return false;
    }
  }

  const fa::string selectableCategory("SELECTABLE", 10u);
  return entityView->IsInCategory(selectableCategory);
}

/**
 * Imports the game-main Lua module and calls
 * `OnFocusArmyUnitDamaged` with this unit's Lua object.
 */
void UserUnit::NotifyFocusArmyUnitDamaged()
{
  CWldSession* const session = WLD_GetActiveSession();
  if (session == nullptr) {
    return;
  }

  LuaPlus::LuaObject gameMainModule = SCR_Import(session->mState, "/lua/ui/game/gamemain.lua");
  LuaPlus::LuaObject onFocusArmyUnitDamaged = gameMainModule["OnFocusArmyUnitDamaged"];
  LuaPlus::LuaFunction callback(onFocusArmyUnitDamaged);

  IUnit* const iunitBridge = GetIUnitBridge(this);
  const LuaPlus::LuaObject unitObject = iunitBridge->GetLuaObject();
  try {
    callback.Call_Object(unitObject);
  } catch (const std::exception& exception) {
    WarnFocusArmyUnitDamagedCallbackError(exception);
  } catch (...) {
    scfa::Warnf("Error running '/lua/ui/game/gamemain.lua:OnFocusArmyUnitDamaged': unknown exception");
  }
}

/**
 * Invokes `/lua/ui/game/gamemain.lua:OnDetectAdjacencyBonus(unitObject, blueprintObject)`
 * and returns the callback boolean result.
 */
bool UserUnit::DoOnDetectAdjacencyBonusFor(
  const RUnitBlueprint* const blueprint
)
{
  CWldSession* const session = WLD_GetActiveSession();
  if (session == nullptr || blueprint == nullptr) {
    return false;
  }

  LuaPlus::LuaObject gameMainModule = SCR_Import(session->mState, "/lua/ui/game/gamemain.lua");
  LuaPlus::LuaObject onDetectAdjacencyBonus = gameMainModule["OnDetectAdjacencyBonus"];
  LuaPlus::LuaFunction callback(onDetectAdjacencyBonus);

  const LuaPlus::LuaObject blueprintObject = blueprint->GetLuaBlueprint(session->mState);
  IUnit* const iunitBridge = GetIUnitBridge(this);
  const LuaPlus::LuaObject unitObject = iunitBridge->GetLuaObject();

  try {
    const LuaPlus::LuaObject callbackResult = callback.Call_Obj2_Obj(unitObject, blueprintObject);
    return callbackResult.GetBoolean();
  } catch (const std::exception& exception) {
    scfa::Warnf(
      "Failure while running '/lua/ui/game/gamemain.lua:OnDetectAdjacencyBonus': %s",
      exception.what() != nullptr ? exception.what() : "<unknown>"
    );
  } catch (...) {
    scfa::Warnf("Failure while running '/lua/ui/game/gamemain.lua:OnDetectAdjacencyBonus': %s", "<unknown>");
  }

  return false;
}

/**
 * Creates the unit mesh instance, applies team-color lookup parameter, and
 * wires animation poses from shared unit pose lanes when skeletons match.
 */
void UserUnit::CreateMeshInstance(
  [[maybe_unused]] const bool forUnitPose
)
{
  UserEntity* const entityView = this;
  if (entityView == nullptr || entityView->mSession == nullptr) {
    return;
  }

  const UserArmy* const army = entityView->mArmy;
  const std::int32_t playerColor = army ? static_cast<std::int32_t>(army->mVarDat.mPlayerColorBgra) : -1;
  const std::int32_t colorIndex = army ? func_GetColorIndex(playerColor) : 0;

  const float uniformScale = GetUniformScale();
  const moho::math::Vector3f uniformMeshScale{uniformScale, uniformScale, uniformScale};

  entityView->mMeshInstance = MeshRenderer::GetInstance()->CreateMeshInstance(
    entityView->mSession->mGameTick,
    playerColor,
    static_cast<const RMeshBlueprint*>(entityView->mVariableData.mMeshBlueprint),
    uniformMeshScale,
    true,
    std::shared_ptr<MeshMaterial>{}
  );

  if (entityView->mMeshInstance == nullptr) {
    entityView->mPosePrimary.reset();
    entityView->mPoseSecondary.reset();
    return;
  }

  std::uint32_t teamColorLookupCount = GetPlayerColorCount();
  if (teamColorLookupCount == 0u) {
    teamColorLookupCount = 1u;
  }

  const float lookupCount = static_cast<float>(teamColorLookupCount);
  float clampedColorIndex = static_cast<float>(colorIndex);
  const float maxColorIndex = lookupCount - 1.0f;
  if (clampedColorIndex > maxColorIndex) {
    clampedColorIndex = maxColorIndex;
  }
  if (clampedColorIndex < 0.0f) {
    clampedColorIndex = 0.0f;
  }
  entityView->mMeshInstance->meshColor = (clampedColorIndex + 0.5f) / lookupCount;

  const std::shared_ptr<Mesh> mesh = entityView->mMeshInstance->GetMesh();
  const std::shared_ptr<RScmResource> resource = mesh ? mesh->GetResource(0) : std::shared_ptr<RScmResource>{};
  const std::shared_ptr<const CAniSkel> skeleton =
    resource ? resource->GetSkeleton() : std::shared_ptr<const CAniSkel>{};

  // A sync applies the unit's data before its entity data, so a mesh made by the second finds the poses here.
  const std::shared_ptr<CAniPose>& priorSharedPose = mUnitVarDat.mPriorSharedPose;
  if (CanReuseSharedPoseForSkeleton(priorSharedPose, skeleton)) {
    entityView->mPosePrimary = priorSharedPose;
  } else {
    entityView->mPosePrimary.reset(new CAniPose(skeleton, uniformScale));
    if (entityView->mPosePrimary) {
      entityView->mPosePrimary->mLocalTransform = entityView->mVariableData.mLastTransform;
    }
  }

  const std::shared_ptr<CAniPose>& sharedPose = mUnitVarDat.mSharedPose;
  if (CanReuseSharedPoseForSkeleton(sharedPose, skeleton)) {
    entityView->mPoseSecondary = sharedPose;
  } else {
    entityView->mPoseSecondary.reset(new CAniPose(skeleton, uniformScale));
    if (entityView->mPoseSecondary) {
      entityView->mPoseSecondary->mLocalTransform = entityView->mVariableData.mCurTransform;
    }
  }
}

/**
 * Forwards user-unit mesh teardown to the base `UserEntity` destroy path.
 */
void UserUnit::DestroyMeshInstance()
{
  UserEntity* const entityView = this;
  entityView->UserEntity::DestroyMeshInstance();
}

/**
 * Aggregates weapon min/max radii over runtime weapon entries filtered by
 * range category (`6` means match all categories).
 */
bool UserUnit::FindWeaponBy(
  const std::int32_t rangeCategoryFilter,
  float* const outMinRange,
  float* const outMaxRange
) const
{
  constexpr float kInitialMinRangeSentinel = std::numeric_limits<float>::max();
  constexpr float kInitialMaxRangeSentinel = std::numeric_limits<float>::lowest();

  *outMaxRange = kInitialMaxRangeSentinel;
  *outMinRange = kInitialMinRangeSentinel;

  const IUnit* const iunitBridge = GetIUnitBridge(this);
  const RUnitBlueprint* const blueprint = iunitBridge->GetBlueprint();
  const auto& weaponBlueprints = blueprint->Weapons.WeaponBlueprints;
  const UnitWeaponInfo* const weaponRuntime = mUnitVarDat.mWeaponInfo.data();

  // Changed in our engine implementation: a dummy weapon has no live entry, so the live ones are counted without them.
  std::size_t liveIndex = 0;
  for (std::size_t i = 0; i < weaponBlueprints.size(); ++i) {
    const auto& weaponBlueprint = weaponBlueprints[i];
    if (weaponBlueprint.DummyWeapon != 0u) {
      continue;
    }
    const std::size_t weaponIndex = liveIndex++;
    if (weaponIndex >= mUnitVarDat.mWeaponInfo.size()) {
      break;
    }
    if (
      rangeCategoryFilter != kRangeCategoryAll &&
      rangeCategoryFilter != std::to_underlying(weaponBlueprint.RangeCategory)
    ) {
      continue;
    }

    const auto& weaponStats = weaponRuntime[weaponIndex];
    if (weaponStats.mMaxRadius > *outMaxRange) {
      *outMaxRange = weaponStats.mMaxRadius;
    }
    if (weaponStats.mMinRadius <= *outMinRange) {
      *outMinRange = weaponStats.mMinRadius;
    }
  }

  if (*outMaxRange <= kInitialMaxRangeSentinel) {
    *outMaxRange = 0.0f;
  }
  if (kInitialMinRangeSentinel <= *outMinRange) {
    *outMinRange = 0.0f;
  }

  return *outMaxRange > 0.0f || *outMinRange > 0.0f;
}

/**
 * Returns active intel ranges (`omni`, `radar`, `sonar`) unless Intel toggle
 * state currently disables this intel block.
 */
bool UserUnit::GetIntelRanges(
  float* const outOmniRange,
  float* const outRadarRange,
  float* const outSonarRange
) const
{
  const IUnit* const iunitBridge = GetIUnitBridge(this);
  const std::uint32_t toggleCaps = iunitBridge->GetAttributes().toggleCapsMask;
  if ((toggleCaps & kToggleCapIntel) != 0u && (mUnitVarDat.mScriptbits & kToggleCapIntel) != 0u) {
    return false;
  }

  *outOmniRange = GetIntelRangeAsFloat(this, UserUnitIntelLane::Sonar);
  *outRadarRange = GetIntelRangeAsFloat(this, UserUnitIntelLane::WaterVision);
  *outSonarRange = GetIntelRangeAsFloat(this, UserUnitIntelLane::Radar);

  return *outOmniRange > 0.0f || *outRadarRange > 0.0f || *outSonarRange > 0.0f;
}

/**
 * Computes the largest active counter-intel radius from replicated intel
 * ranges plus blueprint jam/spoof maxima.
 */
bool UserUnit::GetMaxCounterIntel(
  float* const outMaxCounterIntelRange
) const
{
  const IUnit* const iunitBridge = GetIUnitBridge(this);
  const std::uint32_t toggleCaps = iunitBridge->GetAttributes().toggleCapsMask;
  if (
    ((toggleCaps & kToggleCapJamming) != 0u && (mUnitVarDat.mScriptbits & kToggleCapJamming) != 0u) ||
    ((toggleCaps & kToggleCapStealth) != 0u && (mUnitVarDat.mScriptbits & kToggleCapStealth) != 0u)
  ) {
    return false;
  }

  const RUnitBlueprint* const blueprint = iunitBridge->GetBlueprint();
  const std::uint32_t spoofRange = GetIntelRangeMagnitude(this, UserUnitIntelLane::Spoof);
  const std::uint32_t cloakRange = GetIntelRangeMagnitude(this, UserUnitIntelLane::Cloak);
  const std::uint32_t radarStealthRange = GetIntelRangeMagnitude(this, UserUnitIntelLane::RadarStealth);

  std::uint32_t maxCounterIntel = radarStealthRange;
  if (maxCounterIntel < cloakRange) {
    maxCounterIntel = cloakRange;
  }

  std::uint32_t maxJamOrSpoof = blueprint->Intel.SpoofRadius.max;
  if (maxJamOrSpoof < blueprint->Intel.JamRadius.max) {
    maxJamOrSpoof = blueprint->Intel.JamRadius.max;
  }
  if (maxCounterIntel < maxJamOrSpoof) {
    maxCounterIntel = maxJamOrSpoof;
  }
  if (maxCounterIntel < spoofRange) {
    maxCounterIntel = spoofRange;
  }

  *outMaxCounterIntelRange = static_cast<float>(maxCounterIntel);
  return *outMaxCounterIntelRange > 0.0f;
}

/**
 * Returns UI mirror of auto-mode state.
 */
bool UserUnit::GetAutoMode() const
{
  return mUnitVarDat.mAutoMode;
}

/**
 * Returns UI mirror of auto-surface mode state.
 */
bool UserUnit::IsAutoSurfaceMode() const
{
  return mUnitVarDat.mAutoSurfaceMode;
}

/**
 * Returns UI mirror of repeat-queue state.
 */
bool UserUnit::Func1() const
{
  return mUnitVarDat.mRepeatQueue;
}

/**
 * Returns whether overcharge is currently paused in UI state.
 */
bool UserUnit::IsOverchargePaused() const
{
  return mUnitVarDat.mOverchargePaused;
}

/**
 * Returns the unit's custom-name string.
 */
const fa::string& UserUnit::GetCustomName()
{
  return mUnitVarDat.mCustomName;
}

/**
 * Returns UI fuel ratio.
 */
float UserUnit::GetFuel() const
{
  return mUnitVarDat.mFuelRatio;
}

/**
 * Returns UI shield ratio.
 */
float UserUnit::GetShield() const
{
  return mUnitVarDat.mShieldRatio;
}

/**
 * Inserts one selection-set name into this unit's persisted selection-set
 * container.
 */
void UserUnit::AddSelectionSet(
  const char* const selectionSetName
)
{
  fa::string selectionSet{};
  selectionSet.assign_owned(selectionSetName != nullptr ? selectionSetName : "");
  (void)mSelectionSets.insert(selectionSet);
}

/**
 * Hands every selection-set name owned by `source` to `target`, and tells the UI about each one through
 * `/lua/ui/game/selection.lua:AddUnitToSelectionSet`.
 */
void UserUnit::AddToSelectionSet(
  UserUnit* const target,
  UserUnit* const source
)
{
  if (source == nullptr) {
    return;
  }

  // The source's names are snapshotted before anything is added to the target,
  // so the walk is stable even when `target == source`.
  const fa::set<fa::string> inheritedNames = source->mSelectionSets;

  LuaPlus::LuaObject selectionModule = SCR_Import(WLD_GetActiveSession()->mState, "/lua/ui/game/selection.lua");
  LuaPlus::LuaObject addUnitToSelectionSet = selectionModule["AddUnitToSelectionSet"];
  LuaPlus::LuaFunction callback(addUnitToSelectionSet);

  // The bridge is resolved once, but `GetLuaObject` is dispatched per name
  // because the call below consumes the object.
  IUnit* const targetBridge = GetIUnitBridge(target);
  for (const fa::string& selectionSetName : inheritedNames) {
    target->AddSelectionSet(selectionSetName.c_str());
    const LuaPlus::LuaObject targetObject = targetBridge->GetLuaObject();
    callback.Call_StringObject(std::string(selectionSetName.c_str(), selectionSetName.size()), targetObject);
  }
}

/**
 * Removes one selection-set name from this unit's persisted selection-set
 * container.
 */
void UserUnit::RemoveSelectionSet(
  const char* const selectionSetName
)
{
  fa::string selectionSet{};
  selectionSet.assign_owned(selectionSetName != nullptr ? selectionSetName : "");
  (void)mSelectionSets.erase(selectionSet);
}

/**
 * Per-T canonical-template-helper binding for the engine-instantiated `fa::set<fa::string>::find(const key&)`
 * _Tree::_Lbound walk + key-equal check body.
 */
fa::set<fa::string>::iterator FindStringSetEntry(
  const fa::set<fa::string>& storage,
  const fa::string& key
)
{
  return storage.find(key);
}

/**
 * Returns whether this unit currently stores one named selection-set key.
 */
bool UserUnit::HasSelectionSet(
  const char* const selectionSetName
) const
{
  fa::string selectionSet{};
  selectionSet.assign_owned(selectionSetName != nullptr ? selectionSetName : "");
  return FindStringSetEntry(mSelectionSets, selectionSet) != mSelectionSets.end();
}

bool UserUnit::IsRepeatQueueEnabled() const
{
  return Func1();
}

/**
 * Evaluates attack viability against one optional target entity by applying movement-layer overlays, weapon
 * layer/category filters, and optional range-gating checks.
 */
bool UserUnit::CanAttackTarget(
  const UserEntity* targetEntity,
  bool rangeCheck
) const
{
  const IUnit* const iunitBridge = GetIUnitBridge(this);
  const UserEntity* const selfEntity = this;
  const REntityBlueprint* const targetBlueprint =
    (targetEntity != nullptr) ? targetEntity->mParams.mBlueprint : nullptr;

  if (targetBlueprint != nullptr) {
    if (iunitBridge->IsMobile() && targetEntity != nullptr) {
      const std::uint32_t targetLayerMask = targetEntity->mVariableData.mLayerMask;

      if (mUnitVarDat.mAutoSurfaceMode) {
        if (
          (targetLayerMask & static_cast<std::uint32_t>(LAYER_Air)) != 0u &&
          IsUnitInOverlayCategory(this, kOverlayCategoryAntiAir)
        ) {
          return true;
        }
        if (
          (targetLayerMask & static_cast<std::uint32_t>(LAYER_Land)) != 0u &&
          IsUnitInOverlayCategory(this, kOverlayCategoryDirectFire)
        ) {
          return true;
        }
      }

      const std::uint32_t selfLayerMask = selfEntity->mVariableData.mLayerMask;
      const RUnitBlueprint* const selfBlueprint = iunitBridge->GetBlueprint();
      const bool selfOnLand = (selfLayerMask & static_cast<std::uint32_t>(LAYER_Land)) != 0u;
      const bool selfOnSeabed = (selfLayerMask & static_cast<std::uint32_t>(LAYER_Seabed)) != 0u;
      const bool targetUnderwater =
        (targetLayerMask & (static_cast<std::uint32_t>(LAYER_Sub) | static_cast<std::uint32_t>(LAYER_Seabed))) != 0u;
      const bool targetOnLand = (targetLayerMask & static_cast<std::uint32_t>(LAYER_Land)) != 0u;

      if (selfOnLand && targetUnderwater) {
        const ERuleBPUnitMovementType motionType = selfBlueprint->Physics.MotionType;
        if (
          (motionType == RULEUMT_Amphibious || motionType == RULEUMT_AmphibiousFloating) &&
          IsUnitInOverlayCategory(this, kOverlayCategoryAntiNavy)
        ) {
          return true;
        }
      } else if (
        selfOnSeabed && targetOnLand && selfBlueprint->Physics.MotionType == RULEUMT_Amphibious &&
        IsUnitInOverlayCategory(this, kOverlayCategoryDirectFire)
      ) {
        return true;
      }
    }

    const float targetDistance = rangeCheck
      ? PlanarDistanceXZ(selfEntity->mVariableData.mCurTransform.pos_, targetEntity->mVariableData.mCurTransform.pos_)
      : 0.0f;
    const std::uint32_t targetLayerMask = targetEntity->mVariableData.mLayerMask;

    const UnitWeaponInfo* weaponInfo = GetWeaponInfoBegin(this);
    const UnitWeaponInfo* const weaponInfoEnd = GetWeaponInfoEnd(this);
    while (weaponInfo != weaponInfoEnd) {
      if (
        (static_cast<std::uint32_t>(weaponInfo->mLayer) & targetLayerMask) != 0u &&
        WeaponAllowsBlueprint(*weaponInfo, targetBlueprint)
      ) {
        if (
          iunitBridge->IsMobile() || !rangeCheck ||
          (weaponInfo->mMinRadius <= targetDistance && targetDistance <= weaponInfo->mMaxRadius)
        ) {
          return true;
        }
      }
      ++weaponInfo;
    }
    return false;
  }

  if (!rangeCheck) {
    return false;
  }

  if (iunitBridge->IsMobile()) {
    return true;
  }

  CWldSession* const activeSession = WLD_GetActiveSession();
  if (activeSession == nullptr) {
    return false;
  }

  const float cursorDistance =
    PlanarDistanceXZ(selfEntity->mVariableData.mCurTransform.pos_, activeSession->mCursorInfo.mMouseWorldPos);
  const UnitWeaponInfo* weaponInfo = GetWeaponInfoBegin(this);
  const UnitWeaponInfo* const weaponInfoEnd = GetWeaponInfoEnd(this);
  while (weaponInfo != weaponInfoEnd) {
    if (cursorDistance > weaponInfo->mMinRadius && weaponInfo->mMaxRadius > cursorDistance) {
      return true;
    }
    ++weaponInfo;
  }

  return false;
}

/**
 * Added in our engine implementation (issue #480): the weapons are matched to their blueprints as FindWeaponBy does.
 */
float UserUnit::RangeOn(
  const UserEntity& target
) const
{
  const std::uint32_t layer = target.mVariableData.mLayerMask;
  const auto& live = mUnitVarDat.mWeaponInfo;
  float range = 0.0f;
  std::size_t at = 0;
  for (const auto& blueprint : GetIUnitBridge(this)->GetBlueprint()->Weapons.WeaponBlueprints) {
    if (blueprint.DummyWeapon != 0u) {
      continue;
    }
    if (at >= live.size()) {
      break;
    }
    const UnitWeaponInfo& weapon = live[at++];
    if (
      blueprint.ManualFire == 0u && (static_cast<std::uint32_t>(weapon.mLayer) & layer) != 0u &&
      WeaponAllowsBlueprint(weapon, target.mParams.mBlueprint)
    ) {
      range = (std::max)(range, weapon.mMaxRadius);
    }
  }
  return range;
}

namespace
{
  /**
   * Added in our engine implementation (`ui_QueueOverDying`): whether `predicate` picks one of the orders that wait
   * for a place.
   */
  template <class Predicate>
  [[nodiscard]] bool AnyHeldOrder(
    const Predicate& predicate
  )
  {
    return std::ranges::any_of(sPlaceWaits, [&predicate](const auto& wait) {
      const auto own = sTransportPreOrders.find(wait.first);
      return own != sTransportPreOrders.end() && std::ranges::any_of(own->second, predicate);
    });
  }

  /**
   * Added in our engine implementation (`ui_QueueOverReclaim`): whether one of this client's queued reclaim orders
   * targets `entity`, or one that is held (`ui_QueueOverDying`). The target is the order's latest local SetTarget edit
   * if it has one, else the target it was issued with.
   */
  [[nodiscard]] bool HasQueuedReclaimOn(
    moho::CWldSession& session,
    const moho::UserEntity* const entity
  ) noexcept
  {
    const auto* const commandManager = session.mCommandManager;
    if (commandManager == nullptr || entity == nullptr) {
      return false;
    }

    for (const auto& [issueCommandId, helper] : commandManager->mCommands) {
      (void)issueCommandId;
      if (helper == nullptr || ResolveHelperCommandType(*helper) != moho::EUnitCommandType::UNITCOMMAND_Reclaim) {
        continue;
      }

      if (
        const moho::UserCommandIssueLocalEvent* const event =
          FindLatestIssueEvent(*helper, moho::ECommandIssueEvent::SetTarget);
        event != nullptr
      ) {
        if (
          event->mTarget.targetType == moho::UserTargetType::Entity &&
          event->mTarget.targetEntity.GetObjectPtr() == entity
        ) {
          return true;
        }
        continue;
      }

      const moho::SSTITarget& target = helper->mVariableData.mTarget1;
      if (
        target.mType == moho::EAiTargetType::AITARGET_Entity &&
        FindSessionEntityById(&session, static_cast<std::int32_t>(target.mEntityId)) == entity
      ) {
        return true;
      }
    }

    return AnyHeldOrder([entity](const moho::SSTICommandIssueData& order) {
      return order.mCommandType == moho::EUnitCommandType::UNITCOMMAND_Reclaim &&
        order.mTarget.mType == moho::EAiTargetType::AITARGET_Entity &&
        order.mTarget.mEntityId == static_cast<std::uint32_t>(entity->mParams.mEntityId);
    });
  }

  /**
   * Added in our engine implementation (`ui_QueueOverReclaim`, `ui_QueueOverDying`): every player still in this
   * lockstep game announced `feature`. A game alone always has; a player on another engine, or any server game (its
   * roster carries no announcements), keeps the placement check as everyone else has it.
   */
  [[nodiscard]] bool EveryPlayerHas(
    const moho::EPeerFeature feature
  )
  {
    moho::ISTIDriver* const driver = moho::WLD_GetDriver();
    moho::CClientManagerImpl* const manager = driver != nullptr ? driver->GetClientManager() : nullptr;
    if (manager == nullptr || manager->mPeerFeatures == nullptr) {
      return false;
    }
    std::scoped_lock lock(manager->mLock);
    return manager->mPeerFeatures->EveryPlayerSupports(*manager, feature);
  }

  /**
   * Whether a unit that `predicate` picks stands where a building with this skirt would. As the original looks at it:
   * structures and units still being built, those the player sees now.
   */
  template <class Predicate>
  [[nodiscard]] bool AnyUnitOnPlace(
    moho::CWldSession& session,
    const scfa::Rect2f& skirt,
    const Predicate& predicate
  )
  {
    moho::math::AxisAlignedBox3f overlapQuery{};
    overlapQuery.Min.x = skirt.x0 - 8.0f;
    overlapQuery.Min.y = -std::numeric_limits<float>::max();
    overlapQuery.Min.z = skirt.z0 - 8.0f;
    overlapQuery.Max.x = skirt.x1 + 8.0f;
    overlapQuery.Max.y = std::numeric_limits<float>::max();
    overlapQuery.Max.z = skirt.z1 + 8.0f;

    constexpr std::uint32_t kIntelVisibleMask = 0x08u;
    // Heap-backed: `CollectInBox`/`Collect` take the base `scfa::fastvector<T>&`,
    // whose grow path frees `start_` without an `originalVec_` test. See the
    // note in CWldSession::DoBeat.
    scfa::fastvector<moho::UserEntity*> nearbyUnits{};
    session.GetEntitySpatialDbStorage()->CollectInBox(nearbyUnits, overlapQuery);

    for (moho::UserEntity* const nearbyEntity : nearbyUnits) {
      moho::UserUnit* const nearbyUnit = nearbyEntity != nullptr ? nearbyEntity->IsUserUnit() : nullptr;
      if (nearbyUnit == nullptr || (nearbyUnit->mIntelStateFlags & kIntelVisibleMask) == 0u) {
        continue;
      }
      if (moho::GetIUnitBridge(nearbyUnit)->GetBlueprint()->IsMobile() && !nearbyUnit->IsBeingBuilt()) {
        continue;
      }
      scfa::Rect2f nearbySkirt{};
      if (nearbyUnit->GetSkirt(&nearbySkirt)->Overlaps(skirt) && predicate(*nearbyUnit)) {
        return true;
      }
    }
    return false;
  }

  /**
   * Whether `unit` keeps a building off the place it stands on. `orderCanWait`: whether the order for it could be held
   * until a dying one is gone.
   */
  template <class OrderCanWait>
  [[nodiscard]] bool IsInTheWay(
    moho::CWldSession& session,
    const moho::UserUnit& unit,
    const OrderCanWait& orderCanWait
  )
  {
    // Added in our engine implementation (`ui_QueueOverReclaim`): a structure being reclaimed on our orders will be
    // gone before the queued build reaches it.
    if (
      moho::ui_QueueOverReclaim && HasQueuedReclaimOn(session, &unit) &&
      EveryPlayerHas(moho::EPeerFeature::QueueOverReclaim)
    ) {
      return false;
    }
    // Added in our engine implementation (`ui_QueueOverDying`): nothing brings a dead unit back, and an order for its
    // place waits here until the body is gone (`UserUnit::HoldOrder`).
    return !unit.IsDead() || !orderCanWait();
  }

  /**
   * Whether `predicate` (blueprint, skirt, order) picks a queued building: those the simulation has, any army's, and
   * those held here, whose order is null. The other arguments are those of `USERUNIT_CanBeBuiltAt`.
   */
  template <class Predicate>
  [[nodiscard]] bool AnyQueuedBuilding(
    moho::CWldSession& session,
    const moho::UserCommandIssueHelper* const ignoredCommand,
    const std::int32_t ignoredPreOrderId,
    const std::int32_t candidateCommandId,
    const Predicate& predicate
  )
  {
    if (session.mCommandManager != nullptr) {
      for (const auto& [issueCommandId, issueHelper] : session.mCommandManager->mCommands) {
        (void)issueCommandId;
        auto* const helper = issueHelper;
        if (
          helper == nullptr || ResolveHelperCommandType(*helper) != moho::EUnitCommandType::UNITCOMMAND_BuildMobile ||
          (ignoredCommand != nullptr && helper == ignoredCommand)
        ) {
          continue;
        }

        // Upcast to the class descriptor, as `RefreshQueuedBuildGhosts` does on this blueprint lane: the descriptor for
        // `RUnitBlueprint*` never matches a base of the object, and every queued order would be skipped.
        const scfa::RRef blueprintRef = scfa::MakeRRef<moho::REntityBlueprint>(helper->mConstantData.blueprint);
        const scfa::RRef unitBlueprintRef = scfa::REF_UpcastPtr(blueprintRef, moho::RUnitBlueprint::StaticGetClass());
        const auto* const blueprint = static_cast<const moho::RUnitBlueprint*>(unitBlueprintRef.mObj);
        if (blueprint == nullptr) {
          continue;
        }
        const moho::math::Vector3<float> target = ResolveHelperTargetPosition(*helper, &session);
        if (predicate(*blueprint, blueprint->GetSkirtRect(moho::SCoordsVec2{target.x, target.z}), helper)) {
          return true;
        }
      }
    }

    // With the pre-orders' switch off the cargo's are neither drawn nor sent, so they must not count.
    if (!moho::UserUnit::HasAnyTransportPreOrders()) {
      return false;
    }
    for (const auto& [entityId, orders] : sTransportPreOrders) {
      (void)entityId;
      for (const moho::SSTICommandIssueData& order : orders) {
        if (order.mCommandType != moho::EUnitCommandType::UNITCOMMAND_BuildMobile || order.mBlueprint == nullptr) {
          continue;
        }
        const bool ignored = (ignoredPreOrderId > 0 && order.nextCommandId == ignoredPreOrderId) ||
          (candidateCommandId > 0 && order.nextCommandId == candidateCommandId); // the squad's own building
        const moho::RUnitBlueprint* const blueprint = order.mBlueprint->IsUnitBlueprint();
        if (ignored || blueprint == nullptr) {
          continue;
        }
        const moho::SCoordsVec2 target{order.mTarget.mPos.x, order.mTarget.mPos.z};
        if (predicate(*blueprint, blueprint->GetSkirtRect(target), nullptr)) {
          return true;
        }
      }
    }
    return false;
  }
} // namespace

/**
 * Runs world-space placement validation, then rejects placements that overlap visible static or still-being-built unit
 * skirts or queued mobile-build command skirts. With `ui_QueueOverReclaim` on in a game whose players all announce
 * `EPeerFeature::QueueOverReclaim`, a unit that one of this client's queued reclaim orders targets doesn't block; with
 * `ui_QueueOverDying` and `EPeerFeature::QueueOverDying`, neither does a dead one whose body is still there.
 */
bool moho::USERUNIT_CanBeBuiltAt(
  CWldSession& session,
  const RUnitBlueprint* const buildBlueprint,
  const SCoordsVec2& buildPosition,
  const bool allowCommandOverlap,
  SOccupationResult* const buildInfo,
  const UserCommandIssueHelper* const ignoredCommand,
  const std::int32_t ignoredPreOrderId,
  const std::int32_t candidateCommandId
)
{
  (void)allowCommandOverlap;

  if (
    session.mWldMap == nullptr || session.mWldMap->mTerrainRes == nullptr ||
    session.mWldMap->mTerrainRes->mMap == nullptr
  ) {
    return true;
  }

  auto* const map = session.mWldMap->mTerrainRes->mMap;
  ISimResources* const resources = session.mSimResources.get();
  if (!OCCUPY_Check(*map, *buildBlueprint, buildPosition, *resources, *buildInfo)) {
    return false;
  }

  const SCoordsVec2 candidatePosition{buildInfo->pos.x, buildInfo->pos.z};
  const scfa::Rect2f candidateSkirt = buildBlueprint->GetSkirtRect(candidatePosition);
  const scfa::Rect2i& playableRect = map->mPlayableRect;
  if (
    static_cast<float>(playableRect.x0 + 2) >= candidateSkirt.x0 ||
    static_cast<float>(playableRect.z0 + 2) >= candidateSkirt.z0 ||
    candidateSkirt.x1 >= static_cast<float>(playableRect.x1 - 2) ||
    candidateSkirt.z1 >= static_cast<float>(playableRect.z1 - 2)
  ) {
    return false;
  }

  const auto isCandidate = [ignoredPreOrderId](const SSTICommandIssueData& order) {
    return order.nextCommandId == ignoredPreOrderId;
  };
  // One the simulation has (`ignoredCommand`, being dragged) can't wait, so the place stays taken for it; one that
  // waits already does so with the switch off too.
  const auto orderCanWait = [&] {
    return ignoredCommand == nullptr &&
      ((ui_QueueOverDying && EveryPlayerHas(EPeerFeature::QueueOverDying)) || AnyHeldOrder(isCandidate));
  };
  const bool blocked = AnyUnitOnPlace(session, candidateSkirt, [&](const UserUnit& unit) {
    return IsInTheWay(session, unit, orderCanWait);
  });
  if (blocked) {
    return false;
  }

  const auto onPlace =
    [&candidateSkirt](const RUnitBlueprint&, const scfa::Rect2f& queuedSkirt, const UserCommandIssueHelper*) {
    return queuedSkirt.Overlaps(candidateSkirt);
  };
  return !AnyQueuedBuilding(session, ignoredCommand, ignoredPreOrderId, candidateCommandId, onPlace);
}

/**
 * see the declaration.
 */
void moho::USERUNIT_CollectBuildNeighbours(
  CWldSession& session,
  const RUnitBlueprint& buildBlueprint,
  const scfa::Rect2f& area,
  std::vector<build_snap::Neighbour>& neighbours
)
{
  const UserArmy* const army = session.GetFocusUserArmy();
  const LuaPlus::LuaObject building = buildBlueprint.GetLuaBlueprint(session.mState);
  std::unordered_map<const RUnitBlueprint*, bool> known; // a base has many buildings of few kinds
  const auto gains = [&](const RUnitBlueprint& blueprint) {
    if (buildBlueprint.IsMobile() || blueprint.IsMobile()) {
      return false; // adjacency is between structures
    }
    const auto [entry, added] = known.try_emplace(&blueprint, false);
    if (added) {
      const LuaPlus::LuaObject other = blueprint.GetLuaBlueprint(session.mState);
      entry->second = build_snap::Gains(building, other) || build_snap::Gains(other, building);
    }
    return entry->second;
  };
  // A building that is begun is there twice, as a unit and as its order, and a held order once for each engineer.
  const auto add = [&neighbours](const scfa::Rect2f& skirt, const bool gaining) {
    const auto same = std::ranges::find_if(neighbours, [&skirt](const build_snap::Neighbour& other) {
      return other.skirt.x0 == skirt.x0 && other.skirt.z0 == skirt.z0 && other.skirt.x1 == skirt.x1 &&
        other.skirt.z1 == skirt.z1;
    });
    if (same != neighbours.end()) {
      same->gains = same->gains || gaining;
    } else {
      neighbours.push_back({skirt, gaining});
    }
  };

  const auto orderCanWait = [] {
    return ui_QueueOverDying && EveryPlayerHas(EPeerFeature::QueueOverDying);
  };
  (void)AnyUnitOnPlace(session, area, [&](UserUnit& unit) {
    if (IsInTheWay(session, unit, orderCanWait)) {
      scfa::Rect2f skirt{};
      (void)unit.GetSkirt(&skirt);
      add(skirt, unit.mArmy == army && !unit.IsDead() && gains(*GetIUnitBridge(&unit)->GetBlueprint()));
    }
    return false;
  });
  const auto isOurs = [army](UserCommandIssueHelper* const order) {
    if (order == nullptr) {
      return true; // held here
    }
    for (const UserUnit* const builder : *ResolveCommandIssueCursorEntities(*order)) {
      if (builder->mArmy == army) {
        return true;
      }
    }
    return false;
  };
  const auto addQueued =
    [&](const RUnitBlueprint& blueprint, const scfa::Rect2f& skirt, UserCommandIssueHelper* order) {
    if (skirt.Overlaps(area)) {
      add(skirt, gains(blueprint) && isOurs(order));
    }
    return false;
  };
  (void)AnyQueuedBuilding(session, nullptr, 0, 0, addQueued);
}

/**
 * Converts one cell-origin placement probe into world-space center
 * coordinates and forwards to the world-space buildability path.
 */
bool moho::USERUNIT_CanBeBuiltAt(
  CWldSession& session,
  const RUnitBlueprint* const buildBlueprint,
  const SOCellPos& cellPosition,
  const bool allowCommandOverlap,
  SOccupationResult* const buildInfo
)
{
  const float halfSizeX = static_cast<float>(buildBlueprint->mFootprint.mSizeX) * 0.5f;
  const float halfSizeZ = static_cast<float>(buildBlueprint->mFootprint.mSizeZ) * 0.5f;

  const SCoordsVec2 buildPosition{
    static_cast<float>(cellPosition.x) + halfSizeX,
    static_cast<float>(cellPosition.z) + halfSizeZ,
  };

  return USERUNIT_CanBeBuiltAt(session, buildBlueprint, buildPosition, allowCommandOverlap, buildInfo, nullptr);
}

namespace
{
  /**
   * The longest an order waits for a place, in ticks (30 seconds; the longest death measured takes 9). Then it goes
   * out all the same, and the simulation decides.
   */
  constexpr std::int32_t kLongestPlaceWait = 300;

  /**
   * Added in our engine implementation (`ui_QueueOverDying`): whether `order` is a building where a dying structure
   * still stands, the one thing an order waits for. Not what the player can't see now, nor a body the simulation has
   * let go of already.
   */
  [[nodiscard]] bool BodyOnPlace(
    moho::CWldSession& session,
    const moho::SSTICommandIssueData& order
  )
  {
    if (order.mCommandType != moho::EUnitCommandType::UNITCOMMAND_BuildMobile || order.mBlueprint == nullptr) {
      return false;
    }
    const moho::SCoordsVec2 place{order.mTarget.mPos.x, order.mTarget.mPos.z};
    return AnyUnitOnPlace(session, order.mBlueprint->GetSkirtRect(place), [](const moho::UserUnit& unit) {
      return unit.IsDead() && unit.mMarkedForDeletion == 0u;
    });
  }

  /**
   * How far from the middle of the place `builder` can build it, as `CUnitMobileBuildTask::Execute` measures it.
   */
  [[nodiscard]] float BuildReach(
    const moho::RUnitBlueprint& builder,
    const moho::RUnitBlueprint& building
  )
  {
    return builder.Economy.MaxBuildDistance +
      static_cast<float>(std::max(builder.mFootprint.mSizeX, builder.mFootprint.mSizeZ)) +
      std::max(building.Physics.SkirtSizeX, building.Physics.SkirtSizeZ);
  }

  /**
   * Takes the move to the place, if it is still queued, from every unit that got it.
   */
  void EndWalk(
    const SPlaceWait& wait
  )
  {
    moho::UserCommandIssueHelper* const walk = wait.mWalk.GetObjectPtr();
    if (walk == nullptr) {
      return;
    }
    for (auto& [entityId, other] : sPlaceWaits) {
      if (other.mWalk == walk) {
        other.mWalk = {};
      }
    }
    moho::ISSUE_DecreaseCommandCount(walk, 1);
  }

  /**
   * The unit's wait for the place of `order`, its first one. Another order than before, or one that was dragged, is a
   * new wait.
   */
  SPlaceWait& WaitFor(
    const moho::UserUnit& unit,
    const moho::SSTICommandIssueData& order,
    const std::int32_t gameTick
  )
  {
    SPlaceWait& wait = sPlaceWaits[unit.mParams.mEntityId];
    const moho::math::Vector3f& place = order.mTarget.mPos;
    if (wait.mOrderId != order.nextCommandId || wait.mPlace.x != place.x || wait.mPlace.z != place.z) {
      EndWalk(wait);
      wait.mOrderId = order.nextCommandId;
      wait.mPlace = place;
      wait.mSinceTick = gameTick;
      wait.mWalked = false;
    }
    return wait;
  }

  /**
   * Sends those of `units` that are too far away to build `order` to the edge of their build range, with an ordinary
   * move. When the order replaces their queue, the move does so in its stead, and a unit that is near enough stops what
   * it was doing. Otherwise only a unit that has nothing else left to do goes, and only once.
   */
  void WalkToPlace(
    moho::CWldSession& session,
    const scfa::fastvector<moho::UserUnit*>& units,
    const moho::SSTICommandIssueData& order,
    const bool replacesQueue
  )
  {
    const moho::math::Vector3f& place = order.mTarget.mPos;
    scfa::fastvector<moho::UserUnit*> walking{};
    scfa::fastvector<moho::UserUnit*> stopping{};
    moho::math::Vector3f goal{};
    float nearest = std::numeric_limits<float>::max();
    for (moho::UserUnit* const unit : units) {
      const bool idle = IsUserCommandManagerQueueEmpty(unit->GetCommandQueue());
      if (!replacesQueue && (!idle || WaitFor(*unit, order, session.mGameTick).mWalked)) {
        continue;
      }
      const moho::math::Vector3f& from = unit->mVariableData.mCurTransform.pos_;
      const float dx = from.x - place.x;
      const float dz = from.z - place.z;
      const float distance = std::sqrt((dx * dx) + (dz * dz));
      const float reach = BuildReach(*moho::GetIUnitBridge(unit)->GetBlueprint(), *order.mBlueprint);
      if (distance <= reach) {
        if (!idle) {
          stopping.push_back(unit);
        }
        continue;
      }
      walking.push_back(unit);
      if (distance < nearest) {
        nearest = distance;
        const float part = (reach - 1.0f) / distance;
        goal = moho::math::Vector3f{place.x + (dx * part), place.y, place.z + (dz * part)};
      }
    }

    if (!stopping.empty()) {
      (void)moho::ISSUE_Command(
        stopping, moho::SSTICommandIssueData(moho::EUnitCommandType::UNITCOMMAND_Stop), true, false
      );
    }
    if (walking.empty()) {
      return;
    }
    const moho::IWldTerrainRes& terrain = *session.mWldMap->mTerrainRes;
    goal.y = terrain.GetHeightField()->GetElevation(goal.x, goal.z);
    if (terrain.IsWaterEnabled()) {
      goal.y = std::max(goal.y, terrain.GetWaterElevation());
    }
    moho::SSTICommandIssueData move(moho::EUnitCommandType::UNITCOMMAND_Move);
    move.mTarget.mType = moho::EAiTargetType::AITARGET_Ground;
    move.mTarget.mEnt = 0xF0000000u;
    move.mTarget.mPos = goal;
    moho::UserCommandIssueHelper* const walk = moho::ISSUE_Command(walking, move, replacesQueue, false);
    for (moho::UserUnit* const unit : walking) {
      SPlaceWait& wait = WaitFor(*unit, order, session.mGameTick);
      wait.mWalked = true;
      wait.mWalk = moho::WeakPtr<moho::UserCommandIssueHelper>(walk);
    }
  }
} // namespace

bool UserUnit::TakesOrders(
  CWldSession& session
)
{
  return !IsDead() && mArmy != nullptr && mArmy == session.GetFocusUserArmy() && !IsAttachedToSomething(*this);
}

bool UserUnit::HoldsOrders() const
{
  const auto entityId = static_cast<std::uint32_t>(this->mParams.mEntityId);
  return sPlaceWaits.contains(entityId) && sTransportPreOrders.contains(entityId);
}

bool UserUnit::DropLastHeldOrder()
{
  if (!HoldsOrders()) {
    return false;
  }
  const auto own = sTransportPreOrders.find(static_cast<std::uint32_t>(this->mParams.mEntityId));
  own->second.pop_back();
  if (own->second.empty()) {
    sTransportPreOrders.erase(own);
  }
  return true;
}

bool UserUnit::HoldOrder(
  CWldSession& session,
  const scfa::fastvector<UserUnit*>& units,
  const SSTICommandIssueData& order,
  const bool clearQueue,
  scfa::fastvector<UserUnit*>& others
)
{
  const bool replacesQueue = clearQueue || order.mCommandType == EUnitCommandType::UNITCOMMAND_Stop;
  const bool dying = ui_QueueOverDying && BodyOnPlace(session, order) && EveryPlayerHas(EPeerFeature::QueueOverDying);
  if (!dying && sPlaceWaits.empty()) {
    return false;
  }

  scfa::fastvector<UserUnit*> waiting{};
  for (UserUnit* const unit : units) {
    // This ends what the unit holds; a new held order also ends what it was told in a transport it has just left.
    if (replacesQueue && (dying || sPlaceWaits.contains(static_cast<std::uint32_t>(unit->mParams.mEntityId)))) {
      unit->ClearTransportPreOrders();
    }
    const bool waits = (dying || unit->HoldsOrders()) && unit->TakesOrders(session);
    (waits ? waiting : others).push_back(unit);
  }
  if (waiting.empty()) {
    return false;
  }

  // When others get the order now, the ones that wait get theirs under an id of its own: with a shared one, deleting or
  // dragging it would find the others' command first.
  SSTICommandIssueData held = order;
  if (!others.empty()) {
    held.nextCommandId = 0;
  }
  AssignPreOrderCommandId(held);
  for (UserUnit* const unit : waiting) {
    std::vector<SSTICommandIssueData>& orders =
      sTransportPreOrders[static_cast<std::uint32_t>(unit->mParams.mEntityId)];
    orders.push_back(held);
    (void)WaitFor(*unit, orders.front(), session.mGameTick);
  }
  if (replacesQueue) {
    WalkToPlace(session, waiting, held, true);
  }
  return true;
}

void UserUnit::SendHeldOrders(
  CWldSession& session,
  const CmdId draggedOrder
)
{
  if (sPlaceWaits.empty()) {
    return;
  }

  std::vector<UserUnit*> units;
  for (auto it = sPlaceWaits.begin(); it != sPlaceWaits.end();) {
    UserEntity* const entity = session.LookupEntityId(static_cast<EntId>(it->first));
    UserUnit* const unit = entity != nullptr ? entity->IsUserUnit() : nullptr;
    const bool commanded = unit != nullptr && unit->TakesOrders(session);
    if (commanded && unit->HoldsOrders()) {
      units.push_back(unit);
      ++it;
      continue;
    }
    if (commanded) {
      EndWalk(it->second); // its orders were deleted
    }
    sTransportPreOrders.erase(it->first);
    it = sPlaceWaits.erase(it);
  }

  std::unordered_set<std::int32_t> waitingOrders;
  for (const UserUnit* const unit : units) {
    while (unit->HoldsOrders()) {
      const SSTICommandIssueData order =
        sTransportPreOrders.at(static_cast<std::uint32_t>(unit->mParams.mEntityId)).front();
      if (waitingOrders.contains(order.nextCommandId)) {
        break;
      }

      // Everyone it was given to gets it as one order, once it is the first one of each of them.
      scfa::fastvector<UserUnit*> group{};
      bool waits = order.nextCommandId == draggedOrder;
      for (UserUnit* const other : units) {
        if (!other->HoldsOrders()) {
          continue;
        }
        const auto& orders = sTransportPreOrders.at(static_cast<std::uint32_t>(other->mParams.mEntityId));
        const auto at = std::ranges::find(orders, order.nextCommandId, &SSTICommandIssueData::nextCommandId);
        if (at != orders.end()) {
          group.push_back(other);
          waits = waits || at != orders.begin();
        }
      }
      if (!waits && BodyOnPlace(session, order)) {
        std::int32_t since = session.mGameTick;
        for (const UserUnit* const other : group) {
          since = std::min(since, WaitFor(*other, order, session.mGameTick).mSinceTick);
        }
        waits = session.mGameTick - since < kLongestPlaceWait;
        if (waits) {
          WalkToPlace(session, group, order, false);
        }
      }
      if (waits) {
        waitingOrders.insert(order.nextCommandId);
        break;
      }

      for (const UserUnit* const other : group) {
        const auto entityId = static_cast<std::uint32_t>(other->mParams.mEntityId);
        EndWalk(sPlaceWaits.at(entityId));
        const auto own = sTransportPreOrders.find(entityId);
        own->second.erase(own->second.begin());
        if (own->second.empty()) {
          sTransportPreOrders.erase(own);
          sPlaceWaits.erase(entityId);
        }
      }
      (void)ISSUE_Command(group, order, /*clearQueue=*/false, /*notifyUi=*/false);
    }
  }
}

/**
 * Checks whether all selected user units are within each unit's own `Economy.MaxBuildDistance` from the snapped
 * world-space center of one candidate blueprint footprint.
 */
bool moho::USERUNIT_WithinBuildDistance(
  CWldSession& session,
  const RUnitBlueprint* const buildBlueprint,
  const SCoordsVec2& buildPosition
)
{
  fa::vector<UserUnit*> selectedUnits{};
  session.GetSelectionUnits(selectedUnits);
  if (selectedUnits.empty()) {
    return false;
  }

  const float halfSizeX = static_cast<float>(buildBlueprint->mFootprint.mSizeX) * 0.5f;
  const float halfSizeZ = static_cast<float>(buildBlueprint->mFootprint.mSizeZ) * 0.5f;
  const std::int32_t anchorCellX = static_cast<std::int32_t>(buildPosition.x - halfSizeX);
  const std::int32_t anchorCellZ = static_cast<std::int32_t>(buildPosition.z - halfSizeZ);

  const float snappedBuildCenterX = static_cast<float>(anchorCellX) + halfSizeX;
  const float snappedBuildCenterZ = static_cast<float>(anchorCellZ) + halfSizeZ;

  for (std::size_t i = 0; i < selectedUnits.size(); ++i) {
    UserUnit* const selected = selectedUnits[i];
    if (selected == nullptr) {
      continue;
    }

    const IUnit* const iunit = GetIUnitBridge(selected);
    const RUnitBlueprint* const selectedBlueprint = iunit->GetBlueprint();
    const float maxBuildDistance = selectedBlueprint->Economy.MaxBuildDistance;
    if (maxBuildDistance <= 0.0f) {
      continue;
    }

    const moho::math::Vector3f& unitPosition = iunit->GetPosition();
    const float dx = unitPosition.x - snappedBuildCenterX;
    const float dz = unitPosition.z - snappedBuildCenterZ;
    const float planarDistance = std::sqrt((dx * dx) + (dz * dz));
    if (planarDistance > maxBuildDistance) {
      return false;
    }
  }

  return true;
}
