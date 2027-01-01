// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation.
//
// Fills the adapter and video-memory part of `DeviceRuntimeInfo` (`ren_Info`)
// through DXGI, for every backend that runs on a DXGI adapter: Direct3D 11 and
// 12 pass their own adapter, Direct3D 9 looks its adapter up by PCI ids.

#include <cstdint>

struct IDXGIAdapter;

namespace scfa::gal
{
  struct DeviceRuntimeInfo;

  /**
   * Description, PCI ids, driver version, dedicated and shared memory, and (DXGI 1.4, Windows 10) the local and
   * non-local budget and usage of `adapter`. Returns false when `adapter` is null.
   */
  bool FillDxgiAdapterInfo(IDXGIAdapter* adapter, DeviceRuntimeInfo& out);

  /**
   * The same for the first DXGI adapter with these PCI ids, for a backend that does not create its adapter through DXGI
   * (Direct3D 9).
   */
  bool FillDxgiAdapterMemoryByPciId(std::uint32_t vendorId, std::uint32_t deviceId, DeviceRuntimeInfo& out);

  /**
   * Whether the processor draws on the adapter with these PCI ids and DXGI_ADAPTER_DESC1::Flags. The flag alone doesn't
   * say it: without a driver for the graphics card WARP is the adapter of the display, by the same ids and without it.
   */
  [[nodiscard]] bool IsSoftwareAdapter(std::uint32_t vendorId, std::uint32_t deviceId, std::uint32_t flags) noexcept;
} // namespace scfa::gal
