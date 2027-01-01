// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <filesystem>
#include <string>

namespace scfa::editor
{
  class EdDocument;

  /**
   * What one map's save round trip found.
   */
  struct RoundTripResult
  {
    bool ok = false;
    /**
     * Saving the map a second time gave the same bytes.
     */
    bool stable = false;
    /**
     * The map has a file of its own on disk, and the first save has its exact bytes.
     */
    bool hasDiskFile = false;
    bool sameAsOriginal = false;
    /**
     * What differed, or why it failed; empty when nothing did.
     */
    std::string differences;
  };

  /**
   * The save check of board task WPE.5 for the open map: writes its `.scmap` into `folder`.
   */
  RoundTripResult RoundTripMap(EdDocument& document, const std::filesystem::path& folder);
} // namespace scfa::editor
