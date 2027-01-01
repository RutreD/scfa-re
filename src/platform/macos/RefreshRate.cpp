// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Engine addition: https://github.com/Draiget/scfa-re/issues/1190
#include "platform/macos/RefreshRate.h"

#include <CoreFoundation/CoreFoundation.h>
#include <CoreGraphics/CoreGraphics.h>
#include <pthread.h>

#include "platform/macos/ObjectiveC.h"

extern "C" id NSApp; // AppKit's NSApplication.h

namespace
{
  /**
   * Cut to whole numbers, as SDL does.
   */
  [[nodiscard]] platform::window::mac::Place PlaceOfDisplay(
    const unsigned int display
  )
  {
    const CGRect bounds = CGDisplayBounds(display);
    return {
      static_cast<int>(bounds.origin.x),
      static_cast<int>(bounds.origin.y),
      static_cast<int>(bounds.size.width),
      static_cast<int>(bounds.size.height)
    };
  }
} // namespace

double platform::window::mac::ShortestRefreshInterval(
  const id screens,
  Place (*const placeOf)(unsigned int display),
  const Place& wanted
)
{
  if (wanted.width <= 0 || wanted.height <= 0) { // an unknown display
    return 0.0;
  }
  for (unsigned long index = 0; index < Send<unsigned long>(screens, "count"); ++index) {
    const id screen = Send<id>(screens, "objectAtIndex:", index);
    // A CFString is an NSString: https://developer.apple.com/documentation/corefoundation/cfstring
    const id number = Send<id>(Send<id>(screen, "deviceDescription"), "objectForKey:", CFSTR("NSScreenNumber"));
    // The place of the display and not of the NSScreen, which counts from the lower left corner.
    if (number != nullptr && placeOf(Send<unsigned int>(number, "unsignedIntValue")) == wanted) {
      return Send<double>(screen, "minimumRefreshInterval");
    }
  }
  return 0.0;
}

double platform::window::mac::ShortestRefreshInterval(
  const Place& wanted
)
{
  if (NSApp == nullptr || pthread_main_np() == 0) {
    return 0.0;
  }
  // Before SDL's event loop runs, nobody else has a pool for what AppKit hands out here.
  const id pool = Send<id>(Send<id>(reinterpret_cast<id>(objc_getClass("NSAutoreleasePool")), "alloc"), "init");
  const id screens = Send<id>(reinterpret_cast<id>(objc_getClass("NSScreen")), "screens");
  const double interval = ShortestRefreshInterval(screens, &PlaceOfDisplay, wanted);
  Send<void>(pool, "drain");
  return interval;
}
