// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/mesh/MeshPrivate.h"

#include "moho/mesh/TeamColourMask.h"
#include "scfa/gal/LongFrameLog.h"
#include "scfa/gal/RenderProfiler.h"

namespace moho
{
  float ren_MeshDissolve = 20.0f;
  float ren_MeshDissolveCutoff = 0.2f;

  /**
   * Copies one whole 4x4 transform, element by element, and returns the destination. MSVC emitted the `VMatrix4` copy
   * assignment out of line for the two batch-fill call sites (`HardwareMeshBatch::FillBatch`).
   */
  VMatrix4* CopyTransform4x4(
    VMatrix4* const destination,
    const VMatrix4& source
  )
  {
    for (std::size_t row = 0; row < 4; ++row) {
      destination->r[row].x = source.r[row].x;
      destination->r[row].y = source.r[row].y;
      destination->r[row].z = source.r[row].z;
      destination->r[row].w = source.r[row].w;
    }

    return destination;
  }

  // Two dead reach-in lanes and their view structs used to live here. They are
  // `CUIWorldMesh` accessors, not free functions over an offset struct, and they now
  // live there as `GetWorldSphere` / `GetWorldBounds` against real
  // `moho::math::Sphere3f` and `moho::math::AxisAlignedBox3f` (spatial locality
  // agrees: both predict `moho/ui/CUIWorldMesh.cpp`). The sphere/bounds view structs
  // they copied into were stand-ins for those same moho::math types.
  //
  // Nothing in the tree referenced any of the three -- each was counted with
  // `grep -rc` across `src`, and all three report `xrefs_total: 0` with no code,
  // data.

  // The shard/map/database types that used to be defined here now live in
  // moho/mesh/SpatialDb.h, so the owners that embed a SpatialDB<T> by value
  // can see its layout. Their bodies stay in this file.
} // namespace moho

namespace
{

  [[nodiscard]] std::uintptr_t PointerOrderKey(
    const void* const ptr
  ) noexcept
  {
    return reinterpret_cast<std::uintptr_t>(ptr);
  }

  void AssignMaterialTextureSheet(
    std::shared_ptr<moho::ID3DTextureSheet>& destination,
    const fa::string& textureName,
    moho::CResourceWatcher* const resourceWatcher
  )
  {
    // An empty path skips the lookup entirely -- the field keeps whatever it
    // already held.
    if (textureName.empty()) {
      return;
    }

    moho::CD3DDevice* const device = moho::D3D_GetDevice();
    if (device == nullptr) {
      return;
    }

    moho::ID3DDeviceResources* const resources = device->GetResources();
    if (resources == nullptr) {
      return;
    }

    moho::ID3DDeviceResources::TextureResourceHandle texture{};
    resources->GetTexture(texture, textureName.c_str(), resourceWatcher, true);
    destination = texture;
  }
} // namespace

namespace moho
{

  MeshMaterial::MeshMaterial()
    : mShaderAnnotation()
    , mAlbedoSheet()
    , mNormalsSheet()
    , mSpecularSheet()
    , mLookupSheet()
    , mSecondarySheet()
    , mEnvironmentSheet()
    , mShaderIndex(-1)
    , mCartographicTechnique()
    , mDepthTechnique()
    , mCartographicTechniqueResolved(false)
    , mDepthTechniqueResolved(false)
  {}

  MeshMaterial::~MeshMaterial()
  {
    mDepthTechnique.tidy(true, 0U);
    mCartographicTechnique.tidy(true, 0U);
    mEnvironmentSheet.reset();
    mSecondarySheet.reset();
    mLookupSheet.reset();
    mSpecularSheet.reset();
    mNormalsSheet.reset();
    mAlbedoSheet.reset();
    mShaderAnnotation.tidy(true, 0U);
  }

  /**
   * Copies annotation/texture-sheet handles and runtime tags from one material.
   */
  MeshMaterial& MeshMaterial::operator=(
    const MeshMaterial& rhs
  )
  {
    if (this == &rhs) {
      return *this;
    }

    mShaderAnnotation.assign_owned(rhs.mShaderAnnotation.view());
    mAlbedoSheet = rhs.mAlbedoSheet;
    mNormalsSheet = rhs.mNormalsSheet;
    mSpecularSheet = rhs.mSpecularSheet;
    mLookupSheet = rhs.mLookupSheet;
    mSecondarySheet = rhs.mSecondarySheet;
    mEnvironmentSheet = rhs.mEnvironmentSheet;
    mShaderIndex = rhs.mShaderIndex;
    mCartographicTechnique.assign_owned(rhs.mCartographicTechnique.view());
    mDepthTechnique.assign_owned(rhs.mDepthTechnique.view());
    mCartographicTechniqueResolved = rhs.mCartographicTechniqueResolved;
    mDepthTechniqueResolved = rhs.mDepthTechniqueResolved;
    return *this;
  }

  /**
   * Builds one material from one mesh LOD blueprint descriptor.
   */
  std::shared_ptr<MeshMaterial> MeshMaterial::Create(
    const RMeshBlueprintLOD& blueprintLod,
    CResourceWatcher* const resourceWatcher
  )
  {
    return Create(
      blueprintLod.mShaderName,
      blueprintLod.mAlbedoName,
      blueprintLod.mNormalsName,
      blueprintLod.mSpecularName,
      blueprintLod.mLookupName,
      blueprintLod.mSecondaryName,
      resourceWatcher
    );
  }

  /**
   * Creates one mesh material and resolves per-texture sheet handles from paths.
   */
  std::shared_ptr<MeshMaterial> MeshMaterial::Create(
    const fa::string& shaderName,
    const fa::string& albedoName,
    const fa::string& normalsName,
    const fa::string& specularName,
    const fa::string& lookupName,
    const fa::string& secondaryName,
    CResourceWatcher* const resourceWatcher
  )
  {
    std::shared_ptr<MeshMaterial> material(new MeshMaterial());
    const fa::string resolvedShaderName = ResolveShaderAnnotationName(shaderName);
    material->mShaderAnnotation.assign_owned(resolvedShaderName.view());
    AssignMaterialTextureSheet(material->mAlbedoSheet, albedoName, resourceWatcher);
    AssignMaterialTextureSheet(material->mNormalsSheet, normalsName, resourceWatcher);
    AssignMaterialTextureSheet(material->mSpecularSheet, specularName, resourceWatcher);
    AssignMaterialTextureSheet(material->mLookupSheet, lookupName, resourceWatcher);
    AssignMaterialTextureSheet(material->mSecondarySheet, secondaryName, resourceWatcher);

    // Pump the sound engine after the texture loads above, so a long material
    // build cannot starve audio. MSVC inlined this: gate on
    // `snd_ExtraDoWorkCalls`, i.e. fire only when elapsed > 100ms. That is
    // exactly SND_FrameExtraDoWorkTick, so the source line is the call to it.
    SND_FrameExtraDoWorkTick();

    return material;
  }

  /**
   * Initializes one empty runtime LOD lane with default cutoff/material state
   * and null shared-resource handles.
   */
  MeshLOD::MeshLOD()
    : useDissolve(0)
    , cutoff(1000.0f)
    , mat()
    , previousResource()
    , res()
    , scrolling(0)
    , occlude(0)
    , silhouette(0)
    , lodBlueprintCopy()
    , staticBatch()
    , dynamicBatch()
  {}

  /**
   * Initializes one runtime LOD from blueprint/material/resource fallback state.
   */
  MeshLOD::MeshLOD(
    const RMeshBlueprintLOD& blueprintLod,
    const std::shared_ptr<RScmResource> previousResourceArg,
    const std::shared_ptr<MeshMaterial> materialArg,
    CResourceWatcher* const ownerWatcher
  )
    : useDissolve(0)
    , cutoff(1000.0f)
    , mat()
    , previousResource()
    , res()
    , scrolling(0)
    , occlude(0)
    , silhouette(0)
    , lodBlueprintCopy()
    , staticBatch()
    , dynamicBatch()
  {
    Load(blueprintLod, previousResourceArg, materialArg, ownerWatcher);
  }

  /**
   * Initializes one runtime LOD from already-resolved resource/material
   * pointers and clears batch/runtime flag lanes.
   */
  MeshLOD::MeshLOD(
    const std::shared_ptr<RScmResource> resourceArg,
    const std::shared_ptr<MeshMaterial> materialArg
  )
    : useDissolve(0)
    , cutoff(1000.0f)
    , mat()
    , previousResource()
    , res(resourceArg)
    , scrolling(0)
    , occlude(0)
    , silhouette(0)
    , lodBlueprintCopy()
    , staticBatch()
    , dynamicBatch()
  {
    if (materialArg) {
      mat = *materialArg;
      return;
    }

    MeshMaterial defaultMaterial;
    mat = defaultMaterial;
  }

  /**
   * Releases loaded resource/material state for this LOD.
   */
  void MeshLOD::Clear()
  {
    autoLevels.reset();
    comingLevels.reset();
    autoLevelsTried = false;
    teamColourLod = nullptr;
    res.reset();
    lodBlueprintCopy.reset();
    mat = MeshMaterial();
    ResetBatches();
    cutoff = 1000.0f;
  }

  /**
   * Clears cached batch handles for this LOD.
   */
  void MeshLOD::ResetBatches()
  {
    staticBatch.reset();
    dynamicBatch.reset();
  }
  namespace
  {
    /**
     * Shared lazy-init factory behind MeshLOD::GetStaticBatch/GetSkinnedBatch. Allocates and initializes one
     * GPU-instanced HardwareMeshBatch for a LOD, but only when the LOD has a current mesh resource.
     */
    MeshBatch* BuildHardwareMeshBatchForLod(
      const bool remapToReferenceResource,
      MeshLOD* const lod,
      std::shared_ptr<RScmResource> referenceResource,
      std::shared_ptr<RScmResource> currentResource
    )
    {
      // Gate: need a LOD, a
      // current resource, and — for remapped batches — a reference resource.
      if (lod == nullptr || !currentResource || (remapToReferenceResource && !referenceResource)) {
        return nullptr;
      }

      // Instancing capability gate: with no hardware instancing the LOD keeps a
      // null cached batch and falls back to the non-batched draw path.
      if (!scfa::gal::MeshInstancingEnabled()) {
        return nullptr;
      }

      return new HardwareMeshBatch(lod, remapToReferenceResource, referenceResource, currentResource);
    }
  } // namespace

  /**
   * Lazily builds and caches this LOD's static (non-remapped) hardware mesh batch, then returns a retained copy in
   * `outBatch`. The reference resource is the LOD's `previousResource`, the current resource is `res`.
   */
  std::shared_ptr<MeshBatch>& MeshLOD::GetStaticBatch(
    std::shared_ptr<MeshBatch>& outBatch
  )
  {
    if (!staticBatch) {
      MeshBatch* const built = BuildHardwareMeshBatchForLod(false, this, previousResource, res);
      staticBatch.reset(built);
    }
    outBatch = staticBatch;
    return outBatch;
  }

  /**
   * Lazily builds and caches this LOD's skinned (bone-remapped) hardware mesh batch, then returns a retained copy in
   * `outBatch`. Identical to GetStaticBatch except the reference-resource bone remap is enabled.
   */
  std::shared_ptr<MeshBatch>& MeshLOD::GetSkinnedBatch(
    std::shared_ptr<MeshBatch>& outBatch
  )
  {
    if (!dynamicBatch) {
      MeshBatch* const built = BuildHardwareMeshBatchForLod(true, this, previousResource, res);
      dynamicBatch.reset(built);
    }
    outBatch = dynamicBatch;
    return outBatch;
  }

  const autolod::LevelSet* MeshLOD::AutoLevels()
  {
    if (!autoLevelsTried) {
      autoLevelsTried = true;
      const SScmFile* const file = res ? res->mFile.get() : nullptr;
      if (file != nullptr) {
        comingLevels = autolod::GenerateInBackground(
          scm_file::GetVertices(*file),
          file->mVertexCount,
          scm_file::GetIndices(*file),
          file->mIndexCount,
          autolod::Options{}
        );
      }
    } else if (comingLevels != nullptr) {
      autolod::TendBackground();
      if (comingLevels->ready.load(std::memory_order_acquire)) {
        if (!comingLevels->levels.levels.empty()) {
          autoLevels = std::shared_ptr<const autolod::LevelSet>(comingLevels, &comingLevels->levels);
          // Batches made before hold only the model's own indices.
          ResetBatches();
        }
        comingLevels.reset();
      }
    }
    return autoLevels.get();
  }

  /**
   * Stores one LOD cutoff distance threshold.
   */
  void MeshLOD::SetCutoff(
    const float cutoffValue
  )
  {
    cutoff = cutoffValue;
  }

  /**
   * Reloads model/material resources from one blueprint LOD entry.
   */
  void MeshLOD::Load(
    const RMeshBlueprintLOD& blueprintLod,
    const std::shared_ptr<RScmResource> previousResourceArg,
    const std::shared_ptr<MeshMaterial> materialArg,
    CResourceWatcher* const ownerWatcher
  )
  {
    const scfa::gal::FramePartScope part(scfa::gal::FramePart::ModelLoad); // Added in our engine implementation
    Clear();

    lodBlueprintCopy.reset(new RMeshBlueprintLOD(blueprintLod));
    // The LOD's model path goes straight through the shared `GetModel` resource
    // lane; there is no local caching or empty-path guard.
    res = GetModel(blueprintLod.mMeshName.c_str(), ownerWatcher);
    previousResource = previousResourceArg ? previousResourceArg : res;
    cutoff = blueprintLod.mLodCutoff;
    scrolling = blueprintLod.mScrolling;
    occlude = blueprintLod.mOcclude;
    silhouette = blueprintLod.mSilhouette;

    if (materialArg) {
      mat = *materialArg;
    } else {
      const std::shared_ptr<MeshMaterial> createdMaterial = MeshMaterial::Create(blueprintLod, ownerWatcher);
      if (createdMaterial) {
        mat = *createdMaterial;
      }
    }
  }

  MeshLOD::~MeshLOD()
  {
    Clear();
  }

  /**
   * Initializes base mesh lanes and clears resource/material/LOD ownership.
   */
  Mesh::Mesh()
    : bp(nullptr)
    , material()
    , unk2C(0)
    , lods()
    , unk3C(0)
  {}

  Mesh::Mesh(
    const RMeshBlueprint* const blueprint,
    const std::shared_ptr<MeshMaterial> materialArg
  )
    : Mesh()
  {
    Load(blueprint, materialArg);
  }

  /**
   * Initializes one mesh with a pre-resolved resource/material LOD lane.
   */
  Mesh::Mesh(
    const std::shared_ptr<RScmResource> resourceArg,
    const std::shared_ptr<MeshMaterial> materialArg
  )
    : Mesh()
  {
    (void)CreateLOD(resourceArg, materialArg);
  }

  void Mesh::Clear()
  {
    for (MeshLOD* lod : lods) {
      delete lod;
    }
    lods.clear();
    material.reset();
    bp = nullptr;
    isWreck = false;
    isTree = false;
  }

  /**
   * Resets cached batch handles for every loaded LOD.
   */
  void Mesh::ResetBatches()
  {
    for (MeshLOD** it = lods.begin(); it && it != lods.end(); ++it) {
      if (*it) {
        (*it)->ResetBatches();
      }
    }
  }

  Mesh::~Mesh()
  {
    Clear();
  }

  namespace
  {
    [[nodiscard]] const ID3DTextureSheet* MaskSheet(
      const MeshLOD& lod,
      const teamcolour::MaskTexture which
    )
    {
      return (which == teamcolour::MaskTexture::Albedo ? lod.mat.mAlbedoSheet : lod.mat.mSpecularSheet).get();
    }

    [[nodiscard]] teamcolour::Mask ReadSheetMask(
      const ID3DTextureSheet* const sheet
    )
    {
      const auto* const texture = dynamic_cast<const RD3DTextureResource*>(sheet);
      if (texture == nullptr) {
        return teamcolour::Mask::Unknown;
      }
      const scfa::MemBuffer<const char> file = texture->FileBytes();
      if (file.mBegin == nullptr) {
        return teamcolour::Mask::Unknown;
      }
      return teamcolour::ReadMask(std::as_bytes(std::span(file.mBegin, file.mEnd)));
    }

    /**
     * Added in our engine implementation (ren_FarTeamColour): finds the LODs whose texture lost the team colour that
     * the nearest LOD has. The far textures are small and read first; the nearest one's only when one of them is empty.
     */
    void LinkTeamColourLods(
      const fa::vector<MeshLOD*>& lods
    )
    {
      if (lods.size() < 2U || lods.front() == nullptr) {
        return;
      }
      const MeshLOD& nearest = *lods.front();
      const std::string_view shader = nearest.mat.mShaderAnnotation.view();
      const teamcolour::MaskTexture which = teamcolour::ShaderMaskTexture(shader);
      if (which == teamcolour::MaskTexture::None) {
        return;
      }
      teamcolour::Mask nearestMask = teamcolour::Mask::Unknown;
      bool nearestRead = false;
      const MeshLOD* painted = &nearest;
      for (MeshLOD** it = lods.begin() + 1; it != lods.end(); ++it) {
        MeshLOD* const lod = *it;
        if (
          lod == nullptr || lod->mat.mShaderAnnotation.view() != shader ||
          MaskSheet(*lod, which) == MaskSheet(nearest, which)
        ) {
          continue;
        }
        if (ReadSheetMask(MaskSheet(*lod, which)) != teamcolour::Mask::Empty) {
          painted = lod;
          continue;
        }
        if (!nearestRead) {
          nearestRead = true;
          nearestMask = ReadSheetMask(MaskSheet(nearest, which));
        }
        if (nearestMask != teamcolour::Mask::Painted) {
          return; // the unit has no team colour at any distance
        }
        lod->teamColourLod = painted;
      }
    }
  } // namespace

  void Mesh::Load(
    const RMeshBlueprint* const blueprint,
    const std::shared_ptr<MeshMaterial> materialArg
  )
  {
    Clear();
    bp = blueprint;
    material = materialArg;

    if (!bp) {
      return;
    }

    const RMeshBlueprintLOD* const begin = bp->mLods.begin();
    if (!begin) {
      return;
    }

    for (const RMeshBlueprintLOD* lod = begin; lod != bp->mLods.end(); ++lod) {
      CreateLOD(*lod, materialArg);
      isWreck = isWreck || autolod::IsWreckModel(lod->mShaderName.c_str(), bp->mBlueprintId.c_str());
    }

    isTree = !isWreck && fartrees::IsTreeModel(bp->mBlueprintId.c_str());

    if (!lods.empty() && lods.back()) {
      lods.back()->useDissolve = 1;
    }
    if (!isWreck && !materialArg) {
      LinkTeamColourLods(lods);
    }
  }

  MeshLOD* Mesh::CreateLOD(
    const RMeshBlueprintLOD& blueprintLod,
    const std::shared_ptr<MeshMaterial> materialArg
  )
  {
    std::shared_ptr<RScmResource> previousResource;
    if (!lods.empty() && lods.front()) {
      previousResource = lods.front()->res;
    }

    MeshLOD* const lod = new MeshLOD(blueprintLod, previousResource, materialArg, this);
    lods.push_back(lod);
    return lod;
  }

  /**
   * Adds one direct resource/material-backed mesh LOD entry.
   */
  MeshLOD* Mesh::CreateLOD(
    const std::shared_ptr<RScmResource> resourceArg,
    const std::shared_ptr<MeshMaterial> materialArg
  )
  {
    MeshLOD* const lod = new MeshLOD(resourceArg, materialArg);
    lods.push_back(lod);
    return lod;
  }

  /**
   * Returns the mesh blueprint sort-order lane when present, else `0.0f`.
   */
  float Mesh::GetSortOrder() const
  {
    return bp != nullptr ? bp->mSortOrder : 0.0f;
  }

  std::shared_ptr<RScmResource> Mesh::GetResource(
    const std::int32_t /*lodIndex*/
  ) const
  {
    MeshLOD* const* const begin = lods.begin();
    if (!begin || begin == lods.end() || !*begin) {
      return {};
    }

    return (*begin)->res;
  }

  /**
   * Walks mesh LODs in order and returns the first lane accepted by cutoff
   * and dissolve rules for the supplied distance.
   */
  const MeshLOD* Mesh::ComputeLOD(
    const float distance
  ) const
  {
    MeshLOD* const* const begin = lods.begin();
    if (begin == nullptr) {
      return nullptr;
    }

    MeshLOD* const* const end = lods.end();
    if (begin == end) {
      return nullptr;
    }

    for (MeshLOD* const* it = begin; it != end; ++it) {
      const MeshLOD* const lod = *it;
      if (lod == nullptr) {
        continue;
      }

      const float cutoff = lod->cutoff;
      if (cutoff <= 0.0f) {
        return lod;
      }

      if (lod->useDissolve != 0u) {
        if (distance <= (cutoff + ren_MeshDissolve)) {
          return lod;
        }
        return nullptr;
      }

      if (distance <= cutoff) {
        return lod;
      }
    }

    return nullptr;
  }

  /**
   * Returns the cutoff value from the last loaded mesh LOD, or zero when no
   * LODs are available.
   */
  float Mesh::GetMaxCutoff() const
  {
    MeshLOD* const* const begin = lods.begin();
    if (begin == nullptr) {
      return 0.0f;
    }

    MeshLOD* const* const end = lods.end();
    if (begin == end) {
      return 0.0f;
    }

    const MeshLOD* const lastLod = *(end - 1);
    return lastLod != nullptr ? lastLod->cutoff : 0.0f;
  }

  void Mesh::OnResourceChanged(
    const scfa::StrArg /*resourcePath*/
  )
  {
    // Binary path may resync global resource manager before reloading watched assets.
    Load(bp, material);
  }

  MeshKey::MeshKey(
    const RMeshBlueprint* const blueprint,
    const std::shared_ptr<MeshMaterial> meshMaterial
  )
    : blueprint(blueprint)
    , meshMaterial(meshMaterial)
  {}

  MeshKey::MeshKey(
    const MeshKey& rhs
  )
    : blueprint(rhs.blueprint)
    , meshMaterial(rhs.meshMaterial)
  {}

  MeshKey::~MeshKey() = default;

  bool MeshKey::Equals(
    const MeshKey& rhs
  ) const noexcept
  {
    return !LessThan(rhs) && !rhs.LessThan(*this);
  }

  /**
   * No standalone binary address: this trivial two-field comparison is compiler-inlined at every call site. Orders keys
   * lexicographically by (blueprint pointer, material object pointer).
   */
  bool MeshKey::LessThan(
    const MeshKey& rhs
  ) const noexcept
  {
    const std::uintptr_t lhsBlueprint = PointerOrderKey(blueprint);
    const std::uintptr_t rhsBlueprint = PointerOrderKey(rhs.blueprint);
    if (lhsBlueprint < rhsBlueprint) {
      return true;
    }
    if (lhsBlueprint > rhsBlueprint) {
      return false;
    }

    return PointerOrderKey(meshMaterial.get()) < PointerOrderKey(rhs.meshMaterial.get());
  }
  namespace
  {
    /**
     * `moho::RefCountedCache<MeshKey,Mesh>::Deleter` (address block on
     * `ConstructSharedMeshWithCacheEvictingDeleter`, Mesh.h). Erases the mesh's
     * cache-tree entry the moment its last strong reference drops, then
     * destroys the mesh itself through its own virtual destructor -- matching
     * `dispose()`'s real two-step body: `erase_node` on the tree, then `Mesh`'s
     * own scalar deleting destructor.
     */
    struct MeshCacheEvictingDeleter
    {
      MeshRendererMeshCacheTree* tree;
      MeshKey key;

      void operator()(
        Mesh* const mesh
      ) const
      {
        if (tree != nullptr) {
          tree->erase(key);
        }
        delete mesh;
      }
    };
  } // namespace

  void ConstructSharedMeshWithCacheEvictingDeleter(
    std::shared_ptr<Mesh>& out,
    Mesh* const raw,
    MeshRendererMeshCacheTree& tree,
    const MeshKey& key
  )
  {
    out.reset(raw, MeshCacheEvictingDeleter{&tree, key});
  }
} // namespace moho
