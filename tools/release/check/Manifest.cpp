// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "Manifest.h"

#include "JsonText.h"

#include <algorithm>
#include <array>
#include <regex>
#include <sstream>

namespace scfa::release::manifest
{
  namespace
  {
    using online::JsonNode;
    using Members = std::vector<std::pair<std::string, JsonNode>>;

    constexpr std::string_view kNightly = "-nightly";
    constexpr std::string_view kFafDevelop = "faf-develop";
    constexpr std::string_view kPackage = "scfa-engine-";

    struct Kind
    {
      std::string_view end; ///< of the file's name
      std::string_view system;
    };

    /**
     * The updater takes the package of its own system. The Android app is installed whole by the phone and the Mac app
     * by the player, so no updater unpacks those two. A package for newer processors ends otherwise and is none of
     * them.
     */
    constexpr std::array<Kind, 5> kPackages{{
      {"-x64.zip", "windows-x64"},
      {"-x86.zip", "windows-x86"},
      {"-linux-x64.tar.gz", "linux-x64"},
      {"-android-arm64.apk", "android-arm64"},
      {"-macos-arm64.zip", "macos-arm64"},
    }};
    constexpr std::array<Kind, 2> kSetups{{
      {"scfa-re-setup.exe", "windows"},
      {"scfa-re-setup-linux", "linux"},
    }};

    JsonNode Number(
      std::uint64_t number
    )
    {
      return online::JsonDigits(std::to_string(number));
    }

    std::string ChannelOf(
      const Release& release
    )
    {
      if (release.tag.contains(kNightly)) {
        if (!release.mark.empty()) {
          throw Failure(std::format("{} is a nightly; only a release can be marked '{}'", release.tag, release.mark));
        }
        return "nightly";
      }
      if (!release.mark.empty() && release.mark != kFafDevelop) {
        throw Failure(std::format("unknown channel '{}' (known: {})", release.mark, kFafDevelop));
      }
      return release.mark.empty() ? "release" : release.mark;
    }

    JsonNode FileOf(
      const Release& release,
      const std::string& name,
      const std::string& digest
    )
    {
      Members file{{"sha256", online::JsonString(digest)}};
      if (const auto size = release.sizes.find(name); size != release.sizes.end()) {
        file.emplace_back("size", Number(size->second));
      }
      for (const Kind& package : kPackages) {
        if (
          name.starts_with(kPackage) && name.ends_with(package.end) &&
          name.size() > kPackage.size() + package.end.size()
        ) {
          file.emplace_back("package", online::JsonString(std::string(package.system)));
        }
      }
      for (const Kind& setup : kSetups) {
        if (name == setup.end) {
          file.emplace_back("setup", online::JsonString(std::string(setup.system)));
        }
      }
      return online::JsonObject(std::move(file));
    }

    /**
     * The version of FAF's game that the report's replays are of, "" without.
     */
    std::string TestedVersion(
      const Release& release
    )
    {
      const JsonNode* const settings = release.report ? release.report->Get("settings") : nullptr;
      const std::string version = settings != nullptr ? settings->String("game_version") : "";
      return version.find_first_not_of("0123456789") == std::string::npos ? version : "";
    }

    std::string Listed(
      const std::vector<int>& numbers
    )
    {
      std::string text;
      for (const int number : numbers) {
        text += (text.empty() ? "" : ", ") + std::to_string(number);
      }
      return text.empty() ? "none" : text;
    }
  } // namespace

  std::map<std::string, std::string> DigestsIn(
    const std::string& sums
  )
  {
    static const std::regex form("[0-9a-f]{64}");
    std::map<std::string, std::string> digests;
    std::istringstream lines(sums);
    for (std::string line; std::getline(lines, line);) {
      std::istringstream words(line);
      std::string digest;
      std::string name;
      std::string more;
      if (words >> digest >> name && !(words >> more) && std::regex_match(digest, form)) {
        digests[name.substr(std::min(name.find_first_not_of('*'), name.size()))] =
          digest; // sha256sum marks a file read as bytes
      }
    }
    return digests;
  }

  void ReadRange(
    const std::string& header,
    Release& release
  )
  {
    const auto read = [&](const std::string& name) {
      const std::regex form("#define\\s+" + name + "\\s+(\\d+)\\s*");
      std::istringstream lines(header);
      std::smatch match;
      for (std::string line; std::getline(lines, line);) {
        if (std::regex_match(line, match, form)) {
          return std::stoi(match[1]);
        }
      }
      throw Failure(std::format("src/moho/sim/FafGameVersionNumber.h has no '#define {} <number>'", name));
    };
    release.oldest = read("SCFA_FAF_GAME_VERSION_OLDEST");
    release.latest = read("SCFA_FAF_GAME_VERSION_LATEST");
  }

  Words Unproved(
    const Words& names
  )
  {
    Words found;
    for (const std::string& name : names) {
      std::string own = name.substr(name.find_last_of("/\\") + 1);
      if (own.contains("-unproved")) {
        found.push_back(std::move(own));
      }
    }
    std::ranges::sort(found);
    return found;
  }

  std::string Write(
    const Release& release
  )
  {
    Words names;
    Members files;
    for (const auto& [name, digest] : release.digests) {
      names.push_back(name);
      files.emplace_back(name, FileOf(release, name, digest));
    }
    if (const Words unproved = Unproved(names); !unproved.empty()) {
      throw Failure(unproved.front() + " may not be published: nobody has played the recorded games with it");
    }

    std::vector<JsonNode> compared;
    for (const int version : release.compared) {
      compared.push_back(Number(static_cast<std::uint64_t>(version)));
    }
    std::vector<JsonNode> tested;
    Members parity;
    if (const std::string version = TestedVersion(release); !version.empty()) {
      const JsonNode* const counts = release.report->Get("counts");
      const JsonNode* const failures = release.report->Get("regressions");
      tested.push_back(online::JsonDigits(version));
      parity.emplace_back(
        version,
        online::JsonObject({
          {"run", online::JsonString(release.run)},
          {"counts", counts != nullptr ? *counts : online::JsonObject({})},
          {"new_failures", failures != nullptr ? *failures : online::JsonArray({})},
        })
      );
    }
    const JsonNode list = online::JsonObject({
      {"schema", Number(1)},
      {"tag", online::JsonString(release.tag)},
      {"commit", online::JsonString(release.commit)},
      {"channel", online::JsonString(ChannelOf(release))},
      {"written", online::JsonString(release.written)},
      {"faf_game_versions",
       online::JsonObject({
         {"tested", online::JsonArray(std::move(tested))},           // what this release's own replay checks played,
         {"parity", online::JsonObject(std::move(parity))},          // and what came out
         {"replay_checked", online::JsonArray(std::move(compared))}, // what the program says it was compared with
         {"oldest", Number(static_cast<std::uint64_t>(release.oldest))},
         {"latest", Number(static_cast<std::uint64_t>(release.latest))},
       })},
      {"files", online::JsonObject(std::move(files))},
    });
    return Indented(list, 1, Order::ByName) + "\n";
  }

  std::string Summary(
    const Release& release
  )
  {
    const std::string tested = TestedVersion(release);
    return std::format(
      "release.json: {} ({}), {} files, tested on {}, replay checks {}, patches {}-{}",
      release.tag,
      ChannelOf(release),
      release.digests.size(),
      tested.empty() ? "none" : tested,
      Listed(release.compared),
      release.oldest,
      release.latest
    );
  }
} // namespace scfa::release::manifest
