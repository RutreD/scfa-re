// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "MatchLobbyPeerFeatures.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <random>
#include <system_error>

#include <Windows.h>

#include <Windows.h>

#include <Windows.h>

#include "MatchLobby.h"
#include "CMessage.h"
#include "CMessageStream.h"
#include "MatchLobbyMsg.h"
#include "platform/ProgramFolder.h"
#include "scfa/core/utils/Logging.h"
#include "INetConnection.h"
#include "lua/LuaObject.h"
#include "moho/misc/StartupHelpers.h"
#include "moho/sim/FafGameVersion.h"
#include "NetConVars.h"
#include "SPeer.h"
#include "SessionSave.h"
#include "platform/NumberText.h"

using namespace moho;
using namespace scfa::remote::net;

namespace
{
  /**
   * First payload byte of `LOBMSG_PeerFeatures`; 0 is the announcement.
   */
  constexpr std::uint8_t kKindChallenge = 1;
  constexpr std::uint8_t kKindProof = 2;

  constexpr std::size_t kChallengeBytes = 1u + sizeof(StyleChallenge);
  constexpr std::size_t kProofBytes = 1u + sizeof(StyleColor) + sizeof(StyleSignature);

  /**
   * Checks every style. The matching private key is not in this repository.
   */
  constexpr StylePublicKey kStylePublicKey = {
    0xa4, 0x97, 0xd0, 0xa2, 0x6d, 0xc4, 0xbb, 0x65, 0x84, 0xa9, 0xbe, 0x14, 0xb2, 0x95, 0x61, 0xf0,
    0x40, 0x01, 0x85, 0x39, 0xaa, 0x5c, 0x26, 0xb3, 0x54, 0xe2, 0x2c, 0xc8, 0x66, 0xfd, 0xad, 0x58,
  };

  [[nodiscard]] int HexDigit(
    const char c
  ) noexcept
  {
    if (c >= '0' && c <= '9') {
      return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
      return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
      return c - 'A' + 10;
    }
    return -1;
  }

  template <std::size_t N>
  [[nodiscard]] bool ParseHex(
    const std::string& text,
    std::array<std::uint8_t, N>& out
  ) noexcept
  {
    if (text.size() != N * 2u) {
      return false;
    }
    for (std::size_t i = 0; i < N; ++i) {
      const int high = HexDigit(text[i * 2u]);
      const int low = HexDigit(text[i * 2u + 1u]);
      if (high < 0 || low < 0) {
        return false;
      }
      out[i] = static_cast<std::uint8_t>(high * 16 + low);
    }
    return true;
  }

  [[nodiscard]] std::string FormatColor(
    const StyleColor& color
  )
  {
    char text[7];
    std::snprintf(text, sizeof(text), "%02x%02x%02x", color[0], color[1], color[2]);
    return text;
  }

  /**
   * /peerstylekey <file>, otherwise peer_style.key beside the exe (on a Mac, beside its app bundle).
   */
  [[nodiscard]] std::filesystem::path KeyFilePath()
  {
    fa::vector<fa::string> args;
    if (CFG_GetArgOption("/peerstylekey", 1u, &args) && !args.empty()) {
      return std::filesystem::path(args[0].c_str());
    }
    std::array<wchar_t, MAX_PATH> modulePath{};
    const DWORD length = ::GetModuleFileNameW(nullptr, modulePath.data(), static_cast<DWORD>(modulePath.size()));
    if (length == 0U || length >= modulePath.size()) {
      return {};
    }
    const std::filesystem::path program(modulePath.data());
#if SCFA_PLATFORM_POSIX // the client in a Mac app bundle has it beside the bundle
    if (const std::string folder(platform::ProgramFolder(program.string())); !folder.empty()) {
      return std::filesystem::path(folder) / "peer_style.key";
    }
#endif
    return program.parent_path() / L"peer_style.key";
  }

  /**
   * The lobby the wrapped SetSlotInfo below asks. One exists at a time; a rehost
   * installs the next one before the old one goes.
   */
  const CMatchLobbyPeerFeatures* sSlotStyles = nullptr;

  /**
   * The lobby a multiplayer save is passed through (SessionSave.cpp, issue #576), as sSlotStyles.
   */
  const CMatchLobby* sSaveLobby = nullptr;

  bool SendSavePayload(
    const std::int32_t uid,
    const char* const payload,
    const std::size_t size
  )
  {
    if (sSaveLobby == nullptr) {
      return false;
    }
    for (SPeer* const peer : sSaveLobby->peers.owners()) {
      if (peer->uid == uid && peer->state == ENetworkPlayerState::kEstablished && peer->peerConnection != nullptr) {
        CMessage message(EMatchLobbyMsg::LOBMSG_PeerFeatures);
        CMessageStream stream(message);
        stream.Write(payload, size);
        peer->peerConnection->Write(message);
        return true;
      }
    }
    return false;
  }

  std::size_t UnsentSaveBytes(
    const std::int32_t uid
  )
  {
    if (sSaveLobby != nullptr) {
      for (SPeer* const peer : sSaveLobby->peers.owners()) {
        if (peer->uid == uid && peer->peerConnection != nullptr) {
          return peer->peerConnection->UnsentBytes();
        }
      }
    }
    return 0;
  }

  void PushField(
    lua_State* const state,
    const int tableIndex,
    const char* const name
  )
  {
    // Relative to the top before the push; the globals table's index is absolute.
    const int table =
      tableIndex < 0 && tableIndex != LUA_GLOBALSINDEX ? lua_gettop(state) + tableIndex + 1 : tableIndex;
    lua_pushstring(state, name);
    lua_gettable(state, table);
  }

  /**
   * Pushes the lobby script's module table, or returns false with nothing pushed.
   * Looked up, not imported: autolobby games never load that script.
   */
  [[nodiscard]] bool PushLobbyModule(
    lua_State* const state
  )
  {
    PushField(state, LUA_GLOBALSINDEX, "__modules");
    if (lua_type(state, -1) != LUA_TTABLE) {
      lua_pop(state, 1);
      return false;
    }
    PushField(state, -1, "/lua/ui/lobby/lobby.lua");
    lua_remove(state, -2);
    if (lua_type(state, -1) != LUA_TTABLE) {
      lua_pop(state, 1);
      return false;
    }
    return true;
  }

  /**
   * How many wrappers deep the search below follows. Each wrapper keeps the function it
   * wraps as an upvalue: this wrapper, the engine's own lobby hook, a UI mod or two.
   */
  constexpr int kWrapperDepth = 4;

  /**
   * Pushes the upvalue called `name` of the function at the absolute or upvalue index `function`, or of a function it
   * holds as an upvalue, `depth` levels down. False with nothing pushed if not found.
   */
  [[nodiscard]] bool PushUpvalueNamed(
    lua_State* const state,
    const int function,
    const char* const name,
    const int depth
  )
  {
    const int top = lua_gettop(state);
    for (int index = 1;; ++index) {
      const char* const upvalue = lua_getupvalue(state, function, index);
      if (upvalue == nullptr) {
        lua_settop(state, top);
        return false;
      }
      if (std::strcmp(upvalue, name) == 0) {
        return true;
      }
      const int type = lua_type(state, -1);
      if (
        depth > 0 && (type == LUA_TFUNCTION || type == LUA_CFUNCTION) &&
        PushUpvalueNamed(state, lua_gettop(state), name, depth - 1)
      ) {
        // Over the function it was found in.
        lua_replace(state, top + 1);
        return true;
      }
      lua_pop(state, 1);
    }
  }

  /**
   * Pushes the script's file-local GUI, an upvalue of its SetSlotInfo, which is found under whatever wraps it (the
   * function at the absolute or upvalue index `function`). False with nothing pushed if not found.
   */
  [[nodiscard]] bool PushLobbyGui(
    lua_State* const state,
    const int function
  )
  {
    return PushUpvalueNamed(state, function, "GUI", kWrapperDepth);
  }

  /**
   * GUI.slots[slot].name:SetTitleTextColor(style). A failure costs the colour only.
   */
  void PaintSlot(
    lua_State* const state,
    const int function,
    const double slot,
    const std::string& style
  )
  {
    const int top = lua_gettop(state);
    const bool found = PushLobbyGui(state, function);
    if (!found) {
      static bool saidMissing = false;
      if (!saidMissing) {
        saidMissing = true;
        scfa::Warnf("PEERS: the lobby script's GUI was not found, no style shown");
      }
    }
    if (found && lua_type(state, -1) == LUA_TTABLE) {
      PushField(state, -1, "slots");
      if (lua_type(state, -1) == LUA_TTABLE) {
        lua_pushnumber(state, slot);
        lua_gettable(state, -2);
        if (lua_type(state, -1) == LUA_TTABLE) {
          PushField(state, -1, "name");
          if (lua_type(state, -1) == LUA_TTABLE) {
            PushField(state, -1, "SetTitleTextColor");
            lua_pushvalue(state, -2);
            lua_pushstring(state, style.c_str());
            if (LuaCallProtected(state, 2, 0) != 0) {
              scfa::Warnf("PEERS: could not show a style on slot %d", static_cast<int>(slot));
            }
          }
        }
      }
    }
    lua_settop(state, top);
  }

  /**
   * Stands in for the lobby script's SetSlotInfo(slotNum, playerInfo): the script's function is upvalue 1. It sets the
   * name's colour by the slot's state, so a style goes on after it, over the host, player and local colours.
   */
  int SetSlotInfoWithStyle(
    lua_State* const state
  )
  {
    const int argumentCount = lua_gettop(state);
    lua_pushvalue(state, lua_upvalueindex(1));
    for (int index = 1; index <= argumentCount; ++index) {
      lua_pushvalue(state, index);
    }
    lua_call(state, argumentCount, 0);

    if (sSlotStyles == nullptr || argumentCount < 2 || lua_type(state, 2) != LUA_TTABLE) {
      return 0;
    }
    PushField(state, 2, "Human");
    const bool human = lua_toboolean(state, -1) != 0;
    lua_pop(state, 1);
    if (!human) {
      return 0;
    }
    PushField(state, 2, "OwnerID");
    const char* const owner = lua_tostring(state, -1);
    const std::string style = owner != nullptr ? sSlotStyles->StyleOf(platform::ReadInt(owner)) : std::string{};
    lua_pop(state, 1);
    if (!style.empty()) {
      PaintSlot(state, lua_upvalueindex(1), lua_tonumber(state, 1), style);
    }
    return 0;
  }
} // namespace

CMatchLobbyPeerFeatures::CMatchLobbyPeerFeatures(
  const CMatchLobby& lobby
)
  : mLobby(lobby)
  , mFlowField(SCFA_FlowFieldWanted())
{
  LoadKey();
  sSaveLobby = &lobby;
  gSessionSaveLobbySend = &SendSavePayload;
  gSessionSaveLobbyUnsent = &UnsentSaveBytes;
  if (mFlowField) {
    scfa::Logf("PEERS: this lobby plays with flow-field pathing; players without it can't join");
  }
}

CMatchLobbyPeerFeatures::~CMatchLobbyPeerFeatures()
{
  if (sSlotStyles == this) {
    sSlotStyles = nullptr;
  }
  if (sSaveLobby == &mLobby) {
    sSaveLobby = nullptr;
    gSessionSaveLobbySend = nullptr;
    gSessionSaveLobbyUnsent = nullptr;
    SESSIONSAVE_LobbyClosed();
  }
}

void CMatchLobbyPeerFeatures::InstallSlotStyles(
  lua_State* const state
)
{
  sSlotStyles = this;

  const int top = lua_gettop(state);
  if (PushLobbyModule(state)) {
    PushField(state, -1, "SetSlotInfo");
    // LUA_TFUNCTION is a script function in this fork; a C function here has its own
    // type, and is the wrapper already, from the lobby before this one.
    if (lua_type(state, -1) == LUA_TFUNCTION) {
      lua_pushstring(state, "SetSlotInfo");
      lua_pushvalue(state, -2);
      lua_pushcclosure(state, &SetSlotInfoWithStyle, 1);
      lua_settable(state, -4);
    }
  }
  lua_settop(state, top);
}

void CMatchLobbyPeerFeatures::PaintPeer(
  lua_State* const state,
  const std::int32_t uid
) const
{
  const std::string style = StyleOf(uid);
  const int top = lua_gettop(state);
  if (!style.empty() && PushLobbyModule(state)) {
    const int module = lua_gettop(state);
    PushField(state, module, "FindSlotForID");
    lua_pushstring(state, std::to_string(uid).c_str());
    if (LuaCallProtected(state, 1, 1) == 0 && lua_type(state, -1) == LUA_TNUMBER) {
      const double slot = lua_tonumber(state, -1);
      PushField(state, module, "SetSlotInfo");
      if (lua_type(state, -1) == LUA_CFUNCTION) {
        PaintSlot(state, lua_gettop(state), slot, style);
      }
    }
  }
  lua_settop(state, top);
}

void CMatchLobbyPeerFeatures::LoadKey()
{
  const std::filesystem::path path = KeyFilePath();
  std::error_code error;
  if (path.empty() || !std::filesystem::is_regular_file(path, error)) {
    return;
  }

  // The seed in hex, then the colour as rrggbb.
  std::ifstream file(path);
  std::string seedText;
  std::string colorText;
  file >> seedText >> colorText;

  StyleSeed seed{};
  StyleColor color{};
  const bool parsed = ParseHex(seedText, seed) && ParseHex(colorText, color);
  seedText.assign(seedText.size(), '\0');
  if (!parsed) {
    scfa::Warnf("PEERS: style key file is malformed, no style");
    return;
  }

  auto key = std::make_unique<StyleSigningKey>();
  MakeStyleSigningKey(seed, *key);
  if (key->publicKey != kStylePublicKey) {
    scfa::Warnf("PEERS: style key is not the known key, no style");
    return;
  }
  mKey = std::move(key);
  mLocalStyle = color;
}

void CMatchLobbyPeerFeatures::PeerEstablished(
  const SPeer& peer
)
{
  mPeers[peer.uid] = SLobbyPeer{};
  mPeers[peer.uid].established = std::chrono::steady_clock::now();

  if (net_LobbyPeerFeatures == 0 || peer.peerConnection == nullptr) {
    return;
  }

  std::uint64_t mask = PeerBuildMask() | (mKey != nullptr ? PeerFeatureBit(EPeerFeature::SignedStyle) : 0u) |
    PeerFeatureBit(EPeerFeature::LobbyConnectionTest) | PeerFeatureBit(EPeerFeature::LanFiles);
  if (mFlowField) {
    mask |= PeerFeatureBit(EPeerFeature::FlowFieldPathing);
  }
#if SCFA_SERVER_MODE
  // Issue #722: this game can be a simulating or a carried player's; its offer follows (MatchLobbyCarry.h).
  mask |= PeerFeatureBit(EPeerFeature::CarriedPlayers);
#endif
  CMessage message(EMatchLobbyMsg::LOBMSG_PeerFeatures);
  CMessageStream stream(message);
  WritePeerAnnouncement(stream, mask);
  peer.peerConnection->Write(message);
}

bool CMatchLobbyPeerFeatures::Receive(
  const SPeer& peer,
  const std::int32_t localUid,
  CMessage& message
)
{
  const auto size = static_cast<std::size_t>(message.GetMessageSize());
  const char* const payload = message.mBuff.start_ + 3;
  if (net_LobbyPeerFeatures == 0 || size == 0u || peer.peerConnection == nullptr) {
    return false;
  }

  SLobbyPeer& state = mPeers[peer.uid];
  const auto kind = static_cast<std::uint8_t>(payload[0]);

  if (kind == kPeerKindAnnounce) {
    if (state.announced || !ReadPeerAnnouncement(payload, size, state.announcement)) {
      return false;
    }
    state.announced = true;
    scfa::Logf(
      "PEERS: lobby player %d:%s runs our engine, features %016llx, build %s",
      peer.uid,
      peer.playerName.c_str(),
      static_cast<unsigned long long>(state.announcement.mask),
      state.announcement.build.c_str()
    );

    if ((state.announcement.mask & PeerFeatureBit(EPeerFeature::SignedStyle)) != 0u) {
      std::random_device random;
      for (std::uint8_t& byte : state.challenge) {
        byte = static_cast<std::uint8_t>(random());
      }
      state.awaitingProof = true;

      CMessage reply(EMatchLobbyMsg::LOBMSG_PeerFeatures);
      CMessageStream stream(reply);
      stream.Write(kKindChallenge);
      stream.Write(state.challenge.data(), state.challenge.size());
      peer.peerConnection->Write(reply);
    }
    return false;
  }

  if (kind == kLobbySaveWant || kind == kLobbySaveChunk || kind == kLobbySaveNone) {
    SESSIONSAVE_LobbyReceive(peer.uid, payload, size);
    return false;
  }

  if (kind == kKindChallenge) {
    // One answer per link: a player can't make this client sign without limit.
    if (mKey == nullptr || !state.announced || state.challengeAnswered || size != kChallengeBytes) {
      return false;
    }
    state.challengeAnswered = true;

    StyleChallenge challenge{};
    std::memcpy(challenge.data(), payload + 1, challenge.size());
    const StyleSignature signature = SignStyle(*mKey, localUid, peer.uid, challenge, mLocalStyle);

    CMessage reply(EMatchLobbyMsg::LOBMSG_PeerFeatures);
    CMessageStream stream(reply);
    stream.Write(kKindProof);
    stream.Write(mLocalStyle.data(), mLocalStyle.size());
    stream.Write(signature.data(), signature.size());
    peer.peerConnection->Write(reply);
    return false;
  }

  if (kind == kKindProof) {
    if (!state.awaitingProof || size != kProofBytes) {
      return false;
    }
    state.awaitingProof = false;

    StyleColor color{};
    StyleSignature signature{};
    std::memcpy(color.data(), payload + 1, color.size());
    std::memcpy(signature.data(), payload + 1 + color.size(), signature.size());
    if (!CheckStyle(kStylePublicKey, peer.uid, localUid, state.challenge, color, signature)) {
      scfa::Logf("PEERS: lobby player %d:%s gave a style proof that does not check", peer.uid, peer.playerName.c_str());
      return false;
    }
    state.hasStyle = true;
    state.style = color;
    scfa::Logf("PEERS: lobby player %d:%s has style %s", peer.uid, peer.playerName.c_str(), FormatColor(color).c_str());
    return true;
  }

  return false;
}

CMatchLobbyPeerFeatures::EFlowFieldAgreement CMatchLobbyPeerFeatures::FlowFieldAgreement(
  const std::int32_t uid
) const
{
  const auto found = mPeers.find(uid);
  if (found == mPeers.end() || !found->second.announced) {
    return EFlowFieldAgreement::Unknown;
  }
  const bool peerHas = (found->second.announcement.mask & PeerFeatureBit(EPeerFeature::FlowFieldPathing)) != 0u;
  return peerHas == mFlowField ? EFlowFieldAgreement::Agrees : EFlowFieldAgreement::Differs;
}

std::uint64_t CMatchLobbyPeerFeatures::AnnouncedMask(
  const std::int32_t uid
) const
{
  const auto found = mPeers.find(uid);
  return found != mPeers.end() && found->second.announced ? found->second.announcement.mask : 0u;
}

std::chrono::steady_clock::duration CMatchLobbyPeerFeatures::SinceEstablished(
  const std::int32_t uid
) const
{
  const auto found = mPeers.find(uid);
  if (found == mPeers.end()) {
    return {};
  }
  return std::chrono::steady_clock::now() - found->second.established;
}

bool CMatchLobbyPeerFeatures::TakeFlowFieldReport(
  const std::int32_t uid
)
{
  const auto found = mPeers.find(uid);
  if (found == mPeers.end() || found->second.flowFieldReported) {
    return false;
  }
  found->second.flowFieldReported = true;
  return true;
}

std::string CMatchLobbyPeerFeatures::CurrentStyleOf(
  const std::int32_t uid
)
{
  return sSlotStyles != nullptr ? sSlotStyles->StyleOf(uid) : std::string{};
}

std::string CMatchLobbyPeerFeatures::StyleOf(
  const std::int32_t uid
) const
{
  if (uid == mLobby.localUid) {
    return mKey != nullptr ? FormatColor(mLocalStyle) : std::string{};
  }
  const auto found = mPeers.find(uid);
  return found != mPeers.end() && found->second.hasStyle ? FormatColor(found->second.style) : std::string{};
}
