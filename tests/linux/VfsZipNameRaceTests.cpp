// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Two threads' first searches of one archive at the same moment, as the main thread's Lua hook lookup and the sound
// thread's bank search do at startup. Each walks the archive's lowered names while the other stores its own; with
// AddressSanitizer (CI's asan job) a search that read names the other had freed stops the test.

#include <gtest/gtest.h>

#include <latch>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>
#include <thread>
#include <unistd.h>

#include "legacy/containers/String.h"
#include "legacy/containers/Vector.h"
#include "moho/misc/FileWaitHandleSet.h"
#include "moho/sim/CVFSImpl.h"

namespace
{
  constexpr std::size_t kEntries = 30000;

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

  /**
   * Mixed case, so the cache lowers every name.
   */
  [[nodiscard]] std::string EntryName(
    const std::size_t index
  )
  {
    return "Units/Unit_" + std::to_string(index) + ".BP";
  }

  /**
   * A zip of empty stored entries: only its central directory and end record, which is all a listing reads.
   */
  void WriteZip(
    const std::filesystem::path& path
  )
  {
    std::string directory;
    for (std::size_t index = 0; index < kEntries; ++index) {
      const std::string name = EntryName(index);
      Put32(directory, 0x02014B50u); // central directory record
      Put16(directory, 20);          // made by
      Put16(directory, 20);          // needed
      Put16(directory, 0);           // flags
      Put16(directory, 0);           // stored
      Put16(directory, 0);           // time
      Put16(directory, 0);           // date
      Put32(directory, 0);           // crc
      Put32(directory, 0);           // compressed size
      Put32(directory, 0);           // size
      Put16(directory, static_cast<std::uint16_t>(name.size()));
      Put16(directory, 0); // extra field
      Put16(directory, 0); // comment
      Put16(directory, 0); // disk
      Put16(directory, 0); // internal attributes
      Put32(directory, 0); // external attributes
      Put32(directory, 0); // local header
      directory += name;
    }
    std::string end;
    Put32(end, 0x06054B50u);
    Put16(end, 0);
    Put16(end, 0);
    Put16(end, static_cast<std::uint16_t>(kEntries));
    Put16(end, static_cast<std::uint16_t>(kEntries));
    Put32(end, static_cast<std::uint32_t>(directory.size()));
    Put32(end, 0); // the directory starts the file
    Put16(end, 0);
    std::ofstream(path, std::ios::binary) << directory << end;
  }

  TEST(
    VfsZipNames,
    TwoFirstSearchesOfAnArchiveAtOnceBothListEveryEntry
  )
  {
    moho::FILE_EnsureWaitHandleSet();
    char pattern[] = "/tmp/faf-vfs-zip-XXXXXX";
    ASSERT_NE(::mkdtemp(pattern), nullptr);
    const std::filesystem::path root = pattern;

    // Each round is a new archive path, so a new first search.
    for (int round = 0; round < 6; ++round) {
      const std::filesystem::path zip = root / ("units_" + std::to_string(round) + ".scd");
      WriteZip(zip);
      fa::vector<moho::SVFSMountPoint> mounts;
      mounts.push_back(moho::SVFSMountPoint(zip.string().c_str(), "/units"));
      moho::CVFSImpl vfs(mounts, root);

      std::latch start(2);
      fa::vector<fa::string> listed[2];
      const auto search = [&](const int which) {
        start.arrive_and_wait();
        vfs.EnumerateFiles("/units/", "*.bp", true, &listed[which]);
      };
      std::thread other(search, 1);
      search(0);
      other.join();

      for (const fa::vector<fa::string>& paths : listed) {
        ASSERT_EQ(paths.size(), kEntries) << "round " << round;
        for (const fa::string& path : paths) {
          ASSERT_EQ(path.view().substr(0, 18), "/units/units/unit_") << path.c_str();
          ASSERT_EQ(path.view().substr(path.size() - 3), ".bp") << path.c_str();
        }
      }
    }

    std::error_code ignored;
    std::filesystem::remove_all(root, ignored);
  }
} // namespace
