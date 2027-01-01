// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation: Windows' answer to ProgramWatch.h.

#include "platform/ProgramWatch.h"

#include "platform/CommandLineQuote.h"
#include "platform/Platform.h"

namespace platform::process
{
  namespace
  {
    [[nodiscard]] std::wstring WideText(
      const std::string& text
    )
    {
      const int size = static_cast<int>(text.size());
      const int count = size == 0 ? 0 : ::MultiByteToWideChar(CP_UTF8, 0, text.data(), size, nullptr, 0);
      std::wstring out(static_cast<std::size_t>(count), L'\0');
      if (count > 0) {
        (void)::MultiByteToWideChar(CP_UTF8, 0, text.data(), size, out.data(), count);
      }
      return out;
    }

    [[nodiscard]] std::string LastError(
      const std::string& what
    )
    {
      return what + " (error " + std::to_string(::GetLastError()) + ")";
    }

    /**
     * An event is set or not and goes with its program, so a crashed game can ask without waiting for an answer.
     */
    [[nodiscard]] std::wstring EndsWithWatchedName(
      const unsigned long id
    )
    {
      return L"Local\\scfa-ends-with-watched-" + std::to_wstring(id);
    }
  } // namespace

  struct WatchedProgram::SNative
  {
    explicit SNative(
      const HANDLE handle
    ) noexcept
      : process(handle)
    {}
    ~SNative()
    {
      ::CloseHandle(process);
    }
    SNative(const SNative&) = delete;
    SNative& operator=(const SNative&) = delete;

    HANDLE process;
    bool ended = false;
  };

  WatchedProgram::WatchedProgram() = default;
  WatchedProgram::~WatchedProgram() = default;

  std::expected<std::unique_ptr<WatchedProgram>, std::string> WatchedProgram::Of(
    const unsigned long id
  )
  {
    const HANDLE process = ::OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, id);
    if (process == nullptr) {
      return std::unexpected(LastError("can't watch program " + std::to_string(id)));
    }
    std::unique_ptr<WatchedProgram> watched(new WatchedProgram());
    watched->mNative = std::make_unique<SNative>(process);
    return watched;
  }

  std::expected<std::unique_ptr<WatchedProgram>, std::string> WatchedProgram::Start(
    const std::string& program,
    const std::vector<std::string>& args
  )
  {
    std::wstring line;
    const auto add = [&line](const std::wstring& word) {
      AppendQuotedArgument(std::wstring_view(word), [&line](const wchar_t c) {
        line += c;
      });
    };
    const std::wstring file = WideText(program);
    add(file);
    for (const std::string& argument : args) {
      line += L' ';
      add(WideText(argument));
    }
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION info{};
    if (
      ::CreateProcessW(file.c_str(), line.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &startup, &info) ==
      FALSE
    ) {
      return std::unexpected(LastError("couldn't start " + program));
    }
    ::CloseHandle(info.hThread);
    std::unique_ptr<WatchedProgram> watched(new WatchedProgram());
    watched->mNative = std::make_unique<SNative>(info.hProcess);
    return watched;
  }

  unsigned long WatchedProgram::OwnId()
  {
    return ::GetCurrentProcessId();
  }

  void WatchedProgram::SayEndsWithWatched(
    const bool ends
  )
  {
    static const HANDLE event = ::CreateEventW(nullptr, TRUE, FALSE, EndsWithWatchedName(OwnId()).c_str());
    if (event != nullptr) {
      (void)(ends ? ::SetEvent(event) : ::ResetEvent(event));
    }
  }

  bool WatchedProgram::EndsWithWatched(
    const unsigned long id
  )
  {
    const HANDLE event = ::OpenEventW(SYNCHRONIZE, FALSE, EndsWithWatchedName(id).c_str());
    if (event == nullptr) {
      return false;
    }
    const bool ends = ::WaitForSingleObject(event, 0) == WAIT_OBJECT_0;
    ::CloseHandle(event);
    return ends;
  }

  bool WatchedProgram::Running()
  {
    SNative& native = *mNative;
    DWORD code = 0;
    if (
      !native.ended && ::WaitForSingleObject(native.process, 0) == WAIT_OBJECT_0 &&
      ::GetExitCodeProcess(native.process, &code) != FALSE
    ) {
      native.ended = true;
      mExitCode = code;
    }
    return !native.ended;
  }
} // namespace platform::process
