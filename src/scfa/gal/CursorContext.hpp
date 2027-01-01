// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

#include <memory>
#include "scfa/gal/Texture.hpp"
#include "platform/Platform.h"

namespace scfa::gal
{
  /**
   * A hardware cursor image: the hotspot and the texture holding the pixels.
   * `CD3DDevice::SetCursor` fills one in place - the hotspot, then the
   * texture handle with a use-count retain - and hands it to
   * `Device::SetCursor`.
   */
  class CursorContext
  {
  public:
    /**
     * Initializes a zero hotspot and an empty texture handle.
     */
    CursorContext();

    /**
     * Copies the two hotspot ints out of `hotspot` and retains the by-value
     * texture handle (`ret 0xC`: one pointer, one 8-byte handle).
     */
    CursorContext(const POINT& hotspot, std::shared_ptr<Texture> texture);

    /**
     * Releases the texture handle.
     */
    virtual ~CursorContext();

  public:
    std::int32_t hotspotX_ = 0;
    std::int32_t hotspotY_ = 0;
    std::shared_ptr<Texture> texture_;
    /**
     * Added in our engine implementation (issue #879): how many of the display's pixels one of the picture's is wide
     * (scfa::view::ScreenSpaces::Enlargement), as the window system draws the cursor over the enlarged picture.
     */
    float enlargement_ = 1.0f;
  };
} // namespace scfa::gal
