// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "remote/net/MeetingFiles.h"

#include <fstream>
#include <iterator>
#include <utility>

// Added in our engine implementation: see MeetingFiles.h.

namespace scfa::remote::net
{
  namespace
  {
    constexpr std::string_view kEnd = "end";

    /**
     * The lines before the "end" line; none when there is no such line.
     */
    [[nodiscard]] std::optional<std::vector<std::string_view>> WholeLines(
      std::string_view text
    )
    {
      std::vector<std::string_view> lines;
      while (!text.empty()) {
        const std::size_t newline = text.find('\n');
        if (newline == std::string_view::npos) {
          return std::nullopt; // cut short
        }
        const std::string_view line = text.substr(0, newline);
        if (line == kEnd) {
          return lines;
        }
        lines.push_back(line);
        text.remove_prefix(newline + 1u);
      }
      return std::nullopt;
    }

    /**
     * "word rest" split at its first space; the rest is empty without one.
     */
    [[nodiscard]] std::pair<std::string_view, std::string_view> SplitWord(
      const std::string_view line
    )
    {
      const std::size_t space = line.find(' ');
      if (space == std::string_view::npos) {
        return {line, {}};
      }
      return {line.substr(0, space), line.substr(space + 1u)};
    }
  } // namespace

  std::string WriteMeetingAsk(
    const SMeetingAsk& ask
  )
  {
    std::string out;
    for (const SEndpoint& server : ask.stunServers) {
      out += "stun " + server.Text() + "\n";
    }
    for (const SEndpoint& player : ask.players) {
      out += "player " + player.Text() + "\n";
    }
    return out + "end\n";
  }

  std::optional<SMeetingAsk> ReadMeetingAsk(
    const std::string_view text
  )
  {
    const auto lines = WholeLines(text);
    if (!lines) {
      return std::nullopt;
    }
    SMeetingAsk ask;
    for (const std::string_view line : *lines) {
      const auto [kind, address] = SplitWord(line);
      SEndpoint at;
      if (!ParseEndpoint(address, at)) {
        continue;
      }
      if (kind == "stun") {
        ask.stunServers.push_back(at);
      } else if (kind == "player") {
        ask.players.push_back(at);
      }
    }
    return ask;
  }

  std::string WriteMeetingOutside(
    const std::vector<CStunProbe::SAnswer>& answers
  )
  {
    std::string out;
    for (const CStunProbe::SAnswer& answer : answers) {
      out += answer.server.Text() + " " + answer.outside.Text() + "\n";
    }
    return out + "end\n";
  }

  std::optional<std::vector<CStunProbe::SAnswer>> ReadMeetingOutside(
    const std::string_view text
  )
  {
    const auto lines = WholeLines(text);
    if (!lines) {
      return std::nullopt;
    }
    std::vector<CStunProbe::SAnswer> answers;
    for (const std::string_view line : *lines) {
      const auto [server, outside] = SplitWord(line);
      CStunProbe::SAnswer answer;
      if (ParseEndpoint(server, answer.server) && ParseEndpoint(outside, answer.outside)) {
        answers.push_back(answer);
      }
    }
    return answers;
  }

  CMeetingFolder::CMeetingFolder(
    std::filesystem::path folder
  )
    : mFolder(std::move(folder))
  {}

  void CMeetingFolder::Tick(
    const std::uint64_t nowUs,
    CServerLinks& links
  )
  {
    if (nowUs < mNextUs) {
      return;
    }
    mNextUs = nowUs + kEveryUs;
    {
      std::ifstream file(mFolder / kMeetingAskFile, std::ios::binary);
      std::string text{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
      if (text != mAsk) {
        if (const auto ask = ReadMeetingAsk(text)) {
          links.SetStunServers(ask->stunServers);
          links.SetComingPlayers(ask->players);
          mAsk = std::move(text);
        }
      }
    }
    if (std::string text = WriteMeetingOutside(links.OutsideAddresses()); text != mOutside) {
      std::ofstream file(mFolder / kMeetingOutsideFile, std::ios::binary | std::ios::trunc);
      file << text;
      file.close();
      if (file) {
        mOutside = std::move(text);
      }
    }
  }
} // namespace scfa::remote::net
