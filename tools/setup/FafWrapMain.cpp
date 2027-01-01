// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// scfa-faf-wrap.exe (FafWrap.h): starts the game that FafWrap picks, waits for it and ends with its exit code. The game
// ends with the wrapper, as the client stops a game by stopping the program it started. A program without a console, so
// the client opens no console window for it. Each start is a line in scfa-faf-wrap.log beside it.

#include <Windows.h>

#include <charconv>
#include <cstdlib>
#include <fstream>
#include <string>
#include <vector>

#include "FafWrap.h"
#include "Setup.h"
#include "platform/CommandLineQuote.h"
#include "platform/Process.h"
#include "update/Utf8Path.h"

namespace
{
  /**
   * The exit code when no game could be started.
   */
  constexpr int kNotStarted = 2;

  int Number(
    const std::string& text
  )
  {
    int value = 0;
    std::from_chars(text.data(), text.data() + text.size(), value);
    return value;
  }

  std::optional<scfa::fafwrap::EngineFacts> ReadVersionResource(
    const std::filesystem::path& engine
  )
  {
    const DWORD size = ::GetFileVersionInfoSizeW(engine.c_str(), nullptr);
    std::vector<char> data(size);
    if (size == 0 || !::GetFileVersionInfoW(engine.c_str(), 0, size, data.data())) {
      return std::nullopt;
    }
    const auto value = [&data](const wchar_t* const name) {
      const std::wstring path = std::wstring(L"\\StringFileInfo\\040904b0\\") + name;
      void* text = nullptr;
      UINT length = 0;
      if (!::VerQueryValueW(data.data(), path.c_str(), &text, &length) || length == 0) {
        return std::string();
      }
      const auto* const wide = static_cast<const wchar_t*>(text);
      return moho::PathToUtf8(std::filesystem::path(std::wstring(wide, wcsnlen(wide, length))));
    };
    return scfa::fafwrap::EngineFacts{
      value(L"ScfaLegacyGpgNet"), Number(value(L"FafOldestGameVersion")), Number(value(L"FafGameVersion"))
    };
  }

  void Log(
    const std::filesystem::path& folder,
    const std::string& text
  )
  {
    std::ofstream(folder / "scfa-faf-wrap.log", std::ios::binary | std::ios::app)
      << scfa::setup::UtcNow() << " " << text << "\n";
  }

  std::expected<int, std::string> RunGame(
    const scfa::fafwrap::Plan& plan,
    const std::filesystem::path& folder
  )
  {
    std::wstring line;
    const auto add = [&line](const std::wstring& argument) {
      if (!line.empty()) {
        line += L' ';
      }
      platform::AppendQuotedArgument(std::wstring_view(argument), [&line](const wchar_t c) {
        line += c;
      });
    };
    add(plan.exe.native());
    for (const std::string& argument : plan.args) {
      add(moho::PathFromUtf8(argument).native());
    }

    const HANDLE job = ::CreateJobObjectW(nullptr, nullptr);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    const bool ends = job != nullptr &&
      ::SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof(limits)) != FALSE;

    // The client's own outputs and working folder, as without the wrapper.
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdInput = ::GetStdHandle(STD_INPUT_HANDLE);
    startup.hStdOutput = ::GetStdHandle(STD_OUTPUT_HANDLE);
    startup.hStdError = ::GetStdHandle(STD_ERROR_HANDLE);
    PROCESS_INFORMATION game{};
    if (!::CreateProcessW(
          plan.exe.c_str(), line.data(), nullptr, nullptr, TRUE, CREATE_SUSPENDED, nullptr, nullptr, &startup, &game
        )) {
      return std::unexpected("Windows error " + std::to_string(::GetLastError()));
    }
    if (!ends || ::AssignProcessToJobObject(job, game.hProcess) == FALSE) { // better than no game
      Log(folder, "the game runs on when this program is ended: Windows error " + std::to_string(::GetLastError()));
    }
    ::AllowSetForegroundWindow(game.dwProcessId); // the client's right to open a window in front, handed on
    if (::ResumeThread(game.hThread) == static_cast<DWORD>(-1)) {
      const DWORD refused = ::GetLastError();
      ::TerminateProcess(game.hProcess, static_cast<UINT>(kNotStarted)); // it hasn't run: nobody would see it
      return std::unexpected("Windows error " + std::to_string(refused));
    }
    ::WaitForSingleObject(game.hProcess, INFINITE);
    DWORD code = kNotStarted;
    ::GetExitCodeProcess(game.hProcess, &code);
    // The game ended by itself: what it started and left running, such as a browser, stays.
    limits.BasicLimitInformation.LimitFlags = 0;
    ::SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof(limits));
    return static_cast<int>(code);
  }
} // namespace

int WINAPI wWinMain(
  HINSTANCE,
  HINSTANCE,
  PWSTR,
  int
)
{
  const auto self = platform::process::CurrentProgram();
  if (!self) {
    return kNotStarted;
  }
  const std::filesystem::path folder = moho::PathFromUtf8(*self).parent_path();
  std::filesystem::path engine = moho::PathFromEnv(scfa::fafwrap::kEngineEnv);
  if (engine.empty()) {
    engine = folder / "main_x64.exe";
  }
  const auto plan = scfa::fafwrap::Decide(platform::process::CurrentArgs(), engine, ReadVersionResource);
  if (!plan) {
    Log(folder, "refused: " + plan.error());
    return kNotStarted;
  }
  const std::string exe = moho::PathToUtf8(plan->exe);
  Log(folder, plan->reason + ": " + exe + " " + scfa::fafwrap::LogArgs(plan->args));
  const auto code = RunGame(*plan, folder);
  if (!code) {
    Log(folder, "couldn't start " + exe + ": " + code.error());
    return kNotStarted;
  }
  return *code;
}
