// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "ScriptFixture.h"

#include <array>
#include <format>
#include <thread>
#include <utility>

#include "platform/sdl/TestInputQueue.h"
#include "platform/windows/WindowsKeyMessageRepeat.h"

/**
 * The dummy keyboard uses the same pinned SDL backend entry points as the platform drivers.
 */
extern "C" void SDL_AddKeyboard(SDL_KeyboardID keyboardID, const char* name);
extern "C" void SDL_RemoveKeyboard(SDL_KeyboardID keyboardID);
extern "C" bool
SDL_SendKeyboardKey(Uint64 timestamp, SDL_KeyboardID keyboardID, int rawcode, SDL_Scancode scancode, bool down);

namespace scripted_input
{
  namespace
  {
    namespace windows_repeat = platform::window::sdl::windows_key_message_repeat;

    constexpr SDL_KeyboardID kDummyKeyboardId = 1;
    constexpr Uint16 kWindowsARawScancode = 0x1e;

    SDL_Event WindowsAKeyDown(
      const Uint16 rawScancode
    )
    {
      SDL_Event event{};
      event.type = SDL_EVENT_KEY_DOWN;
      event.key.scancode = SDL_SCANCODE_A;
      event.key.key = SDLK_A;
      event.key.raw = rawScancode;
      event.key.down = true;
      return event;
    }
  } // namespace

  TEST(
    WindowsKeyMessageRepeatTests,
    MessageScancodesMatchThePinnedSdlWindowsEncoding
  )
  {
    EXPECT_EQ(windows_repeat::RawScancodeFromMessage(0x1e, false), kWindowsARawScancode);
    EXPECT_EQ(windows_repeat::RawScancodeFromMessage(0x9e, false), kWindowsARawScancode);
    EXPECT_EQ(windows_repeat::RawScancodeFromMessage(0x1d, true), 0xe01d);
    EXPECT_EQ(windows_repeat::RawScancodeFromMessage(0x45, false), 0xe046);
    EXPECT_EQ(windows_repeat::RawScancodeFromMessage(0, false, 0xe11d), 0xe046);
    EXPECT_EQ(windows_repeat::RawScancodeFromMessage(0, false, 0xe020), 0xe020);
    EXPECT_EQ(windows_repeat::RawScancodeFromMessage(0, false), 0);
  }

  TEST_F(
    TestInputScriptTests,
    WindowsRepeatMarkerAdmitsScriptKeyAndMarksOnlyTheMatchingNativePress
  )
  {
    SDL_SetEventFilter(&windows_repeat::MarkRepeat, nullptr);
    windows_repeat::RememberRepeatScancode(kWindowsARawScancode);

    platform::window::sdl::TestInputQueue queue;
    auto scriptPress = WindowsAKeyDown(0);
    EXPECT_TRUE(queue.Submit(scriptPress, 1));
    EXPECT_FALSE(scriptPress.key.repeat);

    auto devicePress = WindowsAKeyDown(kWindowsARawScancode);
    devicePress.key.which = kDummyKeyboardId;
    EXPECT_TRUE(SDL_PushEvent(&devicePress));
    EXPECT_FALSE(devicePress.key.repeat);

    auto differentKey = WindowsAKeyDown(0x30);
    differentKey.key.scancode = SDL_SCANCODE_B;
    differentKey.key.key = SDLK_B;
    EXPECT_TRUE(SDL_PushEvent(&differentKey));
    EXPECT_FALSE(differentKey.key.repeat);

    auto release = WindowsAKeyDown(kWindowsARawScancode);
    release.type = SDL_EVENT_KEY_UP;
    release.key.down = false;
    EXPECT_TRUE(SDL_PushEvent(&release));
    EXPECT_FALSE(release.key.repeat);

    auto nativePress = WindowsAKeyDown(kWindowsARawScancode);
    EXPECT_TRUE(SDL_PushEvent(&nativePress));
    EXPECT_TRUE(nativePress.key.repeat);

    auto subsequentPress = WindowsAKeyDown(kWindowsARawScancode);
    EXPECT_TRUE(SDL_PushEvent(&subsequentPress));
    EXPECT_FALSE(subsequentPress.key.repeat);

    auto subsequentScriptPress = WindowsAKeyDown(0);
    EXPECT_TRUE(queue.Submit(subsequentScriptPress, 2));
    EXPECT_FALSE(subsequentScriptPress.key.repeat);
  }

  TEST_F(
    TestInputScriptTests,
    WindowsRepeatMarkerResetsAndPreservesSdlRepeat
  )
  {
    SDL_SetEventFilter(&windows_repeat::MarkRepeat, nullptr);
    windows_repeat::RememberRepeatScancode(kWindowsARawScancode);
    windows_repeat::RememberRepeatScancode(0);

    auto firstPress = WindowsAKeyDown(kWindowsARawScancode);
    EXPECT_TRUE(SDL_PushEvent(&firstPress));
    EXPECT_FALSE(firstPress.key.repeat);

    firstPress.key.repeat = true;
    EXPECT_TRUE(SDL_PushEvent(&firstPress));
    EXPECT_TRUE(firstPress.key.repeat);
  }

  TEST_F(
    TestInputScriptTests,
    WindowsRepeatMarkerBelongsToTheMessageProducerThread
  )
  {
    SDL_SetEventFilter(&windows_repeat::MarkRepeat, nullptr);
    windows_repeat::RememberRepeatScancode(kWindowsARawScancode);

    auto workerPress = WindowsAKeyDown(kWindowsARawScancode);
    bool workerPushed = false;
    std::thread producer([&] {
      workerPushed = SDL_PushEvent(&workerPress);
    });
    producer.join();
    EXPECT_TRUE(workerPushed);
    EXPECT_FALSE(workerPress.key.repeat);

    auto messagePress = WindowsAKeyDown(kWindowsARawScancode);
    EXPECT_TRUE(SDL_PushEvent(&messagePress));
    EXPECT_TRUE(messagePress.key.repeat);
  }

  TEST_F(
    TestInputScriptTests,
    BorrowedShiftSurvivesPhysicalReleaseWithoutAnExtraEdge
  )
  {
    const auto window = CreateDummyWindow();
    ASSERT_NE(window, nullptr);
    ASSERT_EQ(SDL_GetKeyboardFocus(), window.get());
    SDL_SetModState(SDL_KMOD_CAPS);
    ASSERT_TRUE(SDL_SendKeyboardKey(0, kDummyKeyboardId, 0, SDL_SCANCODE_LSHIFT, true));
    ASSERT_TRUE(SDL_GetKeyboardState(nullptr)[SDL_SCANCODE_LSHIFT]);
    SDL_FlushEvent(SDL_EVENT_KEY_DOWN);

    ASSERT_TRUE(StartFixture("hold shift\nwait 0\nwait 0\nrelease\n"));
    platform::window::test::Tick();
    EXPECT_TRUE(platform::window::test::IsModifierHeld(VK_SHIFT));
    EXPECT_TRUE(platform::window::test::IsModifierHeld(VK_RSHIFT));
    EXPECT_FALSE(SDL_HasEvents(SDL_EVENT_KEY_DOWN, SDL_EVENT_KEY_UP));
    ASSERT_TRUE(SDL_SendKeyboardKey(0, kDummyKeyboardId, 0, SDL_SCANCODE_LSHIFT, false));
    ASSERT_FALSE(SDL_GetKeyboardState(nullptr)[SDL_SCANCODE_LSHIFT]);
    ASSERT_EQ(SDL_GetModState(), SDL_KMOD_CAPS);
    SDL_FlushEvent(SDL_EVENT_KEY_UP);

    platform::window::test::Tick();
    EXPECT_TRUE(platform::window::test::IsModifierHeld(VK_SHIFT));
    EXPECT_TRUE(platform::window::test::IsModifierHeld(VK_RSHIFT));
    EXPECT_FALSE(SDL_GetKeyboardState(nullptr)[SDL_SCANCODE_LSHIFT]);
    EXPECT_EQ(SDL_GetModState(), SDL_KMOD_LSHIFT | SDL_KMOD_CAPS);
    platform::window::test::Tick();
    EXPECT_FALSE(platform::window::test::IsModifierHeld(VK_SHIFT));
    EXPECT_FALSE(platform::window::test::IsModifierHeld(VK_RSHIFT));
    EXPECT_FALSE(SDL_GetKeyboardState(nullptr)[SDL_SCANCODE_LSHIFT]);
    EXPECT_EQ(SDL_GetModState(), SDL_KMOD_CAPS);
    EXPECT_FALSE(SDL_HasEvents(SDL_EVENT_KEY_DOWN, SDL_EVENT_KEY_UP));
    EXPECT_EQ(result.completions, 1U);
  }

  TEST_F(
    TestInputScriptTests,
    BorrowedShiftCleanupKeepsTheLaterPhysicalPress
  )
  {
    const auto window = CreateDummyWindow();
    ASSERT_NE(window, nullptr);
    ASSERT_EQ(SDL_GetKeyboardFocus(), window.get());
    ASSERT_TRUE(SDL_SendKeyboardKey(0, kDummyKeyboardId, 0, SDL_SCANCODE_LSHIFT, true));
    ASSERT_TRUE(SDL_GetKeyboardState(nullptr)[SDL_SCANCODE_LSHIFT]);
    SDL_FlushEvent(SDL_EVENT_KEY_DOWN);

    ASSERT_TRUE(StartFixture("hold shift\nwait 0\nwait 0\n"));
    platform::window::test::Tick();
    ASSERT_FALSE(SDL_HasEvents(SDL_EVENT_KEY_DOWN, SDL_EVENT_KEY_UP));
    ASSERT_TRUE(SDL_SendKeyboardKey(0, kDummyKeyboardId, 0, SDL_SCANCODE_LSHIFT, false));
    ASSERT_FALSE(SDL_GetKeyboardState(nullptr)[SDL_SCANCODE_LSHIFT]);
    SDL_FlushEvent(SDL_EVENT_KEY_UP);
    platform::window::test::Tick();
    ASSERT_EQ(SDL_GetModState(), SDL_KMOD_LSHIFT);
    ASSERT_FALSE(SDL_GetKeyboardState(nullptr)[SDL_SCANCODE_LSHIFT]);
    ASSERT_FALSE(SDL_HasEvents(SDL_EVENT_KEY_DOWN, SDL_EVENT_KEY_UP));

    ASSERT_TRUE(SDL_SendKeyboardKey(0, kDummyKeyboardId, 0, SDL_SCANCODE_LSHIFT, true));
    ASSERT_TRUE(SDL_GetKeyboardState(nullptr)[SDL_SCANCODE_LSHIFT]);
    platform::window::test::Tick();

    EXPECT_EQ(result.completions, 1U);
    EXPECT_FALSE(platform::window::test::IsModifierHeld(VK_SHIFT));
    EXPECT_FALSE(platform::window::test::IsModifierHeld(VK_RSHIFT));
    EXPECT_TRUE(SDL_GetKeyboardState(nullptr)[SDL_SCANCODE_LSHIFT]);
    EXPECT_EQ(SDL_GetModState(), SDL_KMOD_LSHIFT);
    SDL_Event edges[2]{};
    ASSERT_EQ(SDL_PeepEvents(edges, 2, SDL_PEEKEVENT, SDL_EVENT_KEY_DOWN, SDL_EVENT_KEY_UP), 1);
    EXPECT_EQ(edges[0].type, SDL_EVENT_KEY_DOWN);
    EXPECT_EQ(edges[0].key.scancode, SDL_SCANCODE_LSHIFT);
    EXPECT_EQ(edges[0].key.which, kDummyKeyboardId);
    EXPECT_EQ(edges[0].key.windowID, SDL_GetWindowID(window.get()));
    EXPECT_TRUE(SDL_SendKeyboardKey(0, kDummyKeyboardId, 0, SDL_SCANCODE_LSHIFT, false));
  }

  TEST_F(
    TestInputScriptTests,
    PhysicalModifiersTakeOverScriptHoldsUntilTheHardwareRelease
  )
  {
    const auto window = CreateDummyWindow();
    ASSERT_NE(window, nullptr);
    ASSERT_EQ(SDL_GetKeyboardFocus(), window.get());
    const SDL_WindowID windowId = SDL_GetWindowID(window.get());
    const bool* const keyboard = SDL_GetKeyboardState(nullptr);
    ASSERT_TRUE(SDL_SendKeyboardKey(0, kDummyKeyboardId, 0, SDL_SCANCODE_RCTRL, true));
    SDL_FlushEvent(SDL_EVENT_KEY_DOWN);

    enum class HoldCleanup
    {
      ExplicitRelease,
      ScriptEnd,
      Interruption,
    };
    struct ModifierTakeoverCase
    {
      const char* steps;
      SDL_Scancode physicalScan;
      SDL_Keymod physicalFlag;
      SDL_Scancode scriptScan;
      HoldCleanup cleanup;
    };
    constexpr ModifierTakeoverCase takeovers[]{
      {
        "hold ctrl shift\nwait 0\nrelease\nwait 0\n",
        SDL_SCANCODE_LSHIFT,
        SDL_KMOD_LSHIFT,
        SDL_SCANCODE_LCTRL,
        HoldCleanup::ExplicitRelease,
      },
      {"hold shift alt\nwait 0\n", SDL_SCANCODE_LALT, SDL_KMOD_LALT, SDL_SCANCODE_LSHIFT, HoldCleanup::ScriptEnd},
      {"hold alt ctrl\nwait 0\n", SDL_SCANCODE_LCTRL, SDL_KMOD_LCTRL, SDL_SCANCODE_LALT, HoldCleanup::Interruption},
    };
    for (const auto& [steps, physicalScan, physicalFlag, scriptScan, cleanup] : takeovers) {
      SCOPED_TRACE(steps);
      result = {};
      const bool explicitRelease = cleanup == HoldCleanup::ExplicitRelease;
      const bool interrupted = cleanup == HoldCleanup::Interruption;
      ASSERT_TRUE(StartFixture(steps));
      platform::window::test::Tick();
      ASSERT_TRUE(platform::window::test::IsActive());
      ASSERT_FALSE(keyboard[physicalScan]);
      ASSERT_FALSE(keyboard[scriptScan]);

      SDL_Event edges[4]{};
      const auto takeEdges = [&] {
        return SDL_PeepEvents(edges, 4, SDL_GETEVENT, SDL_EVENT_KEY_DOWN, SDL_EVENT_KEY_UP);
      };
      ASSERT_EQ(takeEdges(), 2);
      EXPECT_EQ(edges[0].type, SDL_EVENT_KEY_DOWN);
      EXPECT_EQ(edges[0].key.scancode, scriptScan);
      EXPECT_EQ(edges[0].key.which, 0U);
      EXPECT_EQ(edges[1].type, SDL_EVENT_KEY_DOWN);
      EXPECT_EQ(edges[1].key.scancode, physicalScan);
      EXPECT_EQ(edges[1].key.which, 0U);

      ASSERT_TRUE(SDL_SendKeyboardKey(0, kDummyKeyboardId, 0, physicalScan, true));
      ASSERT_TRUE(keyboard[physicalScan]);
      if (interrupted) {
        platform::window::test::Stop();
      } else {
        platform::window::test::Tick();
      }
      EXPECT_EQ(platform::window::test::IsActive(), explicitRelease);
      EXPECT_FALSE(platform::window::test::IsModifierHeld(VK_LSHIFT));
      EXPECT_FALSE(platform::window::test::IsModifierHeld(VK_LCONTROL));
      EXPECT_FALSE(platform::window::test::IsModifierHeld(VK_LMENU));
      EXPECT_TRUE(keyboard[physicalScan]);
      EXPECT_TRUE(keyboard[SDL_SCANCODE_RCTRL]);
      EXPECT_EQ(SDL_GetModState(), physicalFlag | SDL_KMOD_RCTRL);
      EXPECT_EQ(takeEdges(), 2) << "cleanup must leave the physical press and release only the script-owned modifier";
      EXPECT_EQ(edges[0].type, SDL_EVENT_KEY_DOWN);
      EXPECT_EQ(edges[0].key.scancode, physicalScan);
      EXPECT_EQ(edges[0].key.which, kDummyKeyboardId);
      EXPECT_EQ(edges[0].key.windowID, windowId);
      EXPECT_EQ(edges[1].type, SDL_EVENT_KEY_UP);
      EXPECT_EQ(edges[1].key.scancode, scriptScan);
      EXPECT_EQ(edges[1].key.which, 0U);
      EXPECT_EQ(edges[1].key.mod, physicalFlag | SDL_KMOD_RCTRL);

      ASSERT_TRUE(SDL_SendKeyboardKey(0, kDummyKeyboardId, 0, physicalScan, false));
      platform::window::test::Tick();
      platform::window::test::Stop();
      EXPECT_FALSE(platform::window::test::IsActive());
      EXPECT_FALSE(keyboard[physicalScan]);
      EXPECT_EQ(SDL_GetModState(), SDL_KMOD_RCTRL);
      ASSERT_EQ(takeEdges(), 1);
      EXPECT_EQ(edges[0].type, SDL_EVENT_KEY_UP);
      EXPECT_EQ(edges[0].key.scancode, physicalScan);
      EXPECT_EQ(edges[0].key.which, kDummyKeyboardId);
      EXPECT_EQ(edges[0].key.windowID, windowId);
      EXPECT_EQ(result.completions, interrupted ? 0U : 1U);
      EXPECT_EQ(result.failures, interrupted ? 1U : 0U);
    }
    EXPECT_TRUE(SDL_SendKeyboardKey(0, kDummyKeyboardId, 0, SDL_SCANCODE_RCTRL, false));
  }

  TEST_F(
    TestInputScriptTests,
    AChordRejectsAnAlreadyHeldPrimaryKey
  )
  {
    const auto window = CreateDummyWindow();
    ASSERT_NE(window, nullptr);
    ASSERT_EQ(SDL_GetKeyboardFocus(), window.get());
    ASSERT_TRUE(SDL_SendKeyboardKey(0, kDummyKeyboardId, 0, SDL_SCANCODE_A, true));
    ASSERT_TRUE(SDL_GetKeyboardState(nullptr)[SDL_SCANCODE_A]);
    SDL_FlushEvent(SDL_EVENT_KEY_DOWN);

    ASSERT_TRUE(StartFixture("key A shift\nlog unexpected progress\n"));
    platform::window::test::Tick();

    EXPECT_EQ(result.failure, "key is unavailable or already held");
    EXPECT_EQ(result.failures, 1U);
    EXPECT_EQ(result.completions, 0U);
    EXPECT_FALSE(result.ranLaterStep);
    EXPECT_TRUE(SDL_GetKeyboardState(nullptr)[SDL_SCANCODE_A]);
    EXPECT_FALSE(SDL_HasEvents(SDL_EVENT_KEY_DOWN, SDL_EVENT_KEY_UP));
    EXPECT_TRUE(SDL_SendKeyboardKey(0, kDummyKeyboardId, 0, SDL_SCANCODE_A, false));
  }

  TEST_F(
    TestInputScriptTests,
    FailedReleaseWithdrawsOnlyItsOwnUndispatchedPress
  )
  {
    const auto window = CreateDummyWindow();
    ASSERT_NE(window, nullptr);
    SDL_SetEventFilter([](void*, SDL_Event* event) {
      return event->type != SDL_EVENT_KEY_UP;
    }, nullptr);
    SDL_Event earlier{};
    earlier.type = SDL_EVENT_KEY_DOWN;
    earlier.key.windowID = SDL_GetWindowID(window.get());
    earlier.key.key = SDLK_A;
    earlier.key.scancode = SDL_SCANCODE_A;
    earlier.key.down = true;
    earlier.key.timestamp = 1;
    ASSERT_TRUE(SDL_PushEvent(&earlier));
    ASSERT_TRUE(StartFixture("key A ctrl shift alt\nlog unexpected progress\n"));
    platform::window::test::Tick();
    EXPECT_EQ(result.failures, 1U);
    EXPECT_FALSE(result.ranLaterStep);
    SDL_Event edges[8]{};
    ASSERT_EQ(SDL_PeepEvents(edges, 8, SDL_GETEVENT, SDL_EVENT_KEY_DOWN, SDL_EVENT_KEY_UP), 1);
    EXPECT_EQ(edges[0].key.timestamp, earlier.key.timestamp);
    EXPECT_EQ(edges[0].key.key, earlier.key.key);
  }

  TEST_F(
    TestInputScriptTests,
    ARefusedReleasePreservesOtherPressesAtTheSameTime
  )
  {
    const auto window = CreateDummyWindow();
    ASSERT_NE(window, nullptr);
    int added = 0;
    SDL_SetEventFilter([](void* data, SDL_Event* event) {
      if (event->type == SDL_EVENT_KEY_DOWN && event->key.key == SDLK_A) {
        // A virtual keyboard can share the script's unknown device id and tick.
        SDL_Event keys[]{*event, *event, *event};
        keys[0].key.repeat = true;
        keys[1].key.raw = 9;
        keys[2].key.mod = SDL_KMOD_RSHIFT;
        *static_cast<int*>(data) = SDL_PeepEvents(keys, 3, SDL_ADDEVENT, 0, 0);
      }
      return event->type != SDL_EVENT_KEY_UP;
    }, &added);
    ASSERT_TRUE(StartFixture("key A ctrl\n"));
    platform::window::test::Tick();
    SDL_SetEventFilter(nullptr, nullptr);
    ASSERT_EQ(added, 3);
    EXPECT_EQ(result.failures, 1U);
    SDL_Event edges[6]{};
    ASSERT_EQ(SDL_PeepEvents(edges, 6, SDL_GETEVENT, SDL_EVENT_KEY_DOWN, SDL_EVENT_KEY_UP), 3);
    EXPECT_TRUE(edges[0].key.repeat);
    EXPECT_EQ(edges[1].key.raw, 9);
    EXPECT_EQ(edges[2].key.mod, SDL_KMOD_RSHIFT);
  }

  TEST_F(
    TestInputScriptTests,
    PrimaryModifierMustNotBeClaimedTwice
  )
  {
    const auto window = CreateDummyWindow();
    ASSERT_NE(window, nullptr);
    for (const auto* const steps : {"key 0x10 shift\n", "hold shift\nkey 0x10\nrelease\n"}) {
      SCOPED_TRACE(steps);
      result = {};
      ASSERT_TRUE(StartFixture(steps));
      platform::window::test::Tick();
      EXPECT_EQ(result.failures, 1U);
      EXPECT_EQ(result.completions, 0U);
      SDL_Event edges[6]{};
      const int count = SDL_PeepEvents(edges, 6, SDL_GETEVENT, SDL_EVENT_KEY_DOWN, SDL_EVENT_KEY_UP);
      const bool held = steps[0] == 'h';
      EXPECT_EQ(count, held ? 2 : 0);
      if (held && count >= 2) {
        EXPECT_EQ(edges[0].type, SDL_EVENT_KEY_DOWN);
        EXPECT_EQ(edges[1].type, SDL_EVENT_KEY_UP);
      }
    }
  }

  TEST_F(
    TestInputScriptTests,
    AStandaloneModifierTapRetainsBothEdges
  )
  {
    const auto window = CreateDummyWindow();
    ASSERT_NE(window, nullptr);
    ASSERT_TRUE(StartFixture("key 0x10\n"));
    platform::window::test::Tick();
    EXPECT_TRUE(platform::window::test::IsActive());
    EXPECT_EQ(result.completions, 0U);
    platform::window::test::Tick();
    EXPECT_FALSE(platform::window::test::IsActive());
    EXPECT_EQ(result.completions, 1U);
    SDL_Event edges[3]{};
    ASSERT_EQ(SDL_PeepEvents(edges, 3, SDL_GETEVENT, SDL_EVENT_KEY_DOWN, SDL_EVENT_KEY_UP), 2);
    EXPECT_EQ(edges[0].type, SDL_EVENT_KEY_DOWN);
    EXPECT_EQ(edges[1].type, SDL_EVENT_KEY_UP);
    EXPECT_EQ(edges[0].key.scancode, SDL_SCANCODE_LSHIFT);
    EXPECT_EQ(edges[1].key.scancode, SDL_SCANCODE_LSHIFT);
  }

  TEST_F(
    TestInputScriptTests,
    AFinalKeyOrTextCompletesOnlyAfterItsDispatchPump
  )
  {
    const auto window = CreateDummyWindow();
    ASSERT_NE(window, nullptr);

    ASSERT_TRUE(StartFixture("key A\n"));
    platform::window::test::Tick();
    EXPECT_TRUE(platform::window::test::IsActive());
    EXPECT_EQ(result.completions, 0U);
    EXPECT_EQ(result.failures, 0U);
    SDL_Event edges[2]{};
    ASSERT_EQ(SDL_PeepEvents(edges, 2, SDL_GETEVENT, SDL_EVENT_KEY_DOWN, SDL_EVENT_KEY_UP), 2);
    EXPECT_EQ(edges[0].type, SDL_EVENT_KEY_DOWN);
    EXPECT_EQ(edges[1].type, SDL_EVENT_KEY_UP);
    platform::window::test::Tick();
    EXPECT_FALSE(platform::window::test::IsActive());
    EXPECT_EQ(result.completions, 1U);

    result = {};
    ASSERT_TRUE(StartFixture("text @main final value\n"));
    platform::window::test::Tick();
    EXPECT_TRUE(platform::window::test::IsActive());
    EXPECT_EQ(result.completions, 0U);
    SDL_Event text{};
    ASSERT_EQ(SDL_PeepEvents(&text, 1, SDL_GETEVENT, SDL_EVENT_TEXT_INPUT, SDL_EVENT_TEXT_INPUT), 1);
    EXPECT_STREQ(text.text.text, "final value");
    EXPECT_EQ(text.text.windowID, SDL_GetWindowID(window.get()));
    platform::window::test::Tick();
    EXPECT_FALSE(platform::window::test::IsActive());
    EXPECT_EQ(result.completions, 1U);
    EXPECT_EQ(result.failures, 0U);
  }

  TEST_F(
    TestInputScriptTests,
    PausedDispatchHasTheSameFinalBoundaryForKeyAndText
  )
  {
    const auto window = CreateDummyWindow();
    ASSERT_NE(window, nullptr);
    for (const auto* steps : {"key A\n", "text @main final\n"}) {
      SCOPED_TRACE(steps);
      result = {};
      ASSERT_TRUE(StartFixture(steps));
      platform::window::test::TickWhilePaused();
      ASSERT_TRUE(platform::window::test::IsActive());
      EXPECT_EQ(result.completions, 0U);
      ASSERT_TRUE(SDL_HasEvent(steps[0] == 'k' ? SDL_EVENT_KEY_UP : SDL_EVENT_TEXT_INPUT));
      SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
      platform::window::test::TickWhilePaused();
      EXPECT_FALSE(platform::window::test::IsActive());
      EXPECT_EQ(result.completions, 1U);
      EXPECT_EQ(result.failures, 0U);
    }
  }

  TEST_F(
    TestInputScriptTests,
    AFinalKeyInterruptedByStopFailsInsteadOfCompleting
  )
  {
    const auto window = CreateDummyWindow();
    ASSERT_NE(window, nullptr);
    ASSERT_TRUE(StartFixture("key A\n"));
    platform::window::test::Tick();
    ASSERT_TRUE(platform::window::test::IsActive());

    platform::window::test::Stop();
    EXPECT_FALSE(platform::window::test::IsActive());
    EXPECT_EQ(result.completions, 0U);
    EXPECT_EQ(result.failures, 1U);
    EXPECT_EQ(result.failure, "application closed before script completion");
  }

  TEST_F(
    TestInputScriptTests,
    CleanupReleasesModifierInTheWindowThatReceivedItsPress
  )
  {
    const auto main = CreateDummyWindow();
    const auto other = CreateDummyWindow("Other input fixture");
    ASSERT_NE(main, nullptr) << SDL_GetError();
    ASSERT_NE(other, nullptr) << SDL_GetError();
    ASSERT_TRUE(StartFixture("move main 10 20\nhold shift\nmove Other 31 41\nwaitlog missing\n"));
    platform::window::test::Tick();
    ASSERT_TRUE(platform::window::test::IsActive());
    EXPECT_FALSE(platform::window::test::IsModifierHeld(0x10));
    platform::window::test::Tick();
    ASSERT_EQ(SDL_GetKeyboardFocus(), other.get());
    ExpireWait();

    EXPECT_EQ(result.failures, 1U);
    std::array<SDL_Event, 3> edges{};
    ASSERT_EQ(SDL_PeepEvents(edges.data(), 3, SDL_GETEVENT, SDL_EVENT_KEY_DOWN, SDL_EVENT_KEY_UP), 2);
    EXPECT_EQ(edges[0].type, SDL_EVENT_KEY_DOWN);
    EXPECT_EQ(edges[1].type, SDL_EVENT_KEY_UP);
    EXPECT_EQ(edges[0].key.windowID, SDL_GetWindowID(main.get()));
    EXPECT_EQ(edges[1].key.windowID, SDL_GetWindowID(main.get()));
  }

  TEST_F(
    TestInputScriptTests,
    EachRefusedPressUnwindsOnlyTheAcceptedPrefix
  )
  {
    const auto window = CreateDummyWindow();
    ASSERT_NE(window, nullptr);
    constexpr std::array order{SDLK_LCTRL, SDLK_LSHIFT, SDLK_LALT, SDLK_A};
    const auto firstRejection =
      std::format("first rejection at step 1, event 0x{:X}", static_cast<unsigned>(SDL_EVENT_KEY_DOWN));
    for (unsigned refuse = 1; refuse <= order.size(); ++refuse) {
      SCOPED_TRACE(refuse);
      struct PressFilter
      {
        unsigned refuse;
        unsigned attempts;
      } filter{refuse, 0};
      SDL_SetEventFilter([](void* data, SDL_Event* event) {
        auto& state = *static_cast<PressFilter*>(data);
        return event->type != SDL_EVENT_KEY_DOWN || ++state.attempts != state.refuse;
      }, &filter);
      result = {};
      ASSERT_TRUE(StartFixture("key A ctrl shift alt\nlog unexpected progress\n"));
      platform::window::test::Tick();
      SDL_SetEventFilter(nullptr, nullptr);
      EXPECT_EQ(filter.attempts, refuse);
      EXPECT_EQ(result.failures, 1U);
      EXPECT_EQ(result.completions, 0U);
      EXPECT_TRUE(result.failure.ends_with(firstRejection));
      EXPECT_FALSE(result.ranLaterStep);
      std::array<SDL_Event, 8> events{};
      const int count = SDL_PeepEvents(events.data(), 8, SDL_GETEVENT, SDL_EVENT_KEY_DOWN, SDL_EVENT_KEY_UP);
      const unsigned accepted = refuse - 1;
      ASSERT_EQ(count, static_cast<int>(2 * accepted));
      for (unsigned i = 0; i < accepted; ++i) {
        EXPECT_EQ(events[i].type, SDL_EVENT_KEY_DOWN);
        EXPECT_EQ(events[i].key.key, order[i]);
        EXPECT_EQ(events[2 * accepted - i - 1].type, SDL_EVENT_KEY_UP);
        EXPECT_EQ(events[2 * accepted - i - 1].key.key, order[i]);
      }
    }
  }

  TEST_F(
    TestInputScriptTests,
    TransientReleaseRefusalFailsButLeavesEachAcceptedPressBalanced
  )
  {
    const auto window = CreateDummyWindow();
    ASSERT_NE(window, nullptr);
    for (unsigned refuse = 1; refuse <= 4; ++refuse) {
      SCOPED_TRACE(refuse);
      struct ReleaseFilter
      {
        unsigned refuse;
        unsigned attempts;
      } filter{refuse, 0};
      SDL_SetEventFilter([](void* data, SDL_Event* event) {
        auto& state = *static_cast<ReleaseFilter*>(data);
        return event->type != SDL_EVENT_KEY_UP || ++state.attempts != state.refuse;
      }, &filter);
      result = {};
      ASSERT_TRUE(StartFixture("key A ctrl shift alt\nlog unexpected progress\n"));
      platform::window::test::Tick();
      SDL_SetEventFilter(nullptr, nullptr);
      EXPECT_EQ(filter.attempts, 5U);
      EXPECT_EQ(result.failures, 1U);
      EXPECT_EQ(result.completions, 0U);
      EXPECT_FALSE(result.ranLaterStep);
      std::array<SDL_Event, 9> events{};
      ASSERT_EQ(SDL_PeepEvents(events.data(), 9, SDL_GETEVENT, SDL_EVENT_KEY_DOWN, SDL_EVENT_KEY_UP), 8);
      for (unsigned i = 0; i < 4; ++i) {
        EXPECT_EQ(events[i].type, SDL_EVENT_KEY_DOWN);
        EXPECT_EQ(events[7 - i].type, SDL_EVENT_KEY_UP);
        EXPECT_EQ(events[i].key.key, events[7 - i].key.key);
        EXPECT_EQ(events[7 - i].key.windowID, SDL_GetWindowID(window.get()));
      }
    }
  }

  TEST_F(
    TestInputScriptTests,
    RefusedHoldDoesNotAcquireTheNextModifierOrSendAnOrphanRelease
  )
  {
    const auto window = CreateDummyWindow();
    ASSERT_NE(window, nullptr);
    SDL_SetEventFilter([](void*, SDL_Event* event) {
      return event->type != SDL_EVENT_KEY_DOWN || event->key.key != SDLK_LSHIFT;
    }, nullptr);
    ASSERT_TRUE(StartFixture("hold alt shift ctrl\nlog unexpected progress\n"));
    platform::window::test::Tick();
    SDL_SetEventFilter(nullptr, nullptr);
    EXPECT_FALSE(result.ranLaterStep);
    EXPECT_EQ(result.failures, 1U);
    EXPECT_EQ(SDL_GetModState(), SDL_KMOD_NONE);
    std::array<SDL_Event, 6> edges{};
    ASSERT_EQ(SDL_PeepEvents(edges.data(), 6, SDL_GETEVENT, SDL_EVENT_KEY_DOWN, SDL_EVENT_KEY_UP), 2);
    EXPECT_EQ(edges[0].key.key, SDLK_LALT);
    EXPECT_EQ(edges[0].type, SDL_EVENT_KEY_DOWN);
    EXPECT_EQ(edges[1].key.key, SDLK_LALT);
    EXPECT_EQ(edges[1].type, SDL_EVENT_KEY_UP);
  }

  TEST_F(
    TestInputScriptTests,
    AChordBorrowsHeldKeysAndReleasesOnlyItsOwn
  )
  {
    const auto window = CreateDummyWindow();
    ASSERT_NE(window, nullptr);
    ASSERT_EQ(SDL_GetKeyboardFocus(), window.get());
    SDL_SetModState(SDL_KMOD_CAPS);
    ASSERT_TRUE(SDL_SendKeyboardKey(0, kDummyKeyboardId, 0, SDL_SCANCODE_LSHIFT, true));
    ASSERT_TRUE(SDL_GetKeyboardState(nullptr)[SDL_SCANCODE_LSHIFT]);
    SDL_FlushEvent(SDL_EVENT_KEY_DOWN);

    ASSERT_TRUE(StartFixture("hold alt shift\nhold ctrl\nkey A shift ctrl\nwait 0\nrelease\n"));
    platform::window::test::Tick();
    EXPECT_EQ(SDL_GetModState(), SDL_KMOD_LSHIFT | SDL_KMOD_CAPS | SDL_KMOD_LALT | SDL_KMOD_LCTRL);
    EXPECT_TRUE(platform::window::test::IsModifierHeld(VK_RSHIFT));
    EXPECT_TRUE(platform::window::test::IsModifierHeld(VK_RCONTROL));
    EXPECT_TRUE(platform::window::test::IsModifierHeld(VK_RMENU));
    platform::window::test::Tick();
    EXPECT_EQ(SDL_GetModState(), SDL_KMOD_LSHIFT | SDL_KMOD_CAPS);
    EXPECT_TRUE(SDL_GetKeyboardState(nullptr)[SDL_SCANCODE_LSHIFT]);
    EXPECT_FALSE(platform::window::test::IsModifierHeld(VK_RSHIFT));
    EXPECT_FALSE(platform::window::test::IsModifierHeld(VK_RCONTROL));
    EXPECT_FALSE(platform::window::test::IsModifierHeld(VK_RMENU));
    EXPECT_TRUE(platform::window::test::IsActive());
    EXPECT_EQ(result.completions, 0U);
    platform::window::test::Tick();
    EXPECT_FALSE(platform::window::test::IsActive());
    EXPECT_EQ(result.completions, 1U);
    std::array<SDL_Event, 12> events{};
    ASSERT_EQ(SDL_PeepEvents(events.data(), 12, SDL_GETEVENT, SDL_EVENT_KEY_DOWN, SDL_EVENT_KEY_UP), 6);
    constexpr std::array expected{SDLK_LALT, SDLK_LCTRL, SDLK_A, SDLK_A, SDLK_LCTRL, SDLK_LALT};
    for (std::size_t i = 0; i < expected.size(); ++i) {
      EXPECT_EQ(events[i].key.key, expected[i]);
      EXPECT_EQ(events[i].type, i < 3 ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP);
      EXPECT_NE(events[i].key.mod & SDL_KMOD_LSHIFT, 0);
    }
    EXPECT_NE(events[2].key.mod & SDL_KMOD_LCTRL, 0);
    EXPECT_TRUE(SDL_SendKeyboardKey(0, kDummyKeyboardId, 0, SDL_SCANCODE_LSHIFT, false));
  }

  TEST_F(
    TestInputScriptTests,
    AQueuedTextBelongsToItsWindowAcrossASecondRun
  )
  {
    const auto window = CreateDummyWindow();
    ASSERT_NE(window, nullptr);
    ASSERT_TRUE(StartFixture("text @main first value\n"));
    platform::window::test::Tick();
    EXPECT_TRUE(platform::window::test::IsActive());
    EXPECT_EQ(result.completions, 0U);
    platform::window::test::Tick();
    EXPECT_EQ(result.completions, 1U);
    ASSERT_TRUE(StartFixture("text @main second\n"));
    platform::window::test::Tick();
    EXPECT_TRUE(platform::window::test::IsActive());
    EXPECT_EQ(result.completions, 1U);
    platform::window::test::Tick();
    EXPECT_EQ(result.completions, 2U);
    std::array<SDL_Event, 2> events{};
    ASSERT_EQ(SDL_PeepEvents(events.data(), 2, SDL_GETEVENT, SDL_EVENT_TEXT_INPUT, SDL_EVENT_TEXT_INPUT), 2);
    EXPECT_STREQ(events[0].text.text, "first value");
    EXPECT_STREQ(events[1].text.text, "second");
    EXPECT_EQ(events[0].text.windowID, SDL_GetWindowID(window.get()));
  }

  TEST_F(
    TestInputScriptTests,
    VirtualKeysAreDecimalUnlessExplicitlyHexadecimal
  )
  {
    const auto window = CreateDummyWindow();
    ASSERT_NE(window, nullptr);
    ASSERT_TRUE(StartFixture("key 065\nkey 0x41\nkey A\nkey 65\n"));
    platform::window::test::Tick();
    EXPECT_TRUE(platform::window::test::IsActive());
    EXPECT_EQ(result.completions, 0U);
    platform::window::test::Tick();
    EXPECT_FALSE(platform::window::test::IsActive());
    EXPECT_EQ(result.failures, 0U);
    EXPECT_EQ(result.completions, 1U);
    std::array<SDL_Event, 9> events{};
    ASSERT_EQ(SDL_PeepEvents(events.data(), 9, SDL_GETEVENT, SDL_EVENT_KEY_DOWN, SDL_EVENT_KEY_UP), 8);
    for (unsigned i = 0; i < 8; ++i) {
      EXPECT_EQ(events[i].key.key, SDLK_A);
      EXPECT_EQ(events[i].type, i % 2 == 0 ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP);
    }
  }

  TEST_F(
    TestInputScriptTests,
    VirtualKeyScriptPreservesKeycodesAndScancodes
  )
  {
    const auto window = CreateDummyWindow();
    ASSERT_NE(window, nullptr);
    const SDL_WindowID windowId = SDL_GetWindowID(window.get());
    ASSERT_TRUE(StartFixture("key A\nkey 0x74\nkey 0x27\nkey 0x0d\nkey V\n"));
    platform::window::test::Tick();
    EXPECT_TRUE(platform::window::test::IsActive());
    EXPECT_EQ(result.completions, 0U);
    platform::window::test::Tick();
    EXPECT_FALSE(platform::window::test::IsActive());
    ASSERT_EQ(result.failures, 0U) << result.failure;
    ASSERT_EQ(result.completions, 1U);

    constexpr std::array keys{
      std::pair{SDLK_A, SDL_SCANCODE_A},
      std::pair{SDLK_F5, SDL_SCANCODE_F5},
      std::pair{SDLK_RIGHT, SDL_SCANCODE_RIGHT},
      std::pair{SDLK_RETURN, SDL_SCANCODE_RETURN},
      std::pair{SDLK_V, SDL_SCANCODE_V},
    };
    constexpr std::size_t edgeCount = 2 * keys.size();
    std::array<SDL_Event, edgeCount + 1> events{};
    ASSERT_EQ(
      SDL_PeepEvents(
        events.data(), static_cast<int>(events.size()), SDL_GETEVENT, SDL_EVENT_KEY_DOWN, SDL_EVENT_KEY_UP
      ),
      static_cast<int>(edgeCount)
    );
    for (std::size_t index = 0; index < edgeCount; ++index) {
      SCOPED_TRACE(index);
      const auto& [keycode, scancode] = keys[index / 2];
      const bool down = index % 2 == 0;
      const auto& edge = events[index].key;
      EXPECT_EQ(edge.type, down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP);
      EXPECT_EQ(edge.windowID, windowId);
      EXPECT_EQ(edge.key, keycode);
      EXPECT_EQ(edge.scancode, scancode);
      EXPECT_EQ(edge.down, down);
      EXPECT_FALSE(edge.repeat);
    }
  }

  TEST_F(
    TestInputScriptTests,
    ARefusedHardwareReleaseChangesOnlyItsOwnModifier
  )
  {
    const auto window = CreateDummyWindow();
    ASSERT_NE(window, nullptr);
    SDL_AddKeyboard(kDummyKeyboardId, "script test keyboard");
    ASSERT_STREQ(SDL_GetKeyboardNameForID(kDummyKeyboardId), "script test keyboard");
    ASSERT_TRUE(SDL_SendKeyboardKey(0, kDummyKeyboardId, 0, SDL_SCANCODE_RSHIFT, true));
    ASSERT_TRUE(SDL_GetKeyboardState(nullptr)[SDL_SCANCODE_RSHIFT]);
    ASSERT_TRUE(StartFixture("hold ctrl\nwait 0\nrelease\n"));
    platform::window::test::Tick();
    EXPECT_EQ(SDL_GetModState() & (SDL_KMOD_CTRL | SDL_KMOD_SHIFT), SDL_KMOD_LCTRL | SDL_KMOD_RSHIFT);
    SDL_SetEventFilter([](void*, SDL_Event* event) {
      return event->type != SDL_EVENT_KEY_UP || event->key.which != kDummyKeyboardId;
    }, nullptr);
    EXPECT_FALSE(SDL_SendKeyboardKey(0, kDummyKeyboardId, 0, SDL_SCANCODE_RSHIFT, false));
    SDL_SetEventFilter(nullptr, nullptr);
    EXPECT_FALSE(SDL_HasEvent(SDL_EVENT_KEY_UP));
    EXPECT_FALSE(SDL_GetKeyboardState(nullptr)[SDL_SCANCODE_RSHIFT]);
    EXPECT_EQ(SDL_GetModState() & (SDL_KMOD_CTRL | SDL_KMOD_SHIFT), SDL_KMOD_LCTRL);
    platform::window::test::Tick();
    EXPECT_EQ(SDL_GetModState() & (SDL_KMOD_CTRL | SDL_KMOD_SHIFT), 0U);
    SDL_Event ups[2]{};
    ASSERT_EQ(SDL_PeepEvents(ups, 2, SDL_GETEVENT, SDL_EVENT_KEY_UP, SDL_EVENT_KEY_UP), 1);
    EXPECT_EQ(ups[0].key.scancode, SDL_SCANCODE_LCTRL);
    EXPECT_EQ(ups[0].key.which, 0U);
    EXPECT_TRUE(platform::window::test::IsActive());
    EXPECT_EQ(result.completions, 0U);
    platform::window::test::Tick();
    EXPECT_FALSE(platform::window::test::IsActive());
    EXPECT_EQ(result.failures, 0U);
    EXPECT_EQ(result.completions, 1U);
    SDL_RemoveKeyboard(kDummyKeyboardId);
  }

  TEST_F(
    TestInputScriptTests,
    ModifierSubmissionsDispatchBeforeCommandsEvenInAPausedPump
  )
  {
    const auto window = CreateDummyWindow();
    ASSERT_NE(window, nullptr);
    for (const bool release : {false, true}) {
      SCOPED_TRACE(release);
      result = {};
      const char* const steps =
        release ? "hold shift\nwait 0\nrelease\ncon released\n" : "con pump\nhold shift\ncon held\n";
      ASSERT_TRUE(StartFixture(steps, [](const char* command) {
        if (std::string_view{command} == "pump") {
          platform::window::test::TickWhilePaused();
          return true;
        }
        ++result.resumeCommands;
        const bool held = std::string_view{command} == "held";
        EXPECT_EQ(platform::window::test::IsModifierHeld(VK_SHIFT), held);
        EXPECT_EQ((SDL_GetModState() & SDL_KMOD_SHIFT) != 0, held);
        return true;
      }));
      platform::window::test::Tick();
      if (release) {
        ASSERT_TRUE(SDL_HasEvent(SDL_EVENT_KEY_DOWN));
        SDL_FlushEvent(SDL_EVENT_KEY_DOWN);
        platform::window::test::Tick();
      }
      EXPECT_EQ(result.resumeCommands, 0U);
      EXPECT_TRUE(SDL_HasEvent(release ? SDL_EVENT_KEY_UP : SDL_EVENT_KEY_DOWN));
      SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
      platform::window::test::Tick();
      EXPECT_EQ(result.resumeCommands, 1U);
      EXPECT_EQ(result.completions, 1U);
      EXPECT_EQ(result.failures, 0U);
      SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
    }
  }

  TEST_F(
    TestInputScriptTests,
    BorrowingAHeldModifierDoesNotInsertADispatch
  )
  {
    const auto window = CreateDummyWindow();
    ASSERT_NE(window, nullptr);
    SDL_SetModState(SDL_KMOD_LSHIFT);
    ASSERT_TRUE(StartFixture("hold shift\ncon probe\n", [](const char*) {
      ++result.resumeCommands;
      EXPECT_TRUE(platform::window::test::IsModifierHeld(VK_SHIFT));
      return true;
    }));
    platform::window::test::Tick();
    EXPECT_EQ(result.resumeCommands, 1U);
    EXPECT_EQ(result.completions, 1U);
    EXPECT_FALSE(SDL_HasEvents(SDL_EVENT_KEY_DOWN, SDL_EVENT_KEY_UP));
    SDL_SetModState(SDL_KMOD_NONE);
  }

  TEST_F(
    TestInputScriptTests,
    RefusedReleaseWithdrawsOnlyTheIssuedPressBetweenTwoIdenticalCopies
  )
  {
    const auto window = CreateDummyWindow();
    ASSERT_NE(window, nullptr);
    for (const bool key : {true, false}) {
      SCOPED_TRACE(key);
      SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
      result = {};
      struct Probe
      {
        SDL_Event down{};
        bool copied = false;
      } probe;
      SDL_SetEventFilter([](void* context, SDL_Event* event) {
        auto& seen = *static_cast<Probe*>(context);
        if (event->type == SDL_EVENT_KEY_DOWN || event->type == SDL_EVENT_MOUSE_BUTTON_DOWN) {
          seen.down = *event;
          SDL_Event before[]{*event, {}};
          before[1].type = SDL_EVENT_USER;
          before[1].user.code = 71;
          EXPECT_EQ(SDL_PeepEvents(before, 2, SDL_ADDEVENT, 0, 0), 2);
        }
        if (event->type == SDL_EVENT_MOUSE_BUTTON_UP || event->type == SDL_EVENT_KEY_UP) {
          if (!seen.copied) {
            seen.copied = true;
            SDL_Event after[]{{}, seen.down};
            after[0].type = SDL_EVENT_USER;
            after[0].user.code = 72;
            EXPECT_EQ(SDL_PeepEvents(after, 2, SDL_ADDEVENT, 0, 0), 2);
          }
          return false;
        }
        return true;
      }, &probe);
      ASSERT_TRUE(StartFixture(key ? "key A\n" : "click main 5 6\n"));
      platform::window::test::Tick();
      SDL_SetEventFilter(nullptr, nullptr);
      ASSERT_TRUE(probe.copied);
      EXPECT_EQ(result.failures, 1U);
      SDL_Event all[16]{};
      const auto count = SDL_PeepEvents(all, 16, SDL_GETEVENT, SDL_EVENT_FIRST, SDL_EVENT_LAST);
      ASSERT_GE(count, 4);
      const auto type = key ? SDL_EVENT_KEY_DOWN : SDL_EVENT_MOUSE_BUTTON_DOWN;
      EXPECT_EQ(all[count - 4].type, type);
      ASSERT_EQ(all[count - 3].type, SDL_EVENT_USER);
      EXPECT_EQ(all[count - 3].user.code, 71);
      ASSERT_EQ(all[count - 2].type, SDL_EVENT_USER);
      EXPECT_EQ(all[count - 2].user.code, 72);
      EXPECT_EQ(all[count - 1].type, type);
    }
  }

  TEST_F(
    TestInputScriptTests,
    ASecondHoldCannotMaskAnUndispatchedRelease
  )
  {
    const auto window = CreateDummyWindow();
    ASSERT_NE(window, nullptr);
    ASSERT_TRUE(StartFixture("hold shift\nwait 0\nrelease\nhold shift\nwait 0\nrelease\n"));
    for (const bool down : {true, false, true, false}) {
      platform::window::test::Tick();
      SDL_Event events[2]{};
      ASSERT_EQ(SDL_PeepEvents(events, 2, SDL_GETEVENT, SDL_EVENT_KEY_DOWN, SDL_EVENT_KEY_UP), 1);
      EXPECT_EQ(events[0].type, down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP);
      EXPECT_EQ(events[0].key.scancode, SDL_SCANCODE_LSHIFT);
      EXPECT_EQ(platform::window::test::IsModifierHeld(VK_SHIFT), down);
      EXPECT_EQ((SDL_GetModState() & SDL_KMOD_SHIFT) != 0, down);
    }
    EXPECT_TRUE(platform::window::test::IsActive());
    EXPECT_EQ(result.completions, 0U);
    platform::window::test::Tick();
    EXPECT_EQ(result.completions, 1U);
    EXPECT_EQ(result.failures, 0U);
  }
} // namespace scripted_input
