// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

#include <memory>
#include <unordered_map>
#include <vector>
#include "legacy/containers/Map.h"
#include "legacy/containers/Vector.h"
#include "moho/mesh/SpatialDb.h"
#include "moho/render/CWldTerrainDecal.h"

namespace scfa
{
  class BinaryReader;
  class BinaryWriter;
} // namespace scfa

namespace moho
{
  class CD3DBatchTexture;
  class CD3DTextureBatcher;
  class CDecalGroup;
  class UserEntity;
  struct GeomCamera3;
  struct SDecalInfo;

  /**
   * Fixed in our engine implementation: `ren_SplatAtlasFix`. All terrain splats (tread and scorch
   * marks) draw from one texture atlas. Once it is full a new splat texture gets no place, and
   * its splats keep texture coordinates nobody set, so they show pieces of other textures (the
   * Fatboy's 512x512 treads after a Galactic Colossus, for one). On (the default): the atlas is
   * 2048x2048, a frame whose splats do not fit clears it and starts over, and a splat that still
   * has no place is not drawn. The atlas size is read when a map's terrain is created; the rest
   * each frame.
   */
  extern bool ren_SplatAtlasFix;

  /**
   * A new terrain splat atlas: 2048x2048 with `ren_SplatAtlasFix`.
   */
  [[nodiscard]] CD3DTextureBatcher* REN_NewSplatTextureBatcher();

  /**
   * Clears a terrain splat atlas, for a pass that restarts after CWldSplat::AtlasMiss::Restart.
   */
  void REN_ResetSplatTextureBatcher(CD3DTextureBatcher* batcher);

  /**
   * CWldTerrainDecal specialization that owns one terrain-splat quad and one
   * retained batch-texture lane.
   */
  class CWldSplat : public CWldTerrainDecal
  {
  public:
    /**
     * 28-byte terrain splat vertex. `CWldSplat::UpdateBatchTexture` writes the atlas UV pair into `mTexCoord`.
     */
    struct SplatVertex
    {
      moho::math::Vector3f mPosition;
      moho::math::Vector2f mTexCoord;
      float mAlpha;
      std::uint8_t mPad18_1B[0x4];
    };

    /**
     * Seeds the splat's base decal state and leaves the batch-texture lane
     * empty until a name is assigned.
     */
    CWldSplat(SpatialDB<CWldTerrainDecal>* spatialDbOwner, IWldTerrainRes* terrainRes);

    /**
     * Releases the retained batch texture and then tears down the terrain
     * decal base lanes.
     */
    ~CWldSplat() override;

    /**
     * Stores the splat name, resolves the texture from disk when non-empty,
     * and keeps the previous texture lane intact when the name is empty.
     */
    void SetName(const fa::string& name, int slot) override;

    /**
     * Advances the base decal state and refreshes the splat vertex positions.
     */
    void Update() override;

    /**
     * Projects the unit quad into world space and samples terrain elevation
     * for each corner.
     */
    void UpdateVertices();

    /**
     * Adds the retained batch texture to the atlas and writes the returned UV rectangle into the splat quad. Added in
     * our engine implementation: returns whether the quad now holds this texture's UVs.
     */
    bool UpdateBatchTexture(CD3DTextureBatcher* batcher);

    /**
     * Fixed in our engine implementation (`ren_SplatAtlasFix`): what a terrain
     * splat pass does with this splat after UpdateBatchTexture returned
     * `placed`. Draw it when it got its UVs, or always when the fix is off.
     * Otherwise `Restart` when `mayRestart` and the atlas was full, so the pass
     * clears the atlas and starts over, else `Skip`.
     */
    enum class AtlasMiss
    {
      Draw,
      Skip,
      Restart
    };
    [[nodiscard]] AtlasMiss OnAtlasResult(bool placed, bool mayRestart) const noexcept;

  public:
    SplatVertex mSplatVertices[4];
    std::shared_ptr<CD3DBatchTexture> mTex;

    /**
     * Added in our engine implementation: the cells of the SplatStackGrid it is in, the last ones included.
     */
    struct StackCells
    {
      enum class In : std::uint8_t
      {
        Nowhere,
        Cells,
        Wide
      };
      std::int16_t x0 = 0;
      std::int16_t z0 = 0;
      std::int16_t x1 = 0;
      std::int16_t z1 = 0;
      In in = In::Nowhere;
    };
    StackCells mStackCells;

  private:
    /**
     * Added in our engine implementation: what the corners in mSplatVertices were made from, bit for bit.
     */
    struct CornerSource
    {
      std::uint32_t place[2]{};
      std::uint32_t size[2]{};
      std::uint32_t turn = 0U;
      const void* field = nullptr;
      std::uint64_t heights = ~0ULL;

      [[nodiscard]] bool operator==(const CornerSource&) const = default;
    };
    CornerSource mCornerSource;
  };

  /**
   * Added in our engine implementation (`ren_SplatStack`): the splats by small cells of the map, each in those that the
   * inner half of its box lies over. A new splat is held against the ones there (SplatBudget.h, FindSplatStackKeeper).
   * The decals' SpatialDB is made for a view: one of its cells holds thousands of an army's tread marks, and a search
   * for one place there goes through all of them.
   */
  class SplatStackGrid
  {
  public:
    /**
     * By its box as it is now; one that is in already stays where it is.
     */
    void Add(CWldSplat& splat);

    /**
     * Nothing for one that is not in.
     */
    void Remove(CWldSplat& splat);

    /**
     * Appends every splat whose inner half holds this place, and those it lies a hair beside.
     */
    void Collect(float x, float z, std::vector<CWldSplat*>& under) const;

    /**
     * Takes all of them out, `splats` being those that may be in.
     */
    void Clear(const fa::vector<CWldSplat*>& splats);

  private:
    /**
     * The inner half of a splat's box. A crowded cell has hundreds, and a look into each splat costs far more.
     */
    struct Spot
    {
      float x;
      float z;
      float halfX;
      float halfZ;
      CWldSplat* splat;
    };

    static void TakeOut(std::vector<Spot>& spots, const CWldSplat* splat);

    std::unordered_map<std::uint32_t, std::vector<Spot>> mCells;
    /**
     * The ones over too many cells to be in each.
     */
    std::vector<Spot> mWide;
  };

  /**
   * Terrain decal manager lane that owns decals, splat overlays, and one
   * spatial-db registration used by newly created decals.
   */
  class IDecalManager
  {
  public:
    /**
     * Initializes one decal-manager base interface object.
     */
    IDecalManager();

    virtual ~IDecalManager() = default;

    /**
     * The 29 pure slots this interface declares, whose slot 0 is the destructor
     * above and whose every other entry is `_purecall`.
     *
     * They belong here because the engine hands this interface out and
     * dispatches through it: `IWldTerrainRes::GetDecalManager` returns an
     * `IDecalManager*`. While the interface declared nothing callable, all
     * three call sites had to downcast to `CDecalManager` instead -- a
     * workaround that only held because there is a single implementing class.
     */

    [[nodiscard]] virtual float GetLodThreshold(std::int32_t lodIndex) const = 0;

    virtual void Load(scfa::BinaryReader& reader, unsigned int version) = 0;

    virtual void Save(scfa::BinaryWriter& writer) = 0;

    [[nodiscard]] virtual std::int32_t GetDecalCount() const = 0;

    [[nodiscard]] virtual CWldTerrainDecal* GetDecal(std::int32_t index) const = 0;

    [[nodiscard]] virtual CWldTerrainDecal* FindDecalByIndex(std::uint32_t decalIndex) const = 0;

    [[nodiscard]] virtual CWldTerrainDecal* LoadDecal(CWldTerrainDecal* decal) = 0;

    [[nodiscard]] virtual CWldTerrainDecal* NewDecal(std::int32_t decalIndex) = 0;

    virtual void DestroyDecal(CWldTerrainDecal* decal) = 0;

    [[nodiscard]] virtual std::int32_t GetDecalGroupCount() const = 0;

    [[nodiscard]] virtual CDecalGroup* GetDecalGroup(std::int32_t index) const = 0;

    [[nodiscard]] virtual CDecalGroup* FindGroupBySplatIndex(std::uint32_t splatIndex) const = 0;

    virtual CDecalGroup* LoadDecalGroup(CDecalGroup* group) = 0;

    virtual std::int32_t DestroyDecalGroup(CDecalGroup* group) = 0;

    [[nodiscard]] virtual std::int32_t GetSplatCount() const = 0;

    [[nodiscard]] virtual CWldSplat* GetSplat(std::int32_t index) const = 0;

    virtual bool
    NewSplatAt(const moho::math::Vector3f& position, EWldTerrainDecalType type, const fa::string& name) = 0;

    virtual void AddSplat(CWldTerrainDecal* decal) = 0;

    virtual void MoveDecalToFront(CWldTerrainDecal* decal) = 0;

    virtual void MoveDecalTowardBack(CWldTerrainDecal* decal) = 0;

    virtual void MoveDecalTowardFront(CWldTerrainDecal* decal) = 0;

    virtual void AddDecals(const fa::vector<SDecalInfo>& decals) = 0;

    virtual void RemoveDecals(const fa::vector<std::uint32_t>& decalHandles) = 0;

    virtual void ProcessRemovals(std::int32_t tick) = 0;

    virtual std::int32_t
    EntitiesInView(GeomCamera3* camera, scfa::fastvector<CWldTerrainDecal*>& entities, bool ignoreDecalLod) = 0;

    virtual std::int32_t
    PropsInView(GeomCamera3* camera, scfa::fastvector<CWldTerrainDecal*>& props, bool ignoreDecalLod) = 0;

    virtual void MarkPendingChanges() = 0;

    [[nodiscard]] virtual bool HasPendingChanges() const = 0;

    virtual void ClearPendingChanges() = 0;
  };

  /**
   * Terrain decal manager lane that owns decals, splat overlays, and one
   * spatial-db registration used by newly created decals.
   */
  class CDecalManager : public IDecalManager
  {
  public:
    /**
     * Deletes active decals/groups/splats, clears both keyed lookup trees, and
     * tears down embedded spatial-db registration storage.
     */
    ~CDecalManager() override;

    // ---- virtual dispatch table, declared in binary slot order ----
    //
    // The manager is reached through its vtable, not by direct call: the
    // terrain resource stores it as an IDecalManager and dispatches. Slot 0 is
    // the destructor declared above, whose scalar-deleting thunk lives; the
    // rest follow in the order the vtable lists them, because MSVC assigns
    // slots in declaration order and a member moved out of order silently sends
    // every caller to the wrong function.
    //
    // Slots 4 and up (GetDecalCount, GetDecal, Func5, LoadDecal, ...) are still
    // modelled as ordinary members further down and are not part of the table
    // yet, so nothing may dispatch them virtually until they move up here.

    /**
     * Returns one entry of the decal-area decile histogram, clamping the index
     * into the 0..9 range the table holds.
     */
    [[nodiscard]] float GetLodThreshold(std::int32_t lodIndex) const override;

    /**
     * Inverse of Save: reads decal counts, deserializes each decal (new CWldTerrainDecal + DecalLoad + LoadDecal), then
     * each decal group (new CDecalGroup + ReadFromStream + LoadDecalGroup), reindexes the decal vector.
     */
    void Load(scfa::BinaryReader& reader, unsigned int version) override;

    /**
     * Writes manager decal counts, serializes active decals.
     */
    void Save(scfa::BinaryWriter& writer) override;

    /**
     * `mDecals.size()`, with a null-first guard returning 0.
     */
    [[nodiscard]] std::int32_t GetDecalCount() const override;

    [[nodiscard]] CWldTerrainDecal* GetDecal(std::int32_t index) const override;

    /**
     * Looks up one decal-index key in `mDecalGroupLookupByDecalIndex` and returns the registered `CWldTerrainDecal*`,
     * or `nullptr` when the key is absent.
     */
    [[nodiscard]] CWldTerrainDecal* FindDecalByIndex(std::uint32_t decalIndex) const override;

    /**
     * Loads one existing decal (or allocates a new one), appends it to active
     * manager storage, and updates the decal-index lookup lane.
     */
    [[nodiscard]] CWldTerrainDecal* LoadDecal(CWldTerrainDecal* decal) override;

    /**
     * Allocates one terrain decal for the requested runtime index, marks the
     * manager dirty, and forwards to `LoadDecal`.
     */
    [[nodiscard]] CWldTerrainDecal* NewDecal(std::int32_t decalIndex) override;

    /**
     * Removes one decal from group memberships and manager storage, destroys
     * the decal object, and compacts vector-index lanes.
     */
    void DestroyDecal(CWldTerrainDecal* decal) override;

    /**
     * `mDecalGroups.size()`, the same shape as `GetDecalCount`.
     */
    [[nodiscard]] std::int32_t GetDecalGroupCount() const override;

    /**
     * `mDecalGroups[index]`, unchecked.
     */
    [[nodiscard]] CDecalGroup* GetDecalGroup(std::int32_t index) const override;

    /**
     * Looks up one group-index key in `mDecalGroupLookupBySplatIndex` and returns the registered `CDecalGroup*`, or
     * `nullptr` when the key is absent. (the real mapped value, is the group pointer itself.)
     */
    [[nodiscard]] CDecalGroup* FindGroupBySplatIndex(std::uint32_t splatIndex) const override;

    /**
     * Get-or-create decal group: when `group` is null, allocates a new CDecalGroup(mNumDecals++) and names it
     * "Group_<index>"; appends the group to mDecalGroups and maps its index into the splat-index lookup lane.
     */
    CDecalGroup* LoadDecalGroup(CDecalGroup* group) override;

    /**
     * Removes one decal-group mapping, erases the group from manager storage,
     * then deletes the group object.
     */
    std::int32_t DestroyDecalGroup(CDecalGroup* group) override;

    /**
     * `mSplats.size()`.
     */
    [[nodiscard]] std::int32_t GetSplatCount() const override;

    /**
     * `mSplats[index]`, unchecked.
     */
    [[nodiscard]] CWldSplat* GetSplat(std::int32_t index) const override;

    /**
     * Creates one splat, applies type/name/transform defaults, refreshes the
     * splat runtime state, and reports success.
     */
    bool NewSplatAt(const moho::math::Vector3f& position, EWldTerrainDecalType type, const fa::string& name) override;

    /**
     * Moves one existing decal pointer to the end of the active decal vector
     * and reindexes after the move.
     */
    void AddSplat(CWldTerrainDecal* decal) override;

    /**
     * Finds one decal in `mDecals`, moves it to the front while preserving
     * relative order of earlier entries, then reindexes the decal lane.
     */
    void MoveDecalToFront(CWldTerrainDecal* decal) override;

    /**
     * Finds one decal in `mDecals`, swaps it with the next entry when it is
     * not the last element, then reindexes when the decal exists.
     */
    void MoveDecalTowardBack(CWldTerrainDecal* decal) override;

    /**
     * Finds one decal in `mDecals`, swaps it with the previous entry when it
     * is not the first element, then reindexes when a swap is applied.
     */
    void MoveDecalTowardFront(CWldTerrainDecal* decal) override;

    /**
     * Materializes one sync packet's worth of sim-authored decals. Splat records become `CWldSplat` overlays; the rest
     * resolve their type name against `CWldTerrainDecal::sTypeDesc` and become plain terrain decals.
     */
    void AddDecals(const fa::vector<SDecalInfo>& decals) override;

    /**
     * Scans all active decals for each requested runtime handle and marks
     * matching decals for deferred removal. Added in our engine implementation: a handle no decal has ends the splat
     * that has it, when that splat has no end tick of its own.
     */
    void RemoveDecals(const fa::vector<std::uint32_t>& decalHandles) override;

    /**
     * Fades scheduled decals/splats toward zero alpha and erases fully faded
     * entries from manager storage.
     */
    void ProcessRemovals(std::int32_t tick) override;

    /**
     * Collects one camera-visible entity lane from the manager spatial-db
     * registration and sorts the collected pointer range.
     */
    std::int32_t
    EntitiesInView(GeomCamera3* camera, scfa::fastvector<CWldTerrainDecal*>& entities, bool ignoreDecalLod) override;

    /**
     * Collects one camera-visible prop lane from the manager spatial-db
     * registration and sorts the collected pointer range.
     */
    std::int32_t
    PropsInView(GeomCamera3* camera, scfa::fastvector<CWldTerrainDecal*>& props, bool ignoreDecalLod) override;

    void MarkPendingChanges() override;

    /**
     * Returns whether this manager has pending decal/splat changes since the flag was last cleared elsewhere (e.g.
     * `AddDecals`/`RemoveDecals`/ `ProcessRemovals` setting `mDidSomething`).
     */
    [[nodiscard]] bool HasPendingChanges() const override;

    /**
     * Clears the pending-changes flag. The viewport render loop dispatches it once per frame after every world view has
     * consumed the decal set (WRenViewport::Render).
     */
    void ClearPendingChanges() override;

    /**
     * Added in our engine implementation (replay timeline): at once, with no fade, for a sim that
     * replaces the last one.
     */
    void RemoveAllDecals();

    /**
     * Added in our engine implementation (ren_SplatStack): drops the splat just added when its middle already lies
     * under that many drawn splats, handing its remove tick to the longest-lasting of them; true when it was dropped.
     */
    bool KeepStackedSplat(std::int32_t removeTick, std::int32_t fidelity, std::int32_t army, const fa::string& texture);

    /**
     * Initializes decal vectors, keyed lookup sentinels, and embedded spatial
     * db storage for the owning terrain map.
     */
    explicit CDecalManager(IWldTerrainRes* terrainRes);

    /**
     * Class-static allocating factory: reserves sizeof(CDecalManager) via the global throwing operator new, and on a
     * non-null block constructs one CDecalManager owned by `terrainRes`.
     */
    static CDecalManager* Create(IWldTerrainRes* terrainRes);

    /**
     * Refreshes each decal's `mVecIndex` lane to match the current `mDecals`
     * vector order.
     */
    void Reindex();

    /**
     * Allocates one `CWldSplat`, initializes it with this manager's spatial-db
     * owner and terrain resource, then appends it to `mSplats`.
     */
    [[nodiscard]] CWldSplat* NewSplat();

    /**
     * Rebuilds the 10-entry decal-area decile histogram (mLodThresholds): dedups every decal's scale-area (mScale.z *
     * mScale.x) through a set, collecting the distinct areas in first-seen order.
     */
    void RebuildLodHistogram();

  public:
    std::uint32_t mDecalCount;
    std::uint32_t mNumDecals;
    fa::vector<CWldTerrainDecal*> mDecals;
    fa::map<std::uint32_t, CWldTerrainDecal*> mDecalGroupLookupByDecalIndex;
    fa::vector<CDecalGroup*> mDecalGroups;
    fa::map<std::uint32_t, CDecalGroup*> mDecalGroupLookupBySplatIndex;
    fa::vector<CWldSplat*> mSplats;
    SpatialDB<CWldTerrainDecal> mSpatialDb; // the database ctor
    IWldTerrainRes* mWldTerrain;
    float mLodThresholds[10]; // decal-area decile LOD histogram
    std::uint8_t mDidSomething;

  private:
    /**
     * Added in our engine implementation: the splats are in mStackGrid while `ren_SplatStack` is on.
     */
    void UpdateStackGrid();

    SplatStackGrid mStackGrid;
    bool mStackGridOn = false;
  };
} // namespace moho
