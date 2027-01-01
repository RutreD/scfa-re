// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
//
// On Windows a link of the game takes what ThinLTO compiled before from the shared cache (cmake/ScfaLinkCache.cmake):
// in the builds of the launch commands and in no build for others, bounded in size, and never in the way of a build.
#include "Rules.h"

namespace
{
  using namespace rules;

  constexpr const char* kCache = "cmake/ScfaLinkCache.cmake";
  constexpr const char* kLink = "cmake/ScfaLinkCached.cmake";

  const std::vector<Need> kNeeds{
    {"cmake/ScfaApplySettings.cmake",
     "",
     "scfa_use_linker_cache",
     {},
     "each link of the game would compile the whole engine again, also after a change of one file"},
    {kLink,
     "",
     "set",
     {"with", "/lldltocache:${SCFA_LINK_CACHE}", "/lldltocachepolicy:${policy}"},
     "on Windows the cache would not be used, or grow without a bound"},
    {kLink,
     "",
     "set",
     {"with", "-Xlinker", "--thinlto-cache-dir=${SCFA_LINK_CACHE}", "--thinlto-cache-policy=${policy}"},
     "on Linux the cache would not be used, or grow without a bound"},
    {kLink,
     "",
     "set",
     {"with", "-cache_path_lto", "${SCFA_LINK_CACHE}", "-prune_after_lto", "-max_relative_cache_size_lto"},
     "on macOS the cache would not be used, or grow without a bound"},
    {kCache,
     "scfa_use_linker_cache",
     "string",
     {"SHA256", "digest", "${CMAKE_CXX_COMPILER_VERSION}"},
     "`clean unused` could not tell the cache of an older LLVM, which nobody takes anything from any more"},
    {kCache,
     "scfa_use_linker_cache",
     "set",
     {"entry", "built/thinlto-${digest}"},
     "`clean` and `health` know only the entries of the shared cache"},
    {kCache,
     "scfa_use_linker_cache",
     "scfa_cache_use",
     {"thinlto", "${entry}"},
     "`clean unused` would delete the cache that this checkout uses"},
    {kLink,
     "",
     "set",
     {"policy", "cache_size_bytes=4g:prune_after=720h"},
     "without a bound of ours the linker lets its cache fill three quarters of the free disk"},
    {kLink,
     "",
     "set",
     {"policy", "cache_size_bytes=${SCFA_LINK_CACHE_SIZE}:prune_after=720h"},
     "SCFA_LINKER_CACHE_SIZE would change nothing, and GitHub's cache would get too large an entry"},
    {kCache,
     "scfa_use_linker_cache",
     "set",
     {"size_arg", "-DSCFA_LINK_CACHE_SIZE=${size}"},
     "the links would not get the size that SCFA_LINKER_CACHE_SIZE names"},
    {kCache,
     "scfa_use_linker_cache",
     "set",
     {"CMAKE_${language}_LINKER_LAUNCHER", "${size_arg}"},
     "the links would not get the size that SCFA_LINKER_CACHE_SIZE names"},
  };

  TEST(
    LinkerCacheRules,
    IsBoundedAndKnownToTheCommands
  )
  {
    ExpectKept([](const Texts& texts) {
      return Missing(texts, kNeeds);
    });
    ExpectEveryWordCounts(kNeeds);
  }

  // ---- Which builds use it ----

  /**
   * On in every preset of the launch commands that links with ThinLTO, off in every other.
   */
  Breaches PresetsWithTheWrongCache(
    const Texts& texts
  )
  {
    const Presets presets(texts);
    Breaches breaches;
    for (const auto& [name, preset] : presets.byName) {
      const bool on = presets.On(name, "LINKER_CACHE");
      const bool ours = presets.launch.contains(name);
      const bool thin = presets.On(name, "THINLTO");
      if (ours && thin && !on) {
        breaches.push_back(
          {kPresets,
           presets.LineOf(name),
           name + " has the linker cache off",
           "each link compiles the whole engine again, also after a change of one file",
           "Give it \"SCFA_MODE\": \"PLAY\""}
        );
      } else if (!ours && on) {
        breaches.push_back(
          {kPresets,
           presets.LineOf(name),
           name + " has the linker cache on",
           "this preset is no launch command's, so it may make a build for players, which is made of nothing but its "
           "sources",
           "Leave it off here. A build of your own takes the presets of scfa-re"}
        );
      }
    }
    return breaches;
  }

  TEST(
    LinkerCacheRules,
    IsOnInThePresetsOfTheLaunchCommandsOnly
  )
  {
    ExpectKept(PresetsWithTheWrongCache);
    const auto plant = [](const std::string& from, const std::string& to, const std::string& part) {
      ExpectFound(PresetsWithTheWrongCache, Planted(Checkout(), kModes, from, to), kPresets, part);
    };
    plant("VTABLES LINKER_CACHE)", "VTABLES)", "has the linker cache off");
    plant("VTABLES RELEASED)", "VTABLES RELEASED LINKER_CACHE)", "has the linker cache on");
  }
} // namespace
