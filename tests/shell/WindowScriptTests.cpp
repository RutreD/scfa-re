// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// https://github.com/Draiget/scfa-re/blob/master/docs/development/SCRIPTED_INPUT.md#states-and-events
#include "moho/app/NetworkTray.h"
#include "moho/app/TestInputSession.h"
#include "moho/console/CConCommand.h"
#include "platform/PrivateClipboard.h"
#include "platform/Window.h"
#include "platform/sdl/TestInput.h"
#include "platform/sdl/ToolWindow.h"
#include "platform/shell/frame.h"
#include "scfa/core/utils/Logging.h"
#include "scripted-input/DummyMouseCapture.h"

#include <Windows.h>
#include <array>
#include <memory>
#include <sstream>
#include <string>
#include <imgui.h>
#include <imgui_impl_sdl3.h>
#include <SDL3/SDL.h>
#include <gtest/gtest.h>

extern "C" void SDL_SendMouseButtonClicks(
  Uint64 timestamp,
  SDL_Window* window,
  SDL_MouseID mouseID,
  Uint8 button,
  bool down,
  int clicks
);
extern "C" bool
SDL_SendKeyboardKey(Uint64 timestamp, SDL_KeyboardID keyboardID, int rawcode, SDL_Scancode scancode, bool down);

namespace
{
  namespace window = platform::window;
  namespace script = platform::window::test;

  class WindowScript : public testing::Test
  {
  protected:
    SDL_Window* owner = nullptr;
    unsigned reads = 0;

    void SetUp() override
    {
      ASSERT_TRUE(SDL_SetHintWithPriority(SDL_HINT_VIDEO_DRIVER, "dummy", SDL_HINT_OVERRIDE));
      ASSERT_TRUE(window::Init()) << SDL_GetError();
      ASSERT_STREQ(SDL_GetCurrentVideoDriver(), "dummy");
    }

    void TearDown() override
    {
      SDL_SetEventFilter(nullptr, nullptr);
      script::Stop();
      if (owner) {
        SDL_DestroyWindow(owner);
      }
      window::Shutdown();
    }
  };

  /**
   * The game's main window, on a window of the test's own.
   */
  class SizedFrame final : public ShellFrame
  {
  public:
    explicit SizedFrame(
      SDL_Window* const native
    )
    {
      SetTopLevel(native); // which it destroys with itself
    }
  };

  /**
   * The player can't drag the game's window smaller than its interface has a layout for (issue #880). A size that the
   * game sets, as with /windowed 1280 720, stays as it is.
   */
  TEST_F(
    WindowScript,
    AFrameTellsTheWindowSystemItsSmallestSize
  )
  {
    SDL_Window* const native = SDL_CreateWindow("Smallest size", 1600, 900, SDL_WINDOW_RESIZABLE);
    ASSERT_NE(native, nullptr);
    SizedFrame frame(native);
    frame.SetSizeHints(1024, 768);

    int width = 0;
    int height = 0;
    ASSERT_TRUE(SDL_GetWindowMinimumSize(native, &width, &height));
    EXPECT_EQ(width, 1024);
    EXPECT_EQ(height, 768);
    ASSERT_TRUE(SDL_SetWindowSize(native, 800, 600)); // as the window system does for a dragged edge
    ASSERT_TRUE(SDL_GetWindowSize(native, &width, &height));
    EXPECT_EQ(width, 1024);
    EXPECT_EQ(height, 768);

    window::SetBounds(native, -1, -1, 1280, 720);
    ASSERT_TRUE(SDL_GetWindowSize(native, &width, &height));
    EXPECT_EQ(width, 1280);
    EXPECT_EQ(height, 720);
    ASSERT_TRUE(SDL_GetWindowMinimumSize(native, &width, &height));
    EXPECT_EQ(width, 1024);
    EXPECT_EQ(height, 720);

    // A window that is smaller already, as on a small display, does not grow either.
    window::SetBounds(native, -1, -1, 800, 600);
    frame.SetSizeHints(1024, 768);
    ASSERT_TRUE(SDL_GetWindowSize(native, &width, &height));
    EXPECT_EQ(width, 800);
    EXPECT_EQ(height, 600);

    // Once it is larger again, the limit is back.
    window::SetBounds(native, -1, -1, 1920, 1080);
    ASSERT_TRUE(SDL_GetWindowSize(native, &width, &height));
    EXPECT_EQ(width, 1920);
    EXPECT_EQ(height, 1080);
    ASSERT_TRUE(SDL_GetWindowMinimumSize(native, &width, &height));
    EXPECT_EQ(width, 1024);
    EXPECT_EQ(height, 768);

    ShellFrame().SetSizeHints(1024, 768); // without a window it only remembers them
  }

  /**
   * A borrowed modifier contributes to the effective mask. Its physical edges must still be delivered once.
   */
  TEST_F(
    WindowScript,
    BorrowedShiftPhysicalUpStillPollsAndPhysicalCtrlOutlivesRelease
  )
  {
    owner = SDL_CreateWindow("Borrowed shift", 64, 64, 0);
    ASSERT_NE(owner, nullptr);
    window::SetKeyboardFocus(owner);
    ASSERT_TRUE(SDL_SendKeyboardKey(0, 1, 0, SDL_SCANCODE_LSHIFT, true));
    ASSERT_TRUE(SDL_GetKeyboardState(nullptr)[SDL_SCANCODE_LSHIFT]);
    SDL_FlushEvent(SDL_EVENT_KEY_DOWN);

    std::istringstream input{"hold shift\nwait 0\nwait 0\nrelease\nwait 0\n"};
    ASSERT_TRUE(script::Start(input, "borrowed shift poll", nullptr, {owner, owner}));
    script::Tick();
    EXPECT_TRUE(script::IsModifierHeld(VK_SHIFT));
    EXPECT_FALSE(SDL_HasEvents(SDL_EVENT_KEY_DOWN, SDL_EVENT_KEY_UP));

    const auto pollMouseClick = [this](const std::uint32_t expectedModifiers) {
      SDL_SendMouseButtonClicks(0, owner, 1, SDL_BUTTON_LEFT, true, 1);
      SDL_SendMouseButtonClicks(0, owner, 1, SDL_BUTTON_LEFT, false, 1);
      unsigned seen = 0;
      for (window::Event event{}; window::PollEvent(event); event = {}) {
        if (event.type == window::EventType::MouseDown || event.type == window::EventType::MouseUp) {
          EXPECT_EQ(event.type, seen == 0 ? window::EventType::MouseDown : window::EventType::MouseUp);
          EXPECT_EQ(event.button, window::kButtonLeft);
          EXPECT_EQ(event.modifiers, expectedModifiers);
          ++seen;
        }
      }
      EXPECT_EQ(seen, 2U);
    };

    // All four edges are read before the script ticks again.
    ASSERT_TRUE(SDL_SendKeyboardKey(0, 1, 0, SDL_SCANCODE_LSHIFT, false));
    ASSERT_TRUE(SDL_SendKeyboardKey(0, 1, 0, SDL_SCANCODE_LCTRL, true));
    ASSERT_FALSE(SDL_GetKeyboardState(nullptr)[SDL_SCANCODE_LSHIFT]);
    ASSERT_TRUE(SDL_GetKeyboardState(nullptr)[SDL_SCANCODE_LCTRL]);
    std::array<window::Event, 2> keys{};
    std::size_t seen = 0;
    for (window::Event event{}; window::PollEvent(event); event = {}) {
      if (event.type == window::EventType::KeyDown || event.type == window::EventType::KeyUp) {
        ASSERT_LT(seen, keys.size());
        keys[seen++] = event;
      }
    }
    ASSERT_EQ(seen, keys.size());
    EXPECT_EQ(keys[0].type, window::EventType::KeyUp);
    EXPECT_EQ(keys[0].virtualKey, VK_SHIFT);
    EXPECT_EQ(keys[1].type, window::EventType::KeyDown);
    EXPECT_EQ(keys[1].virtualKey, VK_CONTROL);
    EXPECT_EQ(keys[1].modifiers, window::kModifierShift | window::kModifierControl);
    pollMouseClick(window::kModifierShift | window::kModifierControl);
    EXPECT_TRUE(script::IsModifierHeld(VK_SHIFT));

    script::Tick();
    pollMouseClick(window::kModifierShift | window::kModifierControl);
    script::Tick();
    script::Tick();
    ASSERT_FALSE(script::IsActive());
    EXPECT_FALSE(script::IsModifierHeld(VK_SHIFT));
    unsigned shiftEdges = 0;
    for (window::Event event{}; window::PollEvent(event); event = {}) {
      if (
        (event.type == window::EventType::KeyDown || event.type == window::EventType::KeyUp) &&
        event.virtualKey == VK_SHIFT
      ) {
        ++shiftEdges;
      }
    }
    EXPECT_EQ(shiftEdges, 0U);
    ASSERT_TRUE(SDL_GetKeyboardState(nullptr)[SDL_SCANCODE_LCTRL]);
    EXPECT_EQ(SDL_GetModState() & SDL_KMOD_CTRL, SDL_KMOD_LCTRL);
    EXPECT_EQ(SDL_GetModState() & SDL_KMOD_SHIFT, 0U);
    pollMouseClick(window::kModifierControl);

    // Unmodified control: the real Ctrl up polls, and a click after it carries no modifiers.
    ASSERT_TRUE(SDL_SendKeyboardKey(0, 1, 0, SDL_SCANCODE_LCTRL, false));
    window::Event ctrlUp{};
    unsigned ctrlEdges = 0;
    for (window::Event event{}; window::PollEvent(event); event = {}) {
      if (event.type == window::EventType::KeyUp && event.virtualKey == VK_CONTROL) {
        ctrlUp = event;
        ++ctrlEdges;
      }
    }
    EXPECT_EQ(ctrlEdges, 1U);
    EXPECT_EQ(ctrlUp.type, window::EventType::KeyUp);
    EXPECT_EQ(SDL_GetModState() & (SDL_KMOD_SHIFT | SDL_KMOD_CTRL | SDL_KMOD_ALT), 0U);
    pollMouseClick(0);
  }

  TEST_F(
    WindowScript,
    PrivateCopiesUseTheWindowAdapterWithoutReadingOrWritingTheDesktop
  )
  {
    const char* types[] = {"text/plain;charset=utf-8"};
    ASSERT_TRUE(SDL_SetClipboardData([](void* context, const char*, std::size_t* size) -> const void* {
      ++*static_cast<unsigned*>(context);
      *size = 7;
      return "desktop";
    }, nullptr, &reads, types, 1));
    std::istringstream input{"clip first\n"};
    ASSERT_TRUE(script::Start(input, "private clipboard", nullptr, {}));
    script::Tick();
    ASSERT_FALSE(script::IsActive());
    EXPECT_EQ(window::GetClipboardText(), "first");
    EXPECT_FALSE(window::SetClipboardText(nullptr));
    EXPECT_EQ(window::GetClipboardText(), "first");
    ASSERT_TRUE(window::SetClipboardText(""));
    EXPECT_TRUE(window::GetClipboardText().empty());
    ASSERT_TRUE(window::SetClipboardText("after the last action"));
    EXPECT_EQ(window::GetClipboardText(), "after the last action");
    script::Stop();
    EXPECT_EQ(reads, 0U);
    EXPECT_EQ(window::GetClipboardText(), "desktop");
    EXPECT_GT(reads, 0U);
    ASSERT_TRUE(window::SetClipboardText("ordinary"));
    const std::unique_ptr<char, decltype(&SDL_free)> text{SDL_GetClipboardText(), SDL_free};
    EXPECT_STREQ(text.get(), "ordinary");
  }

  TEST_F(
    WindowScript,
    RegisteredLuaCommandsReportEmptyInputAndLeaveTheNextDispatchHealthy
  )
  {
    std::istringstream input{"clip\n"};
    ASSERT_TRUE(script::Start(input, "empty paste", nullptr, {}));
    script::Tick();
    ASSERT_NE(window::PrivateClipboardText(), nullptr);
    ASSERT_TRUE(window::GetClipboardText().empty());

    for (const char* command : {"LUA", "UI_Lua", "ExecutePasteBuffer"}) {
      SCOPED_TRACE(command);
      // An unknown command would also fail. Exercise the real registry and its handlers.
      ASSERT_NE(moho::CON_FindCommand(command), nullptr);
      EXPECT_FALSE(moho::CON_TryExecute(command));
      EXPECT_TRUE(moho::CON_TryExecute("CON_Echo"));
    }
  }

  TEST_F(
    WindowScript,
    EachPickerConsumesOnlyItsOwnReply
  )
  {
    // The unsupported driver blocks the real dialogs even if a picker misses its reply.
    ASSERT_TRUE(SDL_SetHintWithPriority(SDL_HINT_FILE_DIALOG_DRIVER, "no-native", SDL_HINT_OVERRIDE));
    std::istringstream input{"pick folder\nwait 0\npick document\nwait 0\npick cancel\nwait 0\npick cancel\nwait 0\n"};
    ASSERT_TRUE(script::Start(input, "pickers", nullptr, {}));

    std::string path = "before";
    script::Tick();
    ASSERT_TRUE(window::PickFolder("Folder", path));
    EXPECT_EQ(path, "folder");
    ASSERT_FALSE(script::TakeFolderPickAnswer());

    const auto pick = [](window::FileDialog action, const char* expected) {
      script::Tick();
      unsigned replies = 0;
      ASSERT_TRUE(window::PickFile(action, "save.txt", "Text", "txt", [&](const auto& file) {
        ++replies;
        ASSERT_TRUE(file.has_value()) << file.error();
        EXPECT_EQ(*file, expected);
      }));
      EXPECT_EQ(replies, 1U);
      EXPECT_FALSE(script::TakeFolderPickAnswer());
    };
    pick(window::FileDialog::kOpen, "document");
    pick(window::FileDialog::kSave, "");

    script::Tick();
    EXPECT_FALSE(window::PickFolder("Cancel", path));
    EXPECT_EQ(path, "folder");
    EXPECT_FALSE(script::TakeFolderPickAnswer());
    script::Tick();
    EXPECT_FALSE(script::IsActive());
  }

  TEST_F(
    WindowScript,
    TheDriverSeesOnlyPhysicalCaptureEvenIfTheScriptStopsDuringADrag
  )
  {
    scripted_input::DummyMouseCapture capture;
    ASSERT_TRUE(capture.installed);
    owner = SDL_CreateWindow("Capture", 64, 64, 0);
    ASSERT_NE(owner, nullptr);
    constexpr auto hint = SDL_HINT_MOUSE_AUTO_CAPTURE;
    for (const char* original : std::array<const char*, 3>{nullptr, "true", "false"}) {
      SCOPED_TRACE(original ? original : "unset");
      ASSERT_TRUE(SDL_SetHintWithPriority(hint, original, SDL_HINT_OVERRIDE));
      for (const bool stop : {false, true}) {
        SCOPED_TRACE(stop);
        std::istringstream input{"down main 9 13\nup main 9 13\n"};
        ASSERT_TRUE(script::Start(input, "driver capture", nullptr, {owner, owner}));
        script::Tick();
        ASSERT_TRUE(script::IsActive());
        SDL_PumpEvents();
        EXPECT_EQ(capture.takes, 0U);
        EXPECT_NE(SDL_GetMouseState(nullptr, nullptr) & SDL_BUTTON_LMASK, 0U);
        if (stop) {
          script::Stop();
        } else {
          script::Tick();
          ASSERT_TRUE(script::IsActive());
          script::Tick();
        }
        EXPECT_FALSE(script::IsActive());
        EXPECT_EQ(capture.takes, 0U);
        EXPECT_EQ(capture.drops, 0U);
        EXPECT_EQ(SDL_GetMouseState(nullptr, nullptr) & SDL_BUTTON_LMASK, 0U);
        EXPECT_STREQ(SDL_GetHint(hint), original);
        SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
      }
    }

    ASSERT_TRUE(SDL_SetHintWithPriority(hint, "1", SDL_HINT_OVERRIDE));
    SDL_SendMouseButtonClicks(0, owner, 1, SDL_BUTTON_LEFT, true, 1);
    ASSERT_EQ(capture.takes, 1U);
    ASSERT_NE(SDL_GetWindowFlags(owner) & SDL_WINDOW_MOUSE_CAPTURE, 0U);
    std::istringstream overlap{"down main 9 13 right\nwait 2000\n"};
    ASSERT_TRUE(script::Start(overlap, "physical capture", nullptr, {owner, owner}));
    script::Tick();
    EXPECT_FALSE(script::IsActive());
    EXPECT_EQ(SDL_GetMouseState(nullptr, nullptr), SDL_BUTTON_LMASK);
    EXPECT_EQ(capture.drops, 0U);
    SDL_SendMouseButtonClicks(0, owner, 1, SDL_BUTTON_LEFT, false, 1);
    EXPECT_EQ(capture.drops, 1U);
    SDL_ResetHint(hint);
  }

  TEST_F(
    WindowScript,
    APressOnAnotherWindowCannotChangeAutoCaptureWhileTheFirstWindowOwnsCapture
  )
  {
    scripted_input::DummyMouseCapture capture;
    ASSERT_TRUE(capture.installed);
    owner = SDL_CreateWindow("CaptureOwner", 64, 64, 0);
    ASSERT_NE(owner, nullptr);
    SDL_Window* view = SDL_CreateWindow("CaptureView", 64, 64, 0);
    ASSERT_NE(view, nullptr);
    constexpr auto hint = SDL_HINT_MOUSE_AUTO_CAPTURE;
    ASSERT_TRUE(SDL_SetHintWithPriority(hint, "1", SDL_HINT_OVERRIDE));
    SDL_SendMouseButtonClicks(0, owner, 1, SDL_BUTTON_LEFT, true, 1);
    ASSERT_EQ(capture.takes, 1U);
    ASSERT_NE(SDL_GetWindowFlags(owner) & SDL_WINDOW_MOUSE_CAPTURE, 0U);

    std::istringstream input{"move view 9 13\nwait 0\ndown view 9 13 right\n"};
    ASSERT_TRUE(script::Start(input, "cross-window capture", nullptr, {owner, view}));
    script::Tick();
    ASSERT_TRUE(script::IsActive());
    EXPECT_EQ(SDL_GetMouseFocus(), view);
    EXPECT_EQ(capture.drops, 0U);
    EXPECT_NE(SDL_GetWindowFlags(owner) & SDL_WINDOW_MOUSE_CAPTURE, 0U);

    script::Tick();
    EXPECT_FALSE(script::IsActive());
    EXPECT_EQ(SDL_GetMouseState(nullptr, nullptr), SDL_BUTTON_LMASK);
    EXPECT_STREQ(SDL_GetHint(hint), "1");
    EXPECT_EQ(capture.takes, 1U);
    EXPECT_EQ(capture.drops, 0U);
    EXPECT_NE(SDL_GetWindowFlags(owner) & SDL_WINDOW_MOUSE_CAPTURE, 0U);

    SDL_SendMouseButtonClicks(0, owner, 1, SDL_BUTTON_LEFT, false, 1);
    EXPECT_EQ(capture.drops, 1U);
    EXPECT_EQ(SDL_GetWindowFlags(owner) & SDL_WINDOW_MOUSE_CAPTURE, 0U);
    EXPECT_EQ(SDL_GetMouseState(nullptr, nullptr), 0U);
    script::Stop();
    SDL_ResetHint(hint);
    SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
    SDL_DestroyWindow(view);
  }

  struct CaptureTool final : platform::tools::ToolWindow
  {
    using ToolWindow::ToolWindow;
    using ToolWindow::SdlWindow;
    unsigned int frames = 0;
    bool leftHeld = false;
    bool dragging = false;
    bool rightHeld = false;
    bool rightDragging = false;
    bool controlHeld = false; // with a Mac's behaviour
    bool likeAMac = false;

    void Draw() override
    {
      controlHeld = ImGui::GetIO().KeySuper; // so ImGui names the Control key of a Mac
      rightHeld = ImGui::IsMouseDown(ImGuiMouseButton_Right);
      rightDragging = ImGui::IsMouseDragging(ImGuiMouseButton_Right, 1.0f);
      leftHeld = ImGui::IsMouseDown(ImGuiMouseButton_Left);
      dragging = ImGui::IsMouseDragging(ImGuiMouseButton_Left, 1.0f);
      if (++frames == 1) {
        auto& io = ImGui::GetIO();
        // The dummy framebuffer has one pixel per point. Keep the vector font ImGui chose on a Mac.
        if (io.ConfigMacOSXBehaviors) {
          ImGui::GetStyle().FontScaleMain = 2.0f;
        }
        // Give the dummy backend the capture policy of a desktop window.
        io.BackendFlags |= ImGuiBackendFlags_PlatformHasViewports;
        io.ConfigMacOSXBehaviors |= likeAMac;
        ImGui_ImplSDL3_SetMouseCaptureMode(ImGui_ImplSDL3_MouseCaptureMode_Enabled);
      }
    }
  };

  TEST_F(
    WindowScript,
    ToolCaptureFollowsTheQueuedPressAcrossAnEmergencyStop
  )
  {
    scripted_input::DummyMouseCapture capture;
    ASSERT_TRUE(capture.installed);
    for (const bool stopFirst : {false, true}) {
      SCOPED_TRACE(stopFirst);
      CaptureTool tool{"Capture", 128, 128};
      ASSERT_TRUE(tool.IsValid());
      tool.Show(true);
      auto* const target = tool.SdlWindow();
      const auto before = capture.takes;
      std::istringstream input{"down main 16 24\nwait 2000\n"};
      ASSERT_TRUE(script::Start(input, "tool capture", nullptr, {target, target}));
      script::Tick();
      ASSERT_TRUE(script::IsActive());

      // Return to the caller between down and up even if both are already in SDL.
      SDL_Event boundary{};
      boundary.type = SDL_EVENT_QUIT;
      ASSERT_TRUE(SDL_PushEvent(&boundary));
      if (stopFirst) {
        script::Stop();
      }
      window::Event event{};
      while (window::PollEvent(event) && event.type != window::EventType::Quit) {}
      ASSERT_EQ(event.type, window::EventType::Quit);
      tool.Show(true);
      ASSERT_TRUE(tool.leftHeld) << "the scripted press did not reach the tool";
      EXPECT_EQ(capture.takes, before);
      if (!stopFirst) {
        script::Stop();
      }
      ASSERT_TRUE(SDL_HasEvent(SDL_EVENT_MOUSE_BUTTON_UP));
      tool.Show(true);
      ASSERT_TRUE(tool.leftHeld) << "the tool let go before the release was dispatched";
      EXPECT_EQ(capture.takes, before);
      // One turn of the pump can end at SDL's own mark in the queue, with the release still behind it.
      for (int turn = 0; tool.leftHeld && turn < 4; ++turn) {
        while (window::PollEvent(event)) {}
        tool.Show(true);
      }
      ASSERT_FALSE(tool.leftHeld) << "the scripted release did not reach the tool";
      ASSERT_FALSE(SDL_HasEvent(SDL_EVENT_MOUSE_BUTTON_UP));
      EXPECT_EQ(capture.takes, before);

      SDL_Event physical{};
      physical.button.windowID = SDL_GetWindowID(target);
      physical.button.button = SDL_BUTTON_LEFT;
      for (const bool down : {true, false}) {
        physical.type = down ? SDL_EVENT_MOUSE_BUTTON_DOWN : SDL_EVENT_MOUSE_BUTTON_UP;
        physical.button.down = down;
        ASSERT_TRUE(SDL_PushEvent(&physical));
        while (window::PollEvent(event)) {}
        tool.Show(true);
        EXPECT_EQ(capture.takes, before + 1);
        EXPECT_EQ((SDL_GetWindowFlags(target) & SDL_WINDOW_MOUSE_CAPTURE) != 0, down);
      }
      EXPECT_EQ(capture.drops, before + 1);
      EXPECT_GE(tool.frames, 6U);
    }
  }

  TEST_F(
    WindowScript,
    ANewPressCannotCaptureTheOldDragBeforeTheToolConsumesItsRelease
  )
  {
    scripted_input::DummyMouseCapture capture;
    ASSERT_TRUE(capture.installed);
    CaptureTool tool{"Two presses", 128, 128};
    ASSERT_TRUE(tool.IsValid());
    tool.Show(true);
    auto* const target = tool.SdlWindow();
    window::Event event{};
    const auto poll = [&] {
      while (window::PollEvent(event)) {}
    };
    std::istringstream input{"down main 16 24\nmove main 48 48\nwait 2000\n"};
    ASSERT_TRUE(script::Start(input, "old drag", nullptr, {target, target}));
    script::Tick();
    poll();
    tool.Show(true);
    ASSERT_TRUE(tool.leftHeld);
    script::Tick();
    poll();
    tool.Show(true);
    ASSERT_TRUE(tool.dragging);
    ASSERT_EQ(capture.takes, 0U);

    // SDL dispatches both edges before the next tool frame. ImGui trickles them across two frames.
    script::Stop();
    SDL_Event physical{};
    physical.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
    physical.button.windowID = SDL_GetWindowID(target);
    physical.button.button = SDL_BUTTON_LEFT;
    physical.button.down = true;
    ASSERT_TRUE(SDL_PushEvent(&physical));
    poll();
    tool.Show(true);
    EXPECT_FALSE(tool.leftHeld);
    EXPECT_EQ(capture.takes, 0U);
    tool.Show(true);
    EXPECT_TRUE(tool.leftHeld);
    EXPECT_FALSE(tool.dragging);
    EXPECT_EQ(capture.takes, 1U);

    physical.type = SDL_EVENT_MOUSE_BUTTON_UP;
    physical.button.down = false;
    ASSERT_TRUE(SDL_PushEvent(&physical));
    poll();
    tool.Show(true);
    EXPECT_FALSE(tool.leftHeld);
    EXPECT_EQ(capture.drops, 1U);
  }

  /**
   * With a Mac's behaviour ImGui takes a left click with Control for a right one, and lets the right button go.
   */
  TEST_F(
    WindowScript,
    ANewPressWaitsForTheReleaseOfADragThatControlMadeARightOne
  )
  {
    scripted_input::DummyMouseCapture capture;
    ASSERT_TRUE(capture.installed);
    struct Case
    {
      const char* name;
      const char* steps;
      bool drags;
      bool controlFirst = false; // Control is let go before the button
      bool refused = false;      // SDL takes no release, so the script hands its own to the tool
    };
    for (const auto& [name, steps, drags, controlFirst, refused] : {
           Case{"a drag", "hold ctrl\ndown main 16 24\nmove main 48 48\nwait 2000\n", true},
           Case{"a click", "hold ctrl\ndown main 16 24\nwait 2000\n", false},
           Case{"Control goes first", "hold ctrl\ndown main 16 24\nmove main 48 48\nrelease\nwait 2000\n", true, true},
           Case{"a refused release", "hold ctrl\ndown main 16 24\nmove main 48 48\nwait 2000\n", true, false, true},
         }) {
      SCOPED_TRACE(name);
      CaptureTool tool{"Control click", 128, 128};
      ASSERT_TRUE(tool.IsValid());
      tool.likeAMac = true;
      tool.Show(true);
      auto* const target = tool.SdlWindow();
      const auto before = capture.takes;
      window::Event event{};
      const auto frame = [&] {
        // One turn of the pump can end at SDL's own mark in the queue, with a button still behind it.
        for (int turn = 0; turn < 4; ++turn) {
          while (window::PollEvent(event)) {}
          if (!SDL_HasEvents(SDL_EVENT_MOUSE_BUTTON_DOWN, SDL_EVENT_MOUSE_BUTTON_UP)) {
            break;
          }
        }
        tool.Show(true);
      };
      const auto ready = [&] {
        return tool.rightHeld && tool.rightDragging == drags && tool.controlHeld != controlFirst;
      };
      std::istringstream input{steps};
      ASSERT_TRUE(script::Start(input, "control click", nullptr, {target, target}));
      for (int turn = 0; turn < 12 && !ready(); ++turn) {
        script::Tick();
        frame();
      }
      ASSERT_TRUE(ready());
      ASSERT_FALSE(tool.leftHeld);
      tool.Show(true); // nothing waits any more
      ASSERT_EQ(capture.takes, before);

      if (refused) {
        SDL_SetEventFilter([](void*, SDL_Event* pushed) {
          return pushed->type != SDL_EVENT_MOUSE_BUTTON_UP;
        }, nullptr);
      }
      script::Stop();
      SDL_SetEventFilter(nullptr, nullptr);
      SDL_Event physical{};
      physical.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
      physical.button.windowID = SDL_GetWindowID(target);
      physical.button.button = SDL_BUTTON_LEFT;
      physical.button.down = true;
      ASSERT_TRUE(SDL_PushEvent(&physical));
      frame();
      EXPECT_FALSE(tool.rightHeld);
      EXPECT_EQ(capture.takes, before + (drags ? 0U : 1U)) << "the backend saw the old drag";
      tool.Show(true); // the frame after the release may take the mouse
      for (int turn = 0; turn < 4 && !tool.leftHeld; ++turn) {
        tool.Show(true);
      }
      EXPECT_TRUE(tool.leftHeld);
      EXPECT_EQ(capture.takes, before + 1);

      physical.type = SDL_EVENT_MOUSE_BUTTON_UP;
      physical.button.down = false;
      ASSERT_TRUE(SDL_PushEvent(&physical));
      frame();
      EXPECT_FALSE(tool.leftHeld);
    }
  }

  TEST_F(
    WindowScript,
    ARefusedReleaseCannotLeaveTheToolDraggingOrStealAPhysicalPress
  )
  {
    scripted_input::DummyMouseCapture capture;
    ASSERT_TRUE(capture.installed);
    for (const bool takeover : {false, true}) {
      SCOPED_TRACE(takeover);
      CaptureTool tool{"Recovery", 128, 128};
      ASSERT_TRUE(tool.IsValid());
      tool.Show(true);
      auto* const target = tool.SdlWindow();
      SDL_SetEventFilter([](void*, SDL_Event* event) {
        return event->type != SDL_EVENT_MOUSE_BUTTON_UP;
      }, nullptr);
      std::istringstream input{"down main 16 24\nwait 2000\n"};
      ASSERT_TRUE(script::Start(input, "tool refusal", nullptr, {target, target}));
      script::Tick();
      ASSERT_TRUE(script::IsActive());
      window::Event event{};
      const auto dispatch = [&] {
        while (window::PollEvent(event)) {}
        tool.Show(true);
      };
      dispatch();
      ASSERT_TRUE(tool.leftHeld);
      EXPECT_EQ(capture.takes, 0U);
      SDL_Event physical{};
      physical.button.windowID = SDL_GetWindowID(target);
      physical.button.button = SDL_BUTTON_LEFT;
      if (takeover) {
        // The new press has reached the tool by the time the old owner tries to clean up.
        physical.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
        physical.button.down = true;
        ASSERT_TRUE(SDL_PushEvent(&physical));
        dispatch();
        ASSERT_EQ(capture.takes, 1U);
      }
      script::Stop();
      SDL_SetEventFilter(nullptr, nullptr);
      EXPECT_FALSE(SDL_HasEvent(SDL_EVENT_MOUSE_BUTTON_UP));
      EXPECT_EQ(SDL_GetMouseState(nullptr, nullptr) & SDL_BUTTON_LMASK, 0U);
      tool.Show(true);
      EXPECT_EQ(tool.leftHeld, takeover);
      EXPECT_EQ(capture.drops, 0U);
      if (takeover) {
        physical.type = SDL_EVENT_MOUSE_BUTTON_UP;
        physical.button.down = false;
        ASSERT_TRUE(SDL_PushEvent(&physical));
        dispatch();
        EXPECT_FALSE(tool.leftHeld);
        EXPECT_EQ(capture.drops, 1U);
      }
    }
  }

  TEST_F(
    WindowScript,
    ToolWindowsSharePrivateTextAndRestoreTheirDesktopCallbacks
  )
  {
    struct Tool final : platform::tools::ToolWindow
    {
      using ToolWindow::ToolWindow;
      std::string received;
      const char* copy = nullptr;

      void Draw() override
      {
        if (const char* text = ImGui::GetClipboardText()) {
          received = text;
        }
        ImGui::SetClipboardText(copy);
      }
    };

    ASSERT_TRUE(SDL_SetClipboardText("desktop"));
    std::istringstream input{"clip private\n"};
    ASSERT_TRUE(script::Start(input, "tools", nullptr, {}));
    script::Tick();
    Tool first{"First", 128, 128};
    Tool second{"Second", 128, 128};
    first.copy = "from first";
    first.Show(true);
    EXPECT_EQ(first.received, "private");
    second.copy = "from second";
    second.Show(true);
    EXPECT_EQ(second.received, "from first");
    EXPECT_EQ(window::GetClipboardText(), "from second");

    script::Stop();
    EXPECT_EQ(window::GetClipboardText(), "desktop");
    first.copy = "ordinary";
    first.Show(true);
    EXPECT_EQ(first.received, "desktop");
    EXPECT_EQ(window::GetClipboardText(), "ordinary");
  }

  TEST_F(
    WindowScript,
    TranslatedButtonAndWheelKeepShiftUntilTheLastMouseUp
  )
  {
    owner = SDL_CreateWindow("Scripted input", 64, 64, 0);
    ASSERT_NE(owner, nullptr);
    std::istringstream input{"key 0x74\nhold shift\ndown main 9 11\nwheel main 9 11 -0.25\n"};
    ASSERT_TRUE(script::Start(input, "window dispatch", nullptr, {owner, owner}));
    using Type = window::EventType;
    constexpr std::array expected{
      Type::KeyDown, Type::KeyUp, Type::KeyDown, Type::MouseDown, Type::MouseWheel, Type::MouseUp, Type::KeyUp
    };
    std::size_t seen = 0;
    // The frame loop polls before each tick. Include the pump after the last queued release.
    for (std::size_t frame = 0; frame <= expected.size(); ++frame) {
      for (window::Event event{}; window::PollEvent(event); event = {}) {
        const bool key = event.type == Type::KeyDown || event.type == Type::KeyUp;
        if (!key && event.type != Type::MouseDown && event.type != Type::MouseWheel && event.type != Type::MouseUp) {
          continue;
        }
        SCOPED_TRACE(seen);
        ASSERT_LT(seen, expected.size());
        ASSERT_EQ(event.type, expected[seen]);
        EXPECT_EQ(event.window, owner);
        if (key) {
          EXPECT_EQ(event.virtualKey, seen < 2 ? VK_F5 : VK_SHIFT);
        } else {
          EXPECT_NE(event.modifiers & window::kModifierShift, 0U);
          EXPECT_EQ(event.buttonsDown, event.type == Type::MouseUp ? 0U : window::kLeftDown);
          EXPECT_EQ(event.x, 9);
          EXPECT_EQ(event.y, 11);
          if (event.type == Type::MouseWheel) {
            EXPECT_EQ(event.wheel, -0.25f);
          } else {
            EXPECT_EQ(event.button, window::kButtonLeft);
          }
        }
        ++seen;
      }
      if (!script::IsActive()) {
        break;
      }
      script::Tick();
    }
    EXPECT_EQ(seen, expected.size());
    EXPECT_FALSE(script::IsActive());
  }

  TEST_F(
    WindowScript,
    NativeReconciliationBetweenTickAndPollDoesNotCancelTheScriptsShift
  )
  {
    owner = SDL_CreateWindow("Modifier reconciliation", 64, 64, 0);
    ASSERT_NE(owner, nullptr);
    std::istringstream input{"hold shift\nclick main 9 11\nwheel main 9 11 -0.25\n"};
    ASSERT_TRUE(script::Start(input, "modifier pump", nullptr, {owner, owner}));
    using Type = window::EventType;
    unsigned seen = 0;
    for (unsigned frame = 0; frame < 6 && script::IsActive(); ++frame) {
      script::Tick();
      // Native event pumps may replace the instantaneous modifier mask before translation.
      SDL_SetModState(SDL_KMOD_NONE);
      for (window::Event event{}; window::PollEvent(event); event = {}) {
        if (event.type == Type::MouseDown || event.type == Type::MouseUp || event.type == Type::MouseWheel) {
          EXPECT_NE(event.modifiers & window::kModifierShift, 0U) << seen;
          ++seen;
        }
      }
    }
    EXPECT_EQ(seen, 3U);
    ASSERT_FALSE(script::IsActive());

    SDL_Event physical{};
    physical.type = SDL_EVENT_MOUSE_WHEEL;
    physical.wheel.windowID = SDL_GetWindowID(owner);
    physical.wheel.y = 1.0f;
    ASSERT_TRUE(SDL_PushEvent(&physical));
    window::Event plain{};
    ASSERT_TRUE(window::PollEvent(plain));
    EXPECT_EQ(plain.type, Type::MouseWheel);
    EXPECT_EQ(plain.modifiers & window::kModifierShift, 0U);
  }

#if !SCFA_PLATFORM_WINDOWS // The Win32 compatibility layer maintains its own key state on these systems.
  TEST_F(
    WindowScript,
    ARefusedReleaseClearsOnlyTheDeliveredPressWithoutDispatchingANewAction
  )
  {
    owner = SDL_CreateWindow("Dispatch cleanup", 80, 80, 0);
    ASSERT_NE(owner, nullptr);
    const auto poll = [] {
      using Type = window::EventType;
      unsigned edges = 0;
      for (window::Event event{}; window::PollEvent(event); event = {}) {
        if (
          event.type == Type::MouseDown || event.type == Type::MouseUp || event.type == Type::KeyDown ||
          event.type == Type::KeyUp
        ) {
          ++edges;
        }
      }
      return edges;
    };
    const auto down = [](const int key) {
      return (GetKeyState(key) & 0x8000) != 0;
    };
    for (const bool stop : {true, false}) {
      SCOPED_TRACE(stop);
      for (const bool refuse : {false, true}) {
        SCOPED_TRACE(refuse);
        std::istringstream input{"hold shift\ndown main 8 12\nwait 0\n"};
        ASSERT_TRUE(script::Start(input, "after dispatch", nullptr, {owner, owner}));
        script::Tick();
        ASSERT_EQ(poll(), 2U);
        ASSERT_TRUE(down(VK_SHIFT) && down(VK_LSHIFT) && down(VK_LBUTTON));
        if (refuse) {
          SDL_SetEventFilter([](void*, SDL_Event* event) {
            return event->type != SDL_EVENT_KEY_UP && event->type != SDL_EVENT_MOUSE_BUTTON_UP;
          }, nullptr);
        }
        unsigned releases = 0;
        if (stop) {
          script::Stop();
        } else {
          for (int pump = 0; pump < 3 && script::IsActive(); ++pump) {
            script::Tick();
            releases += poll();
          }
        }
        SDL_SetEventFilter(nullptr, nullptr);
        releases += poll();
        EXPECT_FALSE(script::IsActive());
        EXPECT_FALSE(script::IsModifierHeld(VK_SHIFT));
        EXPECT_EQ(SDL_GetModState() & SDL_KMOD_SHIFT, 0);
        EXPECT_EQ(SDL_GetMouseState(nullptr, nullptr) & SDL_BUTTON_LMASK, 0U);
        EXPECT_EQ(releases, refuse ? 0U : 2U);
        EXPECT_FALSE(down(VK_LSHIFT));
        EXPECT_FALSE(down(VK_SHIFT));
        EXPECT_FALSE(down(VK_LBUTTON));
      }
    }
  }

  /**
   * A side release can be accepted or refused. Both paths must preserve the opposite side.
   */
  TEST_F(
    WindowScript,
    ReleasingOneModifierSideKeepsTheGenericKeyWhileTheOtherSideStaysDown
  )
  {
    owner = SDL_CreateWindow("Modifier sides", 64, 64, 0);
    ASSERT_NE(owner, nullptr);
    window::SetKeyboardFocus(owner);
    struct Modifier
    {
      const char* name;
      int generic;
      int left;
      int right;
      SDL_Scancode leftScan;
      SDL_Scancode rightScan;
    };
    const Modifier modifiers[] = {
      {"shift", VK_SHIFT, VK_LSHIFT, VK_RSHIFT, SDL_SCANCODE_LSHIFT, SDL_SCANCODE_RSHIFT},
      {"ctrl", VK_CONTROL, VK_LCONTROL, VK_RCONTROL, SDL_SCANCODE_LCTRL, SDL_SCANCODE_RCTRL},
      {"alt", VK_MENU, VK_LMENU, VK_RMENU, SDL_SCANCODE_LALT, SDL_SCANCODE_RALT},
    };
    const auto down = [](const int key) {
      return (GetKeyState(key) & 0x8000) != 0;
    };
    const auto drain = [] {
      for (window::Event event{}; window::PollEvent(event); event = {}) {}
    };
    const auto finishScript = [&] {
      for (int pump = 0; pump < 8 && script::IsActive(); ++pump) {
        script::Tick();
        drain();
      }
      drain();
    };

    // The other side order, with real physical edges only: the right side goes up first.
    for (const auto& modifier : modifiers) {
      SCOPED_TRACE(modifier.name);
      ASSERT_TRUE(SDL_SendKeyboardKey(0, 1, 0, modifier.leftScan, true));
      drain();
      ASSERT_TRUE(SDL_SendKeyboardKey(0, 1, 0, modifier.rightScan, true));
      drain();
      ASSERT_TRUE(down(modifier.left) && down(modifier.right) && down(modifier.generic));
      ASSERT_TRUE(SDL_SendKeyboardKey(0, 1, 0, modifier.rightScan, false));
      drain();
      EXPECT_FALSE(down(modifier.right));
      EXPECT_TRUE(down(modifier.left));
      EXPECT_TRUE(down(modifier.generic));
      ASSERT_TRUE(SDL_SendKeyboardKey(0, 1, 0, modifier.leftScan, false));
      drain();
      EXPECT_FALSE(down(modifier.left));
      EXPECT_FALSE(down(modifier.generic));
    }

    // The script releases its left side while the physical right side stays held.
    for (const bool refuse : {false, true}) {
      SCOPED_TRACE(refuse);
      for (const auto& modifier : modifiers) {
        SCOPED_TRACE(modifier.name);
        const std::string hold = std::string{"hold "} + modifier.name + "\nwait 0\nrelease\nwait 0\n";
        std::istringstream input{hold};
        ASSERT_TRUE(script::Start(input, "modifier sides", nullptr, {owner, owner}));
        script::Tick();
        drain();
        ASSERT_TRUE(script::IsModifierHeld(modifier.generic));
        ASSERT_TRUE(down(modifier.left) && down(modifier.generic));
        ASSERT_TRUE(SDL_SendKeyboardKey(0, 1, 0, modifier.rightScan, true));
        drain();
        ASSERT_TRUE(down(modifier.right) && down(modifier.generic));
        if (refuse) {
          SDL_SetEventFilter([](void*, SDL_Event* event) {
            return event->type != SDL_EVENT_KEY_UP;
          }, nullptr);
        }
        finishScript();
        SDL_SetEventFilter(nullptr, nullptr);
        drain();
        ASSERT_FALSE(script::IsActive());
        EXPECT_FALSE(script::IsModifierHeld(modifier.generic));
        EXPECT_FALSE(down(modifier.left));
        EXPECT_TRUE(down(modifier.right));
        EXPECT_TRUE(down(modifier.generic));
        ASSERT_TRUE(SDL_SendKeyboardKey(0, 1, 0, modifier.rightScan, false));
        drain();
        EXPECT_FALSE(down(modifier.right));
        EXPECT_FALSE(down(modifier.generic));
      }
    }
  }
#endif

  TEST_F(
    WindowScript,
    TheAppSessionReleasesInputOnceOnNormalExitAndOnExceptions
  )
  {
    owner = SDL_CreateWindow("Scripted input", 64, 64, 0);
    ASSERT_NE(owner, nullptr);
    enum class Exit
    {
      Normal,
      DuringStart,
      DuringPump
    };
    struct Interrupted
    {};
    for (const auto exit : {Exit::Normal, Exit::DuringStart, Exit::DuringPump}) {
      SCOPED_TRACE(static_cast<int>(exit));
      std::istringstream input{"clip private\nhold shift\nwait 0\n"};
      bool interrupted = false;
      try {
        moho::TestInputSession session;
        const bool launched = session.Start([&] {
          const bool started = script::Start(input, "app lifetime", nullptr, {owner, owner});
          if (started && exit == Exit::DuringStart) {
            throw Interrupted{};
          }
          return started;
        });
        ASSERT_TRUE(launched);
        script::Tick();
        ASSERT_TRUE(script::IsActive());
        ASSERT_TRUE(script::IsModifierHeld(VK_SHIFT));
        ASSERT_STREQ(window::PrivateClipboardText(), "private");
        if (exit == Exit::DuringPump) {
          throw Interrupted{};
        }
        session.Close();
        EXPECT_FALSE(script::IsActive());
        session.Close();
      } catch (const Interrupted&) {
        interrupted = true;
      }
      EXPECT_EQ(interrupted, exit != Exit::Normal);
      EXPECT_FALSE(script::IsActive());
      EXPECT_FALSE(script::IsModifierHeld(VK_SHIFT));
      EXPECT_EQ(window::PrivateClipboardText(), nullptr);

      SDL_Event keys[3]{};
      const int count = SDL_PeepEvents(keys, 3, SDL_GETEVENT, SDL_EVENT_KEY_DOWN, SDL_EVENT_KEY_UP);
      if (exit == Exit::DuringStart) {
        EXPECT_EQ(count, 0);
      } else {
        ASSERT_EQ(count, 2);
        EXPECT_EQ(keys[0].type, SDL_EVENT_KEY_DOWN);
        EXPECT_EQ(keys[1].type, SDL_EVENT_KEY_UP);
        EXPECT_EQ(keys[1].key.scancode, SDL_SCANCODE_LSHIFT);
        EXPECT_EQ(keys[1].key.windowID, SDL_GetWindowID(owner));
      }
    }
  }

  TEST_F(
    WindowScript,
    AppTeardownRunsExactlyOnceAndPreservesTheFirstFailure
  )
  {
    struct CloseError
    {};
    struct TeardownError
    {};
    constexpr auto stopWithError = [] {
      script::Stop();
      throw CloseError{};
    };
    unsigned calls = 0;
    const auto failTeardown = [&] {
      ++calls;
      EXPECT_FALSE(script::IsActive());
      throw TeardownError{};
    };

    moho::TestInputSession empty;
    EXPECT_THROW(empty.CloseThenTearDownApp(failTeardown), TeardownError);
    EXPECT_EQ(calls, 1U);
    for (const bool both : {true, false}) {
      SCOPED_TRACE(both);
      std::istringstream input{"wait 0\n"};
      moho::TestInputSession<stopWithError> session;
      ASSERT_TRUE(session.Start([&] {
        return script::Start(input, "app teardown", nullptr, {});
      }));
      calls = 0;
      EXPECT_THROW(
        session.CloseThenTearDownApp([&] {
        if (both) {
          failTeardown();
        }
        ++calls;
        EXPECT_FALSE(script::IsActive());
        EXPECT_TRUE(window::IsInitialized());
        window::Shutdown();
      }),
        CloseError
      );
      EXPECT_EQ(calls, 1U);
      EXPECT_EQ(window::IsInitialized(), both);
      EXPECT_NO_THROW(session.Close());
    }
  }

  TEST_F(
    WindowScript,
    OnlyARegisteredSessionCanResumeFromTheApplicationLog
  )
  {
    const auto start = [] {
      std::istringstream input{"waitlog session-ready\nclip resumed\n"};
      return script::Start(input, "log receipt", nullptr, {});
    };
    moho::TestInputSession session;
    ASSERT_TRUE(session.Start(start));
    script::Tick();
    ASSERT_TRUE(script::IsActive());
    scfa::Logf("session-starting");
    script::Tick();
    ASSERT_TRUE(script::IsActive());
    scfa::Logf("application session-ready");
    script::Tick();
    EXPECT_FALSE(script::IsActive());
    EXPECT_STREQ(window::PrivateClipboardText(), "resumed");
    session.Close();

    ASSERT_TRUE(start());
    script::Tick();
    scfa::Logf("application session-ready");
    script::Tick();
    EXPECT_TRUE(script::IsActive());
    EXPECT_EQ(window::PrivateClipboardText(), nullptr);
  }

#if !SCFA_PLATFORM_WINDOWS
  /**
   * The dummy driver counts desktop reads. Empty text means the diagnostics were unavailable.
   */
  TEST_F(
    WindowScript,
    NetworkPanelLogCopyWritesPrivateNonemptyTextWithoutTouchingTheDesktop
  )
  {
    const char* types[] = {"text/plain;charset=utf-8"};
    ASSERT_TRUE(SDL_SetClipboardData([](void* context, const char*, std::size_t* size) -> const void* {
      ++*static_cast<unsigned*>(context);
      *size = 7;
      return "desktop";
    }, nullptr, &reads, types, 1));

    EXPECT_FALSE(moho::NETDIAG_CopyText(nullptr, "network log\r\n"));
    EXPECT_EQ(window::PrivateClipboardText(), nullptr);
    EXPECT_FALSE(moho::NETDIAG_CopyText(nullptr, ""));

    std::istringstream input{"clip first\n"};
    ASSERT_TRUE(script::Start(input, "private panel copy", nullptr, {}));
    script::Tick();
    ASSERT_FALSE(script::IsActive());
    ASSERT_STREQ(window::PrivateClipboardText(), "first");

    EXPECT_TRUE(moho::NETDIAG_CopyText(nullptr, "network log\r\n"));
    EXPECT_STREQ(window::PrivateClipboardText(), "network log\r\n");
    EXPECT_FALSE(moho::NETDIAG_CopyText(nullptr, ""));
    EXPECT_STREQ(window::PrivateClipboardText(), "network log\r\n");

    script::Stop();
    EXPECT_EQ(window::PrivateClipboardText(), nullptr);
    EXPECT_FALSE(moho::NETDIAG_CopyText(nullptr, "network log\r\n"));
    EXPECT_FALSE(moho::NETDIAG_CopyText(nullptr, ""));
    EXPECT_EQ(window::PrivateClipboardText(), nullptr);

    EXPECT_EQ(reads, 0U);
    EXPECT_EQ(window::GetClipboardText(), "desktop");
    EXPECT_GT(reads, 0U);
  }
#endif
} // namespace
