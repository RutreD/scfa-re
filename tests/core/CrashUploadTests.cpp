// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Crash reports sent on the next start (src/moho/sim/CrashUpload.cpp): what a report says about itself, the upload's
// name, which reports are sent (the crash window's marker, /telemetry, already sent, age), and the gzip they go up in.
// CrashUpload.DISABLED_SendsAMarkedReport sends one to a real receiver: run it by hand with SCFA_CRASH_E2E_ENDPOINT.

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <thread>
#include <zlib.h>
#include <gtest/gtest.h>

#include "scfa/core/containers/String.h"
#include "scfa/core/diagnostics/CrashReport.h"
#include "moho/sim/CrashUpload.h"
#include "moho/sim/DesyncTelemetry.h"

namespace
{
  constexpr const char* kWindowsCrash = "=== FAF crash report ===\n"
                                        "Arch      : x64\n"
                                        "Commit    : 0123abcd\n"
                                        "--- Exception ---\n"
                                        "Code      : 0xC0000005 EXCEPTION_ACCESS_VIOLATION\n"
                                        "Address   : 0x00007FF66C12FCC9\n"
                                        "--- Game ---\n"
                                        "game id   : 28268406\n"
                                        "map       : SCMP_009\n"
                                        "--- Threads ---\n"
                                        "[fault] tid=73636 frames=5\n"
                                        "[fault]   #00 7FF66C12FCC9 main_x64.exe+0xCFCC9 moho::Unit::Tick+0x29 "
                                        "(G:\\src\\moho\\unit\\Unit.cpp:120)\n"
                                        "[fault]   #01 7FF66C12F0C1 main_x64.exe+0xCF0C1 moho::Unit::Tick+0x81 "
                                        "(G:\\src\\moho\\unit\\Unit.cpp:140)\n"
                                        "[fault]   #02 7FF66D229DB2 main_x64.exe+0x11C9DB2 moho::Sim::Beat+0x12\n"
                                        "[fault]   #03 7FF66C5C36AF main_x64.exe+0x5636AF\n"
                                        "[fault]   #04 7FFA00001000 ntdll.dll+0x1000\n"
                                        "[thread] tid=70912 frames=1\n"
                                        "[thread]   #00 7FF66C000000 main_x64.exe+0x1000 moho::Other+0x1\n";

  constexpr const char* kWindowsAssert = "=== FAF crash report ===\n"
                                         "--- Exception ---\n"
                                         "Reason    : Failed assertion: Reached the supposably unreachable.\n"
                                         "File: c:\\work\\rts\\main\\code\\src\\user\\SessionLoader.cpp\n"
                                         "Line: 320\n"
                                         "No SEH record (engine Die path, CRT fatal or abort).\n"
                                         "--- Game ---\n"
                                         "game id   : none\n"
                                         "map       : \n"
                                         "--- Threads ---\n"
                                         "[fault] no SEH context; see scfa_diag.log [STACK] records\n";

  constexpr const char* kPosixCrash =
    "FAF crash report (POSIX)\n"
    "process: 4242\n"
    "reason: SIGSEGV (segmentation fault) at address 0x10\n"
    "\n== Game ==\n"
    "game id   : local\n"
    "map       : SCMP_001\n"
    "\n== Stack ==\n"
    "  #00 0x5501 scfa_client+0x9000 [_ZN4scfa4diag16WriteCrashReportERKNS0_18CrashReportContextE+0x40]\n"
    "  #00 0x5502 scfa_client+0x9100 [_ZN12_GLOBAL__N_113OnFatalSignalEiP9siginfo_tPv+0x20]\n"
    "  #00 0x5503 libc.so.6+0x42520 [__restore_rt+0x0]\n"
    "  #00 0x55d0 scfa_client+0x1a2b [_ZN4moho4Unit4TickEv+0x10]\n"
    "  #01 0x55d1 scfa_client+0x1a3b\n"
    "  #02 0x7f00 libc.so.6+0x29d90 [__libc_start_main+0x80]\n"
    "\n== Sim ==\n"
    "  #03 0x1 not a frame of the stack\n";

  std::string ReadAll(
    const std::filesystem::path& path
  )
  {
    std::ifstream in(path, std::ios::binary);
    std::ostringstream text;
    text << in.rdbuf();
    return text.str();
  }

  void WriteFile(
    const std::filesystem::path& path,
    const std::string& text
  )
  {
    std::ofstream(path, std::ios::binary) << text;
  }

  /**
   * A fresh temporary folder, removed when the test ends.
   */
  class TempFolder
  {
  public:
    TempFolder()
      : mPath(
          std::filesystem::temp_directory_path() /
          ("scfa_crash_upload_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()))
        )
    {
      std::filesystem::create_directories(mPath);
    }

    ~TempFolder()
    {
      std::error_code error;
      std::filesystem::remove_all(mPath, error);
    }

    [[nodiscard]] const std::filesystem::path& Path() const
    {
      return mPath;
    }

  private:
    std::filesystem::path mPath;
  };
} // namespace

TEST(
  CrashUpload,
  SummarizesAWindowsCrash
)
{
  const moho::SCrashSummary summary = moho::CRASH_Summarize(kWindowsCrash);
  EXPECT_EQ(summary.kind, "crash");
  EXPECT_EQ(summary.reason, "0xC0000005 EXCEPTION_ACCESS_VIOLATION");
  EXPECT_EQ(summary.gameId, "28268406");
  EXPECT_EQ(summary.map, "SCMP_009");
  // As the dashboard reads them: function names, a frame without a symbol by module and offset; other threads don't
  // count.
  EXPECT_EQ(
    summary.signature,
    "moho::Unit::Tick < moho::Unit::Tick < moho::Sim::Beat < main_x64.exe+0x5636AF < ntdll.dll+0x1000"
  );
}

TEST(
  CrashUpload,
  SummarizesAnAssertionByItsFileAndLine
)
{
  const moho::SCrashSummary summary = moho::CRASH_Summarize(kWindowsAssert);
  EXPECT_EQ(summary.kind, "assert");
  EXPECT_EQ(summary.reason, "Failed assertion: Reached the supposably unreachable.");
  EXPECT_EQ(summary.gameId, "local") << "no session: 'none' is not a game";
  EXPECT_EQ(summary.signature, "SessionLoader.cpp:320");
}

TEST(
  CrashUpload,
  SummarizesAPosixCrash
)
{
  const moho::SCrashSummary summary = moho::CRASH_Summarize(kPosixCrash);
  EXPECT_EQ(summary.kind, "crash");
  EXPECT_EQ(summary.reason, "SIGSEGV (segmentation fault) at address 0x10");
  EXPECT_EQ(summary.gameId, "local");
  EXPECT_EQ(summary.map, "SCMP_001");
  // The crash reporter's own frames on top are left out; names are decoded as the dashboard does.
  EXPECT_EQ(summary.signature, "moho::Unit::Tick < scfa_client+0x1a3b < __libc_start_main");
}

TEST(
  CrashUpload,
  SummarizesWhatIsNotAReport
)
{
  const moho::SCrashSummary summary = moho::CRASH_Summarize("");
  EXPECT_EQ(summary.kind, "crash");
  EXPECT_EQ(summary.reason, "");
  EXPECT_EQ(summary.signature, "");
  EXPECT_EQ(summary.gameId, "local");
  // A game id that isn't a plain name never reaches the upload's name or its folder on the server.
  EXPECT_EQ(moho::CRASH_Summarize("game id   : ../../etc\n").gameId, "local");
  EXPECT_EQ(moho::CRASH_Summarize("game id   : ..\n").gameId, "local");
}

TEST(
  CrashUpload,
  NamesTheUpload
)
{
  EXPECT_EQ(
    moho::CRASH_UploadName("28268406", "scfa_crash_20261217_101500.txt", 0x0a1b2c3du),
    "crash_28268406_20261217_101500_0a1b2c3d.txt.gz"
  );
  EXPECT_EQ(
    moho::CRASH_UploadName("local", "scfa_crash_20261217_101500_assert.txt", 1u),
    "crash_local_20261217_101500_assert_00000001.txt.gz"
  );
  EXPECT_EQ(
    moho::CRASH_UploadName("a/b", "scfa_crash_20261217_101500.txt", 1u), "crash_local_20261217_101500_00000001.txt.gz"
  );
  for (const char* other :
       {"scfa_crash_latest.txt",
        "scfa_crash_20261217_101500.dmp",
        "scfa_crash_2026121_101500.txt",
        "faf_crash_20261217_101500.txt",
        "scfa_crash_20261217_101500.txt.send"}) {
    EXPECT_EQ(moho::CRASH_UploadName("1", other, 1u), "") << other;
  }
}

TEST(
  CrashUpload,
  PicksTheReportsToSend
)
{
  const TempFolder temp;
  const std::filesystem::path& folder = temp.Path();
  const auto report = [&folder](const char* name) {
    WriteFile(folder / name, kWindowsCrash);
    return folder / name;
  };
  const std::filesystem::path marked = report("scfa_crash_20261217_100000.txt");
  WriteFile(folder / "scfa_crash_20261217_100000.txt.send", "");
  const std::filesystem::path plain = report("scfa_crash_20261217_110000_assert.txt");
  const std::filesystem::path sent = report("scfa_crash_20261217_120000.txt");
  WriteFile(folder / "scfa_crash_20261217_120000.txt.send", "");
  WriteFile(folder / "scfa_crash_20261217_120000.txt.sent", "crash_x\n");
  const std::filesystem::path old = report("scfa_crash_20261101_120000.txt");
  WriteFile(folder / "scfa_crash_20261101_120000.txt.send", "");
  std::filesystem::last_write_time(old, std::filesystem::file_time_type::clock::now() - std::chrono::hours(24 * 30));
  report("scfa_crash_latest.txt");
  WriteFile(folder / "scfa_crash_latest.txt.send", "");
  WriteFile(folder / "scfa_crash_20261217_130000.txt", "");
  WriteFile(folder / "scfa_crash_20261217_130000.txt.send", "");
  // A name no Windows code page holds whole (Cyrillic and Chinese letters) is passed over; reading it used to throw.
  WriteFile(folder / std::filesystem::path(u8"\u041e\u0442\u7532.txt"), "");
  std::filesystem::last_write_time(plain, std::filesystem::file_time_type::clock::now() + std::chrono::minutes(1));

  // Without /telemetry only the crash window's choice counts; sent, too old, empty and "latest" never do.
  std::vector<std::filesystem::path> picked = moho::CRASH_PendingReports(folder, false);
  ASSERT_EQ(picked.size(), 1u);
  EXPECT_EQ(picked[0], marked);

  // With /telemetry every unsent report goes, newest first, up to the limit.
  picked = moho::CRASH_PendingReports(folder, true);
  ASSERT_EQ(picked.size(), 2u);
  EXPECT_EQ(picked[0], plain);
  EXPECT_EQ(picked[1], marked);
  EXPECT_EQ(moho::CRASH_PendingReports(folder, true, std::chrono::hours(24 * 14), 1).size(), 1u);
  EXPECT_TRUE(moho::CRASH_PendingReports(folder / "missing", true).empty());
}

TEST(
  CrashUpload,
  GzipsTheText
)
{
  const std::string text = std::string(kWindowsCrash) + std::string(100000, 'x');
  std::string packed;
  ASSERT_TRUE(moho::CRASH_Gzip(text, packed));
  ASSERT_GE(packed.size(), 18u);
  EXPECT_EQ(static_cast<unsigned char>(packed[0]), 0x1fu);
  EXPECT_EQ(static_cast<unsigned char>(packed[1]), 0x8bu);
  EXPECT_LT(packed.size(), text.size() / 10);

  z_stream stream{};
  ASSERT_EQ(inflateInit2(&stream, MAX_WBITS + 16), Z_OK);
  std::string unpacked(text.size() + 16, '\0');
  stream.next_in = reinterpret_cast<Bytef*>(packed.data());
  stream.avail_in = static_cast<uInt>(packed.size());
  stream.next_out = reinterpret_cast<Bytef*>(unpacked.data());
  stream.avail_out = static_cast<uInt>(unpacked.size());
  EXPECT_EQ(inflate(&stream, Z_FINISH), Z_STREAM_END);
  unpacked.resize(stream.total_out);
  (void)inflateEnd(&stream);
  EXPECT_EQ(unpacked, text);
}

TEST(
  CrashUpload,
  DISABLED_SendsAMarkedReport
)
{
  // By hand only: SCFA_CRASH_E2E_ENDPOINT=http://host:port (a collector at /v1/logs and a desync-diff serve at
  // /dumps, or anything answering 2xx there), SCFA_CRASH_E2E_TOKEN its upload token.
  const char* const endpoint = std::getenv("SCFA_CRASH_E2E_ENDPOINT");
  ASSERT_NE(endpoint, nullptr) << "set SCFA_CRASH_E2E_ENDPOINT";
  const char* const token = std::getenv("SCFA_CRASH_E2E_TOKEN");
  const std::string savedEndpoint = moho::telemetry_Endpoint.c_str();
  const std::string savedDumps = moho::telemetry_DumpEndpoint.c_str();
  const std::string savedToken = moho::telemetry_Token.c_str();
  moho::telemetry_Endpoint = fa::string((std::string(endpoint) + "/v1/logs").c_str());
  moho::telemetry_DumpEndpoint = fa::string((std::string(endpoint) + "/dumps").c_str());
  moho::telemetry_Token = fa::string(token != nullptr ? token : "");

  const std::filesystem::path folder = std::filesystem::path(scfa::diag::CrashLatestReportPath()).parent_path();
  const std::filesystem::path report = folder / "scfa_crash_20261217_235959.txt";
  WriteFile(report, std::string(kPosixCrash) + "path C:\\Users\\Alice\\x /servertoken [redact]\n");
  WriteFile(folder / "scfa_crash_20261217_235959.txt.send", "");
  moho::CRASH_SendPendingReports(false, false);
  moho::TELEMETRY_WaitIdle(20000);

  const std::string sentName = ReadAll(folder / "scfa_crash_20261217_235959.txt.sent");
  EXPECT_NE(sentName.find("crash_local_20261217_235959_"), std::string::npos) << sentName;
  EXPECT_FALSE(std::filesystem::exists(folder / "scfa_crash_20261217_235959.txt.send"));
  std::printf("uploaded as %s", sentName.c_str());
  for (const char* suffix : {"", ".sent"}) {
    std::error_code error;
    std::filesystem::remove(folder / ("scfa_crash_20261217_235959.txt" + std::string(suffix)), error);
  }
  moho::telemetry_Endpoint = fa::string(savedEndpoint.c_str());
  moho::telemetry_DumpEndpoint = fa::string(savedDumps.c_str());
  moho::telemetry_Token = fa::string(savedToken.c_str());
}
