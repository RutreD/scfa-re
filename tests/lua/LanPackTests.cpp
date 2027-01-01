// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// A mod packed for the other players of a LAN game (LIBRARY_PackForLan): what is offered of it. Not in the Linux and
// Android program, which has no client in it and takes the files named Lua*.cpp.

#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>
#include <gtest/gtest.h>

#include "moho/app/OnlineLauncher.h"
#include "online/LanFiles.h"

namespace
{
  TEST(
    LanPack,
    APackedModSaysHowLargeItsFilesAre
  )
  {
    namespace fs = std::filesystem;
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const fs::path folder = fs::temp_directory_path() / ("scfa-lanmod-" + std::to_string(stamp));
    const fs::path mod = folder / "Mod";
    fs::create_directories(mod / "units");
    const auto write = [&mod](const std::string& name, const std::string& text) {
      std::ofstream(mod / name, std::ios::binary) << text;
    };
    const std::string info = "uid = 'u' name = 'A mod'";
    write("mod_info.lua", info);
    write("units/a.bp", std::string(100000, 'a'));
    write("left.exe", "out");
    const std::atomic<bool> stop{false};
    const auto pack = [&] {
      return moho::LIBRARY_PackForLan(mod, scfa::online::LanKind::Mod, folder / "mod.zip", stop);
    };
    const auto packed = pack();
    ASSERT_TRUE(packed) << packed.error();
    EXPECT_EQ(packed->unpacked, info.size() + 100000) << "the player's side opens no more than is said";
    EXPECT_EQ(packed->packed, fs::file_size(folder / "mod.zip"));
    EXPECT_LT(packed->packed, 5000u);
    EXPECT_EQ(packed->name, "A mod");
    // What the other side would refuse isn't offered.
    write("units/mod_info.lua", info);
    EXPECT_FALSE(pack());
    std::error_code ignored;
    fs::remove_all(folder, ignored);
  }
} // namespace
