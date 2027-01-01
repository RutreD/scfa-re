// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The kept keyboard (src/platform/windows/KeyboardRead.h) against GetKeyState with real key presses: pressed, held over
// many looks, let go of, and let go of while another window has the keyboard. The keys go to whatever window is in
// front, so it presses them only where SCFA_KEYS_NEEDED is set: on a machine nobody works at.

#include "platform/windows/KeyboardRead.h"

#include <chrono>
#include <cstdint>
#include <future>
#include <string>
#include <thread>

#include <gtest/gtest.h>

namespace
{
  using platform::window::KeyboardRead;

  constexpr int kKeys[] =
    {VK_SHIFT, VK_CONTROL, VK_MENU, VK_SPACE, VK_INSERT, VK_DELETE, VK_UP, VK_DOWN, VK_LEFT, VK_RIGHT, 'A', VK_F9};

  LRESULT CALLBACK WindowProc(
    HWND const window,
    const UINT message,
    const WPARAM wide,
    const LPARAM low
  )
  {
    // Alt and Alt with Space would open the window's menu, which takes the messages in a loop of its own.
    if (message == WM_SYSCOMMAND) {
      return 0;
    }
    return ::DefWindowProcW(window, message, wide, low);
  }

  HWND MakeWindow()
  {
    WNDCLASSW type{};
    type.lpfnWndProc = &WindowProc;
    type.hInstance = ::GetModuleHandleW(nullptr);
    type.lpszClassName = L"scfa_keyboard_read";
    ::RegisterClassW(&type);
    return ::CreateWindowExW(
      0,
      type.lpszClassName,
      L"scfa keyboard test",
      WS_OVERLAPPEDWINDOW | WS_VISIBLE,
      50,
      50,
      300,
      200,
      nullptr,
      nullptr,
      type.hInstance,
      nullptr
    );
  }

  /**
   * Takes this thread's messages for a while, as the game does each frame.
   */
  void TakeMessages()
  {
    const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(120);
    while (std::chrono::steady_clock::now() < end) {
      for (MSG message; ::PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE) != FALSE;) {
        ::TranslateMessage(&message);
        ::DispatchMessageW(&message);
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
  }

  bool BringToFront(
    HWND const window
  )
  {
    for (int tries = 0; tries < 40 && ::GetForegroundWindow() != window; ++tries) {
      ::ShowWindow(window, SW_SHOWNORMAL);
      ::SetForegroundWindow(window);
      TakeMessages();
    }
    return ::GetForegroundWindow() == window;
  }

  /**
   * @return False when Windows didn't take the key.
   */
  bool Send(
    const int virtualKey,
    const bool down
  )
  {
    INPUT input{};
    input.type = INPUT_KEYBOARD;
    input.ki.wVk = static_cast<WORD>(virtualKey);
    input.ki.dwFlags = down ? 0u : KEYEVENTF_KEYUP;
    return ::SendInput(1, &input, sizeof(input)) == 1u;
  }

  /**
   * The keys on which `kept` and GetKeyState differ; empty when they agree on all 256.
   */
  std::string Differences(
    const KeyboardRead& kept
  )
  {
    std::string all;
    for (int key = 0; key < 256; ++key) {
      const bool down = kept.IsDown(key); // first: asking for one key must not be what brings the other up to date
      if ((::GetKeyState(key) < 0) != down) {
        all += "key " + std::to_string(key) + " kept as " + (down ? "down; " : "up; ");
      }
    }
    return all;
  }

  /**
   * Another program's window, as far as the keyboard goes: a thread of its own, with key states of its own.
   */
  class OtherWindow
  {
  public:
    OtherWindow()
    {
      std::promise<HWND> made;
      std::future<HWND> window = made.get_future();
      mThread = std::thread([&made] {
        made.set_value(MakeWindow());
        for (MSG message; ::GetMessageW(&message, nullptr, 0, 0) > 0;) {
          ::DispatchMessageW(&message);
        }
      });
      mWindow = window.get();
    }

    ~OtherWindow()
    {
      ::PostThreadMessageW(::GetThreadId(mThread.native_handle()), WM_QUIT, 0, 0);
      mThread.join();
    }

    OtherWindow(const OtherWindow&) = delete;
    OtherWindow& operator=(const OtherWindow&) = delete;

    [[nodiscard]] HWND Window() const
    {
      return mWindow;
    }

  private:
    std::thread mThread;
    HWND mWindow = nullptr;
  };

  class RealKeys : public ::testing::Test
  {
  protected:
    void SetUp() override
    {
      if (::GetEnvironmentVariableW(L"SCFA_KEYS_NEEDED", nullptr, 0) == 0) {
        GTEST_SKIP() << "presses real keys; set SCFA_KEYS_NEEDED on a machine nobody works at";
      }
      mWindow = MakeWindow();
      ASSERT_NE(mWindow, nullptr);
      ASSERT_TRUE(BringToFront(mWindow)) << "the test's window doesn't come to the front";
    }

    void TearDown() override
    {
      if (mWindow != nullptr) {
        for (const int key : kKeys) {
          (void)Send(key, false);
        }
        ::DestroyWindow(mWindow);
      }
    }

    HWND mWindow = nullptr;
    KeyboardRead mKept;
    std::uint64_t mTaken = 0;
  };
} // namespace

TEST_F(
  RealKeys,
  AreKeptAsWindowsTellsThem
)
{
  for (const int key : kKeys) {
    SCOPED_TRACE("key " + std::to_string(key));
    ASSERT_EQ(::GetForegroundWindow(), mWindow);
    ASSERT_TRUE(mKept.Refresh(++mTaken));
    EXPECT_FALSE(mKept.IsDown(key));

    // Pressed, but the thread has not taken the message: neither may know of it.
    ASSERT_TRUE(Send(key, true)) << "Windows doesn't take the key";
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    EXPECT_EQ(Differences(mKept), "") << "before the message is taken";

    for (int look = 0; look < 3; ++look) {
      TakeMessages();
      ASSERT_TRUE(mKept.Refresh(++mTaken));
      EXPECT_TRUE(mKept.IsDown(key)) << "held";
      EXPECT_EQ(Differences(mKept), "") << "held";
    }

    ASSERT_TRUE(Send(key, false));
    TakeMessages();
    EXPECT_TRUE(mKept.IsDown(key)) << "the count has not moved, so nothing is read";
    ASSERT_TRUE(mKept.Refresh(++mTaken));
    EXPECT_FALSE(mKept.IsDown(key));
    EXPECT_EQ(Differences(mKept), "") << "let go of";
  }
}

TEST_F(
  RealKeys,
  LetGoOfInAnotherWindowAreUpAgain
)
{
  const OtherWindow other;
  ASSERT_NE(other.Window(), nullptr);
  ASSERT_TRUE(BringToFront(mWindow));
  for (const int key : {VK_SHIFT, VK_CONTROL, VK_SPACE, VK_LEFT}) {
    SCOPED_TRACE("key " + std::to_string(key));
    ASSERT_TRUE(Send(key, true));
    TakeMessages();
    ASSERT_TRUE(mKept.Refresh(++mTaken));
    EXPECT_TRUE(mKept.IsDown(key));

    ASSERT_TRUE(BringToFront(other.Window()));
    ASSERT_TRUE(Send(key, false));
    TakeMessages();
    ASSERT_TRUE(BringToFront(mWindow));
    TakeMessages();
    ASSERT_TRUE(mKept.Refresh(++mTaken));
    EXPECT_FALSE(mKept.IsDown(key)) << "stuck";
    EXPECT_EQ(Differences(mKept), "") << "back in front";
  }
}
