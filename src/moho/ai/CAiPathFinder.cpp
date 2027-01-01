// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/ai/CAiPathFinder.h"
#include "moho/ai/CAiPathFinderSearch.h"

#include "moho/path/FlowField.h"
#include "moho/path/PathAhead.h"
#include "moho/sim/SimSharedField.h"
#include "moho/path/PathTables.h"
#include "moho/path/SNamedFootprint.h"
#include "moho/sim/SimConVarAccess.h"

#include <utility>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <new>
#include <typeinfo>

#include "scfa/core/containers/ArchiveSerialization.h"
#include "legacy/containers/Vector.h"
#include "scfa/core/containers/ReadArchive.h"
#include "scfa/core/containers/String.h"
#include "scfa/core/containers/WriteArchive.h"
#include "moho/ai/CAiPathNavigator.h"
#include "moho/misc/Listener.h"
#include "moho/resource/blueprints/RUnitBlueprint.h"
#include "moho/sim/CArmyImpl.h"
#include "moho/sim/COGrid.h"
#include "moho/sim/Sim.h"
#include "moho/sim/SimStartupRegistrations.h"
#include "moho/sim/STIMap.h"
#include "moho/unit/core/Unit.h"
#include "scfa/core/reflection/StaticInitPhase.h"
#include "scfa/core/reflection/Reflection.h"

using namespace moho;

namespace moho
{
  class RBroadcasterRType_NavPath final : public scfa::RType
  {
  public:
    /**
     * Tears down one broadcaster-navpath type-info descriptor and releases
     * inherited `scfa::RType` reflection storage lanes.
     */
    ~RBroadcasterRType_NavPath() override;

    [[nodiscard]] const char* GetName() const override;

    /**
     * Records the broadcaster byte-size (8) and version, then installs the
     * listener-ring (de)serialize callbacks.
     */
    void Init() override;
  };

  class RListenerRType_NavPath final : public scfa::RType
  {
  public:
    /**
     * Tears down one listener-navpath type-info descriptor and releases
     * inherited `scfa::RType` reflection storage lanes.
     */
    ~RListenerRType_NavPath() override;

    [[nodiscard]] const char* GetName() const override;

    /**
     * Records the reflected listener byte-size (12 = `sizeof(moho::Listener)`). Unlike the broadcaster, a single
     * listener carries no custom ring (de)serialize callbacks, so `Init` only stamps `size_`.
     */
    void Init() override;
  };
} // namespace moho

namespace
{
  constexpr const char* kConVarPathMaxInstantWorkUnits = "path_MaxInstantWorkUnits";

  using PathCellVector = fa::vector<moho::HPathCell>;

  /**
   * Copies one packed `HPathCell` lane into destination storage.
   */
  [[nodiscard]] moho::HPathCell* CopyPackedPathCell(
    moho::HPathCell* const outCell,
    const moho::HPathCell* const sourceCell
  ) noexcept
  {
    if (!outCell || !sourceCell) {
      return outCell;
    }

    *outCell = *sourceCell;
    return outCell;
  }

  /**
   * Returns the owner-unit alt-footprint mode flag byte.
   */
  [[nodiscard]] std::uint8_t ReadUnitAltFootprintFlag(
    const moho::Unit* const unit
  ) noexcept
  {
    return unit ? SIM_SharedRead(unit->mVarDat.mUsingAltFootprint) : 0u; // SimSharedField.h
  }

  /**
   * Returns whether one path-finder currently has an active queued-path flag.
   */
  [[nodiscard]] std::uint8_t ReadPathFinderQueuedFlag(
    const moho::CAiPathFinder& pathFinder
  ) noexcept
  {
    return pathFinder.mIsQueuedOnPathQueue;
  }

  /**
   * Stores one raw search-mode lane into the path-finder search-type field.
   */
  [[nodiscard]] moho::CAiPathFinder* SetPathFinderSearchModeRaw(
    moho::CAiPathFinder* const pathFinder,
    const std::int32_t mode
  ) noexcept
  {
    if (!pathFinder) {
      return nullptr;
    }

    pathFinder->mSearchType = static_cast<moho::EAiPathSearchType>(mode);
    return pathFinder;
  }

  /**
   * Stores one goal-boundary probe mode flag byte onto a path-finder.
   */
  [[nodiscard]] moho::CAiPathFinder* SetPathFinderGoalBoundaryProbeFlag(
    moho::CAiPathFinder* const pathFinder,
    const std::uint8_t enabled
  ) noexcept
  {
    if (!pathFinder) {
      return nullptr;
    }

    moho::PATH_AheadFinderWrite(*pathFinder); // Added in our engine implementation (sim_ParallelPath)
    pathFinder->mUseGoalBoundaryProbe = enabled;
    return pathFinder;
  }

  scfa::RType* gBroadcasterNavPathType = nullptr;
  scfa::RType* gSimType = nullptr;
  scfa::RType* gPathQueueType = nullptr;
  scfa::RType* gRect2iListType = nullptr;

  [[nodiscard]] scfa::RType* CachedBroadcasterNavPathType()
  {
    if (!gBroadcasterNavPathType) {
      gBroadcasterNavPathType = scfa::REF_FindFirstTypeNamed(
        {"Broadcaster<Moho::NavPath const &>", "Moho::Broadcaster<Moho::NavPath const &>", "Broadcaster"}
      );
      if (!gBroadcasterNavPathType) {
        gBroadcasterNavPathType = scfa::LookupRType(typeid(Broadcaster<const SNavPath&>));
      }
    }
    return gBroadcasterNavPathType;
  }

  [[nodiscard]] scfa::RType* CachedSimType()
  {
    if (!Sim::sType) {
      Sim::sType = scfa::CachedLookup<Sim>(gSimType);
    }
    return Sim::sType;
  }

  [[nodiscard]] scfa::RType* CachedPathQueueType()
  {
    if (!gPathQueueType) {
      gPathQueueType = scfa::REF_FindFirstTypeNamed({"PathQueue", "Moho::PathQueue", "class Moho::PathQueue"});
    }
    return gPathQueueType;
  }

  [[nodiscard]] scfa::RType* CachedRect2iListType()
  {
    if (!gRect2iListType) {
      gRect2iListType = scfa::RTypeOf<fa::list<scfa::Rect2i>>();
    }
    return gRect2iListType;
  }

  template <typename TObject>
  [[nodiscard]] TObject* ReadPointerWithType(
    scfa::ReadArchive* const archive,
    const scfa::RRef& owner,
    scfa::RType* expectedType
  )
  {
    const scfa::TrackedPointerInfo tracked = scfa::ReadRawPointer(archive, owner);
    if (!tracked.object) {
      return nullptr;
    }

    if (!expectedType || !tracked.type) {
      return static_cast<TObject*>(tracked.object);
    }

    scfa::RRef source{};
    source.mObj = tracked.object;
    source.mType = tracked.type;
    const scfa::RRef upcast = scfa::REF_UpcastPtr(source, expectedType);
    return static_cast<TObject*>(upcast.mObj);
  }

  [[nodiscard]] void* ReadPointerUnchecked(
    scfa::ReadArchive* const archive,
    const scfa::RRef& owner,
    scfa::RType* expectedType
  )
  {
    const scfa::TrackedPointerInfo tracked = scfa::ReadRawPointer(archive, owner);
    if (!tracked.object) {
      return nullptr;
    }

    if (!expectedType || !tracked.type) {
      return tracked.object;
    }

    scfa::RRef source{};
    source.mObj = tracked.object;
    source.mType = tracked.type;
    return scfa::REF_UpcastPtr(source, expectedType).mObj;
  }

  template <typename TObject>
  [[nodiscard]] scfa::RRef MakeTypedRefOrRaw(
    TObject* object,
    scfa::RType* staticType
  )
  {
    scfa::RRef out{};
    out.mObj = nullptr;
    out.mType = staticType;
    if (!object || !staticType) {
      out.mObj = object;
      return out;
    }

    scfa::RType* dynamicType = staticType;
    try {
      dynamicType = scfa::LookupRType(typeid(*object));
    } catch (...) {
      dynamicType = staticType;
    }

    std::int32_t baseOffset = 0;
    const bool derived = dynamicType && staticType && dynamicType->IsDerivedFrom(staticType, &baseOffset);
    if (!derived) {
      out.mObj = object;
      out.mType = dynamicType ? dynamicType : staticType;
      return out;
    }

    out.mObj = scfa::CompleteObject(object, baseOffset);
    out.mType = dynamicType;
    return out;
  }

  template <typename TObject>
  void WritePointerWithType(
    scfa::WriteArchive* const archive,
    TObject* const object,
    scfa::RType* const staticType,
    const scfa::TrackedPointerState state,
    const scfa::RRef& owner
  )
  {
    if (!archive) {
      return;
    }

    if (object != nullptr && staticType == nullptr) {
      scfa::WriteRawPointer(archive, scfa::RRef{}, state, owner);
      return;
    }

    const scfa::RRef objectRef = MakeTypedRefOrRaw(object, staticType);
    scfa::WriteRawPointer(archive, objectRef, state, owner);
  }

  void WritePointerUnchecked(
    scfa::WriteArchive* const archive,
    void* const object,
    scfa::RType* const staticType,
    const scfa::TrackedPointerState state,
    const scfa::RRef& owner
  )
  {
    if (!archive) {
      return;
    }

    scfa::RRef objectRef{};
    if (object != nullptr && staticType != nullptr) {
      objectRef.mObj = object;
      objectRef.mType = staticType;
    }
    scfa::WriteRawPointer(archive, objectRef, state, owner);
  }

} // namespace

namespace
{
  /**
   * Serializes the broadcaster's `Listener<const SNavPath&>` ring as a null-terminated sequence of unowned tracked
   * pointers: walk from the front of the ring back to the head.
   */
  void WriteNavPathListeners(
    scfa::WriteArchive* const archive,
    void* const objectPtr,
    const int,
    scfa::RRef* const ownerRef
  )
  {
    auto* const listHead = static_cast<moho::Broadcaster<const moho::SNavPath&>*>(objectPtr);
    if (archive == nullptr || listHead == nullptr) {
      return;
    }

    const scfa::RRef owner = ownerRef ? *ownerRef : scfa::RRef{};
    for (moho::Listener<const moho::SNavPath&>* const listener : listHead->mListeners.owners()) {
      archive->WritePointer<moho::Listener<const moho::SNavPath&>>(listener, scfa::TrackedPointerState::Unowned, owner);
    }

    archive->WritePointer<moho::Listener<const moho::SNavPath&>>(nullptr, scfa::TrackedPointerState::Unowned, owner);
  }
} // namespace

/**
 * Builds the reflected lexical type label `Broadcaster<NavPath>` once from
 * runtime RTTI metadata and returns it.
 */
const char* moho::RBroadcasterRType_NavPath::GetName() const
{
  static const fa::string sName = scfa::STR_Printf("Broadcaster<%s>", scfa::RTypeOf<moho::SNavPath>()->GetName());
  return sName.c_str();
}

/**
 * Records the broadcaster byte-size (8 = `sizeof(moho::Broadcaster)`) and
 * version 1, then installs the listener-ring (de)serialize callbacks.
 */
void moho::RBroadcasterRType_NavPath::Init()
{
  size_ = sizeof(moho::Broadcaster<const moho::SNavPath&>);
  version_ = 1;
  serLoadFunc_ = &scfa::ReadAndLinkNavPathListeners;
  serSaveFunc_ = &WriteNavPathListeners;
}

/**
 * Tears down one broadcaster-navpath type-info descriptor and releases
 * inherited `scfa::RType` reflection storage lanes.
 */
moho::RBroadcasterRType_NavPath::~RBroadcasterRType_NavPath() = default;

/**
 * Constructs/preregisters RTTI metadata for `Broadcaster<NavPath const&>`.
 */
[[nodiscard]] scfa::RType* preregister_RBroadcasterRType_NavPath()
{
  static RBroadcasterRType_NavPath typeInfo;
  scfa::PreRegisterRType(typeid(Broadcaster<const SNavPath&>), &typeInfo);
  return &typeInfo;
}

/**
 * Builds the reflected lexical type label `Listener<NavPath>` once from runtime RTTI metadata (the wrapped value type's
 * own `GetName()`) and returns it.
 */
const char* moho::RListenerRType_NavPath::GetName() const
{
  static const fa::string sName = scfa::STR_Printf("Listener<%s>", scfa::RTypeOf<moho::SNavPath>()->GetName());
  return sName.c_str();
}

/**
 * Stamps the reflected listener byte-size (12). No custom ring (de)serialize
 * callbacks are installed — a single listener is not a serialized ring.
 */
void moho::RListenerRType_NavPath::Init()
{
  size_ = sizeof(moho::Listener<const moho::SNavPath&>);
}

/**
 * Tears down one listener-navpath type-info descriptor and releases
 * inherited `scfa::RType` reflection storage lanes.
 */
moho::RListenerRType_NavPath::~RListenerRType_NavPath() = default;

/**
 * Constructs/preregisters RTTI metadata for
 * `moho::Listener<const moho::SNavPath&>`.
 */
[[nodiscard]] scfa::RType* preregister_RListenerRType_NavPath()
{
  using NavPathListener = Listener<const SNavPath&>;

  static RListenerRType_NavPath typeInfo;
  scfa::PreRegisterRType(typeid(NavPathListener), &typeInfo);
  return &typeInfo;
}

scfa::RType* CAiPathFinder::sType = nullptr;

CAiPathFinder::CAiPathFinder()
  : IPathTraveler()
  , mGoalBoundaryFits(0)
  , mIsQueuedOnPathQueue(0)
  , mUseGoalBoundaryProbe(0)
  , mUnit(nullptr)
  , mFootprint(nullptr)
  , mAltFootprint(nullptr)
  , mPathLayerSelector(0)
  , mSim(nullptr)
  , mPathQueueProxy(nullptr)
  , mOGrid(nullptr)
  , mAnchorCell{}
  , mResultCell{}
  , mGoal{}
  , mSearchType(AIPATHSEARCH_None)
  , mHasOccupancyMask(0)
  , mHasPathResult(0)
  , mRecentSearchRects{}
  , mUseWholeMap(0)
  , mInsidePlayableRect(1)
  , mMaxFootprintSpan(1)
{}

CAiPathFinder::~CAiPathFinder()
{
  // Added in our engine implementation (sim_ParallelPath): a search running ahead reads its finder until it ends,
  // so the finder is not freed before then. Outside the armies phase this returns at once.
  PATH_AheadFinderWrite(*this, true);
  PATH_AheadFinderGone(*this);
  // The `IPathTraveler` node and the `Broadcaster` base unlink in their own
  // destructors. Only self-linking them here, as this body used to, left a
  // deleted path finder threaded on the path queue.
}

void CAiPathFinder::SetUnit(
  Unit* const unit
)
{
  PATH_AheadFinderWrite(*this, true); // Added in our engine implementation (sim_ParallelPath)
  mUnit = unit;
  mFootprint = nullptr;
  mAltFootprint = nullptr;
  mPathLayerSelector = 0;
  mSim = nullptr;
  mPathQueueProxy = nullptr;
  mOGrid = nullptr;
  mUseWholeMap = 0;
  mMaxFootprintSpan = 1;

  if (!unit) {
    mInsidePlayableRect = 0;
    return;
  }

  const RUnitBlueprint* const blueprint = unit->GetBlueprint();
  if (blueprint) {
    mFootprint = blueprint->Physics.ResolvedFootprint;
    mAltFootprint = blueprint->Physics.ResolvedAltFootprint;
    mPathLayerSelector = std::to_underlying(blueprint->Physics.MotionType);
  }

  if (const SFootprint* const footprint = GetFootprint()) {
    mMaxFootprintSpan = std::max<std::uint32_t>(footprint->mSizeX, footprint->mSizeZ);
  }

  mSim = unit->SimulationRef;
  mOGrid = mSim ? mSim->mOGrid : nullptr;

  if (unit->ArmyRef) {
    mPathQueueProxy = unit->ArmyRef->GetPathFinder();
    mUseWholeMap = unit->ArmyRef->UseWholeMap() ? 1u : 0u;
  }

  UpdatePlayableRectGate();
}

void CAiPathFinder::SetGoal(
  const SAiNavigatorGoal& goal
)
{
  PATH_AheadFinderWrite(*this); // Added in our engine implementation (sim_ParallelPath)
  mGoal = goal;

  // Walk the goal rectangle's border cells (bounds inclusive, a degenerate
  // one-cell-wide goal included) and record whether the unit's footprint fits
  // on any of them -- the same occupancy test CanTraverseCell applies, with the
  // structure-ignoring copy in probe mode. The previous body tested the
  // playable-rect bound (IsInBounds) instead and stored the answer inverted,
  // which changed when the search may stop on a reachable border cell (replay
  // 26935800 beat 533: one cell too far).
  SFootprint footprint = mUnit->GetFootprint();
  if (mUseGoalBoundaryProbe != 0u) {
    footprint.mFlags = static_cast<EFootprintFlags>(
      static_cast<std::uint8_t>(footprint.mFlags) | static_cast<std::uint8_t>(EFootprintFlags::FPFLAG_IgnoreStructures)
    );
  }

  const bool fits = AnyGoalEdgeCell(goal, [&](const std::int32_t x, const std::int32_t z) {
    const SOCellPos cell{
      static_cast<std::int16_t>(x),
      static_cast<std::int16_t>(z),
    };
    EOccupancyCaps caps = OCCUPY_MobileCheck(footprint, *mOGrid->sim->mMapData, cell);
    if (mUnit->mVarDat.mLayerMask == LAYER_Water) {
      caps = static_cast<EOccupancyCaps>(std::to_underlying(caps) & ~std::to_underlying(EOccupancyCaps::OC_SUB));
    }
    return std::to_underlying(OCCUPY_FootprintFits(*mOGrid, cell, footprint, caps)) != 0u;
  });
  mGoalBoundaryFits = fits ? 1u : 0u;
}

bool CAiPathFinder::RunDirectProbe()
{
  PATH_AheadFinderWrite(*this); // Added in our engine implementation (sim_ParallelPath)
  if (mGoalBoundaryFits == 0u) {
    return false;
  }

  mHasPathResult = 0;
  mResultCell = {};

  // The probe is allowed to spend a bounded amount of work right now; the
  // ceiling is a sim con-var so it can be tuned without a rebuild.
  int budget = 0;
  (void)ReadSimConVarValue<int>(mSim, kConVarPathMaxInstantWorkUnits, budget);

  if (mUnit && mUnit->ArmyRef) {
    mUseWholeMap = mUnit->ArmyRef->UseWholeMap() ? 1u : 0u;
  }
  UpdatePlayableRectGate();

  // Run the query synchronously against scratch search state rather than
  // queueing it, so the answer is available before this call returns.
  if (auto* const queue = static_cast<PathQueue*>(mPathQueueProxy); queue != nullptr) {
    queue->WorkImmediate(budget, *this);
  }

  return mHasPathResult != 0u;
}

void CAiPathFinder::QueueSearch()
{
  PATH_AheadFinderWrite(*this); // Added in our engine implementation (sim_ParallelPath)
  // Added in our engine implementation (sim_ParallelPath): once queued and set up, the search may run
  // ahead on a sim worker.
  struct SQueuedAhead
  {
    CAiPathFinder& mFinder;
    ~SQueuedAhead()
    {
      PATH_AheadQueued(mFinder);
    }
  } queuedAhead{*this};
  static_cast<PathQueue*>(mPathQueueProxy)->QueueTraveler(*this);
  mIsQueuedOnPathQueue = 1;
  SetUpSearch();
}

void CAiPathFinder::CopySearchInputs(
  const CAiPathFinder& other
)
{
  mGoalBoundaryFits = other.mGoalBoundaryFits;
  mUseGoalBoundaryProbe = other.mUseGoalBoundaryProbe;
  mUnit = other.mUnit;
  mFootprint = other.mFootprint;
  mSim = other.mSim;
  mOGrid = other.mOGrid;
  mAnchorCell = other.mAnchorCell;
  mGoal = other.mGoal;
  mSearchType = other.mSearchType;
  mHasOccupancyMask = other.mHasOccupancyMask;
  mRecentSearchRects = other.mRecentSearchRects;
  mUseWholeMap = other.mUseWholeMap;
  mInsidePlayableRect = other.mInsidePlayableRect;
  mMaxFootprintSpan = other.mMaxFootprintSpan;
  mAltFootprint = other.mAltFootprint;
  mPathLayerSelector = other.mPathLayerSelector;
  mPathQueueProxy = other.mPathQueueProxy;
}

void CAiPathFinder::SetUpSearch()
{
  mUseWholeMap = mUnit->ArmyRef->UseWholeMap() ? 1u : 0u;
  UpdatePlayableRectGate();
  mHasPathResult = 0;

  // The search runs its per-cell footprint-fit test only when the unit
  // currently fits at its own footprint-adjusted cell.
  const SFootprint& footprint = mUnit->GetFootprint();
  const moho::math::Vector3f& position = mUnit->GetPosition();
  SOCellPos anchorCell{};
  anchorCell.x =
    static_cast<std::int16_t>(static_cast<int>(std::lrintf(position.x - static_cast<float>(footprint.mSizeX) * 0.5f)));
  anchorCell.z =
    static_cast<std::int16_t>(static_cast<int>(std::lrintf(position.z - static_cast<float>(footprint.mSizeZ) * 0.5f)));
  const EOccupancyCaps anchorFitCaps = OCCUPY_FootprintFits(*mOGrid, anchorCell, footprint, EOccupancyCaps::OC_ANY);
  mHasOccupancyMask = (std::to_underlying(anchorFitCaps) != 0u) ? 1u : 0u;

  if (mSearchType == AIPATHSEARCH_None) {
    ClearRectHistory();
    return;
  }

  // Remember a 17x17-cell window around the unit (clipped to the height field) as
  // a recently searched rect; `ShouldSearchRect` lets the level-0 expansion walk
  // inside it, the cluster graph covers the rest.
  const CHeightField* const field = mSim->mMapData->mHeightField.get();
  const int cellX = static_cast<int>(anchorCell.x);
  const int cellZ = static_cast<int>(anchorCell.z);
  scfa::Rect2i searchWindow{};
  searchWindow.x0 = std::max(0, cellX - 8);
  searchWindow.x1 = std::min(field->width - 2, cellX + 8);
  searchWindow.z0 = std::max(0, cellZ - 8);
  searchWindow.z1 = std::min(field->height - 2, cellZ + 8);
  PushRectHistory(searchWindow);
}

const SFootprint* CAiPathFinder::GetFootprint() const
{
  if (mUnit && ReadUnitAltFootprintFlag(mUnit) != 0u && mAltFootprint) {
    return mAltFootprint;
  }
  return mFootprint;
}

/**
 * Occupation-based traversability test for one candidate cell. In goal-boundary probe mode it evaluates a
 * structure-ignoring copy of the unit footprint so the probe can cross static structures.
 */
bool CAiPathFinder::CanTraverseCell(
  const SOCellPos& cellPos
) const
{
  const SOCellPos cell{cellPos.x, cellPos.z};

  if (!mUseGoalBoundaryProbe) {
    if (mHasOccupancyMask) {
      const SFootprint& footprint = mUnit->GetFootprint();
      EOccupancyCaps caps = OCCUPY_MobileCheck(footprint, *mOGrid->sim->mMapData, cell);
      if (mUnit->mVarDat.mLayerMask == LAYER_Water) {
        caps = static_cast<EOccupancyCaps>(std::to_underlying(caps) & ~std::to_underlying(EOccupancyCaps::OC_SUB));
      }
      if (std::to_underlying(OCCUPY_FootprintFits(*mOGrid, cell, footprint, caps)) == 0u) {
        return false;
      }
    }

    // Idle searches never consult the unit-occupation grid; otherwise the cell
    // is traversable only when no mobile unit blocks it.
    if (mSearchType == AIPATHSEARCH_None) {
      return true;
    }
    const int mode = (mSearchType == AIPATHSEARCH_Leader) ? 2 : 1;
    return !COGrid::UnitIsBlocked(cell, *mOGrid, mUnit, mode);
  }

  // Goal-boundary-probe branch: evaluate a structure-ignoring copy of the
  // unit's footprint so the probe can cross static structures.
  SFootprint probeFootprint = mUnit->GetFootprint();
  probeFootprint.mFlags = static_cast<EFootprintFlags>(
    static_cast<std::uint8_t>(probeFootprint.mFlags) |
    static_cast<std::uint8_t>(EFootprintFlags::FPFLAG_IgnoreStructures)
  );

  EOccupancyCaps caps = OCCUPY_MobileCheck(probeFootprint, *mOGrid->sim->mMapData, cell);
  if (mUnit->mVarDat.mLayerMask == LAYER_Water) {
    caps = static_cast<EOccupancyCaps>(std::to_underlying(caps) & ~std::to_underlying(EOccupancyCaps::OC_SUB));
  }
  return std::to_underlying(OCCUPY_FootprintFits(*mOGrid, cell, probeFootprint, caps)) != 0u;
}

bool CAiPathFinder::IsInBounds(
  const SOCellPos& fromCell,
  const SOCellPos& toCell,
  float* const edgeCost
) const
{
  // This override admits an edge purely on where it lands: neither the source
  // cell nor the running cost is consulted (CAiPathFinderSearch.h).
  (void)fromCell;
  (void)edgeCost;
  return SearchInBounds(toCell);
}

float CAiPathFinder::GetHeuristicCost(
  const SOCellPos& cellPos
) const
{
  return SearchHeuristic(cellPos);
}

void CAiPathFinder::GetAnchorCell(
  HPathCell* const outCell
) const
{
  if (!outCell) {
    return;
  }
  (void)CopyPackedPathCell(outCell, &mAnchorCell);
}

bool CAiPathFinder::IsGoalCandidateCell(
  const SOCellPos& cellPos
) const
{
  return SearchIsGoalCell(cellPos);
}

void CAiPathFinder::OnPathAccepted(
  const SNavPath& path
)
{
  mHasPathResult = 1;
  mIsQueuedOnPathQueue = 0;
  mResultCell = LastPathCell(path);
  BroadcastEvent(path);
}

bool CAiPathFinder::ShouldSearchRect(
  const scfa::Rect2i& rect
) const
{
  return SearchWantsRect(rect);
}

/**
 * Added in our engine implementation (flow-field pathing, FlowField.h).
 */
bool CAiPathFinder::GetFlowFieldKey(
  SFlowFieldKey& outKey
) const
{
  if (mGoalBoundaryFits == 0u || mUseGoalBoundaryProbe != 0u || mUnit == nullptr || mOGrid == nullptr) {
    return false;
  }
  const SFootprint* const footprint = GetFootprint();
  if (footprint == nullptr) {
    return false;
  }
  outKey.footprintIndex = static_cast<const SNamedFootprint*>(footprint)->mIndex;
  outKey.goalOuter = GoalOuterRect(mGoal);
  outKey.goalInner = GoalInnerRect(mGoal);
  // The square of side kFlowFieldBlockSize holding the goal's centre (floor division: cells are never negative here).
  const int centreX = (outKey.goalOuter.x0 + outKey.goalOuter.x1) / 2;
  const int centreZ = (outKey.goalOuter.z0 + outKey.goalOuter.z1) / 2;
  outKey.block.x0 = (centreX / kFlowFieldBlockSize) * kFlowFieldBlockSize;
  outKey.block.z0 = (centreZ / kFlowFieldBlockSize) * kFlowFieldBlockSize;
  outKey.block.x1 = outKey.block.x0 + kFlowFieldBlockSize;
  outKey.block.z1 = outKey.block.z0 + kFlowFieldBlockSize;
  outKey.footprint = mUnit->GetFootprint();
  outKey.waterLayer = (mUnit->mVarDat.mLayerMask == LAYER_Water) ? 1u : 0u;
  outKey.useWholeMap = mUseWholeMap;
  outKey.insidePlayableRect = mInsidePlayableRect;
  outKey.maxFootprintSpan = mMaxFootprintSpan;
  return true;
}

/**
 * Added in our engine implementation (flow-field pathing): the footprint-fit test of `CanTraverseCell` as it runs with
 * an occupancy mask, without the mobile-unit test: what a cell is for every unit of this footprint, now and later.
 */
bool CAiPathFinder::CanTraverseCellStatic(
  const SOCellPos& cellPos
) const
{
  const SFootprint& footprint = mUnit->GetFootprint();
  EOccupancyCaps caps = OCCUPY_MobileCheck(footprint, *mOGrid->sim->mMapData, cellPos);
  if (mUnit->mVarDat.mLayerMask == LAYER_Water) {
    caps = static_cast<EOccupancyCaps>(std::to_underlying(caps) & ~std::to_underlying(EOccupancyCaps::OC_SUB));
  }
  return std::to_underlying(OCCUPY_FootprintFits(*mOGrid, cellPos, footprint, caps)) != 0u;
}

/**
 * Added in our engine implementation (flow-field pathing): `ShouldSearchRect` from its goal arm on, so a field searches
 * finely only around the goal, whoever's search started it.
 */
bool CAiPathFinder::ShouldSearchGoalRect(
  const scfa::Rect2i& rect
) const
{
  if (!IsStrictRect(rect)) {
    return false;
  }
  const scfa::Rect2i goalOuter = GoalOuterRect(mGoal);
  if (!RectsOverlapStrict(rect, goalOuter) || !IsStrictRect(goalOuter)) {
    return false;
  }
  return !RectInsideRect(rect, GoalInnerRect(mGoal));
}

void CAiPathFinder::OnPathSearchCancelled()
{
  mHasPathResult = 0;
  mIsQueuedOnPathQueue = 0;
}

void CAiPathFinder::OnPathRejected(
  const SNavPath& path
)
{
  mHasPathResult = 0;
  mIsQueuedOnPathQueue = 0;
  mResultCell = LastPathCell(path);
  BroadcastEvent(path);
}

/**
 * The expansion cap `PathQueue` gives this traveler. A goal whose border the footprint cannot occupy anywhere is
 * unreachable.
 */
std::int32_t CAiPathFinder::GetPathcap() const
{
  // `mGoalBoundaryFits == 0` reads the sim con-var
  // (`path_UnreachableTimeoutSearchSteps`). This used to return the army's
  // `GetPathcapBoth()` instead.
  if (mGoalBoundaryFits == 0u) {
    return ReadSimConVar(mSim, gSimConVar_path_UnreachableTimeoutSearchSteps);
  }

  // Tail calls through the army's land, sea or both-layers virtual, keyed on
  // the motion type.
  if (mPathLayerSelector == 1) {
    return mUnit->ArmyRef->GetPathcapLand();
  }
  if (mPathLayerSelector == 3) {
    return mUnit->ArmyRef->GetPathcapSea();
  }
  return mUnit->ArmyRef->GetPathcapBoth();
}

void CAiPathFinder::GetResultCell(
  HPathCell* const outCell
) const
{
  if (!outCell) {
    return;
  }
  (void)CopyPackedPathCell(outCell, &mResultCell);
}

void CAiPathFinder::MemberDeserialize(
  scfa::ReadArchive* const archive,
  const int
)
{
  if (!archive) {
    return;
  }

  const scfa::RRef owner{};

  if (scfa::RType* const broadcasterType = CachedBroadcasterNavPathType()) {
    archive->Read(broadcasterType, static_cast<Broadcaster<const SNavPath&>*>(this), owner);
  }

  bool boolValue = false;
  archive->ReadBool(&boolValue);
  mGoalBoundaryFits = boolValue ? 1u : 0u;
  archive->ReadBool(&boolValue);
  mIsQueuedOnPathQueue = boolValue ? 1u : 0u;
  archive->ReadBool(&boolValue);
  mUseWholeMap = boolValue ? 1u : 0u;
  archive->ReadBool(&boolValue);
  (void)SetPathFinderGoalBoundaryProbeFlag(this, boolValue ? 1u : 0u);
  archive->ReadBool(&boolValue);
  mInsidePlayableRect = boolValue ? 1u : 0u;

  int footprintSpan = 0;
  archive->ReadInt(&footprintSpan);
  mMaxFootprintSpan = footprintSpan < 0 ? 0u : static_cast<std::uint32_t>(footprintSpan);

  mUnit = ReadPointerWithType<Unit>(archive, owner, scfa::RTypeOf<Unit>());
  mSim = ReadPointerWithType<Sim>(archive, owner, CachedSimType());
  mPathQueueProxy = ReadPointerUnchecked(archive, owner, CachedPathQueueType());
  mOGrid = ReadPointerWithType<COGrid>(archive, owner, scfa::RTypeOf<COGrid>());

  if (scfa::RType* const pathCellType = scfa::RTypeOf<HPathCell>()) {
    archive->Read(pathCellType, &mAnchorCell, owner);
    archive->Read(pathCellType, &mResultCell, owner);
  }

  if (scfa::RType* const goalType = scfa::RTypeOf<SAiNavigatorGoal>()) {
    archive->Read(goalType, &mGoal, owner);
  }

  if (scfa::RType* const searchType = scfa::RTypeOf<ESearchType>()) {
    ESearchType search = static_cast<ESearchType>(AIPATHSEARCH_None);
    archive->Read(searchType, &search, owner);
    (void)SetPathFinderSearchModeRaw(this, std::to_underlying(search));
  }

  archive->ReadBool(&boolValue);
  mHasOccupancyMask = boolValue ? 1u : 0u;
  archive->ReadBool(&boolValue);
  mHasPathResult = boolValue ? 1u : 0u;

  if (scfa::RType* const rectListType = CachedRect2iListType()) {
    archive->Read(rectListType, &mRecentSearchRects, owner);
  }

  if (scfa::RType* const motionType = scfa::RTypeOf<ERuleBPUnitMovementType>()) {
    ERuleBPUnitMovementType movementType = RULEUMT_None;
    archive->Read(motionType, &movementType, owner);
    mPathLayerSelector = std::to_underlying(movementType);
  }

  if (mUnit) {
    const RUnitBlueprint* const blueprint = mUnit->GetBlueprint();
    mFootprint = blueprint ? blueprint->Physics.ResolvedFootprint : nullptr;
    mAltFootprint = blueprint ? blueprint->Physics.ResolvedAltFootprint : nullptr;
  } else {
    mFootprint = nullptr;
    mAltFootprint = nullptr;
  }
}

void CAiPathFinder::MemberSerialize(
  scfa::WriteArchive* const archive,
  const int
)
{
  if (!archive) {
    return;
  }

  const scfa::RRef owner{};

  if (scfa::RType* const broadcasterType = CachedBroadcasterNavPathType()) {
    archive->Write(broadcasterType, static_cast<const Broadcaster<const SNavPath&>*>(this), owner);
  }

  archive->WriteBool(mGoalBoundaryFits != 0u);
  archive->WriteBool(ReadPathFinderQueuedFlag(*this) != 0u);
  archive->WriteBool(mUseWholeMap != 0u);
  archive->WriteBool(mUseGoalBoundaryProbe != 0u);
  archive->WriteBool(mInsidePlayableRect != 0u);
  archive->WriteInt(static_cast<int>(mMaxFootprintSpan));

  WritePointerWithType(archive, mUnit, scfa::RTypeOf<Unit>(), scfa::TrackedPointerState::Unowned, owner);
  WritePointerWithType(archive, mSim, CachedSimType(), scfa::TrackedPointerState::Unowned, owner);
  WritePointerUnchecked(archive, mPathQueueProxy, CachedPathQueueType(), scfa::TrackedPointerState::Unowned, owner);
  WritePointerWithType(archive, mOGrid, scfa::RTypeOf<COGrid>(), scfa::TrackedPointerState::Unowned, owner);

  if (scfa::RType* const pathCellType = scfa::RTypeOf<HPathCell>()) {
    archive->Write(pathCellType, &mAnchorCell, owner);
    archive->Write(pathCellType, &mResultCell, owner);
  }

  if (scfa::RType* const goalType = scfa::RTypeOf<SAiNavigatorGoal>()) {
    archive->Write(goalType, &mGoal, owner);
  }

  if (scfa::RType* const searchType = scfa::RTypeOf<ESearchType>()) {
    const ESearchType search = static_cast<ESearchType>(mSearchType);
    archive->Write(searchType, &search, owner);
  }

  archive->WriteBool(mHasOccupancyMask != 0u);
  archive->WriteBool(mHasPathResult != 0u);

  if (scfa::RType* const rectListType = CachedRect2iListType()) {
    archive->Write(rectListType, &mRecentSearchRects, owner);
  }

  if (scfa::RType* const motionType = scfa::RTypeOf<ERuleBPUnitMovementType>()) {
    const ERuleBPUnitMovementType movementType = static_cast<ERuleBPUnitMovementType>(mPathLayerSelector);
    archive->Write(motionType, &movementType, owner);
  }
}

/**
 * Covered by the list member operation in the owning path-finder methods.
 */
void CAiPathFinder::ClearRectHistory()
{
  PATH_AheadFinderWrite(*this, true); // Added in our engine implementation (sim_ParallelPath)
  mRecentSearchRects.clear();
}

void CAiPathFinder::PushRectHistory(
  const scfa::Rect2i& rect
)
{
  PATH_AheadFinderWrite(*this, true); // Added in our engine implementation (sim_ParallelPath)
  // The oldest entry is removed before pushing at the front,
  // empty or not (`RectHistoryIntersects` rejects empty entries when they are
  // read).
  if (mRecentSearchRects.size() > 2) {
    mRecentSearchRects.pop_back();
  }
  mRecentSearchRects.push_front(rect);
}

void CAiPathFinder::UpdatePlayableRectGate()
{
  PATH_AheadFinderWrite(*this); // Added in our engine implementation (sim_ParallelPath)
  if (!mUnit || !mSim || !mSim->mMapData || !GetFootprint()) {
    mInsidePlayableRect = 0;
    return;
  }

  const scfa::Rect2i& bounds = mSim->mMapData->mPlayableRect;
  const moho::math::Vector3f& pos = mUnit->GetPosition();
  const float span = static_cast<float>(mMaxFootprintSpan);
  mInsidePlayableRect =
    ((static_cast<float>(bounds.x0) <= (pos.x - span)) && (static_cast<float>(bounds.z0) <= (pos.z - span)) &&
     ((pos.x + span) <= static_cast<float>(bounds.x1)) && ((pos.z + span) <= static_cast<float>(bounds.z1)))
    ? 1u
    : 0u;
}

HPathCell CAiPathFinder::LastPathCell(
  const SNavPath& path
)
{
  if (!path.start || !path.finish || path.finish <= path.start) {
    return {};
  }

  const SOCellPos& cell = path.finish[-1];
  return {
    static_cast<std::uint16_t>(cell.x),
    static_cast<std::uint16_t>(cell.z),
  };
}

/**
 * Phase-1 pre-registration: run these descriptor registrations ahead of
 * every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
 */
SCFA_PREREGISTER_INIT(
  preregister_RBroadcasterRType_NavPath_d4632f,
  preregister_RBroadcasterRType_NavPath
)
SCFA_PREREGISTER_INIT(
  preregister_RListenerRType_NavPath_d4632f,
  preregister_RListenerRType_NavPath
)

namespace moho
{
  struct CAiPathFinderSerializer : scfa::SerSaveLoadHelper<CAiPathFinder>
  {};
} // namespace moho

namespace
{
  moho::CAiPathFinderSerializer gCAiPathFinderSerializer;
} // namespace
