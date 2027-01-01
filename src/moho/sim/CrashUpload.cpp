// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/sim/CrashUpload.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <random>
#include <sstream>
#include <system_error>

#include <zlib.h>

#include "scfa/core/diagnostics/CrashReport.h"
#include "scfa/core/utils/Logging.h"
#include "moho/misc/StartupHelpers.h"
#include "moho/sim/DesyncTelemetry.h"
#include "platform/NumberText.h"

namespace moho
{
  namespace
  {
    constexpr std::string_view kReportPrefix = "scfa_crash_";
    constexpr std::string_view kReportSuffix = ".txt";
    constexpr std::string_view kLatestReport = "scfa_crash_latest.txt";
    constexpr std::string_view kAssertTag = "_assert";
    constexpr std::string_view kSendMarker = scfa::diag::kCrashSendMarker;
    constexpr std::string_view kSentMarker = scfa::diag::kCrashSentMarker; // holds the upload's name
    /**
     * A report is text of a few hundred KB; anything near this is not one.
     */
    constexpr std::uintmax_t kMaxReportBytes = 16u << 20;
    constexpr std::size_t kMaxSignatureFrames = 5;
    constexpr std::string_view kGameIdLabel = "game id   : ";
    constexpr std::string_view kMapLabel = "map       : ";

    /**
     * The Game section's values, noted at session start; the crash path only reads them.
     */
    std::array<char, 32> sGameId{};
    std::array<char, 160> sMap{};

    void WriteGameSection(
      std::FILE* const sink,
      const scfa::diag::CrashSectionInfo&
    )
    {
      std::fprintf(sink, "game id   : %s\n", sGameId[0] != '\0' ? sGameId.data() : "none");
      std::fprintf(sink, "map       : %s\n", sMap.data());
    }

    /**
     * Early, between the registers and the stacks, beside the Sim section.
     */
    const bool sGameSectionRegistered = (scfa::diag::AddCrashSection("Game", &WriteGameSection, 90), true);

    [[nodiscard]] std::string_view Trim(
      std::string_view text
    )
    {
      while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) {
        text.remove_prefix(1);
      }
      while (!text.empty() && (text.back() == ' ' || text.back() == '\t' || text.back() == '\r')) {
        text.remove_suffix(1);
      }
      return text;
    }

    /**
     * The text after `label` when `line` starts with it.
     */
    [[nodiscard]] bool After(
      const std::string_view line,
      const std::string_view label,
      std::string_view& value
    )
    {
      if (line.substr(0, label.size()) != label) {
        return false;
      }
      value = Trim(line.substr(label.size()));
      return true;
    }

    /**
     * `name` without a trailing `+0x...` offset.
     */
    [[nodiscard]] std::string_view WithoutOffset(
      const std::string_view name
    )
    {
      const std::size_t plus = name.rfind("+0x");
      return plus == std::string_view::npos ? name : name.substr(0, plus);
    }

    /**
     * The crash reporter's own frames, never the code that crashed; the dashboard skips the same ones.
     */
    constexpr std::string_view kReporterFrames[] = {
      "WriteCrashReport",
      "HandleFatalPath",
      "OnFatalSignal",
      "OnTerminate",
      "WriteStack",
      "DiagLogStack",
      "__restore_rt",
      "_sigtramp",
      "__kernel_rt_sigreturn",
    };

    /**
     * The qualified name in a simple Itanium-mangled symbol (`_ZN4moho3Sim6UpdateEv` -> `moho::Sim::Update`,
     * constructors and destructors as `A::A`, `A::~A`); anything else unchanged, as the dashboard reads it.
     */
    [[nodiscard]] std::string Demangle(
      const std::string_view symbol
    )
    {
      if (!symbol.starts_with("_Z")) {
        return std::string(symbol);
      }
      std::size_t at = symbol.size() > 2 && symbol[2] == 'L' ? 3 : 2;
      const auto ident = [&symbol, &at](std::string& out) {
        std::size_t digits = at;
        while (digits < symbol.size() && std::isdigit(static_cast<unsigned char>(symbol[digits]))) {
          ++digits;
        }
        if (digits == at || digits - at > 6) {
          return false;
        }
        const std::size_t length = platform::ReadUnsigned(std::string(symbol.substr(at, digits - at)).c_str());
        if (length == 0 || digits + length > symbol.size()) {
          return false;
        }
        out = std::string(symbol.substr(digits, length));
        at = digits + length;
        return true;
      };
      std::string part;
      if (at < symbol.size() && symbol[at] == 'N') {
        ++at;
        while (at < symbol.size() && std::string_view("KVRLO").find(symbol[at]) != std::string_view::npos) {
          ++at;
        }
        std::vector<std::string> parts;
        while (at < symbol.size() && symbol[at] != 'E') {
          if (parts.empty() && symbol.substr(at, 2) == "St") {
            parts.emplace_back("std");
            at += 2;
            continue;
          }
          const std::string_view two = symbol.substr(at, 2);
          const bool ctor = two == "C1" || two == "C2" || two == "C3";
          const bool dtor = two == "D0" || two == "D1" || two == "D2";
          if ((ctor || dtor) && !parts.empty()) {
            parts.push_back((dtor ? "~" : "") + parts.back());
            at += 2;
            continue;
          }
          if (!ident(part)) {
            return std::string(symbol);
          }
          parts.push_back(part);
        }
        if (at >= symbol.size() || parts.empty()) {
          return std::string(symbol);
        }
        std::string joined;
        for (const std::string& name : parts) {
          joined += (joined.empty() ? "" : "::") + name;
        }
        return joined;
      }
      return ident(part) ? part : std::string(symbol);
    }

    /**
     * A frame's function for the signature: its symbol without the offset, decoded; empty for a frame of the crash
     * reporter.
     */
    [[nodiscard]] std::string SignatureName(
      const std::string_view symbol
    )
    {
      const std::string name = Demangle(Trim(WithoutOffset(symbol)));
      for (const std::string_view reporter : kReporterFrames) {
        if (name.find(reporter) != std::string::npos) {
          return {};
        }
      }
      return name;
    }

    /**
     * A Windows frame after `#NN `: `<address> <module>+0x<off>[ <symbol>+0x<off>[ (<file>:<line>)]]`.
     */
    [[nodiscard]] std::string WindowsFrameName(
      std::string_view rest
    )
    {
      rest = Trim(rest);
      const std::size_t afterAddress = rest.find(' ');
      if (afterAddress == std::string_view::npos) {
        return {};
      }
      rest = Trim(rest.substr(afterAddress));
      const std::size_t afterModule = rest.find(' ');
      const std::string_view module = rest.substr(0, afterModule);
      rest = afterModule == std::string_view::npos ? std::string_view() : Trim(rest.substr(afterModule));
      if (rest.empty() || rest.front() == '(') {
        return std::string(module); // no symbol: the module and offset, stable within a build
      }
      const std::size_t file = rest.find(" (");
      return SignatureName(file == std::string_view::npos ? rest : rest.substr(0, file));
    }

    /**
     * A POSIX frame after `#NN `: `<address> <module>+0x<off>[ [<symbol>+0x<off>]]`, or the address alone.
     */
    [[nodiscard]] std::string PosixFrameName(
      const std::string_view rest
    )
    {
      const std::size_t open = rest.find('[');
      const std::size_t close = open == std::string_view::npos ? open : rest.find(']', open);
      if (close != std::string_view::npos) {
        return SignatureName(rest.substr(open + 1, close - open - 1));
      }
      // No symbol (the executable exports few): the module and offset, stable within a build; a bare address isn't.
      const std::string_view trimmed = Trim(rest);
      const std::size_t space = trimmed.find(' ');
      const std::string_view described =
        space == std::string_view::npos ? std::string_view() : Trim(trimmed.substr(space));
      return described.find("+0x") == std::string_view::npos ? std::string() : std::string(described);
    }

    /**
     * `#NN ` at the start of `text`: the rest after it, or false.
     */
    [[nodiscard]] bool FrameRest(
      std::string_view text,
      std::string_view& rest
    )
    {
      text = Trim(text);
      if (text.size() < 4 || text[0] != '#' || !std::isdigit(static_cast<unsigned char>(text[1]))) {
        return false;
      }
      const std::size_t space = text.find(' ');
      if (space == std::string_view::npos) {
        return false;
      }
      rest = text.substr(space + 1);
      return true;
    }

    [[nodiscard]] bool SafeGameId(
      const std::string_view id
    )
    {
      // "." and ".." fit the characters but name no game, and the server's folder for them isn't a game's.
      return !id.empty() && id != "." && id != ".." && id.size() <= 24 &&
        std::all_of(id.begin(), id.end(), [](const char c) {
        return std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '.' || c == '-';
      });
    }

    [[nodiscard]] std::string ReadText(
      const std::filesystem::path& path
    )
    {
      std::ifstream in(path, std::ios::binary);
      std::ostringstream text;
      text << in.rdbuf();
      return text.str();
    }

    void WriteText(
      const std::filesystem::path& path,
      const std::string& text
    )
    {
      std::ofstream out(path, std::ios::binary | std::ios::trunc);
      out << text;
    }

    [[nodiscard]] std::filesystem::path WithSuffix(
      const std::filesystem::path& path,
      const std::string_view suffix
    )
    {
      std::filesystem::path marked = path;
      marked += std::string(suffix);
      return marked;
    }
  } // namespace

  SCrashSummary CRASH_Summarize(
    const std::string_view text
  )
  {
    SCrashSummary summary;
    std::string_view code;
    std::string_view reason;
    std::string_view file;
    std::string_view line;
    std::vector<std::string> frames;
    bool posixStack = false;
    for (std::size_t begin = 0; begin < text.size();) {
      std::size_t end = text.find('\n', begin);
      end = end == std::string_view::npos ? text.size() : end;
      const std::string_view row = Trim(text.substr(begin, end - begin));
      begin = end + 1;
      std::string_view value;
      std::string_view rest;
      if (After(row, kGameIdLabel, value)) {
        summary.gameId = std::string(value);
      } else if (After(row, kMapLabel, value)) {
        summary.map = std::string(value);
      } else if (After(row, "Code      :", value)) {
        code = value;
      } else if (After(row, "Reason    :", value) || After(row, "reason:", value)) {
        reason = reason.empty() ? value : reason;
      } else if (After(row, "File:", value)) {
        file = file.empty() ? value : file;
      } else if (After(row, "Line:", value)) {
        line = line.empty() ? value : line;
      } else if (row.starts_with("== ")) {
        posixStack = row == "== Stack ==";
      } else if (row.starts_with("[fault]") && FrameRest(row.substr(7), rest)) {
        frames.push_back(WindowsFrameName(rest));
      } else if (posixStack && FrameRest(row, rest)) {
        frames.push_back(PosixFrameName(rest));
      }
    }

    summary.reason = std::string(!code.empty() ? code : reason); // the exception first, as the dashboard reads it
    std::string lowered = summary.reason;
    std::transform(lowered.begin(), lowered.end(), lowered.begin(), [](const unsigned char c) {
      return static_cast<char>(std::tolower(c));
    });
    if (lowered.find("assertion") != std::string::npos) {
      summary.kind = "assert";
    }
    if (!SafeGameId(summary.gameId) || summary.gameId == "none") {
      summary.gameId = "local";
    }

    std::size_t kept = 0;
    for (const std::string& frame : frames) {
      if (frame.empty()) {
        continue;
      }
      summary.signature += (kept == 0 ? "" : " < ") + frame;
      if (++kept == kMaxSignatureFrames) {
        break;
      }
    }
    if (summary.signature.empty() && !file.empty()) {
      const std::size_t slash = file.find_last_of("\\/");
      summary.signature = std::string(slash == std::string_view::npos ? file : file.substr(slash + 1));
      if (!line.empty()) {
        summary.signature += ":" + std::string(line);
      }
    }
    return summary;
  }

  std::string CRASH_UploadName(
    const std::string& gameId,
    const std::string& reportFile,
    const unsigned id
  )
  {
    const std::string_view name = reportFile;
    if (!name.starts_with(kReportPrefix) || !name.ends_with(kReportSuffix) || name == kLatestReport) {
      return {};
    }
    std::string_view stamp =
      name.substr(kReportPrefix.size(), name.size() - kReportPrefix.size() - kReportSuffix.size());
    const bool assert = stamp.ends_with(kAssertTag);
    if (assert) {
      stamp.remove_suffix(kAssertTag.size());
    }
    // YYYYMMDD_HHMMSS
    const bool stampOk =
      stamp.size() == 15 && stamp[8] == '_' && std::all_of(stamp.begin(), stamp.end(), [](const char c) {
      return c == '_' || std::isdigit(static_cast<unsigned char>(c));
    });
    if (!stampOk) {
      return {};
    }
    char hex[9];
    std::snprintf(hex, sizeof(hex), "%08x", id);
    return "crash_" + (SafeGameId(gameId) ? gameId : std::string("local")) + "_" + std::string(stamp) +
      (assert ? std::string(kAssertTag) : std::string()) + "_" + hex + ".txt.gz";
  }

  std::vector<std::filesystem::path> CRASH_PendingReports(
    const std::filesystem::path& folder,
    const bool telemetryOn,
    const std::chrono::hours maxAge,
    const std::size_t limit
  )
  {
    struct SFound
    {
      std::filesystem::path path;
      std::filesystem::file_time_type written;
    };
    std::vector<SFound> found;
    std::error_code error;
    const auto now = std::filesystem::file_time_type::clock::now();
    for (std::filesystem::directory_iterator it(folder, error), end; !error && it != end; it.increment(error)) {
      const std::filesystem::path& path = it->path();
      const std::string name = DISK_PathText(path.filename()); // path::string() throws on a foreign name
      if (CRASH_UploadName("local", name, 0).empty()) {
        continue;
      }
      std::error_code fileError;
      if (std::filesystem::exists(WithSuffix(path, kSentMarker), fileError)) {
        continue;
      }
      if (!telemetryOn && !std::filesystem::exists(WithSuffix(path, kSendMarker), fileError)) {
        continue;
      }
      const auto written = std::filesystem::last_write_time(path, fileError);
      const auto size = std::filesystem::file_size(path, fileError);
      if (fileError || size == 0 || size > kMaxReportBytes || now - written > maxAge) {
        continue;
      }
      found.push_back(SFound{path, written});
    }
    std::sort(found.begin(), found.end(), [](const SFound& a, const SFound& b) {
      return a.written > b.written;
    });
    std::vector<std::filesystem::path> out;
    for (const SFound& report : found) {
      if (out.size() == limit) {
        break;
      }
      out.push_back(report.path);
    }
    return out;
  }

  bool CRASH_Gzip(
    const std::string& text,
    std::string& out
  )
  {
    out.clear();
    z_stream stream;
    std::memset(&stream, 0, sizeof(stream));
    // MAX_WBITS + 16: a gzip header and trailer around the deflate stream.
    if (
      deflateInit2_(
        &stream, Z_BEST_COMPRESSION, Z_DEFLATED, MAX_WBITS + 16, 8, Z_DEFAULT_STRATEGY, ZLIB_VERSION, sizeof(z_stream)
      ) != Z_OK
    ) {
      return false;
    }
    stream.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(text.data()));
    stream.avail_in = static_cast<uInt>(text.size());
    std::array<char, 64 * 1024> chunk{};
    int status = Z_OK;
    while (status == Z_OK) {
      stream.next_out = reinterpret_cast<Bytef*>(chunk.data());
      stream.avail_out = static_cast<uInt>(chunk.size());
      status = deflate(&stream, Z_FINISH);
      out.append(chunk.data(), chunk.size() - stream.avail_out);
    }
    (void)deflateEnd(&stream);
    return status == Z_STREAM_END;
  }

  void CRASH_SendPendingReports(
    const bool telemetryOn,
    const bool refused
  )
  {
    if (refused) {
      return;
    }
    const std::filesystem::path folder = std::filesystem::path(scfa::diag::CrashLatestReportPath()).parent_path();
    const std::vector<std::filesystem::path> reports = CRASH_PendingReports(folder, telemetryOn);
    if (reports.empty()) {
      return;
    }
    if (telemetry_Endpoint.empty() || telemetry_DumpEndpoint.empty()) {
      scfa::Logf("Crash reports: %u to send, but no telemetry endpoint is set", static_cast<unsigned>(reports.size()));
      return;
    }
    std::random_device random;
    for (const std::filesystem::path& report : reports) {
      std::string text = ReadText(report);
      const SCrashSummary summary = CRASH_Summarize(text);
      TELEMETRY_Scrub(text);
      const std::string name = CRASH_UploadName(summary.gameId, DISK_PathText(report.filename()), random());
      std::string packed;
      if (name.empty() || !CRASH_Gzip(text, packed)) {
        continue;
      }
      const std::filesystem::path upload = folder / name;
      WriteText(upload, packed);
      TELEMETRY_SendFileConsented(DISK_PathText(upload));

      CTelemetryAttributes record;
      record.Add("faf.game.id", summary.gameId);
      record.Add(
        "faf.crash.kind",
        name.find(std::string(kAssertTag) + "_") != std::string::npos ? std::string("assert") : summary.kind
      );
      record.Add("faf.crash.reason", summary.reason);
      record.Add("faf.crash.signature", summary.signature);
      record.Add("faf.crash.map", summary.map);
      record.Add("faf.crash.stamp", DISK_PathText(report.stem()).substr(kReportPrefix.size()));
      record.Add("faf.crash.file", name);
      record.Add("faf.crash.url", std::string(telemetry_DumpEndpoint.c_str()) + "/" + summary.gameId + "/" + name);
      record.Add("faf.crash.bytes", static_cast<std::int64_t>(packed.size()));
      TELEMETRY_SendConsented("faf.crash", 17, "ERROR", record);

      WriteText(WithSuffix(report, kSentMarker), name + "\n");
      std::error_code error;
      std::filesystem::remove(WithSuffix(report, kSendMarker), error);
      scfa::Logf("Crash reports: %s queued as %s", DISK_PathText(report.filename()).c_str(), name.c_str());
    }
  }

  void CRASH_NoteSession(
    const std::string& gameId,
    const std::string& map
  )
  {
    std::snprintf(sGameId.data(), sGameId.size(), "%s", SafeGameId(gameId) ? gameId.c_str() : "local");
    std::snprintf(sMap.data(), sMap.size(), "%s", map.c_str());
  }
} // namespace moho
