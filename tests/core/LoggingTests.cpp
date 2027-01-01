// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// scfa/core/utils/Logging: log targets and their dispatch, scoped thread contexts, the stream target's text layout,
// the in-memory history, the log-scope depth padding and the microsecond time stamp text. Every message a test
// sends carries a marker, and the capturing target keeps only those, so engine logging in the same process can't
// change a result.

#include "moho/app/TestInputLogTarget.h"
#include "scfa/core/utils/BackgroundLogFile.h"
#include "scfa/core/utils/Global.h"
#include "scfa/core/utils/Logging.h"

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <fstream>
#include <future>
#include <iterator>
#include <memory>
#include <new>
#include <regex>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace
{
  constexpr const char* kMarker = "[logtest]";
  constexpr char kTestInputLifecycleLine[] = "[logtest] scripted input target lifetime";
  thread_local int tTestInputLifecycleReceipts = 0;

  void CountTestInputLifecycleLine(
    const char* line
  )
  {
    if (std::string_view(line) == kTestInputLifecycleLine) {
      ++tTestInputLifecycleReceipts;
    }
  }

  struct Seen
  {
    scfa::LogSeverity level;
    std::string message;
    std::vector<std::string> context;
    int previousDepth;
  };

  /**
   * Registered on construction (LogTarget(true)); keeps the messages that carry the marker.
   */
  class CapturingTarget final : public scfa::LogTarget
  {
  public:
    CapturingTarget()
      : scfa::LogTarget(true)
    {}

    void OnMessage(
      const scfa::LogSeverity level,
      const fa::string& message,
      const fa::vector<fa::string>& context,
      const int previousDepth
    ) override
    {
      const std::string text = message.c_str();
      if (!text.contains(kMarker)) {
        return;
      }
      Seen seen{level, text, {}, previousDepth};
      for (const fa::string& entry : context) {
        seen.context.emplace_back(entry.c_str());
      }
      mSeen.push_back(std::move(seen));
    }

    std::vector<Seen> mSeen;
  };

  /**
   * The next allocation of this thread fails once.
   */
  thread_local bool tFailAllocation = false;

  void FailingAllocationHook(
    const int op,
    int,
    ...
  )
  {
    if (op == 0 && tFailAllocation) {
      tFailAllocation = false;
      throw std::bad_alloc{};
    }
  }

  /**
   * Short enough to be copied without an allocation: the first one after the throw is the log's note about it.
   */
  struct ShortError : std::exception
  {
    const char* what() const noexcept override
    {
      return "broken";
    }
  };

  /**
   * Throws for its line, with no memory left for the note about it.
   */
  class BrokenTarget final : public scfa::LogTarget
  {
  public:
    BrokenTarget()
      : scfa::LogTarget(true)
    {}

    void OnMessage(
      scfa::LogSeverity,
      const fa::string& message,
      const fa::vector<fa::string>&,
      int
    ) override
    {
      if (!std::string(message.c_str()).contains(kMarker)) {
        return;
      }
      ++mCalls;
      tFailAllocation = true;
      throw ShortError{};
    }

    int mCalls = 0;
  };

  std::string Marked(
    const char* text
  )
  {
    return std::string(kMarker) + " " + text;
  }

  std::string Format(
    const scfa::LogSeverity level,
    const char* message,
    const std::vector<std::string>& context,
    const int previousDepth
  )
  {
    std::ostringstream out;
    scfa::StreamLogTarget target(out, 0u); // not registered
    fa::vector<fa::string> ctx;
    for (const std::string& entry : context) {
      ctx.push_back(fa::string(entry.c_str()));
    }
    target.OnMessage(level, fa::string(message), ctx, previousDepth);
    return out.str();
  }
} // namespace

TEST(
  Logging,
  TestInputLogTargetReceivesLinesOnlyWhileRegistered
)
{
  using Target = moho::TestInputLogTarget<&CountTestInputLifecycleLine>;
  tTestInputLifecycleReceipts = 0;
  Target target;
  const fa::string line(kTestInputLifecycleLine);

  scfa::LogMessage(scfa::LogSeverity::Info, line);
  ASSERT_EQ(tTestInputLifecycleReceipts, 0);
  {
    const Target::Registration registration(target);
    scfa::LogMessage(scfa::LogSeverity::Debug, line);
    EXPECT_EQ(tTestInputLifecycleReceipts, 1);
  }
  scfa::LogMessage(scfa::LogSeverity::Info, line);
  ASSERT_EQ(tTestInputLifecycleReceipts, 1);

  EXPECT_THROW(
    {
      const Target::Registration registration(target);
      scfa::LogMessage(scfa::LogSeverity::Info, line);
      EXPECT_EQ(tTestInputLifecycleReceipts, 2);
      throw ShortError{};
    },
    ShortError
  );
  scfa::LogMessage(scfa::LogSeverity::Info, line);
  EXPECT_EQ(tTestInputLifecycleReceipts, 2);
}

TEST(
  Logging,
  AWarningSeesTheRegisteredTargetAcrossThreads
)
{
  using Target = moho::TestInputLogTarget<&CountTestInputLifecycleLine>;
  Target target;
  std::atomic<bool> ready{false};
  int received = 0;
  // Race detector workload. Only the logger's lock should publish the ring to the sender.
  // A racy read can still deliver the warning, so a receipt alone cannot prove synchronization.
  std::thread sender([&] {
    ready.wait(false, std::memory_order_relaxed);
    scfa::LogMessage(scfa::LogSeverity::Warn, fa::string(kTestInputLifecycleLine));
    received = tTestInputLifecycleReceipts;
  });
  const Target::Registration registration(target);
  ready.store(true, std::memory_order_relaxed);
  ready.notify_one();
  sender.join();
  EXPECT_EQ(received, 1);
}

TEST(
  Logging,
  TargetsGetEachSeverityAndStopAfterDestruction
)
{
  std::vector<Seen> seen;
  {
    CapturingTarget target;
    scfa::Debugf("%s debug %d", kMarker, 1);
    scfa::Logf("%s info %s", kMarker, "two");
    scfa::Warnf("%s warn", kMarker);
    scfa::LogMessage(scfa::LogSeverity::Info, fa::string(Marked("direct").c_str()));
    seen = target.mSeen;
  }
  ASSERT_EQ(seen.size(), 4u);
  EXPECT_EQ(seen[0].level, scfa::LogSeverity::Debug);
  EXPECT_EQ(seen[0].message, Marked("debug 1"));
  EXPECT_EQ(seen[1].level, scfa::LogSeverity::Info);
  EXPECT_EQ(seen[1].message, Marked("info two"));
  EXPECT_EQ(seen[2].level, scfa::LogSeverity::Warn);
  EXPECT_EQ(seen[3].message, Marked("direct"));
  EXPECT_EQ(seen[0].previousDepth, 0) << "a new target's first message starts at depth 0";

  // The target is gone: logging again must not reach it (it would crash if it did).
  scfa::Logf("%s after", kMarker);
}

TEST(
  Logging,
  ALineThatCannotBeWrittenLeavesTheLogOpen
)
{
#if __has_feature(thread_sanitizer)
  GTEST_SKIP() << "cannot work here: ThreadSanitizer brings its own new and delete (src/scfa/core/utils/Global.cpp)";
#endif
  BrokenTarget broken;
  CapturingTarget target;

  scfa::SetMemHook(&FailingAllocationHook);
  EXPECT_NO_THROW(scfa::Logf("%s lost", kMarker)) << "nothing depends on a line, so the game goes on without it";
  scfa::SetMemHook(nullptr);

  std::promise<void> written;
  std::thread other([&written] {
    scfa::Logf("%s from another thread", kMarker);
    written.set_value();
  });
  if (written.get_future().wait_for(std::chrono::seconds(30)) != std::future_status::ready) {
    // Nothing more can be logged, and no target can be taken away: the program cannot go on.
    (void)std::fputs("HANG: the log stayed locked after a line that could not be written\n", stderr);
    std::_Exit(1);
  }
  other.join();

  ASSERT_EQ(target.mSeen.size(), 1u);
  EXPECT_EQ(target.mSeen[0].message, Marked("from another thread"));
  EXPECT_EQ(broken.mCalls, 1) << "the target that threw is still in the log";
}

TEST(
  Logging,
  ScopedContextsTravelWithTheMessage
)
{
  CapturingTarget target;
  {
    scfa::ScopedLogContext outer("loading map");
    {
      scfa::ScopedLogContext inner(fa::string("units"));
      scfa::Logf("%s inside both", kMarker);
    }
    scfa::Logf("%s inside outer", kMarker);
  }
  scfa::Logf("%s outside", kMarker);

  ASSERT_EQ(target.mSeen.size(), 3u);
  EXPECT_EQ(target.mSeen[0].context, (std::vector<std::string>{"loading map", "units"}));
  EXPECT_EQ(target.mSeen[1].context, (std::vector<std::string>{"loading map"}));
  EXPECT_TRUE(target.mSeen[2].context.empty());

  const scfa::ScopedLogContext nullText(static_cast<const char*>(nullptr));
  scfa::Logf("%s null label", kMarker);
  ASSERT_EQ(target.mSeen.size(), 4u);
  EXPECT_EQ(target.mSeen[3].context, (std::vector<std::string>{""}));
}

/**
 * The stream target writes each context label not yet shown on its own line, four spaces deeper per level, then
 * "<severity>: " and the message; later lines of the message line up under its first character.
 */
TEST(
  Logging,
  StreamTargetIndentsContextsAndContinuationLines
)
{
  EXPECT_EQ(Format(scfa::LogSeverity::Info, "plain", {}, 0), "info: plain\n");
  EXPECT_EQ(Format(scfa::LogSeverity::Debug, "d", {}, 0), "debug: d\n");
  EXPECT_EQ(Format(scfa::LogSeverity::Warn, "w", {}, 0), "warning: w\n");
  EXPECT_EQ(Format(static_cast<scfa::LogSeverity>(7), "x", {}, 0), "info: x\n") << "invalid levels print as info";

  EXPECT_EQ(
    Format(scfa::LogSeverity::Info, "line1\nline2", {"a", "b"}, 0),
    "a:\n"
    "    b:\n"
    "        info: line1\n"
    "              line2\n"
  );
  // Labels already shown (previous depth 1) are not written again; the depth is clamped to the context's size.
  EXPECT_EQ(Format(scfa::LogSeverity::Warn, "m", {"a", "b"}, 1), "    b:\n        warning: m\n");
  EXPECT_EQ(Format(scfa::LogSeverity::Info, "m", {"a"}, 5), "    info: m\n");
  EXPECT_EQ(Format(scfa::LogSeverity::Info, "m", {"a"}, -3), "a:\n    info: m\n");
  // A message ending in a newline gets no extra line.
  EXPECT_EQ(Format(scfa::LogSeverity::Info, "end\n", {}, 0), "info: end\n");
  EXPECT_EQ(Format(scfa::LogSeverity::Info, "a\nb\nc", {}, 0), "info: a\n      b\n      c\n");
}

TEST(
  Logging,
  StreamTargetRegistersWithFlagOneAndOwnsWithFlagTwo
)
{
  std::ostringstream out;
  {
    scfa::StreamLogTarget target(out, 1u);
    scfa::Logf("%s to the stream", kMarker);
  }
  scfa::Logf("%s not any more", kMarker);
  const std::string text = out.str();
  EXPECT_NE(text.find(Marked("to the stream")), std::string::npos);
  EXPECT_EQ(text.find("not any more"), std::string::npos);

  // Flag 2: the target deletes the stream it was given (a leak checker would see it otherwise).
  auto* owned = new std::ostringstream;
  {
    scfa::StreamLogTarget target(*owned, 2u);
  }
}

TEST(
  Logging,
  HistoryKeepsTheNewestMessagesWithTheirContexts
)
{
  EXPECT_FALSE(scfa::ReplayLogHistory(nullptr));

  scfa::EnableLogHistory(2);
  {
    scfa::ScopedLogContext scope("history scope");
    scfa::Logf("%s h1", kMarker);
    scfa::Logf("%s h2", kMarker);
  }
  scfa::Warnf("%s h3", kMarker);

  const std::string lines = scfa::GetRecentLogLines().c_str();
  EXPECT_EQ(lines.find("h1"), std::string::npos) << lines;
  EXPECT_NE(lines.find("history scope:\n    info: " + Marked("h2")), std::string::npos) << lines;
  EXPECT_NE(lines.find("warning: " + Marked("h3")), std::string::npos) << lines;

  std::ostringstream sink;
  scfa::StreamLogTarget streamSink(sink, 0u);
  EXPECT_TRUE(scfa::ReplayLogHistory(&streamSink));
  EXPECT_EQ(sink.str(), lines);

  scfa::EnableLogHistory(0); // keep nothing for the tests after this one
  EXPECT_EQ(std::string(scfa::GetRecentLogLines().c_str()), "");
}

TEST(
  Logging,
  ScopeDepthPaddingFollowsDepthTimesScale
)
{
  const int savedDepth = scfa::g_LogScopeDepth;
  const int savedScale = scfa::g_LogScopeDepthScale;
  scfa::g_LogScopeDepth = 0;
  scfa::g_LogScopeDepthScale = 3;

  EXPECT_EQ(std::string(scfa::IncreaseLogScopeDepth()->c_str()), "   ");
  EXPECT_EQ(std::string(scfa::IncreaseLogScopeDepth()->c_str()), "      ");
  EXPECT_EQ(scfa::g_LogScopeDepth, 2);
  EXPECT_EQ(std::string(scfa::DecreaseLogScopeDepth()->c_str()), "   ");
  EXPECT_EQ(std::string(scfa::DecreaseLogScopeDepth()->c_str()), "");

  scfa::g_LogScopeDepth = savedDepth;
  scfa::g_LogScopeDepthScale = savedScale;
}

/**
 * Microseconds since 1601 to local "HH:MM:SS.mmm". Time zones move whole minutes, so seconds and milliseconds are
 * fixed: 1970-01-01 00:00:45.678900 UTC prints ":45.678" wherever the test runs.
 */
TEST(
  Logging,
  FileTimeToStringPrintsLocalClockWithMilliseconds
)
{
  constexpr long long kUnixEpochUs = 11644473600LL * 1000000LL;
  const std::string text = scfa::FileTimeToString(kUnixEpochUs + 45678900LL).c_str();
  EXPECT_TRUE(std::regex_match(text, std::regex(R"(\d\d:\d\d:45\.678)"))) << text;
}

/**
 * Issue #913: the program ends the log's thread before its static objects go, and what they log is not lost.
 */
TEST(
  BackgroundLog,
  AMessageAfterTheStopIsWrittenByWhoLogsIt
)
{
  const std::string path = ::testing::TempDir() + "background_log_stop.log";
  const auto written = [&path] {
    std::ifstream file(path);
    return std::string(std::istreambuf_iterator<char>(file), {});
  };
  {
    const std::unique_ptr<std::ostream> log(scfa::OpenBackgroundLogFile(path.c_str()));
    ASSERT_NE(log, nullptr);
    *log << "before\n";
    scfa::StopBackgroundLog();
    EXPECT_EQ(written(), "before\n");
    *log << "after\n" << std::flush;
    EXPECT_EQ(written(), "before\nafter\n");
    scfa::StopBackgroundLog();
  }
  std::error_code ignored;
  std::filesystem::remove(path, ignored);
}
