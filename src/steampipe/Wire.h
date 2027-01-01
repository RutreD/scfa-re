// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation (issue #1355): what Steam's servers speak, for the download of Forged Alliance's
// files with the player's own Steam account (SteamGame.h): protocol buffer fields, the packets of a connection, and
// the KeyValues text of an app's information. Everything read here comes from the network, so nothing trusts a length.

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace scfa::steam
{
  /**
   * A protocol buffer message being written.
   */
  class ProtoWriter
  {
  public:
    ProtoWriter& Number(std::uint32_t field, std::uint64_t value);
    ProtoWriter& Fixed32(std::uint32_t field, std::uint32_t value);
    ProtoWriter& Fixed64(std::uint32_t field, std::uint64_t value);
    ProtoWriter& Bytes(std::uint32_t field, std::string_view value);

    [[nodiscard]] const std::string& Text() const
    {
      return mText;
    }

  private:
    void Varint(std::uint64_t value);

    std::string mText;
  };

  /**
   * One field of a message: `number` for a varint or fixed one, `bytes` (into the message) for the others.
   */
  struct ProtoField
  {
    std::uint32_t field = 0;
    std::uint64_t number = 0;
    std::string_view bytes;
  };

  /**
   * Reads a message field by field; it ends at the message's end or at the first byte that makes no sense.
   */
  class ProtoReader
  {
  public:
    explicit ProtoReader(
      const std::string_view message
    )
      : mRest(message)
    {}

    [[nodiscard]] bool Next(ProtoField& field);
    /**
     * Whether the reading stopped at something that is no message.
     */
    [[nodiscard]] bool Broken() const
    {
      return mBroken;
    }

  private:
    [[nodiscard]] bool Varint(std::uint64_t& value);
    [[nodiscard]] bool Fixed(std::size_t size, std::uint64_t& value);

    std::string_view mRest;
    bool mBroken = false;
  };

  /**
   * One message of a connection to Steam.
   */
  struct Packet
  {
    std::uint32_t kind = 0;
    std::uint64_t steamId = 0;
    std::int32_t session = 0;
    std::uint64_t job = 0;     ///< the sender's own job; 0: none
    std::uint64_t answers = 0; ///< the job this one answers; 0: none
    std::int32_t result = 1;   ///< the header's result; 1 is success
    std::string method;        ///< a service call's name
    std::string body;
  };

  [[nodiscard]] std::string EncodePacket(const Packet& packet);
  /**
   * Appends the packets in one message from Steam to `out`, those bundled in one too. Messages of the old format
   * without a protocol buffer are left out. False when the message is damaged.
   */
  [[nodiscard]] bool DecodePackets(std::string_view message, std::vector<Packet>& out);

  /**
   * A value or a block of Valve's KeyValues text.
   */
  struct KeyValues
  {
    std::string key;
    std::string value;
    std::vector<KeyValues> blocks;

    /**
     * The entry `name` of this block, or null.
     */
    [[nodiscard]] const KeyValues* Find(std::string_view name) const;
    /**
     * The value of the entry `name`, empty without it.
     */
    [[nodiscard]] std::string Value(std::string_view name) const;
  };

  /**
   * `text`'s entries as the blocks of an unnamed one; nothing for text that isn't KeyValues.
   */
  [[nodiscard]] std::optional<KeyValues> ParseKeyValues(std::string_view text);

  /**
   * `gzip` unpacked, or nothing when it is damaged or holds more than `most` bytes.
   */
  [[nodiscard]] std::optional<std::string> Gunzip(std::string_view gzip, std::size_t most);
} // namespace scfa::steam
