// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation (issue #560): see SteamLink.h.

#include "online/SteamLink.h"

#include "online/SteamInterfaces.h"
#include "platform/PlatformDefines.h"

#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <system_error>
#include <utility>
#include <vector>

#if SCFA_PLATFORM_WINDOWS
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#else
#include <dlfcn.h>
#include <signal.h>
#include <sys/types.h>
#include <cerrno>
#endif

namespace scfa::online
{
  namespace
  {
    constexpr bool kWide = sizeof(void*) == 8;

    bool IsFile(
      const std::filesystem::path& path
    )
    {
      std::error_code error;
      return std::filesystem::is_regular_file(path, error);
    }

    void SetEnv(
      const char* const name,
      const std::string& value
    )
    {
#if SCFA_PLATFORM_WINDOWS
      // The CRT's copy and the process's own block, which the Steam client reads and children inherit.
      (void)::_putenv_s(name, value.c_str());
#else
      (void)::setenv(name, value.c_str(), 1);
#endif
    }

#if SCFA_PLATFORM_WINDOWS
    std::wstring Wide(
      const std::string& text
    )
    {
      if (text.empty()) {
        return {};
      }
      const int length = ::MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
      std::wstring wide(static_cast<std::size_t>(length), L'\0');
      (void)::MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), wide.data(), length);
      return wide;
    }

    /**
     * A path as UTF-8 in a plain string, as SteamClientFiles keeps it (Wide reads it back).
     */
    std::string Utf8(
      const std::filesystem::path& path
    )
    {
      const std::wstring& wide = path.native();
      if (wide.empty()) {
        return {};
      }
      const int length =
        ::WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), nullptr, 0, nullptr, nullptr);
      std::string text(static_cast<std::size_t>(length), '\0');
      (void)::WideCharToMultiByte(
        CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), text.data(), length, nullptr, nullptr
      );
      return text;
    }

    std::optional<std::wstring> RegistryText(
      const HKEY root,
      const wchar_t* const key,
      const wchar_t* const value,
      const DWORD flags
    )
    {
      DWORD bytes = 0;
      if (
        ::RegGetValueW(root, key, value, RRF_RT_REG_SZ | flags, nullptr, nullptr, &bytes) != ERROR_SUCCESS ||
        bytes < sizeof(wchar_t)
      ) {
        return std::nullopt;
      }
      std::wstring text(bytes / sizeof(wchar_t), L'\0');
      if (::RegGetValueW(root, key, value, RRF_RT_REG_SZ | flags, nullptr, text.data(), &bytes) != ERROR_SUCCESS) {
        return std::nullopt;
      }
      text.resize(::wcsnlen(text.c_str(), text.size()));
      return text;
    }

    DWORD RegistryNumber(
      const HKEY root,
      const wchar_t* const key,
      const wchar_t* const value,
      const DWORD flags
    )
    {
      DWORD number = 0;
      DWORD bytes = sizeof(number);
      if (::RegGetValueW(root, key, value, RRF_RT_REG_DWORD | flags, nullptr, &number, &bytes) != ERROR_SUCCESS) {
        return 0;
      }
      return number;
    }

    /**
     * False when the process is known to run under another account; one that can't be told counts as ours.
     */
    bool RunsAsThisUser(
      const HANDLE process
    )
    {
      const auto user = [](const HANDLE of, std::vector<std::uint8_t>& out) -> PSID {
        HANDLE token = nullptr;
        if (!::OpenProcessToken(of, TOKEN_QUERY, &token)) {
          return nullptr;
        }
        DWORD bytes = 0;
        (void)::GetTokenInformation(token, TokenUser, nullptr, 0, &bytes);
        out.resize(bytes);
        const bool read = bytes != 0 && ::GetTokenInformation(token, TokenUser, out.data(), bytes, &bytes) != FALSE;
        (void)::CloseHandle(token);
        return read ? reinterpret_cast<const TOKEN_USER*>(out.data())->User.Sid : nullptr;
      };
      std::vector<std::uint8_t> theirBytes;
      std::vector<std::uint8_t> ourBytes;
      const PSID theirs = user(process, theirBytes);
      const PSID ours = user(::GetCurrentProcess(), ourBytes);
      return theirs == nullptr || ours == nullptr || ::EqualSid(theirs, ours) != FALSE;
    }

    /**
     * A process of that id runs. With `ownOnly`, one under this account: another's (mostly no access) counts as none.
     */
    bool ProcessRuns(
      const DWORD pid,
      const bool ownOnly
    )
    {
      if (pid == 0) {
        return false;
      }
      const HANDLE process = ::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
      if (process == nullptr) {
        return !ownOnly && ::GetLastError() == ERROR_ACCESS_DENIED;
      }
      DWORD code = 0;
      const bool runs =
        ::GetExitCodeProcess(process, &code) != FALSE && code == STILL_ACTIVE && (!ownOnly || RunsAsThisUser(process));
      (void)::CloseHandle(process);
      return runs;
    }

    void* OpenLibrary(
      const std::string& path
    )
    {
      // Its own folder first for what it loads (Steam's tier0 and vstdlib beside steamclient).
      return ::LoadLibraryExW(Wide(path).c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    }

    void* LibrarySymbol(
      void* const module,
      const char* const name
    )
    {
      return reinterpret_cast<void*>(::GetProcAddress(static_cast<HMODULE>(module), name));
    }

    bool LibraryLoaded(
      const std::string& path
    )
    {
      return ::GetModuleHandleW(std::filesystem::path(Wide(path)).filename().c_str()) != nullptr;
    }
#else
    void* OpenLibrary(
      const std::string& path
    )
    {
      return ::dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
    }

    void* LibrarySymbol(
      void* const module,
      const char* const name
    )
    {
      return ::dlsym(module, name);
    }

    bool LibraryLoaded(
      const std::string& path
    )
    {
      void* const module = ::dlopen(path.c_str(), RTLD_NOW | RTLD_NOLOAD);
      if (module != nullptr) {
        (void)::dlclose(module); // only the reference RTLD_NOLOAD added
      }
      return module != nullptr;
    }
#endif
  } // namespace

  std::optional<SteamClientFiles> FindRunningSteam()
  {
#if SCFA_PLATFORM_WINDOWS
    const wchar_t* const clientName = kWide ? L"steamclient64.dll" : L"steamclient.dll";
    const wchar_t* const overlayName = kWide ? L"GameOverlayRenderer64.dll" : L"GameOverlayRenderer.dll";

    // What the running client writes for games (steam_api reads the same): its process id and steamclient's path.
    const wchar_t* const active = L"Software\\Valve\\Steam\\ActiveProcess";
    std::filesystem::path folder;
    DWORD pid = RegistryNumber(HKEY_CURRENT_USER, active, L"pid", 0);
    if (
      const auto client = RegistryText(HKEY_CURRENT_USER, active, kWide ? L"SteamClientDll64" : L"SteamClientDll", 0);
      client.has_value() && !client->empty()
    ) {
      folder = std::filesystem::path(*client).parent_path();
    }
    const bool told = pid != 0; // by this account's own key: ours, also when it runs as administrator
    // Else the install's own key (the 32-bit view, where Steam's installer writes it), for every account's Steam.
    if (pid == 0 || folder.empty()) {
      const wchar_t* const install = L"SOFTWARE\\Valve\\Steam";
      if (pid == 0) {
        pid = RegistryNumber(HKEY_LOCAL_MACHINE, install, L"SteamPID", RRF_SUBKEY_WOW6432KEY);
      }
      if (folder.empty()) {
        if (const auto path = RegistryText(HKEY_LOCAL_MACHINE, install, L"InstallPath", RRF_SUBKEY_WOW6432KEY)) {
          folder = std::filesystem::path(*path);
        }
      }
    }
    if (folder.empty() || !ProcessRuns(pid, !told)) {
      return std::nullopt;
    }
    SteamClientFiles files;
    const std::filesystem::path client = folder / clientName;
    if (!IsFile(client)) {
      return std::nullopt;
    }
    files.clientLibrary = Utf8(client);
    files.process = pid;
    if (const std::filesystem::path overlay = folder / overlayName; IsFile(overlay)) {
      files.overlayLibrary = Utf8(overlay);
    }
    return files;
#else
    const char* const home = std::getenv("HOME");
    if (home == nullptr || *home == '\0') {
      return std::nullopt;
    }
    const std::filesystem::path homeDir(home);
    // Linux: the client writes ~/.steam/steam.pid while it runs and keeps the steamclient for games in sdk64 / sdk32.
    const std::filesystem::path pidFile = homeDir / ".steam" / "steam.pid";
    long pid = 0;
    if (std::ifstream in(pidFile); in) {
      in >> pid;
    }
    if (pid > 0 && (::kill(static_cast<pid_t>(pid), 0) == 0 || errno == EPERM)) {
      const std::vector<std::filesystem::path> candidates = {
        homeDir / ".steam" / (kWide ? "sdk64" : "sdk32") / "steamclient.so",
        homeDir / ".steam" / "steam" / (kWide ? "linux64" : "linux32") / "steamclient.so",
        homeDir / ".local" / "share" / "Steam" / (kWide ? "linux64" : "linux32") / "steamclient.so",
      };
      for (const std::filesystem::path& candidate : candidates) {
        if (IsFile(candidate)) {
          return SteamClientFiles{candidate.string(), {}};
        }
      }
      return std::nullopt;
    }
    // Steam in a Flatpak or Snap sandbox keeps its home folder there, and its pid file holds the sandbox's process id,
    // which this process can't check: a pid file and a steamclient are enough, and Connect finds out whether it
    // answers.
    for (const std::filesystem::path& root :
         {homeDir / ".var" / "app" / "com.valvesoftware.Steam", homeDir / "snap" / "steam" / "common"}) {
      if (!IsFile(root / ".steam" / "steam.pid")) {
        continue;
      }
      for (const std::filesystem::path& candidate :
           {root / ".steam" / (kWide ? "sdk64" : "sdk32") / "steamclient.so",
            root / ".local" / "share" / "Steam" / (kWide ? "linux64" : "linux32") / "steamclient.so"}) {
        if (IsFile(candidate)) {
          return SteamClientFiles{candidate.string(), {}};
        }
      }
    }
    // macOS: no pid file; the steamclient inside Steam's application folder answers only while Steam runs.
    const std::filesystem::path mac = homeDir / "Library" / "Application Support" / "Steam" / "Steam.AppBundle" /
      "Steam" / "Contents" / "MacOS" / "steamclient.dylib";
    if (IsFile(mac)) {
      return SteamClientFiles{mac.string(), {}};
    }
    return std::nullopt;
#endif
  }

  const char* SteamStateName(
    const SteamLink::State state
  )
  {
    switch (state) {
    case SteamLink::State::Off:
      return "off";
    case SteamLink::State::NoSteam:
      return "no Steam";
    case SteamLink::State::NoAccount:
      return "no Steam account signed in";
    case SteamLink::State::NotOwned:
      return "the Steam account doesn't own the game";
    case SteamLink::State::Connected:
      return "connected";
    case SteamLink::State::Lost:
      return "Steam closed";
    }
    return "?";
  }

  SteamLink::SteamLink(
    const std::uint32_t appId
  )
    : appId_(appId)
  {}

  SteamLink::~SteamLink()
  {
    Disconnect();
  }

  void SteamLink::SetLog(
    std::function<void(const char*)> log
  )
  {
    log_ = std::move(log);
  }

  void SteamLink::SetBeforeRelease(
    std::function<void()> beforeRelease
  )
  {
    beforeRelease_ = std::move(beforeRelease);
  }

  void SteamLink::SetOnJoin(
    std::function<void(std::uint64_t person, std::string text)> onJoin
  )
  {
    onJoin_ = std::move(onJoin);
  }

  void* SteamLink::Interface(
    const char* const version
  )
  {
    if (state_ != State::Connected) {
      return nullptr;
    }
    auto* const client = static_cast<steamapi::ISteamClient*>(client_);
    if (void* const found = client->GetISteamGenericInterface(user_, pipe_, version)) {
      return found;
    }
    return client->GetISteamGenericInterface(0, pipe_, version); // one that belongs to no user
  }

  void SteamLink::Log(
    const std::string& line
  ) const
  {
    if (log_) {
      log_(line.c_str());
    }
  }

  void SteamLink::PrepareEnvironment(
    const bool overlay
  )
  {
    const std::string id = std::to_string(appId_);
    SetEnv("SteamAppId", id);
    SetEnv("SteamGameId", id);
    if (overlay) {
      SetEnv("SteamOverlayGameId", id);
      // Steam's Vulkan overlay layer is installed as an implicit layer that this switch turns on.
      SetEnv("ENABLE_VK_LAYER_VALVE_steam_overlay_1", "1");
    }
  }

  bool SteamLink::LoadOverlay(
    const SteamClientFiles& files
  )
  {
    if (overlayLoaded_) {
      return true;
    }
    if (files.overlayLibrary.empty()) {
      return false;
    }
    if (LibraryLoaded(files.overlayLibrary)) {
      Log("steam: the overlay is in the process already");
      overlayLoaded_ = true;
      return true;
    }
    if (OpenLibrary(files.overlayLibrary) == nullptr) {
      Log("steam: couldn't load the overlay (" + files.overlayLibrary + ")");
      return false;
    }
    Log("steam: overlay loaded (" + files.overlayLibrary + ")");
    overlayLoaded_ = true;
    return true;
  }

  bool SteamLink::LoadClient(
    const std::string& path
  )
  {
    if (clientModule_ != nullptr) {
      return clientPath_ == path;
    }
    void* const module = OpenLibrary(path);
    if (module == nullptr) {
      Log("steam: couldn't load " + path);
      return false;
    }
    const auto create = reinterpret_cast<steamapi::CreateInterfaceFn>(LibrarySymbol(module, "CreateInterface"));
    getCallback_ = LibrarySymbol(module, "Steam_BGetCallback");
    freeCallback_ = LibrarySymbol(module, "Steam_FreeLastCallback");
    if (create == nullptr || getCallback_ == nullptr || freeCallback_ == nullptr) {
      Log("steam: " + path + " lacks the functions games use");
      return false; // stays loaded, as a Steam library may be: unloading it is never safe
    }
    int code = 0;
    client_ = create(steamapi::kClientVersion, &code);
    if (client_ == nullptr) {
      Log(std::string("steam: the Steam client has no ") + steamapi::kClientVersion);
      return false;
    }
    Log("steam: using " + path);
    clientModule_ = module;
    clientPath_ = path;
    return true;
  }

  SteamLink::State SteamLink::Connect(
    const SteamClientFiles& files
  )
  {
    if (state_ == State::Connected) {
      return state_;
    }
    if (GaveUpOn(files)) {
      return state_ = State::NoSteam;
    }
    // A failure is logged when it differs from the last attempt's, so retries stay quiet.
    const State before = state_;
    const auto fail = [&](const State state, const std::string& line) {
      state_ = state;
      if (state != before) {
        Log(line);
      }
      return state_;
    };
    if (!LoadClient(files.clientLibrary)) {
      return fail(State::NoSteam, "steam: no Steam client to talk to");
    }
    auto* const client = static_cast<steamapi::ISteamClient*>(client_);
    pipe_ = client->CreateSteamPipe();
    if (pipe_ == 0) {
      refusedPipes_ = files.process == refusingProcess_ ? refusedPipes_ + 1 : 1;
      refusingProcess_ = files.process;
      (void)fail(State::NoSteam, "steam: no pipe to the Steam client");
      if (GaveUpOn(files)) {
        Log("steam: this Steam client can't be reached; not tried again until it restarts");
      }
      return state_;
    }
    user_ = client->ConnectToGlobalUser(pipe_);
    if (user_ == 0) {
      (void)client->BReleaseSteamPipe(pipe_);
      pipe_ = 0;
      return fail(State::NoAccount, "steam: no account signed in to Steam");
    }
    auto* const apps = static_cast<steamapi::ISteamApps*>(client->GetISteamApps(user_, pipe_, steamapi::kAppsVersion));
    if (apps == nullptr || !apps->BIsSubscribedApp(appId_)) {
      client->ReleaseUser(pipe_, user_);
      (void)client->BReleaseSteamPipe(pipe_);
      (void)client->BShutdownIfAllPipesClosed();
      user_ = 0;
      pipe_ = 0;
      if (apps == nullptr) { // not a yes, and it may answer later, such as after its start
        return fail(State::NoSteam, "steam: Steam doesn't say whether the account owns the game");
      }
      return fail(State::NotOwned, "steam: the account signed in to Steam doesn't own app " + std::to_string(appId_));
    }
    state_ = State::Connected;
    overlayOpen_ = false;
    Log("steam: connected as app " + std::to_string(appId_));
    return state_;
  }

  void SteamLink::Poll()
  {
    if (state_ != State::Connected) {
      return;
    }
    const auto getCallback = reinterpret_cast<steamapi::GetCallbackFn>(getCallback_);
    const auto freeCallback = reinterpret_cast<steamapi::FreeLastCallbackFn>(freeCallback_);
    bool closing = false;
    // A bounded batch per call: what's left comes on the next.
    for (int taken = 0; taken < 64 && !closing; ++taken) {
      steamapi::CallbackMsg message{};
      std::int32_t ignored = 0;
      if (!getCallback(pipe_, &message, &ignored)) {
        break;
      }
      if (message.callback == steamapi::kGameOverlayActivated) {
        const bool open = message.param != nullptr && message.paramSize >= 1 && message.param[0] != 0;
        if (open != overlayOpen_) {
          overlayOpen_ = open;
          Log(open ? "steam: overlay opened" : "steam: overlay closed");
        }
      } else if (
        message.callback == steamapi::kGameJoinRequested && message.param != nullptr &&
        message.paramSize >= static_cast<int>(sizeof(steamapi::GameJoinRequested))
      ) {
        steamapi::GameJoinRequested asked;
        std::memcpy(&asked, message.param, sizeof(asked));
        asked.text[sizeof(asked.text) - 1] = '\0';
        if (onJoin_) {
          onJoin_(asked.person, asked.text);
        }
      } else if (message.callback == steamapi::kSteamShutdown) {
        closing = true;
      }
      (void)freeCallback(pipe_);
    }
    if (closing) {
      Log("steam: Steam is closing");
      if (beforeRelease_) {
        beforeRelease_();
      }
      // The user's session ends with Steam; the pipe is given back so the library holds nothing of it.
      (void)static_cast<steamapi::ISteamClient*>(client_)->BReleaseSteamPipe(pipe_);
      pipe_ = 0;
      user_ = 0;
      overlayOpen_ = false;
      state_ = State::Lost;
    }
  }

  void SteamLink::Disconnect()
  {
    if (state_ != State::Connected) {
      return;
    }
    if (beforeRelease_) {
      beforeRelease_();
    }
    auto* const client = static_cast<steamapi::ISteamClient*>(client_);
    client->ReleaseUser(pipe_, user_);
    (void)client->BReleaseSteamPipe(pipe_);
    (void)client->BShutdownIfAllPipesClosed();
    pipe_ = 0;
    user_ = 0;
    overlayOpen_ = false;
    state_ = State::Off;
    Log("steam: disconnected");
  }
} // namespace scfa::online
