// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "scfa/gal/backends/d3d10/D3D10Private.h"

#include "scfa/gal/backends/common/WindowsCursor.h"

namespace scfa::gal
{
  /**
   * Applies the non-deleting destructor body lanes for `CursorD3D10`.
   */
  void DestroyCursorD3D10Body(
    CursorD3D10* const cursor
  ) noexcept
  {
    cursor->Destroy();
  }

  /**
   * Initializes one cursor wrapper and clears retained cursor/icon handle lanes.
   */
  CursorD3D10::CursorD3D10()
    : previousCursor_(nullptr)
    , cursorIcon_(nullptr)
  {}

  CursorD3D10::~CursorD3D10()
  {
    DestroyCursorD3D10Body(this);
  }

  /**
   * Restores the previous native cursor, destroys retained icon state, and
   * clears both cursor/icon handle lanes.
   */
  void CursorD3D10::Destroy()
  {
    ::SetCursor(previousCursor_);
    if (cursorIcon_ != nullptr) {
      ::DestroyIcon(cursorIcon_);
    }

    previousCursor_ = nullptr;
    cursorIcon_ = nullptr;
  }

  /**
   * Resets prior cursor/icon state, builds one icon from caller cursor context,
   * applies it as the active native cursor, and stores the returned prior cursor.
   */
  HCURSOR CursorD3D10::SetCursor(
    const CursorContext* const context
  )
  {
    Destroy();

    cursorIcon_ = BuildCursorIcon(
      context->hotspotX_, context->hotspotY_, *context->texture_, true, WantedCursorSize(context->enlargement_)
    );
    previousCursor_ = ::SetCursor(cursorIcon_);
    return previousCursor_;
  }

  /**
   * Validates icon initialization state and applies the retained icon as
   * current native cursor.
   */
  HCURSOR CursorD3D10::InitCursor()
  {
    if (cursorIcon_ == nullptr) {
      ThrowGalError("CursorD3D10.cpp", 70, "cursor used before initialisation");
    }

    return ::SetCursor(cursorIcon_);
  }

  /**
   * bool
   */
  int CursorD3D10::ShowCursor(
    const bool show
  )
  {
    if (cursorIcon_ == nullptr) {
      ThrowGalError("CursorD3D10.cpp", 76, "cursor used before initialisation");
    }

    return ShowWindowsCursor(show);
  }
} // namespace scfa::gal
