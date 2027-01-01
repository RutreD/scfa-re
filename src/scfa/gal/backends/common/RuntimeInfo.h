// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation: helpers for Device::GetRuntimeInfo.
#pragma once

#include <cstdint>
#include <string>

#include "scfa/gal/Device.hpp"

namespace scfa::gal::common
{
  /**
   * "1.2.3.4" from a Windows driver version (the four 16-bit fields of a LARGE_INTEGER).
   */
  [[nodiscard]] std::string FormatWindowsDriverVersion(std::uint64_t version);

  /**
   * Logs every field of `info` on two lines, prefixed with `prefix`
   * ("D3D12", "Vulkan"). Called once when the device is ready.
   */
  void LogRuntimeInfo(const char* prefix, const DeviceRuntimeInfo& info);
} // namespace scfa::gal::common
