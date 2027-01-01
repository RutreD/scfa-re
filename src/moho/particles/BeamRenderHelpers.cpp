// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/particles/BeamRenderHelpers.h"

#include <utility>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <cstdlib>
#include <limits>
#include <new>
#include <stdexcept>
#include <string>

#include "scfa/core/utils/SharedPtrUtils.h"
#include "scfa/core/utils/Global.h"
#include "scfa/gal/EffectVariable.hpp"
#include "moho/console/CConCommand.h"
#include "moho/misc/ID3DDeviceResources.h"
#include "moho/math/QuaternionMath.h"
#include "moho/math/Sphere3.h"
#include "moho/render/EffectCover.h"
#include "moho/render/EffectCoverPatch.h"
#include "moho/render/camera/GeomCamera3.h"
#include "moho/render/ID3DTextureSheet.h"
#include "moho/render/d3d/CD3DDevice.h"
#include "moho/render/d3d/CD3DEffectTechnique.h"
#include "moho/render/d3d/RD3DTextureResource.h"
#include "moho/render/d3d/ShaderVar.h"
#include "moho/render/d3d/CD3DVertexFormat.h"
#include "moho/render/d3d/CD3DIndexSheet.h"
#include "moho/render/d3d/CD3DVertexSheet.h"
#include "moho/render/ID3DVertexStream.h"
#include "moho/render/d3d/D3DSingletonCleanup.h"
#include "moho/misc/ID3DDeviceResources.h"
#include "moho/particles/CWorldParticles.h"
#include "moho/particles/ParticleRenderBuckets.h"
#include "moho/particles/ParticleTrim.h"
#include "moho/particles/SWorldBeam.h"
#include "moho/resource/CParticleTexture.h"

namespace moho
{
  extern bool ren_Beams;
  extern bool efx_BeamCullAtDraw; // CEfxBeam.cpp
} // namespace moho

namespace
{
  moho::TConVar<bool> gTConVar_ren_Beams("ren_Beams", "Render the beam fx.", &moho::ren_Beams);

  moho::TConVar<bool> gTConVar_efx_BeamCullAtDraw(
    "efx_BeamCullAtDraw",
    "Beams are tested against the camera on screen when drawn, so they show as soon as the camera zooms in "
    "(0 = only against the camera the sim had, which can lag the screen by the replay lead).",
    &moho::efx_BeamCullAtDraw
  );

  constexpr const char* kParticleRendererSourcePath = __FILE__;
  constexpr const char* kUnreachableAssertText = "Entered the supposedly unreachable.";
  constexpr int kParticleSelectTechniqueAssertLine = 1359;
  constexpr int kParticleSelectTechniqueWithDragAssertLine = 1026;

  template <typename TType>
  [[nodiscard]] bool IsSharedHandleLessForBucket(
    const std::shared_ptr<TType>& lhs,
    const std::shared_ptr<TType>& rhs
  ) noexcept
  {
    if (lhs.get() == rhs.get()) {
      return false;
    }
    return lhs.owner_before(rhs);
  }

  template <typename TType>
  [[nodiscard]] bool AreSharedHandlesEquivalentForBucket(
    const std::shared_ptr<TType>& lhs,
    const std::shared_ptr<TType>& rhs
  ) noexcept
  {
    return lhs.get() == rhs.get();
  }

  [[nodiscard]] bool IsMsvc8StringLess(
    const fa::string& lhs,
    const fa::string& rhs
  ) noexcept
  {
    const char* const lhsData = lhs.data();
    const char* const rhsData = rhs.data();
    return std::lexicographical_compare(lhsData, lhsData + lhs.size(), rhsData, rhsData + rhs.size());
  }

  [[nodiscard]] moho::math::Vector3<float> LerpVector3(
    const moho::math::Vector3<float>& from,
    const moho::math::Vector3<float>& to,
    const float alpha
  ) noexcept
  {
    return moho::math::Vector3<float>{
      from.x + ((to.x - from.x) * alpha),
      from.y + ((to.y - from.y) * alpha),
      from.z + ((to.z - from.z) * alpha),
    };
  }

  [[nodiscard]] moho::math::Vector3<float> RotateVectorByOrientation(
    const moho::math::Vector3<float>& vector,
    const moho::math::Quaternion<float>& orientation
  ) noexcept
  {
    moho::math::Vector3<float> out{};
    // Use the same scalar-first quaternion rotation as entity/bone transforms.
    moho::MultQuadVec(&out, &vector, &orientation);
    return out;
  }

  [[nodiscard]] moho::SBeamVertex BuildBeamRenderVertex(
    const moho::math::Vector3<float>& worldPosition,
    const moho::math::Vector3<float>& axis,
    const float width,
    const moho::Vector4f& color,
    const float sideSign,
    const float repeatCoord,
    const float uShift,
    const float vShift
  ) noexcept
  {
    moho::SBeamVertex vertex{};
    vertex.worldPosition = worldPosition;
    vertex.axis = axis;
    vertex.width = width;
    vertex.color = color;
    vertex.sideSign = sideSign;
    vertex.repeatCoord = repeatCoord;
    vertex.uShift = uShift;
    vertex.vShift = vShift;
    return vertex;
  }

  /**
   * Registers one particle shader-var lane and returns the same shader-var
   * storage pointer.
   */
  [[nodiscard]] moho::ShaderVar* RegisterParticleShaderVarSlotA(
    const char* const effectFileName,
    const char* const variableName,
    moho::ShaderVar* const shaderVar
  )
  {
    moho::RegisterShaderVar(variableName, shaderVar, effectFileName);
    return shaderVar;
  }

  /**
   * Registers one particle shader-var lane and returns the same shader-var
   * storage pointer.
   */
  [[nodiscard]] moho::ShaderVar* RegisterParticleShaderVarSlotB(
    const char* const effectFileName,
    const char* const variableName,
    moho::ShaderVar* const shaderVar
  )
  {
    moho::RegisterShaderVar(variableName, shaderVar, effectFileName);
    return shaderVar;
  }

  [[nodiscard]] moho::ShaderVar& GetParticleTexture0ShaderVar()
  {
    static moho::ShaderVar shaderVar{};
    static bool initialized = false;
    if (!initialized) {
      (void)RegisterParticleShaderVarSlotA("particle", "ParticleTexture0", &shaderVar);
      initialized = true;
    }
    return shaderVar;
  }

  [[nodiscard]] moho::ShaderVar& GetParticleTexture1ShaderVar()
  {
    static moho::ShaderVar shaderVar{};
    static bool initialized = false;
    if (!initialized) {
      (void)RegisterParticleShaderVarSlotB("particle", "ParticleTexture1", &shaderVar);
      initialized = true;
    }
    return shaderVar;
  }

  [[nodiscard]] moho::ShaderVar& GetParticleDragEnabledShaderVar()
  {
    static moho::ShaderVar shaderVar{};
    static bool initialized = false;
    if (!initialized) {
      moho::RegisterShaderVar("DragEnabled", &shaderVar, "particle");
      initialized = true;
    }
    return shaderVar;
  }

  [[nodiscard]] const char* ResolveParticleTechniqueSuffix(
    const std::int32_t blendMode,
    const bool allowRefractSuffix,
    const int unreachableLine
  )
  {
    switch (blendMode) {
    case 0:
      return "_ALPHABLEND";
    case 1:
      return "_MODULATEINVERSE";
    case 2:
      return "_MODULATE2XINVERSE";
    case 3:
      return "_ADD";
    case 4:
      return "_PREMODALPHA";
    case 5:
      if (allowRefractSuffix) {
        return "_REFRACT";
      }
      break;
    default:
      break;
    }

    scfa::HandleAssertFailure(kUnreachableAssertText, unreachableLine, kParticleRendererSourcePath);
    return "_ALPHABLEND";
  }

  [[nodiscard]] std::string BuildBeamTechniqueName(
    const std::int32_t blendMode,
    const bool hasTwoTextures
  )
  {
    std::string techniqueName = hasTwoTextures ? "TBeam_TwoTexture" : "TBeam_OneTexture";
    techniqueName += ResolveParticleTechniqueSuffix(blendMode, false, 301);
    if (moho::effectcover::UsesTwin(blendMode)) {
      techniqueName += moho::effectcover::kTwinSuffix;
    }
    return techniqueName;
  }

  void BindBeamTextureShaderVar(
    moho::ShaderVar& shaderVar,
    const moho::TextureSheetHandle& textureSheet
  )
  {
    shaderVar.GetTexture(textureSheet);
  }

  void BindBeamTextureShaderVar(
    moho::ShaderVar& shaderVar,
    const moho::CParticleTexture::TextureResourceHandle& textureResource
  )
  {
    // RD3DTextureResource is an ID3DTextureSheet - bind it through the sheet
    // binder rather than resolving the texture handle by hand.
    shaderVar.GetTexture(textureResource);
  }
} // namespace

namespace moho
{
  bool ren_Beams = true;

  bool BeamBucketKeyLess::operator()(
    const SBeamBucketKey& lhs,
    const SBeamBucketKey& rhs
  ) noexcept
  {
    if (lhs.blendMode != rhs.blendMode) {
      return lhs.blendMode < rhs.blendMode;
    }

    if (IsSharedHandleLessForBucket(lhs.texture0, rhs.texture0)) {
      return true;
    }
    return IsSharedHandleLessForBucket(lhs.texture1, rhs.texture1);
  }

  /**
   * Allocates one beam-particle vertex sheet from device resources and swaps it
   * into the caller slot, deleting the old sheet when replaced.
   */
  void RecreateBeamParticleVertexSheet(
    CD3DVertexSheet*& vertexSheet,
    CD3DVertexFormat* const vertexFormat
  )
  {
    CD3DDevice* const device = D3D_GetDevice();
    ID3DDeviceResources* const resources = device->GetResources();
    CD3DVertexSheet* const newSheet = resources->NewVertexSheet(1U, 1000, vertexFormat);

    CD3DVertexSheet* const oldSheet = vertexSheet;
    if (newSheet != oldSheet && oldSheet != nullptr) {
      delete oldSheet;
    }

    vertexSheet = newSheet;
  }

  /**
   * Resolves beam textures into one bucket key and appends the beam payload
   * into the matching texture/blend bucket.
   */
  void AddBeamToTextureBuckets(
    BeamBucketMap& buckets,
    const SWorldBeam& beam
  )
  {
    if (!ren_Beams) {
      return;
    }

    SBeamBucketKey bucketKey{};

    CParticleTexture::TextureResourceHandle texture0{};
    if (beam.mTexture1.tex != nullptr) {
      beam.mTexture1.tex->GetTexture(texture0);
    }
    bucketKey.texture0 = texture0;

    CParticleTexture::TextureResourceHandle texture1{};
    if (beam.mTexture2.tex != nullptr) {
      beam.mTexture2.tex->GetTexture(texture1);
    }
    bucketKey.texture1 = texture1;
    bucketKey.blendMode = std::to_underlying(beam.mBlendMode);

    buckets[bucketKey].push_back(beam);
  }

  /**
   * Binds this trail bucket's two textures and selects its technique suffix by blend mode. Declared on the bucket
   * (ParticleRenderBuckets.h); defined here because the shader-variable accessors and the suffix table are this file's.
   */
  void STrailRenderBucket::SelectTechnique() const
  {
    BindBeamTextureShaderVar(GetParticleTexture0ShaderVar(), texture0);
    BindBeamTextureShaderVar(GetParticleTexture1ShaderVar(), texture1);

    std::string techniqueName(tag.data(), tag.size());
    techniqueName += ResolveParticleTechniqueSuffix(blendMode, false, kParticleSelectTechniqueAssertLine);
    if (effectcover::UsesTwin(blendMode)) {
      techniqueName += effectcover::kTwinSuffix;
    }

    CD3DDevice* const device = D3D_GetDevice();
    if (device != nullptr) {
      device->SelectTechnique(techniqueName.c_str());
    }
  }

  /**
   * As above for a particle bucket, plus the drag flag as a canonical 4-byte shader integer (0 or 1), and the extra
   * `_REFRACT` suffix.
   */
  bool SParticleRenderBucket::SelectTechnique(
    const ParticleTechnique version
  ) const
  {
    const std::int32_t drag = dragEnabled ? 1 : 0;
    ShaderVar& dragEnabledShaderVar = GetParticleDragEnabledShaderVar();
    if (dragEnabledShaderVar.Exists()) {
      dragEnabledShaderVar.mEffectVariable->SetValue(&drag, sizeof(drag));
    }

    BindBeamTextureShaderVar(GetParticleTexture0ShaderVar(), texture0);
    BindBeamTextureShaderVar(GetParticleTexture1ShaderVar(), texture1);

    const std::string techniqueName = TechniqueName(version);
    CD3DDevice* const device = D3D_GetDevice();
    if (device == nullptr) {
      return false;
    }
    if (version == ParticleTechnique::Vertices) {
      CD3DEffect* const effect = device->GetCurEffect();
      if (effect == nullptr || !effect->HasTechnique(techniqueName.c_str())) {
        return false;
      }
    }
    device->SelectTechnique(techniqueName.c_str());
    return true;
  }

  std::string SParticleRenderBucket::TechniqueName(
    const ParticleTechnique version
  ) const
  {
    std::string name(tag.data(), tag.size());
    name += ResolveParticleTechniqueSuffix(blendMode, true, kParticleSelectTechniqueWithDragAssertLine);
    if (version == ParticleTechnique::LowResolution) {
      name += "_LR";
    } else if (version == ParticleTechnique::Vertices) {
      name += "_XV";
    }
    if (effectcover::UsesTwin(blendMode)) {
      name += effectcover::kTwinSuffix;
    }
    return name;
  }

  ShaderVar& GetParticleMergeRunsShaderVar()
  {
    static ShaderVar shaderVar{};
    static const bool initialized = RegisterShaderVar("ScfaMergeRuns", &shaderVar, "particle") != nullptr;
    (void)initialized;
    return shaderVar;
  }

  bool SelectMergedParticleTechnique(
    const char* const technique,
    const float* const runs,
    const std::uint32_t runCount
  )
  {
    CD3DDevice* const device = D3D_GetDevice();
    ShaderVar& variable = GetParticleMergeRunsShaderVar();
    if (device == nullptr || !variable.Exists()) {
      return false;
    }
    variable.mEffectVariable->SetVectorArray(runCount / 2U, runs);
    device->SelectTechnique(technique);
    return true;
  }

  ShaderVar& GetParticleShapesShaderVar()
  {
    static ShaderVar shaderVar{};
    static const bool initialized = RegisterShaderVar("ScfaTrimHulls", &shaderVar, "particle") != nullptr;
    (void)initialized;
    return shaderVar;
  }

  bool SetParticleShapes(
    const float* const shapes,
    const std::uint32_t count
  )
  {
    ShaderVar& variable = GetParticleShapesShaderVar();
    if (!variable.Exists()) {
      return false;
    }
    variable.mEffectVariable->SetVectorArray(count * particletrim::kVectors, shapes);
    return true;
  }

  void SetParticleTrimView(
    const float width,
    const float height
  )
  {
    static ShaderVar variable{};
    static const bool initialized = RegisterShaderVar("ScfaTrimView", &variable, "particle") != nullptr;
    (void)initialized;
    if (variable.Exists()) {
      const float half[4] = {0.5f * width, 0.5f * height, 0.0f, 0.0f};
      variable.mEffectVariable->SetVector(half);
    }
  }

  /**
   * Interpolates one beam segment and emits four packed render vertices that
   * form one billboarded beam quad.
   */
  void EmitInterpolatedBeamQuadVertices(
    const SWorldBeam& beam,
    const float frameAlpha,
    BeamVertexArray& outVertices
  )
  {
    moho::math::Vector3<float> startWorldPosition{};
    moho::math::Vector3<float> endWorldPosition{};
    InterpolateBeamEnds(beam, frameAlpha, startWorldPosition, endWorldPosition);
    EmitBeamQuadVertices(beam, startWorldPosition, endWorldPosition, outVertices);
  }

  void InterpolateBeamEnds(
    const SWorldBeam& beam,
    const float frameAlpha,
    moho::math::Vector3<float>& outStart,
    moho::math::Vector3<float>& outEnd
  )
  {
    const float interpolation = std::min(beam.mLastInterpolation * frameAlpha, 1.0f);

    // The first sample is the committed sim transform, the second is pending.
    // QuatLERP blends its second argument toward its first as alpha increases.
    moho::math::Quaternion<float> startOrientation{};
    (void)QuatLERP(&beam.mLastStart.orient_, &beam.mCurStart.orient_, &startOrientation, interpolation);
    const moho::math::Vector3<float> startBasePosition =
      LerpVector3(beam.mCurStart.pos_, beam.mLastStart.pos_, interpolation);
    const moho::math::Vector3<float> startWorldPosition =
      moho::math::Vector3<float>::Add(startBasePosition, RotateVectorByOrientation(beam.mStart, startOrientation));

    moho::math::Quaternion<float> endOrientation = startOrientation;
    moho::math::Vector3<float> endBasePosition = startBasePosition;
    if (beam.mFromStart) {
      (void)QuatLERP(&beam.mLastEnd.orient_, &beam.mCurEnd.orient_, &endOrientation, interpolation);
      endBasePosition = LerpVector3(beam.mCurEnd.pos_, beam.mLastEnd.pos_, interpolation);
    }

    outStart = startWorldPosition;
    outEnd = moho::math::Vector3<float>::Add(endBasePosition, RotateVectorByOrientation(beam.mEnd, endOrientation));
  }

  bool BeamOnScreen(
    const moho::math::Vector3<float>& start,
    const moho::math::Vector3<float>& end,
    const float maxDepth,
    const GeomCamera3& camera
  )
  {
    if (maxDepth > 0.0f) {
      const float depth =
        std::min(camera.viewport.ProjectViewportDepthRow1(start), camera.viewport.ProjectViewportDepthRow1(end));
      if (depth > maxDepth) {
        return false;
      }
    }
    // Either end with CEfxBeam's 15-unit margin, or the sphere around the whole segment: a long beam whose two ends are
    // off screen can still cross it.
    moho::math::Sphere3f sphere{};
    sphere.Radius = 15.0f;
    sphere.Center = start;
    if (camera.solid2.Intersects(sphere)) {
      return true;
    }
    sphere.Center = end;
    if (camera.solid2.Intersects(sphere)) {
      return true;
    }
    sphere.Center = {(start.x + end.x) * 0.5f, (start.y + end.y) * 0.5f, (start.z + end.z) * 0.5f};
    const float dx = end.x - sphere.Center.x;
    const float dy = end.y - sphere.Center.y;
    const float dz = end.z - sphere.Center.z;
    sphere.Radius = std::sqrt((dx * dx) + (dy * dy) + (dz * dz)) + 15.0f;
    return camera.solid2.Intersects(sphere);
  }

  void EmitBeamQuadVertices(
    const SWorldBeam& beam,
    const moho::math::Vector3<float>& startWorldPosition,
    const moho::math::Vector3<float>& endWorldPosition,
    BeamVertexArray& outVertices
  )
  {
    moho::math::Vector3<float> axis = moho::math::Vector3<float>::Sub(startWorldPosition, endWorldPosition);
    float repeatCoord = 1.0f;
    if (beam.mRepeatRate != 0.0f) {
      repeatCoord = moho::math::Vector3<float>::Length(axis) * beam.mRepeatRate;
    }
    moho::math::Vector3<float>::Normalize(axis);
    const moho::math::Vector3<float> oppositeAxis = moho::math::Vector3<float>::Scale(axis, -1.0f);

    outVertices.push_back(BuildBeamRenderVertex(
      startWorldPosition, axis, beam.mWidth, beam.mStartColor, 1.0f, 0.0f, beam.mUShift, beam.mVShift
    ));
    outVertices.push_back(BuildBeamRenderVertex(
      endWorldPosition, axis, beam.mWidth, beam.mEndColor, 1.0f, repeatCoord, beam.mUShift, beam.mVShift
    ));
    outVertices.push_back(BuildBeamRenderVertex(
      endWorldPosition, oppositeAxis, beam.mWidth, beam.mEndColor, 0.0f, repeatCoord, beam.mUShift, beam.mVShift
    ));
    outVertices.push_back(BuildBeamRenderVertex(
      startWorldPosition, oppositeAxis, beam.mWidth, beam.mStartColor, 0.0f, 0.0f, beam.mUShift, beam.mVShift
    ));
  }

  /**
   * Renders the active beam buckets into the shared vertex/index sheets using
   * beam-technique selection and 1000-vertex batching.
   */
  [[nodiscard]] bool DrawBeamParticle(
    SBeamBucketContainer& beams,
    const float frameAlpha,
    const bool disable,
    const GeomCamera3* const camera
  )
  {
    if (!ren_Beams || disable) {
      return false;
    }

    if (beams.mVertexSheet == nullptr) {
      CD3DDevice* const device = D3D_GetDevice();
      if (device == nullptr) {
        return false;
      }

      ID3DDeviceResources* const resources = device->GetResources();
      if (resources == nullptr) {
        return false;
      }

      CD3DVertexFormat* const vertexFormat = resources->GetVertexFormat(13);
      if (vertexFormat == nullptr) {
        return false;
      }

      RecreateBeamParticleVertexSheet(beams.mVertexSheet, vertexFormat);
    }

    if (beams.mVertexSheet == nullptr) {
      return false;
    }

    // Beams index through `sIndexSheet`, the sheet `func_InitSharedIndexSheet`
    // fills FORWARD - quad q at indices [6q, 6q+6) - which is why the draw
    // below starts at index 0. That is a different singleton from
    // `indexSheet1`, the trail sheet `func_CreateIndexSheet1` fills back to
    // front so that `DrawTrailSegmentBatch` can read it from the tail. Using
    // the trail sheet here handed every beam the indices of quad 0x3FFF
    // downwards - vertex numbers around 65532 against a 1000-vertex beam buffer
    // - so no beam produced a visible triangle.
    ID3DIndexSheet* const sharedIndexSheet = func_GetSharedIndexSheet();
    if (sharedIndexSheet == nullptr) {
      return false;
    }

    bool didDraw = false;
    BeamVertexArray vertices{};

    for (auto bucketIt = beams.mBuckets.begin(); bucketIt != beams.mBuckets.end(); ++bucketIt) {
      const SBeamBucketKey& bucketKey = bucketIt->first;
      const fa::vector<SWorldBeam>& beamList = bucketIt->second;
      if (beamList.empty()) {
        continue;
      }

      vertices.clear();
      // Four vertices per beam are known before expansion. Reserve once so
      // dense construction effects do not repeatedly copy the growing array.
      vertices.reserve(beamList.size() * 4U);
      const bool cullAtDraw = efx_BeamCullAtDraw && camera != nullptr;
      for (const SWorldBeam& beam : beamList) {
        moho::math::Vector3<float> start{};
        moho::math::Vector3<float> end{};
        InterpolateBeamEnds(beam, frameAlpha, start, end);
        if (cullAtDraw && beam.mTestOnScreen && !BeamOnScreen(start, end, beam.mMaxDepth, *camera)) {
          continue;
        }
        EmitBeamQuadVertices(beam, start, end, vertices);
      }

      const std::int32_t totalVertices = static_cast<std::int32_t>(vertices.size());
      if (totalVertices <= 0) {
        continue;
      }

      BindBeamTextureShaderVar(GetParticleTexture0ShaderVar(), bucketKey.texture0);
      BindBeamTextureShaderVar(GetParticleTexture1ShaderVar(), bucketKey.texture1);

      CD3DDevice* const device = D3D_GetDevice();
      if (device == nullptr) {
        continue;
      }

      const std::string techniqueName =
        BuildBeamTechniqueName(bucketKey.blendMode, bucketKey.texture1.get() != nullptr);
      device->SelectTechnique(techniqueName.c_str());

      const SBeamVertex* const sourceVertices = vertices.empty() ? nullptr : &vertices[0];
      std::int32_t remainingVertices = totalVertices;
      std::int32_t vertexOffset = 0;

      while (remainingVertices > 0 && sourceVertices != nullptr) {
        const std::int32_t batchVertices = std::min<std::int32_t>(remainingVertices, 1000);
        const std::int32_t quadCount = batchVertices / 4;
        if (quadCount <= 0) {
          break;
        }

        ID3DVertexStream* const vertexStream = beams.mVertexSheet->GetVertStream(0U);
        if (vertexStream == nullptr) {
          break;
        }

        void* const mappedVertices = vertexStream->Lock(0, batchVertices, false, true);
        if (mappedVertices == nullptr) {
          break;
        }

        // Raw GPU upload: beam vertex blob into the locked stream.
        std::copy_n(
          sourceVertices + vertexOffset,
          static_cast<std::size_t>(batchVertices),
          static_cast<SBeamVertex*>(mappedVertices)
        );
        vertexStream->Unlock();

        SD3DVertexRange vertexSheetView{};
        vertexSheetView.sheet = beams.mVertexSheet;
        vertexSheetView.startVertex = 0;
        vertexSheetView.baseVertex = 0;
        vertexSheetView.endVertex = batchVertices - 1;

        SD3DIndexRange indexSheetView{};
        indexSheetView.sheet = sharedIndexSheet;
        indexSheetView.startIndex = 0;
        indexSheetView.indexCount = 6 * quadCount;

        std::int32_t primitiveType = 4;
        (void)device->DrawTriangleList(&vertexSheetView, &indexSheetView, &primitiveType);

        didDraw = true;
        vertexOffset += batchVertices;
        remainingVertices -= batchVertices;
      }
    }

    return didDraw;
  }

  /**
   * Strict-weak ordering comparator for world-particle bucket keys.
   */
  bool IsParticleBucketKeyRhsLessThanLhs(
    const SParticleBucketKey& lhs,
    const SParticleBucketKey& rhs
  ) noexcept
  {
    if (lhs.sortScalar != rhs.sortScalar) {
      return lhs.sortScalar > rhs.sortScalar;
    }

    if (lhs.dragEnabled != rhs.dragEnabled) {
      return rhs.dragEnabled < lhs.dragEnabled;
    }

    if (lhs.blendMode != rhs.blendMode) {
      return rhs.blendMode < lhs.blendMode;
    }

    if (lhs.zMode != rhs.zMode) {
      return rhs.zMode < lhs.zMode;
    }

    if (AreSharedHandlesEquivalentForBucket(lhs.texture0, rhs.texture0)) {
      if (AreSharedHandlesEquivalentForBucket(lhs.texture1, rhs.texture1)) {
        return IsMsvc8StringLess(rhs.tag, lhs.tag);
      }
      return IsSharedHandleLessForBucket(rhs.texture1, lhs.texture1);
    }

    return IsSharedHandleLessForBucket(rhs.texture0, lhs.texture0);
  }

  /**
   * Equality comparator for world-particle bucket keys.
   */
  bool AreParticleBucketKeysEquivalent(
    const SParticleBucketKey& lhs,
    const SParticleBucketKey& rhs
  ) noexcept
  {
    return lhs.sortScalar == rhs.sortScalar && lhs.dragEnabled == rhs.dragEnabled && lhs.blendMode == rhs.blendMode &&
      lhs.zMode == rhs.zMode && AreSharedHandlesEquivalentForBucket(lhs.texture0, rhs.texture0) &&
      AreSharedHandlesEquivalentForBucket(lhs.texture1, rhs.texture1) && lhs.tag == rhs.tag;
  }

  /**
   * Copies one world-particle bucket key into destination storage while
   * preserving weak-handle control semantics for both texture lanes.
   */
  SParticleBucketKey* CopyParticleBucketKey(
    SParticleBucketKey* const destination,
    const SParticleBucketKey* const source
  ) noexcept
  {
    if (destination == nullptr || source == nullptr) {
      return destination;
    }

    destination->sortScalar = source->sortScalar;
    destination->dragEnabled = source->dragEnabled;

    destination->texture0 = source->texture0;
    destination->texture1 = source->texture1;

    destination->tag = source->tag;
    destination->blendMode = source->blendMode;
    destination->zMode = source->zMode;
    return destination;
  }

  /**
   * Builds one trail bucket key from one `STrail` runtime payload.
   */
  STrailBucketKey* InitializeTrailBucketKeyFromTrail(
    STrailBucketKey* const key,
    const SWorldTrail& trail
  )
  {
    if (key == nullptr) {
      return nullptr;
    }

    key->texture0.reset();
    key->texture1.reset();
    key->tag = fa::string{};

    key->sortScalar = trail.mSortOrder;

    CParticleTexture::TextureResourceHandle texture0{};
    if (trail.mTexture.tex != nullptr) {
      trail.mTexture.tex->GetTexture(texture0);
    }
    key->texture0 = texture0;

    CParticleTexture::TextureResourceHandle texture1{};
    if (trail.mRampTexture.tex != nullptr) {
      trail.mRampTexture.tex->GetTexture(texture1);
    }
    key->texture1 = texture1;

    key->tag.assign_owned(trail.mTypeTag != nullptr ? trail.mTypeTag : "");
    key->blendMode = trail.mBlendMode;
    return key;
  }

  /**
   * Strict-weak ordering comparator for trail bucket keys.
   */
  bool IsTrailBucketKeyRhsLessThanLhs(
    const STrailBucketKey& lhs,
    const STrailBucketKey& rhs
  ) noexcept
  {
    if (lhs.sortScalar != rhs.sortScalar) {
      return lhs.sortScalar > rhs.sortScalar;
    }

    // Signed integer compare -- not the float compare the sort scalar above
    // gets.
    if (lhs.blendMode != rhs.blendMode) {
      return rhs.blendMode < lhs.blendMode;
    }

    if (AreSharedHandlesEquivalentForBucket(lhs.texture0, rhs.texture0)) {
      if (AreSharedHandlesEquivalentForBucket(lhs.texture1, rhs.texture1)) {
        return IsMsvc8StringLess(rhs.tag, lhs.tag);
      }
      return IsSharedHandleLessForBucket(rhs.texture1, lhs.texture1);
    }

    return IsSharedHandleLessForBucket(rhs.texture0, lhs.texture0);
  }

  /**
   * Equality comparator for trail bucket keys.
   */
  bool AreTrailBucketKeysEquivalent(
    const STrailBucketKey& lhs,
    const STrailBucketKey& rhs
  ) noexcept
  {
    return lhs.sortScalar == rhs.sortScalar && lhs.blendMode == rhs.blendMode &&
      AreSharedHandlesEquivalentForBucket(lhs.texture0, rhs.texture0) &&
      AreSharedHandlesEquivalentForBucket(lhs.texture1, rhs.texture1) && lhs.tag == rhs.tag;
  }

  /**
   * Copies one world-trail bucket key into destination storage while
   * preserving weak-handle control semantics for both texture lanes.
   */
  STrailBucketKey* CopyTrailBucketKey(
    STrailBucketKey* const destination,
    const STrailBucketKey* const source
  ) noexcept
  {
    if (destination == nullptr || source == nullptr) {
      return destination;
    }

    destination->sortScalar = source->sortScalar;
    destination->texture0 = source->texture0;
    destination->texture1 = source->texture1;
    destination->tag = source->tag;
    destination->blendMode = source->blendMode;
    return destination;
  }

  /**
   * Releases one world-particle bucket key resource lane.
   */
  void ResetParticleBucketKeyResources(
    SParticleBucketKey& key
  )
  {
    key.tag.tidy(true, 0U);
    key.texture1.reset();
    key.texture0.reset();
  }

  /**
   * Releases one world-trail bucket key resource lane.
   */
  void ResetTrailBucketKeyResources(
    STrailBucketKey& key
  )
  {
    key.tag.tidy(true, 0U);
    key.texture1.reset();
    key.texture0.reset();
  }
} // namespace moho

namespace moho
{
  namespace
  {
    /**
     * Fetches the first stream of `sheet` through its typed virtual
     * `GetVertStream(0)` slot.
     */
    [[nodiscard]] ID3DVertexStream* FetchPrimaryVertexStream(
      CD3DVertexSheet* const sheet
    )
    {
      return sheet->GetVertStream(0u);
    }
  } // namespace

  /**
   * If the context currently holds a live write cursor, unlocks the
   * first vertex stream of `sheet` and clears the cursor.
   */
  void BeamDrawContext::EndMap()
  {
    if (writeCursor != nullptr) {
      ID3DVertexStream* const stream = FetchPrimaryVertexStream(sheet);
      stream->Unlock();
      writeCursor = nullptr;
    }
  }

  /**
   * Ends any active map session, then releases the owning vertex sheet through its deleting-destructor thunk (vtable
   * slot 0 with `deleteFlag = 1`) and nulls the sheet pointer so the context is safe to reinitialize.
   */
  void BeamDrawContext::Teardown()
  {
    EndMap();
    if (sheet != nullptr) {
      delete sheet;
      sheet = nullptr;
    }
  }

  namespace
  {
    [[nodiscard, maybe_unused]] bool FlushBeamQuadDrawImpl(
      moho::BeamDrawContext& context,
      const int quadCount
    )
    {
      if (context.writeCursor != nullptr) {
        ID3DVertexStream* const stream = FetchPrimaryVertexStream(context.sheet);
        stream->Unlock();
        context.writeCursor = nullptr;
      }

      SD3DVertexRange vertexView{};
      vertexView.sheet = context.sheet;
      vertexView.startVertex = 0;
      vertexView.baseVertex = 0;
      vertexView.endVertex = (4 * quadCount) - 1;

      SD3DIndexRange indexView{};
      indexView.sheet = func_GetSharedIndexSheet();
      indexView.startIndex = 0;
      indexView.indexCount = 6 * quadCount;

      std::int32_t primitiveType = 4; // D3DPT_TRIANGLELIST
      CD3DDevice* const device = D3D_GetDevice();
      return device->DrawTriangleList(&vertexView, &indexView, &primitiveType);
    }
  } // namespace

  /**
   * Fetches vertex format 3 from the device resources, ensures the shared `sVertexStream` singleton is live (creating
   * it via `func_CreateSharedVertexStream` on first miss).
   */
  CD3DVertexSheet* BeamDrawContext::CreateVertexSheet()
  {
    CD3DDevice* const device = D3D_GetDevice();
    ID3DDeviceResources* const resources = device->GetResources();
    CD3DVertexFormat* const vertexFormat = resources->GetVertexFormat(3);

    if (sVertexStream.get() == nullptr) {
      func_CreateSharedVertexStream(vertexFormat);
    }

    CD3DVertexStream* streamArray[2]{nullptr, sVertexStream.get()};
    CD3DDevice* const device2 = D3D_GetDevice();
    ID3DDeviceResources* const resources2 = device2->GetResources();
    CD3DVertexSheet* const newSheet = resources2->Func6(1u, maxVertexCount, vertexFormat, streamArray);

    CD3DVertexSheet* const oldSheet = sheet;
    if (newSheet != oldSheet && oldSheet != nullptr) {
      delete oldSheet;
    }
    sheet = newSheet;
    return oldSheet;
  }

  /**
   * Lazy first-use initializer: when the context has no sheet, seeds the quad-count / vertex-count / cursor lanes,
   * builds the shared vertex sheet, and primes the shared index sheet.
   */
  void BeamDrawContext::Initialize(
    const int quadCapacity
  )
  {
    if (sheet != nullptr) {
      return;
    }
    maxQuadCount = quadCapacity;
    maxVertexCount = 4 * quadCapacity;
    writeCursor = nullptr;
    (void)CreateVertexSheet();
    func_InitSharedIndexSheet();
  }
} // namespace moho
