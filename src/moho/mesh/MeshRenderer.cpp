// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/mesh/MeshPrivate.h"

#include <string_view>

#include "scfa/gal/Device.hpp"
#include "scfa/gal/PipelineDefer.h"
#include "scfa/gal/RenderTarget.hpp"
#include "scfa/gal/RenderTargetContext.hpp"
#include "scfa/gal/RenderProfiler.h"
#include "moho/console/CConCommand.h"
#include "moho/mesh/MeshDepthFirst.h"
#include "moho/render/HiddenUnitsShader.h"
#include "moho/render/ShadowCascadeFit.h"
#include "moho/render/lights/LightBinding.h"
#include "moho/render/lighting/ModernLighting.h"

namespace moho
{

  class IWldTerrainRes;

  /**
   * Active render-time terrain resource accessor (defined in WxRuntimeTypes.cpp)
   * — returns `sWldMap->mTerrainRes` or nullptr when no map/terrain.
   */
  [[nodiscard]] IWldTerrainRes* REN_GetTerrainRes();

  /**
   * Mesh-pass inclusion flags read by MeshRenderer::Batch.
   */
  bool ren_MeshSkinned = true;
  bool ren_MeshStatic = true;

  /**
   * Shadow depth bias read by MeshRenderer::ConfigureShader's shadow lane.
   */
  float ren_ShadowBias = 0.005f;

  ShadowCasterRegion gShadowCasterRegion{};

  /**
   * Changed in our engine implementation: `ren_MeshParallelInterp`. MeshRenderer::Batch places every
   * gathered mesh between ticks (MeshInstance::UpdateInterpolatedFields: position, orientation, pose
   * blend, bounds) on the user worker pool before its serial walk, whose own calls then find the
   * work done. Each instance writes only its own fields and pose, and the result doesn't depend on
   * the order.
   */
  bool ren_MeshParallelInterp = true;
  /**
   * Added in our engine implementation: `ren_MeshAutoLod`. A model seen from far enough is drawn with
   * fewer of its own triangles: the coarsest generated level (MeshAutoLod.h) whose surface is within
   * `ren_MeshAutoLodPixels` pixels of the model's. The LOD the blueprint picks, with its textures, stays.
   */
  bool ren_MeshAutoLod = false;
  float ren_MeshAutoLodPixels = 1.0f;
  /**
   * Added in our engine implementation: `ren_WreckLod`. A wreck has no strategic icon to take its place, so past its
   * blueprint's last cutoff it stays, until it is under `ren_WreckLodPixels` pixels across. At every distance it is
   * drawn with the coarser levels `ren_MeshAutoLod` gives other models.
   */
  bool ren_WreckLod = true;
  float ren_WreckLodPixels = 1.0f;
  /**
   * Added in our engine implementation: `ren_FarTeamColour`. A unit whose far LOD has a texture without team colour is
   * drawn with its nearer LOD there (MeshLOD::teamColourLod), so it doesn't lose its colour when the camera zooms out.
   */
  bool ren_FarTeamColour = true;
  /**
   * Added in our engine implementation: `ren_MeshParallelBucket`. What MeshRenderer::Batch decides for each
   * gathered mesh alone (its place between ticks, detail level, fade, the frustum and shadow-caster tests) runs
   * on the user worker pool; the buckets are then filled in the gathered order, as the serial walk fills them.
   */
  bool ren_MeshParallelBucket = true;
  TConVar<bool> gTConVar_ren_MeshParallelBucket(
    "ren_MeshParallelBucket",
    "Decide each gathered mesh's detail level, fade and visibility on worker threads (1, the default), or one by one "
    "on the render thread (0). Needs user_Workers other than 0.",
    &ren_MeshParallelBucket
  );
  TConVar<bool> gTConVar_ren_MeshAutoLod(
    "ren_MeshAutoLod",
    "Draw far models with coarser triangle lists made from their own triangles (1), or always all of them (0, the "
    "default).",
    &ren_MeshAutoLod
  );
  TConVar<float> gTConVar_ren_MeshAutoLodPixels(
    "ren_MeshAutoLodPixels",
    "With ren_MeshAutoLod: how many pixels a coarser model's surface may be from the original's (default 1).",
    &ren_MeshAutoLodPixels
  );

  TConVar<bool> gTConVar_ren_FarTeamColour(
    "ren_FarTeamColour",
    "Keep a unit's near model where its far one has no team colour, as the Mantis's (1, the default), or draw the far "
    "model (0).",
    &ren_FarTeamColour
  );
  TConVar<bool> gTConVar_ren_WreckLod(
    "ren_WreckLod",
    "Draw wrecks for as long as they can be seen, with fewer triangles the smaller they are (1, the default), or drop "
    "them at their blueprint's distance (0).",
    &ren_WreckLod
  );
  TConVar<float> gTConVar_ren_WreckLodPixels(
    "ren_WreckLodPixels",
    "With ren_WreckLod: a wreck past its blueprint's distance is left out when it is fewer pixels across (default 1).",
    &ren_WreckLodPixels
  );

  TConVar<bool> gTConVar_ren_MeshParallelInterp(
    "ren_MeshParallelInterp",
    "Place the meshes a pass gathers between ticks on worker threads (1, the default), or one by one in the pass (0).",
    &ren_MeshParallelInterp
  );
} // namespace moho

namespace
{

  // The mesh-cache tree is
  // `fa::map<MeshKey, boost::weak_ptr<Mesh>, MeshKeyLess>` (Mesh.h). Its
  // storage lifecycle - header sentinel allocation, buy_node,
  // insert_unique/insert_at/link_and_rebalance, rb_decrement,
  // lower_bound_node/find_node, and the full tidy that frees every node plus
  // the header - is the container's own ctor / dtor. The hand-rolled copies
  // that used to live here re-implemented all of that a second time over the
  // same nodes, so they are gone; call sites use the map's own API
  // (FindOrCreateMesh, below).

  // The mesh-batch bucket tree is
  // `fa::map<MeshBatchKey, fa::vector<MeshInstance*>, MeshBatchKeyLess>`
  // (MeshBatchKey.h). Its storage lifecycle - header sentinel allocation, the
  // recursive payload teardown plus header relink and the full tidy that frees
  // the header too - is the container's own ctor / `clear()` / dtor, and
  // `fa::vector` owns the bucket payload's growth and release. The hand-rolled
  // copies that used to live here re-implemented all of that a second time over
  // the same nodes, so they are gone; call sites use the container operations
  // directly.

  /**
   * Drops every live instance's cached LOD batches -- the loop `Reset` and `Shutdown` both carry inline: walk the ring,
   * downcast each node to its `MeshInstance` (`node - 4`, the base's offset).
   */
  void ResetInstanceBatches(
    moho::TDatList<moho::MeshInstance, void>& instances
  ) noexcept
  {
    for (moho::MeshInstance* const instance : instances.owners()) {
      if (moho::Mesh* const mesh = instance->mesh.get(); mesh != nullptr) {
        for (moho::MeshLOD* const lod : mesh->lods) {
          lod->ResetBatches();
        }
      }
    }
  }
} // namespace

namespace moho
{
  namespace
  {
    MeshRenderer* gMeshRendererInstance = nullptr;

    /**
     * Added in our engine implementation (water bodies): the level the next mirrored passes
     * reflect at, when set.
     */
    bool sMirrorElevationSet = false;
    float sMirrorElevation = 0.0f;
  } // namespace

  void MESH_SetMirrorElevation(
    const bool set,
    const float elevation
  ) noexcept
  {
    sMirrorElevationSet = set;
    sMirrorElevation = elevation;
  }

  MeshRenderer::MeshRenderer()
    : meshEnvironment()
    , meshCacheTree()
    , dissolveTex()
    , meshEnvironmentTex()
    , anisotropiclookupTex()
    , insectlookupTex()
    , instances()
    , instanceListSize(0)
    , deltaFrame(0.0f)
    , instanceListStateFlags(0)
    , meshes()
    , meshSpatialDb{}
  {
    // `meshCacheTree` and `meshes` both stand their own header sentinel up in
    // the map constructor.

    // Without it the shard vector is never brought to a consistent empty state
    // and the first CollectAllInVolume of the first world-view frame walks from
    // a null begin to a garbage end.

    gMeshRendererInstance = this;
  }

  MeshRenderer::~MeshRenderer()
  {
    Reset();
    // `meshes` frees its nodes and header sentinel right here, inline, before
    // the instance-list unlink below. Real, automatic here via implicit member
    // destruction (meshSpatialDb is the last-declared member with a destructor,
    // meshes the next).
    //
    // `meshCacheTree` frees its own nodes and header sentinel LAST, right
    // before ~MeshEnvironment's inline string cleanup, AFTER all four texture
    // shared_ptr releases. Both trees are real typed `fa::map` members now, so
    // both teardowns are just implicit member destruction, meshes, ...,
    // insectlookupTex, anisotropiclookupTex, meshEnvironmentTex, dissolveTex,
    // meshCacheTree, meshEnvironment - no explicit call needed for either, and
    // none for meshCacheTree specifically fixes the ordering bug. `instances`
    // unlinks the same way, in its own destructor between `meshes` and the
    // textures.
    if (gMeshRendererInstance == this) {
      gMeshRendererInstance = nullptr;
    }
  }

  MeshRenderer* MeshRenderer::GetInstance()
  {
    if (!gMeshRendererInstance) {
      static MeshRenderer sMeshRenderer;
      gMeshRendererInstance = &sMeshRenderer;
    }

    return gMeshRendererInstance;
  }

  /**
   * Releases global sheet handles, clears per-instance LOD batches, and resets batch-bucket state.
   */
  void MeshRenderer::Reset()
  {
    dissolveTex.reset();
    meshEnvironmentTex.reset();
    anisotropiclookupTex.reset();
    insectlookupTex.reset();
    ResetInstanceBatches(instances);
    mOwnPass.clear();
    meshes.clear();

    // FAF: the default-pool buffers the hardware batches share go too; a
    // device reset needs every one of them released.
    HardwareMeshBatch::ReleaseSharedBuffers();
    lights::ReleaseBinding();
  }

  /**
   * Performs reset-time cleanup and detaches the intrusive instance-list sentinel.
   */
  void MeshRenderer::Shutdown()
  {
    dissolveTex.reset();
    meshEnvironmentTex.reset();
    anisotropiclookupTex.reset();
    insectlookupTex.reset();
    ResetInstanceBatches(instances);
    instances.ListUnlink();
    mOwnPass.clear();
    meshes.clear();

    // FAF: see Reset.
    HardwareMeshBatch::ReleaseSharedBuffers();
    lights::ReleaseBinding();
  }

  /**
   * Resizes renderer-owned mesh spatial-db storage for current map dimensions.
   */
  void MeshRenderer::UpdateMapSize(
    const std::int32_t width,
    const std::int32_t height
  )
  {
    meshSpatialDb.ResizeForMap(width, height);
  }

  /**
   * Looks up an existing cached mesh by (blueprint, material) key and, if its weak entry is still alive, locks and
   * returns it.
   */
  std::shared_ptr<Mesh> MeshRenderer::FindOrCreateMesh(
    const RMeshBlueprint* const blueprint,
    const std::shared_ptr<MeshMaterial> materialArg
  )
  {
    MeshKey key(blueprint, materialArg);
    if (std::weak_ptr<Mesh>* const found = meshCacheTree.try_get(key)) {
      if (std::shared_ptr<Mesh> locked = found->lock()) {
        return locked;
      }
    }

    const std::pair<MeshRendererMeshCacheTree::iterator, bool> result =
      meshCacheTree.insert({key, std::weak_ptr<Mesh>()});

    std::shared_ptr<Mesh> mesh;
    ConstructSharedMeshWithCacheEvictingDeleter(mesh, new Mesh(blueprint, materialArg), meshCacheTree, key);
    result.first->second = mesh;

    return mesh;
  }

  MeshInstance* MeshRenderer::CreateMeshInstance(
    const std::int32_t gameTick,
    const std::int32_t color,
    const RMeshBlueprint* const blueprint,
    const moho::math::Vector3f& scale,
    const bool isStaticPose,
    const std::shared_ptr<MeshMaterial> materialArg
  )
  {
    if (!blueprint) {
      return nullptr;
    }

    const RMeshBlueprintLOD* const lodBegin = blueprint->mLods.begin();
    if (!lodBegin || lodBegin == blueprint->mLods.end()) {
      return nullptr;
    }

    // The front LOD's model is resolved up front and the whole call is
    // abandoned when it does not load. Without this the renderer hands back an
    // instance whose mesh has a LOD but no resource, and
    // `UserEntity::CreateMeshInstance` faults on the null skeleton.
    if (!GetModel(lodBegin->mMeshName.c_str(), nullptr)) {
      return nullptr;
    }

    std::shared_ptr<Mesh> mesh = FindOrCreateMesh(blueprint, materialArg);
    return CreateMeshInstance(gameTick, color, scale, isStaticPose, mesh);
  }

  MeshInstance* MeshRenderer::CreateMeshInstance(
    const std::int32_t gameTick,
    const std::int32_t color,
    const moho::math::Vector3f& scale,
    const bool isStaticPose,
    const std::shared_ptr<Mesh> meshArg
  )
  {
    if (!meshArg) {
      return nullptr;
    }

    MeshInstance* const instance = new MeshInstance(scale, &meshSpatialDb, gameTick, color, isStaticPose, meshArg);
    instance->ListLinkBefore(&instances);
    return instance;
  }

  /**
   * Constructs a standalone one-LOD mesh from an already-resolved resource/material pair, applies the LOD cutoff
   * distance to that single LOD, then creates and links a mesh instance via the shared_ptr<Mesh> overload.
   */
  MeshInstance* MeshRenderer::CreateMeshInstance(
    const std::int32_t gameTick,
    const std::int32_t color,
    const std::shared_ptr<RScmResource> resource,
    const moho::math::Vector3f& scale,
    const bool isStaticPose,
    const std::shared_ptr<MeshMaterial> material,
    const float lodCutoff
  )
  {
    std::shared_ptr<Mesh> mesh(new Mesh(resource, material));
    mesh->lods.front()->SetCutoff(lodCutoff);
    return CreateMeshInstance(gameTick, color, scale, isStaticPose, mesh);
  }

  /**
   * Constructs the mesh-render shader-var set, registering every variable against the `"mesh"` effect file.
   */
  MeshShaderVarSet::MeshShaderVarSet()
  {
    RegisterShaderVar("anisotropicTexture", &anisotropicTexture, "mesh");
    RegisterShaderVar("insectTexture", &insectTexture, "mesh");
    RegisterShaderVar("dissolveTexture", &dissolveTexture, "mesh");
    RegisterShaderVar("time", &time, "mesh");
    RegisterShaderVar("mirrored", &mirrored, "mesh");
    RegisterShaderVar("lodBasis", &lodBasis, "mesh");
    RegisterShaderVar("viewMatrix", &viewMatrix, "mesh");
    RegisterShaderVar("projMatrix", &projMatrix, "mesh");
    RegisterShaderVar("terrainScale", &terrainScale, "mesh");
    RegisterShaderVar("lightMultiplier", &lightMultiplier, "mesh");
    RegisterShaderVar("sunDirection", &sunDirection, "mesh");
    RegisterShaderVar("sunDiffuse", &sunDiffuse, "mesh");
    RegisterShaderVar("sunAmbient", &sunAmbient, "mesh");
    RegisterShaderVar("shadowFill", &shadowFill, "mesh");
    RegisterShaderVar("surfaceElevation", &surfaceElevation, "mesh");
    RegisterShaderVar("abyssElevation", &abyssElevation, "mesh");
    RegisterShaderVar("minimumElevation", &minimumElevation, "mesh");
    RegisterShaderVar("maximumElevation", &maximumElevation, "mesh");
    RegisterShaderVar("waterRamp", &waterRamp, "mesh");
    RegisterShaderVar("shadowsEnabled", &shadowsEnabled, "mesh");
    RegisterShaderVar("shadowMatrix", &shadowMatrix, "mesh");
    RegisterShaderVar("shadowTexture", &shadowTexture, "mesh");
    RegisterShaderVar("shadowBias", &shadowBias, "mesh");
    RegisterShaderVar("shadowSize", &shadowSize, "mesh");
    RegisterShaderVar("shadowBlur", &shadowBlur, "mesh");
  }

  MeshShaderVarSet& GetMeshShaderVars()
  {
    static MeshShaderVarSet shaderVars{};
    return shaderVars;
  }
  namespace
  {

    // ---------------------------------------------------------------------------
    // Per-material mesh-texture shader-vars.
    //
    // Distinct from the 23-entry MeshShaderVarSet above, each installed by its
    // own CRT init thunk: register thunks (environmentTexture). Every thunk calls
    // `RegisterShaderVar(<name>, &global, "mesh")`, so all six register against
    // the "mesh" effect. The HLSL name strings are the literals passed to those
    // calls. MeshRenderer::Render binds all six
    // per LOD material; the model groups them into one set exposed through
    // GetMeshTextureShaderVars(), mirroring MeshShaderVarSet.
    // ---------------------------------------------------------------------------
    struct MeshTextureShaderVarSet
    {
      ShaderVar environmentTexture;
      ShaderVar albedoTexture;
      ShaderVar specularTexture;
      ShaderVar lookupTexture;
      ShaderVar secondaryTexture;
      ShaderVar normalsTexture;

      MeshTextureShaderVarSet()
      {
        RegisterShaderVar("environmentTexture", &environmentTexture, "mesh");
        RegisterShaderVar("albedoTexture", &albedoTexture, "mesh");
        RegisterShaderVar("specularTexture", &specularTexture, "mesh");
        RegisterShaderVar("lookupTexture", &lookupTexture, "mesh");
        RegisterShaderVar("secondaryTexture", &secondaryTexture, "mesh");
        RegisterShaderVar("normalsTexture", &normalsTexture, "mesh");
      }
    };

    MeshTextureShaderVarSet& GetMeshTextureShaderVars()
    {
      static MeshTextureShaderVarSet textureVars{};
      return textureVars;
    }
  } // namespace

  // ---------------------------------------------------------------------------
  // GPU mesh skinning-palette shader-vars (translation + rotation palettes).
  //
  // Each is a `ShaderVar` extended with an inline palette buffer reserved to 80
  // (`kPaletteCapacity`) 16-byte entries at registration time.
  // ---------------------------------------------------------------------------

  // AppendDefaultPaletteEntries removed: MeshShaderPaletteBuffer is
  // fa::vector<SkinPaletteEntry> (see Mesh.h) -- see the Address: citations
  // added there.

  void MeshShaderPaletteBuffer::ReserveToPaletteCapacity()
  {
    const std::size_t count = size();
    if (count < kPaletteCapacity) {
      insert(end(), kPaletteCapacity - count, SkinPaletteEntry{});
    } else if (count > kPaletteCapacity) {
      erase(begin() + kPaletteCapacity, end());
    }
  }

  /**
   * Registers one mesh skinning-palette shader-var against the `"mesh"` effect file (via `RegisterShaderVar`), clears
   * its embedded palette buffer triplet, and reserves the palette to `kPaletteCapacity` (80) entries.
   */
  MeshShaderPaletteVar* register_MeshShaderVar(
    const char* const name,
    MeshShaderPaletteVar* const paletteVar
  )
  {
    RegisterShaderVar(name, paletteVar, "mesh");

    // No explicit triplet reset needed: mPalette is a real
    // fa::vector<SkinPaletteEntry> here, already empty from
    // MeshShaderPaletteVar's own (implicit) default construction.
    paletteVar->mPalette.ReserveToPaletteCapacity();
    return paletteVar;
  }

  // The two palette globals are defined ahead of the bootstrap object below:
  // C++ constructs a translation unit's namespace-scope objects in definition
  // order, so each one is default-constructed before its registrar runs
  // `register_MeshShaderVar` on it. No other translation unit reads them
  // during static initialization.

  /**
   * Translation skinning-palette shader-var.
   */
  MeshShaderPaletteVar meshShaderVarTransPalette;

  /**
   * Rotation skinning-palette shader-var.
   */
  MeshShaderPaletteVar meshShaderVarRotPalette;
  namespace
  {
    /**
     * This is the source-level invocation site for the palette cluster
     * (FRAMEWORK_DISPATCH via static init).
     */
    struct MeshPaletteShaderVarBootstrap
    {
      MeshPaletteShaderVarBootstrap()
      {
        moho::register_MeshShaderVarTransPalette();
        moho::register_MeshShaderVarRotPalette();
      }
    };

    [[maybe_unused]] MeshPaletteShaderVarBootstrap gMeshPaletteShaderVarBootstrap;
  } // namespace

  /**
   * CRT static-init registration thunk: registers `meshShaderVarTransPalette`
   * under the byte-verified HLSL name `"transPalette"`.
   */
  void register_MeshShaderVarTransPalette()
  {
    register_MeshShaderVar("transPalette", &meshShaderVarTransPalette);
  }

  /**
   * CRT static-init registration thunk: registers `meshShaderVarRotPalette`
   * under the byte-verified HLSL name `"rotPalette"`.
   */
  void register_MeshShaderVarRotPalette()
  {
    register_MeshShaderVar("rotPalette", &meshShaderVarRotPalette);
  }

  /**
   * Lazily resolves the renderer's four global texture resources from the active D3D device resources and stores each
   * retained `boost::shared_ptr<RD3DTextureResource>` into its lane.
   */
  void MeshRenderer::LoadGlobalTextures()
  {
    CD3DDevice* const device = D3D_GetDevice();
    ID3DDeviceResources* const resources = device->GetResources();

    if (!dissolveTex) {
      resources->GetTexture(dissolveTex, "/textures/environment/dissolve.dds", 0, true);
    }
    if (!meshEnvironmentTex) {
      resources->GetTexture(meshEnvironmentTex, meshEnvironment.mCubeMapPath.c_str(), 0, true);
    }
    if (!anisotropiclookupTex) {
      resources->GetTexture(anisotropiclookupTex, "/textures/engine/anisotropiclookup.dds", 0, true);
    }
    if (!insectlookupTex) {
      resources->GetTexture(insectlookupTex, "/textures/engine/insectlookup.dds", 0, true);
    }
  }

  /**
   * Binds the whole mesh-render shader-constant lane for one render pass. Reads the active water surface elevation
   * (falling back to -1000/-10000 when no terrain/water is present), loads the global lookup textures.
   */
  void MeshRenderer::ConfigureShader(
    const GeomCamera3& camera,
    Shadow* const shadow,
    const bool mirrored
  )
  {
    MeshShaderVarSet& sv = GetMeshShaderVars();

    // Select the active terrain resource (nullptr when there is no world map or
    // no terrain).
    IWldTerrainRes* const terrainRes = REN_GetTerrainRes();

    // Surface (water) elevation lane: current water elevation when water is
    // enabled on the active map, else -10000; -1000 when there is no terrain.
    float surfaceElevation;
    if (terrainRes != nullptr) {
      const STIMap* const map = terrainRes->mMap;
      surfaceElevation = (map->mWaterEnabled != 0) ? map->mWaterElevation : -10000.0f;
    } else {
      surfaceElevation = -1000.0f;
    }
    // Added in our engine implementation (water bodies): a reflection pass for a lake mirrors
    // at the lake's level.
    if (mirrored && sMirrorElevationSet) {
      surfaceElevation = sMirrorElevation;
    }

    // Global lookup textures + the three per-frame texture binds.
    LoadGlobalTextures();
    BindTextureShaderVar(sv.anisotropicTexture, std::static_pointer_cast<ID3DTextureSheet>(anisotropiclookupTex));
    BindTextureShaderVar(sv.insectTexture, std::static_pointer_cast<ID3DTextureSheet>(insectlookupTex));

    // Frame time: fold the frame counter into a float, add the accumulated
    // delta frame, then wrap into the shader time window (fmod by 36000).
    const auto frameCounter = static_cast<std::int32_t>(instanceListSize);
    double frameSeconds = static_cast<double>(frameCounter);
    if (frameCounter < 0) {
      frameSeconds += 4294967296.0; // 2^32 unsigned fixup
    }
    frameSeconds += deltaFrame;
    // `fmod(float, float)`: the time is stored to a float argument before the
    // call.
    const float shaderTime = static_cast<float>(fa::fmod(static_cast<float>(frameSeconds), 36000.0f));
    if (sv.time.Exists()) {
      sv.time.SetFloat(shaderTime);
    }

    if (sv.mirrored.Exists()) {
      const int mirroredFlag = mirrored ? 1 : 0;
      SetShaderVarPtr(sv.mirrored, &mirroredFlag, 4);
    }

    // Copy the camera view matrix; when mirrored, reflect it about the water
    // plane (translate row along the up axis by 2*surfaceElevation and negate
    // the up-axis row). Row layout: r[row].{x,y,z,w}.
    VMatrix4 viewMatrixCopy = camera.view;
    if (mirrored) {
      const float translate = surfaceElevation * 2.0f;
      viewMatrixCopy.r[3].x +=
        (viewMatrixCopy.r[2].x + viewMatrixCopy.r[0].x) * 0.0f + viewMatrixCopy.r[1].x * translate;
      viewMatrixCopy.r[3].y +=
        (viewMatrixCopy.r[2].y + viewMatrixCopy.r[0].y) * 0.0f + viewMatrixCopy.r[1].y * translate;
      viewMatrixCopy.r[3].z +=
        (viewMatrixCopy.r[2].z + viewMatrixCopy.r[0].z) * 0.0f + viewMatrixCopy.r[1].z * translate;
      viewMatrixCopy.r[3].w +=
        (viewMatrixCopy.r[2].w + viewMatrixCopy.r[0].w) * 0.0f + viewMatrixCopy.r[1].w * translate;
      viewMatrixCopy.r[1].x *= -1.0f;
      viewMatrixCopy.r[1].y *= -1.0f;
      viewMatrixCopy.r[1].z *= -1.0f;
      viewMatrixCopy.r[1].w *= -1.0f;
    }

    // LOD basis = viewport matrix row 1 (camera.viewport.r[1], 4 floats).
    if (sv.lodBasis.Exists()) {
      SetShaderVarMem(sv.lodBasis, 4, &camera.viewport.r[1].x);
    }
    if (sv.viewMatrix.Exists()) {
      sv.viewMatrix.SetMatrix4x4(&viewMatrixCopy);
    }
    if (sv.projMatrix.Exists()) {
      sv.projMatrix.SetMatrix4x4(&camera.projection);
    }

    BindTextureShaderVar(sv.dissolveTexture, std::static_pointer_cast<ID3DTextureSheet>(dissolveTex));

    if (terrainRes != nullptr) {
      const STIMap* const map = terrainRes->mMap;
      const CHeightField* const heightField = map->mHeightField.get();

      // Terrain scale = {1/(width-1), 0, 1/(height-1), 1}.
      const float terrainScaleValues[4] = {
        1.0f / static_cast<float>(heightField->width - 1),
        0.0f,
        1.0f / static_cast<float>(heightField->height - 1),
        1.0f
      };
      if (sv.terrainScale.Exists()) {
        SetShaderVarMem(sv.terrainScale, 4, terrainScaleValues);
      }

      const float lightingMultiplier = terrainRes->GetLightingMultiplier();
      if (sv.lightMultiplier.Exists()) {
        sv.lightMultiplier.SetFloat(lightingMultiplier);
      }

      // Sun direction: negated when mirrored (reflected across the water plane).
      moho::math::Vector3f sunDirection = terrainRes->GetSunDirection();
      if (mirrored) {
        sunDirection.x = -0.0f - sunDirection.x;
        sunDirection.y = -0.0f - sunDirection.y;
        sunDirection.z = -0.0f - sunDirection.z;
      }
      if (sv.sunDirection.Exists()) {
        SetShaderVarMem(sv.sunDirection, 3, &sunDirection.x);
      }

      const moho::math::Vector3f sunColor = terrainRes->GetSunColor();
      if (sv.sunDiffuse.Exists()) {
        SetShaderVarMem(sv.sunDiffuse, 3, &sunColor.x);
      }
      const moho::math::Vector3f sunAmbience = terrainRes->GetSunAmbience();
      if (sv.sunAmbient.Exists()) {
        SetShaderVarMem(sv.sunAmbient, 3, &sunAmbience.x);
      }
      const moho::math::Vector3f shadowFillColor = terrainRes->GetShadowFillColor();
      if (sv.shadowFill.Exists()) {
        SetShaderVarMem(sv.shadowFill, 3, &shadowFillColor.x);
      }
      lighting::BindModernMapLight("mesh", sunColor, sunAmbience, shadowFillColor, lightingMultiplier);

      CWaterShaderProperties* const waterProperties = terrainRes->GetWaterShaderProperties();
      if (sv.surfaceElevation.Exists()) {
        sv.surfaceElevation.SetFloat(surfaceElevation);
      }

      const float abyssElevation = (map->mWaterEnabled != 0) ? map->mWaterElevationAbyss : -10000.0f;
      if (sv.abyssElevation.Exists()) {
        sv.abyssElevation.SetFloat(abyssElevation);
      }

      BindTextureShaderVar(sv.waterRamp, waterProperties->GetWaterRamp());
    } else {
      // Fallback (no terrain): use the renderer's mesh-environment lighting.
      if (sv.lightMultiplier.Exists()) {
        sv.lightMultiplier.SetFloat(meshEnvironment.mFallbackLightMultiplier);
      }
      if (sv.sunDirection.Exists()) {
        SetShaderVarMem(sv.sunDirection, 3, &meshEnvironment.mFallbackSunDirection.x);
      }
      if (sv.sunDiffuse.Exists()) {
        SetShaderVarMem(sv.sunDiffuse, 3, &meshEnvironment.mFallbackSunDiffuseColor.x);
      }
      if (sv.sunAmbient.Exists()) {
        SetShaderVarMem(sv.sunAmbient, 3, &meshEnvironment.mFallbackSunAmbientColor.x);
      }
      if (sv.shadowFill.Exists()) {
        SetShaderVarMem(sv.shadowFill, 3, &meshEnvironment.mFallbackShadowFillColor.x);
      }
      lighting::BindModernMapLight(
        "mesh",
        meshEnvironment.mFallbackSunDiffuseColor,
        meshEnvironment.mFallbackSunAmbientColor,
        meshEnvironment.mFallbackShadowFillColor,
        meshEnvironment.mFallbackLightMultiplier
      );
      if (sv.surfaceElevation.Exists()) {
        sv.surfaceElevation.SetFloat(surfaceElevation);
      }
      if (sv.abyssElevation.Exists()) {
        sv.abyssElevation.SetFloat(-1000.0f);
      }

      // No terrain water-ramp resource: resolve the fixed engine water ramp.
      CD3DDevice* const device = D3D_GetDevice();
      ID3DDeviceResources* const resources = device->GetResources();
      ID3DDeviceResources::TextureResourceHandle waterRampResource;
      resources->GetTexture(waterRampResource, "/textures/engine/waterramp.dds", 0, true);
      BindTextureShaderVar(sv.waterRamp, std::static_pointer_cast<ID3DTextureSheet>(waterRampResource));
    }

    // Shadow-map lane: only when a shadow object with fidelity > 1 is supplied.
    if (shadow != nullptr && shadow->mShadowFidelity > 1) {
      const int shadowsEnabledFlag = 1;
      if (sv.shadowsEnabled.Exists()) {
        SetShaderVarPtr(sv.shadowsEnabled, &shadowsEnabledFlag, 4);
      }
      if (sv.shadowMatrix.Exists()) {
        sv.shadowMatrix.SetMatrix4x4(&shadow->mCamera.viewProjection);
      }

      // Bind the shadow map for sampling. The retained copy is released when it
      // leaves scope.
      std::shared_ptr<CD3DRenderTarget> shadowMap{};
      shadow->GetShadowMap(shadowMap);
      sv.shadowTexture.SetRenderTargetTexture(shadowMap);

      const float shadowBias = ren_ShadowBias; // 0.005
      if (sv.shadowBias.Exists()) {
        sv.shadowBias.SetFloat(shadowBias);
      }
      // Changed in our engine implementation (ren_ShadowCascades): the whole-view map's texels, which is
      // mShadowSize without the atlas.
      const int shadowSize = ShadowMapTexels(*shadow);
      if (sv.shadowSize.Exists()) {
        sv.shadowSize.SetFloat(static_cast<float>(shadowSize));
      }
      const int shadowBlurFlag = (shadow->mShadowBlurEnabled && shadow->mShadowFidelity == 3) ? 1 : 0;
      if (sv.shadowBlur.Exists()) {
        SetShaderVarPtr(sv.shadowBlur, &shadowBlurFlag, 4);
      }
    } else {
      const int shadowsEnabledFlag = 0;
      if (sv.shadowsEnabled.Exists()) {
        SetShaderVarPtr(sv.shadowsEnabled, &shadowsEnabledFlag, 4);
      }
    }
  }
  namespace
  {
    /**
     * Resolves the MeshLOD associated with one batch bucket. The batch key's `mLod` lane stores the owning `MeshLOD*`
     * directly.
     */
    [[nodiscard]] MeshLOD* MeshBatchEntryLod(
      const MeshBatchBucket& bucket
    ) noexcept
    {
      return bucket.first.mLod;
    }

    /**
     * True when a batch bucket holds skinned (static-pose) instances.
     */
    [[nodiscard]] bool MeshBatchEntryIsSkinned(
      const MeshBatchBucket& bucket
    ) noexcept
    {
      return bucket.first.mIsStaticPose != 0;
    }

    /**
     * Empties every bucket's instance list for the next `MeshRenderer::Batch` while keeping the buckets themselves, and
     * periodically drops the ones that went unused.
     */
    void RecycleBatchBuckets(
      MeshBatchBucketTree& buckets
    )
    {
      constexpr unsigned kPruneEveryNthBatch = 64u;
      static unsigned sBatchesSincePrune = 0u;

      const bool prune = (++sBatchesSincePrune >= kPruneEveryNthBatch);
      if (prune) {
        sBatchesSincePrune = 0u;
      }

      for (auto it = buckets.begin(); it != buckets.end();) {
        if (prune && it->second.empty()) {
          it = buckets.erase(it);
          continue;
        }
        it->second.clear();
        ++it;
      }
    }

    /**
     * Resolves a material's cached render-stage index, resolving it from the effect's `renderStage` integer annotation
     * on first use and caching the result back into `mShaderIndex`.
     */
    [[nodiscard]] std::int32_t ResolveMaterialRenderStage(
      CD3DEffect* const effect,
      MeshMaterial& material
    )
    {
      if (material.mShaderIndex < 0) {
        material.mShaderIndex = effect->GetIntegerAnnotation(material.mShaderAnnotation, fa::string("renderStage"), 0);
      }
      return material.mShaderIndex;
    }

    /**
     * Whether a pass with `meshFlags` draws the materials of `renderStage`.
     */
    [[nodiscard]] constexpr bool DrawnInPass(
      const std::int32_t meshFlags,
      const std::int32_t renderStage
    ) noexcept
    {
      return meshFlags == 0 || meshFlags == 2 ||
        ((renderStage & meshFlags & 0x30) != 0 && (renderStage & meshFlags & 0x0C) != 0);
    }

    /**
     * Added in our engine implementation: a batch as the choice of a depth-first technique sees it.
     */
    [[nodiscard]] depthfirst::BatchSize SizeInView(
      const MeshBatchBucket& bucket,
      const MeshBatch& batch,
      const GeomCamera3& camera
    )
    {
      const MeshInstance& first = *bucket.second.front();
      const Vector4f& plane = camera.viewport.r[1];
      const Vector3f& place = first.interpolatedPosition;
      const float distance = place.x * plane.x + place.y * plane.y + place.z * plane.z + plane.w;
      return {
        bucket.second.size(),
        autolod::PixelsAcross(first.sphere.Radius, distance, MeshAutoLodPixels(camera)),
        static_cast<std::uint32_t>(std::max(batch.DrawnTriangles(), 0))
      };
    }

    /**
     * The bucket's hardware batch, set to the triangles the bucket is drawn with.
     */
    [[nodiscard]] std::shared_ptr<MeshBatch> BatchOf(
      const MeshBatchBucket& bucket
    )
    {
      std::shared_ptr<MeshBatch> batch;
      MeshLOD* const lod = MeshBatchEntryLod(bucket);
      if (MeshBatchEntryIsSkinned(bucket)) {
        lod->GetSkinnedBatch(batch);
      } else {
        lod->GetStaticBatch(batch);
      }
      if (batch) {
        batch->SelectAutoLevel(bucket.first.mAutoLevel);
      }
      return batch;
    }

    /**
     * depthfirst::OwnPassKey for the targets bound now.
     */
    [[nodiscard]] std::uint64_t OwnPassKeyNow(
      CD3DEffect& effect
    )
    {
      scfa::gal::OutputContext bound;
      scfa::gal::Device::GetInstance()->GetContext(&bound);
      const scfa::gal::RenderTargetContext* const target =
        bound.surface != nullptr ? bound.surface->GetContext() : nullptr;
      return depthfirst::OwnPassKey(effect, target != nullptr ? target->format_ : 0U);
    }
  } // namespace

  /**
   * Draws one mesh batch tree in cartographic (minimap) mode. Binds the seven cartographic mesh shader-vars for this
   * pass (time / lodBasis / the three elevation floats / view / proj).
   */
  void MeshRenderer::RenderCartographic(
    const float surfaceElevation,
    const float minimumElevation,
    const float maximumElevation,
    const GeomCamera3& camera,
    MeshBatchBucketTree& meshMap
  )
  {
    // Nothing to draw when the batch tree is empty.
    if (meshMap.empty()) {
      return;
    }

    // The current effect is whatever cartographic effect the caller selected.
    MeshShaderVarSet& sv = GetMeshShaderVars();

    CD3DDevice* const device = D3D_GetDevice();
    device->GetResources();

    // Frame time: fold the frame counter into a float, add the accumulated delta
    // frame, then wrap into the shader time window (fmod by 36000). Identical to
    // RenderDepth's / ConfigureShader's shaderTime lane.
    const auto frameCounter = static_cast<std::int32_t>(instanceListSize);
    double frameSeconds = static_cast<double>(frameCounter);
    if (frameCounter < 0) {
      frameSeconds += 4294967296.0; // 2^32 unsigned fixup
    }
    frameSeconds += deltaFrame;
    // `fmod(float, float)`: the time is stored to a float argument before the
    // call.
    const float shaderTime = static_cast<float>(fa::fmod(static_cast<float>(frameSeconds), 36000.0f));
    if (sv.time.Exists()) {
      sv.time.SetFloat(shaderTime);
    }

    // Bind the cartographic shader-constant lane in binary order: LOD basis
    // (viewport matrix row 1, camera.viewport.r[1], 4 floats = arg5+660), then
    // the three elevation floats, then the view/projection matrices (arg5+92 /
    // arg5+28).
    if (sv.lodBasis.Exists()) {
      SetShaderVarMem(sv.lodBasis, 4, &camera.viewport.r[1].x);
    }
    if (sv.minimumElevation.Exists()) {
      sv.minimumElevation.SetFloat(minimumElevation);
    }
    if (sv.maximumElevation.Exists()) {
      sv.maximumElevation.SetFloat(maximumElevation);
    }
    if (sv.surfaceElevation.Exists()) {
      sv.surfaceElevation.SetFloat(surfaceElevation);
    }
    if (sv.viewMatrix.Exists()) {
      sv.viewMatrix.SetMatrix4x4(&camera.view);
    }
    if (sv.projMatrix.Exists()) {
      sv.projMatrix.SetMatrix4x4(&camera.projection);
    }

    // This effect resolves each material's cartographic technique string
    // annotation.
    CD3DEffect* const effect = device->GetCurEffect();

    MeshTextureShaderVarSet& tv = GetMeshTextureShaderVars();

    // Walk the batch-bucket map in key order.
    for (const MeshBatchBucket& bucket : meshMap) {
      // A recycled bucket can sit empty over a released mesh; see
      // RecycleBatchBuckets. Skip it before touching its LOD.
      if (bucket.second.empty()) {
        continue;
      }
      MeshLOD* const lod = MeshBatchEntryLod(bucket);
      MeshMaterial& material = lod->mat;

      // Lazily resolve + cache this material's cartographic technique the first
      // time the cartographic pass reaches it. Unlike Render/RenderDepth there is
      // no renderStage gate — the only per-material gate is a non-empty technique.
      if (!material.mCartographicTechniqueResolved) {
        material.mCartographicTechniqueResolved = true;
        const fa::string cartographicTechnique =
          effect->GetStringAnnotation(material.mShaderAnnotation, fa::string("cartographicTechnique"), fa::string(""));
        material.mCartographicTechnique.assign_owned(cartographicTechnique.view());
      }

      // Only draw when a cartographic technique is defined for the material.
      if (material.mCartographicTechnique.size() != 0) {
        device->SelectTechnique(material.mCartographicTechnique.c_str());

        // Cartographic pass binds three samplers, in binary bind order: albedo,
        // specular, normals.
        tv.albedoTexture.GetTexture(material.mAlbedoSheet);
        tv.specularTexture.GetTexture(material.mSpecularSheet);
        tv.normalsTexture.GetTexture(material.mNormalsSheet);

        // Draw the bucket's instances through the LOD's lazily-built hardware
        // mesh batch (skinned for static-pose buckets, static otherwise). The
        // shared_ptr handle keeps the batch retained for the draw call; the
        // cartographic pass always draws un-mirrored (binary pushes 0).
        std::shared_ptr<MeshBatch> batchHandle;
        if (MeshBatchEntryIsSkinned(bucket)) {
          lod->GetSkinnedBatch(batchHandle);
        } else {
          lod->GetStaticBatch(batchHandle);
        }
        if (batchHandle) {
          batchHandle->SelectAutoLevel(bucket.first.mAutoLevel);
          batchHandle->Render(bucket.second, false);
        }
      }
    }
  }

  /**
   * Draws the silhouette overlay in two passes over the same batch tree: the `Occlude` technique writes the occluders
   * that hide silhouettes, then the `Silhouette` technique draws the outlines themselves.
   */
  void MeshRenderer::RenderSilhouette(
    const GeomCamera3& camera
  )
  {
    CD3DDevice* const device = D3D_GetDevice();

    // Same pass head as RenderCartographic/RenderDepth, minus the time and
    // elevation lanes: LOD basis from the viewport matrix row 1, then the two
    // camera matrices.
    MeshShaderVarSet& sv = GetMeshShaderVars();
    if (sv.lodBasis.Exists()) {
      SetShaderVarMem(sv.lodBasis, 4, &camera.viewport.r[1].x);
    }
    if (sv.viewMatrix.Exists()) {
      sv.viewMatrix.SetMatrix4x4(&camera.view);
    }
    if (sv.projMatrix.Exists()) {
      sv.projMatrix.SetMatrix4x4(&camera.projection);
    }

    device->SelectFxFile("mesh");

    MeshTextureShaderVarSet& tv = GetMeshTextureShaderVars();

    // The two passes walk the same tree but gate on different per-LOD bytes, so
    // a mesh can occlude without being outlined and vice versa.
    const auto drawPass = [&](const char* const technique, std::uint8_t MeshLOD::* const gate) {
      device->SelectTechnique(technique);
      for (const MeshBatchBucket& bucket : meshes) {
        // See RecycleBatchBuckets: an empty bucket's LOD may be released.
        if (bucket.second.empty()) {
          continue;
        }
        MeshLOD* const lod = MeshBatchEntryLod(bucket);
        if (!(lod->*gate)) {
          continue;
        }

        tv.albedoTexture.GetTexture(lod->mat.mAlbedoSheet);

        std::shared_ptr<MeshBatch> batchHandle;
        if (MeshBatchEntryIsSkinned(bucket)) {
          lod->GetSkinnedBatch(batchHandle);
        } else {
          lod->GetStaticBatch(batchHandle);
        }
        if (batchHandle) {
          batchHandle->SelectAutoLevel(bucket.first.mAutoLevel);
          batchHandle->Render(bucket.second, false);
        }
      }
    };

    drawPass("Occlude", &MeshLOD::occlude);
    drawPass("Silhouette", &MeshLOD::silhouette);
  }

  /**
   * Draws one mesh batch tree into the active depth surface. Structurally this
   * is the same RB-tree walk as Render but: the pass head binds only the
   * time / lodBasis / view / proj mesh shader-vars (no ConfigureShader,
   * textures or lighting); the per-node gate is the depth stage bit
   * (`mShaderIndex & 1`); the material technique is a lazily-cached
   * `depthTechnique` string annotation; only the albedo sampler is bound; and
   * the batch is always drawn un-mirrored.
   *
   * The depth-technique string is `MeshMaterial::mDepthTechnique`.
   */
  bool MeshMaterialTraced(
    MeshMaterial& material
  )
  {
    CD3DDevice* const device = D3D_GetDevice();
    CD3DEffect* const meshEffect = (device != nullptr) ? device->GetResources()->FindEffect("mesh") : nullptr;
    if (meshEffect == nullptr || (ResolveMaterialRenderStage(meshEffect, material) & 1) == 0) {
      return false;
    }
    if (!material.mDepthTechniqueResolved) {
      material.mDepthTechniqueResolved = true;
      const fa::string depthTechnique =
        meshEffect->GetStringAnnotation(material.mShaderAnnotation, fa::string("depthTechnique"), fa::string(""));
      material.mDepthTechnique.assign_owned(depthTechnique.view());
    }
    return std::string_view(material.mDepthTechnique.c_str()) == "Depth" && !MeshMaterialUnderConstruction(material);
  }

  bool MeshMaterialUnderConstruction(
    const MeshMaterial& material
  )
  {
    // The build shaders (UEFBuild, CybranBuild, AeonBuild..., SeraphimBuild) draw the finished unit see-through over
    // the part built so far, but their depth pass is the plain "Depth" of the whole finished shape. Traced, that
    // invisible shape shaded the ground and the half-built unit under it; they keep the shadow map's shadow instead.
    return std::string_view(material.mShaderAnnotation.c_str()).contains("Build");
  }

  bool MeshMaterialAlphaTraced(
    MeshMaterial& material
  )
  {
    // MeshMaterialTraced resolves the depth technique (and says no for materials outside the depth pass).
    if (MeshMaterialTraced(material) || material.mDepthTechnique.empty()) {
      return false;
    }
    const std::string_view technique(material.mDepthTechnique.c_str());
    return technique == "DepthClip" || technique == "UndulatingDepthClip";
  }

  namespace
  {
    /**
     * mesh.fx's depth technique of an ordinary mesh: the clip-space z as a colour, no alpha test
     */
    constexpr const char* kPlainDepthTechnique = "Depth";

    /**
     * Added in our engine implementation (ren_HiddenUnits): the technique that draws a unit material's depth, null for
     * any other material. A unit technique that casts no shadow (low fidelity, an Aeon build) gets the plain one.
     */
    [[nodiscard]] const char* UnitDepthTechnique(
      CD3DEffect* const meshEffect,
      MeshMaterial& material
    )
    {
      if (!material.mCartographicTechniqueResolved) {
        material.mCartographicTechniqueResolved = true;
        const fa::string cartographicTechnique = meshEffect->GetStringAnnotation(
          material.mShaderAnnotation, fa::string("cartographicTechnique"), fa::string("")
        );
        material.mCartographicTechnique.assign_owned(cartographicTechnique.view());
      }
      if (!IsUnitCartographicTechnique(material.mCartographicTechnique.c_str())) {
        return nullptr;
      }
      if (!material.mDepthTechniqueResolved) {
        material.mDepthTechniqueResolved = true;
        const fa::string depthTechnique =
          meshEffect->GetStringAnnotation(material.mShaderAnnotation, fa::string("depthTechnique"), fa::string(""));
        material.mDepthTechnique.assign_owned(depthTechnique.view());
      }
      return material.mDepthTechnique.size() != 0 ? material.mDepthTechnique.c_str() : kPlainDepthTechnique;
    }
  } // namespace

  void MeshRenderer::ForEachUnit(
    const std::function<void(const MeshInstance&)>& visit
  )
  {
    CD3DDevice* const device = D3D_GetDevice();
    CD3DEffect* const meshEffect = (device != nullptr) ? device->GetResources()->FindEffect("mesh") : nullptr;
    if (meshEffect == nullptr) {
      return;
    }
    for (const MeshBatchBucket& bucket : meshes) {
      // See RecycleBatchBuckets: an empty bucket's LOD may be released.
      if (bucket.second.empty() || UnitDepthTechnique(meshEffect, MeshBatchEntryLod(bucket)->mat) == nullptr) {
        continue;
      }
      for (const MeshInstance* const instance : bucket.second) {
        if (instance != nullptr) {
          visit(*instance);
        }
      }
    }
  }

  void MeshRenderer::RenderUnitDepth(
    const GeomCamera3& camera
  )
  {
    // A pipeline the driver has not built yet is built on a worker; that unit's shape comes a frame or two later.
    const scfa::gal::PipelineDeferScope deferPipelines;
    RenderDepth(camera, meshes, true);
  }

  CD3DEffect* MeshRenderer::BeginDepthPass(
    const GeomCamera3& camera
  )
  {
    // Bind only the depth-pass shader-constant lane: frame time, LOD basis, and
    // the view/projection matrices. RenderDepth does NOT call ConfigureShader
    // and never mirrors (no water-plane reflection of the view matrix).
    MeshShaderVarSet& sv = GetMeshShaderVars();

    // Frame time: fold the frame counter into a float, add the accumulated delta
    // frame, then wrap into the shader time window (fmod by 36000). Identical to
    // ConfigureShader's shaderTime lane.
    const auto frameCounter = static_cast<std::int32_t>(instanceListSize);
    double frameSeconds = static_cast<double>(frameCounter);
    if (frameCounter < 0) {
      frameSeconds += 4294967296.0; // 2^32 unsigned fixup
    }
    frameSeconds += deltaFrame;
    // `fmod(float, float)`: the time is stored to a float argument before the
    // call.
    const float shaderTime = static_cast<float>(fa::fmod(static_cast<float>(frameSeconds), 36000.0f));
    if (sv.time.Exists()) {
      sv.time.SetFloat(shaderTime);
    }

    // LOD basis = viewport matrix row 1 (camera.viewport.r[1], 4 floats).
    if (sv.lodBasis.Exists()) {
      SetShaderVarMem(sv.lodBasis, 4, &camera.viewport.r[1].x);
    }
    // View / projection matrices bound directly (un-mirrored). arg0+92 / arg0+28.
    if (sv.viewMatrix.Exists()) {
      sv.viewMatrix.SetMatrix4x4(&camera.view);
    }
    if (sv.projMatrix.Exists()) {
      sv.projMatrix.SetMatrix4x4(&camera.projection);
    }

    // Select the "mesh" effect as the device's current effect.
    CD3DDevice* const device = D3D_GetDevice();
    CD3DEffect* const meshEffect = device->GetResources()->FindEffect("mesh");
    device->SetCurEffect(meshEffect);
    return meshEffect;
  }

  void MeshRenderer::RenderDepth(
    const GeomCamera3& camera,
    MeshBatchBucketTree& meshMap,
    const bool unitsOnly
  )
  {
    // Nothing to draw when the batch tree is empty.
    if (meshMap.empty()) {
      return;
    }

    CD3DDevice* const device = D3D_GetDevice();
    CD3DEffect* const meshEffect = BeginDepthPass(camera);

    MeshTextureShaderVarSet& tv = GetMeshTextureShaderVars();

    // Walk the batch-bucket map in key order.
    for (const MeshBatchBucket& bucket : meshMap) {
      // A recycled bucket can sit empty over a released mesh; see
      // RecycleBatchBuckets. Skip it before touching its LOD.
      if (bucket.second.empty()) {
        continue;
      }
      MeshLOD* const lod = MeshBatchEntryLod(bucket);
      MeshMaterial& material = lod->mat;

      const char* technique = nullptr;
      if (unitsOnly) {
        // Every unit material, also one the shadow pass leaves out.
        technique = UnitDepthTechnique(meshEffect, material);
      } else {
        // Resolve + cache the material render stage on first use.
        const std::int32_t renderStage = ResolveMaterialRenderStage(meshEffect, material);

        // Depth gate: only draw materials whose render stage participates in the
        // depth pass.
        if ((renderStage & 1) == 0) {
          continue;
        }

        // Lazily resolve + cache this material's depth technique the first time
        // the depth pass reaches it.
        if (!material.mDepthTechniqueResolved) {
          material.mDepthTechniqueResolved = true;
          const fa::string depthTechnique =
            meshEffect->GetStringAnnotation(material.mShaderAnnotation, fa::string("depthTechnique"), fa::string(""));
          material.mDepthTechnique.assign_owned(depthTechnique.view());
        }
        technique = material.mDepthTechnique.size() != 0 ? material.mDepthTechnique.c_str() : nullptr;
      }

      // Only draw when a depth technique is defined for the material.
      if (technique != nullptr) {
        device->SelectTechnique(technique);

        // Depth pass binds only the albedo sampler.
        tv.albedoTexture.GetTexture(material.mAlbedoSheet);

        // Draw the bucket's instances through the LOD's lazily-built hardware
        // mesh batch (skinned for static-pose buckets, static otherwise). The
        // shared_ptr handle keeps the batch retained for the draw call; the
        // depth pass always draws un-mirrored (binary passes 0).
        std::shared_ptr<MeshBatch> batchHandle;
        if (MeshBatchEntryIsSkinned(bucket)) {
          lod->GetSkinnedBatch(batchHandle);
        } else {
          lod->GetStaticBatch(batchHandle);
        }
        if (batchHandle) {
          batchHandle->SelectAutoLevel(bucket.first.mAutoLevel);
          batchHandle->Render(bucket.second, false);
        }
      }
    }
  }

  void MeshRenderer::RenderDepthAhead(
    const std::int32_t meshFlags,
    const GeomCamera3& camera
  )
  {
    mOwnPass.clear();
    if (meshes.empty()) {
      return;
    }
    // A pipeline the driver has not built yet is built on a worker; until then those units' depth comes after the
    // ground.
    const scfa::gal::PipelineDeferScope deferPipelines;
    CD3DDevice* const device = D3D_GetDevice();
    CD3DEffect* const meshEffect = BeginDepthPass(camera);

    struct Found
    {
      const MeshBatchBucket* bucket;
      const char* technique;
      float area;
    };
    static std::vector<Found> sFound;
    static std::vector<float> sAreas;
    sFound.clear();
    sAreas.clear();
    for (const MeshBatchBucket& bucket : meshes) {
      // See RecycleBatchBuckets: an empty bucket's LOD may be released.
      if (bucket.second.empty()) {
        continue;
      }
      MeshMaterial& material = MeshBatchEntryLod(bucket)->mat;
      if (!DrawnInPass(meshFlags, ResolveMaterialRenderStage(meshEffect, material))) {
        continue;
      }
      const std::shared_ptr<MeshBatch> batch = BatchOf(bucket);
      if (!batch) {
        continue;
      }
      const depthfirst::BatchSize size = SizeInView(bucket, *batch, camera);
      const fa::string& name = material.mShaderAnnotation;
      if (const char* const technique = depthfirst::AheadFor(*meshEffect, {name.c_str(), name.size()}, size)) {
        sFound.push_back({&bucket, technique, depthfirst::Area(size)});
        sAreas.push_back(sFound.back().area);
      }
    }
    if (sFound.empty()) {
      return;
    }
    const float least = depthfirst::LeastOfLargest(sAreas, depthfirst::kMostAhead);
    const std::uint64_t key = OwnPassKeyNow(*meshEffect);
    for (const Found& found : sFound) {
      if (found.area < least || mOwnPass.size() >= depthfirst::kMostAhead) {
        continue;
      }
      // One whose own pass was never drawn draws it in its place this time, over the ground.
      mOwnPass.push_back(found.bucket);
      const std::shared_ptr<MeshBatch> batch = BatchOf(*found.bucket);
      if (batch && batch->mOwnPassDrawn.Has(key)) {
        device->SelectTechnique(found.technique);
        batch->Render(found.bucket->second, false);
      }
    }
  }

  /**
   * Draws one mesh batch tree with optional shadow state. Selects the "mesh" effect, binds the whole per-pass
   * shader-constant lane (ConfigureShader), then walks the batch-bucket RB-tree in key order.
   */
  void MeshRenderer::Render(
    const std::int32_t meshFlags,
    const GeomCamera3& camera,
    Shadow* const shadow,
    MeshBatchBucketTree& meshMap
  )
  {
    const bool mirrored = (meshFlags == 2);
    // Added in our engine implementation (ren_FarTrees): the view's own batch has the far trees beside it.
    const bool withFarTrees = ren_FarTrees && !mirrored && &meshMap == &meshes;
    if (meshMap.empty() && !withFarTrees) {
      return;
    }
    // Added in our engine implementation (ren_AsyncPipelines): these draws repeat every frame, so one can wait a
    // frame or two for a pipeline a worker builds instead of the frame stalling on the driver.
    const scfa::gal::PipelineDeferScope deferPipelines;

    // Active render-time terrain resource (nullptr when no map/terrain).
    IWldTerrainRes* const terrainRes = REN_GetTerrainRes();

    // Select the mesh effect as the device's current effect, then bind the whole
    // mesh shader-constant lane for this pass. `mirrored` is `meshFlags == 2`.
    CD3DDevice* const device = D3D_GetDevice();
    CD3DEffect* const meshEffect = device->GetResources()->FindEffect("mesh");
    device->SetCurEffect(meshEffect);
    ConfigureShader(camera, shadow, mirrored);

    MeshTextureShaderVarSet& tv = GetMeshTextureShaderVars();

    // Selects a material's technique and binds its textures. False when this pass leaves the material out.
    const auto selectMaterial = [&](MeshMaterial& material) {
      // Resolve + cache the material render stage on first use.
      const std::int32_t renderStage = ResolveMaterialRenderStage(meshEffect, material);

      // Pass stage filter.
      if (!DrawnInPass(meshFlags, renderStage)) {
        return false;
      }

      // Select this material's technique for the pass (before the environment
      // lane and every draw of the bucket).
      device->SelectTechnique(material.mShaderAnnotation.c_str());

      // Lazily resolve the environment texture sheet the first time this
      // material is drawn. When a terrain resource is present the sheet is the
      // terrain's per-environment lookup (keyed by the material's "environment"
      // string annotation); otherwise it is the renderer's shared mesh
      // environment texture. Both are ID3DTextureSheet-rooted, which is why the
      // lane is held at that base -- no cast is needed in either direction.
      if (!material.mEnvironmentSheet) {
        if (terrainRes != nullptr) {
          const fa::string environmentKey = meshEffect->GetStringAnnotation(
            material.mShaderAnnotation, fa::string("environment"), fa::string("<default>")
          );
          material.mEnvironmentSheet = terrainRes->GetEnvLookup(environmentKey);
        } else {
          material.mEnvironmentSheet = meshEnvironmentTex;
        }
      }

      // Bind the six per-material texture samplers, in binary bind order.
      tv.environmentTexture.GetTexture(material.mEnvironmentSheet);
      tv.albedoTexture.GetTexture(material.mAlbedoSheet);
      tv.specularTexture.GetTexture(material.mSpecularSheet);
      tv.lookupTexture.GetTexture(material.mLookupSheet);
      tv.secondaryTexture.GetTexture(material.mSecondarySheet);
      tv.normalsTexture.GetTexture(material.mNormalsSheet);
      return true;
    };

    // Added in our engine implementation (ren_MeshDepthAhead): the next of `mOwnPass`, which are in this order too.
    auto own = !mirrored && &meshMap == &meshes ? mOwnPass.cbegin() : mOwnPass.cend();
    const std::uint64_t ownKey = own != mOwnPass.cend() ? OwnPassKeyNow(*meshEffect) : 0U;

    // Walk the batch-bucket map in key order.
    for (const MeshBatchBucket& bucket : meshMap) {
      // A recycled bucket can sit empty over a released mesh; see
      // RecycleBatchBuckets. Skip it before touching its LOD.
      if (bucket.second.empty()) {
        continue;
      }
      MeshLOD* const lod = MeshBatchEntryLod(bucket);
      if (!selectMaterial(lod->mat)) {
        continue;
      }
      if (own != mOwnPass.cend() && *own == &bucket) {
        ++own;
        if (const std::shared_ptr<MeshBatch> batch = BatchOf(bucket)) {
          const std::uint32_t leftOut = scfa::gal::gDeferredDraws;
          batch->Render(bucket.second, false);
          if (scfa::gal::gDeferredDraws == leftOut) {
            batch->mOwnPassDrawn.Note(ownKey);
          }
        }
        continue;
      }

      // Draw the bucket's instances through the LOD's lazily-built hardware mesh
      // batch (skinned for static-pose buckets, static otherwise). The
      // shared_ptr handle keeps the batch retained for the draw call.
      if (const std::shared_ptr<MeshBatch> batchHandle = BatchOf(bucket)) {
        // Added in our engine implementation (ren_TreeDepthFirst, ren_UnitDepthFirst): a copy of the
        // technique may write the depth first.
        if (!mirrored) {
          const depthfirst::BatchSize size = SizeInView(bucket, *batchHandle, camera);
          const fa::string& name = lod->mat.mShaderAnnotation;
          if (const char* const copy = depthfirst::TechniqueFor(*meshEffect, {name.c_str(), name.size()}, size)) {
            device->SelectTechnique(copy);
          }
        }
        batchHandle->Render(bucket.second, mirrored);
      }
    }
    if (withFarTrees) {
      FarTrees::Get().ForEachChosen(camera, [&](MeshLOD& lod, HardwareMeshBatch& batch, const FarTrees::Kind& kind) {
        if (selectMaterial(lod.mat)) {
          batch.RenderRecords(kind.chosen.data(), kind.chosenCount);
        }
      });
    }
  }

  /**
   * Draws skeleton-debug overlays for visible mesh instances.
   */
  void MeshRenderer::RenderSkeletons(
    CD3DPrimBatcher* const debugBatcher,
    CDebugCanvas* const debugCanvas,
    const GeomCamera3& camera,
    const bool showBoneNames
  )
  {
    (void)debugBatcher;
    (void)debugCanvas;
    (void)camera;
    (void)showBoneNames;
  }

  /**
   * Forwards cartographic rendering to the batch-map overload using this
   * renderer's persistent `meshes` tree.
   */
  void MeshRenderer::RenderCartographic(
    const float surfaceElevation,
    const float minimumElevation,
    const float maximumElevation,
    const GeomCamera3& camera
  )
  {
    RenderCartographic(surfaceElevation, minimumElevation, maximumElevation, camera, meshes);
  }

  /**
   * Forwards depth rendering to the batch-map overload using this renderer's
   * persistent `meshes` tree.
   */
  void MeshRenderer::RenderDepth(
    const GeomCamera3& camera
  )
  {
    RenderDepth(camera, meshes);
  }

  /**
   * Forwards one standard render call to the batch-map overload using this
   * renderer's persistent `meshes` tree.
   */
  void MeshRenderer::Render(
    const std::int32_t meshFlags,
    const GeomCamera3& camera,
    Shadow* const shadow
  )
  {
    Render(meshFlags, camera, shadow, meshes);
  }

  /**
   * Renders one mesh instance with one thumbnail camera into the caller-provided
   * color/depth targets. Binds the caller's render/depth targets with a full
   * clear, selects the mesh effect + top-LOD technique, binds the three material
   * texture sheets (albedo/normals/specular), then draws the single instance
   * through the LOD's static hardware batch (un-mirrored).
   */
  std::uint32_t ren_ThumbnailClearColor = 0xFF000000u;
  float ren_ThumbnailFov = 0.0f;

  void MeshRenderer::RenderThumbnail(
    const GeomCamera3& camera,
    MeshInstance* const meshInstance,
    ID3DRenderTarget* const renderTarget,
    ID3DDepthStencil* const depthStencil
  )
  {
    if (!meshInstance || !renderTarget || !depthStencil) {
      return;
    }

    CD3DDevice* const device = D3D_GetDevice();

    // Retain the instance's mesh for the whole pass and select its top LOD.
    const std::shared_ptr<Mesh> mesh = meshInstance->GetMesh();
    MeshLOD* const lod = mesh->lods.front();

    // Bind the caller's color + depth targets with a full clear (color
    // 0xFF000000, z=1.0, stencil=0).
    device->SetRenderTarget1(renderTarget, depthStencil, true, ren_ThumbnailClearColor, 1.0f, 0);

    // Select the mesh effect file, then bind the mesh shader-constant lane for
    // this thumbnail pass (no shadow, not mirrored).
    device->SelectFxFile("mesh");
    ConfigureShader(camera, nullptr, false);

    // Select the top LOD material's technique, then bind its three texture
    // sheets in binary bind order: albedo, normals, specular. These are the same
    // shared shader-var handles the batch-map render path binds
    // (GetMeshTextureShaderVars()).
    MeshMaterial& material = lod->mat;
    device->SelectTechnique(material.mShaderAnnotation.c_str());

    MeshTextureShaderVarSet& tv = GetMeshTextureShaderVars();
    tv.albedoTexture.GetTexture(material.mAlbedoSheet);
    tv.normalsTexture.GetTexture(material.mNormalsSheet);
    tv.specularTexture.GetTexture(material.mSpecularSheet);

    // Draw the single instance through the LOD's lazily-built static hardware
    // batch (thumbnails are never skinned, so GetStaticBatch only). The batch is
    // fed a one-element instance vector and drawn un-mirrored; the shared_ptr
    // handle retains the batch for the draw and the vector releases after.
    std::shared_ptr<MeshBatch> batchHandle;
    lod->GetStaticBatch(batchHandle);
    if (batchHandle) {
      fa::vector<MeshInstance*> singleInstance;
      singleInstance.push_back(meshInstance);
      batchHandle->Render(singleInstance, false);
    }
  }

  namespace
  {
    /**
     * Under this many pixels across, a wreck past its blueprint's distance stays out of the ray-traced scene.
     */
    constexpr float kFarWreckPixels = 16.0f;

    /**
     * What a pass decides for one gathered mesh alone: the LOD it draws with at its view distance, or null when the
     * pass leaves it out. Writes only the instance's own fields, so a pass may ask for many instances at once.
     */
    [[nodiscard]] const MeshLOD* PickBatchLod(
      MeshInstance& instance,
      const GeomCamera3& camera,
      const Vector4f& fadePlane,
      const float autoLodPixels,
      float& distanceOut
    )
    {
      // Skinned/static inclusion gates plus the hidden flag.
      const bool isStatic = instance.isStaticPose != 0u;
      if ((!ren_MeshSkinned && isStatic) || (!ren_MeshStatic && !isStatic) || instance.isHidden != 0u) {
        return nullptr;
      }

      // Clutter belongs to the camera that generated its region.
      if (instance.visibilityCamera != nullptr && instance.visibilityCamera != &camera) {
        return nullptr;
      }

      instance.UpdateInterpolatedFields();

      // View-depth distance: the interpolated world position dotted with
      // `fadePlane` (a,b,c,d). Reading the plane out of the camera transform's
      // orientation quaternion instead gave a depth that only looked right for
      // an untilted camera, so tilting or turning the camera pushed units and
      // props to low LODs or past their cutoff.
      const moho::math::Vector3f& worldPos = instance.interpolatedPosition;
      const float distance =
        worldPos.z * fadePlane.z + worldPos.y * fadePlane.y + fadePlane.x * worldPos.x + fadePlane.w;
      distanceOut = distance;

      // Changed in our engine implementation: the instance holds its mesh, so this walk needs no
      // counted copy per instance.
      const Mesh* const mesh = instance.mesh.get();
      const float lastCutoff = mesh->GetMaxCutoff();
      // Added in our engine implementation (ren_FarTrees): FarTrees draws the trees past their last distance.
      if (
        ren_FarTrees && instance.farTrees != nullptr && autoLodPixels > 0.0f && lastCutoff > 0.0f &&
        distance > lastCutoff
      ) {
        return nullptr;
      }
      // Added in our engine implementation (ren_WreckLod): a wreck too far for its blueprint keeps its last LOD.
      const bool farWreck =
        ren_WreckLod && mesh->isWreck && autoLodPixels > 0.0f && lastCutoff > 0.0f && distance > lastCutoff;
      if (farWreck && !(autolod::PixelsAcross(instance.sphere.Radius, distance, autoLodPixels) >= ren_WreckLodPixels)) {
        return nullptr;
      }
      const float lodDistance = farWreck ? lastCutoff : distance;
      const MeshLOD* const lod = mesh->ComputeLOD(lodDistance);

      if (lod == nullptr || lodDistance > (lastCutoff + ren_MeshDissolve)) {
        return nullptr;
      }

      // Dissolve fade for LODs that fade out past their cutoff.
      if (lod->useDissolve != 0u && lod->cutoff > 0.0f && lodDistance > lod->cutoff) {
        instance.SetDissolve(1.0f - ((lodDistance - lod->cutoff) / ren_MeshDissolve));
      } else {
        instance.dissolve = 1.0f;
      }

      // Fully dissolved instances are skipped entirely.
      if (instance.dissolve < ren_MeshDissolveCutoff) {
        return nullptr;
      }

      instance.UpdateInterpolatedFields();

      // Second frustum cull against the camera solid using the refreshed
      // bounding sphere.
      if (!camera.solid2.Intersects(instance.sphere)) {
        return nullptr;
      }

      // Added in our engine implementation (ren_ShadowCasterCull): in the shadow pass, a mesh whose shadow
      // can't reach the view.
      if (gShadowCasterRegion.active && !gShadowCasterRegion.MayShadow(instance.sphere)) {
        return nullptr;
      }
      return ren_FarTeamColour && lod->teamColourLod != nullptr ? lod->teamColourLod : lod;
    }
  } // namespace

  /**
   * Rebuilds this renderer's per-key render-batch map (`meshes`) for one frame. Clears the bucket tree, snapshots the
   * frame tick/delta, collects every mesh instance intersecting the camera frustum from the mesh spatial DB.
   */
  void MeshRenderer::Batch(
    const std::int32_t gameTick,
    const float deltaFrameArg,
    const GeomCamera3& camera,
    const Vector4f& fadePlane,
    const float autoLodPixels
  )
  {
    // Clear last frame's buckets and reset the renderer frame lanes.
    mOwnPass.clear();
    RecycleBatchBuckets(meshes);
    // This pass stores `gameTick` and clears the batched-count lane; both are
    // reused as frame-scoped scratch.
    instanceListSize = gameTick;
    instanceListStateFlags = 0u;
    deltaFrame = deltaFrameArg;

    // Camera forward direction = negated third row of the inverse-view matrix.
    // Used as the spatial-DB support/selector axis for the collect volume.
    const moho::math::Vector3f cameraForward(
      -camera.inverseView.r[2].x, -camera.inverseView.r[2].y, -camera.inverseView.r[2].z
    );

    // Collect every renderable instance whose bounds intersect the camera
    // frustum solid. SpatialDB<MeshInstance> yields its own payload type, so
    // these slots no longer have to be laundered through UserEntity*.
    scfa::fastvector<MeshInstance*> collected;
    {
      const scfa::gal::CpuProfileScope profileCollect("MeshCollect");
      meshSpatialDb.CollectAllInVolume(collected, &const_cast<GeomCamera3&>(camera).solid2, cameraForward, fadePlane);
    }

    // Changed in our engine implementation (ren_MeshParallelInterp): the instances the walk below would
    // place, placed first on the worker pool. The gates are the walk's own, so the same instances are
    // updated either way.
    // (With ren_MeshParallelBucket the walk itself runs on the pool and places them there.)
    if (ren_MeshParallelInterp && !ren_MeshParallelBucket && CUserWorkerPool::ConfiguredWorkerCount() != 0U) {
      const scfa::gal::CpuProfileScope profileInterp("MeshInterp");
      static std::vector<MeshInstance*> sStale;
      sStale.clear();
      for (MeshInstance* const instance : collected) {
        const bool isStatic = instance->isStaticPose != 0u;
        if ((!ren_MeshSkinned && isStatic) || (!ren_MeshStatic && !isStatic) || instance->isHidden != 0u) {
          continue;
        }
        if (instance->visibilityCamera != nullptr && instance->visibilityCamera != &camera) {
          continue;
        }
        if (instance->InterpolatedFieldsStale()) {
          sStale.push_back(instance);
        }
      }
      constexpr std::size_t kParallelInterpMin = 64U;
      constexpr std::size_t kParallelInterpGrain = 32U;
      if (sStale.size() >= kParallelInterpMin) {
        CUserWorkerPool::Get().ParallelFor(
          sStale.size(), kParallelInterpGrain, [&](const std::size_t begin, const std::size_t end) {
          for (std::size_t index = begin; index < end; ++index) {
            sStale[index]->UpdateInterpolatedFields();
          }
        }
        );
      }
    }

    const scfa::gal::CpuProfileScope profileBucket("MeshBucket");
    // Appends into the bucket keyed by (isStaticPose, selected LOD, sort order). Keying on it is what keeps one
    // bucket to one LOD, so each bucket draws with its own material and hardware batch. Meshes of one kind come
    // out of the gather in runs, so the last bucket is tried before the tree is searched.
    MeshBatchKey lastKey;
    lastKey.mLod = nullptr;
    MeshBatchInstanceVector* lastBucket = nullptr;
    const auto append = [&](MeshInstance* const instance, const MeshLOD* const lod, const float distance) {
      MeshBatchKey key;
      key.mIsStaticPose = instance->isStaticPose;
      key.mLod = const_cast<MeshLOD*>(lod);
      key.mSortKey = instance->mesh->GetSortOrder();
      // Added in our engine implementation (ren_WreckLod): of the wrecks only the switch keeps in view, the small ones.
      // A big one, a CZAR for example, is still 50 pixels across there, and its ray-traced shadow must not end.
      key.mFarWreck = instance->mesh->isWreck && instance->mesh->GetMaxCutoff() > 0.0f &&
        distance > instance->mesh->GetMaxCutoff() + ren_MeshDissolve &&
        autolod::PixelsAcross(instance->sphere.Radius, distance, autoLodPixels) < kFarWreckPixels;
      // Added in our engine implementation (ren_MeshAutoLod). `distance` is the width of the view at the
      // instance, so the pixels a unit of error covers there fall with it.
      if ((ren_MeshAutoLod || (ren_WreckLod && instance->mesh->isWreck)) && autoLodPixels > 0.0f) {
        if (const autolod::LevelSet* const levels = key.mLod->AutoLevels(); levels != nullptr) {
          const float scale = std::max({instance->scale.x, instance->scale.y, instance->scale.z});
          key.mAutoLevel = static_cast<std::uint8_t>(
            autolod::SelectLevel(*levels, distance, scale, autoLodPixels, ren_MeshAutoLodPixels) + 1
          );
          SCFA_PROFILE_COUNT("mesh.autolod.coarser", key.mAutoLevel != 0U ? 1 : 0);
        }
      }

      const bool sameBucket = lastBucket != nullptr && key.mLod == lastKey.mLod &&
        key.mIsStaticPose == lastKey.mIsStaticPose && key.mAutoLevel == lastKey.mAutoLevel &&
        key.mFarWreck == lastKey.mFarWreck && key.mSortKey == lastKey.mSortKey;
      MeshBatchInstanceVector* const bucket =
        sameBucket ? lastBucket : MeshBatchBucketTreeFindOrCreateInstances(key, meshes);
      if (bucket != nullptr) {
        // `std::vector<MeshInstance*>::push_back` - the container's own append.
        bucket->push_back(instance);
        ++instanceListStateFlags;
        lastKey = key;
        lastBucket = bucket;
      }
    };

    constexpr std::size_t kParallelBucketMin = 256U;
    constexpr std::size_t kParallelBucketGrain = 128U;
    if (
      ren_MeshParallelBucket && collected.size() >= kParallelBucketMin && CUserWorkerPool::ConfiguredWorkerCount() != 0U
    ) {
      struct Picked
      {
        const MeshLOD* lod;
        float distance;
      };
      static std::vector<Picked> sPicked;
      sPicked.resize(collected.size());
      MeshInstance* const* const gathered = collected.data();
      const std::size_t gatheredCount = collected.size();
      Picked* const picked = sPicked.data();
      CUserWorkerPool::Get().ParallelFor(
        gatheredCount, kParallelBucketGrain, [&](const std::size_t begin, const std::size_t end) {
        for (std::size_t index = begin; index < end; ++index) {
          picked[index].lod = PickBatchLod(*gathered[index], camera, fadePlane, autoLodPixels, picked[index].distance);
        }
      }
      );
      for (std::size_t index = 0U; index < gatheredCount; ++index) {
        if (picked[index].lod != nullptr) {
          append(gathered[index], picked[index].lod, picked[index].distance);
        }
      }
    } else {
      for (MeshInstance* const instance : collected) {
        float distance = 0.0f;
        if (
          const MeshLOD* const lod = PickBatchLod(*instance, camera, fadePlane, autoLodPixels, distance); lod != nullptr
        ) {
          append(instance, lod, distance);
        }
      }
    }
    // FAF: the bones of this map's skinned instances, written once for every
    // pass that is about to draw it.
    PrepareBonePalettes();
  }

  /**
   * Writes the bones of every posed instance of every skinned bucket in `meshes` into the bone palette texture and
   * uploads it, when the mesh effect reads its skinning palette from there.
   */
  void MeshRenderer::SaveBatch(
    std::vector<SavedBucket>& out
  ) const
  {
    std::size_t used = 0U;
    for (const MeshBatchBucket& bucket : meshes) {
      if (bucket.second.empty()) {
        continue;
      }
      if (used == out.size()) {
        out.emplace_back();
      }
      SavedBucket& saved = out[used++];
      saved.key = bucket.first;
      saved.instances.assign(bucket.second.begin(), bucket.second.end());
    }
    out.resize(used);
  }

  void MeshRenderer::BatchFromSaved(
    const std::int32_t gameTick,
    const float deltaFrameArg,
    const GeomCamera3& camera,
    const std::vector<SavedBucket>& saved
  )
  {
    mOwnPass.clear();
    RecycleBatchBuckets(meshes);
    instanceListSize = gameTick;
    instanceListStateFlags = 0u;
    deltaFrame = deltaFrameArg;
    for (const SavedBucket& source : saved) {
      MeshBatchInstanceVector* bucket = nullptr;
      for (MeshInstance* const instance : source.instances) {
        if (instance->visibilityCamera != nullptr && instance->visibilityCamera != &camera) {
          continue;
        }
        if (!camera.solid2.Intersects(instance->sphere)) {
          continue;
        }
        if (bucket == nullptr) {
          MeshBatchKey key = source.key;
          bucket = MeshBatchBucketTreeFindOrCreateInstances(key, meshes);
          if (bucket == nullptr) {
            break;
          }
        }
        bucket->push_back(instance);
        ++instanceListStateFlags;
      }
    }
    PrepareBonePalettes();
  }

  void MeshRenderer::LeaveOutCovered(
    const ShadowTileCovered& covered
  )
  {
    if (covered.count == 0) {
      return;
    }
    for (auto& bucket : meshes) {
      MeshBatchInstanceVector& instances = bucket.second;
      MeshInstance** const kept =
        std::remove_if(instances.begin(), instances.end(), [&](const MeshInstance* const instance) {
        // One that a single camera sees is in no other tile.
        const moho::math::Sphere3f& sphere = instance->sphere;
        return instance->visibilityCamera == nullptr &&
          covered.Holds(sphere.Center.x, sphere.Center.y, sphere.Center.z, sphere.Radius);
      });
      const auto left = static_cast<std::size_t>(kept - instances.begin());
      instanceListStateFlags -= static_cast<std::uint32_t>(instances.size() - left);
      instances.resize(left);
    }
  }

  float MeshAutoLodPixels(
    const GeomCamera3& viewCamera
  ) noexcept
  {
    // viewport.r[3] is {x, y, width, height} in pixels.
    return viewCamera.viewport.r[3].z * viewCamera.lodScale;
  }

  void MeshRenderer::PrepareBonePalettes()
  {
    if (!HardwareMeshBatch::UsesBoneTexture()) {
      return;
    }
    const scfa::gal::CpuProfileScope profileBones("MeshBones");

    HardwareMeshBatch::BeginBonePalettes();
    const bool unskinnedToo = HardwareMeshBatch::PreparesRecords();
    for (const MeshBatchBucket& bucket : meshes) {
      // See RecycleBatchBuckets: an empty bucket's LOD may be released.
      const bool skinned = MeshBatchEntryIsSkinned(bucket);
      if (bucket.second.empty() || (!skinned && !unskinnedToo)) {
        continue;
      }

      // Every LOD batch is a HardwareMeshBatch (BuildHardwareMeshBatchForLod).
      std::shared_ptr<MeshBatch> batchHandle;
      if (skinned) {
        MeshBatchEntryLod(bucket)->GetSkinnedBatch(batchHandle);
      } else {
        MeshBatchEntryLod(bucket)->GetStaticBatch(batchHandle);
      }
      if (batchHandle) {
        static_cast<HardwareMeshBatch*>(batchHandle.get())->PrepareBonePalettes(bucket.second);
      }
    }
    HardwareMeshBatch::UploadBonePalettes();
  }
  namespace
  {
    /**
     * The distance fog parameters of a mesh effect compiled with
     * FAF_BONE_TEXTURE (see MeshRenderer::SetDistanceFog).
     */
    struct DistanceFogShaderVars
    {
      ShaderVar params{};
      ShaderVar color{};

      DistanceFogShaderVars()
      {
        RegisterShaderVar("fogParams", &params, "mesh");
        RegisterShaderVar("fogColor", &color, "mesh");
      }
    };

    [[nodiscard]] DistanceFogShaderVars& GetDistanceFogShaderVars()
    {
      // Never destroyed: the effect unlinks its shader-vars when it goes,
      // which may happen after static destruction would have run.
      static DistanceFogShaderVars* const vars = new DistanceFogShaderVars();
      return *vars;
    }
  } // namespace

  /**
   * Added in our engine implementation.
   */
  void MeshRenderer::SetDistanceFog(
    const bool enabled,
    const scfa::gal::Matrix* const projection,
    const float fogStart,
    const float fogEnd,
    const std::uint32_t fogColor
  )
  {
    DistanceFogShaderVars& vars = GetDistanceFogShaderVars();
    if (!vars.params.Exists()) {
      return;
    }

    float params[4] = {1.0f, 0.0f, 1.0f, 0.0f};
    if (enabled) {
      // A start at or past the end would divide by zero; this turns it into
      // the step the fog would converge on.
      constexpr float kMinimumFogRange = 1.0e-4f;
      const float range = std::max(fogEnd - fogStart, kMinimumFogRange);
      params[0] = fogEnd / range;
      params[1] = 1.0f / range;
      params[2] = (projection == nullptr || projection->r[2].w != 0.0f) ? 1.0f : 0.0f;
    }
    SetShaderVarMem(vars.params, 4u, params);

    constexpr float kChannelScale = 1.0f / 255.0f;
    const float color[3] = {
      static_cast<float>((fogColor >> 16u) & 0xFFu) * kChannelScale,
      static_cast<float>((fogColor >> 8u) & 0xFFu) * kChannelScale,
      static_cast<float>(fogColor & 0xFFu) * kChannelScale,
    };
    SetShaderVarMem(vars.color, 3u, color);
  }
} // namespace moho
