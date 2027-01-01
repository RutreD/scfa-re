// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/render/GroundHeights.h"

#include <algorithm>
#include <cstddef>
#include <vector>

#include "scfa/gal/Device.hpp"
#include "scfa/gal/GpuDriven.h"
#include "moho/sim/STIMap.h"

namespace moho
{
  namespace
  {
    /**
     * The heights are uploaded again at most this often while the field changes (craters, foundations).
     */
    constexpr auto kUploadInterval = std::chrono::milliseconds(500);
    constexpr std::int32_t kMaxHeightSamples = 1025;
  } // namespace

  GroundHeights& GroundHeights::Get()
  {
    static GroundHeights sHeights;
    return sHeights;
  }

  std::int32_t GroundHeights::StrideFor(
    const CHeightField& field
  ) noexcept
  {
    // A coarse copy of a large field, at most about kMaxHeightSamples across and down: packed whole on the processor
    // each time the ground moves it would stall the frame.
    const std::int32_t larger = std::max(field.Width(), field.Height());
    return std::max(1, (larger + kMaxHeightSamples - 1) / kMaxHeightSamples);
  }

  bool GroundHeights::Upload(
    scfa::gal::Device& device,
    CHeightField& field
  )
  {
    if (field.Width() < 2 || field.Height() < 2) {
      return false;
    }
    if (&device != mDevice) {
      mDevice = &device;
      mBuffer.reset();
    }
    const std::uint64_t revision = HeightFieldRevision(&field);
    const std::int32_t stride = StrideFor(field);
    const std::int32_t across = (field.Width() + stride - 1) / stride;
    const std::int32_t down = (field.Height() + stride - 1) / stride;
    const bool sameShape = &field == mField && across == mAcross && down == mDown && stride == mStride;
    if (sameShape && mBuffer != nullptr) {
      if (revision == mRevision) {
        return true;
      }
      // moved ground (a crater, a foundation) is uploaded again at most every kUploadInterval
      if (std::chrono::steady_clock::now() - mUploadedAt < kUploadInterval) {
        return true;
      }
    }
    mUploadedAt = std::chrono::steady_clock::now();
    if (!sameShape) {
      ++mShape;
      mBuffer.reset();
    }
    mField = &field;
    mRevision = revision;
    mAcross = across;
    mDown = down;
    mStride = stride;

    const std::size_t samples = static_cast<std::size_t>(across) * static_cast<std::size_t>(down);
    std::vector<std::uint32_t> packed((samples + 1U) / 2U, 0U);
    const std::uint16_t* const heights = field.GetArrayAt(0, 0);
    const auto rowLength = static_cast<std::size_t>(field.Width());
    std::size_t index = 0;
    std::uint16_t lowest = 0xFFFFU;
    std::uint16_t highest = 0U;
    for (std::int32_t z = 0; z < down; ++z) {
      const std::uint16_t* const row = heights + static_cast<std::size_t>(z * stride) * rowLength;
      for (std::int32_t x = 0; x < across; ++x, ++index) {
        packed[index >> 1U] |= static_cast<std::uint32_t>(row[x * stride]) << ((index & 1U) * 16U);
        lowest = std::min(lowest, row[x * stride]);
        highest = std::max(highest, row[x * stride]);
      }
    }
    mLowest = static_cast<float>(lowest) * (1.0f / 128.0f);
    mHighest = static_cast<float>(highest) * (1.0f / 128.0f);
    if (mBuffer == nullptr) {
      scfa::gal::GpuBufferDesc desc{};
      desc.name = "GroundHeights";
      desc.stride = sizeof(std::uint32_t);
      desc.capacity = static_cast<std::uint32_t>(packed.size());
      mBuffer = device.CreateGpuBuffer(desc);
      if (mBuffer == nullptr) {
        return false;
      }
    }
    device.UpdateGpuBuffer(*mBuffer, 0U, static_cast<std::uint32_t>(packed.size()), packed.data());
    return true;
  }
} // namespace moho
