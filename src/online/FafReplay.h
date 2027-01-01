// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation (in-game launcher plan, WP5, the launcher's replays): FAF's own replay file
// (.fafreplay), as its replay vault serves it and its client saves it. One JSON header line (uid, title, mapname,
// featured_mod, teams, game_time, launched_at, compression...), then the game's replay stream: zstd-compressed
// when the header says "compression": "zstd" (or the body starts with zstd's magic), else base64 of a 4-byte
// big-endian length followed by a zlib stream (older files). tools/replays reads
// them with this too.

#include <cstddef>
#include <expected>
#include <string>
#include <string_view>
#include <vector>

#include "online/Json.h"

namespace scfa::online
{
  struct FafReplayFile
  {
    JsonNode header;
    /**
     * The replay stream as the game writes a .SCFAReplay file.
     */
    std::string stream;
  };

  /**
   * The header of a .fafreplay file's bytes (only its first line is read); the error when it isn't one.
   */
  [[nodiscard]] std::expected<JsonNode, std::string> ReadFafReplayHeader(const std::string& raw);

  /**
   * @brief A .fafreplay file's bytes in the newer form: `header` as its first line, then `stream` packed with zstd.
   * @param header The header's members; "compression" and "version" are added here.
   */
  [[nodiscard]] std::expected<std::string, std::string> EncodeFafReplay(JsonNode header, std::string_view stream);

  /**
   * A .fafreplay file's bytes, header and replay stream; the error when it can't be read.
   */
  [[nodiscard]] std::expected<FafReplayFile, std::string> DecodeFafReplay(const std::string& raw);

  /**
   * @brief One value of the engine's Lua serialisation, as a replay's head holds its tables.
   * @param at Where it begins; behind its end afterwards.
   * @param out The value; a table's keys as text.
   * @param depth How many tables it is in.
   * @return Whether there was a whole one.
   */
  [[nodiscard]] bool ReadLuaValue(const std::string& data, std::size_t& at, JsonNode& out, int depth = 0);

  /**
   * What the head of the game's own replay stream (.SCFAReplay) says, for a list of replays.
   */
  struct GameReplaySummary
  {
    std::string version;              ///< "Supreme Commander v1.50.3841"
    std::string map;                  ///< the scenario's path, /maps/<folder>/<folder>_scenario.lua
    std::vector<std::string> mods;    ///< the sim mods' names
    std::vector<std::string> modUids; ///< their uids, as FAF's mod vault knows them (where the replay has one)
    std::vector<std::string> players; ///< the command sources: each player who recorded commands, observers too
    /**
     * The game's length in beats (10 a game second): the sum of its advance messages; -1 when not counted.
     */
    long long beats = -1;
  };

  /**
   * The summary of a replay stream's head, as VCR_SetupReplaySession reads it: the version line, "Replay v1.9", the
   * map path.
   */
  [[nodiscard]] std::expected<GameReplaySummary, std::string>
  ReadGameReplaySummary(const std::string& stream, bool countBeats = false);

  /**
   * The map folder of a map's or scenario's path (/maps/<folder>/...), or the text as it is; in lower case.
   */
  [[nodiscard]] std::string MapFolderOf(const std::string& path);

  /**
   * Base64 (RFC 4648, padding optional, line breaks ignored) to bytes; the error on any other character.
   */
  [[nodiscard]] std::expected<std::string, std::string> DecodeBase64(const std::string& text);
} // namespace scfa::online
