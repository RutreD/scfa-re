// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation (in-game launcher plan, WP4): the launcher's launcher link side of a match
// (src/online/GameLink.h).

#include "online/GameLink.h"

#include <algorithm>
#include <cmath>

#include "online/ReturnPlan.h"

namespace scfa::online
{
  using link::LinkArg;
  using link::LinkMessage;

  namespace
  {
    /**
     * The game writes a tab as "/t" and a newline as "/n" (faf-netbridge Bridge.cpp GameString).
     */
    std::string GameString(
      std::string text
    )
    {
      for (const auto& [from, to] : {std::pair<const char*, const char*>{"/t", "\t"}, {"/n", "\n"}}) {
        std::size_t at = 0;
        while ((at = text.find(from, at)) != std::string::npos) {
          text.replace(at, 2, to);
          at += 1;
        }
      }
      return text;
    }
  } // namespace

  LinkMessage LobbyToLink(
    const JsonNode& message
  )
  {
    LinkMessage out;
    out.command = message.String("command");
    if (const JsonNode* const args = message.Get("args"); args != nullptr && args->kind == JsonNode::Kind::Array) {
      for (const JsonNode& arg : args->items) {
        if (arg.kind == JsonNode::Kind::Number) {
          out.args.push_back(LinkArg::Int(static_cast<std::int32_t>(std::llround(arg.number))));
        } else if (arg.kind == JsonNode::Kind::Bool) {
          out.args.push_back(LinkArg::Int(arg.boolean ? 1 : 0)); // launcher link has no booleans
        } else if (arg.kind == JsonNode::Kind::String) {
          out.args.push_back(LinkArg::Str(arg.text));
        } else {
          out.args.push_back(LinkArg::Str(ToJson(arg)));
        }
      }
    }
    return out;
  }

  JsonNode LinkToLobby(
    const LinkMessage& message
  )
  {
    std::vector<JsonNode> args;
    for (const LinkArg& arg : message.args) {
      args.push_back(arg.kind == LinkArg::Kind::Int ? JsonNumber(arg.number) : JsonString(GameString(arg.text)));
    }
    return JsonObject({
      {"command", JsonString(message.command)},
      {"target", JsonString("game")},
      {"args", JsonArray(std::move(args))},
    });
  }

  GameLink::~GameLink()
  {
    Stop();
  }

  void GameLink::SetLog(
    std::function<void(const char*)> log
  )
  {
    mLog = std::move(log);
  }

  void GameLink::Log(
    const std::string& line
  ) const
  {
    if (mLog) {
      mLog(("game link: " + line).c_str());
    }
  }

  std::string GameLink::GameState() const
  {
    std::lock_guard<std::mutex> lock(mLock);
    return mGameState;
  }

  void GameLink::Start(
    GameLinkSettings settings,
    ToLobby toLobby,
    ToGame toGame
  )
  {
    {
      std::lock_guard<std::mutex> lock(mLock);
      mSettings = std::move(settings);
      mToLobby = std::move(toLobby);
      mToGame = std::move(toGame);
      mGameState.clear();
      mInLobby = false;
      mReturning = false;
      mHeld.clear();
      mNotes = {};
      mPlaces.clear();
    }
    mConnected = true;
  }

  void GameLink::StartReturn(
    GameLinkSettings settings,
    const RunningMatch& match,
    ToLobby toLobby,
    ToGame toGame
  )
  {
    Start(std::move(settings), std::move(toLobby), std::move(toGame));
    std::lock_guard<std::mutex> lock(mLock);
    mReturning = true;
    mNotes.launched = true;
    mNotes.source = match.source;
    mNotes.peers = match.peers;
    for (const RunningMatchPeer& peer : match.peers) {
      mPlaces.emplace_back(peer.id, peer.source);
    }
  }

  void GameLink::SendReturn(
    const RunningMatch& match,
    const std::string& iceServersJson
  )
  {
    for (const LinkMessage& message : ReturnLinkMessages(match, iceServersJson)) {
      Write(message);
    }
    std::vector<LinkMessage> held;
    {
      std::lock_guard<std::mutex> lock(mLock);
      mInLobby = true;
      held.swap(mHeld);
    }
    for (const LinkMessage& message : held) {
      Write(message);
    }
  }

  GameLinkNotes GameLink::Notes() const
  {
    std::lock_guard<std::mutex> lock(mLock);
    return mNotes;
  }

  std::uint64_t GameLink::NotesRevision() const
  {
    std::lock_guard<std::mutex> lock(mLock);
    return mNotes.revision;
  }

  void GameLink::NoteLobbyMessage(
    const LinkMessage& message
  )
  {
    const bool join = message.command == "JoinGame" && message.args.size() == 2;
    const bool connect = message.command == "ConnectToPeer" && message.args.size() == 3;
    const bool leaves = message.command == "DisconnectFromPeer" && !message.args.empty();
    if (!join && !connect && !leaves) {
      return;
    }
    RunningMatchPeer peer;
    peer.id = message.args[leaves ? 0 : 1].number;
    const std::size_t before = mNotes.peers.size();
    std::erase_if(mNotes.peers, [&peer](const RunningMatchPeer& known) {
      return known.id == peer.id;
    });
    if (!leaves) {
      peer.login = message.args[0].text;
      peer.offer = connect && message.args[2].number != 0;
      peer.host = join;
      for (const auto& [id, place] : mPlaces) {
        if (id == peer.id) {
          peer.source = place;
        }
      }
      mNotes.peers.push_back(std::move(peer));
    } else if (mNotes.peers.size() == before) {
      return;
    }
    ++mNotes.revision;
  }

  void GameLink::NoteGameMessage(
    const LinkMessage& message
  )
  {
    if (message.command == "GameState" && !message.args.empty() && message.args[0].text == "Launching") {
      mNotes.launched = true;
      ++mNotes.revision;
    } else if (message.command == "GameEnded") {
      mNotes.over = true;
      ++mNotes.revision;
    } else if (const auto places = ReadRejoinOffer(message)) {
      mNotes.source = places->own;
      mPlaces = places->players;
      // The lobby server says nothing about a player who leaves a running match, but the game does.
      if (!mPlaces.empty()) {
        std::erase_if(mNotes.peers, [this](const RunningMatchPeer& peer) {
          return !std::ranges::contains(mPlaces, peer.id, &std::pair<std::int64_t, int>::first);
        });
      }
      for (RunningMatchPeer& peer : mNotes.peers) {
        for (const auto& [id, place] : mPlaces) {
          if (id == peer.id) {
            peer.source = place;
          }
        }
      }
      ++mNotes.revision;
    }
  }

  void GameLink::Stop()
  {
    std::lock_guard<std::mutex> lock(mLock);
    mToLobby = nullptr;
    mToGame = nullptr;
    mInLobby = false;
    mReturning = false;
    mHeld.clear();
    mConnected = false;
  }

  void GameLink::FromGame(
    const LinkMessage& message
  )
  {
    {
      std::lock_guard<std::mutex> lock(mLock);
      NoteGameMessage(message);
    }
    if (message.command == "RejoinOffer") {
      return; // for this launcher; FAF has no such message
    }
    if (message.command == "GameState" && !message.args.empty()) {
      const std::string state = message.args[0].text;
      std::vector<LinkMessage> held;
      {
        std::lock_guard<std::mutex> lock(mLock);
        mGameState = state;
        if (mReturning && state != "Ended") {
          return;
        }
        if (state == "Lobby") {
          mInLobby = true;
          held.swap(mHeld);
        }
      }
      if (state == "Idle") {
        Write({"IceServers", {LinkArg::Str(mSettings.iceServersJson)}});
        Write(
          {"CreateLobby",
           {LinkArg::Int(mSettings.initMode),
            LinkArg::Int(0),
            LinkArg::Str(mSettings.login),
            LinkArg::Int(mSettings.playerId),
            LinkArg::Int(1)}}
        );
      }
      for (const LinkMessage& out : held) {
        Write(out);
      }
    }
    ToLobby toLobby;
    {
      std::lock_guard<std::mutex> lock(mLock);
      toLobby = mToLobby;
    }
    if (toLobby) {
      toLobby(LinkToLobby(message));
    }
  }

  void GameLink::FromLobby(
    const JsonNode& message
  )
  {
    LinkMessage out = LobbyToLink(message);
    {
      std::lock_guard<std::mutex> lock(mLock);
      NoteLobbyMessage(out);
      if (!mInLobby) {
        mHeld.push_back(std::move(out));
        return;
      }
    }
    Write(out);
  }

  void GameLink::Write(
    const LinkMessage& message
  )
  {
    ToGame toGame;
    {
      std::lock_guard<std::mutex> lock(mLock);
      toGame = mToGame;
    }
    if (!toGame) {
      return;
    }
    toGame(message);
    Log("to game: " + link::DescribeLink(message));
  }
} // namespace scfa::online
