// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// scfa-re-setup: FAF's game files, for a computer without FAF's client (Setup.h). Setup signs in to FAF as the game
// does and in the game's own token file (scfa_online's FafAuth with the game's endpoints, scfa::update::FafServers),
// so the game starts signed in, and downloads the latest file list of FAF's featured mod "faf" into FAF's data folder
// in FAF's own layout (bin/, gamedata/, fa_path.lua) with the game's own file list and checked downloads
// (scfa::update::FafGameFiles). FAF's lobby also wants what FAF's faf-uid program prints; the engine makes that itself
// (src/online/FafUid.cpp), so setup no longer puts faf-uid next to it.

#include <chrono>
#include <cstdio>
#include <fstream>
#include <system_error>
#include <thread>

#include "Setup.h"
#include "online/FafAuth.h"
#include "update/FafGameFiles.h"
#include "update/FafServers.h"
#include "update/Utf8Path.h"
#include "platform/PlatformDefines.h"
#include "platform/Process.h"

namespace scfa::setup
{
  namespace
  {
    /**
     * How many files a pass brought, and why it stopped when it did.
     */
    struct Pass
    {
      int fetched = 0;
      std::optional<scfa::update::DownloadFailure> failure;
    };

    /**
     * Brings FAF's data folder to `files`: a file already there with the right MD5 stays, any other is downloaded
     * beside it and moved over it once its MD5 checks. A download that broke off (the network dropped, a failed name
     * lookup, a busy server) goes on from where it stopped; a spent download permission comes back to the caller, which
     * asks for a fresh list and goes on from the part too.
     */
    Pass DownloadGameFiles(
      const std::filesystem::path& fafData,
      const std::vector<scfa::update::ModFile>& files
    )
    {
      Pass pass;
      for (std::size_t i = 0; i < files.size(); ++i) {
        const scfa::update::ModFile& f = files[i];
        if (scfa::update::IsEngineFile(f.name)) {
          continue;
        }
        const std::filesystem::path target = fafData / moho::PathFromUtf8(f.group) / moho::PathFromUtf8(f.name);
        if (scfa::update::FileMd5(target) == f.md5) {
          continue;
        }
        std::error_code error;
        std::filesystem::create_directories(target.parent_path(), error);
        std::printf("  %s/%s (%zu of %zu)\n", f.group.c_str(), f.name.c_str(), i + 1, files.size());
        std::fflush(stdout);
        platform::http::Call call;
        call.url = f.url;
        call.headers = scfa::update::ModFileHeaders(f);
        moho::DownloadWatch watch;
        watch.waiting = [&f](const std::string& why, const std::chrono::steady_clock::time_point next) {
          if (!why.empty()) {
            const auto seconds =
              std::chrono::duration_cast<std::chrono::seconds>(next - std::chrono::steady_clock::now()).count() + 1;
            std::printf(
              "    %s: %s; trying again in %lld s, going on from what came...\n",
              f.name.c_str(),
              why.c_str(),
              static_cast<long long>(seconds)
            );
            std::fflush(stdout);
          }
        };
        const auto done = scfa::update::DownloadChecked(
          call, target, {}, f.md5, watch, CurrentHooks().download, [](const std::string& line) {
          std::printf("    %s\n", line.c_str());
        }
        );
        if (!done) {
          pass.failure = done.error();
          return pass;
        }
        ++pass.fetched;
      }
      return pass;
    }

    void OpenPage(
      const std::string& page
    )
    {
      if (CurrentHooks().openPage) {
        CurrentHooks().openPage(page);
      } else {
        (void)platform::process::OpenInBrowser(page);
      }
    }
  } // namespace

  std::string NeedGameFiles(
    const std::filesystem::path& fafData
  )
  {
    if (FileExists(fafData / kUnfinishedName)) {
      return "an earlier download of FAF's game files into " + moho::PathToUtf8(fafData) + " did not finish";
    }
    if (!FileExists(fafData / "bin" / "init_faf.lua")) {
      return moho::PathToUtf8(fafData / "bin" / "init_faf.lua") + " is missing";
    }
    std::error_code error;
    for (const auto& entry : std::filesystem::directory_iterator(fafData / "gamedata", error)) {
      if (scfa::update::Lower(moho::PathToUtf8(entry.path().extension())) == ".nx2") {
        return {};
      }
    }
    return "no .nx2 files in " + moho::PathToUtf8(fafData / "gamedata");
  }

  std::expected<std::string, std::string> SignIn()
  {
    const std::filesystem::path folder = scfa::update::GameDataFolder();
    const scfa::update::FafServer& server = scfa::update::FafServerNamed(scfa::update::ReadServerChoice(folder));
    std::error_code error;
    if (std::filesystem::create_directories(folder, error)) {
      std::filesystem::permissions(
        folder, std::filesystem::perms::owner_all, std::filesystem::perm_options::replace, error
      );
    }
    scfa::online::FafAuth auth(scfa::update::GameEndpoints(server));
    auth.SetTokenFile(folder / server.tokenFile);
    // The game's saved sign-in, when it still renews: FAF's sign-in hands out a new refresh token each time and the old
    // one stops working, so the new one goes back into the game's file.
    if (auth.RefreshAccess()) {
      std::printf("  Signed in to FAF with the game's saved sign-in.\n");
      return auth.AccessToken();
    }
    auth.StartLogin();
    for (;;) {
      if (auth.TakeOpenPage()) {
        const std::string page = auth.VerifyUrl();
        std::printf(
          "\nSign in to FAF to download its game files. Open this page and approve the code %s:\n  %s\n",
          auth.UserCode().c_str(),
          page.c_str()
        );
        std::fflush(stdout);
        OpenPage(page);
      }
      const auto state = auth.GetState();
      if (state != scfa::online::FafAuth::State::Working && state != scfa::online::FafAuth::State::WaitingForApproval) {
        break;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    auth.Wait();
    if (auth.GetState() != scfa::online::FafAuth::State::LoggedIn) {
      return std::unexpected(auth.Message());
    }
    // Whose sign-in the game keeps, as the launcher writes it after its own sign-in.
    if (const std::string name = auth.UserName(); !name.empty()) {
      std::ofstream(folder / server.accountFile, std::ios::binary | std::ios::trunc) << name << "\n";
    }
    std::printf("  Signed in to FAF.\n");
    return auth.AccessToken();
  }

  std::expected<void, std::string> WriteFaPath(
    const System& s,
    const std::string& mod,
    const int gameVersion
  )
  {
    const std::filesystem::path path = s.fafData / "fa_path.lua";
    scfa::update::FaPathLines lines;
    lines.faPath = moho::PathToUtf8(s.faInstall);
    if (const std::filesystem::path docs = DocumentsFolder(); !docs.empty()) {
      lines.defaultVault =
        moho::PathToUtf8(docs / "My Games" / "Gas Powered Games" / "Supreme Commander Forged Alliance");
    }
    lines.mod = mod;
    lines.version = gameVersion;
    lines.clientVersion = "scfa-re-setup " + Version();
    const auto text = scfa::update::FaPathText(ReadFile(path), lines);
    if (!text) {
      return std::unexpected(text.error());
    }
    std::filesystem::path part = path;
    part += ".part"; // FAF's init file can't run on half of fa_path.lua, so the old one stays until this is whole
    std::ofstream out(part, std::ios::binary | std::ios::trunc);
    out << *text;
    out.close(); // a full disk may refuse just the last bytes, which leave the buffer only here
    std::error_code error;
    if (out) {
      scfa::update::RenameNewFile(part, path, error);
    }
    if (!out || error) {
      std::filesystem::remove(part, error);
      return std::unexpected("unwritable: " + moho::PathToUtf8(path));
    }
    return {};
  }

  std::expected<void, std::string> GetGameFiles(
    System& s
  )
  {
    std::printf("\nFAF's game files:\n");
    const auto token = SignIn();
    if (!token) {
      return std::unexpected(token.error());
    }
    const std::string api =
      scfa::update::GameEndpoints(
        scfa::update::FafServerNamed(scfa::update::ReadServerChoice(scfa::update::GameDataFolder()))
      )
        .apiUrl;
    auto files = scfa::update::FetchModFiles(api, *token, "faf", "latest");
    if (!files) {
      return std::unexpected(files.error());
    }
    const int version = scfa::update::ModFilesVersion(*files);
    std::printf(
      "  FAF's game version %d: %zu files; downloading those not on this computer yet...\n", version, files->size()
    );
    std::error_code error;
    std::filesystem::create_directories(s.fafData, error);
    const std::filesystem::path unfinished = s.fafData / kUnfinishedName;
    {
      std::ofstream mark(unfinished, std::ios::binary | std::ios::trunc);
      mark << version << "\n";
      mark.close(); // a full disk may refuse just the last bytes, which leave the buffer only here
      if (!mark) {
        return std::unexpected("unwritable: " + moho::PathToUtf8(unfinished));
      }
    }
    int fetched = 0;
    for (int attempt = 1;; ++attempt) {
      const Pass pass = DownloadGameFiles(s.fafData, *files);
      fetched += pass.fetched;
      if (!pass.failure) {
        break;
      }
      // Each file's download permission is issued with the list and lasts a limited time; on a slow link it can run
      // out before the last file. A fresh list carries fresh ones, and the files already done stay.
      if (!pass.failure->PermissionSpent() || attempt == 3) {
        return std::unexpected(pass.failure->message);
      }
      std::printf("  The download permission ran out; asking FAF for a fresh file list...\n");
      files = scfa::update::FetchModFiles(api, *token, "faf", "latest");
      if (!files) {
        return std::unexpected(files.error());
      }
    }
    if (const auto written = WriteFaPath(s, "faf", version); !written) {
      return written;
    }
    std::filesystem::remove(unfinished, error);
    if (error) {
      return std::unexpected(moho::PathToUtf8(unfinished) + ": " + error.message());
    }
    std::printf(
      "  Game version %d is in %s (%d file(s) downloaded).\n", version, moho::PathToUtf8(s.fafData).c_str(), fetched
    );
    return {};
  }

  std::expected<void, std::string> GameFilesStep(
    System& s,
    const bool refresh
  )
  {
    if (!s.noGameFiles && (!s.needFiles.empty() || refresh)) {
      if (const auto got = GetGameFiles(s); !got) {
        return std::unexpected("FAF's game files: " + got.error());
      }
      return {};
    }
    if (s.needFaPath) {
      if (const auto written = WriteFaPath(s, "", 0); !written) {
        return std::unexpected("fa_path.lua: " + written.error());
      }
      std::printf("\nfa_path.lua names %s.\n", moho::PathToUtf8(s.faInstall).c_str());
    }
    return {};
  }
} // namespace scfa::setup
