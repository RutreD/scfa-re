// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include "legacy/containers/Map.h"
#include <cstdint>
#include <span>
#include <vector>

#include "scfa/core/containers/FastVector.h"
#include "scfa/core/containers/Rect2.h"
#include "scfa/core/utils/SharedPtrUtils.h"
#include "legacy/containers/Vector.h"
#include "moho/ai/IAiReconDB.h"
#include "moho/ai/ReconBlipIndex.h"
#include "moho/entity/EntityCategoryLookupResolver.h"
#include "moho/entity/Entity.h"
#include "moho/misc/WeakPtr.h"
#include "moho/sim/STIMap.h"
#include "moho/math/Box3.h"
#include "moho/math/Vector3.h"

namespace moho
{
  class CArmyImpl;
  class SimArmy;
  class CInfluenceMap;
  class Sim;
  struct SWorldBeam;
  struct SReconPointProbe;

  /**
   * Raw map header used by CAiReconDBImpl for blip lookup tree ownership.
   */
  class ReconBlip;
  class CAniPose;
  class RScmResource;
  struct SReconKey;

  /**
   * Ordering for the recon-blip map: the source entity id alone. The weak
   * source-unit handle rides along in the key but takes no part in the
   * compare, which is why one source entity can hold several blips and why
   * the lookups come in `lower_bound`/`upper_bound` pairs.
   */
  struct SReconKeyLess
  {
    [[nodiscard]] static bool operator()(const SReconKey& lhs, const SReconKey& rhs) noexcept;
  };

  /**
   * The value is `pair<const SReconKey, ReconBlip*>`, and the size guard is that
   * value type's `max_size`. The insert links at the leaf without an
   * equivalence probe, so this is a multimap, not a map.
   */
  using ReconBlipMap = fa::multimap<SReconKey, ReconBlip*, SReconKeyLess>;

  /**
   * Key payload used by `CAiReconDBImpl::mBlipMap` multimap.
   *
   * A weak pointer to the blip's source entity plus that entity's id; only the id takes part in the ordering.
   *
   * WeakPtr<Entity>`. (unit + 8) + 4: 0`, the `Unit` -> `Entity` -> `WeakObject` casts, `ReconTick` decodes it as `slot
   * - 4` and tests `Entity`'s `DestroyQueued` byte, and the serializer reads and writes it through the
   * `WeakPtr<Entity>` type. It was declared `WeakPtr<Unit>`, which put the keys on the unit's `IUnit` chain instead and
   * saved that slot under a type that decodes it four bytes off.
   */
  struct SReconKey
  {
    WeakPtr<Entity> sourceEntity;
    std::uint32_t sourceEntityId;

    /**
     * Deserializes source-unit weak pointer plus source entity-id payload.
     */
    void MemberDeserialize(scfa::ReadArchive* archive);

    /**
     * Serializes source-unit weak pointer plus source entity-id payload.
     */
    void MemberSerialize(scfa::WriteArchive* archive) const;

    static scfa::RType* sType;
  };

  class CAiReconDBImpl : public IAiReconDB
  {
  public:
    /**
     * Saves this object's members.
     */
    void MemberSerialize(scfa::WriteArchive* archive) const;

    /**
     * Loads this object's members.
     */
    void MemberDeserialize(scfa::ReadArchive* archive);

    /**
     * Initializes recon map/list/grid lanes with no owning army and fog-of-war
     * disabled.
     */
    CAiReconDBImpl();

    /**
     * Initializes recon maps/grids from the owning army and optionally enables
     * fog-of-war vision/water grids.
     */
    CAiReconDBImpl(SimArmy* army, bool fogOfWar);

    ~CAiReconDBImpl() override;

    void ReconTick(int dTicks) override;

    /**
     * Traverses `mBlipMap` and refreshes each blip's per-army cached payload from its source unit when that source
     * still exists and is not queued for destruction.
     */
    void ReconRefresh() override;

    /**
     * Added in our engine implementation: the mesh and pose handles ReconRefresh's blips gave
     * up, in map order, recorded by RefreshDeferringHandles for ApplyRefreshFixups to drop.
     * Static storage per army, so a worker never allocates.
     */
    struct SRefreshFixups
    {
      static constexpr std::size_t kCapacity = 8192u;
      static constexpr std::size_t kChunk = 128u; // blips of one RefreshByBlip call

      /**
       * One blip's displaced handles; empty where the handle did not change.
       */
      struct SReleasedHandles
      {
        std::uint32_t mSourceEntityId; // RefreshByBlip: the blip's place in map order
        bool mBinaryLane;
        std::shared_ptr<RScmResource> mMesh;
        std::shared_ptr<CAniPose> mPriorPose;
        std::shared_ptr<CAniPose> mPose;
      };

      SReleasedHandles mReleased[kCapacity];
      std::uint32_t mChunkCounts[kCapacity / kChunk]; // RefreshByBlip: entries of each call, from its kChunk * call on
      std::size_t mCount;
      bool mOverflow; // more blips than kCapacity: ApplyRefreshFixups reruns ReconRefresh()
      bool mByBlip;   // RefreshByBlip filled it
    };

    /**
     * Added in our engine implementation (`sim_ReconRefreshByBlip`): one army
     * RefreshByBlip refreshes.
     */
    struct SRefreshTarget
    {
      std::int32_t mArmyIndex;
      SRefreshFixups* mFixups;
    };

    /**
     * Added in our engine implementation (`sim_ReconRefreshByBlip`): RefreshDeferringHandles of every army in
     * `targets`, one blip at a time, so a blip.
     */
    static void RefreshByBlip(std::size_t chunk, std::span<const SRefreshTarget> targets);

    /**
     * The blips of this step, in entity-id order; `Sim::RefreshBlips` fills it (sim thread).
     */
    [[nodiscard]] static std::vector<ReconBlip*>& RefreshWalk();

    /**
     * Added in our engine implementation: the part of ReconRefresh() a CSimWorkerPool worker may run. It writes only
     * this army's `SPerArmyReconInfo` slots and reads source units nothing else writes during the refresh phase.
     */
    void RefreshDeferringHandles(SRefreshFixups& fixups);

    /**
     * Added in our engine implementation: finishes RefreshDeferringHandles on the sim thread, dropping the displaced
     * handles in map order. Together the two equal ReconRefresh().
     */
    void ApplyRefreshFixups(SRefreshFixups& fixups);

    /**
     * Computes recon flags for an area and merges allied-army recon state
     * before applying counter-intel suppression.
     */
    [[nodiscard]]
    EReconFlags ReconCanDetect(const moho::Rect2<int>& rect, float y, int oldFlags) const override;

    /**
     * Classifies point medium (surface/underwater) and resolves detection
     * through the shared recon-flag aggregation path.
     */
    [[nodiscard]]
    EReconFlags ReconCanDetect(const moho::math::Vector3f& pos, int oldFlags) const override;

    /**
     * Runs map/alliance/layer gating for an entity probe and resolves final
     * recon flags through the point recon helper chain.
     */
    [[nodiscard]] EReconFlags ReconCanDetect(Entity* ent, const moho::math::Vector3f& pos, EReconFlags oldFlags) const;

    /**
     * Resolves LOS visibility for the far beam endpoint selected by beam
     * direction state (`mFromStart`).
     */
    [[nodiscard]] bool BeamIsVisible(const SWorldBeam& beam) const;

    void ReconGetBlips(const moho::math::Box3<float>& box, scfa::core::FastVector<Entity*>* outBlips) const override;

    void ReconGetBlips(
      const moho::math::Vector3f& center,
      float radius,
      scfa::core::FastVector<Entity*>* outBlips
    ) const override;

    [[nodiscard]]
    const fa::vector<ReconBlip*>& ReconGetBlips() const override;

    [[nodiscard]]
    std::shared_ptr<CIntelGrid> ReconGetVisionGrid() const override;

    [[nodiscard]]
    std::shared_ptr<CIntelGrid> ReconGetWaterGrid() const override;

    [[nodiscard]]
    std::shared_ptr<CIntelGrid> ReconGetRadarGrid() const override;

    [[nodiscard]]
    std::shared_ptr<CIntelGrid> ReconGetSonarGrid() const override;

    [[nodiscard]]
    std::shared_ptr<CIntelGrid> ReconGetOmniGrid() const override;

    [[nodiscard]]
    std::shared_ptr<CIntelGrid> ReconGetRCIGrid() const override;

    [[nodiscard]]
    std::shared_ptr<CIntelGrid> ReconGetSCIGrid() const override;

    [[nodiscard]]
    std::shared_ptr<CIntelGrid> ReconGetVCIGrid() const override;

    void ReconSetFogOfWar(bool enabled) override;

    [[nodiscard]]
    bool ReconGetFogOfWar() const override;

    /**
     * No-op checksum hook in this implementation.
     */
    void UpdateSimChecksum() override;

    [[nodiscard]]
    ReconBlip* ReconGetBlip(Unit* unit) const override;

    [[nodiscard]]
    EntitySetTemplate<Entity> ReconGetJamingBlips(Unit* unit) override;

    void ReconFlushBlipsInRect(const moho::Rect2<int>& rect) override;

    /**
     * Clears per-army recon flags for orphan + mapped blips, emits intel-loss
     * events, destroys unused blips, and resets map/list state.
     */
    void Flush();

    /**
     * Allocates and constructs a CAiReconDBImpl instance.
     */
    [[nodiscard]]
    static CAiReconDBImpl* Create(SimArmy* army, bool fogOfWar);

  private:
  public:
    struct SNewBlip
    {
      Unit* sourceUnit;
      std::uint8_t fake;
      EReconFlags detectedFlags;
    };

  public:
    /**
     * Dispatches one `OnIntelChange` callback to army script for a single
     * recon-sense lane transition.
     */
    void CheckEvent(ReconBlip* blip, int newFlags, EReconFlags changedFlag);

    /**
     * Diffs old/new recon masks and emits lane-specific intel-change events.
     */
    void CheckIntelEvents(ReconBlip* blip, int oldFlags, int newFlags);

    /**
     * Materializes pending blip requests, updates per-army state, and inserts
     * resulting blips into the typed blip map.
     */
    void GenerateNewBlips(const fa::vector<SNewBlip>& pending);

    /**
     * Reuses a matching source-unit blip when possible, otherwise allocates and
     * constructs a new `ReconBlip`.
     */
    [[nodiscard]] ReconBlip* FindOrCreateBlip(const SNewBlip& candidate);

    /**
     * Refreshes per-army recon snapshot payload for `blip`.
     */
    void RefreshBlip(ReconBlip* blip, Unit* sourceUnit);

    /**
     * Updates one blip's per-army recon flags and side effects for this army.
     */
    void UpdateBlip(ReconBlip* blip, Unit* sourceUnit, std::uint32_t newFlags);

    /**
     * range-pair, Unit *, EReconFlags, fa::vector<SNewBlip> & Updates the map-owned blips in `[first, last)` (one
     * source unit's range, found by the caller), prunes excess fake jammer blips.
     */
    void UpdateBlips(
      ReconBlipMap::iterator first,
      ReconBlipMap::iterator last,
      Unit* sourceUnit,
      EReconFlags detectedFlags,
      fa::vector<SNewBlip>& pending
    );

    /**
     * Clears this army's recon state on `blip` and destroys it if no longer used.
     */
    void DeleteBlip(ReconBlip* blip);

    /**
     * range-pair Clears this army's recon state for the map-owned blips in `[first, last)` (one source unit's range,
     * found by the caller) and erases that range from the typed recon map.
     */
    void DeleteBlips(ReconBlipMap::iterator first, ReconBlipMap::iterator last);

    /**
     * Merges rectangle recon senses from this army + allies and applies
     * rectangle counter-intel filtering.
     */
    [[nodiscard]]
    EReconFlags GetReconFlagsForRect(const moho::Rect2<int>& rect, EReconFlags oldFlags, bool isUnderwater) const;

    /**
     * Merges point recon senses from this army and allied recon DBs, then
     * applies point counter-intel filtering.
     */
    [[nodiscard]]
    EReconFlags
    GetReconFlags(Entity* entity, const moho::math::Vector3f& pos, EReconFlags oldFlags, bool belowWater) const;

    /**
     * Computes one-army point recon senses (LOS/radar/sonar/omni) before
     * counter-intel suppression.
     */
    [[nodiscard]]
    EReconFlags GetNewReconFor(const SReconPointProbe& probe, EReconFlags oldFlags, bool belowWater) const;

    /**
     * Applies point counter-intel and stealth/counter-stealth suppression to raw recon flags. `(entity, pos)` arrive in
     * the `GetReconFlags` probe, as for `GetNewReconFor`.
     */
    [[nodiscard]]
    EReconFlags ApplyReconCounters(const SReconPointProbe& probe, EReconFlags flags) const;

    /**
     * Evaluates direct detection senses (LOS/radar/sonar/omni) over one
     * rectangle for this army's recon grids.
     */
    [[nodiscard]] EReconFlags GetDetection(const moho::Rect2<int>& rect, EReconFlags oldFlags, bool isUnderwater) const;

    /**
     * Applies radar/sonar/LOS suppression against counter-intel coverage.
     */
    [[nodiscard]] EReconFlags DoCounterDetection(const moho::Rect2<int>& rect, EReconFlags flags) const;

    [[nodiscard]] static CIntelGrid* MakeGrid(STIMap* map, std::uint32_t gridSize);

  public:
    static scfa::RType* sType;

    /**
     * World units per cell of the recon grids the constructor builds: the
     * vision grid, and every other one -- water, radar, sonar, omni and the
     * three counter-intel grids. An archive load rebuilds each grid at its
     * saved size, so these are the only sizes recon grids ever have.
     */
    static constexpr std::uint32_t kVisionGridCellSize = 2u;
    static constexpr std::uint32_t kIntelGridCellSize = 4u;

    ReconBlipMap mBlipMap;
    fa::vector<ReconBlip*> mBblips;
    fa::vector<ReconBlip*> mTempBlips;
    SimArmy* mArmy;
    STIMap* mMapData;
    Sim* mSim;
    CInfluenceMap* mIMap;
    std::shared_ptr<CIntelGrid> mVisionGrid;
    std::shared_ptr<CIntelGrid> mWaterGrid;
    std::shared_ptr<CIntelGrid> mRadarGrid;
    std::shared_ptr<CIntelGrid> mSonarGrid;
    std::shared_ptr<CIntelGrid> mOmniGrid;
    std::shared_ptr<CIntelGrid> mRCIGrid;
    std::shared_ptr<CIntelGrid> mSCIGrid;
    std::shared_ptr<CIntelGrid> mVCIGrid;
    EntityCategorySet mVisibleToReconCategory;
    std::uint8_t mFogOfWar;
    mutable ReconBlipIndex mBlipIndex; // Added in our engine implementation, sim_ReconBlipIndex
  };

  /**
   * Added in our engine implementation (`sim_ReconQueryCache`): the detection query of each unit in
   * `db`'s next ReconTick main loop, computed ahead on sim workers while that ReconTick runs. The
   * query only reads (positions, layers, alliances, intel states, intel grids), and nothing
   * ReconTick's C++ does before or in its loop writes those; the grids advance after the loop. The
   * caller stops the cache before anything else could change them, and from then on the loop
   * queries itself.
   * - `RECON_StartQueryCache` (sim thread) lists the units the loop will query, in its order, and
   *   returns the number of chunks to fill (0: no cache this tick).
   * - `RECON_FillQueryCache` (any thread) computes chunks [first, last).
   * - `RECON_StopQueryCache` (sim thread) stops serving; the caller still waits for its fills.
   */
  extern bool sim_ReconQueryCache;
  /**
   * Added in our engine implementation: a tick refreshes the armies' recon records blip by blip
   * (CAiReconDBImpl::RefreshByBlip).
   */
  extern bool sim_ReconRefreshByBlip;
  extern bool sim_ReconRefreshSkip;
  /**
   * Added in our engine implementation (64-bit): the by-blip refresh reads a record's pose handles only when
   * ReconBlip::PoseMay says.
   */
  extern bool sim_BlipPoseHint;
  /**
   * Added in our engine implementation (64-bit): the recon tick walks the units through EntityDB's flat list
   * (CAiReconDBImpl.cpp).
   */
  extern bool sim_ReconUnitFlatWalk;
  /**
   * sim_ReconRefreshSkip: a blip's summary counts only if made in this generation (raised when the switch is
   * turned on again, as the records may have changed while it was off).
   */
  extern std::uint32_t gReconSkipGeneration;
  [[nodiscard]] std::size_t RECON_StartQueryCache(const CAiReconDBImpl* db);
  void RECON_FillQueryCache(std::size_t firstChunk, std::size_t lastChunk);
  void RECON_StopQueryCache() noexcept;
} // namespace moho
