// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation (#853): the master server's rooms (src/online/MasterRooms.h).

#include "online/MasterRooms.h"

#include <algorithm>
#include <chrono>
#include <utility>

#include "platform/Http.h"

namespace scfa::online
{
  namespace
  {
    constexpr const char* kRooms = "/api/v1/rooms";
    constexpr int kMostPlayers = 16; ///< in one game; the room's window has a row for each place

    /**
     * How long until the next question: soon in a room, seldom while the master doesn't answer.
     */
    std::chrono::milliseconds PauseAfter(
      const MasterRooms::View& view
    )
    {
      if (view.state == MasterRooms::State::Failed) {
        return std::chrono::seconds(20);
      }
      return view.own ? std::chrono::milliseconds(1500) : std::chrono::seconds(6);
    }

    /**
     * A room id goes into a path: letters, digits and '-' only.
     */
    bool IsRoomId(
      const std::string& id
    )
    {
      return !id.empty() && id.size() <= 64 && std::all_of(id.begin(), id.end(), [](const char c) {
        return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '-';
      });
    }

    /**
     * A count from the network, clamped before the cast, which a huge or negative number would make undefined.
     */
    int Count(
      const JsonNode& node,
      const char* const key
    )
    {
      return static_cast<int>(std::clamp(node.Number(key), 0.0, 1000000.0));
    }
  } // namespace

  bool MasterRoom::AllReady() const
  {
    return members.size() >= 2 && std::all_of(members.begin(), members.end(), [](const RoomMember& member) {
      return member.ready;
    });
  }

  MasterRoom ReadMasterRoom(
    const JsonNode& node
  )
  {
    MasterRoom room;
    room.id = node.String("id");
    room.name = node.String("name");
    room.map = node.String("map");
    room.region = node.String("region");
    room.state = node.String("state");
    room.waiting = node.String("waiting");
    room.error = node.String("error");
    room.join = node.String("join");
    room.gameVersion = Count(node, "game_version");
    room.maxPlayers = std::min(Count(node, "max_players"), kMostPlayers);
    room.needsCode = node.Bool("has_code");
    room.lobby = node.Bool("lobby");
    room.member = node.Bool("member");
    room.yours = node.Bool("yours");
    const std::string owner = node.String("owner");
    if (
      const JsonNode* const members = node.Get("members"); members != nullptr && members->kind == JsonNode::Kind::Array
    ) {
      for (const JsonNode& item : members->items) {
        RoomMember member;
        member.uid = item.String("uid");
        member.name = item.String("name");
        member.ready = item.Bool("ready");
        member.owner = !owner.empty() && member.uid == owner;
        member.you = item.Bool("you");
        room.members.push_back(std::move(member));
      }
    }
    return room;
  }

  MasterRooms::MasterRooms(
    Caller call
  )
    : mCall(std::move(call))
  {
    mThread = std::thread([this] {
      Run();
    });
  }

  MasterRooms::~MasterRooms()
  {
    {
      const std::lock_guard<std::mutex> lock(mLock);
      mStop = true;
    }
    mWake.notify_all();
    if (mThread.joinable()) {
      mThread.join();
    }
    if (mView.state == State::Live && mView.own && mView.own->member && mView.own->state == "open") {
      (void)mCall("POST", std::string(kRooms) + "/" + mView.own->id + "/leave", "");
    }
  }

  MasterRooms::View MasterRooms::Look() const
  {
    const std::lock_guard<std::mutex> lock(mLock);
    return mView;
  }

  void MasterRooms::Ask(
    Wish wish
  )
  {
    {
      const std::lock_guard<std::mutex> lock(mLock);
      mWishes.push_back(std::move(wish));
      mView.busy = true;
      mView.refusal.clear();
    }
    mWake.notify_all();
  }

  void MasterRooms::AskOwn(
    const Wish::Kind kind,
    const char* const what,
    std::string body
  )
  {
    std::string id;
    {
      const std::lock_guard<std::mutex> lock(mLock);
      if (!mView.own) {
        return;
      }
      id = mView.own->id;
    }
    Ask({kind, "POST", std::string(kRooms) + "/" + id + "/" + what, std::move(body), {}});
  }

  void MasterRooms::Make(
    const NewRoom& room
  )
  {
    std::vector<std::pair<std::string, JsonNode>> body{
      {"name", JsonString(room.name)},
      {"map", JsonString(room.map)},
      {"region", JsonString(room.region)},
      {"game_version", JsonNumber(room.gameVersion)},
      {"max_players", JsonNumber(room.maxPlayers)},
      {"handoff", JsonBool(true)}, // this game can go from the lobby's server to the game's (#854)
    };
    if (!room.code.empty()) {
      body.emplace_back("code", JsonString(room.code));
    }
    Ask({Wish::Kind::Enter, "POST", kRooms, ToJson(JsonObject(std::move(body))), room.code});
  }

  void MasterRooms::Join(
    const std::string& id,
    const std::string& code,
    const int gameVersion
  )
  {
    if (!IsRoomId(id)) {
      const std::lock_guard<std::mutex> lock(mLock);
      mView.refusal = "not a room id: " + id;
      return;
    }
    const JsonNode body =
      JsonObject({{"code", JsonString(code)}, {"game_version", JsonNumber(gameVersion)}, {"handoff", JsonBool(true)}});
    Ask({Wish::Kind::Enter, "POST", std::string(kRooms) + "/" + id + "/join", ToJson(body), code});
  }

  void MasterRooms::Leave()
  {
    AskOwn(Wish::Kind::Leave, "leave", "");
  }

  void MasterRooms::SetReady(
    const bool ready
  )
  {
    AskOwn(Wish::Kind::Change, "ready", ToJson(JsonObject({{"ready", JsonBool(ready)}})));
  }

  void MasterRooms::StartGame()
  {
    AskOwn(Wish::Kind::Change, "start", "");
  }

  void MasterRooms::Forget()
  {
    const std::lock_guard<std::mutex> lock(mLock);
    mView.own.reset();
  }

  void MasterRooms::SetPaused(
    const bool paused
  )
  {
    {
      const std::lock_guard<std::mutex> lock(mLock);
      if (mPaused == paused) {
        return;
      }
      mPaused = paused;
    }
    mWake.notify_all();
  }

  void MasterRooms::Run()
  {
    std::unique_lock<std::mutex> lock(mLock);
    while (!mStop) {
      if (!mWishes.empty()) {
        const Wish wish = std::move(mWishes.front());
        mWishes.pop_front();
        lock.unlock();
        Fulfil(wish);
        lock.lock();
        mView.busy = !mWishes.empty();
        continue;
      }
      const auto wanted = [this] {
        return mStop || !mWishes.empty();
      };
      if (mPaused) {
        mWake.wait(lock, [this, &wanted] {
          return wanted() || !mPaused;
        });
        continue;
      }
      lock.unlock();
      Poll();
      lock.lock();
      mWake.wait_for(lock, PauseAfter(mView), wanted);
    }
  }

  void MasterRooms::Fulfil(
    const Wish& wish
  )
  {
    const auto answer = mCall(wish.method, wish.path, wish.body);
    const std::lock_guard<std::mutex> lock(mLock);
    if (!answer) {
      mView.refusal = answer.error();
      return;
    }
    if (wish.kind == Wish::Kind::Leave) {
      mView.own.reset();
    } else if (const JsonNode* const room = answer->Get("room"); room != nullptr) {
      mView.own = ReadMasterRoom(*room);
      if (wish.kind == Wish::Kind::Enter) {
        mView.ownCode = wish.code;
      }
    }
  }

  void MasterRooms::Poll()
  {
    std::string ownId;
    {
      const std::lock_guard<std::mutex> lock(mLock);
      ownId = mView.own ? mView.own->id : std::string();
    }
    const auto listed = mCall("GET", kRooms, "");
    // A room leaves the list once its game has a server, so the own one is asked for by its id.
    std::expected<JsonNode, std::string> own = std::unexpected(std::string());
    if (listed && !ownId.empty()) {
      own = mCall("GET", std::string(kRooms) + "/" + ownId, "");
    }

    const std::lock_guard<std::mutex> lock(mLock);
    if (!listed) {
      mView.state = State::Failed;
      mView.message = listed.error();
      return;
    }
    mView.state = State::Live;
    mView.message.clear();
    mView.regions.clear();
    if (
      const JsonNode* const regions = listed->Get("regions");
      regions != nullptr && regions->kind == JsonNode::Kind::Array
    ) {
      for (const JsonNode& region : regions->items) {
        mView.regions.push_back(region.text);
      }
    }
    mView.rooms.clear();
    if (const JsonNode* const rooms = listed->Get("rooms"); rooms != nullptr && rooms->kind == JsonNode::Kind::Array) {
      for (const JsonNode& item : rooms->items) {
        mView.rooms.push_back(ReadMasterRoom(item));
      }
    }
    // The player forgot or left it, or entered another one, while this was on its way.
    if ((mView.own ? mView.own->id : std::string()) != ownId || !mWishes.empty()) {
      return;
    }
    if (const JsonNode* const room = own ? own->Get("room") : nullptr; room != nullptr) {
      MasterRoom now = ReadMasterRoom(*room);
      if (now.member) {
        mView.own = std::move(now);
      } else {
        mView.own.reset();
        mView.refusal = "you are no longer in the room " + now.name;
      }
    } else if (ownId.empty()) {
      // A room from before this start of the game, such as after a crash.
      const auto mine = std::find_if(mView.rooms.begin(), mView.rooms.end(), [](const MasterRoom& each) {
        return each.member;
      });
      if (mine != mView.rooms.end()) {
        mView.own = *mine;
        mView.ownCode.clear();
      }
    }
  }

  MasterRooms::Caller CallMasterOverHttp(
    std::string baseUrl,
    std::string userAgent,
    std::function<std::expected<std::string, std::string>()> tokens
  )
  {
    return [baseUrl = std::move(baseUrl), userAgent = std::move(userAgent), tokens = std::move(tokens)](
             const char* const method, const std::string& path, const std::string& body
           ) -> std::expected<JsonNode, std::string> {
      const auto token = tokens();
      if (!token) {
        return std::unexpected("no FAF sign-in: " + token.error());
      }
      platform::http::Call call;
      call.method = method;
      call.url = baseUrl + path;
      call.headers = std::string(body.empty() ? "" : "Content-Type: application/json\r\n") +
        "Accept: application/json\r\nAuthorization: Bearer " + *token + "\r\n";
      call.body = body;
      call.userAgent = userAgent;
      call.followRedirects = false; // the player's token stays with the master
      long status = 0;
      std::string text;
      if (const auto sent = platform::http::Request(call, status, text); !sent) {
        return std::unexpected(sent.error());
      }
      auto answer = ParseJson(text);
      if (!answer) {
        return std::unexpected("the master server answered " + std::to_string(status) + " with text that isn't JSON");
      }
      if (status != 200 || !answer->Bool("ok")) {
        const std::string why = answer->String("error");
        return std::unexpected(why.empty() ? "the master server answered " + std::to_string(status) : why);
      }
      return std::move(*answer);
    };
  }
} // namespace scfa::online
