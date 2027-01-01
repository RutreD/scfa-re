// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The crash message (src/scfa/core/diagnostics/CrashReportDialog.cpp) on a desktop nobody sees: a game that still fills
// the screen can't come in front of it.

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <gtest/gtest.h>

#include <Windows.h>

#include "platform/EnvNames.h"
#include "scfa/core/diagnostics/CrashReport.h"

namespace
{
  using namespace std::chrono_literals;

  /**
   * The crash message on `desktop`, once it is there; null if it doesn't come.
   */
  [[nodiscard]] HWND FindMessage(
    const HDESK desktop
  )
  {
    const auto end = std::chrono::steady_clock::now() + 20s;
    while (std::chrono::steady_clock::now() < end) {
      HWND found = nullptr;
      (void)::EnumDesktopWindows(desktop, [](const HWND window, const LPARAM result) -> BOOL {
        wchar_t title[32]{};
        (void)::GetWindowTextW(window, title, 32);
        if (std::wstring_view(title) != L"FAF crash report" || ::IsWindowVisible(window) == FALSE) {
          return TRUE;
        }
        *reinterpret_cast<HWND*>(result) = window;
        return FALSE;
      }, reinterpret_cast<LPARAM>(&found));
      if (found != nullptr) {
        return found;
      }
      std::this_thread::sleep_for(10ms);
    }
    return nullptr;
  }
} // namespace

TEST(
  CrashMessage,
  IsAboveAGameThatFillsTheScreen
)
{
  const HDESK desktop = ::CreateDesktopW(L"scfa_crash_message_tests", nullptr, nullptr, 0, GENERIC_ALL, nullptr);
  if (desktop == nullptr) {
    GTEST_SKIP() << "no desktop of its own for the window";
  }
  ASSERT_EQ(::_putenv_s(SCFA_ENV("CRASH_NO_DIALOG"), ""), 0);
  const std::filesystem::path report = std::filesystem::temp_directory_path() / "scfa_crash_message_test.txt";
  std::ofstream(report) << "a report";

  std::thread crashed([&] {
    if (::SetThreadDesktop(desktop) != FALSE) {
      scfa::diag::ShowCrashReportDialog(report.string().c_str());
    }
  });
  const HWND message = FindMessage(desktop);
  EXPECT_NE(message, nullptr);
  if (message != nullptr) {
    EXPECT_NE(::GetWindowLongPtrW(message, GWL_EXSTYLE) & WS_EX_TOPMOST, 0);
    (void)::PostMessageW(message, WM_CLOSE, 0, 0);
  }
  crashed.join();
  (void)::CloseDesktop(desktop);
  std::filesystem::remove(report);
}
