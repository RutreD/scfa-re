// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "headless/ReplayFile.h"

#include "online/FafReplay.h"
#include "update/Utf8Path.h"

#include <algorithm>
#include <fstream>
#include <iterator>
#include <utility>

namespace scfa::headless
{
  bool IsFafReplay(
    const std::string_view path
  )
  {
    constexpr std::string_view kExtension = ".fafreplay";
    if (path.size() < kExtension.size()) {
      return false;
    }
    return std::ranges::equal(
      path.substr(path.size() - kExtension.size()), kExtension, [](char mine, const char wanted) {
      return (mine >= 'A' && mine <= 'Z' ? static_cast<char>(mine - 'A' + 'a') : mine) == wanted;
    }
    );
  }

  std::expected<std::string, std::string> UnpackFafReplay(
    const std::string& path
  )
  {
    std::ifstream file(moho::PathFromUtf8(path), std::ios::binary);
    if (!file) {
      return std::unexpected("cannot open " + path);
    }
    const std::string packed{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
    auto replay = online::DecodeFafReplay(packed);
    if (!replay) {
      return std::unexpected("cannot read " + path + ": " + replay.error());
    }
    return std::move(replay->stream);
  }
} // namespace scfa::headless
