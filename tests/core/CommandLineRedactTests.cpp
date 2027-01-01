// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The command line as crash reports and the desync dump show it (src/scfa/core/diagnostics/CommandLineRedact.cpp):
// the values of /telemetrytoken, /servertoken and the nonce of /scfahandoff become [redact], the rest stays as given.

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <string_view>
#include <gtest/gtest.h>

#include "platform/CommandLineQuote.h"
#include "platform/PlatformDefines.h"
#include "scfa/core/diagnostics/CommandLineRedact.h"
#include "scfa/core/diagnostics/CrashReport.h"

#if SCFA_PLATFORM_WINDOWS
#include <Windows.h>
#else
#include "platform/posix/SystemPosix.h"
#endif

using scfa::diag::RedactedCommandLine;

namespace
{
  /**
   * This process's command line as the report reads it.
   */
  std::string OwnCommandLine()
  {
#if SCFA_PLATFORM_WINDOWS
    const char* const line = ::GetCommandLineA();
    return line != nullptr ? line : "";
#else
    char raw[4096];
    const std::string_view args(raw, platform::posix::ReadArguments(raw, sizeof(raw)));
    // Each argument quoted as the report quotes it (platform/CommandLineQuote.h).
    std::string line;
    for (std::size_t at = 0; at < args.size();) {
      const std::size_t end = std::min(args.find('\0', at), args.size());
      if (at != 0) {
        line += ' ';
      }
      platform::AppendQuotedArgument(args.substr(at, end - at), [&line](const char c) {
        line += c;
      });
      at = end + 1;
    }
    return line;
#endif
  }
} // namespace

TEST(
  CommandLineRedact,
  HidesTheSecretValues
)
{
  EXPECT_EQ(
    RedactedCommandLine("game.exe /telemetry /telemetrytoken eyJh.b.c /windowed 1920 1080"),
    "game.exe /telemetry /telemetrytoken [redact] /windowed 1920 1080"
  );
  EXPECT_EQ(
    RedactedCommandLine("game.exe /connectserver 192.0.2.5:7000 /servertoken s3cr3t /serveruid 42"),
    "game.exe /connectserver 192.0.2.5:7000 /servertoken [redact] /serveruid 42"
  );
  // The handoff's address stays; its nonce goes.
  EXPECT_EQ(
    RedactedCommandLine("game.exe /scfahandoff 127.0.0.1:51234 n0nce /init init.lua"),
    "game.exe /scfahandoff 127.0.0.1:51234 [redact] /init init.lua"
  );
  // An invite from Steam, which may carry a lobby's password.
  EXPECT_EQ(
    RedactedCommandLine("game.exe /init init.lua +scfa_join faf:7:YWJj /nosound"),
    "game.exe /init init.lua +scfa_join [redact] /nosound"
  );
}

TEST(
  CommandLineRedact,
  MatchesOptionsInAnyCaseAndQuoted
)
{
  EXPECT_EQ(
    RedactedCommandLine("a /TelemetryToken X /SERVERTOKEN Y"), "a /TelemetryToken [redact] /SERVERTOKEN [redact]"
  );
  EXPECT_EQ(RedactedCommandLine("a \"/servertoken\" \"t o k\" b"), "a \"/servertoken\" [redact] b");
  // A quoted path with spaces is one word; nothing in it is a secret.
  EXPECT_EQ(
    RedactedCommandLine("\"C:\\Program Files\\g.exe\" /log \"C:\\a b\\game.log\""),
    "\"C:\\Program Files\\g.exe\" /log \"C:\\a b\\game.log\""
  );
  // An argument's own quote, written as \" (platform/CommandLineQuote.h), neither opens nor closes a quoted part, so
  // the secret after it is still found; doubled backslashes before a closing quote don't escape it.
  EXPECT_EQ(RedactedCommandLine(R"(g "a\"b" /servertoken SECRET)"), R"(g "a\"b" /servertoken [redact])");
  EXPECT_EQ(RedactedCommandLine(R"(g "C:\my dir\\" /servertoken SECRET)"), R"(g "C:\my dir\\" /servertoken [redact])");
}

TEST(
  CommandLineRedact,
  KeepsSpacingAndOtherOptions
)
{
  EXPECT_EQ(RedactedCommandLine(""), "");
  EXPECT_EQ(RedactedCommandLine("  game.exe\t/servertoken  T  "), "  game.exe\t/servertoken  [redact]  ");
  // Names that only start like a secret option are not one.
  EXPECT_EQ(RedactedCommandLine("/servertokens x /telemetrytokenx y"), "/servertokens x /telemetrytokenx y");
  EXPECT_EQ(RedactedCommandLine("game.exe /notelemetry /telemetry"), "game.exe /notelemetry /telemetry");
}

TEST(
  CommandLineRedact,
  HidesAValueThatLooksLikeAnOption
)
{
  // A secret may start with '/', so the word after the option is hidden whatever it is.
  EXPECT_EQ(RedactedCommandLine("g /servertoken /abc+def= /x"), "g /servertoken [redact] /x");
  EXPECT_EQ(RedactedCommandLine("g /scfahandoff 127.0.0.1:1 /n0nce"), "g /scfahandoff 127.0.0.1:1 [redact]");
  // A value that a line break would split is quoted by whoever writes the line (platform/CommandLineQuote.h).
  EXPECT_TRUE(platform::ArgumentNeedsQuotes(std::string_view("a\rb")));
  EXPECT_EQ(RedactedCommandLine("g /servertoken \"a\rb\" /x"), "g /servertoken [redact] /x");
  // An option in place of another's value has its own value after it.
  EXPECT_EQ(RedactedCommandLine("g /telemetrytoken /servertoken T /x"), "g /telemetrytoken [redact] [redact] /x");
  EXPECT_EQ(RedactedCommandLine("g /scfahandoff /servertoken T /x"), "g /scfahandoff /servertoken [redact] /x");
  // An option at the end with no value leaves nothing to hide.
  EXPECT_EQ(RedactedCommandLine("g /servertoken"), "g /servertoken");
  EXPECT_EQ(RedactedCommandLine("g /scfahandoff 127.0.0.1:1"), "g /scfahandoff 127.0.0.1:1");
}

TEST(
  CommandLineRedact,
  NamesTheSecretOptions
)
{
  using scfa::diag::IsSecretOption;
  EXPECT_TRUE(IsSecretOption("/telemetrytoken"));
  EXPECT_TRUE(IsSecretOption("/ServerToken"));
  EXPECT_TRUE(IsSecretOption("\"/scfahandoff\""));
  EXPECT_FALSE(IsSecretOption("/telemetry"));
  EXPECT_FALSE(IsSecretOption("/servertokens"));
  EXPECT_FALSE(IsSecretOption(""));
}

TEST(
  CommandLineRedact,
  WritesTheSameToAFile
)
{
  const std::filesystem::path path = std::filesystem::temp_directory_path() / "scfa_core_tests_cmdline_redact.txt";
  std::FILE* const file = std::fopen(path.string().c_str(), "wb");
  ASSERT_NE(file, nullptr);
  scfa::diag::WriteRedactedCommandLine(file, "g /telemetrytoken T /servertoken U");
  scfa::diag::WriteRedactedCommandLine(nullptr, "ignored");
  std::fclose(file);
  std::ifstream in(path, std::ios::binary);
  std::stringstream text;
  text << in.rdbuf();
  in.close();
  std::filesystem::remove(path);
  EXPECT_EQ(text.str(), "g /telemetrytoken [redact] /servertoken [redact]");
}

TEST(
  CommandLineRedact,
  EnvironmentReportShowsTheRedactedCommandLine
)
{
  // The crash report (Windows) and the desync dump's environment.txt print the command line this way. Run this test
  // with `/servertoken X` after the test filter to see a real secret leave no trace.
  const std::filesystem::path path = std::filesystem::temp_directory_path() / "scfa_core_tests_cmdline_env.txt";
  std::FILE* const file = std::fopen(path.string().c_str(), "wb");
  ASSERT_NE(file, nullptr);
  scfa::diag::WriteEnvironmentReport(file);
  std::fclose(file);
  std::ifstream in(path, std::ios::binary);
  std::stringstream text;
  text << in.rdbuf();
  in.close();
  std::filesystem::remove(path);

  const std::string report = text.str();
  constexpr std::string_view kLabel = "cmdline   : ";
  const std::size_t at = report.find(kLabel);
  ASSERT_NE(at, std::string::npos) << report;
  std::string line = report.substr(at + kLabel.size(), report.find('\n', at) - at - kLabel.size());
  if (!line.empty() && line.back() == '\r') {
    line.pop_back();
  }
  EXPECT_EQ(line, RedactedCommandLine(OwnCommandLine()));
}
