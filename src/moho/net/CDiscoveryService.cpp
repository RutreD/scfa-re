// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/net/CDiscoveryService.h"
#include "moho/lua/CScrLuaObjectFactory.h"

#include <cstddef>
#include <new>
#include <typeinfo>

#include "scfa/core/containers/String.h"
#include "scfa/core/reflection/Reflection.h"
#include "scfa/core/streams/BinaryReader.h"
#include "scfa/core/utils/Logging.h"
#include "moho/app/WinApp.h"
#include "moho/app/CWaitHandleSet.h"
#include "moho/lua/CScrLuaClassBinder.h"
#include "moho/lua/CScrLuaBinder.h"
#include "moho/lua/CScrLuaInitForm.h"
#include "moho/net/CMessage.h"
#include "moho/net/CMessageStream.h"
#include "moho/net/Common.h"
#include "moho/net/MatchLobbyMsg.h"
#include "moho/net/INetDatagramHandler.h"
#include "moho/net/INetDatagramSocket.h"
#include "moho/script/CScriptEvent.h"
#include "moho/task/CTask.h"

namespace
{
  constexpr const char* kCDiscoveryServiceGetGameCountHelp = "CDiscoveryService.GetCount(self)";
  constexpr const char* kCDiscoveryServiceResetHelp = "CDiscoveryService.Reset(self)";
  constexpr const char* kCDiscoveryServiceDestroyHelp = "CDiscoveryService.Destory(self)";

  /**
   * Fixed discovery-reply wire header (mirrors the 0x0B/0x01/0x00 bytes
   * `CMatchLobby::OnDatagram` writes when replying to a discovery request).
   */
  constexpr std::uint8_t kDiscoveryReplyMagic = 0x0B;
  constexpr std::uint8_t kDiscoveryLobbyProtocolVersion = 0x01;
  constexpr std::uint8_t kDiscoverySupComGameTypeFlag = 0x00;

  /**
   * Distinct games tracked at once; far more than any LAN advertises.
   */
  constexpr std::size_t kMaxDiscoveredGames = 256;

  [[nodiscard]] moho::CDiscoveryService* OwnerFromPullTaskSubobject(
    moho::CTask* const pullTask
  ) noexcept
  {
    if (pullTask == nullptr) {
      return nullptr;
    }

    auto* const taskBytes = reinterpret_cast<std::uint8_t*>(pullTask);
    return reinterpret_cast<moho::CDiscoveryService*>(taskBytes - offsetof(moho::CDiscoveryService, mPullTaskStorage));
  }

  [[nodiscard]] moho::CDiscoveryService* OwnerFromPushTaskSubobject(
    moho::CTask* const pushTask
  ) noexcept
  {
    if (pushTask == nullptr) {
      return nullptr;
    }

    auto* const taskBytes = reinterpret_cast<std::uint8_t*>(pushTask);
    return reinterpret_cast<moho::CDiscoveryService*>(taskBytes - offsetof(moho::CDiscoveryService, mPushTaskStorage));
  }

  /**
   * Removes every currently tracked discovery-game entry by issuing one
   * `RemoveGame(index)` callback from back to front and compacting list bounds.
   */
  void RemoveTrackedDiscoveryGames(
    moho::CDiscoveryService* const discoveryService
  )
  {
    if (discoveryService == nullptr || discoveryService->mGames.empty()) {
      return;
    }

    int remainingGames = discoveryService->GetGameCount();
    while (remainingGames != 0) {
      --remainingGames;
      discoveryService->CallbackInt("RemoveGame", remainingGames);

      if (!discoveryService->mGames.empty()) {
        discoveryService->mGames.pop_back();
      }
    }
  }

  /**
   * Pulls datagram updates, expires stale discovery replies from the tracked
   * game list, emits timeout logs/callback removal, and arms the next wakeup.
   */
  void ExpireStaleDiscoveryReplies(
    moho::CDiscoveryService* const discoveryService
  )
  {
    if (discoveryService == nullptr) {
      return;
    }

    if (discoveryService->mDatagramSocket != nullptr) {
      discoveryService->mDatagramSocket->Pull();
    }

    const float nowSeconds = scfa::time::CyclesToSeconds(discoveryService->mTimer.ElapsedCycles());
    const float timeoutCutoffSeconds = nowSeconds - 5.0f;
    float nextWakeDelaySeconds = 5.0f;
    int removeIndex = 0;

    auto& games = discoveryService->mGames;
    moho::DiscoveredGameRecord* record = games.begin();
    while (record != games.end()) {
      const float ageSinceReply = record->mLastReplyTimeSeconds - timeoutCutoffSeconds;
      if (ageSinceReply >= 0.0f) {
        if (nextWakeDelaySeconds > ageSinceReply) {
          nextWakeDelaySeconds = ageSinceReply;
        }
        ++record;
        ++removeIndex;
        continue;
      }

      const fa::string hostName = moho::NET_GetDottedOctetFromUInt32(record->mHostAddress);
      scfa::Logf("LOBBY: Discovery reply from %s:%d took too long.", hostName.c_str(), record->mHostPort);

      record = games.erase(record);
      discoveryService->CallbackInt("RemoveGame", removeIndex);
    }

    if (!games.empty()) {
      moho::WIN_SetWakeupTimer(nextWakeDelaySeconds * 1000.0f);
    }
  }

  /**
   * Broadcasts periodic discovery-request datagrams and updates wakeup timing
   * for the next scheduled broadcast tick.
   */
  void BroadcastDiscoveryRequestTick(
    moho::CDiscoveryService* const discoveryService
  )
  {
    if (discoveryService == nullptr || discoveryService->mDatagramSocket == nullptr) {
      return;
    }

    const float nowSeconds = scfa::time::CyclesToSeconds(discoveryService->mTimer.ElapsedCycles());
    if (nowSeconds >= discoveryService->mNextDiscoveryBroadcastTimeSeconds) {
      scfa::Logf("LOBBY: Sending discovery request broadcast to port %d.", 15000);

      moho::CMessage request(moho::EMatchLobbyMsg::LOBMSG_DiscoveryRequest);
      discoveryService->mDatagramSocket->SendDefault(&request, 15000);
      discoveryService->mNextDiscoveryBroadcastTimeSeconds = nowSeconds + 2.0f;
    }

    moho::WIN_SetWakeupTimer((discoveryService->mNextDiscoveryBroadcastTimeSeconds - nowSeconds) * 1000.0f);
  }

  [[nodiscard]] moho::CTask* PullTaskSubobject(
    moho::CDiscoveryService* const discoveryService
  ) noexcept
  {
    return reinterpret_cast<moho::CTask*>(discoveryService->mPullTaskStorage);
  }

  [[nodiscard]] moho::CTask* PushTaskSubobject(
    moho::CDiscoveryService* const discoveryService
  ) noexcept
  {
    return reinterpret_cast<moho::CTask*>(discoveryService->mPushTaskStorage);
  }

  class CDiscoveryServicePullTask final : public moho::CPullTask<CDiscoveryServicePullTask>
  {
  public:
    /**
     * Executes discovery pull-task maintenance by expiring stale discovery
     * reply lanes in the owning `CDiscoveryService`.
     */
    void PullTask()
    {
      ExpireStaleDiscoveryReplies(OwnerFromPullTaskSubobject(this));
    }
  };

  class CDiscoveryServicePushTask final : public moho::CPushTask<CDiscoveryServicePushTask>
  {
  public:
    /**
     * Executes discovery push-task maintenance by issuing periodic discovery
     * broadcast requests for the owning `CDiscoveryService`.
     */
    void PushTask()
    {
      BroadcastDiscoveryRequestTick(OwnerFromPushTaskSubobject(this));
    }
  };

  /**
   * The tasks are built in place in the service's storage, on every build.
   */
  static_assert(
    sizeof(moho::CDiscoveryService::mPullTaskStorage) >= sizeof(CDiscoveryServicePullTask),
    "CDiscoveryServicePullTask must fit mPullTaskStorage"
  );
  static_assert(
    sizeof(moho::CDiscoveryService::mPushTaskStorage) >= sizeof(CDiscoveryServicePushTask),
    "CDiscoveryServicePushTask must fit mPushTaskStorage"
  );
} // namespace

/**
 * Initializes Lua/script base lanes, pull/push task subobjects, discovery
 * storage pointers, timer state, and datagram-socket wait-handle wiring.
 */
moho::CDiscoveryService::CDiscoveryService(
  const LuaPlus::LuaObject& clazz
)
  : CScriptObject(clazz, LuaPlus::LuaObject{}, LuaPlus::LuaObject{}, LuaPlus::LuaObject{})
{
  ::new (static_cast<void*>(mPullTaskStorage)) CDiscoveryServicePullTask();
  ::new (static_cast<void*>(mPushTaskStorage)) CDiscoveryServicePushTask();

  // mGames default-constructs itself (empty, no allocation) as part of this
  // object's implicit member init; the real ctor's `gamesStart=0; gamesEnd=0;
  // capacityEnd=0` is exactly that default state, not separate assignment.
  mNextDiscoveryBroadcastTimeSeconds = 0.0f;

  INetDatagramSocket* const openedSocket = NET_OpenDatagramSocket(0, this);
  INetDatagramSocket* const previousSocket = mDatagramSocket;
  mDatagramSocket = openedSocket;
  if (previousSocket != nullptr) {
    delete previousSocket;
  }

  if (mDatagramSocket != nullptr) {
    WIN_GetWaitHandleSet()->AddHandle(mDatagramSocket->CreateEvent());
  }
}

/**
 * Releases datagram socket/wait-handle ownership, frees discovered-game heap storage, tears down embedded pull/push
 * task subobjects, then continues base `CScriptObject` destruction.
 */
moho::CDiscoveryService::~CDiscoveryService()
{
  if (mDatagramSocket != nullptr) {
    WIN_GetWaitHandleSet()->RemoveHandle(mDatagramSocket->CreateEvent());
  }

  if (mDatagramSocket != nullptr) {
    delete mDatagramSocket;
  }

  mGames.tidy();

  PushTaskSubobject(this)->~CTask();
  PullTaskSubobject(this)->~CTask();
}

/**
 * Returns cached reflection type for `CDiscoveryService`.
 */
scfa::RType* moho::CDiscoveryService::GetClass() const
{
  return scfa::RTypeOf<moho::CDiscoveryService>();
}

/**
 * Returns reflection reference `{this, GetClass()}`.
 */
scfa::RRef moho::CDiscoveryService::GetDerivedObjectRef()
{
  return scfa::MakeSelfRef(this);
}

/**
 * Appends `newRecord` to `mGames` through the generic `_Insert_n` growth-and-insert core (~1.5x growth, floor
 * `count+1`).
 */
void moho::CDiscoveryService::AddDiscoveredGame(
  const DiscoveredGameRecord& newRecord
)
{
  mGames.push_back(newRecord);
}

/**
 * Vtable slot: slot 0 of `INetDatagramHandler`, confirmed constructed by the ctor and dispatched from
 * `CNetDatagramSocketImpl::Pull()` (`mDatagramHandler->OnDatagram(&msg, this, peerAddress, peerPort)`).
 */
void moho::CDiscoveryService::OnDatagram(
  CMessage* const msg,
  INetDatagramSocket* /*socket*/,
  const u_long address,
  const u_short port
)
{
  if (msg->GetType() != EMatchLobbyMsg::LOBMSG_DiscoveryResponse) {
    scfa::Logf(
      "LOBBY: Dropping discovery reply of unrecognized kind (type=%d) from %s:%d",
      static_cast<int>(msg->GetType().raw()),
      NET_GetDottedOctetFromUInt32(address).c_str(),
      static_cast<unsigned>(port)
    );
    return;
  }

  CMessageStream stream(msg);
  const scfa::BinaryReader reader(&stream);

  std::uint8_t replyMagic = 0;
  reader.ReadExact(replyMagic);
  if (replyMagic != kDiscoveryReplyMagic) {
    scfa::Logf(
      "LOBBY: Dropping discovery reply of another version from %s:%d, received %d but wanted %d",
      NET_GetDottedOctetFromUInt32(address).c_str(),
      static_cast<unsigned>(port),
      static_cast<int>(replyMagic),
      static_cast<int>(kDiscoveryReplyMagic)
    );
    return;
  }

  std::uint8_t protocolVersion = 0;
  reader.ReadExact(protocolVersion);
  if (protocolVersion != kDiscoveryLobbyProtocolVersion) {
    scfa::Logf(
      "LOBBY: Dropping discovery reply of another lobby protocol version from %s:%d; received %d but wanted %d",
      NET_GetDottedOctetFromUInt32(address).c_str(),
      static_cast<unsigned>(port),
      static_cast<int>(protocolVersion),
      static_cast<int>(kDiscoveryLobbyProtocolVersion)
    );
    return;
  }

  std::uint8_t gameTypeFlag = 0;
  reader.ReadExact(gameTypeFlag);
  if (gameTypeFlag != kDiscoverySupComGameTypeFlag) {
    scfa::Logf("LOBBY: Dropping discovery reply of a game other than SupCom.");
    return;
  }

  auto protocol = static_cast<ENetProtocolType>(reader.ReadExact<std::uint8_t>());
  std::uint16_t hostPort = 0;
  reader.ReadExact(hostPort);

  // Malformed or truncated payloads make the decoder throw; the datagram
  // socket's `Pull` catches that and drops the reply.
  LuaPlus::LuaObject configObject;
  mLuaObj.SCR_FromByteStream(configObject, mLuaObj.m_state, &reader);
  if (!configObject.IsTable()) {
    // Anyone can send a reply; the fields below are set on a table.
    scfa::Logf(
      "LOBBY: Ignoring discovery reply without a game config from %s:%d",
      NET_GetDottedOctetFromUInt32(address).c_str(),
      static_cast<unsigned>(port)
    );
    return;
  }

  configObject.SetString("Hostname", NET_GetHostName(address).c_str());
  configObject.SetString(
    "Address", scfa::STR_Printf("%s:%i", NET_GetDottedOctetFromUInt32(address).c_str(), hostPort).c_str()
  );

  scfa::RRef protocolRef{};
  protocolRef = scfa::MakeRRef<moho::ENetProtocolType>(&protocol);
  configObject.SetString("Protocol", protocolRef.GetLexical().c_str());

  scfa::Logf(
    "LOBBY: Got discovery reply for %s:%s:%d.",
    NET_GetProtocolName(protocol).c_str(),
    NET_GetDottedOctetFromUInt32(address).c_str(),
    hostPort
  );

  DiscoveredGameRecord* record = nullptr;
  for (DiscoveredGameRecord* candidate = mGames.begin(); candidate != mGames.end(); ++candidate) {
    if (candidate->mHostAddress == address && candidate->mHostPort == hostPort) {
      record = candidate;
      break;
    }
  }

  const bool isNewGame = record == nullptr;
  if (isNewGame && mGames.size() >= kMaxDiscoveredGames) {
    // Each advertised port of each sender is a new game, and replies need no
    // request: without a cap one sender can grow the list (and the browser UI
    // fed by `GameFound`) without bound. Entries age out after 5s of silence.
    return;
  }
  if (isNewGame) {
    DiscoveredGameRecord newRecord{};
    newRecord.mProtocol = protocol;
    newRecord.mHostAddress = address;
    newRecord.mHostPort = hostPort;
    newRecord.mLastReplyTimeSeconds = 0.0f;
    AddDiscoveredGame(newRecord);
    record = &mGames.back();
  }

  record->mLastReplyTimeSeconds = mTimer.ElapsedSeconds();
  RunScriptIntObject(isNewGame ? "GameFound" : "GameUpdated", 0, configObject);
}

int moho::CDiscoveryService::GetGameCount() const noexcept
{
  return static_cast<int>(mGames.size());
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CDiscoveryServiceGetGameCountL`.
 */
int moho::cfunc_CDiscoveryServiceGetGameCount(
  lua_State* const luaContext
)
{
  return cfunc_CDiscoveryServiceGetGameCountL(luaContext ? luaContext->stateUserData : nullptr);
}

/**
 * Validates one Lua `self` arg, resolves `CDiscoveryService`, and returns
 * current discovered-game count.
 */
int moho::cfunc_CDiscoveryServiceGetGameCountL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 1, kCDiscoveryServiceGetGameCountHelp);

  const LuaPlus::LuaObject serviceObject(LuaPlus::LuaStackObject(state, 1));
  CDiscoveryService* const discoveryService = SCR_FromLua_CDiscoveryService(serviceObject, state);

  const float gameCount = static_cast<float>(discoveryService ? discoveryService->GetGameCount() : 0);
  lua_pushnumber(state->m_state, gameCount);
  (void)lua_gettop(state->m_state);
  return 1;
}

/**
 * Publishes Lua binder metadata for `CDiscoveryService:GetGameCount`.
 */
moho::CScrLuaInitForm* moho::func_CDiscoveryServiceGetGameCount_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "GetGameCount",
    &moho::cfunc_CDiscoveryServiceGetGameCount,
    &CScrLuaMetatableFactory<CDiscoveryService>::Instance(),
    "CDiscoveryService",
    kCDiscoveryServiceGetGameCountHelp
  );
  return &binder;
}

/**
 * Unwraps raw Lua callback context and forwards to `cfunc_CDiscoveryServiceResetL`.
 */
int moho::cfunc_CDiscoveryServiceReset(
  lua_State* const luaContext
)
{
  return cfunc_CDiscoveryServiceResetL(luaContext ? luaContext->stateUserData : nullptr);
}

/**
 * Validates one Lua `self` arg, resolves `CDiscoveryService`, and removes all
 * tracked discovery-game entries through callback lane.
 */
int moho::cfunc_CDiscoveryServiceResetL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 1, kCDiscoveryServiceResetHelp);

  const LuaPlus::LuaObject serviceObject(LuaPlus::LuaStackObject(state, 1));
  CDiscoveryService* const discoveryService = SCR_FromLua_CDiscoveryService(serviceObject, state);
  RemoveTrackedDiscoveryGames(discoveryService);
  return 0;
}

/**
 * Publishes Lua binder metadata for `CDiscoveryService:Reset`.
 */
moho::CScrLuaInitForm* moho::func_CDiscoveryServiceReset_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "Reset",
    &moho::cfunc_CDiscoveryServiceReset,
    &CScrLuaMetatableFactory<CDiscoveryService>::Instance(),
    "CDiscoveryService",
    kCDiscoveryServiceResetHelp
  );
  return &binder;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CDiscoveryServiceDestroyL`.
 */
int moho::cfunc_CDiscoveryServiceDestroy(
  lua_State* const luaContext
)
{
  return cfunc_CDiscoveryServiceDestroyL(luaContext ? luaContext->stateUserData : nullptr);
}

/**
 * Validates one Lua `self` arg, resolves optional `CDiscoveryService`, and
 * destroys it when present.
 */
int moho::cfunc_CDiscoveryServiceDestroyL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 1, kCDiscoveryServiceDestroyHelp);

  const LuaPlus::LuaObject serviceObject(LuaPlus::LuaStackObject(state, 1));
  CDiscoveryService* const discoveryService = SCR_FromLua_CDiscoveryServiceOpt(serviceObject, state);
  if (discoveryService != nullptr) {
    delete discoveryService;
  }
  return 0;
}

/**
 * Publishes Lua binder metadata for `CDiscoveryService:Destroy`.
 */
moho::CScrLuaInitForm* moho::func_CDiscoveryServiceDestroy_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "Destroy",
    &moho::cfunc_CDiscoveryServiceDestroy,
    &CScrLuaMetatableFactory<CDiscoveryService>::Instance(),
    "CDiscoveryService",
    kCDiscoveryServiceDestroyHelp
  );
  return &binder;
}

/**
 * Startup thunk that forwards registration to
 * `func_CDiscoveryServiceGetGameCount_LuaFuncDef`.
 */
moho::CScrLuaInitForm* moho::register_CDiscoveryServiceGetGameCount_LuaFuncDef()
{
  return func_CDiscoveryServiceGetGameCount_LuaFuncDef();
}

/**
 * Startup thunk that forwards registration to
 * `func_CDiscoveryServiceReset_LuaFuncDef`.
 */
moho::CScrLuaInitForm* moho::register_CDiscoveryServiceReset_LuaFuncDef()
{
  return func_CDiscoveryServiceReset_LuaFuncDef();
}

/**
 * Startup thunk that forwards registration to
 * `func_CDiscoveryServiceDestroy_LuaFuncDef`.
 */
moho::CScrLuaInitForm* moho::register_CDiscoveryServiceDestroy_LuaFuncDef()
{
  return func_CDiscoveryServiceDestroy_LuaFuncDef();
}

namespace
{
  /**
   * Publishes CDiscoveryService's method table as `moho.discovery_service_methods`;
   * the front end reaches discovery-service objects through this table.
   */
  moho::CScrLuaInitForm* register_moho_discovery_service_methods()
  {
    static moho::CScrLuaClassBinder binder(
      moho::SCR_UserLuaInitSet(),
      "moho.discovery_service_methods",
      &moho::CScrLuaMetatableFactory<moho::CDiscoveryService>::Instance(),
      "CDiscoveryService",
      ""
    );
    return &binder;
  }

  /**
   * Drives this file's Lua binder registrations.
   *
   * Nothing in this tree reproduces that array, so a thunk that no source line
   * names is simply never run - the binder is never constructed, the form never
   * joins its init-form set, and the global it publishes is missing at runtime
   * with no diagnostic beyond FAF's own "access to nonexistent global
   * variable".
   *
   * This object is that call, and it is also the source-level invocation
   * that keeps the thunks out of the linker's dead-strip.
   */
  struct CDiscoveryServiceLuaBinderBootstrap
  {
    CDiscoveryServiceLuaBinderBootstrap()
    {
      (void)::moho::register_CDiscoveryServiceGetGameCount_LuaFuncDef();
      (void)::moho::register_CDiscoveryServiceReset_LuaFuncDef();
      (void)::moho::register_CDiscoveryServiceDestroy_LuaFuncDef();
      (void)register_moho_discovery_service_methods();
    }
  };

  const CDiscoveryServiceLuaBinderBootstrap gCDiscoveryServiceLuaBinderBootstrap{};
} // namespace
