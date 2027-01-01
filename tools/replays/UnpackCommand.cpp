// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later

// Engine addition: https://github.com/Draiget/scfa-re/issues/940
#include "Commands.h"
#include "Files.h"
#include "Options.h"
#include "Recording.h"
#include "Text.h"

#include <array>
#include <format>
#include <string>
#include <utility>

namespace scfa::replays
{
  int UnpackCommand(
    const Words& words
  )
  {
    constexpr auto kWord = Option::Takes::Word;
    constexpr std::array kOptions = {
      Option{"--replay", kWord, true, "the recording as FAF hands it out"},
      Option{"--out", kWord, true, "the file for the original game (.scfareplay)"},
      Option{"--as-version", kWord, false, "the game version to name in it: the game loads only those of its own"},
      Option{"--map-from", kWord, false, "a map's folder in it"},
      Option{"--map-to", kWord, false, "another in its place, with a name of the same length"},
    };
    const Options options(
      "unpack",
      "Unpacks a recording for the original game, which can't read FAF's files; ours plays both. With another version "
      "or map the game differs from the recording: good for looking at its speed, not for comparing.",
      kOptions,
      words
    );
    if (options.Has("--map-from") != options.Has("--map-to")) {
      options.Refuse("--map-from and --map-to go together");
    }
    std::string stream = StreamOf(Load(PathOf(options.Get("--replay"))));
    if (options.Has("--as-version")) {
      stream = AsVersion(std::move(stream), options.Get("--as-version"));
    }
    if (options.Has("--map-from")) {
      stream = OnMap(std::move(stream), options.Get("--map-from"), options.Get("--map-to"));
    }
    const Head head = ReadHead(stream);
    Save(PathOf(options.Get("--out")), stream);
    Say(std::format("{}: {}, {}, {} bytes", options.Get("--out"), head.version, head.scenario, stream.size()));
    return 0;
  }
} // namespace scfa::replays
