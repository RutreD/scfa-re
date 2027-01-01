// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "CEconomy.h"

#include <bit>
#include <cstdint>
#include <cstdlib>
#include <typeinfo>
#include <new>

#include "scfa/core/containers/ArchiveSerialization.h"
#include "scfa/core/containers/FastVector.h"
#include "scfa/core/containers/ReadArchive.h"
#include "scfa/core/containers/WriteArchive.h"
#include "scfa/core/reflection/Reflection.h"
#include "scfa/core/utils/Global.h"
#include "legacy/containers/Vector.h"
#include "moho/ai/EEconResourceTypeInfo.h"
#include "moho/sim/CArmyImpl.h"
#include "moho/sim/CArmyStats.h"
#include "moho/console/CConCommand.h"
#include "moho/sim/CEconStorage.h"
#include "moho/sim/Sim.h"
#include "scfa/core/reflection/StaticInitPhase.h"

namespace
{
  bool sim_FastEconStats = true;
  moho::TConVar<bool> gTConVar_sim_FastEconStats(
    "sim_FastEconStats",
    "Bypasses string map lookups for per-tick army economy statistics updates.",
    &sim_FastEconStats
  );
  class SEconValueTypeInfo final : public scfa::RType
  {
  public:
    [[nodiscard]] const char* GetName() const override
    {
      return "SEconValue";
    }

    void Init() override
    {
      size_ = sizeof(moho::SEconValue);
      scfa::RType::Init();
      Finish();
    }
  };

  class SEconTotalsTypeInfo final : public scfa::RType
  {
  public:
    [[nodiscard]] const char* GetName() const override
    {
      return "SEconTotals";
    }

    void Init() override
    {
      size_ = sizeof(moho::SEconTotals);
      scfa::RType::Init();
      Finish();
    }
  };

  /**
   * Exact source location cited by every `HandleAssertFailure` call this file's
   * real double-registration guards raise (lines 84/87/231).
   */
  [[maybe_unused]] constexpr const char* kSerializationSourcePath = __FILE__;
  [[maybe_unused]] constexpr const char* kLoadAssertText = "!type->mSerLoadFunc";
  [[maybe_unused]] constexpr const char* kSaveAssertText = "!type->mSerSaveFunc";
  [[maybe_unused]] constexpr const char* kConstructAssertText = "!type->mSerConstructFunc";
  [[maybe_unused]] constexpr int kSerializationLoadLine = 84;
  [[maybe_unused]] constexpr int kSerializationSaveLine = 87;
  [[maybe_unused]] constexpr int kSerializationConstructLine = 231;

  template <class TObject>
  [[nodiscard]] scfa::RRef MakeStaticRef(
    TObject* const object,
    scfa::RType* const staticType
  ) noexcept
  {
    scfa::RRef out{};
    out.mObj = object;
    out.mType = staticType;
    return out;
  }

  [[nodiscard]] scfa::RType* CachedSEconValueType()
  {
    if (!moho::SEconValue::sType) {
      moho::SEconValue::sType = scfa::LookupRType(typeid(moho::SEconValue));
      if (!moho::SEconValue::sType) {
        moho::SEconValue::sType = moho::preregister_SEconValueTypeInfo();
      }
    }
    return moho::SEconValue::sType;
  }

  [[nodiscard]] scfa::RType* CachedSEconTotalsType()
  {
    static scfa::RType* cached = nullptr;
    if (!cached) {
      cached = scfa::LookupRType(typeid(moho::SEconTotals));
      if (!cached) {
        cached = moho::preregister_SEconTotalsTypeInfo();
      }
    }
    return cached;
  }

  [[nodiscard]] moho::CEconRequest* RequestFromNode(
    moho::TDatListItem<void, void>* const node
  ) noexcept
  {
    // `CEconRequest::mNode` is the link `mConsumptionData` threads.
    return moho::TDatListItem<void, void>::owner_from_member_node<moho::CEconRequest, &moho::CEconRequest::mNode>(node);
  }
} // namespace

namespace moho
{
  extern float ai_InitialEnergyCurrency;
  extern float ai_InitialMassCurrency;
  extern float ai_InitialEnergyCurrencyMax;
  extern float ai_InitialMassCurrencyMax;

  /**
   * Constructs/preregisters RTTI metadata for `SEconValue`.
   */
  scfa::RType* preregister_SEconValueTypeInfo()
  {
    static SEconValueTypeInfo typeInfo;
    scfa::PreRegisterRType(typeid(SEconValue), &typeInfo);
    SEconValue::sType = &typeInfo;
    return &typeInfo;
  }

  /**
   * Constructs/preregisters RTTI metadata for `SEconTotals`.
   */
  scfa::RType* preregister_SEconTotalsTypeInfo()
  {
    static SEconTotalsTypeInfo typeInfo;
    scfa::PreRegisterRType(typeid(SEconTotals), &typeInfo);
    return &typeInfo;
  }

  scfa::RType* CEconomy::sType = nullptr;

  /**
   * Initializes one army economy state, creates its max-storage lane, and
   * seeds stored energy/mass from the initial economy convars.
   */
  CEconomy::CEconomy()
    : mSim(nullptr)
    , mIndex(-1)
    , mResources{}
    , mPendingResources{}
    , mTotals{}
    , mResourceSharing(1u)
  {}

  void CEconomy::MemberConstruct(
    scfa::ReadArchive&,
    const int,
    const scfa::RRef&,
    scfa::SerConstructResult& result
  )
  {
    result.SetUnowned(scfa::MakeRRef(new CEconomy()), 0u);
  }

  CEconomy::CEconomy(
    Sim* const sim,
    const std::int32_t armyIndex
  )
  {
    mSim = sim;
    mIndex = armyIndex;
    mResources = {};
    mPendingResources = {};
    mTotals = {};
    mResourceSharing = 1u;

    const SEconValue zeroStorage{};
    mExtraStorage.reset(new CEconStorage(zeroStorage, this));

    const SEconValue initialMaxStorage{ai_InitialEnergyCurrencyMax, ai_InitialMassCurrencyMax};
    mExtraStorage->ChangeAmt(initialMaxStorage);

    mTotals.mStored.ENERGY = ai_InitialEnergyCurrency;
    mTotals.mStored.MASS = ai_InitialMassCurrency;
  }

  namespace
  {
    /**
     * The two resource lanes.
     */
    constexpr std::size_t kEnergyLane = 0u;
    constexpr std::size_t kMassLane = 1u;
    constexpr std::size_t kLaneCount = 2u;

    /**
     * The sim runs ten ticks a second; `Economy_Trend_*` turns the per-tick
     * figure into a per-second one with it.
     */
    constexpr float kTicksPerSecond = 10.0f;

    /**
     * `mRequested - mGranted`, clamped at zero per lane, as.
     */
    [[nodiscard]] SEconValue OutstandingRequest(
      const CEconRequest& request
    ) noexcept
    {
      const float energy = request.mRequested.energy - request.mGranted.energy;
      const float mass = request.mRequested.mass - request.mGranted.mass;
      return SEconValue{energy > 0.0f ? energy : 0.0f, mass > 0.0f ? mass : 0.0f};
    }

    [[nodiscard]] float Lane(
      const SEconValue& value,
      const std::size_t lane
    ) noexcept
    {
      return lane == kEnergyLane ? value.energy : value.mass;
    }

    [[nodiscard]] float& Lane(
      SEconValue& value,
      const std::size_t lane
    ) noexcept
    {
      return lane == kEnergyLane ? value.energy : value.mass;
    }

    [[nodiscard]] float Lane(
      const SEconPair& value,
      const std::size_t lane
    ) noexcept
    {
      return lane == kEnergyLane ? value.ENERGY : value.MASS;
    }

    [[nodiscard]] float& Lane(
      SEconPair& value,
      const std::size_t lane
    ) noexcept
    {
      return lane == kEnergyLane ? value.ENERGY : value.MASS;
    }

    /**
     * One lane of `mMaxStorage` as a float. The cap is an unsigned 64-bit pair -- the same sequence
     * `SEconTotals::MaxStorageOf` compiles to -- not a sign-bit mask.
     */
    [[nodiscard]] float MaxStorage(
      const SEconTotals& totals,
      const std::size_t lane
    ) noexcept
    {
      return static_cast<float>(lane == kEnergyLane ? totals.mMaxStorage.ENERGY : totals.mMaxStorage.MASS);
    }

    /**
     * `sim.mArmiesList[index]`, or null when out of range.
     */
    [[nodiscard]] CArmyImpl* ArmyAtEconomyIndex(
      const Sim& sim,
      const std::int32_t index
    ) noexcept
    {
      if (index < 0 || static_cast<std::size_t>(index) >= sim.mArmiesList.size()) {
        return nullptr;
      }
      return sim.mArmiesList[static_cast<std::size_t>(index)];
    }

    /**
     * `SimArmy::GetEconomy()` (vtable slot 9) hands out the `CEconomy` that
     * `CArmyImpl`'s constructor allocates.
     */
    [[nodiscard]] CEconomy* EconomyOf(
      CArmyImpl& army
    )
    {
      return army.GetEconomy();
    }

    /**
     * True while either lane of `economy` stores less than its cap: the test
     * an ally has to pass to be offered overflow.
     */
    [[nodiscard]] bool HasStorageRoom(
      const CEconomy& economy
    ) noexcept
    {
      for (std::size_t lane = 0u; lane < kLaneCount; ++lane) {
        if (Lane(economy.mTotals.mStored, lane) < MaxStorage(economy.mTotals, lane)) {
          return true;
        }
      }
      return false;
    }

    /**
     * Stores `value` into one float army stat. Each "set" publish inlines this: resolve the item through
     * `func_GetArmyStat2`, mark it float, then swap the new bits into the primary slot with a compare-exchange loop.
     */
    void SetFloatStat(
      CArmyStats& stats,
      const char* const statPath,
      const float value
    )
    {
      CArmyStatItem* const item = ResolveArmyStatItemCachedCreate(&stats, statPath);
      item->SynchronizeAsFloat();
      const std::int32_t bits = std::bit_cast<std::int32_t>(value);
      (void)item->SetInt(&bits);
    }

    /**
     * Adds `value` into one float army stat. The "accumulate" publishes inline the same resolve and mark, then the
     * compare-exchange add that `StatItem::AddFloat` is.
     */
    void AddFloatStat(
      CArmyStats& stats,
      const char* const statPath,
      float value
    )
    {
      CArmyStatItem* const item = ResolveArmyStatItemCachedCreate(&stats, statPath);
      item->SynchronizeAsFloat();
      (void)item->AddFloat(&value);
    }

    void SetFloatStatDirect(
      CArmyStatItem* const item,
      const float value
    )
    {
      if (item == nullptr) {
        return;
      }
      item->SynchronizeAsFloat();
      const std::int32_t bits = std::bit_cast<std::int32_t>(value);
      (void)item->SetInt(&bits);
    }

    void AddFloatStatDirect(
      CArmyStatItem* const item,
      float value
    )
    {
      if (item == nullptr) {
        return;
      }
      item->SynchronizeAsFloat();
      (void)item->AddFloat(&value);
    }

    struct SEconStatCache
    {
      const CArmyStats* stats{nullptr};
      CArmyStatItem* totalProducedMass{nullptr};
      CArmyStatItem* totalProducedEnergy{nullptr};
      CArmyStatItem* totalConsumedMass{nullptr};
      CArmyStatItem* totalConsumedEnergy{nullptr};
      CArmyStatItem* incomeMass{nullptr};
      CArmyStatItem* incomeEnergy{nullptr};
      CArmyStatItem* outputMass{nullptr};
      CArmyStatItem* outputEnergy{nullptr};
      CArmyStatItem* storedMass{nullptr};
      CArmyStatItem* storedEnergy{nullptr};
      CArmyStatItem* maxStorageMass{nullptr};
      CArmyStatItem* maxStorageEnergy{nullptr};
      CArmyStatItem* reclaimedMass{nullptr};
      CArmyStatItem* reclaimedEnergy{nullptr};
      CArmyStatItem* sharedMass{nullptr};
      CArmyStatItem* sharedEnergy{nullptr};
      CArmyStatItem* trendMass{nullptr};
      CArmyStatItem* trendEnergy{nullptr};
      CArmyStatItem* ratioMass{nullptr};
      CArmyStatItem* ratioEnergy{nullptr};
      CArmyStatItem* peakStorageMass{nullptr};
      CArmyStatItem* peakStorageEnergy{nullptr};
      CArmyStatItem* accumExcessEnergy{nullptr};
      CArmyStatItem* accumExcessMass{nullptr};

      void Initialize(
        CArmyStats& s
      )
      {
        stats = &s;
        totalProducedMass = ResolveArmyStatItemCachedCreate(&s, "Economy_TotalProduced_Mass");
        totalProducedEnergy = ResolveArmyStatItemCachedCreate(&s, "Economy_TotalProduced_Energy");
        totalConsumedMass = ResolveArmyStatItemCachedCreate(&s, "Economy_TotalConsumed_Mass");
        totalConsumedEnergy = ResolveArmyStatItemCachedCreate(&s, "Economy_TotalConsumed_Energy");
        incomeMass = ResolveArmyStatItemCachedCreate(&s, "Economy_Income_Mass");
        incomeEnergy = ResolveArmyStatItemCachedCreate(&s, "Economy_Income_Energy");
        outputMass = ResolveArmyStatItemCachedCreate(&s, "Economy_Output_Mass");
        outputEnergy = ResolveArmyStatItemCachedCreate(&s, "Economy_Output_Energy");
        storedMass = ResolveArmyStatItemCachedCreate(&s, "Economy_Stored_Mass");
        storedEnergy = ResolveArmyStatItemCachedCreate(&s, "Economy_Stored_Energy");
        maxStorageMass = ResolveArmyStatItemCachedCreate(&s, "Economy_MaxStorage_Mass");
        maxStorageEnergy = ResolveArmyStatItemCachedCreate(&s, "Economy_MaxStorage_Energy");
        reclaimedMass = ResolveArmyStatItemCachedCreate(&s, "Economy_Reclaimed_Mass");
        reclaimedEnergy = ResolveArmyStatItemCachedCreate(&s, "Economy_Reclaimed_Energy");
        sharedMass = ResolveArmyStatItemCachedCreate(&s, "Economy_Shared_Mass");
        sharedEnergy = ResolveArmyStatItemCachedCreate(&s, "Economy_Shared_Energy");
        trendMass = ResolveArmyStatItemCachedCreate(&s, "Economy_Trend_Mass");
        trendEnergy = ResolveArmyStatItemCachedCreate(&s, "Economy_Trend_Energy");
        ratioMass = ResolveArmyStatItemCachedCreate(&s, "Economy_Ratio_Mass");
        ratioEnergy = ResolveArmyStatItemCachedCreate(&s, "Economy_Ratio_Energy");
        peakStorageMass = ResolveArmyStatItemCachedCreate(&s, "Economy_PeakStorage_Mass");
        peakStorageEnergy = ResolveArmyStatItemCachedCreate(&s, "Economy_PeakStorage_Energy");
        accumExcessEnergy = ResolveArmyStatItemCachedCreate(&s, "Economy_AccumExcess_Energy");
        accumExcessMass = ResolveArmyStatItemCachedCreate(&s, "Economy_AccumExcess_Mass");
      }
    };

    static SEconStatCache sEconStatCaches[16]{};
  } // namespace

  void ForgetCachedEconomyStats(
    const CArmyStats& stats
  ) noexcept
  {
    for (SEconStatCache& cache : sEconStatCaches) {
      if (cache.stats == &stats) {
        cache = SEconStatCache{};
      }
    }
  }

  /**
   * The per-tick army economy solver. `Unit::HandleResourceManagement` banks each producing unit's output into
   * `mResources`; this is what turns that into `mTotals`, which is what `cfunc_GetEconomyTotalsL` reports to the UI.
   */
  void ProcessArmyEconomy(
    CEconomy& economy
  )
  {
    // Pass one: pool outstanding demand, splitting requests that still want
    // both lanes from those down to one.
    SEconValue dualLaneDemand{0.0f, 0.0f};
    SEconValue singleLaneDemand{0.0f, 0.0f};

    TDatListItem<void, void>* const listHead = &economy.mConsumptionData;
    for (TDatListItem<void, void>* node = listHead->mNext; node != listHead; node = node->mNext) {
      const SEconValue outstanding = OutstandingRequest(*RequestFromNode(node));
      const int lanesWanted = (outstanding.energy != 0.0f ? 1 : 0) + (outstanding.mass != 0.0f ? 1 : 0);

      SEconValue& pool = lanesWanted > 1 ? dualLaneDemand : singleLaneDemand;
      pool.energy += outstanding.energy;
      pool.mass += outstanding.mass;
    }

    // Banked production, scaled by the army handicap when one is set.
    CArmyImpl* const army = ArmyAtEconomyIndex(*economy.mSim, economy.mIndex);
    SEconValue banked = economy.mResources;
    if (army->mVarDat.mHandicapValue != 0.0f) {
      const float handicapExtra = army->mVarDat.mHandicapExtra;
      if (handicapExtra != 0.0f) {
        const float multiplier = handicapExtra + 1.0f;
        banked.energy *= multiplier;
        banked.mass *= multiplier;
      }
    }

    SEconValue available{economy.mTotals.mStored.ENERGY + banked.energy, economy.mTotals.mStored.MASS + banked.mass};

    const SEconValue totalDemand{
      dualLaneDemand.energy + singleLaneDemand.energy, dualLaneDemand.mass + singleLaneDemand.mass
    };

    // The pooled ratio is bounded by whichever lane runs out first; remember
    // which one, because single-lane requests are then served from the other.
    float dualLaneRatio = 1.0f;
    std::size_t limitingLane = kEnergyLane;
    for (std::size_t lane = 0u; lane < kLaneCount; ++lane) {
      const float demand = Lane(totalDemand, lane);
      if (demand * dualLaneRatio > Lane(available, lane)) {
        dualLaneRatio = Lane(available, lane) / demand;
        limitingLane = lane;
      }
    }

    SEconValue remaining{
      available.energy - dualLaneDemand.energy * dualLaneRatio, available.mass - dualLaneDemand.mass * dualLaneRatio
    };
    remaining.energy = remaining.energy > 0.0f ? remaining.energy : 0.0f;
    remaining.mass = remaining.mass > 0.0f ? remaining.mass : 0.0f;

    float singleLaneRatio = 1.0f;
    for (std::size_t lane = 0u; lane < kLaneCount; ++lane) {
      if (lane == limitingLane) {
        continue;
      }
      const float demand = Lane(singleLaneDemand, lane);
      if (demand * singleLaneRatio > Lane(remaining, lane)) {
        singleLaneRatio = Lane(remaining, lane) / demand;
      }
    }

    // Pass two: grant each request its share and record it, so next tick asks
    // only for the remainder. The grants sum to this tick's consumption.
    SEconValue consumed{0.0f, 0.0f};
    for (TDatListItem<void, void>* node = listHead->mNext; node != listHead; node = node->mNext) {
      CEconRequest* const request = RequestFromNode(node);
      const SEconValue outstanding = OutstandingRequest(*request);

      // A request that wants nothing from the limiting lane was pooled as a
      // single-lane one, so it is served at the single-lane ratio.
      const float ratio = Lane(outstanding, limitingLane) == 0.0f ? singleLaneRatio : dualLaneRatio;
      const SEconValue granted{outstanding.energy * ratio, outstanding.mass * ratio};

      consumed.energy += granted.energy;
      consumed.mass += granted.mass;

      available.energy = available.energy - granted.energy > 0.0f ? available.energy - granted.energy : 0.0f;
      available.mass = available.mass - granted.mass > 0.0f ? available.mass - granted.mass : 0.0f;

      request->mGranted.energy += granted.energy;
      request->mGranted.mass += granted.mass;
    }

    economy.mTotals.mLastUseRequested.ENERGY = totalDemand.energy;
    economy.mTotals.mLastUseRequested.MASS = totalDemand.mass;

    // Reported usage is each pool at its own ratio, recomputed here -- not
    // `consumed`, which is per request and serves a single-lane request on the
    // limiting lane at the pooled ratio.
    economy.mTotals.mLastUseActual.ENERGY =
      dualLaneDemand.energy * dualLaneRatio + singleLaneDemand.energy * singleLaneRatio;
    economy.mTotals.mLastUseActual.MASS = dualLaneDemand.mass * dualLaneRatio + singleLaneDemand.mass * singleLaneRatio;

    economy.mTotals.mIncome.ENERGY = economy.mResources.energy;
    economy.mTotals.mIncome.MASS = economy.mResources.mass;

    // Both locals are built whether or not sharing is on, and live to the end
    // of the function.
    fa::vector<CArmyImpl*> allies;
    army->GetAlliedArmies(&allies);
    scfa::fastvector_n<CEconomy*, 2> recipients;

    // Overflow: whatever the grants left above max storage.
    SEconValue shared{0.0f, 0.0f};
    SEconValue excess{0.0f, 0.0f};
    for (std::size_t lane = 0u; lane < kLaneCount; ++lane) {
      const float held = Lane(available, lane);
      const float cap = MaxStorage(economy.mTotals, lane);
      Lane(excess, lane) = held > cap ? held - cap : 0.0f;
    }

    if (economy.mResourceSharing != 0u) {
      // Allies still short of their cap in either lane, in army-list order.
      for (CArmyImpl* const ally : allies) {
        if (HasStorageRoom(*EconomyOf(*ally))) {
          recipients.push_back(EconomyOf(*ally));
        }
      }

      if (excess.energy != 0.0f || excess.mass != 0.0f) {
        const int recipientCount = static_cast<int>(recipients.size());
        for (int i = 0; i < recipientCount; ++i) {
          // Each ally is offered an equal cut of what is still unplaced, so
          // whatever one ally has no room for rolls on to the rest.
          const float fraction = 1.0f / static_cast<float>(recipientCount - i);
          SEconValue share{excess.energy * fraction, excess.mass * fraction};

          CEconomy& recipient = *recipients[static_cast<std::size_t>(i)];
          for (std::size_t lane = 0u; lane < kLaneCount; ++lane) {
            const float room = MaxStorage(recipient.mTotals, lane) - Lane(recipient.mTotals.mStored, lane);
            float& cut = Lane(share, lane);
            cut = room < 0.0f ? 0.0f : (cut < room ? cut : room);
          }

          // Banked like production, so the ally's own tick stores it.
          recipient.mResources.energy += share.energy;
          recipient.mResources.mass += share.mass;
          recipient.mPendingResources.energy += share.energy;
          recipient.mPendingResources.mass += share.mass;

          for (std::size_t lane = 0u; lane < kLaneCount; ++lane) {
            const float left = Lane(excess, lane) - Lane(share, lane);
            Lane(excess, lane) = left > 0.0f ? left : 0.0f;
          }
          shared.energy += share.energy;
          shared.mass += share.mass;
        }
      }
    }

    // What this economy holds is stored, clamped to [0, max storage]; the
    // overflow was shared or is lost either way.
    for (std::size_t lane = 0u; lane < kLaneCount; ++lane) {
      const float cap = MaxStorage(economy.mTotals, lane);
      const float held = Lane(available, lane);
      const float capped = cap > held ? held : cap;
      Lane(economy.mTotals.mStored, lane) = capped < 0.0f ? 0.0f : capped;
    }

    CArmyStats& stats = *army->GetArmyStats();
    const SEconValue maxStorage{MaxStorage(economy.mTotals, kEnergyLane), MaxStorage(economy.mTotals, kMassLane)};

    if (sim_FastEconStats) {
      const std::size_t armyIdx = static_cast<std::size_t>(std::max(0, std::min(15, economy.mIndex)));
      SEconStatCache& cache = sEconStatCaches[armyIdx];
      if (cache.stats != &stats) {
        cache.Initialize(stats);
      }

      AddFloatStatDirect(cache.totalProducedMass, economy.mResources.mass);
      AddFloatStatDirect(cache.totalProducedEnergy, economy.mResources.energy);
      AddFloatStatDirect(cache.totalConsumedMass, consumed.mass);
      AddFloatStatDirect(cache.totalConsumedEnergy, consumed.energy);
      SetFloatStatDirect(cache.incomeMass, economy.mResources.mass);
      SetFloatStatDirect(cache.incomeEnergy, economy.mResources.energy);
      SetFloatStatDirect(cache.outputMass, consumed.mass);
      SetFloatStatDirect(cache.outputEnergy, consumed.energy);
      SetFloatStatDirect(cache.storedMass, economy.mTotals.mStored.MASS);
      SetFloatStatDirect(cache.storedEnergy, economy.mTotals.mStored.ENERGY);
      SetFloatStatDirect(cache.maxStorageMass, maxStorage.mass);
      SetFloatStatDirect(cache.maxStorageEnergy, maxStorage.energy);
      SetFloatStatDirect(cache.reclaimedMass, economy.mTotals.mReclaimed.MASS);
      SetFloatStatDirect(cache.reclaimedEnergy, economy.mTotals.mReclaimed.ENERGY);
      AddFloatStatDirect(cache.sharedMass, shared.mass);
      AddFloatStatDirect(cache.sharedEnergy, shared.energy);
      SetFloatStatDirect(
        cache.trendMass, (economy.mPendingResources.mass - economy.mTotals.mLastUseRequested.MASS) * kTicksPerSecond
      );
      SetFloatStatDirect(
        cache.trendEnergy,
        (economy.mPendingResources.energy - economy.mTotals.mLastUseRequested.ENERGY) * kTicksPerSecond
      );
      SetFloatStatDirect(
        cache.ratioMass, maxStorage.mass > 0.0f ? economy.mTotals.mStored.MASS / maxStorage.mass : 0.0f
      );
      SetFloatStatDirect(
        cache.ratioEnergy, maxStorage.energy > 0.0f ? economy.mTotals.mStored.ENERGY / maxStorage.energy : 0.0f
      );
      stats.SetUnitStatGreaterFloat(cache.peakStorageMass, maxStorage.mass);
      stats.SetUnitStatGreaterFloat(cache.peakStorageEnergy, maxStorage.energy);
      AddFloatStatDirect(cache.accumExcessEnergy, excess.energy);
      AddFloatStatDirect(cache.accumExcessMass, excess.mass);
    } else {
      AddFloatStat(stats, "Economy_TotalProduced_Mass", economy.mResources.mass);
      AddFloatStat(stats, "Economy_TotalProduced_Energy", economy.mResources.energy);
      AddFloatStat(stats, "Economy_TotalConsumed_Mass", consumed.mass);
      AddFloatStat(stats, "Economy_TotalConsumed_Energy", consumed.energy);
      SetFloatStat(stats, "Economy_Income_Mass", economy.mResources.mass);
      SetFloatStat(stats, "Economy_Income_Energy", economy.mResources.energy);
      SetFloatStat(stats, "Economy_Output_Mass", consumed.mass);
      SetFloatStat(stats, "Economy_Output_Energy", consumed.energy);
      SetFloatStat(stats, "Economy_Stored_Mass", economy.mTotals.mStored.MASS);
      SetFloatStat(stats, "Economy_Stored_Energy", economy.mTotals.mStored.ENERGY);
      SetFloatStat(stats, "Economy_MaxStorage_Mass", maxStorage.mass);
      SetFloatStat(stats, "Economy_MaxStorage_Energy", maxStorage.energy);
      SetFloatStat(stats, "Economy_Reclaimed_Mass", economy.mTotals.mReclaimed.MASS);
      SetFloatStat(stats, "Economy_Reclaimed_Energy", economy.mTotals.mReclaimed.ENERGY);
      AddFloatStat(stats, "Economy_Shared_Mass", shared.mass);
      AddFloatStat(stats, "Economy_Shared_Energy", shared.energy);
      SetFloatStat(
        stats,
        "Economy_Trend_Mass",
        (economy.mPendingResources.mass - economy.mTotals.mLastUseRequested.MASS) * kTicksPerSecond
      );
      SetFloatStat(
        stats,
        "Economy_Trend_Energy",
        (economy.mPendingResources.energy - economy.mTotals.mLastUseRequested.ENERGY) * kTicksPerSecond
      );
      SetFloatStat(
        stats, "Economy_Ratio_Mass", maxStorage.mass > 0.0f ? economy.mTotals.mStored.MASS / maxStorage.mass : 0.0f
      );
      SetFloatStat(
        stats,
        "Economy_Ratio_Energy",
        maxStorage.energy > 0.0f ? economy.mTotals.mStored.ENERGY / maxStorage.energy : 0.0f
      );
      stats.SetUnitStatGreaterFloat("Economy_PeakStorage_Mass", &maxStorage.mass);
      stats.SetUnitStatGreaterFloat("Economy_PeakStorage_Energy", &maxStorage.energy);
      AddFloatStat(stats, "Economy_AccumExcess_Energy", excess.energy);
      AddFloatStat(stats, "Economy_AccumExcess_Mass", excess.mass);
    }

    // The per-tick banks are consumed, so they start the next tick empty;
    // without this, income would accumulate without bound.
    economy.mResources = SEconValue{0.0f, 0.0f};
    economy.mPendingResources = SEconValue{0.0f, 0.0f};
  }

  /**
   * Writes economy-request intrusive-list pointers in reverse link order and
   * appends one null pointer terminator.
   */
  void CEconomy::SerializeRequests(
    scfa::WriteArchive* const archive
  ) const
  {
    if (archive == nullptr) {
      return;
    }

    const scfa::RRef nullOwner{};

    for (TDatListItem<void, void>* node = mConsumptionData.mPrev; node != &mConsumptionData; node = node->mPrev) {
      archive->WritePointer<moho::CEconRequest>(RequestFromNode(node), scfa::TrackedPointerState::Unowned, nullOwner);
    }

    archive->WritePointer<moho::CEconRequest>(nullptr, scfa::TrackedPointerState::Unowned, nullOwner);
  }

  /**
   * Reads CEconRequest intrusive nodes from archive and links each request into
   * `mConsumptionData` until one null terminator is encountered.
   */
  void CEconomy::DeserializeRequests(
    scfa::ReadArchive* const archive
  )
  {
    if (archive == nullptr) {
      return;
    }

    scfa::RRef ownerRef{};
    CEconRequest* request = nullptr;
    (void)archive->ReadPointer(&request, &ownerRef);
    while (request != nullptr) {
      request->mNode.ListLinkAfter(&mConsumptionData);
      ownerRef = scfa::RRef{};
      (void)archive->ReadPointer(&request, &ownerRef);
    }
  }

  /**
   * Deserializes Sim owner, index/value lanes, totals, owned extra-storage
   * pointer, sharing flag, and request list lanes from archive input.
   */
  void CEconomy::MemberDeserialize(
    scfa::ReadArchive* const archive
  )
  {
    if (archive == nullptr) {
      return;
    }

    const scfa::RRef nullOwner{};

    (void)archive->ReadPointer(&mSim, &nullOwner);
    archive->ReadInt(&mIndex);
    archive->Read(CachedSEconValueType(), &mResources, nullOwner);
    archive->Read(CachedSEconValueType(), &mPendingResources, nullOwner);
    archive->Read(CachedSEconTotalsType(), &mTotals, nullOwner);

    // Canonical owned-pointer read: enforces UNOWNED->OWNED transition and
    // raises SerializationError on type mismatch.
    CEconStorage* loadedExtraStorage = nullptr;
    (void)archive->ReadPointerOwned(&loadedExtraStorage, &nullOwner);

    mExtraStorage.reset(loadedExtraStorage);

    bool sharingEnabled = (mResourceSharing != 0u);
    archive->ReadBool(&sharingEnabled);
    mResourceSharing = static_cast<std::uint8_t>(sharingEnabled ? 1u : 0u);

    DeserializeRequests(archive);
  }

  /**
   * Serializes Sim owner, index/value lanes, totals, storage pointer ownership,
   * sharing flag, then emits the intrusive CEconRequest chain terminator.
   */
  void CEconomy::MemberSerialize(
    scfa::WriteArchive* const archive
  ) const
  {
    if (archive == nullptr) {
      return;
    }

    const scfa::RRef nullOwner{};

    scfa::WriteRawPointer(
      archive, MakeStaticRef(mSim, scfa::RTypeOf<moho::Sim>()), scfa::TrackedPointerState::Unowned, nullOwner
    );

    archive->WriteInt(mIndex);
    archive->Write(CachedSEconValueType(), &mResources, nullOwner);
    archive->Write(CachedSEconValueType(), &mPendingResources, nullOwner);
    archive->Write(CachedSEconTotalsType(), &mTotals, nullOwner);

    scfa::WriteRawPointer(archive, scfa::MakeRRef(mExtraStorage.get()), scfa::TrackedPointerState::Owned, nullOwner);

    archive->WriteBool(mResourceSharing != 0u);
    SerializeRequests(archive);
  }

  /**
   * Reads five `SEconPair` lanes through the reflected `SEconValue` type,
   * then reads `mMaxStorage` as two u64 lanes (`ENERGY`, `MASS`).
   */
  void SEconTotals::MemberDeserialize(
    scfa::ReadArchive* const archive
  )
  {
    const scfa::RRef nullOwner{};
    scfa::RType* const econValueType = CachedSEconValueType();
    archive->Read(econValueType, &mStored, nullOwner);
    archive->Read(econValueType, &mIncome, nullOwner);
    archive->Read(econValueType, &mReclaimed, nullOwner);
    archive->Read(econValueType, &mLastUseRequested, nullOwner);
    archive->Read(econValueType, &mLastUseActual, nullOwner);
    archive->ReadUInt64(&mMaxStorage.ENERGY);
    archive->ReadUInt64(&mMaxStorage.MASS);
  }

  /**
   * Writes the five SEconPair resource lanes (stored, income, reclaimed, requested, actual) using the cached SEconValue
   * RType, then emits the u64 max-storage energy/mass fields through the archive's WriteUInt64 virtual slot.
   */
  void SEconTotals::MemberSerialize(
    scfa::WriteArchive* const archive
  ) const
  {
    const scfa::RRef nullOwner{};

    scfa::RType* const econValueType = CachedSEconValueType();
    archive->Write(econValueType, &mStored, nullOwner);
    archive->Write(econValueType, &mIncome, nullOwner);
    archive->Write(econValueType, &mReclaimed, nullOwner);
    archive->Write(econValueType, &mLastUseRequested, nullOwner);
    archive->Write(econValueType, &mLastUseActual, nullOwner);

    archive->WriteUInt64(mMaxStorage.ENERGY);
    archive->WriteUInt64(mMaxStorage.MASS);
  }

  /**
   * Returns selected max-storage resource lane as a floating-point scalar.
   */
  double SEconTotals::MaxStorageOf(
    const EEconResource resource
  ) const noexcept
  {
    // Anything but mass reads energy, as the stored amounts do: a script can name the resource by any number.
    return static_cast<double>(resource == ECON_MASS ? mMaxStorage.MASS : mMaxStorage.ENERGY);
  }
} // namespace moho

// Phase-1 pre-registration: run these descriptor registrations ahead of
// every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
SCFA_PREREGISTER_INIT(
  preregister_SEconValueTypeInfo_e739f5,
  moho::preregister_SEconValueTypeInfo
)
SCFA_PREREGISTER_INIT(
  preregister_SEconTotalsTypeInfo_e739f5,
  moho::preregister_SEconTotalsTypeInfo
)

namespace moho
{
  struct CEconomyConstruct : scfa::SerConstructHelper<CEconomy>
  {};

  struct CEconomySerializer : scfa::SerSaveLoadHelper<CEconomy>
  {};
} // namespace moho

namespace
{
  moho::CEconomyConstruct gCEconomyConstruct;

  moho::CEconomySerializer gCEconomySerializer;
} // namespace

namespace moho
{
  struct SEconTotalsSerializer : scfa::SerSaveLoadHelper<SEconTotals>
  {};
} // namespace moho

namespace
{
  moho::SEconTotalsSerializer gSEconTotalsSerializer;
} // namespace

namespace moho
{
  /**
   * Inlined into `scfa::SerSaveLoadHelper<SEconValue>::Deserialize`.
   */
  void SEconValue::MemberDeserialize(
    scfa::ReadArchive* const archive
  )
  {
    if (archive == nullptr) {
      return;
    }
    archive->ReadFloat(&energy);
    archive->ReadFloat(&mass);
  }

  /**
   * Inlined into `scfa::SerSaveLoadHelper<SEconValue>::Serialize`.
   */
  void SEconValue::MemberSerialize(
    scfa::WriteArchive* const archive
  ) const
  {
    if (archive == nullptr) {
      return;
    }
    archive->WriteFloat(energy);
    archive->WriteFloat(mass);
  }
} // namespace moho

namespace moho
{
  struct SEconValueSerializer : scfa::SerSaveLoadHelper<SEconValue>
  {};
} // namespace moho

namespace
{
  moho::SEconValueSerializer gSEconValueSerializer;
} // namespace
