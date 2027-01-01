// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/app/BugReport.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <deque>
#include <fstream>
#include <mutex>
#include <optional>
#include <system_error>
#include <utility>

#include "legacy/containers/String.h"
#include "legacy/containers/Vector.h"
#include "moho/misc/StartupHelpers.h"
#include "moho/sim/CrashUpload.h"
#include "moho/sim/DesyncTelemetry.h"
#include "online/Zip.h"
#include "scfa/core/diagnostics/BuildInfo.h"
#include "scfa/core/diagnostics/CrashReport.h"
#include "scfa/core/utils/Logging.h"
#include "update/Utf8Path.h"

namespace moho
{
  namespace
  {
    using FileClock = std::filesystem::file_time_type::clock;

    constexpr std::uintmax_t kMaxLogBytes = 2u << 20;
    constexpr std::uintmax_t kMaxDiagBytes = 256u << 10;
    constexpr std::uintmax_t kMaxCrashBytes = 4u << 20;
    constexpr std::uintmax_t kMaxDumpBytes = 8u << 20;
    constexpr std::size_t kMaxCrashes = 3;
    constexpr std::size_t kMaxFreezes = 2;
    constexpr std::size_t kMaxOtherLogs = 2;
    constexpr auto kCrashAge = std::chrono::hours(24 * 14);
    constexpr auto kOfferAge = std::chrono::hours(24 * 7);
    constexpr auto kLogAge = std::chrono::hours(24 * 3);
    constexpr std::size_t kKeptLogBytes = 1u << 20;
    constexpr std::string_view kCrashPrefix = "scfa_crash_";
    constexpr std::string_view kFreezePrefix = "scfa_freeze_"; // FreezeWatch.h
    constexpr std::string_view kAssertTag = "_assert";

    struct SFound
    {
      std::filesystem::path path;
      std::filesystem::file_time_type written;
      std::uintmax_t bytes = 0;
    };

    [[nodiscard]] std::optional<SFound> Look(
      const std::filesystem::path& path
    )
    {
      std::error_code error;
      if (path.empty() || !std::filesystem::is_regular_file(path, error)) {
        return std::nullopt;
      }
      SFound found{path, std::filesystem::last_write_time(path, error), 0};
      if (error) {
        return std::nullopt;
      }
      found.bytes = std::filesystem::file_size(path, error);
      return error || found.bytes == 0 ? std::nullopt : std::optional<SFound>(std::move(found));
    }

    /**
     * The files of `folder` that `wanted` names, not older than `age`, newest first.
     */
    template <class Wanted>
    [[nodiscard]] std::vector<SFound> Newest(
      const std::filesystem::path& folder,
      const std::chrono::hours age,
      const Wanted& wanted
    )
    {
      std::vector<SFound> list;
      std::error_code error;
      const auto now = FileClock::now();
      for (std::filesystem::directory_iterator it(folder, error), end; !error && it != end; it.increment(error)) {
        if (!wanted(PathToUtf8(it->path().filename()))) {
          continue;
        }
        if (auto found = Look(it->path()); found && now - found->written <= age) {
          list.push_back(std::move(*found));
        }
      }
      std::sort(list.begin(), list.end(), [](const SFound& a, const SFound& b) {
        return a.written > b.written;
      });
      return list;
    }

    [[nodiscard]] std::vector<SFound> CrashReports(
      const std::filesystem::path& folder,
      const std::chrono::hours age
    )
    {
      return Newest(folder, age, [](const std::string& name) {
        return !CRASH_UploadName("local", name, 0).empty(); // a report's own name, not scfa_crash_latest.txt
      });
    }

    [[nodiscard]] std::filesystem::path Beside(
      const std::filesystem::path& path,
      const char* const suffix
    )
    {
      std::filesystem::path marked = path;
      marked += suffix;
      return marked;
    }

    [[nodiscard]] bool IsLogName(
      const std::string& name
    )
    {
      return name.ends_with(".log") || name.ends_with(".sclog");
    }

    /**
     * `game` of `game.log`, `game.previous.log` and `game.faf-3835.sclog`.
     */
    [[nodiscard]] std::string FirstName(
      const std::string& name
    )
    {
      return name.substr(0, name.find('.'));
    }

    /**
     * The last `limit` bytes of a file, from the start of a line when it is cut.
     */
    [[nodiscard]] std::expected<std::string, std::string> ReadEnd(
      const SBugReportFile& file
    )
    {
      std::ifstream in(file.path, std::ios::binary);
      std::error_code error;
      const std::uintmax_t size = std::filesystem::file_size(file.path, error);
      if (!in || error) {
        return std::unexpected("can't be read");
      }
      const bool cut = file.text && size > file.bytes;
      if (cut) {
        in.seekg(static_cast<std::streamoff>(size - file.bytes));
      }
      // A log grows while it is read: no more than was promised.
      std::string bytes(static_cast<std::size_t>(std::min(size, file.bytes)), '\0');
      in.read(bytes.data(), static_cast<std::streamsize>(bytes.size()));
      bytes.resize(static_cast<std::size_t>(std::max<std::streamsize>(0, in.gcount())));
      if (bytes.empty()) {
        return std::unexpected("is empty");
      }
      if (cut) {
        const std::size_t line = bytes.find('\n');
        bytes.erase(0, line == std::string::npos ? 0 : line + 1);
        bytes.insert(0, "(the end of a log of " + std::to_string(size) + " bytes)\n");
      }
      return bytes;
    }

    [[nodiscard]] char LowerAscii(
      const char c
    )
    {
      return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
    }

    /**
     * Whether `text` stands at `at` in letters of `step` bytes (1, or 2 for UTF-16LE), its case ignored.
     */
    [[nodiscard]] bool StandsAt(
      const std::string& bytes,
      const std::size_t at,
      const std::string_view text,
      const std::size_t step
    )
    {
      if (bytes.size() - at < text.size() * step) {
        return false;
      }
      for (std::size_t i = 0; i < text.size(); ++i) {
        const std::size_t here = at + i * step;
        if (LowerAscii(bytes[here]) != LowerAscii(text[i]) || (step == 2 && bytes[here + 1] != '\0')) {
          return false;
        }
      }
      return true;
    }

    /**
     * A text without the computer's user names, those with spaces in them too, and without the token.
     */
    void CleanText(
      std::string& text
    )
    {
      BUGREPORT_MaskBytes(text, telemetry_Token.c_str());
      TELEMETRY_Scrub(text);
    }

    /**
     * This run's log lines since the launcher came up, the newest megabyte.
     */
    class CKeptLog final : public scfa::LogTarget
    {
    public:
      CKeptLog()
        : scfa::LogTarget(false) // joined by BUGREPORT_KeepLog once it is whole: other threads log meanwhile
      {}

      void OnMessage(
        const scfa::LogSeverity level,
        const fa::string& message,
        const fa::vector<fa::string>&,
        const int
      ) override
      {
        const char* const mark = level == scfa::LogSeverity::Warn ? "WARNING: "
          : level == scfa::LogSeverity::Debug                     ? "DEBUG: "
                                                                  : "INFO: ";
        std::string line = std::string(mark).append(message.c_str(), message.size());
        const std::lock_guard<std::mutex> lock(mLock);
        mBytes += line.size() + 1;
        mLines.push_back(std::move(line));
        while (mBytes > kKeptLogBytes && mLines.size() > 1) {
          mBytes -= mLines.front().size() + 1;
          mLines.pop_front();
        }
      }

      [[nodiscard]] std::string Text()
      {
        const std::lock_guard<std::mutex> lock(mLock);
        std::string text;
        text.reserve(mBytes);
        for (const std::string& line : mLines) {
          text.append(line).push_back('\n');
        }
        return text;
      }

    private:
      std::mutex mLock;
      std::deque<std::string> mLines;
      std::size_t mBytes = 0;
    };
  } // namespace

  std::vector<SBugReportFile> BUGREPORT_Find(
    const std::filesystem::path& programFolder,
    const std::filesystem::path& logFile
  )
  {
    std::vector<SBugReportFile> files;
    std::vector<SFound> crashes = CrashReports(programFolder, kCrashAge);
    crashes.resize(std::min(crashes.size(), kMaxCrashes));
    for (const SFound& crash : crashes) {
      files.push_back(
        {"crash/" + PathToUtf8(crash.path.filename()), crash.path, std::min(crash.bytes, kMaxCrashBytes), true}
      );
      std::filesystem::path dump = crash.path;
      dump.replace_extension(".dmp");
      if (const auto found = Look(dump); found && found->bytes <= kMaxDumpBytes) {
        files.push_back({"crash/" + PathToUtf8(dump.filename()), dump, found->bytes, false});
      }
    }

    // Not under crash/: only a crash report is marked as sent.
    std::vector<SFound> freezes = Newest(programFolder, kCrashAge, [](const std::string& name) {
      return name.starts_with(kFreezePrefix) && name.ends_with(".txt");
    });
    freezes.resize(std::min(freezes.size(), kMaxFreezes));
    for (const SFound& freeze : freezes) {
      files.push_back(
        {"freeze/" + PathToUtf8(freeze.path.filename()), freeze.path, std::min(freeze.bytes, kMaxCrashBytes), true}
      );
    }

    const auto addLog = [&files](const SFound& log, const std::uintmax_t limit) {
      files.push_back({"logs/" + PathToUtf8(log.path.filename()), log.path, std::min(log.bytes, limit), true});
    };
    if (const auto log = Look(logFile)) {
      addLog(*log, kMaxLogBytes);
      const std::string own = PathToUtf8(logFile.filename());
      std::vector<SFound> others = Newest(logFile.parent_path(), kLogAge, [&own](const std::string& name) {
        return name != own && IsLogName(name) && FirstName(name) == FirstName(own);
      });
      others.resize(std::min(others.size(), kMaxOtherLogs));
      for (const SFound& other : others) {
        addLog(other, kMaxLogBytes);
      }
    }
    if (
      const auto diag = Look(programFolder / "scfa_diag.log"); diag && FileClock::now() - diag->written <= kCrashAge
    ) {
      addLog(*diag, kMaxDiagBytes);
    }
    return files;
  }

  SBugReportCrash BUGREPORT_UnsentCrash(
    const std::filesystem::path& programFolder
  )
  {
    for (const SFound& crash : CrashReports(programFolder, kOfferAge)) {
      const std::string stem = PathToUtf8(crash.path.stem());
      if (stem.ends_with(kAssertTag)) {
        continue;
      }
      std::error_code error;
      if (
        std::filesystem::exists(Beside(crash.path, scfa::diag::kCrashSentMarker), error) ||
        std::filesystem::exists(Beside(crash.path, scfa::diag::kCrashSendMarker), error)
      ) {
        return {}; // the last crash is on its way already; an older one isn't worth a question
      }
      return {stem.substr(kCrashPrefix.size()), crash.path};
    }
    return {};
  }

  std::string BUGREPORT_FileName(
    const std::string_view stamp,
    const unsigned id
  )
  {
    char hex[9];
    std::snprintf(hex, sizeof(hex), "%08x", id);
    return "bug_" + std::string(stamp) + "_" + hex + ".zip";
  }

  std::expected<std::string, std::string> BUGREPORT_Pack(
    const SBugReportWords& words,
    std::string environment,
    std::string recentLog,
    const std::vector<SBugReportFile>& files
  )
  {
    std::string report = "=== scfa-re bug report ===\n";
    report += std::string("Build     : ") + scfa::diag::BuildIdentity() + "\n";
    report += "Renderer  : " + words.renderer + "\n";
    report += "Player    : " + (words.player.empty() ? std::string("not signed in") : words.player) + "\n";
    report += "Contact   : " + (words.contact.empty() ? std::string("none") : words.contact) + "\n";
    report += "\n" + (words.what.empty() ? std::string("(no description)") : words.what) + "\n\nFiles:\n";

    std::vector<scfa::online::ZipEntry> entries(1); // report.txt first, once the files are known
    for (const SBugReportFile& file : files) {
      auto bytes = ReadEnd(file);
      if (!bytes) {
        report += "  " + file.name + ": " + bytes.error() + "\n";
        continue;
      }
      if (file.text) {
        CleanText(*bytes);
      } else {
        BUGREPORT_MaskBytes(*bytes, telemetry_Token.c_str());
      }
      report += "  " + file.name + ": " + std::to_string(bytes->size()) + " bytes\n";
      entries.push_back({file.name, std::move(*bytes)});
    }
    CleanText(environment);
    CleanText(recentLog);
    entries.push_back({"environment.txt", std::move(environment)});
    entries.push_back({"log.txt", std::move(recentLog)});
    TELEMETRY_Scrub(report);
    entries[0] = {"report.txt", std::move(report)};
    return scfa::online::WriteZip(entries);
  }

  void BUGREPORT_MaskBytes(
    std::string& bytes,
    const std::string_view secret
  )
  {
    constexpr std::string_view kFolders[] = {"\\users\\", "/users/", "/home/"};
    for (std::size_t at = 0; at < bytes.size(); ++at) {
      for (const std::size_t step : {std::size_t{1}, std::size_t{2}}) {
        if (!secret.empty() && StandsAt(bytes, at, secret, step)) {
          for (std::size_t i = 0; i < secret.size(); ++i) {
            bytes[at + i * step] = '*';
          }
        }
        for (const std::string_view folder : kFolders) {
          if (!StandsAt(bytes, at, folder, step)) {
            continue;
          }
          // The name after it (doubled separators skipped), to the next letter no folder name has: a name may hold
          // spaces. In UTF-16 both bytes of a letter go.
          bool inName = false;
          for (std::size_t name = at + folder.size() * step; name + step <= bytes.size(); name += step) {
            const char low = bytes[name];
            const bool narrow = step == 1 || bytes[name + 1] == '\0';
            if (narrow && !inName && (low == '\\' || low == '/')) {
              continue;
            }
            if (
              narrow &&
              (static_cast<unsigned char>(low) < 0x20u ||
               std::string_view("\\/\":<>|?").find(low) != std::string_view::npos)
            ) {
              break;
            }
            inName = true;
            bytes[name] = '*';
            if (step == 2) {
              bytes[name + 1] = '\0';
            }
          }
        }
      }
    }
  }

  void BUGREPORT_MarkSent(
    const std::vector<SBugReportFile>& files,
    const std::string& upload
  )
  {
    for (const SBugReportFile& file : files) {
      if (!file.text || !file.name.starts_with("crash/")) {
        continue;
      }
      std::ofstream(Beside(file.path, scfa::diag::kCrashSentMarker), std::ios::binary | std::ios::trunc)
        << upload << "\n";
      std::error_code error;
      std::filesystem::remove(Beside(file.path, scfa::diag::kCrashSendMarker), error);
    }
  }

  namespace
  {
    CKeptLog* gKeptLog = nullptr; // never destroyed: any thread may log until the end of the process
  } // namespace

  void BUGREPORT_KeepLog()
  {
    static std::once_flag sOnce;
    std::call_once(sOnce, [] {
      auto* const log = new CKeptLog();
      // What the program's start left in the short history, before the lines from now on.
      (void)scfa::ReplayLogHistory(log);
      std::call_once(scfa::g_LogOnce, &scfa::InitLogSingleton);
      if (scfa::g_LogCtx != nullptr) {
        scfa::g_LogCtx->AddTarget(log);
      }
      gKeptLog = log;
    });
  }

  std::string BUGREPORT_KeptLog()
  {
    if (gKeptLog != nullptr) {
      return gKeptLog->Text();
    }
    const fa::string recent = scfa::GetRecentLogLines();
    return {recent.c_str(), recent.size()};
  }

  void BUGREPORT_KeepPreviousLog(
    const std::filesystem::path& logFile
  )
  {
    if (!Look(logFile)) {
      return;
    }
    std::filesystem::path previous = logFile;
    previous.replace_extension(".previous");
    previous += logFile.extension();
    std::error_code error; // another game that still writes the file keeps it (Windows)
    std::filesystem::rename(logFile, previous, error);
  }

  std::string BUGREPORT_Address(
    std::string endpoint
  )
  {
    const std::string plain = std::string("http://") + kTelemetryDefaultHost;
    if (endpoint.starts_with(plain)) {
      endpoint.insert(4, "s");
    }
    return endpoint;
  }

  std::filesystem::path BUGREPORT_LogFile()
  {
    fa::vector<fa::string> args;
    if (!CFG_GetArgOption("/log", 1, &args) || args.empty()) {
      return {};
    }
    const fa::string file = FILE_SuggestedExt(args[0].c_str(), "sclog");
    std::error_code error;
    const std::filesystem::path path =
      std::filesystem::absolute(PathFromUtf8(std::string_view(file.c_str(), file.size())), error);
    return error ? std::filesystem::path() : path;
  }
} // namespace moho
