// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation (issue #412): the developer windows (log window, Lua
// debugger, emitter editor, reference editor) on Dear ImGui, each in a window of its own made by
// SDL3 and drawn with SDL's software renderer, apart from the game's device (#418). They replace
// the 2.4.2 window library dialogs and frames.
//
// All calls are made on the main thread. The main loop calls RenderAll once a frame; their input
// reaches them through the window system (src/platform/sdl/WindowSdl.cpp), not the game.

#include <cstdint>
#include <functional>
#include <memory>
#include <string>

struct ImGuiContext;
union SDL_Event;
struct SDL_KeyboardEvent;
struct SDL_Renderer;
struct SDL_Window;

namespace platform::tools
{
  class ToolWindow
  {
  public:
    /**
     * The window is made hidden; nothing is made without a window system.
     */
    ToolWindow(const char* utf8Title, int width, int height);
    virtual ~ToolWindow();

    ToolWindow(const ToolWindow&) = delete;
    ToolWindow& operator=(const ToolWindow&) = delete;

    void Show(bool show);
    [[nodiscard]] bool IsShown() const
    {
      return mShown;
    }
    void Raise();
    /**
     * Makes the window owned by `owner` (a platform::window::Handle; null for none). A hidden window takes the owner
     * when it is next shown (ToolWindowOwner.h): on macOS SDL puts a window on screen as it attaches it to an owner.
     */
    void SetOwner(void* owner);
    /**
     * Takes the minimize and maximize buttons off the frame, leaving the close button.
     */
    void SetDialogFrame();
    void SetTitle(const char* utf8Title);
    /**
     * False when the window couldn't be made (no window system, no renderer).
     */
    [[nodiscard]] bool IsValid() const
    {
      return mRenderer != nullptr;
    }

    /**
     * Draws a frame when one is due (RenderAll does it for every shown window): soon after input or RequestRedraw, else
     * only at the idle refresh.
     */
    void Render();

    /**
     * Content changed without input reaching the window (new log lines, a script pause): draw
     * it at the next content frame. Call from Tick or Draw.
     */
    void RequestRedraw();

    /**
     * The frame's screen position and outer size, borders and caption included; -1
     * keeps a value. False without a window.
     */
    void SetBounds(int x, int y, int width, int height);
    bool GetBounds(int& x, int& y, int& width, int& height) const;

  protected:
    /**
     * Every frame, shown or not, before drawing (RenderAll).
     */
    virtual void Tick() {}

    /**
     * The SDL window, for SDL calls that take a parent (a file dialog); null before it is created.
     */
    [[nodiscard]] SDL_Window* SdlWindow() const noexcept
    {
      return mWindow;
    }

    /**
     * A shown window with no input and no RequestRedraw is drawn again after this many milliseconds, for content that
     * changes without telling the window; 0 never. A window whose every change calls RequestRedraw sets 0.
     */
    void SetIdleRefreshMs(
      const unsigned int milliseconds
    )
    {
      mIdleRefreshMs = milliseconds;
    }

    /**
     * The window's content, inside an ImGui window filling the client area. ImGui's context is
     * this window's while it runs.
     */
    virtual void Draw() = 0;
    /**
     * The close button: hides the window unless overridden.
     */
    virtual void OnCloseRequested()
    {
      Show(false);
    }
    /**
     * Whether this key closes the window too, by its Windows virtual-key code and the modifiers held
     * (platform::window::kModifierShift and the rest). Asked as it goes down, with this window's ImGui
     * context, whose state is that of the last frame.
     */
    [[nodiscard]] virtual bool ClosesWithKey(
      const int virtualKey,
      const std::uint32_t modifiers
    )
    {
      (void)virtualKey;
      (void)modifiers;
      return false;
    }

  private:
    /**
     * A key event of this window: true when it closed the window.
     */
    bool FollowClosingKey(const SDL_KeyboardEvent& key);
    /**
     * Gives the window the owner it has now, shown or not (OwnerNow).
     */
    void SyncOwner(bool shown);

    friend bool HandleToolEvent(SDL_Event& event);
    friend void RenderAll();

    SDL_Window* mWindow = nullptr;
    /**
     * The owner SetOwner named, by SDL window id (0 for none): the window takes it when shown.
     */
    std::uint32_t mOwnerId = 0;
    /**
     * The owner went without this window for its display mode (OwnerNow), as of the last SyncOwner.
     */
    bool mStandsAlone = false;
    SDL_Renderer* mRenderer = nullptr;
    ImGuiContext* mContext = nullptr;
    struct ScriptedMouse;
    std::unique_ptr<ScriptedMouse> mScriptedMouse;
    const char* (*mReadDesktopClipboard)(ImGuiContext*) = nullptr;
    void (*mWriteDesktopClipboard)(ImGuiContext*, const char*) = nullptr;
    bool mShown = false;
    std::uint16_t mScriptModifiers = 0;
    struct PendingMask
    {
      std::uint64_t timestamp = 0;
      std::uint32_t key = 0;
      std::uint16_t relayed = 0;
      std::uint16_t ended = 0;
    } mPendingMask;
    /**
     * The scan code of the key that went down and closes the window as it comes up, 0 for none; and the window that had
     * the keyboard then, this one but for a script's keys (TestInput.cpp).
     */
    int mClosingKey = 0;
    SDL_Window* mKeyboardAtClosingKey = nullptr;
    unsigned long long mLastFrameTicks = 0;
    /**
     * Until then the window draws at the input rate: ImGui's hover, press and tooltip states
     * settle over the frames after an event.
     */
    unsigned long long mInputUntilTicks = 0;
    /**
     * Frames still owed for a content change: ImGui applies a scroll or a new layout a frame late.
     */
    int mPendingFrames = 0;
    unsigned int mIdleRefreshMs = 250;
  };

  /**
   * Draws every shown tool window that has a frame due, at most about 60 times a second each while it gets input, 10
   * for content changes alone.
   */
  void RenderAll();
} // namespace platform::tools
