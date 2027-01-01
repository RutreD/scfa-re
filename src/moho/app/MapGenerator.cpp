// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation (issue #650): see MapGenerator.h.

#include "moho/app/MapGenerator.h"

#include <cctype>
#include <chrono>
#include <utility>

#include "online/Json.h"

namespace
{
  constexpr std::string_view kPrefix = "neroxis_map_generator_";

  /**
   * One to three digits at `at`, moved past; the number, or -1.
   */
  int ReadNumber(
    const std::string_view text,
    std::size_t& at
  )
  {
    const std::size_t start = at;
    int value = 0;
    while (at < text.size() && at - start < 3 && std::isdigit(static_cast<unsigned char>(text[at])) != 0) {
      value = value * 10 + (text[at] - '0');
      ++at;
    }
    return at == start ? -1 : value;
  }

  /**
   * A UTF-8 path as std::filesystem takes it (a narrow string is the ANSI code page's on Windows).
   */
  std::filesystem::path FromUtf8(
    const std::string& text
  )
  {
    return std::filesystem::path(std::u8string(text.begin(), text.end()));
  }
} // namespace

std::optional<moho::mapgen::GeneratedMapName> moho::mapgen::ParseGeneratedMapName(
  const std::string_view folder
)
{
  if (folder.size() <= kPrefix.size() || folder.size() > 200) {
    return std::nullopt;
  }
  for (std::size_t i = 0; i < kPrefix.size(); ++i) {
    if (std::tolower(static_cast<unsigned char>(folder[i])) != kPrefix[i]) {
      return std::nullopt;
    }
  }
  std::size_t at = kPrefix.size();
  GeneratedMapName map;
  for (int part = 0; part < 3; ++part) {
    const int number = ReadNumber(folder, at);
    // A fourth digit makes it no version at all, as FAF's client's pattern reads it.
    if (number < 0 || (at < folder.size() && std::isdigit(static_cast<unsigned char>(folder[at])) != 0)) {
      return std::nullopt;
    }
    if (part == 0) {
      map.major = number;
    }
    const char end = part < 2 ? '.' : '_';
    if (at >= folder.size() || folder[at] != end) {
      return std::nullopt;
    }
    ++at;
  }
  map.version = std::string(folder.substr(kPrefix.size(), at - 1 - kPrefix.size()));
  if (at >= folder.size()) {
    return std::nullopt; // nothing after the version: no map to make
  }
  for (; at < folder.size(); ++at) {
    const unsigned char c = static_cast<unsigned char>(folder[at]);
    if (std::isalnum(c) == 0 && c != '_' && c != '-') {
      return std::nullopt;
    }
  }
  return map;
}

bool moho::mapgen::SupportedGenerator(
  const GeneratedMapName& map
)
{
  return map.major == 1;
}

std::string moho::mapgen::GeneratorFileName(
  const std::string_view version
)
{
  return "MapGenerator_" + std::string(version) + ".jar";
}

std::string moho::mapgen::GeneratorUrl(
  const std::string_view version
)
{
  return "https://github.com/FAForever/Neroxis-Map-Generator/releases/download/" + std::string(version) +
    "/NeroxisGen_" + std::string(version) + ".jar";
}

std::string_view moho::mapgen::AndroidGeneratorSha256(
  const std::string_view version
)
{
  // FAForever/Neroxis-Map-Generator release assets (NeroxisGen_<version>.jar). A replay only selects a version.
  static constexpr std::pair<std::string_view, std::string_view> releases[] = {
    {"1.23.0", "7dd7861a4b12a806bfedd5b13fe0a57ed1be41a0f3e9d2ed47df033a76df24fc"},
    {"1.22.2", "5bd4033d8e8bad7de7c7d4de950227f79cc29946a7d2d1b349ddfe8e424b8933"},
    {"1.22.1", "51d4924d1a1dcbb8ce3d755a3c5291d8878c37d9ebe09412da7537f0d44f355e"},
    {"1.22.0", "0c04da763da072360c2ccf2232d1c9160194cb60110ee0794d3dcca8a6f30ad7"},
    {"1.21.2", "5b8870f36667ba7676f398dfcda29fcf9f532add6f77f8783a73bb67ca68ac03"},
    {"1.21.1", "334aa943cb656ad0c41fb34e2ca0b7901f41c448d232918c4283c67d6535d3bd"},
    {"1.21.0", "8623715f94a900a0686f1e11d474ce32ca675c55f03948515a502e205528fd84"},
    {"1.20.1", "25b2d735f288febe984aa136d235d4f131c715e405e3f35d7c081491f93b206a"},
    {"1.20.0", "40258cdad9c74ea2589c6483268ee52706fa92fcf990b8ffb7d7982fa399c937"},
    {"1.19.0", "8c1a554323c245fd69086e883cc7288a3d261098ed1699e49f600b636ca0a399"},
    {"1.18.2", "588bf07d5e8e3419f13609fad768bf997271d2db26b095022c902c066e6480e2"},
    {"1.18.1", "21aaa9035e8f9dcc8c980e88d101351cc190ca24653fbaca79b8360f96f8e59c"},
    {"1.18.0", "bf26719def128e2effacd7182a06a5c20b7b31903ff5038238d9fd87909ea490"},
    {"1.17.0", "19a8ed9fe66bfd4d5a40f7b80ea6c9a7bc483225b202ce0834e7b8aecf40f78f"},
    {"1.16.2", "fe5c14641078780dce45b0008e3e0d85883a73e469ab061182a866ba40725d13"},
    {"1.16.1", "2191dba8c78fd7bd755809e2c81ec77336b9b1cdb7ba5324e4ff36c4995067dc"},
    {"1.16.0", "bb19a82e30872e2f29465e4f050cf998c914670eefc0f0e3a700b021c706c4eb"},
  };
  for (const auto& [number, digest] : releases) {
    if (number == version) {
      return digest;
    }
  }
  return {};
}

bool moho::mapgen::HasGeneratedMap(
  const std::filesystem::path& maps,
  const std::string& name
)
{
  for (const char* suffix : kMapFiles) {
    const auto file = maps / FromUtf8(name) / FromUtf8(name + suffix);
    std::error_code error;
    if (!std::filesystem::is_regular_file(file, error) || std::filesystem::file_size(file, error) == 0 || error) {
      return false;
    }
  }
  return true;
}

std::expected<void, std::string> moho::mapgen::InstallGeneratedMap(
  const std::filesystem::path& maps,
  const std::string& name,
  const std::function<std::expected<void, std::string>(const std::filesystem::path&)>& generate
)
{
  namespace fs = std::filesystem;
  if (!ParseGeneratedMapName(name)) {
    return std::unexpected("invalid generated map name");
  }
  // Use the same volume for the rename. An app killed by Android can leave its working folder behind, and the
  // launcher calls one generation at a time, so any such folder is an earlier run's: DiskFindFiles would list it.
  constexpr std::string_view kWorkPrefix = ".scfa-map-";
  std::error_code error;
  for (fs::directory_iterator entry(maps, error), end; !error && entry != end; entry.increment(error)) {
    if (entry->path().filename().u8string().starts_with(fs::path(kWorkPrefix).u8string())) { // string() throws on a
                                                                                             // foreign name
      std::error_code ignored;
      fs::remove_all(entry->path(), ignored);
    }
  }
  const auto tag = std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
  const auto work = maps / (std::string(kWorkPrefix) + tag);
  error.clear();
  if (!fs::create_directory(work, error)) {
    return std::unexpected("can't prepare the map folder: " + error.message());
  }
  struct Cleanup
  {
    fs::path path;
    ~Cleanup()
    {
      std::error_code ignored;
      fs::remove_all(path, ignored);
    }
  } cleanup{work};
  if (const auto made = generate(work); !made) {
    return made;
  }
  if (!HasGeneratedMap(work, name)) {
    return std::unexpected("FAF's map generator made no complete map " + name);
  }
  const auto folder = maps / FromUtf8(name);
  const auto backup = maps / FromUtf8(name + ".incomplete-" + tag);
  const bool replacing = fs::exists(folder, error);
  if (replacing) {
    fs::rename(folder, backup, error);
    if (error) {
      return std::unexpected("can't move aside the incomplete map " + name);
    }
  }
  fs::rename(work / FromUtf8(name), folder, error);
  if (error) {
    const auto why = error.message();
    if (replacing) {
      fs::rename(backup, folder, error);
    }
    return std::unexpected("can't put the generated map in place: " + why);
  }
  if (replacing) {
    fs::remove_all(backup, error); // its scenario would show in the map list beside the complete map
  }
  return {};
}

std::vector<std::filesystem::path> moho::mapgen::JavaCandidates(
  const JavaPlaces& places
)
{
  const char* const program = places.windows ? "java.exe" : "java";
  std::vector<std::filesystem::path> candidates;
  for (const std::filesystem::path& client : places.fafClientFolders) {
    if (!client.empty()) {
      candidates.push_back(client / "jre" / "bin" / program);
    }
  }
  if (!places.ownJava.empty()) {
    candidates.push_back(places.ownJava / "bin" / program);
  }
  if (!places.javaHome.empty()) {
    candidates.push_back(FromUtf8(places.javaHome) / "bin" / program);
  }
  const char separator = places.windows ? ';' : ':';
  std::size_t begin = 0;
  while (begin <= places.path.size()) {
    std::size_t end = places.path.find(separator, begin);
    if (end == std::string::npos) {
      end = places.path.size();
    }
    std::string folder = places.path.substr(begin, end - begin);
    // Windows lets a PATH entry be quoted.
    if (folder.size() >= 2 && folder.front() == '"' && folder.back() == '"') {
      folder = folder.substr(1, folder.size() - 2);
    }
    if (!folder.empty()) {
      candidates.push_back(FromUtf8(folder) / program);
    }
    begin = end + 1;
  }
  return candidates;
}

std::string moho::mapgen::JavaAssetsUrl(
  const std::string_view os,
  const std::string_view arch
)
{
  return "https://api.adoptium.net/v3/assets/latest/25/hotspot?architecture=" + std::string(arch) +
    "&image_type=jre&os=" + std::string(os) + "&vendor=eclipse";
}

std::expected<moho::mapgen::JavaPackage, std::string> moho::mapgen::ReadJavaPackage(
  const scfa::online::JsonNode& answer
)
{
  if (answer.kind != scfa::online::JsonNode::Kind::Array || answer.items.empty()) {
    return std::unexpected(std::string("Adoptium lists no Java package for this system"));
  }
  const scfa::online::JsonNode& asset = answer.items.front();
  const scfa::online::JsonNode* const binary = asset.Get("binary");
  const scfa::online::JsonNode* const package = binary != nullptr ? binary->Get("package") : nullptr;
  if (package == nullptr) {
    return std::unexpected(std::string("Adoptium's answer has no package"));
  }
  JavaPackage found;
  found.link = package->String("link");
  found.sha256 = package->String("checksum");
  found.name = package->String("name");
  found.release = asset.String("release_name");
  for (char& c : found.sha256) {
    c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  }
  // Only Adoptium's own GitHub releases, a .zip, and a whole SHA-256 to check it against.
  const bool fromAdoptium = found.link.rfind("https://github.com/adoptium/", 0) == 0;
  const bool zip = found.name.size() > 4 && found.name.ends_with(".zip");
  const bool sha = found.sha256.size() == 64 && found.sha256.find_first_not_of("0123456789abcdef") == std::string::npos;
  if (!fromAdoptium || !zip || !sha) {
    return std::unexpected("Adoptium's package " + found.name + " can't be used here");
  }
  return found;
}

int moho::mapgen::ClassFileJava(
  const std::string_view bytes
)
{
  // A class file starts CA FE BA BE, then the minor and the major version; major 52 is Java 8, each Java adds one.
  if (
    bytes.size() < 8 || static_cast<unsigned char>(bytes[0]) != 0xCA || static_cast<unsigned char>(bytes[1]) != 0xFE ||
    static_cast<unsigned char>(bytes[2]) != 0xBA || static_cast<unsigned char>(bytes[3]) != 0xBE
  ) {
    return 0;
  }
  const int major = (static_cast<unsigned char>(bytes[6]) << 8) | static_cast<unsigned char>(bytes[7]);
  return major > 44 ? major - 44 : 0;
}

int moho::mapgen::JavaVersionOf(
  const std::string_view output
)
{
  const std::size_t at = output.find("version \"");
  if (at == std::string_view::npos) {
    return 0;
  }
  std::size_t i = at + 9;
  int first = 0;
  int digits = 0;
  while (i < output.size() && std::isdigit(static_cast<unsigned char>(output[i])) != 0 && digits < 4) {
    first = first * 10 + (output[i] - '0');
    ++i;
    ++digits;
  }
  if (digits == 0) {
    return 0;
  }
  // Up to Java 8 the version was 1.<n>.
  if (first == 1 && i + 1 < output.size() && output[i] == '.') {
    int second = 0;
    ++i;
    digits = 0;
    while (i < output.size() && std::isdigit(static_cast<unsigned char>(output[i])) != 0 && digits < 4) {
      second = second * 10 + (output[i] - '0');
      ++i;
      ++digits;
    }
    return digits == 0 ? 0 : second;
  }
  return first;
}
