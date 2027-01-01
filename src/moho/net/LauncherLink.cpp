// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "LauncherLink.h"
#include <functional>
#include "platform/X87Precision.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <cstdint>
#include <limits>
#include <new>
#include <stdexcept>
#include <utility>
#include <vector>
#if !SCFA_PLATFORM_WINDOWS
#include <spawn.h>

#include "platform/posix/SystemPosix.h" // Environment
#endif

#include "Common.h"
#include "scfa/core/containers/String.h"
#include "scfa/core/streams/BinaryReader.h"
#include "scfa/core/utils/SharedPtrUtils.h"
#include "scfa/core/utils/Logging.h"
#include "IClient.h"
#include "CClientManagerImpl.h"
#include "INetTCPServer.h"
#include "INetTCPSocket.h"
#include "moho/app/CWaitHandleSet.h"
#include "moho/app/WinApp.h"
#include "moho/app/AppRuntimeTypes.h"
#include "moho/client/Localization.h"
#include "moho/console/CConCommand.h"
#include "moho/lua/CScrLuaBinder.h"
#include "moho/lua/CScrLuaObjectFactory.h"
#include "moho/lua/CScrLuaInitForm.h"
#include "moho/misc/StartupHelpers.h"

#include "moho/net/INetNATTraversalProviderWeakPtrReflection.h"
#include "moho/core/ThreadPlacement.h"
#include "moho/net/NetlinkPeers.h"
#include "moho/net/PeerFeatures.h"
#include "scfa/core/diagnostics/BuildInfo.h"
#if SCFA_SERVER_MODE
#include "moho/app/ServerRoomUi.h"
#include "remote/client/ServerConnect.h"
#endif
#include "moho/sim/ISTIDriver.h"
#include "moho/sim/SimDriver.h"
#include "moho/ui/IUIManager.h"
#include "moho/ui/UiRuntimeTypes.h"
#include "platform/Platform.h"
#include <array>
#include <float.h>
#include <shellapi.h>
#include <wchar.h>
#include <Windows.h>
#include "legacy/thread/Mutex.h"
#include "legacy/thread/Thread.h"

using namespace moho;

namespace
{
  constexpr const char* kLuaExpectedAtLeastArgsWarning = "%s\n  needs at least %d args, but received %d";
  constexpr const char* kLauncherLinkActiveHelpText = "bool GpgNetActive()";
  constexpr const char* kLauncherLinkSendHelpText = "GpgNetSend(cmd,args...)";

  /**
   * Stopped before the end by `LAUNCHLINK_Shutdown`.
   */
  std::shared_ptr<CLauncherLink> sLauncherLink;
  std::atomic<bool> sLauncherLinkActive{false}; // whether sLauncherLink holds one, for other threads

  /**
   * Forces the `boost::weak_ptr<INetNATTraversalProvider>` reflection lane to
   * materialize during startup.
   */
  [[nodiscard]] scfa::RType* RegisterWeakPtrINetNATTraversalProviderType()
  {
    return scfa::ResolveWeakPtrINetNATTraversalProviderType();
  }

  namespace
  {
    struct LauncherLinkReflectionBootstrap
    {
      LauncherLinkReflectionBootstrap()
      {
        (void)RegisterWeakPtrINetNATTraversalProviderType();
      }
    };

    LauncherLinkReflectionBootstrap gLauncherLinkReflectionBootstrap;
  } // namespace

  [[nodiscard]] moho::CScrLuaInitFormSet* FindUserLuaInitSet() noexcept
  {
    return moho::SCR_FindLuaInitFormSet("User");
  }

  [[nodiscard]] moho::CScrLuaInitFormSet& UserLuaInitSet()
  {
    if (moho::CScrLuaInitFormSet* const set = FindUserLuaInitSet(); set != nullptr) {
      return *set;
    }

    static moho::CScrLuaInitFormSet fallbackSet("User");
    return fallbackSet;
  }

  int32_t ExpectIntArg(
    CLauncherLink& owner,
    const SNetCommandArg* arg
  )
  {
    if (!arg || arg->mType != SNetCommandArg::NETARG_Num) {
      owner.ExpectedInt();
    }
    return arg->mNum;
  }

  /**
   * Emits a `scfa::Warnf` warning naming the unrecognized GPGNET command and
   * returns.
   */
  void LogUnknownCommand(
    const fa::string& commandName
  )
  {
    scfa::Warnf("GPGNET: Dropping unrecognized gpg.net command \"%s\".", commandName.c_str());
  }

  /**
   * Says whether the next "received nat packet" line may be logged. Anyone who can reach the game port can send
   * NAT-traversal datagrams, one log line each, so the lines share a budget that refills every few seconds.
   */
  [[nodiscard]] bool ConsumeNatPacketLogBudget() noexcept
  {
    using Clock = std::chrono::steady_clock;
    constexpr int kLinesPerWindow = 16;
    constexpr auto kWindow = std::chrono::seconds(10);

    static Clock::time_point sWindowStart{};
    static int sLinesInWindow = 0;

    const Clock::time_point now = Clock::now();
    if (now - sWindowStart >= kWindow) {
      sWindowStart = now;
      sLinesInWindow = 0;
    }
    return sLinesInWindow++ < kLinesPerWindow;
  }

  /**
   * Returns the live element count for one legacy vector lane.
   */
  [[nodiscard]] std::size_t GetCommandArgCount(
    const fa::vector<SNetCommandArg>& args
  ) noexcept
  {
    return args.size();
  }

  /**
   * Clears one command-argument vector lane before the owning command object
   * finishes destruction.
   */
  void DestroyCommandArgStorage(
    fa::vector<SNetCommandArg>& args
  ) noexcept
  {
    args = fa::vector<SNetCommandArg>{};
  }

  /**
   * Clears the queued command deque, releasing its element payload lanes
   * AND every allocated node/map block -- not just a logical clear.
   */
  void ClearCommandQueue(
    fa::deque<SNetCommand>& commands
  ) noexcept
  {
    commands.clear_and_release();
  }

  /**
   * Appends one `SNetCommand` to the back of the legacy deque command queue.
   */
  void PushBackQueuedCommand(
    fa::deque<SNetCommand>& commandQueue,
    const SNetCommand& command
  )
  {
    commandQueue.push_back(command);
  }

} // namespace

/**
 * Replaces the process-global launcher link shared-pointer lane (`sLauncherLink`).
 */
void moho::LAUNCHLINK_SetPtr(
  const std::shared_ptr<CLauncherLink>& ptr
)
{
  sLauncherLink = ptr;
  sLauncherLinkActive.store(ptr != nullptr, std::memory_order_relaxed);
}

std::shared_ptr<moho::CLauncherLink> moho::LAUNCHLINK_GetPtr()
{
  return sLauncherLink;
}

bool moho::LAUNCHLINK_Active()
{
  return sLauncherLinkActive.load(std::memory_order_relaxed);
}

/**
 * Formats one bottleneck report payload and sends `"Bottleneck"` through the
 * active process-global launcher link interface.
 */
void moho::LAUNCHLINK_ReportBottleneck(
  const SClientBottleneckInfo& info
)
{
  const std::shared_ptr<CLauncherLink> active = LAUNCHLINK_GetPtr();
  ISTIDriver* const activeDriver = WLD_GetDriver();
  if (!active || activeDriver == nullptr) {
    return;
  }

  CClientManagerImpl* const clientManager = activeDriver->GetClientManager();

  const char* bottleneckType = "unknown";
  switch (info.mType) {
  case SClientBottleneckInfo::Nothing:
    bottleneckType = "nothing";
    break;
  case SClientBottleneckInfo::Readiness:
    bottleneckType = "readiness";
    break;
  case SClientBottleneckInfo::Data:
    bottleneckType = "data";
    break;
  case SClientBottleneckInfo::Ack:
    bottleneckType = "ack";
    break;
  default:
    break;
  }

  fa::string impactedOwners{};
  const unsigned int endValue = info.mSubobj.Max();
  unsigned int ownerIndex = info.mSubobj.GetNext(std::numeric_limits<unsigned int>::max());
  if (ownerIndex != endValue) {
    if (IClient* const first = clientManager->GetClient(static_cast<int>(ownerIndex)); first != nullptr) {
      impactedOwners = scfa::STR_Printf("%u", static_cast<unsigned int>(first->GetOwnerId()));
    }

    for (ownerIndex = info.mSubobj.GetNext(ownerIndex); ownerIndex != endValue;
         ownerIndex = info.mSubobj.GetNext(ownerIndex)) {
      if (IClient* const next = clientManager->GetClient(static_cast<int>(ownerIndex)); next != nullptr) {
        impactedOwners += scfa::STR_Printf(",%u", static_cast<unsigned int>(next->GetOwnerId()));
      }
    }
  }

  fa::string bottleneckTypeText{};
  bottleneckTypeText.assign_owned(bottleneckType);
  const fa::string beatText = scfa::STR_Printf("%u", static_cast<unsigned int>(info.mVal));
  const fa::string millisText = scfa::STR_Printf("%.1f", static_cast<double>(info.mFloat));

  const SNetCommandArg typeArg(bottleneckTypeText);
  const SNetCommandArg beatArg(beatText);
  const SNetCommandArg ownersArg(impactedOwners);
  const SNetCommandArg millisArg(millisText);
  active->WriteCommandWith4Args("Bottleneck", &typeArg, &beatArg, &ownersArg, &millisArg);
}

/**
 * Sends one `BottleneckCleared` command through the active process-global
 * launcher link interface pointer (when available).
 */
void moho::LAUNCHLINK_ReportBottleneckCleared()
{
  const std::shared_ptr<CLauncherLink> active = LAUNCHLINK_GetPtr();
  if (!active) {
    return;
  }

  active->SendBottleneckCleared();
}

/**
 * Sends one launcher link `"Desync"` command carrying beat/army ids and both hash
 * strings from one desync record.
 */
void moho::LAUNCHLINK_ReportDesync(
  const int beat,
  const int army,
  const fa::string& hash1,
  const fa::string& hash2
)
{
  const std::shared_ptr<CLauncherLink> active = LAUNCHLINK_GetPtr();
  if (!active) {
    return;
  }

  const SNetCommandArg beatArg(beat);
  const SNetCommandArg armyArg(army);
  const SNetCommandArg hash1Arg(hash1);
  const SNetCommandArg hash2Arg(hash2);
  active->WriteCommandWith4Args("Desync", &beatArg, &armyArg, &hash1Arg, &hash2Arg);
}

/**
 * Sends one launcher link `"Stats"` command carrying one serialized army-stats
 * payload string.
 */
void moho::LAUNCHLINK_SubmitArmyStats(
  const fa::string& statsPayload
)
{
  const std::shared_ptr<CLauncherLink> active = LAUNCHLINK_GetPtr();
  if (!active) {
    return;
  }

  const SNetCommandArg payloadArg(statsPayload);
  active->WriteCommandWith1Arg("Stats", &payloadArg);
}

/**
 * Added in our engine implementation (issue #275).
 */
void moho::LAUNCHLINK_ReportRejoinOffer(
  const fa::string& localSource,
  const fa::string& seats,
  const int waitSeconds
)
{
  const std::shared_ptr<CLauncherLink> active = LAUNCHLINK_GetPtr();
  if (!active) {
    return;
  }

  const SNetCommandArg sourceArg(localSource);
  const SNetCommandArg seatsArg(seats);
  if (waitSeconds < 0) {
    active->WriteCommandWith2Args("RejoinOffer", &sourceArg, &seatsArg);
    return;
  }
  const SNetCommandArg waitArg(scfa::STR_Printf("%d", waitSeconds));
  active->WriteCommandWith3Args("RejoinOffer", &sourceArg, &seatsArg, &waitArg);
}

/**
 * Added in our engine implementation (issue #275).
 */
void moho::LAUNCHLINK_ReportRejoinFailed(
  const bool forGood,
  const fa::string& reason
)
{
  const std::shared_ptr<CLauncherLink> active = LAUNCHLINK_GetPtr();
  if (!active) {
    return;
  }
  const SNetCommandArg forGoodArg(fa::string(forGood ? "1" : "0"));
  const SNetCommandArg reasonArg(reason);
  try {
    active->WriteCommandWith2Args("RejoinFailed", &forGoodArg, &reasonArg);
  } catch (const std::exception& exception) {
    // The launcher has gone, or isn't connected yet: without the message it takes the failure for a final one.
    scfa::Warnf("GPGNET: RejoinFailed wasn't sent: %s", exception.what());
  }
}

/**
 * Creates the process-global launcher link interface. The in-game launcher, which holds the player's FAF lobby
 * connection, takes what the game sends (`toLauncher`) and hands it the lobby's messages (LAUNCHLINK_FromLauncher).
 */
void moho::LAUNCHLINK_AttachInProcess(
  CLauncherLink::InProcessSink toLauncher
)
{
  if (LAUNCHLINK_GetPtr()) {
    throw std::runtime_error("Can't attach to a gpg.net when already attached.");
  }

  std::shared_ptr<CLauncherLink> created = CLauncherLink::CreatePtr(new CLauncherLink{});
  created->AttachInProcess(std::move(toLauncher));
  LAUNCHLINK_SetPtr(created);
}

/**
 * Added in our engine implementation (legacy launch): creates the process-global launcher link over a GPGNet socket
 * to the FAF client's ICE adapter, as the original game did for `/gpgnet <host:port>`.
 */
void moho::LAUNCHLINK_AttachSocket(
  const u_long address,
  const u_short port
)
{
  if (LAUNCHLINK_GetPtr()) {
    throw std::runtime_error("Can't attach to a gpg.net when already attached.");
  }

  std::shared_ptr<CLauncherLink> created = CLauncherLink::CreatePtr(new CLauncherLink{});
  created->AttachSocket(address, port);
  LAUNCHLINK_SetPtr(created);
}

/**
 * Added in our engine implementation: one message of the player's FAF lobby connection for the game ("target":
 * "game"). Nothing without a link.
 */
void moho::LAUNCHLINK_FromLauncher(
  const char* const name,
  fa::vector<SNetCommandArg>& args
)
{
  if (const std::shared_ptr<CLauncherLink> active = LAUNCHLINK_GetPtr(); active) {
    active->EnqueueCommand(name, args, kNetStateEstablishing);
  }
}

/**
 * Clears the process-global launcher link interface shared-pointer lane.
 */
void moho::LAUNCHLINK_Shutdown()
{
  NETLINK_Shutdown(); // Added in our engine implementation (issue #274): native links go with the launcher link
  LAUNCHLINK_SetPtr(nullptr);
}

/**
 * Unwraps raw Lua callback context and forwards to `cfunc_LauncherLinkActiveL`.
 */
int moho::cfunc_LauncherLinkActive(
  lua_State* const luaContext
)
{
  return cfunc_LauncherLinkActiveL(SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes global `GpgNetActive()` Lua binder in the user init set.
 */
moho::CScrLuaInitForm* moho::func_LauncherLinkActive_LuaFuncDef()
{
  static CScrLuaBinder binder(
    UserLuaInitSet(), "GpgNetActive", &moho::cfunc_LauncherLinkActive, nullptr, "<global>", kLauncherLinkActiveHelpText
  );
  return &binder;
}

/**
 * Validates no Lua args and pushes whether a process-global launcher link
 * interface pointer is active.
 */
int moho::cfunc_LauncherLinkActiveL(
  LuaPlus::LuaState* const state
)
{
  if (!state || !state->m_state) {
    return 0;
  }

  moho::SCR_ExpectExactArgs(state, 0, kLauncherLinkActiveHelpText);

  lua_pushboolean(state->m_state, LAUNCHLINK_GetPtr() ? 1 : 0);
  (void)lua_gettop(state->m_state);
  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to `cfunc_LauncherLinkSendL`.
 */
int moho::cfunc_LauncherLinkSend(
  lua_State* const luaContext
)
{
  return cfunc_LauncherLinkSendL(SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes global `GpgNetSend(command, args...)` Lua binder in the user init
 * set.
 */
moho::CScrLuaInitForm* moho::func_LauncherLinkSend_LuaFuncDef()
{
  static CScrLuaBinder binder(
    UserLuaInitSet(), "GpgNetSend", &moho::cfunc_LauncherLinkSend, nullptr, "<global>", kLauncherLinkSendHelpText
  );
  return &binder;
}

/**
 * Validates and marshals Lua args into `SNetCommandArg` lanes, then sends one
 * command through active process-global launcher link interface (if present).
 */
int moho::cfunc_LauncherLinkSendL(
  LuaPlus::LuaState* const state
)
{
  if (!state || !state->m_state) {
    return 0;
  }

  lua_State* const rawState = state->m_state;
  const int argumentCount = lua_gettop(rawState);
  if (argumentCount < 1) {
    LuaPlus::LuaState::Error(state, kLuaExpectedAtLeastArgsWarning, kLauncherLinkSendHelpText, 1, argumentCount);
  }

  LuaPlus::LuaStackObject commandArg(state, 1);
  const char* commandName = lua_tostring(rawState, 1);
  if (commandName == nullptr) {
    commandArg.TypeError("string");
    commandName = "";
  }

  fa::vector<SNetCommandArg> args;
  for (int index = 2; index <= argumentCount; ++index) {
    const int luaType = lua_type(rawState, index);
    if (luaType == LUA_TNUMBER) {
      LuaPlus::LuaStackObject numberArg(state, index);
      if (lua_type(rawState, index) != LUA_TNUMBER) {
        numberArg.TypeError("integer");
      }

      args.push_back(SNetCommandArg(static_cast<int32_t>(lua_tonumber(rawState, index))));
      continue;
    }

    if (luaType == LUA_TBOOLEAN) {
      LuaPlus::LuaStackObject boolArg(state, index);
      if (lua_type(rawState, index) != LUA_TBOOLEAN && lua_type(rawState, index) != LUA_TNONE) {
        boolArg.TypeError("boolean");
      }

      args.push_back(SNetCommandArg(lua_toboolean(rawState, index) ? 1 : 0));
      continue;
    }

    if (lua_isstring(rawState, index)) {
      LuaPlus::LuaStackObject stringArg(state, index);
      const char* text = lua_tostring(rawState, index);
      if (text == nullptr) {
        stringArg.TypeError("string");
        text = "";
      }

      args.push_back(SNetCommandArg(fa::string(text)));
      continue;
    }

    LuaPlus::LuaState::Error(state, "bad kind of argument to GpgNetSend(): only ints and strings are accepted.");
  }

  if (const std::shared_ptr<CLauncherLink> active = LAUNCHLINK_GetPtr(); active) {
    active->WriteCommand(commandName, args);
  }

  return 1;
}

/**
 * Initializes one queued command entry with copied name, argument vector, and
 * value lanes.
 */
moho::SNetCommand::SNetCommand(
  const char* const name,
  const fa::vector<SNetCommandArg>& args,
  const int val
)
  : mName(name)
  , mArgs(args)
  , mVal(val)
{}

/**
 * Copy-constructs one queued command entry.
 */
moho::SNetCommand::SNetCommand(
  const SNetCommand& source
)
  : mName()
  , mArgs(source.mArgs)
  , mVal(0)
{
  mName.reset_and_assign(source.mName);
  mVal = source.mVal;
}

/**
 * Runs member destructors for queued-command name/argument storage.
 */
moho::SNetCommand::~SNetCommand()
{
  DestroyCommandArgStorage(mArgs);
}

/**
 * Creates one owning `boost::shared_ptr<CLauncherLink>` from a raw instance
 * pointer and binds `enable_shared_from_this` ownership lanes.
 */
std::shared_ptr<moho::CLauncherLink> moho::CLauncherLink::CreatePtr(
  CLauncherLink* const inter
)
{
  return std::shared_ptr<CLauncherLink>(inter);
}

/**
 * Initializes launcher link task/provider state, creates queue event, and registers
 * the event with the global wait-handle set.
 */
CLauncherLink::CLauncherLink()
  : enable_shared_from_this()
  , mConnectionState(kNetStatePending)
  , mCommands()
  , mQueueEvent(nullptr)
  , mLobbyObject()
  , mNATHandler()
{
  mQueueEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  if (mQueueEvent) {
    if (auto* const waitHandleSet = WIN_GetWaitHandleSet()) {
      waitHandleSet->AddHandle(mQueueEvent);
    }
  }
}

/**
 * Shuts down transport resources, unregisters the queue event, and releases
 * NAT-traversal callback ownership.
 */
CLauncherLink::~CLauncherLink()
{
  Shutdown();

  if (mQueueEvent) {
    if (auto* const waitHandleSet = WIN_GetWaitHandleSet()) {
      waitHandleSet->RemoveHandle(mQueueEvent);
    }
    CloseHandle(mQueueEvent);
    mQueueEvent = nullptr;
  }

  mNATHandler.reset();
}

/**
 * Closes active TCP endpoints, stops the connect worker thread, clears the
 * pending command queue, resets connection state, and resets queue event.
 */
bool CLauncherLink::Shutdown()
{
  {
    fa::mutex::scoped_lock lock(mLock);
    mToLauncher = nullptr;
  }

  // Added in our engine implementation (legacy launch): closing the GPGNet socket ends its reader's blocking read.
  INetTCPSocket* socket = nullptr;
  {
    std::lock_guard<std::mutex> write(mSocketWriteLock);
    mSocketStopping = true;
    socket = mSocket;
  }
  if (socket != nullptr) {
    socket->VirtClose(scfa::Stream::ModeBoth);
  }
  if (mSocketThread.joinable()) {
    if (mSocketThread.get_id() == std::this_thread::get_id()) {
      mSocketThread.detach();
    } else {
      mSocketThread.join();
    }
  }
  {
    std::lock_guard<std::mutex> write(mSocketWriteLock);
    delete mSocket;
    mSocket = nullptr;
  }

  ClearCommandQueue(mCommands);

  mConnectionState = kNetStatePending;
  return mQueueEvent ? ResetEvent(mQueueEvent) != FALSE : true;
}

/**
 * Updates weak NAT handler pointer used by SendNatPacket command path.
 */
void CLauncherLink::SetTraversalHandler(
  const int port,
  std::shared_ptr<INetNATTraversalHandler>* handler
)
{
  (void)port;
  fa::mutex::scoped_lock lock(mLock);
  scfa::Logf("GPGNET: setting nat handler to %p", static_cast<const void*>(handler->get()));
  mNATHandler = *handler;
}

/**
 * Wraps NAT payload into `ProcessNatPacket` command (`"ip:port"`, binary blob)
 * and forwards it to the launcher link command stream.
 */
void CLauncherLink::ReceivePacket(
  const u_long address,
  u_short port,
  const char* data,
  size_t size
)
{
  const auto ip = NET_GetDottedOctetFromUInt32(address);
  if (ConsumeNatPacketLogBudget()) {
    scfa::Logf("GPGNET: got nat packet from %s:%d", ip.c_str(), port);
  }

  const fa::string connStr = scfa::STR_Printf("%s:%d", ip.c_str(), static_cast<int>(port));
  SNetCommandArg argFrom(connStr);

  const SNetCommandArg argData(data, size);

  WriteCommandWith2Args("ProcessNatPacket", &argFrom, &argData);
}

/**
 * Throws argument-type error for expected integer argument.
 */
void CLauncherLink::ExpectedInt() noexcept(
  false
)
{
  throw std::runtime_error("wrong argument type, wanted int");
}

/**
 * Returns string payload reference or throws type-error if arg is not string.
 */
const fa::string& CLauncherLink::ExpectedString(const SNetCommandArg* arg) noexcept(false)
{
  if (arg->mType != SNetCommandArg::NETARG_String) {
    throw std::runtime_error("wrong argument type, wanted string");
  }
  return arg->mStr;
}

/**
 * Throws argument-type error for expected binary-data argument.
 */
void CLauncherLink::ExpectedData() noexcept(
  false
)
{
  throw std::runtime_error("wrong argument type, wanted data");
}

/**
 * Enqueues a named command with zero arguments and explicit state value.
 */
void CLauncherLink::EnqueueCommand0(
  const char* str,
  int val
)
{
  fa::vector<SNetCommandArg> args;
  EnqueueCommand(str, args, val);
}

/**
 * Added in our engine implementation: the link's other end is the in-game launcher in this process
 * (LAUNCHLINK_AttachInProcess), not a socket.
 */
void CLauncherLink::AttachInProcess(
  InProcessSink toLauncher
)
{
  {
    fa::mutex::scoped_lock lock(mLock);
    if (mConnectionState != kNetStatePending) {
      throw std::runtime_error("Already attached.");
    }
    mConnectionState = kNetStateConnecting;
    mToLauncher = std::move(toLauncher);
  }
  EnqueueCommand0("Connected", kNetStateEstablishing);
}

/**
 * Added in our engine implementation (legacy launch): the link's other end is the FAF client's ICE adapter over a
 * GPGNet socket. "Connected" is queued once the socket is up, as for the in-process link.
 */
void CLauncherLink::AttachSocket(
  const u_long address,
  const u_short port
)
{
  {
    fa::mutex::scoped_lock lock(mLock);
    if (mConnectionState != kNetStatePending || mSocketThread.joinable()) {
      throw std::runtime_error("Already attached.");
    }
    mConnectionState = kNetStateConnecting;
    mToLauncher = [this](const char* const name, const fa::vector<SNetCommandArg>& args) {
      WriteToSocket(name, args);
    };
  }
  {
    std::lock_guard<std::mutex> write(mSocketWriteLock);
    mSocketStopping = false;
  }
  mSocketThread = std::thread([this, address, port]() {
    SocketThread(address, port);
  });
}

void CLauncherLink::SocketThread(
  const u_long address,
  const u_short port
)
{
  PlaceNetworkThread(); // this thread hands the launcher's game commands over
  INetTCPSocket* const connected = NET_TCPConnect(address, port);
  if (connected == nullptr) {
    const fa::string ip = NET_GetDottedOctetFromUInt32(address);
    scfa::Warnf("GPGNET: can't connect to the launcher at %s:%d", ip.c_str(), static_cast<int>(port));
    EnqueueCommand0("ConnectFailed", kNetStateTimedOut);
    return;
  }
  {
    std::lock_guard<std::mutex> write(mSocketWriteLock);
    if (mSocketStopping) {
      delete connected;
      return;
    }
    mSocket = connected;
  }

  EnqueueCommand0("Connected", kNetStateEstablishing);
  const auto stopping = [this]() {
    std::lock_guard<std::mutex> write(mSocketWriteLock);
    return mSocketStopping;
  };
  try {
    fa::string name;
    fa::vector<SNetCommandArg> args;
    while (NET_ReadSocketCommand(*connected, name, args)) {
      EnqueueCommand(name.c_str(), args, kNetStateEstablishing);
    }
    if (!stopping()) {
      scfa::Logf("GPGNET: the launcher closed the connection.");
      EnqueueCommand0("ConnectionShutdown", kNetStateEstablishing);
    }
  } catch (const std::exception& ex) {
    if (!stopping()) {
      scfa::Warnf("GPGNET: reading from the launcher failed: %s", ex.what());
      fa::vector<SNetCommandArg> args;
      args.push_back(SNetCommandArg(fa::string(ex.what() != nullptr ? ex.what() : "communication error")));
      EnqueueCommand("CommunicationError", args, kNetStateTimedOut);
    }
  }
}

void CLauncherLink::WriteToSocket(
  const char* const name,
  const fa::vector<SNetCommandArg>& args
)
{
  const fa::string frame = NET_EncodeSocketCommand(name, args);
  std::lock_guard<std::mutex> write(mSocketWriteLock);
  if (mSocket == nullptr || mSocketStopping) {
    return;
  }
  try {
    mSocket->Write(frame.data(), frame.size());
    mSocket->VirtFlush();
  } catch (const std::exception& ex) {
    scfa::Warnf("GPGNET: writing \"%s\" to the launcher failed: %s", name != nullptr ? name : "", ex.what());
  }
}

/**
 * Added in our engine implementation: one command to the in-game launcher, outside the link's lock (its answer
 * may queue a command).
 */
void CLauncherLink::Deliver(
  const InProcessSink& sink,
  const char* const name,
  const fa::vector<SNetCommandArg>& args
)
{
  if (sink) {
    sink(name, args);
  }
}

void CLauncherLink::Deliver(
  const InProcessSink& sink,
  const char* const name,
  const std::initializer_list<const SNetCommandArg*> args
)
{
  fa::vector<SNetCommandArg> list;
  for (const SNetCommandArg* const arg : args) {
    if (arg != nullptr) {
      list.push_back(*arg);
    }
  }
  Deliver(sink, name, list);
}

/**
 * Writes a command name plus argument vector to active launcher link socket stream.
 */
void CLauncherLink::WriteCommand(
  const char* name,
  const fa::vector<SNetCommandArg>& args
)
{
  fa::mutex::scoped_lock lock(mLock);

  if (mConnectionState != kNetStateEstablishing) {
    throw std::runtime_error("Gpg.net is not connected");
  }
  const InProcessSink sink = mToLauncher;
  lock.unlock();

  // Added in our engine implementation (issue #274): GameEnded from the lobby
  // script stops the native links' restarts.
  NATIVENET_OnGameMessage(name);
  Deliver(sink, name, args);
}

/**
 * Emits `BottleneckCleared` notification over active launcher link command stream.
 */
void CLauncherLink::SendBottleneckCleared()
{
  fa::mutex::scoped_lock lock(mLock);

  if (mConnectionState != kNetStateEstablishing) {
    throw std::runtime_error("Gpg.net is not connected");
  }
  const InProcessSink sink = mToLauncher;
  lock.unlock();
  Deliver(sink, "BottleneckCleared", fa::vector<SNetCommandArg>{});
}

/**
 * Writes command name with one serialized argument and flushes stream.
 */
void CLauncherLink::WriteCommandWith1Arg(
  const char* name,
  const SNetCommandArg* arg
)
{
  fa::mutex::scoped_lock lock(mLock);

  if (mConnectionState != kNetStateEstablishing) {
    throw std::runtime_error("Gpg.net is not connected");
  }
  const InProcessSink sink = mToLauncher;
  lock.unlock();
  Deliver(sink, name, {arg});
}

/**
 * Writes command name with two serialized arguments and flushes stream.
 */
void CLauncherLink::WriteCommandWith2Args(
  const char* name,
  const SNetCommandArg* arg1,
  const SNetCommandArg* arg2
)
{
  fa::mutex::scoped_lock lock(mLock);

  if (mConnectionState != kNetStateEstablishing) {
    throw std::runtime_error("Gpg.net is not connected");
  }
  const InProcessSink sink = mToLauncher;
  lock.unlock();
  Deliver(sink, name, {arg1, arg2});
}

/**
 * Writes command name with three serialized arguments and flushes stream.
 */
void CLauncherLink::WriteCommandWith3Args(
  const char* name,
  const SNetCommandArg* arg1,
  const SNetCommandArg* arg2,
  const SNetCommandArg* arg3
)
{
  fa::mutex::scoped_lock lock(mLock);

  if (mConnectionState != kNetStateEstablishing) {
    throw std::runtime_error("Gpg.net is not connected");
  }
  const InProcessSink sink = mToLauncher;
  lock.unlock();
  Deliver(sink, name, {arg1, arg2, arg3});
}

/**
 * Writes command name with four serialized arguments and flushes stream.
 */
void CLauncherLink::WriteCommandWith4Args(
  const char* name,
  const SNetCommandArg* arg1,
  const SNetCommandArg* arg2,
  const SNetCommandArg* arg3,
  const SNetCommandArg* arg4
)
{
  fa::mutex::scoped_lock lock(mLock);

  if (mConnectionState != kNetStateEstablishing) {
    throw std::runtime_error("Gpg.net is not connected");
  }
  const InProcessSink sink = mToLauncher;
  lock.unlock();
  Deliver(sink, name, {arg1, arg2, arg3, arg4});
}

/**
 * Drains queued inbound commands, updates state from each command envelope,
 * and dispatches to command-specific handlers.
 */
void CLauncherLink::PullTask()
{
  fa::deque<SNetCommand> pending;

  {
    fa::mutex::scoped_lock lock(mLock);
    mCommands.swap(pending);
    if (mQueueEvent) {
      ResetEvent(mQueueEvent);
    }
  }

  while (!pending.empty()) {
    SNetCommand& command = pending.front();
    mConnectionState = static_cast<DWORD>(command.mVal);

    try {
      const auto commandName = command.mName.view();
#if SCFA_SERVER_MODE
      // Added in our engine implementation (plan WP12.2): the launcher's `JoinServer`, and in a server session
      // its lobby and link commands, which that session ignores.
      if (SERVERROOM_HandleLauncherCommand(*this, command.mName, command.mArgs)) {
        pending.pop_front();
        continue;
      }
#endif
      if (NATIVENET_HandleCommand(command.mName, command.mArgs)) {
        // Added in our engine implementation (issue #274): native mode's own
        // messages. The lobby server's JoinGame / ConnectToPeer go on below,
        // rewritten.
      } else if (
        commandName == "ConnectFailed" || commandName == "ConnectionShutdown" || commandName == "CommunicationError"
      ) {
        // Added in our engine implementation (legacy launch): the GPGNet socket's end, logged by its reader; the
        // state set above keeps the game from writing to it.
      } else if (commandName == "Test") {
        Test(command.mArgs);
      } else if (commandName == "Connected") {
        Connected(command.mArgs);
      } else if (commandName == "CreateLobby") {
        CreateLobby(command.mArgs);
      } else if (commandName == "HasSupcom") {
        HasSupCom(command.mArgs);
      } else if (commandName == "HasForgedAlliance") {
        HasForgedAlliance(command.mArgs);
      } else if (commandName == "HostGame") {
        HostGame(command.mArgs);
      } else if (commandName == "JoinGame") {
        JoinGame(command.mArgs);
      } else if (commandName == "ConnectToPeer") {
        ConnectToPeer(command.mArgs);
      } else if (commandName == "DisconnectFromPeer") {
        DisconnectFromPeer(command.mArgs);
      } else if (commandName == "SendNatPacket") {
        SendNatPacket(command.mArgs);
      } else if (commandName == "EjectPlayer") {
        EjectPlayer(command.mArgs);
      } else {
        LogUnknownCommand(command.mName);
      }
    } catch (const std::exception& ex) {
      scfa::Logf("GPGNET: command processing failed: %s", ex.what());
    }

    pending.pop_front();
  }
}

/**
 * Logs diagnostic dump for Test command arguments.
 */
void CLauncherLink::Test(
  fa::vector<SNetCommandArg>& args
)
{
  const std::size_t argCount = GetCommandArgCount(args);
  scfa::Logf("GPGNET: probe message, %d args", static_cast<int>(argCount));

  for (std::size_t i = 0; i < argCount; ++i) {
    const SNetCommandArg& arg = args[i];
    switch (arg.mType) {
    case SNetCommandArg::NETARG_Num:
      scfa::Logf(" arg[%d]=%d [integer]", static_cast<int>(i), arg.mNum);
      break;
    case SNetCommandArg::NETARG_String:
      scfa::Logf(" arg[%d]=\"%s\" [string]", static_cast<int>(i), arg.mStr.c_str());
      break;
    case SNetCommandArg::NETARG_Data: {
      fa::string hexDump;
      for (std::size_t b = 0; b < arg.mStr.size(); ++b) {
        if (b != 0) {
          hexDump.append(1, ' ');
        }
        const auto chunk = scfa::STR_Printf("%02x", static_cast<unsigned char>(arg.mStr[b]));
        hexDump.append(chunk.data(), chunk.size());
      }
      scfa::Logf(" arg[%d]={%s}", static_cast<int>(i), hexDump.c_str());
      break;
    }
    default:
      scfa::Logf(" arg[%d]=? [unrecognized type %d]", static_cast<int>(i), static_cast<int>(arg.mType));
      break;
    }
  }
}

/**
 * Verifies empty argument list and sends `GameState = "Idle"` to launcher link.
 */
void CLauncherLink::Connected(
  fa::vector<SNetCommandArg>& args
)
{
  if (!args.empty()) {
    throw std::runtime_error("Bad count of arguments to Connected command, wanted 0");
  }

  // Added in our engine implementation (issue #285, plan WP12.2): a launcher that asks with /gpgnetfeatures gets
  // this build's peer announcement (docs/modding/PEER_FEATURES.md) before the game's first state, so it knows at `Idle`
  // whether it may send `JoinServer` in place of `CreateLobby`. The mask goes as decimal text: launcher link's
  // numbers are 32-bit.
  if (moho::CFG_GetArgOption(scfa::StrArg{"/gpgnetfeatures"}, 0u, nullptr)) {
    const SNetCommandArg maskArg(scfa::STR_Printf("%llu", static_cast<unsigned long long>(PeerBuildMask())));
    const SNetCommandArg buildArg{fa::string{scfa::diag::BuildCommitShort()}};
    WriteCommandWith2Args("PeerFeatures", &maskArg, &buildArg);
    scfa::Logf("GPGNET: told the launcher this build's features (%s).", maskArg.mStr.c_str());
  }

#if SCFA_SERVER_MODE
  // Added in our engine implementation (plan WP12.2): started with /connectserver too, the game is on a game
  // server already: the launcher hears the usual first state and nothing starts peer links (the server is the
  // only link).
  if (scfa::remote::ServerSessionStarted()) {
    scfa::Logf("GPGNET: entering idle state; this game plays on a game server, so no lobby or peer links from here.");
    SNetCommandArg idleArg(fa::string("Idle"));
    WriteCommandWith1Arg("GameState", &idleArg);
    return;
  }
#endif

  // Added in our engine implementation (issue #275): the lobby server takes Idle from a host as
  // "this game is a lobby again" (FAF server, gameconnection.py), and the game is running. Results
  // still go as usual.
  if (moho::CFG_GetArgOption(scfa::StrArg{"/rejoin"}, 0u, nullptr)) {
    scfa::Logf("GPGNET: coming back to a running game, so no lobby states.");
    // In native mode its links died with it. The launcher sends what it needs for new ones.
    NATIVENET_Start();
    return;
  }

  scfa::Logf("GPGNET: going into idle state.");
  SNetCommandArg stateArg(fa::string("Idle"));
  WriteCommandWith1Arg("GameState", &stateArg);
  // Added in our engine implementation (issue #274): with net_NativeNet 1 there
  // is no adapter; the game links every peer itself.
  NATIVENET_Start();
}

/**
 * Wraps a `boost::weak_ptr<INetNATTraversalProvider>` into a typed LuaPlus userdata. 1. Resolve the per-T metatable via
 * 2. Default-construct `*out` (LuaObject ctor — empty payload). 3. Build the reflected weak-pointer RRef via 4.
 */
LuaPlus::LuaObject* moho::NET_MakeNATTraversal(
  LuaPlus::LuaState* const state,
  LuaPlus::LuaObject* const out,
  std::weak_ptr<INetNATTraversalProvider>* const provider
)
{
  LuaPlus::LuaObject metatable = moho::CScrLuaMetatableFactory<INetNATTraversalProvider>::Instance().Get(state);

  ::new (static_cast<void*>(out)) LuaPlus::LuaObject();

  scfa::RRef providerRef{};
  scfa::RRef_weak_ptr_INetNATTraversalProvider(&providerRef, provider);
  out->AssignNewUserData(state, providerRef);
  out->SetMetaTable(metatable);
  return out;
}

/**
 * Calls Lua-side `CreateLobby` factory and stores returned lobby object.
 */
void CLauncherLink::CreateLobby(
  fa::vector<SNetCommandArg>& args
)
{
  if (args.size() != 5) {
    throw std::runtime_error("Bad count of arguments to CreateLobby command, wanted 5");
  }

  // A lobby exists once the object is bound to a Lua state; the never-assigned
  // member has none. (IsNil() is false for an unbound object, so testing it
  // here refused every CreateLobby.)
  if (mLobbyObject.m_state != nullptr) {
    throw std::runtime_error("Lobby already created.");
  }

  // The user Lua state is handed to the UI manager as its new state, the UI
  // moves to the lobby state, and the online provider module is imported into
  // it.
  LuaPlus::LuaState* const state = USER_GetLuaState();
  sUIState = UIS_lobby;
  if (!UI_GetManager()->SetNewLuaState(state)) {
    throw std::runtime_error("UI_GetManager()->SetNewLuaState() did not succeed.");
  }

  constexpr const char* kOnlineProviderModule = "/lua/multiplayer/onlineprovider.lua";
  const LuaPlus::LuaObject providerModule = SCR_Import(state, scfa::StrArg(kOnlineProviderModule));
  if (!providerModule.IsTable()) {
    throw std::runtime_error(scfa::STR_Printf("Could not load \"%s\".", kOnlineProviderModule).c_str());
  }

  // The entry point is looked up on the module.
  LuaPlus::LuaObject createLobby = providerModule["CreateLobby"];

  const bool useUdp = ExpectIntArg(*this, &args[0]) != 0;
  const int localPort = ExpectIntArg(*this, &args[1]);
  const fa::string& playerName = ExpectedString(&args[2]);
  const int playerUid = ExpectIntArg(*this, &args[3]);
  const int natPort = ExpectIntArg(*this, &args[4]);
  const fa::string playerUidText = scfa::STR_Printf("%d", playerUid);

  // Build the NAT-traversal userdata bound to this launcher link interface
  // (NET_MakeNATTraversal is the public binder; the `sLauncherLink` shared_ptr
  // is the natural source for the weak_ptr backing the provider).
  LuaPlus::LuaObject natTraversal;
  std::weak_ptr<INetNATTraversalProvider> natProvider;
  natProvider = LAUNCHLINK_GetPtr();
  (void)moho::NET_MakeNATTraversal(state, &natTraversal, &natProvider);

  LuaPlus::LuaFunction<LuaPlus::LuaObject> createLobbyFn(createLobby);
  mLobbyObject = createLobbyFn.Call_UDP(useUdp, localPort, playerName, playerUidText.c_str(), &natTraversal, natPort);

  scfa::Logf("GPGNET: going into lobby state.");
  SNetCommandArg stateArg(fa::string("Lobby"));
  WriteCommandWith1Arg("GameState", &stateArg);
}

/**
 * Invokes lobby `HostGame` script callback with optional scenario path.
 */
void CLauncherLink::HostGame(
  fa::vector<SNetCommandArg>& args
)
{
  if (args.size() > 1) {
    throw std::runtime_error("Bad count of arguments to HostGame command, wanted 0 or 1");
  }

  LuaPlus::LuaObject hostGameObj = moho::SCR_GetLuaTableFieldOrThrow(
    mLobbyObject, "HostGame", "Lobby is missing.", "Lobby method \"%s\" is unavailable."
  );
  LuaPlus::LuaFunction<void> hostGame(hostGameObj);

  fa::string scenarioPath;
  if (!args.empty()) {
    scenarioPath = FindMapScenario(ExpectedString(&args[0]).c_str());
  }

  // The call passes a fixed game name first, then the scenario; the Lua side is
  // `HostGame(gameName, scenarioFileName, singlePlayer)`.
  hostGame("GPGNetGame", scenarioPath.c_str());
}

/**
 * Invokes lobby `JoinGame` script callback with host/player/uid parameters.
 */
void CLauncherLink::JoinGame(
  fa::vector<SNetCommandArg>& args
)
{
  if (args.size() != 3) {
    throw std::runtime_error("Bad count of arguments to JoinGame command, wanted 3");
  }

  LuaPlus::LuaObject joinGameObj = moho::SCR_GetLuaTableFieldOrThrow(
    mLobbyObject, "JoinGame", "Lobby is missing.", "Lobby method \"%s\" is unavailable."
  );
  LuaPlus::LuaFunction<void> joinGame(joinGameObj);

  const fa::string& hostAddress = ExpectedString(&args[0]);
  const fa::string& playerName = ExpectedString(&args[1]);
  const int playerUid = ExpectIntArg(*this, &args[2]);
  const fa::string playerUidText = scfa::STR_Printf("%d", playerUid);

  joinGame(hostAddress.c_str(), false, playerName.c_str(), playerUidText.c_str());
}

/**
 * Invokes lobby `ConnectToPeer` script callback.
 */
void CLauncherLink::ConnectToPeer(
  fa::vector<SNetCommandArg>& args
)
{
  if (args.size() != 3) {
    throw std::runtime_error("Bad count of arguments to ConnectToPeer command, wanted 3");
  }

  LuaPlus::LuaObject connectToPeerObj = moho::SCR_GetLuaTableFieldOrThrow(
    mLobbyObject, "ConnectToPeer", "Lobby is missing.", "Lobby method \"%s\" is unavailable."
  );
  LuaPlus::LuaFunction<void> connectToPeer(connectToPeerObj);

  const fa::string& endpoint = ExpectedString(&args[0]);
  const fa::string& playerName = ExpectedString(&args[1]);
  const int peerUid = ExpectIntArg(*this, &args[2]);
  const fa::string peerUidText = scfa::STR_Printf("%d", peerUid);

  connectToPeer(endpoint.c_str(), playerName.c_str(), peerUidText.c_str());
}

/**
 * Invokes lobby `DisconnectFromPeer` script callback for one uid.
 */
void CLauncherLink::DisconnectFromPeer(
  fa::vector<SNetCommandArg>& args
)
{
  if (args.size() != 1) {
    throw std::runtime_error("Bad count of arguments to DisconnectFromPeer command, wanted 1");
  }

  LuaPlus::LuaObject disconnectObj = moho::SCR_GetLuaTableFieldOrThrow(
    mLobbyObject, "DisconnectFromPeer", "Lobby is missing.", "Lobby method \"%s\" is unavailable."
  );
  LuaPlus::LuaFunction<void> disconnectFromPeer(disconnectObj);

  const int peerUid = ExpectIntArg(*this, &args[0]);
  const fa::string peerUidText = scfa::STR_Printf("%d", peerUid);
  disconnectFromPeer(peerUidText.c_str());
}

/**
 * Invokes lobby `SetHasSupcom` script callback.
 */
void CLauncherLink::HasSupCom(
  fa::vector<SNetCommandArg>& args
)
{
  if (args.size() != 1) {
    throw std::runtime_error("Bad count of arguments to SetHasSupcom command, wanted 1");
  }

  LuaPlus::LuaObject hasSupComObj = moho::SCR_GetLuaTableFieldOrThrow(
    mLobbyObject, "SetHasSupcom", "Lobby is missing.", "Lobby method \"%s\" is unavailable."
  );
  LuaPlus::LuaFunction<void> setHasSupCom(hasSupComObj);
  setHasSupCom(ExpectIntArg(*this, &args[0]));
}

/**
 * Invokes lobby `SetHasForgedAlliance` script callback.
 */
void CLauncherLink::HasForgedAlliance(
  fa::vector<SNetCommandArg>& args
)
{
  if (args.size() != 1) {
    throw std::runtime_error("Bad count of arguments to SetHasForgedAlliance command, wanted 1");
  }

  LuaPlus::LuaObject hasFaObj = moho::SCR_GetLuaTableFieldOrThrow(
    mLobbyObject, "SetHasForgedAlliance", "Lobby is missing.", "Lobby method \"%s\" is unavailable."
  );
  LuaPlus::LuaFunction<void> setHasFa(hasFaObj);
  setHasFa(ExpectIntArg(*this, &args[0]));
}

/**
 * Validates NAT command args (`"ip:port"`, binary payload), resolves remote
 * endpoint, and forwards payload through registered NAT traversal handler.
 */
void CLauncherLink::SendNatPacket(
  fa::vector<SNetCommandArg>& args
)
{
  if (args.size() != 2) {
    throw std::runtime_error("Bad count of arguments to SendNatPacket command, wanted 2");
  }

  const auto natHandler = mNATHandler.lock();
  if (!natHandler) {
    throw std::runtime_error("Can't send nat packets without a nat handler.");
  }

  const fa::string& endpoint = ExpectedString(&args[0]);

  u_long remoteAddress = 0;
  u_short remotePort = 0;
  if (!NET_GetAddrInfo(endpoint.c_str(), 0, false, remoteAddress, remotePort) || remotePort == 0) {
    throw std::runtime_error("Bad remote address");
  }

  const auto& payloadArg = args[1];
  if (payloadArg.mType != SNetCommandArg::NETARG_Data) {
    ExpectedData();
  }

  const auto remoteHost = NET_GetDottedOctetFromUInt32(remoteAddress);
  scfa::Logf("GPGNET: sending a nat packet to %s:%d", remoteHost.c_str(), static_cast<int>(remotePort));

  natHandler->ReceivePacket(remoteAddress, remotePort, payloadArg.mStr.data(), payloadArg.mStr.size());
}

/**
 * Validates eject request, resolves the target client from the active sim
 * driver, then disconnects/ejects it and prints the localized console notice.
 */
void CLauncherLink::EjectPlayer(
  fa::vector<SNetCommandArg>& args
)
{
  if (args.size() != 1) {
    throw std::runtime_error("Bad count of arguments to EjectPlayer, wanted 1");
  }

  ISTIDriver* const activeDriver = WLD_GetDriver();
  if (activeDriver == nullptr) {
    throw std::runtime_error("There is no active session.");
  }

  const int playerUid = ExpectIntArg(*this, &args[0]);
  CClientManagerImpl* const clientManager = activeDriver->GetClientManager();
  IClient* const targetClient = clientManager->GetClientWithData(playerUid);
  if (targetClient == nullptr) {
    throw std::runtime_error(scfa::STR_Printf("There is no client with uid %d", playerUid).c_str());
  }

  if (targetClient == clientManager->GetLocalClient()) {
    clientManager->Disconnect();

    const fa::string localizedMessage =
      Loc(USER_GetLuaState(), "<LOC Engine0016>You have been ejected due to connectivity issues.");
    CON_Printf("%s", localizedMessage.c_str());
    return;
  }

  targetClient->Eject();

  const fa::string localizedMessage =
    Loc(USER_GetLuaState(), "<LOC Engine0017>%s has been ejected due to connectivity issues.");
  CON_Printf("%s", LocFormat(localizedMessage.c_str(), {targetClient->GetNickname().c_str()}).c_str());
}

/**
 * Queues one decoded command and signals queue event if queue transitions
 * from empty to non-empty.
 */
void CLauncherLink::EnqueueCommand(
  const char* name,
  fa::vector<SNetCommandArg>& args,
  int val
)
{
  fa::mutex::scoped_lock lock(mLock);

  if (mCommands.empty() && mQueueEvent) {
    SetEvent(mQueueEvent);
  }

  const SNetCommand command(name, args, val);
  PushBackQueuedCommand(mCommands, command);
}

namespace
{
  constexpr const char* kLaunchLegacyClientName = "LaunchGPGNet";
  constexpr const char* kLaunchLegacyClientHelpText = "LaunchGPGNet()";
#if SCFA_PLATFORM_WINDOWS
  constexpr const wchar_t* kLegacyClientDefaultPath =
    L"c:\\Program Files\\THQ\\Gas Powered Games\\GPGNet\\GPG.Multiplayer.Client.exe";
  constexpr const wchar_t* kLegacyClientDevExePath =
    L"C:\\work\\rts\\main\\code\\src\\Multiplayer\\MultiplayerClient\\bin\\Debug\\MultiplayerClient.exe";
  constexpr const wchar_t* kLegacyClientDevParams =
    L"/luapath=\"C:\\work\\rts\\main\\code\\src\\Multiplayer\\MultiplayerClient\\\"";
  constexpr const wchar_t* kLegacyClientDevWorkingDir =
    L"C:\\work\\rts\\main\\code\\src\\Multiplayer\\MultiplayerClient\\bin\\Debug\\";

  [[nodiscard]] bool TryLoadLegacyClientPathFromRegistry(
    const char* const keyPath,
    std::wstring& outPath
  )
  {
    std::array<std::uint8_t, 256> buffer{};
    const std::uint32_t length =
      moho::PLAT_GetRegistryValue(keyPath, buffer.data(), static_cast<std::uint32_t>(buffer.size()));
    if (length == 0) {
      return false;
    }

    outPath.assign(length, L'\0');
    std::mbstowcs(outPath.data(), reinterpret_cast<const char*>(buffer.data()), length);

    return GetFileAttributesW(outPath.c_str()) != INVALID_FILE_ATTRIBUTES;
  }
#endif // SCFA_PLATFORM_WINDOWS: launcher link is a Windows program
} // namespace

/**
 * Resolves the launcher link client executable path (developer override via `/gpgnetdev`, then a hardcoded default) and
 * launches it via `ShellExecuteExW` with the main window as owner.
 */
int moho::cfunc_LaunchLegacyClientL(
  LuaPlus::LuaState* const state
)
{
  if (!state || !state->m_state) {
    return 0;
  }

  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 0, kLaunchLegacyClientHelpText);

#if !SCFA_PLATFORM_WINDOWS
  scfa::Warnf("LaunchGPGNet: GPGNet is not available in the Linux client");
  lua_pushboolean(rawState, 0);
  (void)lua_gettop(rawState);
  return 1;
#else
  HWND ownerWindow = nullptr;
  if (moho::sMainWindow != nullptr) {
    ownerWindow = reinterpret_cast<HWND>(static_cast<std::uintptr_t>(moho::sMainWindow->GetHandle()));
  }

  SHELLEXECUTEINFOW execInfo{};
  execInfo.cbSize = sizeof(execInfo);
  execInfo.fMask = SEE_MASK_NOCLOSEPROCESS;
  execInfo.hwnd = ownerWindow;
  execInfo.lpVerb = L"open";
  execInfo.nShow = SW_SHOWDEFAULT;

  std::wstring resolvedPath;
  if (moho::CFG_GetArgOption(scfa::StrArg{"/gpgnetdev"}, 0u, nullptr)) {
    execInfo.lpFile = kLegacyClientDevExePath;
    execInfo.lpParameters = kLegacyClientDevParams;
    execInfo.lpDirectory = kLegacyClientDevWorkingDir;
  } else {
    if (TryLoadLegacyClientPathFromRegistry("HKEY_CURRENT_USER\\Software\\GPG\\GPGNet\\GPGNetPath", resolvedPath)) {
      execInfo.lpFile = resolvedPath.c_str();
    } else if (
      TryLoadLegacyClientPathFromRegistry("HKEY_LOCAL_MACHINE\\Software\\GPG\\GPGNet\\GPGNetPath", resolvedPath)
    ) {
      execInfo.lpFile = resolvedPath.c_str();
    } else {
      execInfo.lpFile = kLegacyClientDefaultPath;
    }
    execInfo.lpParameters = L"";
    execInfo.lpDirectory = L"";
  }

  const BOOL launched = ShellExecuteExW(&execInfo);

  // ShellExecuteExW runs shell extensions in-process, and those routinely leave
  // the x87 control word on their own setting. Restore the engine-wide 24-bit
  // precision contract before returning to Lua: every float result in this
  // process has to round the same way it does on every other machine in the
  // game, or the simulation diverges and the session desyncs.
  platform::SetX87PrecisionControl(_PC_24);

  lua_pushboolean(rawState, launched ? 1 : 0);
  (void)lua_gettop(rawState);
  return 1;
#endif
}

/**
 * Unwraps the raw `lua_State` callback context and forwards to
 * `cfunc_LaunchLegacyClientL`.
 */
int moho::cfunc_LaunchLegacyClient(
  lua_State* const luaContext
)
{
  return cfunc_LaunchLegacyClientL(SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the `Launchlauncher link()` binder into the user Lua init set.
 */
moho::CScrLuaInitForm* moho::func_LaunchLegacyClient_LuaFuncDef()
{
  static CScrLuaBinder binder(
    UserLuaInitSet(),
    kLaunchLegacyClientName,
    &moho::cfunc_LaunchLegacyClient,
    nullptr,
    "<global>",
    kLaunchLegacyClientHelpText
  );
  return &binder;
}

namespace
{
  /**
   * Drives this file's Lua binder definitions.
   *
   * Each `func_*_LuaFuncDef` builds a function-local `CScrLuaBinder` and links
   * it into its init-form set.
   *
   * This object is that call, and the source-level invocation that keeps these
   * definitions off the linker's dead-strip list.
   */
  struct CLauncherLinkLuaFuncDefBootstrap
  {
    CLauncherLinkLuaFuncDefBootstrap()
    {
      (void)::moho::func_LauncherLinkActive_LuaFuncDef();
      (void)::moho::func_LauncherLinkSend_LuaFuncDef();
      (void)::moho::func_LaunchLegacyClient_LuaFuncDef();
    }
  };

  const CLauncherLinkLuaFuncDefBootstrap gCLauncherLinkLuaFuncDefBootstrap{};
} // namespace
