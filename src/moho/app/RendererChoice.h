// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation: the renderers this build has, and which of them a start tries. The Graphics API
// option shows these alone (`ScfaRenderers`, data/scfa/lua/options/options.lua).
#pragma once

#include <span>
#include <string_view>
#include <vector>

#include "platform/PlatformDefines.h"
#include "scfa/gal/DeviceApi.hpp"

namespace moho
{
  struct Renderer
  {
    std::string_view key; ///< the option's value, and with a slash before it the switch
    scfa::gal::DeviceApi api;
  };

  inline constexpr Renderer kWindowsRenderers[] = {
    {"d3d9", scfa::gal::DeviceApi::Direct3D9},
    {"d3d11", scfa::gal::DeviceApi::Direct3D11},
    {"d3d12", scfa::gal::DeviceApi::Direct3D12},
    {"vulkan", scfa::gal::DeviceApi::Vulkan},
  };

  /**
   * The clients of the other systems hold Vulkan alone (cmake/ScfaPosixClient.cmake).
   */
  inline constexpr Renderer kPosixRenderers[] = {{"vulkan", scfa::gal::DeviceApi::Vulkan}};

#if SCFA_PLATFORM_POSIX
  inline constexpr std::span<const Renderer> kRenderers = kPosixRenderers;
#else
  inline constexpr std::span<const Renderer> kRenderers = kWindowsRenderers;
#endif

  /**
   * @brief The renderer of an option's value among `built`; `Unset` for "auto" and for one that is not there.
   */
  [[nodiscard]] constexpr scfa::gal::DeviceApi RendererByKey(
    const std::span<const Renderer> built,
    const std::string_view key
  ) noexcept
  {
    for (const Renderer& renderer : built) {
      if (renderer.key == key) {
        return renderer.api;
      }
    }
    return scfa::gal::DeviceApi::Unset;
  }

  /**
   * @brief What a start tries for a chosen renderer: that one, then Direct3D 9 where `built` has it.
   */
  [[nodiscard]] inline std::vector<scfa::gal::DeviceApi> RenderersForChoice(
    const std::span<const Renderer> built,
    const scfa::gal::DeviceApi chosen
  )
  {
    std::vector<scfa::gal::DeviceApi> attempts{chosen};
    const scfa::gal::DeviceApi last = RendererByKey(built, "d3d9");
    if (last != scfa::gal::DeviceApi::Unset && last != chosen) {
      attempts.push_back(last);
    }
    return attempts;
  }

  /**
   * @brief What a start tries when nothing was chosen, on this system.
   */
  [[nodiscard]] inline std::vector<scfa::gal::DeviceApi> AutomaticRenderers()
  {
    using scfa::gal::DeviceApi;
#if SCFA_PLATFORM_POSIX
    return {DeviceApi::Vulkan};
#elif SCFA_ARCH_X86
    // The 32-bit build starts Direct3D 11 first: Direct3D 12 there faults the GPU (an SM MMU fault, "device hung") on
    // NVIDIA's 32-bit driver after minutes of play, which the x64 build of the same code does not. It stays available
    // with /d3d12 or graphics_api = d3d12.
    return {DeviceApi::Direct3D11, DeviceApi::Vulkan, DeviceApi::Direct3D12, DeviceApi::Direct3D9};
#else
    return {DeviceApi::Direct3D12, DeviceApi::Vulkan, DeviceApi::Direct3D11, DeviceApi::Direct3D9};
#endif
  }
} // namespace moho
