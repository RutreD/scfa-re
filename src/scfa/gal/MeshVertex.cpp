// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "scfa/gal/MeshFormatter.h"

#include "scfa/gal/Device.hpp"
#include "scfa/gal/DeviceContext.hpp"
#include "scfa/gal/Error.hpp"
#include "scfa/gal/backends/d3d10/Float16HardwareVertexFormatterD3D10.hpp"
#include "scfa/gal/backends/d3d10/HardwareVertexFormatterD3D10.hpp"
// The Direct3D 9 backend is Windows-only (the Linux client, issue #255).
#if SCFA_PLATFORM_WINDOWS
#include "scfa/gal/backends/d3d9/Float16HardwareVertexFormatterD3D9.hpp"
#include "scfa/gal/backends/d3d9/HardwareVertexFormatterD3D9.hpp"
#endif

namespace scfa::gal
{
  namespace
  {
    // One of each formatter.
#if SCFA_PLATFORM_WINDOWS
    HardwareVertexFormatterD3D9 sHardwareVertexFormatterD3D9;
    Float16HardwareVertexFormatterD3D9 sFloat16HardwareVertexFormatterD3D9;
#endif
    HardwareVertexFormatterD3D10 sHardwareVertexFormatterD3D10;
    Float16HardwareVertexFormatterD3D10 sFloat16HardwareVertexFormatterD3D10;

    // Each API's candidates, best first, null-terminated.
#if SCFA_PLATFORM_WINDOWS
    MeshFormatter* const sHardwareVertexFormattersD3D9[] = {
      &sFloat16HardwareVertexFormatterD3D9,
      &sHardwareVertexFormatterD3D9,
      nullptr,
    };
#endif
    MeshFormatter* const sHardwareVertexFormattersD3D10[] = {
      &sFloat16HardwareVertexFormatterD3D10,
      &sHardwareVertexFormatterD3D10,
      nullptr,
    };

    /**
     * The formatter in use; null until the first request.
     */
    MeshFormatter* sCurHardwareVertexFormatter = nullptr;

    /**
     * The body both API branches of `GetHardwareVertexFormatter` share: keep the chosen formatter, or walk `candidates`
     * storing each one as the current formatter until one allows instancing.
     */
    [[nodiscard]] MeshFormatter* ChooseHardwareVertexFormatter(
      MeshFormatter* const* candidates
    )
    {
      if (sCurHardwareVertexFormatter != nullptr) {
        return sCurHardwareVertexFormatter;
      }

      for (sCurHardwareVertexFormatter = *candidates; sCurHardwareVertexFormatter != nullptr;
           sCurHardwareVertexFormatter = *++candidates) {
        if (sCurHardwareVertexFormatter->AllowMeshInstancing()) {
          break;
        }
      }
      return sCurHardwareVertexFormatter;
    }
  } // namespace

  /**
   * Clears the chosen formatter.
   */
  void ResetHardwareVertexFormatter()
  {
    sCurHardwareVertexFormatter = nullptr;
  }

  /**
   * Switches on the active device's API before looking at the chosen
   * formatter, so an unknown API throws even after a formatter was chosen.
   */
  MeshFormatter* GetHardwareVertexFormatter()
  {
    switch (Device::GetInstance()->GetDeviceContext()->mDeviceType) {
#if SCFA_PLATFORM_WINDOWS
    case DeviceApi::Direct3D9:
      return ChooseHardwareVertexFormatter(sHardwareVertexFormattersD3D9);
#endif
    case DeviceApi::Direct3D10:
    // Added in our engine implementation: Direct3D 11 builds the same vertex
    // formats 14/15 as D3D10 (the formatters only ask the active device for
    // them).
    case DeviceApi::Direct3D11:
    // Added in our engine implementation: Direct3D 12 and Vulkan too (the same
    // D3D10-dialect formats).
    case DeviceApi::Direct3D12:
    case DeviceApi::Vulkan:
      return ChooseHardwareVertexFormatter(sHardwareVertexFormattersD3D10);
    default:
      throw Error(fa::string(__FILE__), 92, fa::string("graphics API not recognised"));
    }
  }
} // namespace scfa::gal
