// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <vector>

#include <cstddef>
#include <cstdint>
#include <new>

#include "scfa/core/containers/FastVector.h"
#include "legacy/containers/Map.h"
#include "legacy/containers/String.h"
#include "moho/ai/EFormationdStatusTypeInfo.h"
#include "moho/ai/FormationIndex.h"
#include "moho/ai/IFormationInstance.h"
#include "moho/containers/SCoordsVec2.h"
#include "moho/misc/WeakPtr.h"
#include "moho/unit/Broadcaster.h"
#include "moho/math/Quaternion.h"
#include "moho/math/Vector3.h"

namespace scfa
{
  class ReadArchive;
  class RType;
  class WriteArchive;
} // namespace scfa

namespace LuaPlus
{
  class LuaState;
}

namespace moho
{
  enum class EUnitCommandType : std::int32_t;
  class IUnit;
  class RRuleGameRules;
  class Sim;
  struct SOCellPos;
  class Unit;

#if SCFA_ARCH_64BIT
  /**
   * Added in our engine implementation (sim_FormationIndex): formations of sim_FormationIndexMin or more units answer
   * membership from indexes.
   */
  extern bool sim_FormationIndex;
  /**
   * With sim_FormationIndex: every indexed answer is also walked and compared (FORMATIONINDEX mismatch lines).
   */
  extern bool sim_FormationIndexCheck;
  /**
   * With sim_FormationIndex: smaller formations walk their maps.
   */
  extern int sim_FormationIndexMin;
#endif

  /**
   * `moho::EntId` is the 32-bit entity id `Entity.h` defines; restated here so
   * the map keys below do not drag the whole entity header into every
   * formation consumer.
   */
  using EntId = std::int32_t;

  /**
   * One unit's slot inside a formation group: the mapped value of
   * `SOffsetInfo::mUnitOffsets`, keyed by the unit's entity id. `RunScript`
   * fills one on the stack per assigned candidate -- `mUnit` bound to the unit,
   * `mLeaderPriority` from the running assignment counter, `mOffset` from the
   * scored slot, `mTargetPos` zero, `mHeadingAngle` +inf, both distances zero,
   * `mWeight` from the script slot -- and stores it with
   * `mUnitOffsets[entityId] = info`. `Update` then rewrites `mTargetPos`,
   * `mHeadingAngle` and both distances every tick.
   *
   * The compiler-generated special members are all real binary functions:
   * None of them has a source line of its own; `WeakPtr<IUnit>`'s members
   * produce them.
   */
  struct SUnitOffsetInfo
  {
    inline static scfa::RType* sType = nullptr;

    /**
     * Loads the unit weak-link, leader priority, offset, target position and
     * the four trailing floats from archive payload.
     */
    void MemberDeserialize(scfa::ReadArchive* archive);

    /**
     * Saves the unit weak-link, leader priority, offset, target position and
     * the four trailing floats into archive payload.
     */
    void MemberSerialize(scfa::WriteArchive* archive) const;

    /**
     * The unit this slot belongs to.
     */
    WeakPtr<IUnit> mUnit;
    /**
     * Assignment rank handed out by `RunScript`; `SOffsetInfo::GetLeader`
     * picks the live unit with the highest one.
     */
    std::int32_t mLeaderPriority;
    /**
     * Slot offset from the formation centre (`RunScript` phase 7), already
     * scaled and rotated by `ComputeRunScriptOffset`.
     */
    SCoordsVec2 mOffset;
    /**
     * Smoothed world-space position the unit is steering for (`Update`); zero
     * until the first update, which is why `GetTargetPosition` falls back to
     * the unit's own position.
     */
    moho::math::Vector3f mTargetPos;
    /**
     * Smoothed heading correction (radians) applied to the slot offset when
     * the leader is off its own slot; +inf until first computed.
     */
    float mHeadingAngle;
    /**
     * Distance from the unit to `mTargetPos` this tick; `CalcFormationSpeed`
     * compares it against `SOffsetInfo::mAvgDistToTarget` to speed
     * stragglers up and slow the leaders down.
     */
    float mDistToTarget;
    /**
     * Distance from this unit's slot position to the leader's;
     * `GetDistFromLeader` hands it to `Unit::UpdateInfoCache` as the unit's
     * formation ordering metric.
     */
    float mDistFromLeader;
    /**
     * The formation script's weight for the slot (`SFormationScriptSlot::
     * mWeight`); `GetPriority` turns it into the unit's integer priority.
     */
    float mWeight;
  };

  /**
   * One formation group: every unit of one layer that a single
   * `FORMATION_RunScript` pass placed, plus the group's bounding box, speed
   * and cached leader. `CFormationInstance::mOffsetInfo[layer]` holds one
   * vector of these per layer.
   *
   * The compiler-generated special members are all real binary functions and
   * fall straight out of the member types:
   * Only the default constructor below has a body of its own.
   */
  struct SOffsetInfo
  {
    inline static scfa::RType* sType = nullptr;

    /**
     * Default state for a fresh group: empty unit map, zero position, centre and offsets, a 2x2 minimum extent, both
     * flags clear, an unbounded speed (+inf, the identity for the min-reduction `RunScript` performs).
     */
    SOffsetInfo();

    /**
     * Writes one group: the whole unit map, position, the four coordinate pairs, both flags, both scalars and the
     * leader weak-link, each through its reflected RTTI serializer.
     */
    void MemberSerialize(scfa::WriteArchive* archive) const;

    /**
     * Read mirror of `MemberSerialize`.
     */
    void MemberDeserialize(scfa::ReadArchive* archive);

    /**
     * True when this group's bounding box (`mCenter` +/- `mExtent`) overlaps
     * `other`'s on both axes.
     */
    [[nodiscard]] bool Overlaps(const SOffsetInfo& other) const noexcept;

    /**
     * Returns the group's leader. When no leader is cached yet, walks the unit map for the live unit with the highest
     * `mLeaderPriority`, binds `mLeader` to it and returns it.
     */
    [[nodiscard]] Unit* GetLeader();

    /**
     * The placed units of this group, keyed by entity id.
     */
    fa::map<EntId, SUnitOffsetInfo> mUnitOffsets;
    /**
     * Zeroed by the constructor and copied by the special members.
     */
    moho::math::Vector3f mPos;
    /**
     * Mean of the script's slot offsets (`RunScript` phase 5).
     */
    SCoordsVec2 mSlotCenter;
    /**
     * Mean unit position when the script ran; the centre of the overlap box.
     */
    SCoordsVec2 mCenter;
    /**
     * Added to every slot offset while `mUseDynamicOffset` is set
     * (`GetFormationPosition`, `GetOffsetPosition`).
     */
    SCoordsVec2 mDynamicOffset;
    /**
     * Half-size of the overlap box: `max(2, slot span)` from `RunScript`,
     * raised to at least 10 when overlapping groups are merged.
     */
    SCoordsVec2 mExtent;
    bool mUseDynamicOffset;
    /**
     * Set by `CAiFormationInstance::Update` once every unit is close enough
     * to its slot; `IsInFormation` reports it to the units.
     */
    bool mInFormation;
    /**
     * Formation speed: the slowest unit's max speed times 0.85, reduced
     * further when overlapping groups are merged. `CalcFormationSpeed`
     * returns it.
     */
    float mSpeed;
    /**
     * Midpoint of the smallest and largest `SUnitOffsetInfo::mDistToTarget`
     * this tick; the reference `CalcFormationSpeed` scales each unit's speed
     * against.
     */
    float mAvgDistToTarget;
    /**
     * Cached leader, resolved lazily by `GetLeader`.
     */
    WeakPtr<IUnit> mLeader;
  };

  /**
   * Static reflection serializer callback for `SOffsetInfo`.
   */
  struct SOffsetInfoSerializer
  {
    /**
     * Reflection save-callback facade for `SOffsetInfo`. Forwards the reflected object pointer to
     * `SOffsetInfo::MemberSerialize`; `version` and the owner-ref are unused by the member.
     */
    static void Serialize(scfa::WriteArchive* archive, void* objectPtr, int version, scfa::RRef* ownerRef);

    /**
     * Reflection load-callback facade for `SOffsetInfo`. Forwards the reflected object pointer to
     * `SOffsetInfo::MemberDeserialize`; `version` and the owner-ref are unused by the member.
     */
    static void Deserialize(scfa::ReadArchive* archive, void* objectPtr, int version, scfa::RRef* ownerRef);
  };

  /**
   * One slot `FindSlotFor` has already handed out this plan: the position,
   * the footprint size it was reserved for and the layer it belongs to.
   * `PosIsFree` scans them so two units of one layer never get overlapping
   * slots.
   */
  struct SAssignedLocInfo
  {
    /**
     * Element-type reflection cache. It is filled once, at static
     * initialization, by `preregister_SAssignedLocInfoTypeInfo`
     * (`.CRT$XCL`-phase) rather than lazily by
     * `RFastVectorType<SAssignedLocInfo>::SerLoad`: that consumer calls
     * `scfa::LookupRType`, which throws if the type was not already
     * preregistered, so the real binary always publishes this descriptor
     * before any `SerLoad`/`SerSave` call can run. Static storage, so it does
     * not affect the 0x10 layout below.
     */
    inline static scfa::RType* sType = nullptr;

    SCoordsVec2 mPos;
    std::int32_t mSize;
    std::int32_t mLayer;

    SAssignedLocInfo() = default;

    /**
     * Initializes one assigned slot from `(position, size, layer)`.
     */
    SAssignedLocInfo(const SCoordsVec2& position, std::int32_t size, std::int32_t layer) noexcept;

    /**
     * Loads one assigned slot: position, footprint size and layer.
     */
    static void MemberDeserialize(SAssignedLocInfo* slot, scfa::ReadArchive* archive);

    /**
     * Stores one assigned slot: position, footprint size and layer.
     */
    static void MemberSerialize(const SAssignedLocInfo* slot, scfa::WriteArchive* archive);
  };

  /**
   * `RIndexed`-owning `SerLoad` callback body for `scfa::fastvector<SOffsetInfo>` reflection.
   */
  void LoadFastVectorSOffsetInfo(scfa::ReadArchive* archive, void* objectPtr, int version, scfa::RRef* ownerRef);

  /**
   * `RIndexed`-owning `SerSave` callback body for `scfa::fastvector<SOffsetInfo>`
   * reflection. Exposed for the same reason as `LoadFastVectorSOffsetInfo`.
   */
  void SaveFastVectorSOffsetInfo(scfa::WriteArchive* archive, void* objectPtr, int version, scfa::RRef* ownerRef);

  /**
   * `RIndexed::SetCount` slot body for `scfa::fastvector<SOffsetInfo>`
   * reflection. Exposed for the same reason as `LoadFastVectorSOffsetInfo`.
   */
  void SetFastVectorSOffsetInfoCount(void* vector, int count);

  /**
   * `RIndexed`-owning `SerLoad` callback body for `scfa::fastvector<SAssignedLocInfo>` reflection.
   */
  void LoadFastVectorSAssignedLocInfo(scfa::ReadArchive* archive, void* objectPtr, int version, scfa::RRef* ownerRef);

  /**
   * `RIndexed`-owning `SerSave` callback body for `scfa::fastvector<SAssignedLocInfo>` reflection. Exposed for the same
   * reason as `LoadFastVectorSAssignedLocInfo`.
   */
  void SaveFastVectorSAssignedLocInfo(scfa::WriteArchive* archive, void* objectPtr, int version, scfa::RRef* ownerRef);

  /**
   * `RIndexed::SetCount` slot body for `scfa::fastvector<SAssignedLocInfo>`
   * reflection. Exposed for the same reason as `LoadFastVectorSAssignedLocInfo`.
   */
  void SetFastVectorSAssignedLocInfoCount(void* vector, int count);

  /**
   * The counted-object reference count and the status-listener ring belong to
   * `IFormationInstance`'s own two bases (`moho::CountedObject` and
   * `Broadcaster<EFormationdStatus>`), so this class's fields follow them.
   * `mSim` and the trailing word stay on the derived class.
   *
   * `CFormationInstance::MemberSerialize` and `MemberDeserialize` are methods
   * on this class and touch only the fields below.
   */
  class CFormationInstance : public IFormationInstance
  {
  public:
    /**
     * The serializer helper and the base registration both read it.
     */
    inline static scfa::RType* sType = nullptr;

    /**
     * The default state a reflection-constructed instance starts from: reference count zero, self-linked listener ring,
     * no Lua state, rules or command, every container empty on its inline storage.
     */
    CFormationInstance();

    /**
     * Stamps the Lua state, game rules and command type, copies the caller's initial unit set into `mUnits` (the copy
     * links every element into its unit's weak chain), default-constructs both group vectors.
     */
    CFormationInstance(
      RRuleGameRules* rules,
      EUnitCommandType commandType,
      LuaPlus::LuaState* state,
      const scfa::fastvector_n<WeakPtr<IUnit>, 4>& units,
      const char* name,
      const SCoordsVec2& coords,
      const moho::math::Quaternionf& orientation
    );

    /**
     * The four trailing floats are the caller's `mDirection` quaternion, spread across contiguous stack slots by the
     * by-value ABI; reconstructed here as a single `moho::math::Quaternionf` parameter for clarity.
     */
    [[nodiscard]] static CFormationInstance* Create(
      RRuleGameRules* rules,
      LuaPlus::LuaState* state,
      const scfa::fastvector_n<WeakPtr<IUnit>, 4>& units,
      const char* name,
      const SCoordsVec2& coords,
      const moho::math::Quaternionf& orientation
    );

    /**
     * Reads the eighteen reflected fields back in the order MemberSerialize wrote them. The Lua state and game-rules
     * fields come back through typed pointer readers rather than a raw form.
     */
    void MemberDeserialize(scfa::ReadArchive* archive);

    /**
     * Writes the reflected base payload, the two owning pointers as unowned tracked references, then every formation
     * field. mSim and the trailing word are runtime-only and deliberately not written.
     */
    void MemberSerialize(scfa::WriteArchive* archive) const;

    EUnitCommandType mCommandType;
    scfa::fastvector_n<WeakPtr<IUnit>, 4> mUnits;
    scfa::fastvector_n<SOffsetInfo, 2> mOffsetInfo[2];
    fa::map<EntId, SCoordsVec2> mFormationPosCache;
    fa::map<EntId, SCoordsVec2> mOffsetPosCache;
    moho::math::Vector3f mForwardVector;
    moho::math::Quaternionf mOrientation;
    std::uint8_t mPlanUpdate;
    std::int32_t mMaxSize;
    LuaPlus::LuaState* mState;
    RRuleGameRules* mGamerules;
    /**
     * Every unit in the formation.
     * The formation groups, one vector per layer (`GetLayer`: 0 ground, 1 air).
     * Slots `FindSlotFor` has handed out for the current plan.
     */
    scfa::fastvector_n<SAssignedLocInfo, 16> mSlots;
    /**
     * `GetFormationPosition` results by entity id, valid until the centre
     * moves or the plan is rebuilt.
     * `GetOffsetPosition` results by entity id, same lifetime as
     * `mFormationPosCache`.
     * Rotation from the units' mean heading to the formation heading
     * (`UpdateFormation`); `RunScript` pre-rotates each unit's relative
     * position by it before matching slots.
     */
    moho::math::Quaternionf mOrientationChange;
    fa::string mScriptName;
    /**
     * The formation centre (`GetCoords`/`SetCoords`).
     */
    SCoordsVec2 mCoords;
    /**
     * Multiplies every script offset (`ComputeRunScriptOffset`); `SetScale`.
     */
    float mScale;
#if SCFA_ARCH_64BIT
    /**
     * Added in our engine implementation (sim_FormationIndex). For a formation of at least
     * `sim_FormationIndexMin` units: which group of each layer holds an entity id first (the group the walks
     * `Contains`, `GetOffsetInfo` and `RemoveUnit` stop at) and that group's slot for it, and where each unit
     * `mUnits` links sits in `mUnits`. Both are rebuilt on first use after the groups or the links change; a
     * smaller formation keeps the walks.
     */
    struct SMemberSlot
    {
      SOffsetInfo* mGroup[2]{};
      SUnitOffsetInfo* mInfo[2]{};
    };

    /**
     * The member slot of `id` (both layers empty when no group holds it), or null when the index is not used
     * (switch off, small formation): the caller walks the groups.
     */
    [[nodiscard]] const SMemberSlot* FindMemberSlot(EntId id) const;
    /**
     * `info`'s slot for `id`: the index's when `info` is the first group holding it, else `info`'s own map.
     */
    [[nodiscard]] SUnitOffsetInfo* FindUnitInfo(SOffsetInfo* info, EntId id) const;
    /**
     * Added in our engine implementation (sim_UnitTicksAhead): builds what the next lookups would, so that several
     * threads can look up at once.
     */
    void BuildIndexes() const;
    /**
     * Whether `mUnits` links `unit`: 1 yes, 0 no, -1 the index is not used (the caller scans `mUnits`).
     */
    [[nodiscard]] int FindLink(const IUnit* unit) const;
    /**
     * The groups changed: the member index is rebuilt on next use.
     */
    void InvalidateMemberIndex() const noexcept
    {
      mMemberIndexState = 0u;
    }
    /**
     * `mUnits` changed: the link index is rebuilt on next use.
     */
    void InvalidateLinkIndex() const noexcept
    {
      mLinkIndexState = 0u;
    }
    /**
     * `id` left a group of `layer`: its member slot for that layer moves to the next group holding it, if any.
     */
    void ForgetMember(EntId id, std::int32_t layer);

  private:
    void RebuildMemberIndex() const;
    void RebuildLinkIndex() const;

    mutable FormationFlatIndex<EntId, SMemberSlot> mMemberIndex;
    mutable FormationFlatIndex<const IUnit*, std::uint32_t> mLinkIndex;
    mutable std::uint8_t mMemberIndexState = 0u; // 0 stale, 1 built, 2 not used
    mutable std::uint8_t mLinkIndexState = 0u;   // 0 stale, 1 built, 2 not used

  public:
#endif

  public:
    /**
     * Copies the formation centre into `outCoords`.
     */
    SCoordsVec2* GetCoords(SCoordsVec2* outCoords) const override;

    /**
     * Moves the formation centre when the new one differs and is not NaN,
     * dropping every assigned slot and both position caches.
     */
    void SetCoords(const SCoordsVec2& coords) override;

    int UnitCount() const override;

    /**
     * Returns the formation layer this unit belongs to: `1` for air-motion blueprints, `0` for everything else. The
     * result indexes `mOffsetInfo`.
     */
    std::int32_t GetLayer(IUnit* unit) const override;

    /**
     * The group `unit` was placed in: the first group of the unit's layer whose unit map holds its entity id. Warns and
     * returns null when the unit is in no group.
     */
    SOffsetInfo* GetOffsetInfo(IUnit* unit) override;

    SCoordsVec2* GetFormationPosition(SCoordsVec2* dest, IUnit* unit, SOffsetInfo* info) override;

    SOCellPos* GetAdjustedFormationPosition(SOCellPos* dest, IUnit* unit, SOffsetInfo* info) override;

    /**
     * The unit's raw slot position (`mCoords + mOffset`, no free-slot
     * search), cached in `mOffsetPosCache`.
     */
    SCoordsVec2* GetOffsetPosition(SCoordsVec2* dest, IUnit* unit, SOffsetInfo* info) override;

    /**
     * The unit's smoothed `SUnitOffsetInfo::mTargetPos`, or its own position
     * before the first update has produced one.
     */
    moho::math::Vector3f* GetTargetPosition(moho::math::Vector3f* out, IUnit* unit, SOffsetInfo* info) override;

    /**
     * Base implementation: no leader distance, always zero.
     */
    float GetDistFromLeader(IUnit* unit, SOffsetInfo* info) override;

    /**
     * Base implementation: every unit has priority 1.
     */
    std::int32_t GetPriority(IUnit* unit, SOffsetInfo* info) override;

    float CalcFormationSpeed(IUnit* unit, float* speedScaleOut, SOffsetInfo* info) override;

    /**
     * Base implementation: no leader, always null.
     */
    Unit* GetLeader(IUnit* unit, SOffsetInfo* info) override;

    /**
     * The group whose leader the units of `info`, a group of `layer`, follow: an air group that overlaps ground groups
     * follows the first of them, any other group itself.
     */
    [[nodiscard]] SOffsetInfo& GetFollowedGroup(std::int32_t layer, SOffsetInfo& info);

    void AddUnit(IUnit* unit) override;

    void RemoveUnit(IUnit* unit) override;

    /**
     * Membership test: placed in a group of the unit's layer, or (with
     * `checkAll`) merely listed in `mUnits`.
     */
    bool Contains(IUnit* unit, bool checkAll) const override;

    /**
     * Resets transient formation-plan state: clears the assigned slots, both position caches (keeping their head
     * sentinels) and the orientation change, then destroys every group of both layers.
     */
    void CleanupFormation();

    /**
     * When a plan update is pending, clears the pending flag and runs one cleanup+rebuild pass: drops dead unit links,
     * resets transient formation state, and rebuilds the formation plan.
     */
    void Update() override;

    /**
     * The formation forward vector for a placed unit, zero otherwise.
     */
    moho::math::Vector3f* GetForwardVector(moho::math::Vector3f* out, IUnit* unit) const override;

    bool CommandIsForm() const override;

    /**
     * The unit's group `mInFormation` flag, or every group's when no valid
     * unit is given.
     */
    bool IsInFormation(IUnit* unit) const override;

    /**
     * Stores a changed script-offset scale and requests a plan rebuild.
     */
    void SetScale(float scale) override;

    void SetOrientation(const moho::math::Quaternionf& orientation) override;

    moho::math::Quaternionf* GetOrientation(moho::math::Quaternionf* outOrientation) const override;

    EUnitCommandType GetCommandType() const override;

    /**
     * Base implementation: hands `pos` straight back through `dest`. It never consults the assigned-slot table;
     * `CAiFormationInstance` overrides it with the real slot search.
     */
    virtual SCoordsVec2* FindSlotFor(SCoordsVec2* dest, const SCoordsVec2* pos, IUnit* unit);

    /**
     * Erases every null, dead or destroy-queued unit from `mUnits` and
     * reports whether `checkForUnit` is still in the set.
     */
    bool RemoveDeadUnits(IUnit* checkForUnit);

    /**
     * Scales one script-local formation offset, optionally rotates it by the
     * current formation orientation, then multiplies by slot-span scale.
     */
    SCoordsVec2* ComputeRunScriptOffset(const SCoordsVec2* sourceOffset, SCoordsVec2* dest) const;

    /**
     * Partitions the shared candidate-unit list by `GetLayer()`: every unit whose layer matches `layerIndex` is moved
     * out of `candidateUnits` into `layerUnitsOut` (erased from the shared list so a later layer's pass never sees it.
     */
    void PreRunScript(
      scfa::fastvector_n<WeakPtr<IUnit>, 4>& layerUnitsOut,
      scfa::fastvector_n<WeakPtr<IUnit>, 4>& candidateUnits,
      std::int32_t layerIndex
    );

    /**
     * Claims this layer's units out of the shared candidate list via `PreRunScript`, runs the formation script over
     * them via `RunScript` when any were claimed, then releases the per-layer scratch list.
     */
    void Setup(scfa::fastvector_n<WeakPtr<IUnit>, 4>& candidateUnits, std::int32_t layerIndex);

    /**
     * 1010 instructions. Builds a Lua unit table from `units` and calls `moho::FORMATION_RunScript`; early-exits if it
     * produced no slots.
     */
    void RunScript(scfa::fastvector_n<WeakPtr<IUnit>, 4>& units, std::int32_t layerIndex);

    /**
     * Snapshots every live, mobile, non-building, non-destroy-queued linked unit into a scratch unit set, accumulates
     * the formation's mean facing and each unit's max footprint size.
     */
    void UpdateFormation();

    /**
     * Resets the transient formation plan, then lets the members and the
     * IFormationInstance base tear themselves down.
     */
    ~CFormationInstance() override;

  private:
    /**
     * Drops every assigned slot back to inline storage and empties both
     * position caches, keeping their head sentinels.
     */
    void ClearSlotCaches();
  };

  class CAiFormationInstance : public CFormationInstance
  {
  public:
    /**
     * A standalone out-of-line body exists but is unreferenced; see the .cpp definition for the full evidence note. The
     * behavior is proven from the identical sequence inlined into `operator new`.
     */
    CAiFormationInstance();

    /**
     * Inlined into `CAiFormationDBImpl::NewFormation` -- `::operator new`, the
     * base constructor with the sim's rules and Lua state, the `CAiFormationInstance` vtable, then `mSim`.
     */
    CAiFormationInstance(
      Sim* sim,
      RRuleGameRules* rules,
      EUnitCommandType commandType,
      LuaPlus::LuaState* state,
      const scfa::fastvector_n<WeakPtr<IUnit>, 4>& units,
      const char* name,
      const SCoordsVec2& coords,
      const moho::math::Quaternionf& orientation
    );

    /**
     * Resets the transient plan, unregisters this instance from the owning
     * formation DB, then lets `~CFormationInstance` tear the members down.
     */
    ~CAiFormationInstance() override;

    /**
     * Reads serialized formation-instance members from the archive.
     */
    void MemberDeserialize(scfa::ReadArchive* archive);

    /**
     * Writes serialized formation-instance members to the archive.
     */
    void MemberSerialize(scfa::WriteArchive* archive) const;

    /**
     * The unit's `SUnitOffsetInfo::mDistFromLeader`, zero when it has no
     * slot in `info`.
     */
    float GetDistFromLeader(IUnit* unit, SOffsetInfo* info) override;

    /**
     * The unit's priority order: `10 * (int)SUnitOffsetInfo::mWeight`,
     * floored at 1; always 1 for guarding units and units without a slot.
     */
    std::int32_t GetPriority(IUnit* unit, SOffsetInfo* info) override;

    float CalcFormationSpeed(IUnit* unit, float* speedScaleOut, SOffsetInfo* info) override;

    /**
     * The leader the unit follows: the guarded unit for guard commands, else its group's leader (air groups follow the
     * first overlapping ground group's leader instead).
     */
    Unit* GetLeader(IUnit* unit, SOffsetInfo* info) override;

    /**
     * Advances every group of both layers: resolves the leader, refreshes each unit's target position and distances,
     * and raises `mInFormation` (broadcasting `FORMATIONSTATUS_FormationAtGoal`) once every unit is close to its slot.
     */
    void Update() override;

    /**
     * Added in our engine implementation (`sim_ParallelFormations`): `Update` in its two parts. The plan refresh can
     * run Lua and stays on the sim thread; the groups part writes only this formation.
     */
    void RefreshPlanForUpdate();
    void UpdateGroups(std::uint32_t* heldAtGoal, const moho::math::Vector3f* leaderGoals = nullptr);

    /**
     * Added in our engine implementation (`sim_ParallelFormations`): the goal `UpdateGroups` asks each steering
     * leader's navigator for, one entry per group in its walk order. Asking feeds the sim checksum, so the sim thread
     * asks, in formation order, and the update reads the answers.
     */
    void CollectLeaderGoals(std::vector<moho::math::Vector3f>& goals);

    /**
     * Added in our engine implementation (`sim_ParallelFormations`): the at-goal events `UpdateGroups` counted
     * instead of broadcasting, broadcast now.
     */
    void BroadcastHeldAtGoal(std::uint32_t count);

    /**
     * Resolves one free formation slot near `pos`, records it in `mSlots`, and falls back to the current unit position
     * when no free slot can be found.
     */
    SCoordsVec2* FindSlotFor(SCoordsVec2* dest, const SCoordsVec2* pos, IUnit* unit) override;

    /**
     * True when no assigned slot of `layer` overlaps `position` by `size`.
     */
    virtual bool PosIsFree(const SCoordsVec2& position, std::int32_t size, std::int32_t layer) const;

    /**
     * Added in our engine implementation: formations get their memory from a free list of their own, last freed first
     * reused, instead of the general allocator.
     */
    [[nodiscard]] static void* operator new(std::size_t size);
    [[nodiscard]] static void* operator new(
      std::size_t,
      void* const place
    ) noexcept
    {
      return place;
    }
    static void operator delete(void* block, std::size_t size) noexcept;
    static void operator delete(
      void*,
      void*
    ) noexcept
    {}

  public:
    Sim* mSim;
  };

  /**
   * Constructs/preregisters RTTI metadata for `SUnitOffsetInfo`.
   */
  [[nodiscard]] scfa::RType* preregister_SUnitOffsetInfoTypeInfo();

  /**
   * Constructs/preregisters RTTI metadata for `SAssignedLocInfo`.
   */
  [[nodiscard]] scfa::RType* preregister_SAssignedLocInfoTypeInfo();

  /**
   * Constructs/preregisters RTTI metadata for `IFormationInstance`.
   */
  [[nodiscard]] scfa::RType* preregister_IFormationInstanceTypeInfo();

  /**
   * Constructs/preregisters RTTI metadata for
   * `std::map<EntId,SUnitOffsetInfo>`.
   */
  [[nodiscard]] scfa::RType* preregister_RMapType_EntId_SUnitOffsetInfo();

  /**
   * Constructs/preregisters RTTI metadata for
   * `Broadcaster<EFormationdStatus>`.
   */
  [[nodiscard]] scfa::RType* preregister_RBroadcasterRType_EFormationdStatus();

  /**
   * Constructs/preregisters RTTI metadata for `Listener<EFormationdStatus>`.
   */
  [[nodiscard]] scfa::RType* preregister_RListenerRType_EFormationdStatus();

  /**
   * Constructs/preregisters RTTI metadata for `std::map<EntId,SCoordsVec2>`.
   */
  [[nodiscard]] scfa::RType* preregister_RMapType_EntId_SCoordsVec2();
} // namespace moho
