// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// scfa-re-setup (tools/setup, issue #648): the FAF sign-in it hands to the game, and FAF's game files it downloads
// for a computer without FAF's client, against a stand-in for FAF's sign-in, API and content server on 127.0.0.1.
// Ported from the Go installer's tests; how a single download survives the network is tested where it lives
// (tests/online/ResumableDownloadTests.cpp).

#include <gtest/gtest.h>

#include <algorithm>
#include <mutex>
#include <set>
#include <string>

#include "../FailedWrite.h"
#include "SetupTestSupport.h"
#include "TestServer.h"
#include "online/Url.h"
#include "platform/SecretStore.h"
#include "update/FafServers.h"

namespace
{
  using namespace scfa::setup;
  using namespace scfa::setup::test;

  std::string FormValue(
    const std::string& body,
    const std::string& key
  )
  {
    for (std::size_t at = 0; at <= body.size();) {
      std::size_t end = body.find('&', at);
      if (end == std::string::npos) {
        end = body.size();
      }
      const std::string pair = body.substr(at, end - at);
      if (pair.starts_with(key + "=")) {
        std::string value;
        const std::string raw = pair.substr(key.size() + 1);
        for (std::size_t i = 0; i < raw.size(); ++i) {
          if (raw[i] == '%' && i + 2 < raw.size()) {
            value += static_cast<char>(std::stoi(raw.substr(i + 1, 2), nullptr, 16));
            i += 2;
          } else {
            value += raw[i] == '+' ? ' ' : raw[i];
          }
        }
        return value;
      }
      at = end + 1;
    }
    return {};
  }

  /**
   * FAF's sign-in, API and content server, as far as setup uses them.
   */
  class FakeFaf
  {
  public:
    FakeFaf()
      : mServer([this](const Request& r) {
        return Answer(r);
      })
    {
      SetEnv("SCFA_ONLINE_OAUTH", mServer.Url());
      SetEnv("SCFA_ONLINE_API", mServer.Url());
    }

    void Add(
      const std::string& key,
      const int version,
      const std::string& content
    )
    {
      std::lock_guard<std::mutex> guard(lock);
      files.emplace_back(key, content);
      versions[key] = version;
    }

    std::mutex lock;
    std::vector<std::pair<std::string, std::string>> files; ///< "group/name" -> content, in list order
    std::map<std::string, int> versions;
    int polls = 0; ///< device-code polls answered "authorization_pending" before approval
    int pending = 0;
    std::vector<std::string> refreshes; ///< refresh tokens presented
    std::vector<std::string> downloads;
    int issued = 0;
    int lists = 0;    ///< file lists answered
    int gen = 0;      ///< the download permission the content server takes: "tok<gen>"
    int expireAt = 0; ///< after this many downloads the permission runs out once (0: never)
    int busy = 0;     ///< this many downloads are answered 503, as an overloaded server does

  private:
    Response Json(
      const int status,
      const std::string& body
    )
    {
      Response r;
      r.status = status;
      r.body = body;
      r.headers = "Content-Type: application/json\r\n";
      return r;
    }

    Response Answer(
      const Request& r
    )
    {
      std::lock_guard<std::mutex> guard(lock);
      const scfa::online::FafEndpoints game = scfa::update::GameEndpoints(scfa::update::FafServers()[0]);
      if (r.path == "/oauth2/device/auth") {
        if (FormValue(r.body, "client_id") != game.clientId || FormValue(r.body, "scope") != game.scopes) {
          return Json(400, R"({"error": "invalid_client"})");
        }
        return Json(
          200,
          R"({"device_code": "dev-1", "user_code": "ABCD-EFGH", "verification_uri_complete": ")" + mServer.Url() +
            R"(/device?user_code=ABCD-EFGH", "interval": 1, "expires_in": 600})"
        );
      }
      if (r.path == "/oauth2/token") {
        const std::string grant = FormValue(r.body, "grant_type");
        if (grant == "refresh_token") {
          refreshes.push_back(FormValue(r.body, "refresh_token"));
          if (!refreshes.back().starts_with("refresh-")) {
            return Json(400, R"({"error": "invalid_grant"})");
          }
        } else if (grant == "urn:ietf:params:oauth:grant-type:device_code") {
          if (FormValue(r.body, "device_code") != "dev-1") {
            return Json(400, R"({"error": "invalid_grant"})");
          }
          if (polls < pending) {
            ++polls;
            return Json(400, R"({"error": "authorization_pending"})");
          }
        } else {
          return Json(400, R"({"error": "unsupported_grant_type"})");
        }
        ++issued;
        return Json(
          200,
          R"({"access_token": "access", "refresh_token": "refresh-)" + std::to_string(issued) +
            R"(", "expires_in": 3600})"
        );
      }
      if (r.path == "/data/featuredMod") {
        if (r.Header("authorization") != "Bearer access") {
          return Json(401, "{}");
        }
        if (r.query.find("filter=technicalName==faf&") == std::string::npos) {
          return Json(200, R"({"data": []})");
        }
        return Json(200, R"({"data": [{"type": "featuredMod", "id": "0"}]})");
      }
      if (r.path == "/featuredMods/0/files/latest") {
        if (r.Header("authorization") != "Bearer access") {
          return Json(401, "{}");
        }
        std::string data;
        for (const auto& [key, content] : files) {
          const std::size_t slash = key.find('/');
          std::string md5 = Md5Of(content);
          for (char& c : md5) {
            c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
          }
          data += std::string(data.empty() ? "" : ", ") + R"({"type": "featuredModFile", "attributes": {"group": ")" +
            key.substr(0, slash) + R"(", "name": ")" + key.substr(slash + 1) + R"(", "md5": ")" + md5 +
            R"(", "version": )" + std::to_string(versions[key]) + R"(, "cacheableUrl": ")" + mServer.Url() +
            "/content/" + key + R"(", "hmacParameter": "verify", "hmacToken": "tok)" + std::to_string(gen) + "\"}}";
        }
        ++lists;
        return Json(200, R"({"data": [)" + data + "]}");
      }
      if (r.path.starts_with("/content/")) {
        if (r.Header("verify") != "tok" + std::to_string(gen)) {
          return Response{403, ""};
        }
        const std::string key = r.path.substr(9);
        downloads.push_back(key);
        if (expireAt > 0 && static_cast<int>(downloads.size()) == expireAt) {
          ++gen; // the permissions handed out so far run out
        }
        if (busy > 0) {
          --busy;
          return Response{503, ""};
        }
        for (const auto& [name, content] : files) {
          if (name == key) {
            return Response{200, content};
          }
        }
        return Response{404, ""};
      }
      return Response{404, ""};
    }

    TestServer mServer;
  };

  class SetupGameFilesTest : public SetupTest
  {
  protected:
    [[nodiscard]] std::filesystem::path TokenFile() const
    {
      return mData.Path() / "scfa-re" / "online" / "game.token";
    }

    [[nodiscard]] std::string SavedToken() const
    {
      const auto opened = platform::secret::Open(Read(TokenFile()));
      return opened ? *opened : std::string();
    }

    void SaveToken(
      const std::string& token
    ) const
    {
      const auto sealed = platform::secret::Seal(token, "scfa-re game login");
      ASSERT_TRUE(sealed.has_value());
      Write(TokenFile(), *sealed);
    }

    /**
     * A system whose FAF data folder and Forged Alliance folder are the test's own.
     */
    [[nodiscard]] System GameSystem()
    {
      System s;
      s.fafData = mFaf / "FAForever";
      s.faInstall = mFa.Path();
      std::filesystem::create_directories(mFa / "gamedata");
      return s;
    }

    TempDir mFa;
  };
} // namespace

// No saved sign-in: a device code, polled until approved; the refresh token goes to the game's token file.
TEST_F(
  SetupGameFilesTest,
  SignInByDeviceCode
)
{
  FakeFaf faf;
  faf.pending = 2;
  const auto token = SignIn();
  ASSERT_TRUE(token.has_value()) << token.error();
  EXPECT_EQ(*token, "access");
  EXPECT_EQ(faf.polls, 2);
  EXPECT_EQ(SavedToken(), "refresh-1");
}

/**
 * The sign-in an older build kept in faf-re/online moves to scfa-re/online, so the player stays signed in.
 */
TEST_F(
  SetupGameFilesTest,
  GameDataFolderMovesTheOldFolder
)
{
  Write(mData / "faf-re" / "online" / "game.token", "saved");
  EXPECT_EQ(scfa::update::GameDataFolder(), mData.Path() / "scfa-re" / "online");
  EXPECT_EQ(Read(mData / "scfa-re" / "online" / "game.token"), "saved");
  EXPECT_FALSE(Exists(mData / "faf-re" / "online"));
}

/**
 * Each server's second addresses are the same server: one sign-in for both, and nothing of the other server's.
 */
TEST_F(
  SetupGameFilesTest,
  AServersOtherAddressesShareItsSignIn
)
{
  ASSERT_EQ(scfa::update::FafServers().size(), 4u);
  EXPECT_STREQ(scfa::update::FafServers()[0].name, "main");
  std::set<std::string> names;
  for (const scfa::update::FafServer& server : scfa::update::FafServers()) {
    EXPECT_TRUE(names.insert(server.name).second) << server.name;
    const scfa::update::FafServer& base = scfa::update::FafServerNamed(server.base);
    EXPECT_STREQ(base.name, server.base);
    EXPECT_STREQ(base.base, server.base);
    EXPECT_STREQ(base.tokenFile, server.tokenFile);
    EXPECT_STREQ(base.accountFile, server.accountFile);
    // Every address is the base entry's, with ru before FAF's domain for the other entries.
    const bool other = &base != &server;
    for (const auto member :
         {&scfa::update::FafServer::oauth,
          &scfa::update::FafServer::api,
          &scfa::update::FafServer::user,
          &scfa::update::FafServer::content,
          &scfa::update::FafServer::replay,
          &scfa::update::FafServer::website,
          &scfa::update::FafServer::chat}) {
      std::string expected = base.*member;
      if (other) {
        expected.insert(expected.find(".faforever."), ".ru");
      }
      EXPECT_EQ(expected, server.*member);
    }
  }
  EXPECT_STRNE(scfa::update::FafServerNamed("main-ru").tokenFile, scfa::update::FafServerNamed("test-ru").tokenFile);
  // A game file the API lists comes from the same way as the list; another API's files stay where it says.
  const std::string file = "https://content.faforever.com/legacy-featured-mod-files/a.nx2?verify=1";
  EXPECT_EQ(
    scfa::update::FileUrlFrom("https://api.ru.faforever.com", file),
    "https://content.ru.faforever.com/legacy-featured-mod-files/a.nx2?verify=1"
  );
  EXPECT_EQ(scfa::update::FileUrlFrom("https://api.faforever.com", file), file);
  EXPECT_EQ(scfa::update::FileUrlFrom("http://127.0.0.1:1", file), file);
  // Our own master server is reached the way FAF is.
  for (const char* const name : {"main", "test"}) {
    EXPECT_STREQ(scfa::update::FafServerNamed(name).master, "https://scfare-master.draiget.dev");
    EXPECT_STREQ(
      scfa::update::FafServerNamed(std::string(name) + "-ru").master, "https://scfare-master-ru.draiget.dev"
    );
  }
  EXPECT_STREQ(scfa::update::FafServerNamed("elsewhere").name, "main");
}

/**
 * The lobby names the usual content server to everybody; the game downloads from the chosen server's address.
 */
TEST_F(
  SetupGameFilesTest,
  ContentLinksGoToTheChosenServersAddress
)
{
  const auto on = [](const char* const server, const char* const url) {
    return scfa::update::ContentUrlOn(scfa::update::FafServerNamed(server), url);
  };
  const std::string avatar = "https://content.faforever.com/faf/avatars/qai2.png";
  const std::string avatarRu = "https://content.ru.faforever.com/faf/avatars/qai2.png";
  EXPECT_EQ(on("main-ru", avatar.c_str()), avatarRu);
  EXPECT_EQ(on("main-ru", avatarRu.c_str()), avatarRu);
  EXPECT_EQ(on("main", avatar.c_str()), avatar);
  EXPECT_EQ(on("main", avatarRu.c_str()), avatar);
  EXPECT_EQ(on("test-ru", "https://content.faforever.xyz/a.png"), "https://content.ru.faforever.xyz/a.png");
  // Another server's, another service's and a look-alike's stay as they are.
  EXPECT_EQ(on("test-ru", avatar.c_str()), avatar);
  for (const char* const url :
       {"https://direct.faforever.com/wp-content/uploads/a.png",
        "https://content.faforever.com.example.org/a.png",
        "http://content.faforever.com/a.png",
        ""}) {
    EXPECT_EQ(on("main-ru", url), url);
  }
}

/**
 * The lobby and replay links FAF's user service gives name its usual addresses; they are reached at the entry's own.
 */
TEST(
  FafServers,
  ServiceLinksGoToTheChosenAddresses
)
{
  const auto on = [](const char* const server, const char* const url) {
    return scfa::update::ServiceUrlOn(scfa::update::FafServerNamed(server), url);
  };
  EXPECT_EQ(on("main-ru", "wss://ws.faforever.com/?verify=a.b/c"), "wss://ws.ru.faforever.com/?verify=a.b/c");
  EXPECT_EQ(on("main-ru", "wss://ws.faforever.com?verify=x"), "wss://ws.ru.faforever.com?verify=x");
  EXPECT_EQ(on("test-ru", "wss://replay-ws.faforever.xyz:443/a"), "wss://replay-ws.ru.faforever.xyz:443/a");
  EXPECT_EQ(on("test-ru", "wss://ws.ru.faforever.xyz"), "wss://ws.ru.faforever.xyz");
  EXPECT_EQ(on("test", "wss://ws.ru.faforever.xyz/x"), "wss://ws.faforever.xyz/x");
  for (const char* const url :
       {"wss://ws.faforever.xyz/",
        "wss://ws.faforever.com.example.org/",
        "wss://a.b.faforever.com/",
        "wss://faforever.com/",
        "wss://example.org/?to=ws.faforever.com",
        "ws://127.0.0.1:8003/",
        "ws.faforever.com",
        ""}) {
    EXPECT_EQ(on("main-ru", url), url);
  }
}

/**
 * scfa-re-setup on a server's other addresses renews the sign-in the game kept at the usual ones, in the same file.
 */
TEST_F(
  SetupGameFilesTest,
  SignInAtTheOtherAddressesRenewsTheSameToken
)
{
  FakeFaf faf;
  SaveToken("refresh-saved");
  Write(mData / "scfa-re" / "online" / "server.txt", "main-ru\n");
  const auto token = SignIn();
  ASSERT_TRUE(token.has_value()) << token.error();
  EXPECT_EQ(faf.refreshes, (std::vector<std::string>{"refresh-saved"}));
  EXPECT_EQ(faf.polls, 0);
  EXPECT_EQ(SavedToken(), "refresh-1");
}

/**
 * What the game can get again moves to an app's cache, once and whole; the sign-in beside it stays.
 */
TEST_F(
  SetupGameFilesTest,
  CacheFolderTakesOverWhatCanBeHadAgain
)
{
  const std::filesystem::path cache = mData / "cache";
  const std::filesystem::path data = mData / "scfa-re" / "online";
  const std::filesystem::path folder = cache / "scfa-re" / "online";
  Write(data / "game.token", "saved");
  Write(data / "gamefiles" / "faf-3835" / "bin" / "init_faf.lua", "init");
  Write(data / "replays" / "1.fafreplay", "replay");
  EXPECT_EQ(scfa::update::CacheFolderIn(cache, data), folder);
  EXPECT_EQ(Read(folder / "gamefiles" / "faf-3835" / "bin" / "init_faf.lua"), "init");
  EXPECT_EQ(Read(folder / "replays" / "1.fafreplay"), "replay");
  EXPECT_FALSE(Exists(data / "gamefiles"));
  EXPECT_FALSE(Exists(data / "replays"));
  EXPECT_EQ(Read(data / "game.token"), "saved");

  // An older build ran once more after that: its copy goes, the cache's stays.
  Write(data / "replays" / "2.fafreplay", "older");
  EXPECT_EQ(scfa::update::CacheFolderIn(cache, data), folder);
  EXPECT_FALSE(Exists(data / "replays"));
  EXPECT_EQ(Read(folder / "replays" / "1.fafreplay"), "replay");

  EXPECT_EQ(scfa::update::CacheFolderIn({}, data), data) << "no cache: all in one folder, as on a computer";
}

/**
 * A saved sign-in renews without a code, and the new refresh token replaces the spent one.
 */
TEST_F(
  SetupGameFilesTest,
  SignInRenewsSavedToken
)
{
  FakeFaf faf;
  SaveToken("refresh-saved");
  const auto token = SignIn();
  ASSERT_TRUE(token.has_value()) << token.error();
  EXPECT_EQ(faf.refreshes, (std::vector<std::string>{"refresh-saved"}));
  EXPECT_EQ(faf.polls, 0);
  EXPECT_EQ(SavedToken(), "refresh-1");
}

/**
 * A refused saved sign-in falls back to a device code.
 */
TEST_F(
  SetupGameFilesTest,
  SignInFallsBackToDeviceCode
)
{
  FakeFaf faf;
  SaveToken("revoked");
  const auto token = SignIn();
  ASSERT_TRUE(token.has_value()) << token.error();
  EXPECT_EQ(*token, "access");
  EXPECT_EQ(SavedToken(), "refresh-1");
}

TEST_F(
  SetupGameFilesTest,
  GameFilesDownload
)
{
  FakeFaf faf;
  SaveToken("refresh-saved");
  faf.Add("bin/init_faf.lua", 3842, "-- init");
  faf.Add("bin/ForgedAlliance.exe", 3842, "exe");
  faf.Add("bin/GDFBinary.dll", 1, "dll");
  faf.Add("gamedata/lua.nx2", 3842, "lua");
  faf.Add("gamedata/units.nx2", 3840, "units");
  System s = GameSystem();
  // One file already there with the right content, one with an old one.
  Write(s.fafData / "gamedata" / "units.nx2", "units");
  Write(s.fafData / "gamedata" / "lua.nx2", "old lua");
  s.needFiles = NeedGameFiles(s.fafData);
  ASSERT_FALSE(s.needFiles.empty()) << "a folder without init_faf.lua counts as ready";
  const auto done = GameFilesStep(s, false);
  ASSERT_TRUE(done.has_value()) << done.error();
  std::vector<std::string> downloads = faf.downloads;
  std::ranges::sort(downloads);
  EXPECT_EQ(downloads, (std::vector<std::string>{"bin/init_faf.lua", "gamedata/lua.nx2"}));
  EXPECT_EQ(Read(s.fafData / "bin" / "init_faf.lua"), "-- init");
  EXPECT_EQ(Read(s.fafData / "gamedata" / "lua.nx2"), "lua");
  EXPECT_EQ(Read(s.fafData / "gamedata" / "units.nx2"), "units");
  EXPECT_FALSE(Exists(s.fafData / "bin" / "ForgedAlliance.exe")) << "FAF's exe was downloaded; the engine replaces it";
  EXPECT_EQ(NeedGameFiles(s.fafData), "");
  const std::string text = Read(s.fafData / "fa_path.lua");
  const auto faPath = scfa::update::ReadLuaString(text, "fa_path");
  ASSERT_TRUE(faPath.has_value()) << text;
  EXPECT_EQ(moho::PathFromUtf8(*faPath).lexically_normal(), s.faInstall.lexically_normal()) << text;
  EXPECT_NE(text.find(R"(GameType = "faf")"), std::string::npos) << text;
  EXPECT_NE(text.find(R"(GameVersion = "3842")"), std::string::npos) << text;
  // A second run downloads nothing.
  faf.downloads.clear();
  ASSERT_TRUE(GetGameFiles(s).has_value());
  EXPECT_TRUE(faf.downloads.empty());
}

/**
 * A download permission that runs out half way: a fresh list, and the files done stay done.
 */
TEST_F(
  SetupGameFilesTest,
  GameFilesFreshListWhenPermissionRunsOut
)
{
  FakeFaf faf;
  SaveToken("refresh-saved");
  faf.Add("bin/init_faf.lua", 3842, "-- init");
  faf.Add("gamedata/lua.nx2", 3842, "lua");
  faf.Add("gamedata/units.nx2", 3842, "units");
  faf.expireAt = 1;
  System s = GameSystem();
  const auto done = GetGameFiles(s);
  ASSERT_TRUE(done.has_value()) << done.error();
  EXPECT_EQ(faf.lists, 2);
  // The first file, then the second refused with the spent permission (not counted), then the second and third.
  EXPECT_EQ(faf.downloads.size(), 3u);
  EXPECT_EQ(NeedGameFiles(s.fafData), "");
}

TEST_F(
  SetupGameFilesTest,
  GameFilesRefuseBadMd5
)
{
  FakeFaf faf;
  faf.Add("bin/init_faf.lua", 3842, "-- init");
  auto files = scfa::update::FetchModFiles(
    scfa::update::GameEndpoints(scfa::update::FafServers()[0]).apiUrl, "access", "faf", "latest"
  );
  ASSERT_TRUE(files.has_value()) << files.error();
  ASSERT_EQ(files->size(), 1u);
  scfa::update::ModFile& file = (*files)[0];
  file.md5 = std::string(32, '0');
  platform::http::Call call;
  call.url = file.url;
  call.headers = scfa::update::ModFileHeaders(file);
  const std::filesystem::path target = mFaf / "bin" / "init_faf.lua";
  const auto done = scfa::update::DownloadChecked(call, target, {}, file.md5, {}, CurrentHooks().download);
  EXPECT_FALSE(done.has_value()) << "a file with the wrong MD5 was kept";
  EXPECT_EQ(faf.downloads.size(), 2u) << "downloaded once more from the start before it gave up";
  EXPECT_FALSE(Exists(target));
  EXPECT_FALSE(Exists(mFaf / "bin" / "init_faf.lua.part"));
}

/**
 * A download that stops part way (every try of one file failed) leaves some files new and others missing: the folder
 * still counts as unready, and the next run finishes it, downloading only what isn't there yet.
 */
TEST_F(
  SetupGameFilesTest,
  AnUnfinishedDownloadIsFinishedNextRun
)
{
  FakeFaf faf;
  SaveToken("refresh-saved");
  faf.Add("bin/init_faf.lua", 3842, "-- init");
  faf.Add("gamedata/a.nx2", 3842, std::string(5000, 'a'));
  faf.Add("gamedata/b.nx2", 3842, std::string(5000, 'b'));
  System s = GameSystem();
  Write(s.fafData / "bin" / "init_faf.lua", "-- init");
  Write(s.fafData / "gamedata" / "a.nx2", std::string(5000, 'a'));
  faf.busy = CurrentHooks().download.quietTries; // the server stays busy: setup gives up on the first missing file
  EXPECT_FALSE(GetGameFiles(s).has_value()) << "a download that never completed counted as done";
  const std::string why = NeedGameFiles(s.fafData);
  EXPECT_NE(why.find("did not finish"), std::string::npos) << why;
  EXPECT_FALSE(Exists(s.fafData / "fa_path.lua")) << "fa_path.lua was written for an unfinished download";
  s.needFiles = why;
  faf.downloads.clear();
  const auto done = GameFilesStep(s, false);
  ASSERT_TRUE(done.has_value()) << done.error();
  EXPECT_EQ(faf.downloads, (std::vector<std::string>{"gamedata/b.nx2"}));
  EXPECT_EQ(NeedGameFiles(s.fafData), "");
  EXPECT_FALSE(Exists(s.fafData / kUnfinishedName));
}

/**
 * FAF's own lines survive; the folder the checks found and the version are set.
 */
TEST_F(
  SetupGameFilesTest,
  WriteFaPathKeepsFafLines
)
{
  System s;
  s.fafData = mFaf.Path();
  s.faInstall = mFa / "FA";
  Write(
    s.fafData / "fa_path.lua",
    "fa_path = \"X:/old\"\r\ncustom_vault_path = \"V:/vault\"\r\nGameType = \"fafdevelop\"\r\nGameVersion = "
    "\"3841\"\r\nForceAffinity = \"true\"\r\n"
  );
  ASSERT_TRUE(WriteFaPath(s, "faf", 3842).has_value());
  const std::string want = "fa_path = " + scfa::update::LuaQuote(moho::PathToUtf8(s.faInstall)) +
    "\ncustom_vault_path = \"V:/vault\"\nForceAffinity = \"true\"\nGameType = \"faf\"\nGameVersion = "
    "\"3842\"\nClientVersion = \"scfa-re-setup " +
    Version() + "\"\n";
  EXPECT_EQ(Read(s.fafData / "fa_path.lua"), want);
  // Version 0 keeps the version lines it had.
  s.faInstall.clear();
  ASSERT_TRUE(WriteFaPath(s, "", 0).has_value());
  EXPECT_EQ(Read(s.fafData / "fa_path.lua"), want);
}

TEST_F(
  SetupGameFilesTest,
  AFaPathThatCouldNotBeWrittenKeepsItsOldText
)
{
  System s;
  s.fafData = mFaf.Path();
  s.faInstall = mFa / "FA";
  const std::string before = "fa_path = \"X:/old\"\nGameType = \"faf\"\nGameVersion = \"3841\"\n";
  Write(s.fafData / "fa_path.lua", before);
  {
    const scfa::test::CRefusedWrites refused(s.fafData / "fa_path.lua.part");
    EXPECT_FALSE(WriteFaPath(s, "faf", 3842).has_value());
  }
  EXPECT_EQ(Read(s.fafData / "fa_path.lua"), before);
  EXPECT_FALSE(Exists(s.fafData / "fa_path.lua.part"));
}
