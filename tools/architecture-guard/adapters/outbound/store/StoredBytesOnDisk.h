// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "adapters/outbound/store/StoredBytes.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <span>

namespace architecture_guard
{
  class StoredBytesOnDisk final : public StoredBytes
  {
  public:
    explicit StoredBytesOnDisk(std::filesystem::path file);

    AlignedBytes Read(std::size_t most) override;
    /**
     * Writes beside the file and changes the two at once. When that fails, the old file stays.
     */
    void Write(std::span<const std::uint8_t> bytes) override;

  private:
    std::filesystem::path file_;
  };
} // namespace architecture_guard
