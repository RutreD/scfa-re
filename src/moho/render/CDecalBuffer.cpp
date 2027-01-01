// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "legacy/math/X87Math.h"
#include "moho/render/CDecalBuffer.h"
#include "moho/core/WalkMemo.h"
#include "moho/sim/SimBlockLane.h"
#include "moho/sim/SyncWalkChunks.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <new>
#include <stdexcept>
#include <typeinfo>
#include <vector>
#include <utility>

#include "scfa/core/containers/ReadArchive.h"
#include "scfa/core/containers/Rect2.h"
#include "scfa/core/utils/Global.h"
#include "scfa/core/utils/Logging.h"
#include "moho/ai/CAiReconDBImpl.h"
#include "moho/render/CDecalHandle.h"
#include "moho/sim/CArmyImpl.h"
#include "moho/sim/Sim.h"
#include "moho/task/CTaskThread.h"
#include "moho/console/CConCommand.h"
#include "platform/NanSign.h"

using namespace moho;

scfa::RType* CDecalBuffer::sType = nullptr;

namespace
{
  [[nodiscard]]
  std::uint32_t AllocateDecalObjectId(
    IdPool& pool
  )
  {
    if (pool.mReleasedLows.mWords.Empty()) {
      const std::uint32_t nextId = static_cast<std::uint32_t>(pool.mNextLowId);
      ++pool.mNextLowId;
      return nextId;
    }

    const std::uint32_t recycled = pool.mReleasedLows.GetNext(std::numeric_limits<std::uint32_t>::max());
    (void)pool.mReleasedLows.Remove(recycled);
    return recycled;
  }

  [[nodiscard]]
  std::size_t ResolveArmyCount(
    CArmyImpl* const* const armiesBegin,
    CArmyImpl* const* const armiesEnd
  ) noexcept
  {
    if (!armiesBegin || !armiesEnd || armiesEnd < armiesBegin) {
      return 0u;
    }
    return static_cast<std::size_t>(armiesEnd - armiesBegin);
  }

  void SetArmyVisibilityFlag(
    CDecalHandle& handle,
    const std::size_t armyIndex
  ) noexcept
  {
    if (armyIndex < 32u) {
      handle.mArmyVisibilityFlags |= (1u << static_cast<std::uint32_t>(armyIndex));
    }
  }

  void PropagateVisibilityToObserverAllies(
    CDecalHandle& handle,
    CArmyImpl* const* const armiesBegin,
    const std::size_t armyCount,
    const std::size_t observerIndex
  )
  {
    for (std::size_t allyIndex = observerIndex; allyIndex < armyCount; ++allyIndex) {
      CArmyImpl* const allyArmy = armiesBegin[allyIndex];
      if (allyArmy && allyArmy->mVarDat.mAllies.Contains(static_cast<std::uint32_t>(observerIndex))) {
        SetArmyVisibilityFlag(handle, allyIndex);
      }
    }
  }

  /**
   * Added in our engine implementation (sim_SkipUnreadSync): which army sees a decal decides only what a packet says
   * of it, so a program that reads no packet doesn't ask. The check of the walk still does.
   */
  [[nodiscard]]
  bool TracksWhoSeesDecals()
  {
#if SCFA_ARCH_64BIT
    return SYNC_WritesRecords() || sim_EntitySubsetsCheck;
#else
    return true;
#endif
  }
} // namespace

scfa::RType* CDecalBuffer::StaticGetClass()
{
  if (!sType) {
    sType = scfa::LookupRType(typeid(CDecalBuffer));
  }
  return sType;
}

/**
 * Initializes decal runtime storage (id pool, handle list, start-tick buckets).
 */
CDecalBuffer::CDecalBuffer()
  : CDecalBuffer(nullptr)
{}

/**
 * Initializes decal runtime storage bound to a Sim owner.
 */
CDecalBuffer::CDecalBuffer(
  Sim* const sim
)
  : mSim(sim)
  , mPool()
  , mHandleListHead{}
  , mStartTickBuckets{}
  , mVisibleDecals()
  , mPendingHideObjectIds()
  , mPendingHideObjectIdsAux(0)
{
  mHandleListHead.ListResetLinks();

  // The map's constructor seats its own sentinel head and zeroes the size.
}

/**
 * Destroys live decal handles and releases container backing storage.
 */
CDecalBuffer::~CDecalBuffer()
{
  auto* const listHeadNode = static_cast<CDecalHandleListNode*>(&mHandleListHead);
  while (mHandleListHead.mNext != listHeadNode) {
    CDecalHandleListNode* const node = mHandleListHead.mNext;
    CDecalHandle* const handle = CDecalHandle::FromListNode(node);
    delete handle;
  }

  // Each bucket set and the outer map release their own nodes, including
  // freeing the sentinel head, which is the container's destructor here.
  mStartTickBuckets.clear();
}

/**
 * Swaps runtime storage pointers for both decal publish vectors:
 * visible decals and pending hide object-id lanes.
 */
void CDecalBuffer::SwapVectors(
  fa::vector<SDecalInfo>* const addDecals,
  fa::vector<std::uint32_t>* const removeDecals
)
{
  // Exchanging all three lanes pairwise is vector::swap.
  mVisibleDecals.swap(*addDecals);
  mPendingHideObjectIds.swap(*removeDecals);
}

/**
 * Creates one script-visible decal handle, links it into active tracking, inserts it into its start-tick bucket
 * (`FindOrCreateStartTickBucket` + `FindOrInsertBucketNode`).
 */
CDecalHandle* CDecalBuffer::CreateHandle(
  const SDecalInfo& info
)
{
  if (!mSim) {
    return nullptr;
  }

  const std::uint32_t objectId = AllocateDecalObjectId(mPool);

  CDecalHandle* const handle = new CDecalHandle(mSim->mLuaState, objectId, info, mSim->mCurTick);
  if (handle == nullptr) {
    return nullptr;
  }

  handle->mListNode.ListLinkBefore(&mHandleListHead);
#if SCFA_ARCH_64BIT
  NoteNewDecal(*handle); // sim_DecalSettledSkip: a new decal is visited
#endif

  if (handle->mInfo.mStartTick != 0u) {
    mStartTickBuckets[handle->mInfo.mStartTick].insert(handle);
  }

  if (!TracksWhoSeesDecals()) {
    return handle;
  }

  CArmyImpl** const armiesBegin = mSim->mArmiesList.begin();
  CArmyImpl** const armiesEnd = mSim->mArmiesList.end();
  const std::size_t armyCount = ResolveArmyCount(armiesBegin, armiesEnd);

  CArmyImpl* sourceArmy = nullptr;
  if (handle->mInfo.mArmy < armyCount) {
    sourceArmy = armiesBegin[handle->mInfo.mArmy];
  }

  // A splat (a tread mark, `CreateSplat`, `CreateSplatOnBone`) starts out seen by the source's allies, and by
  // everyone only while the source army plays without fog of war (its recon database's slot 0x44,
  // `ReconGetFogOfWar`). Anyone else sees it only if they detect it in its first ten ticks (`CleanupTick`), so
  // tracks made under the fog stay hidden.
  if (sourceArmy != nullptr && handle->mInfo.mIsSplat != 0u) {
    for (std::size_t i = 0; i < armyCount; ++i) {
      if (
        sourceArmy->mVarDat.mAllies.Contains(static_cast<std::uint32_t>(i)) ||
        !sourceArmy->GetReconDB()->ReconGetFogOfWar()
      ) {
        SetArmyVisibilityFlag(*handle, i);
      }
    }
    return handle;
  }

  for (std::size_t i = 0; i < armyCount; ++i) {
    if (i < 32u && ((handle->mArmyVisibilityFlags & (1u << static_cast<std::uint32_t>(i))) != 0u)) {
      continue;
    }

    CArmyImpl* const observerArmy = armiesBegin[i];
    if (!observerArmy || observerArmy->mConstDat.mIsCivilian != 0u) {
      continue;
    }

    if (sourceArmy && !IsDecalVisibleForArmy(sourceArmy, handle->mInfo, observerArmy)) {
      continue;
    }

    PropagateVisibilityToObserverAllies(*handle, armiesBegin, armyCount, i);
  }

  return handle;
}

/**
 * Reads the owned decal-handle stream written by `WriteDecalHandles`. Each archive read yields one owned
 * `CDecalHandle*`; a null pointer terminates the stream.
 */
void CDecalBuffer::ReadDecalHandles(
  scfa::ReadArchive* const ar
)
{
  for (;;) {
    scfa::RRef ownerRef{};
    CDecalHandle* handle = nullptr;
    (void)ar->ReadPointerOwned(&handle, &ownerRef);
    if (handle == nullptr) {
      return;
    }

    handle->mListNode.ListLinkBefore(&mHandleListHead);
#if SCFA_ARCH_64BIT
    mActiveValid = false; // sim_DecalSettledSkip: loaded decals are all visited again
#endif

    if (handle->mInfo.mStartTick != 0u) {
      mStartTickBuckets[handle->mInfo.mStartTick].insert(handle);
    }
  }
}

/**
 * Removes one handle from its start-tick bucket, queues object-id retirement, and deletes the handle.
 */
void CDecalBuffer::DestroyHandle(
  CDecalHandle* const handleOpaque
)
{
  if (!handleOpaque) {
    return;
  }

  if (handleOpaque->mInfo.mStartTick != 0u) {
    mStartTickBuckets[handleOpaque->mInfo.mStartTick].erase(handleOpaque);
  }

  if (handleOpaque->mVisibleInFocus != 0u) {
    mPendingHideObjectIds.push_back(handleOpaque->mInfo.mObj);
  }

  mPool.QueueReleasedLowId(handleOpaque->mInfo.mObj);

#if SCFA_ARCH_64BIT // sim_DecalSettledSkip: the place may be another's by now
  if (
    const std::size_t place = handleOpaque->mActivePlace;
    place < mActive.size() && mActive[place].mHandle == handleOpaque
  ) {
    LeaveWalk(place);
  }
#endif
  delete handleOpaque;
}

/**
 * Delegates one recycle-window tick to `IdPool::Update`.
 */
void CDecalBuffer::AdvanceIdPoolWindow()
{
  mPool.Update();
}

/**
 * Computes world-space XZ AABB bounds for a rotated decal quad.
 */
void CDecalBuffer::ProjectDecalToBoundsXZ(
  const SDecalInfo& info,
  moho::math::Vector2f& outMax,
  moho::math::Vector2f& outMin
)
{
  // The engine's own: the bounds decide which armies see the decal, the same on every system.
  const float c = fa::cosf(info.mRot.y);
  const float s = fa::sinf(info.mRot.y);

  const float xAxisX = info.mSize.x * c;
  const float xAxisZ = info.mSize.x * s;
  const float zAxisX = platform::Minus(info.mSize.z * s);
  const float zAxisZ = info.mSize.z * c;

  const float minXOffset = std::min({0.0f, xAxisX, zAxisX, xAxisX + zAxisX});
  const float minZOffset = std::min({0.0f, xAxisZ, zAxisZ, xAxisZ + zAxisZ});
  const float maxXOffset = std::max({0.0f, xAxisX, zAxisX, xAxisX + zAxisX});
  const float maxZOffset = std::max({0.0f, xAxisZ, zAxisZ, xAxisZ + zAxisZ});

  outMin.x = info.mPos.x + minXOffset;
  outMin.y = info.mPos.z + minZOffset;
  outMax.x = info.mPos.x + maxXOffset;
  outMax.y = info.mPos.z + maxZOffset;
}

moho::Rect2<int> CDecalBuffer::DetectionRect(
  const SDecalInfo& info
)
{
  moho::math::Vector2f maxBounds{};
  moho::math::Vector2f minBounds{};
  ProjectDecalToBoundsXZ(info, maxBounds, minBounds);
  return {
    static_cast<int>(std::floor(minBounds.x)),
    static_cast<int>(std::floor(minBounds.y)),
    static_cast<int>(std::ceil(maxBounds.x)),
    static_cast<int>(std::ceil(maxBounds.y)),
  };
}

/**
 * Tests whether an observer army may currently detect a decal owned by `sourceArmy`.
 */
bool CDecalBuffer::IsDecalVisibleForArmy(
  const CArmyImpl* const sourceArmy,
  const SDecalInfo& info,
  CArmyImpl* const observerArmy
) const
{
  if (!observerArmy) {
    return false;
  }

  if (
    sourceArmy && observerArmy->mVarDat.mAllies.Contains(static_cast<std::uint32_t>(sourceArmy->mConstDat.mArmyIndex))
  ) {
    return true;
  }

  const moho::Rect2<int> queryRect = DetectionRect(info);
  const CAiReconDBImpl* const reconDb = observerArmy->GetReconDB();
  if (!reconDb) {
    return false;
  }

  return reconDb->ReconCanDetect(queryRect, info.mPos.y, 8) != 0;
}

bool moho::sim_DecalSettledSkip = true;
TConVar<bool> gTConVar_sim_DecalSettledSkip(
  "sim_DecalSettledSkip",
  "64-bit: the per-tick decal walk skips decals to which a visit can add no visibility bit and whose focus state "
  "matches, until alliances, the army list or the focus army change (same sim).",
  &sim_DecalSettledSkip
);

bool moho::sim_DecalGates = true;
TConVar<bool> gTConVar_sim_DecalGates(
  "sim_DecalGates",
  "64-bit, with sim_DecalSettledSkip: the walk keeps each decal's army flags, last tick and place on the map in lists "
  "of its own and reads the decal only when a visit changes it (same sim; sim_EntitySubsetsCheck compares).",
  &sim_DecalGates
);

#if SCFA_ARCH_64BIT // sim_DecalSettledSkip
void CDecalBuffer::NoteNewDecal(
  CDecalHandle& handle
)
{
  if (!mActiveValid) {
    return; // the next walk takes every decal
  }
  handle.mActivePlace = static_cast<std::uint32_t>(mActive.size());
  mActiveGates.push_back({0u, 0u});
  mActive.push_back({&handle, {}, 0.0f, 0u, false});
}

void CDecalBuffer::LeaveWalk(
  const std::size_t place
) noexcept
{
  mActive[place].mHandle = nullptr;
  mActiveGates[place] = {std::numeric_limits<std::uint32_t>::max(), std::numeric_limits<std::uint32_t>::max()};
  ++mActiveGone;
}

void CDecalBuffer::CompactActive()
{
  std::size_t kept = 0u;
  for (std::size_t i = 0u; i < mActive.size(); ++i) {
    if (i + 8u < mActive.size() && mActive[i + 8u].mHandle != nullptr) {
      __builtin_prefetch(&mActive[i + 8u].mHandle->mActivePlace, 1);
    }
    if (mActive[i].mHandle == nullptr) {
      continue;
    }
    if (kept != i) {
      mActive[kept] = mActive[i];
      mActiveGates[kept] = mActiveGates[i];
      mActive[kept].mHandle->mActivePlace = static_cast<std::uint32_t>(kept);
    }
    ++kept;
  }
  mActive.resize(kept);
  mActiveGates.resize(kept);
  mActiveGone = 0u;
}
#endif

/**
 * Advances decal lifetime queues and performs per-tick decal cleanup.
 */
void CDecalBuffer::CleanupTick()
{
  if (!mSim) {
    AdvanceIdPoolWindow();
    return;
  }

  const std::uint32_t curTick = mSim->mCurTick;

  // While the first bucket's tick has come, its set moves out of the map, the
  // bucket's map node goes, and every handle in the set is destroyed.
  while (!mStartTickBuckets.empty()) {
    const auto first = mStartTickBuckets.begin();
    if (first->first > curTick) {
      break;
    }
    CDecalBucketSet expired;
    expired.swap(first->second);
    mStartTickBuckets.erase(first);
#if SCFA_ARCH_64BIT // order/threads-and-memory#memory-that-comes-back
    // The set is sorted by pointer, and each release can grow the id set's words, whose storage takes numbers
    // (`SimBlockLane`).
    std::vector<CDecalHandle*> ordered(expired.begin(), expired.end());
    std::sort(ordered.begin(), ordered.end(), [](const CDecalHandle* const lhs, const CDecalHandle* const rhs) {
      return lhs->mInfo.mObj > rhs->mInfo.mObj;
    });
#else
    const CDecalBucketSet& ordered = expired;
#endif
    for (CDecalHandle* const handle : ordered) {
      handle->mInfo.mStartTick = 0u;
      DestroyHandle(handle);
    }
  }

  const auto* const listHeadNode = static_cast<const CDecalHandleListNode*>(&mHandleListHead);

  CArmyImpl** const armiesBegin = mSim->mArmiesList.begin();
  CArmyImpl** const armiesEnd = mSim->mArmiesList.end();
  const std::size_t armyCount = armiesBegin ? static_cast<std::size_t>(armiesEnd - armiesBegin) : 0u;

  if (armyCount != 0u) {
    const std::uint32_t rotatingArmyIndex = curTick % static_cast<std::uint32_t>(armyCount);
    CArmyImpl* const rotatingArmy = armiesBegin[rotatingArmyIndex];

    if (rotatingArmy && rotatingArmy->mConstDat.mIsCivilian == 0u) {
      const std::int32_t focusArmy = mSim->mSyncFilter.focusArmy;
      const std::uint32_t rotatingArmyMask = rotatingArmyIndex < 32u ? (1u << rotatingArmyIndex) : 0u;

      static CWalkMemo sMemo; // Added in our engine implementation (sim_WalkMemo): the decals' order of the last walk
      sMemo.Begin();
      static constexpr std::size_t kLines[] = {64u, 128u, 192u};
      [[maybe_unused]] std::size_t newDecals = 0u;
      // One visit; returns whether `shouldBeVisible` is true and whether future visits may still set army flags.
      struct VisitResult
      {
        bool shouldBeVisible;
        bool canGainBits;
      };
      const auto visit = [&](CDecalHandle* const handle) -> VisitResult {
        newDecals += handle->mWalked ? 0u : 1u;
        handle->mWalked = true;
        const bool bypassRecon = handle->mInfo.mIsSplat == 0u;
        const bool graceWindow = handle->mInfo.mStartTick != 0u && (handle->mCreatedAtTick + 10u > curTick);
        const bool canGainBits = bypassRecon || graceWindow;
        if (rotatingArmyMask != 0u && (handle->mArmyVisibilityFlags & rotatingArmyMask) == 0u) {
          if (canGainBits) {
            CArmyImpl* sourceArmy = nullptr;
            if (handle->mInfo.mArmy < armyCount) {
              sourceArmy = armiesBegin[handle->mInfo.mArmy];
            }

            if (!sourceArmy || IsDecalVisibleForArmy(sourceArmy, handle->mInfo, rotatingArmy)) {
              for (std::size_t i = 0; i < armyCount; ++i) {
                CArmyImpl* const army = armiesBegin[i];
                if (!army) {
                  continue;
                }

                if (army->mVarDat.mAllies.Contains(rotatingArmyIndex)) {
                  const std::uint32_t armyIndex = static_cast<std::uint32_t>(army->mConstDat.mArmyIndex);
                  if (armyIndex < 32u) {
                    handle->mArmyVisibilityFlags |= (1u << armyIndex);
                  }
                }
              }
            }
          }
        }

        bool shouldBeVisible = focusArmy == -1;
        if (!shouldBeVisible && focusArmy >= 0 && focusArmy < 32) {
          shouldBeVisible = (handle->mArmyVisibilityFlags & (1u << focusArmy)) != 0u;
        }

        if (shouldBeVisible) {
          if (handle->mVisibleInFocus == 0u) {
            mVisibleDecals.push_back(handle->mInfo);
            handle->mVisibleInFocus = 1u;
          }
        } else if (handle->mVisibleInFocus != 0u) {
          mPendingHideObjectIds.push_back(handle->mInfo.mObj);
          handle->mVisibleInFocus = 0u;
        }
        return {shouldBeVisible, canGainBits};
      };

#if SCFA_ARCH_64BIT                 // sim_SkipUnreadSync
      if (!TracksWhoSeesDecals()) { // only the number of new decals is the simulation's
        const auto walkOver = [&newDecals](CDecalHandle& handle) {
          newDecals += handle.mWalked ? 0u : 1u;
          handle.mWalked = true;
        };
        if (!mActiveValid) {
          for (CDecalHandleListNode* node = mHandleListHead.mNext; node != listHeadNode; node = node->mNext) {
            walkOver(*CDecalHandle::FromListNode(node));
          }
        } else {
          for (const SActiveDecal& decal : mActive) { // every walk empties it: those made since the last one
            if (decal.mHandle != nullptr) {
              walkOver(*decal.mHandle);
            }
          }
        }
        mActive.clear();
        mActiveGates.clear();
        mActiveGone = 0u;
        mActiveValid = true;
        // If a check of the packets begins during the game, every decal is back in the walk. Splats whose first ticks
        // are over by then stay unseen, as only those ticks show them to an army.
        mSettledArmies = 0u;
      } else if (sim_DecalSettledSkip) {
        // Every bit a visit can set: rotating army r (non-civilian, index < 32) sets the bit of each army allied
        // with it. A decal holding all of them, or a splat past its first ticks, whose focus state matches, is left
        // as it is by every visit.
        std::uint32_t reachable = 0u;
        for (std::size_t r = 0; r < armyCount && r < 32u; ++r) {
          const CArmyImpl* const observer = armiesBegin[r];
          if (!observer || observer->mConstDat.mIsCivilian != 0u) {
            continue;
          }
          for (std::size_t i = 0; i < armyCount; ++i) {
            const CArmyImpl* const army = armiesBegin[i];
            if (army && army->mVarDat.mAllies.Contains(static_cast<std::uint32_t>(r))) {
              const std::uint32_t armyIndex = static_cast<std::uint32_t>(army->mConstDat.mArmyIndex);
              if (armyIndex < 32u) {
                reachable |= 1u << armyIndex;
              }
            }
          }
        }
        if (!mActiveValid || reachable != mSettledMask || focusArmy != mSettledFocus || armyCount != mSettledArmies) {
          // Every decal back in, in handle-list order.
          mActive.clear();
          mActiveGates.clear();
          mActiveGone = 0u;
          mActiveValid = true;
          for (CDecalHandleListNode* node = mHandleListHead.mNext; node != listHeadNode; node = node->mNext) {
            NoteNewDecal(*CDecalHandle::FromListNode(node));
          }
          mSettledMask = reachable;
          mSettledFocus = focusArmy;
          mSettledArmies = armyCount;
        }
        if (mActiveGone > 64u && mActiveGone * 4u > mActive.size()) {
          CompactActive();
        }
        // Whom the rotating army sees through the armies' alliance, not through its own intelligence.
        const auto seesAll = [&](const std::uint32_t sourceIndex) {
          const CArmyImpl* const source = sourceIndex < armyCount ? armiesBegin[sourceIndex] : nullptr;
          return source == nullptr ||
            rotatingArmy->mVarDat.mAllies.Contains(static_cast<std::uint32_t>(source->mConstDat.mArmyIndex));
        };
        const CAiReconDBImpl* const reconDb = rotatingArmy->GetReconDB();
        const bool gates = sim_DecalGates;
        const bool check = sim_EntitySubsetsCheck;
        const std::size_t count = mActive.size();
        for (std::size_t i = 0u; i < count; ++i) {
          SActiveGate& gate = mActiveGates[i];
          // It has the bit, may gain others in other armies' turns, and its focus state is as its last visit left it.
          const bool passed = (gate.mFlags & rotatingArmyMask) != 0u && gate.mUntil > curTick;
          if (passed && gates && !check) {
            continue;
          }
          SActiveDecal& decal = mActive[i];
          CDecalHandle* const handle = decal.mHandle;
          if (handle == nullptr) {
            continue;
          }
          // Nor does a visit change one that the army still doesn't detect. One whose first ticks are over leaves.
          const bool leaves = decal.mVisited && gate.mUntil <= curTick;
          const bool unseen = !passed && decal.mVisited && !leaves &&
            (rotatingArmyMask == 0u ||
             (!seesAll(decal.mArmy) &&
              (reconDb == nullptr || reconDb->ReconCanDetect(decal.mRect, decal.mHeight, 8) == 0)));
          if (gates && !check) {
            if (unseen) {
              continue;
            }
            if (leaves) {
              LeaveWalk(i);
              continue;
            }
          }
          const std::uint32_t flagsBefore = handle->mArmyVisibilityFlags;
          const std::uint8_t focusBefore = handle->mVisibleInFocus;
          const VisitResult result = visit(handle);
          if (
            check && (passed || unseen || leaves) &&
            (handle->mArmyVisibilityFlags != flagsBefore || handle->mVisibleInFocus != focusBefore)
          ) {
            static int sReported = 0;
            if (++sReported <= 20) {
              scfa::Warnf(
                "SUBSETS-CHECK: decal %u changed in a visit that would be left out (tick %u)",
                handle->mInfo.mObj,
                curTick
              );
            }
          }
          const bool flagsSettled = !result.canGainBits || (handle->mArmyVisibilityFlags & reachable) == reachable;
          if (flagsSettled && handle->mVisibleInFocus == (result.shouldBeVisible ? 1u : 0u)) {
            LeaveWalk(i); // settled
            continue;
          }
          if (!decal.mVisited) {
            decal.mVisited = true;
            decal.mRect = DetectionRect(handle->mInfo);
            decal.mHeight = handle->mInfo.mPos.y;
            decal.mArmy = handle->mInfo.mArmy;
            gate.mUntil = handle->mInfo.mIsSplat == 0u ? std::numeric_limits<std::uint32_t>::max()
              : handle->mInfo.mStartTick != 0u         ? handle->mCreatedAtTick + 10u
                                                       : 0u;
          }
          gate.mFlags = handle->mArmyVisibilityFlags;
        }
      } else
#endif
      {
#if SCFA_ARCH_64BIT           // sim_DecalSettledSkip
        mActiveValid = false; // decals settle untracked while the switch is off
#endif
        for (CDecalHandleListNode* node = mHandleListHead.mNext; node != listHeadNode; node = node->mNext) {
          CDecalHandle* const handle = CDecalHandle::FromListNode(node);
          if (sim_WalkMemo) {
            CWalkMemo::Load(sMemo.Visit(handle, 8u), kLines);
          }
          (void)visit(handle);
        }
      }
#if SCFA_ARCH_64BIT // order/threads-and-memory#memory-that-comes-back
      SimBlockLane::NoteNewDecals(newDecals);
#endif
    }
  }

  AdvanceIdPoolWindow();
}
