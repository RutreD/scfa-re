// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation (in-game launcher plan, WP2): platform::process on CreateProcessW
// (src/platform/Process.h).

#include "platform/Process.h"

#include "platform/CommandLineQuote.h"
#include "platform/windows/OwnedProcess.h"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <thread>
#include <utility>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <objbase.h>
#include <shellapi.h>

namespace platform::process
{
  namespace
  {
    std::wstring Widen(
      const std::string& text
    )
    {
      if (text.empty()) {
        return {};
      }
      const int count = ::MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
      std::wstring out(static_cast<std::size_t>(count), L'\0');
      (void)::MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), count);
      return out;
    }

    std::string Narrow(
      const std::wstring& text
    )
    {
      if (text.empty()) {
        return {};
      }
      const int count =
        ::WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
      std::string out(static_cast<std::size_t>(count), '\0');
      (void)::WideCharToMultiByte(
        CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), count, nullptr, nullptr
      );
      return out;
    }

    /**
     * One argument as CommandLineToArgvW reads it back (platform/CommandLineQuote.h).
     */
    void AppendQuoted(
      std::wstring& line,
      const std::wstring& argument
    )
    {
      platform::AppendQuotedArgument(std::wstring_view(argument), [&line](const wchar_t c) {
        line += c;
      });
    }

    void Drain(
      HANDLE pipe,
      std::string& out
    )
    {
      char buffer[4096];
      DWORD read = 0;
      while (::ReadFile(pipe, buffer, sizeof(buffer), &read, nullptr) && read > 0) {
        out.append(buffer, read);
      }
    }
    /**
     * Runs the command registered for https links (HKEY_CLASSES_ROOT\https\shell\open\command, the browser that
     * registered itself) with `url` in place of its %1. False when there is none, or it doesn't start.
     */
    bool RunRegisteredBrowser(
      const std::wstring& url
    )
    {
      // The address goes into a command line inside quotes: one with a quote or a space in it is refused.
      if (url.find_first_of(L"\" \t\r\n") != std::wstring::npos) {
        return false;
      }
      wchar_t value[2048];
      DWORD size = sizeof(value);
      if (
        ::RegGetValueW(
          HKEY_CLASSES_ROOT,
          L"https\\shell\\open\\command",
          nullptr,
          RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ,
          nullptr,
          value,
          &size
        ) != ERROR_SUCCESS
      ) {
        return false;
      }
      std::wstring line = value;
      if (const std::size_t at = line.find(L"%1"); at != std::wstring::npos) {
        line.replace(at, 2, url);
      } else {
        line += L" \"" + url + L"\"";
      }
      STARTUPINFOW startup{};
      startup.cb = sizeof(startup);
      PROCESS_INFORMATION info{};
      if (!::CreateProcessW(nullptr, line.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &startup, &info)) {
        return false;
      }
      ::CloseHandle(info.hThread);
      ::CloseHandle(info.hProcess);
      return true;
    }
  } // namespace

  std::expected<void, std::string> OpenInBrowser(
    const std::string& url
  )
  {
    if (url.rfind("https://", 0) != 0 && url.rfind("http://", 0) != 0) {
      return std::unexpected("not a web address: " + url);
    }
    const std::wstring wide = Widen(url);
    // The shell runs its URL handlers through COM; this thread may not have it, so it is set up for the call.
    const HRESULT com = ::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    SHELLEXECUTEINFOW info{};
    info.cbSize = sizeof(info);
    // NOASYNC: the hand-off ends before this returns (the thread may end right after); no error dialogs of its own.
    info.fMask = SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
    info.lpVerb = L"open";
    info.lpFile = wide.c_str();
    info.nShow = SW_SHOWNORMAL;
    DWORD error = ::ShellExecuteExW(&info) ? 0 : ::GetLastError();
    // On an account that never chose a default browser, Windows 11 answers ERROR_NO_ASSOCIATION (1155) although a
    // browser registered its command for web links; that command takes the page then.
    if (error == ERROR_NO_ASSOCIATION && RunRegisteredBrowser(wide)) {
      error = 0;
    }
    const BOOL opened = error == 0;
    if (SUCCEEDED(com)) {
      ::CoUninitialize();
    }
    if (!opened) {
      if (error == ERROR_NO_ASSOCIATION) {
        return std::unexpected(std::string("Windows has no browser set for web links"));
      }
      return std::unexpected("Windows didn't open the browser (error " + std::to_string(error) + ")");
    }
    return {};
  }

  unsigned long CurrentProcessId()
  {
    return ::GetCurrentProcessId();
  }

  std::expected<std::string, std::string> CurrentProgram()
  {
    std::wstring path(MAX_PATH, L'\0');
    for (;;) {
      const DWORD length = ::GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
      if (length == 0) {
        return std::unexpected("no path for the running program (error " + std::to_string(::GetLastError()) + ")");
      }
      if (length < path.size()) {
        path.resize(length);
        return Narrow(path);
      }
      path.resize(path.size() * 2); // cut short: a longer buffer
    }
  }

  std::vector<std::string> CurrentArgs()
  {
    std::vector<std::string> args;
    int count = 0;
    LPWSTR* const list = ::CommandLineToArgvW(::GetCommandLineW(), &count);
    if (list == nullptr) {
      return args;
    }
    for (int i = 1; i < count; ++i) {
      args.push_back(Narrow(list[i]));
    }
    ::LocalFree(list);
    return args;
  }

  bool CanStartPrograms() noexcept
  {
    return true;
  }

  bool CanStart(
    const std::string& program
  )
  {
    const DWORD attributes = ::GetFileAttributesW(Widen(program).c_str());
    return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) == 0;
  }

  std::expected<void, std::string> Start(
    const std::string& program,
    const std::vector<std::string>& args
  )
  {
    const std::wstring wideProgram = Widen(program);
    std::wstring line;
    AppendQuoted(line, wideProgram);
    for (const std::string& argument : args) {
      line += L' ';
      AppendQuoted(line, Widen(argument));
    }
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION info{};
    if (!::CreateProcessW(
          wideProgram.c_str(), line.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &startup, &info
        )) {
      return std::unexpected("couldn't start " + program + " (error " + std::to_string(::GetLastError()) + ")");
    }
    ::CloseHandle(info.hThread);
    ::CloseHandle(info.hProcess);
    return {};
  }

  SStartCalls gStartCalls;

  OwnedProcess::OwnedProcess(
    OwnedProcess&& other
  ) noexcept
    : mProcess(std::exchange(other.mProcess, nullptr))
    , mJob(std::exchange(other.mJob, nullptr))
  {}

  OwnedProcess& OwnedProcess::operator=(
    OwnedProcess&& other
  ) noexcept
  {
    std::swap(mProcess, other.mProcess);
    std::swap(mJob, other.mJob);
    return *this;
  }

  OwnedProcess::~OwnedProcess()
  {
    if (mProcess != nullptr) {
      End(1);
      ::CloseHandle(mProcess);
    }
    if (mJob != nullptr) {
      ::CloseHandle(mJob);
    }
  }

  void OwnedProcess::End(
    const unsigned exitCode
  ) noexcept
  {
    if (mJob != nullptr) {
      (void)::TerminateJobObject(mJob, exitCode);
    }
    (void)::TerminateProcess(mProcess, exitCode); // also one that a refused step left out of the job
  }

  std::expected<OwnedProcess, std::string> OwnedProcess::Start(
    SOwnedStart how
  )
  {
    const auto refused = [](const char* const what) {
      return std::unexpected(std::string(what) + "error " + std::to_string(::GetLastError()));
    };
    constexpr const char* kUntied = "the system can't end it with this program, ";
    OwnedProcess made;
    if (!how.outlives) {
      made.mJob = gStartCalls.makeJob(nullptr, nullptr);
      JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
      limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
      if (
        made.mJob == nullptr ||
        gStartCalls.setJob(made.mJob, JobObjectExtendedLimitInformation, &limits, sizeof(limits)) == FALSE
      ) {
        return refused(kUntied);
      }
    }
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    if (how.output != nullptr) {
      startup.dwFlags = STARTF_USESTDHANDLES;
      startup.hStdOutput = how.output;
      startup.hStdError = how.errors != nullptr ? how.errors : how.output;
    }
    PROCESS_INFORMATION info{};
    if (
      gStartCalls.start(
        how.program.empty() ? nullptr : how.program.c_str(),
        how.line.data(),
        nullptr,
        nullptr,
        how.output != nullptr ? TRUE : FALSE,
        CREATE_NO_WINDOW | CREATE_SUSPENDED | how.priority,
        nullptr,
        how.folder.empty() ? nullptr : how.folder.c_str(),
        &startup,
        &info
      ) == FALSE
    ) {
      return refused("");
    }
    made.mProcess = info.hProcess;
    std::string why;
    if (made.mJob != nullptr && gStartCalls.putInJob(made.mJob, made.mProcess) == FALSE) {
      why = refused(kUntied).error();
    } else if (gStartCalls.letRun(info.hThread) == static_cast<DWORD>(-1)) {
      why = refused("it can't be let run, ").error();
    }
    ::CloseHandle(info.hThread);
    if (!why.empty()) {
      // It never ran, and is gone, with its hold on `output`, before the caller hears of it.
      made.End(1);
      (void)::WaitForSingleObject(made.mProcess, 10'000);
      return std::unexpected(std::move(why));
    }
    return made;
  }

  namespace
  {
    /**
     * `program` and its arguments, as one program started without a shell.
     */
    [[nodiscard]] SOwnedStart StartOf(
      const std::string& program,
      const std::vector<std::string>& args
    )
    {
      SOwnedStart how;
      how.program = Widen(program);
      AppendQuoted(how.line, how.program);
      for (const std::string& argument : args) {
        how.line += L' ';
        AppendQuoted(how.line, Widen(argument));
      }
      return how;
    }
  } // namespace

  struct Child::SNative
  {
    OwnedProcess program;
  };

  std::expected<std::unique_ptr<Child>, std::string> Child::Spawn(
    const std::string& program,
    const std::vector<std::string>& args,
    const std::string& workingFolder,
    const std::string& logFile,
    const bool outlives
  )
  {
    SECURITY_ATTRIBUTES inherit{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
    HANDLE log = ::CreateFileW(
      Widen(logFile).c_str(), GENERIC_WRITE, FILE_SHARE_READ, &inherit, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr
    );
    if (log == INVALID_HANDLE_VALUE) {
      return std::unexpected("couldn't write " + logFile + " (error " + std::to_string(::GetLastError()) + ")");
    }
    SOwnedStart how = StartOf(program, args);
    how.folder = Widen(workingFolder);
    how.output = log;
    how.outlives = outlives;
    auto started = OwnedProcess::Start(std::move(how));
    ::CloseHandle(log);
    if (!started) {
      return std::unexpected("couldn't start " + program + " (" + started.error() + ")");
    }
    std::unique_ptr<Child> child(new Child());
    child->mNative = std::make_unique<SNative>(std::move(*started));
    return child;
  }

  Child::~Child()
  {
    if (mNative) {
      Stop(std::chrono::milliseconds(0));
    }
  }

  long long Child::Id() const
  {
    return mNative ? ::GetProcessId(mNative->program.Process()) : 0;
  }

  bool Child::Running()
  {
    if (!mNative || mExitCode >= 0) {
      return false;
    }
    DWORD code = 0;
    if (
      ::WaitForSingleObject(mNative->program.Process(), 0) == WAIT_OBJECT_0 &&
      ::GetExitCodeProcess(mNative->program.Process(), &code)
    ) {
      mExitCode = static_cast<int>(code);
      return false;
    }
    return true;
  }

  void Child::Stop(
    const std::chrono::milliseconds wait
  )
  {
    if (!Running()) {
      return;
    }
    // A console program in a job of its own gets no Ctrl+Break from here: it is ended, with the server's exit code
    // for a stop (the server writes its replay as it goes).
    mNative->program.End(3);
    // That only begins the end. Until it is over, the program holds its files.
    constexpr std::chrono::milliseconds kLeast = std::chrono::seconds(10);
    (void)::WaitForSingleObject(mNative->program.Process(), static_cast<DWORD>(std::max(wait, kLeast).count()));
    (void)Running();
  }

  std::expected<Output, std::string> Run(
    const std::string& program,
    const std::vector<std::string>& args,
    const std::chrono::milliseconds timeout
  )
  {
    SECURITY_ATTRIBUTES inherit{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
    HANDLE outRead = nullptr;
    HANDLE outWrite = nullptr;
    HANDLE errRead = nullptr;
    HANDLE errWrite = nullptr;
    if (!::CreatePipe(&outRead, &outWrite, &inherit, 0) || !::CreatePipe(&errRead, &errWrite, &inherit, 0)) {
      return std::unexpected("no pipe for " + program);
    }
    (void)::SetHandleInformation(outRead, HANDLE_FLAG_INHERIT, 0);
    (void)::SetHandleInformation(errRead, HANDLE_FLAG_INHERIT, 0);

    // Whatever the program starts ends with it on a timeout, so no grandchild keeps the pipes (and the reads below)
    // open.
    SOwnedStart how = StartOf(program, args);
    how.output = outWrite;
    how.errors = errWrite;
    auto started = OwnedProcess::Start(std::move(how));
    // Only the child holds the write ends now, so the reads below end when it does.
    ::CloseHandle(outWrite);
    ::CloseHandle(errWrite);
    if (!started) {
      ::CloseHandle(outRead);
      ::CloseHandle(errRead);
      return std::unexpected("couldn't start " + program + " (" + started.error() + ")");
    }
    Output output;
    std::thread outReader([&] {
      Drain(outRead, output.out);
    });
    std::thread errReader([&] {
      Drain(errRead, output.err);
    });
    const DWORD waited = ::WaitForSingleObject(started->Process(), static_cast<DWORD>(timeout.count()));
    if (waited != WAIT_OBJECT_0) {
      started->End(1);
      (void)::WaitForSingleObject(started->Process(), 5000);
    }
    outReader.join();
    errReader.join();
    DWORD code = 1;
    (void)::GetExitCodeProcess(started->Process(), &code);
    ::CloseHandle(outRead);
    ::CloseHandle(errRead);
    if (waited != WAIT_OBJECT_0) {
      return std::unexpected(program + " didn't finish within " + std::to_string(timeout.count()) + " ms");
    }
    output.exitCode = static_cast<int>(code);
    return output;
  }
} // namespace platform::process
