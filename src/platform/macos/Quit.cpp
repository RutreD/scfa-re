// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Engine addition: https://github.com/Draiget/scfa-re/issues/881
#include "platform/macos/Quit.h"

#include <cstdint>
#include <optional>

#include <CoreServices/CoreServices.h>
#include <objc/runtime.h>

#include "platform/macos/ObjectiveC.h"
#include "platform/shell/QuitRequest.h"

extern "C" id NSApp; // AppKit's NSApplication.h

namespace
{
  using platform::window::mac::Send;
  using Terminate = void (*)(id, SEL, id);

  Terminate gSystemQuits = nullptr; // SDL's terminate:
  void (*gPlayerQuits)() = nullptr;

  /**
   * The reason in the Apple event that is being handled, if there is one.
   */
  [[nodiscard]] std::optional<std::uint32_t> ReasonOfTheEvent()
  {
    const id managers = reinterpret_cast<id>(objc_getClass("NSAppleEventManager"));
    const id event = Send<id>(Send<id>(managers, "sharedAppleEventManager"), "currentAppleEvent");
    if (event == nullptr) {
      return std::nullopt;
    }
    // Apple's AERegistry.h calls it a parameter; https://developer.apple.com/forums/thread/94126 reads an attribute.
    id reason = Send<id>(event, "attributeDescriptorForKeyword:", AEKeyword{kAEQuitReason});
    if (reason == nullptr) {
      reason = Send<id>(event, "paramDescriptorForKeyword:", AEKeyword{kAEQuitReason});
    }
    if (reason == nullptr) {
      return std::nullopt;
    }
    return Send<OSType>(reason, "enumCodeValue");
  }

  void OnTerminate(
    const id application,
    const SEL command,
    const id sender
  )
  {
    if (platform::shell::QuitByReason(ReasonOfTheEvent()) == platform::shell::QuitBy::Program) {
      gPlayerQuits();
    } else {
      gSystemQuits(application, command, sender);
    }
  }
} // namespace

void platform::window::mac::TakeOverTerminate(
  objc_class* const application,
  void (*const playerQuits)()
)
{
  const Method terminate = class_getInstanceMethod(application, sel_registerName("terminate:"));
  if (terminate == nullptr || method_getImplementation(terminate) == reinterpret_cast<IMP>(&OnTerminate)) {
    return;
  }
  gPlayerQuits = playerQuits;
  gSystemQuits = reinterpret_cast<Terminate>(method_getImplementation(terminate));
  (void)method_setImplementation(terminate, reinterpret_cast<IMP>(&OnTerminate));
}

void platform::window::mac::TakeOverTerminate(
  void (*const playerQuits)()
)
{
  // SDL's drivers without a screen make no application. sharedApplication would make one and put the program into the
  // Dock.
  if (NSApp != nullptr) {
    TakeOverTerminate(object_getClass(NSApp), playerQuits);
  }
}
