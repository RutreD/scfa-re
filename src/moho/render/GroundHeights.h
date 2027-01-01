// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <chrono>
#include <cstdint>
#include <memory>

namespace scfa::gal
{
  class Device;
  class GpuBuffer;
} // namespace scfa::gal

namespace moho
{
  class CHeightField;

  /**
   * Added in our engine implementation: the map's heightfield in a GPU buffer, for what draws on the ground without the
   * terrain's mesh (GrassCover, WreckGround): every Stride()-th sample, two raw 16-bit heights (1/128 unit) an element.
   */
  class GroundHeights
  {
  public:
    [[nodiscard]] static GroundHeights& Get();

    /**
     * The world units between the samples a copy of this field has: 1, more for a field too large to pack whole.
     */
    [[nodiscard]] static std::int32_t StrideFor(const CHeightField& field) noexcept;

    /**
     * Uploads the field when it is another one or its ground moved (at most twice a second); false without one.
     */
    bool Upload(scfa::gal::Device& device, CHeightField& field);

    [[nodiscard]] scfa::gal::GpuBuffer* Buffer() const noexcept
    {
      return mBuffer.get();
    }
    /**
     * Samples across and down, and the world units between them.
     */
    [[nodiscard]] std::int32_t Across() const noexcept
    {
      return mAcross;
    }
    [[nodiscard]] std::int32_t Down() const noexcept
    {
      return mDown;
    }
    [[nodiscard]] std::int32_t Stride() const noexcept
    {
      return mStride;
    }
    /**
     * The heights the copy lies between, world units.
     */
    [[nodiscard]] float Lowest() const noexcept
    {
      return mLowest;
    }
    [[nodiscard]] float Highest() const noexcept
    {
      return mHighest;
    }
    /**
     * Changes with every other map.
     */
    [[nodiscard]] std::uint32_t Shape() const noexcept
    {
      return mShape;
    }

  private:
    scfa::gal::Device* mDevice = nullptr;
    std::shared_ptr<scfa::gal::GpuBuffer> mBuffer;
    const CHeightField* mField = nullptr;
    std::uint64_t mRevision = ~0ULL;
    std::chrono::steady_clock::time_point mUploadedAt{};
    std::int32_t mAcross = 0;
    std::int32_t mDown = 0;
    std::int32_t mStride = 1;
    std::uint32_t mShape = 0U;
    float mLowest = 0.0f;
    float mHighest = 0.0f;
  };
} // namespace moho
