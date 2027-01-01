// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "ScriptFixture.h"

namespace scripted_input
{
  TEST_F(
    TestInputScriptTests,
    CloseAllowsDispatchBeforeTheNextTargetIsResolved
  )
  {
    auto main = CreateDummyWindow();
    ASSERT_NE(main, nullptr);
    ASSERT_TRUE(StartFixture("close main\nkey @main A\nlog unexpected progress\n"));
    platform::window::test::Tick();
    EXPECT_TRUE(platform::window::test::IsActive());
    EXPECT_FALSE(SDL_HasEvent(SDL_EVENT_KEY_DOWN));
    ASSERT_TRUE(SDL_HasEvent(SDL_EVENT_WINDOW_CLOSE_REQUESTED));
    main.reset();
    platform::window::test::Tick();
    EXPECT_EQ(result.failures, 1U);
    EXPECT_EQ(result.completions, 0U);
    EXPECT_FALSE(result.ranLaterStep);
  }

  TEST_F(
    TestInputScriptTests,
    MissingExplicitTargetStopsBeforeSubmission
  )
  {
    constexpr const char* fixtures[] = {
      "click nonexistent-input-test-window 10 20\nlog unexpected progress\n",
      "wheel nonexistent-input-test-window 10 20 1\nlog unexpected progress\n",
      "key @nonexistent-input-test-window A\nlog unexpected progress\n",
      "text @nonexistent-input-test-window example\nlog unexpected progress\n",
      "close nonexistent-input-test-window\nlog unexpected progress\n",
    };
    for (const char* const fixture : fixtures) {
      SCOPED_TRACE(fixture);
      result = {};
      ASSERT_TRUE(StartFixture(fixture));
      platform::window::test::Tick();

      EXPECT_FALSE(platform::window::test::IsActive());
      EXPECT_EQ(result.failures, 1U);
      EXPECT_EQ(result.completions, 0U);
      EXPECT_TRUE(result.identifiedMissingWindow);
      EXPECT_FALSE(result.ranLaterStep);
      EXPECT_FALSE(SDL_HasEvents(SDL_EVENT_MOUSE_MOTION, SDL_EVENT_MOUSE_WHEEL));
      EXPECT_FALSE(SDL_HasEvents(SDL_EVENT_KEY_DOWN, SDL_EVENT_TEXT_INPUT));
      EXPECT_FALSE(SDL_HasEvent(SDL_EVENT_WINDOW_CLOSE_REQUESTED));
    }
  }

  TEST_F(
    TestInputScriptTests,
    KeyTextAndHoldCannotSubmitWithoutAWindow
  )
  {
    for (const char* const fixture : {"key A\n", "text example\n", "hold shift\n"}) {
      SCOPED_TRACE(fixture);
      result = {};
      ASSERT_TRUE(StartFixture(fixture));
      platform::window::test::Tick();
      EXPECT_FALSE(platform::window::test::IsActive());
      EXPECT_EQ(result.failures, 1U);
      EXPECT_EQ(result.completions, 0U);
      EXPECT_TRUE(result.identifiedMissingFocus);
      EXPECT_FALSE(SDL_HasEvents(SDL_EVENT_KEY_DOWN, SDL_EVENT_TEXT_INPUT));
    }
  }

  TEST_F(
    TestInputScriptTests,
    AmbiguousTitleFailsAndAnExactTitleTakesPrecedence
  )
  {
    const auto longer = CreateDummyWindow("Probe window extended");
    const auto exact = CreateDummyWindow("Probe window");
    ASSERT_NE(longer, nullptr) << SDL_GetError();
    ASSERT_NE(exact, nullptr) << SDL_GetError();
    ASSERT_TRUE(StartFixture("key @Probe A\n"));
    platform::window::test::Tick();
    EXPECT_EQ(result.failures, 1U);
    EXPECT_EQ(result.completions, 0U);
    EXPECT_EQ(result.failure, "ambiguous target window");
    EXPECT_FALSE(result.identifiedMissingWindow);
    EXPECT_FALSE(SDL_HasEvent(SDL_EVENT_KEY_DOWN));

    result = {};
    ASSERT_TRUE(StartFixture("key @Probe_window A\n"));
    platform::window::test::Tick();
    EXPECT_TRUE(platform::window::test::IsActive());
    EXPECT_EQ(result.completions, 0U);
    EXPECT_EQ(result.failures, 0U);
    platform::window::test::Tick();
    EXPECT_EQ(result.completions, 1U);
    SDL_Event key{};
    ASSERT_EQ(SDL_PeepEvents(&key, 1, SDL_GETEVENT, SDL_EVENT_KEY_DOWN, SDL_EVENT_KEY_DOWN), 1);
    EXPECT_EQ(key.key.windowID, SDL_GetWindowID(exact.get()));
  }

  TEST_F(
    TestInputScriptTests,
    HiddenWindowRefusesInputButAcceptsClose
  )
  {
    const auto window = CreateDummyWindow();
    ASSERT_NE(window, nullptr) << SDL_GetError();
    ASSERT_TRUE(SDL_HideWindow(window.get())) << SDL_GetError();
    ASSERT_TRUE(StartFixture("text @main example\n"));
    platform::window::test::Tick();
    EXPECT_EQ(result.failures, 1U);
    EXPECT_FALSE(SDL_HasEvent(SDL_EVENT_TEXT_INPUT));

    result = {};
    ASSERT_TRUE(StartFixture("close main\n"));
    platform::window::test::Tick();
    EXPECT_EQ(result.completions, 1U);
    EXPECT_TRUE(SDL_HasEvent(SDL_EVENT_WINDOW_CLOSE_REQUESTED));
  }

  TEST_F(
    TestInputScriptTests,
    MainWindowUsesItsOwnerWhenASecondDisplayHasTheOriginalTitle
  )
  {
    const auto main = CreateDummyWindow("Forged Alliance [Vulkan]");
    const auto secondary = CreateDummyWindow("Forged Alliance");
    ASSERT_NE(main, nullptr);
    ASSERT_NE(secondary, nullptr);
    ASSERT_TRUE(StartFixture("key @main A\n"));
    platform::window::test::Tick();
    EXPECT_TRUE(platform::window::test::IsActive());
    EXPECT_EQ(result.completions, 0U);
    EXPECT_EQ(result.failures, 0U);
    platform::window::test::Tick();
    SDL_Event key{};
    ASSERT_EQ(SDL_PeepEvents(&key, 1, SDL_GETEVENT, SDL_EVENT_KEY_DOWN, SDL_EVENT_KEY_DOWN), 1);
    EXPECT_EQ(key.key.windowID, SDL_GetWindowID(main.get()));
    EXPECT_EQ(result.completions, 1U);
  }

  TEST_F(
    TestInputScriptTests,
    ViewTargetsItsOwnerOrTheSharedParentAndNeverAnUnrelatedChild
  )
  {
    const auto parent = CreateDummyWindow("Main");
    auto view = CreateDummyWindow("Viewport");
    const auto other = CreateDummyWindow("Viewport");
    ASSERT_NE(parent, nullptr);
    ASSERT_NE(view, nullptr);
    ASSERT_NE(other, nullptr);
    for (const auto id : {SDL_WindowID{0}, SDL_GetWindowID(view.get())}) {
      result = {};
      viewport = id;
      ASSERT_TRUE(StartFixture("key @view A\n"));
      platform::window::test::Tick();
      EXPECT_TRUE(platform::window::test::IsActive());
      EXPECT_EQ(result.completions, 0U);
      EXPECT_EQ(result.failures, 0U);
      platform::window::test::Tick();
      ASSERT_EQ(result.completions, 1U) << result.failure;
      SDL_Event key{};
      ASSERT_EQ(SDL_PeepEvents(&key, 1, SDL_GETEVENT, SDL_EVENT_KEY_DOWN, SDL_EVENT_KEY_DOWN), 1);
      EXPECT_EQ(key.key.windowID, id == 0 ? primary : id);
    }

    result = {};
    ASSERT_TRUE(StartFixture("key @view A\nlog unexpected progress\n"));
    view.reset();
    viewport = SDL_GetWindowID(other.get());
    platform::window::test::Tick();
    EXPECT_EQ(result.failures, 1U);
    EXPECT_EQ(result.completions, 0U);
    EXPECT_TRUE(result.failure.starts_with("missing window 'view'"));
    EXPECT_FALSE(result.ranLaterStep);
    EXPECT_FALSE(SDL_HasEvent(SDL_EVENT_KEY_DOWN));
  }

  TEST_F(
    TestInputScriptTests,
    TwoWindowsWithTheSameExactTitleAreAmbiguous
  )
  {
    const auto first = CreateDummyWindow("Duplicate window");
    const auto second = CreateDummyWindow("Duplicate window");
    ASSERT_NE(first, nullptr) << SDL_GetError();
    ASSERT_NE(second, nullptr) << SDL_GetError();
    ASSERT_TRUE(StartFixture("key @Duplicate_window A\nlog unexpected progress\n"));
    platform::window::test::Tick();
    platform::window::test::Tick();
    EXPECT_FALSE(platform::window::test::IsActive());
    EXPECT_EQ(result.failures, 1U);
    EXPECT_EQ(result.completions, 0U);
    EXPECT_EQ(result.failure, "ambiguous target window");
    EXPECT_FALSE(result.ranLaterStep);
    EXPECT_FALSE(SDL_HasEvents(SDL_EVENT_KEY_DOWN, SDL_EVENT_KEY_UP));
  }

  TEST_F(
    TestInputScriptTests,
    EmptyExplicitKeyTargetFailsWithoutUsingFocus
  )
  {
    const auto window = CreateDummyWindow();
    ASSERT_NE(window, nullptr) << SDL_GetError();
    ASSERT_TRUE(StartFixture("key @ A\nlog unexpected progress\n"));
    platform::window::test::Tick();
    platform::window::test::Tick();
    EXPECT_FALSE(platform::window::test::IsActive());
    EXPECT_EQ(result.failures, 1U);
    EXPECT_EQ(result.completions, 0U);
    EXPECT_TRUE(result.failure.starts_with("missing window '' at step 1 ("));
    EXPECT_FALSE(result.ranLaterStep);
    EXPECT_FALSE(SDL_HasEvents(SDL_EVENT_KEY_DOWN, SDL_EVENT_KEY_UP));
  }

  TEST_F(
    TestInputScriptTests,
    HiddenExplicitKeyTargetFailsButCloseStillWorks
  )
  {
    const auto window = CreateDummyWindow();
    ASSERT_NE(window, nullptr) << SDL_GetError();
    ASSERT_TRUE(SDL_HideWindow(window.get())) << SDL_GetError();
    ASSERT_TRUE(StartFixture("key @main A\nlog unexpected progress\n"));
    platform::window::test::Tick();
    platform::window::test::Tick();
    EXPECT_FALSE(platform::window::test::IsActive());
    EXPECT_EQ(result.failures, 1U);
    EXPECT_EQ(result.completions, 0U);
    EXPECT_EQ(result.failure, "target window is hidden");
    EXPECT_FALSE(result.ranLaterStep);
    EXPECT_FALSE(SDL_HasEvents(SDL_EVENT_KEY_DOWN, SDL_EVENT_KEY_UP));

    result = {};
    ASSERT_TRUE(StartFixture("close main\n"));
    platform::window::test::Tick();
    EXPECT_EQ(result.failures, 0U);
    EXPECT_EQ(result.completions, 1U);
    EXPECT_TRUE(SDL_HasEvent(SDL_EVENT_WINDOW_CLOSE_REQUESTED));
  }

  TEST_F(
    TestInputScriptTests,
    CloseArmsOneWaitBeforeDispatchAndStillRequiresAdmission
  )
  {
    const auto main = CreateDummyWindow();
    ASSERT_NE(main, nullptr);
    for (const bool accept : {false, true}) {
      SCOPED_TRACE(accept);
      result = {};
      bool admit = accept;
      SDL_SetEventFilter([](void* context, SDL_Event* event) {
        if (event->type != SDL_EVENT_WINDOW_CLOSE_REQUESTED) {
          return true;
        }
        EXPECT_EQ(result.tracedWaits, 1U);
        EXPECT_EQ(event->window.windowID, primary);
        platform::window::test::NoteLogLine("ready");
        return *static_cast<bool*>(context);
      }, &admit);
      ASSERT_TRUE(StartFixture("close main\nwaitlog ready\nlog unexpected progress\n"));
      platform::window::test::Tick();
      SDL_SetEventFilter(nullptr, nullptr);
      EXPECT_EQ(SDL_HasEvent(SDL_EVENT_WINDOW_CLOSE_REQUESTED), accept);
      EXPECT_EQ(result.completions, 0U);
      EXPECT_FALSE(result.ranLaterStep);
      SDL_FlushEvent(SDL_EVENT_WINDOW_CLOSE_REQUESTED);
      platform::window::test::Tick();
      EXPECT_EQ(result.tracedWaits, 1U);
      EXPECT_EQ(result.ranLaterStep, accept);
      EXPECT_EQ(result.completions, accept ? 1U : 0U);
      EXPECT_EQ(result.failures, accept ? 0U : 1U);
      if (!accept) {
        EXPECT_TRUE(result.failure.starts_with("SDL queue accepted 0, rejected 1, first rejection at step 1"));
      }
    }
  }

  TEST_F(
    TestInputScriptTests,
    CloseRequiresAValidWaitAndDoesNotSatisfyItByItself
  )
  {
    const auto main = CreateDummyWindow();
    ASSERT_NE(main, nullptr);
    ASSERT_TRUE(StartFixture("close main\nwaitlog\n"));
    platform::window::test::Tick();
    EXPECT_EQ(result.failure, "waitlog requires a marker");
    EXPECT_FALSE(SDL_HasEvent(SDL_EVENT_WINDOW_CLOSE_REQUESTED));
    EXPECT_EQ(result.completions, 0U);
    result = {};
    ASSERT_TRUE(StartFixture("close main\nwaitlog ready\n"));
    platform::window::test::Tick();
    EXPECT_TRUE(SDL_HasEvent(SDL_EVENT_WINDOW_CLOSE_REQUESTED));
    ASSERT_TRUE(platform::window::test::IsActive());
    platform::window::test::Tick();
    EXPECT_TRUE(platform::window::test::IsActive());
    EXPECT_EQ(result.completions, 0U);
    EXPECT_EQ(result.failures, 0U);
    ExpireWait();
    EXPECT_EQ(result.failure, "required log marker did not arrive");
    EXPECT_EQ(result.tracedWaits, 1U);
    EXPECT_EQ(result.completions, 0U);
  }

  TEST_F(
    TestInputScriptTests,
    CloseMainFinalWaitlogArrivedBeforeStopCompletesWithoutAnotherTick
  )
  {
    const auto main = CreateDummyWindow();
    ASSERT_NE(main, nullptr);
    ASSERT_TRUE(StartFixture("close main\nwaitlog ready\n"));
    platform::window::test::Tick();
    ASSERT_TRUE(platform::window::test::IsActive());
    EXPECT_TRUE(SDL_HasEvent(SDL_EVENT_WINDOW_CLOSE_REQUESTED));
    EXPECT_EQ(result.completions, 0U);
    platform::window::test::NoteLogLine("ready");
    platform::window::test::Stop();
    EXPECT_FALSE(platform::window::test::IsActive());
    EXPECT_EQ(result.completions, 1U);
    EXPECT_EQ(result.failures, 0U);
    platform::window::test::Stop();
    EXPECT_EQ(result.completions, 1U);
    EXPECT_EQ(result.failures, 0U);
  }

  TEST_F(
    TestInputScriptTests,
    StopDoesNotCompleteCloseMainWaitWithoutTheFinalMarkerOrWithWorkOutstanding
  )
  {
    const auto main = CreateDummyWindow();
    ASSERT_NE(main, nullptr);
    constexpr struct
    {
      const char* script;
      unsigned ticks;
      bool noteMarker;
    } fixtures[] = {
      {"close main\nwaitlog ready\n", 1, false},
      {"close main\nwaitlog ready\nlog later\n", 1, true},
      {"close main\nwait 0\nwaitlog ready\n", 3, true},
      {"waitlog ready\n", 1, true},
      {"down main 10 20 left\nclose main\nwaitlog ready\n", 2, true},
      {"hold ctrl\nclose main\nwaitlog ready\n", 2, true},
    };
    for (const auto& fixture : fixtures) {
      SCOPED_TRACE(fixture.script);
      result = {};
      ASSERT_TRUE(StartFixture(fixture.script));
      for (unsigned tick = 0; tick < fixture.ticks; ++tick) {
        platform::window::test::Tick();
      }
      ASSERT_TRUE(platform::window::test::IsActive());
      if (fixture.noteMarker) {
        platform::window::test::NoteLogLine("ready");
      }
      platform::window::test::Stop();
      EXPECT_FALSE(platform::window::test::IsActive());
      EXPECT_EQ(result.completions, 0U);
      EXPECT_EQ(result.failures, 1U);
      EXPECT_EQ(result.failure, "application closed before script completion");
    }
  }

  TEST_F(
    TestInputScriptTests,
    StopDuringTheCloseCallbackOrACommandDoesNotCompleteTheFinalWait
  )
  {
    const auto main = CreateDummyWindow();
    ASSERT_NE(main, nullptr);
    SDL_SetEventFilter([](void*, SDL_Event* event) {
      if (event->type != SDL_EVENT_WINDOW_CLOSE_REQUESTED) {
        return true;
      }
      platform::window::test::NoteLogLine("ready");
      platform::window::test::Stop();
      return true;
    }, nullptr);
    ASSERT_TRUE(StartFixture("close main\nwaitlog ready\n"));
    platform::window::test::Tick();
    SDL_SetEventFilter(nullptr, nullptr);
    EXPECT_FALSE(platform::window::test::IsActive());
    EXPECT_EQ(result.completions, 0U);
    EXPECT_EQ(result.failures, 1U);
    EXPECT_EQ(result.failure, "application closed before script completion");

    result = {};
    ASSERT_TRUE(StartFixture("con shutdown\nwaitlog ready\n", [](const char* command) {
      EXPECT_STREQ(command, "shutdown");
      platform::window::test::NoteLogLine("ready");
      platform::window::test::Stop();
      return true;
    }));
    platform::window::test::Tick();
    EXPECT_FALSE(platform::window::test::IsActive());
    EXPECT_EQ(result.completions, 0U);
    EXPECT_EQ(result.failures, 1U);
    EXPECT_EQ(result.failure, "application closed before script completion");
  }

  TEST_F(
    TestInputScriptTests,
    MarkerArrivingAfterTheWaitDeadlineDoesNotCompleteAtStop
  )
  {
    const auto main = CreateDummyWindow();
    ASSERT_NE(main, nullptr);
    static std::uint64_t fakeNow;
    fakeNow = 1000ULL;
    ASSERT_TRUE(StartFixture("close main\nwaitlog ready\n"));
    platform::window::test::Tick([]() noexcept {
      return fakeNow;
    });
    ASSERT_TRUE(platform::window::test::IsActive());
    // The wait deadline is 1000 + 120000 ms; a marker at 121001 ms is past it.
    fakeNow = 121001ULL;
    platform::window::test::NoteLogLine("ready");
    platform::window::test::Stop();
    EXPECT_FALSE(platform::window::test::IsActive());
    EXPECT_EQ(result.completions, 0U);
    EXPECT_EQ(result.failures, 1U);
    EXPECT_EQ(result.failure, "application closed before script completion");
    platform::window::test::Stop();
    EXPECT_EQ(result.completions, 0U);
    EXPECT_EQ(result.failures, 1U);
  }
} // namespace scripted_input
