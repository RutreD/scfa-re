// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
//
// What keeps a wrong release from the players (tools/release/Release.cmake): the version that its programs report, the
// data that they carry, the C library that they need, its replay checks, and the list by which a game installs it.
#include "tools/release/check/EmbeddedData.h"
#include "tools/release/check/GlibcVersions.h"
#include "tools/release/check/Manifest.h"
#include "tools/release/check/ParityGate.h"
#include "tools/release/check/ProgramVersion.h"

#include "online/Json.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <map>
#include <string>
#include <string_view>
#include <vector>

#include <gtest/gtest.h>

namespace
{
  using scfa::release::Failure;
  using scfa::release::Words;
  namespace data = scfa::release::data;
  namespace glibc = scfa::release::glibc;
  namespace manifest = scfa::release::manifest;
  namespace parity = scfa::release::parity;
  namespace version = scfa::release::version;

  const std::string kTag = "2026.11.017";

  /**
   * Writes <value> at <at>, low byte first, and makes room for it.
   */
  template <class Whole>
  void Put(
    std::string& bytes,
    std::size_t at,
    Whole value
  )
  {
    if (bytes.size() < at + sizeof(Whole)) {
      bytes.resize(at + sizeof(Whole));
    }
    for (std::size_t index = 0; index < sizeof(Whole); ++index) {
      bytes[at + index] = static_cast<char>(std::uint64_t{value} >> (8 * index));
    }
  }

  std::string Wide(
    std::string_view text
  )
  {
    std::string wide;
    for (const char letter : text) {
      Put(wide, wide.size(), static_cast<std::uint16_t>(letter));
    }
    return wide;
  }

  /**
   * What a program says of its version: in its label, in Git's words, and in the text and numbers of its resource.
   */
  struct Said
  {
    std::string label = kTag;
    std::string git = kTag;
    std::string resource = kTag;
    std::array<std::uint16_t, 4> numbers{2026, 11, 17, 0};
  };

  std::string ProgramThatSays(
    const Said& said
  )
  {
    using namespace std::string_literals;
    std::string bytes =
      "MZ\0\0scfa-re, Draiget & contributors, build "s + said.label + " x64\0"s + said.git + "\0-dirty\0"s;
    Put(bytes, bytes.size(), std::uint32_t{0xFEEF04BD});
    Put(bytes, bytes.size(), std::uint32_t{0x00010000});
    for (int twice = 0; twice < 2; ++twice) {
      for (const std::size_t index : {1, 0, 3, 2}) {
        Put(bytes, bytes.size(), said.numbers[index]);
      }
    }
    return bytes + Wide("ProductVersion") + std::string(4, '\0') + Wide(said.resource) + std::string(4, '\0');
  }

  TEST(
    ReleaseVersion,
    TheTagItselfPasses
  )
  {
    for (const std::string& tag : {kTag, kTag + "-nightly"}) {
      const std::string program = ProgramThatSays({.label = tag, .git = tag, .resource = tag});
      EXPECT_TRUE(version::IsTag(tag));
      EXPECT_EQ(version::Problems(program, tag), Words{});
      EXPECT_EQ(version::ResourceProblems(program, tag), Words{});
    }
    for (const char* const tag : {"2026.11.17", "v2026.11.017", "2026.11.017-dirty", "2026.11.017 ", ""}) {
      EXPECT_FALSE(version::IsTag(tag)) << tag;
    }
  }

  TEST(
    ReleaseVersion,
    AnotherOneIsRefusedWhereverItStands
  )
  {
    const std::string dirty = kTag + "-51b37d2-dirty";
    EXPECT_EQ(
      version::Problems(ProgramThatSays({.label = dirty}), kTag),
      (Words{"reports 2026.11.017-51b37d2-dirty, not 2026.11.017", "holds 2026.11.017-51b37d2-dirty"})
    );
    for (const std::string& other :
         {std::string("2026.11.016"), std::string("2026.11.016-a48d131"), kTag + "-nightly"}) {
      EXPECT_EQ(version::Problems(ProgramThatSays({.label = other}), kTag).size(), 1u) << other;
    }
    EXPECT_EQ(version::Problems(ProgramThatSays({}), kTag + "-nightly").size(), 1u);
    EXPECT_EQ(version::Problems(ProgramThatSays({.git = kTag + "-dirty"}), kTag), Words{"holds 2026.11.017-dirty"});
    EXPECT_EQ(version::Problems(ProgramThatSays({.resource = dirty}), kTag), Words{"holds " + dirty});
    EXPECT_EQ(version::Problems("MZ nothing here", kTag), Words{"no version label found"});
  }

  TEST(
    ReleaseVersion,
    TheResourceHasItsTextAndItsNumbers
  )
  {
    EXPECT_EQ(
      version::ResourceProblems(ProgramThatSays({.resource = "2026.11.016"}), kTag),
      Words{"has ProductVersion 2026.11.016, not 2026.11.017"}
    );
    EXPECT_EQ(
      version::ResourceProblems(ProgramThatSays({.numbers = {}}), kTag),
      (Words{"has the file version 0.0.0.0, not 2026.11.17.0", "has the product version 0.0.0.0, not 2026.11.17.0"})
    );
    EXPECT_EQ(version::ResourceProblems("MZ", kTag), Words{"has no version resource"});
  }

  /**
   * A program for Windows that has nothing but resources of the kind RCDATA.
   */
  std::string ProgramWith(
    const std::map<std::string, std::string>& resources,
    bool x86
  )
  {
    constexpr std::uint32_t kAddress = 0x1000;
    constexpr std::uint32_t kFlag = 0x80000000;
    constexpr std::size_t kStart = 0x400;
    std::string section;
    const auto directory = [&](std::size_t at, std::size_t named, std::size_t numbered) {
      Put(section, at + 12, static_cast<std::uint16_t>(named));
      Put(section, at + 14, static_cast<std::uint16_t>(numbered));
    };
    const auto entry = [&](std::size_t at, std::uint64_t key, std::uint64_t target) {
      Put(section, at, static_cast<std::uint32_t>(key));
      Put(section, at + 4, static_cast<std::uint32_t>(target));
    };
    // Two kinds, so that the right one is not the first; then the names; for each its one language and its data.
    const std::size_t names = 16 + 2 * 8;
    directory(0, 0, 2);
    entry(16, 3, names);
    entry(24, 10, kFlag | names);
    directory(names, resources.size(), 0);
    std::size_t next = names + 16 + 8 * resources.size();
    std::size_t at = names + 16;
    for (const auto& [name, bytes] : resources) {
      const std::size_t language = next;
      const std::size_t leaf = language + 24;
      const std::size_t text = leaf + 16;
      const std::size_t own = text + 2 + 2 * name.size();
      entry(at, kFlag | text, kFlag | language);
      at += 8;
      directory(language, 0, 1);
      entry(language + 16, 0x409, leaf);
      Put(section, leaf, static_cast<std::uint32_t>(kAddress + own));
      Put(section, leaf + 4, static_cast<std::uint32_t>(bytes.size()));
      Put(section, text, static_cast<std::uint16_t>(name.size()));
      section.resize(text + 2);
      section += Wide(name) + bytes;
      next = section.size();
    }

    std::string program = "MZ";
    Put(program, 0x3C, std::uint32_t{0x40});
    program += std::string("PE\0\0", 4);
    const std::size_t optional = 0x58;
    const std::size_t directories = optional + (x86 ? 96 : 112);
    Put(program, 0x46, std::uint16_t{1});
    Put(program, 0x54, static_cast<std::uint16_t>(directories + 128 - optional));
    Put(program, optional, static_cast<std::uint16_t>(x86 ? 0x10B : 0x20B));
    Put(program, directories + 16, kAddress);
    const std::size_t table = directories + 128;
    Put(program, table + 8, static_cast<std::uint32_t>(section.size()));
    Put(program, table + 12, kAddress);
    Put(program, table + 16, static_cast<std::uint32_t>(section.size()));
    Put(program, table + 20, static_cast<std::uint32_t>(kStart));
    program.resize(kStart);
    return program + section;
  }

  TEST(
    EmbeddedData,
    TheResourceIsFoundInAProgramOfEachKind
  )
  {
    for (const bool x86 : {false, true}) {
      const std::string program = ProgramWith({{"FAF_DXC", "dlls"}, {"SCFA_DATA", "the data"}, {"Z", ""}}, x86);
      EXPECT_EQ(data::Resource(program, data::kResource), "the data");
      EXPECT_EQ(data::Resource(program, "SCFA_DAT"), std::nullopt);
      EXPECT_THROW(static_cast<void>(data::Resource(program.substr(0, 0x420), data::kResource)), Failure);
    }
    EXPECT_EQ(data::Resource(ProgramWith({{"FAF_DXC", "dlls"}}, false), data::kResource), std::nullopt);
    for (const char* const text : {"", "MZ", "not a program"}) {
      EXPECT_THROW(static_cast<void>(data::Resource(text, data::kResource)), Failure) << text;
    }
  }

  TEST(
    EmbeddedData,
    AFileOfTheCommitThatIsMissingOrOlderIsNamed
  )
  {
    using namespace std::string_literals;
    const data::Files own{
      {"lua/options.lua", "-- a hook\nlocal x = 1\n"}, {"water_hd.fx", "float4 main()\n"}, {"streak.dds", "DDS \0\n\1"s}
    };
    data::Files carried = own;
    carried["fonts/Face.ttf"] = "face";
    EXPECT_EQ(data::Problems(carried, own), Words{});
    carried["lua/options.lua"] = "-- a hook\r\nlocal x = 1\r\n"; // from a checkout on Windows
    EXPECT_EQ(data::Problems(carried, own), Words{});
    carried["lua/options.lua"] = "-- an older hook\n";
    carried.erase("water_hd.fx");
    carried.erase("fonts/Face.ttf");
    carried["textures/unit.dds"] = "DDS";
    EXPECT_EQ(
      data::Problems(carried, own),
      (Words{
        "holds another lua/options.lua than the commit",
        "lacks water_hd.fx",
        "has not the interface's typeface (fonts/)",
      })
    );
  }

  /**
   * A library for Linux that needs these versions of one other library.
   */
  std::string LibraryThatNeeds(
    const Words& versions
  )
  {
    constexpr std::size_t kDynamic = 0x100;
    constexpr std::size_t kNeeds = 0x200;
    constexpr std::size_t kNames = 0x400;
    constexpr std::uint64_t kAddress = 0x10000;
    std::string bytes = "\x7F"
                        "ELF\x02\x01";
    Put(bytes, 0x20, std::uint64_t{0x40});
    Put(bytes, 0x36, std::uint16_t{56});
    Put(bytes, 0x38, std::uint16_t{2});
    std::string names("\0libc.so.6\0", 11);
    Put(bytes, kNeeds + 2, static_cast<std::uint16_t>(versions.size()));
    Put(bytes, kNeeds + 4, std::uint32_t{1});
    Put(bytes, kNeeds + 8, std::uint32_t{16});
    for (std::size_t index = 0; index < versions.size(); ++index) {
      const std::size_t at = kNeeds + 16 + 16 * index;
      Put(bytes, at + 8, static_cast<std::uint32_t>(names.size()));
      Put(bytes, at + 12, std::uint32_t{16});
      names += versions[index] + '\0';
    }
    std::size_t at = kDynamic;
    for (const auto& [tag, value] : std::initializer_list<std::pair<std::uint64_t, std::uint64_t>>{
           {5, kAddress + kNames}, {0x6FFFFFFE, kAddress + kNeeds}, {0x6FFFFFFF, 1}, {0, 0}
         }) {
      Put(bytes, at, tag);
      Put(bytes, at + 8, value);
      at += 16;
    }
    bytes.resize(kNames);
    bytes += names;
    const auto segment = [&](std::size_t header, std::uint32_t kind, std::size_t offset, std::size_t size) {
      Put(bytes, header, kind);
      Put(bytes, header + 8, std::uint64_t{offset});
      Put(bytes, header + 16, kAddress + offset);
      Put(bytes, header + 32, std::uint64_t{size});
    };
    segment(0x40, 1, 0, bytes.size());
    segment(0x40 + 56, 2, kDynamic, at - kDynamic);
    return bytes;
  }

  TEST(
    GlibcVersions,
    ANewerOneIsRefusedUntilItsNeedIsWeak
  )
  {
    std::string bytes = LibraryThatNeeds({"GLIBC_2.2.5", "GLIBC_2.38", "GLIBC_2.34", "GLIBC_PRIVATE", "OTHER_9.9"});
    const std::string before = bytes;
    glibc::Answer answer = glibc::Look(bytes, "2.34", false);
    EXPECT_EQ(answer.refused, Words{"needs GLIBC_2.38 (libc.so.6), newer than 2.34"});
    EXPECT_EQ(answer.newest, "GLIBC_2.34");
    EXPECT_EQ(bytes, before) << "a look changed the file";

    answer = glibc::Look(bytes, "2.34", true);
    EXPECT_EQ(answer.refused, Words{});
    EXPECT_EQ(answer.weakened, Words{"libc.so.6 GLIBC_2.38"});
    std::size_t changed = 0;
    for (std::size_t at = 0; at < bytes.size(); ++at) {
      changed += bytes[at] != before[at] ? 1 : 0;
    }
    EXPECT_EQ(changed, 1u);

    answer = glibc::Look(bytes, "2.34", false);
    EXPECT_EQ(answer.refused, Words{});
    EXPECT_EQ(answer.weakened, Words{});
    EXPECT_EQ(answer.newest, "GLIBC_2.34");
    EXPECT_EQ(glibc::Look(bytes, "2.4", false).refused, Words{"needs GLIBC_2.34 (libc.so.6), newer than 2.4"});
  }

  TEST(
    GlibcVersions,
    AFileThatCannotBeReadIsNoPass
  )
  {
    std::string text = "#!/bin/sh";
    EXPECT_THROW(static_cast<void>(glibc::Look(text, "2.34", false)), Failure);
    std::string half = LibraryThatNeeds({"GLIBC_2.38"}).substr(0, 0x210);
    EXPECT_THROW(static_cast<void>(glibc::Look(half, "2.34", false)), Failure);
  }

  scfa::online::JsonNode ReportOf(
    std::initializer_list<std::pair<const char*, int>> verdicts
  )
  {
    std::string text;
    int id = 28900000;
    for (const auto& [verdict, count] : verdicts) {
      for (int index = 0; index < count; ++index) {
        text += std::format(R"({}{{"id": {}, "verdict": "{}"}})", text.empty() ? "" : ",", --id, verdict);
      }
    }
    return scfa::online::ParseJson(R"({"replays": [)" + text + "]}").value();
  }

  TEST(
    ParityGate,
    MoreThanFiveNewDesyncsInAHundredStopARelease
  )
  {
    parity::Verdict verdict =
      parity::Decide(ReportOf({{"desync", 5}, {"pass", 94}, {"expected-desync", 1}, {"crash", 40}}));
    EXPECT_TRUE(verdict.publish);
    EXPECT_EQ(
      verdict.line,
      "5 new desyncs in 100 replays played (5.00 %, limit 5 %): 28899995, 28899996, 28899997, 28899998, 28899999: "
      "publishing."
    );
    verdict = parity::Decide(ReportOf({{"desync", 6}, {"pass", 94}}));
    EXPECT_FALSE(verdict.publish);
    EXPECT_TRUE(verdict.line.ends_with(": nothing to publish.")) << verdict.line;
    EXPECT_TRUE(parity::Decide(ReportOf({{"desync", 21}, {"pass", 9}})).line.contains("28899998, ...: "));
    EXPECT_FALSE(parity::Decide(ReportOf({{"crash", 3}, {"timeout", 1}})).publish) << "nothing was compared";
    EXPECT_FALSE(parity::Decide(ReportOf({})).publish);
  }

  manifest::Release ReleaseWith(
    const Words& files
  )
  {
    manifest::Release release;
    release.tag = "2026.12.011";
    release.commit = std::string(40, '0');
    release.written = "2026-12-25T14:39:02Z";
    for (const std::string& file : files) {
      release.digests[file] = std::string(64, 'a');
    }
    return release;
  }

  TEST(
    ReleaseList,
    TheUpdaterFindsOnlyThePackageThatEveryComputerRuns
  )
  {
    const std::map<std::string, std::string> everybody{
      {"scfa-engine-1-x64.zip", "windows-x64"},
      {"scfa-engine-1-x86.zip", "windows-x86"},
      {"scfa-engine-1-linux-x64.tar.gz", "linux-x64"},
      {"scfa-engine-1-android-arm64.apk", "android-arm64"},
      {"scfa-engine-1-macos-arm64.zip", "macos-arm64"},
    };
    Words names{
      "scfa-engine-1-x64-x86-64-v3.zip", "scfa-engine-1-linux-x64-x86-64-v3.tar.gz", "main.exe", "scfa-re-setup.exe"
    };
    for (const auto& [name, system] : everybody) {
      names.push_back(name);
    }
    manifest::Release release = ReleaseWith(names);
    release.sizes["main.exe"] = 5'000'000'000;
    const scfa::online::JsonNode list = scfa::online::ParseJson(manifest::Write(release)).value();
    std::map<std::string, std::string> found;
    for (const auto& [name, file] : list.Get("files")->members) {
      EXPECT_EQ(file.String("sha256"), std::string(64, 'a'));
      if (file.Get("package") != nullptr) {
        found[name] = file.String("package");
      }
    }
    EXPECT_EQ(found, everybody);
    EXPECT_EQ(list.Get("files")->members.size(), names.size());
    EXPECT_EQ(list.Get("files")->Get("scfa-re-setup.exe")->String("setup"), "windows");
    EXPECT_EQ(list.Get("files")->Get("main.exe")->String("size"), "5000000000");
  }

  TEST(
    ReleaseList,
    OnlyAReleaseIsMarkedForFafDevelop
  )
  {
    const auto channel = [](const std::string& tag, const std::string& mark) {
      manifest::Release release = ReleaseWith({});
      release.tag = tag;
      release.mark = mark;
      return scfa::online::ParseJson(manifest::Write(release)).value().String("channel");
    };
    EXPECT_EQ(channel("2026.12.010-nightly", ""), "nightly");
    EXPECT_EQ(channel("2026.12.011", ""), "release");
    EXPECT_EQ(channel("2026.12.011", "faf-develop"), "faf-develop");
    EXPECT_THROW(channel("2026.12.010-nightly", "faf-develop"), Failure);
    EXPECT_THROW(channel("2026.12.011", "faf"), Failure);
  }

  TEST(
    ReleaseList,
    NothingThatNobodyPlayedGoesOut
  )
  {
    const Words unproved{"scfa-engine-1-linux-x64-x86-64-v3-unproved.tar.gz", "scfa-engine-1-x86-unproved.zip"};
    EXPECT_EQ(
      manifest::Unproved({"zips/" + unproved[1], "zips/scfa-engine-1-x64.zip", "C:\\zips\\" + unproved[0]}), unproved
    );
    EXPECT_EQ(manifest::Unproved({"a-unproved/scfa-engine-1-x64.zip", "zips/scfa-re-setup.exe"}), Words{});
    for (const std::string& name : unproved) {
      EXPECT_THROW(static_cast<void>(manifest::Write(ReleaseWith({"scfa-engine-1-x64.zip", name}))), Failure) << name;
    }
  }

  TEST(
    ReleaseList,
    SaysWhichVersionsOfTheGameItWasTestedWith
  )
  {
    manifest::Release release = ReleaseWith({});
    release.compared = {3835, 3841};
    release.run = "517";
    manifest::ReadRange(
      "#define SCFA_FAF_GAME_VERSION_OLDEST 3835\r\n#define SCFA_FAF_GAME_VERSION_LATEST 3841 \n", release
    );
    release.report =
      scfa::online::ParseJson(
        R"({"settings": {"game_version": 3841}, "counts": {"pass": 352, "crash": 1}, "regressions": [28044601]})"
      )
        .value();
    EXPECT_EQ(manifest::Write(release), R"({
 "channel": "release",
 "commit": "0000000000000000000000000000000000000000",
 "faf_game_versions": {
  "latest": 3841,
  "oldest": 3835,
  "parity": {
   "3841": {
    "counts": {
     "crash": 1,
     "pass": 352
    },
    "new_failures": [
     28044601
    ],
    "run": "517"
   }
  },
  "replay_checked": [
   3835,
   3841
  ],
  "tested": [
   3841
  ]
 },
 "files": {},
 "schema": 1,
 "tag": "2026.12.011",
 "written": "2026-12-25T14:39:02Z"
}
)");
    EXPECT_EQ(
      manifest::Summary(release),
      "release.json: 2026.12.011 (release), 0 files, tested on 3841, replay checks 3835, 3841, patches 3835-3841"
    );
    EXPECT_THROW(manifest::ReadRange("#define SCFA_FAF_GAME_VERSION_OLDEST 3835\n", release), Failure);
    EXPECT_EQ(
      manifest::DigestsIn(std::string(64, 'a') + "  a.zip\n" + std::string(64, 'b') + " *b.exe\nnot a digest\n"),
      (std::map<std::string, std::string>{{"a.zip", std::string(64, 'a')}, {"b.exe", std::string(64, 'b')}})
    );
  }
} // namespace
