// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

#include "scfa/gal/DeviceApi.hpp"
#include "scfa/gal/Head.hpp"
#include "legacy/containers/Vector.h"

namespace scfa::gal
{
  /**
   * True for the APIs whose effects are written in the D3D10 dialect - d3d10states.compat, `technique10`, shader model
   * 4 - and whose mesh formatters are the D3D10 ones.
   */
  [[nodiscard]] constexpr bool UsesD3D10EffectDialect(
    const DeviceApi api
  ) noexcept
  {
    return api == DeviceApi::Direct3D10 || api == DeviceApi::Direct3D11 || api == DeviceApi::Direct3D12 ||
      api == DeviceApi::Vulkan;
  }

  class DeviceContext
  {
  public:
    /**
     * Initializes one device-context record and records requested backend type.
     */
    explicit DeviceContext(DeviceApi deviceType = DeviceApi::Direct3D9);

    /**
     * Copies one device-context payload, including all configured heads.
     */
    DeviceContext(const DeviceContext& other);

    /**
     * Copies all scalar capability lanes and head-descriptor vector state
     * from one context into this context.
     */
    DeviceContext& operator=(const DeviceContext& other);

    /**
     * Tears down one device-context base lane; deleting-thunk dispatch uses
     * the same canonical destructor body.
     */
    virtual ~DeviceContext();

    /**
     * Returns the current number of configured head descriptors.
     */
    int GetHeadCount() const;

    /**
     * Returns one validated head descriptor by index.
     */
    const Head& GetHead(std::uint32_t index) const;

    /**
     * Returns one validated mutable head descriptor by index.
     */
    Head& GetHead(std::uint32_t index);

    /**
     * Appends one head descriptor to the context head list.
     */
    void AddHead(const Head& head);

  public:
    DeviceApi mDeviceType = DeviceApi::Unset;
    bool mValidate = false;
    std::int32_t mAdapter = 0;
    bool mVSync = false;
    bool mHWBasedInstancing = false;
    bool mSupportsFloat16 = false;
    std::int32_t mVertexShaderProfile = 0;
    std::int32_t mPixelShaderProfile = 0;
    std::uint32_t mMaxPrimitiveCount = 0;
    std::uint32_t mMaxVertexCount = 0;
    fa::vector<Head> mHeads{};
  };
} // namespace scfa::gal
