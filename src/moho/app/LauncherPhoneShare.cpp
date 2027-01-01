// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation: Share to phone, the launcher's side of src/online/PhoneShare.h, for its Options
// tab (data/scfa/modules/lua/ui/launcher/phonepage.lua; docs/playing/PHONE_SHARE.md). The share gives Forged Alliance's
// folder that FAF's fa_path.lua names, FAF's game files from the data folder the game runs on and the UI mods that are
// on, so the Android app is set up from this computer. Not in the Android build: there the phone is the share's other
// side.

#include "platform/PlatformDefines.h"

#if !SCFA_PLATFORM_ANDROID // the phone is the share's other side: the app takes the files (PcShare.java)

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <mutex>
#include <string>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#include "scfa/core/utils/Logging.h"
#include "lua/LuaObject.h"
#include "moho/app/LauncherPaths.h"
#include "moho/app/ModFolder.h"
#include "moho/app/OnlineLauncher.h"
#include "moho/app/ProfileFile.h"
#include "moho/lua/CScrLuaBinder.h"
#include "moho/lua/CScrLuaInitForm.h"
#include "online/Json.h"
#include "online/PhoneShare.h"
#include "online/QrCode.h"
#include "online/link/LinkSocket.h"
#include "platform/Http.h"
#include "platform/Process.h"
#include "scfa/core/containers/String.h"
#include "scfa/core/diagnostics/BuildInfo.h"
#include "update/FafGameFiles.h"
#include "update/PhoneShareApk.h"
#include "update/ResumableDownload.h"
#include "update/UpdateRules.h"
#include "update/Utf8Path.h"

namespace
{
  /**
   * The one share; Lua calls it on the game's thread only. Stopped before the end by `PHONESHARE_Shutdown`.
   */
  scfa::online::PhoneShare gShare;
  bool gApkOnly = false;

  std::filesystem::path ExeFolder()
  {
    const auto program = platform::process::CurrentProgram();
    return program ? moho::PathFromUtf8(*program).parent_path() : std::filesystem::path();
  }

  std::filesystem::path ApkCacheFolder()
  {
    return moho::ONLINE_DataFolder() / "phone-apk";
  }

  bool IsRegularNonEmpty(
    const std::filesystem::path& path
  )
  {
    std::error_code error;
    return !path.empty() && std::filesystem::is_regular_file(path, error) && !error &&
      std::filesystem::file_size(path, error) > 0 && !error;
  }

  bool IsDevBuild()
  {
    return !moho::IsReleaseVersion(scfa::diag::BuildVersion());
  }

  bool IsNightlyBuild()
  {
    return std::string_view(scfa::diag::BuildVersion()).ends_with("-nightly");
  }

  std::filesystem::path FindLocalApk()
  {
    // Release builds never serve an unverified local APK ahead of signed GitHub releases.
    if (!IsDevBuild()) {
      return {};
    }
    const std::filesystem::path exeDir = ExeFolder();
    const std::vector<std::filesystem::path> candidates = {
      exeDir / "scfa-re.apk",
      exeDir / "app-release.apk",
      exeDir / "app-debug.apk",
      std::filesystem::current_path() / "android" / "app" / "build" / "outputs" / "apk" / "release" / "app-release.apk",
      std::filesystem::current_path() / "android" / "app" / "build" / "outputs" / "apk" / "debug" / "app-debug.apk",
    };
    for (const auto& candidate : candidates) {
      if (IsRegularNonEmpty(candidate)) {
        return candidate;
      }
    }
    return {};
  }

  struct ApkTask
  {
    std::mutex lock;
    std::thread worker;
    std::atomic<bool> stop{false};
    bool busy = false;    ///< guarded by lock
    bool restart = false; ///< guarded by lock
    std::atomic<std::uint64_t> received{0};
    std::atomic<std::uint64_t> total{0};
    std::string state = "idle";
    std::string path;
    std::string name;
    std::string source;
    std::string error;
    std::uint64_t verifiedSize = 0;

    void Stop()
    {
      {
        std::lock_guard<std::mutex> guard(lock);
        restart = false;
        stop = true;
      }
      // shortcut: platform::http::Request has no cancel token, so quitting mid-lookup waits for it to return.
      if (worker.joinable()) {
        worker.join();
      }
    }

    ~ApkTask()
    {
      Stop();
    }

    void Set(
      const std::string& newState,
      const std::string& newPath = {},
      const std::string& newName = {},
      const std::string& newSource = {},
      const std::string& newError = {},
      const std::uint64_t newSize = 0
    )
    {
      std::lock_guard<std::mutex> guard(lock);
      if (newState == "cancelled" && restart) {
        return; // a restart was already queued; keep showing "checking"
      }
      state = newState;
      path = newPath;
      name = newName;
      source = newSource;
      error = newError;
      verifiedSize = newSize;
    }
  };

  /**
   * Stopped before the end by `PHONESHARE_Shutdown`.
   */
  ApkTask gApk;

  std::uint64_t FileSizeOrZero(
    const std::filesystem::path& path
  )
  {
    std::error_code error;
    const auto size = std::filesystem::file_size(path, error);
    return error ? 0 : static_cast<std::uint64_t>(size);
  }

  void PrepareApkWorker()
  {
    if (const std::filesystem::path local = FindLocalApk(); !local.empty()) {
      const std::string utf8 = moho::PathToUtf8(local);
      scfa::Logf("PHONE SHARE: using local APK %s", utf8.c_str());
      gApk.Set("ready", utf8, moho::PathToUtf8(local.filename()), "local", {}, FileSizeOrZero(local));
      return;
    }

    const std::filesystem::path cache = ApkCacheFolder();
    const auto cached = scfa::update::VerifyCachedApk(cache);
    const bool hasCached = cached.has_value();
    if (!hasCached) {
      scfa::Logf("PHONE SHARE: no verified cached APK: %s", cached.error().c_str());
    }
    gApk.Set("checking");

    platform::http::Call call;
    call.url = moho::kReleasesUrl;
    call.headers = "Accept: application/vnd.github+json\r\n";
    long status = 0;
    std::string body;
    const auto got = platform::http::Request(call, status, body);
    if (gApk.stop.load()) {
      gApk.Set("cancelled");
      return;
    }
    const auto json = (got && status >= 200 && status < 300)
      ? scfa::online::ParseJson(body)
      : std::expected<scfa::online::JsonNode, std::string>(std::unexpected(std::string()));
    const auto asset = json ? scfa::update::PickApkReleaseAsset(*json, {}, IsNightlyBuild()) : std::nullopt;
    if (!asset) {
      scfa::Logf(
        "PHONE SHARE: GitHub release lookup failed (status=%ld, err=%s)",
        status,
        got ? "no signed APK release" : got.error().c_str()
      );
      if (hasCached) {
        const std::string utf8 = moho::PathToUtf8(cached->path);
        scfa::Logf("PHONE SHARE: reusing verified cached APK %s", utf8.c_str());
        gApk.Set("ready", utf8, cached->name, "cache", {}, FileSizeOrZero(cached->path));
        return;
      }
      gApk.Set(
        "error",
        {},
        {},
        {},
        "Couldn't find or verify the latest APK from GitHub. Check your internet connection and try again later."
      );
      return;
    }

    if (hasCached && cached->tag == asset->tag) {
      gApk.Set("ready", moho::PathToUtf8(cached->path), cached->name, "cache", {}, FileSizeOrZero(cached->path));
      return;
    }

    gApk.received = 0;
    gApk.total = 0;
    gApk.Set("downloading", {}, {}, "github");
    moho::DownloadWatch watch;
    watch.received = &gApk.received;
    watch.total = &gApk.total;
    watch.stop = &gApk.stop;

    const auto result =
      scfa::update::FetchAndVerifyApk(*asset, cache, watch, moho::kReleaseSigningKey, {}, [](const std::string& name) {
      gApk.Set("downloading", {}, name, "github");
    });
    if (gApk.stop.load()) {
      gApk.Set("cancelled");
      return;
    }
    if (!result) {
      scfa::Logf("PHONE SHARE: APK download/verification failed: %s", result.error().c_str());
      if (hasCached) {
        scfa::Logf("PHONE SHARE: reusing verified cached APK %s", moho::PathToUtf8(cached->path).c_str());
        gApk.Set("ready", moho::PathToUtf8(cached->path), cached->name, "cache", {}, FileSizeOrZero(cached->path));
        return;
      }
      gApk.Set(
        "error",
        {},
        {},
        {},
        "Couldn't download or verify the APK from GitHub. Check your internet connection and try again later."
      );
      return;
    }

    scfa::Logf("PHONE SHARE: verified APK %s (%s)", result->name.c_str(), result->tag.c_str());
    gApk.Set("ready", moho::PathToUtf8(result->path), result->name, "github", {}, FileSizeOrZero(result->path));
  }

  std::filesystem::path ReadyApkPath()
  {
    std::lock_guard<std::mutex> guard(gApk.lock);
    if (gApk.state == "ready" && !gApk.path.empty()) {
      const std::filesystem::path ready = moho::PathFromUtf8(gApk.path);
      if (IsRegularNonEmpty(ready) && (gApk.verifiedSize == 0 || FileSizeOrZero(ready) == gApk.verifiedSize)) {
        return ready;
      }
    }
    return {};
  }

  std::filesystem::path KnownApkPath()
  {
    if (const std::filesystem::path ready = ReadyApkPath(); !ready.empty()) {
      return ready;
    }
    if (const std::filesystem::path local = FindLocalApk(); !local.empty()) {
      return local;
    }
    const auto cached = scfa::update::VerifyCachedApk(ApkCacheFolder());
    return cached ? cached->path : std::filesystem::path();
  }

  void SetField(
    lua_State* const L,
    const char* const key,
    const std::string& value
  )
  {
    lua_pushstring(L, key);
    lua_pushstring(L, value.c_str());
    lua_rawset(L, -3);
  }

  void SetField(
    lua_State* const L,
    const char* const key,
    const double value
  )
  {
    lua_pushstring(L, key);
    lua_pushnumber(L, static_cast<lua_Number>(value));
    lua_rawset(L, -3);
  }

  void SetBool(
    lua_State* const L,
    const char* const key,
    const bool value
  )
  {
    lua_pushstring(L, key);
    lua_pushboolean(L, value ? 1 : 0);
    lua_rawset(L, -3);
  }

  void PushStrings(
    lua_State* const L,
    const std::vector<std::string>& values
  )
  {
    lua_newtable(L);
    int index = 1;
    for (const std::string& value : values) {
      lua_pushstring(L, value.c_str());
      lua_rawseti(L, -2, index++);
    }
  }

  void SetStrings(
    lua_State* const L,
    const char* const key,
    const std::vector<std::string>& values
  )
  {
    lua_pushstring(L, key);
    PushStrings(L, values);
    lua_rawset(L, -3);
  }

  int Fail(
    lua_State* const L,
    const std::string& why
  )
  {
    lua_pushboolean(L, 0);
    lua_pushstring(L, why.c_str());
    return 2;
  }

  /**
   * FAF's data folder the game's files come from: the first of the game's that holds FAF's init file.
   */
  std::filesystem::path FafFolder()
  {
    for (const std::filesystem::path& folder : moho::FafDataFolders(moho::ONLINE_InitFiles())) {
      std::error_code error;
      if (std::filesystem::is_regular_file(folder / "bin" / "init_faf.lua", error)) {
        return folder;
      }
    }
    return {};
  }

  /**
   * Forged Alliance's folder: `fa_path` in the fa_path.lua beside FAF's bin folder, as FAF's init file reads it.
   */
  std::expected<std::filesystem::path, std::string> GameFolder(
    const std::filesystem::path& faf
  )
  {
    std::ifstream in(faf / "fa_path.lua", std::ios::binary);
    const std::string text{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    const auto folder = in ? scfa::update::ReadLuaString(text, "fa_path") : std::unexpected(std::string());
    if (!folder || folder->empty()) {
      return std::unexpected(
        "No fa_path.lua naming Forged Alliance's folder in " + moho::PathToUtf8(faf) +
        ": start the game once from FAF's client"
      );
    }
    return moho::PathFromUtf8(*folder);
  }

  /**
   * The computer's network name for the app's list; "Computer" when it has none.
   */
  std::string ComputerName()
  {
#if SCFA_PLATFORM_WINDOWS // gethostname's name is in the ANSI code page: a non-ASCII one wouldn't be UTF-8 in the JSON
    wchar_t wide[256] = {};
    DWORD size = static_cast<DWORD>(std::size(wide));
    if (::GetComputerNameExW(ComputerNameDnsHostname, wide, &size) != FALSE && size > 0) {
      return scfa::STR_WideToUtf8(wide).to_std();
    }
    return "Computer";
#else
    char name[256] = {};
    if (gethostname(name, sizeof(name) - 1) != 0 || name[0] == '\0') {
      return "Computer";
    }
    return name;
#endif
  }

  /**
   * The UI mods that are on, from the call's arguments (ScfaPhoneShare_Start): nothing without them. The list goes as a
   * profile file with the mods alone, which the phone's launcher reads as it reads any. It names every mod, so the
   * launcher there also says which of them didn't come.
   */
  scfa::online::PhoneShareModFiles UiMods(
    lua_State* const L
  )
  {
    if (!lua_istable(L, 1) || !lua_istable(L, 2)) {
      return {};
    }
    auto list = moho::profile_file::TableText(L, 1);
    if (!list) {
      return {.files = {}, .leftOut = {"all of them: " + list.error()}}; // no use on the phone without their list
    }
    std::vector<std::filesystem::path> folders;
    std::vector<std::string> leftOut;
    for (int i = 1;; ++i) {
      lua_rawgeti(L, 2, i);
      if (lua_type(L, -1) != LUA_TSTRING) {
        lua_pop(L, 1);
        break;
      }
      const std::string location = lua_tostring(L, -1);
      if (auto folder = moho::ModFolderOnDisk(location)) {
        folders.push_back(std::move(*folder));
      } else {
        leftOut.push_back(location.substr(location.rfind('/') + 1) + ": " + folder.error());
      }
      lua_pop(L, 1);
    }
    auto mods = scfa::online::PhoneShareMods(folders, std::move(*list));
    std::ranges::move(leftOut, std::back_inserter(mods.leftOut));
    return mods;
  }

  int StartBody(
    lua_State* const L
  )
  {
    if (!scfa::online::link::SocketsInit()) {
      return Fail(L, "the network didn't start");
    }
    const bool apkOnly = lua_type(L, 1) == LUA_TSTRING && std::string_view(lua_tostring(L, 1)) == "apk";
    // Plain game-file sharing never hashes the ~80 MB cached APK on the game thread; reuse an already-ready path.
    const std::filesystem::path apk = apkOnly ? KnownApkPath() : ReadyApkPath();
    scfa::online::PhoneShareSettings settings;
    settings.alias = ComputerName();
    settings.apkPath = apk;
    scfa::online::PhoneShareModFiles mods;
    int count = 0;
    std::uint64_t bytes = 0;
    if (apkOnly) {
      if (apk.empty()) {
        return Fail(L, "No APK is ready to share yet");
      }
      settings.announce = false;
    } else {
      const std::filesystem::path faf = FafFolder();
      if (faf.empty()) {
        return Fail(L, "The game doesn't run on FAF's game files: start it once from FAF's client");
      }
      const auto game = GameFolder(faf);
      if (!game) {
        return Fail(L, game.error());
      }
      auto files = scfa::online::PhoneShareFiles(*game, faf);
      if (!files) {
        return Fail(L, files.error());
      }
      bool gamedata = false;
      for (const scfa::online::PhoneShareFile& file : *files) {
        bytes += file.size;
        gamedata = gamedata || file.name.starts_with("fa/gamedata/");
      }
      if (!gamedata) {
        return Fail(L, "No Forged Alliance game files in " + moho::PathToUtf8(*game));
      }
      mods = UiMods(L);
      for (scfa::online::PhoneShareFile& file : mods.files) {
        bytes += file.size;
        files->push_back(std::move(file));
      }
      count = static_cast<int>(files->size());
      settings.files = std::move(*files);
    }
    if (const auto started = gShare.Start(std::move(settings)); !started) {
      return Fail(L, started.error());
    }
    gApkOnly = apkOnly;
    scfa::Logf(
      "PHONE SHARE: %s, %d files, %llu MB, apk=%s, on port %u",
      apkOnly ? "apk-only" : "files",
      count,
      static_cast<unsigned long long>(bytes >> 20),
      apk.empty() ? "none" : "yes",
      static_cast<unsigned>(gShare.State().port)
    );
    for (const std::string& mod : mods.leftOut) {
      scfa::Warnf("PHONE SHARE: a UI mod is left out, %s", mod.c_str());
    }
    lua_pushboolean(L, 1);
    PushStrings(L, mods.leftOut);
    return 2;
  }

  int StopBody(
    lua_State* const
  )
  {
    gShare.Stop();
    gApkOnly = false;
    return 0;
  }

  int StateBody(
    lua_State* const L
  )
  {
    const scfa::online::PhoneShareState state = gShare.State();
    lua_newtable(L);
    SetBool(L, "running", state.running);
    SetBool(L, "apkOnly", state.running && gApkOnly);
    SetField(L, "stopped", state.stopped);
    SetField(L, "port", static_cast<double>(state.port));
    SetField(L, "pin", state.pin);
    SetField(L, "phone", state.phone);
    SetField(L, "sent", static_cast<double>(state.sent));
    SetField(L, "filesSent", static_cast<double>(state.filesSent));
    SetField(L, "total", static_cast<double>(state.total));
    SetField(L, "files", static_cast<double>(state.files));
    SetBool(L, "hasApk", state.hasApk);
    SetField(L, "apkSize", static_cast<double>(state.apkSize));
    SetField(L, "apkSent", static_cast<double>(state.apkSent));
    SetBool(L, "apkDownloaded", state.apkDownloaded);
    SetBool(L, "announcing", state.announcing);
    SetField(L, "activeDownloads", static_cast<double>(state.activeDownloads));
    SetField(L, "idleSeconds", static_cast<double>(state.idleSeconds));
    SetBool(L, "finished", state.finished);
    SetBool(L, "cancelled", state.cancelled);
    SetBool(L, "hasPlan", state.hasPlan);
    SetField(L, "plannedTotal", static_cast<double>(state.plannedTotal));
    SetField(L, "plannedSent", static_cast<double>(state.plannedSent));
    SetField(L, "plannedFiles", static_cast<double>(state.plannedFiles));
    SetStrings(L, "addresses", state.running ? scfa::online::PhoneShareAddresses() : std::vector<std::string>());
    return 1;
  }

  int PrepareApkBody(
    lua_State* const L
  )
  {
    {
      std::lock_guard<std::mutex> guard(gApk.lock);
      if (gApk.busy) {
        if (gApk.stop.load()) {
          // Queue a fresh run once the stopping worker returns instead of blocking the game thread in join().
          gApk.restart = true;
          gApk.state = "checking";
          gApk.path.clear();
          gApk.name.clear();
          gApk.source.clear();
          gApk.error.clear();
          gApk.verifiedSize = 0;
        }
        lua_pushboolean(L, 1);
        return 1;
      }
      gApk.busy = true;
      gApk.restart = false;
      gApk.stop = false;
      gApk.state = "checking";
      gApk.path.clear();
      gApk.name.clear();
      gApk.source.clear();
      gApk.error.clear();
      gApk.verifiedSize = 0;
    }
    if (gApk.worker.joinable()) {
      gApk.worker.join();
    }
    gApk.received = 0;
    gApk.total = 0;
    gApk.worker = std::thread([] {
      for (;;) {
        PrepareApkWorker();
        std::lock_guard<std::mutex> guard(gApk.lock);
        if (!gApk.restart) {
          gApk.busy = false;
          return;
        }
        gApk.restart = false;
        gApk.stop = false;
        gApk.received = 0;
        gApk.total = 0;
        gApk.state = "checking";
      }
    });
    lua_pushboolean(L, 1);
    return 1;
  }

  int CancelApkBody(
    lua_State* const
  )
  {
    std::lock_guard<std::mutex> guard(gApk.lock);
    gApk.restart = false;
    gApk.stop = true;
    return 0;
  }

  int ApkStateBody(
    lua_State* const L
  )
  {
    std::lock_guard<std::mutex> guard(gApk.lock);
    lua_newtable(L);
    SetField(L, "state", gApk.state);
    SetField(L, "path", gApk.path);
    SetField(L, "name", gApk.name);
    SetField(L, "source", gApk.source);
    SetField(L, "error", gApk.error);
    SetField(L, "received", static_cast<double>(gApk.received.load()));
    SetField(L, "total", static_cast<double>(gApk.total.load()));
    return 1;
  }

  int QrBody(
    lua_State* const L
  )
  {
    if (!lua_isstring(L, 1)) {
      lua_pushnil(L);
      lua_pushstring(L, "no text for the code");
      return 2;
    }
    const auto code = scfa::online::EncodeQr(lua_tostring(L, 1));
    if (!code) {
      lua_pushnil(L);
      lua_pushstring(L, code.error().c_str());
      return 2;
    }
    std::vector<std::string> rows;
    for (int y = 0; y < code->size; ++y) {
      std::string row;
      for (int x = 0; x < code->size; ++x) {
        row += code->Dark(x, y) ? '#' : '.';
      }
      rows.push_back(std::move(row));
    }
    lua_newtable(L);
    SetField(L, "size", static_cast<double>(code->size));
    SetStrings(L, "rows", rows);
    return 1;
  }

  template <int (*Body)(lua_State*)>
  int Binding(
    lua_State* const luaContext
  )
  {
    LuaPlus::LuaState* const state = moho::SCR_ResolveBindingState(luaContext);
    return state != nullptr && state->m_state != nullptr ? Body(state->m_state) : 0;
  }

  void RegisterPhoneShareBindings()
  {
    static moho::CScrLuaBinder start(
      moho::SCR_UserLuaInitSet(),
      "ScfaPhoneShare_Start",
      &Binding<&StartBody>,
      nullptr,
      "<global>",
      "bool, table|string ScfaPhoneShare_Start(uiMods, folders) - shares Forged Alliance's and FAF's game files with "
      "the Android app on this network (ScfaPhoneShare_State), and the mods in the mounted folders with their list; "
      "ScfaPhoneShare_Start('apk') shares only the ready APK. True and the mods it leaves out with why, or false and "
      "why not."
    );
    static moho::CScrLuaBinder stop(
      moho::SCR_UserLuaInitSet(),
      "ScfaPhoneShare_Stop",
      &Binding<&StopBody>,
      nullptr,
      "<global>",
      "ScfaPhoneShare_Stop() - stops the share; a transfer under way ends."
    );
    static moho::CScrLuaBinder state(
      moho::SCR_UserLuaInitSet(),
      "ScfaPhoneShare_State",
      &Binding<&StateBody>,
      nullptr,
      "<global>",
      "table ScfaPhoneShare_State() - {running, apkOnly, stopped, port, pin, phone, sent, filesSent, total, files, "
      "hasApk, apkSize, apkSent, apkDownloaded, activeDownloads, idleSeconds, finished, cancelled, hasPlan, "
      "plannedTotal, plannedSent, plannedFiles, announcing, addresses}."
    );
    static moho::CScrLuaBinder qr(
      moho::SCR_UserLuaInitSet(),
      "ScfaPhoneShare_Qr",
      &Binding<&QrBody>,
      nullptr,
      "<global>",
      "table ScfaPhoneShare_Qr(text) - a QR code of the text: {size, rows}, each row a string of # (dark) and . "
      "(light); nil and why when it's too long."
    );
    static moho::CScrLuaBinder prepareApk(
      moho::SCR_UserLuaInitSet(),
      "ScfaPhoneShare_PrepareApk",
      &Binding<&PrepareApkBody>,
      nullptr,
      "<global>",
      "bool ScfaPhoneShare_PrepareApk() - finds a local/cached APK or downloads the latest release APK from GitHub."
    );
    static moho::CScrLuaBinder cancelApk(
      moho::SCR_UserLuaInitSet(),
      "ScfaPhoneShare_CancelApk",
      &Binding<&CancelApkBody>,
      nullptr,
      "<global>",
      "ScfaPhoneShare_CancelApk() - stops an active APK download, keeping the .part file for resume."
    );
    static moho::CScrLuaBinder apkState(
      moho::SCR_UserLuaInitSet(),
      "ScfaPhoneShare_ApkState",
      &Binding<&ApkStateBody>,
      nullptr,
      "<global>",
      "table ScfaPhoneShare_ApkState() - {state, path, name, source, error, received, total}."
    );
  }

  struct PhoneShareLuaFuncDefBootstrap
  {
    PhoneShareLuaFuncDefBootstrap()
    {
      RegisterPhoneShareBindings();
    }
  };

  PhoneShareLuaFuncDefBootstrap gPhoneShareLuaFuncDefBootstrap;
} // namespace

void moho::PHONESHARE_Shutdown()
{
  gShare.Stop();
  gApk.Stop();
}

#endif // !SCFA_PLATFORM_ANDROID
