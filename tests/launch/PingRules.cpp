// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
/**
 * A connection's guess of the round trip is never shown as a measured one (issue #1478).
 *
 * A channel starts from a guess, 100 ms, that its resends and its pace need. The panels, the players' list and the
 * server's status all showed that number as the ping. ChannelStats::RoundTrip has none until an answer came; this rule
 * holds that everybody but the channel itself asks there.
 */

#include "Rules.h"

using namespace rules;

namespace
{
  constexpr const char* kPanel = "src/remote/client/ServerLinkView.cpp";
  constexpr const char* kServer = "src/server/ServerNet.cpp";

  Breaches OnlyTheChannelReadsItsGuess(
    const Texts& texts
  )
  {
    static const std::regex kGuess(R"(\brtt(Smoothed|Min)Us\b)");
    Breaches breaches;
    for (const auto& [file, text] : texts) {
      if (std::regex_search(text, kGuess)) {
        breaches.push_back(
          {file,
           1,
           "reads rttSmoothedUs or rttMinUs of a channel",
           "before the first answer that is the channel's guess, and it is shown as a measured ping",
           "Ask ChannelStats::RoundTrip, which has nothing until then"}
        );
      }
    }
    return breaches;
  }

  const Texts& Readers()
  {
    static const Texts texts = [] {
      Texts all;
      Read(all, "src", std::regex(R"(.*\.(cpp|h|inl))"));
      std::erase_if(all, [](const auto& entry) {
        return entry.first.starts_with("src/remote/net/NetChannel.");
      });
      return all;
    }();
    return texts;
  }

  TEST(
    PingRules,
    OnlyTheChannelReadsItsGuess
  )
  {
    const Breaches breaches = OnlyTheChannelReadsItsGuess(Readers());
    EXPECT_TRUE(breaches.empty()) << Tell(breaches);
  }

  TEST(
    PingRules,
    OnlyTheChannelReadsItsGuess_FindsAReader
  )
  {
    ExpectFound(
      OnlyTheChannelReadsItsGuess,
      Planted(Readers(), kPanel, "measured->smoothedUs", "stats.rttSmoothedUs"),
      kPanel,
      "rttSmoothedUs"
    );
    ExpectFound(
      OnlyTheChannelReadsItsGuess,
      Planted(Readers(), kServer, "", "auto lowest = stats->rttMinUs;\n"),
      kServer,
      "rttSmoothedUs"
    );
  }
} // namespace
