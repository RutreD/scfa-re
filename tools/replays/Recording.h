// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Engine addition: https://github.com/Draiget/scfa-re/issues/908

#include "Text.h"

#include <cstddef>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace scfa::replays
{
  // A recorded game: the stream that the game itself writes (.scfareplay). The functions throw Failure for one that
  // can't be read.

  /**
   * The stream in the bytes of a recording: of FAF's packed file, or as the game wrote it.
   */
  [[nodiscard]] std::string StreamOf(std::string bytes);
  /**
   * The recording with another game version in its first line, `3841`: the original game loads only those of its own.
   */
  [[nodiscard]] std::string AsVersion(std::string stream, std::string_view version);
  /**
   * The recording with the map folder <to> wherever it names <from>. Both are of one length, as each text and table in
   * it says its own.
   */
  [[nodiscard]] std::string OnMap(std::string stream, std::string_view from, std::string_view to);

  struct SimMod
  {
    std::string name;
    std::optional<double> version;
  };

  struct Head
  {
    std::string version;            ///< "Supreme Commander v1.50.3841"
    std::string scenario;           ///< the path that the game loaded
    std::optional<std::string> map; ///< its folder in lower case
    std::vector<SimMod> mods;
    /**
     * Whether the matchmaker started the game. Its lobby alone sets the option Divisions; the custom one never does.
     */
    bool matchmaker = false;
    /**
     * What the sim-speed model sorts games by: unit cap, map size, armies and those of an AI, without civilians.
     */
    JsonNode game;
  };

  [[nodiscard]] Head ReadHead(const std::string& stream);

  /**
   * Who recorded the game, its armies' tables (null where one can't be read), and where the commands begin.
   */
  struct Start
  {
    Words clients; ///< as the game wrote them, a byte for each letter
    std::vector<JsonNode> armies;
    std::size_t commands = 0;
  };

  [[nodiscard]] Start ReadStart(const std::string& stream);

  /**
   * The length in beats, ten a second.
   */
  [[nodiscard]] long long BeatsOf(const std::string& stream);

  /**
   * What the players recorded for each beat: each checksum, and who had it.
   */
  using Checksums = std::map<long long, std::vector<std::pair<std::string, Words>>>;
  [[nodiscard]] Checksums ChecksumsOf(const std::string& stream);

  /**
   * The first <beats> beats of the game: whole messages up to the one that brings it there.
   */
  [[nodiscard]] std::string CutAt(const std::string& stream, long long beats);

  /**
   * Whether a difference at <beat> is one of the live game and not ours: there the players had recorded different
   * checksums and the sim's is one of them, so it played as a real client did and no build can match both. The sim's
   * side may be the smaller one, as a player who leaves can split the rest. Whoever differs is not compared again.
   * The sim's side still is.
   */
  [[nodiscard]] bool
  LiveGameSplit(const Checksums& recorded, long long beat, const std::string& sim, const std::string& theirs);
} // namespace scfa::replays
