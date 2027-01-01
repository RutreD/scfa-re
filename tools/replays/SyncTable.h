// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Engine addition: https://github.com/Draiget/scfa-re/issues/940

#include "Files.h"

#include "lua/LuaBytes.h"

#include <cstddef>
#include <cstdint>
#include <fstream>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace scfa::replays
{
  /**
   * One value of the `Sync` table of a beat. A table's keys and values stand behind it, in turn.
   */
  struct SyncValue
  {
    std::uint8_t tag = lua_bytes::kTagNil;
    bool boolean = false;
    float number = 0;
    std::uint32_t end = 0;      ///< the place behind the last value in it
    std::string_view text = ""; ///< of a string
    std::uint64_t digest = 0;   ///< the same for two values that mean the same to a player
  };

  /**
   * The digest of a table made of some of another's entries. The order in which a list was written means nothing, and
   * so do its numbers: what the server leaves out moves the rest up.
   */
  class EntrySum
  {
  public:
    void Add(const SyncValue& key, const SyncValue& value);
    [[nodiscard]] std::uint64_t Digest() const;
    [[nodiscard]] bool Empty() const
    {
      return count_ == 0;
    }

  private:
    std::uint64_t pairs_ = 0;
    std::uint64_t values_ = 0;
    std::uint32_t count_ = 0;
    bool list_ = true;
  };

  /**
   * The `Sync` table of one beat, as `LuaObject::ToByteStream` wrote it. It is used again for each beat, so that
   * reading a whole game takes no memory for each value.
   */
  class SyncTable
  {
  public:
    /**
     * @brief Reads <bytes>, which must live as long as the values are looked at. None at all are an empty table.
     *
     * Failure says at which byte something is wrong.
     */
    void Read(std::string_view bytes);

    /**
     * The place of the value that the table has for the key <name>; nothing when it has none.
     */
    [[nodiscard]] std::optional<std::uint32_t> Find(std::string_view name) const;
    /**
     * The keys of the table that are text, sorted, each with the place of its value.
     */
    [[nodiscard]] const std::vector<std::pair<std::string_view, std::uint32_t>>& Fields() const
    {
      return fields_;
    }
    [[nodiscard]] const SyncValue& At(
      std::uint32_t place
    ) const
    {
      return values_[place];
    }

    /**
     * Calls <each>(place of the key, place of its value) for each entry of the table at <place>.
     */
    template <class Each>
    void ForEach(
      std::uint32_t place,
      Each&& each
    ) const
    {
      for (std::uint32_t at = place + 1; at < values_[place].end;) {
        const std::uint32_t value = values_[at].end;
        each(at, value);
        at = values_[value].end;
      }
    }
    /**
     * Whether nothing stands at <place>: nil or an empty table, which are the same to a player.
     */
    [[nodiscard]] bool Nothing(std::optional<std::uint32_t> place) const;
    /**
     * The value as Lua would write it, cut off behind <length> characters.
     */
    [[nodiscard]] std::string Written(std::optional<std::uint32_t> place, std::size_t length) const;

  private:
    /**
     * A table that is being read.
     */
    struct OpenTable
    {
      std::uint32_t place = 0;
      std::optional<std::uint32_t> key; ///< the place of a key whose value comes next
      EntrySum sum;
    };

    /**
     * Reads one value with all that is in it. No call for each table in another: Lua writes a thousand of them.
     */
    void ReadValues(std::string_view bytes, std::size_t& at);
    void Write(std::uint32_t place, std::size_t length, std::string& out) const;

    std::vector<SyncValue> values_;
    std::vector<OpenTable> open_;
    std::vector<std::pair<std::string_view, std::uint32_t>> fields_;
  };

  /**
   * The file that headless writes with --sync-dump and --lua-routing-dump: the number of a beat and the size of its
   * table, both of 32 bits, then the table. One beat of it is in memory at a time.
   */
  class SyncDump
  {
  public:
    explicit SyncDump(const fs::path& path);

    /**
     * Goes to the next beat; false behind the last. Failure for a file that is cut off or whose beats go back.
     */
    [[nodiscard]] bool Next();
    /**
     * Goes on until a beat that is <beat> or later; false when there is none.
     */
    [[nodiscard]] bool Reach(long long beat);

    [[nodiscard]] long long Beat() const
    {
      return beat_;
    }
    /**
     * How many beats were gone to.
     */
    [[nodiscard]] long long Beats() const
    {
      return beats_;
    }
    /**
     * Whether the beat has bytes at all.
     */
    [[nodiscard]] bool Wrote() const
    {
      return !bytes_.empty();
    }
    /**
     * The table of the beat, read when it is first asked for.
     */
    [[nodiscard]] const SyncTable& Table();

  private:
    [[noreturn]] void Fail(const std::string& why) const;

    std::string name_;
    std::ifstream file_;
    std::uint64_t left_ = 0;
    long long beat_ = -1;
    long long beats_ = 0;
    std::string bytes_;
    SyncTable table_;
    bool read_ = false;
  };
} // namespace scfa::replays
