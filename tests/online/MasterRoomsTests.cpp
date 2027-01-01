// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later

// The launcher's side of the master server's rooms (src/online/MasterRooms.h), against a master made of answers.

#include <gtest/gtest.h>

#include <chrono>
#include <expected>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "online/Json.h"
#include "online/MasterRooms.h"

namespace
{
  using scfa::online::JsonNode;
  using scfa::online::MasterRooms;

  std::string RoomText(
    const std::string& state,
    const std::string& more
  )
  {
    return R"({"id":"ab12","name":"Evening","map":"scmp_009","region":"eu","state":")" + state +
      R"(","game_version":3841,"max_players":4,"has_code":true,"owner":10,)" + more +
      R"("members":[{"uid":10,"name":"Ann","ready":true},{"uid":11,"name":"Bo","ready":false}]})";
  }

  /**
   * Answers by "METHOD /path"; what isn't there is refused with "no <call>".
   */
  class Master
  {
  public:
    void Set(
      const std::string& call,
      const std::string& answer
    )
    {
      const std::lock_guard<std::mutex> lock(mLock);
      mAnswers[call] = answer;
    }

    /**
     * No call gets its answer while the lock is held.
     */
    std::unique_lock<std::mutex> Hold()
    {
      return std::unique_lock<std::mutex>(mLock);
    }

    std::vector<std::string> Calls() const
    {
      const std::lock_guard<std::mutex> lock(mLock);
      return mCalls;
    }

    MasterRooms::Caller Caller()
    {
      return [this](
               const char* const method, const std::string& path, const std::string& body
             ) -> std::expected<JsonNode, std::string> {
        const std::string call = std::string(method) + " " + path;
        const std::lock_guard<std::mutex> lock(mLock);
        if (call.starts_with("POST")) {
          mCalls.push_back(call + (body.empty() ? "" : " " + body));
        }
        const auto found = mAnswers.find(call);
        if (found == mAnswers.end()) {
          return std::unexpected("no " + call);
        }
        return scfa::online::ParseJson(found->second);
      };
    }

  private:
    mutable std::mutex mLock;
    std::map<std::string, std::string> mAnswers;
    std::vector<std::string> mCalls;
  };

  bool Soon(
    const std::function<bool()>& holds
  )
  {
    for (int i = 0; i < 500; ++i) {
      if (holds()) {
        return true;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return false;
  }

  const char* const kNoRooms = R"({"ok":true,"rooms":[],"regions":["eu","ru"]})";
} // namespace

TEST(
  MasterRooms,
  ARoomReadsWithItsOwnerAndReadiness
)
{
  const auto node = scfa::online::ParseJson(RoomText("open", R"("member":true,"yours":false,"waiting":"no server",)"));
  ASSERT_TRUE(node);
  scfa::online::MasterRoom room = scfa::online::ReadMasterRoom(*node);
  EXPECT_EQ(room.id, "ab12");
  EXPECT_EQ(room.gameVersion, 3841);
  EXPECT_EQ(room.maxPlayers, 4);
  EXPECT_EQ(room.waiting, "no server");
  EXPECT_TRUE(room.needsCode);
  EXPECT_TRUE(room.member);
  EXPECT_FALSE(room.yours);
  EXPECT_FALSE(room.lobby);
  ASSERT_EQ(room.members.size(), 2u);
  EXPECT_TRUE(room.members[0].owner);
  EXPECT_FALSE(room.members[1].owner);
  EXPECT_FALSE(room.AllReady());
  room.members[1].ready = true;
  EXPECT_TRUE(room.AllReady());
  room.members.pop_back();
  EXPECT_FALSE(room.AllReady()) << "one player is no game";
}

/**
 * The room's window has a row for each place.
 */
TEST(
  MasterRooms,
  NoAnswerGivesARoomMorePlacesThanAGameHas
)
{
  for (const auto& [text, places] : {std::pair("1e300", 16), {"17", 16}, {"16", 16}, {"-5", 0}, {"null", 0}}) {
    const auto node = scfa::online::ParseJson(std::string(R"({"id":"a","max_players":)") + text + "}");
    ASSERT_TRUE(node);
    EXPECT_EQ(scfa::online::ReadMasterRoom(*node).maxPlayers, places) << text;
  }
}

TEST(
  MasterRooms,
  FromMakingARoomToTheJoinLine
)
{
  Master master;
  master.Set("GET /api/v1/rooms", kNoRooms);
  MasterRooms rooms(master.Caller());
  ASSERT_TRUE(Soon([&] {
    return rooms.Look().state == MasterRooms::State::Live;
  }));
  EXPECT_EQ(rooms.Look().regions, (std::vector<std::string>{"eu", "ru"}));

  const std::string open = R"({"ok":true,"room":)" + RoomText("open", R"("member":true,"yours":true,)") + "}";
  master.Set("POST /api/v1/rooms", open);
  master.Set("GET /api/v1/rooms/ab12", open);
  {
    const auto held = master.Hold();
    rooms.Make({"Evening", "scmp_009", "eu", "", 3841, 4});
    EXPECT_TRUE(rooms.Look().busy);
  }
  ASSERT_TRUE(Soon([&] {
    const auto view = rooms.Look();
    return view.own && !view.busy;
  }));
  ASSERT_EQ(master.Calls().size(), 1u);
  EXPECT_EQ(master.Calls()[0].find("\"code\""), std::string::npos) << "a room without a code has none";
  EXPECT_NE(master.Calls()[0].find("\"game_version\":3841"), std::string::npos);
  EXPECT_NE(master.Calls()[0].find("\"handoff\":true"), std::string::npos);

  // The game stands on a server: the room is out of the list, and its own page has the player's line.
  master.Set(
    "GET /api/v1/rooms/ab12",
    R"({"ok":true,"room":)" + RoomText("handed", R"("member":true,"yours":true,"join":"/connectserver a:1",)") + "}"
  );
  ASSERT_TRUE(Soon([&] {
    const auto view = rooms.Look();
    return view.own && view.own->join == "/connectserver a:1";
  }));
  rooms.Forget();
  EXPECT_FALSE(rooms.Look().own);
}

TEST(
  MasterRooms,
  ARefusalIsSaidUntilTheNextWish
)
{
  Master master;
  master.Set("GET /api/v1/rooms", kNoRooms);
  MasterRooms rooms(master.Caller());
  rooms.Join("ab12", "secret", 3841);
  ASSERT_TRUE(Soon([&] {
    return rooms.Look().refusal == "no POST /api/v1/rooms/ab12/join";
  }));
  EXPECT_FALSE(rooms.Look().own);
  rooms.Join("../planes", "", 3841);
  EXPECT_NE(rooms.Look().refusal.find("not a room id"), std::string::npos) << "an id goes into the path";
  EXPECT_EQ(master.Calls().size(), 1u);
}

TEST(
  MasterRooms,
  APlayerTheRoomDroppedIsToldSo
)
{
  Master master;
  const std::string open = RoomText("open", R"("member":true,"yours":false,)");
  // The room from before this start of the game is found in the list.
  master.Set("GET /api/v1/rooms", R"({"ok":true,"regions":[],"rooms":[)" + open + "]}");
  master.Set("GET /api/v1/rooms/ab12", R"({"ok":true,"room":)" + open + "}");
  MasterRooms rooms(master.Caller());
  ASSERT_TRUE(Soon([&] {
    return rooms.Look().own.has_value();
  }));
  const std::string without = RoomText("open", R"("member":false,"yours":false,)");
  master.Set("GET /api/v1/rooms", R"({"ok":true,"regions":[],"rooms":[)" + without + "]}");
  master.Set("GET /api/v1/rooms/ab12", R"({"ok":true,"room":)" + without + "}");
  ASSERT_TRUE(Soon([&] {
    return !rooms.Look().own;
  }));
  EXPECT_NE(rooms.Look().refusal.find("no longer in the room"), std::string::npos);
}

/**
 * The code goes along with an invite to the room, so it has to be the one of the room the player is in.
 */
TEST(
  MasterRooms,
  TheOwnRoomsCodeIsKnownOnlyFromEnteringIt
)
{
  Master master;
  const std::string open = RoomText("open", R"("member":true,"yours":false,)");
  master.Set("GET /api/v1/rooms", kNoRooms);
  master.Set("GET /api/v1/rooms/ab12", R"({"ok":true,"room":)" + open + "}");
  master.Set("POST /api/v1/rooms/ab12/join", R"({"ok":true,"room":)" + open + "}");
  master.Set("POST /api/v1/rooms/ab12/ready", R"({"ok":true,"room":)" + open + "}");
  MasterRooms rooms(master.Caller());
  rooms.Join("ab12", "secret", 3841);
  ASSERT_TRUE(Soon([&] {
    return rooms.Look().own.has_value();
  }));
  EXPECT_EQ(rooms.Look().ownCode, "secret");
  EXPECT_NE(master.Calls()[0].find("\"handoff\":true"), std::string::npos);
  rooms.SetReady(true);
  rooms.Join("cd34", "other", 3841); // refused: the player stays in the first room
  ASSERT_TRUE(Soon([&] {
    return rooms.Look().refusal == "no POST /api/v1/rooms/cd34/join";
  }));
  EXPECT_EQ(rooms.Look().ownCode, "secret");
  // Forgotten and then found in the list again, as after a crash: nobody typed its code here.
  master.Set("GET /api/v1/rooms", R"({"ok":true,"regions":[],"rooms":[)" + open + "]}");
  rooms.Forget();
  ASSERT_TRUE(Soon([&] {
    return rooms.Look().own.has_value();
  }));
  EXPECT_EQ(rooms.Look().ownCode, "");
}

TEST(
  MasterRooms,
  APlayerWhoLeavesARoomForAnotherEndsUpInTheOther
)
{
  Master master;
  const std::string open = RoomText("open", R"("member":true,"yours":false,)");
  std::string other = open;
  other.replace(other.find("ab12"), 4, "cd34");
  master.Set("GET /api/v1/rooms", kNoRooms);
  master.Set("GET /api/v1/rooms/ab12", R"({"ok":true,"room":)" + open + "}");
  master.Set("GET /api/v1/rooms/cd34", R"({"ok":true,"room":)" + other + "}");
  master.Set("POST /api/v1/rooms/ab12/join", R"({"ok":true,"room":)" + open + "}");
  master.Set("POST /api/v1/rooms/ab12/leave", R"({"ok":true})");
  master.Set("POST /api/v1/rooms/cd34/join", R"({"ok":true,"room":)" + other + "}");
  MasterRooms rooms(master.Caller());
  rooms.Join("ab12", "first", 3841);
  ASSERT_TRUE(Soon([&] {
    return rooms.Look().own.has_value();
  }));
  rooms.Leave();
  rooms.Join("cd34", "second", 3841); // asked for at once, before the answer to the first
  ASSERT_TRUE(Soon([&] {
    const auto view = rooms.Look();
    return view.own && view.own->id == "cd34" && !view.busy;
  }));
  EXPECT_EQ(rooms.Look().ownCode, "second");
  EXPECT_EQ(rooms.Look().refusal, "");
}

TEST(
  MasterRooms,
  TheEndOfTheLauncherLeavesAnOpenRoom
)
{
  Master master;
  const std::string open = RoomText("open", R"("member":true,"yours":false,)");
  master.Set("GET /api/v1/rooms", R"({"ok":true,"regions":[],"rooms":[)" + open + "]}");
  {
    MasterRooms rooms(master.Caller());
    ASSERT_TRUE(Soon([&] {
      return rooms.Look().own.has_value();
    }));
  }
  EXPECT_EQ(master.Calls(), (std::vector<std::string>{"POST /api/v1/rooms/ab12/leave"}));
}
