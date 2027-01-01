// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

#include <memory>

namespace scfa::gal
{
  class IndexBuffer;
  class VertexBuffer;
  class VertexFormat;
} // namespace scfa::gal

namespace moho
{
  /**
   * Added in our engine implementation: what each particle is drawn as.
   */
  enum class ParticleMesh : std::uint8_t
  {
    Square,
    Polygon, // of eight corners, which the vertex shader places (`ren_ParticleTrim`, ParticleTrim.h)
  };

  class ParticleBuffer
  {
  public:
    struct Instanced
    {
      std::uint8_t data[0x5C];
    };
    static_assert(sizeof(Instanced) == 0x5C, "ParticleBuffer::Instanced size must be 0x5C");

    /**
     * Initializes particle-buffer state lanes and null GPU resource handles.
     */
    ParticleBuffer();

    /**
     * Tears down particle-buffer runtime state and releases retained GPU resources.
     */
    virtual ~ParticleBuffer();

    /**
     * Releases all retained GPU handles and clears count/initialized lanes.
     */
    void Shutdown();

    /**
     * Releases all retained GPU handles and clears initialized lane only.
     */
    void Reset();

    /**
     * Returns configured maximum particle count.
     */
    [[nodiscard]] int Size() const;

    /**
     * Another buffer of the same capacity. Only the immutable quad geometry and format are shared.
     */
    [[nodiscard]] std::unique_ptr<ParticleBuffer> MakeSibling() const;

    /**
     * Ensures particle GPU resources exist, then returns the memory of `count` instances from the start: a new fill.
     */
    [[nodiscard]] Instanced* Lock(int count);

    /**
     * Ensures particle GPU resources exist, then returns the memory of one instance subrange, or nullptr outside it.
     */
    [[nodiscard]] Instanced* Lock(int start, int count);

    /**
     * Ends a `Lock`. The instances reach the card when a draw needs them there.
     */
    void UnlockInstanceBuffer();

    /**
     * Binds particle instance/quad buffers and renders one instanced-pass chain.
     */
    void Render(int count, int startIndex);

    /**
     * Added in our engine implementation (`ren_ParticleBatch`): `Render`, but with the instance data read from
     * `instances` (the same layout) instead of this buffer's own.
     */
    void RenderInstances(
      const std::shared_ptr<scfa::gal::VertexBuffer>& instances,
      int count,
      int startIndex,
      ParticleMesh mesh = ParticleMesh::Square
    );

    /**
     * Added in our engine implementation: the instances as written, `Size()` of them, or nullptr before the first lock.
     */
    [[nodiscard]] const Instanced* Instances() const noexcept
    {
      return mInstances.get();
    }

  public:
    int mMaxParticles;
    bool mInitialized;
    std::shared_ptr<scfa::gal::VertexFormat> mVertexFormat;
    std::shared_ptr<scfa::gal::VertexBuffer> mQuadVertexBuffer;
    std::shared_ptr<scfa::gal::VertexBuffer> mInstanceVertexBuffer;
    std::shared_ptr<scfa::gal::IndexBuffer> mQuadIndexBuffer;

  private:
    /**
     * Added in our engine implementation: makes the card's instance buffer hold the first `end` instances.
     */
    [[nodiscard]] bool SendToCard(int end);

    /**
     * Added in our engine implementation: every lock writes here, once per particle. The card's own buffer takes the
     * instances only for a draw of this buffer alone; a gathered draw copies them from here.
     */
    std::unique_ptr<Instanced[]> mInstances;
    int mOnCard = 0; // how many leading instances the card's buffer holds

    /**
     * Lazily creates particle vertex/index GPU resources and seeds static quad data.
     */
    [[nodiscard]] bool Initialize();
  };

  /**
   * Added in our engine implementation: the gal vertex format of `ParticleVertices`.
   */
  inline constexpr std::uint32_t kParticleVerticesFormat = 25U;

  /**
   * Added in our engine implementation (`ren_ParticleVertices`): draws a run of particles as plain triangles, for GPUs
   * that take their time over each instance. The buffer holds the particles' `ParticleBuffer::Instanced`, each filled
   * up to `kRecord` bytes, and the vertex format steps a quarter of that per vertex: the four vertices of a quad find
   * the same record around them, at a place that depends on which of the four they are. The current technique must be a
   * `_XV` one (ParticleEffectPatch.h), which sorts that out.
   */
  class ParticleVertices
  {
  public:
    static constexpr std::uint32_t kRecord = 96U; // bytes from one particle to the next
    static constexpr std::uint32_t kStride = kRecord / 4U;
    static constexpr std::uint32_t kReach = 168U;            // bytes that a vertex reads from its own place on
    static constexpr std::uint32_t kLead = kReach - kRecord; // bytes before the first record: the first vertex's reach

    /**
     * The vertices, in strides, of a buffer for `particles`: the last one reads past the last record.
     */
    [[nodiscard]] static constexpr std::uint32_t VertexCount(
      const std::uint32_t particles
    ) noexcept
    {
      return particles * 4U + (kReach - kStride) / kStride;
    }

    /**
     * Draws `count` particles from `first` on. False without the quads.
     */
    [[nodiscard]] bool
    Render(const std::shared_ptr<scfa::gal::VertexBuffer>& particles, std::uint32_t first, std::uint32_t count);

  private:
    [[nodiscard]] bool Initialize();

    std::shared_ptr<scfa::gal::VertexFormat> mVertexFormat;
    std::shared_ptr<scfa::gal::IndexBuffer> mIndices; // last to be made: there when both are
  };

  /**
   * Added in our engine implementation: lets go of the polygon's mesh, which all particle buffers share.
   */
  void ReleaseParticlePolygon();
} // namespace moho
