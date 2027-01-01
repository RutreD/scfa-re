// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Plan WP13.1, WP15.3: the replay log (server/ReplayLog.h): only bytes old enough are read, in order, and the tee
// writes the same bytes to the replay file and the log.
#include <gtest/gtest.h>

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "scfa/core/streams/MemBufferStream.h"
#include "moho/sim/SimWorkerPool.h"
#include "server/LiveReplaySender.h"
#include "server/ReplayLog.h"

namespace
{
  std::string Text(
    const std::vector<std::uint8_t>& bytes
  )
  {
    return std::string(bytes.begin(), bytes.end());
  }
} // namespace

TEST(
  ReplayLog,
  ReadsOnlyWhatIsOldEnough
)
{
  scfa::server::CReplayLog log;
  log.Append("abc", 3u, 100u);
  log.Append("de", 2u, 200u);
  std::vector<std::uint8_t> out;
  EXPECT_EQ(log.Read(0u, 99u, 100u, out), 0u); // nothing written that early
  EXPECT_EQ(log.Read(0u, 150u, 100u, out), 3u);
  EXPECT_EQ(Text(out), "abc");
  EXPECT_EQ(log.Read(3u, 150u, 100u, out), 0u); // "de" is too new yet
  EXPECT_EQ(log.Read(3u, 200u, 100u, out), 2u);
  EXPECT_EQ(Text(out), "abcde");
  out.clear();
  EXPECT_EQ(log.Read(1u, 500u, 2u, out), 2u); // at most maxBytes
  EXPECT_EQ(Text(out), "bc");
  EXPECT_EQ(log.Read(9u, 500u, 100u, out), 0u); // past the end
  EXPECT_EQ(log.Size(), 5u);
  EXPECT_FALSE(log.Finished());
  log.Finish();
  EXPECT_TRUE(log.Finished());
}

/**
 * The spectators' delay keeps the game from its players: over, the rest goes at once, whatever the delay.
 */
TEST(
  ReplayLog,
  AFinishedGameIsReadToItsEnd
)
{
  scfa::server::CReplayLog log;
  log.Append("early", 5u, 100u);
  log.Append("late", 4u, 900u);
  std::vector<std::uint8_t> out;
  EXPECT_EQ(log.Read(0u, 200u, 100u, out), 5u);
  EXPECT_EQ(log.Read(5u, 200u, 100u, out), 0u);
  log.Finish();
  EXPECT_EQ(log.Read(5u, 200u, 3u, out), 3u);
  EXPECT_EQ(log.Read(8u, 0u, 100u, out), 1u);
  EXPECT_EQ(Text(out), "earlylate");
  EXPECT_EQ(log.Read(9u, 0u, 100u, out), 0u);
}

TEST(
  ReplayLog,
  AClockThatStepsBackKeepsTheOrder
)
{
  scfa::server::CReplayLog log;
  log.Append("x", 1u, 300u);
  log.Append("y", 1u, 100u); // taken as 300: a later byte is never older than an earlier one
  std::vector<std::uint8_t> out;
  EXPECT_EQ(log.Read(0u, 200u, 10u, out), 0u);
  EXPECT_EQ(log.Read(0u, 300u, 10u, out), 2u);
  EXPECT_EQ(Text(out), "xy");
}

/**
 * Plan WP15.3: the live replay's address, as the engine's `gpgnet://` URIs are written.
 */
TEST(
  LiveReplay,
  ReadsLauncherLinkAddresses
)
{
  const auto full = scfa::server::ParseLauncherLinkAddress("gpgnet://replay.example.org:15001/12345/live.scfareplay");
  ASSERT_TRUE(full.has_value());
  EXPECT_EQ(full->host, "replay.example.org");
  EXPECT_EQ(full->port, 15001);
  EXPECT_EQ(full->path, "/12345/live.scfareplay");
  const auto noPort = scfa::server::ParseLauncherLinkAddress("gpgnet://192.0.2.5/9");
  ASSERT_TRUE(noPort.has_value());
  EXPECT_EQ(noPort->port, 15000); // the engine's default
  EXPECT_EQ(noPort->path, "/9");
  EXPECT_EQ(scfa::server::ParseLauncherLinkAddress("gpgnet://host")->path, "/");
  for (const char* bad :
       {"http://host/x",
        "gpgnet://",
        "gpgnet://:15000/x",
        "gpgnet://host:0/x",
        "gpgnet://host:99999/x",
        "gpgnet://host:12a/x"}) {
    EXPECT_FALSE(scfa::server::ParseLauncherLinkAddress(bad).has_value()) << bad;
  }
}

TEST(
  LiveReplay,
  IsDoneWhenTheSystemGivesNoThread // the server waits for `Done` at the end of a match
)
{
  scfa::server::CLiveReplaySender sender(std::make_shared<scfa::server::CReplayLog>(), [] {
    return std::uint64_t{0};
  }, 0.0, {.host = "127.0.0.1", .port = 9, .path = "/1"});
  EXPECT_FALSE(sender.Done());
  moho::sim_WorkerStartLimit = 0;
  EXPECT_FALSE(sender.Start());
  moho::sim_WorkerStartLimit = -1;
  EXPECT_TRUE(sender.Done());
  EXPECT_EQ(sender.TakeNews().size(), 1u);
}

TEST(
  ReplayLog,
  TheTeeWritesTheFileAndTheLog
)
{
  auto file = std::make_unique<scfa::MemBufferStream>(64u);
  scfa::MemBufferStream* const fileView = file.get();
  auto log = std::make_shared<scfa::server::CReplayLog>();
  std::uint64_t now = 1000u;
  {
    scfa::server::CReplayTee tee(std::move(file), log, [&now] {
      return now;
    });
    tee.Write("header", 6u);
    now = 2000u;
    tee.Write("beat1", 5u);
    tee.VirtFlush();
    const std::string written(fileView->mWriteStart, fileView->BytesWritten());
    EXPECT_EQ(written, "headerbeat1");
    std::vector<std::uint8_t> early;
    EXPECT_EQ(log->Read(0u, 1500u, 100u, early), 6u);
    EXPECT_EQ(Text(early), "header");
    EXPECT_FALSE(log->Finished());
  }
  EXPECT_TRUE(log->Finished()); // the tee went with the replay file
  std::vector<std::uint8_t> all;
  EXPECT_EQ(log->Read(0u, 5000u, 100u, all), 11u);
  EXPECT_EQ(Text(all), "headerbeat1");
}
