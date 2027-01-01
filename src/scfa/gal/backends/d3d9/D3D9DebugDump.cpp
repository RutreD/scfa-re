// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "scfa/gal/backends/d3d9/D3D9Private.h"

namespace scfa::gal
{

  /**
   * Debug surface dump used by the committed [NORMALSDUMP] diagnostic in AppWindows.cpp, which reaches it only when
   * SCFA_TOGGLE_DIR names a directory holding dumpnormals.on.
   */
  long DebugSaveSurfaceToFileA(const char* filePath, unsigned int fileFormat, void* sourceSurface);
} // namespace scfa::gal

long scfa::gal::DebugSaveSurfaceToFileA(
  const char* const filePath,
  const unsigned int fileFormat,
  void* const sourceSurface
)
{
  return static_cast<long>(::D3DXSaveSurfaceToFileA(
    filePath,
    static_cast<D3DXIMAGE_FILEFORMAT>(fileFormat),
    static_cast<IDirect3DSurface9*>(sourceSurface),
    nullptr,
    nullptr
  ));
}
