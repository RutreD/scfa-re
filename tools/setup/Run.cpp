// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// scfa-re-setup: the command line, the run, and what the game's updater asks of it (Setup.h). The game's updater
// starts setup, then quits (src/moho/app/LauncherUpdates.cpp): setup waits for the game to end (--wait-pid), installs
// the release the game downloaded and checked (--package, --manifest), writes the outcome for the game's next start
// (--result) and, when the player chose Restart, starts the game again (--relaunch-file).

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <iostream>
#include <system_error>
#include <thread>

#include "Setup.h"
#include "scfa/core/diagnostics/BuildInfo.h"
#include "online/Json.h"
#include "platform/PlatformDefines.h"
#include "platform/Process.h"
#include "update/FafGameFiles.h"
#include "update/Utf8Path.h"

namespace scfa::setup
{
  namespace
  {
    using scfa::online::JsonNode;

    constexpr char kUsage[] = R"(scfa-re-setup: installs the rebuilt Forged Alliance engine from its GitHub releases.

usage: scfa-re-setup [options]

  --check          run the checks only; install nothing
  --version TAG    install this release instead of the latest one (e.g. 2026.11.015)
  --package FILE   install from a package already downloaded (its SHA256SUMS.txt is used when it
                   sits next to it)
  --x86            (Windows) install the 32-bit engine into FAF's bin folder instead
  --faf-data DIR   FAF's data folder (default: C:\ProgramData\FAForever on Windows; on Linux
                   and macOS the client's data folder from ~/.faforever/client.prefs, else
                   ~/.faforever)
  --fa-dir DIR     the Forged Alliance folder, when setup doesn't find it in FAF's fa_path.lua,
                   Steam or GOG
  --steam          download Forged Alliance itself from Steam, with an account that owns it, into
                   --fa-dir or a folder of setup's; there already, it is checked and repaired
  --steam-language NAME
                   its texts and speech in that language too (german, french, spanish, italian,
                   russian, polish, czech, tchinese); English always comes
  --game-files     sign in to FAF and bring FAF's game files to the latest version even when
                   they're there already
  --no-game-files  never download FAF's game files; they must be there (FAF's client's)
  --dir DIR        install into DIR instead of the default (bin_x64 next to FAF's bin on
                   Windows, ~/.local/share/faf-re/engine on Linux)
  --no-shortcut    don't add a desktop or menu shortcut
  --faf-client     (Windows x64) let FAF's own client start this engine, without asking
  --no-faf-client  don't offer that; if the client starts this engine, it starts FAF's game again
  --uninstall      remove what an earlier run installed, and its shortcuts
  -y, --yes        don't ask; on Windows, don't wait for Enter at the end

On macOS, where releases carry no package, setup only checks and brings FAF's game files: the
app is built on the Mac (docs/playing/MACOS.md) and runs setup itself on its first start.

Used by the game's updater, which starts setup and then quits:

  --wait-pid PID       wait for that process (the game) to end before anything else
  --manifest FILE      the release's release.json; its signature (FILE.sig) must check against the
                       release key, and the package must have the SHA-256 it lists
  --adopt              files the package replaces are an earlier install of the engine: none are
                       kept aside for --uninstall
  --relaunch-file FILE once done (installed or not), start the program FILE names ({program, args}),
                       if FILE exists then
  --result FILE        write the outcome there as JSON ({tag, ok, message})
)";

    void Fail(
      Outcome& outcome,
      const std::string& error
    )
    {
      outcome.failure = error;
      std::fprintf(stderr, "\nerror: %s\n", error.c_str());
    }
  } // namespace

  std::string UtcNow()
  {
    const std::time_t now = std::time(nullptr);
    std::tm utc{};
#if SCFA_PLATFORM_WINDOWS
    gmtime_s(&utc, &now);
#else
    gmtime_r(&now, &utc);
#endif
    char text[32];
    std::strftime(text, sizeof text, "%Y-%m-%dT%H:%M:%SZ", &utc);
    return text;
  }

  const char* Usage()
  {
    return kUsage;
  }

  std::string Version()
  {
    return scfa::diag::BuildVersion();
  }

  Hooks& CurrentHooks()
  {
    static Hooks hooks;
    return hooks;
  }

  std::expected<Options, std::string> ParseArgs(
    const std::vector<std::string>& args
  )
  {
    Options o;
    const std::pair<const char*, bool*> flags[] = {
      {"check", &o.check},
      {"x86", &o.x86},
      {"game-files", &o.gameFiles},
      {"no-game-files", &o.noGameFiles},
      {"no-shortcut", &o.noShortcut},
      {"faf-client", &o.fafClient},
      {"no-faf-client", &o.noFafClient},
      {"uninstall", &o.uninstall},
      {"steam", &o.steam},
      {"yes", &o.yes},
      {"y", &o.yes},
      {"adopt", &o.adopt},
    };
    const std::pair<const char*, std::string*> values[] = {
      {"version", &o.tag},
      {"package", &o.package},
      {"faf-data", &o.fafData},
      {"dir", &o.dir},
      {"fa-dir", &o.faDir},
      {"steam-language", &o.steamLanguage},
      {"manifest", &o.manifest},
      {"relaunch-file", &o.relaunchFile},
      {"result", &o.resultFile},
    };
    for (std::size_t i = 0; i < args.size(); ++i) {
      std::string arg = args[i];
      if (!arg.starts_with('-') || arg == "-" || arg == "--") {
        return std::unexpected("unexpected argument \"" + arg + "\"");
      }
      arg.erase(0, arg.starts_with("--") ? 2 : 1);
      std::optional<std::string> inline_;
      if (const std::size_t equals = arg.find('='); equals != std::string::npos) {
        inline_ = arg.substr(equals + 1);
        arg.resize(equals);
      }
      if (arg == "help" || arg == "h") {
        return std::unexpected(std::string("help"));
      }
      bool known = false;
      for (const auto& [name, flag] : flags) {
        if (arg == name) {
          known = true;
          if (inline_ && *inline_ != "true" && *inline_ != "1" && *inline_ != "false" && *inline_ != "0") {
            return std::unexpected("invalid value \"" + *inline_ + "\" for -" + arg);
          }
          *flag = !inline_ || *inline_ == "true" || *inline_ == "1";
        }
      }
      for (const auto& [name, value] : values) {
        if (arg == name) {
          known = true;
          if (inline_) {
            *value = *inline_;
          } else if (i + 1 < args.size()) {
            *value = args[++i];
          } else {
            return std::unexpected("flag needs an argument: -" + arg);
          }
        }
      }
      if (arg == "wait-pid") {
        known = true;
        std::string text;
        if (inline_) {
          text = *inline_;
        } else if (i + 1 < args.size()) {
          text = args[++i];
        } else {
          return std::unexpected(std::string("flag needs an argument: -wait-pid"));
        }
        if (text.empty() || text.find_first_not_of("0123456789") != std::string::npos || text.size() > 9) {
          return std::unexpected("invalid value \"" + text + "\" for -wait-pid");
        }
        o.waitPid = std::stol(text);
      }
      if (!known) {
        return std::unexpected("flag provided but not defined: -" + arg);
      }
    }
    if (o.fafClient && o.noFafClient) {
      return std::unexpected(std::string("--faf-client and --no-faf-client exclude each other"));
    }
    // Checked here, before the sign-in: a name that Steam doesn't know would only leave the language out.
    constexpr const char* kSteamLanguages[] = {
      "english", "german", "french", "spanish", "italian", "russian", "polish", "czech", "tchinese"
    };
    o.steamLanguage = scfa::update::Lower(o.steamLanguage);
    if (!o.steamLanguage.empty() && std::ranges::find(kSteamLanguages, o.steamLanguage) == std::end(kSteamLanguages)) {
      std::string names;
      for (const char* const name : kSteamLanguages) {
        names += names.empty() ? name : std::string(", ") + name;
      }
      return std::unexpected("Steam has no \"" + o.steamLanguage + "\" files of the game; it has " + names);
    }
    return o;
  }

  bool Ask(
    const std::string& question,
    const bool byDefault
  )
  {
    std::printf("%s%s", question.c_str(), byDefault ? " [Y/n] " : " [y/N] ");
    std::fflush(stdout);
    std::string line;
    if (!std::getline(std::cin, line)) {
      std::printf("\n");
      return byDefault;
    }
    while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t')) {
      line.pop_back();
    }
    while (!line.empty() && (line.front() == ' ' || line.front() == '\t')) {
      line.erase(0, 1);
    }
    line = scfa::update::Lower(line);
    if (line.empty()) {
      return byDefault;
    }
    return line == "y" || line == "yes";
  }

  int Run(
    const Options& o,
    Outcome& outcome
  )
  {
    std::printf("scfa-re setup %s\n\n", Version().c_str());
    auto made = NewSystem(o);
    if (!made) {
      std::fprintf(stderr, "error: %s\n", made.error().c_str());
      outcome.failure = made.error();
      return 1;
    }
    System& system = *made;
    if (!o.faDir.empty()) {
      std::error_code error;
      system.faDir = std::filesystem::absolute(moho::PathFromUtf8(o.faDir), error);
      if (error) {
        std::fprintf(stderr, "error: %s\n", error.message().c_str());
        outcome.failure = error.message();
        return 1;
      }
    }
    // The game's updater runs setup with no one at the console: FAF's sign-in waits for a person.
    const bool byUpdater = !o.manifest.empty() || o.waitPid != 0;
    system.noGameFiles = o.noGameFiles || byUpdater;
    // Only with a person at the console, who signs in; --check just says what is missing.
    system.offerSteam = !byUpdater && (o.steam || (!o.yes && !o.check));
    if (o.uninstall) {
      if (const auto removed = Uninstall(system, o); !removed) {
        std::fprintf(stderr, "error: %s\n", removed.error().c_str());
        outcome.failure = removed.error();
        return 1;
      }
      return 0;
    }

    std::printf("Checking this computer:\n");
    const std::vector<Check> results = RunChecks(system);
    if (const int failed = PrintChecks(results); failed > 0) {
      std::printf(
        "\n%d check(s) failed; nothing was installed. Fix the ones marked [!!] and run setup again.\n", failed
      );
      outcome.failure = std::to_string(failed) + " of setup's checks failed";
      for (const Check& c : results) {
        if (!c.ok && !c.warn) {
          outcome.failure += ": " + c.name + " (" + c.detail + ")";
          break;
        }
      }
      return 1;
    }
    if (o.check) {
      std::printf("\nAll checks passed. Run setup without --check to install.\n");
      return 0;
    }
    if (system.gameFilesOnly) {
      // No release package for this system (macOS): FAF's game files, and Forged Alliance's, are what setup brings.
      if (const auto game = SteamStep(system, o); !game) {
        Fail(outcome, game.error());
        return 1;
      }
      if (const auto files = GameFilesStep(system, o.gameFiles); !files) {
        Fail(outcome, files.error());
        return 1;
      }
      std::printf("\nFAF's game files are in %s.\n", moho::PathToUtf8(system.fafData).c_str());
      return 0;
    }

    auto package = ResolvePackage(system, o);
    if (package && !o.manifest.empty()) {
      if (const auto applied = ApplyManifest(*package, moho::PathFromUtf8(o.manifest)); !applied) {
        package = std::unexpected(applied.error());
      }
    }
    if (!package) {
      Fail(outcome, package.error());
      return 1;
    }
    outcome.installedTag = package->tag;
    bool engine = true;
    if (const auto record = ReadRecord(system.installDir); record && record->version == package->tag && !o.yes) {
      engine = Ask(
        "\n" + package->tag + " is already installed in " + moho::PathToUtf8(system.installDir) + ". Install it again?",
        false
      );
    } else if (!o.yes) {
      if (!Ask("\nInstall " + package->tag + " into " + moho::PathToUtf8(system.installDir) + "?", true)) {
        std::printf("Nothing was installed.\n");
        return 0;
      }
    }

    // Forged Alliance itself, when Steam is to bring it: fa_path.lua names its folder.
    if (const auto game = SteamStep(system, o); !game) {
      Fail(outcome, game.error());
      return 1;
    }
    // FAF's game files first: without them the engine can't start, and a declined sign-in changes nothing else.
    if (const auto files = GameFilesStep(system, o.gameFiles); !files) {
      Fail(outcome, files.error());
      std::fprintf(stderr, "The engine was not installed; run setup again to retry.\n");
      return 1;
    }
    if (!engine) {
      // The install stays; a faf-uid an older setup put beside it goes.
      if (auto record = ReadRecord(system.installDir); record) {
        if (auto kept = DropRetiredUid(system.installDir, record->extras); kept.size() != record->extras.size()) {
          record->extras = std::move(kept);
          if (const auto written = WriteRecord(system.installDir, *record); !written) {
            std::printf("  %s could not be updated: %s\n", kRecordName, written.error().c_str());
          }
        }
      }
    } else if (const auto installed = Install(system, o, *package); !installed) {
      Fail(outcome, installed.error());
      std::fprintf(stderr, "The previous install, if there was one, was left as it was.\n");
      return 1;
    }
    if (const auto client = FafClientStep(system, o); !client) {
      const std::string why = "FAF's client was not changed: " + client.error();
      if (o.fafClient || o.noFafClient) {
        Fail(outcome, why);
        return 1;
      }
      std::printf("\n%s\n", why.c_str());
    }
    return 0;
  }

  std::expected<void, std::string> Relaunch(
    const std::filesystem::path& file
  )
  {
    std::error_code error;
    if (!std::filesystem::exists(file, error)) {
      return {}; // the player didn't ask for a restart
    }
    const std::string text = ReadFile(file);
    std::filesystem::remove(file, error);
    const auto what = scfa::online::ParseJson(text);
    const std::string program = what ? what->String("program") : std::string();
    if (program.empty()) {
      return std::unexpected(moho::PathToUtf8(file) + " doesn't say what to start");
    }
    std::vector<std::string> args;
    if (const JsonNode* const list = what->Get("args"); list != nullptr && list->kind == JsonNode::Kind::Array) {
      for (const JsonNode& item : list->items) {
        args.push_back(item.text);
      }
    }
    // In the program's own folder, as the game expects to be started.
    const std::filesystem::path previous = std::filesystem::current_path(error);
    std::filesystem::current_path(moho::PathFromUtf8(program).parent_path(), error);
    const auto started = platform::process::Start(program, args);
    if (!previous.empty()) {
      std::filesystem::current_path(previous, error);
    }
    if (!started) {
      return std::unexpected(started.error());
    }
    std::printf("Started %s again.\n", moho::PathToUtf8(moho::PathFromUtf8(program).filename()).c_str());
    return {};
  }

  int RunUpdate(
    const Options& o
  )
  {
    if (o.waitPid > 0) {
      std::printf("Waiting for the game (process %ld) to end...\n", o.waitPid);
      std::fflush(stdout);
      WaitForProcess(o.waitPid);
      std::printf("It ended.\n");
      // Windows lets go of the exe a moment after its process ends; setup's checks refuse while it holds it.
      if (const auto system = NewSystem(o)) {
        for (int i = 0; i < 60; ++i) {
          const auto running = InstallRunning(*system);
          if (!running || !*running) {
            break;
          }
          std::this_thread::sleep_for(std::chrono::milliseconds(500));
        }
      }
    }
    Outcome outcome;
    const int code = Run(o, outcome);
    if (code != 0 && outcome.failure.empty()) {
      outcome.failure = "setup stopped";
    }
    if (!o.resultFile.empty()) {
      const std::string text = scfa::online::ToJson(
        scfa::online::JsonObject({
          {"tag", scfa::online::JsonString(outcome.installedTag)},
          {"ok", scfa::online::JsonBool(code == 0)},
          {"message", scfa::online::JsonString(outcome.failure)},
          {"written", scfa::online::JsonString(UtcNow())},
        })
      );
      const std::filesystem::path result = moho::PathFromUtf8(o.resultFile);
      std::error_code error;
      std::filesystem::create_directories(result.parent_path(), error);
      std::ofstream(result, std::ios::binary | std::ios::trunc) << text;
    }
    if (!o.relaunchFile.empty()) {
      if (const auto started = Relaunch(moho::PathFromUtf8(o.relaunchFile)); !started) {
        std::fprintf(stderr, "The game could not be started again: %s\n", started.error().c_str());
      }
    }
    return code;
  }
} // namespace scfa::setup
