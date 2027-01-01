// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// scfa-re-setup installs the rebuilt engine from a GitHub release in one step (issue #648: written in C++ on the
// engine's own code, before that a Go program in tools/cmd/scfa-re-setup). It finds Forged Alliance (FAF's
// fa_path.lua, Steam, GOG or --fa-dir) and checks that the engine isn't running, downloads the release package for
// this system, checks it against the release's SHA256SUMS.txt and signed release.json, unpacks it where the engine
// runs from and adds a shortcut. Without FAF's client it signs in to FAF and downloads FAF's latest game files
// itself. The game's updater starts it too, to swap the files once the game has ended
// (src/moho/app/LauncherUpdates.cpp).
//
// What it shares with the game is in scfa_update (src/update) and scfa_online (src/online): FAF's sign-in, the game
// files, downloads that survive the network, the sealed token, the release key and its check. What is here is only
// what runs outside the game: the checks, placing the files with their undo, shortcuts and menu entries.

#include <cstdint>
#include <expected>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "update/ReleaseSigning.h"
#include "update/ResumableDownload.h"

namespace scfa::setup
{
  /**
   * The command line (Usage() lists it).
   */
  struct Options
  {
    bool check = false;
    std::string tag;
    std::string package;
    bool x86 = false;
    std::string fafData;
    std::string faDir;
    bool gameFiles = false;
    bool noGameFiles = false;
    std::string dir;
    bool noShortcut = false;
    bool fafClient = false;
    bool noFafClient = false;
    bool uninstall = false;
    bool yes = false;
    bool steam = false;
    std::string steamLanguage;

    long waitPid = 0;
    std::string manifest;
    bool adopt = false;
    std::string relaunchFile;
    std::string resultFile;
  };

  /**
   * What `--help` prints.
   */
  [[nodiscard]] const char* Usage();

  /**
   * The command line read (without the program), or why it can't be; "help" for --help and -h.
   */
  [[nodiscard]] std::expected<Options, std::string> ParseArgs(const std::vector<std::string>& args);

  /**
   * The build's version, as the release tags it ("dev" for a build of no release).
   */
  [[nodiscard]] std::string Version();

  /**
   * What setup knows about this computer and where the engine goes.
   */
  struct System
  {
    std::string arch;                 ///< "x64" or "x86"
    std::filesystem::path fafData;    ///< FAF's data folder: bin/init_faf.lua, gamedata/*.nx2, fa_path.lua
    bool fafDataSet = false;          ///< given with --faf-data, so the Linux launcher is told it too
    std::filesystem::path installDir; ///< where the engine goes
    std::string exeName;              ///< the engine's executable inside installDir
    std::string assetSuffix;          ///< release asset name after "scfa-engine-<tag>"
    std::filesystem::path faInstall;  ///< the Forged Alliance folder the checks found (empty until then)
    std::filesystem::path faDir;      ///< --fa-dir: the Forged Alliance folder, ahead of every other place
    bool noGameFiles = false;         ///< --no-game-files: FAF's game files must be there already
    std::string needFiles;            ///< why setup downloads FAF's game files (they're missing), empty when there
    bool needFaPath = false;          ///< fa_path.lua doesn't name the Forged Alliance folder the checks found
    bool gameFilesOnly = false;       ///< no release package for this system (macOS): only FAF's game files
    bool offerSteam = false;          ///< Forged Alliance may be downloaded from Steam when it isn't found
    bool needGame = false;            ///< it wasn't found, and is to be downloaded
  };

  /**
   * One line of the checks: ok, a warning the install can go on after, or a failure.
   */
  struct Check
  {
    std::string name;
    bool ok = false;
    bool warn = false;
    std::string detail{};
    std::vector<std::string> fix{};
  };

  /**
   * The package to install: a release asset to download, or a file already here.
   */
  struct Package
  {
    std::string tag;
    std::string name;           ///< the package's file name, e.g. scfa-engine-2026.11.015-x64.zip
    std::string url;            ///< empty for a local file
    std::filesystem::path file; ///< a local file (--package)
    std::int64_t size = 0;
    std::string sha256; ///< the expected digest; empty when none could be had (a local package without sums)
    /**
     * The release's signed release.json and its signature, when there are: install puts them next to the exe.
     */
    std::string manifest;
    std::string manifestSig;
  };

  /**
   * What setup recorded about an install (scfa-re-setup.json), so a later run can update or remove exactly that.
   */
  struct InstallRecord
  {
    std::string version;
    std::string installed;          ///< when, UTC, "2026-12-15T10:00:00Z"
    std::vector<std::string> files; ///< relative to the install folder, with forward slashes
    /**
     * Files that were in the folder before setup first wrote over them (a hand install, or FAF's bin for --x86). They
     * are kept in .scfa-re-setup-originals and put back by --uninstall.
     */
    std::vector<std::string> originals;
    std::vector<std::string> shortcuts;
    /**
     * Files setup added that no package holds (FAF's faf-uid, before the engine made its unique_id): kept by
     * updates, removed by --uninstall.
     */
    std::vector<std::string> extras;
  };

  /**
   * Whether a shortcut goes into this folder: always at an install, only where the player kept one at an update.
   */
  using ShortcutWanted = std::function<bool(const std::filesystem::path& folder)>;

  /**
   * What tests replace. Setup itself never changes them.
   */
  struct Hooks
  {
    /**
     * GitHub's API for this repository's releases.
     */
    std::string githubApi = "https://api.github.com/repos/Draiget/scfa-re";
    /**
     * The same releases' download links, which answer when the API refuses (it allows few calls per network).
     */
    std::string githubDownloads = "https://github.com/Draiget/scfa-re/releases";
    /**
     * The key a release.json's signature must check against.
     */
    moho::Ed25519Key releaseKey = moho::kReleaseSigningKey;
    /**
     * How patient downloads are.
     */
    moho::DownloadPolicy download;
    /**
     * Opens FAF's sign-in page; by default the system's browser.
     */
    std::function<void(const std::string&)> openPage;
    /**
     * Makes the shortcuts and returns them; by default the desktop's and the menu's (CreateShortcuts).
     */
    std::function<std::expected<std::vector<std::string>, std::string>(const System&, const ShortcutWanted&)>
      makeShortcuts;
    /**
     * Runs after an install (what to start, what scfa-launch finds); by default AfterInstall.
     */
    std::function<void(const System&, bool shortcut)> afterInstall;
    /**
     * The settings file of FAF's client; by default FafClientPrefs.
     */
    std::function<std::filesystem::path()> fafClientPrefs;
    /**
     * Whether FAF's client runs; by default FafClientRunning.
     */
    std::function<bool()> fafClientRunning;
    /**
     * Brings Forged Alliance from Steam into a folder, in a language; by default with a sign-in at the console.
     */
    std::function<std::expected<void, std::string>(const std::filesystem::path&, const std::string&)> steamDownload;
  };

  /**
   * The hooks every step reads.
   */
  [[nodiscard]] Hooks& CurrentHooks();

  // Run.cpp ---------------------------------------------------------------------------------------------------------

  /**
   * The outcome of one run, for --result.
   */
  struct Outcome
  {
    std::string failure;      ///< the last error the run printed
    std::string installedTag; ///< the release it installed
  };

  /**
   * One whole run: --wait-pid, the run itself, --result and --relaunch-file. The process's exit code.
   */
  [[nodiscard]] int RunUpdate(const Options& options);

  /**
   * The run itself: checks, then install or uninstall. The exit code; what failed into `outcome`.
   */
  [[nodiscard]] int Run(const Options& options, Outcome& outcome);

  /**
   * Starts the program `file` names ({program, args}) once and removes the file; nothing when there is no file.
   */
  [[nodiscard]] std::expected<void, std::string> Relaunch(const std::filesystem::path& file);

  /**
   * Now, UTC, as "2026-12-15T10:00:00Z".
   */
  [[nodiscard]] std::string UtcNow();

  /**
   * A yes/no question on the console; Enter (or no console) takes `byDefault`.
   */
  [[nodiscard]] bool Ask(const std::string& question, bool byDefault);

  // Checks.cpp ------------------------------------------------------------------------------------------------------

  /**
   * Every check, in the order they print; fills in what the system learns (faInstall, needFiles, needFaPath).
   */
  [[nodiscard]] std::vector<Check> RunChecks(System& system);

  /**
   * Prints the checks; the number that failed.
   */
  [[nodiscard]] int PrintChecks(const std::vector<Check>& checks);

  /**
   * Whether `dir` looks like a Forged Alliance install: it has a gamedata folder.
   */
  [[nodiscard]] bool IsFaInstall(const std::filesystem::path& dir);

  /**
   * The library folders in Steam's libraryfolders.vdf: every "path" value.
   */
  [[nodiscard]] std::vector<std::string> SteamLibraries(std::string_view vdf);

  /**
   * glibc's version from the first line of `ldd --version`, or why it isn't glibc (musl prints "musl libc").
   */
  [[nodiscard]] std::expected<std::string, std::string> ParseLddVersion(std::string_view output);

  /**
   * Whether a "2.39"-style version is `major`.`minor` or newer.
   */
  [[nodiscard]] bool GlibcAtLeast(std::string_view version, int major, int minor);

  /**
   * What the Vulkan drivers installed on a Linux system can draw on.
   */
  enum class VulkanDrivers
  {
    None,         ///< no driver at all: the game can't start
    SoftwareOnly, ///< only a software renderer (Mesa's llvmpipe): the processor draws, slowly
    Card,         ///< at least one for graphics cards, whether for this computer's or not
  };

  /**
   * The drivers that the loader's folders name (icd.d, a .json for each driver).
   */
  [[nodiscard]] VulkanDrivers FindVulkanDrivers(const std::vector<std::filesystem::path>& folders);

  /**
   * A whole file's bytes, empty when it can't be read.
   */
  [[nodiscard]] std::string ReadFile(const std::filesystem::path& path);

  /**
   * Whether `path` is a regular file.
   */
  [[nodiscard]] bool FileExists(const std::filesystem::path& path);

  // Release.cpp -----------------------------------------------------------------------------------------------------

  /**
   * The package to install: --package, else the release --version names, else the latest one, from GitHub.
   */
  [[nodiscard]] std::expected<Package, std::string> ResolvePackage(const System& system, const Options& options);

  /**
   * A package file given with --package, and the SHA256SUMS.txt next to it if any.
   */
  [[nodiscard]] std::expected<Package, std::string>
  LocalPackage(const System& system, const std::filesystem::path& path);

  /**
   * The release tag in a package's name (scfa-engine-<tag><suffix>, or faf-engine- before 2026-12-08).
   */
  [[nodiscard]] std::optional<std::string> TagFromName(std::string_view name, std::string_view suffix);

  /**
   * sha256sum's output read: name -> lowercase hex ("<hex>  <name>" or "<hex> *<name>" per line).
   */
  [[nodiscard]] std::map<std::string, std::string> ParseSums(std::string_view text);

  /**
   * The package's SHA-256 from a signed release.json on disk (--manifest, its signature next to it as
   * release.json.sig); one from SHA256SUMS.txt that differs is an error.
   */
  [[nodiscard]] std::expected<void, std::string> ApplyManifest(Package& package, const std::filesystem::path& path);

  /**
   * The package in a file in `dir`, its SHA-256 checked: the local file itself, or a download (which goes on after the
   * network fails, and from where an earlier run stopped). The file, and whether it is a download the caller removes.
   */
  [[nodiscard]] std::expected<std::pair<std::filesystem::path, bool>, std::string>
  FetchPackage(const Package& package, const std::filesystem::path& dir);

  // Install.cpp -----------------------------------------------------------------------------------------------------

  inline constexpr char kRecordName[] = "scfa-re-setup.json";
  inline constexpr char kStageName[] = ".scfa-re-setup-new";
  inline constexpr char kBackupName[] = ".scfa-re-setup-old";
  inline constexpr char kOriginalsName[] = ".scfa-re-setup-originals";
  /**
   * The names releases before the repository's rename used, when the installer was faf-re-setup.
   */
  inline constexpr char kLegacyRecordName[] = "faf-re-setup.json";
  inline constexpr char kLegacyOriginalsName[] = ".faf-re-setup-originals";

  /**
   * What setup installed in `dir`; an install by faf-re-setup is taken over first. The error when there is none.
   */
  [[nodiscard]] std::expected<InstallRecord, std::string> ReadRecord(const std::filesystem::path& dir);

  [[nodiscard]] std::expected<void, std::string>
  WriteRecord(const std::filesystem::path& dir, const InstallRecord& record);

  /**
   * Installs `package`; the files it replaces are kept for a rollback until every one is in place.
   */
  [[nodiscard]] std::expected<void, std::string>
  Install(const System& system, const Options& options, const Package& package);

  /**
   * Removes what an earlier run installed, puts back the files it wrote over, and its shortcuts.
   */
  [[nodiscard]] std::expected<void, std::string> Uninstall(const System& system, const Options& options);

  /**
   * Moves every staged file into `dir`. A file it replaces goes to `backup` first; if any move fails, the files moved
   * so far are taken out again and the replaced ones put back. The files that replaced one already there.
   */
  [[nodiscard]] std::expected<std::vector<std::string>, std::string> SwapIn(
    const std::filesystem::path& dir,
    const std::filesystem::path& stage,
    const std::filesystem::path& backup,
    const std::vector<std::string>& files
  );

  /**
   * An archive entry's name as a safe relative path with forward slashes, or empty for the archive's root. A name that
   * would leave the folder is refused.
   */
  [[nodiscard]] std::expected<std::string, std::string> CleanEntry(std::string_view name);

  /**
   * Unpacks a zip into `dest`; its files, sorted.
   */
  [[nodiscard]] std::expected<std::vector<std::string>, std::string>
  ExtractZip(const std::filesystem::path& file, const std::filesystem::path& dest);

  /**
   * Unpacks a .tar.gz into `dest` (files and folders only, exec bits kept); its files, sorted.
   */
  [[nodiscard]] std::expected<std::vector<std::string>, std::string>
  ExtractTarGz(const std::filesystem::path& file, const std::filesystem::path& dest);

  /**
   * The faf-uid an older setup put next to the engine goes (the engine makes the lobby's unique_id itself now).
   */
  [[nodiscard]] std::vector<std::string>
  DropRetiredUid(const std::filesystem::path& installDir, const std::vector<std::string>& extras);

  // FafClient.cpp ---------------------------------------------------------------------------------------------------

  /**
   * The program FAF's client starts in place of its game (FafWrap.h), beside the x64 engine.
   */
  inline constexpr char kWrapName[] = "scfa-faf-wrap.exe";

  /**
   * What the client's setting "Command Line Format for Executable" holds when it starts this install's engine.
   */
  [[nodiscard]] std::string WrapCommand(const System& system);

  /**
   * That setting in the text of a client.prefs, empty when it isn't set, or why the text can't be read.
   */
  [[nodiscard]] std::expected<std::string, std::string> ClientCommand(const std::string& prefs);

  /**
   * The text of a client.prefs with that setting changed, or without it for an empty command.
   */
  [[nodiscard]] std::expected<std::string, std::string>
  WithClientCommand(const std::string& prefs, const std::string& command);

  /**
   * Whether FAF's client starts the engine of this install.
   */
  [[nodiscard]] bool ClientStartsEngine(const System& system);

  /**
   * FAF's client starts FAF's own game again, if it started this install's; `ask`: the player can close it now.
   */
  [[nodiscard]] std::expected<void, std::string> UnlinkFafClient(const System& system, bool ask);

  /**
   * Offers to let FAF's client start this engine, or does what --faf-client and --no-faf-client say.
   */
  [[nodiscard]] std::expected<void, std::string> FafClientStep(const System& system, const Options& options);

  // GameFiles.cpp ---------------------------------------------------------------------------------------------------

  /**
   * Marks FAF's data folder while setup downloads into it; still there, an earlier download stopped part way.
   */
  inline constexpr char kUnfinishedName[] = ".scfa-re-setup-downloading";

  /**
   * Why FAF's data folder can't start a game yet, or empty when it can.
   */
  [[nodiscard]] std::string NeedGameFiles(const std::filesystem::path& fafData);

  /**
   * A FAF access token: from the game's kept sign-in when it still renews, else a device code approved in a browser.
   */
  [[nodiscard]] std::expected<std::string, std::string> SignIn();

  /**
   * Signs in, downloads FAF's latest files of featured mod faf into FAF's data folder and writes fa_path.lua.
   */
  [[nodiscard]] std::expected<void, std::string> GetGameFiles(System& system);

  /**
   * FAF's game files when they're missing (or `refresh` asks for the latest), else fa_path.lua when it doesn't name the
   * Forged Alliance folder the checks found.
   */
  [[nodiscard]] std::expected<void, std::string> GameFilesStep(System& system, bool refresh);

  /**
   * fa_path.lua in FAF's data folder: the Forged Alliance folder and the vault, kept from the file when it has them,
   * and the featured mod and version when `gameVersion` is known (0 keeps the file's).
   */
  [[nodiscard]] std::expected<void, std::string>
  WriteFaPath(const System& system, const std::string& mod, int gameVersion);

  // SteamFiles.cpp --------------------------------------------------------------------------------------------------

  /**
   * Forged Alliance from Steam when it wasn't found or --steam asks for it; afterwards faInstall names it.
   */
  [[nodiscard]] std::expected<void, std::string> SteamStep(System& system, const Options& options);

  /**
   * Where the game from Steam goes unless --fa-dir or the player says otherwise.
   */
  [[nodiscard]] std::filesystem::path SteamGameFolder(const System& system);

  /**
   * Has `download` fill `folder`: a game there already in place, a new one beside it (.part) and moved there once it
   * is whole. A folder that holds anything else is left alone.
   */
  [[nodiscard]] std::expected<void, std::string> PlaceSteamGame(
    const std::filesystem::path& folder,
    const std::function<std::expected<void, std::string>(const std::filesystem::path&)>& download
  );

  /**
   * `link` as a QR code for a console that shows colours and UTF-8.
   */
  [[nodiscard]] std::string QrText(const std::string& link);

  // Platform (PlatformWindows.cpp, PlatformPosix.cpp) ---------------------------------------------------------------

  /**
   * This computer and where the engine goes, from the options.
   */
  [[nodiscard]] std::expected<System, std::string> NewSystem(const Options& options);

  /**
   * The checks only one system has (glibc and Vulkan on Linux; where the install folder sits on Windows).
   */
  [[nodiscard]] std::vector<Check> PlatformChecks(const System& system);

  /**
   * What to tell a player whose install folder can't be written.
   */
  [[nodiscard]] std::vector<std::string> WriteHint(const System& system);

  /**
   * The folders Steam may be installed in.
   */
  [[nodiscard]] std::vector<std::filesystem::path> SteamRoots();

  /**
   * Forged Alliance among the games GOG installed; empty when it isn't.
   */
  [[nodiscard]] std::filesystem::path FindFaInGog();

  /**
   * The user's Documents folder, where FA and FAF's client keep the vault; empty on Linux.
   */
  [[nodiscard]] std::filesystem::path DocumentsFolder();

  /**
   * Free bytes for the user in the folder's volume.
   */
  [[nodiscard]] std::expected<std::uint64_t, std::string> FreeBytes(const std::filesystem::path& dir);

  /**
   * Whether `exe` is running now.
   */
  [[nodiscard]] std::expected<bool, std::string> EngineRunning(const std::filesystem::path& exe);

  /**
   * Whether the engine of this install runs, or a game that FAF's client started through its wrapper.
   */
  [[nodiscard]] std::expected<bool, std::string> InstallRunning(const System& system);

  /**
   * Adds the shortcuts (Windows) or entries (Linux) of the desktop and the menu, where `wanted`; the files made.
   */
  [[nodiscard]] std::expected<std::vector<std::string>, std::string>
  CreateShortcuts(const System& system, const ShortcutWanted& wanted);

  /**
   * The settings file of FAF's client; empty where setup doesn't set the client up (not Windows).
   */
  [[nodiscard]] std::filesystem::path FafClientPrefs();

  /**
   * Whether FAF's client runs now.
   */
  [[nodiscard]] bool FafClientRunning();

  /**
   * What to start, and how, after an install.
   */
  void AfterInstall(const System& system, bool shortcut);

  /**
   * A line typed at the console that isn't shown there, for a password.
   */
  [[nodiscard]] std::string ReadHidden(const std::string& question);

  /**
   * Waits for Enter when setup has a console window of its own (Windows, started by a double click).
   */
  void PauseIfOwnConsole();

  /**
   * Blocks until process `pid` has ended (at once when it has already, or can't be looked at).
   */
  void WaitForProcess(long pid);
} // namespace scfa::setup
