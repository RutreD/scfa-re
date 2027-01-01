// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
//
// The bytes of a store without a disk, for the tests of what is in them. They may be altered as a disk could have them.
#pragma once

#include "adapters/outbound/store/StoredBytes.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>

namespace architecture_guard
{
  class BytesInMemory final : public StoredBytes
  {
  public:
    AlignedBytes Read(
      const std::size_t most
    ) override
    {
      if (bytes.size() > most) {
        return AlignedBytes{};
      }
      AlignedBytes copy(bytes.size());
      std::ranges::copy(bytes, copy.All().begin());
      return copy;
    }

    void Write(
      const std::span<const std::uint8_t> written
    ) override
    {
      bytes.assign(written.begin(), written.end());
    }

    std::string bytes;
  };
} // namespace architecture_guard
