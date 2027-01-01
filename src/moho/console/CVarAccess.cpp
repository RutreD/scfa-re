// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/console/CVarAccess.h"

#include <cstdint>

#include "moho/app/WinApp.h"

namespace moho
{
  extern bool ren_FogOfWar;

  namespace console
  {
    namespace
    {
      bool gSimDebugCheats = false;
      bool gSimReportCheats = false;
    } // namespace

    // Both start false.
    bool SimDebugCheatsEnabled()
    {
      return gSimDebugCheats;
    }

    bool SimReportCheatsEnabled()
    {
      return gSimReportCheats;
    }

    int PlatformGetCallStack(
      std::uintptr_t* outFrames,
      unsigned int maxFrames
    )
    {
      if (!outFrames || maxFrames == 0u) {
        return 0;
      }

      return static_cast<int>(moho::PLAT_GetCallStack(nullptr, maxFrames, outFrames));
    }

    void PlatformFormatCallstack(
      fa::string* outText,
      const int frameCount,
      const std::uintptr_t* frames
    )
    {
      if (!outText || !frames) {
        return;
      }

      if (frameCount <= 0) {
        outText->assign_owned("");
        return;
      }

      const fa::string formatted = moho::PLAT_FormatCallstack(0, frameCount, frames);
      outText->assign_owned(formatted.c_str());
    }

    /**
     * There is one `ren_FogOfWar` byte: `CWldSession::DoBeat` writes it every beat, and the renderer,
     * `UserUnit::Tick` and `UserArmy::CanSeePoint` all read that same byte.
     */
    bool RenderFogOfWarEnabled()
    {
      return moho::ren_FogOfWar;
    }
  } // namespace console
} // namespace moho
