// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// scfa_pack_zip: writes scfa-lua.nx2 (cmake/ScfaLuaArchive.cmake) and scfa.nx2 (cmake/ScfaDataArchive.cmake).
//
// The engine's zip reader, like the shipped game's, skips every entry whose local header leaves the
// sizes to a data descriptor (moho/misc/CZipFile.cpp), and that is what CMake's own zip writer
// (`cmake -E tar --format=zip`) makes. This writes stored entries with their sizes and CRC in the
// local header, in the order given, with one fixed time stamp, so the same files give the same
// archive.
//
// usage: scfa_pack_zip <archive> <folder> <entry>...   (entries are '/'-separated paths in <folder>)
//        scfa_pack_zip <archive> --tree <folder>...    (every file under each folder; scfa.nx2,
//        cmake/ScfaDataArchive.cmake)

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <utility>
#include <vector>

namespace
{
  constexpr std::uint16_t kDosTime = 0u;      // 00:00:00
  constexpr std::uint16_t kDosDate = 0x5021u; // 2020-01-01

  void Put16(
    std::string& out,
    const std::uint16_t value
  )
  {
    out.push_back(static_cast<char>(value & 0xFFu));
    out.push_back(static_cast<char>(value >> 8));
  }

  void Put32(
    std::string& out,
    const std::uint32_t value
  )
  {
    Put16(out, static_cast<std::uint16_t>(value & 0xFFFFu));
    Put16(out, static_cast<std::uint16_t>(value >> 16));
  }

  [[nodiscard]] std::uint32_t Crc32(
    const std::string& bytes
  )
  {
    std::uint32_t crc = 0xFFFFFFFFu;
    for (const char byte : bytes) {
      crc ^= static_cast<unsigned char>(byte);
      for (int bit = 0; bit < 8; ++bit) {
        crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
      }
    }
    return ~crc;
  }

  /**
   * The fields a local header and its central directory record share, from "version needed" on.
   */
  void PutCommon(
    std::string& out,
    const std::uint32_t crc,
    const std::uint32_t size,
    const std::string& name
  )
  {
    Put16(out, 10u); // version needed: 1.0, stored
    Put16(out, 0u);  // flags: no data descriptor
    Put16(out, 0u);  // method: stored
    Put16(out, kDosTime);
    Put16(out, kDosDate);
    Put32(out, crc);
    Put32(out, size);
    Put32(out, size);
    Put16(out, static_cast<std::uint16_t>(name.size()));
    Put16(out, 0u); // extra field length
  }
} // namespace

int main(
  int argc,
  char** argv
)
{
  if (argc < 4) {
    std::fprintf(
      stderr,
      "usage: scfa_pack_zip <archive> <folder> <entry>...\n"
      "       scfa_pack_zip <archive> --tree <folder>...\n"
    );
    return 2;
  }
  // Each entry: the folder it is read from and its '/'-separated name in the archive.
  std::vector<std::pair<std::filesystem::path, std::string>> entries;
  if (std::string(argv[2]) == "--tree") {
    // Every file under each folder, sorted within it. A name two folders share is refused: the second
    // file would hide the first from the engine without anyone noticing.
    std::vector<std::string> seen;
    for (int index = 3; index < argc; ++index) {
      const std::filesystem::path folder = argv[index];
      std::error_code error;
      std::vector<std::string> names;
      for (std::filesystem::recursive_directory_iterator it(folder, error), end; !error && it != end;
           it.increment(error)) {
        if (it->is_regular_file(error)) {
          names.push_back(it->path().lexically_relative(folder).generic_string());
        }
      }
      if (error) {
        std::fprintf(stderr, "scfa_pack_zip: can't list %s: %s\n", folder.string().c_str(), error.message().c_str());
        return 1;
      }
      std::sort(names.begin(), names.end());
      for (const std::string& name : names) {
        if (std::find(seen.begin(), seen.end(), name) != seen.end()) {
          std::fprintf(stderr, "scfa_pack_zip: %s is in two folders\n", name.c_str());
          return 1;
        }
        seen.push_back(name);
        entries.emplace_back(folder, name);
      }
    }
  } else {
    for (int index = 3; index < argc; ++index) {
      entries.emplace_back(argv[2], argv[index]);
    }
  }
  std::string body;
  std::string directory;
  std::uint16_t count = 0;
  for (const auto& [folder, name] : entries) {
    std::ifstream in(folder / std::filesystem::path(name), std::ios::binary);
    if (!in) {
      std::fprintf(stderr, "scfa_pack_zip: can't read %s\n", (folder / name).string().c_str());
      return 1;
    }
    const std::string payload((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (body.size() + payload.size() > 0x7FFFFFFFu || count == 0xFFFFu) {
      std::fprintf(stderr, "scfa_pack_zip: too big for a zip without zip64\n");
      return 1;
    }
    const std::uint32_t crc = Crc32(payload);
    const auto size = static_cast<std::uint32_t>(payload.size());
    const auto offset = static_cast<std::uint32_t>(body.size());

    Put32(body, 0x04034B50u);
    PutCommon(body, crc, size, name);
    body += name;
    body += payload;

    Put32(directory, 0x02014B50u);
    Put16(directory, 20u); // made by: 2.0, MS-DOS attributes
    PutCommon(directory, crc, size, name);
    Put16(directory, 0u); // comment length
    Put16(directory, 0u); // disk number
    Put16(directory, 0u); // internal attributes
    Put32(directory, 0u); // external attributes
    Put32(directory, offset);
    directory += name;
    ++count;
  }

  std::string out = body + directory;
  Put32(out, 0x06054B50u);
  Put16(out, 0u);
  Put16(out, 0u);
  Put16(out, count);
  Put16(out, count);
  Put32(out, static_cast<std::uint32_t>(directory.size()));
  Put32(out, static_cast<std::uint32_t>(body.size()));
  Put16(out, 0u);

  std::ofstream file(argv[1], std::ios::binary | std::ios::trunc);
  file.write(out.data(), static_cast<std::streamsize>(out.size()));
  if (!file) {
    std::fprintf(stderr, "scfa_pack_zip: can't write %s\n", argv[1]);
    return 1;
  }
  return 0;
}
