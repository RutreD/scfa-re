// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The map and the sim mods of a LAN game from its host's computer (src/online/LanFiles.h): which addresses and files
// are taken, what is refused of what a host sends, and the question to a share on 127.0.0.1 with its download.

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <limits>
#include <string>
#include <vector>

#include "online/LanFiles.h"
#include "online/PhoneShare.h"
#include "online/Zip.h"
#include "update/ResumableDownload.h"

namespace
{
  namespace fs = std::filesystem;
  using scfa::online::CheckLanFiles;
  using scfa::online::LanKind;
  using scfa::online::ZipEntry;

  std::string Refusal(
    const std::vector<ZipEntry>& entries,
    const LanKind kind,
    const std::string& folder = {}
  )
  {
    const auto root = CheckLanFiles(entries, kind, folder);
    return root ? "taken" : root.error();
  }

  /**
   * A whole map with one more file of this name.
   */
  std::string WithFile(
    const std::string& name
  )
  {
    return Refusal({{"seton/seton_scenario.lua", "s"}, {name, "x"}}, LanKind::Map, "seton");
  }

  class LanShare : public ::testing::Test
  {
  protected:
    void SetUp() override
    {
      const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
      mFolder = fs::temp_directory_path() / ("scfa-lanfiles-" + std::to_string(stamp));
      fs::create_directories(mFolder);
    }

    void TearDown() override
    {
      mShare.Stop();
      std::error_code ignored;
      fs::remove_all(mFolder, ignored);
    }

    /**
     * A share of `bytes` as "map", as the host's lobby starts it (moho/app/LanShare.cpp), but on 127.0.0.1 alone.
     */
    void Give(
      const std::string& bytes,
      const bool admitted = true
    )
    {
      const fs::path archive = mFolder / "map-1.zip";
      std::ofstream(archive, std::ios::binary) << bytes;
      scfa::online::PhoneShareSettings settings;
      settings.files.push_back({"map", archive, bytes.size()});
      settings.pin = kKey;
      settings.port = 0;
      settings.address = "127.0.0.1";
      settings.announce = false;
      settings.page = false;
      settings.admits = [admitted](const std::string& address) {
        return admitted && scfa::online::OnLocalNetwork(address);
      };
      const auto started = mShare.Start(std::move(settings));
      ASSERT_TRUE(started) << started.error();
    }

    std::expected<scfa::online::LanFile, std::string> Ask(
      const std::string& key,
      const std::string& name
    )
    {
      return scfa::online::AskForLanFile("127.0.0.1", mShare.State().port, key, name);
    }

    static constexpr const char* kKey = "00112233445566778899aabbccddeeff";
    fs::path mFolder;
    scfa::online::PhoneShare mShare;
  };
} // namespace

TEST(
  LanFiles,
  OnlyALocalNetworkCounts
)
{
  // The second form asks this computer, whose network can be any.
  for (const char* const near :
       {"10.0.2.16",
        "10.255.255.255",
        "172.16.0.1",
        "172.31.255.255",
        "192.168.0.1",
        "192.168.255.255",
        "169.254.1.1",
        "127.0.0.1"}) {
    EXPECT_TRUE(scfa::online::OnLocalNetwork(near, {})) << near;
    EXPECT_TRUE(scfa::online::OnLocalNetwork(near)) << near;
  }
  for (const char* const far :
       {"8.8.8.8",
        "172.15.0.1",
        "172.32.0.1",
        "192.169.0.1",
        "11.0.0.1",
        "",
        "10.0.0",
        "10.0.0.1.2",
        "10.0.0.256",
        "10.0.0.1 ",
        "10..0.1",
        "-1.0.0.1",
        "localhost"}) {
    EXPECT_FALSE(scfa::online::OnLocalNetwork(far, {})) << far;
  }
}

/**
 * A home network can have a range of the internet's: the player's own card says so.
 */
TEST(
  LanFiles,
  TheNetworkOfAnOwnAddressIsLocal
)
{
  using scfa::online::OnLocalNetwork;
  using scfa::online::OwnNetwork;
  constexpr std::uint32_t kOwn = 0xCB007132; // 203.0.113.50
  const OwnNetwork home[] = {{0x0A000001, 8}, {kOwn, 24}};
  EXPECT_TRUE(OnLocalNetwork("203.0.113.1", home));
  EXPECT_TRUE(OnLocalNetwork("203.0.113.255", home));
  EXPECT_FALSE(OnLocalNetwork("203.0.112.255", home));
  EXPECT_FALSE(OnLocalNetwork("203.0.114.0", home));
  EXPECT_FALSE(OnLocalNetwork("203.0.113", home));

  // A prefix that isn't on a whole byte, one address alone, a card without a prefix and one that takes in half of all.
  const OwnNetwork half[] = {{kOwn, 26}};
  EXPECT_TRUE(OnLocalNetwork("203.0.113.63", half));
  EXPECT_FALSE(OnLocalNetwork("203.0.113.64", half));
  const OwnNetwork alone[] = {{kOwn, 32}};
  EXPECT_TRUE(OnLocalNetwork("203.0.113.50", alone));
  EXPECT_FALSE(OnLocalNetwork("203.0.113.51", alone));
  const OwnNetwork open[] = {{kOwn, 0}, {kOwn, 1}, {kOwn, 7}, {kOwn, 33}, {kOwn, -1}};
  EXPECT_FALSE(OnLocalNetwork("203.0.113.1", open));
}

/**
 * What the system says of its cards: each has a prefix, and the addresses that Share to phone shows are local.
 */
TEST(
  LanFiles,
  EachOwnAddressIsLocal
)
{
  for (const scfa::online::OwnNetwork& network : scfa::online::OwnNetworks()) {
    EXPECT_GE(network.prefix, 1);
    EXPECT_LE(network.prefix, 32);
  }
  for (const std::string& address : scfa::online::PhoneShareAddresses()) {
    EXPECT_TRUE(scfa::online::OnLocalNetwork(address));
  }
}

TEST(
  LanFiles,
  AWholeMapOrModIsTaken
)
{
  const std::vector<ZipEntry> map{
    {"Seton.v0003/", ""},
    {"Seton.v0003/Seton_scenario.lua", "s"},
    {"Seton.v0003/Seton.scmap", "m"},
    {"Seton.v0003/env/layers/sand.DDS", "d"},
  };
  EXPECT_EQ(CheckLanFiles(map, LanKind::Map, "seton.v0003").value_or("refused"), "Seton.v0003") << "in any case";
  const std::vector<ZipEntry> mod{{"My Mod/mod_info.lua", "uid"}, {"My Mod/hook/lua/sim/Unit.lua", "u"}};
  EXPECT_EQ(CheckLanFiles(mod, LanKind::Mod, "").value_or("refused"), "My Mod");
}

TEST(
  LanFiles,
  WhatAHostMustNotSendIsRefused
)
{
  // Out of the folder, onto a device, or a name that another system reads as another file.
  for (const char* const name :
       {"seton/../evil.lua",
        "../seton/evil.lua",
        "/seton/evil.lua",
        "seton//evil.lua",
        "seton/./evil.lua",
        "C:/evil.lua",
        "seton\\..\\evil.lua",
        "seton/a:b.lua",
        "seton/CON.lua",
        "seton/aux/evil.lua",
        "seton/lpt1.lua",
        "seton/evil.lua.",
        "seton/evil.lua ",
        "seton/.git/evil.lua",
        "seton/a\nb.lua",
        "",
        "/"}) {
    EXPECT_NE(WithFile(name), "taken") << name;
  }
  // No program, and nothing the game doesn't read from a map or mod.
  for (const char* const name : {"seton/run.exe", "seton/evil.dll", "seton/evil.bat", "seton/lua", "seton/.lua"}) {
    EXPECT_NE(WithFile(name), "taken") << name;
  }
  // Devices too, whatever stands between their name and the dot, and with the small digits.
  for (const char* const name :
       {"seton/aux .lua",
        "seton/con  .a.lua",
        "seton/conin$.lua",
        "seton/CONOUT$.lua",
        "seton/com\xC2\xB9.lua",
        "seton/lpt\xC2\xB3 .lua"}) {
    EXPECT_NE(WithFile(name), "taken") << name;
  }
  for (const char* const name : {"seton/com.lua", "seton/com12.lua", "seton/console.lua", "seton/com\xC2\xB5.lua"}) {
    EXPECT_EQ(WithFile(name), "taken") << name << ": no device's name";
  }
  // Compiled Lua can run native code: at a file's start, and after a comment in its first line.
  EXPECT_NE(Refusal({{"seton/seton_scenario.lua", "\x1BLua"}}, LanKind::Map, "seton"), "taken");
  EXPECT_NE(Refusal({{"seton/seton_scenario.lua", "#\n\x1BLua"}}, LanKind::Map, "seton"), "taken");
  EXPECT_NE(Refusal({{"seton/seton_scenario.lua", "s"}, {"seton/a.txt", "\x1BLua"}}, LanKind::Map, "seton"), "taken");
  EXPECT_EQ(Refusal({{"seton/seton_scenario.lua", "s"}, {"seton/a.scmap", "m\x1B"}}, LanKind::Map, "seton"), "taken");
  EXPECT_NE(WithFile("evil.lua"), "taken") << "outside the folder";
  EXPECT_NE(WithFile("other/evil.lua"), "taken") << "a second folder";
  // Twice: one would be looked at and the other installed.
  EXPECT_NE(WithFile("seton/seton_scenario.lua"), "taken");
  EXPECT_NE(WithFile("seton/SETON_Scenario.lua"), "taken") << "one file on Windows";
  // Not what was asked for, or not whole.
  EXPECT_NE(Refusal({{"theta/theta_scenario.lua", "s"}}, LanKind::Map, "seton"), "taken");
  EXPECT_NE(Refusal({{"seton/seton.scmap", "m"}}, LanKind::Map, "seton"), "taken");
  EXPECT_NE(Refusal({{"seton/deeper/seton_scenario.lua", "s"}}, LanKind::Map, "seton"), "taken");
  EXPECT_NE(Refusal({{"mod/lua/a.lua", "s"}}, LanKind::Mod), "taken");
  EXPECT_NE(Refusal({}, LanKind::Mod), "taken");
  std::vector<ZipEntry> many(scfa::online::kLanMostFiles + 1, ZipEntry{"mod/a.lua", ""});
  many.front().name = "mod/mod_info.lua";
  EXPECT_NE(Refusal(many, LanKind::Mod), "taken");
}

TEST(
  LanFiles,
  ASizeGoesThroughTheLobbyWhole
)
{
  // The lobby's numbers are floats: in bytes, 20,000,001 arrived as 20,000,000, and the mod was refused as too large.
  for (const std::uint64_t bytes : std::initializer_list<std::uint64_t>{
         1, 1023, 1024, 1025, 16'777'217, 20'000'001, 123'456'789, 500'000'001, scfa::online::kLanMostBytes
       }) {
    const float sent = static_cast<float>(scfa::online::LanKib(bytes));
    const std::uint64_t come = scfa::online::LanBytes(static_cast<double>(sent));
    EXPECT_GE(come, bytes);
    EXPECT_LT(come, bytes + 1024) << bytes;
  }
  EXPECT_EQ(scfa::online::LanBytes(scfa::online::LanKib(scfa::online::kLanMostBytes + 1)), 0u);
  for (const double none : {0.0, -1.0, 0.4, 1e30, std::numeric_limits<double>::quiet_NaN()}) {
    EXPECT_EQ(scfa::online::LanBytes(none), 0u) << none;
  }
}

TEST(
  LanFiles,
  AModInfoIsReadAsTheGameReadsIt
)
{
  const auto uid = [](const std::string& text) {
    const auto info = scfa::online::ReadModInfo(text);
    return info ? info->uid + (info->uiOnly ? " ui" : "") : "refused";
  };
  EXPECT_EQ(
    uid(
      "\xEF\xBB\xBF# a comment\nname = \"A \\\"mod\\\"\" name = [[\nLong [[one]] ]]\nversion = 1.5e+3; uid = 'x'\r\n"
      "ui_only = false\nrequires = { \"a\", ['b'] = -1, c = { true, nil }; [[d]], } -- the end"
    ),
    "x"
  );
  EXPECT_EQ(scfa::online::ReadModInfo("name = [[\nLong [[one]] ]] uid = 'x'").value().name, "Long [[one]] ");
  // What only looks like the mod's uid: in a comment, in a text, in a table; and the last word counts.
  EXPECT_EQ(uid("-- uid = \"wanted\"\nuid = \"other\" name = \"A\""), "other");
  EXPECT_EQ(uid("# uid = 'wanted'\nuid = 'other' name = 'A'"), "other");
  EXPECT_EQ(uid("--[[ [[ ]] uid = 'wanted' ]] uid = 'other' name = 'A'"), "other") << "brackets count in Lua 5.0";
  EXPECT_EQ(uid("name = \"uid = 'wanted'\" uid = 'other'"), "other");
  EXPECT_EQ(uid("t = { uid = 'wanted' } uid = 'other' name = 'A'"), "other");
  EXPECT_EQ(uid("uid = 'wanted' name = 'A' uid = 'other'"), "other");
  // Every value but nil and false is true.
  for (const char* const value : {"true", "1", "0", "'false'", "{}"}) {
    EXPECT_EQ(uid("uid = 'x' name = 'A' ui_only = " + std::string(value)), "x ui") << value;
  }
  EXPECT_EQ(uid("uid = 'x' name = 'A' ui_only = true ui_only = nil"), "x");
  EXPECT_EQ(uid("uid = 'x' name = 'A' a = 5. b = .5 c = - 1e-3 d = 2E5--\nt = { 1, [2]=3; 4 }#"), "x");
  // What a script computes isn't known before it runs, and what the game can't read isn't guessed at.
  for (const char* const text :
       {"uid = 'x' name = 'A' f()",
        "uid = 'x' name = 'A' if true then ui_only = true end",
        "uid = 'a' .. 'b' name = 'A'",
        "uid = 'x' name = 'A' ui_only = y",
        "uid = 'x' name = 'A' ui_only = not false",
        "uid = 'x' == 'y' name = 'A'",
        "uid = '\\120' name = 'A'",
        "uid = 'x'",
        "name = 'A'",
        "uid = 5 name = 'A'",
        "",
        "uid = 'x",
        "uid = [[x",
        "--[[ uid = 'x' name = 'A'",
        "t = { uid = 'x' name = 'A'",
        "uid = 'x', name = 'A'",
        "; uid = 'x' name = 'A'",
        "uid = 'x';; name = 'A'",
        "local uid = 'x' name = 'A'",
        "uid = 'x' name = 'A' _G.ui_only = true",
        "uid = 'x' name = 'A' t = { f() }",
        // The game's reader ends a number where another would go on: 0x0ui_only is 0 and ui_only there.
        "uid = 'x' name = 'A' version = 0x0ui_only = true",
        "uid = 'x' name = 'A' version = 0x0uid = 'y'",
        "uid = 'x' name = 'A' t = { 0x0, 0x0ui_only = true }",
        "uid = 'x' name = 'A' version = 0x10",
        "uid = 'x' name = 'A' version = 5ui_only = true",
        "uid = 'x' name = 'A' version = 5\xB2",
        "uid = 'x' name = 'A' version = 1e5e",
        "uid = 'x' name = 'A' version = 1.2.3",
        "uid = 'x' name = 'A' version = 1e",
        "uid = 'x' name = 'A' version = .",
        "uid = 'x\n' name = 'A'"}) {
    EXPECT_EQ(uid(text), "refused") << text;
  }
  EXPECT_EQ(uid("uid = 'x' name = 'A' t = " + std::string(500, '{') + std::string(500, '}')), "refused");
  const std::string whole = "uid = 'x' name = 'A' --";
  const std::string most = whole + std::string(scfa::online::kLanMostModInfo - whole.size(), 'c');
  EXPECT_EQ(uid(most), "x");
  EXPECT_EQ(uid(most + "c"), "refused");
}

TEST(
  LanFiles,
  OnlyWhatThePlayerAgreedToIsOpened
)
{
  const auto open = [](const std::string& info, const std::uint64_t most, const std::string& title = "A") {
    const auto zip = scfa::online::WriteZip({{"mod/mod_info.lua", info}, {"mod/a.lua", std::string(5000, 'x')}});
    const auto content = scfa::online::OpenLanArchive(*zip, {LanKind::Mod, "wanted", title, most});
    return content ? content->root : "refused: " + content.error();
  };
  const std::string good = "uid = 'wanted' name = 'A'";
  EXPECT_EQ(open(good, good.size() + 5000), "mod");
  // More than was said, although the archive itself is far smaller.
  EXPECT_NE(open(good, good.size() + 4999), "mod");
  EXPECT_NE(open(good, 0), "mod");
  EXPECT_NE(open("-- uid = 'wanted'\nuid = 'other' name = 'A'", 6000), "mod");
  EXPECT_NE(open(good, 6000, "B"), "mod") << "another name than in the question";
  EXPECT_NE(open(good + " ui_only = true", 6000), "mod");
  const std::string longName(scfa::online::kLanNameBytes + 50, 'n');
  EXPECT_EQ(
    open("uid = 'wanted' name = '" + longName + "'", 6000, longName.substr(0, scfa::online::kLanNameBytes)), "mod"
  );
  // A map has no such file.
  const auto map = scfa::online::WriteZip({{"seton/seton_scenario.lua", "s"}});
  EXPECT_TRUE(scfa::online::OpenLanArchive(*map, {LanKind::Map, "Seton", "", 1}));
  EXPECT_FALSE(scfa::online::OpenLanArchive(*map, {LanKind::Map, "Theta", "", 1}));
}

TEST(
  LanFiles,
  AModHoldsNoSecondOne
)
{
  // The game reads each *mod_info.lua it finds under /mods, and the last one with a uid is the mod.
  for (const char* const name :
       {"mod/z/mod_info.lua", "mod/z/MOD_INFO.LUA", "mod/old_mod_info.lua", "mod/hook/a/b/X.mod_info.lua"}) {
    EXPECT_NE(Refusal({{"mod/mod_info.lua", "i"}, {name, "x"}}, LanKind::Mod), "taken") << name;
    EXPECT_NE(Refusal({{name, "x"}, {"mod/mod_info.lua", "i"}}, LanKind::Mod), "taken") << name;
  }
  EXPECT_EQ(Refusal({{"mod/Mod_Info.lua", "i"}, {"mod/z/mod_info.lua.txt", "x"}}, LanKind::Mod), "taken");
}

TEST(
  LanFiles,
  FoldersCountAndPathsEnd
)
{
  // Few files, each at the end of a chain of folders of its own.
  const auto chains = [](const int files, const int deep) {
    std::vector<ZipEntry> entries{{"seton/seton_scenario.lua", "s"}};
    for (int i = 0; i < files; ++i) {
      std::string name = "seton/" + std::to_string(i);
      for (int j = 0; j < deep; ++j) {
        name += "/a";
      }
      entries.push_back({name + "/x.lua", "x"});
    }
    return Refusal(entries, LanKind::Map, "seton");
  };
  EXPECT_EQ(chains(190, 100), "taken");
  EXPECT_NE(chains(200, 100), "taken");
  const std::string most = "seton/" + std::string(scfa::online::kLanMostPath - 10, 'x');
  EXPECT_EQ(WithFile(most + ".lua"), "taken");
  EXPECT_NE(WithFile(most + "x.lua"), "taken");
}

TEST(
  LanFiles,
  AnArchiveUnpacksToItsLimitAndNoFurther
)
{
  const auto zip = scfa::online::WriteZip({{"mod/mod_info.lua", std::string(100000, 'x')}});
  ASSERT_TRUE(zip);
  EXPECT_LT(zip->size(), 2000u);
  EXPECT_TRUE(scfa::online::ReadZip(*zip, 100000));
  EXPECT_FALSE(scfa::online::ReadZip(*zip, 99999));
}

TEST_F(
  LanShare,
  TheKeyBringsTheFile
)
{
  const auto zip = scfa::online::WriteZip({{"seton/seton_scenario.lua", std::string(300000, 's')}});
  ASSERT_TRUE(zip);
  Give(*zip);
  const auto file = Ask(kKey, "map");
  ASSERT_TRUE(file) << file.error();
  EXPECT_EQ(file->size, zip->size());

  platform::http::Call call;
  call.url = file->url;
  moho::DownloadPolicy policy;
  policy.quietTries = 1;
  policy.most = file->size;
  const fs::path part = mFolder / "got.part";
  const auto got = moho::DOWNLOAD_ToPart(call, part, call.url, {}, policy);
  ASSERT_TRUE(got) << got.error();
  std::ifstream in(part, std::ios::binary);
  EXPECT_EQ(std::string(std::istreambuf_iterator<char>(in), {}), *zip);
  in.close();

  // A host that sends more than it said is not read on.
  policy.most = file->size - 1;
  EXPECT_FALSE(moho::DOWNLOAD_ToPart(call, mFolder / "more.part", call.url, {}, policy));
}

TEST_F(
  LanShare,
  ARedirectIsNotFollowedWhereItMustNotBe
)
{
  // The page sends a phone's browser on into the app: an answer that names another address.
  scfa::online::PhoneShareSettings settings;
  settings.pin = kKey;
  settings.port = 0;
  settings.address = "127.0.0.1";
  settings.announce = false;
  ASSERT_TRUE(mShare.Start(std::move(settings)));
  platform::http::Call call;
  call.url = "http://127.0.0.1:" + std::to_string(mShare.State().port) + "/?pin=" + kKey;
  call.userAgent = "Android";
  call.followRedirects = false;
  long status = 0;
  std::string body;
  const auto sent = platform::http::Request(call, status, body);
  ASSERT_TRUE(sent) << sent.error();
  EXPECT_EQ(status, 302);
  platform::http::Stream stream;
  EXPECT_EQ(stream.Open(call).value_or(0), 302);
}

TEST_F(
  LanShare,
  NobodyElseGetsIt
)
{
  Give("bytes");
  EXPECT_FALSE(Ask("00112233445566778899aabbccddeef0", "map")) << "another key";
  EXPECT_FALSE(Ask("", "map"));
  EXPECT_FALSE(Ask(kKey, "../map-1.zip")) << "a file has the name the host gave it, not a path";
  EXPECT_TRUE(Ask(kKey, "map"));
  const std::atomic<bool> stop{true};
  EXPECT_FALSE(scfa::online::AskForLanFile("127.0.0.1", mShare.State().port, kKey, "map", &stop)) << "given up";
  // Without the page there is nothing to see for a browser.
  platform::http::Call page;
  page.url = "http://127.0.0.1:" + std::to_string(mShare.State().port) + "/?pin=" + kKey;
  long status = 0;
  std::string body;
  ASSERT_TRUE(platform::http::Request(page, status, body));
  EXPECT_EQ(status, 404);

  Give("bytes", false);
  EXPECT_FALSE(Ask(kKey, "map")) << "an address that may not connect";
}
