// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The rate that a screen of macOS really runs at (src/platform/macos/RefreshRate.h), issue #1190. Objects of the test
// stand for the screens: no window, no display and no application.

#include "platform/macos/RefreshRate.h"

#include <CoreFoundation/CoreFoundation.h>
#include <gtest/gtest.h>
#include <objc/runtime.h>

extern "C" id NSApp; // AppKit's NSApplication.h

namespace
{
  using platform::window::mac::Place;
  using platform::window::mac::ShortestRefreshInterval;

  /**
   * Two displays side by side, the second one left of the first.
   */
  constexpr unsigned int kSlow = 1;
  constexpr unsigned int kFast = 3;
  constexpr Place kSlowPlace{0, 0, 1512, 982};
  constexpr Place kFastPlace{-3840, -200, 3840, 2160};

  Place PlaceOf(
    const unsigned int display
  )
  {
    return display == kSlow ? kSlowPlace : display == kFast ? kFastPlace : Place{};
  }

  /**
   * An object that answers what the engine asks an NSScreen.
   */
  template <unsigned int kDisplay>
  id Screen(
    const char* const name,
    double (*const interval)(id, SEL)
  )
  {
    const Class made = objc_allocateClassPair(objc_getClass("NSObject"), name, 0);
    (void)class_addMethod(
      made,
      sel_registerName("deviceDescription"),
      reinterpret_cast<IMP>(+[](id, SEL) -> const void* {
      const int display = kDisplay;
      const void* key = CFSTR("NSScreenNumber");
      const void* number = CFNumberCreate(nullptr, kCFNumberIntType, &display);
      return CFDictionaryCreate(
        nullptr, &key, &number, 1, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks
      );
    }),
      "@@:"
    );
    (void)class_addMethod(made, sel_registerName("minimumRefreshInterval"), reinterpret_cast<IMP>(interval), "d@:");
    objc_registerClassPair(made);
    return class_createInstance(made, 0);
  }

  id Screens()
  {
    static const id screens = [] {
      const void* both[] = {
        Screen<kSlow>(
          "ScfaTestScreenSlow",
          [](id, SEL) {
        return 1.0 / 60.0;
      }
        ),
        Screen<kFast>("ScfaTestScreenFast", [](id, SEL) {
        return 1.0 / 164.99;
      }),
      };
      return reinterpret_cast<id>(const_cast<__CFArray*>(CFArrayCreate(nullptr, both, 2, nullptr)));
    }();
    return screens;
  }

  TEST(
    MacRefreshRate,
    EachDisplayHasTheRateOfItsOwnScreen
  )
  {
    EXPECT_DOUBLE_EQ(ShortestRefreshInterval(Screens(), &PlaceOf, kFastPlace), 1.0 / 164.99);
    EXPECT_DOUBLE_EQ(ShortestRefreshInterval(Screens(), &PlaceOf, kSlowPlace), 1.0 / 60.0);
  }

  TEST(
    MacRefreshRate,
    ADisplayThatIsGoneHasNone
  )
  {
    EXPECT_EQ(ShortestRefreshInterval(Screens(), &PlaceOf, Place{1512, 0, 1920, 1080}), 0.0);
    EXPECT_EQ(ShortestRefreshInterval(Screens(), &PlaceOf, Place{}), 0.0);
  }

  /**
   * SDL's drivers without a screen make no application. Asking for one here would put the program into the Dock.
   */
  TEST(
    MacRefreshRate,
    WithoutAnApplicationNoScreenIsAsked
  )
  {
    ASSERT_EQ(NSApp, nullptr);
    EXPECT_EQ(ShortestRefreshInterval(Place{0, 0, 1920, 1080}), 0.0);
    EXPECT_EQ(NSApp, nullptr);
  }
} // namespace
