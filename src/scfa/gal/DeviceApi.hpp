// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstdint>

namespace scfa::gal
{
  /**
   * The graphics API a device context asks for. `Device::Create` builds a `DeviceD3D9` for
   * `Direct3D9` and a `DeviceD3D10` for `Direct3D10` and throws "unknown API
   * requested" for anything else; `GetHardwareVertexFormatter` picks its
   * formatter table by the same value. Each backend's own context starts out
   * `Unset` until `Setup` copies the requested one in.
   */
  enum class DeviceApi : std::int32_t
  {
    Unset = 0,
    Direct3D9 = 1,
    Direct3D10 = 2,
    /**
     * Added in our engine implementation: the Direct3D 11 backend
     * (`DeviceD3D11`, selected with /d3d11).
     */
    Direct3D11 = 3,
    /**
     * Additions made in our engine implementation: the Direct3D 12
     * (`DeviceD3D12`, /d3d12) and Vulkan (`DeviceVulkan`, /vulkan) backends.
     */
    Direct3D12 = 4,
    Vulkan = 5,
  };
} // namespace scfa::gal
