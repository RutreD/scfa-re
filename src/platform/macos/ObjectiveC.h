// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Engine addition: https://github.com/Draiget/scfa-re/issues/881
#pragma once

#include <objc/message.h>
#include <objc/runtime.h>

namespace platform::window::mac
{
  /**
   * Cocoa through the C interface of the Objective-C runtime, as the engine needs only a few of its calls.
   */
  template <class Result, class... Arguments>
  Result Send(
    const id object,
    const char* const message,
    const Arguments... arguments
  )
  {
    // objc_msgSend has to be called with the type of the method:
    // https://developer.apple.com/documentation/apple-silicon/addressing-architectural-differences-in-your-macos-code
    return reinterpret_cast<Result (*)(id, SEL, Arguments...)>(&objc_msgSend)(
      object, sel_registerName(message), arguments...
    );
  }
} // namespace platform::window::mac
