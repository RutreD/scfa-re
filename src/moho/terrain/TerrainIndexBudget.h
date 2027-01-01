// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <algorithm>
#include <cstdint>

#include "scfa/gal/Device.hpp"
#include "moho/render/ID3DIndexSheet.h"

namespace moho
{
  /**
   * Default terrain index-sheet capacity (divisible by 3).
   */
  inline constexpr std::int32_t kInitialTerrainIndexCapacity = 199998;
  /**
   * Upper cap for dynamic terrain index-sheet growth (8x initial, divisible by 3, ~3.2 MB of 16-bit indices).
   */
  inline constexpr std::int32_t kMaxTerrainIndexCapacity = kInitialTerrainIndexCapacity * 8;

  [[nodiscard]] constexpr std::int32_t NextTerrainIndexCapacity(
    const std::int32_t currentCapacity,
    const std::int32_t requiredCount
  ) noexcept
  {
    std::int32_t capacity = (currentCapacity > 0) ? currentCapacity : kInitialTerrainIndexCapacity;
    if (requiredCount <= capacity) {
      return capacity;
    }

    const std::int32_t target = std::min(requiredCount, kMaxTerrainIndexCapacity);
    while (capacity < target) {
      if (capacity >= kMaxTerrainIndexCapacity / 2) {
        return kMaxTerrainIndexCapacity;
      }
      capacity *= 2;
    }
    return capacity;
  }

  [[nodiscard]] constexpr bool TerrainIndexRangeFits(
    const std::int32_t startIndex,
    const std::int32_t indexCount,
    const std::int32_t capacity = kMaxTerrainIndexCapacity
  ) noexcept
  {
    return startIndex >= 0 && indexCount > 0 && startIndex <= capacity && indexCount <= (capacity - startIndex);
  }

  [[nodiscard]] constexpr std::int32_t ClampTerrainIndexRange(
    const std::int32_t startIndex,
    const std::int32_t indexCount,
    const std::int32_t capacity
  ) noexcept
  {
    if (startIndex < 0 || indexCount <= 0 || capacity <= 0 || startIndex >= capacity) {
      return 0;
    }

    const std::int32_t available = std::min(indexCount, capacity - startIndex);
    return available - (available % 3);
  }

  [[nodiscard]] inline std::int32_t ClampTerrainIndexRange(
    const ID3DIndexSheet* const sheet,
    const std::int32_t startIndex,
    const std::int32_t indexCount
  )
  {
    const std::int32_t capacity = (sheet != nullptr) ? static_cast<std::int32_t>(sheet->GetSize()) : 0;
    return ClampTerrainIndexRange(startIndex, indexCount, capacity);
  }

  inline void MarkTerrainIndexSheetLockedRangeOnly(
    ID3DIndexSheet* const sheet
  )
  {
    if (sheet == nullptr) {
      return;
    }
    if (scfa::gal::Device* const galDevice = scfa::gal::Device::GetInstance(); galDevice != nullptr) {
      ID3DIndexSheet::BufferHandle indexBuffer;
      if (sheet->GetBuffer(indexBuffer) && indexBuffer) {
        galDevice->CopyLockedRangeOnly(*indexBuffer);
      }
    }
  }

  inline std::int32_t UploadTerrainIndices(
    ID3DIndexSheet* const sheet,
    const std::uint16_t* const indices,
    const std::int32_t indexCount
  )
  {
    if (sheet == nullptr || indices == nullptr || indexCount <= 0) {
      return 0;
    }

    std::int32_t capacity = static_cast<std::int32_t>(sheet->GetSize());
    const std::int32_t targetCapacity = NextTerrainIndexCapacity(capacity, indexCount);
    if (targetCapacity > capacity && sheet->SetSize(static_cast<std::uint32_t>(targetCapacity))) {
      MarkTerrainIndexSheetLockedRangeOnly(sheet);
      capacity = static_cast<std::int32_t>(sheet->GetSize());
    }

    const std::int32_t uploadIndexCount = std::min(indexCount, capacity);
    if (uploadIndexCount <= 0) {
      return 0;
    }

    std::int16_t* const lockedIndices = sheet->Lock(0, static_cast<std::uint32_t>(uploadIndexCount), false, true);
    if (lockedIndices == nullptr) {
      return 0;
    }

    // Raw GPU upload: collision index blob into the locked sheet.
    std::copy_n(indices, uploadIndexCount, lockedIndices);
    sheet->Unlock();
    return uploadIndexCount;
  }
} // namespace moho
