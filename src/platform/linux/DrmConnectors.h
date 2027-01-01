// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation (issue #1113): how a display is connected, from the files of Linux' graphics
// drivers. X11 and Wayland do not tell it.

#include <filesystem>
#include <string_view>

#include "scfa/view/DisplayRecord.h"

namespace platform::window
{
  /**
   * @brief Adds the connection and the size of the display `name` to its record, where the files tell them.
   * @param folder Where the connectors are: /sys/class/drm.
   */
  void AddFromConnectors(const std::filesystem::path& folder, scfa::view::DisplayRecord& display);

  /**
   * @brief The connection that a connector's folder is named for, as card1-eDP-1.
   */
  [[nodiscard]] scfa::view::Connection ConnectionOf(std::string_view connector) noexcept;
} // namespace platform::window
