// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Made-up recordings, and a stand-in for FAF's servers, for the tests of tools/replays.

// Engine addition: https://github.com/Draiget/scfa-re/issues/908
#include "tools/replays/Faf.h"

#include "zlib.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <deque>
#include <format>
#include <map>
#include <optional>
#include <string>
#include <string_view>

namespace scfa::replays::fakes
{
  inline std::string Low(
    std::uint32_t value,
    int bytes = 4
  )
  {
    std::string text;
    for (int n = 0; n < bytes; ++n) {
      text += static_cast<char>(value >> (8 * n));
    }
    return text;
  }

  /**
   * A string of a table that the game wrote.
   */
  inline std::string Told(
    const std::string& text
  )
  {
    return '\1' + text + '\0';
  }

  inline std::string Number(
    float value
  )
  {
    std::string text(5, '\0');
    std::memcpy(text.data() + 1, &value, 4);
    return text;
  }

  inline std::string Table(
    const std::string& content
  )
  {
    return '\4' + content + '\5';
  }

  inline std::string Sized(
    const std::string& table
  )
  {
    return Low(static_cast<std::uint32_t>(table.size())) + table;
  }

  inline std::string Message(
    int kind,
    const std::string& body
  )
  {
    return static_cast<char>(kind) + Low(static_cast<std::uint32_t>(body.size() + 3), 2) + body;
  }

  inline std::string Beats(
    std::uint32_t count
  )
  {
    return Message(0, Low(count));
  }

  /**
   * The player <source> had the checksum of 32 times <digit> at <beat>.
   */
  inline std::string Checksum(
    int source,
    char digit,
    std::uint32_t beat
  )
  {
    const int half = std::stoi(std::string(1, digit), nullptr, 16);
    return Message(1, std::string(1, static_cast<char>(source))) +
      Message(3, std::string(16, static_cast<char>(half * 17)) + Low(beat));
  }

  /**
   * The stream of a game of Somebody and Other on a_map: 1000 beats, or these messages.
   */
  inline std::string Stream(
    const std::string& messages = Beats(1000),
    const std::string& mods = "",
    const std::string& options = ""
  )
  {
    using std::string_literals::operator""s;
    const std::string army = Table(Told("Human") + "\3\1"s);
    return "Supreme Commander v1.50.3841\0\r\n\0Replay v1.9\r\n/maps/A_Map/a_map_scenario.lua\0\r\n\x1a\0"s +
      Sized(Table(mods)) + Sized(Table(Told("Options") + Table(options))) + "\2Somebody\0"s + Low(0) + "Other\0"s +
      Low(0) + "\0\2"s + Sized(army) + "\0\xff"s + Sized(army) + "\1\xff"s + Low(7) + messages;
  }

  inline std::string Base64(
    const std::string& bytes
  )
  {
    constexpr std::string_view kLetters = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string text;
    for (std::size_t at = 0; at < bytes.size(); at += 3) {
      std::uint32_t three = 0;
      for (std::size_t n = 0; n < 3; ++n) {
        three = three << 8 | (at + n < bytes.size() ? static_cast<unsigned char>(bytes[at + n]) : 0);
      }
      for (std::size_t n = 0; n < 4; ++n) {
        text += at + n <= bytes.size() ? kLetters[three >> (18 - 6 * n) & 63] : '=';
      }
    }
    return text;
  }

  /**
   * The file that FAF hands out.
   */
  inline std::string Recording(
    const std::string& stream = Stream(),
    const std::string& mod = "faf",
    const std::string& more = ""
  )
  {
    uLongf size = compressBound(static_cast<uLong>(stream.size()));
    std::string packed(size, '\0');
    compress(
      reinterpret_cast<Bytef*>(packed.data()), // zlib has unsigned bytes
      &size,
      reinterpret_cast<const Bytef*>(stream.data()),
      static_cast<uLong>(stream.size())
    );
    packed.resize(size);
    std::string length = Low(static_cast<std::uint32_t>(stream.size()));
    std::ranges::reverse(length);
    return std::format("{{\"featured_mod\": \"{}\", \"num_players\": 2{}}}\n", mod, more) + Base64(length + packed);
  }

  /**
   * Hands out made-up files in FAF's place.
   */
  class StandInFaf : public Faf
  {
  public:
    StandInFaf()
      : Faf(0)
    {}

    /**
     * By the end of the address: what comes at each request, the last again and again. Nothing breaks the connection.
     */
    std::map<std::string, std::deque<std::optional<std::string>>> answers;

  protected:
    int Ask(
      const std::string& url,
      const Words&,
      const fs::path& to,
      std::string& why
    ) override
    {
      const auto found = answers.find(url.substr(url.rfind('/') + 1));
      if (found == answers.end()) {
        return 404;
      }
      auto& all = found->second;
      const std::optional<std::string> answer = all.front();
      if (all.size() > 1) {
        all.pop_front();
      }
      if (!answer) {
        why = "the connection broke";
        return 0;
      }
      Save(to, *answer);
      return 200;
    }
  };
} // namespace scfa::replays::fakes
