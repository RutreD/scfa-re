// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "ScriptFixture.h"

#include "moho/app/NetworkPanelClipboard.h"
#include "platform/PrivateClipboard.h"

#include <array>
#include <stdexcept>
#include <string>
#include <string_view>

namespace moho::network_diagnostics
{
  /**
   * This target links only this writer. A routing error cannot reach the system clipboard.
   */
  struct PanelCopy
  {
    unsigned calls = 0;
    std::string text;
    bool succeeds = false;
  };

  bool WriteDesktopClipboard(
    void* const owner,
    const std::string& text
  )
  {
    if (!owner) {
      ADD_FAILURE() << "lost the owner of a clipboard write";
      return false;
    }
    auto& copy = *static_cast<PanelCopy*>(owner);
    ++copy.calls;
    copy.text = text;
    return copy.succeeds;
  }
} // namespace moho::network_diagnostics

namespace scripted_input
{
  bool ConsumePick(
    const char* command
  )
  {
    EXPECT_STREQ(command, "consume-pick");
    EXPECT_EQ(platform::window::test::TakeFolderPickAnswer(), "sample");
    return true;
  }

  bool LoseClipboard(
    const char* command
  )
  {
    EXPECT_STREQ(command, "lose-clipboard");
    SDL_QuitSubSystem(SDL_INIT_VIDEO);
    return true;
  }

  TEST_F(
    TestInputScriptTests,
    PreparedAnswerSurvivesTheDispatchOfAnInputInEitherOrder
  )
  {
    const auto window = CreateDummyWindow();
    ASSERT_NE(window, nullptr);
    for (const char* const steps :
         {"click main 11 13\npick sample\n", "pick sample\nkey A\n", "key A\npick sample\n"}) {
      SCOPED_TRACE(steps);
      result = {};
      ASSERT_TRUE(StartFixture(steps));
      platform::window::test::Tick();
      ASSERT_TRUE(platform::window::test::IsActive());
      SDL_Event edge{};
      const Uint32 type = steps[0] == 'c' ? SDL_EVENT_MOUSE_BUTTON_UP : SDL_EVENT_KEY_UP;
      ASSERT_EQ(SDL_PeepEvents(&edge, 1, SDL_GETEVENT, type, type), 1);
      EXPECT_EQ(platform::window::test::TakeFolderPickAnswer(), "sample");
      platform::window::test::Tick();
      EXPECT_EQ(result.failures, 0U);
      EXPECT_EQ(result.completions, 1U);
    }
  }

  TEST_F(
    TestInputScriptTests,
    AnAdmittedKeyCannotKeepAnUnusedAnswerBeyondItsDispatch
  )
  {
    const auto window = CreateDummyWindow();
    ASSERT_NE(window, nullptr);
    ASSERT_TRUE(StartFixture("pick sample\nkey A\n"));
    platform::window::test::Tick();
    ASSERT_TRUE(platform::window::test::IsActive());
    platform::window::test::Tick();
    EXPECT_EQ(result.failures, 1U);
    EXPECT_EQ(result.completions, 0U);
    EXPECT_FALSE(platform::window::test::TakeFolderPickAnswer());
  }

  TEST_F(
    TestInputScriptTests,
    UnusedDialogAnswerFailsAndDoesNotEscapeTheScript
  )
  {
    ASSERT_TRUE(StartFixture("pick sample\n"));
    platform::window::test::Tick();
    EXPECT_EQ(result.failures, 1U);
    EXPECT_EQ(result.completions, 0U);
    EXPECT_FALSE(platform::window::test::TakeFolderPickAnswer());
  }

  TEST_F(
    TestInputScriptTests,
    ConsumedDialogAnswerAllowsSuccessfulCompletion
  )
  {
    ASSERT_TRUE(StartFixture("pick sample\ncon consume-pick\n", ConsumePick));
    platform::window::test::Tick();
    EXPECT_EQ(result.failures, 0U);
    EXPECT_EQ(result.completions, 1U);
    EXPECT_FALSE(platform::window::test::TakeFolderPickAnswer());
  }

  TEST_F(
    TestInputScriptTests,
    MissingVideoAndVideoLossCannotPassClipboardSteps
  )
  {
    ASSERT_TRUE(StartFixture("clip changed\nlog unexpected progress\n"));
    platform::window::test::Tick();
    EXPECT_EQ(result.failures, 1U);
    EXPECT_FALSE(result.ranLaterStep);

    result = {};
    ASSERT_TRUE(SDL_SetHintWithPriority(SDL_HINT_VIDEO_DRIVER, "dummy", SDL_HINT_OVERRIDE));
    ASSERT_TRUE(SDL_InitSubSystem(SDL_INIT_VIDEO)) << SDL_GetError();
    ASSERT_TRUE(SDL_SetClipboardText("original")) << SDL_GetError();
    ASSERT_TRUE(StartFixture("clip changed\ncon lose-clipboard\n", LoseClipboard));
    platform::window::test::Tick();
    EXPECT_EQ(result.failure, "clipboard lost its video session");
    EXPECT_EQ(result.failures, 1U);
    EXPECT_EQ(result.completions, 0U);
  }

  TEST_F(
    TestInputScriptTests,
    FinalQueuedClickCanConsumeThePreparedAnswerOnDispatch
  )
  {
    const auto window = CreateDummyWindow();
    ASSERT_NE(window, nullptr);
    ASSERT_TRUE(StartFixture("pick sample\nclick main 11 13\n"));
    platform::window::test::Tick();
    EXPECT_TRUE(platform::window::test::IsActive());
    EXPECT_EQ(result.failures, 0U);
    SDL_Event event{};
    ASSERT_EQ(SDL_PeepEvents(&event, 1, SDL_GETEVENT, SDL_EVENT_MOUSE_BUTTON_UP, SDL_EVENT_MOUSE_BUTTON_UP), 1);
    EXPECT_EQ(event.button.windowID, SDL_GetWindowID(window.get()));
    EXPECT_EQ(platform::window::test::TakeFolderPickAnswer(), "sample");
    EXPECT_FALSE(platform::window::test::TakeFolderPickAnswer());
    platform::window::test::Tick();
    EXPECT_EQ(result.completions, 1U);
    EXPECT_FALSE(platform::window::test::IsActive());
  }

  TEST_F(
    TestInputScriptTests,
    ASecondPendingPickCannotLeakAnAnswerToTheNextScript
  )
  {
    ASSERT_TRUE(StartFixture("pick cancel\npick other\nlog unexpected progress\n"));
    platform::window::test::Tick();
    EXPECT_EQ(result.failures, 1U);
    EXPECT_EQ(result.completions, 0U);
    EXPECT_FALSE(result.ranLaterStep);
    EXPECT_FALSE(platform::window::test::TakeFolderPickAnswer());
    ASSERT_TRUE(StartFixture("pick cancel\nwait 0\n"));
    platform::window::test::Tick();
    EXPECT_EQ(platform::window::test::TakeFolderPickAnswer(), "");
    platform::window::test::Tick();
    EXPECT_EQ(result.completions, 1U);
  }

  TEST_F(
    TestInputScriptTests,
    PickCancelWithTrailingWhitespaceStillCancelsExactly
  )
  {
    struct PickCase
    {
      const char* steps;
      const char* answer;
    };
    for (const auto& pickCase :
         {PickCase{"pick cancel \t\nwait 0\n", ""},
          PickCase{"pick cancelx \nwait 0\n", "cancelx "},
          PickCase{"pick cancel extra\nwait 0\n", "cancel extra"},
          PickCase{"pick Cancel\nwait 0\n", "Cancel"}}) {
      SCOPED_TRACE(pickCase.steps);
      result = {};
      ASSERT_TRUE(StartFixture(pickCase.steps));
      platform::window::test::Tick();
      const auto taken = platform::window::test::TakeFolderPickAnswer();
      ASSERT_TRUE(taken.has_value());
      EXPECT_EQ(*taken, pickCase.answer);
      EXPECT_FALSE(platform::window::test::TakeFolderPickAnswer());
      platform::window::test::Tick();
      EXPECT_EQ(result.completions, 1U);
      EXPECT_EQ(result.failures, 0U);
    }
  }

  TEST_F(
    TestInputScriptTests,
    ClipboardReadErrorNeverLooksLikeEmptyText
  )
  {
    ASSERT_TRUE(SDL_SetHintWithPriority(SDL_HINT_VIDEO_DRIVER, "dummy", SDL_HINT_OVERRIDE));
    ASSERT_TRUE(SDL_InitSubSystem(SDL_INIT_VIDEO)) << SDL_GetError();
    ASSERT_STREQ(SDL_GetCurrentVideoDriver(), "dummy");
    const char* types[] = {"text/plain;charset=utf-8"};
    for (const char* action : {"clipsave", "getclip"}) {
      SCOPED_TRACE(action);
      result = {};
      bool called = false;
      ASSERT_TRUE(SDL_SetClipboardData([](void* user, const char*, std::size_t* size) -> const void* {
        *static_cast<bool*>(user) = true;
        *size = 0;
        SDL_SetError("clipboard read refused");
        return nullptr;
      }, nullptr, &called, types, 1));
      const auto script = std::string{action} + "\nlog unexpected progress\n";
      ASSERT_TRUE(StartFixture(script.c_str()));
      platform::window::test::Tick();
      EXPECT_TRUE(called);
      EXPECT_EQ(result.failure, "could not read clipboard text");
      EXPECT_EQ(result.failures, 1U);
      EXPECT_EQ(result.completions, 0U);
      EXPECT_FALSE(result.ranLaterStep);
      EXPECT_TRUE(result.clipboard.empty());
      EXPECT_TRUE(SDL_HasClipboardText());
      ASSERT_TRUE(SDL_ClearClipboardData());
    }
  }

  TEST_F(
    TestInputScriptTests,
    PrivateClipboardIgnoresAnOldErrorAndLeavesEvenEmptyTextUntouched
  )
  {
    ASSERT_TRUE(SDL_SetHintWithPriority(SDL_HINT_VIDEO_DRIVER, "dummy", SDL_HINT_OVERRIDE));
    ASSERT_TRUE(SDL_InitSubSystem(SDL_INIT_VIDEO)) << SDL_GetError();
    ASSERT_STREQ(SDL_GetCurrentVideoDriver(), "dummy");
    for (const char* original : {"", "original"}) {
      SCOPED_TRACE(original);
      result = {};
      ASSERT_TRUE(SDL_SetClipboardText(original));
      ASSERT_TRUE(StartFixture("clipsave\nclip first\nclip temporary text\ngetclip\n"));
      SDL_SetError("unrelated stale error");
      platform::window::test::Tick();
      EXPECT_EQ(result.failures, 0U);
      EXPECT_EQ(result.completions, 1U);
      EXPECT_EQ(result.clipboard, "TESTINPUT clip: temporary text");
      char* const restored = SDL_GetClipboardText();
      EXPECT_STREQ(restored, original);
      SDL_free(restored);
    }
  }

  TEST_F(
    TestInputScriptTests,
    EmptyReadWithAdvertisedTextCannotOverwriteTheClipboard
  )
  {
    const auto window = CreateDummyWindow();
    ASSERT_NE(window, nullptr);
    const char* types[] = {"text/plain;charset=utf-8"};
    for (bool suppliesEmptyBuffer : {false, true}) {
      for (const auto* action : {"clipsave", "getclip"}) {
        SCOPED_TRACE(action);
        SCOPED_TRACE(suppliesEmptyBuffer);
        result = {};
        ASSERT_TRUE(SDL_SetClipboardData([](void* user, const char*, std::size_t* size) -> const void* {
          *size = 0;
          return *static_cast<bool*>(user) ? "" : nullptr;
        }, nullptr, &suppliesEmptyBuffer, types, 1));
        ASSERT_TRUE(SDL_HasClipboardText());
        const auto script = std::string{action} + "\nlog unexpected progress\n";
        ASSERT_TRUE(StartFixture(script.c_str()));
        platform::window::test::Tick();
        EXPECT_EQ(result.failure, "could not read clipboard text");
        EXPECT_EQ(result.failures, 1U);
        EXPECT_EQ(result.completions, 0U);
        EXPECT_FALSE(result.ranLaterStep);
        EXPECT_TRUE(SDL_HasClipboardText());
        EXPECT_TRUE(result.clipboard.empty());
        ASSERT_TRUE(SDL_ClearClipboardData());
      }
    }
  }

  TEST_F(
    TestInputScriptTests,
    PrivateTextCannotDiscardOtherClipboardFormats
  )
  {
    const auto window = CreateDummyWindow();
    ASSERT_NE(window, nullptr);
    const char* types[] = {"image/png", "text/plain;charset=utf-8"};
    for (const auto count : {1U, 2U}) {
      SCOPED_TRACE(count);
      result = {};
      unsigned calls = 0;
      ASSERT_TRUE(SDL_SetClipboardData([](void* context, const char* mime, std::size_t* size) -> const void* {
        ++*static_cast<unsigned*>(context);
        *size = 3;
        return std::string_view{mime} == "image/png" ? "png" : "old";
      }, nullptr, &calls, types, count));
      ASSERT_TRUE(SDL_HasClipboardData("image/png"));
      ASSERT_TRUE(StartFixture("clip replacement\ngetclip\n"));
      platform::window::test::Tick();
      EXPECT_EQ(result.failures, 0U);
      EXPECT_EQ(result.completions, 1U);
      EXPECT_EQ(result.clipboard, "TESTINPUT clip: replacement");
      EXPECT_STREQ(platform::window::PrivateClipboardText(), "replacement");
      platform::window::test::Stop();
      EXPECT_EQ(calls, 0U);
      for (unsigned index = 0; index < count; ++index) {
        std::size_t size = 0;
        const std::unique_ptr<void, decltype(&SDL_free)> data{SDL_GetClipboardData(types[index], &size), SDL_free};
        ASSERT_NE(data, nullptr);
        EXPECT_EQ(std::string_view(static_cast<const char*>(data.get()), size), index == 0 ? "png" : "old");
      }
      EXPECT_GE(calls, count);
      ASSERT_TRUE(SDL_ClearClipboardData());
    }
  }

  TEST_F(
    TestInputScriptTests,
    UnreadablePlainTextIsNotAnEmptyClipboard
  )
  {
    const auto window = CreateDummyWindow();
    ASSERT_NE(window, nullptr);
    const char* types[] = {"text/plain"};
    ASSERT_TRUE(SDL_SetClipboardData([](void*, const char*, std::size_t* size) -> const void* {
      *size = 3;
      return "old";
    }, nullptr, nullptr, types, 1));
    ASSERT_TRUE(SDL_HasClipboardData(types[0]));
    ASSERT_TRUE(StartFixture("clipsave\nlog unexpected progress\n"));
    platform::window::test::Tick();
    EXPECT_EQ(result.failure, "could not read clipboard text");
    EXPECT_EQ(result.failures, 1U);
    EXPECT_EQ(result.completions, 0U);
    EXPECT_FALSE(result.ranLaterStep);
    std::size_t size = 0;
    const std::unique_ptr<void, decltype(&SDL_free)> data{SDL_GetClipboardData(types[0], &size), SDL_free};
    ASSERT_NE(data, nullptr);
    EXPECT_EQ(std::string_view(static_cast<const char*>(data.get()), size), "old");
  }

  TEST_F(
    TestInputScriptTests,
    ScriptClipboardCannotPublishOrOverwriteAnExternalCopy
  )
  {
    const auto window = CreateDummyWindow();
    ASSERT_NE(window, nullptr);
    ASSERT_TRUE(SDL_SetClipboardText("before"));
    ASSERT_TRUE(StartFixture("clip private\nwait 0\ngetclip\n"));
    platform::window::test::Tick();
    ASSERT_TRUE(platform::window::test::IsActive());
    const std::unique_ptr<char, decltype(&SDL_free)> during{SDL_GetClipboardText(), SDL_free};
    EXPECT_STREQ(during.get(), "before");
    ASSERT_TRUE(SDL_SetClipboardText("other application"));
    platform::window::test::Tick();
    EXPECT_EQ(result.clipboard, "TESTINPUT clip: private");
    EXPECT_EQ(result.completions, 1U);
    EXPECT_EQ(result.failures, 0U);
    const std::unique_ptr<char, decltype(&SDL_free)> after{SDL_GetClipboardText(), SDL_free};
    EXPECT_STREQ(after.get(), "other application");
  }

  TEST_F(
    TestInputScriptTests,
    ClipboardWaitsForEachPotentialReaderBeforeReplacementAndCompletion
  )
  {
    const auto window = CreateDummyWindow();
    ASSERT_NE(window, nullptr);
    ASSERT_TRUE(SDL_SetClipboardText("before"));
    ASSERT_TRUE(StartFixture("clip first\nkey V ctrl\nclip second\nclick main 4 5\ngetclip\nkey V ctrl\n"));
    platform::window::test::Tick();
    ASSERT_TRUE(platform::window::test::IsActive());
    EXPECT_TRUE(SDL_HasEvent(SDL_EVENT_KEY_DOWN));
    EXPECT_FALSE(SDL_HasEvent(SDL_EVENT_MOUSE_BUTTON_DOWN));
    EXPECT_TRUE(result.clipboard.empty());
    SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
    platform::window::test::Tick();
    EXPECT_TRUE(SDL_HasEvent(SDL_EVENT_MOUSE_BUTTON_DOWN));
    EXPECT_TRUE(result.clipboard.empty());
    SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
    platform::window::test::Tick();
    EXPECT_EQ(result.clipboard, "TESTINPUT clip: second");
    EXPECT_TRUE(SDL_HasEvent(SDL_EVENT_KEY_DOWN));
    EXPECT_TRUE(platform::window::test::IsActive());
    SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
    platform::window::test::Tick();
    EXPECT_EQ(result.failures, 0U);
    EXPECT_EQ(result.completions, 1U);
  }

  TEST_F(
    TestInputScriptTests,
    OnlyExplicitClipboardSetupCutsOffTheDesktop
  )
  {
    const auto window = CreateDummyWindow();
    ASSERT_NE(window, nullptr);
    ASSERT_TRUE(SDL_SetClipboardText("desktop"));
    EXPECT_EQ(platform::window::PrivateClipboardText(), nullptr);
    EXPECT_FALSE(platform::window::TryWritePrivateClipboard("not captured"));
    ASSERT_TRUE(StartFixture("getclip\n"));
    platform::window::test::Tick();
    EXPECT_EQ(result.completions, 1U);
    EXPECT_EQ(result.failures, 0U);
    EXPECT_EQ(result.clipboard, "TESTINPUT clip: desktop");
    EXPECT_EQ(result.privateClipboardNotices, 0U);
    EXPECT_EQ(platform::window::PrivateClipboardText(), nullptr);
    EXPECT_FALSE(platform::window::TryWritePrivateClipboard("not captured"));

    result = {};
    ASSERT_TRUE(StartFixture("clipsave\nclipsave\nwait 0\ngetclip\nclip\n"));
    platform::window::test::Tick();
    EXPECT_STREQ(platform::window::PrivateClipboardText(), "desktop");
    ASSERT_TRUE(platform::window::TryWritePrivateClipboard("from the window"));
    platform::window::test::Tick();
    EXPECT_EQ(result.failures, 0U);
    EXPECT_EQ(result.completions, 1U);
    EXPECT_EQ(result.clipboard, "TESTINPUT clip: from the window");
    EXPECT_EQ(result.privateClipboardNotices, 1U);
    EXPECT_STREQ(platform::window::PrivateClipboardText(), "");
    EXPECT_TRUE(platform::window::TryWritePrivateClipboard("late developer window"));
    EXPECT_STREQ(platform::window::PrivateClipboardText(), "late developer window");
    platform::window::test::Stop();
    EXPECT_EQ(platform::window::PrivateClipboardText(), nullptr);
    EXPECT_FALSE(platform::window::TryWritePrivateClipboard("not captured"));
    const std::unique_ptr<char, decltype(&SDL_free)> after{SDL_GetClipboardText(), SDL_free};
    EXPECT_STREQ(after.get(), "desktop");
  }

  TEST_F(
    TestInputScriptTests,
    FailedScriptKeepsLateWritesPrivateUntilTheNextSession
  )
  {
    const auto window = CreateDummyWindow();
    ASSERT_NE(window, nullptr);
    ASSERT_TRUE(SDL_SetClipboardText("desktop"));
    ASSERT_TRUE(StartFixture("clip temporary\nkey V ctrl\nunknown\nlog unexpected progress\n"));
    platform::window::test::Tick();
    EXPECT_EQ(result.failures, 1U);
    EXPECT_EQ(result.completions, 0U);
    EXPECT_FALSE(result.ranLaterStep);
    EXPECT_TRUE(SDL_HasEvent(SDL_EVENT_KEY_DOWN));
    EXPECT_STREQ(platform::window::PrivateClipboardText(), "temporary");
    EXPECT_TRUE(platform::window::TryWritePrivateClipboard("queued copy"));
    SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
    result = {};
    ASSERT_TRUE(StartFixture("getclip\n"));
    EXPECT_EQ(platform::window::PrivateClipboardText(), nullptr);
    platform::window::test::Tick();
    EXPECT_EQ(result.clipboard, "TESTINPUT clip: desktop");
    EXPECT_EQ(result.completions, 1U);
    EXPECT_EQ(result.failures, 0U);
  }

  TEST_F(
    TestInputScriptTests,
    ClipboardCallbackCannotUndoApplicationShutdown
  )
  {
    const auto window = CreateDummyWindow();
    ASSERT_NE(window, nullptr);
    const char* types[] = {"text/plain;charset=utf-8"};
    for (const auto* step : {"getclip", "clipsave"}) {
      SCOPED_TRACE(step);
      result = {};
      ASSERT_TRUE(SDL_SetClipboardData([](void*, const char*, std::size_t* size) -> const void* {
        platform::window::test::Stop();
        *size = 3;
        return "old";
      }, nullptr, nullptr, types, 1));
      const auto script = std::string{step} + "\nlog unexpected progress\n";
      ASSERT_TRUE(StartFixture(script.c_str()));
      platform::window::test::Tick();
      EXPECT_EQ(result.failure, "application closed before script completion");
      EXPECT_EQ(result.failures, 1U);
      EXPECT_EQ(result.completions, 0U);
      EXPECT_EQ(result.privateClipboardNotices, 0U);
      EXPECT_TRUE(result.clipboard.empty());
      EXPECT_FALSE(result.ranLaterStep);
      EXPECT_EQ(platform::window::PrivateClipboardText(), nullptr);
      ASSERT_TRUE(SDL_ClearClipboardData());
    }
  }

  TEST_F(
    TestInputScriptTests,
    FinalCloseLeavesADispatchForThePendingPaste
  )
  {
    const auto window = CreateDummyWindow();
    ASSERT_NE(window, nullptr);
    ASSERT_TRUE(SDL_SetClipboardText("original"));
    ASSERT_TRUE(StartFixture("clip first\nkey V ctrl\nclose main\n"));
    platform::window::test::Tick();
    EXPECT_TRUE(SDL_HasEvent(SDL_EVENT_KEY_DOWN));
    EXPECT_FALSE(SDL_HasEvent(SDL_EVENT_WINDOW_CLOSE_REQUESTED));
    EXPECT_TRUE(platform::window::test::IsActive());
    SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
    platform::window::test::Tick();
    EXPECT_TRUE(SDL_HasEvent(SDL_EVENT_WINDOW_CLOSE_REQUESTED));
    EXPECT_EQ(result.failures, 0U);
    EXPECT_EQ(result.completions, 1U);
  }

  TEST_F(
    TestInputScriptTests,
    CommandMayEnterTheDebuggerOrExitOnlyAfterInputDispatch
  )
  {
    const auto window = CreateDummyWindow();
    ASSERT_NE(window, nullptr);
    for (const auto* steps :
         {"hold shift\nclick main 5 5\ncon exit\n",
          "clip x\nkey V ctrl\ncon exit\n",
          "con pause\nhold shift\nclick main 5 5\ncon exit\n",
          "con pause\nclip x\nkey V ctrl\ncon exit\n"}) {
      SCOPED_TRACE(steps);
      result = {};
      ASSERT_TRUE(StartFixture(steps, [](const char* command) {
        if (std::string_view{command} == "pause") {
          platform::window::test::TickWhilePaused();
          return true;
        }
        EXPECT_STREQ(command, "exit");
        ++result.resumeCommands;
        return true;
      }));
      platform::window::test::Tick();
      EXPECT_EQ(result.resumeCommands, 0U);
      EXPECT_EQ(result.completions, 0U);
      if (std::string_view{steps}.contains("clip x")) {
        EXPECT_TRUE(SDL_HasEvent(SDL_EVENT_KEY_DOWN));
        EXPECT_STREQ(platform::window::PrivateClipboardText(), "x");
      } else {
        EXPECT_TRUE(SDL_HasEvent(SDL_EVENT_MOUSE_BUTTON_DOWN));
        EXPECT_NE(SDL_GetModState() & SDL_KMOD_SHIFT, 0);
      }
      SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
      platform::window::test::Tick();
      platform::window::test::Stop();
      EXPECT_EQ(result.resumeCommands, 1U);
      EXPECT_EQ(result.completions, 1U);
      EXPECT_EQ(result.failures, 0U);
      SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
    }
  }

  TEST_F(
    TestInputScriptTests,
    PrivateWriteNeverEntersTheDesktopProvider
  )
  {
    const auto window = CreateDummyWindow();
    ASSERT_NE(window, nullptr);
    for (const char* type : {"text/plain", "text/plain;charset=utf-8"}) {
      SCOPED_TRACE(type);
      result = {};
      unsigned calls = 0;
      ASSERT_TRUE(SDL_SetClipboardData([](void* context, const char*, std::size_t* size) -> const void* {
        ++*static_cast<unsigned*>(context);
        *size = 0;
        platform::window::test::Stop();
        SDL_SetError("clipboard read refused");
        return nullptr;
      }, nullptr, &calls, &type, 1));
      ASSERT_TRUE(StartFixture("clip first\nclip replacement\ngetclip\n"));
      platform::window::test::Tick();
      EXPECT_EQ(result.failures, 0U);
      EXPECT_EQ(result.completions, 1U);
      EXPECT_EQ(result.privateClipboardNotices, 1U);
      EXPECT_EQ(result.clipboard, "TESTINPUT clip: replacement");
      platform::window::test::Stop();
      EXPECT_EQ(calls, 0U);
      EXPECT_TRUE(SDL_HasClipboardData(type));
      ASSERT_TRUE(SDL_ClearClipboardData());
    }
  }

  TEST_F(
    TestInputScriptTests,
    NetworkPanelCopyStaysPrivateUntilStopAndReportsTheDesktopResult
  )
  {
    const auto window = CreateDummyWindow();
    ASSERT_NE(window, nullptr);
    moho::network_diagnostics::PanelCopy desktop;
    EXPECT_FALSE(moho::NETDIAG_CopyText(&desktop, "before"));
    EXPECT_EQ(desktop.calls, 1U);
    EXPECT_EQ(desktop.text, "before");

    ASSERT_TRUE(StartFixture("clip private\n"));
    platform::window::test::Tick();
    ASSERT_EQ(result.completions, 1U);
    EXPECT_TRUE(moho::NETDIAG_CopyText(&desktop, "diagnostics\r\n"));
    EXPECT_STREQ(platform::window::PrivateClipboardText(), "diagnostics\r\n");
    EXPECT_TRUE(moho::NETDIAG_CopyText(&desktop, ""));
    EXPECT_STREQ(platform::window::PrivateClipboardText(), "");
    EXPECT_EQ(desktop.calls, 1U);
    EXPECT_EQ(desktop.text, "before");

    platform::window::test::Stop();
    desktop.succeeds = true;
    EXPECT_TRUE(moho::NETDIAG_CopyText(&desktop, "after"));
    EXPECT_EQ(desktop.calls, 2U);
    EXPECT_EQ(desktop.text, "after");
  }

  TEST_F(
    TestInputScriptTests,
    WindowCopyOnlyConsultsTheDesktopOutsidePrivateInput
  )
  {
    const auto window = CreateDummyWindow();
    ASSERT_NE(window, nullptr);
    unsigned attempts = 0;
    const auto denied = [&] {
      ++attempts;
      return false;
    };
    EXPECT_FALSE(platform::window::WriteWindowClipboard("ordinary", denied));
    EXPECT_EQ(attempts, 1U);
    ASSERT_TRUE(StartFixture("clip\n"));
    platform::window::test::Tick();
    ASSERT_EQ(result.completions, 1U);
    EXPECT_FALSE(platform::window::WriteWindowClipboard(nullptr, denied));
    EXPECT_STREQ(platform::window::PrivateClipboardText(), "");
    EXPECT_TRUE(platform::window::WriteWindowClipboard("log path", denied));
    EXPECT_STREQ(platform::window::PrivateClipboardText(), "log path");
    EXPECT_EQ(attempts, 1U);
    platform::window::test::Stop();
    EXPECT_FALSE(platform::window::WriteWindowClipboard("ordinary again", denied));
    EXPECT_EQ(attempts, 2U);
  }

  /**
   * A rejected release leaves no queue entry. Count attempts in the filter without
   * allocating, asserting or throwing across SDL's C boundary.
   */
  struct ReleaseTrace
  {
    std::array<SDL_Keycode, 4> keys{};
    unsigned keyUps = 0;
    unsigned buttonUps = 0;
    bool buttonFirst = false;
    bool refuseKeys = false;
  };

  bool SDLCALL TraceReleaseSubmissions(
    void* context,
    SDL_Event* event
  ) noexcept
  {
    auto& trace = *static_cast<ReleaseTrace*>(context);
    if (event->type == SDL_EVENT_MOUSE_BUTTON_UP) {
      ++trace.buttonUps;
      const auto mods = SDL_GetModState();
      trace.buttonFirst = event->button.button == SDL_BUTTON_LEFT && trace.keyUps == 0 && (mods & SDL_KMOD_SHIFT) &&
        (mods & SDL_KMOD_CTRL) && platform::window::test::IsModifierHeld(VK_SHIFT) &&
        platform::window::test::IsModifierHeld(VK_CONTROL);
    } else if (event->type == SDL_EVENT_KEY_UP) {
      if (trace.keyUps < trace.keys.size()) {
        trace.keys[trace.keyUps] = event->key.key;
      }
      ++trace.keyUps;
      return !trace.refuseKeys;
    }
    return true;
  }

  TEST_F(
    TestInputScriptTests,
    EmergencyReleasePreservesModifiersAndLeavesNoOwnershipOnRestart
  )
  {
    const auto window = CreateDummyWindow();
    ASSERT_NE(window, nullptr);
    enum class Exit
    {
      Failure,
      Stop,
      Throw
    };
    for (const auto exit : {Exit::Failure, Exit::Stop, Exit::Throw}) {
      SCOPED_TRACE(exit == Exit::Throw ? "throw" : exit == Exit::Stop ? "stop" : "failure");
      result = {};
      ReleaseTrace trace{.refuseKeys = exit == Exit::Throw};
      SDL_SetEventFilter(TraceReleaseSubmissions, &trace);
      ASSERT_TRUE(StartFixture(
        "hold shift ctrl\ndown main 10 10\ncon interrupt\nlog unexpected progress\n", [](const char*) -> bool {
        if (result.throwOnWarning) {
          throw std::runtime_error("original command");
        }
        return false;
      }
      ));
      platform::window::test::Tick();
      ASSERT_TRUE(platform::window::test::IsActive());
      ASSERT_NE(SDL_GetMouseState(nullptr, nullptr) & SDL_BUTTON_LMASK, 0U);
      if (exit == Exit::Stop) {
        platform::window::test::Stop();
      } else if (exit == Exit::Throw) {
        result.throwOnWarning = true;
        EXPECT_THROW(platform::window::test::Tick(), std::runtime_error);
        result.throwOnWarning = false;
      } else {
        platform::window::test::Tick();
      }
      SDL_SetEventFilter(nullptr, nullptr);
      EXPECT_FALSE(platform::window::test::IsActive());
      EXPECT_EQ(result.completions, 0U);
      EXPECT_FALSE(result.ranLaterStep);
      EXPECT_EQ(trace.buttonUps, 1U);
      EXPECT_TRUE(trace.buttonFirst);
      EXPECT_TRUE(SDL_HasEvent(SDL_EVENT_MOUSE_BUTTON_UP));
      if (exit == Exit::Throw) {
        EXPECT_EQ(trace.keyUps, 4U);
        EXPECT_EQ(trace.keys, (std::array<SDL_Keycode, 4>{SDLK_LCTRL, SDLK_LCTRL, SDLK_LSHIFT, SDLK_LSHIFT}));
        EXPECT_FALSE(SDL_HasEvents(SDL_EVENT_KEY_DOWN, SDL_EVENT_KEY_UP));
      } else {
        EXPECT_EQ(result.failures, 1U);
        EXPECT_EQ(trace.keyUps, 2U);
        EXPECT_EQ(trace.keys[0], SDLK_LCTRL);
        EXPECT_EQ(trace.keys[1], SDLK_LSHIFT);
        EXPECT_TRUE(SDL_HasEvent(SDL_EVENT_KEY_UP));
      }
      EXPECT_FALSE(platform::window::test::IsModifierHeld(VK_SHIFT));
      EXPECT_FALSE(platform::window::test::IsModifierHeld(VK_CONTROL));
      EXPECT_EQ(SDL_GetModState() & (SDL_KMOD_SHIFT | SDL_KMOD_CTRL), 0U);
      EXPECT_EQ(SDL_GetMouseState(nullptr, nullptr) & SDL_BUTTON_LMASK, 0U);

      SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
      result = {};
      ASSERT_TRUE(StartFixture("log recovered\n"));
      platform::window::test::Tick();
      EXPECT_EQ(result.failures, 0U);
      EXPECT_EQ(result.completions, 1U);
      EXPECT_FALSE(SDL_HasEvents(SDL_EVENT_KEY_DOWN, SDL_EVENT_KEY_UP));
      EXPECT_FALSE(SDL_HasEvent(SDL_EVENT_MOUSE_BUTTON_UP));
    }
  }
} // namespace scripted_input
