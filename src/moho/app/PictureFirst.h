// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <utility>

namespace moho
{
  /**
   * @brief Added in our engine implementation (issue #1413): the main loop's picture, and behind it what must not keep
   * it back, such as scripts that hear of the row under the mouse.
   *
   * @param paint Draws the frame's picture if one is due; its answer is returned.
   * @param painted Whether a picture was drawn since the last call, here or in a paint message.
   * @param behind Runs only when one was.
   */
  template <class Paint, class Painted, class Behind>
  bool PictureFirst(
    Paint&& paint,
    Painted&& painted,
    Behind&& behind
  )
  {
    const bool ran = std::forward<Paint>(paint)();
    if (std::forward<Painted>(painted)()) {
      std::forward<Behind>(behind)();
    }
    return ran;
  }
} // namespace moho
