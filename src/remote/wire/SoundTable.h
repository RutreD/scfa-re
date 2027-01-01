// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

#include "remote/wire/BitStream.h"

// Added in our engine implementation, server mode (plan WP7.2): sound parameters on the wire.
// Sim Lua makes them at run time (`Sound{Cue, Bank, LodCutoff}`), so unlike blueprints there
// is no table either side could build at load. The server interns each (bank, cue, LOD cutoff,
// RPC loop variable) on first use and sends a client the entry on the reliable stream before any
// event that names it; the client adds entries strictly in id order. The ids a client reads are
// its own (SessionTables.h) and never reused.

namespace scfa::remote::wire
{
  struct SSoundEntry
  {
    std::string bank;
    std::string cue;
    std::string lodCutoff; // the LOD cutoff variable's name, or empty
    std::string rpcLoop;   // the RPC loop variable's name (RPCSound), or empty

    [[nodiscard]] bool operator==(const SSoundEntry& other) const noexcept = default;
  };

  /**
   * The server side: interning, and the reliable-stream record for a new entry.
   */
  class CSoundTableWriter
  {
  public:
    /**
     * `entry`'s id, the next one when it is new.
     */
    [[nodiscard]] std::uint32_t Intern(const SSoundEntry& entry);
    /**
     * Writes entry `id` as `clientId` of a client's table, for `CSoundTableReader::ReadEntry`.
     */
    void WriteEntry(std::uint32_t id, std::uint32_t clientId, BitWriter& writer) const;
    [[nodiscard]] std::uint32_t Size() const noexcept
    {
      return static_cast<std::uint32_t>(mEntries.size());
    }

  private:
    std::map<std::tuple<std::string, std::string, std::string, std::string>, std::uint32_t> mIds;
    std::vector<SSoundEntry> mEntries;
  };

  /**
   * The client side: entries arrive in id order; anything else is refused.
   */
  class CSoundTableReader
  {
  public:
    static constexpr std::size_t kMaxNameBytes = 256;
    static constexpr std::uint32_t kMaxEntries = 1u << 16;

    /**
     * False (table unchanged) for a malformed record, an id out of order, or a full table.
     */
    [[nodiscard]] bool ReadEntry(BitReader& reader);
    [[nodiscard]] const SSoundEntry* Find(std::uint32_t id) const noexcept;
    [[nodiscard]] std::uint32_t Size() const noexcept
    {
      return static_cast<std::uint32_t>(mEntries.size());
    }

  private:
    std::vector<SSoundEntry> mEntries;
  };
} // namespace scfa::remote::wire
