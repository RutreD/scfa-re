// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "ScriptFixture.h"

#include "scfa/core/utils/Logging.h"

#include <cstdarg>
#include <cstdio>
#include <array>
#include <atomic>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <utility>

namespace scripted_input
{
  ScriptResult result;
  SDL_WindowID primary = 0;
  SDL_WindowID viewport = 0;

  void RecordLine(
    const char* const format,
    va_list args
  )
  {
    std::array<char, 512> buffer{};
    std::vsnprintf(buffer.data(), buffer.size(), format, args);
    const std::string_view line{buffer.data()};
    result.tracedWaits += line == "TESTINPUT 2: waitlog ready";
    result.privateClipboardNotices += line == "TESTINPUT: in-game copy and paste are private until application exit";
    result.failures += line.starts_with("TESTINPUT: failed:");
    if (line.starts_with("TESTINPUT: failed: ")) {
      result.failure = line.substr(std::string_view{"TESTINPUT: failed: "}.size());
    }
    if (line.starts_with("TESTINPUT frames ")) {
      result.frames = line;
    }
    if (line.starts_with("TESTINPUT clip: ")) {
      result.clipboard = line;
    }
    result.completions += line == "TESTINPUT: done";
    result.ranLaterStep |= line == "TESTINPUT note: unexpected progress";
    result.identifiedMissingWindow |=
      line.starts_with("TESTINPUT: failed: missing window 'nonexistent-input-test-window' at step 1 (");
    result.identifiedMissingFocus |= line == "TESTINPUT: failed: no keyboard focus or main window";
    result.missingMouseCleanup |= line.starts_with("TESTINPUT: SDL did not queue a cleanup release");
    result.rejectedMouseRelease |= line == "TESTINPUT: failed: SDL did not queue the mouse release";
    result.rejectedMousePress |= line == "TESTINPUT: failed: SDL did not queue the mouse press";
  }

  bool SDLCALL RejectRelease(
    void*,
    SDL_Event* const event
  )
  {
    return event->type != SDL_EVENT_KEY_UP;
  }

  void ExpireWait()
  {
    platform::window::test::Tick([]() noexcept {
      return std::numeric_limits<std::uint64_t>::max();
    });
  }

  bool Pump(
    const char* const command
  )
  {
    EXPECT_STREQ(command, "pump");
    ++result.resumeCommands;
    EXPECT_TRUE(platform::window::test::IsActive());
    EXPECT_EQ(result.failures, 0U);
    platform::window::test::TickWhilePaused();
    EXPECT_FALSE(platform::window::test::IsActive());
    EXPECT_EQ(result.failures, 1U);
    EXPECT_TRUE(result.failure.starts_with("SDL queue accepted 1, rejected 2, first rejection at step 2,"));
    return true;
  }

  bool StartFixture(
    const char* const text,
    const platform::window::test::CommandRunner command
  )
  {
    std::istringstream script{text};
    const platform::window::test::ScriptWindows windows{
      primary ? SDL_GetWindowFromID(primary) : nullptr, viewport ? SDL_GetWindowFromID(viewport) : nullptr
    };
    return platform::window::test::Start(script, "headless script fixture", command, windows);
  }

  DummyWindow CreateDummyWindow(
    const char* const title
  )
  {
    if (
      !SDL_SetHintWithPriority(SDL_HINT_VIDEO_DRIVER, "dummy", SDL_HINT_OVERRIDE) || !SDL_InitSubSystem(SDL_INIT_VIDEO)
    ) {
      return {nullptr, SDL_DestroyWindow};
    }
    const char* const driver = SDL_GetCurrentVideoDriver();
    if (driver == nullptr || std::string_view{driver} != "dummy") {
      return {nullptr, SDL_DestroyWindow};
    }
    SDL_Window* const window = SDL_CreateWindow(title, 64, 64, 0);
    if (window && !primary) {
      primary = SDL_GetWindowID(window);
    }
    return {window, SDL_DestroyWindow};
  }

  TEST_F(
    TestInputScriptTests,
    ReentrantPumpReportsRejectedReleaseOnceAndStopsTheScript
  )
  {
    const auto window = CreateDummyWindow();
    ASSERT_NE(window, nullptr) << SDL_GetError();
    SDL_SetEventFilter(RejectRelease, nullptr);
    ASSERT_TRUE(StartFixture("con pump\nkey A\nlog unexpected progress\n", Pump));
    platform::window::test::Tick();
    EXPECT_EQ(result.resumeCommands, 1U);

    EXPECT_FALSE(platform::window::test::IsActive());
    EXPECT_EQ(result.failures, 1U);
    EXPECT_EQ(result.completions, 0U);
    EXPECT_FALSE(result.ranLaterStep);
    EXPECT_FALSE(SDL_HasEvent(SDL_EVENT_KEY_DOWN));
    EXPECT_FALSE(SDL_HasEvent(SDL_EVENT_KEY_UP));
  }

  TEST_F(
    TestInputScriptTests,
    ExpiredLogWaitCannotReportSuccess
  )
  {
    ASSERT_TRUE(StartFixture("pick sample\nwaitlog required-marker\nlog unexpected progress\n"));
    platform::window::test::Tick();
    ASSERT_TRUE(platform::window::test::IsActive());
    ExpireWait();

    EXPECT_FALSE(platform::window::test::IsActive());
    EXPECT_EQ(result.failures, 1U);
    EXPECT_EQ(result.completions, 0U);
    EXPECT_FALSE(result.ranLaterStep);
    EXPECT_FALSE(platform::window::test::TakeFolderPickAnswer());
  }

  TEST_F(
    TestInputScriptTests,
    UnknownAndMalformedStepsFailBeforeTheNextStep
  )
  {
    const auto window = CreateDummyWindow();
    ASSERT_NE(window, nullptr) << SDL_GetError();
    for (const char* const fixture :
         {"clik main 10 10\nlog unexpected progress\n",
          "key @main\nlog unexpected progress\n",
          "key @main 0x41bad\nlog unexpected progress\n",
          "key @main 0xff\nlog unexpected progress\n",
          "key @main A alt typo\nlog unexpected progress\n",
          "hold shift typo\nlog unexpected progress\n",
          "click main 5 nope\nlog unexpected progress\n",
          "click main 5 9 nope\nlog unexpected progress\n",
          "up main 5 9\nlog unexpected progress\n",
          "frames bad 0\nlog unexpected progress\n",
          "wait -1\nlog unexpected progress\n",
          "con command-without-runner\nlog unexpected progress\n"}) {
      SCOPED_TRACE(fixture);
      result = {};
      ASSERT_TRUE(StartFixture(fixture));
      platform::window::test::Tick();
      EXPECT_EQ(result.failures, 1U);
      EXPECT_EQ(result.completions, 0U);
      EXPECT_FALSE(result.ranLaterStep);
      EXPECT_FALSE(SDL_HasEvents(SDL_EVENT_KEY_DOWN, SDL_EVENT_KEY_UP));
      EXPECT_FALSE(SDL_HasEvents(SDL_EVENT_MOUSE_MOTION, SDL_EVENT_MOUSE_WHEEL));
    }
  }

  TEST_F(
    TestInputScriptTests,
    BlankLinesUseTheSameWhitespaceAsStepTokens
  )
  {
    ASSERT_TRUE(StartFixture(" \t\v\f\r\n\t\v# ignored comment\r\n\tlog\funexpected progress\r\n"));
    platform::window::test::Tick();
    EXPECT_EQ(result.failures, 0U);
    EXPECT_EQ(result.completions, 1U);
    EXPECT_TRUE(result.ranLaterStep);
  }

  TEST_F(
    TestInputScriptTests,
    BadReadAndEmptyInputCannotCompleteOrReplaceAnActiveScript
  )
  {
    std::istringstream unreadable{"log unexpected progress\n"};
    unreadable.setstate(std::ios::badbit);
    EXPECT_FALSE(platform::window::test::Start(unreadable, "bad input", nullptr, {}));
    platform::window::test::Tick();
    EXPECT_EQ(result.failures, 1U);
    EXPECT_EQ(result.completions, 0U);
    EXPECT_FALSE(result.ranLaterStep);
    ASSERT_FALSE(platform::window::test::IsActive());
    result = {};

    EXPECT_FALSE(StartFixture("# no actions\r\n \t\n"));
    platform::window::test::Tick();
    EXPECT_EQ(result.failures, 1U);
    EXPECT_EQ(result.completions, 0U);
    EXPECT_FALSE(result.ranLaterStep);
    ASSERT_FALSE(platform::window::test::IsActive());
    result = {};

    ASSERT_TRUE(StartFixture("\xef\xbb\xbf# first line\r\nwait 0\nlog unexpected progress\n"));
    platform::window::test::Tick();
    ASSERT_TRUE(platform::window::test::IsActive());
    EXPECT_FALSE(StartFixture("log wrong run\n"));
    EXPECT_EQ(result.failures, 0U);
    EXPECT_EQ(result.completions, 0U);
    EXPECT_FALSE(result.ranLaterStep);
    platform::window::test::Tick();
    EXPECT_TRUE(result.ranLaterStep);
    EXPECT_EQ(result.failures, 0U);
    EXPECT_EQ(result.completions, 1U);
  }

  TEST_F(
    TestInputScriptTests,
    MidstreamReadFailureRunsNoStep
  )
  {
    struct FailingAfterContent final : std::stringbuf
    {
      explicit FailingAfterContent(
        const std::string& text
      )
        : std::stringbuf(text, std::ios::in)
      {}

      int_type underflow() override
      {
        throw std::runtime_error("read failed");
      }
    };
    FailingAfterContent buffer{"pick sample\nlog unexpected progress\n"};
    std::istream script{&buffer};
    EXPECT_FALSE(platform::window::test::Start(script, "midstream script", nullptr, {}));
    platform::window::test::Tick();
    EXPECT_EQ(result.failure, "read error in midstream script");
    EXPECT_EQ(result.failures, 1U);
    EXPECT_EQ(result.completions, 0U);
    EXPECT_FALSE(result.ranLaterStep);
    EXPECT_FALSE(platform::window::test::IsActive());
    EXPECT_FALSE(platform::window::test::TakeFolderPickAnswer());
  }

  TEST_F(
    TestInputScriptTests,
    RequiresExactArgumentsBeforeAnyAction
  )
  {
    const auto window = CreateDummyWindow();
    ASSERT_NE(window, nullptr);
    for (const char* line :
         {"click main 4 8 left 1 extra",
          "down main 1 2 left extra",
          "move main 5 6 extra",
          "wheel main 4 2",
          "drag main 1 2 3 4 2 extra",
          "release typo",
          "getclip extra",
          "clipsave extra",
          "close main extra",
          "frames",
          "wait",
          "wait 0 extra",
          "text @main",
          "log",
          "hold shift shift"}) {
      SCOPED_TRACE(line);
      result = {};
      ASSERT_TRUE(StartFixture((std::string{line} + "\nlog unexpected progress\n").c_str()));
      platform::window::test::Tick();
      EXPECT_EQ(result.failure, "invalid or missing step arguments");
      EXPECT_EQ(result.failures, 1U);
      EXPECT_EQ(result.completions, 0U);
      EXPECT_FALSE(result.ranLaterStep);
      EXPECT_FALSE(SDL_HasEvents(SDL_EVENT_KEY_DOWN, SDL_EVENT_KEY_UP));
      EXPECT_FALSE(SDL_HasEvents(SDL_EVENT_MOUSE_MOTION, SDL_EVENT_MOUSE_WHEEL));
      EXPECT_FALSE(SDL_HasEvent(SDL_EVENT_TEXT_INPUT));
      EXPECT_FALSE(SDL_HasEvent(SDL_EVENT_WINDOW_CLOSE_REQUESTED));
      ASSERT_FALSE(platform::window::test::IsActive());
    }
  }

  TEST_F(
    TestInputScriptTests,
    SuccessfulFramesAndWaitKeepTheirOwnBoundary
  )
  {
    ASSERT_TRUE(StartFixture("wait 0\nframes sample 1\nlog unexpected progress\n"));
    platform::window::test::Tick();
    EXPECT_FALSE(result.ranLaterStep);
    platform::window::test::Tick();
    EXPECT_TRUE(result.frames.empty());
    platform::window::test::Tick();
    EXPECT_TRUE(result.frames.empty());
    platform::window::test::Tick();
    EXPECT_TRUE(result.frames.starts_with("TESTINPUT frames sample: n=1 "));
    EXPECT_EQ(result.completions, 1U);
    EXPECT_TRUE(result.ranLaterStep);
  }

  TEST_F(
    TestInputScriptTests,
    CommandFailureHasOneVerdictIncludingNestedPumps
  )
  {
    ASSERT_TRUE(StartFixture("con missing\nlog unexpected progress\n", [](const char*) {
      return false;
    }));
    platform::window::test::Tick();
    EXPECT_EQ(result.failure, "console command failed");
    EXPECT_FALSE(result.ranLaterStep);
    EXPECT_EQ(result.completions, 0U);
    result = {};
    ASSERT_TRUE(StartFixture("con recursive\nlog unexpected progress\n", [](const char*) {
      platform::window::test::Tick();
      return false;
    }));
    platform::window::test::Tick();
    EXPECT_EQ(result.failure, "console command failed");
    EXPECT_FALSE(result.ranLaterStep);
    EXPECT_EQ(result.failures, 1U);
    EXPECT_EQ(result.completions, 0U);
  }

  TEST_F(
    TestInputScriptTests,
    FollowingWaitSeesACommandMarkerButCannotReUseIt
  )
  {
    ASSERT_TRUE(
      StartFixture("con report\nwaitlog matching\nlog unexpected progress\nwaitlog matching\n", [](const char*) {
      platform::window::test::NoteLogLine("matching");
      return true;
    })
    );
    platform::window::test::Tick();
    platform::window::test::Tick();
    EXPECT_TRUE(result.ranLaterStep);
    EXPECT_TRUE(platform::window::test::IsActive());
    ExpireWait();
    EXPECT_EQ(result.failure, "required log marker did not arrive");
    EXPECT_EQ(result.completions, 0U);
  }

  TEST_F(
    TestInputScriptTests,
    AWorkerMarkerUsesTheSameClockAndCannotExtendADeadline
  )
  {
    static std::atomic<std::uint64_t> time;
    const auto clock = []() noexcept {
      return time.load();
    };
    for (const auto at : {120'099U, 120'100U, 120'101U}) {
      const bool late = at > 120'100U;
      result = {};
      time = 100;
      ASSERT_TRUE(StartFixture("waitlog worker-ready\nlog unexpected progress\n"));
      platform::window::test::NoteLogLine("worker-ready");
      platform::window::test::Tick(clock);
      ASSERT_TRUE(platform::window::test::IsActive());
      time = at;
      std::thread producer([]() {
        platform::window::test::NoteLogLine("worker-ready");
      });
      producer.join();
      platform::window::test::Tick(clock);
      EXPECT_EQ(result.completions, late ? 0U : 1U);
      EXPECT_EQ(result.failures, late ? 1U : 0U);
      EXPECT_EQ(result.failure, late ? "required log marker did not arrive" : "");
      EXPECT_EQ(result.ranLaterStep, !late);
    }
  }

  TEST_F(
    TestInputScriptTests,
    MissingClockFailsWithoutRunningAnActionAndReleasesOwnership
  )
  {
    const auto window = CreateDummyWindow();
    ASSERT_NE(window, nullptr);
    for (const bool missingClock : {false, true}) {
      SCOPED_TRACE(missingClock ? "missing clock" : "picker ownership control");
      result = {};
      ASSERT_TRUE(StartFixture("hold shift\ndown main 3 6 left\npick sample\nwait 0\nlog unexpected progress\n"));
      platform::window::test::Tick();
      ASSERT_TRUE(platform::window::test::IsActive());
      ASSERT_FALSE(result.ranLaterStep);
      ASSERT_TRUE(platform::window::test::IsModifierHeld(0x10));
      ASSERT_NE(SDL_GetModState() & SDL_KMOD_LSHIFT, 0);
      ASSERT_NE(SDL_GetMouseState(nullptr, nullptr) & SDL_BUTTON_LMASK, 0U);

      if (missingClock) {
        platform::window::test::Tick(nullptr);
        EXPECT_EQ(result.failure, "missing script clock");
      } else {
        ASSERT_EQ(platform::window::test::TakeFolderPickAnswer(), "sample");
        platform::window::test::Tick();
        EXPECT_TRUE(platform::window::test::IsModifierHeld(VK_SHIFT));
        EXPECT_TRUE(SDL_HasEvent(SDL_EVENT_MOUSE_BUTTON_UP));
        platform::window::test::Tick();
      }

      EXPECT_EQ(result.failures, missingClock ? 1U : 0U);
      EXPECT_EQ(result.completions, missingClock ? 0U : 1U);
      EXPECT_EQ(result.ranLaterStep, !missingClock);
      EXPECT_FALSE(platform::window::test::IsActive());
      EXPECT_FALSE(platform::window::test::IsModifierHeld(0x10));
      EXPECT_EQ(SDL_GetModState() & SDL_KMOD_LSHIFT, 0);
      EXPECT_EQ(SDL_GetMouseState(nullptr, nullptr) & SDL_BUTTON_LMASK, 0U);
      EXPECT_FALSE(platform::window::test::TakeFolderPickAnswer());

      std::array<SDL_Event, 3> edges{};
      ASSERT_EQ(SDL_PeepEvents(edges.data(), 3, SDL_GETEVENT, SDL_EVENT_KEY_DOWN, SDL_EVENT_KEY_UP), 2);
      EXPECT_EQ(edges[0].type, SDL_EVENT_KEY_DOWN);
      EXPECT_EQ(edges[1].type, SDL_EVENT_KEY_UP);
      EXPECT_EQ(edges[1].key.scancode, SDL_SCANCODE_LSHIFT);
      EXPECT_EQ(edges[1].key.windowID, primary);
      ASSERT_EQ(
        SDL_PeepEvents(edges.data(), 3, SDL_GETEVENT, SDL_EVENT_MOUSE_BUTTON_DOWN, SDL_EVENT_MOUSE_BUTTON_UP), 2
      );
      EXPECT_EQ(edges[0].type, SDL_EVENT_MOUSE_BUTTON_DOWN);
      EXPECT_EQ(edges[1].type, SDL_EVENT_MOUSE_BUTTON_UP);
      EXPECT_EQ(edges[1].button.button, SDL_BUTTON_LEFT);
      EXPECT_EQ(edges[1].button.windowID, primary);
    }
  }

  TEST_F(
    TestInputScriptTests,
    ShutdownCancelsOneOutstandingScriptBeforeDestroyingTheWindow
  )
  {
    const auto window = CreateDummyWindow();
    ASSERT_NE(window, nullptr);
    ASSERT_TRUE(SDL_SetClipboardText("original"));
    ASSERT_TRUE(StartFixture("clip temporary\nhold shift\ndown main 3 6\npick sample\nwaitlog missing\n"));
    platform::window::test::Tick();
    ASSERT_TRUE(platform::window::test::IsActive());
    platform::window::test::Stop();
    platform::window::test::Stop();
    EXPECT_FALSE(platform::window::test::IsActive());
    EXPECT_EQ(result.failure, "application closed before script completion");
    EXPECT_EQ(result.failures, 1U);
    EXPECT_EQ(result.completions, 0U);
    EXPECT_EQ(SDL_GetMouseState(nullptr, nullptr) & SDL_BUTTON_LMASK, 0U);
    EXPECT_EQ(SDL_GetModState() & SDL_KMOD_LSHIFT, 0);
    EXPECT_FALSE(platform::window::test::TakeFolderPickAnswer());
    char* const restored = SDL_GetClipboardText();
    EXPECT_STREQ(restored, "original");
    SDL_free(restored);
    EXPECT_TRUE(SDL_HasEvent(SDL_EVENT_KEY_UP));
    EXPECT_TRUE(SDL_HasEvent(SDL_EVENT_MOUSE_BUTTON_UP));
    result = {};
    ASSERT_TRUE(StartFixture("log fresh\n"));
    platform::window::test::Tick();
    EXPECT_EQ(result.completions, 1U);
  }

  TEST_F(
    TestInputScriptTests,
    EmbeddedNullCannotTurnTrailingCommandsIntoIgnoredData
  )
  {
    using namespace std::string_literals;
    std::istringstream source{"log unexpected progress\ncon quit\0 remaining\n"s};
    EXPECT_FALSE(platform::window::test::Start(source, "corrupt script", nullptr, {}));
    platform::window::test::Tick();
    platform::window::test::Stop();
    EXPECT_EQ(result.failures, 1U);
    EXPECT_EQ(result.completions, 0U);
    EXPECT_FALSE(result.ranLaterStep);
    EXPECT_FALSE(platform::window::test::IsActive());
  }

  TEST_F(
    TestInputScriptTests,
    ThrowingCommandFailsAndUnwindsBeforePropagating
  )
  {
    const auto window = CreateDummyWindow();
    ASSERT_NE(window, nullptr);
    ASSERT_TRUE(StartFixture("hold shift\npick sample\ncon throw\nlog unexpected progress\n", [](const char*) -> bool {
      throw std::runtime_error("command failed");
    }));
    platform::window::test::Tick();
    ASSERT_TRUE(SDL_HasEvent(SDL_EVENT_KEY_DOWN));
    SDL_FlushEvent(SDL_EVENT_KEY_DOWN);
    EXPECT_THROW(platform::window::test::Tick(), std::runtime_error);
    EXPECT_FALSE(platform::window::test::IsActive());
    EXPECT_EQ(result.failures, 1U);
    EXPECT_EQ(result.completions, 0U);
    EXPECT_FALSE(platform::window::test::TakeFolderPickAnswer());
    EXPECT_FALSE(platform::window::test::IsModifierHeld(0x10));
    platform::window::test::Tick();
    EXPECT_FALSE(result.ranLaterStep);
  }

  TEST_F(
    TestInputScriptTests,
    PausedFrameWaitCannotStrandTheResumeCommand
  )
  {
    ASSERT_TRUE(StartFixture("con debug\nframes blocked 1\ncon resume\n", [](const char* command) {
      EXPECT_STREQ(command, "debug");
      if (std::string_view{command} != "debug") {
        return false;
      }
      platform::window::test::TickWhilePaused();
      platform::window::test::TickWhilePaused();
      EXPECT_FALSE(platform::window::test::IsActive());
      return true;
    }));
    platform::window::test::Tick();
    EXPECT_EQ(result.failures, 1U);
    EXPECT_EQ(result.completions, 0U);
    EXPECT_TRUE(result.frames.empty());
  }

  TEST_F(
    TestInputScriptTests,
    NegativeWaitFailsEvenAtClockOrigin
  )
  {
    ASSERT_TRUE(StartFixture("wait -1\nlog unexpected progress\n"));
    platform::window::test::Tick([]() noexcept -> std::uint64_t {
      return 0;
    });
    EXPECT_EQ(result.failures, 1U);
    EXPECT_EQ(result.completions, 0U);
    EXPECT_FALSE(platform::window::test::IsActive());
    EXPECT_FALSE(result.ranLaterStep);
  }

  TEST_F(
    TestInputScriptTests,
    WaitOverflowAtNonzeroClockFailsBeforeLaterSteps
  )
  {
    ASSERT_TRUE(StartFixture((std::string{"wait "} + std::to_string(std::numeric_limits<std::uint64_t>::max() - 99U) +
                              "\nlog unexpected progress\n")
                               .c_str()));
    platform::window::test::Tick([]() noexcept -> std::uint64_t {
      return 100;
    });
    EXPECT_EQ(result.failure, "wait requires a valid millisecond count");
    EXPECT_EQ(result.failures, 1U);
    EXPECT_EQ(result.completions, 0U);
    EXPECT_FALSE(result.ranLaterStep);
    EXPECT_FALSE(platform::window::test::IsActive());
  }

  TEST_F(
    TestInputScriptTests,
    PausedPumpCanResumeACommandButCannotMeasureGameFrames
  )
  {
    ASSERT_TRUE(StartFixture("con debug\ncon resume\nframes probe 1\n", [](const char* command) {
      if (std::string_view{command} == "resume") {
        ++result.resumeCommands;
        return true;
      }
      EXPECT_STREQ(command, "debug");
      platform::window::test::TickWhilePaused();
      EXPECT_EQ(result.resumeCommands, 1U);
      EXPECT_EQ(result.completions, 0U);
      EXPECT_TRUE(platform::window::test::IsActive());
      return true;
    }));
    platform::window::test::Tick();
    for (int i = 0; i < 4; ++i) {
      platform::window::test::TickWhilePaused();
    }
    EXPECT_TRUE(result.frames.empty());
    EXPECT_TRUE(platform::window::test::IsActive());
    platform::window::test::Tick();
    EXPECT_EQ(result.completions, 0U);
    platform::window::test::Tick();
    EXPECT_TRUE(result.frames.starts_with("TESTINPUT frames probe: n=1 "));
    EXPECT_EQ(result.resumeCommands, 1U);
    EXPECT_EQ(result.completions, 1U);
    EXPECT_EQ(result.failures, 0U);
  }

  TEST_F(
    TestInputScriptTests,
    MatchingLogLineAllowsScriptToComplete
  )
  {
    ASSERT_TRUE(StartFixture("waitlog required-marker\nlog unexpected progress\n"));
    platform::window::test::Tick();
    ASSERT_TRUE(platform::window::test::IsActive());
    platform::window::test::NoteLogLine("client diagnostic: required-marker received");
    platform::window::test::Tick();

    EXPECT_FALSE(platform::window::test::IsActive());
    EXPECT_EQ(result.failures, 0U);
    EXPECT_EQ(result.completions, 1U);
    EXPECT_TRUE(result.ranLaterStep);
  }

  bool ResumeDebugger(
    const char* command
  )
  {
    if (std::string_view{command} == "resume") {
      ++result.resumeCommands;
      return true;
    }
    EXPECT_STREQ(command, "debug");
    platform::window::test::TickWhilePaused();
    return true;
  }

  TEST_F(
    TestInputScriptTests,
    ClosingDuringResumeDoesNotSendInputToTheOldWindow
  )
  {
    auto main = CreateDummyWindow();
    ASSERT_NE(main, nullptr);
    ASSERT_TRUE(
      StartFixture("con debug\ncon resume\nclose main\nkey @main A\nlog unexpected progress\n", ResumeDebugger)
    );
    platform::window::test::Tick();
    EXPECT_EQ(result.resumeCommands, 1U);
    EXPECT_TRUE(SDL_HasEvent(SDL_EVENT_WINDOW_CLOSE_REQUESTED));
    EXPECT_FALSE(SDL_HasEvent(SDL_EVENT_KEY_DOWN));
    EXPECT_TRUE(platform::window::test::IsActive());
    EXPECT_EQ(result.completions, 0U);
    main.reset();
    platform::window::test::Tick();
    EXPECT_EQ(result.failures, 1U);
    EXPECT_EQ(result.completions, 0U);
    EXPECT_FALSE(result.ranLaterStep);
  }

  TEST_F(
    TestInputScriptTests,
    ZeroWaitDuringResumeStillYieldsToTheNextPump
  )
  {
    ASSERT_TRUE(StartFixture("con debug\ncon resume\nwait 0\nlog unexpected progress\n", ResumeDebugger));
    platform::window::test::Tick();
    EXPECT_EQ(result.resumeCommands, 1U);
    EXPECT_FALSE(result.ranLaterStep);
    EXPECT_TRUE(platform::window::test::IsActive());
    platform::window::test::Tick();
    EXPECT_TRUE(result.ranLaterStep);
    EXPECT_EQ(result.completions, 1U);
    EXPECT_EQ(result.failures, 0U);
  }

  TEST_F(
    TestInputScriptTests,
    QueuedInputSeesShiftBeforeExplicitAndImplicitRelease
  )
  {
    const auto window = CreateDummyWindow();
    ASSERT_NE(window, nullptr);
    for (const auto* steps :
         {"hold shift\nclick main 8 8\nrelease\n",
          "hold shift\nclick main 8 8\n",
          "hold shift\nwheel main 8 8 0.125\nrelease\n",
          "hold shift\nkey A\nrelease\n",
          "hold shift\nkey A\n",
          "hold shift\ntext a\nrelease\n",
          "hold shift\ntext a\n"}) {
      SCOPED_TRACE(steps);
      result = {};
      ASSERT_TRUE(StartFixture(steps));
      platform::window::test::Tick();
      ASSERT_TRUE(platform::window::test::IsActive());
      const auto command = std::string_view{steps};
      if (command.contains("key A")) {
        std::array<SDL_Event, 3> downs{};
        ASSERT_EQ(SDL_PeepEvents(downs.data(), 3, SDL_GETEVENT, SDL_EVENT_KEY_DOWN, SDL_EVENT_KEY_DOWN), 2);
        EXPECT_EQ(downs[1].key.key, SDLK_A);
        EXPECT_NE(downs[1].key.mod & SDL_KMOD_SHIFT, 0);
        SDL_Event up{};
        ASSERT_EQ(SDL_PeepEvents(&up, 1, SDL_GETEVENT, SDL_EVENT_KEY_UP, SDL_EVENT_KEY_UP), 1);
        EXPECT_EQ(up.key.key, SDLK_A);
      } else if (command.contains("text a")) {
        EXPECT_TRUE(SDL_HasEvent(SDL_EVENT_TEXT_INPUT));
      } else {
        EXPECT_TRUE(SDL_HasEvents(SDL_EVENT_MOUSE_BUTTON_DOWN, SDL_EVENT_MOUSE_WHEEL));
      }
      EXPECT_NE(SDL_GetModState() & SDL_KMOD_SHIFT, 0);
      EXPECT_TRUE(platform::window::test::IsModifierHeld(0x10));
      EXPECT_FALSE(SDL_HasEvent(SDL_EVENT_KEY_UP));
      SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
      platform::window::test::Tick();
      if (command.ends_with("release\n")) {
        ASSERT_TRUE(platform::window::test::IsActive());
        EXPECT_EQ(result.completions, 0U);
        platform::window::test::Tick();
      }
      EXPECT_EQ(result.completions, 1U);
      EXPECT_EQ(result.failures, 0U);
      EXPECT_EQ(SDL_GetModState() & SDL_KMOD_SHIFT, 0);
      EXPECT_TRUE(SDL_HasEvent(SDL_EVENT_KEY_UP));
      SDL_FlushEvent(SDL_EVENT_KEY_UP);
    }
  }

  TEST_F(
    TestInputScriptTests,
    AFollowingHoldCannotChangeModifiersOnAnEarlierAction
  )
  {
    const auto window = CreateDummyWindow();
    ASSERT_NE(window, nullptr);
    for (const auto* steps :
         {"click main 5 5\nhold shift\nwait 0\nrelease\n", "key A\nhold shift\nwait 0\nrelease\n"}) {
      SCOPED_TRACE(steps);
      result = {};
      ASSERT_TRUE(StartFixture(steps));
      platform::window::test::Tick();
      ASSERT_TRUE(SDL_HasEvent(steps[0] == 'k' ? SDL_EVENT_KEY_DOWN : SDL_EVENT_MOUSE_BUTTON_DOWN));
      EXPECT_EQ(SDL_GetModState() & SDL_KMOD_SHIFT, 0);
      EXPECT_FALSE(platform::window::test::IsModifierHeld(0x10));
      SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
      platform::window::test::Tick();
      EXPECT_TRUE(platform::window::test::IsModifierHeld(0x10));
      platform::window::test::Tick();
      ASSERT_TRUE(platform::window::test::IsActive());
      EXPECT_EQ(result.completions, 0U);
      platform::window::test::Tick();
      EXPECT_EQ(result.completions, 1U);
      EXPECT_EQ(result.failures, 0U);
      SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
    }
  }

  TEST_F(
    TestInputScriptTests,
    MiddlePressDispatchCanChangeMouseModeBeforeTheNextMove
  )
  {
    const auto window = CreateDummyWindow();
    ASSERT_NE(window, nullptr);
    ASSERT_TRUE(StartFixture("down main 10 20 middle\nmove main 30 40\nup main 30 40 middle\n"));
    platform::window::test::Tick();
    SDL_Event down{};
    ASSERT_EQ(SDL_PeepEvents(&down, 1, SDL_GETEVENT, SDL_EVENT_MOUSE_BUTTON_DOWN, SDL_EVENT_MOUSE_BUTTON_DOWN), 1);
    ASSERT_EQ(down.button.button, SDL_BUTTON_MIDDLE);
    EXPECT_EQ(result.completions, 0U);
    EXPECT_FALSE(SDL_HasEvent(SDL_EVENT_MOUSE_BUTTON_UP));
    SDL_FlushEvent(SDL_EVENT_MOUSE_MOTION);
    ASSERT_TRUE(SDL_SetWindowRelativeMouseMode(window.get(), true)) << SDL_GetError();
    platform::window::test::Tick();
    EXPECT_EQ(result.failures, 1U);
    EXPECT_EQ(result.completions, 0U);
    EXPECT_EQ(result.failure, "absolute mouse step in relative mode");
    EXPECT_TRUE(SDL_HasEvent(SDL_EVENT_MOUSE_BUTTON_UP));
  }

  TEST_F(
    TestInputScriptTests,
    CommandExceptionSurvivesWarningsAfterRejectedCleanup
  )
  {
    const auto window = CreateDummyWindow();
    ASSERT_NE(window, nullptr);
    SDL_SetEventFilter(RejectRelease, nullptr);
    ASSERT_TRUE(StartFixture(
      "hold shift ctrl\npick sample\ndown main 4 5 left\ncon throw\nlog unexpected progress\n",
      [](const char*) -> bool {
      result.throwOnWarning = true;
      throw std::runtime_error("original command");
    }
    ));
    platform::window::test::Tick();
    ASSERT_TRUE(platform::window::test::IsActive());
    ASSERT_TRUE(SDL_HasEvent(SDL_EVENT_MOUSE_BUTTON_DOWN));
    EXPECT_THROW(platform::window::test::Tick(), std::runtime_error);
    result.throwOnWarning = false;
    SDL_SetEventFilter(nullptr, nullptr);
    EXPECT_FALSE(platform::window::test::IsActive());
    EXPECT_FALSE(platform::window::test::IsModifierHeld(0x10));
    EXPECT_EQ(SDL_GetModState() & (SDL_KMOD_SHIFT | SDL_KMOD_CTRL), 0U);
    EXPECT_EQ(SDL_GetMouseState(nullptr, nullptr) & SDL_BUTTON_LMASK, 0U);
    EXPECT_FALSE(SDL_HasEvent(SDL_EVENT_KEY_DOWN));
    EXPECT_TRUE(SDL_HasEvent(SDL_EVENT_MOUSE_BUTTON_UP));
    EXPECT_FALSE(platform::window::test::TakeFolderPickAnswer());
    EXPECT_EQ(result.completions, 0U);
    EXPECT_FALSE(result.ranLaterStep);
  }

  TEST_F(
    TestInputScriptTests,
    StepTraceExceptionRetiresInputBeforeLeavingThePump
  )
  {
    const auto window = CreateDummyWindow();
    ASSERT_NE(window, nullptr);
    ASSERT_TRUE(StartFixture("hold shift\npick sample\ndown main 4 5 left\nwait 0\nlog unexpected progress\n"));
    platform::window::test::Tick();
    ASSERT_NE(SDL_GetMouseState(nullptr, nullptr) & SDL_BUTTON_LMASK, 0U);
    result.throwOnStep = true;
    EXPECT_THROW(platform::window::test::Tick(), std::logic_error);
    result.throwOnStep = false;
    EXPECT_FALSE(platform::window::test::IsActive());
    EXPECT_FALSE(platform::window::test::IsModifierHeld(0x10));
    EXPECT_EQ(SDL_GetMouseState(nullptr, nullptr) & SDL_BUTTON_LMASK, 0U);
    EXPECT_FALSE(platform::window::test::TakeFolderPickAnswer());
    EXPECT_FALSE(result.ranLaterStep);
    EXPECT_EQ(result.failures, 1U);
    EXPECT_EQ(result.completions, 0U);
  }

  TEST_F(
    TestInputScriptTests,
    StopRefusesReplacementUntilReleaseCallbacksReturn
  )
  {
    const auto window = CreateDummyWindow();
    ASSERT_NE(window, nullptr);
    struct Attempt
    {
      unsigned calls = 0;
      bool replaced = false;
    } attempt;
    SDL_SetEventFilter([](void* context, SDL_Event* event) {
      if (event->type == SDL_EVENT_KEY_UP) {
        auto& probe = *static_cast<Attempt*>(context);
        ++probe.calls;
        platform::window::test::Stop();
        probe.replaced |= StartFixture("log unexpected progress\n");
      }
      return true;
    }, &attempt);
    ASSERT_TRUE(StartFixture("hold shift\npick sample\nwaitlog blocked\n"));
    platform::window::test::Tick();
    ASSERT_TRUE(platform::window::test::IsActive());
    platform::window::test::Stop();
    SDL_SetEventFilter(nullptr, nullptr);
    EXPECT_EQ(attempt.calls, 1U);
    EXPECT_FALSE(attempt.replaced);
    EXPECT_FALSE(platform::window::test::IsActive());
    EXPECT_EQ(result.failures, 1U);
    EXPECT_EQ(result.completions, 0U);
    EXPECT_FALSE(platform::window::test::TakeFolderPickAnswer());
    ASSERT_TRUE(StartFixture("log recovered\n"));
    platform::window::test::Tick();
    EXPECT_EQ(result.completions, 1U);
    EXPECT_FALSE(result.ranLaterStep);
  }

  TEST_F(
    TestInputScriptTests,
    CommandTracesItsFollowingWaitOnceBeforeTheMarker
  )
  {
    ASSERT_TRUE(StartFixture("con marker\nwaitlog ready\n", [](const char*) {
      EXPECT_EQ(result.tracedWaits, 1U);
      platform::window::test::NoteLogLine("ready");
      return true;
    }));
    platform::window::test::Tick();
    platform::window::test::Tick();
    EXPECT_EQ(result.tracedWaits, 1U);
    EXPECT_EQ(result.completions, 1U);
    EXPECT_EQ(result.failures, 0U);
  }

  TEST_F(
    TestInputScriptTests,
    WaitlogWithoutMarkerAfterConDispatchesNoCommand
  )
  {
    ASSERT_TRUE(StartFixture("con report\nwaitlog\nlog unexpected progress\n", [](const char*) {
      ++result.resumeCommands;
      return true;
    }));
    platform::window::test::Tick();
    EXPECT_EQ(result.resumeCommands, 0U);
    EXPECT_EQ(result.failure, "waitlog requires a marker");
    EXPECT_EQ(result.failures, 1U);
    EXPECT_EQ(result.completions, 0U);
    EXPECT_FALSE(result.ranLaterStep);
    EXPECT_FALSE(platform::window::test::IsActive());
  }

  TEST_F(
    TestInputScriptTests,
    StopDuringSubmissionReleasesTheJustAcceptedPress
  )
  {
    const auto window = CreateDummyWindow();
    ASSERT_NE(window, nullptr);
    for (const auto* action :
         {"hold shift",
          "hold shift ctrl",
          "key A shift ctrl",
          "down main 10 20 left",
          "click main 10 20 left 3",
          "drag main 10 20 30 40 4"}) {
      SCOPED_TRACE(action);
      const bool keyboard = std::string_view{action}.starts_with("hold") || std::string_view{action}.starts_with("key");
      result = {};
      struct StopAtPress
      {
        SDL_EventType type;
        unsigned calls = 0;
      } stop{keyboard ? SDL_EVENT_KEY_DOWN : SDL_EVENT_MOUSE_BUTTON_DOWN};
      SDL_SetEventFilter([](void* data, SDL_Event* event) {
        auto& probe = *static_cast<StopAtPress*>(data);
        if (event->type == probe.type) {
          ++probe.calls;
          platform::window::test::Stop();
        }
        return true;
      }, &stop);
      ASSERT_TRUE(StartFixture((std::string{action} + "\nlog unexpected progress\n").c_str()));
      platform::window::test::Tick();
      SDL_SetEventFilter(nullptr, nullptr);
      platform::window::test::Stop();
      EXPECT_EQ(stop.calls, 1U);
      EXPECT_FALSE(platform::window::test::IsActive());
      EXPECT_EQ(result.failures, 1U);
      EXPECT_EQ(result.completions, 0U);
      EXPECT_EQ(result.failure, "application closed before script completion");
      EXPECT_FALSE(result.ranLaterStep);
      EXPECT_FALSE(platform::window::test::IsModifierHeld(0x10));
      EXPECT_EQ(SDL_GetModState() & SDL_KMOD_SHIFT, 0);
      EXPECT_EQ(SDL_GetMouseState(nullptr, nullptr) & SDL_BUTTON_LMASK, 0U);
      std::array<SDL_Event, 3> edges{};
      const Uint32 release = keyboard ? SDL_EVENT_KEY_UP : SDL_EVENT_MOUSE_BUTTON_UP;
      EXPECT_EQ(SDL_PeepEvents(edges.data(), 3, SDL_GETEVENT, stop.type, release), 2);
      EXPECT_EQ(edges[0].type, stop.type);
      EXPECT_EQ(edges[1].type, release);
      EXPECT_EQ(keyboard ? edges[1].key.windowID : edges[1].button.windowID, primary);
      if (keyboard) {
        EXPECT_EQ(edges[0].key.key, SDLK_LSHIFT);
        EXPECT_EQ(edges[1].key.key, SDLK_LSHIFT);
      } else {
        EXPECT_EQ(edges[1].button.x, 10);
        EXPECT_EQ(edges[1].button.y, 20);
      }
      ASSERT_TRUE(StartFixture("log recovered\n"));
      platform::window::test::Tick();
      EXPECT_EQ(result.completions, 1U);
      SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
    }
  }

  TEST_F(
    TestInputScriptTests,
    ATextCallbackCannotReuseTheScriptsTemporaryAllocation
  )
  {
    const auto window = CreateDummyWindow();
    ASSERT_NE(window, nullptr);
    struct Echo
    {
      SDL_EventType type;
      bool alias;
      int added = 0;
    };
    const SDL_EventFilter echo = [](void* context, SDL_Event* event) {
      if (event->type == SDL_EVENT_TEXT_INPUT) {
        auto& copy = *static_cast<Echo*>(context);
        SDL_Event entries[2]{};
        entries[0].type = copy.type;
        const char* const payload = copy.alias ? event->text.text : "hello";
        if (copy.type == SDL_EVENT_TEXT_INPUT) {
          entries[0].text = event->text;
          entries[0].text.text = payload;
        } else if (copy.type == SDL_EVENT_TEXT_EDITING) {
          entries[0].edit.text = payload;
        } else if (copy.type == SDL_EVENT_DROP_TEXT) {
          entries[0].drop.data = payload;
        } else {
          entries[0].drop.source = payload;
        }
        entries[1].type = SDL_EVENT_USER;
        copy.added = SDL_PeepEvents(entries, 2, SDL_ADDEVENT, 0, 0);
      }
      return true;
    };
    for (const auto type :
         {SDL_EVENT_TEXT_INPUT, SDL_EVENT_TEXT_EDITING, SDL_EVENT_DROP_TEXT, SDL_EVENT_DROP_POSITION}) {
      SCOPED_TRACE(type);
      for (const bool alias : {true, false}) {
        SCOPED_TRACE(alias);
        Echo copy{type, alias};
        result = {};
        ASSERT_TRUE(StartFixture("text hello\nlog unexpected progress\n"));
        ASSERT_TRUE(SDL_AddEventWatch(echo, &copy));
        platform::window::test::Tick();
        SDL_RemoveEventWatch(echo, &copy);
        ASSERT_EQ(copy.added, 2);
        EXPECT_EQ(result.failures, alias ? 1U : 0U);
        EXPECT_EQ(result.completions, 0U);
        EXPECT_EQ(platform::window::test::IsActive(), !alias);
        if (!alias) {
          platform::window::test::Tick();
          EXPECT_EQ(result.completions, 1U);
        }
        EXPECT_EQ(result.ranLaterStep, !alias);

        std::array<SDL_Event, 4> events{};
        const auto count = SDL_PeepEvents(events.data(), 4, SDL_GETEVENT, SDL_EVENT_TEXT_EDITING, SDL_EVENT_USER);
        ASSERT_EQ(count, alias ? 2 : 3);
        ASSERT_EQ(events[0].type, type);
        const auto& owner = events[0];
        const char* const text = type == SDL_EVENT_TEXT_INPUT ? owner.text.text
          : type == SDL_EVENT_TEXT_EDITING                    ? owner.edit.text
          : type == SDL_EVENT_DROP_TEXT                       ? owner.drop.data
                                                              : owner.drop.source;
        EXPECT_STREQ(text, "hello");
        EXPECT_EQ(events[1].type, SDL_EVENT_USER);
        if (!alias) {
          ASSERT_EQ(events[2].type, SDL_EVENT_TEXT_INPUT);
          EXPECT_NE(text, events[2].text.text);
          EXPECT_STREQ(events[2].text.text, "hello");
        }
      }
    }
  }

  TEST_F(
    TestInputScriptTests,
    InvalidUtf8LinesAreRejectedBeforeAnyStepRuns
  )
  {
    for (const char* const fixture :
         {"log \xff\nlog unexpected progress\n",
          "log \x80\nlog unexpected progress\n",
          "log \xfe\nlog unexpected progress\n",
          "log \xc0\x80\nlog unexpected progress\n",
          "log \xc1\xbf\nlog unexpected progress\n",
          "log \xe0\x80\x80\nlog unexpected progress\n",
          "log \xf0\x80\x80\x80\nlog unexpected progress\n",
          "log \xed\xa0\x80\nlog unexpected progress\n",
          "log \xed\xbf\xbf\nlog unexpected progress\n",
          "log \xf4\x90\x80\x80\nlog unexpected progress\n",
          "log \xf5\x80\x80\x80\nlog unexpected progress\n",
          "log \xc3\nlog unexpected progress\n",
          "log \xe2\x82\nlog unexpected progress\n",
          "log \xf0\x9f\x98\nlog unexpected progress\n",
          "log \xc3\x28\nlog unexpected progress\n",
          "log valid\nlog \xff\nlog unexpected progress\n",
          "# \xff\nlog unexpected progress\n"}) {
      SCOPED_TRACE(fixture);
      result = {};
      EXPECT_FALSE(StartFixture(fixture));
      platform::window::test::Tick();
      EXPECT_EQ(result.failures, 1U);
      EXPECT_EQ(result.failure, "invalid UTF-8 in headless script fixture");
      EXPECT_EQ(result.completions, 0U);
      EXPECT_FALSE(result.ranLaterStep);
      EXPECT_FALSE(platform::window::test::IsActive());
    }
  }

  TEST_F(
    TestInputScriptTests,
    ValidUtf8ScriptsRunIncludingLiteralReplacementCharacter
  )
  {
    for (const char* const fixture :
         {"log caf\xc3\xa9\n",
          "log \xe2\x82\xac\n",
          "log \xf0\x9f\x98\x80\n",
          "log \xef\xbf\xbd\n",
          "log \xd0\xbf\xd1\x80\xd0\xb8\xd0\xb2\xd0\xb5\xd1\x82\n",
          "log a\xc3\xa9"
          "b\xe2\x82\xac"
          "c\xf0\x9f\x98\x80"
          "d\xef\xbf\xbd"
          "e\n",
          "# caf\xc3\xa9 \xf0\x9f\x98\x80\nlog done\n"}) {
      SCOPED_TRACE(fixture);
      result = {};
      ASSERT_TRUE(StartFixture(fixture));
      platform::window::test::Tick();
      EXPECT_EQ(result.failures, 0U);
      EXPECT_EQ(result.completions, 1U);
    }
  }
} // namespace scripted_input

namespace scfa
{
  void Logf(
    const char* const format,
    ...
  )
  {
    if (scripted_input::result.throwOnStep && std::string_view{format} == "TESTINPUT %zu: %s") {
      throw std::logic_error("log unavailable");
    }
    va_list args;
    va_start(args, format);
    scripted_input::RecordLine(format, args);
    va_end(args);
  }

  void Warnf(
    const char* const format,
    ...
  )
  {
    if (scripted_input::result.throwOnWarning) {
      throw std::logic_error("log unavailable");
    }
    va_list args;
    va_start(args, format);
    scripted_input::RecordLine(format, args);
    va_end(args);
  }
} // namespace scfa
