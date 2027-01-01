// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later

// Engine addition: https://github.com/Draiget/scfa-re/issues/940
#include "Probe.h"

#include "Commands.h"
#include "Options.h"
#include "headless/SimProbeReplay.h"

#include <array>
#include <format>
#include <string>

namespace scfa::replays
{
  void MakeProbe(
    const fs::path& recording,
    const fs::path& vault,
    const fs::path& stock
  )
  {
    // Not named scfa_probe as in the game's files: a Windows build has those at /scfa, and would run the script twice.
    constexpr std::string_view kFolder = "maps/simprobe";
    const fs::path map = vault / PathOf(kFolder);
    const fs::path scripts = InCheckout("data/scfa/maps/scfa_probe");
    for (const std::string& name : NamesIn(scripts)) {
      if (name.ends_with(".lua")) {
        Save(map / PathOf(name), Load(scripts / PathOf(name)));
      }
    }
    // A folder of a vault is taken only with a map and a save of its own name.
    constexpr std::array<std::pair<std::string_view, std::string_view>, 2> kStock = {
      {{"SCMP_028.scmap", "scfa_probe.scmap"}, {"SCMP_028_save.lua", "scfa_probe_save.lua"}}
    };
    for (const auto& [from, to] : kStock) {
      const std::optional<fs::path> file = FindIn(stock, from);
      if (!file) {
        throw Failure(std::format("{} has no {}", TextOf(stock), from));
      }
      Save(map / PathOf(to), Load(*file));
    }
    Save(recording, headless::PROBE_Replay(std::format("/{}", kFolder)));
  }

  int ProbeCommand(
    const Words& words
  )
  {
    constexpr auto kWord = Option::Takes::Word;
    constexpr std::array kOptions = {
      Option{"--out", kWord, true, "the recording to write (.scfareplay)"},
      Option{"--vault", kWord, true, "the folder of maps and mods that gets the probe's map"},
      Option{"--stock", kWord, true, "the folder of the game's map SCMP_028"},
    };
    const Options options(
      "probe",
      "Writes the recording that measures how fast a computer simulates, and its map, to play them with headless: "
      "tools/simspeed/README.md. `shard --load-trace` does it by itself.",
      kOptions,
      words
    );
    const fs::path out = PathOf(options.Get("--out"));
    MakeProbe(out, PathOf(options.Get("--vault")), PathOf(options.Get("--stock")));
    Say(std::format("{}: {} beats", TextOf(out), headless::PROBE_ReplayBeats()));
    return 0;
  }
} // namespace scfa::replays
