// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Engine addition: https://github.com/Draiget/scfa-re/issues/881
#include "MacQuitApplication.h"
#include "platform/macos/ObjectiveC.h"

extern "C" id NSApp; // AppKit's NSApplication.h

namespace mac_quit_test
{
  using platform::window::mac::Send;

  QuitApplication& Application()
  {
    // terminate: as SDL has it, and quit:reply: as Cocoa answers the Apple event.
    static QuitApplication application = []() -> QuitApplication {
      const Class made = objc_allocateClassPair(objc_getClass("NSObject"), "ScfaQuitTestApplication", 0);
      if (made == nullptr) {
        return {};
      }
      const auto terminate = +[](id, SEL, id) {
        ++Application().systemQuits;
      };
      const auto reply = +[](const id self, SEL, id, id) {
        Send<void>(self, "terminate:", id{nullptr});
      };
      if (
        !class_addMethod(made, sel_registerName("terminate:"), reinterpret_cast<IMP>(terminate), "v@:@") ||
        !class_addMethod(made, sel_registerName("quit:reply:"), reinterpret_cast<IMP>(reply), "v@:@@")
      ) {
        objc_disposeClassPair(made);
        return {};
      }
      objc_registerClassPair(made);
      return {made, Send<id>(Send<id>(reinterpret_cast<id>(made), "alloc"), "init"), 0};
    }();
    return application;
  }

  bool InstallOnStandIn(
    void (*const install)()
  )
  {
    if (NSApp || !Application().receiver) {
      return false;
    }
    struct ClearApplication
    {
      ~ClearApplication()
      {
        NSApp = nullptr;
      }
    } clear;
    NSApp = Application().receiver;
    install();
    return true;
  }

  void RequestQuit()
  {
    Send<void>(Application().receiver, "terminate:", id{nullptr});
  }
} // namespace mac_quit_test
