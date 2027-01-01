// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Whether macOS's `terminate:` comes from the player or from the system (src/platform/macos/Quit.h), issue #881. The
// Apple events stay inside the process, and a class of the test stands for SDL's application: no window, no Dock icon.

#include "MacQuitApplication.h"
#include "platform/macos/ObjectiveC.h"
#include "platform/macos/Quit.h"

#include <optional>

#include <CoreServices/CoreServices.h>
#include <gtest/gtest.h>
#include <objc/message.h>
#include <objc/runtime.h>

extern "C" id NSApp; // AppKit's NSApplication.h

namespace
{
  using mac_quit_test::Application;
  using platform::window::mac::Send;

  int gPlayerQuits = 0;

  id ClassNamed(
    const char* const name
  )
  {
    return reinterpret_cast<id>(objc_getClass(name));
  }

  /**
   * Sends the application the event of a Quit from outside, with the reason if there is one.
   */
  void QuitFromOutside(
    const std::optional<OSType> reason,
    const char* const setter = "setAttributeDescriptor:forKeyword:"
  )
  {
    const id manager = Send<id>(ClassNamed("NSAppleEventManager"), "sharedAppleEventManager");
    Send<void>(
      manager,
      "setEventHandler:andSelector:forEventClass:andEventID:",
      Application().receiver,
      sel_registerName("quit:reply:"),
      AEEventClass{kCoreEventClass},
      AEEventID{kAEQuitApplication}
    );
    const id descriptors = ClassNamed("NSAppleEventDescriptor");
    const id event = Send<id>(
      descriptors,
      "appleEventWithEventClass:eventID:targetDescriptor:returnID:transactionID:",
      AEEventClass{kCoreEventClass},
      AEEventID{kAEQuitApplication},
      Send<id>(descriptors, "nullDescriptor"),
      AEReturnID{kAutoGenerateReturnID},
      AETransactionID{kAnyTransactionID}
    );
    if (reason.has_value()) {
      Send<void>(event, setter, Send<id>(descriptors, "descriptorWithEnumCode:", *reason), AEKeyword{kAEQuitReason});
    }
    AppleEvent reply{typeNull, nullptr};
    const auto* const raw = Send<const AEDesc*>(event, "aeDesc");
    EXPECT_EQ(Send<OSErr>(manager, "dispatchRawAppleEvent:withRawReply:handlerRefCon:", raw, &reply, SRefCon{}), noErr);
  }

  class MacQuit : public testing::Test
  {
  protected:
    void SetUp() override
    {
      ASSERT_NE(Application().receiver, nullptr);
      platform::window::mac::TakeOverTerminate(Application().type, [] {
        ++gPlayerQuits;
      });
      gPlayerQuits = 0;
      Application().systemQuits = 0;
    }

    void ExpectThePlayer() const
    {
      EXPECT_EQ(gPlayerQuits, 1);
      EXPECT_EQ(Application().systemQuits, 0U);
    }

    void ExpectTheSystem() const
    {
      EXPECT_EQ(gPlayerQuits, 0);
      EXPECT_EQ(Application().systemQuits, 1U);
    }
  };
} // namespace

// The item of the application's menu calls terminate: itself.
TEST_F(
  MacQuit,
  CmdQIsThePlayer
)
{
  mac_quit_test::RequestQuit();
  ExpectThePlayer();
}

TEST_F(
  MacQuit,
  QuitInTheDockIsThePlayer
)
{
  QuitFromOutside(std::nullopt);
  ExpectThePlayer();
}

TEST_F(
  MacQuit,
  ALogoutIsTheSystem
)
{
  QuitFromOutside(kAEReallyLogOut);
  ExpectTheSystem();
}

TEST_F(
  MacQuit,
  ARestartIsTheSystem
)
{
  QuitFromOutside(kAERestart);
  ExpectTheSystem();
}

TEST_F(
  MacQuit,
  AShutdownIsTheSystem
)
{
  QuitFromOutside(kAEShutDown);
  ExpectTheSystem();
}

/**
 * Apple's header calls the reason a parameter.
 */
TEST_F(
  MacQuit,
  AReasonInAParameterCountsToo
)
{
  QuitFromOutside(kAEReallyLogOut, "setParamDescriptor:forKeyword:");
  ExpectTheSystem();
}

/**
 * SDL's drivers without a screen make no application. Asking for one here would put the program into the Dock.
 */
TEST(
  MacQuitWithoutAScreen,
  NoApplicationIsMade
)
{
  ASSERT_EQ(NSApp, nullptr);
  platform::window::mac::TakeOverTerminate([] {});
  EXPECT_EQ(NSApp, nullptr);
}
