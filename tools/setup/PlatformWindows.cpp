// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// scfa-re-setup on Windows (Setup.h): FAF's folder in ProgramData, Steam and GOG from the registry, the shortcuts
// through the shell's own IShellLinkW, and the console.

#include "platform/PlatformDefines.h"

#if SCFA_PLATFORM_WINDOWS

#include <Windows.h>
#include <ShlObj.h>
#include <shobjidl.h>
#include <objbase.h>
#include <TlHelp32.h>

#include <algorithm>
#include <cstdio>
#include <iostream>
#include <iterator>
#include <system_error>

#include "Setup.h"
#include "update/FafGameFiles.h"
#include "update/Utf8Path.h"

namespace scfa::setup
{
  namespace
  {
    std::wstring Wide(
      const std::string& text
    )
    {
      return moho::PathFromUtf8(text).native();
    }

    std::string Narrow(
      const std::wstring& text
    )
    {
      return moho::PathToUtf8(std::filesystem::path(text));
    }

    /**
     * A string value from the registry, empty when there is none.
     */
    std::wstring RegistryString(
      HKEY root,
      const wchar_t* const path,
      const wchar_t* const value
    )
    {
      DWORD bytes = 0;
      if (::RegGetValueW(root, path, value, RRF_RT_REG_SZ, nullptr, nullptr, &bytes) != ERROR_SUCCESS || bytes == 0) {
        return {};
      }
      std::wstring text(bytes / sizeof(wchar_t), L'\0');
      if (::RegGetValueW(root, path, value, RRF_RT_REG_SZ, nullptr, text.data(), &bytes) != ERROR_SUCCESS) {
        return {};
      }
      text.resize(wcsnlen(text.c_str(), text.size()));
      return text;
    }

    std::filesystem::path KnownFolder(
      const KNOWNFOLDERID& id
    )
    {
      PWSTR path = nullptr;
      std::filesystem::path folder;
      if (SUCCEEDED(::SHGetKnownFolderPath(id, 0, nullptr, &path)) && path != nullptr) {
        folder = path;
      }
      ::CoTaskMemFree(path);
      return folder;
    }

    std::string LaunchArgs(
      const System& s
    )
    {
      std::string exe = s.exeName;
      if (exe.ends_with(".exe")) {
        exe.resize(exe.size() - 4);
      }
      return "/init init_faf.lua /nobugreport /log \"" + moho::PathToUtf8(s.fafData / "logs" / (exe + ".log")) + "\"";
    }
  } // namespace

  std::expected<System, std::string> NewSystem(
    const Options& o
  )
  {
    std::filesystem::path faf = moho::PathFromUtf8(o.fafData);
    if (faf.empty()) {
      std::filesystem::path programData = moho::PathFromEnv("ProgramData");
      if (programData.empty()) {
        programData = L"C:\\ProgramData";
      }
      faf = programData / "FAForever";
    }
    std::error_code error;
    faf = std::filesystem::absolute(faf, error);
    if (error) {
      return std::unexpected(error.message());
    }
    System s;
    s.fafData = faf;
    s.arch = "x64";
    s.exeName = "main_x64.exe";
    s.assetSuffix = "-x64.zip";
    s.installDir = faf / "bin_x64";
    if (o.x86) {
      // The 32-bit engine sits in FAF's own bin folder, next to ForgedAlliance.exe, which it leaves alone.
      s.arch = "x86";
      s.exeName = "main.exe";
      s.assetSuffix = "-x86.zip";
      s.installDir = faf / "bin";
    }
    if (!o.dir.empty()) {
      s.installDir = std::filesystem::absolute(moho::PathFromUtf8(o.dir), error);
      if (error) {
        return std::unexpected(error.message());
      }
    }
    return s;
  }

  std::vector<Check> PlatformChecks(
    const System& s
  )
  {
    // The engine reads FAF's init file and data relative to FAF's folder: bin_x64 must sit next to bin.
    if (
      scfa::update::Lower(moho::PathToUtf8(s.installDir.parent_path())) !=
      scfa::update::Lower(moho::PathToUtf8(s.fafData))
    ) {
      return {
        {"Install folder place",
         false,
         true,
         moho::PathToUtf8(s.installDir) + " is not inside " + moho::PathToUtf8(s.fafData) +
           "; the engine won't find FAF's files from there",
         {"Leave out --dir to install where the FAF client's files are."}}
      };
    }
    return {};
  }

  std::vector<std::string> WriteHint(
    const System& s
  )
  {
    return {"Run setup as administrator, or give your user write access to " + moho::PathToUtf8(s.fafData) + "."};
  }

  std::vector<std::filesystem::path> SteamRoots()
  {
    std::vector<std::filesystem::path> roots;
    const struct
    {
      HKEY root;
      const wchar_t* path;
      const wchar_t* value;
    } keys[] = {
      {HKEY_CURRENT_USER, L"Software\\Valve\\Steam", L"SteamPath"},
      {HKEY_LOCAL_MACHINE, L"SOFTWARE\\WOW6432Node\\Valve\\Steam", L"InstallPath"},
      {HKEY_LOCAL_MACHINE, L"SOFTWARE\\Valve\\Steam", L"InstallPath"},
    };
    for (const auto& key : keys) {
      if (const std::wstring value = RegistryString(key.root, key.path, key.value); !value.empty()) {
        roots.push_back(std::filesystem::path(value).make_preferred());
      }
    }
    roots.emplace_back(L"C:\\Program Files (x86)\\Steam");
    return roots;
  }

  std::filesystem::path FindFaInGog()
  {
    // GOG Galaxy and GOG's installers record their games in HKLM\SOFTWARE\[WOW6432Node\]GOG.com\Games\<id>.
    for (const wchar_t* const base : {L"SOFTWARE\\WOW6432Node\\GOG.com\\Games", L"SOFTWARE\\GOG.com\\Games"}) {
      HKEY games = nullptr;
      if (::RegOpenKeyExW(HKEY_LOCAL_MACHINE, base, 0, KEY_ENUMERATE_SUB_KEYS, &games) != ERROR_SUCCESS) {
        continue;
      }
      std::vector<std::wstring> ids;
      wchar_t name[256];
      for (DWORD i = 0;; ++i) {
        DWORD length = static_cast<DWORD>(std::size(name));
        if (::RegEnumKeyExW(games, i, name, &length, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS) {
          break;
        }
        ids.emplace_back(name, length);
      }
      ::RegCloseKey(games);
      for (const std::wstring& id : ids) {
        const std::wstring key = std::wstring(base) + L"\\" + id;
        const std::string gameName =
          scfa::update::Lower(Narrow(RegistryString(HKEY_LOCAL_MACHINE, key.c_str(), L"gameName")));
        const std::filesystem::path dir = RegistryString(HKEY_LOCAL_MACHINE, key.c_str(), L"path");
        if (gameName.contains("forged alliance") && IsFaInstall(dir)) {
          return dir.lexically_normal();
        }
      }
    }
    return {};
  }

  std::filesystem::path DocumentsFolder()
  {
    return KnownFolder(FOLDERID_Documents);
  }

  std::expected<std::uint64_t, std::string> FreeBytes(
    const std::filesystem::path& dir
  )
  {
    ULARGE_INTEGER free{};
    if (!::GetDiskFreeSpaceExW(dir.c_str(), &free, nullptr, nullptr)) {
      return std::unexpected(std::system_category().message(static_cast<int>(::GetLastError())));
    }
    return free.QuadPart;
  }

  std::expected<bool, std::string> EngineRunning(
    const std::filesystem::path& exe
  )
  {
    // Windows refuses to open a running exe for writing.
    const HANDLE file = ::CreateFileW(
      exe.c_str(),
      GENERIC_READ | GENERIC_WRITE,
      FILE_SHARE_READ | FILE_SHARE_WRITE,
      nullptr,
      OPEN_EXISTING,
      FILE_ATTRIBUTE_NORMAL,
      nullptr
    );
    if (file != INVALID_HANDLE_VALUE) {
      ::CloseHandle(file);
      return false;
    }
    const DWORD error = ::GetLastError();
    if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) {
      return false;
    }
    if (error == ERROR_SHARING_VIOLATION) {
      return true;
    }
    return std::unexpected(std::system_category().message(static_cast<int>(error)));
  }

  std::expected<std::vector<std::string>, std::string> CreateShortcuts(
    const System& s,
    const ShortcutWanted& wanted
  )
  {
    std::error_code ignored;
    std::filesystem::create_directories(s.fafData / "logs", ignored);
    const wchar_t* const name =
      s.arch == "x86" ? L"Forged Alliance (scfa-re x86).lnk" : L"Forged Alliance (scfa-re).lnk";
    const HRESULT com = ::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    std::vector<std::string> links;
    std::string failure;
    for (const KNOWNFOLDERID* const folder : {&FOLDERID_Desktop, &FOLDERID_Programs}) {
      const std::filesystem::path dir = KnownFolder(*folder);
      if (dir.empty() || !wanted(dir)) {
        continue;
      }
      IShellLinkW* link = nullptr;
      HRESULT hr = ::CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link));
      if (SUCCEEDED(hr)) {
        const std::filesystem::path target = s.installDir / moho::PathFromUtf8(s.exeName);
        link->SetPath(target.c_str());
        link->SetArguments(Wide(LaunchArgs(s)).c_str());
        link->SetWorkingDirectory(s.installDir.c_str());
        link->SetIconLocation(target.c_str(), 0);
        link->SetDescription(L"The rebuilt Forged Alliance engine");
        IPersistFile* file = nullptr;
        hr = link->QueryInterface(IID_PPV_ARGS(&file));
        if (SUCCEEDED(hr)) {
          const std::filesystem::path path = dir / name;
          hr = file->Save(path.c_str(), TRUE);
          file->Release();
          if (SUCCEEDED(hr)) {
            links.push_back(moho::PathToUtf8(path));
          }
        }
        link->Release();
      }
      if (FAILED(hr) && failure.empty()) {
        failure = std::system_category().message(static_cast<int>(hr));
      }
    }
    if (SUCCEEDED(com)) {
      ::CoUninitialize();
    }
    if (links.empty() && !failure.empty()) {
      return std::unexpected(failure);
    }
    return links;
  }

  std::filesystem::path FafClientPrefs()
  {
    const std::filesystem::path roaming = moho::PathFromEnv("APPDATA");
    return roaming.empty() ? roaming : roaming / "Forged Alliance Forever" / "client.prefs";
  }

  bool FafClientRunning()
  {
    const HANDLE processes = ::CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (processes == INVALID_HANDLE_VALUE) {
      return false;
    }
    PROCESSENTRY32W process{};
    process.dwSize = sizeof(process);
    bool running = false;
    for (BOOL more = ::Process32FirstW(processes, &process); more && !running;
         more = ::Process32NextW(processes, &process)) {
      running = ::_wcsicmp(process.szExeFile, L"faf-client.exe") == 0;
    }
    ::CloseHandle(processes);
    return running;
  }

  void AfterInstall(
    const System& s,
    const bool shortcut
  )
  {
    if (shortcut) {
      std::printf("Start it with the \"Forged Alliance (scfa-re)\" shortcut, or from that folder with:\n");
    } else {
      std::printf("Start it from that folder with:\n");
    }
    std::printf("  %s %s\n", s.exeName.c_str(), LaunchArgs(s).c_str());
    std::printf("If the game crashes, it writes scfa_crash_<date>.txt next to the exe; please attach it, with the\n");
    std::printf("log, to an issue at https://github.com/Draiget/scfa-re/issues.\n");
  }

  std::string ReadHidden(
    const std::string& question
  )
  {
    std::printf("%s", question.c_str());
    std::fflush(stdout);
    const HANDLE input = ::GetStdHandle(STD_INPUT_HANDLE);
    DWORD mode = 0;
    std::string line;
    if (::GetConsoleMode(input, &mode) == 0) {
      std::getline(std::cin, line);
    } else {
      ::SetConsoleMode(input, (mode | ENABLE_LINE_INPUT) & ~static_cast<DWORD>(ENABLE_ECHO_INPUT));
      wchar_t typed[512]{};
      DWORD count = 0;
      ::ReadConsoleW(input, typed, static_cast<DWORD>(std::size(typed) - 1), &count, nullptr);
      ::SetConsoleMode(input, mode);
      char utf8[1536]{};
      const int size = ::WideCharToMultiByte(
        CP_UTF8, 0, typed, static_cast<int>(count), utf8, static_cast<int>(std::size(utf8)), nullptr, nullptr
      );
      line.assign(utf8, static_cast<std::size_t>(std::max(size, 0)));
      ::SecureZeroMemory(typed, sizeof(typed));
      ::SecureZeroMemory(utf8, sizeof(utf8));
    }
    std::printf("\n");
    while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) {
      line.pop_back();
    }
    return line;
  }

  void PauseIfOwnConsole()
  {
    // Started by a double click, setup is the only process on its console, whose window would close at once.
    DWORD ids[4];
    if (::GetConsoleProcessList(ids, static_cast<DWORD>(std::size(ids))) == 1) {
      std::printf("\nPress Enter to close this window.");
      std::fflush(stdout);
      std::string line;
      std::getline(std::cin, line);
    }
  }

  void WaitForProcess(
    const long pid
  )
  {
    const HANDLE process = ::OpenProcess(SYNCHRONIZE, FALSE, static_cast<DWORD>(pid));
    if (process == nullptr) {
      return;
    }
    ::WaitForSingleObject(process, INFINITE);
    ::CloseHandle(process);
  }
} // namespace scfa::setup

#endif
