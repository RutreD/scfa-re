// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "ScriptFixture.h"

#include <array>
#include <span>
#include <string_view>
#include <thread>

extern "C" void
SDL_SendMouseMotion(Uint64 timestamp, SDL_Window* window, SDL_MouseID mouseID, bool relative, float x, float y);
extern "C" void SDL_SetMouseFocus(SDL_Window* window);
extern "C" void SDL_SendMouseButtonClicks(
  Uint64 timestamp,
  SDL_Window* window,
  SDL_MouseID mouseID,
  Uint8 button,
  bool down,
  int clicks
);

namespace scripted_input
{
  void FinishPointerDispatch()
  {
    EXPECT_TRUE(platform::window::test::IsActive()) << result.failure;
    EXPECT_EQ(result.completions, 0U);
    platform::window::test::Tick();
    EXPECT_FALSE(platform::window::test::IsActive());
  }

  bool SDLCALL RejectMouseRelease(
    void*,
    SDL_Event* const event
  )
  {
    return event->type != SDL_EVENT_MOUSE_BUTTON_UP;
  }

  bool SDLCALL RejectFirstMouseRelease(
    void* data,
    SDL_Event* event
  )
  {
    return event->type != SDL_EVENT_MOUSE_BUTTON_UP || ++*static_cast<unsigned*>(data) != 1;
  }

  bool SDLCALL RejectMousePress(
    void*,
    SDL_Event* event
  )
  {
    return event->type != SDL_EVENT_MOUSE_BUTTON_DOWN;
  }

  TEST_F(
    TestInputScriptTests,
    RejectedFinalMouseReleaseFailsWithDeviceStateAlreadyCleared
  )
  {
    const auto window = CreateDummyWindow();
    ASSERT_NE(window, nullptr) << SDL_GetError();
    unsigned releaseAttempts = 0;
    SDL_SetEventFilter(RejectFirstMouseRelease, &releaseAttempts);
    ASSERT_TRUE(StartFixture("click main 10 20\nlog unexpected progress\n"));
    platform::window::test::Tick();
    SDL_SetEventFilter(nullptr, nullptr);

    EXPECT_EQ(result.failures, 1U);
    EXPECT_EQ(result.completions, 0U);
    EXPECT_TRUE(result.rejectedMouseRelease);
    EXPECT_FALSE(result.ranLaterStep);
    EXPECT_EQ(SDL_GetMouseState(nullptr, nullptr) & SDL_BUTTON_LMASK, 0U);
    EXPECT_EQ(releaseAttempts, 2U);
    std::array<SDL_Event, 3> edges{};
    ASSERT_EQ(SDL_PeepEvents(edges.data(), 3, SDL_GETEVENT, SDL_EVENT_MOUSE_BUTTON_DOWN, SDL_EVENT_MOUSE_BUTTON_UP), 2);
    EXPECT_EQ(edges[0].type, SDL_EVENT_MOUSE_BUTTON_DOWN);
    EXPECT_EQ(edges[1].type, SDL_EVENT_MOUSE_BUTTON_UP);
    EXPECT_EQ(edges[1].button.windowID, SDL_GetWindowID(window.get()));
  }

  TEST_F(
    TestInputScriptTests,
    RejectedAutomaticMouseReleaseFailsEvenWhenRetryQueuesTheRelease
  )
  {
    const auto window = CreateDummyWindow();
    ASSERT_NE(window, nullptr);
    ASSERT_TRUE(StartFixture("down main 10 20 left\n"));
    unsigned releaseAttempts = 0;
    SDL_SetEventFilter(RejectFirstMouseRelease, &releaseAttempts);
    platform::window::test::Tick();
    EXPECT_EQ(releaseAttempts, 0U);
    EXPECT_TRUE(platform::window::test::IsActive());
    platform::window::test::Tick();
    SDL_SetEventFilter(nullptr, nullptr);

    EXPECT_EQ(result.failure, "SDL did not queue a mouse cleanup release");
    EXPECT_EQ(result.failures, 1U);
    EXPECT_EQ(result.completions, 0U);
    EXPECT_EQ(SDL_GetMouseState(nullptr, nullptr) & SDL_BUTTON_LMASK, 0U);
    EXPECT_EQ(releaseAttempts, 2U);
    std::array<SDL_Event, 3> edges{};
    ASSERT_EQ(SDL_PeepEvents(edges.data(), 3, SDL_GETEVENT, SDL_EVENT_MOUSE_BUTTON_DOWN, SDL_EVENT_MOUSE_BUTTON_UP), 2);
    EXPECT_EQ(edges[0].type, SDL_EVENT_MOUSE_BUTTON_DOWN);
    EXPECT_EQ(edges[1].type, SDL_EVENT_MOUSE_BUTTON_UP);
    EXPECT_EQ(edges[1].button.windowID, SDL_GetWindowID(window.get()));
    EXPECT_EQ(edges[1].button.button, SDL_BUTTON_LEFT);
    EXPECT_EQ(edges[1].button.x, 10.0f);
    EXPECT_EQ(edges[1].button.y, 20.0f);
  }

  /**
   * SDL retargets a release from a device that no longer holds the button to another source
   * holding it, so neither the rejected explicit release nor cleanup may consume a second
   * device's held LEFT while reporting the script release as failed.
   */
  TEST_F(
    TestInputScriptTests,
    RejectedScriptReleaseLeavesSecondDeviceLeftButtonHeld
  )
  {
    const auto window = CreateDummyWindow();
    ASSERT_NE(window, nullptr) << SDL_GetError();
    ASSERT_TRUE(StartFixture("down main 10 20 left\nup main 10 20 left\nlog unexpected progress\n"));
    platform::window::test::Tick();
    ASSERT_TRUE(platform::window::test::IsActive());
    ASSERT_NE(SDL_GetMouseState(nullptr, nullptr) & SDL_BUTTON_LMASK, 0U);

    constexpr SDL_MouseID secondDevice = 1; // SDL's default hardware source.
    SDL_Event scripted{};
    ASSERT_EQ(SDL_PeepEvents(&scripted, 1, SDL_GETEVENT, SDL_EVENT_MOUSE_BUTTON_DOWN, SDL_EVENT_MOUSE_BUTTON_DOWN), 1);
    SDL_SendMouseButtonClicks(0, nullptr, secondDevice, SDL_BUTTON_LEFT, true, 1);
    SDL_SetEventFilter(RejectMouseRelease, nullptr);
    platform::window::test::Tick();
    SDL_SetEventFilter(nullptr, nullptr);

    EXPECT_FALSE(platform::window::test::IsActive());
    EXPECT_EQ(result.failure, "SDL did not queue the mouse release");
    EXPECT_EQ(result.failures, 1U);
    EXPECT_EQ(result.completions, 0U);
    EXPECT_TRUE(result.rejectedMouseRelease);
    EXPECT_TRUE(result.missingMouseCleanup);
    EXPECT_FALSE(result.ranLaterStep);
    EXPECT_FALSE(SDL_HasEvent(SDL_EVENT_MOUSE_BUTTON_UP));
    std::array<SDL_Event, 2> presses{};
    EXPECT_EQ(
      SDL_PeepEvents(presses.data(), 2, SDL_PEEKEVENT, SDL_EVENT_MOUSE_BUTTON_DOWN, SDL_EVENT_MOUSE_BUTTON_DOWN), 1
    );
    EXPECT_NE(SDL_GetMouseState(nullptr, nullptr) & SDL_BUTTON_LMASK, 0U);

    SDL_FlushEvents(SDL_EVENT_MOUSE_BUTTON_DOWN, SDL_EVENT_MOUSE_BUTTON_UP);
    SDL_SendMouseButtonClicks(0, nullptr, secondDevice, SDL_BUTTON_LEFT, false, 1);
    EXPECT_EQ(SDL_GetMouseState(nullptr, nullptr) & SDL_BUTTON_LMASK, 0U);
    ASSERT_TRUE(SDL_HasEvent(SDL_EVENT_MOUSE_BUTTON_UP));
    SDL_Event release{};
    ASSERT_EQ(SDL_PeepEvents(&release, 1, SDL_GETEVENT, SDL_EVENT_MOUSE_BUTTON_UP, SDL_EVENT_MOUSE_BUTTON_UP), 1);
    EXPECT_EQ(release.button.button, SDL_BUTTON_LEFT);
    EXPECT_FALSE(release.button.down);
  }

  TEST_F(
    TestInputScriptTests,
    RetiredPressNeverReleasesTheNextMouseOrCertifiesTheGesture
  )
  {
    const auto owner = CreateDummyWindow();
    ASSERT_NE(owner, nullptr) << SDL_GetError();
    enum class End
    {
      Explicit,
      Implicit,
      Stop
    };
    constexpr const char* names[]{"left", "middle", "right"};
    for (const auto button : {SDL_BUTTON_LEFT, SDL_BUTTON_MIDDLE, SDL_BUTTON_RIGHT}) {
      const auto mask = SDL_BUTTON_MASK(button);
      for (const auto end : {End::Explicit, End::Implicit, End::Stop}) {
        for (const bool other : {false, true}) {
          SCOPED_TRACE(button);
          SCOPED_TRACE(static_cast<int>(end));
          SCOPED_TRACE(other);
          result = {};
          const auto target = std::string{" main 10 20 "} + names[button - SDL_BUTTON_LEFT] + "\n";
          auto input = "down" + target;
          if (end == End::Explicit) {
            input += "up" + target + "log unexpected progress\n";
          } else if (end == End::Stop) {
            input += "wait 0\nlog unexpected progress\n";
          }
          ASSERT_TRUE(StartFixture(input.c_str()));
          platform::window::test::Tick();
          ASSERT_TRUE(platform::window::test::IsActive());
          ASSERT_NE(SDL_GetMouseState(nullptr, nullptr) & mask, 0U);
          SDL_Event press{};
          ASSERT_EQ(
            SDL_PeepEvents(&press, 1, SDL_GETEVENT, SDL_EVENT_MOUSE_BUTTON_DOWN, SDL_EVENT_MOUSE_BUTTON_DOWN), 1
          );
          ASSERT_EQ(press.button.button, button);

          // A global release can end a different source's hold in SDL. Absolute events all carry ID zero.
          SDL_SendMouseButtonClicks(0, nullptr, 0, button, false, 1);
          ASSERT_EQ(SDL_GetMouseState(nullptr, nullptr) & mask, 0U);
          constexpr SDL_MouseID second = 1;
          if (other) {
            SDL_SendMouseButtonClicks(0, nullptr, second, button, true, 1);
            ASSERT_NE(SDL_GetMouseState(nullptr, nullptr) & mask, 0U);
          }
          if (end == End::Stop) {
            platform::window::test::Stop();
          } else {
            platform::window::test::Tick();
            if (platform::window::test::IsActive()) {
              platform::window::test::Tick();
            }
          }
          EXPECT_FALSE(platform::window::test::IsActive());
          EXPECT_EQ(result.failures, 1U);
          EXPECT_EQ(result.completions, 0U);
          EXPECT_FALSE(result.ranLaterStep);
          EXPECT_EQ(SDL_GetMouseState(nullptr, nullptr) & mask, other ? mask : 0U);

          std::array<SDL_Event, 3> edges{};
          EXPECT_EQ(
            SDL_PeepEvents(edges.data(), 3, SDL_GETEVENT, SDL_EVENT_MOUSE_BUTTON_DOWN, SDL_EVENT_MOUSE_BUTTON_UP),
            other ? 2 : 1
          );
          EXPECT_EQ(edges[0].type, SDL_EVENT_MOUSE_BUTTON_UP);
          EXPECT_EQ(edges[0].button.button, button);
          if (other) {
            EXPECT_EQ(edges[1].type, SDL_EVENT_MOUSE_BUTTON_DOWN);
            EXPECT_EQ(edges[1].button.button, button);
            SDL_SendMouseButtonClicks(0, nullptr, second, button, false, 1);
            EXPECT_EQ(SDL_GetMouseState(nullptr, nullptr) & mask, 0U);
            EXPECT_TRUE(SDL_HasEvent(SDL_EVENT_MOUSE_BUTTON_UP));
            SDL_FlushEvent(SDL_EVENT_MOUSE_BUTTON_UP);
          }
        }
      }
    }
  }

  TEST_F(
    TestInputScriptTests,
    RejectedMousePressDoesNotLeakARelease
  )
  {
    const auto window = CreateDummyWindow();
    ASSERT_NE(window, nullptr) << SDL_GetError();
    SDL_SetEventFilter(RejectMousePress, nullptr);
    ASSERT_TRUE(StartFixture("click main 10 20\n"));
    platform::window::test::Tick();
    EXPECT_TRUE(result.rejectedMousePress);
    EXPECT_EQ(result.failures, 1U);
    EXPECT_EQ(result.completions, 0U);
    EXPECT_EQ(SDL_GetMouseState(nullptr, nullptr) & SDL_BUTTON_LMASK, 0U);
    EXPECT_FALSE(SDL_HasEvents(SDL_EVENT_MOUSE_BUTTON_DOWN, SDL_EVENT_MOUSE_BUTTON_UP));
  }

  TEST_F(
    TestInputScriptTests,
    FailedWaitReleasesTheScriptButtonInItsWindow
  )
  {
    const auto window = CreateDummyWindow();
    ASSERT_NE(window, nullptr) << SDL_GetError();
    ASSERT_TRUE(StartFixture("down main 10 20 left\nwaitlog missing\nup main 10 20 left\n"));
    platform::window::test::Tick();
    ASSERT_TRUE(platform::window::test::IsActive());
    EXPECT_NE(SDL_GetMouseState(nullptr, nullptr) & SDL_BUTTON_LMASK, 0U);
    ExpireWait();

    EXPECT_FALSE(platform::window::test::IsActive());
    EXPECT_EQ(result.failures, 1U);
    EXPECT_EQ(result.completions, 0U);
    EXPECT_EQ(SDL_GetMouseState(nullptr, nullptr) & SDL_BUTTON_LMASK, 0U);
    std::array<SDL_Event, 3> edges{};
    ASSERT_EQ(SDL_PeepEvents(edges.data(), 3, SDL_GETEVENT, SDL_EVENT_MOUSE_BUTTON_DOWN, SDL_EVENT_MOUSE_BUTTON_UP), 2);
    EXPECT_EQ(edges[0].type, SDL_EVENT_MOUSE_BUTTON_DOWN);
    EXPECT_EQ(edges[1].type, SDL_EVENT_MOUSE_BUTTON_UP);
    EXPECT_EQ(edges[1].button.windowID, SDL_GetWindowID(window.get()));
  }

  TEST_F(
    TestInputScriptTests,
    CleanupUsesPressOwnerAndCoordinatesWithoutChangingPointerFocus
  )
  {
    const auto main = CreateDummyWindow();
    const auto other = CreateDummyWindow("Other input fixture");
    ASSERT_NE(main, nullptr) << SDL_GetError();
    ASSERT_NE(other, nullptr) << SDL_GetError();
    ASSERT_TRUE(StartFixture("down main 10 20 left\nmove Other 31 41\nwaitlog missing\n"));
    platform::window::test::Tick();
    ASSERT_TRUE(platform::window::test::IsActive());
    EXPECT_EQ(SDL_GetMouseFocus(), main.get());
    platform::window::test::Tick();
    ASSERT_TRUE(platform::window::test::IsActive());
    SDL_FlushEvents(SDL_EVENT_WINDOW_MOUSE_ENTER, SDL_EVENT_WINDOW_MOUSE_LEAVE);
    const auto* const focus = SDL_GetMouseFocus();
    ASSERT_EQ(focus, other.get());
    SDL_Event unrelated{};
    unrelated.type = SDL_EVENT_MOUSE_BUTTON_UP;
    unrelated.button.windowID = SDL_GetWindowID(other.get());
    unrelated.button.button = SDL_BUTTON_RIGHT;
    unrelated.button.x = 31.0f;
    unrelated.button.y = 41.0f;
    ASSERT_EQ(SDL_PeepEvents(&unrelated, 1, SDL_ADDEVENT, 0, 0), 1);
    ExpireWait();

    EXPECT_EQ(result.failures, 1U);
    EXPECT_EQ(result.completions, 0U);
    EXPECT_EQ(SDL_GetMouseFocus(), focus);
    EXPECT_FALSE(SDL_HasEvents(SDL_EVENT_WINDOW_MOUSE_ENTER, SDL_EVENT_WINDOW_MOUSE_LEAVE));
    std::array<SDL_Event, 3> releases{};
    ASSERT_EQ(
      SDL_PeepEvents(releases.data(), 3, SDL_GETEVENT, SDL_EVENT_MOUSE_BUTTON_UP, SDL_EVENT_MOUSE_BUTTON_UP), 2
    );
    EXPECT_EQ(releases[0].button.windowID, unrelated.button.windowID);
    EXPECT_EQ(releases[0].button.button, unrelated.button.button);
    EXPECT_EQ(releases[0].button.x, unrelated.button.x);
    EXPECT_EQ(releases[0].button.y, unrelated.button.y);
    const auto& release = releases[1];
    EXPECT_EQ(release.button.windowID, SDL_GetWindowID(main.get()));
    EXPECT_EQ(release.button.button, SDL_BUTTON_LEFT);
    EXPECT_FLOAT_EQ(release.button.x, 10.0f);
    EXPECT_FLOAT_EQ(release.button.y, 20.0f);
  }

  TEST_F(
    TestInputScriptTests,
    CleanupRetargetsOneNativeReleaseAndLeavesTimestampCollisionsInOrder
  )
  {
    const auto owner = CreateDummyWindow();
    const auto focused = CreateDummyWindow("Other");
    ASSERT_NE(owner, nullptr);
    ASSERT_NE(focused, nullptr);
    ASSERT_TRUE(
      StartFixture("down main 10 20 left\nmove main 16 24\ndown main 16 24 right\nmove Other 31 41\nwaitlog ready\n")
    );
    platform::window::test::Tick();
    ASSERT_TRUE(platform::window::test::IsActive());
    EXPECT_EQ(SDL_GetMouseFocus(), owner.get());
    platform::window::test::Tick();
    EXPECT_EQ(SDL_GetMouseFocus(), owner.get());
    platform::window::test::Tick();
    ASSERT_TRUE(platform::window::test::IsActive());
    ASSERT_EQ(SDL_GetMouseFocus(), focused.get());

    struct ReleaseCollisions
    {
      SDL_WindowID owner;
      SDL_Event nativeLeft{};
      std::array<SDL_Event, 4> distinct{};
      int decoysQueued = 0;
    };
    ReleaseCollisions collisions{};
    collisions.owner = SDL_GetWindowID(owner.get());
    SDL_SetEventFilter([](void* data, SDL_Event* event) {
      auto& plant = *static_cast<ReleaseCollisions*>(data);
      if (event->type == SDL_EVENT_MOUSE_BUTTON_UP) {
        if (event->button.button == SDL_BUTTON_LEFT && plant.nativeLeft.type == 0) {
          plant.nativeLeft = *event;
          plant.distinct.fill(*event);
          plant.distinct[0].button.windowID = plant.owner;
          plant.distinct[1].button.x += 1.0f;
          plant.distinct[2].button.y += 1.0f;
          plant.distinct[3].button.clicks = 2;
          // These enter the queue before SDL appends the native release.
          plant.decoysQueued = SDL_PeepEvents(plant.distinct.data(), 4, SDL_ADDEVENT, 0, 0);
        } else if (event->button.button == SDL_BUTTON_RIGHT) {
          // A second exact match comes after the native left release.
          plant.decoysQueued += SDL_PeepEvents(&plant.nativeLeft, 1, SDL_ADDEVENT, 0, 0);
        }
      }
      return true;
    }, &collisions);
    platform::window::test::NoteLogLine("ready");
    platform::window::test::Tick();
    EXPECT_NE(SDL_GetMouseState(nullptr, nullptr) & SDL_BUTTON_RMASK, 0U);
    platform::window::test::Tick();
    SDL_SetEventFilter(nullptr, nullptr);

    EXPECT_EQ(result.failures, 0U) << result.failure;
    FinishPointerDispatch();
    EXPECT_EQ(result.completions, 1U);
    EXPECT_EQ(SDL_GetMouseFocus(), focused.get());
    EXPECT_EQ(SDL_GetMouseState(nullptr, nullptr) & (SDL_BUTTON_LMASK | SDL_BUTTON_RMASK), 0U);
    ASSERT_EQ(collisions.decoysQueued, 5);
    ASSERT_EQ(collisions.nativeLeft.button.windowID, SDL_GetWindowID(focused.get()));
    ASSERT_EQ(collisions.nativeLeft.button.x, 31.0f);
    ASSERT_EQ(collisions.nativeLeft.button.y, 41.0f);
    std::array<SDL_Event, 8> releases{};
    ASSERT_EQ(
      SDL_PeepEvents(releases.data(), 8, SDL_GETEVENT, SDL_EVENT_MOUSE_BUTTON_UP, SDL_EVENT_MOUSE_BUTTON_UP), 7
    );
    for (std::size_t i = 0; i < collisions.distinct.size(); ++i) {
      const auto& expected = collisions.distinct[i].button;
      const auto& queued = releases[i].button;
      EXPECT_EQ(queued.timestamp, expected.timestamp);
      EXPECT_EQ(queued.windowID, expected.windowID);
      EXPECT_EQ(queued.which, expected.which);
      EXPECT_EQ(queued.button, expected.button);
      EXPECT_EQ(queued.down, expected.down);
      EXPECT_EQ(queued.clicks, expected.clicks);
      EXPECT_EQ(queued.x, expected.x);
      EXPECT_EQ(queued.y, expected.y);
    }
    EXPECT_EQ(releases[4].button.button, SDL_BUTTON_LEFT);
    EXPECT_EQ(releases[4].button.windowID, collisions.owner);
    EXPECT_EQ(releases[4].button.x, 16.0f);
    EXPECT_EQ(releases[4].button.y, 24.0f);
    EXPECT_EQ(releases[5].button.timestamp, collisions.nativeLeft.button.timestamp);
    EXPECT_EQ(releases[5].button.windowID, SDL_GetWindowID(focused.get()));
    EXPECT_EQ(releases[5].button.x, 31.0f);
    EXPECT_EQ(releases[5].button.y, 41.0f);
    EXPECT_EQ(releases[6].button.button, SDL_BUTTON_RIGHT);
    EXPECT_EQ(releases[6].button.windowID, collisions.owner);
  }

  TEST_F(
    TestInputScriptTests,
    PermanentlyRefusedCleanupWithdrawsOnlyTheUndeliveredPressAfterMotion
  )
  {
    const auto owner = CreateDummyWindow();
    ASSERT_NE(owner, nullptr);
    SDL_SetEventFilter(RejectMouseRelease, nullptr);
    ASSERT_TRUE(StartFixture("down main 10 20 left\nmove main 16 24\nwaitlog ready\n"));
    platform::window::test::Tick();
    ASSERT_TRUE(platform::window::test::IsActive());
    EXPECT_TRUE(SDL_HasEvent(SDL_EVENT_MOUSE_BUTTON_DOWN));
    platform::window::test::Tick();
    ASSERT_TRUE(platform::window::test::IsActive());
    SDL_Event press{};
    ASSERT_EQ(SDL_PeepEvents(&press, 1, SDL_PEEKEVENT, SDL_EVENT_MOUSE_BUTTON_DOWN, SDL_EVENT_MOUSE_BUTTON_DOWN), 1);
    SDL_Event movedPress = press;
    movedPress.button.x = 16.0f;
    movedPress.button.y = 24.0f;
    SDL_Event doublePress = press;
    doublePress.button.clicks = 2;
    ASSERT_EQ(SDL_PeepEvents(&movedPress, 1, SDL_ADDEVENT, 0, 0), 1);
    ASSERT_EQ(SDL_PeepEvents(&doublePress, 1, SDL_ADDEVENT, 0, 0), 1);
    ASSERT_EQ(SDL_PeepEvents(&press, 1, SDL_ADDEVENT, 0, 0), 1);
    SDL_Event sentinel{};
    sentinel.type = SDL_EVENT_USER;
    sentinel.user.code = 1729;
    ASSERT_TRUE(SDL_PushEvent(&sentinel));

    platform::window::test::NoteLogLine("ready");
    platform::window::test::Tick();
    SDL_SetEventFilter(nullptr, nullptr);

    EXPECT_EQ(result.failure, "SDL did not queue a mouse cleanup release");
    EXPECT_EQ(result.failures, 1U);
    EXPECT_EQ(result.completions, 0U);
    EXPECT_TRUE(result.missingMouseCleanup);
    EXPECT_EQ(SDL_GetMouseState(nullptr, nullptr) & SDL_BUTTON_LMASK, 0U);
    EXPECT_FALSE(SDL_HasEvent(SDL_EVENT_MOUSE_BUTTON_UP));
    std::array<SDL_Event, 4> presses{};
    ASSERT_EQ(
      SDL_PeepEvents(presses.data(), 4, SDL_GETEVENT, SDL_EVENT_MOUSE_BUTTON_DOWN, SDL_EVENT_MOUSE_BUTTON_DOWN), 3
    );
    EXPECT_EQ(presses[0].button.x, movedPress.button.x);
    EXPECT_EQ(presses[0].button.y, movedPress.button.y);
    EXPECT_EQ(presses[1].button.clicks, doublePress.button.clicks);
    EXPECT_EQ(presses[2].button.timestamp, press.button.timestamp);
    EXPECT_EQ(presses[2].button.x, press.button.x);
    EXPECT_EQ(presses[2].button.y, press.button.y);
    EXPECT_EQ(presses[2].button.clicks, press.button.clicks);
    std::array<SDL_Event, 2> userEvents{};
    ASSERT_EQ(SDL_PeepEvents(userEvents.data(), 2, SDL_GETEVENT, SDL_EVENT_USER, SDL_EVENT_USER), 1);
    EXPECT_EQ(userEvents[0].user.code, sentinel.user.code);
  }

  TEST_F(
    TestInputScriptTests,
    DuplicatePressDoesNotReplaceTheCleanupOwner
  )
  {
    const auto main = CreateDummyWindow();
    const auto other = CreateDummyWindow("Other input fixture");
    ASSERT_NE(main, nullptr) << SDL_GetError();
    ASSERT_NE(other, nullptr) << SDL_GetError();
    ASSERT_TRUE(StartFixture("down main 10 20 left\ndown Other 31 41 left\nlog unexpected progress\n"));
    platform::window::test::Tick();
    ASSERT_TRUE(platform::window::test::IsActive());
    ASSERT_EQ(SDL_GetMouseFocus(), main.get());
    platform::window::test::Tick();

    EXPECT_EQ(result.failure, "mouse button is already held");
    EXPECT_EQ(result.failures, 1U);
    EXPECT_EQ(result.completions, 0U);
    EXPECT_FALSE(result.ranLaterStep);
    std::array<SDL_Event, 2> motion{};
    ASSERT_EQ(SDL_PeepEvents(motion.data(), 2, SDL_GETEVENT, SDL_EVENT_MOUSE_MOTION, SDL_EVENT_MOUSE_MOTION), 1);
    EXPECT_EQ(motion[0].motion.windowID, SDL_GetWindowID(main.get()));
    EXPECT_FLOAT_EQ(motion[0].motion.x, 10.0f);
    EXPECT_FLOAT_EQ(motion[0].motion.y, 20.0f);
    std::array<SDL_Event, 3> edges{};
    ASSERT_EQ(SDL_PeepEvents(edges.data(), 3, SDL_GETEVENT, SDL_EVENT_MOUSE_BUTTON_DOWN, SDL_EVENT_MOUSE_BUTTON_UP), 2);
    EXPECT_EQ(edges[0].type, SDL_EVENT_MOUSE_BUTTON_DOWN);
    EXPECT_EQ(edges[1].type, SDL_EVENT_MOUSE_BUTTON_UP);
    EXPECT_EQ(edges[0].button.windowID, SDL_GetWindowID(main.get()));
    EXPECT_EQ(edges[1].button.windowID, SDL_GetWindowID(main.get()));
  }

  TEST_F(
    TestInputScriptTests,
    RejectedMouseCleanupIsReportedSeparatelyFromTheResetDeviceState
  )
  {
    const auto main = CreateDummyWindow();
    ASSERT_NE(main, nullptr) << SDL_GetError();
    SDL_SetEventFilter(RejectMouseRelease, nullptr);
    ASSERT_TRUE(StartFixture("down main 10 20 left\nwaitlog missing\n"));
    platform::window::test::Tick();
    ExpireWait();

    EXPECT_EQ(result.failures, 1U);
    EXPECT_EQ(result.completions, 0U);
    EXPECT_TRUE(result.missingMouseCleanup);
    EXPECT_EQ(SDL_GetMouseState(nullptr, nullptr) & SDL_BUTTON_LMASK, 0U);
    EXPECT_FALSE(SDL_HasEvent(SDL_EVENT_MOUSE_BUTTON_UP));
  }

  TEST_F(
    TestInputScriptTests,
    WheelRequiresOneFiniteNonzeroDecimalWithNoTrailingData
  )
  {
    const auto window = CreateDummyWindow();
    ASSERT_NE(window, nullptr);
    for (const char* text : {
           "0", "-0.0", "+-1", "--2", "+", "1.3z", "1,5", "NaN", "inf", "1e999", "17895698", "0x1p4", "0x10", "-0x1p-2"
         }) {
      SCOPED_TRACE(text);
      result = {};
      ASSERT_TRUE(StartFixture((std::string{"wheel main 8 9 "} + text + "\nlog unexpected progress\n").c_str()));
      platform::window::test::Tick();
      EXPECT_EQ(result.failure, "wheel requires a finite nonzero notch count");
      EXPECT_EQ(result.failures, 1U);
      EXPECT_EQ(result.completions, 0U);
      EXPECT_FALSE(result.ranLaterStep);
      EXPECT_FALSE(SDL_HasEvent(SDL_EVENT_MOUSE_MOTION));
      EXPECT_FALSE(SDL_HasEvent(SDL_EVENT_MOUSE_WHEEL));
    }
    result = {};
    ASSERT_TRUE(StartFixture("wheel main +12.0 7.5 -2.5e-1\n"));
    platform::window::test::Tick();
    FinishPointerDispatch();
    EXPECT_EQ(result.completions, 1U);
    SDL_Event edge{};
    ASSERT_EQ(SDL_PeepEvents(&edge, 1, SDL_GETEVENT, SDL_EVENT_MOUSE_WHEEL, SDL_EVENT_MOUSE_WHEEL), 1);
    EXPECT_EQ(edge.wheel.y, -0.25f);
    EXPECT_EQ(edge.wheel.mouse_x, 12.0f);
    EXPECT_EQ(edge.wheel.mouse_y, 7.5f);
    result = {};
    ASSERT_TRUE(StartFixture("wheel main .5 5. +.25e1\n"));
    platform::window::test::Tick();
    FinishPointerDispatch();
    EXPECT_EQ(result.completions, 1U);
    SDL_Event dotted{};
    ASSERT_EQ(SDL_PeepEvents(&dotted, 1, SDL_GETEVENT, SDL_EVENT_MOUSE_WHEEL, SDL_EVENT_MOUSE_WHEEL), 1);
    EXPECT_EQ(dotted.wheel.y, 2.5f);
    EXPECT_EQ(dotted.wheel.mouse_x, 0.5f);
    EXPECT_EQ(dotted.wheel.mouse_y, 5.0f);
  }

  TEST_F(
    TestInputScriptTests,
    MotionRefusalCannotBeHiddenByChangedDeviceState
  )
  {
    const auto window = CreateDummyWindow();
    ASSERT_NE(window, nullptr);
    SDL_SetEventFilter([](void*, SDL_Event* event) {
      return event->type != SDL_EVENT_MOUSE_MOTION;
    }, nullptr);
    ASSERT_TRUE(StartFixture("click main 10 12\nlog unexpected progress\n"));
    platform::window::test::Tick();
    SDL_SetEventFilter(nullptr, nullptr);
    EXPECT_EQ(result.failure, "SDL did not queue the mouse motion");
    EXPECT_EQ(result.failures, 1U);
    EXPECT_EQ(result.completions, 0U);
    EXPECT_FALSE(result.ranLaterStep);
    EXPECT_FALSE(SDL_HasEvents(SDL_EVENT_MOUSE_BUTTON_DOWN, SDL_EVENT_MOUSE_BUTTON_UP));
    EXPECT_EQ(SDL_GetMouseState(nullptr, nullptr) & SDL_BUTTON_LMASK, 0U);
  }

  TEST_F(
    TestInputScriptTests,
    DragAndClickOutsideTheClientCannotLandOnItsBorder
  )
  {
    const auto window = CreateDummyWindow();
    ASSERT_NE(window, nullptr);
    for (const char* line :
         {"click main 64 10", "click main -1 10", "wheel main 1 64 1", "drag main 10 20 -1 31 4", "move main 1 -1"}) {
      SCOPED_TRACE(line);
      result = {};
      ASSERT_TRUE(StartFixture((std::string{line} + "\nlog unexpected progress\n").c_str()));
      platform::window::test::Tick();
      EXPECT_EQ(result.failure, "mouse coordinates outside the target window");
      EXPECT_EQ(result.failures, 1U);
      EXPECT_EQ(result.completions, 0U);
      EXPECT_FALSE(result.ranLaterStep);
      EXPECT_FALSE(SDL_HasEvents(SDL_EVENT_MOUSE_MOTION, SDL_EVENT_MOUSE_WHEEL));
    }
    // Hex and non-finite words reach neither window: a parser that accepts either coordinate passes the loop above.
    for (const char* line :
         {"move main 0x10 9",
          "move main 9 0x10",
          "wheel main 0x10 9 1",
          "wheel main 9 0x10 1",
          "move main NaN 9",
          "move main 9 inf"}) {
      SCOPED_TRACE(line);
      result = {};
      ASSERT_TRUE(StartFixture((std::string{line} + "\nlog unexpected progress\n").c_str()));
      platform::window::test::Tick();
      EXPECT_EQ(result.failure, "mouse step requires finite coordinates");
      EXPECT_EQ(result.failures, 1U);
      EXPECT_EQ(result.completions, 0U);
      EXPECT_FALSE(result.ranLaterStep);
      EXPECT_FALSE(SDL_HasEvents(SDL_EVENT_MOUSE_MOTION, SDL_EVENT_MOUSE_WHEEL));
    }
    result = {};
    ASSERT_TRUE(StartFixture("drag main 10 20 0x10 31 4\nlog unexpected progress\n"));
    platform::window::test::Tick();
    EXPECT_EQ(result.failure, "drag requires finite coordinates and a valid step count");
    EXPECT_EQ(result.failures, 1U);
    EXPECT_EQ(result.completions, 0U);
    EXPECT_FALSE(result.ranLaterStep);
    EXPECT_FALSE(SDL_HasEvents(SDL_EVENT_MOUSE_MOTION, SDL_EVENT_MOUSE_WHEEL));
  }

  TEST_F(
    TestInputScriptTests,
    DragRequiresEveryChangedPositionAndStillReleasesOnFailure
  )
  {
    const auto window = CreateDummyWindow();
    ASSERT_NE(window, nullptr);
    // The refusal is the second drag sample or the first one. The release belongs at the last admitted
    // motion on both axes, or at the press point when no drag motion was admitted.
    struct InterruptedDrag
    {
      float refusedX;
      float releaseX;
      float releaseY;
      unsigned admittedMotions;
    };
    for (const auto interrupted : {InterruptedDrag{12.0f, 10.0f, 12.0f, 1}, InterruptedDrag{10.0f, 8.0f, 10.0f, 0}}) {
      SCOPED_TRACE(interrupted.refusedX);
      result = {};
      float refusedX = interrupted.refusedX;
      SDL_SetEventFilter([](void* data, SDL_Event* event) {
        return event->type != SDL_EVENT_MOUSE_MOTION || event->motion.x != *static_cast<float*>(data);
      }, &refusedX);
      ASSERT_TRUE(StartFixture("drag main 8 10 16 18 4\nlog unexpected progress\n"));
      platform::window::test::Tick();
      SDL_SetEventFilter(nullptr, nullptr);
      EXPECT_EQ(result.failure, "SDL did not queue the mouse motion");
      EXPECT_EQ(result.failures, 1U);
      EXPECT_EQ(result.completions, 0U);
      EXPECT_FALSE(result.ranLaterStep);
      EXPECT_EQ(SDL_GetMouseState(nullptr, nullptr) & SDL_BUTTON_LMASK, 0U);
      const auto expectedCount = static_cast<int>(interrupted.admittedMotions + 3);
      std::array<SDL_Event, 6> events{};
      ASSERT_EQ(
        SDL_PeepEvents(events.data(), 6, SDL_GETEVENT, SDL_EVENT_MOUSE_MOTION, SDL_EVENT_MOUSE_BUTTON_UP), expectedCount
      );
      const auto owner = SDL_GetWindowID(window.get());
      EXPECT_EQ(events[0].type, SDL_EVENT_MOUSE_MOTION);
      EXPECT_EQ(events[0].motion.windowID, owner);
      EXPECT_FLOAT_EQ(events[0].motion.x, 8.0f);
      EXPECT_FLOAT_EQ(events[0].motion.y, 10.0f);
      EXPECT_EQ(events[1].type, SDL_EVENT_MOUSE_BUTTON_DOWN);
      EXPECT_EQ(events[1].button.windowID, owner);
      EXPECT_EQ(events[1].button.button, SDL_BUTTON_LEFT);
      EXPECT_TRUE(events[1].button.down);
      EXPECT_FLOAT_EQ(events[1].button.x, 8.0f);
      EXPECT_FLOAT_EQ(events[1].button.y, 10.0f);
      if (interrupted.admittedMotions != 0) {
        EXPECT_EQ(events[2].type, SDL_EVENT_MOUSE_MOTION);
        EXPECT_EQ(events[2].motion.windowID, owner);
        EXPECT_FLOAT_EQ(events[2].motion.x, 10.0f);
        EXPECT_FLOAT_EQ(events[2].motion.y, 12.0f);
        EXPECT_EQ(events[2].motion.state & SDL_BUTTON_LMASK, SDL_BUTTON_LMASK);
      }
      const auto& up = events[expectedCount - 1];
      EXPECT_EQ(up.type, SDL_EVENT_MOUSE_BUTTON_UP);
      EXPECT_EQ(up.button.windowID, owner);
      EXPECT_EQ(up.button.button, SDL_BUTTON_LEFT);
      EXPECT_FALSE(up.button.down);
      EXPECT_FLOAT_EQ(up.button.x, interrupted.releaseX);
      EXPECT_FLOAT_EQ(up.button.y, interrupted.releaseY);
    }
  }

  TEST_F(
    TestInputScriptTests,
    SingleStepDragRequiresTheHeldLeftBit
  )
  {
    const auto window = CreateDummyWindow();
    ASSERT_NE(window, nullptr);
    SDL_SetEventFilter([](void*, SDL_Event* event) {
      if (event->type == SDL_EVENT_MOUSE_MOTION && event->motion.x == 16.0f) {
        event->motion.state &= ~SDL_BUTTON_LMASK;
      }
      return true;
    }, nullptr);
    ASSERT_TRUE(StartFixture("drag main 8 10 16 10 1\nlog unexpected progress\n"));
    platform::window::test::Tick();
    SDL_SetEventFilter(nullptr, nullptr);

    EXPECT_EQ(result.failure, "SDL did not queue the mouse motion");
    EXPECT_EQ(result.completions, 0U);
    EXPECT_FALSE(result.ranLaterStep);
    EXPECT_EQ(SDL_GetMouseState(nullptr, nullptr) & SDL_BUTTON_LMASK, 0U);
    EXPECT_TRUE(SDL_HasEvent(SDL_EVENT_MOUSE_BUTTON_UP));
  }

  TEST_F(
    TestInputScriptTests,
    ExplicitMoveRequiresEveryHeldButtonBit
  )
  {
    const auto window = CreateDummyWindow();
    ASSERT_NE(window, nullptr);
    constexpr auto held = SDL_BUTTON_LMASK | SDL_BUTTON_MMASK | SDL_BUTTON_RMASK;
    for (auto missing : {SDL_BUTTON_LMASK, SDL_BUTTON_MMASK, SDL_BUTTON_RMASK, 0U}) {
      SCOPED_TRACE(missing);
      SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
      result = {};
      struct MotionFilter
      {
        SDL_MouseButtonFlags remove;
        SDL_MouseButtonFlags before = 0;
        SDL_MouseButtonFlags after = 0;
        unsigned attempts = 0;
      } probe{missing};
      SDL_SetEventFilter([](void* context, SDL_Event* event) {
        if (event->type == SDL_EVENT_MOUSE_MOTION && event->motion.x == 16.0f) {
          auto& filter = *static_cast<MotionFilter*>(context);
          ++filter.attempts;
          filter.before = event->motion.state;
          event->motion.state &= ~filter.remove;
          filter.after = event->motion.state;
        }
        return true;
      }, &probe);
      ASSERT_TRUE(StartFixture("down main 8 10 left\ndown main 8 10 middle\ndown main 8 10 right\nmove main 16 10\n"));
      for (const auto pressed : {SDL_BUTTON_LMASK, SDL_BUTTON_LMASK | SDL_BUTTON_MMASK, held}) {
        platform::window::test::Tick();
        ASSERT_TRUE(platform::window::test::IsActive()) << result.failure;
        EXPECT_EQ(SDL_GetMouseState(nullptr, nullptr) & held, pressed);
      }
      platform::window::test::Tick();
      if (!missing) {
        EXPECT_EQ(SDL_GetMouseState(nullptr, nullptr) & held, held);
        platform::window::test::Tick();
        EXPECT_EQ(SDL_GetMouseState(nullptr, nullptr) & held, SDL_BUTTON_MMASK | SDL_BUTTON_RMASK);
        platform::window::test::Tick();
        EXPECT_EQ(SDL_GetMouseState(nullptr, nullptr) & held, SDL_BUTTON_RMASK);
        platform::window::test::Tick();
        FinishPointerDispatch();
      }
      SDL_SetEventFilter(nullptr, nullptr);

      EXPECT_EQ(result.failure, missing ? "SDL did not queue the mouse motion" : "");
      EXPECT_EQ(result.failures, missing ? 1U : 0U);
      EXPECT_EQ(result.completions, missing ? 0U : 1U);
      EXPECT_EQ(SDL_GetMouseState(nullptr, nullptr) & held, 0U);
      EXPECT_EQ(probe.attempts, 1U);
      EXPECT_EQ(probe.before & held, held);
      EXPECT_EQ(probe.after & held, held & ~missing);
      SDL_Event moves[3]{};
      ASSERT_EQ(
        SDL_PeepEvents(moves, 3, SDL_GETEVENT, SDL_EVENT_MOUSE_MOTION, SDL_EVENT_MOUSE_MOTION), missing ? 1 : 2
      );
      EXPECT_EQ(moves[0].motion.x, 8.0f);
      if (!missing) {
        EXPECT_EQ(moves[1].motion.x, 16.0f);
        EXPECT_EQ(moves[1].motion.state & held, held);
      }
    }
  }

  TEST_F(
    TestInputScriptTests,
    UnchangedMotionAndCompleteDragProduceOnlyTheExpectedEdges
  )
  {
    const auto window = CreateDummyWindow();
    ASSERT_NE(window, nullptr);
    ASSERT_TRUE(StartFixture("move main 1 3\nmove main 1 3\ndrag main 1 3 7 9 3\nclick main 7 9 right 2\n"));
    platform::window::test::Tick();
    ASSERT_TRUE(platform::window::test::IsActive());
    EXPECT_TRUE(SDL_HasEvent(SDL_EVENT_MOUSE_BUTTON_UP));
    platform::window::test::Tick();
    FinishPointerDispatch();
    EXPECT_EQ(result.completions, 1U) << result.failure;
    std::array<SDL_Event, 12> events{};
    ASSERT_EQ(SDL_PeepEvents(events.data(), 12, SDL_GETEVENT, SDL_EVENT_MOUSE_MOTION, SDL_EVENT_MOUSE_BUTTON_UP), 10);
    constexpr std::array expected{
      SDL_EVENT_MOUSE_MOTION,
      SDL_EVENT_MOUSE_BUTTON_DOWN,
      SDL_EVENT_MOUSE_MOTION,
      SDL_EVENT_MOUSE_MOTION,
      SDL_EVENT_MOUSE_MOTION,
      SDL_EVENT_MOUSE_BUTTON_UP,
      SDL_EVENT_MOUSE_BUTTON_DOWN,
      SDL_EVENT_MOUSE_BUTTON_UP,
      SDL_EVENT_MOUSE_BUTTON_DOWN,
      SDL_EVENT_MOUSE_BUTTON_UP
    };
    for (std::size_t i = 0; i < expected.size(); ++i) {
      EXPECT_EQ(events[i].type, expected[i]);
      EXPECT_EQ(SDL_GetWindowFromEvent(&events[i]), window.get());
    }
    for (unsigned i = 2; i <= 4; ++i) {
      EXPECT_EQ(events[i].motion.x, static_cast<float>(2 * i - 1));
      EXPECT_EQ(events[i].motion.y, static_cast<float>(2 * i + 1));
      EXPECT_EQ(events[i].motion.state & SDL_BUTTON_LMASK, SDL_BUTTON_LMASK);
    }
    EXPECT_EQ(events[8].button.clicks, 2);
    EXPECT_EQ(events[9].button.button, SDL_BUTTON_RIGHT);
  }

  TEST_F(
    TestInputScriptTests,
    DragLargerThanRemainingQueuePreservesPointerAndQueuedEvents
  )
  {
    const auto window = CreateDummyWindow();
    const auto other = CreateDummyWindow("Other");
    ASSERT_NE(window, nullptr);
    ASSERT_NE(other, nullptr);
    ASSERT_TRUE(StartFixture("move Other 9 8\n"));
    platform::window::test::Tick();
    FinishPointerDispatch();
    ASSERT_EQ(result.completions, 1U) << result.failure;
    ASSERT_EQ(SDL_GetMouseFocus(), other.get());
    ASSERT_EQ(SDL_GetKeyboardFocus(), other.get());
    SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
    result = {};

    SDL_Event sentinel{};
    sentinel.type = SDL_EVENT_USER;
    sentinel.user.code = 1729;
    ASSERT_TRUE(SDL_PushEvent(&sentinel));
    ASSERT_TRUE(StartFixture("drag main 1 2 31 21 65532\nlog unexpected progress\n"));
    platform::window::test::Tick();
    EXPECT_EQ(result.failure, "drag does not fit in the SDL queue");
    EXPECT_EQ(result.failures, 1U);
    EXPECT_EQ(result.completions, 0U);
    EXPECT_FALSE(result.ranLaterStep);
    EXPECT_FALSE(SDL_HasEvents(SDL_EVENT_MOUSE_BUTTON_DOWN, SDL_EVENT_MOUSE_BUTTON_UP));
    EXPECT_FALSE(SDL_HasEvent(SDL_EVENT_MOUSE_MOTION));
    EXPECT_EQ(SDL_GetMouseFocus(), other.get());
    EXPECT_EQ(SDL_GetKeyboardFocus(), other.get());
    float x = 0.0f;
    float y = 0.0f;
    EXPECT_EQ(SDL_GetMouseState(&x, &y) & SDL_BUTTON_LMASK, 0U);
    EXPECT_EQ(x, 9.0f);
    EXPECT_EQ(y, 8.0f);
    SDL_Event event{};
    ASSERT_EQ(SDL_PeepEvents(&event, 1, SDL_GETEVENT, SDL_EVENT_USER, SDL_EVENT_USER), 1);
    EXPECT_EQ(event.user.code, 1729);
    EXPECT_FALSE(SDL_HasEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST));
  }

  TEST_F(
    TestInputScriptTests,
    DragPreflightCountsBothFocusTransfersBeforeAnySideEffect
  )
  {
    const auto window = CreateDummyWindow();
    const auto other = CreateDummyWindow("Other");
    ASSERT_NE(window, nullptr);
    ASSERT_NE(other, nullptr);
    ASSERT_TRUE(StartFixture("move Other 9 8\n"));
    platform::window::test::Tick();
    FinishPointerDispatch();
    ASSERT_EQ(result.completions, 1U) << result.failure;
    ASSERT_EQ(SDL_GetMouseFocus(), other.get());
    ASSERT_EQ(SDL_GetKeyboardFocus(), other.get());
    SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
    result = {};

    SDL_Event sentinel{};
    sentinel.type = SDL_EVENT_USER;
    sentinel.user.code = 1729;
    ASSERT_TRUE(SDL_PushEvent(&sentinel));
    ASSERT_TRUE(StartFixture("drag main 1 2 31 21 65528\nlog unexpected progress\n"));
    platform::window::test::Tick();

    EXPECT_EQ(result.failure, "drag does not fit in the SDL queue");
    EXPECT_EQ(result.completions, 0U);
    EXPECT_FALSE(result.ranLaterStep);
    EXPECT_EQ(SDL_GetMouseFocus(), other.get());
    EXPECT_EQ(SDL_GetKeyboardFocus(), other.get());
    float x = 0.0f;
    float y = 0.0f;
    EXPECT_EQ(SDL_GetMouseState(&x, &y) & SDL_BUTTON_LMASK, 0U);
    EXPECT_EQ(x, 9.0f);
    EXPECT_EQ(y, 8.0f);
    SDL_Event queued{};
    ASSERT_EQ(SDL_PeepEvents(&queued, 1, SDL_GETEVENT, SDL_EVENT_FIRST, SDL_EVENT_LAST), 1);
    EXPECT_EQ(queued.type, SDL_EVENT_USER);
    EXPECT_EQ(queued.user.code, 1729);
    EXPECT_FALSE(SDL_HasEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST));
    EXPECT_EQ(result.failures, 1U);

    // With one fewer motion there is room for both focus transfers and the last release.
    result = {};
    ASSERT_TRUE(SDL_PushEvent(&sentinel));
    ASSERT_TRUE(StartFixture("drag main 1 2 31 21 65527\n"));
    platform::window::test::Tick();
    FinishPointerDispatch();
    ASSERT_EQ(result.completions, 1U) << result.failure;
    EXPECT_EQ(result.failures, 0U);
    EXPECT_EQ(SDL_GetMouseFocus(), window.get());
    EXPECT_EQ(SDL_GetKeyboardFocus(), window.get());
    EXPECT_EQ(SDL_GetMouseState(nullptr, nullptr) & SDL_BUTTON_LMASK, 0U);
    EXPECT_EQ(SDL_PeepEvents(nullptr, 0, SDL_PEEKEVENT, SDL_EVENT_FIRST, SDL_EVENT_LAST), 65535);
    ASSERT_EQ(SDL_PeepEvents(&queued, 1, SDL_GETEVENT, SDL_EVENT_FIRST, SDL_EVENT_LAST), 1);
    EXPECT_EQ(queued.type, SDL_EVENT_USER);
    EXPECT_EQ(queued.user.code, 1729);
    ASSERT_EQ(SDL_PeepEvents(&queued, 1, SDL_GETEVENT, SDL_EVENT_MOUSE_BUTTON_UP, SDL_EVENT_MOUSE_BUTTON_UP), 1);
    EXPECT_EQ(queued.button.button, SDL_BUTTON_LEFT);
    EXPECT_EQ(queued.button.windowID, primary);
  }

  TEST_F(
    TestInputScriptTests,
    RelativeModeRefusesAnAbsoluteMoveBeforeTakingFocus
  )
  {
    const auto window = CreateDummyWindow();
    ASSERT_NE(window, nullptr);
    ASSERT_TRUE(SDL_SetWindowRelativeMouseMode(window.get(), true)) << SDL_GetError();
    ASSERT_TRUE(SDL_GetWindowRelativeMouseMode(window.get()));
    const auto* const mouseFocus = SDL_GetMouseFocus();
    const auto* const keyboardFocus = SDL_GetKeyboardFocus();
    float beforeX = 0.0f;
    float beforeY = 0.0f;
    SDL_GetMouseState(&beforeX, &beforeY);
    ASSERT_TRUE(StartFixture("click main 30 20\nlog unexpected progress\n"));
    platform::window::test::Tick();
    EXPECT_EQ(result.failure, "absolute mouse step in relative mode");
    EXPECT_FALSE(result.ranLaterStep);
    EXPECT_FALSE(SDL_HasEvents(SDL_EVENT_MOUSE_BUTTON_DOWN, SDL_EVENT_MOUSE_BUTTON_UP));
    EXPECT_TRUE(SDL_GetWindowRelativeMouseMode(window.get()));

    result = {};
    ASSERT_TRUE(StartFixture("move main 30 20\nlog unexpected progress\n"));
    platform::window::test::Tick();
    EXPECT_EQ(result.failure, "absolute mouse step in relative mode");
    EXPECT_FALSE(result.ranLaterStep);
    EXPECT_FALSE(SDL_HasEvent(SDL_EVENT_MOUSE_MOTION));
    EXPECT_EQ(SDL_GetMouseFocus(), mouseFocus);
    EXPECT_EQ(SDL_GetKeyboardFocus(), keyboardFocus);
    float afterX = 0.0f;
    float afterY = 0.0f;
    SDL_GetMouseState(&afterX, &afterY);
    EXPECT_EQ(afterX, beforeX);
    EXPECT_EQ(afterY, beforeY);
  }

  TEST_F(
    TestInputScriptTests,
    RelativeModeExplicitReleaseUsesLiveCoordinatesInTheOwner
  )
  {
    const auto owner = CreateDummyWindow();
    ASSERT_NE(owner, nullptr);
    ASSERT_TRUE(StartFixture("down main 10 20 left\nwaitlog release\nup main 1 2 left\n"));
    platform::window::test::Tick();
    ASSERT_TRUE(platform::window::test::IsActive());
    ASSERT_EQ(SDL_GetKeyboardFocus(), owner.get());
    ASSERT_TRUE(SDL_SetWindowRelativeMouseMode(owner.get(), true)) << SDL_GetError();
    SDL_SendMouseMotion(0, owner.get(), 1, true, 3.0f, 4.0f);
    float x = 0.0f;
    float y = 0.0f;
    ASSERT_NE(SDL_GetMouseState(&x, &y) & SDL_BUTTON_LMASK, 0U);
    ASSERT_NE(x, 10.0f);
    ASSERT_NE(y, 20.0f);
    SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
    platform::window::test::NoteLogLine("release");
    platform::window::test::Tick();

    FinishPointerDispatch();
    EXPECT_EQ(result.completions, 1U) << result.failure;
    EXPECT_EQ(SDL_GetMouseFocus(), owner.get());
    EXPECT_EQ(SDL_GetKeyboardFocus(), owner.get());
    EXPECT_TRUE(SDL_GetWindowRelativeMouseMode(owner.get()));
    EXPECT_EQ(SDL_GetMouseState(nullptr, nullptr) & SDL_BUTTON_LMASK, 0U);
    std::array<SDL_Event, 2> queued{};
    ASSERT_EQ(SDL_PeepEvents(queued.data(), 2, SDL_GETEVENT, SDL_EVENT_FIRST, SDL_EVENT_LAST), 1);
    ASSERT_EQ(queued[0].type, SDL_EVENT_MOUSE_BUTTON_UP);
    EXPECT_EQ(queued[0].button.windowID, primary);
    EXPECT_NE(queued[0].button.which, 0U);
    EXPECT_NE(queued[0].button.which, 1U); // Not the default physical device.
    EXPECT_EQ(queued[0].button.button, SDL_BUTTON_LEFT);
    EXPECT_EQ(queued[0].button.clicks, 1U);
    EXPECT_EQ(queued[0].button.x, x);
    EXPECT_EQ(queued[0].button.y, y);
  }

  TEST_F(
    TestInputScriptTests,
    RelativeModeExplicitReleaseRetargetsOnlyTheMatchingNativeEdge
  )
  {
    const auto owner = CreateDummyWindow();
    const auto other = CreateDummyWindow("Other");
    ASSERT_NE(owner, nullptr);
    ASSERT_NE(other, nullptr);
    ASSERT_TRUE(StartFixture(
      "down main 10 20 left\ndown main 10 20 right\nmove Other 31 41\nwaitlog release\n"
      "up main 1 2 left\nwaitlog finish\nup main 1 2 right\n"
    ));
    platform::window::test::Tick();
    ASSERT_TRUE(platform::window::test::IsActive());
    EXPECT_EQ(SDL_GetMouseState(nullptr, nullptr) & (SDL_BUTTON_LMASK | SDL_BUTTON_RMASK), SDL_BUTTON_LMASK);
    platform::window::test::Tick();
    ASSERT_TRUE(platform::window::test::IsActive()) << result.failure;
    EXPECT_EQ(
      SDL_GetMouseState(nullptr, nullptr) & (SDL_BUTTON_LMASK | SDL_BUTTON_RMASK), SDL_BUTTON_LMASK | SDL_BUTTON_RMASK
    );
    platform::window::test::Tick();
    ASSERT_EQ(SDL_GetKeyboardFocus(), other.get());
    constexpr SDL_MouseID unrelatedDevice = 1;
    SDL_SendMouseButtonClicks(0, nullptr, unrelatedDevice, SDL_BUTTON_X1, true, 1);
    constexpr auto heldButtons = SDL_BUTTON_LMASK | SDL_BUTTON_RMASK | SDL_BUTTON_X1MASK;
    ASSERT_EQ(SDL_GetMouseState(nullptr, nullptr) & heldButtons, heldButtons);
    ASSERT_TRUE(SDL_SetWindowRelativeMouseMode(other.get(), true)) << SDL_GetError();
    SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
    SDL_Event native{};
    SDL_SetEventFilter([](void* context, SDL_Event* event) {
      if (event->type == SDL_EVENT_MOUSE_BUTTON_UP && event->button.button == SDL_BUTTON_LEFT) {
        *static_cast<SDL_Event*>(context) = *event;
        SDL_Event distinct = *event;
        distinct.button.which = 0;
        SDL_PeepEvents(&distinct, 1, SDL_ADDEVENT, 0, 0);
        distinct = *event;
        distinct.button.x += 1.0f;
        SDL_PeepEvents(&distinct, 1, SDL_ADDEVENT, 0, 0);
      }
      return true;
    }, &native);
    platform::window::test::NoteLogLine("release");
    platform::window::test::Tick();
    SDL_SetEventFilter(nullptr, nullptr);

    EXPECT_EQ(result.failures, 0U) << result.failure;
    EXPECT_TRUE(platform::window::test::IsActive());
    EXPECT_EQ(SDL_GetMouseFocus(), other.get());
    EXPECT_EQ(SDL_GetKeyboardFocus(), other.get());
    EXPECT_TRUE(SDL_GetWindowRelativeMouseMode(other.get()));
    float x = 0.0f;
    float y = 0.0f;
    EXPECT_EQ(SDL_GetMouseState(&x, &y) & heldButtons, SDL_BUTTON_RMASK | SDL_BUTTON_X1MASK);
    EXPECT_EQ(x, 31.0f);
    EXPECT_EQ(y, 41.0f);
    ASSERT_EQ(native.type, SDL_EVENT_MOUSE_BUTTON_UP);
    EXPECT_EQ(native.button.windowID, SDL_GetWindowID(other.get()));
    EXPECT_NE(native.button.which, 0U);
    EXPECT_NE(native.button.which, 1U);
    EXPECT_NE(native.button.which, unrelatedDevice);
    EXPECT_EQ(native.button.x, x);
    EXPECT_EQ(native.button.y, y);
    std::array<SDL_Event, 4> queued{};
    ASSERT_EQ(SDL_PeepEvents(queued.data(), 4, SDL_GETEVENT, SDL_EVENT_FIRST, SDL_EVENT_LAST), 3);
    for (const auto& edge : std::span{queued}.first<3>()) {
      ASSERT_EQ(edge.type, SDL_EVENT_MOUSE_BUTTON_UP);
      EXPECT_EQ(edge.button.timestamp, native.button.timestamp);
      EXPECT_EQ(edge.button.button, SDL_BUTTON_LEFT);
      EXPECT_FALSE(edge.button.down);
    }
    EXPECT_EQ(queued[0].button.windowID, native.button.windowID);
    EXPECT_EQ(queued[0].button.which, 0U);
    EXPECT_EQ(queued[1].button.windowID, native.button.windowID);
    EXPECT_EQ(queued[1].button.x, x + 1.0f);
    EXPECT_EQ(queued[2].button.windowID, primary);
    EXPECT_EQ(queued[2].button.which, native.button.which);
    EXPECT_EQ(queued[2].button.x, 10.0f);
    EXPECT_EQ(queued[2].button.y, 20.0f);

    platform::window::test::NoteLogLine("finish");
    platform::window::test::Tick();
    FinishPointerDispatch();
    EXPECT_EQ(result.completions, 1U) << result.failure;
    EXPECT_EQ(SDL_GetMouseState(nullptr, nullptr) & heldButtons, SDL_BUTTON_X1MASK);
    SDL_SendMouseButtonClicks(0, nullptr, unrelatedDevice, SDL_BUTTON_X1, false, 1);
  }

  TEST_F(
    TestInputScriptTests,
    DisabledMotionCannotBeCertifiedByAnEarlierMoveToTheSamePosition
  )
  {
    const auto window = CreateDummyWindow();
    ASSERT_NE(window, nullptr);
    ASSERT_TRUE(StartFixture("move main 3 6\nmove main 2 1\n"));
    platform::window::test::Tick();
    FinishPointerDispatch();
    ASSERT_EQ(result.completions, 1U);
    result = {};
    ASSERT_TRUE(StartFixture("move main 3 6\nlog unexpected progress\n"));
    SDL_SetEventEnabled(SDL_EVENT_MOUSE_MOTION, false);
    // Disabling a type flushes it. Insert a stale event after the flush.
    SDL_Event earlier{};
    earlier.type = SDL_EVENT_MOUSE_MOTION;
    earlier.motion.timestamp = 1;
    earlier.motion.windowID = primary;
    earlier.motion.x = 3;
    earlier.motion.y = 6;
    const int added = SDL_PeepEvents(&earlier, 1, SDL_ADDEVENT, 0, 0);
    platform::window::test::Tick();
    SDL_SetEventEnabled(SDL_EVENT_MOUSE_MOTION, true);
    ASSERT_EQ(added, 1);
    std::array<SDL_Event, 2> motion{};
    ASSERT_EQ(SDL_PeepEvents(motion.data(), 2, SDL_GETEVENT, SDL_EVENT_MOUSE_MOTION, SDL_EVENT_MOUSE_MOTION), 1);
    EXPECT_EQ(motion[0].motion.timestamp, earlier.motion.timestamp);
    EXPECT_EQ(motion[0].motion.windowID, earlier.motion.windowID);
    EXPECT_EQ(motion[0].motion.x, earlier.motion.x);
    EXPECT_EQ(motion[0].motion.y, earlier.motion.y);
    EXPECT_EQ(result.failure, "SDL did not queue the mouse motion");
    EXPECT_EQ(result.failures, 1U);
    EXPECT_EQ(result.completions, 0U);
    EXPECT_FALSE(result.ranLaterStep);
  }

  TEST_F(
    TestInputScriptTests,
    ClosingPressOwnerWithdrawsOnlyItsOwnUndeliveredPress
  )
  {
    auto owner = CreateDummyWindow();
    const auto focused = CreateDummyWindow("Other");
    ASSERT_NE(owner, nullptr);
    ASSERT_NE(focused, nullptr);
    ASSERT_TRUE(StartFixture("down main 10 20 left\nmove Other 31 41\nwaitlog ready\n"));
    platform::window::test::Tick();
    ASSERT_TRUE(platform::window::test::IsActive());
    EXPECT_EQ(SDL_GetMouseFocus(), owner.get());
    platform::window::test::Tick();
    ASSERT_TRUE(platform::window::test::IsActive());
    ASSERT_EQ(SDL_GetMouseFocus(), focused.get());
    owner.reset();
    // Hiding a dummy window can clear focus even if a different window had it.
    const auto* const focusAfterClose = SDL_GetMouseFocus();
    SDL_Event press{};
    ASSERT_EQ(SDL_PeepEvents(&press, 1, SDL_PEEKEVENT, SDL_EVENT_MOUSE_BUTTON_DOWN, SDL_EVENT_MOUSE_BUTTON_DOWN), 1);
    ASSERT_EQ(press.button.windowID, primary);
    press.button.windowID = SDL_GetWindowID(focused.get());
    ASSERT_EQ(SDL_PeepEvents(&press, 1, SDL_ADDEVENT, 0, 0), 1);

    platform::window::test::NoteLogLine("ready");
    platform::window::test::Tick();

    EXPECT_EQ(result.failure, "mouse window disappeared before release");
    EXPECT_EQ(result.failures, 1U);
    EXPECT_EQ(result.completions, 0U);
    EXPECT_EQ(SDL_GetMouseFocus(), focusAfterClose);
    EXPECT_EQ(SDL_GetMouseState(nullptr, nullptr) & SDL_BUTTON_LMASK, 0U);
    EXPECT_FALSE(SDL_HasEvent(SDL_EVENT_MOUSE_BUTTON_UP));
    std::array<SDL_Event, 2> presses{};
    ASSERT_EQ(
      SDL_PeepEvents(presses.data(), 2, SDL_GETEVENT, SDL_EVENT_MOUSE_BUTTON_DOWN, SDL_EVENT_MOUSE_BUTTON_DOWN), 1
    );
    EXPECT_EQ(presses[0].button.windowID, press.button.windowID);
    EXPECT_EQ(presses[0].button.timestamp, press.button.timestamp);
    EXPECT_EQ(presses[0].button.button, press.button.button);
    EXPECT_EQ(presses[0].button.x, press.button.x);
    EXPECT_EQ(presses[0].button.y, press.button.y);
  }

  TEST_F(
    TestInputScriptTests,
    CleanupMatchesTheDeviceAfterRelativeModeChanges
  )
  {
    const auto window = CreateDummyWindow();
    ASSERT_NE(window, nullptr);
    ASSERT_TRUE(StartFixture("down main 10 20 left\nwaitlog ready\n"));
    platform::window::test::Tick();
    ASSERT_TRUE(platform::window::test::IsActive());
    ASSERT_EQ(SDL_GetKeyboardFocus(), window.get());
    ASSERT_TRUE(SDL_SetWindowRelativeMouseMode(window.get(), true)) << SDL_GetError();
    platform::window::test::NoteLogLine("ready");
    platform::window::test::Tick();
    FinishPointerDispatch();
    EXPECT_EQ(result.completions, 1U) << result.failure;
    EXPECT_TRUE(SDL_GetWindowRelativeMouseMode(window.get()));
    EXPECT_EQ(SDL_GetMouseState(nullptr, nullptr) & SDL_BUTTON_LMASK, 0U);
    SDL_Event releases[2]{};
    ASSERT_EQ(SDL_PeepEvents(releases, 2, SDL_GETEVENT, SDL_EVENT_MOUSE_BUTTON_UP, SDL_EVENT_MOUSE_BUTTON_UP), 1);
    EXPECT_EQ(releases[0].button.windowID, primary);
    EXPECT_EQ(releases[0].button.button, SDL_BUTTON_LEFT);
    EXPECT_FALSE(releases[0].button.down);
  }

  TEST_F(
    TestInputScriptTests,
    ClosingPressOwnerFailsWithoutReleasingIntoAnotherWindow
  )
  {
    auto owner = CreateDummyWindow();
    const auto other = CreateDummyWindow("Other");
    ASSERT_NE(owner, nullptr);
    ASSERT_NE(other, nullptr);
    ASSERT_TRUE(StartFixture("down main 1 2 left\nwaitlog ready\n"));
    platform::window::test::Tick();
    ASSERT_TRUE(platform::window::test::IsActive());
    SDL_Event press{};
    ASSERT_EQ(SDL_PeepEvents(&press, 1, SDL_GETEVENT, SDL_EVENT_MOUSE_BUTTON_DOWN, SDL_EVENT_MOUSE_BUTTON_DOWN), 1);
    EXPECT_EQ(press.button.windowID, primary);
    owner.reset();
    platform::window::test::NoteLogLine("ready");
    platform::window::test::Tick();
    EXPECT_EQ(result.failure, "mouse window disappeared before release");
    EXPECT_EQ(result.failures, 1U);
    EXPECT_EQ(result.completions, 0U);
    EXPECT_FALSE(SDL_HasEvent(SDL_EVENT_MOUSE_BUTTON_UP));
    EXPECT_EQ(SDL_GetMouseState(nullptr, nullptr) & SDL_BUTTON_LMASK, 0U);
  }

  TEST_F(
    TestInputScriptTests,
    WheelDispatchPrecedesButtonChanges
  )
  {
    const auto window = CreateDummyWindow();
    ASSERT_NE(window, nullptr);
    for (const char* steps :
         {"wheel main 2 3 0.25\ndown main 4 5\nwait 0\nup main 4 5\n",
          "down main 4 5\nwheel main 4 5 -0.25\nup main 4 5\n",
          "down main 4 5\nwheel main 4 5 -0.25\n"}) {
      SCOPED_TRACE(steps);
      result = {};
      const bool held = std::string_view{steps}.starts_with("down");
      ASSERT_TRUE(StartFixture(steps));
      platform::window::test::Tick();
      if (held) {
        ASSERT_TRUE(SDL_HasEvent(SDL_EVENT_MOUSE_BUTTON_DOWN));
        SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
        platform::window::test::Tick();
      }
      SDL_Event wheel{};
      ASSERT_EQ(SDL_PeepEvents(&wheel, 1, SDL_GETEVENT, SDL_EVENT_MOUSE_WHEEL, SDL_EVENT_MOUSE_WHEEL), 1);
      EXPECT_EQ(wheel.wheel.y, held ? -0.25f : 0.25f);
      EXPECT_EQ(SDL_GetMouseState(nullptr, nullptr) & SDL_BUTTON_LMASK, held ? SDL_BUTTON_LMASK : 0U);
      EXPECT_FALSE(SDL_HasEvents(SDL_EVENT_MOUSE_BUTTON_DOWN, SDL_EVENT_MOUSE_BUTTON_UP));
      EXPECT_EQ(result.completions, 0U);
      platform::window::test::Tick();
      if (!held) {
        EXPECT_TRUE(SDL_HasEvent(SDL_EVENT_MOUSE_BUTTON_DOWN));
        platform::window::test::Tick();
      }
      EXPECT_TRUE(SDL_HasEvent(SDL_EVENT_MOUSE_BUTTON_UP));
      EXPECT_EQ(SDL_GetMouseState(nullptr, nullptr) & SDL_BUTTON_LMASK, 0U);
      FinishPointerDispatch();
      EXPECT_EQ(result.completions, 1U);
      EXPECT_EQ(result.failures, 0U);
      SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
    }
  }

  TEST_F(
    TestInputScriptTests,
    StoppingMidDragDoesNotSendAnotherMotion
  )
  {
    const auto window = CreateDummyWindow();
    ASSERT_NE(window, nullptr);
    unsigned moves = 0;
    SDL_SetEventFilter([](void* data, SDL_Event* event) {
      if (
        event->type == SDL_EVENT_MOUSE_MOTION && (event->motion.state & SDL_BUTTON_LMASK) != 0 &&
        ++*static_cast<unsigned*>(data) == 1
      ) {
        platform::window::test::Stop();
      }
      return true;
    }, &moves);
    ASSERT_TRUE(StartFixture("drag main 10 10 30 30 4\nlog unexpected progress\n"));
    platform::window::test::Tick();
    SDL_SetEventFilter(nullptr, nullptr);
    EXPECT_EQ(moves, 1U);
    EXPECT_EQ(result.failures, 1U);
    EXPECT_EQ(result.failure, "application closed before script completion");
    EXPECT_FALSE(result.ranLaterStep);
    EXPECT_EQ(result.completions, 0U);
    EXPECT_EQ(SDL_GetMouseState(nullptr, nullptr) & SDL_BUTTON_LMASK, 0U);
    SDL_Event up{};
    ASSERT_EQ(SDL_PeepEvents(&up, 1, SDL_GETEVENT, SDL_EVENT_MOUSE_BUTTON_UP, SDL_EVENT_MOUSE_BUTTON_UP), 1);
    EXPECT_EQ(up.button.windowID, primary);
    EXPECT_EQ(up.button.x, 15);
    EXPECT_EQ(up.button.y, 15);
  }

  TEST_F(
    TestInputScriptTests,
    AlteredButtonIsRetiredWithoutTakingAdjacentEvents
  )
  {
    const auto owner = CreateDummyWindow();
    const auto other = CreateDummyWindow("Other");
    ASSERT_NE(owner, nullptr);
    ASSERT_NE(other, nullptr);
    const auto foreign = SDL_GetWindowID(other.get());
    for (const char* steps :
         {"click main 5 6\nlog unexpected progress\n",
          "down main 5 6\nup main 5 6\nlog unexpected progress\n",
          "down main 5 6\n"}) {
      SCOPED_TRACE(steps);
      result = {};
      struct Plant
      {
        SDL_EventType target;
        SDL_WindowID foreign;
        int decoys = 0;
      } plant{
        std::string_view{steps}.starts_with("click") ? SDL_EVENT_MOUSE_BUTTON_DOWN : SDL_EVENT_MOUSE_BUTTON_UP, foreign
      };
      SDL_SetEventFilter([](void* data, SDL_Event* event) {
        auto& p = *static_cast<Plant*>(data);
        if (event->type == p.target && !p.decoys) {
          event->button.windowID = p.foreign;
          // Both decoys precede the altered insertion. One has an identical payload.
          SDL_Event earlier[]{*event, *event};
          earlier[1].button.x += 1.0f;
          p.decoys = SDL_PeepEvents(earlier, 2, SDL_ADDEVENT, 0, 0);
        }
        return true;
      }, &plant);
      ASSERT_TRUE(StartFixture(steps));
      platform::window::test::Tick();
      if (platform::window::test::IsActive()) {
        platform::window::test::Tick();
      }
      SDL_SetEventFilter(nullptr, nullptr);
      EXPECT_EQ(plant.decoys, 2);
      EXPECT_EQ(result.failures, 1U);
      EXPECT_EQ(result.completions, 0U);
      EXPECT_FALSE(result.ranLaterStep);
      EXPECT_EQ(SDL_GetMouseState(nullptr, nullptr) & SDL_BUTTON_LMASK, 0U);
      SDL_Event edge{};
      unsigned decoys = 0, downs = 0, ups = 0;
      while (SDL_PeepEvents(&edge, 1, SDL_GETEVENT, SDL_EVENT_MOUSE_BUTTON_DOWN, SDL_EVENT_MOUSE_BUTTON_UP) == 1) {
        if (edge.button.windowID == foreign) {
          EXPECT_EQ(edge.type, plant.target);
          EXPECT_EQ(edge.button.x, 5.0f + static_cast<float>(decoys));
          ++decoys;
        } else {
          EXPECT_EQ(edge.button.windowID, primary);
          edge.button.down ? ++downs : ++ups;
        }
      }
      EXPECT_EQ(decoys, 2U);
      EXPECT_EQ(downs, plant.target == SDL_EVENT_MOUSE_BUTTON_DOWN ? 0U : 1U);
      EXPECT_EQ(ups, downs);
    }
  }

  TEST_F(
    TestInputScriptTests,
    LastButtonDispatchAndCleanupPreserveTheOtherHeldButton
  )
  {
    const auto window = CreateDummyWindow();
    ASSERT_NE(window, nullptr);
    for (const char* steps : {"down main 5 6\ndown main 5 6 right\n", "down main 5 6\nclick main 5 6 right\n"}) {
      result = {};
      SCOPED_TRACE(steps);
      ASSERT_TRUE(StartFixture(steps));
      platform::window::test::Tick();
      SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
      platform::window::test::Tick();
      SDL_Event event{};
      ASSERT_EQ(SDL_PeepEvents(&event, 1, SDL_GETEVENT, SDL_EVENT_MOUSE_BUTTON_DOWN, SDL_EVENT_MOUSE_BUTTON_DOWN), 1);
      EXPECT_EQ(event.button.button, SDL_BUTTON_RIGHT);
      EXPECT_NE(SDL_GetMouseState(nullptr, nullptr) & SDL_BUTTON_LMASK, 0U);
      EXPECT_EQ(result.completions, 0U);
      SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
      platform::window::test::Tick();
      ASSERT_EQ(SDL_PeepEvents(&event, 1, SDL_GETEVENT, SDL_EVENT_MOUSE_BUTTON_UP, SDL_EVENT_MOUSE_BUTTON_UP), 1);
      EXPECT_EQ(event.button.button, SDL_BUTTON_LEFT);
      if (!std::string_view{steps}.contains("click")) {
        EXPECT_NE(SDL_GetMouseState(nullptr, nullptr) & SDL_BUTTON_RMASK, 0U);
        EXPECT_FALSE(SDL_HasEvent(SDL_EVENT_MOUSE_BUTTON_UP));
        platform::window::test::Tick();
        ASSERT_EQ(SDL_PeepEvents(&event, 1, SDL_GETEVENT, SDL_EVENT_MOUSE_BUTTON_UP, SDL_EVENT_MOUSE_BUTTON_UP), 1);
        EXPECT_EQ(event.button.button, SDL_BUTTON_RIGHT);
      }
      EXPECT_EQ(SDL_GetMouseState(nullptr, nullptr), 0U);
      FinishPointerDispatch();
      EXPECT_EQ(result.completions, 1U);
      EXPECT_EQ(result.failures, 0U);
      SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
    }
  }

  TEST_F(
    TestInputScriptTests,
    NestedSubmissionCannotStandInForARefusedNativePress
  )
  {
    const auto owner = CreateDummyWindow();
    const auto other = CreateDummyWindow("Other");
    ASSERT_NE(owner, nullptr);
    ASSERT_NE(other, nullptr);
    for (const auto destination : {primary, SDL_GetWindowID(other.get())}) {
      SCOPED_TRACE(destination);
      result = {};
      struct Copy
      {
        SDL_WindowID destination;
        bool inside = false;
        bool pushed = false;
      } copy{destination};
      SDL_SetEventFilter([](void* data, SDL_Event* event) {
        auto& state = *static_cast<Copy*>(data);
        if (event->type != SDL_EVENT_MOUSE_BUTTON_DOWN || state.inside) {
          return true;
        }
        state.inside = true;
        SDL_Event separate = *event;
        separate.button.windowID = state.destination;
        state.pushed = SDL_PushEvent(&separate);
        state.inside = false;
        return false;
      }, &copy);
      ASSERT_TRUE(StartFixture("click main 5 6\nlog unexpected progress\n"));
      platform::window::test::Tick();
      SDL_SetEventFilter(nullptr, nullptr);
      ASSERT_TRUE(copy.pushed);
      EXPECT_EQ(result.failures, 1U);
      EXPECT_EQ(result.completions, 0U);
      EXPECT_FALSE(result.ranLaterStep);
      SDL_Event edges[3]{};
      ASSERT_EQ(SDL_PeepEvents(edges, 3, SDL_GETEVENT, SDL_EVENT_MOUSE_BUTTON_DOWN, SDL_EVENT_MOUSE_BUTTON_UP), 1);
      EXPECT_EQ(edges[0].button.windowID, destination);
      EXPECT_EQ(edges[0].type, SDL_EVENT_MOUSE_BUTTON_DOWN);
      EXPECT_EQ(SDL_GetMouseState(nullptr, nullptr) & SDL_BUTTON_LMASK, 0U);
      SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
    }
  }

  TEST_F(
    TestInputScriptTests,
    ARefusedMoveCannotBorrowAnIdenticalNestedMove
  )
  {
    const auto window = CreateDummyWindow();
    ASSERT_NE(window, nullptr);
    bool copied = false;
    SDL_SetEventFilter([](void* context, SDL_Event* event) {
      auto& sent = *static_cast<bool*>(context);
      if (event->type == SDL_EVENT_MOUSE_MOTION && !sent) {
        sent = true;
        SDL_Event separate = *event;
        return !SDL_PushEvent(&separate);
      }
      return true;
    }, &copied);
    ASSERT_TRUE(StartFixture("move main 11 17\nlog unexpected progress\n"));
    platform::window::test::Tick();
    SDL_SetEventFilter(nullptr, nullptr);
    ASSERT_TRUE(copied);
    EXPECT_EQ(result.failure, "SDL did not queue the mouse motion");
    EXPECT_EQ(result.failures, 1U);
    EXPECT_EQ(result.completions, 0U);
    EXPECT_FALSE(result.ranLaterStep);
    SDL_Event moves[2]{};
    ASSERT_EQ(SDL_PeepEvents(moves, 2, SDL_GETEVENT, SDL_EVENT_MOUSE_MOTION, SDL_EVENT_MOUSE_MOTION), 1);
    EXPECT_EQ(moves[0].motion.windowID, primary);
    EXPECT_EQ(moves[0].motion.x, 11);
    EXPECT_EQ(moves[0].motion.y, 17);
  }

  TEST_F(
    TestInputScriptTests,
    MouseGestureDoesNotStartAnEmulatedTouch
  )
  {
    const auto window = CreateDummyWindow();
    ASSERT_NE(window, nullptr);
    ASSERT_TRUE(SDL_SetHintWithPriority(SDL_HINT_MOUSE_TOUCH_EVENTS, "1", SDL_HINT_OVERRIDE));
    ASSERT_TRUE(StartFixture("drag main 2 3 12 13 3\n"));
    platform::window::test::Tick();
    const bool touched = SDL_HasEvents(SDL_EVENT_FINGER_DOWN, SDL_EVENT_FINGER_CANCELED);
    SDL_ResetHint(SDL_HINT_MOUSE_TOUCH_EVENTS);
    EXPECT_FALSE(touched);
    EXPECT_EQ(result.failures, 0U) << result.failure;
    FinishPointerDispatch();
    EXPECT_EQ(result.completions, 1U);
    EXPECT_TRUE(SDL_HasEvent(SDL_EVENT_MOUSE_BUTTON_DOWN));
    EXPECT_TRUE(SDL_HasEvent(SDL_EVENT_MOUSE_BUTTON_UP));
  }

  TEST_F(
    TestInputScriptTests,
    InstallingTheMouseAdapterDoesNotReplayAFilterOrTakeWorkerInput
  )
  {
    struct Seen
    {
      int earlier = 0;
      int worker = 0;
      unsigned buttons = 0;
    } seen;
    const auto window = CreateDummyWindow();
    ASSERT_NE(window, nullptr);
    SDL_SetEventFilter([](void* data, SDL_Event* event) {
      auto& counts = *static_cast<Seen*>(data);
      if (event->type == SDL_EVENT_USER) {
        if (event->user.code == 1) {
          ++counts.earlier;
        } else if (event->user.code == 2) {
          ++counts.worker;
        }
      } else if (event->type == SDL_EVENT_MOUSE_BUTTON_DOWN || event->type == SDL_EVENT_MOUSE_BUTTON_UP) {
        ++counts.buttons;
      }
      return true;
    }, &seen);
    SDL_Event pending{};
    pending.type = SDL_EVENT_USER;
    pending.user.code = 1;
    ASSERT_TRUE(SDL_PushEvent(&pending));
    ASSERT_TRUE(StartFixture("click main 5 6\nwait 0\n"));
    platform::window::test::Tick();
    bool pushed = false;
    std::thread producer([&pushed] {
      SDL_Event event{};
      event.type = SDL_EVENT_USER;
      event.user.code = 2;
      pushed = SDL_PushEvent(&event);
    });
    producer.join();
    platform::window::test::Tick();
    SDL_SetEventFilter(nullptr, nullptr);
    EXPECT_TRUE(pushed);
    EXPECT_EQ(seen.earlier, 1);
    EXPECT_EQ(seen.worker, 1);
    EXPECT_EQ(seen.buttons, 2U);
    EXPECT_EQ(result.completions, 1U);
    EXPECT_EQ(result.failures, 0U);
    SDL_Event events[3]{};
    ASSERT_EQ(SDL_PeepEvents(events, 3, SDL_GETEVENT, SDL_EVENT_USER, SDL_EVENT_USER), 2);
    EXPECT_EQ(events[0].user.code, 1);
    EXPECT_EQ(events[1].user.code, 2);
  }

  TEST_F(
    TestInputScriptTests,
    RefusedCleanupKeepsTheUnrelatedIdenticalRelease
  )
  {
    struct Copies
    {
      int attempts = 0;
      int inserted = 0;
    } copies;
    const auto window = CreateDummyWindow();
    const auto other = CreateDummyWindow("Other");
    ASSERT_NE(window, nullptr);
    ASSERT_NE(other, nullptr);
    ASSERT_TRUE(StartFixture("down main 3 4\nmove Other 18 21\nwaitlog release\n"));
    platform::window::test::Tick();
    platform::window::test::Tick();
    SDL_SetEventFilter([](void* context, SDL_Event* event) {
      auto& state = *static_cast<Copies*>(context);
      if (event->type == SDL_EVENT_MOUSE_BUTTON_UP && ++state.attempts == 1) {
        state.inserted = SDL_PeepEvents(event, 1, SDL_ADDEVENT, 0, 0);
        return false;
      }
      return true;
    }, &copies);
    platform::window::test::NoteLogLine("release");
    platform::window::test::Tick();
    SDL_SetEventFilter(nullptr, nullptr);
    EXPECT_EQ(copies.attempts, 2);
    EXPECT_EQ(copies.inserted, 1);
    EXPECT_EQ(result.failure, "SDL did not queue a mouse cleanup release");
    EXPECT_EQ(result.completions, 0U);
    EXPECT_EQ(result.failures, 1U);
    SDL_Event events[3]{};
    ASSERT_EQ(SDL_PeepEvents(events, 3, SDL_GETEVENT, SDL_EVENT_MOUSE_BUTTON_UP, SDL_EVENT_MOUSE_BUTTON_UP), 2);
    EXPECT_EQ(events[0].button.windowID, SDL_GetWindowID(other.get()));
    EXPECT_EQ(events[0].button.x, 18);
    EXPECT_EQ(events[1].button.windowID, primary);
    EXPECT_EQ(events[1].button.x, 3);
    EXPECT_EQ(SDL_GetMouseState(nullptr, nullptr) & SDL_BUTTON_LMASK, 0U);
  }

  TEST_F(
    TestInputScriptTests,
    OnlyAScriptedHoldSuppressesAutomaticMouseCapture
  )
  {
    const auto window = CreateDummyWindow();
    ASSERT_NE(window, nullptr);
    constexpr auto hint = SDL_HINT_MOUSE_AUTO_CAPTURE;
    for (const char* original : std::array<const char*, 3>{nullptr, "true", "false"}) {
      SCOPED_TRACE(original ? original : "unset");
      ASSERT_TRUE(SDL_SetHintWithPriority(hint, original, SDL_HINT_OVERRIDE));
      ASSERT_FALSE(SDL_SetHint(hint, "1"));
      for (const bool stop : {false, true}) {
        SCOPED_TRACE(stop);
        result = {};
        ASSERT_TRUE(StartFixture("down main 9 13\nup main 9 13\n"));
        platform::window::test::Tick();
        ASSERT_TRUE(platform::window::test::IsActive()) << result.failure;
        EXPECT_FALSE(SDL_GetHintBoolean(hint, true));
        SDL_PumpEvents();
        EXPECT_NE(SDL_GetMouseState(nullptr, nullptr) & SDL_BUTTON_LMASK, 0U);
        if (stop) {
          platform::window::test::Stop();
        } else {
          platform::window::test::Tick();
          FinishPointerDispatch();
        }
        EXPECT_EQ(result.failures, stop ? 1U : 0U);
        EXPECT_EQ(result.completions, stop ? 0U : 1U);
        EXPECT_EQ(SDL_GetMouseState(nullptr, nullptr) & SDL_BUTTON_LMASK, 0U);
        EXPECT_STREQ(SDL_GetHint(hint), original);
        EXPECT_FALSE(SDL_SetHint(hint, "1"));
        SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
      }
    }
  }

  TEST_F(
    TestInputScriptTests,
    ExplicitAndImplicitButtonUpsDispatchBeforeShiftIsReleased
  )
  {
    const auto window = CreateDummyWindow();
    ASSERT_NE(window, nullptr);
    for (const char* actions : {"", "down main 9 9 right\n", "up main 8 8 left\n", "up main 8 8 left\nrelease\n"}) {
      SCOPED_TRACE(actions);
      result = {};
      const auto script = std::string{"hold shift\ndown main 8 8 left\n"} + actions;
      ASSERT_TRUE(StartFixture(script.c_str()));
      unsigned mouseUps = 0;
      unsigned keyUps = 0;
      for (unsigned i = 0; i != 6 && platform::window::test::IsActive(); ++i) {
        platform::window::test::Tick();
        SDL_Event event{};
        if (SDL_PeepEvents(&event, 1, SDL_GETEVENT, SDL_EVENT_MOUSE_BUTTON_UP, SDL_EVENT_MOUSE_BUTTON_UP) == 1) {
          EXPECT_EQ(event.button.button, mouseUps == 0 ? SDL_BUTTON_LEFT : SDL_BUTTON_RIGHT);
          ++mouseUps;
          EXPECT_TRUE(platform::window::test::IsModifierHeld(VK_SHIFT));
          EXPECT_NE(SDL_GetModState() & SDL_KMOD_SHIFT, 0);
          EXPECT_EQ(result.completions, 0U);
          EXPECT_FALSE(SDL_HasEvent(SDL_EVENT_KEY_UP));
          EXPECT_FALSE(SDL_HasEvent(SDL_EVENT_MOUSE_BUTTON_UP));
        }
        if (SDL_PeepEvents(&event, 1, SDL_GETEVENT, SDL_EVENT_KEY_UP, SDL_EVENT_KEY_UP) == 1) {
          ++keyUps;
          EXPECT_EQ(event.key.scancode, SDL_SCANCODE_LSHIFT);
          EXPECT_FALSE(SDL_HasEvent(SDL_EVENT_KEY_UP));
        }
        SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
      }
      EXPECT_EQ(mouseUps, std::string_view{actions}.starts_with("down") ? 2U : 1U);
      EXPECT_EQ(keyUps, 1U);
      EXPECT_EQ(result.completions, 1U);
      EXPECT_EQ(result.failures, 0U);
      EXPECT_FALSE(platform::window::test::IsModifierHeld(VK_SHIFT));
      EXPECT_EQ(SDL_GetModState() & SDL_KMOD_SHIFT, 0);
    }
  }

  TEST_F(
    TestInputScriptTests,
    CursorSurvivesTheLastMotionAndDoesNotAdvancePastAQueuedKey
  )
  {
    const auto main = CreateDummyWindow();
    const auto other = CreateDummyWindow("Other input fixture");
    ASSERT_NE(main, nullptr) << SDL_GetError();
    ASSERT_NE(other, nullptr) << SDL_GetError();
    // The mouse focus lands on the non-primary window, so a position read from the wrong window cannot match.
    // Origins are read back, not assumed: a driver that keeps 0,0 or unit density still yields the exact expectation.
    (void)SDL_SetWindowPosition(main.get(), 11, 17);
    (void)SDL_SetWindowPosition(other.get(), 37, 41);
    int windowX = 0;
    int windowY = 0;
    ASSERT_TRUE(SDL_GetWindowPosition(other.get(), &windowX, &windowY)) << SDL_GetError();
    const float density = SDL_GetWindowPixelDensity(other.get());
    ASSERT_GT(density, 0.0f);
    ASSERT_TRUE(StartFixture("key A\nmove Other +23.0 4.1e1\n"));
    platform::window::test::Tick();
    EXPECT_TRUE(SDL_HasEvent(SDL_EVENT_KEY_DOWN));
    // Sentinels expose a getter that returns true, or false, without writing its outputs.
    int x = -777;
    int y = -888;
    EXPECT_FALSE(platform::window::test::GetScriptMouseScreenPosition(x, y));
    EXPECT_EQ(x, -777);
    EXPECT_EQ(y, -888);
    EXPECT_FALSE(SDL_HasEvent(SDL_EVENT_MOUSE_MOTION));
    EXPECT_EQ(result.completions, 0U);
    EXPECT_EQ(result.failures, 0U);
    EXPECT_TRUE(result.failure.empty());
    SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
    platform::window::test::Tick();
    ASSERT_TRUE(SDL_HasEvent(SDL_EVENT_MOUSE_MOTION));
    EXPECT_EQ(SDL_GetMouseFocus(), other.get());
    float mouseX = 0.0f;
    float mouseY = 0.0f;
    (void)SDL_GetMouseState(&mouseX, &mouseY);
    const int expectedX = static_cast<int>((static_cast<float>(windowX) + mouseX) * density);
    const int expectedY = static_cast<int>((static_cast<float>(windowY) + mouseY) * density);
    ASSERT_NE(expectedX, expectedY);
    x = -777;
    y = -888;
    ASSERT_TRUE(platform::window::test::GetScriptMouseScreenPosition(x, y));
    EXPECT_EQ(x, expectedX);
    EXPECT_EQ(y, expectedY);
    SDL_Event motion{};
    ASSERT_EQ(SDL_PeepEvents(&motion, 1, SDL_GETEVENT, SDL_EVENT_MOUSE_MOTION, SDL_EVENT_MOUSE_MOTION), 1);
    EXPECT_EQ(motion.motion.windowID, SDL_GetWindowID(other.get()));
    EXPECT_FLOAT_EQ(motion.motion.x, 23.0f / density);
    EXPECT_FLOAT_EQ(motion.motion.y, 41.0f / density);
    EXPECT_EQ(result.completions, 0U);
    EXPECT_EQ(result.failures, 0U);
    EXPECT_TRUE(result.failure.empty());
    SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
    platform::window::test::Tick();
    x = -777;
    y = -888;
    EXPECT_FALSE(platform::window::test::GetScriptMouseScreenPosition(x, y));
    EXPECT_EQ(x, -777);
    EXPECT_EQ(y, -888);
    EXPECT_EQ(result.completions, 1U);
  }

  TEST_F(
    TestInputScriptTests,
    ScriptCursorKeepsItsAcceptedPositionThroughExternalMotionFocusLossAndWindowMotion
  )
  {
    auto main = CreateDummyWindow();
    const auto other = CreateDummyWindow("Other input fixture");
    ASSERT_NE(main, nullptr) << SDL_GetError();
    ASSERT_NE(other, nullptr) << SDL_GetError();
    // Origins and densities are read back, not assumed: a driver that keeps 0,0 or unit density
    // still yields the exact expectation, as in CursorSurvivesTheLastMotionAndDoesNotAdvancePastAQueuedKey.
    (void)SDL_SetWindowPosition(main.get(), 11, 17);
    (void)SDL_SetWindowPosition(other.get(), 37, 41);
    int ownerX = 0;
    int ownerY = 0;
    ASSERT_TRUE(SDL_GetWindowPosition(main.get(), &ownerX, &ownerY)) << SDL_GetError();
    const float ownerDensity = SDL_GetWindowPixelDensity(main.get());
    ASSERT_GT(ownerDensity, 0.0f);
    const SDL_WindowID ownerID = SDL_GetWindowID(main.get());
    ASSERT_TRUE(StartFixture("move main 23 41\nwaitlog hold\n"));
    platform::window::test::Tick();
    ASSERT_TRUE(platform::window::test::IsActive()) << result.failure;
    const int acceptedX = static_cast<int>((static_cast<float>(ownerX) + 23.0f / ownerDensity) * ownerDensity);
    const int acceptedY = static_cast<int>((static_cast<float>(ownerY) + 41.0f / ownerDensity) * ownerDensity);
    int x = -777;
    int y = -888;
    ASSERT_TRUE(platform::window::test::GetScriptMouseScreenPosition(x, y));
    EXPECT_EQ(x, acceptedX);
    EXPECT_EQ(y, acceptedY);
    SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);

    // External motion control: the device really moves to the other window and takes its focus.
    // The old getter read that live focus and state, so it would report the other window here.
    SDL_SendMouseMotion(0, other.get(), 0, false, 3.0f, 5.0f);
    ASSERT_EQ(SDL_GetMouseFocus(), other.get());
    float liveX = 0.0f;
    float liveY = 0.0f;
    (void)SDL_GetMouseState(&liveX, &liveY);
    EXPECT_EQ(liveX, 3.0f);
    EXPECT_EQ(liveY, 5.0f);
    EXPECT_NE(liveX, 23.0f / ownerDensity);
    EXPECT_NE(liveY, 41.0f / ownerDensity);
    x = -777;
    y = -888;
    ASSERT_TRUE(platform::window::test::GetScriptMouseScreenPosition(x, y));
    EXPECT_EQ(x, acceptedX);
    EXPECT_EQ(y, acceptedY);

    // Focus-loss control: no window holds the mouse. The old getter answered false here and its
    // caller fell back to the desktop cursor.
    SDL_SetMouseFocus(nullptr);
    ASSERT_EQ(SDL_GetMouseFocus(), nullptr);
    x = -777;
    y = -888;
    ASSERT_TRUE(platform::window::test::GetScriptMouseScreenPosition(x, y));
    EXPECT_EQ(x, acceptedX);
    EXPECT_EQ(y, acceptedY);

    // Window motion: the accepted points stay, the owner's conversion moves with the window.
    // The new origin is read back because a driver may refuse to move a dummy window.
    (void)SDL_SetWindowPosition(main.get(), ownerX + 19, ownerY + 23);
    int movedX = 0;
    int movedY = 0;
    ASSERT_TRUE(SDL_GetWindowPosition(main.get(), &movedX, &movedY)) << SDL_GetError();
    const int settledX = static_cast<int>((static_cast<float>(movedX) + 23.0f / ownerDensity) * ownerDensity);
    const int settledY = static_cast<int>((static_cast<float>(movedY) + 41.0f / ownerDensity) * ownerDensity);
    x = -777;
    y = -888;
    ASSERT_TRUE(platform::window::test::GetScriptMouseScreenPosition(x, y));
    EXPECT_EQ(x, settledX);
    EXPECT_EQ(y, settledY);

    // Vanished owner: the id no longer resolves, so the getter answers false and writes nothing
    // instead of dereferencing a destroyed window or inventing a conversion.
    main.reset();
    ASSERT_EQ(SDL_GetWindowFromID(ownerID), nullptr);
    x = -777;
    y = -888;
    EXPECT_FALSE(platform::window::test::GetScriptMouseScreenPosition(x, y));
    EXPECT_EQ(x, -777);
    EXPECT_EQ(y, -888);

    // Normal cleanup: completing the script clears the accepted cursor and its owner.
    SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
    platform::window::test::NoteLogLine("hold");
    platform::window::test::Tick();
    EXPECT_EQ(result.completions, 1U) << result.failure;
    EXPECT_FALSE(platform::window::test::IsActive());
    x = -777;
    y = -888;
    EXPECT_FALSE(platform::window::test::GetScriptMouseScreenPosition(x, y));
    EXPECT_EQ(x, -777);
    EXPECT_EQ(y, -888);

    // Restart: a new script's accepted motion replaces the cleared owner and position.
    int otherX = 0;
    int otherY = 0;
    ASSERT_TRUE(SDL_GetWindowPosition(other.get(), &otherX, &otherY)) << SDL_GetError();
    const float otherDensity = SDL_GetWindowPixelDensity(other.get());
    ASSERT_GT(otherDensity, 0.0f);
    ASSERT_TRUE(StartFixture("move Other 10 20\nwaitlog again\n"));
    platform::window::test::Tick();
    ASSERT_TRUE(platform::window::test::IsActive()) << result.failure;
    const int restartedX = static_cast<int>((static_cast<float>(otherX) + 10.0f / otherDensity) * otherDensity);
    const int restartedY = static_cast<int>((static_cast<float>(otherY) + 20.0f / otherDensity) * otherDensity);
    x = -777;
    y = -888;
    ASSERT_TRUE(platform::window::test::GetScriptMouseScreenPosition(x, y));
    EXPECT_EQ(x, restartedX);
    EXPECT_EQ(y, restartedY);
    SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
    EXPECT_EQ(result.completions, 1U);
    platform::window::test::NoteLogLine("again");
    platform::window::test::Tick();
    EXPECT_FALSE(platform::window::test::IsActive());
    EXPECT_EQ(result.failures, 0U);
    EXPECT_EQ(result.completions, 2U) << result.failure;
    x = -777;
    y = -888;
    EXPECT_FALSE(platform::window::test::GetScriptMouseScreenPosition(x, y));
    EXPECT_EQ(x, -777);
    EXPECT_EQ(y, -888);
  }
} // namespace scripted_input
