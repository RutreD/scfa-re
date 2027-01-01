// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "HomeSystem.h"

#include "platform/CommandLineQuote.h"

#include <Windows.h>

#include <ShObjIdl.h>
#include <ShlObj.h>

#include <algorithm>
#include <array>
#include <format>
#include <optional>
#include <set>
#include <vector>

namespace scfa::replays
{
  namespace
  {
    constexpr const wchar_t* kErrorBox = L"Ack!"; ///< the title of the engine's box with an error

    std::vector<HWND> WindowsOf(
      DWORD process
    )
    {
      struct Search
      {
        DWORD process;
        std::vector<HWND> found;
      } search{process, {}};
      (void)::EnumWindows([](HWND window, LPARAM into) -> BOOL {
        Search& all = *reinterpret_cast<Search*>(into); // what EnumWindows hands on
        DWORD owner = 0;
        ::GetWindowThreadProcessId(window, &owner);
        if (owner == all.process) {
          all.found.push_back(window);
        }
        return TRUE;
      }, reinterpret_cast<LPARAM>(&search));
      return std::move(search.found);
    }

    /**
     * What stands in a window. It doesn't wait for one that takes no messages any more.
     */
    std::wstring TextIn(
      HWND window
    )
    {
      DWORD_PTR length = 0;
      if (
        !::SendMessageTimeoutW(window, WM_GETTEXTLENGTH, 0, 0, SMTO_ABORTIFHUNG, 1000, &length) || length == 0 ||
        length > 8192
      ) {
        return {};
      }
      std::wstring text(length + 1, L'\0');
      DWORD_PTR came = 0;
      if (!::SendMessageTimeoutW(
            window, WM_GETTEXT, text.size(), reinterpret_cast<LPARAM>(text.data()), SMTO_ABORTIFHUNG, 1000, &came
          )) {
        return {};
      }
      text.resize(came);
      return text;
    }

    /**
     * Closes the box, and returns what it said.
     */
    std::string Acknowledge(
      HWND box
    )
    {
      std::wstring said;
      for (HWND child = ::GetWindow(box, GW_CHILD); child != nullptr; child = ::GetWindow(child, GW_HWNDNEXT)) {
        wchar_t kind[64]{};
        (void)::GetClassNameW(child, kind, 64);
        const std::wstring text = TextIn(child);
        if (std::wstring_view(kind) == L"Static" && !text.empty()) {
          said += (said.empty() ? L"" : L" | ") + text;
        } else if (std::wstring_view(kind) == L"Button" && text == L"OK") {
          (void)::PostMessageW(child, BM_CLICK, 0, 0);
        }
      }
      return TextOf(fs::path(said));
    }

    class GameWithWindow : public Program
    {
    public:
      GameWithWindow(
        const fs::path& program,
        const Words& args,
        std::string window
      )
        : window_(std::move(window))
      {
        std::wstring line;
        const auto add = [&](const std::wstring& argument) {
          line += line.empty() ? L"" : L" ";
          platform::AppendQuotedArgument(std::wstring_view(argument), [&](wchar_t c) {
            line += c;
          });
        };
        add(program.native());
        for (const std::string& argument : args) {
          add(PathOf(argument).native());
        }
        (void)::SetEnvironmentVariableW(L"__COMPAT_LAYER", L"HighDpiAware"); // the size of its window is in pixels
        STARTUPINFOW startup{};
        startup.cb = sizeof(startup);
        startup.dwFlags = STARTF_USESHOWWINDOW; // the game's window appears so
        startup.wShowWindow = window_ == "normal" ? SW_SHOWNOACTIVATE : SW_SHOWMINNOACTIVE;
        PROCESS_INFORMATION info{};
        if (!::CreateProcessW(
              program.c_str(),
              line.data(),
              nullptr,
              nullptr,
              FALSE,
              CREATE_SUSPENDED,
              nullptr,
              program.parent_path().c_str(),
              &startup,
              &info
            )) {
          throw Failure(std::format("{} doesn't start (error {})", TextOf(program), ::GetLastError()));
        }
        process_ = info.hProcess;
        id_ = info.dwProcessId;
        job_ = ::CreateJobObjectW(nullptr, nullptr);
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
        limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        const bool runs = job_ != nullptr &&
          ::SetInformationJobObject(job_, JobObjectExtendedLimitInformation, &limits, sizeof(limits)) != FALSE &&
          ::AssignProcessToJobObject(job_, process_) != FALSE && ::ResumeThread(info.hThread) != static_cast<DWORD>(-1);
        const DWORD refused = ::GetLastError();
        ::CloseHandle(info.hThread);
        if (!runs) { // a game that wouldn't end with this tool: it hasn't run yet
          Stop();
          ::CloseHandle(job_);
          ::CloseHandle(process_);
          throw Failure(std::format("{} can't be ended with this tool (error {})", TextOf(program), refused));
        }
      }

      ~GameWithWindow() override
      {
        Stop();
        ::CloseHandle(job_);
        ::CloseHandle(process_);
      }

      bool Running() override
      {
        return ::WaitForSingleObject(process_, 0) == WAIT_TIMEOUT;
      }

      int ExitCode() const override
      {
        DWORD code = 0;
        (void)::GetExitCodeProcess(process_, &code);
        return static_cast<int>(code);
      }

      long long Id() const override
      {
        return id_;
      }

      void Stop() override
      {
        if (Running()) {
          (void)::TerminateProcess(process_, 1);
          (void)::WaitForSingleObject(process_, 30000);
        }
      }

      Words Tend() override
      {
        Words said;
        for (HWND window : WindowsOf(id_)) {
          if (TextIn(window) == kErrorBox) {
            said.push_back(Acknowledge(window));
          } else if (window_ != "normal" && ::IsWindowVisible(window)) {
            if (!::IsIconic(window)) {
              (void)::ShowWindowAsync(window, SW_SHOWMINNOACTIVE);
            }
            if (window_ == "hidden" && !hidden_.contains(window) && HideButton(window)) {
              hidden_.insert(window);
            }
          }
        }
        return said;
      }

    private:
      /**
       * Takes the button of <window> out of the taskbar.
       */
      static bool HideButton(
        HWND window
      )
      {
        (void)::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        ITaskbarList* taskbar = nullptr;
        if (FAILED(::CoCreateInstance(CLSID_TaskbarList, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&taskbar)))) {
          return false;
        }
        const bool done = SUCCEEDED(taskbar->HrInit()) && SUCCEEDED(taskbar->DeleteTab(window));
        taskbar->Release();
        return done;
      }

      std::string window_;
      HANDLE process_ = nullptr;
      HANDLE job_ = nullptr;
      DWORD id_ = 0;
      std::set<HWND> hidden_;
    };

    /**
     * Variables of this program, which a game that it starts gets too, until this goes.
     */
    class Variables
    {
    public:
      void Set(
        const wchar_t* name,
        const fs::path& value
      )
      {
        std::optional<std::wstring> before;
        if (const DWORD size = ::GetEnvironmentVariableW(name, nullptr, 0); size != 0) {
          before.emplace(size, L'\0');
          before->resize(::GetEnvironmentVariableW(name, before->data(), size));
        }
        before_.emplace_back(name, std::move(before));
        (void)::SetEnvironmentVariableW(name, value.c_str());
      }

      Variables() = default;
      Variables(const Variables&) = delete;
      Variables& operator=(const Variables&) = delete;
      ~Variables()
      {
        for (const auto& [name, value] : before_) {
          (void)::SetEnvironmentVariableW(name, value ? value->c_str() : nullptr);
        }
        ::SHFlushSFCache(); // the system keeps its answers for this program
      }

    private:
      std::vector<std::pair<const wchar_t*, std::optional<std::wstring>>> before_;
    };

    struct ProfileFolder
    {
      int system; ///< the number that the game asks the system with
      const wchar_t* below;
    };
    constexpr std::array kProfileFolders = {
      ProfileFolder{CSIDL_PERSONAL, L"Documents"},
      ProfileFolder{CSIDL_APPDATA, L"AppData\\Roaming"},
      ProfileFolder{CSIDL_LOCAL_APPDATA, L"AppData\\Local"},
    };
    constexpr const wchar_t* kTemporary = L"AppData\\Local\\Temp";
  } // namespace

  GameProfile::GameProfile(
    fs::path folder
  )
    : folder_(fs::absolute(folder).lexically_normal().make_preferred())
  {
    fs::remove_all(folder_);
    fs::create_directories(folder_ / kTemporary);
    for (const ProfileFolder& one : kProfileFolders) {
      fs::create_directories(folder_ / one.below);
    }
    // Without this file the game follows the public control service. An empty one lists none.
    Save(folder_ / "AppData/Local/scfa-re/online/control-services.txt", "");
  }

  GameProfile::~GameProfile()
  {
    std::error_code ignored; // a scanner may hold a file; the next game with this profile empties it
    fs::remove_all(folder_, ignored);
  }

  void GameProfile::Start(
    const fs::path& program,
    Words args,
    const std::function<void(const fs::path&, const Words&)>& start
  ) const
  {
    Variables variables;
    variables.Set(L"USERPROFILE", folder_);
    variables.Set(L"HOMEDRIVE", folder_.root_name());
    variables.Set(L"HOMEPATH", folder_.root_directory() / folder_.relative_path());
    variables.Set(L"APPDATA", folder_ / L"AppData\\Roaming");
    variables.Set(L"LOCALAPPDATA", folder_ / L"AppData\\Local");
    variables.Set(L"TEMP", folder_ / kTemporary);
    variables.Set(L"TMP", folder_ / kTemporary);
    ::SHFlushSFCache(); // else it answers with the folders of the game before
    // The system answers from the variables, unless the player moved a folder to a fixed place.
    for (const ProfileFolder& one : kProfileFolders) {
      wchar_t path[MAX_PATH]{};
      const HRESULT asked = ::SHGetFolderPathW(nullptr, one.system, nullptr, SHGFP_TYPE_CURRENT, path);
      const fs::path mine = folder_ / one.below;
      if (FAILED(asked) || ::CompareStringOrdinal(path, -1, mine.c_str(), -1, TRUE) != CSTR_EQUAL) {
        throw Failure(
          std::format(
            "no game was started: it would use the player's folder {} and not {}", TextOf(fs::path(path)), TextOf(mine)
          )
        );
      }
    }
    start(program, args);
  }

  fs::path GameProfile::Replay() const
  {
    return folder_ / "replay";
  }

  std::unique_ptr<Program> StartWithWindow(
    const fs::path& program,
    const Words& args,
    const std::string& window
  )
  {
    return std::make_unique<GameWithWindow>(program, args, window);
  }

  bool SetSuspended(
    long long id,
    bool suspended
  )
  {
    // Windows documents no call for a whole program; these two are what its Resource Monitor uses.
    using Call = LONG(NTAPI*)(HANDLE process);
    static const HMODULE system = ::GetModuleHandleW(L"ntdll.dll");
    const Call call =
      reinterpret_cast<Call>(::GetProcAddress(system, suspended ? "NtSuspendProcess" : "NtResumeProcess"));
    HANDLE process = ::OpenProcess(PROCESS_SUSPEND_RESUME, FALSE, static_cast<DWORD>(id));
    if (process == nullptr || call == nullptr) {
      return false;
    }
    const bool done = call(process) >= 0;
    ::CloseHandle(process);
    return done;
  }

  void EndLeftOver(
    long long,
    const std::string&
  )
  {}

  void LeaveConsole()
  {
    (void)::FreeConsole();
  }

  struct Keys::Before
  {
    DWORD in = 0;
    DWORD out = 0;
    UINT page = 0;
  };

  Keys::Keys()
    : before_(std::make_unique<Before>())
  {
    HANDLE out = ::GetStdHandle(STD_OUTPUT_HANDLE);
    if (::GetConsoleMode(out, &before_->out)) {
      (void)::SetConsoleMode(out, before_->out | ENABLE_VIRTUAL_TERMINAL_PROCESSING);
    }
    before_->page = ::GetConsoleOutputCP();
    (void)::SetConsoleOutputCP(CP_UTF8);
    // In the mode QuickEdit a click into the window holds everything that is written until Esc.
    HANDLE in = ::GetStdHandle(STD_INPUT_HANDLE);
    if (::GetConsoleMode(in, &before_->in)) {
      constexpr DWORD kOff = ENABLE_QUICK_EDIT_MODE | ENABLE_PROCESSED_INPUT; // the second: Ctrl+C is a key
      (void)::SetConsoleMode(in, (before_->in & ~kOff) | ENABLE_EXTENDED_FLAGS);
    }
  }

  Keys::~Keys()
  {
    if (before_->in != 0) {
      (void)::SetConsoleMode(::GetStdHandle(STD_INPUT_HANDLE), before_->in);
    }
    if (before_->out != 0) {
      (void)::SetConsoleMode(::GetStdHandle(STD_OUTPUT_HANDLE), before_->out);
    }
    (void)::SetConsoleOutputCP(before_->page);
  }

  std::optional<char> Keys::Next()
  {
    // _kbhit counts events that are no letters, and _getch then waits for one.
    HANDLE in = ::GetStdHandle(STD_INPUT_HANDLE);
    DWORD waiting = 0;
    while (::GetNumberOfConsoleInputEvents(in, &waiting) && waiting != 0) {
      INPUT_RECORD event{};
      DWORD came = 0;
      if (!::ReadConsoleInputW(in, &event, 1, &came) || came == 0) {
        break;
      }
      const wchar_t key =
        event.EventType == KEY_EVENT && event.Event.KeyEvent.bKeyDown ? event.Event.KeyEvent.uChar.UnicodeChar : L'\0';
      if (key > 0 && key < 128) {
        return static_cast<char>(key);
      }
    }
    return std::nullopt;
  }

  std::pair<std::size_t, std::size_t> ScreenSize()
  {
    CONSOLE_SCREEN_BUFFER_INFO info{};
    if (!::GetConsoleScreenBufferInfo(::GetStdHandle(STD_OUTPUT_HANDLE), &info)) {
      return {120, 40};
    }
    return {
      static_cast<std::size_t>(info.srWindow.Right - info.srWindow.Left + 1),
      static_cast<std::size_t>(info.srWindow.Bottom - info.srWindow.Top + 1),
    };
  }
} // namespace scfa::replays
