// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation (issue #650): maps made by FAF's map generator (Neroxis) aren't in FAF's map
// vault; FAF's client makes them again from their name, which holds the generator's version and everything it needs.
// The launcher's version checks and map installation (moho/app/LauncherLibrary.cpp, FafLibrary_GenerateMap).
// tests/online/MapGeneratorTests.cpp covers them without a network, Java or a game.

#include <expected>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace scfa::online
{
  struct JsonNode;
}

namespace moho::mapgen
{
  /**
   * A generated map's name, neroxis_map_generator_<version>_<options>, split.
   */
  struct GeneratedMapName
  {
    std::string version; ///< "1.21.2"
    int major = 0;       ///< 1
  };

  /**
   * `folder` as a generated map's name (as replays and lobbies give it), or nothing: the prefix in any case, a version
   * of three numbers of one to three digits, and after it '_' and the generator's part (letters, digits, '_', '-').
   */
  [[nodiscard]] std::optional<GeneratedMapName> ParseGeneratedMapName(std::string_view folder);

  /**
   * Whether this engine can run the generator of that version: 1.x, whose command line takes the map's name, as FAF's
   * client runs it (0.x took other arguments, and FAF's client takes no 2.x).
   */
  [[nodiscard]] bool SupportedGenerator(const GeneratedMapName& map);

  /**
   * The generator's file in FAF's map_generator folder, the name FAF's client keeps it under: MapGenerator_<v>.jar.
   */
  [[nodiscard]] std::string GeneratorFileName(std::string_view version);

  /**
   * The generator's download: the release file on GitHub, as FAF's client fetches it. Fixed, so nothing redirects it.
   */
  [[nodiscard]] std::string GeneratorUrl(std::string_view version);

  /**
   * SHA-256 of the release Android can run, empty for an unlisted version.
   */
  [[nodiscard]] std::string_view AndroidGeneratorSha256(std::string_view version);

  inline constexpr const char* kMapFiles[] = {".scmap", "_scenario.lua", "_save.lua", "_script.lua"};

  /**
   * A stopped generator may leave the scenario but no terrain, save or script.
   */
  [[nodiscard]] bool HasGeneratedMap(const std::filesystem::path& maps, const std::string& name);

  /**
   * Run in a fresh directory. Only a complete map becomes visible, in place of an incomplete copy.
   */
  [[nodiscard]] std::expected<void, std::string> InstallGeneratedMap(
    const std::filesystem::path& maps,
    const std::string& name,
    const std::function<std::expected<void, std::string>(const std::filesystem::path&)>& generate
  );

  /**
   * Where a Java runtime can be: FAF's client's own folders, ours, JAVA_HOME and PATH, as this system has them.
   */
  struct JavaPlaces
  {
    std::vector<std::filesystem::path> fafClientFolders; ///< FAF client installs, each holding jre/
    std::filesystem::path ownJava;                       ///< the Java this game downloaded, holding bin/
    std::string javaHome;                                ///< JAVA_HOME, UTF-8
    std::string path;                                    ///< PATH, UTF-8
    bool windows = false;                                ///< java.exe, and PATH split at ';'
  };

  /**
   * The Java programs to try, in order: FAF client's own runtime first (the one it runs the generator with), then the
   * one this game downloaded, then JAVA_HOME's, then each PATH folder's. Empty entries are left out; whether a file is
   * there is the caller's check.
   */
  [[nodiscard]] std::vector<std::filesystem::path> JavaCandidates(const JavaPlaces& places);

  /**
   * Added in our engine implementation: where to ask for Java when this system has none, the one FAF's client ships
   * (Eclipse Temurin 25, the runtime only). Adoptium's answer names the package and its SHA-256.
   */
  [[nodiscard]] std::string JavaAssetsUrl(std::string_view os, std::string_view arch);

  /**
   * The Java version a class file `bytes` (its start is enough) is built for: 15 for class version 59; 0 if no class.
   */
  [[nodiscard]] int ClassFileJava(std::string_view bytes);

  /**
   * The version `java -version` printed (`version "1.8.0_202"` is 8, `version "25"` is 25); 0 when none is read.
   */
  [[nodiscard]] int JavaVersionOf(std::string_view output);

  /**
   * The Java package Adoptium's assets answer names.
   */
  struct JavaPackage
  {
    std::string link;    ///< the archive's download
    std::string sha256;  ///< its SHA-256, lowercase hex
    std::string name;    ///< its file name
    std::string release; ///< the release, e.g. jdk-25.0.5+2
  };

  /**
   * The first package of Adoptium's assets answer `answer`, or why there is none to use.
   */
  [[nodiscard]] std::expected<JavaPackage, std::string> ReadJavaPackage(const scfa::online::JsonNode& answer);
} // namespace moho::mapgen
