// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Share to phone, the computer's side (src/online/PhoneShare.h): which files it gives, how it reads a request, and a
// share on 127.0.0.1 asked as the app asks it: the PIN, LocalSend's prepare-download and download, Range, the page the
// QR code opens, and the share stopping by itself. Then the UI mods the app took, on their way to the player's mods
// (src/moho/app/SharedMods.h).

#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "moho/app/SharedMods.h"
#include "online/Json.h"
#include "online/PhoneShare.h"
#include "online/link/LinkSocket.h"
#include "platform/PlatformDefines.h"
#include "update/FafGameFiles.h"
#include "update/PhoneShareApk.h"
#include "update/ReleaseSigning.h"

namespace
{
  namespace fs = std::filesystem;
  namespace net = scfa::online::link;
  using scfa::online::PhoneShare;
  using scfa::online::PhoneShareFile;
  using scfa::online::PhoneShareSettings;

  fs::path FreshFolder(
    const std::string& name
  )
  {
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const fs::path dir = fs::temp_directory_path() / ("scfa-phoneshare-" + name + "-" + std::to_string(stamp));
    fs::create_directories(dir);
    return dir;
  }

  void Write(
    const fs::path& file,
    const std::string& text
  )
  {
    fs::create_directories(file.parent_path());
    std::ofstream(file, std::ios::binary) << text;
  }

  std::string Read(
    const fs::path& file
  )
  {
    std::ifstream in(file, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
  }

  std::string TestBytes(
    const std::size_t size
  )
  {
    std::string bytes(size, '\0');
    for (std::size_t i = 0; i < size; ++i) {
      bytes[i] = static_cast<char>((i * 7 + i / 251) & 0xFF);
    }
    return bytes;
  }

  std::vector<std::string> Names(
    const std::vector<PhoneShareFile>& files
  )
  {
    std::vector<std::string> names;
    for (const PhoneShareFile& file : files) {
      names.push_back(file.name);
    }
    return names;
  }

  struct Reply
  {
    int status = 0;
    std::string head;
    std::string body;

    /**
     * A header's value; empty without it.
     */
    std::string Header(
      const std::string& name
    ) const
    {
      const std::size_t at = head.find("\r\n" + name + ": ");
      if (at == std::string::npos) {
        return {};
      }
      const std::size_t from = at + 4 + name.size();
      return head.substr(from, head.find("\r\n", from) - from);
    }
  };

  /**
   * A connection to the share on 127.0.0.1, which takes one request after another.
   */
  class Connection
  {
  public:
    /**
     * From `from`, another address of this computer's, when it names one.
     */
    explicit Connection(
      const std::uint16_t port,
      const std::string& from = {}
    )
      : mSocket(socket(AF_INET, SOCK_STREAM, IPPROTO_TCP))
    {
#if SCFA_PLATFORM_WINDOWS
      const DWORD wait = 5000;
#else
      const timeval wait{5, 0};
#endif
      setsockopt(mSocket, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&wait), sizeof(wait));
      if (!from.empty()) {
        const sockaddr_in local = net::MakeAddress(from.c_str(), 0);
        (void)bind(mSocket, reinterpret_cast<const sockaddr*>(&local), sizeof(local));
      }
      const sockaddr_in to = net::MakeAddress("127.0.0.1", port);
      if (connect(mSocket, reinterpret_cast<const sockaddr*>(&to), sizeof(to)) != 0) {
        net::CloseSocket(mSocket);
      }
    }
    ~Connection()
    {
      net::CloseSocket(mSocket);
    }
    Connection(const Connection&) = delete;
    Connection& operator=(const Connection&) = delete;

    bool Send(
      const std::string& request
    )
    {
      return mSocket != net::kInvalidSocket && net::SendAll(mSocket, request.data(), request.size());
    }

    /**
     * Takes `size` bytes of what comes and drops them.
     */
    bool Take(
      std::size_t size
    )
    {
      std::vector<char> bytes(64u << 10);
      while (size > 0) {
        const auto got = ::recv(mSocket, bytes.data(), static_cast<int>(std::min(size, bytes.size())), 0);
        if (got <= 0) {
          return false;
        }
        size -= static_cast<std::size_t>(got);
      }
      return true;
    }

    /**
     * Whether the share closed the connection within `wait`.
     */
    bool Closed(
      const std::chrono::milliseconds wait
    )
    {
      if (net::WaitReadable(mSocket, static_cast<int>(wait.count())) <= 0) {
        return false;
      }
      char byte = 0;
      return ::recv(mSocket, &byte, 1, 0) <= 0;
    }

    /**
     * The next answer, as long as its Content-Length says; status 0 when the share closed the connection instead.
     */
    Reply Read()
    {
      Reply reply;
      std::size_t end = 0;
      while ((end = mReceived.find("\r\n\r\n")) == std::string::npos) {
        if (!More()) {
          return reply;
        }
      }
      Reply read;
      read.head = mReceived.substr(0, end + 2);
      if (!read.head.starts_with("HTTP/1.1 ")) {
        return reply;
      }
      mReceived.erase(0, end + 4);
      const std::size_t length = std::stoul("0" + read.Header("Content-Length"));
      while (mReceived.size() < length) {
        if (!More()) {
          return reply;
        }
      }
      read.status = std::stoi(read.head.substr(9, 3));
      read.body = mReceived.substr(0, length);
      mReceived.erase(0, length);
      return read;
    }

    /**
     * Whether the share closes it, with nothing more to read: it waits for that.
     */
    bool Closed()
    {
      return mReceived.empty() && !More() && !mTimedOut;
    }

    /**
     * Whether the last read ended without bytes and without the connection's end.
     */
    bool TimedOut() const
    {
      return mTimedOut;
    }

  private:
    bool More()
    {
      char buffer[64 * 1024];
      const int got = static_cast<int>(recv(mSocket, buffer, sizeof(buffer), 0));
      if (got > 0) {
        mReceived.append(buffer, static_cast<std::size_t>(got));
      }
      mTimedOut = got < 0;
      return got > 0;
    }

    net::SocketHandle mSocket;
    std::string mReceived;
    bool mTimedOut = false;
  };

  /**
   * Sends `request` as it is on a connection of its own, which the share closes after its answer.
   */
  Reply Ask(
    const std::uint16_t port,
    const std::string& request
  )
  {
    Connection connection(port);
    Reply reply;
    if (connection.Send(request)) {
      reply = connection.Read();
      // By then the share has counted the file, too.
      EXPECT_TRUE(reply.status == 0 || connection.Closed()) << request;
    }
    return reply;
  }

  std::string GetRequest(
    const std::string& target,
    const std::string& headers = {}
  )
  {
    return "GET " + target + " HTTP/1.1\r\nHost: 127.0.0.1\r\n" + headers + "\r\n";
  }

  Reply Get(
    const std::uint16_t port,
    const std::string& target,
    const std::string& headers = {}
  )
  {
    return Ask(port, GetRequest(target, "Connection: close\r\n" + headers));
  }

  Reply Post(
    const std::uint16_t port,
    const std::string& target
  )
  {
    return Ask(port, "POST " + target + " HTTP/1.1\r\nHost: 127.0.0.1\r\nContent-Length: 0\r\n\r\n");
  }

  /**
   * A share of two files, one of them empty, on 127.0.0.1 and a free port, with the PIN 123456.
   */
  class Share : public ::testing::Test
  {
  protected:
    void SetUp() override
    {
      folder = FreshFolder("server");
      Write(folder / "units.scd", content);
      Write(folder / "empty.lua", "");
      settings.files = {
        {"fa/gamedata/units.scd", folder / "units.scd", content.size()},
        {"faf/bin/init_faf.lua", folder / "empty.lua", 0},
      };
      settings.alias = "Test PC";
      settings.pin = "123456";
      settings.port = 0;
      settings.address = "127.0.0.1";
      settings.announce = false;
    }

    void TearDown() override
    {
      share.Stop();
      std::error_code ignored;
      fs::remove_all(folder, ignored);
    }

    void Start()
    {
      const auto started = share.Start(settings);
      ASSERT_TRUE(started.has_value()) << started.error();
      port = share.State().port;
      ASSERT_NE(port, 0);
    }

    /**
     * prepare-download with the right PIN: the session for the downloads.
     */
    std::string Session()
    {
      const Reply reply = Post(port, "/api/localsend/v2/prepare-download?pin=123456");
      EXPECT_EQ(reply.status, 200) << reply.body;
      const auto json = scfa::online::ParseJson(reply.body);
      return json ? json->String("sessionId") : std::string();
    }

    const std::string content = TestBytes(300000);
    fs::path folder;
    PhoneShareSettings settings;
    PhoneShare share;
    std::uint16_t port = 0;
  };
} // namespace

TEST(
  PhoneShareFiles,
  TakesTheGameFoldersAndFafsPackagesByTheirNamesInTheApp
)
{
  const fs::path root = FreshFolder("files");
  const fs::path game = root / "Forged Alliance";
  const fs::path faf = root / "FAForever";
  Write(game / "GameData" / "units.scd", "units");
  Write(game / "Maps" / "SCMP_001" / "SCMP_001.scmap", "map!");
  Write(game / "movies" / "intro.sfd", "");
  Write(game / "bin" / "SupremeCommander.exe", "not taken");
  Write(game / "gamedata.txt", "a file, not the folder");
  Write(faf / "bin" / "init_faf.lua", "init");
  Write(faf / "bin" / "ForgedAlliance.exe", "not taken");
  Write(faf / "gamedata" / "lua.nx2", "lua package");
  Write(faf / "gamedata" / "units.nx2", "units package");
  Write(faf / "gamedata" / "someones_mod.nx2", "not one of the app's");
  Write(faf / "gamedata" / "textures.nx2.part", "not whole");

  const auto files = scfa::online::PhoneShareFiles(game, faf);
  ASSERT_TRUE(files.has_value()) << files.error();
  EXPECT_EQ(
    Names(*files),
    (std::vector<std::string>{
      "fa/gamedata/units.scd",
      "fa/maps/SCMP_001/SCMP_001.scmap",
      "fa/movies/intro.sfd",
      "faf/bin/init_faf.lua",
      "faf/gamedata/lua.nx2",
      "faf/gamedata/units.nx2",
    })
  );
  EXPECT_EQ((*files)[0].size, 5u);
  EXPECT_EQ((*files)[0].path, game / "GameData" / "units.scd");
  EXPECT_EQ((*files)[2].size, 0u);
  EXPECT_EQ((*files)[5].size, 13u);

  // Without FAF's folder only the game's files, and the other way round.
  const auto gameOnly = scfa::online::PhoneShareFiles(game, {});
  ASSERT_TRUE(gameOnly.has_value());
  EXPECT_EQ(gameOnly->size(), 3u);
  const auto fafOnly = scfa::online::PhoneShareFiles({}, faf);
  ASSERT_TRUE(fafOnly.has_value());
  EXPECT_EQ(fafOnly->size(), 3u);
  std::error_code ignored;
  fs::remove_all(root, ignored);
}

TEST(
  PhoneShareFiles,
  AGameFolderThatCantBeReadIsAnError
)
{
  const auto none = scfa::online::PhoneShareFiles({}, {});
  ASSERT_TRUE(none.has_value());
  EXPECT_TRUE(none->empty());

  const fs::path missing = FreshFolder("missing") / "not there";
  const auto files = scfa::online::PhoneShareFiles(missing, {});
  ASSERT_FALSE(files.has_value());
  EXPECT_NE(files.error().find("can't read"), std::string::npos) << files.error();
  // FAF's files are each looked for by name: a missing folder has none of them.
  const auto faf = scfa::online::PhoneShareFiles({}, missing);
  ASSERT_TRUE(faf.has_value());
  EXPECT_TRUE(faf->empty());
  std::error_code ignored;
  fs::remove_all(missing.parent_path(), ignored);
}

TEST(
  PhoneShareMods,
  TakesEachModsFolderAndTheList
)
{
  const fs::path root = FreshFolder("mods");
  Write(root / "Hud" / "mod_info.lua", "info");
  Write(root / "Hud" / "modules" / "hud.lua", "hud");
  Write(root / "Hud" / ".git" / "HEAD", "not the mod's");
  Write(root / "Hud" / ".gitignore", "not the mod's");
  Write(root / "Keys" / "mod_info.lua", "keys");
  Write(root / "packed.scd", "a mod in an archive");

  const auto mods =
    scfa::online::PhoneShareMods({root / "Keys", root / "packed.scd", root / "Hud", root / "Gone"}, "the list");
  EXPECT_EQ(
    Names(mods.files),
    (std::vector<std::string>{
      "mods/Hud/mod_info.lua", "mods/Hud/modules/hud.lua", "mods/Keys/mod_info.lua", "mods/list.json"
    })
  );
  EXPECT_EQ(mods.files[1].size, 3u);
  EXPECT_EQ(mods.files.back().size, 8u);
  EXPECT_EQ(mods.files.back().text, "the list");
  ASSERT_EQ(mods.leftOut.size(), 2u);
  EXPECT_EQ(mods.leftOut[0], "packed.scd: it is no folder");
  EXPECT_TRUE(mods.leftOut[1].starts_with("Gone: ")) << mods.leftOut[1];

  const auto none = scfa::online::PhoneShareMods({}, "{}");
  EXPECT_EQ(Names(none.files), std::vector<std::string>{"mods/list.json"});
  EXPECT_TRUE(none.leftOut.empty());
  std::error_code ignored;
  fs::remove_all(root, ignored);
}

TEST(
  SharedMods,
  MoveIntoThePlayersModsOnce
)
{
  const fs::path root = FreshFolder("shared");
  const fs::path from = root / "shared-mods";
  const fs::path into = root / "vault" / "mods";
  Write(from / moho::shared_mods::kListName, "the list");
  Write(from / "Hud" / "modules" / "hud.lua", "new");
  Write(into / "Hud" / "old.lua", "an older version's");
  Write(into / "Other" / "mod_info.lua", "stays");

  const auto taken = moho::shared_mods::Take(from, into);
  EXPECT_EQ(taken.list, "the list");
  EXPECT_EQ(taken.folders, std::vector<fs::path>{into / "Hud"});
  EXPECT_TRUE(taken.problems.empty());
  EXPECT_EQ(Read(into / "Hud" / "modules" / "hud.lua"), "new");
  EXPECT_FALSE(fs::exists(into / "Hud" / "old.lua"));
  EXPECT_TRUE(fs::exists(into / "Other" / "mod_info.lua"));
  EXPECT_FALSE(fs::exists(from));

  // Nothing waits: nothing is touched.
  const auto again = moho::shared_mods::Take(from, into);
  EXPECT_TRUE(again.list.empty() && again.folders.empty() && again.problems.empty());
  EXPECT_TRUE(fs::exists(into / "Hud" / "modules" / "hud.lua"));
  std::error_code ignored;
  fs::remove_all(root, ignored);
}

#if SCFA_PLATFORM_WINDOWS // a folder with an open file in it can't be renamed there: a move that fails, for the test
TEST(
  SharedMods,
  AModThatCantBeMovedLeavesThePlayersOwn
)
{
  const fs::path root = FreshFolder("shared-fails");
  const fs::path from = root / "shared-mods";
  const fs::path into = root / "vault" / "mods";
  Write(from / moho::shared_mods::kListName, "the list");
  Write(from / "Hud" / "hud.lua", "new");
  Write(from / "Keys" / "keys.lua", "new");
  Write(into / "Hud" / "hud.lua", "the player's");
  Write(into / "Keys" / "keys.lua", "the player's");
  {
    const std::ifstream open(from / "Hud" / "hud.lua", std::ios::binary);
    ASSERT_TRUE(open.is_open());
    const auto taken = moho::shared_mods::Take(from, into);
    EXPECT_EQ(taken.folders, std::vector<fs::path>{into / "Keys"});
    ASSERT_EQ(taken.problems.size(), 1u);
    EXPECT_TRUE(taken.problems[0].starts_with("Hud: ")) << taken.problems[0];
  }
  EXPECT_EQ(Read(into / "Hud" / "hud.lua"), "the player's");
  EXPECT_EQ(Read(into / "Keys" / "keys.lua"), "new");

  // The player's own can't be moved aside either.
  fs::create_directories(from);
  Write(from / moho::shared_mods::kListName, "the list");
  Write(from / "Hud" / "hud.lua", "new");
  {
    const std::ifstream open(into / "Hud" / "hud.lua", std::ios::binary);
    ASSERT_TRUE(open.is_open());
    EXPECT_EQ(moho::shared_mods::Take(from, into).problems.size(), 1u);
  }
  EXPECT_EQ(Read(into / "Hud" / "hud.lua"), "the player's");
  EXPECT_FALSE(fs::exists(from)) << "the next start would fail on it again";
  std::error_code ignored;
  fs::remove_all(root, ignored);
}
#endif // SCFA_PLATFORM_WINDOWS

TEST(
  SharedMods,
  AStartThatWasCutOffHalfwayLosesNothing
)
{
  // The player's folder was aside already, and the new one not in yet.
  const fs::path root = FreshFolder("shared-cut");
  const fs::path from = root / "shared-mods";
  const fs::path into = root / "vault" / "mods";
  Write(from / moho::shared_mods::kListName, "the list");
  Write(from / "Hud" / "hud.lua", "new");
  Write(root / "shared-mods.replaced" / "Hud" / "hud.lua", "the player's");
  const auto taken = moho::shared_mods::Take(from, into);
  EXPECT_EQ(taken.folders, std::vector<fs::path>{into / "Hud"});
  EXPECT_TRUE(taken.problems.empty());
  EXPECT_EQ(Read(into / "Hud" / "hud.lua"), "new");
  EXPECT_TRUE(taken.back.empty()) << "the new one has taken its place since";
  EXPECT_FALSE(fs::exists(from));
  EXPECT_FALSE(fs::exists(root / "shared-mods.replaced"));
  std::error_code ignored;
  fs::remove_all(root, ignored);
}

TEST(
  SharedMods,
  APlayersFolderLeftAsideComesBackAlsoAfterAnotherTransfer
)
{
  const fs::path root = FreshFolder("shared-aside");
  const fs::path from = root / "shared-mods";
  const fs::path aside = root / "shared-mods.replaced";
  const fs::path into = root / "vault" / "mods";
  // The last start left two aside: Hud's new one never got in, Keys' did. The transfer since then has neither.
  Write(aside / "Hud" / "hud.lua", "the player's");
  Write(aside / "Keys" / "keys.lua", "the player's");
  Write(into / "Keys" / "keys.lua", "new");
  Write(from / moho::shared_mods::kListName, "the list");
  Write(from / "Map" / "map.lua", "new");
  const auto taken = moho::shared_mods::Take(from, into);
  EXPECT_EQ(taken.folders, std::vector<fs::path>{into / "Map"});
  EXPECT_EQ(taken.back, std::vector<fs::path>{into / "Hud"}) << "the game has yet to mount it";
  EXPECT_EQ(Read(into / "Hud" / "hud.lua"), "the player's");
  EXPECT_EQ(Read(into / "Keys" / "keys.lua"), "new");
  EXPECT_FALSE(fs::exists(aside));

  // Also when no transfer waits.
  fs::create_directories(aside);
  fs::rename(into / "Hud", aside / "Hud");
  const auto none = moho::shared_mods::Take(from, into);
  EXPECT_TRUE(none.list.empty() && none.folders.empty());
  EXPECT_EQ(none.back, std::vector<fs::path>{into / "Hud"});
  EXPECT_EQ(Read(into / "Hud" / "hud.lua"), "the player's");
  EXPECT_FALSE(fs::exists(aside));
  std::error_code ignored;
  fs::remove_all(root, ignored);
}

TEST(
  PhoneShareRequest,
  ReadsTheTargetTheQueryTheHostAndTheRange
)
{
  const auto request = scfa::online::ParsePhoneShareRequest(
    "GET /api/localsend/v2/download?sessionId=ab%20c%2bd&fileId=3&flag&name=Test+PC HTTP/1.1\r\n"
    "host:  198.51.100.20:53318 \r\n"
    "Range: bytes=100-\r\n"
    "User-Agent: Mozilla/5.0 (Linux; Android 10; K)\r\n"
    "\r\n"
  );
  ASSERT_TRUE(request.has_value());
  EXPECT_EQ(request->method, "GET");
  EXPECT_EQ(request->path, "/api/localsend/v2/download");
  EXPECT_EQ(request->query.at("sessionId"), "ab c+d");
  EXPECT_EQ(request->query.at("fileId"), "3");
  EXPECT_EQ(request->query.at("flag"), "");
  EXPECT_EQ(request->query.at("name"), "Test PC");
  EXPECT_EQ(request->host, "198.51.100.20");
  EXPECT_EQ(request->userAgent, "Mozilla/5.0 (Linux; Android 10; K)");
  ASSERT_TRUE(request->rangeFrom.has_value());
  EXPECT_EQ(*request->rangeFrom, 100u);

  // A % without two hex digits stays as it is.
  const auto odd = scfa::online::ParsePhoneShareRequest("GET /?pin=%zz1%2 HTTP/1.1\r\n\r\n");
  ASSERT_TRUE(odd.has_value());
  EXPECT_EQ(odd->path, "/");
  EXPECT_EQ(odd->query.at("pin"), "%zz1%2");
  EXPECT_TRUE(odd->host.empty());
  EXPECT_TRUE(odd->userAgent.empty());
  EXPECT_FALSE(odd->rangeFrom.has_value());
}

TEST(
  PhoneShareRequest,
  AnHttp11ConnectionStaysUnlessTheRequestSaysClose
)
{
  const auto keeps = [](const std::string& rest) {
    return scfa::online::ParsePhoneShareRequest("GET / HTTP/" + rest + "\r\n\r\n")->keepAlive;
  };
  EXPECT_TRUE(keeps("1.1"));
  EXPECT_TRUE(keeps("1.1\r\nConnection: Keep-Alive"));
  EXPECT_FALSE(keeps("1.1\r\nConnection: close"));
  EXPECT_FALSE(keeps("1.1\r\nconnection: Close"));
  EXPECT_FALSE(keeps("1.0"));
}

TEST(
  PhoneShareRequest,
  OnlyARangeFromAByteOnAndAnHttpRequestLineCount
)
{
  const auto range = [](const std::string& value) {
    return scfa::online::ParsePhoneShareRequest("GET / HTTP/1.1\r\nRange: " + value + "\r\n\r\n")->rangeFrom;
  };
  EXPECT_EQ(range("bytes=0-"), 0u);
  EXPECT_EQ(range("bytes=5000000000-"), 5000000000u);
  EXPECT_FALSE(range("bytes=0-99").has_value());
  EXPECT_FALSE(range("bytes=-5").has_value());
  EXPECT_FALSE(range("bytes=-").has_value());
  EXPECT_FALSE(range("items=5-").has_value());
  EXPECT_FALSE(range("bytes=1x-").has_value());
  EXPECT_FALSE(range("bytes=9999999999999999999-").has_value());

  const auto host = [](const std::string& value) {
    return scfa::online::ParsePhoneShareRequest("GET / HTTP/1.1\r\nHost:" + value + "\r\n\r\n")->host;
  };
  EXPECT_EQ(host(" pc.local"), "pc.local");
  EXPECT_EQ(host(" [::1]:53318"), "[::1]");
  EXPECT_EQ(host(" "), "");

  EXPECT_FALSE(scfa::online::ParsePhoneShareRequest("hello\r\n\r\n").has_value());
  EXPECT_FALSE(scfa::online::ParsePhoneShareRequest("GET /\r\n\r\n").has_value());
  EXPECT_FALSE(scfa::online::ParsePhoneShareRequest("GET / SPDY/3\r\n\r\n").has_value());
  EXPECT_FALSE(scfa::online::ParsePhoneShareRequest("GET index.html HTTP/1.1\r\n\r\n").has_value());
  EXPECT_FALSE(scfa::online::ParsePhoneShareRequest(" / HTTP/1.1\r\n\r\n").has_value());
}

TEST_F(
  Share,
  GivesTheFilesAndASessionOnlyForTheRightPin
)
{
  Start();
  EXPECT_EQ(Post(port, "/api/localsend/v2/prepare-download").status, 401);
  EXPECT_EQ(Post(port, "/api/localsend/v2/prepare-download?pin=").status, 401);
  EXPECT_EQ(Post(port, "/api/localsend/v2/prepare-download?pin=654321").status, 401);

  const Reply reply = Post(port, "/api/localsend/v2/prepare-download?pin=123456");
  ASSERT_EQ(reply.status, 200) << reply.body;
  EXPECT_EQ(reply.Header("Content-Type"), "application/json");
  const auto json = scfa::online::ParseJson(reply.body);
  ASSERT_TRUE(json.has_value()) << json.error();
  EXPECT_EQ(json->String("sessionId").size(), 32u);
  const auto* info = json->Get("info");
  ASSERT_NE(info, nullptr);
  EXPECT_EQ(info->String("alias"), "Test PC");
  EXPECT_EQ(info->String("version"), "2.0");
  EXPECT_TRUE(info->Bool("download"));
  const auto* files = json->Get("files");
  ASSERT_NE(files, nullptr);
  ASSERT_EQ(files->members.size(), 2u);
  const auto* first = files->Get("0");
  ASSERT_NE(first, nullptr);
  EXPECT_EQ(first->String("id"), "0");
  EXPECT_EQ(first->String("fileName"), "fa/gamedata/units.scd");
  EXPECT_EQ(first->String("size"), "300000");
  ASSERT_NE(files->Get("1"), nullptr);
  EXPECT_EQ(files->Get("1")->String("fileName"), "faf/bin/init_faf.lua");
  EXPECT_EQ(files->Get("1")->String("size"), "0");

  // A missing PIN doesn't count as a wrong one, and one wrong PIN doesn't stop it.
  const auto state = share.State();
  EXPECT_TRUE(state.running);
  EXPECT_EQ(state.phone, "127.0.0.1");
  EXPECT_EQ(state.files, 2);
  EXPECT_EQ(state.total, content.size());
}

/**
 * Another device on the network that asks without the PIN isn't the phone the launcher names.
 */
TEST_F(
  Share,
  OnlyAPhoneWithThePinIsNamed
)
{
  Start();
  EXPECT_EQ(Get(port, "/nothing").status, 404);
  EXPECT_EQ(Get(port, "/?pin=000000").status, 200);
  EXPECT_EQ(Get(port, "/api/localsend/v2/download?sessionId=none&fileId=0").status, 403);
  EXPECT_TRUE(share.State().phone.empty()) << share.State().phone;
  // The code's page with the right PIN names it on its own.
  EXPECT_EQ(Get(port, "/?pin=123456").status, 200);
  EXPECT_EQ(share.State().phone, "127.0.0.1");
  EXPECT_FALSE(Session().empty());
}

/**
 * A device that keeps asking without the PIN doesn't hold the share open past its idle time.
 */
TEST_F(
  Share,
  RequestsWithoutThePinDontKeepItOpen
)
{
  settings.idle = std::chrono::seconds(1);
  Start();
  const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(10);
  while (share.State().running && std::chrono::steady_clock::now() < until) {
    (void)Get(port, "/nothing");
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
  }
  const auto state = share.State();
  EXPECT_FALSE(state.running);
  EXPECT_NE(state.stopped.find("No phone asked"), std::string::npos) << state.stopped;
}

TEST_F(
  Share,
  SendsAFileWholeOrFromARangesFirstByte
)
{
  Start();
  const std::string session = Session();
  ASSERT_FALSE(session.empty());
  const std::string download = "/api/localsend/v2/download?sessionId=" + session + "&fileId=";

  const Reply whole = Get(port, download + "0");
  ASSERT_EQ(whole.status, 200);
  EXPECT_EQ(whole.Header("Content-Length"), "300000");
  EXPECT_TRUE(whole.body == content);

  const Reply rest = Get(port, download + "0", "Range: bytes=100000-\r\n");
  ASSERT_EQ(rest.status, 206);
  EXPECT_EQ(rest.Header("Content-Range"), "bytes 100000-299999/300000");
  EXPECT_EQ(rest.Header("Content-Length"), "200000");
  EXPECT_TRUE(rest.body == content.substr(100000));

  const Reply empty = Get(port, download + "1");
  ASSERT_EQ(empty.status, 200);
  EXPECT_EQ(empty.Header("Content-Length"), "0");
  EXPECT_TRUE(empty.body.empty());

  // A range from the end on holds no byte.
  const Reply past = Get(port, download + "0", "Range: bytes=300000-\r\n");
  EXPECT_EQ(past.status, 416);
  EXPECT_EQ(past.Header("Content-Range"), "bytes */300000");
  EXPECT_EQ(Get(port, download + "1", "Range: bytes=0-\r\n").status, 416);

  // units.scd went out twice, whole and its rest: it counts once.
  const auto state = share.State();
  EXPECT_EQ(state.sent, 500000u);
  EXPECT_EQ(state.filesSent, 2);
}

TEST_F(
  Share,
  SendsTheModsListThatIsNoFileHere
)
{
  const auto mods = scfa::online::PhoneShareMods({}, R"({"uiMods":[]})");
  settings.files.push_back(mods.files.front());
  Start();
  const std::string list = "/api/localsend/v2/download?sessionId=" + Session() + "&fileId=2";
  EXPECT_EQ(Get(port, list).body, R"({"uiMods":[]})");
  EXPECT_EQ(Get(port, list, "Range: bytes=10-\r\n").body, "[]}");
}

TEST_F(
  Share,
  AFileSentWholeLeavesTheConnectionOpenForTheNext
)
{
  Start();
  const std::string download = "/api/localsend/v2/download?sessionId=" + Session() + "&fileId=";
  Connection connection(port);
  ASSERT_TRUE(connection.Send(GetRequest(download + "0")));
  const Reply first = connection.Read();
  ASSERT_EQ(first.status, 200);
  EXPECT_EQ(first.Header("Connection"), "");
  EXPECT_TRUE(first.body == content);

  // An empty file and a file's rest do as well, and a request may come before the answer to the one before it.
  ASSERT_TRUE(connection.Send(GetRequest(download + "1") + GetRequest(download + "0", "Range: bytes=299990-\r\n")));
  const Reply empty = connection.Read();
  EXPECT_EQ(empty.status, 200);
  EXPECT_TRUE(empty.body.empty());
  const Reply rest = connection.Read();
  EXPECT_EQ(rest.status, 206);
  EXPECT_TRUE(rest.body == content.substr(299990));

  // Until the phone says it's the last.
  ASSERT_TRUE(connection.Send(GetRequest(download + "0", "Connection: close\r\n")));
  const Reply last = connection.Read();
  EXPECT_EQ(last.Header("Connection"), "close");
  EXPECT_TRUE(last.body == content);
  EXPECT_TRUE(connection.Closed());
  const auto state = share.State();
  EXPECT_EQ(state.sent, 600010u);
  EXPECT_EQ(state.filesSent, 2);
}

/**
 * A connection held open would hold off the idle stop, so only the phone gets one: a file takes its session.
 */
TEST_F(
  Share,
  EveryOtherAnswerEndsTheConnection
)
{
  Start();
  const std::string download = "/api/localsend/v2/download?sessionId=" + Session() + "&fileId=";
  for (const std::string& request : {
         GetRequest("/nothing"),
         GetRequest("/?pin=123456"),
         GetRequest("/api/localsend/v2/download?sessionId=none&fileId=0"),
         GetRequest(download + "2"),
         GetRequest(download + "0", "Range: bytes=300000-\r\n"),
         "GET " + download + "0 HTTP/1.0\r\n\r\n",
       }) {
    const Reply reply = Ask(port, request);
    EXPECT_NE(reply.status, 0) << request;
    EXPECT_EQ(reply.Header("Connection"), "close") << request;
  }
}

TEST_F(
  Share,
  StopDoesntWaitForAnOpenConnection
)
{
  Start();
  Connection connection(port);
  ASSERT_TRUE(connection.Send(GetRequest("/api/localsend/v2/download?sessionId=" + Session() + "&fileId=1")));
  ASSERT_EQ(connection.Read().status, 200);
  const auto before = std::chrono::steady_clock::now();
  share.Stop();
  EXPECT_LT(std::chrono::steady_clock::now() - before, std::chrono::seconds(4));
  EXPECT_TRUE(connection.Closed());
}

TEST_F(
  Share,
  StopDoesntWaitForAPhoneThatStoppedReading
)
{
  // Its Wi-Fi went away in the middle of a file, which is more than the sockets' buffers take.
  const std::uint64_t size = 64u << 20;
  Write(folder / "long.sfd", "");
  fs::resize_file(folder / "long.sfd", size);
  settings.files.push_back({"fa/movies/long.sfd", folder / "long.sfd", size});
  Start();
  Connection connection(port);
  ASSERT_TRUE(connection.Send(GetRequest("/api/localsend/v2/download?sessionId=" + Session() + "&fileId=2")));
  std::this_thread::sleep_for(std::chrono::milliseconds(500));
  const auto before = std::chrono::steady_clock::now();
  share.Stop();
  EXPECT_LT(std::chrono::steady_clock::now() - before, std::chrono::seconds(4));
}

TEST_F(
  Share,
  RefusesADownloadWithoutASessionOrOfAFileItDoesntHave
)
{
  Start();
  const std::string session = Session();
  ASSERT_FALSE(session.empty());
  EXPECT_EQ(Get(port, "/api/localsend/v2/download?fileId=0").status, 403);
  EXPECT_EQ(Get(port, "/api/localsend/v2/download?sessionId=0123456789abcdef0123456789abcdef&fileId=0").status, 403);
  for (const char* id : {"2", "", "x", "-1", "1e3", "99999999999"}) {
    EXPECT_EQ(Get(port, "/api/localsend/v2/download?sessionId=" + session + "&fileId=" + id).status, 404) << id;
  }
  EXPECT_EQ(Post(port, "/api/localsend/v2/download?sessionId=" + session + "&fileId=0").status, 404);
  EXPECT_EQ(Get(port, "/api/localsend/v2/upload").status, 404);
  EXPECT_EQ(Ask(port, "hello\r\n\r\n").status, 400);
  // A head one byte past 8 KiB, so the share has read all of it when it answers.
  const std::string head = "GET / HTTP/1.1\r\nX: ";
  EXPECT_EQ(Ask(port, head + std::string(8 * 1024 + 1 - head.size(), 'a')).status, 431);
  EXPECT_EQ(share.State().sent, 0u);
}

TEST_F(
  Share,
  TheCodesAddressLeadsIntoTheAppOnlyWithTheRightPin
)
{
  settings.alias = "Test PC <1>";
  Start();
  const std::string android = "User-Agent: Mozilla/5.0 (Linux; Android 10; K) Chrome/133.0.6943.49 Mobile\r\n";
  const std::string link = "intent://share?host=127.0.0.1&port=" + std::to_string(port) +
    "&pin=123456&name=Test%20PC%20%3C1%3E#Intent;scheme=scfare;package=dev.draiget.scfare;"
    "S.browser_fallback_url=http%3A%2F%2F127.0.0.1%3A" +
    std::to_string(port) + "%2F%3Fpin%3D123456%26page;end";

  // A phone goes on into the app; without it, its browser opens the fallback.
  const Reply phone = Get(port, "/?pin=123456", android);
  ASSERT_EQ(phone.status, 302);
  EXPECT_EQ(phone.Header("Location"), link);
  EXPECT_TRUE(phone.body.empty());

  std::string escaped;
  for (const char c : link) {
    escaped += c == '&' ? std::string("&amp;") : std::string(1, c);
  }
  const Reply fallback = Get(port, "/?pin=123456&page", android);
  ASSERT_EQ(fallback.status, 200);
  EXPECT_NE(fallback.body.find("href=\"" + escaped + "\""), std::string::npos) << fallback.body;
  EXPECT_NE(fallback.body.find("isn't on this phone"), std::string::npos);

  // Another browser gets the page with the link.
  const Reply right = Get(port, "/?pin=123456");
  ASSERT_EQ(right.status, 200);
  EXPECT_EQ(right.Header("Content-Type"), "text/html; charset=utf-8");
  EXPECT_NE(right.body.find("href=\"" + escaped + "\""), std::string::npos) << right.body;
  EXPECT_NE(right.body.find("Test PC &lt;1&gt;"), std::string::npos);
  EXPECT_EQ(right.body.find("Test PC <1>"), std::string::npos);

  const Reply wrong = Get(port, "/?pin=000000", android);
  ASSERT_EQ(wrong.status, 200);
  EXPECT_EQ(wrong.body.find("intent://"), std::string::npos);
  EXPECT_NE(wrong.body.find("wrong"), std::string::npos);

  const Reply plain = Get(port, "/");
  ASSERT_EQ(plain.status, 200);
  EXPECT_EQ(plain.body.find("intent://"), std::string::npos);
  EXPECT_NE(plain.body.find("From computer"), std::string::npos);

  // Without a Host header the page doesn't know an address the phone reaches.
  const Reply hostless = Ask(port, "GET /?pin=123456 HTTP/1.1\r\n" + android + "\r\n");
  ASSERT_EQ(hostless.status, 200);
  EXPECT_EQ(hostless.body.find("intent://"), std::string::npos);
}

/**
 * Every address of 127.0.0.0/8 is this computer's: another one stands for another device on the network.
 */
TEST_F(
  Share,
  FiveWrongPinsShutOutTheirAddressAlone
)
{
#if SCFA_PLATFORM_MACOS // only 127.0.0.1 is this computer's there
  GTEST_SKIP() << "cannot work here: macOS answers on 127.0.0.1 alone, another address needs an administrator";
#endif
  Start();
  const std::string ask = "/api/localsend/v2/prepare-download?pin=";
  for (int i = 1; i < scfa::online::kPhoneShareWrongPins; ++i) {
    // The page counts too: the PIN in its address is as good as the app's.
    EXPECT_EQ(Get(port, "/?pin=11111" + std::to_string(i)).status, 200);
  }
  EXPECT_EQ(Post(port, ask + "999999").status, 401);
  // From now on not even the right one, or trying on would find it.
  EXPECT_EQ(Post(port, ask + "123456").status, 429);
  EXPECT_NE(Get(port, "/?pin=123456").body.find("Too many wrong PINs"), std::string::npos);
  EXPECT_TRUE(share.State().running);
  Connection other(port, "127.0.0.2");
  ASSERT_TRUE(other.Send("POST " + ask + "123456 HTTP/1.1\r\nHost: 127.0.0.1\r\nContent-Length: 0\r\n\r\n"));
  EXPECT_EQ(other.Read().status, 200);
  EXPECT_EQ(share.State().phone, "127.0.0.2");
}

TEST_F(
  Share,
  StrangersConnectionsDontKeepAPhoneOut
)
{
#if SCFA_PLATFORM_MACOS // only 127.0.0.1 is this computer's there
  GTEST_SKIP() << "cannot work here: macOS answers on 127.0.0.1 alone, another address needs an administrator";
#endif
  Start();
  const auto begin = std::chrono::steady_clock::now();
  // More than the share holds, from several addresses, none of which says a word.
  std::vector<std::unique_ptr<Connection>> silent;
  for (int device = 2; device < 12; ++device) {
    for (int i = 0; i < 6; ++i) {
      silent.push_back(std::make_unique<Connection>(port, "127.0.0." + std::to_string(device)));
    }
  }
  EXPECT_FALSE(Session().empty());
  EXPECT_LT(std::chrono::steady_clock::now() - begin, std::chrono::seconds(4));
}

TEST_F(
  Share,
  ARequestSentByDripsEnds
)
{
  settings.requestTime = std::chrono::milliseconds(600);
  Start();
  Connection slow(port);
  const auto begin = std::chrono::steady_clock::now();
  // A byte every so often, always within a single receive's own wait.
  bool open = true;
  while (open && std::chrono::steady_clock::now() - begin < std::chrono::seconds(8)) {
    (void)slow.Send("G");
    open = !slow.Closed(std::chrono::milliseconds(100));
  }
  EXPECT_FALSE(open);
  EXPECT_LT(std::chrono::steady_clock::now() - begin, std::chrono::seconds(5));
}

TEST_F(
  Share,
  AStrangersConnectionDoesntHoldOffTheIdleStop
)
{
  settings.idle = std::chrono::seconds(1);
  Start();
  const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(8);
  std::unique_ptr<Connection> held;
  while (share.State().running && std::chrono::steady_clock::now() < until) {
    held = std::make_unique<Connection>(port);
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
  }
  EXPECT_FALSE(share.State().running);
}

TEST_F(
  Share,
  StopsAfterManyWrongPinsFromEverywhere
)
{
#if SCFA_PLATFORM_MACOS // only 127.0.0.1 is this computer's there
  GTEST_SKIP() << "cannot work here: macOS answers on 127.0.0.1 alone, another address needs an administrator";
#endif
  Start();
  const auto wrong = [&](const int device, const int pin) {
    Connection other(port, "127.0.1." + std::to_string(device));
    (void)other.Send("GET /?pin=99999" + std::to_string(pin) + " HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n");
    return other.Read().status;
  };
  constexpr int kAddresses = scfa::online::kPhoneShareWrongPinsInAll / scfa::online::kPhoneShareWrongPins;
  for (int device = 1; device <= kAddresses; ++device) {
    EXPECT_TRUE(share.State().running) << device;
    for (int i = 0; i < scfa::online::kPhoneShareWrongPins; ++i) {
      EXPECT_EQ(wrong(device, i), 200);
    }
  }
  const auto state = share.State();
  EXPECT_FALSE(state.running);
  EXPECT_NE(state.stopped.find("wrong PINs"), std::string::npos) << state.stopped;

  // Stop clears it; a new start is a new share.
  share.Stop();
  EXPECT_FALSE(share.State().running);
  EXPECT_TRUE(share.State().stopped.empty());
  Start();
  EXPECT_FALSE(Session().empty());
}

TEST_F(
  Share,
  StopsWhenNoPhoneAsksForAWhile
)
{
  settings.idle = std::chrono::seconds(1);
  Start();
  const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(10);
  while (share.State().running && std::chrono::steady_clock::now() < until) {
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
  }
  const auto state = share.State();
  EXPECT_FALSE(state.running);
  EXPECT_NE(state.stopped.find("No phone asked"), std::string::npos) << state.stopped;
}

TEST_F(
  Share,
  ATakenPortGivesWayToAFreeOne
)
{
  Start();
  const std::uint16_t taken = port;
  PhoneShare second;
  PhoneShareSettings same = settings;
  same.port = taken;
  const auto started = second.Start(same);
  ASSERT_TRUE(started.has_value()) << started.error();
  EXPECT_TRUE(second.State().running);
  EXPECT_NE(second.State().port, taken);
  // Both answer, each on its own port.
  EXPECT_FALSE(Session().empty());
  port = second.State().port;
  EXPECT_FALSE(Session().empty());
}

TEST(
  PhoneShareAddresses,
  HasNoLoopbackOrLinkLocalAddress
)
{
  for (const std::string& address : scfa::online::PhoneShareAddresses()) {
    EXPECT_FALSE(address.starts_with("127.")) << address;
    EXPECT_FALSE(address.starts_with("169.254.")) << address;
    in_addr parsed{};
    EXPECT_EQ(inet_pton(AF_INET, address.c_str(), &parsed), 1) << address;
  }
}

TEST_F(
  Share,
  ServesApkBehindPinAndTracksCompletion
)
{
  const std::string apkBytes = TestBytes(2048);
  Write(folder / "scfa-re.apk", apkBytes);
  settings.apkPath = folder / "scfa-re.apk";
  Start();

  // Without PIN or with wrong PIN -> 401.
  EXPECT_EQ(Get(port, "/apk").status, 401);
  EXPECT_EQ(Get(port, "/apk?pin=999999").status, 401);
  EXPECT_FALSE(share.State().apkDownloaded);

  // Fallback page links to the APK.
  const Reply page = Get(port, "/?pin=123456&page");
  EXPECT_EQ(page.status, 200);
  EXPECT_NE(page.body.find("/apk?pin=123456"), std::string::npos);
  EXPECT_NE(page.body.find("DOWNLOAD APK"), std::string::npos);

  // Range request returns 206 with tail bytes and does NOT mark the full APK downloaded; past-end returns 416.
  const Reply partial = Get(port, "/apk?pin=123456", "Range: bytes=1000-\r\n");
  EXPECT_EQ(partial.status, 206);
  EXPECT_EQ(partial.body, apkBytes.substr(1000));
  EXPECT_FALSE(share.State().apkDownloaded);
  EXPECT_EQ(Get(port, "/apk?pin=123456", "Range: bytes=2048-\r\n").status, 416);

  // Full download returns 200 with APK content-type and sets apkDownloaded.
  const Reply full = Get(port, "/apk?pin=123456");
  EXPECT_EQ(full.status, 200);
  EXPECT_EQ(full.Header("Content-Type"), "application/vnd.android.package-archive");
  EXPECT_EQ(full.body, apkBytes);
  const auto state = share.State();
  EXPECT_TRUE(state.hasApk);
  EXPECT_EQ(state.apkSize, apkBytes.size());
  EXPECT_TRUE(state.apkDownloaded);
  EXPECT_GE(state.apkSent, apkBytes.size());
}

/**
 * The app's address counts wrong PINs as the page and the game files do: it is no way to try on.
 */
TEST_F(
  Share,
  WrongPinsAtTheApkShutOutTheirAddress
)
{
  Write(folder / "scfa-re.apk", TestBytes(128));
  settings.apkPath = folder / "scfa-re.apk";
  Start();
  for (int i = 0; i < scfa::online::kPhoneShareWrongPins; ++i) {
    EXPECT_EQ(Get(port, "/apk?pin=11111" + std::to_string(i)).status, 401);
  }
  EXPECT_EQ(Get(port, "/apk?pin=123456").status, 429);
  EXPECT_EQ(Post(port, "/api/localsend/v2/prepare-download?pin=123456").status, 429);
  EXPECT_TRUE(share.State().running);
  EXPECT_FALSE(share.State().apkDownloaded);
}

/**
 * The launcher starts a new share for the game files, with a new PIN. The phone's browser may still ask for the APK
 * with the old one, as often as it likes: the app gets its files all the same.
 */
TEST_F(
  Share,
  AnOldPinAskedAgainDoesntShutThePhoneOut
)
{
  Write(folder / "scfa-re.apk", TestBytes(128));
  settings.apkPath = folder / "scfa-re.apk";
  Start();
  for (int i = 0; i < 2 * scfa::online::kPhoneShareWrongPins; ++i) {
    EXPECT_EQ(Get(port, "/apk?pin=654321").status, 401);
  }
  EXPECT_FALSE(Session().empty());
}

namespace
{
  /**
   * A share that holds each connection's thread as it ends, until the test is over.
   */
  class ShareThatHoldsEndedConnections : public Share
  {
  protected:
    void SetUp() override
    {
      Share::SetUp();
      settings.requestTime = std::chrono::minutes(10); // no open one ends by itself, however slow the machine
      settings.ending = [this](const bool closed) {
        if (closed == holdClosed) {
          over.wait(false);
        }
      };
    }

    void TearDown() override
    {
      over = true;
      over.notify_all();
      Share::TearDown();
    }

    /**
     * Opens a connection, sends `request` and reads the answer to its end; the connection stays open here.
     */
    void AskOnANewConnection(
      const std::string& request,
      const int status
    )
    {
      SCOPED_TRACE(request);
      connections.push_back(std::make_unique<Connection>(port, "127.0.0.1"));
      ASSERT_TRUE(connections.back()->Send(request));
      last = connections.back()->Read();
      ASSERT_EQ(last.status, status) << "connection " << connections.size();
    }

    /**
     * With one place left: the second one gets an answer only when the first has given its place up.
     */
    void AskTwice(
      const std::string& request,
      const int status
    )
    {
      ASSERT_NO_FATAL_FAILURE(AskOnANewConnection(request, status));
      ASSERT_NO_FATAL_FAILURE(AskOnANewConnection(request, status));
    }

    std::vector<std::unique_ptr<Connection>> connections;
    Reply last;
    /**
     * Whether a connection is held once it is closed, or before, with its last answer out.
     */
    std::atomic<bool> holdClosed{false};
    std::atomic<bool> over{false};
  };
} // namespace

// Who has read an answer to its end may open the next connection at once: the one before no longer takes a place,
// however long its thread still needs.
TEST_F(
  ShareThatHoldsEndedConnections,
  AStrangersAnsweredConnectionTakesNoPlace
)
{
  Start();
  // All but one of the six that a stranger may have; none says a word.
  for (int i = 0; i < 5; ++i) {
    connections.push_back(std::make_unique<Connection>(port, "127.0.0.1"));
  }
  ASSERT_NO_FATAL_FAILURE(AskTwice(GetRequest("/nothing"), 404));
  ASSERT_NO_FATAL_FAILURE(AskTwice("nonsense\r\n\r\n", 400));
  ASSERT_NO_FATAL_FAILURE(AskTwice("GET /" + std::string(9000, 'a'), 431));
  ASSERT_NO_FATAL_FAILURE(AskTwice(GetRequest("/apk?pin=123456"), 404)); // no app to give
  ASSERT_NO_FATAL_FAILURE(
    AskTwice("POST /api/localsend/v2/prepare-download?pin=000000 HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n", 401)
  );
  ASSERT_NO_FATAL_FAILURE(AskTwice(GetRequest("/api/localsend/v2/download?sessionId=none&fileId=0"), 403));
  ASSERT_NO_FATAL_FAILURE(AskTwice(GetRequest("/"), 200));
}

TEST_F(
  ShareThatHoldsEndedConnections,
  APhonesAnsweredConnectionTakesNoPlace
)
{
  Write(folder / "scfa-re.apk", TestBytes(128));
  settings.apkPath = folder / "scfa-re.apk";
  Write(folder / "short.scd", "less than listed");
  settings.files.push_back({"fa/gamedata/short.scd", folder / "short.scd", 1000});
  Start();
  const std::string prepare = "POST /api/localsend/v2/prepare-download?pin=123456 HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n";
  ASSERT_NO_FATAL_FAILURE(AskOnANewConnection(prepare, 200));
  const auto json = scfa::online::ParseJson(last.body);
  ASSERT_TRUE(json.has_value());
  const std::string file = "/api/localsend/v2/download?sessionId=" + json->String("sessionId") + "&fileId=";
  const std::string close = "Connection: close\r\n";
  // All but one of the 28 that a phone may have, each open for its next file.
  for (int i = 0; i < 27; ++i) {
    ASSERT_NO_FATAL_FAILURE(AskOnANewConnection(GetRequest(file + "1"), 200));
  }
  ASSERT_NO_FATAL_FAILURE(AskTwice(prepare, 200));
  ASSERT_NO_FATAL_FAILURE(AskTwice(GetRequest("/?pin=123456", "User-Agent: Android\r\n"), 302));
  ASSERT_NO_FATAL_FAILURE(AskTwice(GetRequest("/apk?pin=123456"), 200));
  ASSERT_NO_FATAL_FAILURE(AskTwice(GetRequest("/apk?pin=123456", "Range: bytes=128-\r\n"), 416));
  ASSERT_NO_FATAL_FAILURE(AskTwice(GetRequest(file + "0", close), 200));
  ASSERT_NO_FATAL_FAILURE(AskTwice(GetRequest(file + "1", close), 200)); // empty: its head is all there is
  ASSERT_NO_FATAL_FAILURE(AskTwice(GetRequest(file + "0", close + "Range: bytes=300000-\r\n"), 416));
  ASSERT_NO_FATAL_FAILURE(AskTwice(GetRequest(file + "9", close), 404));
  // A file that became shorter ends without a whole answer, and the phone asks again at once.
  holdClosed = true;
  ASSERT_NO_FATAL_FAILURE(AskOnANewConnection(GetRequest(file + "2"), 0));
  EXPECT_FALSE(connections.back()->TimedOut());
  // The other side: one that stays open takes the last place, and the next is refused.
  ASSERT_NO_FATAL_FAILURE(AskOnANewConnection(GetRequest(file + "0"), 200));
  EXPECT_EQ(Connection(port, "127.0.0.1").Read().status, 503);
}

/**
 * A phone that doesn't read its last answers gives their places up and opens more: the threads they hold have a limit
 * of their own.
 */
TEST_F(
  ShareThatHoldsEndedConnections,
  AnsweredConnectionsHoldAtMost64Threads
)
{
  Start();
  const std::string prepare = "POST /api/localsend/v2/prepare-download?pin=123456 HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n";
  for (int i = 0; i < 64; ++i) {
    ASSERT_NO_FATAL_FAILURE(AskOnANewConnection(prepare, 200));
  }
  EXPECT_EQ(Connection(port, "127.0.0.1").Read().status, 503);
}

/**
 * A phone whose Wi-Fi dropped twice within the share's timeouts: sixteen lost connections, and the app's eight new
 * ones.
 */
TEST_F(
  Share,
  APhoneBackFromTwoDropsGetsAllItsConnections
)
{
  Start();
  ASSERT_FALSE(Session().empty());
  std::vector<std::unique_ptr<Connection>> lost;
  for (int i = 0; i < 16; ++i) {
    lost.push_back(std::make_unique<Connection>(port, "127.0.0.1"));
  }
  std::vector<std::unique_ptr<Connection>> back;
  for (int i = 0; i < 8; ++i) {
    back.push_back(std::make_unique<Connection>(port, "127.0.0.1"));
  }
  for (const auto& connection : back) {
    ASSERT_TRUE(connection->Send("GET /?pin=123456&page HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n"));
    EXPECT_EQ(connection->Read().status, 200);
  }
}

TEST_F(
  Share,
  ApkOnlyPageShowsDownloadInsteadOfIntentRedirect
)
{
  const std::string apkBytes = TestBytes(128);
  Write(folder / "scfa-re.apk", apkBytes);
  settings.files.clear();
  settings.apkPath = folder / "scfa-re.apk";
  Start();

  const Reply page = Get(port, "/?pin=123456", "User-Agent: Mozilla/5.0 (Linux; Android 14)\r\n");
  EXPECT_EQ(page.status, 200);
  EXPECT_NE(page.body.find("/apk?pin=123456"), std::string::npos);
  EXPECT_NE(page.body.find("DOWNLOAD APK"), std::string::npos);
  EXPECT_EQ(page.body.find("intent://"), std::string::npos);
}

TEST_F(
  Share,
  Returns404WhenNoApkConfigured
)
{
  Start();
  EXPECT_FALSE(share.State().hasApk);
  EXPECT_EQ(Get(port, "/apk?pin=123456").status, 404);
  const Reply page = Get(port, "/?pin=123456&page");
  EXPECT_EQ(page.status, 200);
  EXPECT_EQ(page.body.find("DOWNLOAD APK"), std::string::npos);
}

namespace
{
  struct RouteAnswer
  {
    int status = 200;
    std::string body;
  };

  class ReleaseServer
  {
  public:
    explicit ReleaseServer(
      std::map<std::string, RouteAnswer> routes
    )
      : mRoutes(std::move(routes))
    {
      (void)net::SocketsInit();
      mListener = net::ListenTcp("127.0.0.1", 0);
      mPort = net::LocalPort(mListener);
      mThread = std::thread([this] {
        while (!mStopping.load()) {
          net::SocketHandle client = ::accept(mListener, nullptr, nullptr);
          if (client == net::kInvalidSocket || mStopping.load()) {
            net::CloseSocket(client);
            return;
          }
          net::NoSigPipe(client);
          std::string request;
          char buf[1024];
          while (request.find("\r\n\r\n") == std::string::npos && request.size() < 8192) {
            const int n = ::recv(client, buf, sizeof(buf), 0);
            if (n <= 0) {
              break;
            }
            request.append(buf, static_cast<std::size_t>(n));
          }
          const std::size_t sp1 = request.find(' ');
          const std::size_t sp2 = sp1 == std::string::npos ? std::string::npos : request.find(' ', sp1 + 1);
          const std::string path =
            (sp1 != std::string::npos && sp2 != std::string::npos) ? request.substr(sp1 + 1, sp2 - sp1 - 1) : "";
          const auto it = mRoutes.find(path);
          const RouteAnswer answer = it != mRoutes.end() ? it->second : RouteAnswer{404, ""};
          if (path == "/apk") {
            ++mApkHits;
          }
          const std::string head = "HTTP/1.1 " + std::to_string(answer.status) + " Test\r\n" +
            "Content-Length: " + std::to_string(answer.body.size()) + "\r\nConnection: close\r\n\r\n";
          (void)net::SendAll(client, head.data(), head.size());
          if (!answer.body.empty()) {
            (void)net::SendAll(client, answer.body.data(), answer.body.size());
          }
          net::CloseSocket(client);
        }
      });
    }

    ~ReleaseServer()
    {
      mStopping = true;
      {
        const Connection wake(mPort);
      }
      net::CloseSocket(mListener);
      if (mThread.joinable()) {
        mThread.join();
      }
    }

    std::string Url(
      const std::string& path
    ) const
    {
      return "http://127.0.0.1:" + std::to_string(mPort) + path;
    }

    int ApkHits() const
    {
      return mApkHits.load();
    }

  private:
    std::map<std::string, RouteAnswer> mRoutes;
    net::SocketHandle mListener = net::kInvalidSocket;
    std::uint16_t mPort = 0;
    std::atomic<bool> mStopping{false};
    std::atomic<int> mApkHits{0};
    std::thread mThread;
  };

  moho::Ed25519Key TestSeed()
  {
    moho::Ed25519Key seed{};
    for (std::size_t i = 0; i < seed.size(); ++i) {
      seed[i] = static_cast<std::uint8_t>(i + 1);
    }
    return seed;
  }

  std::string MakeManifest(
    const std::string& tag,
    const std::string& apkName,
    const std::string& sha256
  )
  {
    return std::string("{\"schema\":1,\"tag\":\"") + tag + "\",\"files\":{\"" + apkName + "\":{\"sha256\":\"" + sha256 +
      "\",\"package\":\"android-arm64\"}}}";
  }
} // namespace

TEST(
  PhoneShareApk,
  PickRequiresSignedManifestAndApk
)
{
  const std::string jsonText = R"([
    {"draft":false,"tag_name":"2026.12.005-nightly","assets":[
      {"name":"scfa-engine-2026.12.005-nightly-android-arm64.apk","browser_download_url":"https://github.com/Draiget/scfa-re/releases/download/2026.12.005-nightly/scfa-engine-2026.12.005-nightly-android-arm64.apk"},
      {"name":"release.json","browser_download_url":"https://github.com/Draiget/scfa-re/releases/download/2026.12.005-nightly/release.json"},
      {"name":"release.json.sig","browser_download_url":"https://github.com/Draiget/scfa-re/releases/download/2026.12.005-nightly/release.json.sig"}
    ]},
    {"draft":false,"prerelease":true,"tag_name":"v1.0.2","assets":[
      {"name":"scfa-engine-v1.0.2-android-arm64.apk","browser_download_url":"https://github.com/Draiget/scfa-re/releases/download/v1.0.2/scfa-engine-v1.0.2-android-arm64.apk"},
      {"name":"release.json","browser_download_url":"https://github.com/Draiget/scfa-re/releases/download/v1.0.2/release.json"},
      {"name":"release.json.sig","browser_download_url":"https://github.com/Draiget/scfa-re/releases/download/v1.0.2/release.json.sig"}
    ]},
    {"draft":false,"tag_name":"v1.0.1","assets":[
      {"name":"scfa-engine-v1.0.1-android-arm64.apk","browser_download_url":"https://github.com/Draiget/scfa-re/releases/download/v1.0.1/scfa-engine-v1.0.1-android-arm64.apk"},
      {"name":"release.json","browser_download_url":"https://github.com/Draiget/scfa-re/releases/download/v1.0.1/release.json"}
    ]},
    {"draft":false,"tag_name":"v1.0.0","assets":[
      {"name":"scfa-engine-v1.0.0-android-arm64.apk","browser_download_url":"https://github.com/Draiget/scfa-re/releases/download/v1.0.0/scfa-engine-v1.0.0-android-arm64.apk"},
      {"name":"release.json","browser_download_url":"https://github.com/Draiget/scfa-re/releases/download/v1.0.0/release.json"},
      {"name":"release.json.sig","browser_download_url":"https://github.com/Draiget/scfa-re/releases/download/v1.0.0/release.json.sig"}
    ]}
  ])";
  const auto parsed = scfa::online::ParseJson(jsonText);
  ASSERT_TRUE(parsed.has_value());
  const auto stable = scfa::update::PickApkReleaseAsset(*parsed);
  ASSERT_TRUE(stable.has_value());
  EXPECT_EQ(stable->tag, "v1.0.0");
  const auto nightly = scfa::update::PickApkReleaseAsset(*parsed, {}, true);
  ASSERT_TRUE(nightly.has_value());
  EXPECT_EQ(nightly->tag, "2026.12.005-nightly");
}

TEST_F(
  Share,
  ResumedApkDownloadMarksCompleted
)
{
  // Use a file larger than kChunk (1 MiB) + loopback socket buffers so closing after 1 MiB interrupts the transfer.
  const std::size_t chunk = 1u << 20;
  const std::size_t size = 9u * chunk;
  const std::string apkBytes(size, 'A');
  Write(folder / "scfa-re.apk", apkBytes);
  settings.apkPath = folder / "scfa-re.apk";
  Start();

  // Retrying only the tail twice must NOT count as a full download because bytes 0..chunk-1 were never sent.
  const std::string tailRange = "Range: bytes=" + std::to_string(chunk) + "-\r\n";
  EXPECT_EQ(Get(port, "/apk?pin=123456", tailRange).status, 206);
  EXPECT_EQ(Get(port, "/apk?pin=123456", tailRange).status, 206);
  EXPECT_FALSE(share.State().apkDownloaded);

  // Send the first chunk starting at byte 0 and close before EOF.
  {
    net::SocketHandle s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    const sockaddr_in to = net::MakeAddress("127.0.0.1", port);
    ASSERT_EQ(connect(s, reinterpret_cast<const sockaddr*>(&to), sizeof(to)), 0);
    const std::string req = "GET /apk?pin=123456 HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n\r\n";
    ASSERT_TRUE(net::SendAll(s, req.data(), req.size()));
    std::string head;
    char ch = 0;
    while (head.find("\r\n\r\n") == std::string::npos) {
      ASSERT_EQ(::recv(s, &ch, 1, 0), 1);
      head.push_back(ch);
    }
    EXPECT_NE(head.find(" 200 "), std::string::npos);
    std::vector<char> sink(chunk);
    std::size_t got = 0;
    while (got < sink.size()) {
      const int n = ::recv(s, sink.data() + got, static_cast<int>(sink.size() - got), 0);
      ASSERT_GT(n, 0);
      got += static_cast<std::size_t>(n);
    }
    net::CloseSocket(s);
  }
  EXPECT_FALSE(share.State().apkDownloaded);

  // Resume from the end of the first chunk: contiguous prefix now reaches EOF.
  const Reply rest = Get(port, "/apk?pin=123456", tailRange);
  EXPECT_EQ(rest.status, 206);
  EXPECT_EQ(rest.body.size(), size - chunk);
  EXPECT_TRUE(share.State().apkDownloaded);
}

/**
 * A connection that breaks off inside the first piece: the phone goes on from the byte that it got, not from the end of
 * a piece (https://github.com/Draiget/scfa-re/issues/1065).
 */
TEST_F(
  Share,
  ApkResumedInsideAPieceMarksCompleted
)
{
  const std::size_t size = 9u << 20;
  Write(folder / "scfa-re.apk", std::string(size, 'A'));
  settings.apkPath = folder / "scfa-re.apk";
  Start();

  constexpr std::size_t kGot = 64u << 10;
  {
    net::SocketHandle s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    // Little room at this end, so that the first piece can't leave the share whole.
    const int room = 16 << 10;
    setsockopt(s, SOL_SOCKET, SO_RCVBUF, reinterpret_cast<const char*>(&room), sizeof(room));
    const sockaddr_in to = net::MakeAddress("127.0.0.1", port);
    ASSERT_EQ(connect(s, reinterpret_cast<const sockaddr*>(&to), sizeof(to)), 0);
    const std::string req = "GET /apk?pin=123456 HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n\r\n";
    ASSERT_TRUE(net::SendAll(s, req.data(), req.size()));
    std::string got;
    std::size_t body = std::string::npos;
    char buffer[4096];
    while (body == std::string::npos || got.size() < body + kGot) {
      const int n = ::recv(s, buffer, sizeof(buffer), 0);
      ASSERT_GT(n, 0);
      got.append(buffer, static_cast<std::size_t>(n));
      if (const std::size_t end = got.find("\r\n\r\n"); body == std::string::npos && end != std::string::npos) {
        body = end + 4;
      }
    }
    net::CloseSocket(s);
  }
  EXPECT_FALSE(share.State().apkDownloaded);

  const Reply rest = Get(port, "/apk?pin=123456", "Range: bytes=" + std::to_string(kGot) + "-\r\n");
  EXPECT_EQ(rest.status, 206);
  EXPECT_EQ(rest.body.size(), size - kGot);
  // The share notes it just after its last byte has left.
  for (int i = 0; i < 100 && !share.State().apkDownloaded; ++i) {
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }
  EXPECT_TRUE(share.State().apkDownloaded);
}

TEST(
  PhoneShareApk,
  RejectsHttp503ManifestWithoutDownloadingApk
)
{
  const fs::path cache = FreshFolder("apk-503");
  const moho::Ed25519Key seed = TestSeed();
  const moho::Ed25519Key pub = moho::Ed25519PublicKey(seed);
  const std::string apkBytes = TestBytes(256);
  ReleaseServer server({
    {"/release.json", {503, ""}},
    {"/release.json.sig", {200, "unused"}},
    {"/apk", {200, apkBytes}},
  });

  scfa::update::ApkReleaseAsset asset;
  asset.tag = "2026.12.001";
  asset.manifestUrl = server.Url("/release.json");
  asset.signatureUrl = server.Url("/release.json.sig");
  asset.apks.emplace_back("scfa-engine-2026.12.001-android-arm64.apk", server.Url("/apk"));

  moho::DownloadWatch watch;
  moho::DownloadPolicy policy;
  policy.quietTries = 1;
  const auto result = scfa::update::FetchAndVerifyApk(asset, cache, watch, pub, policy);
  EXPECT_FALSE(result.has_value());
  EXPECT_NE(result.error().find("503"), std::string::npos) << result.error();
  EXPECT_EQ(server.ApkHits(), 0);
  EXPECT_FALSE(fs::exists(cache / "scfa-engine-2026.12.001-android-arm64.apk"));
  fs::remove_all(cache);
}

TEST(
  PhoneShareApk,
  RejectsInvalidSignatureAndWrongTag
)
{
  const fs::path cache = FreshFolder("apk-badsig");
  const moho::Ed25519Key seed = TestSeed();
  const moho::Ed25519Key pub = moho::Ed25519PublicKey(seed);
  const std::string apkBytes = TestBytes(256);
  const std::string apkName = "scfa-engine-2026.12.001-android-arm64.apk";
  Write(cache / "expected.apk", apkBytes);
  const std::string sha = scfa::update::FileSha256(cache / "expected.apk");
  const std::string manifest = MakeManifest("2026.12.001", apkName, sha);
  std::string badSig = moho::SignEd25519(seed, manifest);
  badSig[0] = static_cast<char>(badSig[0] ^ 0xFF);

  ReleaseServer server({
    {"/release.json", {200, manifest}},
    {"/release.json.sig", {200, badSig}},
    {"/apk", {200, apkBytes}},
  });

  scfa::update::ApkReleaseAsset asset;
  asset.tag = "2026.12.001";
  asset.manifestUrl = server.Url("/release.json");
  asset.signatureUrl = server.Url("/release.json.sig");
  asset.apks.emplace_back(apkName, server.Url("/apk"));

  moho::DownloadWatch watch;
  moho::DownloadPolicy policy;
  policy.quietTries = 1;
  const auto badSigResult = scfa::update::FetchAndVerifyApk(asset, cache / "out", watch, pub, policy);
  EXPECT_FALSE(badSigResult.has_value());
  EXPECT_EQ(server.ApkHits(), 0);

  const std::string goodSig = moho::SignEd25519(seed, manifest);
  const auto wrongTag = scfa::update::VerifyApkRelease(manifest, goodSig, "2026.12.002", pub);
  EXPECT_FALSE(wrongTag.has_value());
  fs::remove_all(cache);
}

TEST(
  PhoneShareApk,
  RevalidatesCachedApkAndRedownloadsWhenTruncated
)
{
  const fs::path cache = FreshFolder("apk-cache");
  const moho::Ed25519Key seed = TestSeed();
  const moho::Ed25519Key pub = moho::Ed25519PublicKey(seed);
  const std::string apkBytes = TestBytes(512);
  const std::string apkName = "scfa-engine-2026.12.001-android-arm64.apk";
  Write(cache / "expected.apk", apkBytes);
  const std::string sha = scfa::update::FileSha256(cache / "expected.apk");
  fs::remove(cache / "expected.apk");
  const std::string manifest = MakeManifest("2026.12.001", apkName, sha);
  const std::string sig = moho::SignEd25519(seed, manifest);

  ReleaseServer server({
    {"/release.json", {200, manifest}},
    {"/release.json.sig", {200, sig}},
    {"/apk", {200, apkBytes}},
  });

  scfa::update::ApkReleaseAsset asset;
  asset.tag = "2026.12.001";
  asset.manifestUrl = server.Url("/release.json");
  asset.signatureUrl = server.Url("/release.json.sig");
  asset.apks.emplace_back(apkName, server.Url("/apk"));

  moho::DownloadWatch watch;
  moho::DownloadPolicy policy;
  policy.quietTries = 1;

  // Plant an older APK in the cache; SaveCachedApkMetadata should remove it after storing the new verified one.
  Write(cache / "scfa-engine-2026.11.001-android-arm64.apk", "old");

  // First fetch downloads and stores signed metadata.
  const auto first = scfa::update::FetchAndVerifyApk(asset, cache, watch, pub, policy);
  ASSERT_TRUE(first.has_value()) << first.error();
  EXPECT_EQ(server.ApkHits(), 1);
  EXPECT_FALSE(fs::exists(cache / "scfa-engine-2026.11.001-android-arm64.apk"));
  EXPECT_TRUE(scfa::update::VerifyCachedApk(cache, "2026.12.001", pub).has_value());

  // Second fetch reuses the verified cache without hitting /apk.
  const auto second = scfa::update::FetchAndVerifyApk(asset, cache, watch, pub, policy);
  ASSERT_TRUE(second.has_value()) << second.error();
  EXPECT_EQ(server.ApkHits(), 1);

  // Tampered tag.txt must fail cache verification.
  Write(cache / "tag.txt", "2026.12.999\n");
  EXPECT_FALSE(scfa::update::VerifyCachedApk(cache, {}, pub).has_value());
  Write(cache / "tag.txt", "2026.12.001\n");
  EXPECT_TRUE(scfa::update::VerifyCachedApk(cache, {}, pub).has_value());

  // Truncate cached APK to 1 byte while keeping its name and tag.txt: verification must fail.
  Write(cache / apkName, "x");
  EXPECT_FALSE(scfa::update::VerifyCachedApk(cache, "2026.12.001", pub).has_value());

  // Next fetch re-downloads and verifies a clean APK.
  const auto repaired = scfa::update::FetchAndVerifyApk(asset, cache, watch, pub, policy);
  ASSERT_TRUE(repaired.has_value()) << repaired.error();
  EXPECT_EQ(server.ApkHits(), 2);
  EXPECT_EQ(fs::file_size(repaired->path), apkBytes.size());
  fs::remove_all(cache);
}

TEST(
  PhoneShareTest,
  PhysicalAdaptersOutrankVirtualAndVpnRoutes
)
{
  using scfa::online::OrderPhoneShareAddresses;
  using scfa::online::OwnNetwork;

  const std::vector<OwnNetwork> networks = {
    {0xC6336402, 24, true, true},   // 198.51.100.2: VPN default route
    {0xCB007101, 20, false, true},  // 203.0.113.1: WSL virtual switch
    {0xC000022A, 24, true, false},  // 192.0.2.42: physical Wi-Fi
    {0x7F000001, 8, false, false},  // 127.0.0.1: loopback (filtered)
    {0xA9FE0102, 16, false, false}, // link-local (filtered)
    {0xC000022A, 24, true, false},  // duplicate
  };
  const std::vector<std::string> ordered = OrderPhoneShareAddresses(networks, "198.51.100.2");
  ASSERT_EQ(ordered.size(), 3u);
  EXPECT_EQ(ordered[0], "192.0.2.42");
  EXPECT_EQ(ordered[1], "198.51.100.2");
  EXPECT_EQ(ordered[2], "203.0.113.1");

  const std::vector<OwnNetwork> physicals = {
    {0xC6336405, 24, false, false}, // 198.51.100.5: physical without gateway
    {0xC000020A, 24, true, false},  // 192.0.2.10: physical with gateway
    {0xC000022A, 24, true, false},  // 192.0.2.42: physical primary
  };
  const std::vector<std::string> physicalOrdered = OrderPhoneShareAddresses(physicals, "192.0.2.42");
  ASSERT_EQ(physicalOrdered.size(), 3u);
  EXPECT_EQ(physicalOrdered[0], "192.0.2.42");
  EXPECT_EQ(physicalOrdered[1], "192.0.2.10");
  EXPECT_EQ(physicalOrdered[2], "198.51.100.5");
}

TEST_F(
  Share,
  SessionDoneAndCancelUpdateState
)
{
  Start();
  const Reply bad = Post(port, "/api/localsend/v2/done?sessionId=unknown");
  EXPECT_EQ(bad.status, 403);

  const std::string session = Session();
  ASSERT_FALSE(session.empty());
  EXPECT_FALSE(share.State().finished);
  EXPECT_FALSE(share.State().cancelled);

  const Reply cancelReply = Post(port, "/api/localsend/v2/cancel?sessionId=" + session);
  EXPECT_EQ(cancelReply.status, 200);
  EXPECT_TRUE(share.State().cancelled);
  EXPECT_FALSE(share.State().finished);

  const Reply doneReply = Post(port, "/api/localsend/v2/done?sessionId=" + session);
  EXPECT_EQ(doneReply.status, 200);
  EXPECT_TRUE(share.State().finished);
  EXPECT_FALSE(share.State().cancelled);
  EXPECT_FALSE(share.State().running);

  // Starting a fresh share clears prior finished/cancelled state.
  Start();
  EXPECT_TRUE(share.State().running);
  EXPECT_FALSE(share.State().finished);
  EXPECT_FALSE(share.State().cancelled);
}

TEST_F(
  Share,
  SessionPlanUpdatesPlannedTotals
)
{
  Start();
  EXPECT_EQ(Post(port, "/api/localsend/v2/plan?sessionId=unknown&bytes=100&files=1").status, 403);

  const std::string session = Session();
  ASSERT_FALSE(session.empty());
  EXPECT_FALSE(share.State().hasPlan);
  EXPECT_EQ(share.State().plannedTotal, 0u);
  EXPECT_EQ(share.State().plannedFiles, 0);

  EXPECT_EQ(Post(port, "/api/localsend/v2/plan?sessionId=" + session + "&bytes=abc&files=1").status, 400);
  EXPECT_EQ(Post(port, "/api/localsend/v2/plan?sessionId=" + session + "&files=1").status, 400);
  EXPECT_EQ(Post(port, "/api/localsend/v2/plan?sessionId=" + session + "&bytes=100&files=-1").status, 400);
  EXPECT_FALSE(share.State().hasPlan);
  EXPECT_EQ(share.State().plannedTotal, 0u);
  EXPECT_EQ(share.State().plannedFiles, 0);

  const Reply planReply = Post(port, "/api/localsend/v2/plan?sessionId=" + session + "&bytes=26214400&files=1");
  EXPECT_EQ(planReply.status, 200);
  EXPECT_TRUE(share.State().hasPlan);
  EXPECT_EQ(share.State().plannedTotal, 26214400u);
  EXPECT_EQ(share.State().plannedFiles, 1);

  EXPECT_EQ(Post(port, "/api/localsend/v2/plan?sessionId=" + session + "&bytes=bad").status, 400);
  EXPECT_TRUE(share.State().hasPlan);
  EXPECT_EQ(share.State().plannedTotal, 26214400u);
  EXPECT_EQ(share.State().plannedFiles, 1);

  const Reply updateReply = Post(port, "/api/localsend/v2/plan?sessionId=" + session + "&bytes=28000000&files=3");
  EXPECT_EQ(updateReply.status, 200);
  EXPECT_TRUE(share.State().hasPlan);
  EXPECT_EQ(share.State().plannedTotal, 28000000u);
  EXPECT_EQ(share.State().plannedFiles, 3);
}

TEST_F(
  Share,
  TwoSessionsKeepRunningUntilBothFinish
)
{
  Start();
  const std::string first = Session();
  const std::string second = Session();
  ASSERT_FALSE(first.empty());
  ASSERT_FALSE(second.empty());
  ASSERT_NE(first, second);

  EXPECT_EQ(Post(port, "/api/localsend/v2/plan?sessionId=" + first + "&bytes=1000&files=2").status, 200);
  EXPECT_EQ(Post(port, "/api/localsend/v2/plan?sessionId=" + second + "&bytes=2000&files=3").status, 200);
  EXPECT_TRUE(share.State().hasPlan);
  EXPECT_EQ(share.State().plannedTotal, 3000u);
  EXPECT_EQ(share.State().plannedFiles, 5);

  EXPECT_EQ(Post(port, "/api/localsend/v2/done?sessionId=" + first).status, 200);
  EXPECT_TRUE(share.State().running);
  EXPECT_FALSE(share.State().finished);

  const Reply secondFile = Get(port, "/api/localsend/v2/download?sessionId=" + second + "&fileId=0");
  EXPECT_EQ(secondFile.status, 200);
  EXPECT_FALSE(secondFile.body.empty());

  EXPECT_EQ(Post(port, "/api/localsend/v2/done?sessionId=" + second).status, 200);
  EXPECT_TRUE(share.State().finished);
  EXPECT_FALSE(share.State().running);
}

TEST_F(
  Share,
  CancelledSessionPlanDoesNotInflateRetryPlan
)
{
  Start();
  const std::string first = Session();
  ASSERT_FALSE(first.empty());
  EXPECT_EQ(Post(port, "/api/localsend/v2/plan?sessionId=" + first + "&bytes=1000&files=2").status, 200);
  EXPECT_EQ(Post(port, "/api/localsend/v2/cancel?sessionId=" + first).status, 200);
  EXPECT_TRUE(share.State().cancelled);
  EXPECT_EQ(share.State().plannedTotal, 1000u);
  EXPECT_EQ(share.State().plannedFiles, 2);

  const std::string second = Session();
  ASSERT_FALSE(second.empty());
  ASSERT_NE(first, second);
  EXPECT_EQ(Post(port, "/api/localsend/v2/plan?sessionId=" + second + "&bytes=2000&files=3").status, 200);
  EXPECT_FALSE(share.State().cancelled);
  EXPECT_EQ(share.State().plannedTotal, 2000u);
  EXPECT_EQ(share.State().plannedFiles, 3);

  EXPECT_EQ(Post(port, "/api/localsend/v2/done?sessionId=" + second).status, 200);
  EXPECT_TRUE(share.State().finished);
  EXPECT_FALSE(share.State().running);
}

TEST_F(
  Share,
  AResumedTransferCountsItsOwnBytesAgainstItsOwnPlan
)
{
  Start();
  const auto begin = [&](const std::uint64_t planned) {
    const std::string session = Session();
    EXPECT_EQ(
      Post(port, "/api/localsend/v2/plan?sessionId=" + session + "&bytes=" + std::to_string(planned) + "&files=1")
        .status,
      200
    );
    return session;
  };
  const auto fetch = [&](const std::string& session, const std::size_t from) {
    const std::string range = "Range: bytes=" + std::to_string(from) + "-\r\n";
    EXPECT_EQ(Get(port, "/api/localsend/v2/download?sessionId=" + session + "&fileId=0", range).status, 206);
  };
  const std::string first = begin(200000);
  fetch(first, content.size() - 200000);
  EXPECT_EQ(share.State().plannedSent, 200000u);
  EXPECT_EQ(Post(port, "/api/localsend/v2/cancel?sessionId=" + first).status, 200);

  // The second try has 50000 bytes to bring: nothing of them is there yet, whatever the first one brought.
  const std::string second = begin(50000);
  EXPECT_EQ(share.State().plannedTotal, 50000u);
  EXPECT_EQ(share.State().plannedSent, 0u);
  fetch(second, content.size() - 20000);
  EXPECT_EQ(share.State().plannedSent, 20000u);
  EXPECT_EQ(share.State().sent, 220000u);

  // Cancelled as well, it is still the only one shown.
  EXPECT_EQ(Post(port, "/api/localsend/v2/cancel?sessionId=" + second).status, 200);
  EXPECT_TRUE(share.State().cancelled);
  EXPECT_EQ(share.State().plannedTotal, 50000u);
  EXPECT_EQ(share.State().plannedSent, 20000u);

  // A third one whose plan got lost doesn't show the old plan, which would stand still.
  fetch(Session(), content.size() - 30000);
  EXPECT_FALSE(share.State().hasPlan);
  EXPECT_EQ(share.State().plannedTotal, 0u);
  EXPECT_EQ(share.State().sent, 250000u);
}

TEST_F(
  Share,
  ANewSessionEndsTheAddresssOldOneThatSaidNothing
)
{
  // The first try lost its Wi-Fi or had too little room, and the app never said that it ended.
  Start();
  const std::string first = Session();
  EXPECT_EQ(Post(port, "/api/localsend/v2/plan?sessionId=" + first + "&bytes=1000&files=2").status, 200);
  EXPECT_EQ(Get(port, "/api/localsend/v2/download?sessionId=" + first + "&fileId=0").status, 200);

  const std::string second = Session();
  EXPECT_FALSE(share.State().cancelled);
  EXPECT_EQ(Post(port, "/api/localsend/v2/plan?sessionId=" + second + "&bytes=2000&files=3").status, 200);
  EXPECT_EQ(share.State().plannedTotal, 2000u);
  EXPECT_EQ(share.State().plannedFiles, 3);

  EXPECT_EQ(Post(port, "/api/localsend/v2/done?sessionId=" + second).status, 200);
  EXPECT_TRUE(share.State().finished);
  EXPECT_FALSE(share.State().running);
}

TEST_F(
  Share,
  AnOldSessionsDownloadEndsWithItsConnection
)
{
  // The computer still sends to the first try when the phone, back on its Wi-Fi, begins the second.
  const std::uint64_t size = 64u << 20;
  Write(folder / "long.sfd", "");
  fs::resize_file(folder / "long.sfd", size);
  settings.files.push_back({"fa/movies/long.sfd", folder / "long.sfd", size});
  Start();
  const auto wait = [](const auto& until) {
    for (int i = 0; i < 200 && !until(); ++i) {
      std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    return until();
  };
  std::string second;
  {
    Connection stuck(port);
    ASSERT_TRUE(stuck.Send(GetRequest("/api/localsend/v2/download?sessionId=" + Session() + "&fileId=2")));
    ASSERT_TRUE(wait([&] {
      return share.State().activeDownloads == 1;
    }));
    second = Session();
    EXPECT_EQ(Post(port, "/api/localsend/v2/done?sessionId=" + second).status, 200);
    EXPECT_FALSE(share.State().finished);
    EXPECT_TRUE(share.State().running);
  }
  EXPECT_TRUE(wait([&] {
    return !share.State().running;
  }));
  EXPECT_TRUE(share.State().finished);
  EXPECT_EQ(share.State().stopped, "Transfer complete");
}

TEST_F(
  Share,
  APhonesEndWaitsForAnotherThatTakesTheApp
)
{
  const std::uint64_t size = 64u << 20;
  Write(folder / "scfa-re.apk", "");
  fs::resize_file(folder / "scfa-re.apk", size);
  settings.apkPath = folder / "scfa-re.apk";
  Start();
  const std::string session = Session();
  const std::string post = " HTTP/1.1\r\nHost: 127.0.0.1\r\nContent-Length: 0\r\n\r\n";
  {
    // The other phone takes the first pieces and then stops, so the app stays on its way. The share counts whole pieces
    // of 1 MB: with nothing read, the first one ends only where the system's buffers hold so much.
    Connection other(port, "127.0.0.2");
    ASSERT_TRUE(other.Send(GetRequest("/apk?pin=123456")));
    ASSERT_TRUE(other.Take(2u << 20));
    for (int i = 0; i < 200 && share.State().apkSent == 0; ++i) {
      std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    ASSERT_GT(share.State().apkSent, 0u);
    EXPECT_EQ(Post(port, "/api/localsend/v2/done?sessionId=" + session).status, 200);
    EXPECT_TRUE(share.State().running);
    EXPECT_FALSE(share.State().finished);
  }
  // Its connection broke off: it goes on with the rest, and then asks for the files.
  {
    Connection other(port, "127.0.0.2");
    ASSERT_TRUE(other.Send(
      GetRequest("/apk?pin=123456", "Connection: close\r\nRange: bytes=" + std::to_string(size - 1000) + "-\r\n")
    ));
    EXPECT_EQ(other.Read().status, 206);
  }
  EXPECT_TRUE(share.State().running);
  std::string second;
  {
    Connection other(port, "127.0.0.2");
    ASSERT_TRUE(other.Send("POST /api/localsend/v2/prepare-download?pin=123456" + post));
    const auto json = scfa::online::ParseJson(other.Read().body);
    ASSERT_TRUE(json.has_value());
    second = json->String("sessionId");
  }
  EXPECT_FALSE(share.State().finished);
  {
    Connection other(port, "127.0.0.2");
    ASSERT_TRUE(other.Send("POST /api/localsend/v2/done?sessionId=" + second + post));
    EXPECT_EQ(other.Read().status, 200);
  }
  for (int i = 0; i < 200 && share.State().running; ++i) {
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
  }
  EXPECT_FALSE(share.State().running);
  EXPECT_TRUE(share.State().finished);
  EXPECT_EQ(share.State().stopped, "Transfer complete");
}

TEST_F(
  Share,
  APhoneThatCancelledAndTakesTheAppIsWaitedFor
)
{
  Write(folder / "scfa-re.apk", "app");
  settings.apkPath = folder / "scfa-re.apk";
  settings.idle = std::chrono::seconds(2);
  Start();
  const std::string first = Session();
  const std::string session = Session();
  EXPECT_EQ(Post(port, "/api/localsend/v2/cancel?sessionId=" + first).status, 200);
  EXPECT_EQ(Get(port, "/apk?pin=123456").body, "app");
  EXPECT_EQ(Post(port, "/api/localsend/v2/done?sessionId=" + session).status, 200);
  EXPECT_TRUE(share.State().running);
  EXPECT_FALSE(share.State().finished);

  // It never comes: the idle time ends the share, and what the other phone got is complete.
  for (int i = 0; i < 200 && share.State().running; ++i) {
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
  }
  EXPECT_FALSE(share.State().running);
  EXPECT_TRUE(share.State().finished);
}

#if SCFA_PLATFORM_POSIX // SIGPIPE, which Windows does not have
/**
 * macOS refuses SO_NOSIGPIPE for a socket whose other side has closed already: a send there must fail all the same, and
 * not end the program.
 */
TEST(
  LinkSocket,
  ASendToAConnectionThatClosedFirstFails
)
{
  int ends[2] = {-1, -1};
  ASSERT_EQ(::socketpair(AF_UNIX, SOCK_STREAM, 0, ends), 0);
  net::CloseSocket(ends[1]);
  net::NoSigPipe(ends[0]);
  EXPECT_FALSE(net::SendAll(ends[0], "a", 1));
  net::CloseSocket(ends[0]);
}
#endif

TEST_F(
  Share,
  AShareThatEndedByItselfClosesItsPort
)
{
  Start();
  EXPECT_EQ(Post(port, "/api/localsend/v2/done?sessionId=" + Session()).status, 200);
  ASSERT_FALSE(share.State().running);
  bool refused = false;
  for (int i = 0; i < 100 && !refused; ++i) {
    refused = !Connection(port).Send(GetRequest("/"));
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }
  EXPECT_TRUE(refused);
  EXPECT_EQ(share.State().stopped, "Transfer complete");
}

TEST_F(
  Share,
  AnotherPhoneOfTheSameAddressGoesOnWithItsSession
)
{
  // Two phones behind a router have one address here: the second one's session mustn't end the first one's transfer.
  Start();
  const std::string first = Session();
  const std::string second = Session();
  EXPECT_EQ(Get(port, "/api/localsend/v2/download?sessionId=" + first + "&fileId=0").status, 200);

  EXPECT_EQ(Post(port, "/api/localsend/v2/done?sessionId=" + second).status, 200);
  EXPECT_TRUE(share.State().running);
  EXPECT_FALSE(share.State().finished);

  EXPECT_EQ(Post(port, "/api/localsend/v2/done?sessionId=" + first).status, 200);
  EXPECT_TRUE(share.State().finished);
  EXPECT_FALSE(share.State().running);
}
