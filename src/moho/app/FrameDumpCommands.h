// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "legacy/containers/String.h"
#include "legacy/containers/Vector.h"

namespace moho
{
  // Frame-dump state. Defined in `moho/app/WxRuntimeTypes.cpp` next to its
  // consumer `REN_MaybeDumpFrame`; the two console commands below are the only
  // writers. The declarations live here rather than in `WxRuntimeTypes.h`
  // because that header re-declares the wx class hierarchy and cannot be
  // combined with the real `<wx/dirdlg.h>` this command family needs.

  /**
   * Zero disables dumping, a positive value dumps one frame per render and
   * counts down, a negative value dumps indefinitely.
   */
  extern int dump_frameRate;

  /**
   * Monotonic index appended to each dumped frame's filename.
   */
  extern int dump_outputFrameNumber;

  /**
   * Timestamp token embedded in dumped frame filenames.
   */
  extern fa::string dump_Timestamp;

  /**
   * Base directory / name prefix for dumped frame files.
   */
  extern fa::string dump_frameDumpName;

  /**
   * Refreshes `dump_Timestamp` from the wall clock and sanitizes it for use in
   * a filename: spaces become underscores and colons are dropped.
   */
  void DUMP_UpdateTimestamp();

  /**
   * Offers a directory picker seeded with the current `dump_frameDumpName`, falling back to
   * `%USERPROFILE%/Desktop/SC_CAPTURE` when none is set yet.
   */
  [[nodiscard]] bool DUMP_PromptFilename();

  /**
   * `dump_Frames` console command. Toggles continuous frame dumping: running means stop and report the frame reached,
   * stopped means prompt for a directory and arm an unbounded dump.
   */
  void DUMP_Frames(const fa::vector<fa::string>& args);

  /**
   * `dump_Frame` console command. Arms a single-frame dump, taking the output directory from the one optional argument,
   * from the previous directory when that argument is `.`, or from the user's screenshot directory otherwise.
   */
  void DUMP_Frame(const fa::vector<fa::string>& args);

} // namespace moho
