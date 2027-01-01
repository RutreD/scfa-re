// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation.
//
// The screen passes that rebuild positions from the scene depth (ren_Ao, ren_DynamicLights, ren_Atmosphere, ren_Taa,
// ren_RayBounce) read it through `GpuBindings::readBoundDepth`, which only Direct3D 12 and Vulkan provide (their
// head depth targets are created readable; anywhere else t6 reads 0).

#include "scfa/gal/Device.hpp"
#include "scfa/gal/DeviceContext.hpp"

namespace moho
{
  /**
   * The device's backend gives dispatches the bound depth target to read (Direct3D 12 and Vulkan).
   */
  [[nodiscard]] inline bool BackendReadsBoundDepth(
    scfa::gal::Device& device
  )
  {
    const scfa::gal::DeviceContext* const context = device.GetDeviceContext();
    return context != nullptr &&
      (context->mDeviceType == scfa::gal::DeviceApi::Direct3D12 ||
       context->mDeviceType == scfa::gal::DeviceApi::Vulkan);
  }
} // namespace moho
