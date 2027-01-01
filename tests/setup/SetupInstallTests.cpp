// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// scfa-re-setup (tools/setup, issue #648): the command line, its small readers (sums, tags, Steam, glibc), unpacking,
// installing with its undo and keeping what it wrote over, updating, uninstalling, the signed release.json, and what
// the game's updater asks of it (--result, --relaunch-file, --adopt). Ported from the Go installer's tests.

#include <gtest/gtest.h>

#include <algorithm>

#include "SetupTestSupport.h"
#include "TestServer.h"

namespace
{
  using namespace scfa::setup;
  using namespace scfa::setup::test;

  bool Contains(
    const std::vector<std::string>& list,
    const std::string& item
  )
  {
    return std::ranges::find(list, item) != list.end();
  }

  /**
   * Installs `body` as a package of that tag, with no SHA256SUMS.txt beside it.
   */
  void InstallLocal(
    const System& s,
    const Options& o,
    const std::filesystem::path& src,
    const std::string& name,
    const std::vector<Entry>& entries,
    const bool sums = false
  )
  {
    const std::filesystem::path pkg = src / name;
    MakeZip(pkg, entries);
    std::error_code ignored;
    if (sums) {
      WriteSums(src, {name});
    } else {
      std::filesystem::remove(src / "SHA256SUMS.txt", ignored);
    }
    auto p = LocalPackage(s, pkg);
    ASSERT_TRUE(p.has_value()) << p.error();
    const auto installed = Install(s, o, *p);
    ASSERT_TRUE(installed.has_value()) << installed.error();
  }

  Options Quiet()
  {
    Options o;
    o.noShortcut = true;
    o.yes = true;
    return o;
  }
} // namespace

TEST(
  SetupArgs,
  ReadsFlagsAsGoDid
)
{
  const auto o = ParseArgs({"--check", "-version", "2026.11.015", "--faf-data=X", "-y", "--wait-pid", "42", "--adopt"});
  ASSERT_TRUE(o.has_value()) << o.error();
  EXPECT_TRUE(o->check);
  EXPECT_EQ(o->tag, "2026.11.015");
  EXPECT_EQ(o->fafData, "X");
  EXPECT_TRUE(o->yes);
  EXPECT_EQ(o->waitPid, 42);
  EXPECT_TRUE(o->adopt);
  EXPECT_EQ(ParseArgs({"--help"}).error(), "help");
  EXPECT_FALSE(ParseArgs({"stray"}).has_value());
  EXPECT_FALSE(ParseArgs({"--nope"}).has_value());
  EXPECT_FALSE(ParseArgs({"--dir"}).has_value());
  EXPECT_FALSE(ParseArgs({"--wait-pid", "x"}).has_value());
}

TEST(
  SetupReaders,
  SteamLibraries
)
{
  const std::string vdf =
    "\"libraryfolders\"\n{\n\t\"0\"\n\t{\n\t\t\"path\"\t\t\"C:\\\\Program Files (x86)\\\\Steam\"\n"
    "\t\t\"label\"\t\t\"\"\n\t}\n\t\"1\"\n\t{\n\t\t\"path\"\t\t\"G:\\\\games\"\n"
    "\t\t\"apps\" { \"9420\" \"123\" }\n\t}\n}";
  EXPECT_EQ(SteamLibraries(vdf), (std::vector<std::string>{R"(C:\Program Files (x86)\Steam)", R"(G:\games)"}));
}

TEST(
  SetupReaders,
  VulkanDrivers
)
{
  const TempDir none;
  const TempDir software;
  const TempDir card;
  EXPECT_EQ(FindVulkanDrivers({}), VulkanDrivers::None);
  EXPECT_EQ(FindVulkanDrivers({none / "not there", none.Path()}), VulkanDrivers::None);
  Write(software / "lvp_icd.x86_64.json", "{}");
  Write(software / "vk_swiftshader_icd.json", "{}");
  Write(software / "readme.txt", "no driver");
  EXPECT_EQ(FindVulkanDrivers({none.Path(), software.Path()}), VulkanDrivers::SoftwareOnly);
  Write(card / "radeon_icd.x86_64.json", "{}");
  EXPECT_EQ(FindVulkanDrivers({card.Path(), software.Path()}), VulkanDrivers::Card);
  EXPECT_EQ(FindVulkanDrivers({software.Path(), card.Path()}), VulkanDrivers::Card);
}

TEST(
  SetupReaders,
  ParseSums
)
{
  const std::string a(64, 'a');
  std::string b;
  for (int i = 0; i < 32; ++i) {
    b += "CD";
  }
  const auto got = ParseSums(a + "  scfa-engine-1-x64.zip\n" + b + " *main.exe\r\nnot a line\nzz  short\n");
  EXPECT_EQ(
    got, (std::map<std::string, std::string>{{"scfa-engine-1-x64.zip", a}, {"main.exe", scfa::update::Lower(b)}})
  );
}

TEST(
  SetupReaders,
  TagFromName
)
{
  EXPECT_EQ(TagFromName("scfa-engine-2026.11.015-x64.zip", "-x64.zip"), "2026.11.015");
  EXPECT_EQ(
    TagFromName("scfa-engine-2026.11.013-nightly-linux-x64.tar.gz", "-linux-x64.tar.gz"), "2026.11.013-nightly"
  );
  EXPECT_FALSE(TagFromName("scfa-engine-2026.11.015-x86.zip", "-x64.zip"));
  EXPECT_EQ(TagFromName("faf-engine-2026.11.015-x64.zip", "-x64.zip"), "2026.11.015");
  EXPECT_FALSE(TagFromName("scfa-engine--x64.zip", "-x64.zip"));
  EXPECT_FALSE(TagFromName("other.zip", "-x64.zip"));
}

TEST(
  SetupReaders,
  GlibcCheck
)
{
  struct Case
  {
    const char* out;
    const char* version;
    bool ok;
    bool newEnough;
  };
  for (const Case& c : {
         Case{"ldd (Ubuntu GLIBC 2.39-0ubuntu8.9) 2.39\nCopyright ...", "2.39", true, true},
         Case{"ldd (Debian GLIBC 2.31-13+deb11u5) 2.31\n", "2.31", true, false},
         Case{"ldd (GNU libc) 2.34\n", "2.34", true, true},
         Case{"ldd (GNU libc) 2.4\n", "2.4", true, false},
         Case{"musl libc (x86_64)\nVersion 1.2.4\n", "", false, false},
         Case{"", "", false, false},
       }) {
    const auto v = ParseLddVersion(c.out);
    EXPECT_EQ(v.has_value(), c.ok) << c.out;
    if (v) {
      EXPECT_EQ(*v, c.version);
      EXPECT_EQ(GlibcAtLeast(*v, 2, 34), c.newEnough) << *v;
    }
  }
}

TEST(
  SetupArchive,
  CleanEntry
)
{
  for (const auto& [in, want] : std::map<std::string, std::string>{
         {"./", ""}, {"./a/b.lua", "a/b.lua"}, {R"(scfa\lua\x.lua)", "scfa/lua/x.lua"}, {"dir/", "dir"}
       }) {
    const auto got = CleanEntry(in);
    ASSERT_TRUE(got.has_value()) << in;
    EXPECT_EQ(*got, want) << in;
  }
  for (const char* bad : {"../x", "a/../../x", "/etc/passwd", R"(C:\Windows\x)", R"(..\x)"}) {
    EXPECT_FALSE(CleanEntry(bad).has_value()) << bad;
  }
}

TEST(
  SetupArchive,
  ExtractZip
)
{
  TempDir dir;
  MakeZip(
    dir / "p.zip",
    {{"scfa/lua/", "", false, true}, {"scfa/lua/a.lua", "A"}, {R"(scfa\b.fx)", "B"}, {"main_x64.exe", "EXE"}}
  );
  const auto files = ExtractZip(dir / "p.zip", dir / "out");
  ASSERT_TRUE(files.has_value()) << files.error();
  EXPECT_EQ(*files, (std::vector<std::string>{"main_x64.exe", "scfa/b.fx", "scfa/lua/a.lua"}));
  const auto got = ReadAll(dir / "out");
  EXPECT_EQ(got.at("scfa/b.fx"), "B");
  EXPECT_EQ(got.at("main_x64.exe"), "EXE");

  MakeZip(dir / "evil.zip", {{"../escaped.txt", "x"}});
  EXPECT_FALSE(ExtractZip(dir / "evil.zip", dir / "out2").has_value());
  EXPECT_FALSE(Exists(dir / "escaped.txt"));
}

TEST(
  SetupArchive,
  ExtractTarGz
)
{
  TempDir dir;
  MakeTarGz(
    dir / "p.tar.gz",
    {{"./", "", false, true}, {"./ForgedAlliance", "ELF", true}, {"./scfa/", "", false, true}, {"./scfa/x.lua", "X"}}
  );
  const auto files = ExtractTarGz(dir / "p.tar.gz", dir / "out");
  ASSERT_TRUE(files.has_value()) << files.error();
  EXPECT_EQ(*files, (std::vector<std::string>{"ForgedAlliance", "scfa/x.lua"}));
  EXPECT_EQ(Read(dir / "out" / "ForgedAlliance"), "ELF");
#if SCFA_PLATFORM_POSIX
  const auto perms = std::filesystem::status(dir / "out" / "ForgedAlliance").permissions();
  EXPECT_NE(perms & std::filesystem::perms::owner_exec, std::filesystem::perms::none) << "lost its exec bits";
#endif
  MakeTarGz(dir / "link.tar.gz", {{"./link", "", false, false, true}});
  EXPECT_FALSE(ExtractTarGz(dir / "link.tar.gz", dir / "bad").has_value());
  MakeTarGz(dir / "up.tar.gz", {{"../../x", "x"}});
  EXPECT_FALSE(ExtractTarGz(dir / "up.tar.gz", dir / "bad").has_value());
}

TEST(
  SetupInstall,
  SwapInRollsBack
)
{
  TempDir dir;
  Write(dir / "a.txt", "old a");
  Write(dir / kStageName / "a.txt", "new a");
  // b.txt is listed but not staged, so its move fails after a.txt went in.
  EXPECT_FALSE(SwapIn(dir.Path(), dir / kStageName, dir / kBackupName, {"a.txt", "b.txt"}).has_value());
  EXPECT_EQ(Read(dir / "a.txt"), "old a");
}

class SetupInstallTest : public SetupTest
{};

/**
 * A release before 2026-12-08 put the engine's hook folder at fafengine/; later ones at scfa/. Updating from one to
 * the other leaves scfa/ and no trace of fafengine/, and the player's own files alone.
 */
TEST_F(
  SetupInstallTest,
  UpdateMovesHookFolderToScfa
)
{
  const System s = FakeSystem("-x64.zip", "main_x64.exe");
  TempDir src;
  InstallLocal(
    s,
    Quiet(),
    src.Path(),
    "scfa-engine-1.0-x64.zip",
    {{"main_x64.exe", "v1"}, {"fafengine/lua/a.lua", "a1"}, {"fafengine/effects/b.fx", "b1"}},
    true
  );
  Write(s.installDir / "mine.txt", "mine");
  InstallLocal(
    s,
    Quiet(),
    src.Path(),
    "scfa-engine-2.0-x64.zip",
    {{"main_x64.exe", "v2"}, {"scfa/lua/a.lua", "a2"}, {"scfa/effects/b.fx", "b2"}},
    true
  );
  auto got = ReadAll(s.installDir);
  got.erase(kRecordName);
  EXPECT_EQ(
    got,
    (std::map<std::string, std::string>{
      {"main_x64.exe", "v2"}, {"scfa/lua/a.lua", "a2"}, {"scfa/effects/b.fx", "b2"}, {"mine.txt", "mine"}
    })
  );
  EXPECT_FALSE(Exists(s.installDir / "fafengine"));
}

TEST_F(
  SetupInstallTest,
  InstallUpdateUninstall
)
{
  const System s = FakeSystem("-x64.zip", "main_x64.exe");
  TempDir src;
  InstallLocal(
    s,
    Quiet(),
    src.Path(),
    "scfa-engine-1.0-x64.zip",
    {{"main_x64.exe", "v1"}, {"scfa/old.lua", "old"}, {"scfa/keep.lua", "k1"}},
    true
  );
  // A file of the player's own in the folder is never touched.
  Write(s.installDir / "mine.txt", "mine");
  InstallLocal(
    s, Quiet(), src.Path(), "scfa-engine-2.0-x64.zip", {{"main_x64.exe", "v2"}, {"scfa/keep.lua", "k2"}}, true
  );
  const auto record = ReadRecord(s.installDir);
  ASSERT_TRUE(record.has_value());
  EXPECT_EQ(record->version, "2.0");
  auto got = ReadAll(s.installDir);
  got.erase(kRecordName);
  EXPECT_EQ(
    got, (std::map<std::string, std::string>{{"main_x64.exe", "v2"}, {"scfa/keep.lua", "k2"}, {"mine.txt", "mine"}})
  );
  ASSERT_TRUE(Uninstall(s, Quiet()).has_value());
  EXPECT_EQ(ReadAll(s.installDir), (std::map<std::string, std::string>{{"mine.txt", "mine"}}));
}

/**
 * Installing into a folder that already has files of the same names (FAF's bin for --x86, or a hand install) keeps
 * those originals through updates, and --uninstall puts them back.
 */
TEST_F(
  SetupInstallTest,
  OriginalsKeptAndRestored
)
{
  const System s = FakeSystem("-x86.zip", "main.exe");
  Write(s.installDir / "main.exe", "original main");
  Write(s.installDir / "scfa" / "x.lua", "original x");
  Write(s.installDir / "ForgedAlliance.exe", "FAF");
  const auto before = ReadAll(s.installDir);
  TempDir src;
  for (const std::string body : {"v1", "v2"}) {
    InstallLocal(
      s,
      Quiet(),
      src.Path(),
      "faf-engine-" + body + "-x86.zip",
      {{"main.exe", body}, {"scfa/x.lua", body}, {"dxil.dll", body}}
    );
  }
  const auto record = ReadRecord(s.installDir);
  ASSERT_TRUE(record.has_value());
  EXPECT_EQ(record->originals, (std::vector<std::string>{"main.exe", "scfa/x.lua"}));
  EXPECT_EQ(Read(s.installDir / "main.exe"), "v2");
  ASSERT_TRUE(Uninstall(s, Quiet()).has_value());
  EXPECT_EQ(ReadAll(s.installDir), before);
}

/**
 * An install made by the installer under its old name (faf-re-setup.json, .faf-re-setup-originals) is taken over: the
 * update keeps its originals and --uninstall still puts them back.
 */
TEST_F(
  SetupInstallTest,
  LegacyStateAdopted
)
{
  const System s = FakeSystem("-x86.zip", "main.exe");
  Write(s.installDir / "main.exe", "original main");
  const auto before = ReadAll(s.installDir);
  TempDir src;
  InstallLocal(s, Quiet(), src.Path(), "faf-engine-v1-x86.zip", {{"main.exe", "v1"}});
  std::filesystem::rename(s.installDir / kRecordName, s.installDir / kLegacyRecordName);
  std::filesystem::rename(s.installDir / kOriginalsName, s.installDir / kLegacyOriginalsName);
  InstallLocal(s, Quiet(), src.Path(), "faf-engine-v2-x86.zip", {{"main.exe", "v2"}});
  EXPECT_FALSE(Exists(s.installDir / kLegacyRecordName));
  EXPECT_FALSE(Exists(s.installDir / kLegacyOriginalsName));
  const auto record = ReadRecord(s.installDir);
  ASSERT_TRUE(record.has_value());
  EXPECT_EQ(record->version, "v2");
  EXPECT_EQ(record->originals, (std::vector<std::string>{"main.exe"}));
  ASSERT_TRUE(Uninstall(s, Quiet()).has_value());
  EXPECT_EQ(ReadAll(s.installDir), before);
}

TEST_F(
  SetupInstallTest,
  InstallRefusesBadChecksum
)
{
  const System s = FakeSystem("-x64.zip", "main_x64.exe");
  TempDir src;
  MakeZip(src / "scfa-engine-1.0-x64.zip", {{"main_x64.exe", "v1"}});
  Write(src / "SHA256SUMS.txt", std::string(64, '0') + "  scfa-engine-1.0-x64.zip\n");
  const auto p = LocalPackage(s, src / "scfa-engine-1.0-x64.zip");
  ASSERT_TRUE(p.has_value());
  const auto installed = Install(s, Quiet(), *p);
  ASSERT_FALSE(installed.has_value());
  EXPECT_NE(installed.error().find("checksum"), std::string::npos) << installed.error();
  EXPECT_FALSE(Exists(s.installDir / "main_x64.exe"));
}

TEST_F(
  SetupInstallTest,
  ResolveAndDownload
)
{
  TempDir dir;
  MakeZip(dir / "pkg.zip", {{"main_x64.exe", "engine"}});
  const std::string body = Read(dir / "pkg.zip");
  const std::string good = scfa::update::FileSha256(dir / "pkg.zip");
  std::string sums = good + "  scfa-engine-9.9-x64.zip\n";
  const std::string manifest =
    Read(WriteSignedManifest(dir.Path(), "9.9", TestSeed(), {{"scfa-engine-9.9-x64.zip", good}}));
  const std::string signature = Read(dir / "release.json.sig");
  std::mutex lock;
  TestServer server([&](const Request& r) {
    std::lock_guard<std::mutex> guard(lock);
    Response answer;
    if (r.path == "/dl/pkg") {
      answer.body = body;
    } else if (r.path == "/dl/sums") {
      answer.body = sums;
    } else if (r.path == "/dl/release") {
      answer.body = manifest;
    } else if (r.path == "/dl/sig") {
      answer.body = signature;
    } else {
      answer.status = 404;
    }
    return answer;
  });
  // The page names the server's own address.
  const std::string url = server.Url();
  TestServer page([&](const Request& r) {
    Response answer;
    if (r.path == "/repo/releases/latest") {
      answer.body = R"({"tag_name": "9.9", "assets": [{"name": "scfa-engine-9.9-x64.zip", "browser_download_url": ")" +
        url + R"(/dl/pkg", "size": )" + std::to_string(body.size()) +
        R"(}, {"name": "SHA256SUMS.txt", "browser_download_url": ")" + url +
        R"(/dl/sums"}, {"name": "release.json", "browser_download_url": ")" + url +
        R"(/dl/release"}, {"name": "release.json.sig", "browser_download_url": ")" + url + R"(/dl/sig"}]})";
    } else {
      answer.status = 404;
    }
    return answer;
  });
  CurrentHooks().githubApi = page.Url() + "/repo";

  const System s = FakeSystem("-x64.zip", "main_x64.exe");
  auto p = ResolvePackage(s, Options{});
  ASSERT_TRUE(p.has_value()) << p.error();
  EXPECT_EQ(p->tag, "9.9");
  EXPECT_EQ(p->sha256, good);
  const auto installed = Install(s, Quiet(), *p);
  ASSERT_TRUE(installed.has_value()) << installed.error();
  EXPECT_EQ(Read(s.installDir / "main_x64.exe"), "engine");
  // No leftovers from the download or the staging.
  for (const auto& entry : std::filesystem::directory_iterator(s.installDir)) {
    EXPECT_FALSE(moho::PathToUtf8(entry.path().filename()).starts_with(".scfa-re-setup")) << entry.path();
  }

  // A tag the release has no package for, and a tampered download.
  EXPECT_FALSE(ResolvePackage(FakeSystem("-x86.zip", "main.exe"), Options{}).has_value());
  {
    std::lock_guard<std::mutex> guard(lock);
    sums = std::string(64, '1') + "  scfa-engine-9.9-x64.zip\n";
  }
  EXPECT_FALSE(ResolvePackage(s, Options{}).has_value());
  {
    std::lock_guard<std::mutex> guard(lock);
    sums = good + "  scfa-engine-9.9-x64.zip\n";
  }
  p = ResolvePackage(s, Options{});
  ASSERT_TRUE(p.has_value()) << p.error();
  p->sha256 = std::string(64, '1');
  TempDir other;
  System elsewhere = s;
  elsewhere.installDir = other / "bin_x64";
  EXPECT_FALSE(Install(elsewhere, Quiet(), *p).has_value());
  EXPECT_FALSE(Exists(elsewhere.installDir / "main_x64.exe"));
}

/**
 * GitHub's API refuses a network that asked too often: setup finds the release by its download links then, with every
 * check it makes otherwise.
 */
TEST_F(
  SetupInstallTest,
  DownloadLinksWhenTheApiRefuses
)
{
  TempDir dir;
  MakeZip(dir / "pkg.zip", {{"main_x64.exe", "engine"}});
  const std::string body = Read(dir / "pkg.zip");
  const std::string good = scfa::update::FileSha256(dir / "pkg.zip");
  const std::string bad(64, '1');
  std::mutex lock;
  std::atomic<int> apiStatus = 403;
  std::atomic<int> linksAsked = 0;
  std::map<std::string, std::string> files;
  TestServer server([&](const Request& r) {
    std::lock_guard<std::mutex> guard(lock);
    if (r.path.starts_with("/api/")) {
      return Response{apiStatus.load(), "refused"};
    }
    ++linksAsked;
    const auto file = files.find(r.path);
    return file != files.end() ? Response{200, file->second} : Response{404};
  });
  CurrentHooks().githubApi = server.Url() + "/api";
  CurrentHooks().githubDownloads = server.Url() + "/releases";
  const System s = FakeSystem("-x64.zip", "main_x64.exe");
  // The release `tag` with these sums in its two files, as the newest one and under its own address.
  const auto publish = [&](const std::string& tag, const std::string& inSums, const std::string& inManifest) {
    const std::string name = "scfa-engine-" + tag + "-x64.zip";
    const std::string sums =
      bad + "  main_x64.exe\n" + bad + "  scfa-engine-" + tag + "-linux-x64.tar.gz\n" + inSums + "  " + name + "\n";
    const std::string manifest = Read(WriteSignedManifest(dir.Path(), tag, TestSeed(), {{name, inManifest}}));
    const std::string own = "/releases/download/" + tag + "/";
    std::lock_guard<std::mutex> guard(lock);
    files = {
      {"/releases/latest/download/SHA256SUMS.txt", sums},
      {own + "SHA256SUMS.txt", sums},
      {own + "release.json", manifest},
      {own + "release.json.sig", Read(dir / "release.json.sig")},
      {own + name, body},
    };
  };
  const auto resolve = [&](const std::string& asked) {
    Options o;
    o.tag = asked;
    return ResolvePackage(s, o);
  };
  const auto answerApi = [&](const int status) {
    std::lock_guard<std::mutex> guard(lock);
    apiStatus = status;
    linksAsked = 0;
  };

  publish("2026.12.006", good, good);
  for (const int status : {403, 429, 500, 200}) { // 200: an answer that isn't a release's page
    answerApi(status);
    for (const char* const asked : {"", "2026.12.006"}) {
      const auto p = resolve(asked);
      ASSERT_TRUE(p.has_value()) << status << " " << asked << ": " << p.error();
      EXPECT_EQ(p->tag, "2026.12.006");
      EXPECT_EQ(p->sha256, good);
      EXPECT_FALSE(p->manifest.empty());
    }
  }
  const auto p = resolve("");
  ASSERT_TRUE(p.has_value()) << p.error();
  const auto installed = Install(s, Quiet(), *p);
  ASSERT_TRUE(installed.has_value()) << installed.error();
  EXPECT_EQ(Read(s.installDir / "main_x64.exe"), "engine");

  // No package for this system, and a version that the links don't have.
  EXPECT_FALSE(ResolvePackage(FakeSystem("-x86.zip", "main.exe"), Options{}).has_value());
  EXPECT_FALSE(resolve("2026.12.005").has_value());

  // The checks hold: the two lists disagree, the signature is another's, release.json or its signature is missing.
  publish("2026.12.006", bad, good);
  EXPECT_FALSE(resolve("").has_value());
  publish("2026.12.006", good, good);
  CurrentHooks().releaseKey = moho::kReleaseSigningKey;
  EXPECT_FALSE(resolve("").has_value());
  CurrentHooks().releaseKey = moho::Ed25519PublicKey(TestSeed());
  EXPECT_TRUE(resolve("").has_value());
  for (const char* const missing : {"release.json", "release.json.sig"}) {
    publish("2026.12.006", good, good);
    {
      std::lock_guard<std::mutex> guard(lock);
      files.erase(std::string("/releases/download/2026.12.006/") + missing);
    }
    EXPECT_FALSE(resolve("").has_value()) << missing;
    EXPECT_FALSE(resolve("2026.12.006").has_value()) << missing;
  }

  // A release from before signing goes by its own version only.
  publish("2026.11.015", good, good);
  EXPECT_FALSE(resolve("").has_value());
  EXPECT_TRUE(resolve("2026.11.015").has_value());

  // A release that the API doesn't know isn't looked for elsewhere.
  answerApi(404);
  EXPECT_FALSE(resolve("2026.11.015").has_value());
  EXPECT_EQ(linksAsked, 0);
}

/**
 * When the links fail too, the player reads what each answered and, for a refusal, what to do about it.
 */
TEST_F(
  SetupInstallTest,
  SaysWhatToDoWhenGithubRefuses
)
{
  std::atomic<int> status = 403;
  TestServer server([&](const Request&) {
    return Response{status.load(), "refused"};
  });
  CurrentHooks().githubApi = server.Url() + "/api";
  CurrentHooks().githubDownloads = server.Url() + "/releases";
  const System s = FakeSystem("-x64.zip", "main_x64.exe");
  for (const int refusal : {403, 429, 500}) {
    status = refusal;
    const auto p = ResolvePackage(s, Options{});
    ASSERT_FALSE(p.has_value());
    const std::string code = "HTTP " + std::to_string(refusal);
    EXPECT_NE(p.error().find("/api/releases/latest answered " + code), std::string::npos) << p.error();
    EXPECT_NE(p.error().find("SHA256SUMS.txt answered " + code), std::string::npos) << p.error();
    EXPECT_EQ(p.error().find("within an hour") != std::string::npos, refusal != 500) << p.error();
  }
}

/**
 * A release without its signed release.json, or without the signature, isn't installed: a page somebody changed would
 * otherwise only have to leave them out. The releases from before signing go only by their own version.
 */
TEST_F(
  SetupInstallTest,
  AReleaseMustBeSigned
)
{
  const std::string sum(64, 'a');
  std::string tag;
  std::string extra;
  std::string url;
  TestServer server([&](const Request& r) {
    if (r.path == "/dl/sums") {
      return Response{200, sum + "  scfa-engine-" + tag + "-x64.zip\n"};
    }
    if (r.path.starts_with("/repo/releases/")) {
      return Response{
        200,
        R"({"tag_name": ")" + tag + R"(", "assets": [{"name": "scfa-engine-)" + tag +
          R"(-x64.zip", "browser_download_url": ")" + url +
          R"(/dl/pkg", "size": 5}, {"name": "SHA256SUMS.txt", "browser_download_url": ")" + url + R"(/dl/sums"})" +
          extra + "]}"
      };
    }
    return Response{404};
  });
  url = server.Url();
  CurrentHooks().githubApi = url + "/repo";
  const System s = FakeSystem("-x64.zip", "main_x64.exe");
  const auto resolve = [&](const std::string& release, const std::string& asked, const std::string& assets) {
    tag = release;
    extra = assets;
    Options o;
    o.tag = asked;
    return ResolvePackage(s, o);
  };
  const std::string manifestOnly = R"(, {"name": "release.json", "browser_download_url": ")" + url + R"(/dl/none"})";
  const std::string signatureOnly =
    R"(, {"name": "release.json.sig", "browser_download_url": ")" + url + R"(/dl/none"})";
  for (const std::string& assets : {std::string(), manifestOnly, signatureOnly}) {
    const auto newest = resolve("2026.12.004", "", assets);
    ASSERT_FALSE(newest.has_value()) << assets;
    EXPECT_NE(newest.error().find("isn't signed"), std::string::npos) << newest.error();
    EXPECT_FALSE(resolve("2026.12.004", "2026.12.004", assets).has_value()) << assets;
    EXPECT_FALSE(resolve("2026.11.016", "2026.11.016", assets).has_value()) << assets;
  }
  // The newest release can't be one from before signing, and the page must be the version asked for.
  EXPECT_FALSE(resolve("2026.11.015", "", "").has_value());
  EXPECT_FALSE(resolve("2026.11.015", "2026.12.004", "").has_value());
  for (const char* const old : {"2026.11.015", "2026.11.001-nightly", "2026.05.11.001-nightly", "v1.1.2"}) {
    const auto p = resolve(old, old, "");
    ASSERT_TRUE(p.has_value()) << old << ": " << p.error();
    EXPECT_EQ(p->sha256, sum);
  }
  for (const char* const odd : {"2026", "2026.11", "x", "2026.11.x", "2027.01.001", "-1.1.1"}) {
    EXPECT_FALSE(resolve(odd, odd, "").has_value()) << odd;
  }
}

/**
 * An update (--no-shortcut, as the game's updater runs it) remakes the shortcuts an earlier install made while the
 * player still has one, and removes the old ones the new set doesn't hold; a player who deleted them gets none back.
 */
TEST_F(
  SetupInstallTest,
  UpdateRefreshesShortcuts
)
{
  TempDir links;
  std::string next;
  CurrentHooks().makeShortcuts =
    [&](const System&, const ShortcutWanted& wanted) -> std::expected<std::vector<std::string>, std::string> {
    if (!wanted(links.Path())) {
      return {};
    }
    const std::filesystem::path l = links / next;
    Write(l, "link");
    return std::vector<std::string>{moho::PathToUtf8(l)};
  };
  const System s = FakeSystem("-x64.zip", "main_x64.exe");
  TempDir src;
  Options withShortcut;
  withShortcut.yes = true;
  next = "old.lnk";
  InstallLocal(s, withShortcut, src.Path(), "scfa-engine-v1-x64.zip", {{"main_x64.exe", "v1"}});
  next = "new.lnk";
  InstallLocal(s, Quiet(), src.Path(), "scfa-engine-v2-x64.zip", {{"main_x64.exe", "v2"}});
  EXPECT_FALSE(Exists(links / "old.lnk"));
  EXPECT_TRUE(Exists(links / "new.lnk"));
  const auto record = ReadRecord(s.installDir);
  ASSERT_TRUE(record.has_value());
  EXPECT_EQ(record->shortcuts, (std::vector<std::string>{moho::PathToUtf8(links / "new.lnk")}));
  // The player deleted the shortcut: the next update leaves it deleted.
  std::filesystem::remove(links / "new.lnk");
  next = "newer.lnk";
  InstallLocal(s, Quiet(), src.Path(), "scfa-engine-v3-x64.zip", {{"main_x64.exe", "v3"}});
  EXPECT_FALSE(Exists(links / "newer.lnk"));
}

/**
 * Each folder for itself: a player who keeps the menu's shortcut and removed the desktop's doesn't find the desktop's
 * again after an update. A desktop that moved with its shortcut (OneDrive takes it over) still has its own.
 */
TEST_F(
  SetupInstallTest,
  UpdateRemakesOnlyTheShortcutsThatAreStillThere
)
{
  TempDir places;
  const std::filesystem::path menu = places / "menu";
  std::filesystem::path desktop = places / "desktop";
  std::string version;
  CurrentHooks().makeShortcuts =
    [&](const System&, const ShortcutWanted& wanted) -> std::expected<std::vector<std::string>, std::string> {
    std::vector<std::string> made;
    for (const std::filesystem::path& folder : {desktop, menu}) {
      if (wanted(folder)) {
        Write(folder / "game.lnk", version);
        made.push_back(moho::PathToUtf8(folder / "game.lnk"));
      }
    }
    return made;
  };
  const System s = FakeSystem("-x64.zip", "main_x64.exe");
  TempDir src;
  const auto install = [&](const Options& o, const std::string& as) {
    version = as;
    InstallLocal(s, o, src.Path(), "scfa-engine-" + as + "-x64.zip", {{"main_x64.exe", as}});
  };
  Options withShortcuts;
  withShortcuts.yes = true;
  install(withShortcuts, "v1");
  ASSERT_TRUE(Exists(desktop / "game.lnk"));
  ASSERT_TRUE(Exists(menu / "game.lnk"));

  std::filesystem::rename(desktop, places / "moved");
  desktop = places / "moved";
  install(Quiet(), "v2");
  EXPECT_EQ(Read(desktop / "game.lnk"), "v2");
  EXPECT_EQ(Read(menu / "game.lnk"), "v2");

  std::filesystem::remove(desktop / "game.lnk");
  install(Quiet(), "v3");
  EXPECT_FALSE(Exists(desktop / "game.lnk"));
  EXPECT_EQ(Read(menu / "game.lnk"), "v3");

  install(withShortcuts, "v4"); // the player runs setup: both again
  EXPECT_EQ(Read(desktop / "game.lnk"), "v4");
  std::filesystem::remove(menu / "game.lnk");
  install(Quiet(), "v5");
  EXPECT_EQ(Read(desktop / "game.lnk"), "v5");
  EXPECT_FALSE(Exists(menu / "game.lnk"));
}

/**
 * A faf-uid an older setup put next to the engine (recorded in extras) goes with the next install; other extras stay,
 * and an uninstall still removes them.
 */
TEST_F(
  SetupInstallTest,
  InstallRemovesTheOldUid
)
{
  const System s = FakeSystem("-x64.zip", "main_x64.exe");
  TempDir src;
  InstallLocal(s, Quiet(), src.Path(), "scfa-engine-2026.12.001-x64.zip", {{"main_x64.exe", "exe 1"}});
  auto record = ReadRecord(s.installDir);
  ASSERT_TRUE(record.has_value());
  EXPECT_TRUE(record->extras.empty());
  Write(s.installDir / "faf-uid.exe", "faf-uid.exe");
  Write(s.installDir / "keep.txt", "keep.txt");
  record->extras = {"faf-uid.exe", "keep.txt"};
  ASSERT_TRUE(WriteRecord(s.installDir, *record).has_value());
  InstallLocal(s, Quiet(), src.Path(), "scfa-engine-2026.12.002-x64.zip", {{"main_x64.exe", "exe 2"}});
  record = ReadRecord(s.installDir);
  ASSERT_TRUE(record.has_value());
  EXPECT_FALSE(Exists(s.installDir / "faf-uid.exe"));
  EXPECT_TRUE(Contains(record->extras, "keep.txt"));
  EXPECT_FALSE(Contains(record->extras, "faf-uid.exe"));
  ASSERT_TRUE(Uninstall(s, Quiet()).has_value());
  EXPECT_FALSE(Exists(s.installDir / "keep.txt"));
}

/**
 * A signed release.json gives the package's checksum; a changed file, another key's signature, another release's
 * manifest, or a manifest that disagrees with SHA256SUMS.txt is refused.
 */
TEST_F(
  SetupInstallTest,
  ManifestChecks
)
{
  const System s = FakeSystem("-x64.zip", "main_x64.exe");
  TempDir src;
  const std::string name = "scfa-engine-2026.11.017-x64.zip";
  MakeZip(src / name, {{"main_x64.exe", "new"}});
  const std::string sum = scfa::update::FileSha256(src / name);
  auto path = WriteSignedManifest(src.Path(), "2026.11.017", TestSeed(), {{name, sum}});
  auto p = LocalPackage(s, src / name);
  ASSERT_TRUE(p.has_value());
  ASSERT_TRUE(ApplyManifest(*p, path).has_value());
  EXPECT_EQ(p->sha256, sum);

  const auto fresh = [&] {
    Package q;
    q.tag = "2026.11.017";
    q.name = name;
    return q;
  };
  // The same bytes, one changed.
  std::string text = Read(path);
  text.replace(text.find("2026.11.017"), 11, "2026.11.018");
  Write(path, text);
  Package q = fresh();
  EXPECT_FALSE(ApplyManifest(q, path).has_value());
  // Signed by another key.
  moho::Ed25519Key other = TestSeed();
  other[0] ^= 1;
  path = WriteSignedManifest(src.Path(), "2026.11.017", other, {{name, sum}});
  q = fresh();
  EXPECT_FALSE(ApplyManifest(q, path).has_value());
  // Another release's manifest.
  path = WriteSignedManifest(src.Path(), "2026.11.016", TestSeed(), {{name, sum}});
  q = fresh();
  EXPECT_FALSE(ApplyManifest(q, path).has_value());
  // A sum from SHA256SUMS.txt that differs.
  path = WriteSignedManifest(src.Path(), "2026.11.017", TestSeed(), {{name, sum}});
  q = fresh();
  q.sha256 = std::string(64, '0');
  EXPECT_FALSE(ApplyManifest(q, path).has_value());
}

// --adopt: an install over a hand install keeps nothing aside, and --uninstall then leaves the folder empty.
TEST_F(
  SetupInstallTest,
  AdoptKeepsNoOriginals
)
{
  const System s = FakeSystem("-x64.zip", "main_x64.exe");
  Write(s.installDir / "main_x64.exe", "hand install");
  TempDir src;
  Options o = Quiet();
  o.adopt = true;
  InstallLocal(
    s, o, src.Path(), "scfa-engine-2026.11.017-x64.zip", {{"main_x64.exe", "new"}, {"scfa/a.lua", "a"}}, true
  );
  const auto record = ReadRecord(s.installDir);
  ASSERT_TRUE(record.has_value());
  EXPECT_TRUE(record->originals.empty());
  EXPECT_FALSE(Exists(s.installDir / kOriginalsName));
  Options yes;
  yes.yes = true;
  ASSERT_TRUE(Uninstall(s, yes).has_value());
  EXPECT_TRUE(ReadAll(s.installDir).empty());
}

/**
 * No relaunch file: nothing starts. A file that names nothing: an error, and the file goes.
 */
TEST_F(
  SetupInstallTest,
  RelaunchFile
)
{
  TempDir dir;
  EXPECT_TRUE(Relaunch(dir / "relaunch.json").has_value());
  Write(dir / "bad.json", R"({"args": ["/init", "x"]})");
  EXPECT_FALSE(Relaunch(dir / "bad.json").has_value());
  EXPECT_FALSE(Exists(dir / "bad.json"));
}

// --result gets the outcome of a run that fails, with why.
TEST_F(
  SetupInstallTest,
  ResultFileOnFailure
)
{
  TempDir dir;
  Options o;
  o.dir = moho::PathToUtf8(dir / "engine");
  o.fafData = moho::PathToUtf8(dir / "no-faf");
  o.yes = true;
  o.noShortcut = true;
  o.noGameFiles = true;
  o.resultFile = moho::PathToUtf8(dir / "result.json");
  o.package = moho::PathToUtf8(dir / "missing-x64.zip");
  EXPECT_NE(RunUpdate(o), 0);
  const auto result = scfa::online::ParseJson(Read(dir / "result.json"));
  ASSERT_TRUE(result.has_value());
  EXPECT_FALSE(result->Bool("ok"));
  EXPECT_FALSE(result->String("message").empty());
  EXPECT_EQ(result->String("tag"), "");
}

/**
 * An install from a signed release keeps its release.json and signature next to the exe, byte for byte (the engine
 * checks them before another program may run its lobby); an install without one leaves neither, nor does uninstall.
 */
TEST_F(
  SetupInstallTest,
  InstallKeepsSignedReleaseJson
)
{
  const System s = FakeSystem("-x64.zip", "main_x64.exe");
  TempDir src;
  const std::string v1 = "scfa-engine-2026.12.001-x64.zip";
  MakeZip(src / v1, {{"main_x64.exe", "v1"}});
  const auto path =
    WriteSignedManifest(src.Path(), "2026.12.001", TestSeed(), {{v1, scfa::update::FileSha256(src / v1)}});
  const auto installSigned = [&] {
    auto p = LocalPackage(s, src / v1);
    ASSERT_TRUE(p.has_value());
    ASSERT_TRUE(ApplyManifest(*p, path).has_value());
    const auto installed = Install(s, Quiet(), *p);
    ASSERT_TRUE(installed.has_value()) << installed.error();
  };
  installSigned();
  for (const char* name : {"release.json", "release.json.sig"}) {
    EXPECT_EQ(Read(s.installDir / name), Read(src / name)) << name;
  }
  auto record = ReadRecord(s.installDir);
  ASSERT_TRUE(record.has_value());
  EXPECT_TRUE(Contains(record->files, "release.json"));
  EXPECT_TRUE(Contains(record->files, "release.json.sig"));

  // A local package without a release.json: the old one would no longer describe the exe.
  const std::string v2 = "scfa-engine-2026.12.002-x64.zip";
  MakeZip(src / v2, {{"main_x64.exe", "v2"}});
  WriteSums(src.Path(), {v1, v2});
  auto p = LocalPackage(s, src / v2);
  ASSERT_TRUE(p.has_value());
  ASSERT_TRUE(Install(s, Quiet(), *p).has_value());
  EXPECT_FALSE(Exists(s.installDir / "release.json"));
  EXPECT_FALSE(Exists(s.installDir / "release.json.sig"));

  // Installed again from the signed release, then removed: nothing of it stays.
  installSigned();
  ASSERT_TRUE(Uninstall(s, Quiet()).has_value());
  EXPECT_TRUE(ReadAll(s.installDir).empty());
}

/**
 * A system without a release package (macOS) gets FAF's game files only: setup checks those files and the game's
 * folder, and nothing about an install folder, its room or an engine running there.
 */
TEST_F(
  SetupInstallTest,
  AGameFilesOnlySystemChecksNoInstallFolder
)
{
  Write(mFaf / "bin/init_faf.lua", "-- init");
  Write(mFaf / "gamedata/faf.nx2", "nx2");
  TempDir fa;
  std::filesystem::create_directories(fa / "gamedata");
  const auto names = [](const std::vector<Check>& checks) {
    std::vector<std::string> out;
    for (const Check& c : checks) {
      out.push_back(c.name);
    }
    return out;
  };

  System s = FakeSystem("", "scfa_client");
  s.faDir = fa.Path();
  s.gameFilesOnly = true;
  const std::vector<std::string> only = names(RunChecks(s));
  EXPECT_TRUE(Contains(only, "FAF's game files"));
  EXPECT_TRUE(Contains(only, "Forged Alliance"));
  for (const char* name : {"Install folder", "Free space", "Engine not running"}) {
    EXPECT_FALSE(Contains(only, name)) << name;
  }

  // A system that installs keeps them.
  System full = FakeSystem("-x64.zip", "main_x64.exe");
  full.faDir = fa.Path();
  EXPECT_TRUE(Contains(names(RunChecks(full)), "Install folder"));
}
