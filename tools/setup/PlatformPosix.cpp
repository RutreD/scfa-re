// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// scfa-re-setup on Linux and macOS (Setup.h): FAF's data folder from the client's prefs, Steam's libraries in the home
// folder, glibc and the Vulkan loader, the running engine from /proc, and the entries of the menu and the desktop that
// start scfa-launch.
// Releases carry no macOS package: there setup brings FAF's game files only, for the app built on the Mac
// (cmake/ScfaMacosApp.cmake), and also looks for Forged Alliance in CrossOver's and Whisky's Windows bottles.

#include "platform/PlatformDefines.h"

#if SCFA_PLATFORM_POSIX

#include <sys/statvfs.h>
#include <termios.h>
#include <unistd.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <iterator>
#include <system_error>
#include <thread>

#include "Setup.h"
#include "online/Json.h"
#include "platform/Process.h"
#include "platform/posix/Freedesktop.h"
#include "update/Utf8Path.h"

namespace scfa::setup
{
  namespace
  {
#if SCFA_PLATFORM_LINUX // _LINUX: the package is built for glibc
    /**
     * The oldest glibc that the package's programs start with, the row `LINUX oldest-glibc` of
     * cmake/settings/tools.cmake. tools/release/linux/package.sh checks the build with the same row.
     */
    constexpr int kMinGlibcMajor = SCFA_OLDEST_GLIBC_MAJOR;
    constexpr int kMinGlibcMinor = SCFA_OLDEST_GLIBC_MINOR;
#endif

    std::filesystem::path Home()
    {
      std::filesystem::path home = moho::PathFromEnv("HOME");
      return home.empty() ? std::filesystem::path(".") : home;
    }

    std::filesystem::path DataHome()
    {
      const std::filesystem::path data = moho::PathFromEnv("XDG_DATA_HOME");
      return data.empty() ? Home() / ".local" / "share" : data;
    }

    bool IsDir(
      const std::filesystem::path& path
    )
    {
      std::error_code error;
      return std::filesystem::is_directory(path, error);
    }

#if SCFA_PLATFORM_LINUX // _LINUX: ldd and ldconfig, for glibc and libvulkan.so.1, and GNOME's gio
    /**
     * `name` in a folder of PATH (or one of `extra`), as a shell finds a program; empty when it isn't there.
     */
    std::string FindProgram(
      const std::string& name,
      const std::vector<std::string>& extra = {}
    )
    {
      std::vector<std::string> dirs;
      const char* const path = std::getenv("PATH");
      for (std::string_view rest = path != nullptr ? path : ""; !rest.empty();) {
        const std::size_t colon = rest.find(':');
        dirs.emplace_back(rest.substr(0, colon));
        rest = colon == std::string_view::npos ? std::string_view() : rest.substr(colon + 1);
      }
      dirs.insert(dirs.end(), extra.begin(), extra.end());
      for (const std::string& dir : dirs) {
        const std::string candidate = (dir.empty() ? std::string(".") : dir) + "/" + name;
        if (::access(candidate.c_str(), X_OK) == 0) {
          return candidate;
        }
      }
      return {};
    }
#endif

    /**
     * The first string member named `key` anywhere in the JSON.
     */
    std::string FindJsonString(
      const scfa::online::JsonNode& node,
      const std::string& key
    )
    {
      using Kind = scfa::online::JsonNode::Kind;
      if (node.kind == Kind::Object) {
        if (const auto* const value = node.Get(key); value != nullptr && value->kind == Kind::String) {
          return value->text;
        }
        for (const auto& [name, child] : node.members) {
          if (std::string found = FindJsonString(child, key); !found.empty()) {
            return found;
          }
        }
      } else if (node.kind == Kind::Array) {
        for (const auto& child : node.items) {
          if (std::string found = FindJsonString(child, key); !found.empty()) {
            return found;
          }
        }
      }
      return {};
    }

    /**
     * The data folder FAF's client uses ("baseDataDirectory" in client.prefs), as scfa-launch reads it; the client may
     * write it relative to the home folder.
     */
    std::filesystem::path FafDataFromPrefs(
      const std::filesystem::path& home
    )
    {
      const auto prefs = scfa::online::ParseJson(ReadFile(home / ".faforever" / "client.prefs"));
      if (!prefs) {
        return {};
      }
      const std::string dir = FindJsonString(*prefs, "baseDataDirectory");
      if (dir.empty()) {
        return {};
      }
      if (dir.starts_with("~/")) {
        return home / dir.substr(2);
      }
      if (!IsDir(dir) && IsDir(home / dir)) {
        return home / dir;
      }
      return dir;
    }

    /**
     * scfa-launch's arguments: only a FAF data folder given to setup; scfa-launch finds the default one itself.
     */
    std::vector<std::string> LaunchArgs(
      const System& s
    )
    {
      if (s.fafDataSet) {
        return {"--faf-data", moho::PathToUtf8(s.fafData)};
      }
      return {};
    }

    /**
     * A path as the value of a .desktop file's key, but for Exec.
     */
    std::string DesktopValue(
      const std::string& path
    )
    {
      std::string out;
      for (const char c : path) {
        out += c == '\\' ? "\\\\" : std::string(1, c);
      }
      return out;
    }

    /**
     * A path quoted for a .desktop file's Exec key.
     */
    std::string DesktopQuote(
      const std::string& path
    )
    {
      std::string out = "\"";
      for (const char c : path) {
        switch (c) {
        case '\\':
          out += "\\\\\\\\";
          break;
        case '"':
          out += "\\\\\"";
          break;
        case '`':
          out += "\\\\`";
          break;
        case '$':
          out += "\\\\$";
          break;
        case '%':
          out += "%%";
          break;
        default:
          out += c;
        }
      }
      return out + "\"";
    }

    /**
     * The entry that starts scfa-launch, which finds the game's files at each start.
     */
    std::string EntryText(
      const System& s
    )
    {
      std::string command = DesktopQuote(moho::PathToUtf8(s.installDir / "scfa-launch"));
      for (const std::string& arg : LaunchArgs(s)) {
        command += " " + DesktopQuote(arg);
      }
      std::string text = "[Desktop Entry]\nType=Application\nName=Forged Alliance (scfa-re)\n"
                         "Comment=The rebuilt Forged Alliance engine\n"
                         "Exec=" +
        command + "\nPath=" + DesktopValue(moho::PathToUtf8(s.installDir)) + "\n";
      // The package of an older release (--version) has no picture.
      if (const std::filesystem::path icon = s.installDir / platform::posix::kDesktopIcon; FileExists(icon)) {
        text += "Icon=" + DesktopValue(moho::PathToUtf8(icon)) + "\n";
      }
      return text + "StartupWMClass=" + platform::posix::kDesktopAppId +
        "\nTerminal=false\nCategories=Game;StrategyGame;\n";
    }

    std::expected<void, std::string> WriteEntry(
      const std::filesystem::path& entry,
      const std::string& text
    )
    {
      std::error_code error;
      // A player may have linked the desktop's to the menu's, or the other way round: each becomes a file of its own,
      // so that nothing is written through a link, and an uninstall leaves no link to nothing.
      if (std::filesystem::is_symlink(entry, error)) {
        std::filesystem::remove(entry, error);
      }
      {
        std::ofstream out(entry, std::ios::binary | std::ios::trunc);
        out << text << std::flush;
        if (!out) {
          return std::unexpected("unwritable: " + moho::PathToUtf8(entry));
        }
      }
      // On the desktop only an executable entry starts its program.
      using std::filesystem::perms;
      std::filesystem::permissions(
        entry,
        perms::owner_all | perms::group_read | perms::group_exec | perms::others_read | perms::others_exec,
        std::filesystem::perm_options::replace,
        error
      );
      return {};
    }

    /**
     * The desktop's folder; empty when it isn't there, or is the home folder, which means that there is no desktop.
     */
    std::filesystem::path DesktopFolder()
    {
      const std::filesystem::path home = Home();
      const std::filesystem::path desktop =
        platform::posix::XdgUserDirectory(home.string(), "XDG_DESKTOP_DIR", "/Desktop");
      std::error_code error;
      return IsDir(desktop) && !std::filesystem::equivalent(desktop, home, error) ? desktop : std::filesystem::path();
    }

    /**
     * GNOME starts an entry on the desktop only once it is marked as trusted; elsewhere this does nothing.
     */
    void TrustEntry(
      const std::filesystem::path& entry
    )
    {
#if SCFA_PLATFORM_LINUX // _LINUX: GNOME's gio
      if (const std::string gio = FindProgram("gio"); !gio.empty()) {
        // Where it fails (no session bus, no metadata), the player allows it once: right click, Allow Launching.
        (void)platform::process::Run(
          gio, {"set", moho::PathToUtf8(entry), "metadata::trusted", "true"}, std::chrono::seconds(10)
        );
      }
#else
      (void)entry;
#endif
    }

#if SCFA_PLATFORM_LINUX // _LINUX: glibc and libvulkan.so.1
    /**
     * glibc's version from `ldd --version` (musl's ldd exits 1 and prints to stderr: both outputs are read).
     */
    std::expected<std::string, std::string> GlibcVersion()
    {
      const std::string ldd = FindProgram("ldd");
      if (ldd.empty()) {
        return std::unexpected(std::string("ldd isn't on PATH"));
      }
      const auto output = platform::process::Run(ldd, {"--version"}, std::chrono::seconds(10));
      if (!output) {
        return std::unexpected(output.error());
      }
      return ParseLddVersion(!output->out.empty() ? output->out : output->err);
    }

    bool VulkanLoader()
    {
      for (const char* const dir :
           {"/usr/lib/x86_64-linux-gnu", "/usr/lib64", "/usr/lib", "/lib/x86_64-linux-gnu", "/lib64"}) {
        if (FileExists(std::filesystem::path(dir) / "libvulkan.so.1")) {
          return true;
        }
      }
      const std::string ldconfig = FindProgram("ldconfig", {"/sbin", "/usr/sbin"});
      if (ldconfig.empty()) {
        return false;
      }
      const auto output = platform::process::Run(ldconfig, {"-p"}, std::chrono::seconds(10));
      return output && output->out.contains("libvulkan.so.1");
    }

    /**
     * Where the Vulkan loader looks for its drivers.
     */
    std::vector<std::filesystem::path> VulkanDriverFolders()
    {
      std::vector<std::filesystem::path> folders;
      for (const std::filesystem::path& base :
           {Home() / ".config",
            std::filesystem::path("/etc/xdg"),
            std::filesystem::path("/etc"),
            DataHome(),
            std::filesystem::path("/usr/local/share"),
            std::filesystem::path("/usr/share")}) {
        folders.push_back(base / "vulkan" / "icd.d");
      }
      const char* const dirs = std::getenv("XDG_DATA_DIRS");
      for (std::string_view rest = dirs != nullptr ? dirs : ""; !rest.empty();) {
        const std::size_t colon = rest.find(':');
        folders.push_back(std::filesystem::path(rest.substr(0, colon)) / "vulkan" / "icd.d");
        rest = colon == std::string_view::npos ? std::string_view() : rest.substr(colon + 1);
      }
      return folders;
    }

    Check VulkanCheck()
    {
      const std::vector<std::string> install = {
        "Install your distribution's Vulkan loader and driver (e.g. libvulkan1 and mesa-vulkan-drivers)."
      };
      if (!VulkanLoader()) {
        return {"Vulkan", false, true, "libvulkan.so.1 not found; the game draws with Vulkan", install};
      }
      // A player who names the drivers in these has chosen them: the loader then leaves the folders out.
      const bool named = std::getenv("VK_DRIVER_FILES") != nullptr || std::getenv("VK_ICD_FILENAMES") != nullptr;
      const VulkanDrivers drivers = named ? VulkanDrivers::Card : FindVulkanDrivers(VulkanDriverFolders());
      if (drivers == VulkanDrivers::None) {
        return {"Vulkan", false, true, "no Vulkan driver found; the game draws with Vulkan", install};
      }
      if (drivers == VulkanDrivers::SoftwareOnly) {
        return {"Vulkan", false, true, "no driver for a graphics card: the processor would draw, very slowly", install};
      }
      // Whether one of them drives this computer's card only the game finds out: it tells its player at the start.
      return {"Vulkan", true, false, "libvulkan.so.1 and drivers found", {}};
    }
#endif

#if SCFA_PLATFORM_MACOS // _MACOS: CrossOver and Whisky keep Windows programs in bottles under ~/Library
    /**
     * The C: drive of every CrossOver and Whisky bottle, where a Windows Steam or GOG copy of the game sits.
     */
    std::vector<std::filesystem::path> BottleDrives()
    {
      std::vector<std::filesystem::path> drives;
      for (const std::filesystem::path& bottles :
           {Home() / "Library" / "Application Support" / "CrossOver" / "Bottles",
            Home() / "Library" / "Containers" / "com.isaacmarovitz.Whisky" / "Bottles"}) {
        std::error_code error;
        for (std::filesystem::directory_iterator it(bottles, error), end; !error && it != end; it.increment(error)) {
          if (IsDir(it->path() / "drive_c")) {
            drives.push_back(it->path() / "drive_c");
          }
        }
      }
      return drives;
    }
#endif
  } // namespace

  std::expected<System, std::string> NewSystem(
    const Options& o
  )
  {
#if SCFA_PLATFORM_LINUX // _LINUX: releases carry a Linux package, none for macOS yet
    if (o.x86) {
      return std::unexpected(std::string("--x86 is for Windows; the Linux engine is 64-bit only"));
    }
    const std::filesystem::path home = Home();
    std::filesystem::path faf = moho::PathFromUtf8(o.fafData);
    if (faf.empty()) {
      faf = FafDataFromPrefs(home);
    }
    if (faf.empty()) {
      faf = home / ".faforever";
    }
    std::filesystem::path dir = moho::PathFromUtf8(o.dir);
    if (dir.empty()) {
      dir = DataHome() / "faf-re" / "engine";
    }
    std::error_code error;
    System s;
    s.arch = "x64";
    s.fafData = std::filesystem::absolute(faf, error);
    s.fafDataSet = !o.fafData.empty();
    s.installDir = std::filesystem::absolute(dir, error);
    s.exeName = "ForgedAlliance";
    s.assetSuffix = "-linux-x64.tar.gz";
    if (error) {
      return std::unexpected(error.message());
    }
    return s;
#elif SCFA_PLATFORM_MACOS // _MACOS: no release package; the app is built on the Mac and holds setup
    if (o.x86) {
      return std::unexpected(std::string("--x86 is for Windows; the macOS engine is 64-bit only"));
    }
    if (!o.dir.empty() || !o.tag.empty() || !o.package.empty() || o.uninstall) {
      return std::unexpected(
        std::string(
          "releases carry no macOS package: on a Mac setup brings FAF's game files only, and the app is built "
          "from the source (docs/playing/MACOS.md)"
        )
      );
    }
    const std::filesystem::path home = Home();
    std::filesystem::path faf = moho::PathFromUtf8(o.fafData);
    if (faf.empty()) {
      faf = FafDataFromPrefs(home);
    }
    if (faf.empty()) {
      faf = home / ".faforever";
    }
    std::error_code error;
    System s;
    s.arch = "arm64";
    s.fafData = std::filesystem::absolute(faf, error);
    s.fafDataSet = !o.fafData.empty();
    s.exeName = "scfa_client";
    s.gameFilesOnly = true;
    if (error) {
      return std::unexpected(error.message());
    }
    return s;
#else
    (void)o;
    return std::unexpected(std::string("setup supports Windows, Linux and macOS; this system has no release package"));
#endif
  }

  std::vector<Check> PlatformChecks(
    const System&
  )
  {
    std::vector<Check> out;
#if SCFA_PLATFORM_LINUX // _LINUX: glibc and libvulkan.so.1; the macOS app carries its Vulkan (MoltenVK)
    if (const auto version = GlibcVersion(); !version) {
      out.push_back(
        {"glibc",
         false,
         false,
         "can't tell the version: " + version.error(),
         {"The engine needs a glibc-based system (Ubuntu 22.04, Debian 12, Mint 21, RHEL 9 or newer)."}}
      );
    } else if (!GlibcAtLeast(*version, kMinGlibcMajor, kMinGlibcMinor)) {
      out.push_back(
        {"glibc",
         false,
         false,
         *version + ", the engine needs " + std::to_string(kMinGlibcMajor) + "." + std::to_string(kMinGlibcMinor) +
           " or newer",
         {"Use Ubuntu 22.04, Debian 12, Mint 21, RHEL 9 or newer."}}
      );
    } else {
      out.push_back({"glibc", true, false, *version, {}});
    }
    out.push_back(VulkanCheck());
#endif
    return out;
  }

  std::vector<std::string> WriteHint(
    const System&
  )
  {
    return {"Pick a folder you can write to with --dir DIR."};
  }

  std::vector<std::filesystem::path> SteamRoots()
  {
    const std::filesystem::path home = Home();
#if SCFA_PLATFORM_MACOS // _MACOS: Steam's folder on a Mac, and Windows Steam in a CrossOver or Whisky bottle
    std::vector<std::filesystem::path> roots = {home / "Library" / "Application Support" / "Steam"};
    for (const std::filesystem::path& drive : BottleDrives()) {
      roots.push_back(drive / "Program Files (x86)" / "Steam");
    }
    return roots;
#else
    return {
      home / ".steam" / "steam",
      home / ".local" / "share" / "Steam",
      home / ".var" / "app" / "com.valvesoftware.Steam" / ".local" / "share" / "Steam",
    };
#endif
  }

  std::filesystem::path FindFaInGog()
  {
#if SCFA_PLATFORM_MACOS // _MACOS: GOG's Windows copy in a CrossOver or Whisky bottle
    for (const std::filesystem::path& drive : BottleDrives()) {
      for (const std::filesystem::path& dir :
           {drive / "GOG Games" / "Supreme Commander Forged Alliance",
            drive / "Program Files (x86)" / "GOG Galaxy" / "Games" / "Supreme Commander Forged Alliance"}) {
        if (IsFaInstall(dir)) {
          return dir;
        }
      }
    }
#endif
    return {}; // GOG has no Linux build of Forged Alliance; a Wine prefix's copy is named with --fa-dir
  }

  std::string ReadHidden(
    const std::string& question
  )
  {
    std::printf("%s", question.c_str());
    std::fflush(stdout);
    termios shown{};
    const bool console = ::tcgetattr(STDIN_FILENO, &shown) == 0;
    if (console) {
      termios hidden = shown;
      hidden.c_lflag &= ~static_cast<tcflag_t>(ECHO);
      ::tcsetattr(STDIN_FILENO, TCSAFLUSH, &hidden);
    }
    std::string line;
    std::getline(std::cin, line);
    if (console) {
      ::tcsetattr(STDIN_FILENO, TCSAFLUSH, &shown);
    }
    std::printf("\n");
    return line;
  }

  std::filesystem::path DocumentsFolder()
  {
#if SCFA_PLATFORM_MACOS // _MACOS: the engine's Documents folder on a Mac (platform/posix/Win32Shim.cpp)
    return Home() / "Documents";
#else
    return {}; // no vault line on Linux; FAF's init file then looks in its own backup places
#endif
  }

  std::expected<std::uint64_t, std::string> FreeBytes(
    const std::filesystem::path& dir
  )
  {
    struct statvfs st{};
    if (::statvfs(dir.c_str(), &st) != 0) {
      return std::unexpected(std::error_code(errno, std::generic_category()).message());
    }
    return static_cast<std::uint64_t>(st.f_bavail) * st.f_frsize;
  }

  std::expected<bool, std::string> EngineRunning(
    const std::filesystem::path& exe
  )
  {
#if SCFA_PLATFORM_LINUX // _LINUX: /proc/<pid>/exe
    std::error_code error;
    std::filesystem::directory_iterator processes("/proc", error);
    if (error) {
      return std::unexpected(error.message());
    }
    const std::string want = exe.string();
    for (const auto& entry : processes) {
      const std::string name = entry.path().filename().string();
      if (name.empty() || name.find_first_not_of("0123456789") != std::string::npos) {
        continue;
      }
      std::error_code ignored;
      const std::filesystem::path target = std::filesystem::read_symlink(entry.path() / "exe", ignored);
      if (!ignored && (target.string() == want || target.string() == want + " (deleted)")) {
        return true;
      }
    }
    return false;
#else
    (void)exe;
    return false;
#endif
  }

  std::expected<std::vector<std::string>, std::string> CreateShortcuts(
    const System& s,
    const ShortcutWanted& wanted
  )
  {
    const std::string name = std::string(platform::posix::kDesktopAppId) + ".desktop";
    const std::string text = EntryText(s);
    std::vector<std::string> entries;
    if (const std::filesystem::path menu = DataHome() / "applications"; wanted(menu)) {
      std::error_code error;
      std::filesystem::create_directories(menu, error);
      if (error) {
        return std::unexpected(moho::PathToUtf8(menu) + ": " + error.message());
      }
      if (const auto written = WriteEntry(menu / name, text); !written) {
        return std::unexpected(written.error());
      }
      entries.push_back(moho::PathToUtf8(menu / name));
    }
    if (const std::filesystem::path desktop = DesktopFolder(); !desktop.empty() && wanted(desktop)) {
      if (const auto written = WriteEntry(desktop / name, text); !written) {
        std::printf("  No entry on the desktop: %s\n", written.error().c_str()); // the menu's is there all the same
      } else {
        TrustEntry(desktop / name);
        entries.push_back(moho::PathToUtf8(desktop / name));
      }
    }
    return entries;
  }

  std::filesystem::path FafClientPrefs()
  {
    return {}; // there the setting holds the command that starts Wine
  }

  bool FafClientRunning()
  {
    return false;
  }

  void AfterInstall(
    const System& s,
    const bool shortcut
  )
  {
    const std::string launch = moho::PathToUtf8(s.installDir / "scfa-launch");
    std::vector<std::string> args = {"--show"};
    for (const std::string& arg : LaunchArgs(s)) {
      args.push_back(arg);
    }
    const auto output = platform::process::Run(launch, args, std::chrono::seconds(60));
    std::printf("\nWhat scfa-launch finds:\n");
    std::string text = output ? output->out + output->err : output.error();
    while (!text.empty() && text.back() == '\n') {
      text.pop_back();
    }
    for (std::size_t at = 0; at <= text.size();) {
      std::size_t end = text.find('\n', at);
      if (end == std::string::npos) {
        end = text.size();
      }
      std::printf("  %s\n", text.substr(at, end - at).c_str());
      at = end + 1;
    }
    if (!output || output->exitCode != 0) {
      std::printf(
        "scfa-launch --show failed (%s); the game won't start until what it names is fixed.\n",
        output ? ("exit status " + std::to_string(output->exitCode)).c_str() : output.error().c_str()
      );
      return;
    }
    std::string how = launch;
    for (const std::string& arg : LaunchArgs(s)) {
      how += " " + arg;
    }
    std::printf(
      shortcut ? "\nStart it with \"Forged Alliance (scfa-re)\" in the menu or on the desktop, or with:\n  %s\n"
               : "\nStart it with:\n  %s\n",
      how.c_str()
    );
    std::printf("If the game crashes, please attach its crash report and log to an issue at\n");
    std::printf("https://github.com/Draiget/scfa-re/issues.\n");
  }

  void PauseIfOwnConsole() {}

  void WaitForProcess(
    const long pid
  )
  {
#if SCFA_PLATFORM_LINUX // _LINUX: /proc/<pid>/stat
    for (;;) {
      std::ifstream in("/proc/" + std::to_string(pid) + "/stat");
      std::string stat((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
      if (!in && stat.empty()) {
        return;
      }
      // pid (comm) state ...: the state follows the last ')'; a zombie no one reaped yet has ended too.
      if (
        const std::size_t close = stat.rfind(')');
        close != std::string::npos && close + 2 < stat.size() && stat[close + 2] == 'Z'
      ) {
        return;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(500));
    }
#else
    (void)pid;
#endif
  }
} // namespace scfa::setup

#endif
