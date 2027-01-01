// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/terrain/splat/CWldSplat.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <new>
#include <set>
#include <string_view>
#include <vector>

#include "platform/NanSign.h"
#include "scfa/core/containers/FastVector.h"
#include "scfa/core/streams/BinaryReader.h"
#include "scfa/core/streams/BinaryWriter.h"
#include "scfa/core/utils/Logging.h"
#include "scfa/gal/RenderProfiler.h"
#include "legacy/algorithms/Sort.h"
#include "moho/console/CConCommand.h"
#include "moho/entity/UserEntity.h"
#include "moho/mesh/Mesh.h"
#include "moho/misc/StartupHelpers.h"
#include "moho/render/CDecalGroup.h"
#include "moho/render/CDecalTypes.h"
#include "moho/render/HitMarks.h"
#include "moho/render/camera/GeomCamera3.h"
#include "moho/render/d3d/CD3DTextureBatcher.h"
#include "moho/render/textures/CD3DBatchTexture.h"
#include "moho/sim/CWldMap.h"
#include "moho/sim/STIMap.h"
#include "moho/terrain/SplatBudget.h"

namespace moho
{
  bool ren_SplatAtlasFix = true;
  int ren_SplatCornersKept = 1;
  int ren_SplatStack = 0;
  namespace
  {
    TConVar<int> gTConVar_ren_SplatCornersKept(
      "ren_SplatCornersKept",
      "A ground splat (tread or scorch mark) keeps its four corners and their heights until it or the ground under the "
      "map changes (1, the default); 0 works them out again for every splat in view every frame, as before. Same "
      "picture "
      "either way. 2 is a check for developers: it keeps them, works them out as well and logs a splat whose kept "
      "corners are not the fresh ones.",
      &ren_SplatCornersKept
    );
    TConVar<int> gTConVar_ren_SplatStack(
      "ren_SplatStack",
      "Most ground splats (scorch and tread marks) drawn one over another at a spot: a new one whose middle already "
      "lies under that many of at least half its size is not drawn, and the longest-lasting of those lasts as long as "
      "it would have. Shots striking a unit that stands still lay a scorch under it each time, which piled up into a "
      "black patch. 0 (the default) draws every one; Options > Video > Fewer piled-up scorch marks sets 3.",
      &ren_SplatStack
    );

    /**
     * A SplatStackGrid cell's side: about what the inner half of a large tread mark takes.
     */
    constexpr float kStackCell = 4.0f;
    /**
     * A splat over more cells than this is held against each new one instead of being in all of them.
     */
    constexpr int kMostStackCells = 1024;

    [[nodiscard]] std::int16_t StackCell(
      const float place
    ) noexcept
    {
      // Past every map, and where a place that is no number goes.
      constexpr float kFar = 32000.0f;
      return static_cast<std::int16_t>(std::max(-kFar, std::min(kFar, std::floor(place / kStackCell))));
    }

    [[nodiscard]] std::uint32_t StackCellKey(
      const std::int16_t x,
      const std::int16_t z
    ) noexcept
    {
      return static_cast<std::uint32_t>(static_cast<std::uint16_t>(x)) << 16U | static_cast<std::uint16_t>(z);
    }
  } // namespace

  void SplatStackGrid::TakeOut(
    std::vector<Spot>& spots,
    const CWldSplat* const splat
  )
  {
    if (const auto at = std::ranges::find(spots, splat, &Spot::splat); at != spots.end()) {
      *at = spots.back();
      spots.pop_back();
    }
  }

  void SplatStackGrid::Add(
    CWldSplat& splat
  )
  {
    using In = CWldSplat::StackCells::In;
    CWldSplat::StackCells& cells = splat.mStackCells;
    if (cells.in != In::Nowhere) {
      return;
    }
    // A little more than the inner half, for the rounding of a place at its edge.
    const Spot spot{
      (splat.mBoundsMinX + splat.mBoundsMaxX) * 0.5f,
      (splat.mBoundsMinZ + splat.mBoundsMaxZ) * 0.5f,
      (splat.mBoundsMaxX - splat.mBoundsMinX) * 0.25f + 0.01f,
      (splat.mBoundsMaxZ - splat.mBoundsMinZ) * 0.25f + 0.01f,
      &splat
    };
    cells = {
      StackCell(spot.x - spot.halfX),
      StackCell(spot.z - spot.halfZ),
      StackCell(spot.x + spot.halfX),
      StackCell(spot.z + spot.halfZ),
      In::Cells
    };
    if ((cells.x1 - cells.x0 + 1) * (cells.z1 - cells.z0 + 1) > kMostStackCells) {
      cells.in = In::Wide;
      mWide.push_back(spot);
      return;
    }
    for (int x = cells.x0; x <= cells.x1; ++x) {
      for (int z = cells.z0; z <= cells.z1; ++z) {
        mCells[StackCellKey(static_cast<std::int16_t>(x), static_cast<std::int16_t>(z))].push_back(spot);
      }
    }
  }

  void SplatStackGrid::Remove(
    CWldSplat& splat
  )
  {
    using In = CWldSplat::StackCells::In;
    CWldSplat::StackCells& cells = splat.mStackCells;
    if (cells.in == In::Wide) {
      TakeOut(mWide, &splat);
    } else if (cells.in == In::Cells) {
      for (int x = cells.x0; x <= cells.x1; ++x) {
        for (int z = cells.z0; z <= cells.z1; ++z) {
          TakeOut(mCells[StackCellKey(static_cast<std::int16_t>(x), static_cast<std::int16_t>(z))], &splat);
        }
      }
    }
    cells.in = In::Nowhere;
  }

  void SplatStackGrid::Collect(
    const float x,
    const float z,
    std::vector<CWldSplat*>& under
  ) const
  {
    const auto look = [&](const std::vector<Spot>& spots) {
      for (const Spot& spot : spots) {
        if (platform::Abs(x - spot.x) <= spot.halfX && platform::Abs(z - spot.z) <= spot.halfZ) {
          under.push_back(spot.splat);
        }
      }
    };
    if (const auto cell = mCells.find(StackCellKey(StackCell(x), StackCell(z))); cell != mCells.end()) {
      look(cell->second);
    }
    look(mWide);
  }

  void SplatStackGrid::Clear(
    const fa::vector<CWldSplat*>& splats
  )
  {
    mCells.clear();
    mWide.clear();
    for (CWldSplat* const splat : splats) {
      splat->mStackCells.in = CWldSplat::StackCells::In::Nowhere;
    }
  }
} // namespace moho

namespace
{
  moho::TConVar<bool> gTConVar_ren_SplatAtlasFix(
    "ren_SplatAtlasFix",
    "Terrain splats (tread and scorch marks) use a 2048x2048 texture atlas that is cleared and refilled when a frame's "
    "splats do not fit, and a splat without a place is not drawn (1, the default); or retail's 1024x1024 atlas that is "
    "never cleared, where splats of a texture that found no room show other textures (0). The size is read when a "
    "map's "
    "terrain is created, the rest each frame.",
    &moho::ren_SplatAtlasFix
  );

  constexpr std::int32_t kSplatAtlasSize = 2048;
  constexpr std::int32_t kRetailSplatAtlasSize = 1024;

  /**
   * True when a decal texture reference already names an absolute location - a UNC share, a drive-qualified path, or a
   * rooted one - and so must be used exactly as the sim spelled it.
   */
  [[nodiscard]] bool IsAbsoluteTextureReference(
    const char* const path
  ) noexcept
  {
    if (path == nullptr || *path == '\0') {
      return false;
    }
    if (moho::FILE_HasUNC(path)) {
      return true;
    }

    const char root = moho::FILE_HasDrive(path) ? path[2] : path[0];
    return root == '/' || root == '\\';
  }

  /**
   * Expands one `SDecalInfo` texture lane into the resource path the decal loads from. Absolute references are taken
   * verbatim; a bare name is looked up as a `.dds` under the shared splat or decal folder.
   */
  [[nodiscard]] fa::string ResolveDecalTexturePath(
    const fa::string& texture,
    const bool isSplat
  )
  {
    fa::string resolved;
    if (texture.empty()) {
      return resolved;
    }

    if (IsAbsoluteTextureReference(texture.c_str())) {
      resolved.assign(texture, 0, fa::string::npos);
      return resolved;
    }

    const char* const folder = isSplat ? "/env/common/splats/" : "/env/common/decals/";
    resolved.assign(folder, std::strlen(folder));
    (void)resolved.append(texture.view());
    (void)resolved.append(".dds", 4);
    return resolved;
  }

  /**
   * The transform lanes every incoming decal record carries.
   */
  void ApplyDecalRecordTransform(
    moho::CWldTerrainDecal& decal,
    const moho::SDecalInfo& record
  ) noexcept
  {
    decal.mScale = record.mSize;
    decal.mPosition = record.mPos;
    decal.mOrientation = record.mRot;
  }

  /**
   * Dispatches one decal-index removal lane across `[groupBegin,groupEnd)` and
   * stores the processed index in `outValue`.
   */
  [[nodiscard]] std::int32_t* DispatchRemoveDecalIndexToGroupRange(
    std::int32_t* const outValue,
    moho::CDecalGroup** groupBegin,
    moho::CDecalGroup** groupEnd,
    const std::int32_t decalIndex
  ) noexcept
  {
    if (groupBegin != groupEnd) {
      do {
        (*groupBegin)->RemoveFromGroup(decalIndex);
        ++groupBegin;
      } while (groupBegin != groupEnd);
    }

    *outValue = decalIndex;
    return outValue;
  }

  /**
   * Removes one active decal from groups/vector/lookup lanes, deletes the
   * decal, reindexes remaining entries, and returns the next vector slot.
   */
  [[nodiscard]] moho::CWldTerrainDecal** RemoveDecalFromManagerAndReturnNextSlot(
    moho::CDecalManager& manager,
    moho::CWldTerrainDecal* const decal
  )
  {
    if (decal == nullptr) {
      return nullptr;
    }

    auto& groups = manager.mDecalGroups;
    std::int32_t removedDecalIndexLane = 0;
    (void)DispatchRemoveDecalIndexToGroupRange(&removedDecalIndexLane, groups.begin(), groups.end(), decal->mIndex);
    (void)manager.mDecalGroupLookupByDecalIndex.erase(static_cast<std::uint32_t>(decal->mIndex));

    auto& decals = manager.mDecals;
    auto* const found = std::find(decals.begin(), decals.end(), decal);
    if (found == decals.end()) {
      return decals.end();
    }

    auto* const next = decals.erase(found);

    delete decal;

    for (auto* it = decals.begin(); it != decals.end(); ++it) {
      moho::CWldTerrainDecal* const activeDecal = *it;
      if (activeDecal != nullptr) {
        activeDecal->mVecIndex = static_cast<std::uint32_t>(it - decals.begin());
      }
    }

    manager.mDidSomething = 1u;
    return next;
  }

  [[nodiscard]] float MoveAlphaTowardZero(
    const float value,
    const float step
  ) noexcept
  {
    float upperCandidate = value + step;
    if (upperCandidate > 0.0f) {
      upperCandidate = 0.0f;
    }

    const float lowerCandidate = value - step;
    if (lowerCandidate > upperCandidate) {
      return lowerCandidate;
    }

    return upperCandidate;
  }

  /**
   * `adjust_heap`/`make_heap`/`sort_heap` heapsort-fallback instantiation. Sorts one collected `UserEntity*` range
   * (entities or props gathered by `EntitiesInView`/`PropsInView`) into decal-draw order.
   */
  [[nodiscard]] std::int32_t SortDecalDrawOrder(
    scfa::fastvector<moho::CWldTerrainDecal*>& entities
  )
  {
    if (entities.size() > 1u) {
      fa::sort(
        entities.begin(),
        entities.end(),
        [](const moho::CWldTerrainDecal* const lhs, const moho::CWldTerrainDecal* const rhs) noexcept {
        // On these objects that is mVecIndex, the decal's slot in the manager's
        // vector -- not a spatial-db node.
        return lhs->mVecIndex < rhs->mVecIndex;
      }
      );
    }

    return static_cast<std::int32_t>(entities.size());
  }

} // namespace

namespace moho
{
  constexpr std::int32_t kSplatSpatialEntityType = 0x200;

  /**
   * Initializes one decal-manager base interface object.
   */
  IDecalManager::IDecalManager() = default;

  /**
   * Initializes decal vectors, keyed lookup sentinels, and embedded spatial
   * db storage for the owning terrain map.
   */
  CDecalManager::CDecalManager(
    IWldTerrainRes* const terrainRes
  )
    : IDecalManager()
    , mDecalCount(0u)
    , mNumDecals(0u)
    , mDecals()
    , mDecalGroupLookupByDecalIndex()
    , mDecalGroups()
    , mDecalGroupLookupBySplatIndex()
    , mSplats()
    , mSpatialDb()
    , mWldTerrain(terrainRes)
    , mLodThresholds{}
    , mDidSomething(0u)
  {
    // The two lookup maps' sentinel heads are bought by their own default
    // `fa::map` constructor in the member-init list above, not as a separate
    // call. A prior pass called this out explicitly as
    // `InitializeLookupTree(...)`; that helper duplicated `fa::map<K,V>`'s own
    // default constructor and is deleted.
    if (mWldTerrain == nullptr) {
      return;
    }

    const STIMap* const map = mWldTerrain->mMap;
    if (map == nullptr || map->mHeightField.get() == nullptr) {
      return;
    }

    const CHeightField* const heightField = map->mHeightField.get();
    mSpatialDb.ResizeForMap(heightField->width - 1, heightField->height - 1);
  }

  /**
   * Class-static allocating factory. Requests sizeof(CDecalManager) from the global throwing operator
   * new; if the block is null returns nullptr.
   */
  CDecalManager* CDecalManager::Create(
    IWldTerrainRes* const terrainRes
  )
  {
    void* const storage = ::operator new(sizeof(CDecalManager));
    if (storage == nullptr) {
      return nullptr;
    }

    return new (storage) CDecalManager(terrainRes);
  }

  /**
   * Deletes active decals/groups/splats, then tears down embedded spatial-db registration storage. That is now
   * automatic C++ member-destruction once all five are real typed `fa::vector<T>`/`fa::map<K,V>` members.
   */
  CDecalManager::~CDecalManager()
  {
    for (CWldTerrainDecal* const decal : mDecals) {
      delete decal;
    }

    for (CDecalGroup* const group : mDecalGroups) {
      delete group;
    }

    for (CWldSplat* const splat : mSplats) {
      delete splat;
    }

    // mSpatialDb is torn down as a member, after this body and before the
    // containers.
  }

  /**
   * Looks up one decal-index key in `mDecalGroupLookupByDecalIndex` and
   * returns the registered decal, or `nullptr` when the key is absent.
   */
  CWldTerrainDecal* CDecalManager::FindDecalByIndex(
    const std::uint32_t decalIndex
  ) const
  {
    CWldTerrainDecal* const* const found = mDecalGroupLookupByDecalIndex.try_get(decalIndex);
    return found != nullptr ? *found : nullptr;
  }

  /**
   * see the header -- the decal vector's element count.
   */
  std::int32_t CDecalManager::GetDecalCount() const
  {
    return static_cast<std::int32_t>(mDecals.size());
  }

  /**
   * see the header -- unchecked indexed access.
   */
  CWldTerrainDecal* CDecalManager::GetDecal(
    const std::int32_t index
  ) const
  {
    return mDecals[static_cast<std::size_t>(index)];
  }

  /**
   * Six instructions. Forwards to the shared removal worker, handing it `this`, the decal, and the address of its own
   * argument slot as that worker's out parameter, then discards the result.
   */
  void CDecalManager::DestroyDecal(
    CWldTerrainDecal* const decal
  )
  {
    (void)RemoveDecalFromManagerAndReturnNextSlot(*this, decal);
  }

  /**
   * Looks up one group-index key in `mDecalGroupLookupBySplatIndex` and
   * returns the registered group, or `nullptr` when the key is absent.
   */
  CDecalGroup* CDecalManager::FindGroupBySplatIndex(
    const std::uint32_t splatIndex
  ) const
  {
    CDecalGroup* const* const found = mDecalGroupLookupBySplatIndex.try_get(splatIndex);
    return found != nullptr ? *found : nullptr;
  }

  /**
   * see the header -- the decal-group vector's element count.
   */
  std::int32_t CDecalManager::GetDecalGroupCount() const
  {
    return static_cast<std::int32_t>(mDecalGroups.size());
  }

  /**
   * see the header -- unchecked indexed access.
   */
  CDecalGroup* CDecalManager::GetDecalGroup(
    const std::int32_t index
  ) const
  {
    return mDecalGroups[static_cast<std::size_t>(index)];
  }

  /**
   * see the header -- the splat vector's element count.
   */
  std::int32_t CDecalManager::GetSplatCount() const
  {
    return static_cast<std::int32_t>(mSplats.size());
  }

  /**
   * see the header -- unchecked indexed access.
   */
  CWldSplat* CDecalManager::GetSplat(
    const std::int32_t index
  ) const
  {
    return mSplats[static_cast<std::size_t>(index)];
  }

  void CDecalManager::UpdateStackGrid()
  {
    const bool on = ren_SplatStack > 0;
    if (on == mStackGridOn) {
      return;
    }
    mStackGridOn = on;
    mStackGrid.Clear(mSplats);
    if (on) {
      for (CWldSplat* const splat : mSplats) {
        mStackGrid.Add(*splat);
      }
    }
  }

  /**
   * Added in our engine implementation (ren_SplatStack): drops the splat just added when its middle already lies under
   * that many drawn splats, handing its remove tick to the longest-lasting of them; true when it was dropped.
   */
  bool CDecalManager::KeepStackedSplat(
    const std::int32_t removeTick,
    const std::int32_t fidelity,
    const std::int32_t army,
    const fa::string& texture
  )
  {
    // A remove tick of 0 keeps a splat for good: the map's own, which mappers lay over one another on purpose.
    if (ren_SplatStack <= 0 || removeTick <= 0 || mSplats.empty()) {
      return false;
    }
    CWldSplat* const added = mSplats.back();
    const float x = (added->mBoundsMinX + added->mBoundsMaxX) * 0.5f;
    const float z = (added->mBoundsMinZ + added->mBoundsMaxZ) * 0.5f;
    const SplatFootprint addedFootprint{
      added->mBoundsMinX, added->mBoundsMinZ, added->mBoundsMaxX, added->mBoundsMaxZ, removeTick, true
    };
    std::vector<CWldSplat*> under;
    mStackGrid.Collect(x, z, under);
    const std::ptrdiff_t keeper =
      FindSplatStackKeeper(addedFootprint, under.size(), ren_SplatStack, [&](const std::size_t i) {
      const CWldSplat* const splat = under[i];
      return SplatFootprint{
        splat->mBoundsMinX,
        splat->mBoundsMinZ,
        splat->mBoundsMaxX,
        splat->mBoundsMaxZ,
        splat->mRemoveTick,
        // Only the same kind of mark drawn where this one is: the same texture but for its number (scorches come in
        // numbered variants; a tread piece never stands in for a scorch), the same fidelity band and army's sight.
        splat->mRemoveTick > 0 && splat->mCurrentAlpha >= 0.5f && splat->mFidelity == fidelity &&
          splat->mArmy == army &&
          SameSplatMark(
            std::string_view(splat->mNames[0].c_str(), splat->mNames[0].size()),
            std::string_view(texture.c_str(), texture.size())
          )
      };
    });
    if (keeper < 0) {
      return false;
    }
    CWldSplat* const longest = under[static_cast<std::size_t>(keeper)];
    longest->mRemoveTick = std::max(longest->mRemoveTick, removeTick);
    longest->mCurrentAlpha = 1.0f;
    mSplats.pop_back();
    delete added;
    return true;
  }

  /**
   * Materializes one sync packet's worth of sim-authored decals. A splat record gets a fresh `CWldSplat` and is always
   * albedo.
   */
  void CDecalManager::AddDecals(
    const fa::vector<SDecalInfo>& decals
  )
  {
    const scfa::gal::CpuProfileScope profile("DecalAdd"); // FAF instrumentation (scfa/gal/RenderProfiler.h)
    UpdateStackGrid();
    for (const SDecalInfo* record = decals.begin(); record != decals.end(); ++record) {
      const bool isSplat = record->mIsSplat != 0u;
      // Added in our engine implementation (ren_HitMarks): a crater there is the scorch, drawn in place of it
      if (HitMarks::Get().Add(*record)) {
        continue;
      }

      // Both name lanes are resolved up front, so a record dropped by the type
      // lookup below still pays for the expansion.
      const fa::string resolvedNames[2] = {
        ResolveDecalTexturePath(record->mTexName1, isSplat),
        ResolveDecalTexturePath(record->mTexName2, isSplat),
      };

      CWldTerrainDecal* decal = nullptr;
      if (isSplat) {
        decal = NewSplat();
        ApplyDecalRecordTransform(*decal, *record);
        decal->Update();
        if (
          KeepStackedSplat(
            static_cast<std::int32_t>(record->mStartTick),
            static_cast<std::int32_t>(record->mFidelity),
            static_cast<std::int32_t>(record->mArmy),
            resolvedNames[0]
          )
        ) {
          continue;
        }
        if (mStackGridOn) {
          mStackGrid.Add(*mSplats.back());
        }
        decal->mType = WldTerrainDecalType_Albedo;
        decal->SetName(resolvedNames[0], 0);
      } else {
        const EWldTerrainDecalType type = CWldTerrainDecal::LookupDecalType(record->mType);
        if (type == WldTerrainDecalType_Undefined) {
          continue;
        }

        decal = LoadDecal(nullptr);
        ApplyDecalRecordTransform(*decal, *record);
        decal->Update();
        decal->mType = type;
        for (int slot = 0; slot < 2; ++slot) {
          if (!resolvedNames[slot].empty()) {
            decal->SetName(resolvedNames[slot], slot);
          }
        }
      }

      decal->mDecalHandle = static_cast<std::int32_t>(record->mObj);
      decal->mRemoveTick = static_cast<std::int32_t>(record->mStartTick);
      decal->mArmy = static_cast<std::int32_t>(record->mArmy);
      decal->mFidelity = static_cast<std::int32_t>(record->mFidelity);

      // A record that carries its own cutoff wins; otherwise the decal works one
      // out from its own footprint. Either way the spatial-db dissolve key is
      // rekeyed, which is what `SetCutoffLOD` exists for.
      decal->SetCutoffLOD(record->mLODParam > 0.0f ? record->mLODParam : decal->ComputeCutoffLOD(-1.0f));
    }
  }

  /**
   * Scans all active decals for each requested runtime handle and marks
   * matching decals for deferred removal. Added in our engine implementation: a handle no decal has ends the splat
   * that has it, when that splat has no end tick of its own.
   */
  void CDecalManager::RemoveDecals(
    const fa::vector<std::uint32_t>& decalHandles
  )
  {
    // Changed in our engine implementation: one walk over the decals for all handles (a search per handle took over 1
    // ms of a slow beat). Each handle still marks the first decal that has it.
    if (decalHandles.empty()) {
      return;
    }
    std::vector<std::uint32_t> wanted(decalHandles.begin(), decalHandles.end());
    std::sort(wanted.begin(), wanted.end());
    wanted.erase(std::unique(wanted.begin(), wanted.end()), wanted.end());
    std::vector<bool> found(wanted.size());
    std::size_t left = wanted.size();
    // True when `decalHandle` is wanted and nothing has taken it yet.
    const auto take = [&](const std::int32_t decalHandle) {
      const std::uint32_t handle = static_cast<std::uint32_t>(decalHandle);
      const auto at = std::lower_bound(wanted.begin(), wanted.end(), handle);
      if (at == wanted.end() || *at != handle) {
        return false;
      }
      const std::size_t index = static_cast<std::size_t>(at - wanted.begin());
      if (found[index]) {
        return false;
      }
      found[index] = true;
      --left;
      return true;
    };
    for (CWldTerrainDecal* const decal : mDecals) {
      if (take(decal->mDecalHandle)) {
        decal->mRemoveTick = 1;
        if (left == 0U) {
          break;
        }
      }
    }
    // Added in our engine implementation: a game on our server relies on these handles for a splat that came with no
    // end tick (its end was past this client's clock). A splat with an end tick of its own keeps it, so an ordinary
    // game does not change.
    for (auto* splatIt = mSplats.begin(); left != 0U && splatIt != mSplats.end(); ++splatIt) {
      CWldSplat* const splat = *splatIt;
      if (splat->mRemoveTick <= 0 && take(splat->mDecalHandle)) {
        splat->mRemoveTick = 1;
      }
    }
  }

  /**
   * Refreshes each decal's `mVecIndex` lane to match the current `mDecals`
   * vector order.
   */
  void CDecalManager::Reindex()
  {
    for (auto* decalIt = mDecals.begin(); decalIt != mDecals.end(); ++decalIt) {
      CWldTerrainDecal* const decal = *decalIt;
      decal->mVecIndex = static_cast<std::uint32_t>(decalIt - mDecals.begin());
    }
  }

  /**
   * Finds one decal in `mDecals`, moves it to the front while preserving
   * relative order of earlier entries, then reindexes the decal lane.
   */
  void CDecalManager::MoveDecalToFront(
    CWldTerrainDecal* const decal
  )
  {
    auto* found = std::find(mDecals.begin(), mDecals.end(), decal);
    if (found == mDecals.end()) {
      return;
    }

    // Shift [begin, found) right by one and drop `decal` at the front.
    std::rotate(mDecals.begin(), found, found + 1);
    Reindex();
  }

  /**
   * Finds one decal in `mDecals`, swaps it with the next entry when it is
   * not the last element, then reindexes when the decal exists.
   */
  void CDecalManager::MoveDecalTowardBack(
    CWldTerrainDecal* const decal
  )
  {
    auto* const found = std::find(mDecals.begin(), mDecals.end(), decal);
    if (found == mDecals.end()) {
      return;
    }

    auto* const next = found + 1;
    if (next != mDecals.end()) {
      std::iter_swap(found, next);
    }

    Reindex();
  }

  /**
   * Finds one decal in `mDecals`, swaps it with the previous entry when it
   * is not the first element, then reindexes when a swap is applied.
   */
  void CDecalManager::MoveDecalTowardFront(
    CWldTerrainDecal* const decal
  )
  {
    auto* const found = std::find(mDecals.begin(), mDecals.end(), decal);
    if (found != mDecals.end() && found != mDecals.begin()) {
      std::iter_swap(found, found - 1);
      Reindex();
    }
  }

  /**
   * Allocates one terrain decal for the requested runtime index, marks the
   * manager dirty, and forwards to `LoadDecal`.
   */
  CWldTerrainDecal* CDecalManager::NewDecal(
    const std::int32_t decalIndex
  )
  {
    CWldTerrainDecal* const decal = new CWldTerrainDecal(&mSpatialDb, mWldTerrain);
    decal->mIndex = decalIndex;
    mDidSomething = 1u;
    return LoadDecal(decal);
  }

  /**
   * Loads one existing decal (or allocates a new one), appends it to active
   * manager storage, and updates the decal-index lookup lane.
   */
  CWldTerrainDecal* CDecalManager::LoadDecal(
    CWldTerrainDecal* decal
  )
  {
    CWldTerrainDecal* loaded = decal;
    if (loaded == nullptr) {
      loaded = new CWldTerrainDecal(&mSpatialDb, mWldTerrain);
      loaded->mIndex = static_cast<std::int32_t>(mDecalCount);
      ++mDecalCount;
    }

    loaded->mVecIndex = static_cast<std::uint32_t>(mDecals.size());

    mDecals.push_back(loaded);

    mDecalGroupLookupByDecalIndex[static_cast<std::uint32_t>(loaded->mIndex)] = loaded;

    mDidSomething = 1u;
    return loaded;
  }

  /**
   * Removes one decal-group mapping, erases the group from manager storage,
   * then deletes the group object.
   */
  std::int32_t CDecalManager::DestroyDecalGroup(
    CDecalGroup* group
  )
  {
    if (group == nullptr) {
      return 0;
    }

    const std::int32_t* const groupIndexLane = group->GetIndex();
    const std::size_t removedFromLookup =
      mDecalGroupLookupBySplatIndex.erase(static_cast<std::uint32_t>(*groupIndexLane));

    auto* const found = std::find(mDecalGroups.begin(), mDecalGroups.end(), group);
    if (found != mDecalGroups.end()) {
      (void)mDecalGroups.erase(found);
    }

    delete group;
    return static_cast<std::int32_t>(removedFromLookup);
  }

  /**
   * Moves one existing decal pointer to the end of the active decal vector
   * and reindexes after the move.
   */
  void CDecalManager::AddSplat(
    CWldTerrainDecal* const decal
  )
  {
    auto* const found = std::find(mDecals.begin(), mDecals.end(), decal);
    if (found == mDecals.end()) {
      return;
    }

    (void)mDecals.erase(found);
    mDecals.push_back(decal);
    Reindex();
  }

  /**
   * Fades scheduled decals/splats toward zero alpha and erases fully faded
   * entries from manager storage.
   */
  void CDecalManager::ProcessRemovals(
    const std::int32_t tick
  )
  {
    auto* decalIt = mDecals.begin();
    while (decalIt != mDecals.end()) {
      CWldTerrainDecal* const decal = *decalIt;
      if (decal != nullptr && decal->mRemoveTick > 0 && tick > decal->mRemoveTick) {
        decal->mCurrentAlpha = MoveAlphaTowardZero(decal->mCurrentAlpha, 0.2f);
        if (decal->mCurrentAlpha == 0.0f) {
          decalIt = RemoveDecalFromManagerAndReturnNextSlot(*this, decal);
          continue;
        }
      }
      ++decalIt;
    }

    // Changed in our engine implementation: one pass that closes the gaps. An erase for each splat that goes moved all
    // the ones after it each time, up to 75 ms of a beat as the tread marks of 1000 units ran out.
    std::size_t kept = 0;
    for (std::size_t at = 0; at < mSplats.size(); ++at) {
      CWldSplat* const splat = mSplats[at];
      if (splat != nullptr && splat->mRemoveTick > 0 && tick > splat->mRemoveTick) {
        splat->mCurrentAlpha = MoveAlphaTowardZero(splat->mCurrentAlpha, 0.03f);
        if (splat->mCurrentAlpha == 0.0f) {
          mStackGrid.Remove(*splat);
          delete splat;
          continue;
        }
      }
      mSplats[kept++] = splat;
    }
    mSplats.resize(kept);
  }

  void CDecalManager::RemoveAllDecals()
  {
    while (!mDecals.empty()) {
      (void)RemoveDecalFromManagerAndReturnNextSlot(*this, mDecals.end()[-1]);
    }
    mStackGrid.Clear(mSplats);
    for (CWldSplat* const splat : mSplats) {
      delete splat;
    }
    mSplats.clear();
  }

  /**
   * Collects one camera-visible entity lane from the manager spatial-db
   * registration and sorts the collected pointer range.
   */
  std::int32_t CDecalManager::EntitiesInView(
    GeomCamera3* const camera,
    scfa::fastvector<CWldTerrainDecal*>& entities,
    const bool ignoreDecalLod
  )
  {
    auto* const spatialDb = &mSpatialDb;
    if (ignoreDecalLod) {
      spatialDb->CollectInVolume(entities, static_cast<EEntityType>(0x0800u), &camera->solid2);
    } else {
      spatialDb->CollectInView(camera, entities, static_cast<EEntityType>(0x0800u));
    }

    return SortDecalDrawOrder(entities);
  }

  /**
   * Collects one camera-visible prop lane from the manager spatial-db
   * registration and sorts the collected pointer range.
   */
  std::int32_t CDecalManager::PropsInView(
    GeomCamera3* const camera,
    scfa::fastvector<CWldTerrainDecal*>& props,
    const bool ignoreDecalLod
  )
  {
    auto* const spatialDb = &mSpatialDb;
    if (ignoreDecalLod) {
      spatialDb->CollectInVolume(props, static_cast<EEntityType>(0x0200u), &camera->solid2);
    } else {
      spatialDb->CollectInView(camera, props, static_cast<EEntityType>(0x0200u));
    }

    return SortDecalDrawOrder(props);
  }

  /**
   * see the header - plain field read, no side effects.
   */
  bool CDecalManager::HasPendingChanges() const
  {
    return mDidSomething != 0;
  }

  /**
   * see the header -- raises the pending-changes flag.
   */
  void CDecalManager::MarkPendingChanges()
  {
    mDidSomething = 1;
  }

  /**
   * clears the pending-changes flag read by HasPendingChanges.
   */
  void CDecalManager::ClearPendingChanges()
  {
    mDidSomething = 0u;
  }

  /**
   * Seeds the splat's base decal state and leaves the batch-texture lane
   * empty until a name is assigned.
   */
  CWldSplat::CWldSplat(
    SpatialDB<CWldTerrainDecal>* const spatialDbOwner,
    IWldTerrainRes* const terrainRes
  )
    : CWldTerrainDecal(spatialDbOwner, terrainRes)
    , mSplatVertices{}
    , mTex()
  {
    // After the base registered this entry as a decal (0x800), the splat re-runs
    // the spatial entry constructor with 0x200. That is what keeps splats out of
    // the albedo decal pass (which collects 0x800) and inside the splat
    // composite lane (which collects 0x200).
    mEntry.Register(spatialDbOwner, this, kSplatSpatialEntityType);
  }

  /**
   * Releases the retained batch texture and then tears down the terrain
   * decal base lanes.
   */
  CWldSplat::~CWldSplat() = default;

  /**
   * Stores the splat name, resolves the texture from disk when non-empty,
   * and keeps the previous texture lane intact when the name is empty.
   */
  void CWldSplat::SetName(
    const fa::string& name,
    const int slot
  )
  {
    (void)slot;

    mNames[0] = name;
    if (mNames[0].empty()) {
      return;
    }

    mTex = CD3DBatchTexture::FromFile(mNames[0].c_str(), 0u);
  }

  /**
   * Advances the base decal state and refreshes the splat vertex positions.
   */
  void CWldSplat::Update()
  {
    CWldTerrainDecal::Update();
    UpdateVertices();
  }

  /**
   * Projects the unit quad into world space and samples terrain elevation
   * for each corner.
   */
  void CWldSplat::UpdateVertices()
  {
    const STIMap* const map = mTerrainRes->mMap;
    const CHeightField* const heightField = map->mHeightField.get();

    // Added in our engine implementation: the terrain pass asks every frame for every splat in view, and a track mark
    // never moves; the corners are worked out again only when the splat or the ground's heights are no longer the same.
    const CornerSource source{
      {std::bit_cast<std::uint32_t>(mPosition.x), std::bit_cast<std::uint32_t>(mPosition.z)},
      {std::bit_cast<std::uint32_t>(mScale.x), std::bit_cast<std::uint32_t>(mScale.z)},
      std::bit_cast<std::uint32_t>(mOrientation.y),
      heightField,
      HeightFieldRevision(heightField),
    };
    const bool kept = ren_SplatCornersKept != 0 && source == mCornerSource;
    if (kept && ren_SplatCornersKept != 2) {
      return;
    }
    mCornerSource = source;
    if (static bool sSaid = false; kept && !sSaid) {
      sSaid = true;
      scfa::Logf("splat corners: kept corners are being compared with fresh ones (ren_SplatCornersKept 2)");
    }

    const moho::math::Vector2f localCorners[4]{
      {0.0f, 0.0f},
      {1.0f, 0.0f},
      {1.0f, 1.0f},
      {0.0f, 1.0f},
    };

    for (std::size_t index = 0; index < 4; ++index) {
      const moho::math::Vector2f corner = ComputeCorner(localCorners[index]);
      SplatVertex& vertex = mSplatVertices[index];
      const moho::math::Vector3f fresh{corner.x, heightField->GetElevation(corner.x, corner.y), corner.y};
      if (kept && std::memcmp(&vertex.mPosition, &fresh, sizeof(fresh)) != 0) {
        scfa::Warnf(
          "splat corners: a kept corner (%g, %g, %g) is not the fresh one (%g, %g, %g)",
          vertex.mPosition.x,
          vertex.mPosition.y,
          vertex.mPosition.z,
          fresh.x,
          fresh.y,
          fresh.z
        );
      }
      vertex.mPosition = fresh;
    }
  }

  /**
   * Adds the retained batch texture to the atlas and writes the returned UV
   * rectangle into the splat quad.
   */
  bool CWldSplat::UpdateBatchTexture(
    CD3DTextureBatcher* const batcher
  )
  {
    if (!mTex) {
      return false;
    }
    const scfa::Rect2f* const uvRect = batcher->AddTexture(mTex);
    if (uvRect == nullptr) {
      return false;
    }
    mSplatVertices[0].mTexCoord.x = uvRect->x0;
    mSplatVertices[0].mTexCoord.y = uvRect->z0;
    mSplatVertices[1].mTexCoord.x = uvRect->x1;
    mSplatVertices[1].mTexCoord.y = uvRect->z0;
    mSplatVertices[2].mTexCoord.x = uvRect->x1;
    mSplatVertices[2].mTexCoord.y = uvRect->z1;
    mSplatVertices[3].mTexCoord.x = uvRect->x0;
    mSplatVertices[3].mTexCoord.y = uvRect->z1;
    return true;
  }

  CWldSplat::AtlasMiss CWldSplat::OnAtlasResult(
    const bool placed,
    const bool mayRestart
  ) const noexcept
  {
    if (placed || !ren_SplatAtlasFix) {
      return AtlasMiss::Draw;
    }
    // Without a texture there is nothing to make room for.
    return (mayRestart && mTex) ? AtlasMiss::Restart : AtlasMiss::Skip;
  }

  CD3DTextureBatcher* REN_NewSplatTextureBatcher()
  {
    const std::int32_t size = ren_SplatAtlasFix ? kSplatAtlasSize : kRetailSplatAtlasSize;
    return new CD3DTextureBatcher(size, size);
  }

  void REN_ResetSplatTextureBatcher(
    CD3DTextureBatcher* const batcher
  )
  {
    batcher->Reset();
  }

  /**
   * Allocates one `CWldSplat`, seeds it from this manager's spatial-db owner
   * and terrain resource lanes, and appends it to `mSplats`.
   */
  CWldSplat* CDecalManager::NewSplat()
  {
    auto* const spatialDbOwner = &mSpatialDb;
    CWldSplat* const splat = new CWldSplat(spatialDbOwner, mWldTerrain);
    mSplats.push_back(splat);
    return splat;
  }

  /**
   * Creates one splat, assigns type/name/default transform lanes, updates the
   * splat runtime state, and reports success.
   */
  bool CDecalManager::NewSplatAt(
    const moho::math::Vector3f& position,
    const EWldTerrainDecalType type,
    const fa::string& name
  )
  {
    CWldSplat* const splat = NewSplat();
    splat->mType = type;
    splat->SetName(name, 0);
    splat->mScale.x = 1.0f;
    splat->mScale.y = 1.0f;
    splat->mScale.z = 1.0f;
    splat->mPosition = position;
    splat->mOrientation.x = 0.0f;
    splat->mOrientation.y = 0.0f;
    splat->mOrientation.z = 0.0f;
    splat->Update();
    return true;
  }

  /**
   * Writes manager decal counts, serializes active decals.
   */
  void CDecalManager::Save(
    scfa::BinaryWriter& writer
  )
  {
    writer.Write(mDecalCount);
    writer.Write(mNumDecals);

    std::uint32_t activeDecalCount = 0u;
    for (CWldTerrainDecal* const decal : mDecals) {
      if (decal != nullptr) {
        ++activeDecalCount;
      }
    }
    writer.Write(activeDecalCount);

    for (CWldTerrainDecal* const decal : mDecals) {
      if (decal != nullptr) {
        decal->DecalSave(writer);
      }
    }

    writer.Write(static_cast<std::uint32_t>(mDecalGroups.size()));

    for (CDecalGroup* const group : mDecalGroups) {
      if (group != nullptr) {
        group->WriteToStream(writer);
      }
    }
  }

  /**
   * Get-or-create decal group: when `group` is null, allocates a new CDecalGroup(mNumDecals++) and assigns it a default
   * "Group_<index>" name.
   */
  CDecalGroup* CDecalManager::LoadDecalGroup(
    CDecalGroup* group
  )
  {
    if (group == nullptr) {
      group = new CDecalGroup(static_cast<std::int32_t>(mNumDecals));
      ++mNumDecals;

      char nameBuffer[32];
      (void)std::snprintf(nameBuffer, sizeof(nameBuffer), "Group_%d", *group->GetIndex());
      *group->GetName() = nameBuffer;
    }

    mDecalGroups.push_back(group);

    mDecalGroupLookupBySplatIndex[static_cast<std::uint32_t>(*group->GetIndex())] = group;

    return group;
  }

  /**
   * Rebuilds the decal-area decile LOD histogram (mLodThresholds[0..9]) from the scale-area (mScale.z * mScale.x) of
   * every decal.
   */
  void CDecalManager::RebuildLodHistogram()
  {
    for (float& threshold : mLodThresholds) {
      threshold = 0.0f;
    }

    if (mDecals.empty()) {
      return;
    }

    // Each area counts once, however many decals have it.
    std::set<float> seenAreas;
    std::vector<float> distinctAreas;

    for (CWldTerrainDecal* const decal : mDecals) {
      const float area = decal->mScale.z * decal->mScale.x;
      if (seenAreas.insert(area).second) {
        distinctAreas.push_back(area);
      }
    }

    if (distinctAreas.empty()) {
      return;
    }

    const std::size_t count = distinctAreas.size();
    mLodThresholds[0] = 0.0f;
    for (int decile = 1; decile < 10; ++decile) {
      const std::size_t index =
        static_cast<std::size_t>(static_cast<float>(count) * (static_cast<float>(decile) * 0.1f));
      std::nth_element(distinctAreas.begin(), distinctAreas.begin() + index, distinctAreas.end());
      mLodThresholds[decile] = distinctAreas[index];
    }
  }

  /**
   * Reads one entry out of the decal-area decile histogram RebuildLodHistogram
   * fills in, clamping the index to the ten entries the table actually holds.
   */
  float CDecalManager::GetLodThreshold(
    const std::int32_t lodIndex
  ) const
  {
    constexpr std::int32_t kLastLodIndex = 9;
    const std::int32_t clamped = std::clamp(lodIndex, 0, kLastLodIndex);
    return mLodThresholds[clamped];
  }

  /**
   * Inverse of Save: reads mDecalCount/mNumDecals, then a decal count with each decal deserialized (new
   * CWldTerrainDecal + DecalLoad + LoadDecal).
   */
  void CDecalManager::Load(
    scfa::BinaryReader& reader,
    const unsigned int version
  )
  {
    reader.Read(&mDecalCount, sizeof(mDecalCount));
    reader.Read(&mNumDecals, sizeof(mNumDecals));

    std::uint32_t decalCount = 0;
    reader.Read(&decalCount, sizeof(decalCount));
    for (; decalCount != 0u; --decalCount) {
      auto* const decal = new CWldTerrainDecal(&mSpatialDb, mWldTerrain);
      decal->DecalLoad(reader);
      (void)LoadDecal(decal);
    }

    std::uint32_t groupCount = 0;
    reader.Read(&groupCount, sizeof(groupCount));
    for (; groupCount != 0u; --groupCount) {
      auto* const group = new CDecalGroup(0);
      group->ReadFromStream(reader, static_cast<int>(version));
      (void)LoadDecalGroup(group);
    }

    Reindex();

    RebuildLodHistogram();
  }

} // namespace moho
