// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation (issue #412): see ToolWindow.h.

#include "platform/sdl/ToolWindow.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <string_view>
#include <utility>
#include <vector>

#include <SDL3/SDL.h>

#include "imgui.h"
#include "imgui_impl_sdl3.h"
#include "imgui_impl_sdlrenderer3.h"
#include "imgui_internal.h"

#include "scfa/core/utils/Logging.h"
#include "platform/PrivateClipboard.h"
#include "platform/Window.h"
#include "platform/sdl/MouseButtonEdge.h"
#include "platform/sdl/TestInput.h"
#include "platform/sdl/ToolWindowOwner.h"
#include "platform/sdl/WindowSdlPlatform.h"
#include "platform/sdl/scripted-input/Dispatch.h"

namespace platform::tools
{
  namespace
  {
    std::vector<ToolWindow*> gToolWindows;
    bool gHookInstalled = false;

    /**
     * A font with more than ImGui's built-in Latin glyphs, for log lines and Lua sources in other
     * scripts: the first of the system's that exists. ImGui 1.92 makes glyphs as they are drawn.
     */
    void AddSystemFont(
      ImGuiIO& io
    )
    {
      static const char* const kCandidates[] = {
#if SCFA_PLATFORM_WINDOWS
        "C:\\Windows\\Fonts\\consola.ttf",
        "C:\\Windows\\Fonts\\cour.ttf",
#else
        "/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf",
        "/usr/share/fonts/TTF/DejaVuSansMono.ttf",
        "/usr/share/fonts/dejavu/DejaVuSansMono.ttf",
        "/usr/share/fonts/truetype/liberation/LiberationMono-Regular.ttf",
#endif
      };
      for (const char* const path : kCandidates) {
        if (FILE* const file = std::fopen(path, "rb"); file != nullptr) {
          std::fclose(file);
          if (io.Fonts->AddFontFromFileTTF(path, 15.0f) != nullptr) {
            return;
          }
        }
      }
      (void)io.Fonts->AddFontDefault();
    }
    /**
     * A frame at most this often while the window gets input, and for content changes alone.
     */
    constexpr Uint64 kInputFrameMs = 16u;
    constexpr Uint64 kContentFrameMs = 100u;
    /**
     * How long after an event the window keeps the input rate: ImGui's tooltip delay (0.4 s by
     * default) and hover states need frames with no event of their own.
     */
    constexpr Uint64 kInputSettleMs = 1000u;
    /**
     * ImGui applies a scroll request or a new layout one frame after the one that asked.
     */
    constexpr int kContentFrames = 2;

    /**
     * Whether SDL minimizes this window as soon as another one takes the keyboard: full screen in a display mode of its
     * own. Not on Wayland, and on X11 not under a Wayland desktop, where a mode is only made to look like one.
     */
    [[nodiscard]] bool MinimizesOnFocusLoss(
      SDL_Window* const window
    )
    {
      if (
        window == nullptr || (SDL_GetWindowFlags(window) & SDL_WINDOW_FULLSCREEN) == 0 ||
        SDL_GetWindowFullscreenMode(window) == nullptr
      ) {
        return false;
      }
      const std::string_view driver = SDL_GetCurrentVideoDriver();
      return driver != "wayland" && (driver != "x11" || SDL_getenv("WAYLAND_DISPLAY") == nullptr);
    }

    /**
     * The SDL backend's capture choice for the current context, rebuilt from public state because it
     * offers a setter and no getter: it captures only on the drivers it also marks
     * PlatformHasViewports, EnabledAfterDrag on X11 and Enabled elsewhere. Read from this context's
     * own IO, so each context gets its own choice back.
     */
    [[nodiscard]] ImGui_ImplSDL3_MouseCaptureMode OriginalMouseCaptureMode()
    {
      if ((ImGui::GetIO().BackendFlags & ImGuiBackendFlags_PlatformHasViewports) == 0) {
        return ImGui_ImplSDL3_MouseCaptureMode_Disabled;
      }
      const char* const driver = SDL_GetCurrentVideoDriver();
      if (driver != nullptr && std::string_view(driver) == "x11") {
        return ImGui_ImplSDL3_MouseCaptureMode_EnabledAfterDrag;
      }
      return ImGui_ImplSDL3_MouseCaptureMode_Enabled;
    }
  } // namespace

  // The tool receives its events after submission, sometimes after the script has already stopped.
  // Only a scripted tool owns this storage. Other windows take the ordinary ImGui path.
  struct ToolWindow::ScriptedMouse
  {
    std::vector<SDL_MouseButtonEvent> pending;
    std::array<Uint64, 3> delivered{};
    int throughRelease = 0;
    bool suppressed = false;

    [[nodiscard]] bool Take(
      const SDL_MouseButtonEvent& press
    )
    {
      const auto it = std::lower_bound(
        pending.begin(), pending.end(), press.timestamp, [](const SDL_MouseButtonEvent& item, const Uint64 timestamp) {
        return item.timestamp < timestamp;
      }
      );
      if (it == pending.end() || !window::sdl::SameMouseButtonEdge(*it, press)) {
        return false;
      }
      // SDL preserves order. Skip earlier deliveries without shifting a run of clicks.
      if (it + 1 == pending.end()) {
        pending.clear();
      } else {
        it->type = SDL_EVENT_FIRST;
      }
      return true;
    }

    /**
     * `before`: how many events waited for the tool's next frame before ImGui got this one.
     */
    void Follow(
      const SDL_MouseButtonEvent& button,
      const int before
    )
    {
      if (button.button >= SDL_BUTTON_LEFT && button.button <= SDL_BUTTON_RIGHT) {
        auto& stamp = delivered[button.button - SDL_BUTTON_LEFT];
        if (stamp && !button.down) {
          // The backend tests for a drag at one point. A lone up with no drag can never start
          // one. Let the next physical click take capture at once in that case.
          constexpr std::array buttons{ImGuiMouseButton_Left, ImGuiMouseButton_Middle, ImGuiMouseButton_Right};
          const auto& waiting = ImGui::GetCurrentContext()->InputEventsQueue;
          const int queued = waiting.Size;
          // The button that ImGui lets go need not be SDL's: on a Mac a left click with Control is a right one.
          int released = buttons[button.button - SDL_BUTTON_LEFT];
          if (queued > before && waiting.back().Type == ImGuiInputEventType_MouseButton) {
            released = waiting.back().MouseButton.Button;
          }
          if (queued > 1 || ImGui::IsMouseDragging(released, 1.0f)) {
            throughRelease = queued;
          }
        }
        stamp = button.down && Take(button) ? button.timestamp : 0;
      }
      UpdateCapture();
    }

    void AfterFrame(
      const ImGuiContext& context
    )
    {
      // NewFrame moves a prefix to the trail. Later arrivals must not extend the wait.
      throughRelease = std::clamp(throughRelease - context.InputEventsTrail.Size, 0, context.InputEventsQueue.Size);
      if (!throughRelease) {
        UpdateCapture();
      }
    }

    void UpdateCapture()
    {
      // The SDL backend checks capture before ImGui consumes input. On X11 it can still see the old drag.
      const bool active = throughRelease || std::ranges::any_of(delivered, [](const Uint64 stamp) {
        return stamp != 0;
      });
      if (active != suppressed) {
        ImGui_ImplSDL3_SetMouseCaptureMode(
          active ? ImGui_ImplSDL3_MouseCaptureMode_Disabled : OriginalMouseCaptureMode()
        );
        suppressed = active;
      }
    }
  };

  namespace
  {
    /**
     * A real release still belongs to the physical key. Only cancellation of a
     * delivered script press needs to lift a sided key in addition to its mask.
     */
    struct ToolModifier
    {
      SDL_Keycode key;
      SDL_Keymod left;
      SDL_Keymod right;
      ImGuiKey mask;
      ImGuiKey side;
    };

    constexpr ToolModifier kToolModifiers[] = {
      {SDLK_LSHIFT, SDL_KMOD_LSHIFT, SDL_KMOD_RSHIFT, ImGuiMod_Shift, ImGuiKey_LeftShift},
      {SDLK_LCTRL, SDL_KMOD_LCTRL, SDL_KMOD_RCTRL, ImGuiMod_Ctrl, ImGuiKey_LeftCtrl},
      {SDLK_LALT, SDL_KMOD_LALT, SDL_KMOD_RALT, ImGuiMod_Alt, ImGuiKey_LeftAlt},
    };

    void ClearToolModifiers(
      ImGuiContext* const context,
      const SDL_Keymod delivered,
      const SDL_Keymod ended,
      const SDL_Keycode cancelled
    )
    {
      ImGuiContext* const prior = ImGui::GetCurrentContext();
      ImGui::SetCurrentContext(context);
      auto& io = ImGui::GetIO();
      for (const auto& modifier : kToolModifiers) {
        if (modifier.key == cancelled || (ended & delivered & modifier.left) != 0) {
          io.AddKeyEvent(modifier.mask, (delivered & modifier.right) != 0);
        }
        if (modifier.key == cancelled) {
          io.AddKeyEvent(modifier.side, false);
        }
      }
      ImGui::SetCurrentContext(prior);
    }
  } // namespace

  // The window system's hook (WindowSdlPlatform.h): an event for a tool window goes to its ImGui.
  bool HandleToolEvent(
    SDL_Event& event
  )
  {
    SDL_Window* const window = SDL_GetWindowFromEvent(&event);
    if (window == nullptr) {
      return false;
    }
    for (ToolWindow* const tool : gToolWindows) {
      if (tool->mWindow != window) {
        continue;
      }
      if (event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) {
        tool->OnCloseRequested();
        return true;
      }
      ImGuiContext* const previous = ImGui::GetCurrentContext();
      ImGui::SetCurrentContext(tool->mContext);
      const int before = tool->mContext->InputEventsQueue.Size;
      // The release of the key that closes the window too: until ImGui hears of it, the key is held for it.
      const bool processed = ImGui_ImplSDL3_ProcessEvent(&event);
      if (
        processed && tool->mScriptedMouse &&
        (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN || event.type == SDL_EVENT_MOUSE_BUTTON_UP)
      ) {
        tool->mScriptedMouse->Follow(event.button, before);
      }
      const bool isKey = event.type == SDL_EVENT_KEY_DOWN || event.type == SDL_EVENT_KEY_UP;
      namespace steps = platform::window::test::steps;
      if (auto* const script = isKey && processed ? steps::Receiving() : nullptr) {
        // Retire only the delivered side and its aggregate. Sending an ordinary up
        // through FollowClosingKey would operate the tool on a refused release.
        const auto cancel =
          [](const SDL_WindowID id, const SDL_Keycode key, const SDL_Scancode scan, const SDL_Keymod delivered) {
          auto* const target = SDL_GetWindowFromID(id);
          for (auto* const owner : gToolWindows) {
            if (!target || owner->mWindow != target) {
              continue;
            }
            if (owner->mClosingKey == scan) {
              owner->mClosingKey = 0;
            }
            ClearToolModifiers(owner->mContext, delivered, SDL_KMOD_NONE, key);
            return;
          }
        };
        tool->mScriptModifiers = steps::ObserveToolModifier(*script, event.key, cancel);
      }
      if (processed && event.type == SDL_EVENT_KEY_UP) {
        auto& pending = tool->mPendingMask;
        const auto& key = event.key;
        if (
          pending.timestamp && key.timestamp == pending.timestamp && key.key == pending.key && key.which == 0 &&
          key.raw == 0 && !key.repeat && !key.down
        ) {
          // The last admitted up is the last use of this mask in the tool's SDL queue.
          if (pending.ended) {
            ClearToolModifiers(tool->mContext, key.mod, pending.ended, SDLK_UNKNOWN);
          }
          pending = {};
        }
      }
      const bool closed = isKey && tool->FollowClosingKey(event.key);
      ImGui::SetCurrentContext(previous);
      if (closed) {
        return true;
      }
      // Input, a resize or an expose: draw at the input rate for a while.
      tool->mInputUntilTicks = SDL_GetTicks() + kInputSettleMs;
      return true;
    }
    return false;
  }

  ToolWindow::ToolWindow(
    const char* const utf8Title,
    const int width,
    const int height
  )
  {
    if (!platform::window::IsInitialized()) {
      return;
    }
    mWindow =
      SDL_CreateWindow(utf8Title != nullptr ? utf8Title : "", width, height, SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIDDEN);
    if (mWindow == nullptr) {
      scfa::Warnf("Tool window \"%s\": %s", utf8Title != nullptr ? utf8Title : "", SDL_GetError());
      return;
    }
    // SDL's software renderer, not its default GPU one: a GPU renderer opens a second graphics device
    // (Direct3D 11 on Windows) next to the game's, and an injected overlay can crash creating it (#418).
    mRenderer = SDL_CreateRenderer(mWindow, SDL_SOFTWARE_RENDERER);
    if (mRenderer == nullptr) {
      scfa::Warnf("Tool window \"%s\": no renderer: %s", utf8Title != nullptr ? utf8Title : "", SDL_GetError());
      SDL_DestroyWindow(mWindow);
      mWindow = nullptr;
      return;
    }
    // The game sets the pace; a tool window never waits for the display.
    (void)SDL_SetRenderVSync(mRenderer, 0);
    (void)SDL_StartTextInput(mWindow);

    ImGuiContext* const previous = ImGui::GetCurrentContext();
    mContext = ImGui::CreateContext();
    ImGui::SetCurrentContext(mContext);
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    // Lines and circles lie where they did before Dear ImGui 1.93. https://github.com/ocornut/imgui/issues/9504
    io.ConfigDebugDrawListDefaultsToStrokeLegacy = true;
    // An idle window isn't drawn, so a blinking caret would stop in whichever phase it was.
    io.ConfigInputTextCursorBlink = false;
    ImGui::StyleColorsDark();
    // SDL_SOFTWARE_RENDERER samples SDL_RenderGeometry with nearest-neighbor filtering,
    // whereas ImGui's smooth lines are textures that require bilinear filtering (otherwise 1px lines
    // such as InputText carets get a stray pixel hook at one end). Without them lines have hard edges.
    io.Fonts->Flags |= ImFontAtlasFlags_NoBakedLines;
    AddSystemFont(io);
    (void)ImGui_ImplSDL3_InitForSDLRenderer(mWindow, mRenderer);
    // The SDL backend bypasses the main window's clipboard. Keep its own callbacks
    // per context so it still owns the lifetime of any desktop text it returns.
    auto& clipboard = ImGui::GetPlatformIO();
    mReadDesktopClipboard = clipboard.Platform_GetClipboardTextFn;
    mWriteDesktopClipboard = clipboard.Platform_SetClipboardTextFn;
    clipboard.Platform_ClipboardUserData = this;
    clipboard.Platform_GetClipboardTextFn = [](ImGuiContext* context) -> const char* {
      if (const char* const text = window::PrivateClipboardText()) {
        return text;
      }
      const auto* const owner = static_cast<ToolWindow*>(ImGui::GetPlatformIO().Platform_ClipboardUserData);
      return owner->mReadDesktopClipboard ? owner->mReadDesktopClipboard(context) : nullptr;
    };
    clipboard.Platform_SetClipboardTextFn = [](ImGuiContext* context, const char* text) {
      (void)window::WriteWindowClipboard(text, [context, text] {
        const auto* const owner = static_cast<ToolWindow*>(ImGui::GetPlatformIO().Platform_ClipboardUserData);
        if (!owner->mWriteDesktopClipboard) {
          return false;
        }
        owner->mWriteDesktopClipboard(context, text);
        return true;
      });
    };
    (void)ImGui_ImplSDLRenderer3_Init(mRenderer);
    ImGui::SetCurrentContext(previous);

    if (!gHookInstalled) {
      platform::window::sdl::SetToolEventHook(&HandleToolEvent);
      window::test::SetToolPressHook([](const window::test::ToolPress change, const SDL_MouseButtonEvent& press) {
        using window::test::ToolPress;
        auto* const target = SDL_GetWindowFromID(press.windowID);
        for (auto* const tool : gToolWindows) {
          if (tool->mWindow != target) {
            continue;
          }
          auto& mouse = tool->mScriptedMouse;
          if (change == ToolPress::Prepare) {
            // Allocate before changing device state, never while SDL is invoking callbacks.
            if (!mouse) {
              mouse = std::make_unique<ScriptedMouse>();
            }
            auto& pending = mouse->pending;
            if (pending.size() == pending.capacity()) {
              pending.reserve(pending.size() * 2 + 1);
            }
          } else if (change == ToolPress::Queued) {
            mouse->pending.push_back(press);
          } else if (
            mouse && !mouse->Take(press) && mouse->delivered[press.button - SDL_BUTTON_LEFT] == press.timestamp
          ) {
            // SDL refused even the cleanup up. End only the tool's copy of this press.
            // Do not change any device state or turn the refusal into successful input.
            SDL_Event release{};
            release.button = press;
            release.button.type = SDL_EVENT_MOUSE_BUTTON_UP;
            release.button.down = false;
            (void)HandleToolEvent(release);
          }
          return;
        }
      });
      const auto queued = [](const SDL_KeyboardEvent& up, const SDL_Keymod mask) {
        auto* const target = SDL_GetWindowFromID(up.windowID);
        for (auto* const tool : gToolWindows) {
          if (tool->mWindow == target) {
            tool->mPendingMask = {up.timestamp, up.key, mask};
            return;
          }
        }
      };
      const auto ended = [](const SDL_Keymod released) {
        for (auto* const tool : gToolWindows) {
          const auto observed = std::exchange(tool->mScriptModifiers, 0);
          if (released & observed) {
            ClearToolModifiers(tool->mContext, observed, released, SDLK_UNKNOWN);
          }
          auto& pending = tool->mPendingMask;
          pending.ended |= pending.relayed & released;
        }
      };
      window::test::steps::SetToolMaskHooks({queued, ended});
      gHookInstalled = true;
    }
    gToolWindows.push_back(this);
  }

  ToolWindow::~ToolWindow()
  {
    gToolWindows.erase(std::remove(gToolWindows.begin(), gToolWindows.end(), this), gToolWindows.end());
    if (mContext != nullptr) {
      ImGuiContext* const previous = ImGui::GetCurrentContext();
      ImGui::SetCurrentContext(mContext);
      ImGui_ImplSDLRenderer3_Shutdown();
      ImGui_ImplSDL3_Shutdown();
      ImGui::DestroyContext(mContext);
      ImGui::SetCurrentContext(previous == mContext ? nullptr : previous);
      mContext = nullptr;
    }
    if (mRenderer != nullptr) {
      SDL_DestroyRenderer(mRenderer);
      mRenderer = nullptr;
    }
    if (mWindow != nullptr) {
      SDL_DestroyWindow(mWindow);
      mWindow = nullptr;
    }
  }

  void ToolWindow::Show(
    const bool show
  )
  {
    mShown = show;
    if (mWindow == nullptr) {
      return;
    }
    if (show) {
      SyncOwner(true);
      (void)SDL_ShowWindow(mWindow);
      (void)SDL_RaiseWindow(mWindow);
      mLastFrameTicks = 0;
      mInputUntilTicks = SDL_GetTicks() + kInputSettleMs;
      Render();
    } else {
      (void)SDL_HideWindow(mWindow);
    }
  }

  void ToolWindow::Raise()
  {
    if (mWindow != nullptr) {
      (void)SDL_RaiseWindow(mWindow);
    }
  }

  /**
   * The window closes as the key comes up, not as it goes down. The keyboard then goes to the game, and SDL forgets the
   * keys that are held when it does: a key still down would repeat there as one just pressed, open the window again,
   * and so on for as long as it is held. For the same reason a key that repeats here, held since it opened the window,
   * does not close it. Only Windows tells SDL's first event of such a key from a press (WindowSdlWindows.cpp);
   * elsewhere one held for just one repeat does close it.
   */
  bool ToolWindow::FollowClosingKey(
    const SDL_KeyboardEvent& key
  )
  {
    if (key.down) {
      std::uint32_t modifiers = 0;
      const int virtualKey = platform::window::sdl::EngineKeyOf(key, modifiers);
      mClosingKey = !key.repeat && virtualKey != 0 && ClosesWithKey(virtualKey, modifiers) ? key.scancode : 0;
      mKeyboardAtClosingKey = SDL_GetKeyboardFocus();
      return false;
    }
    if (mClosingKey == 0 || key.scancode != mClosingKey) {
      return false;
    }
    mClosingKey = 0;
    if (SDL_GetKeyboardFocus() != mKeyboardAtClosingKey) {
      return false; // SDL let go of the key as this window lost the keyboard: the player is in another one by now
    }
    // The owner first: a program gives its own windows the keyboard only while one of them has it. It is minimized
    // where it went for this window (MinimizesOnFocusLoss).
    if (SDL_Window* const owner = SDL_GetWindowFromID(mOwnerId); owner != nullptr) {
      if ((SDL_GetWindowFlags(owner) & SDL_WINDOW_MINIMIZED) != 0) {
        (void)SDL_RestoreWindow(owner);
      }
      (void)SDL_RaiseWindow(owner);
    }
    OnCloseRequested();
    return true;
  }

  void ToolWindow::SetOwner(
    void* const owner
  )
  {
    if (mWindow == nullptr) {
      return;
    }
    // SDL makes it the owner of a top-level window (GWLP_HWNDPARENT on Windows, transient-for
    // elsewhere). platform::window::Destroy lets go of the owned windows before the owner goes.
    // It takes it now only when shown (ToolWindowOwner.h).
    mOwnerId = owner != nullptr ? SDL_GetWindowID(static_cast<SDL_Window*>(owner)) : 0;
    SyncOwner(mShown);
  }

  void ToolWindow::SyncOwner(
    const bool shown
  )
  {
    // By id: the owner can be destroyed while this window is hidden.
    SDL_Window* const given = mOwnerId != 0 ? SDL_GetWindowFromID(mOwnerId) : nullptr;
    SDL_Window* const current = SDL_GetWindowParent(mWindow);
    mStandsAlone = MinimizesOnFocusLoss(given);
    SDL_Window* const owner = OwnerNow(shown, given, current, mStandsAlone);
    if (owner != current && !SDL_SetWindowParent(mWindow, owner)) {
      scfa::Warnf("Tool window \"%s\": no owner: %s", SDL_GetWindowTitle(mWindow), SDL_GetError());
    }
  }

  void ToolWindow::SetDialogFrame()
  {
    if (mWindow != nullptr) {
      platform::window::sdl::SetDialogFrame(mWindow);
    }
  }

  void ToolWindow::SetTitle(
    const char* const utf8Title
  )
  {
    if (mWindow != nullptr) {
      (void)SDL_SetWindowTitle(mWindow, utf8Title != nullptr ? utf8Title : "");
    }
  }

  void ToolWindow::Render()
  {
    if (!mShown || mRenderer == nullptr) {
      return;
    }
    if ((SDL_GetWindowFlags(mWindow) & SDL_WINDOW_MINIMIZED) != 0) {
      return;
    }
    // A frame only when one is due: each is drawn on the CPU over the whole client area, and the
    // main loop calls this every game frame.
    const Uint64 now = SDL_GetTicks();
    const Uint64 sinceLast = now - mLastFrameTicks;
    bool due = mLastFrameTicks == 0;
    if (!due && now < mInputUntilTicks) {
      due = sinceLast >= kInputFrameMs;
    }
    if (!due && mPendingFrames > 0) {
      due = sinceLast >= kContentFrameMs;
    }
    if (!due && mIdleRefreshMs != 0u) {
      due = sinceLast >= mIdleRefreshMs;
    }
    if (!due) {
      return;
    }
    mLastFrameTicks = now;
    if (mPendingFrames > 0) {
      --mPendingFrames;
    }

    ImGuiContext* const previous = ImGui::GetCurrentContext();
    ImGui::SetCurrentContext(mContext);
    ImGui_ImplSDLRenderer3_NewFrame();
    ImGui_ImplSDL3_NewFrame();
    ImGui::NewFrame();
    if (mScriptedMouse && mScriptedMouse->throughRelease) {
      mScriptedMouse->AfterFrame(*mContext);
    }

    const ImGuiViewport* const viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(viewport->WorkPos);
    ImGui::SetNextWindowSize(viewport->WorkSize);
    constexpr ImGuiWindowFlags kFlags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
      ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
    if (ImGui::Begin("##tool", nullptr, kFlags)) {
      Draw();
    }
    ImGui::End();
    ImGui::PopStyleVar();

    ImGui::Render();
    const ImGuiIO& io = ImGui::GetIO();
    (void)SDL_SetRenderScale(mRenderer, io.DisplayFramebufferScale.x, io.DisplayFramebufferScale.y);
    (void)SDL_SetRenderDrawColor(mRenderer, 30, 30, 30, 255);
    (void)SDL_RenderClear(mRenderer);
    ImGui_ImplSDLRenderer3_RenderDrawData(ImGui::GetDrawData(), mRenderer);
    (void)SDL_RenderPresent(mRenderer);
    ImGui::SetCurrentContext(previous);
  }

  void ToolWindow::RequestRedraw()
  {
    mPendingFrames = kContentFrames;
  }

  void ToolWindow::SetBounds(
    const int x,
    const int y,
    const int width,
    const int height
  )
  {
    if (mWindow == nullptr) {
      return;
    }
    int top = 0;
    int left = 0;
    int bottom = 0;
    int right = 0;
    (void)SDL_GetWindowBordersSize(mWindow, &top, &left, &bottom, &right);
    if (width > 0 || height > 0) {
      int currentWidth = 0;
      int currentHeight = 0;
      (void)SDL_GetWindowSize(mWindow, &currentWidth, &currentHeight);
      const int clientWidth = width > 0 ? width - left - right : currentWidth;
      const int clientHeight = height > 0 ? height - top - bottom : currentHeight;
      (void)SDL_SetWindowSize(
        mWindow, clientWidth > 0 ? clientWidth : currentWidth, clientHeight > 0 ? clientHeight : currentHeight
      );
    }
    if (x != -1 || y != -1) {
      int currentX = 0;
      int currentY = 0;
      (void)SDL_GetWindowPosition(mWindow, &currentX, &currentY);
      (void)SDL_SetWindowPosition(mWindow, x != -1 ? x + left : currentX, y != -1 ? y + top : currentY);
    }
  }

  bool ToolWindow::GetBounds(
    int& x,
    int& y,
    int& width,
    int& height
  ) const
  {
    if (mWindow == nullptr) {
      return false;
    }
    int top = 0;
    int left = 0;
    int bottom = 0;
    int right = 0;
    (void)SDL_GetWindowBordersSize(mWindow, &top, &left, &bottom, &right);
    (void)SDL_GetWindowPosition(mWindow, &x, &y);
    (void)SDL_GetWindowSize(mWindow, &width, &height);
    x -= left;
    y -= top;
    width += left + right;
    height += top + bottom;
    return true;
  }

  void RenderAll()
  {
    // A window's Tick or Draw may open or close tool windows.
    const std::vector<ToolWindow*> windows = gToolWindows;
    const auto stillOpen = [](ToolWindow* const tool) {
      return std::find(gToolWindows.begin(), gToolWindows.end(), tool) != gToolWindows.end();
    };
    for (ToolWindow* const tool : windows) {
      if (stillOpen(tool)) {
        tool->Tick();
      }
    }
    for (ToolWindow* const tool : windows) {
      if (stillOpen(tool)) {
        // The owner may have gone into a display mode of its own, or left it (Alt+Enter).
        if (
          tool->mShown && tool->mOwnerId != 0 &&
          MinimizesOnFocusLoss(SDL_GetWindowFromID(tool->mOwnerId)) != tool->mStandsAlone
        ) {
          tool->SyncOwner(true);
        }
        tool->Render();
      }
    }
  }
} // namespace platform::tools
