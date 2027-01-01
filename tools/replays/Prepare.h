// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Engine addition: https://github.com/Draiget/scfa-re/issues/908

#include "Corpus.h"
#include "Faf.h"

#include <optional>
#include <string>

namespace scfa::replays
{
  /**
   * The folders of a job. The caches need not have everything: what they lack is fetched into <work>.
   */
  struct Places
  {
    fs::path pack;    ///< the game's files, with bin/init_ci.lua
    fs::path replays; ///< the cached recordings
    fs::path maps;
    fs::path m28; ///< the cached versions of M28AI
    fs::path work;
    long long gameVersion = 0;
  };

  /**
   * A replay that headless can play now.
   */
  struct Prepared
  {
    long long id = 0;
    Recorded recorded;
    fs::path run;  ///< its own folder: the recording, its maps and mods, its preferences
    fs::path scfa; ///< the recording as headless reads it
    fs::path init;
    std::optional<fs::path> map; ///< where the map came from
    bool downloaded = false;     ///< the cache had no whole recording
  };

  class Preparer
  {
  public:
    Preparer(Places places, Faf& faf);
    virtual ~Preparer() = default;

    /**
     * Makes the replay ready, or says in `recorded.refused` alone why it can never be played.
     */
    [[nodiscard]] Prepared Prepare(long long id);
    /**
     * Removes what Prepare made.
     */
    void Forget(const Prepared& prepared) const;

    /**
     * Writes init_<name>.lua for a game with these folders of maps and mods, and of preferences. It is in the pack, as
     * an init file finds the game's files from its own folder.
     */
    [[nodiscard]] fs::path WriteInit(const std::string& name, const fs::path& vault, const fs::path& prefs) const;
    [[nodiscard]] const std::string& Init() const
    {
      return init_;
    }

    /**
     * The map's folder in a cache, or fetched; nothing when the pack has it.
     */
    [[nodiscard]] virtual std::optional<fs::path> MapFolder(const std::string& folder);
    [[nodiscard]] std::optional<fs::path> PackedMap(const std::string& folder) const;

  private:
    [[nodiscard]] Recorded Look(long long id, bool& downloaded);
    [[nodiscard]] fs::path M28Folder(long long version);

    Places places_;
    Faf& faf_;
    std::string init_;
  };

  /**
   * What the lobby of a game leaves in Game.prefs.
   */
  [[nodiscard]] std::string PrefsFor(const std::string& map, bool matchmaker);
} // namespace scfa::replays
