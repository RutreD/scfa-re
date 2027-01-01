// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation (issue #650): what the launcher decides about a replay's generated map
// (moho/app/MapGenerator.h). A replay on neroxis_map_generator_1.21.2_psztgyl7tqz44_ asked FAF's map vault, which
// never has generated maps.

#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "moho/app/MapGenerator.h"
#include "online/Json.h"

using moho::mapgen::GeneratedMapName;
using moho::mapgen::JavaCandidates;
using moho::mapgen::JavaPlaces;
using moho::mapgen::ParseGeneratedMapName;

TEST(
  MapGenerator,
  TheIssuesMapNameIsAGeneratedMapOfVersion1
)
{
  const auto map = ParseGeneratedMapName("neroxis_map_generator_1.21.2_psztgyl7tqz44_");
  ASSERT_TRUE(map.has_value());
  EXPECT_EQ(map->version, "1.21.2");
  EXPECT_EQ(map->major, 1);
  EXPECT_TRUE(moho::mapgen::SupportedGenerator(*map));
}

TEST(
  MapGenerator,
  AndroidOnlyRunsPinnedReleases
)
{
  const auto map = ParseGeneratedMapName("neroxis_map_generator_1.21.2_eqftqklw5nkmw_ayeq"); // replay 28295617
  ASSERT_TRUE(map);
  EXPECT_EQ(
    moho::mapgen::AndroidGeneratorSha256(map->version),
    "5b8870f36667ba7676f398dfcda29fcf9f532add6f77f8783a73bb67ca68ac03"
  );
  EXPECT_EQ(moho::mapgen::AndroidGeneratorSha256("1.23.0").size(), 64u);
  EXPECT_TRUE(moho::mapgen::AndroidGeneratorSha256("1.21.200").empty());
  EXPECT_TRUE(moho::mapgen::AndroidGeneratorSha256("").empty());
}

TEST(
  MapGenerator,
  ScenarioAloneOrEmptyTerrainIsNotACompletedMap
)
{
  namespace fs = std::filesystem;
  const std::string name = "neroxis_map_generator_1.21.2_eqftqklw5nkmw_ayeq";
  const auto maps = fs::temp_directory_path() /
    ("scfa-mapgen-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
  ASSERT_TRUE(fs::create_directories(maps / name));
  const auto file = [&](const char* suffix) {
    return maps / name / (name + suffix);
  };
  std::ofstream(file("_scenario.lua")) << "scenario";
  EXPECT_FALSE(moho::mapgen::HasGeneratedMap(maps, name));
  std::ofstream(file("_save.lua")) << "save";
  std::ofstream(file("_script.lua")) << "script";
  std::ofstream(file(".scmap")) << "";
  EXPECT_FALSE(moho::mapgen::HasGeneratedMap(maps, name));
  std::ofstream(file(".scmap")) << "terrain";
  EXPECT_TRUE(moho::mapgen::HasGeneratedMap(maps, name));
  fs::remove(file("_save.lua"));
  EXPECT_FALSE(moho::mapgen::HasGeneratedMap(maps, name));
  fs::remove_all(maps);
}

TEST(
  MapGenerator,
  FailedJobsLeaveTheMapUntouchedAndTheNextTryCanInstallIt
)
{
  namespace fs = std::filesystem;
  using moho::mapgen::InstallGeneratedMap;
  const std::string name = "neroxis_map_generator_1.21.2_eqftqklw5nkmw_ayeq";
  const auto maps = fs::temp_directory_path() /
    ("scfa-install-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
  ASSERT_TRUE(fs::create_directories(maps / name));
  std::ofstream(maps / name / "previous") << "keep";
  // A run Android killed leaves its work folder, which DiskFindFiles('/maps', ...) would list as another map.
  ASSERT_TRUE(fs::create_directories(maps / ".scfa-map-1" / name));
  std::ofstream(maps / ".scfa-map-1" / name / (name + "_scenario.lua")) << "killed";
  const auto incomplete = [&](const fs::path& work) -> std::expected<void, std::string> {
    fs::create_directory(work / name);
    std::ofstream(work / name / (name + "_scenario.lua")) << "partial";
    return {};
  };
  EXPECT_FALSE(InstallGeneratedMap(maps, "../bad", incomplete));
  EXPECT_FALSE(InstallGeneratedMap(maps, name, incomplete));
  EXPECT_TRUE(fs::exists(maps / name / "previous"));
  EXPECT_FALSE(fs::exists(maps / ".scfa-map-1"));
  EXPECT_EQ(std::distance(fs::directory_iterator(maps), fs::directory_iterator()), 1);
  const auto installed = InstallGeneratedMap(maps, name, [&](const fs::path& work) -> std::expected<void, std::string> {
    fs::create_directory(work / name);
    for (const char* suffix : moho::mapgen::kMapFiles) {
      std::ofstream(work / name / (name + suffix)) << "complete";
    }
    return {};
  });
  EXPECT_TRUE(installed);
  EXPECT_TRUE(moho::mapgen::HasGeneratedMap(maps, name));
  EXPECT_FALSE(fs::exists(maps / name / "previous"));
  // The incomplete copy it replaced would also be listed as a map, so none is kept.
  EXPECT_EQ(std::distance(fs::directory_iterator(maps), fs::directory_iterator()), 1);
  fs::remove_all(maps);
}

TEST(
  MapGenerator,
  OtherNamesAreNoGeneratedMaps
)
{
  for (const char* const name : {
         "scmp_009",
         "",
         "neroxis_map_generator_",
         "neroxis_map_generator_1.21.2",        // nothing after the version
         "neroxis_map_generator_1.21.2_",       // a separator and still nothing
         "neroxis_map_generator_1.21_abc",      // two numbers
         "neroxis_map_generator_1.21.2222_abc", // four digits
         "neroxis_map_generator_a.b.c_abc",
         "neroxis_map_generator_1.21.2_ab/../c", // leaves the maps folder
         "neroxis_map_generator_1.21.2_ab c",    // a space
         "neroxis_map_generator_1.21.2_ab\\c",
         "my_neroxis_map_generator_1.21.2_abc",
       }) {
    EXPECT_FALSE(ParseGeneratedMapName(name).has_value()) << name;
  }
}

TEST(
  MapGenerator,
  TheGeneratorsPartMayHoldDashesAndAnyCase
)
{
  const auto map = ParseGeneratedMapName("Neroxis_Map_Generator_1.12.0_ABCD-efgh_ijkl");
  ASSERT_TRUE(map.has_value());
  EXPECT_EQ(map->version, "1.12.0");
}

TEST(
  MapGenerator,
  OnlyVersion1RunsWithTheMapsName
)
{
  EXPECT_FALSE(moho::mapgen::SupportedGenerator(*ParseGeneratedMapName("neroxis_map_generator_0.8.8_abc")));
  EXPECT_FALSE(moho::mapgen::SupportedGenerator(*ParseGeneratedMapName("neroxis_map_generator_2.0.0_abc")));
  EXPECT_TRUE(moho::mapgen::SupportedGenerator(*ParseGeneratedMapName("neroxis_map_generator_1.0.0_abc")));
}

TEST(
  MapGenerator,
  TheGeneratorsFileAndDownloadAreFafClientsOnes
)
{
  EXPECT_EQ(moho::mapgen::GeneratorFileName("1.21.2"), "MapGenerator_1.21.2.jar");
  EXPECT_EQ(
    moho::mapgen::GeneratorUrl("1.21.2"),
    "https://github.com/FAForever/Neroxis-Map-Generator/releases/download/1.21.2/NeroxisGen_1.21.2.jar"
  );
}

TEST(
  MapGenerator,
  JavaComesFromFafsClientThenOursThenJavaHomeThenPath
)
{
  JavaPlaces places;
  places.windows = true;
  places.fafClientFolders = {std::filesystem::path("C:/Program Files/FAF Client")};
  places.ownJava = std::filesystem::path("C:/ProgramData/FAForever/java");
  places.javaHome = "C:/jdk21";
  places.path = "C:/Windows;;\"C:/Program Files/Java/bin\";C:/tools";
  const std::vector<std::filesystem::path> want = {
    std::filesystem::path("C:/Program Files/FAF Client") / "jre" / "bin" / "java.exe",
    std::filesystem::path("C:/ProgramData/FAForever/java") / "bin" / "java.exe",
    std::filesystem::path("C:/jdk21") / "bin" / "java.exe",
    std::filesystem::path("C:/Windows") / "java.exe",
    std::filesystem::path("C:/Program Files/Java/bin") / "java.exe",
    std::filesystem::path("C:/tools") / "java.exe",
  };
  EXPECT_EQ(JavaCandidates(places), want);
}

TEST(
  MapGenerator,
  PosixPathSplitsAtColonsAndTakesPlainJava
)
{
  JavaPlaces places;
  places.path = "/usr/local/bin:/usr/bin:";
  const std::vector<std::filesystem::path> want = {
    std::filesystem::path("/usr/local/bin") / "java",
    std::filesystem::path("/usr/bin") / "java",
  };
  EXPECT_EQ(JavaCandidates(places), want);
}

/**
 * Adoptium's assets answer for the Windows runtime, shaped as it came on 2026-12-18 (trimmed to what is read).
 */
constexpr const char* kAdoptiumAnswer = R"([{"binary": {"os": "windows", "architecture": "x64", "image_type": "jre",
  "package": {"name": "OpenJDK25U-jre_x64_windows_hotspot_25.0.5_2.zip", "size": 58599439,
  "checksum": "3260A1B9899F30AC80D737DAAFC053042C525249F52D066101FBF81D78D73F25",
  "link": "https://github.com/adoptium/temurin25-binaries/releases/download/jdk-25.0.5%2B2/OpenJDK25U-jre_x64_windows_hotspot_25.0.5_2.zip"}},
  "release_name": "jdk-25.0.5+2"}])";

TEST(
  MapGenerator,
  JavaIsAskedOfAdoptiumAsTheRuntimeFafsClientShips
)
{
  EXPECT_EQ(
    moho::mapgen::JavaAssetsUrl("windows", "x64"),
    "https://api.adoptium.net/v3/assets/latest/25/hotspot?architecture=x64&image_type=jre&os=windows&vendor=eclipse"
  );
}

TEST(
  MapGenerator,
  AdoptiumsAnswerGivesThePackageAndItsChecksum
)
{
  const auto answer = scfa::online::ParseJson(kAdoptiumAnswer);
  ASSERT_TRUE(answer.has_value());
  const auto package = moho::mapgen::ReadJavaPackage(*answer);
  ASSERT_TRUE(package.has_value()) << package.error();
  EXPECT_EQ(package->name, "OpenJDK25U-jre_x64_windows_hotspot_25.0.5_2.zip");
  EXPECT_EQ(package->sha256, "3260a1b9899f30ac80d737daafc053042c525249f52d066101fbf81d78d73f25"); // lower case
  EXPECT_EQ(package->release, "jdk-25.0.5+2");
  EXPECT_TRUE(package->link.starts_with("https://github.com/adoptium/temurin25-binaries/"));
}

TEST(
  MapGenerator,
  APackageFromElsewhereOrWithoutAChecksumIsRefused
)
{
  const std::string good = kAdoptiumAnswer;
  const auto refused = [](const std::string& text) {
    const auto answer = scfa::online::ParseJson(text);
    return !answer || !moho::mapgen::ReadJavaPackage(*answer).has_value();
  };
  EXPECT_TRUE(refused("[]"));
  EXPECT_TRUE(refused("{}"));
  std::string other = good;
  other.replace(other.find("https://github.com/adoptium/"), 28, "https://example.com/adoptium/");
  EXPECT_TRUE(refused(other));
  std::string noSum = good;
  noSum.replace(noSum.find("3260A1B9"), 8, "");
  EXPECT_TRUE(refused(noSum));
  std::string tarball = good;
  tarball.replace(tarball.find("_2.zip\", "), 6, "_2.tgz");
  EXPECT_TRUE(refused(tarball));
}

TEST(
  MapGenerator,
  AClassFilesVersionSaysWhichJavaItNeeds
)
{
  using namespace std::string_literals;
  // Generator 1.8.8's classes: major version 59 (0x3B), Java 15.
  EXPECT_EQ(moho::mapgen::ClassFileJava("\xCA\xFE\xBA\xBE\x00\x00\x00\x3B"s), 15);
  EXPECT_EQ(moho::mapgen::ClassFileJava("\xCA\xFE\xBA\xBE\x00\x00\x00\x34rest"s), 8);
  EXPECT_EQ(moho::mapgen::ClassFileJava("\xCA\xFE\xBA\xBE\x00\x00\x00\x45"s), 25);
  EXPECT_EQ(moho::mapgen::ClassFileJava("PK\x03\x04\x00\x00\x00\x3B"s), 0); // no class file
  EXPECT_EQ(moho::mapgen::ClassFileJava("\xCA\xFE\xBA"s), 0);               // too short
}

TEST(
  MapGenerator,
  JavaVersionIsReadAsJavaPrintsIt
)
{
  // This computer's Oracle Java on PATH (too old for the generator) and FAF client's Temurin, as they print it.
  EXPECT_EQ(moho::mapgen::JavaVersionOf("java version \"1.8.0_202\"\nJava(TM) SE Runtime Environment"), 8);
  EXPECT_EQ(moho::mapgen::JavaVersionOf("openjdk version \"25\" 2025-09-16 LTS\nOpenJDK Runtime Environment"), 25);
  EXPECT_EQ(moho::mapgen::JavaVersionOf("openjdk version \"21.0.2\" 2024-01-16"), 21);
  EXPECT_EQ(moho::mapgen::JavaVersionOf("'java' is not recognized as an internal or external command"), 0);
  EXPECT_EQ(moho::mapgen::JavaVersionOf("version \"\""), 0);
}
