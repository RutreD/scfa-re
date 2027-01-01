// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// scfa-re-setup: Forged Alliance itself, for a player who owns it on Steam and has it on this computer no other way
// (Setup.h, issue #1355). Steam can't install the game on macOS or without its client; setup signs in to Steam in the
// console, by a QR code or the account's name and password, and downloads the files with src/steampipe. The sign-in
// lasts for this download and is written nowhere.

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <iostream>
#include <system_error>
#include <thread>

#include "Setup.h"
#include "online/QrCode.h"
#include "platform/PlatformDefines.h"
#include "steampipe/Game.h"
#include "update/FafGameFiles.h"
#include "update/Utf8Path.h"

namespace scfa::setup
{
  namespace
  {
    std::string ReadLine(
      const std::string& question
    )
    {
      std::printf("%s", question.c_str());
      std::fflush(stdout);
      std::string line;
      std::getline(std::cin, line);
      const std::size_t from = line.find_first_not_of(" \t\r\"");
      const std::size_t to = line.find_last_not_of(" \t\r\"");
      return from == std::string::npos ? std::string() : line.substr(from, to - from + 1);
    }

    std::expected<steam::Account, steam::Failure> WaitForApproval(
      steam::SignIn& signIn,
      const bool qr
    )
    {
      std::string shown = signIn.QrLink();
      for (;;) {
        std::this_thread::sleep_for(signIn.Pause());
        auto answer = signIn.Ask();
        if (!answer) {
          return std::unexpected(answer.error());
        }
        if (*answer) {
          return std::move(**answer);
        }
        if (qr && signIn.QrLink() != shown) {
          shown = signIn.QrLink();
          std::printf("\nSteam made a new code:\n%s", QrText(shown).c_str());
          std::fflush(stdout);
        }
      }
    }

    std::expected<steam::Account, steam::Failure> SignInByQr()
    {
      steam::SignIn signIn;
      if (const auto started = signIn.StartQr(); !started) {
        return std::unexpected(started.error());
      }
      std::printf(
        "\nScan this code with Steam's app on your phone (Steam Guard > Scan a QR code) and approve the sign-in:\n%s"
        "Or open this link on the phone that has the app: %s\n",
        QrText(signIn.QrLink()).c_str(),
        signIn.QrLink().c_str()
      );
      std::fflush(stdout);
      return WaitForApproval(signIn, true);
    }

    std::expected<steam::Account, steam::Failure> SignInByPassword()
    {
      constexpr int kTries = 3;
      for (int tried = 1;; ++tried) {
        const std::string name = ReadLine("Steam account name: ");
        std::string password = ReadHidden("Password (not shown): ");
        steam::SignIn signIn;
        const auto started = signIn.StartPassword(name, password);
        std::ranges::fill(password, '\0');
        if (!started) {
          if (started.error().problem != steam::Problem::kPassword || tried == kTries) {
            return std::unexpected(started.error());
          }
          std::printf("  %s\n", started.error().detail.c_str());
          continue;
        }
        if (signIn.WantsApproval()) {
          std::printf("Approve the sign-in in Steam's app on your phone.\n");
        }
        const bool approves = signIn.WantsApproval() && Ask("Will you approve it there? No: type a code", true);
        if (signIn.WantsCode() && !approves) {
          for (int code = 1;; ++code) {
            const auto given = signIn.GiveCode(
              ReadLine(signIn.CodeByMail() ? "Steam Guard code from the e-mail: " : "Steam Guard code from the app: ")
            );
            if (given) {
              break;
            }
            if (given.error().problem != steam::Problem::kCode || code == kTries) {
              return std::unexpected(given.error());
            }
            std::printf("  %s\n", given.error().detail.c_str());
          }
        }
        return WaitForApproval(signIn, false);
      }
    }

    double Gigabytes(
      const std::uint64_t bytes
    )
    {
      return static_cast<double>(bytes) / 1e9;
    }

    /**
     * One line that is written over: how far the download is, and how fast.
     */
    class ProgressLine
    {
    public:
      void Show(
        const steam::Progress& progress
      )
      {
        const auto now = std::chrono::steady_clock::now();
        if (progress.checking || mStart == std::chrono::steady_clock::time_point{}) {
          mStart = now;
          mFrom = progress.done;
        }
        if (now - mShown < std::chrono::seconds(1) && progress.done != progress.total) {
          return;
        }
        mShown = now;
        const double seconds = std::chrono::duration<double>(now - mStart).count();
        const double rate = seconds > 0.0 ? static_cast<double>(progress.done - mFrom) / seconds / 1e6 : 0.0;
        std::printf(
          "\r  %s %.2f of %.2f GB (%d %%), %.1f MB/s   ",
          progress.checking ? "checking" : "downloading",
          Gigabytes(progress.done),
          Gigabytes(progress.total),
          progress.total != 0 ? static_cast<int>(progress.done * 100 / progress.total) : 100,
          rate
        );
        std::fflush(stdout);
      }

    private:
      std::chrono::steady_clock::time_point mStart{};
      std::chrono::steady_clock::time_point mShown{};
      std::uint64_t mFrom = 0;
    };

    std::expected<void, std::string> DownloadFromSteam(
      const std::filesystem::path& folder,
      const std::string& language
    )
    {
      auto account = Ask("Sign in by a QR code with Steam's app on your phone? No: with name and password", true)
        ? SignInByQr()
        : SignInByPassword();
      if (!account) {
        return std::unexpected(account.error().detail);
      }
      std::printf("  Signed in to Steam as %s.\n", account->name.c_str());
      steam::Choice choice;
      choice.language = scfa::update::Lower(language.empty() ? "english" : language);
      choice.folders = {"gamedata", "fonts", "sounds", "movies", "maps"};
#if SCFA_PLATFORM_WINDOWS
      choice.folders.emplace_back("bin"); // FAF's own client looks for the game's program there
#endif
      steam::Session session;
      if (const auto connected = session.Connect(); !connected) {
        return std::unexpected(connected.error().detail);
      }
      if (const auto signedIn = session.LogOn(&*account); !signedIn) {
        return std::unexpected(signedIn.error().detail);
      }
      const auto plan = steam::PlanGame(session, steam::kForgedAlliance, choice);
      session.Close();
      if (!plan) {
        return std::unexpected(plan.error().detail);
      }
      std::printf(
        "  %zu files, %.2f GB, into %s\n", plan->files.size(), Gigabytes(plan->size), moho::PathToUtf8(folder).c_str()
      );
      ProgressLine line;
      steam::Watch watch;
      watch.progress = [&line](const steam::Progress& progress) {
        line.Show(progress);
      };
      const auto done = steam::DownloadGame(*plan, folder, watch);
      std::printf("\n");
      if (!done) {
        return std::unexpected(done.error().detail);
      }
      return {};
    }

    /**
     * Whether `folder` has something in it; an error counts as so, since nothing may be written over.
     */
    bool HoldsSomething(
      const std::filesystem::path& folder
    )
    {
      std::error_code error;
      if (!std::filesystem::exists(folder, error)) {
        return static_cast<bool>(error);
      }
      const bool empty = std::filesystem::is_empty(folder, error);
      return error || !empty;
    }
  } // namespace

  std::string QrText(
    const std::string& link
  )
  {
    const auto code = scfa::online::EncodeQr(link);
    if (!code) {
      return {};
    }
    // Black on white whatever the console's colours are, two rows of the code in one of text.
    constexpr int kMargin = 2;
    const auto dark = [&code](const int x, const int y) {
      return x >= 0 && y >= 0 && x < code->size && y < code->size && code->Dark(x, y);
    };
    std::string out;
    for (int y = -kMargin; y < code->size + kMargin; y += 2) {
      out += "\x1b[30;107m";
      for (int x = -kMargin; x < code->size + kMargin; ++x) {
        const bool top = dark(x, y);
        const bool bottom = dark(x, y + 1);
        out += top && bottom ? "\u2588" : top ? "\u2580" : bottom ? "\u2584" : " ";
      }
      out += "\x1b[0m\n";
    }
    return out;
  }

  std::filesystem::path SteamGameFolder(
    const System& s
  )
  {
#if SCFA_PLATFORM_MACOS // _MACOS: where the app looks for the game by itself (tools/release/macos/launcher.sh)
    (void)s;
    return moho::PathFromEnv("HOME") / "Games" / "scfa" / "ForgedAlliance";
#else
    return s.fafData / "ForgedAlliance";
#endif
  }

  std::expected<void, std::string> PlaceSteamGame(
    const std::filesystem::path& folder,
    const std::function<std::expected<void, std::string>(const std::filesystem::path&)>& download
  )
  {
    if (IsFaInstall(folder)) {
      return download(folder); // checks each part and brings back what is damaged or gone
    }
    if (HoldsSomething(folder)) {
      return std::unexpected(moho::PathToUtf8(folder) + " holds other files; name an empty or new folder");
    }
    // Beside it until it is whole: a folder with half a game in it would be taken for the game.
    std::filesystem::path part = folder;
    part += ".part";
    if (auto done = download(part); !done) {
      return done;
    }
    if (!IsFaInstall(part)) {
      return std::unexpected(std::string("Steam's files hold no game data"));
    }
    std::error_code error;
    std::filesystem::remove(folder, error); // an empty one
    std::filesystem::rename(part, folder, error);
    if (error) {
      return std::unexpected("renaming " + moho::PathToUtf8(part) + ": " + error.message());
    }
    return {};
  }

  std::expected<void, std::string> SteamStep(
    System& s,
    const Options& o
  )
  {
    if (!o.steam && !s.needGame) {
      return {};
    }
    std::filesystem::path folder = s.faDir.empty() ? SteamGameFolder(s) : s.faDir;
    std::error_code error;
    if (!s.faInstall.empty() && !std::filesystem::equivalent(s.faInstall, folder, error)) {
      std::printf(
        "\nForged Alliance is already in %s, so it is not downloaded. For a copy in another folder, name that with "
        "--fa-dir.\n",
        moho::PathToUtf8(s.faInstall).c_str()
      );
      return {};
    }
    if (IsFaInstall(folder) && folder != SteamGameFolder(s) && !o.yes) {
      std::printf(
        "\n%s holds Forged Alliance already. Setup would check it against Steam's files and replace each one that "
        "differs, those you changed too.\n",
        moho::PathToUtf8(folder).c_str()
      );
      if (!Ask("Go on?", false)) {
        std::printf("  It stays as it is.\n");
        return {};
      }
    }
    std::printf(
      "\nForged Alliance from Steam:\n"
      "  About 8.5 GB, for a Steam account that owns the game. The sign-in goes to Steam only and is not kept.\n"
    );
    if (!o.steam) {
      if (!Ask("Download it now?", false)) {
        return std::unexpected(std::string("Forged Alliance is needed; install it, or run setup with --steam"));
      }
      if (s.faDir.empty()) {
        if (
          const std::string line = ReadLine("Folder for the game [" + moho::PathToUtf8(folder) + "]: "); !line.empty()
        ) {
          folder = std::filesystem::absolute(moho::PathFromUtf8(line), error);
        }
      }
    }
    const auto& hook = CurrentHooks().steamDownload;
    const auto placed = PlaceSteamGame(folder, [&](const std::filesystem::path& into) {
      return hook ? hook(into, o.steamLanguage) : DownloadFromSteam(into, o.steamLanguage);
    });
    if (!placed) {
      return std::unexpected(
        "Forged Alliance from Steam: " + placed.error() + "\nRun setup again with --steam" +
        (folder == SteamGameFolder(s) ? std::string() : " --fa-dir \"" + moho::PathToUtf8(folder) + "\"") +
        " to go on from where it stopped."
      );
    }
    s.faInstall = folder.lexically_normal();
    s.needFaPath = true;
    std::printf("  Forged Alliance is in %s.\n", moho::PathToUtf8(s.faInstall).c_str());
    return {};
  }
} // namespace scfa::setup
