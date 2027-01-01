// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// https://github.com/Draiget/scfa-re/blob/master/docs/development/SCRIPTED_INPUT.md#states-and-events
#include "platform/Window.h"
#include "platform/sdl/TestInput.h"
#include "platform/sdl/ToolWindow.h"

#include <Windows.h>
#include <sstream>
#include <imgui.h>
#include <SDL3/SDL.h>
#include <gtest/gtest.h>

extern "C" bool
SDL_SendKeyboardKey(Uint64 timestamp, SDL_KeyboardID keyboardID, int rawcode, SDL_Scancode scancode, bool down);

namespace
{
  namespace window = platform::window;
  namespace script = platform::window::test;

  /**
   * A distinct keyboard id marks the explicit physical press, as a real device would.
   */
  constexpr SDL_KeyboardID kPhysicalKeyboardId = 1;

  class ToolModifierRelease : public testing::Test
  {
  protected:
    void SetUp() override
    {
      ASSERT_TRUE(SDL_SetHintWithPriority(SDL_HINT_VIDEO_DRIVER, "dummy", SDL_HINT_OVERRIDE));
      ASSERT_TRUE(window::Init()) << SDL_GetError();
      ASSERT_STREQ(SDL_GetCurrentVideoDriver(), "dummy");
    }

    void TearDown() override
    {
      // A failed assertion must not leave the KEY_UP filter installed for the next case.
      SDL_SetEventFilter(nullptr, nullptr);
      script::Stop();
      window::Shutdown();
    }
  };

  /**
   * @brief The real dummy-driver tool window, recording the modifier state ImGui gives its frame.
   */
  struct ModifierTool final : platform::tools::ToolWindow
  {
    using ToolWindow::ToolWindow;
    using ToolWindow::SdlWindow;
    unsigned int frames = 0;
    bool receivedA = false;
    bool shiftHeld = false;
    bool altHeld = false;
    bool closeRequested = false;
    ImGuiKeyChord mods = ImGuiMod_None;

    void Draw() override
    {
      receivedA |= ImGui::IsKeyDown(ImGuiKey_A);
      shiftHeld = ImGui::IsKeyDown(ImGuiKey_LeftShift);
      altHeld = ImGui::IsKeyDown(ImGuiKey_LeftAlt);
      mods = ImGui::GetIO().KeyMods;
      if (++frames == 1) {
        auto& io = ImGui::GetIO();
        // The dummy framebuffer has one pixel per point. Keep the vector font ImGui chose on a Mac.
        if (io.ConfigMacOSXBehaviors) {
          ImGui::GetStyle().FontScaleMain = 2.0f;
        }
      }
    }

    bool closeOnShift = false;

    bool ClosesWithKey(
      const int key,
      std::uint32_t
    ) override
    {
      return closeOnShift && key == VK_SHIFT;
    }

    void OnCloseRequested() override
    {
      closeRequested = true;
      Show(false);
    }
  };

  /**
   * @brief An explicit physical modifier edge for the tool window, on its own keyboard id.
   */
  void PushPhysicalModifier(
    SDL_Window* const target,
    const SDL_Keycode key,
    const SDL_Scancode scancode,
    const SDL_Keymod modifiers,
    const bool down
  )
  {
    SDL_Event physical{};
    physical.type = down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
    physical.key.windowID = SDL_GetWindowID(target);
    physical.key.which = kPhysicalKeyboardId;
    physical.key.key = key;
    physical.key.scancode = scancode;
    physical.key.mod = modifiers;
    physical.key.down = down;
    ASSERT_TRUE(SDL_PushEvent(&physical));
  }

  /**
   * @brief Drains the window system's events into the tool, then draws one tool frame.
   */
  void DispatchAndShow(
    ModifierTool& tool
  )
  {
    window::Event event{};
    while (window::PollEvent(event)) {}
    tool.Show(true);
  }

  /**
   * @brief Two frames, the count the key path needs for ImGui to apply a delivered edge.
   */
  void ShowTwoFrames(
    ModifierTool& tool
  )
  {
    tool.Show(true);
    tool.Show(true);
  }

  TEST_F(
    ToolModifierRelease,
    AnAcceptedReleaseClearsTheToolShiftWithinTwoFrames
  )
  {
    ModifierTool tool{"Accepted release", 128, 128};
    ASSERT_TRUE(tool.IsValid());
    tool.Show(true);
    auto* const target = tool.SdlWindow();
    ASSERT_NE(target, nullptr);

    std::istringstream input{"hold shift\nwait 2000\n"};
    ASSERT_TRUE(script::Start(input, "accepted release", nullptr, {target, target}));
    script::Tick();
    ASSERT_TRUE(script::IsActive());
    DispatchAndShow(tool);
    ASSERT_TRUE(tool.shiftHeld);
    EXPECT_NE(tool.mods & ImGuiMod_Shift, ImGuiMod_None);

    script::Stop();
    EXPECT_FALSE(script::IsActive());
    DispatchAndShow(tool);
    tool.Show(true);
    EXPECT_FALSE(tool.shiftHeld);
    EXPECT_EQ(tool.mods & ImGuiMod_Shift, ImGuiMod_None);
    EXPECT_FALSE(tool.closeRequested);
    EXPECT_TRUE(tool.IsShown());
  }

  TEST_F(
    ToolModifierRelease,
    ARefusedReleaseCannotLeaveTheToolShiftHeld
  )
  {
    for (const bool takeover : {false, true}) {
      SCOPED_TRACE(takeover);
      // Every KEY_UP admission refuses for the whole release, both script attempts included.
      SDL_SetEventFilter([](void*, SDL_Event* event) {
        return event->type != SDL_EVENT_KEY_UP;
      }, nullptr);
      ModifierTool tool{"Refused release", 128, 128};
      ASSERT_TRUE(tool.IsValid());
      tool.closeOnShift = !takeover;
      tool.Show(true);
      auto* const target = tool.SdlWindow();
      ASSERT_NE(target, nullptr);

      std::istringstream input{"hold shift\nwait 2000\n"};
      ASSERT_TRUE(script::Start(input, "refused release", nullptr, {target, target}));
      script::Tick();
      ASSERT_TRUE(script::IsActive());
      DispatchAndShow(tool);
      ASSERT_TRUE(tool.shiftHeld);
      EXPECT_NE(tool.mods & ImGuiMod_Shift, ImGuiMod_None);

      if (takeover) {
        // The explicit physical press has reached the tool before the script's release is refused.
        PushPhysicalModifier(target, SDLK_LSHIFT, SDL_SCANCODE_LSHIFT, SDL_KMOD_LSHIFT, true);
        DispatchAndShow(tool);
        ASSERT_TRUE(tool.shiftHeld);
      }
      script::Stop();
      EXPECT_FALSE(SDL_HasEvent(SDL_EVENT_KEY_UP));
      SDL_SetEventFilter(nullptr, nullptr);
      ShowTwoFrames(tool);
      // The physical press owns the next up edge; without one, the tool's own copy ends here.
      EXPECT_EQ(tool.shiftHeld, takeover);
      EXPECT_EQ((tool.mods & ImGuiMod_Shift) != ImGuiMod_None, takeover);
      EXPECT_FALSE(tool.closeRequested);
      EXPECT_TRUE(tool.IsShown());
      if (takeover) {
        PushPhysicalModifier(target, SDLK_LSHIFT, SDL_SCANCODE_LSHIFT, SDL_KMOD_NONE, false);
        DispatchAndShow(tool);
        ShowTwoFrames(tool);
        EXPECT_FALSE(tool.shiftHeld);
        EXPECT_EQ(tool.mods & ImGuiMod_Shift, ImGuiMod_None);
        EXPECT_FALSE(tool.closeRequested);
        EXPECT_TRUE(tool.IsShown());
      }
    }
    SDL_SetEventFilter(nullptr, nullptr);
  }

  TEST_F(
    ToolModifierRelease,
    EndingABorrowedShiftClearsTheToolMaskWithoutInventingAnUp
  )
  {
    ModifierTool tool{"Borrowed release", 128, 128};
    ASSERT_TRUE(tool.IsValid());
    tool.Show(true);
    auto* const target = tool.SdlWindow();
    ASSERT_EQ(SDL_GetKeyboardFocus(), target);
    ASSERT_TRUE(SDL_SendKeyboardKey(0, kPhysicalKeyboardId, 0, SDL_SCANCODE_LSHIFT, true));
    DispatchAndShow(tool);
    ASSERT_TRUE(tool.shiftHeld);

    std::istringstream input{"hold shift\nwait 0\nrelease\n"};
    ASSERT_TRUE(script::Start(input, "borrowed release", nullptr, {target, target}));
    script::Tick();
    ASSERT_FALSE(SDL_HasEvent(SDL_EVENT_KEY_DOWN));
    ASSERT_TRUE(SDL_SendKeyboardKey(0, kPhysicalKeyboardId, 0, SDL_SCANCODE_LSHIFT, false));
    DispatchAndShow(tool);
    EXPECT_FALSE(tool.shiftHeld);
    EXPECT_NE(tool.mods & ImGuiMod_Shift, ImGuiMod_None);

    script::Tick();
    EXPECT_FALSE(script::IsActive());
    EXPECT_FALSE(SDL_HasEvent(SDL_EVENT_KEY_UP));
    ShowTwoFrames(tool);
    EXPECT_FALSE(tool.shiftHeld);
    EXPECT_EQ(tool.mods & ImGuiMod_Shift, ImGuiMod_None);
    EXPECT_FALSE(tool.closeRequested);
  }

  TEST_F(
    ToolModifierRelease,
    ARefusedShiftReleaseLeavesTheHeldAlternateModifierAlone
  )
  {
    ModifierTool tool{"Refused shift", 128, 128};
    ASSERT_TRUE(tool.IsValid());
    tool.Show(true);
    auto* const target = tool.SdlWindow();
    ASSERT_NE(target, nullptr);
    SDL_SetEventFilter([](void*, SDL_Event* event) {
      return event->type != SDL_EVENT_KEY_UP;
    }, nullptr);

    std::istringstream input{"hold shift\nwait 2000\n"};
    ASSERT_TRUE(script::Start(input, "refused shift release", nullptr, {target, target}));
    script::Tick();
    ASSERT_TRUE(script::IsActive());
    DispatchAndShow(tool);
    ASSERT_TRUE(tool.shiftHeld);

    // The alternate modifier is a physical press of its own, held across the refused release.
    PushPhysicalModifier(target, SDLK_LALT, SDL_SCANCODE_LALT, SDL_KMOD_LALT | SDL_KMOD_LSHIFT, true);
    DispatchAndShow(tool);
    ASSERT_TRUE(tool.altHeld);
    EXPECT_NE(tool.mods & ImGuiMod_Alt, ImGuiMod_None);

    script::Stop();
    EXPECT_FALSE(SDL_HasEvent(SDL_EVENT_KEY_UP));
    SDL_SetEventFilter(nullptr, nullptr);
    ShowTwoFrames(tool);
    EXPECT_FALSE(tool.shiftHeld);
    EXPECT_EQ(tool.mods & ImGuiMod_Shift, ImGuiMod_None);
    EXPECT_TRUE(tool.altHeld);
    EXPECT_NE(tool.mods & ImGuiMod_Alt, ImGuiMod_None);
    EXPECT_FALSE(tool.closeRequested);
    EXPECT_TRUE(tool.IsShown());

    PushPhysicalModifier(target, SDLK_LALT, SDL_SCANCODE_LALT, SDL_KMOD_NONE, false);
    DispatchAndShow(tool);
    ShowTwoFrames(tool);
    EXPECT_FALSE(tool.altHeld);
    EXPECT_EQ(tool.mods & ImGuiMod_Alt, ImGuiMod_None);
    EXPECT_FALSE(tool.closeRequested);
    EXPECT_TRUE(tool.IsShown());
  }
  TEST_F(
    ToolModifierRelease,
    AToolThatSawOnlyTheMaskLetsGoWhenAnotherWindowEndsTheHold
  )
  {
    enum class End
    {
      Accepted,
      Rejected,
      StopBeforeDispatch
    };
    for (const auto end : {End::Accepted, End::Rejected, End::StopBeforeDispatch}) {
      SCOPED_TRACE(static_cast<int>(end));
      ModifierTool other{"Secondary", 128, 128};
      ModifierTool owner{"Primary", 128, 128};
      ASSERT_TRUE(owner.IsValid() && other.IsValid());
      other.Show(true);
      owner.Show(true);
      window::SetKeyboardFocus(owner.SdlWindow());
      // Consume the initial focus changes before the chord. A focus loss clears ImGui's held state.
      DispatchAndShow(other);
      ShowTwoFrames(owner);
      ASSERT_EQ(SDL_GetKeyboardFocus(), owner.SdlWindow());
      ASSERT_EQ(other.mods & ImGuiMod_Shift, ImGuiMod_None);

      std::istringstream input{"hold shift\nkey @view A\nwait 0\nrelease\n"};
      ASSERT_TRUE(script::Start(input, "cross-window release", nullptr, {owner.SdlWindow(), other.SdlWindow()}));
      script::Tick();
      ASSERT_TRUE(script::IsActive());
      if (end == End::StopBeforeDispatch) {
        script::Stop();
      } else {
        DispatchAndShow(other);
        ShowTwoFrames(other);
        ShowTwoFrames(owner);
        ASSERT_TRUE(owner.shiftHeld);
        ASSERT_FALSE(other.shiftHeld);
        ASSERT_NE(other.mods & ImGuiMod_Shift, ImGuiMod_None);
        if (end == End::Rejected) {
          SDL_SetEventFilter([](void*, SDL_Event* event) {
            return event->type != SDL_EVENT_KEY_UP;
          }, nullptr);
        }
        script::Tick();
        EXPECT_EQ(SDL_HasEvent(SDL_EVENT_KEY_UP), end == End::Accepted);
        SDL_SetEventFilter(nullptr, nullptr);
      }
      DispatchAndShow(other);
      ShowTwoFrames(owner);
      ShowTwoFrames(other);
      script::Tick();
      EXPECT_FALSE(script::IsActive());
      EXPECT_TRUE(other.receivedA);
      EXPECT_FALSE(owner.shiftHeld);
      EXPECT_FALSE(other.shiftHeld);
      EXPECT_EQ(owner.mods & ImGuiMod_Shift, ImGuiMod_None);
      EXPECT_EQ(other.mods & ImGuiMod_Shift, ImGuiMod_None);
      EXPECT_FALSE(owner.closeRequested || other.closeRequested);
    }
  }

  /**
   * Send through SDL to update its physical array, then direct the actual hardware edge to the
   * next receiver without a focus-loss reset obscuring which receiver retires the first press.
   */
  TEST_F(
    ToolModifierRelease,
    APhysicalShiftInAnotherReceiverCannotInheritTheFirstReceiversPress
  )
  {
    for (const bool sameTool : {false, true}) {
      SCOPED_TRACE(sameTool);
      ModifierTool owner{"Original", 128, 128};
      ModifierTool other{"Next", 128, 128};
      ASSERT_TRUE(owner.IsValid() && other.IsValid());
      other.Show(true);
      owner.Show(true);
      window::SetKeyboardFocus(owner.SdlWindow());
      DispatchAndShow(owner);
      ShowTwoFrames(other);
      std::istringstream input{"hold shift\nwait 0\nrelease\n"};
      ASSERT_TRUE(script::Start(input, "hardware takeover", nullptr, {owner.SdlWindow(), other.SdlWindow()}));
      script::Tick();
      DispatchAndShow(owner);
      ASSERT_TRUE(owner.shiftHeld);
      auto& receiver = sameTool ? owner : other;
      for (const bool down : {true, false}) {
        ASSERT_TRUE(SDL_SendKeyboardKey(0, kPhysicalKeyboardId, 0, SDL_SCANCODE_LSHIFT, down));
        ASSERT_EQ(SDL_GetKeyboardState(nullptr)[SDL_SCANCODE_LSHIFT], down);
        SDL_Event edge{};
        const auto type = down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
        ASSERT_EQ(SDL_PeepEvents(&edge, 1, SDL_GETEVENT, type, type), 1);
        edge.key.windowID = SDL_GetWindowID(receiver.SdlWindow());
        ASSERT_TRUE(SDL_PushEvent(&edge));
        DispatchAndShow(receiver);
        if (down) {
          ASSERT_TRUE(receiver.shiftHeld);
          script::Tick();
          ASSERT_FALSE(SDL_HasEvent(SDL_EVENT_KEY_UP));
          ShowTwoFrames(owner);
          ShowTwoFrames(other);
          EXPECT_TRUE(receiver.shiftHeld);
          EXPECT_EQ(owner.shiftHeld, sameTool);
        }
      }
      ShowTwoFrames(owner);
      ShowTwoFrames(other);
      EXPECT_FALSE(owner.shiftHeld || other.shiftHeld);
      EXPECT_EQ((owner.mods | other.mods) & ImGuiMod_Shift, ImGuiMod_None);
      script::Tick();
      EXPECT_FALSE(script::IsActive());
    }
  }
} // namespace
