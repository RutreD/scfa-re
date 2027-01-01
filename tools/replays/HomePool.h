// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Engine addition: https://github.com/Draiget/scfa-re/issues/908

#include "Faf.h"
#include "Home.h"

#include <functional>
#include <string>

namespace scfa::replays
{
  /**
   * What fills the pool of the runner at home. It writes in fetch.json how far it is, for the console.
   */
  class Filler
  {
  public:
    using Tell = std::function<void(const std::string& line)>;

    Filler(Home& home, Faf& faf, Tell tell);

    /**
     * Looks at the .fafreplay that is in the pool already, and brings its map and its mod.
     */
    Pooled Prepare(long long id);
    /**
     * Takes the recordings of a folder that the pool doesn't have.
     */
    void Import(const fs::path& folder);
    /**
     * Tries those again that a download failed for.
     */
    void Retry();
    /**
     * Looks at recordings of the vault by chance until <count> more can be played, or <stop> says so.
     */
    void Fetch(long long count, const std::function<bool()>& stop);

  private:
    [[nodiscard]] bool HasMap(const std::string& folder) const;
    void BringMap(const std::string& folder);
    void BringM28(long long version);
    /**
     * Unpacks a zip of the cache, which is fetched when it isn't there. A damaged one is removed.
     */
    void Unpacked(
      const std::string& name,
      const std::function<void(const fs::path& to)>& bring,
      const std::function<void(const fs::path& zip)>& unpack
    );
    void Show(const std::string& phase, const std::string& file = "", const fs::path& part = {});
    void Came(const std::string& text);

    Home& home_;
    Faf& faf_;
    Tell tell_;
    HomeConfig config_;
    JsonNode shown_; ///< fetch.json, while Fetch runs
  };

  /**
   * The folder of M28AI <version> in the runner's own folder.
   */
  [[nodiscard]] std::optional<fs::path> M28At(const Home& home, long long version);
} // namespace scfa::replays
