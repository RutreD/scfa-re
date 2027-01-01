// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

#include <memory>
#include "legacy/containers/Map.h"
#include "legacy/containers/Vector.h"
#include "legacy/containers/String.h"
#include "moho/math/Vector4f.h"
#include "moho/particles/SWorldBeam.h"
#include "moho/particles/CParticleTextureCountedPtr.h"
#include "moho/particles/SWorldTrail.h"
#include "moho/particles/SWorldParticle.h"
#include "moho/resource/CParticleTexture.h"
#include "moho/math/Vector3.h"
#include "moho/render/d3d/ShaderVar.h"

namespace moho
{
  struct SBeamBucketContainer;
  struct GeomCamera3;
  class ID3DTextureSheet;
  class CD3DVertexFormat;
  class CD3DVertexSheet;

  /**
   * One batching quad writer over a `CD3DVertexSheet`: reserve a sheet sized
   * for `maxQuadCount` quads, map its first vertex stream, append quads through
   * the write cursor, then flush one indexed triangle-list draw for everything
   * appended since the map.
   *
   * That is a research task on the owner, not on this object: its own shape is
   * fully determined by the nine bodies.
   */
  struct BeamDrawContext
  {
    CD3DVertexSheet* sheet = nullptr;
    std::int32_t maxQuadCount = 0;
    std::int32_t maxVertexCount = 0; // always 4 * maxQuadCount
    std::int32_t quadCount = 0;      // appended since the last BeginMap
    float* writeCursor = nullptr;    // null outside a map session

    /**
     * Lazy first-use setup, a no-op once a sheet exists: records the quad capacity and derives the vertex capacity as
     * `4 * quadCount`.
     */
    void Initialize(int quadCount);

    /**
     * Unlocks the vertex stream and clears the cursor, if a map session is live.
     */
    void EndMap();

    /**
     * Ends any map session, then releases the vertex sheet through its
     * deleting-destructor thunk and nulls it, leaving the context reusable.
     */
    void Teardown();

    /**
     * Builds a fresh vertex sheet for the current vertex capacity from vertex format 3 and the shared vertex stream,
     * installs it and releases the one it replaced. Returns the old sheet.
     */
    CD3DVertexSheet* CreateVertexSheet();
  };

  using TextureSheetHandle = std::shared_ptr<ID3DTextureSheet>;

  /**
   * Map key for the beam render buckets: the two texture sheets a beam draws
   * with, plus its blend mode.
   */
  struct SBeamBucketKey
  {
    TextureSheetHandle texture0;
    TextureSheetHandle texture1;
    std::int32_t blendMode = 0;
  };

  /**
   * Comparator lane for `SBeamBucketKey`, matching binary ordering:
   * blend mode first, then texture ownership lanes.
   */
  struct BeamBucketKeyLess
  {
    [[nodiscard]] static bool operator()(const SBeamBucketKey& lhs, const SBeamBucketKey& rhs) noexcept;
  };

  /**
   * The legacy tree keeps the map the same size in every build configuration,
   * which `std::map` does only under `_ITERATOR_DEBUG_LEVEL=2`.
   */
  using BeamBucketMap = fa::map<SBeamBucketKey, fa::vector<SWorldBeam>, BeamBucketKeyLess>;

  /**
   * One packed beam-vertex lane emitted by beam interpolation helper paths.
   */
  struct SBeamVertex
  {
    moho::math::Vector3<float> worldPosition;
    moho::math::Vector3<float> axis;
    float width;
    Vector4f color;
    float sideSign;
    float repeatCoord;
    float uShift;
    float vShift;
  };

  static_assert(offsetof(SBeamVertex, worldPosition) == 0x00, "SBeamVertex::worldPosition offset must be 0x00");
  static_assert(offsetof(SBeamVertex, axis) == 0x0C, "SBeamVertex::axis offset must be 0x0C");
  static_assert(offsetof(SBeamVertex, width) == 0x18, "SBeamVertex::width offset must be 0x18");
  static_assert(offsetof(SBeamVertex, color) == 0x1C, "SBeamVertex::color offset must be 0x1C");
  static_assert(offsetof(SBeamVertex, sideSign) == 0x2C, "SBeamVertex::sideSign offset must be 0x2C");
  static_assert(offsetof(SBeamVertex, repeatCoord) == 0x30, "SBeamVertex::repeatCoord offset must be 0x30");
  static_assert(offsetof(SBeamVertex, uShift) == 0x34, "SBeamVertex::uShift offset must be 0x34");
  static_assert(offsetof(SBeamVertex, vShift) == 0x38, "SBeamVertex::vShift offset must be 0x38");
  static_assert(sizeof(SBeamVertex) == 0x3C, "SBeamVertex size must be 0x3C");

  using BeamVertexArray = fa::vector<SBeamVertex>;

  /**
   * Map key for world-particle render buckets: the bucket's whole identity --
   * everything `SParticleRenderBucket` carries before its pending-work
   * lanes, in the same order -- with the sort scalar prepended so the map
   * orders by draw order first.
   */
  struct SParticleBucketKey
  {
    float sortScalar = 0.0f;
    bool dragEnabled = false; // SWorldParticle::mDragEnabled
    TextureSheetHandle texture0;
    TextureSheetHandle texture1;
    fa::string tag;
    std::int32_t blendMode = 0;
    std::int32_t zMode = 0;
  };

  /**
   * Map key for world-trail render buckets: the same shape as
   * `SParticleBucketKey` minus the two lanes a trail has no use for (the
   * drag flag and the z mode), and again the bucket's own identity with the
   * sort scalar prepended.
   */
  struct STrailBucketKey
  {
    float sortScalar = 0.0f;
    TextureSheetHandle texture0;
    TextureSheetHandle texture1;
    fa::string tag;
    /**
     * Blueprint `BlendMode`, copied straight out of `SWorldTrail::mBlendMode`.
     * A `std::int32_t`, not a float: `IsTrailBucketKeyRhsLessThanLhs` loads
     * this lane with `mov`/`cmp`/`setl`, a signed integer compare, where it
     * loads `sortScalar` with `movss`/`ucomiss`.
     */
    std::int32_t blendMode = 0;
  };

  // The two `ParticleTechniqueSelection*Runtime` structs that used to sit here
  // were not types. They duplicated, field for field, the leading 0x30 / 0x34
  // bytes of `STrailRenderBucket` and `SParticleRenderBucket`, so that the two
  // technique selectors could be spelled as free functions taking a copy. Both
  // selectors are now `SelectTechnique()` members on the buckets
  // (ParticleRenderBuckets.h), which also retires a per-bucket, per-frame copy
  // of an `fa::string` and two texture handle retains.

  /**
   * Allocates one beam-particle vertex sheet from device resources and swaps it
   * into the caller slot, deleting the old sheet when replaced.
   */
  void RecreateBeamParticleVertexSheet(CD3DVertexSheet*& vertexSheet, CD3DVertexFormat* vertexFormat);

  /**
   * Added in our engine implementation (`ren_ParticleMerge`): selects a merged technique and hands it the draw's runs,
   * two floats each (particlemerge::Group::table). False when the effect has no place for them.
   */
  bool SelectMergedParticleTechnique(const char* technique, const float* runs, std::uint32_t runCount);

  /**
   * The shader variable those go to.
   */
  [[nodiscard]] ShaderVar& GetParticleMergeRunsShaderVar();

  /**
   * Added in our engine implementation (`ren_ParticleTrim`): hands the effect the shapes of the next draw's particles
   * (particletrim::WriteShape), one for each of its runs. False when it has no place for them.
   */
  bool SetParticleShapes(const float* shapes, std::uint32_t count);

  /**
   * The shader variable those go to.
   */
  [[nodiscard]] ShaderVar& GetParticleShapesShaderVar();

  /**
   * The size of the viewport the particles are drawn into, which decides on their shapes.
   */
  void SetParticleTrimView(float width, float height);

  /**
   * Resolves beam textures into one bucket key and appends the beam payload
   * into the matching texture/blend bucket.
   */
  void AddBeamToTextureBuckets(BeamBucketMap& buckets, const SWorldBeam& beam);

  /**
   * Interpolates one beam segment and emits four packed render vertices that
   * form one billboarded beam quad.
   */
  void EmitInterpolatedBeamQuadVertices(const SWorldBeam& beam, float frameAlpha, BeamVertexArray& outVertices);

  /**
   * The beam's two world endpoints in this frame. Added in our engine implementation.
   */
  void InterpolateBeamEnds(
    const SWorldBeam& beam,
    float frameAlpha,
    moho::math::Vector3<float>& outStart,
    moho::math::Vector3<float>& outEnd
  );

  /**
   * The beam's quad (four vertices) between two world endpoints. Added in our engine implementation.
   */
  void EmitBeamQuadVertices(
    const SWorldBeam& beam,
    const moho::math::Vector3<float>& startWorldPosition,
    const moho::math::Vector3<float>& endWorldPosition,
    BeamVertexArray& outVertices
  );

  /**
   * CEfxBeam's depth test, and its view test on both ends and the whole segment (efx_BeamCullAtDraw). Added in our
   * engine implementation.
   */
  [[nodiscard]] bool BeamOnScreen(
    const moho::math::Vector3<float>& start,
    const moho::math::Vector3<float>& end,
    float maxDepth,
    const GeomCamera3& camera
  );

  /**
   * Renders the active beam buckets into the shared vertex/index sheets using
   * beam-technique selection and 1000-vertex batching. With efx_BeamCullAtDraw, a beam outside `camera` is skipped.
   */
  [[nodiscard]] bool
  DrawBeamParticle(SBeamBucketContainer& beams, float frameAlpha, bool disable, const GeomCamera3* camera);

  /**
   * Strict-weak ordering comparator for world-particle bucket keys.
   */
  [[nodiscard]] bool
  IsParticleBucketKeyRhsLessThanLhs(const SParticleBucketKey& lhs, const SParticleBucketKey& rhs) noexcept;

  /**
   * Equality comparator for world-particle bucket keys.
   */
  [[nodiscard]] bool
  AreParticleBucketKeysEquivalent(const SParticleBucketKey& lhs, const SParticleBucketKey& rhs) noexcept;

  /**
   * Copies one world-particle bucket key into destination storage while
   * preserving weak-handle control semantics for both texture lanes.
   */
  SParticleBucketKey* CopyParticleBucketKey(SParticleBucketKey* destination, const SParticleBucketKey* source) noexcept;

  /**
   * Builds one trail bucket key from one `STrail` runtime payload.
   */
  STrailBucketKey* InitializeTrailBucketKeyFromTrail(STrailBucketKey* key, const SWorldTrail& trail);

  /**
   * Strict-weak ordering comparator for trail bucket keys.
   */
  [[nodiscard]] bool IsTrailBucketKeyRhsLessThanLhs(const STrailBucketKey& lhs, const STrailBucketKey& rhs) noexcept;

  /**
   * Equality comparator for trail bucket keys.
   */
  [[nodiscard]] bool AreTrailBucketKeysEquivalent(const STrailBucketKey& lhs, const STrailBucketKey& rhs) noexcept;

  /**
   * Copies one world-trail bucket key into destination storage while
   * preserving weak-handle control semantics for both texture lanes.
   */
  STrailBucketKey* CopyTrailBucketKey(STrailBucketKey* destination, const STrailBucketKey* source) noexcept;

  /**
   * Releases one world-particle bucket key resource lane.
   */
  void ResetParticleBucketKeyResources(SParticleBucketKey& key);

  /**
   * Releases one world-trail bucket key resource lane.
   */
  void ResetTrailBucketKeyResources(STrailBucketKey& key);
} // namespace moho
