// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation.
//
// The GPU-driven part of gal: buffers shaders read (and compute shaders write),
// engine-owned shader programs that pull their vertices from those buffers,
// compute dispatches, and draws whose counts come from a buffer. A backend
// that implements them says so through `Device::GetGpuDrivenFeatures()`; the
// base `Device` answers 0 and turns every call into a no-op, so a caller always
// asks first and keeps its original path when the answer is 0.
//
// The binding model is deliberately small and fixed, so every backend can map
// it the same way:
//   b0         one constant block, copied at the call (`GpuBindings::constants`)
//   t0..t3     read buffers (StructuredBuffer<T> / ByteAddressBuffer)
//   t4..t5     textures, sampled through s0 (the program's `GpuSampler`)
//   u0..u1     writable buffers (compute only)
//   u2..u3     colour targets a compute program writes, only with `GpuProgramDesc::writesTargets` (Direct3D 12 and
//              Vulkan, kGpuFeatureTextureWrites); bindings 0 and 1 of set 1 in Vulkan
// D3D11 binds those registers directly. D3D12: one root signature (root CBV
// or root constants at b0, an SRV table t0..t5, a UAV table u0..u1, s0 as a
// static sampler) and one PSO per program; programs that write targets have a
// second one, whose UAV table goes on to u3. Vulkan: one descriptor set with the
// same nine bindings (DXC -fvk-b-shift/-fvk-t-shift/-fvk-u-shift/-fvk-s-shift
// separate the register classes) and one pipeline per program.
//
// Shader programs are HLSL source compiled by the backend: vs_5_0/ps_5_0/cs_5_0
// with d3dcompiler for D3D11, DXIL or SPIR-V with DXC for D3D12/Vulkan. Sources
// must stay inside the subset all three accept (no effect-framework syntax,
// explicit registers, 32-bit types only).

#include <cstddef>
#include <cstdint>

namespace scfa::gal
{
  class DepthStencilTarget;
  class IndexBuffer;
  class RenderTarget;
  class Texture;

  /**
   * Capability bits of `Device::GetGpuDrivenFeatures()`.
   */
  enum GpuDrivenFeature : std::uint32_t
  {
    /**
     * `CreateGpuBuffer`, `UpdateGpuBuffer`, `CreateGpuProgram` with a vertex and pixel entry, `DrawGpuProgram`.
     */
    kGpuFeatureVertexPulling = 1U << 0U,
    /**
     * `CreateGpuProgram` with a compute entry, writable buffers, `DispatchGpuProgram`.
     */
    kGpuFeatureCompute = 1U << 1U,
    /**
     * `GpuDrawCall::indirectArgs`.
     */
    kGpuFeatureIndirectDraw = 1U << 2U,
    /**
     * `BeginProfileRegion` / `EndProfileRegion` measure GPU time.
     */
    kGpuFeatureTimestamps = 1U << 3U,
    /**
     * `Device::CopyVertexBufferRegion` copies on the GPU.
     */
    kGpuFeatureBufferCopy = 1U << 4U,
    /**
     * Effect passes with hull and domain shaders draw (added in our engine implementation,
     * ren_TerrainTessellation).
     */
    kGpuFeatureTessellation = 1U << 5U,
    /**
     * Inline ray queries in pixel and compute shaders against `SetRayInstances`' scene (RayTracing.h).
     */
    kGpuFeatureRayQuery = 1U << 6U,
    /**
     * `GetTexture2D` may run on any thread: it decodes through the image codec, not the device (added in our engine
     * implementation, ui_TexturePrefetch).
     */
    kGpuFeatureThreadedImageDecode = 1U << 7U,
    /**
     * Added in our engine implementation: `SetShadingRates`, `SetCoarseShading` (a picture of how many pixels each
     * tile of the target shades at once).
     */
    kGpuFeatureShadingRates = 1U << 8U,
    /**
     * The same with one colour for a block of 4x4 pixels; else 2x2 is the largest.
     */
    kGpuFeatureLargeShadingRates = 1U << 9U,
    /**
     * `Device::SetEffectTextureList`: an effect's shaders pick their textures from a list by number (added in our
     * engine implementation, ren_ParticleMerge).
     */
    kGpuFeatureEffectTextureList = 1U << 10U,
    /**
     * Added in our engine implementation (ren_TaaTextures): `CreateWritableTarget` with GpuTargetFormat::Rgba8 and
     * compute programs that write such targets (`GpuProgramDesc::writesTargets`).
     */
    kGpuFeatureTextureWrites = 1U << 11U,
    /**
     * Added in our engine implementation (ren_Upscaler): compute programs with many textures
     * (`GpuProgramDesc::manyTextures`, `DispatchManyTextures`), `CreateWritableTarget` in every GpuTargetFormat and
     * with mip levels, and atomic operations on GpuTargetFormat::R32Uint.
     */
    kGpuFeatureManyTextures = 1U << 12U,
  };

  /**
   * Added in our engine implementation: what says how many pixels a draw shades at once (`Device::SetCoarseShading`).
   */
  enum class CoarseShading : std::uint8_t
  {
    Off,   ///< every pixel is shaded
    Pairs, ///< blocks of 2x2 at most, also where the picture says larger
    Tiles, ///< as the picture says
    Drawn, ///< as the vertex shader's SV_ShadingRate says, without a picture
  };

  /**
   * PCI vendor id of NVIDIA, the only GPUs `kGpuPathMsdfCook` has run on (issue #309). AMD and Intel adapters keep
   * the CPU font cook until it has been checked there.
   */
  constexpr std::uint32_t kPciVendorNvidia = 0x10DEU;

  /**
   * The engine's GPU-driven render paths, as `Device::GetGpuDrivenVerified()`
   * reports them: each bit says the backend has passed that path's parity
   * checks (self-check readback, same-process screenshot A/B). A path's
   * console variable at -1 (auto, the default) turns it on only where the
   * backend has both the features it needs and its verified bit; 1 forces it
   * on wherever the features exist, 0 turns it off.
   */
  enum GpuDrivenPath : std::uint32_t
  {
    kGpuPathStrategicIcons = 1U << 0U,  ///< `ren_GpuIcons`
    kGpuPathIconClassify = 1U << 1U,    ///< `ren_GpuIconClassify`
    kGpuPathFogOfWar = 1U << 2U,        ///< `ren_GpuFog`
    kGpuPathSelectBrackets = 1U << 3U,  ///< `ren_GpuSelectBrackets`
    kGpuPathParticleBatch = 1U << 4U,   ///< `ren_ParticleBatch`
    kGpuPathProjectileIcons = 1U << 5U, ///< `ren_GpuProjectileIcons`
    kGpuPathWorldShapes = 1U << 6U,     ///< `ren_GpuShapes`
    kGpuPathRanges = 1U << 7U,          ///< `ren_GpuRanges`
    kGpuPathMsdfText = 1U << 8U,        ///< `ren_GpuText`
    kGpuPathMsdfCook = 1U << 9U,        ///< `ren_GpuFontCook`; checked on NVIDIA only, so listed for its adapters alone
    kGpuPathParticleVertices = 1U << 10U, ///< `ren_ParticleVertices`; for tile GPUs, so listed on Android alone
  };

  enum class GpuBufferKind : std::uint8_t
  {
    /**
     * `StructuredBuffer<T>` (`RWStructuredBuffer<T>` when shader-writable), `stride` bytes per element.
     */
    Structured,
    /**
     * Draw arguments: `{vertexCountPerInstance, instanceCount, startVertex, startInstance}` uint
     * quadruples a compute shader may write (`RWByteAddressBuffer`); `stride` must be 16. An indexed draw reads five
     * from its place on: `{indexCountPerInstance, instanceCount, startIndex, baseVertex, startInstance}`.
     */
    IndirectArgs,
  };

  /**
   * Added in our engine implementation: what a colour target holds that compute programs write.
   */
  enum class GpuTargetFormat : std::uint8_t
  {
    Rgba8, ///< 0 to 1 in 8 bits a channel; `RWTexture2D<unorm float4>`, `[[vk::image_format("rgba8")]]`
    /**
     * The others need kGpuFeatureManyTextures.
     */
    R8, ///< 0 to 1 in 8 bits
    R16Float,
    Rg16Float, ///< also for `GpuProgramDesc::writesTargets`, with `[[vk::image_format("rg16f")]]`
    Rgba16Float,
    R32Float,
    R32Uint, ///< `[[vk::image_format("r32ui")]]` where atomic operations count in it
    Rgba32Float,
  };
  inline constexpr std::size_t kGpuTargetFormats = 8U;

  struct GpuBufferDesc
  {
    const char* name = "";
    std::uint32_t stride = 0U;   ///< bytes per element, a multiple of 4
    std::uint32_t capacity = 0U; ///< elements
    GpuBufferKind kind = GpuBufferKind::Structured;
    bool shaderWrite = false; ///< a compute shader writes it (u0..u1)
    /**
     * Added in our engine implementation: rewritten often, each update into a range the GPU no longer reads (a
     * ring): kept in memory the CPU writes and the GPU reads directly, so an update is a copy on the CPU with no
     * GPU copy or barrier between draws (Direct3D 12, Vulkan, Direct3D 11.1). Not with shaderWrite or IndirectArgs.
     */
    bool cpuStreamed = false;
  };

  /**
   * One GPU buffer. Contents persist until overwritten by `UpdateGpuBuffer` or a compute shader.
   */
  class GpuBuffer
  {
  public:
    explicit GpuBuffer(
      const GpuBufferDesc& desc
    ) noexcept
      : mDesc(desc)
    {}
    virtual ~GpuBuffer() = default;
    GpuBuffer(const GpuBuffer&) = delete;
    GpuBuffer& operator=(const GpuBuffer&) = delete;

    [[nodiscard]] const GpuBufferDesc& Desc() const noexcept
    {
      return mDesc;
    }

  protected:
    GpuBufferDesc mDesc;
  };

  enum class GpuBlend : std::uint8_t
  {
    Opaque,
    AlphaBlend, ///< src * srcAlpha + dst * (1 - srcAlpha)
    Additive,   ///< src * srcAlpha + dst
    Multiply,   ///< src * dst in colour; mask alpha off, it takes src
    Darken,     ///< the lower of src and dst in colour; mask alpha off, it takes src
    Brighten,   ///< src * dst + dst in colour: the colour times (1 + src), past the target's 0..1 output clamp
    /**
     * Added in our engine implementation: src + dst * (1 - srcAlpha) in colour and alpha, for a premultiplied
     * colour drawn over a premultiplied target (the layers of one raster cache piece).
     */
    PremultipliedOver,
    /**
     * Added in our engine implementation: 2 * src * dst in colour, so one draw both darkens and brightens (up to
     * twice); mask alpha off, it takes src.
     */
    MultiplyDouble,
    /**
     * Added in our engine implementation: src * (1 - dst) + dst in colour, so src fills the room between dst and
     * white and a target of 0..1 never passes it; mask alpha off, it takes src.
     */
    Screen,
    /**
     * Added in our engine implementation: src + dst in colour and alpha.
     */
    Sum,
  };

  enum class GpuCompare : std::uint8_t
  {
    Never,
    Less,
    Equal,
    LessEqual,
    Greater,
    NotEqual,
    GreaterEqual,
    Always,
  };

  enum class GpuStencilOp : std::uint8_t
  {
    Keep,
    Zero,
    Replace,
    IncrementSaturate,
    DecrementSaturate,
    Invert,
    Increment, ///< wraps, as D3D9's D3DSTENCILOP_INCR
    Decrement, ///< wraps, as D3D9's D3DSTENCILOP_DECR
  };

  struct GpuStencilFace
  {
    GpuStencilOp fail = GpuStencilOp::Keep;
    GpuStencilOp depthFail = GpuStencilOp::Keep;
    GpuStencilOp pass = GpuStencilOp::Keep;
    GpuCompare func = GpuCompare::Always;
  };

  /**
   * Stencil test of a program; front faces are the clockwise ones.
   */
  struct GpuStencil
  {
    bool enable = false;
    std::uint8_t readMask = 0xFFU;
    std::uint8_t writeMask = 0xFFU;
    std::uint8_t reference = 0U;
    GpuStencilFace front{};
    GpuStencilFace back{};
  };

  enum class GpuSampler : std::uint8_t
  {
    PointClamp,
    LinearClamp,
    LinearWrap,
  };

  struct GpuProgramDesc
  {
    const char* name = "";
    const char* source = nullptr;
    std::size_t sourceBytes = 0U;
    const char* vertexEntry = nullptr; ///< with `pixelEntry`: a draw program
    const char* pixelEntry = nullptr;
    const char* computeEntry = nullptr; ///< alone: a compute program
    /**
     * Added in our engine implementation: the compute program writes `GpuBindings::writeTargets` (needs
     * kGpuFeatureTextureWrites); every one its code names must be bound at the dispatch.
     */
    bool writesTargets = false;
    /**
     * Added in our engine implementation: a compute program for `DispatchManyTextures` instead, whose registers
     * GpuTextureDispatch lists (needs kGpuFeatureManyTextures).
     */
    bool manyTextures = false;
    GpuBlend blend = GpuBlend::Opaque;
    std::uint8_t colorWriteMask = 0x0FU; ///< bit 0 red .. bit 3 alpha
    bool depthTest = false;              ///< `depthFunc` against the bound depth target
    bool depthWrite = false;
    GpuCompare depthFunc = GpuCompare::LessEqual;
    bool depthClip = true; ///< clip to the near/far planes, as D3D9 always does
    GpuStencil stencil{};
    /**
     * Keep the depth-stencil state already bound instead of the four fields above: the program
     * stands in for an effect pass that sets none of its own. D3D12/Vulkan, which bake depth into
     * the pipeline, take it from the engine's current depth state at the draw.
     */
    bool inheritDepthStencil = false;
    bool cullBackFaces = false;
    GpuSampler sampler = GpuSampler::PointClamp;
    /**
     * On D3D12, prepare the draw pipeline for the bound colour and depth targets when creating the program.
     */
    bool prepareForBoundTargets = false;
  };

  /**
   * One compiled program with its fixed render state.
   */
  class GpuProgram
  {
  public:
    GpuProgram() = default;
    virtual ~GpuProgram() = default;
    GpuProgram(const GpuProgram&) = delete;
    GpuProgram& operator=(const GpuProgram&) = delete;
  };

  inline constexpr std::uint32_t kGpuMaxReadBuffers = 4U;
  inline constexpr std::uint32_t kGpuMaxTextures = 2U;
  inline constexpr std::uint32_t kGpuMaxWriteBuffers = 2U;
  inline constexpr std::uint32_t kGpuMaxWriteTargets = 2U;
  inline constexpr std::uint32_t kGpuMaxConstantBytes = 4096U;

  struct GpuBindings
  {
    const void* constants = nullptr;              ///< b0, copied at the call
    std::uint32_t constantBytes = 0U;             ///< a multiple of 16, at most `kGpuMaxConstantBytes`
    GpuBuffer* readBuffers[kGpuMaxReadBuffers]{}; ///< t0..t3
    Texture* textures[kGpuMaxTextures]{};         ///< t4..t5
    /**
     * t4..t5 where `textures` leaves the slot empty: a colour target's current buffer, read as a
     * texture (Direct3D 11, 12 and Vulkan). It must not be the target the call draws into.
     */
    RenderTarget* targets[kGpuMaxTextures]{};
    /**
     * Added in our engine implementation: t7 (Vulkan binding 11, `[[vk::binding(11, 0)]]` in HLSL), one more colour
     * target read as a texture (Direct3D 11, 12 and Vulkan); not the target the call draws into.
     */
    RenderTarget* extraTarget = nullptr;
    /**
     * Added in our engine implementation: t8 (Vulkan binding 12, `[[vk::binding(12, 0)]]` in HLSL), one more texture
     * (Direct3D 11, 12 and Vulkan).
     */
    Texture* extraTexture = nullptr;
    GpuBuffer* writeBuffers[kGpuMaxWriteBuffers]{}; ///< u0..u1, compute only
    /**
     * Added in our engine implementation: u2..u3 (`[[vk::binding(0, 1)]]` and `(1, 1)` in HLSL), targets of
     * `CreateWritableTarget`, only for a program with `writesTargets`; none of them may be read by the same call.
     */
    RenderTarget* writeTargets[kGpuMaxWriteTargets]{};
    /**
     * t6 (Vulkan binding 10): the depth target bound when the call runs, as `Texture2D<float>`.
     * Direct3D 12 and Vulkan create their head depth targets readable; anywhere else t6 reads 0.
     * For dispatches, and for a draw that leaves the depth as it is where Device::SamplesBoundDepth: any other draw
     * would read the target it also writes.
     */
    bool readBoundDepth = false;
    /**
     * t6 (Vulkan binding 10) read from this depth target, created sampled (`DepthStencilTargetContext::field0x10_`),
     * instead of the bound one; wins over `readBoundDepth`. The call must not bind it for drawing: a pass that reads a
     * depth target it draws apart from (ambient occlusion into targets of its own) binds none.
     */
    DepthStencilTarget* depthTarget = nullptr;
  };

  /**
   * A triangle-list draw of `program` into the bound colour/depth targets and
   * viewport. Vertices come from the shader (SV_VertexID / SV_InstanceID), not
   * from vertex buffers. With `indexBuffer`, `vertexCountPerInstance` indices
   * are read from it and SV_VertexID is the index value (base vertex 0). With
   * `indirectArgs` the counts are read from that buffer at
   * `indirectArgsOffset` instead, five of them with an `indexBuffer`.
   */
  struct GpuDrawCall
  {
    GpuProgram* program = nullptr;
    GpuBindings bindings{};
    std::uint32_t vertexCountPerInstance = 0U;
    std::uint32_t instanceCount = 0U;
    std::uint32_t firstInstance = 0U;
    GpuBuffer* indirectArgs = nullptr;
    std::uint32_t indirectArgsOffset = 0U;
    IndexBuffer* indexBuffer = nullptr;
  };

  struct GpuDispatch
  {
    GpuProgram* program = nullptr;
    GpuBindings bindings{};
    std::uint32_t groupsX = 1U;
    std::uint32_t groupsY = 1U;
    std::uint32_t groupsZ = 1U;
  };

  inline constexpr std::uint32_t kGpuManyConstants = 2U;
  inline constexpr std::uint32_t kGpuManyReads = 12U;
  inline constexpr std::uint32_t kGpuManyWrites = 9U;

  /**
   * Added in our engine implementation: a dispatch of a program with `GpuProgramDesc::manyTextures`. In HLSL the
   * registers are all it names; Vulkan's bindings follow from them.
   *   b0..b1   constant blocks, copied at the call
   *   t0..t11  textures with all their mip levels; an empty one reads 0
   *   u0..u8   one mip level each of a target of `CreateWritableTarget`, which the same call must not read; every one
   *            that the code names must be bound
   *   s0, s1   the nearest and the linear sampler, both clamped
   */
  struct GpuTextureDispatch
  {
    struct Constants
    {
      const void* data = nullptr;
      std::uint32_t bytes = 0U; ///< at most `kGpuMaxConstantBytes`
    };
    struct Read
    {
      RenderTarget* target = nullptr;
      DepthStencilTarget* depth = nullptr; ///< instead of `target`; created sampled
      bool boundDepth = false;             ///< instead of both
    };
    struct Write
    {
      RenderTarget* target = nullptr;
      std::uint32_t level = 0U;
    };

    GpuProgram* program = nullptr;
    Constants constants[kGpuManyConstants]{};
    Read reads[kGpuManyReads]{};
    Write writes[kGpuManyWrites]{};
    std::uint32_t groupsX = 1U;
    std::uint32_t groupsY = 1U;
  };
} // namespace scfa::gal
