// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "MatchLobbyCarry.h"

#include <algorithm>
#include <cstdlib>
#include <random>
#include <set>
#include <string_view>

#include "CMessage.h"
#include "CMessageStream.h"
#include "CarryMatch.h"
#include "Common.h"
#include "INetConnection.h"
#include "MatchLobby.h"
#include "MatchLobbyMsg.h"
#include "MatchLobbyPeerFeatures.h"
#include "NetConVars.h"
#include "NetlinkPeers.h"
#include "PeerFeatures.h"
#include "SPeer.h"
#include "lua/LuaObject.h"
#include "lua/LuaTableIterator.h"
#include "moho/app/SimulateStart.h"
#include "moho/lua/CScrLuaBinder.h"
#include "moho/lua/CScrLuaInitForm.h"
#include "moho/lua/CScrLuaObjectFactory.h"
#include "moho/script/CScriptEvent.h"
#include "platform/Process.h"
#include "scfa/core/utils/Logging.h"
#include "platform/NumberText.h"
#if SCFA_SERVER_MODE
#include "remote/client/ServerConnect.h"
#endif

// Added in our engine implementation: see MatchLobbyCarry.h.

namespace scfa
{
  void Logf(const char* fmt, ...);
} // namespace scfa

namespace moho
{
  namespace
  {
    [[nodiscard]] std::string MakeToken()
    {
      std::random_device source;
      static constexpr char kDigits[] = "0123456789abcdef";
      std::string token;
      for (int i = 0; i < 16; ++i) {
        const auto byte = static_cast<unsigned>(source() & 0xFFu);
        token.push_back(kDigits[byte >> 4u]);
        token.push_back(kDigits[byte & 0xFu]);
      }
      return token;
    }

    void Send(
      const SPeer& peer,
      const std::uint8_t kind,
      const std::vector<char>& payload
    )
    {
      CMessage message(EMatchLobbyMsg::LOBMSG_PeerFeatures);
      {
        CMessageStream stream(message);
        stream.Write(kind);
        stream.Write(payload.data(), payload.size());
      }
      peer.peerConnection->Write(message);
    }

    constexpr auto kOfferCheck = std::chrono::seconds(1);

    /**
     * More link offers than two simulating programs exchange before one of their games has launched.
     */
    constexpr std::size_t kMostEarlySignals = 64u;

    [[nodiscard]] std::int32_t OwnerOf(
      const LuaPlus::LuaObject& options
    )
    {
      const LuaPlus::LuaObject owner = options["OwnerID"];
      if (owner.IsNumber()) {
        return static_cast<std::int32_t>(owner.GetNumber());
      }
      return owner.IsString() ? platform::ReadInt(owner.GetString()) : 0;
    }

    /**
     * The lobby's option CheatsEnabled, read as `BuildLaunchInfo` reads it.
     */
    [[nodiscard]] bool CheatsOn(
      const LuaPlus::LuaObject& config
    )
    {
      const LuaPlus::LuaObject options = config["GameOptions"];
      const LuaPlus::LuaObject cheats = options.IsTable() ? options["CheatsEnabled"] : LuaPlus::LuaObject();
      return cheats.IsString() && std::string_view(cheats.GetString()) == "true";
    }

    /**
     * The human players of a lobby's game config; `observers` says whether it has any observer.
     */
    [[nodiscard]] std::set<std::int32_t> HumansOf(
      const LuaPlus::LuaObject& config,
      bool& observers
    )
    {
      std::set<std::int32_t> humans;
      LuaPlus::LuaObject players = config["PlayerOptions"];
      if (players.IsTable()) {
        for (LuaPlus::LuaTableIterator it(&players, 1); !it.m_isDone; it.Next()) {
          const LuaPlus::LuaObject options = it.GetValue();
          if (!options.IsTable()) {
            continue;
          }
          const LuaPlus::LuaObject human = options["Human"];
          if (human.IsBoolean() && human.GetBoolean()) {
            humans.insert(OwnerOf(options));
          }
        }
      }
      LuaPlus::LuaObject watching = config["Observers"];
      observers = false;
      if (watching.IsTable()) {
        for (LuaPlus::LuaTableIterator it(&watching, 1); !it.m_isDone; it.Next()) {
          observers = true;
        }
      }
      return humans;
    }
  } // namespace

  CMatchLobbyCarry::CMatchLobbyCarry(
    CMatchLobby& lobby
  )
    : mLobby(lobby)
  {
    mOwnOffer.canSimulate = SIMULATE_OffersToSimulate();
    RefreshOwnOffer();
#if SCFA_SERVER_MODE
    mOff = scfa::remote::ServerSessionUid() != 0;
#else
    mOff = true;
#endif
  }

  bool CMatchLobbyCarry::Hosting() const
  {
    return mLobby.peerConnection == nullptr;
  }

  bool CMatchLobbyCarry::LinksRelayed() const
  {
    // A launcher's relay gives every other player an address on this PC itself (127.x), and the engine's own links
    // give each a made-up one (240.x and above): neither is where that player's PC is.
    for (const SPeer* const peer : mLobby.peers.owners()) {
      if (peer->uid == mLobby.localUid || peer->address == 0u) {
        continue;
      }
      const std::uint32_t first = peer->address >> 24u;
      if (first == 127u || first >= 240u) {
        return true;
      }
    }
    return false;
  }

  void CMatchLobbyCarry::RefreshOwnOffer()
  {
    // Read again each time: the settings and the links may have changed since the lobby was made.
    const std::uint32_t measured = net_CarryMeasuredSpeed != nullptr ? net_CarryMeasuredSpeed() : 0u;
    mOwnOffer.simSpeedPermille = net_CarrySimSpeed > 0 ? static_cast<std::uint32_t>(net_CarrySimSpeed) : measured;
    mOwnOffer.uploadKbps = static_cast<std::uint32_t>(std::max(0, net_CarryUploadKbps));
    mOwnOffer.port = static_cast<std::uint16_t>(std::clamp(net_CarryPort, 0, 65535));
    mOwnOffer.relayed = LinksRelayed();
    mOwnOffer.overLinks = true;
    mOwnOffer.ownPrograms = net_KeepSimulating != 0 && platform::process::Child::kMayOutlive; // else no protection
    mOwnOffer.programLinks = net_KeepSimulating != 0 && NATIVENET_GetSetup().has_value();
  }

  void CMatchLobbyCarry::PeerEstablished(
    const SPeer& peer
  )
  {
    mOffers.erase(peer.uid);
    if (mOff || net_LobbyPeerFeatures == 0 || peer.peerConnection == nullptr) {
      return;
    }
    RefreshOwnOffer();
    Send(peer, kLobbyCarryOffer, WriteCarryOffer(mOwnOffer));
  }

  bool CMatchLobbyCarry::Receive(
    const SPeer& peer,
    CMessage& message
  )
  {
    const auto size = static_cast<std::size_t>(message.GetMessageSize());
    const char* const payload = message.mBuff.start_ + 3;
    if (size == 0u) {
      return false;
    }
    const auto kind = static_cast<std::uint8_t>(payload[0]);
    if (kind != kLobbyCarryOffer && kind != kLobbyCarryPlan && kind != kLobbyCarrySignal) {
      return false;
    }
    if (mOff || net_LobbyPeerFeatures == 0) {
      return true;
    }
    if (kind == kLobbyCarryOffer) {
      SCarryOffer offer;
      if (ReadCarryOffer(payload + 1, size - 1u, offer)) {
        mOffers[peer.uid] = offer;
        scfa::Logf(
          "LOBBY: player %d:%s tells its speed %u, upload %u kbit/s, port %u%s%s.",
          peer.uid,
          peer.playerName.c_str(),
          offer.simSpeedPermille,
          offer.uploadKbps,
          static_cast<unsigned>(offer.port),
          offer.canSimulate ? "" : "; it can't simulate for others",
          offer.relayed ? "; its links run through a relay" : ""
        );
      }
    } else if (kind == kLobbyCarryPlan) {
      // Only the host's plan counts, and the host's own game makes its own.
      SCarryPlan plan;
      if (!Hosting() && peer.peerConnection == mLobby.peerConnection && ReadCarryPlan(payload + 1, size - 1u, plan)) {
        Adopt(std::move(plan));
      }
    } else if (mEarlySignals.size() < kMostEarlySignals) {
      // A link offer of another PC's simulating program: that PC launched before this one did. It is sent once, so
      // it is kept for this game's own launch.
      mEarlySignals.emplace_back(peer.uid, std::vector<char>(payload + 1, payload + size));
    }
    return true;
  }

  std::vector<SCarryLobbyPlayer> CMatchLobbyCarry::Players() const
  {
    std::vector<SCarryLobbyPlayer> players;
    SCarryLobbyPlayer own;
    own.uid = mLobby.localUid;
    own.announced = net_LobbyPeerFeatures != 0;
    own.offer = mOwnOffer;
    players.push_back(own);
    for (const SPeer* const peer : mLobby.peers.owners()) {
      if (peer->state != ENetworkPlayerState::kEstablished || peer->uid == mLobby.localUid) {
        continue;
      }
      SCarryLobbyPlayer player;
      player.uid = peer->uid;
      const auto offer = mOffers.find(peer->uid);
      const std::uint64_t mask = mLobby.mPeerFeatures->AnnouncedMask(peer->uid);
      player.announced = offer != mOffers.end() && (mask & PeerFeatureBit(EPeerFeature::CarriedPlayers)) != 0u;
      if (offer != mOffers.end()) {
        player.offer = offer->second;
      }
      players.push_back(player);
    }
    std::ranges::sort(players, {}, &SCarryLobbyPlayer::uid);
    return players;
  }

  void CMatchLobbyCarry::Frame()
  {
    if (mOff || net_LobbyPeerFeatures == 0) {
      return;
    }
    // This PC's offer can change in a lobby: its speed probe ends, a setting changes, a relayed link comes up. It is
    // looked at once a second, and the others are told again when it changed.
    if (const auto now = std::chrono::steady_clock::now(); now - mOfferCheckedAt >= kOfferCheck) {
      mOfferCheckedAt = now;
      const SCarryOffer before = mOwnOffer;
      RefreshOwnOffer();
      if (mOwnOffer != before) {
        for (const SPeer* const peer : mLobby.peers.owners()) {
          if (
            peer->state == ENetworkPlayerState::kEstablished && peer->peerConnection != nullptr &&
            peer->uid != mLobby.localUid
          ) {
            Send(*peer, kLobbyCarryOffer, WriteCarryOffer(mOwnOffer));
          }
        }
      }
    }
    if (!Hosting()) {
      return;
    }
    TellWithoutProgram();
    std::vector<SCarryLobbyPlayer> players = Players();
    const bool enabled = net_CarriedPlayers != 0 || mHostChoice;
    const bool ownPrograms = net_OwnPrograms != 0 || mHostChoiceOwnPrograms;
    if (mPlanned && enabled == mPlannedEnabled && ownPrograms == mPlannedOwnPrograms && players == mPlannedFor) {
      return;
    }
    SCarryRules rules;
    rules.enabled = enabled;
    rules.tunnel = net_CarryTunnel;
    rules.ownPrograms = ownPrograms;
    SCarryPlan plan = MakeCarryPlan(players, rules, mPlan.id + 1u, &MakeToken);
    mPlanned = true;
    mPlannedEnabled = enabled;
    mPlannedOwnPrograms = ownPrograms;
    std::vector<std::int32_t> without;
    if (ownPrograms && !plan.Active()) {
      without = WithoutOwnProgram(players, rules);
    }
    if (without != mWithoutProgram) {
      mWithoutProgram = std::move(without);
      mWithoutProgramSince = std::chrono::steady_clock::now();
    }
    mPlannedFor = std::move(players);
    for (const SPeer* const peer : mLobby.peers.owners()) {
      if (
        peer->state == ENetworkPlayerState::kEstablished && peer->peerConnection != nullptr &&
        peer->uid != mLobby.localUid &&
        (mLobby.mPeerFeatures->AnnouncedMask(peer->uid) & PeerFeatureBit(EPeerFeature::CarriedPlayers)) != 0u
      ) {
        Send(*peer, kLobbyCarryPlan, WriteCarryPlan(plan, peer->uid));
      }
    }
    Adopt(std::move(plan));
  }

  /**
   * Tells the host once whose games keep its Crash Protection off. A player's game announces itself after it joined.
   */
  void CMatchLobbyCarry::TellWithoutProgram()
  {
    constexpr std::chrono::seconds kAnnounceTime{4};
    if (
      mWithoutProgram == mToldWithoutProgram || std::chrono::steady_clock::now() - mWithoutProgramSince < kAnnounceTime
    ) {
      return;
    }
    mToldWithoutProgram = mWithoutProgram;
    if (mWithoutProgram.empty()) {
      return; // the plan's own message says that it is on, or the host turned it off
    }
    std::string text = "Crash Protection is off in this game. These players' games can't run it: ";
    for (std::size_t index = 0; index < mWithoutProgram.size(); ++index) {
      text += (index == 0u ? "" : ", ") + NameOf(mWithoutProgram[index]);
    }
    text += ".";
    scfa::Logf("LOBBY: %s", text.c_str());
    mLobby.Msg(text.c_str());
  }

  std::string CMatchLobbyCarry::NameOf(
    const std::int32_t uid
  ) const
  {
    if (uid == mLobby.localUid) {
      return mLobby.playerName.c_str();
    }
    for (const SPeer* const peer : mLobby.peers.owners()) {
      if (peer->uid == uid) {
        return peer->playerName.c_str();
      }
    }
    return "player " + std::to_string(uid);
  }

  std::string CMatchLobbyCarry::AddressOf(
    const std::int32_t uid
  ) const
  {
    for (const SPeer* const peer : mLobby.peers.owners()) {
      if (peer->uid == uid && peer->address != 0u) {
        return NET_GetDottedOctetFromUInt32(peer->address).c_str();
      }
    }
    return {};
  }

  void CMatchLobbyCarry::Adopt(
    SCarryPlan plan
  )
  {
    // The players read it in the lobby's chat when it says something new: who simulates, that nobody is carried any
    // more, or, when the host turns the mode on or off, why every PC simulates.
    const auto isOff = [](const SCarryPlan& one) {
      return one.reason == ECarryReason::ModeOff || one.reason == ECarryReason::OwnPrograms;
    };
    const bool turned = isOff(plan) != isOff(mPlan);
    const bool said = plan.Active() || mPlan.Active() || turned;
    const bool same =
      plan.simulating == mPlan.simulating && plan.carried == mPlan.carried && plan.reason == mPlan.reason;
    mPlan = std::move(plan);
    const std::string text = CarryPlanText(mPlan, [](const std::int32_t uid, void* const context) {
      return static_cast<const CMatchLobbyCarry*>(context)->NameOf(uid);
    }, this);
    scfa::Logf("LOBBY: carried players, plan %u: %s", mPlan.id, text.c_str());
    if (said && !same) {
      mLobby.Msg(text.c_str());
    }
    // The lobby's script shows it in the players' rows, when it has a function for it.
    if (!same) {
      (void)mLobby.RunScript("CarryPlanChanged");
    }
  }

  LuaPlus::LuaObject CMatchLobbyCarry::PlanToLua(
    LuaPlus::LuaState* const state
  ) const
  {
    LuaPlus::LuaObject out;
    out.AssignNewTable(state, 0, 0);
    out.SetBoolean("active", mPlan.Carries());
    out.SetBoolean("on", mPlan.reason != ECarryReason::ModeOff && mPlan.reason != ECarryReason::OwnPrograms);
    out.SetBoolean("overLinks", mPlan.tunnel);
    out.SetString("reason", CarryReasonText(mPlan.reason));
    const std::string text = CarryPlanText(mPlan, [](const std::int32_t uid, void* const context) {
      return static_cast<const CMatchLobbyCarry*>(context)->NameOf(uid);
    }, const_cast<CMatchLobbyCarry*>(this));
    out.SetString("text", text.c_str());
    // By player id as the lobby's script holds it, a string.
    LuaPlus::LuaObject players;
    players.AssignNewTable(state, 0, 0);
    if (mPlan.Carries()) {
      for (const SCarryPlanHost& host : mPlan.simulating) {
        LuaPlus::LuaObject row;
        row.AssignNewTable(state, 0, 0);
        row.SetBoolean("simulates", true);
        LuaPlus::LuaObject carries;
        carries.AssignNewTable(state, 0, 0);
        std::int32_t count = 0;
        for (const SCarryAssignment& one : mPlan.carried) {
          if (one.hostUid == host.uid) {
            carries.SetString(++count, std::to_string(one.uid).c_str());
          }
        }
        row.SetObject("carries", carries);
        players.SetObject(std::to_string(host.uid).c_str(), row);
      }
      for (const SCarryAssignment& one : mPlan.carried) {
        LuaPlus::LuaObject row;
        row.AssignNewTable(state, 0, 0);
        row.SetString("carriedBy", std::to_string(one.hostUid).c_str());
        players.SetObject(std::to_string(one.uid).c_str(), row);
      }
    }
    out.SetObject("players", players);
    return out;
  }

  ECarryLaunch CMatchLobbyCarry::TakeLaunch(
    const LuaPlus::LuaObject& config,
    SSimulateLaunch& out,
    std::string& why
  )
  {
    if (!mPlan.Active()) {
      return ECarryLaunch::Plain;
    }
    // Every game of the lobby holds the same config and the same plan, so each comes to the same answer here.
    bool observers = false;
    const std::set<std::int32_t> humans = HumansOf(config, observers);
    std::set<std::int32_t> planned;
    for (const SCarryPlanHost& host : mPlan.simulating) {
      planned.insert(host.uid);
    }
    for (const SCarryAssignment& entry : mPlan.carried) {
      planned.insert(entry.uid);
    }
    if (observers) {
      why = "Every PC simulates this game: a game with observers has no carried players yet.";
      return ECarryLaunch::Plain;
    }
    if (!mPlan.Carries() && CheatsOn(config)) {
      // A simulating program refuses the commands that make and move units, which such a game is played for.
      why = "Every PC simulates this game: a game with cheats is simulated in the game itself.";
      return ECarryLaunch::Plain;
    }
    if (humans != planned) {
      why = "Every PC simulates this game: its players are not the ones the host's choice was made for.";
      return ECarryLaunch::Plain;
    }
    SCarryPlan plan = mPlan;
    LuaPlus::LuaObject match = config;
    std::int32_t uid = mLobby.localUid;
    if (uid == 0 && plan.simulating.size() == 1u && !plan.Carries()) {
      match = WithLonePlayersId(config, plan); // a skirmish lobby's player
      uid = plan.simulating.front().uid;
    }
    const auto token = plan.tokens.find(uid);
    if (token == plan.tokens.end() || token->second.empty()) {
      why = "This game was told no seat for its player in a game with carried players.";
      return ECarryLaunch::Failed;
    }
    const auto endpoint = [this, uid, &plan](const std::int32_t host) -> std::string {
      const std::uint16_t port = plan.PortOf(host);
      if (host == uid) {
        return SIMULATE_OwnEndpoint(port, false);
      }
      const std::string address = AddressOf(host);
      return address.empty() ? std::string() : address + ":" + std::to_string(port);
    };
    SSimulateLaunch launch;
    launch.uid = uid;
    launch.token = token->second;
    launch.simulating = plan.Simulates(uid);
    launch.tunnel = plan.tunnel;
    launch.hostUid = plan.HostOf(uid);
    launch.hostName = NameOf(launch.hostUid);
    launch.join = endpoint(launch.hostUid);
    if (const std::int32_t second = plan.SecondHostOf(uid); second != 0 && second != uid) {
      launch.secondUid = second;
      launch.secondName = NameOf(second);
      launch.fallback = endpoint(second);
    }
    // Over the lobby's links (issue #720) a carried PC needs no address: it joins at its own end of the tunnel.
    if (launch.join.empty() && !(launch.tunnel && !launch.simulating)) {
      why = "This game has no address for the PC that simulates for it.";
      return ECarryLaunch::Failed;
    }
    const auto keepLink = [this, &launch, &why](const std::int32_t other, const char* const role) {
      const SPeer* peer = nullptr;
      for (const SPeer* const one : mLobby.peers.owners()) {
        if (one->uid == other) {
          peer = one;
        }
      }
      if (peer == nullptr || peer->peerConnection == nullptr || peer->state != ENetworkPlayerState::kEstablished) {
        why = "This game has no link to " + NameOf(other) + ", which " + role + ".";
        return false;
      }
      launch.links.emplace_back(other, peer->peerConnection);
      return true;
    };
    if (launch.simulating) {
      launch.listen = SIMULATE_OwnEndpoint(plan.PortOf(uid), true);
      launch.matchText = CarryMatchText(match, mLobby.hostedTime, plan);
      for (const SCarryPlanHost& host : plan.simulating) {
        if (host.uid != uid && !keepLink(host.uid, "simulates too")) {
          return ECarryLaunch::Failed;
        }
      }
      launch.earlySignals = std::move(mEarlySignals);
      mEarlySignals.clear();
    }
    if (launch.tunnel) {
      // Every link this PC's part of the game travels over: a carried PC's to the two PCs that serve it, a simulating
      // PC's to each carried one. A carried PC closes its other links as it launches, so the link of a simulating PC
      // that serves it neither first nor second may be gone by now: the launch goes on without it.
      if (launch.simulating) {
        for (const SCarryAssignment& entry : plan.carried) {
          const bool serves = plan.HostOf(entry.uid) == uid || plan.SecondHostOf(entry.uid) == uid;
          if (!keepLink(entry.uid, "is carried")) {
            if (serves) {
              return ECarryLaunch::Failed;
            }
            why.clear();
          }
        }
      } else if (
        !keepLink(launch.hostUid, "simulates for it") ||
        (launch.secondUid != 0 && !keepLink(launch.secondUid, "simulates for it next"))
      ) {
        return ECarryLaunch::Failed;
      }
    }
    out = std::move(launch);
    return ECarryLaunch::Carried;
  }

  namespace
  {
    constexpr const char* kGetCarryPlanHelp =
      "table CLobby.GetCarryPlan(self) - who simulates and who is carried in the game this lobby would launch.";
    constexpr const char* kSetCarriedPlayersHelp =
      "CLobby.SetCarriedPlayers(self, on) - the lobby host's choice of a game in which only the fastest PCs simulate.";

    constexpr const char* kSetOwnProgramsHelp =
      "CLobby.SetOwnPrograms(self, on) - the lobby host's choice of a game that every PC simulates in a program of its "
      "own.";

    /**
     * `lobby:GetCarryPlan()`: the host's last plan, for the lobby's rows.
     */
    int GetCarryPlan(
      lua_State* const luaContext
    )
    {
      LuaPlus::LuaState* const state = luaContext ? luaContext->stateUserData : nullptr;
      SCR_ExpectExactArgs(state, 1, kGetCarryPlanHelp);
      const LuaPlus::LuaObject lobbyObject(LuaPlus::LuaStackObject(state, 1));
      const CMatchLobby* const lobby = SCR_FromLua_CMatchLobby(lobbyObject, state);
      LuaPlus::LuaObject plan = lobby->mCarry->PlanToLua(state);
      plan.PushStack(state);
      return 1;
    }

    /**
     * `lobby:SetCarriedPlayers(on)`: the host's game option; other players' games ignore it.
     */
    int SetCarriedPlayers(
      lua_State* const luaContext
    )
    {
      LuaPlus::LuaState* const state = luaContext ? luaContext->stateUserData : nullptr;
      SCR_ExpectExactArgs(state, 2, kSetCarriedPlayersHelp);
      const LuaPlus::LuaObject lobbyObject(LuaPlus::LuaStackObject(state, 1));
      const CMatchLobby* const lobby = SCR_FromLua_CMatchLobby(lobbyObject, state);
      lobby->mCarry->SetHostChoice(lua_toboolean(state->m_state, 2) != 0);
      return 0;
    }

    /**
     * `lobby:SetOwnPrograms(on)`: the host's game option; other players' games ignore it.
     */
    int SetOwnPrograms(
      lua_State* const luaContext
    )
    {
      LuaPlus::LuaState* const state = luaContext ? luaContext->stateUserData : nullptr;
      SCR_ExpectExactArgs(state, 2, kSetOwnProgramsHelp);
      const LuaPlus::LuaObject lobbyObject(LuaPlus::LuaStackObject(state, 1));
      const CMatchLobby* const lobby = SCR_FromLua_CMatchLobby(lobbyObject, state);
      lobby->mCarry->SetHostChoiceOwnPrograms(lua_toboolean(state->m_state, 2) != 0);
      return 0;
    }

    /**
     * Registers the methods with the user script state's `CLobby` when the program starts.
     */
    struct SCarryLuaMethods
    {
      SCarryLuaMethods()
      {
        static CScrLuaBinder getPlan(
          SCR_UserLuaInitSet(),
          "GetCarryPlan",
          &GetCarryPlan,
          &CScrLuaMetatableFactory<CMatchLobby>::Instance(),
          "CLobby",
          kGetCarryPlanHelp
        );
        static CScrLuaBinder setChoice(
          SCR_UserLuaInitSet(),
          "SetCarriedPlayers",
          &SetCarriedPlayers,
          &CScrLuaMetatableFactory<CMatchLobby>::Instance(),
          "CLobby",
          kSetCarriedPlayersHelp
        );
        static CScrLuaBinder setOwnPrograms(
          SCR_UserLuaInitSet(),
          "SetOwnPrograms",
          &SetOwnPrograms,
          &CScrLuaMetatableFactory<CMatchLobby>::Instance(),
          "CLobby",
          kSetOwnProgramsHelp
        );
      }
    };

    const SCarryLuaMethods gCarryLuaMethods{};
  } // namespace
} // namespace moho
