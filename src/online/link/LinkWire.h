// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Launcher link framing between the game and the in-game launcher (tools/gpgnet/codec.go,
// moho::CLauncherLink), little endian:
//
//   message := string(command) int32(argCount) arg*
//   string  := int32(length) bytes
//   arg     := 0x00 int32 | 0x01 string | 0x02 string (binary data)
//
// Added in our engine implementation.

#include <cstdint>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace scfa::online::link
{
  struct LinkArg
  {
    enum class Kind : std::uint8_t
    {
      Int = 0,
      String = 1,
      Data = 2
    };
    Kind kind = Kind::Int;
    std::int32_t number = 0;
    std::string text;

    static LinkArg Int(
      const std::int32_t v
    )
    {
      LinkArg a;
      a.kind = Kind::Int;
      a.number = v;
      return a;
    }
    static LinkArg Str(
      std::string s
    )
    {
      LinkArg a;
      a.kind = Kind::String;
      a.text = std::move(s);
      return a;
    }
  };

  struct LinkMessage
  {
    std::string command;
    std::vector<LinkArg> args;
  };

  std::string EncodeLink(const LinkMessage& m);

  /**
   * Incremental decoder for a TCP stream.
   */
  class LinkDecoder
  {
  public:
    void Feed(
      const char* data,
      std::size_t size
    )
    {
      mBuffer.append(data, size);
    }
    /**
     * The next complete message, nullopt when more bytes are needed. Sets
     * *bad on a malformed stream.
     */
    std::optional<LinkMessage> Next(bool* bad);

  private:
    std::string mBuffer;
  };

  std::string DescribeLink(const LinkMessage& m);
} // namespace scfa::online::link
