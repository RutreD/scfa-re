// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <functional>
#include <initializer_list>
#include <memory>
#include <mutex>
#include <thread>
#include "legacy/thread/Mutex.h"
#include "legacy/thread/Thread.h"
#include <memory>
#include <memory>
#include "platform/Net.h"
#include "scfa/core/utils/Sync.h"
#include "INetNATTraversalProvider.h"
#include "legacy/containers/Deque.h"
#include "legacy/containers/String.h"
#include "legacy/containers/Vector.h"
#include "lua/LuaObject.h"
#include "moho/lua/CScrLuaBinderFwd.h"
#include "moho/task/CTask.h"

struct lua_State;

namespace moho
{
  class INetTCPSocket;
  class INetTCPServer;
  struct SClientBottleneckInfo;

  struct SNetCommandArg
  {
    enum EType
    {
      NETARG_Num = 0x0,
      NETARG_String = 0x1,
      NETARG_Data = 0x2,
    };

    EType mType{NETARG_Num};
    int32_t mNum{0};
    fa::string mStr{};

    explicit SNetCommandArg(
      const int32_t num
    )
      : mType{NETARG_Num}
      , mNum{num}
    {}

    /**
     * Initializes one command argument as a string payload: sets `mType = NETARG_String`, zeroes `mNum`, default-inits
     * `mStr` into SSO state (`_Myres = 15`, `_Mysize = 0`, empty-inline).
     */
    explicit SNetCommandArg(
      const fa::string& str
    )
      : mType{NETARG_String}
      , mNum{0}
      , mStr{str}
    {}

    /**
     * Initializes one command argument as a binary data payload: sets `mType = NETARG_Data`, zeroes `mNum`,
     * default-inits `mStr` into SSO state, then copies `length` bytes starting at `data` into the arg payload.
     */
    SNetCommandArg(
      const char* const data,
      const std::size_t length
    )
      : mType{NETARG_Data}
      , mNum{0}
    {
      if (data != nullptr && length != 0U) {
        mStr.assign(data, length);
      }
    }

    /**
     * Resets the string payload back to empty SSO storage, releasing any heap buffer it owns, while preserving
     * `mType`/`mNum` as-is.
     */
    void ResetPayload() noexcept
    {
      mStr.tidy(true, 0U);
    }

    /**
     * `fa::string` has no destructor of its own by design (see its class comment), so this explicit destructor is what
     * makes `SNetCommandArg` correctly non-trivially-destructible -- without it.
     */
    ~SNetCommandArg() noexcept
    {
      ResetPayload();
    }

    /**
     * Copy-assigns scalar `mType`/`mNum` fields and rebuilds the string payload from source text via `reset_and_assign`
     * (tidy-then-copy, rather than `fa::string::operator=`'s self-assignment-safe copy/swap path).
     */
    SNetCommandArg& operator=(
      const SNetCommandArg& source
    )
    {
      mType = source.mType;
      mNum = source.mNum;
      mStr.reset_and_assign(source.mStr);
      return *this;
    }
  };

  struct SNetCommand
  {
    fa::string mName;
    fa::vector<SNetCommandArg> mArgs;
    int mVal{0};

    /**
     * Initializes one queued command entry with copied name, argument vector,
     * and value lanes.
     */
    SNetCommand(const char* name, const fa::vector<SNetCommandArg>& args, int val);

    /**
     * Copy-constructs one queued command entry by cloning command name,
     * argument vector lanes, and queued value state.
     */
    SNetCommand(const SNetCommand& source);

    /**
     * Destroys argument/vector storage and string payload lanes for one queued
     * command entry.
     */
    ~SNetCommand();
  };

  class CLauncherLink :
    public CPullTask<CLauncherLink>,
    public INetNATTraversalProvider,
    public std::enable_shared_from_this<CLauncherLink>
  {
  public:
    CLauncherLink();

    /**
     * Creates one owning `boost::shared_ptr<CLauncherLink>` from a raw
     * instance pointer and binds `enable_shared_from_this` ownership lanes.
     */
    [[nodiscard]] static std::shared_ptr<CLauncherLink> CreatePtr(CLauncherLink* inter);

    /**
     * Added in our engine implementation: where the game's commands go, the in-game launcher
     * (LAUNCHLINK_AttachInProcess).
     */
    using InProcessSink = std::function<void(const char* name, const fa::vector<SNetCommandArg>& args)>;

    /**
     * Added in our engine implementation: the in-game launcher is the link's other end; no socket
     * (LAUNCHLINK_AttachInProcess).
     */
    void AttachInProcess(InProcessSink toLauncher);

    /**
     * Added in our engine implementation: the link's other end is a GPGNet socket, the FAF client's ICE adapter on
     * 127.0.0.1 (legacy launch, docs/network/LEGACY_GPGNET.md). Connects and reads on a thread of its own.
     */
    void AttachSocket(u_long address, u_short port);

    ~CLauncherLink() override;

    /**
     * @return
     */
    bool Shutdown();

    /**
     * Stores NAT traversal handler weak-pointer for SendNatPacket command path.
     */
    void SetTraversalHandler(int port, std::shared_ptr<INetNATTraversalHandler>* handler) override;

    /**
     * Wraps NAT payload into launcher link `ProcessNatPacket` command arguments.
     */
    void ReceivePacket(u_long address, u_short port, const char* dat, size_t size) override;

    /**
     * Throws argument-type error for expected integer argument.
     */
    void ExpectedInt() noexcept(false);

    /**
     * Returns string payload reference or throws type-error if arg is not string.
     */
    const fa::string& ExpectedString(const SNetCommandArg* arg) noexcept(false);

    /**
     * Throws argument-type error for expected binary-data argument.
     */
    void ExpectedData() noexcept(false);

    /**
     * Enqueues a named command with zero arguments and explicit value.
     */
    void EnqueueCommand0(const char* str, int val);

    /**
     * @param name
     * @param args
     */
    void WriteCommand(const char* name, const fa::vector<SNetCommandArg>& args);

    void SendBottleneckCleared();

    /**
     * @param name
     * @param arg
     */
    void WriteCommandWith1Arg(const char* name, const SNetCommandArg* arg);

    /**
     * @param name
     * @param arg1
     * @param arg2
     */
    void WriteCommandWith2Args(const char* name, const SNetCommandArg* arg1, const SNetCommandArg* arg2);

    /**
     * @param name
     * @param arg1
     * @param arg2
     * @param arg3
     */
    void WriteCommandWith3Args(
      const char* name,
      const SNetCommandArg* arg1,
      const SNetCommandArg* arg2,
      const SNetCommandArg* arg3
    );

    /**
     * @param name
     * @param arg1
     * @param arg2
     * @param arg3
     * @param arg4
     */
    void WriteCommandWith4Args(
      const char* name,
      const SNetCommandArg* arg1,
      const SNetCommandArg* arg2,
      const SNetCommandArg* arg3,
      const SNetCommandArg* arg4
    );

    /**
     * The pull phase `CPullTask<CLauncherLink>::Execute` runs: drains the
     * queued launcher link commands and dispatches each.
     */
    void PullTask();

    /**
     * Added in our engine implementation (plan WP12.2): the launcher's
     * `CreateLobby` has made a lobby here.
     */
    [[nodiscard]] bool HasLobby() const noexcept
    {
      return mLobbyObject.m_state != nullptr;
    }

    /**
     * @param args
     */
    void Test(fa::vector<SNetCommandArg>& args);

    /**
     * @param args
     */
    void Connected(fa::vector<SNetCommandArg>& args);

    /**
     * @param args
     */
    void CreateLobby(fa::vector<SNetCommandArg>& args);

    /**
     * @param args
     */
    void HostGame(fa::vector<SNetCommandArg>& args);

    /**
     * @param args
     */
    void JoinGame(fa::vector<SNetCommandArg>& args);

    /**
     * @param args
     */
    void ConnectToPeer(fa::vector<SNetCommandArg>& args);

    /**
     * @param args
     */
    void DisconnectFromPeer(fa::vector<SNetCommandArg>& args);

    /**
     * @param args
     */
    void HasSupCom(fa::vector<SNetCommandArg>& args);

    /**
     * @param args
     */
    void HasForgedAlliance(fa::vector<SNetCommandArg>& args);

    /**
     * Validates NAT command args (`"ip:port"`, binary payload), resolves remote endpoint, and forwards payload through
     * registered NAT traversal handler.
     */
    void SendNatPacket(fa::vector<SNetCommandArg>& args);

    /**
     * Resolves target client from active sim driver and executes local disconnect or remote eject with localized
     * console messaging.
     */
    void EjectPlayer(fa::vector<SNetCommandArg>& args);

    /**
     * @param name
     * @param args
     * @param val
     */
    void EnqueueCommand(const char* name, fa::vector<SNetCommandArg>& args, int val);

    /**
     * Added in our engine implementation: one command to the in-game launcher, called
     * without the link's lock.
     */
    static void Deliver(const InProcessSink& sink, const char* name, const fa::vector<SNetCommandArg>& args);
    static void Deliver(const InProcessSink& sink, const char* name, std::initializer_list<const SNetCommandArg*> args);

  private:
    /**
     * Added in our engine implementation: connects to the GPGNet socket, then queues each command read from it.
     */
    void SocketThread(u_long address, u_short port);

    /**
     * Added in our engine implementation: writes one command to the GPGNet socket, whole, under its own lock.
     */
    void WriteToSocket(const char* name, const fa::vector<SNetCommandArg>& args);

    fa::mutex mLock;
    DWORD mConnectionState{0};
    fa::deque<SNetCommand> mCommands;
    HANDLE mQueueEvent{nullptr};
    /**
     * Changed in our engine implementation: the in-game launcher in this process, or the GPGNet socket's writer.
     */
    InProcessSink mToLauncher;
    /**
     * Added in our engine implementation (legacy launch): the GPGNet socket, its reader thread and write lock.
     */
    INetTCPSocket* mSocket{nullptr};
    std::thread mSocketThread;
    std::mutex mSocketWriteLock;
    bool mSocketStopping{false};
    LuaPlus::LuaObject mLobbyObject;
    std::weak_ptr<INetNATTraversalHandler> mNATHandler;
  };

  /**
   * Wraps a `boost::weak_ptr<INetNATTraversalProvider>` into a typed LuaPlus userdata. Resolves the metatable from
   * `CScrLuaMetatableFactory<INetNATTraversalProvider>::Instance()`, default-constructs `*out`.
   */
  LuaPlus::LuaObject* NET_MakeNATTraversal(
    LuaPlus::LuaState* state,
    LuaPlus::LuaObject* out,
    std::weak_ptr<INetNATTraversalProvider>* provider
  );

  /**
   * Replaces the process-global launcher link shared-pointer lane (`sLauncherLink`).
   */
  void LAUNCHLINK_SetPtr(const std::shared_ptr<CLauncherLink>& ptr);

  /**
   * Returns the active process-global launcher link interface pointer.
   */
  [[nodiscard]] std::shared_ptr<CLauncherLink> LAUNCHLINK_GetPtr();

  /**
   * Added in our engine implementation: whether there is a launcher link. Any thread, unlike LAUNCHLINK_GetPtr.
   */
  [[nodiscard]] bool LAUNCHLINK_Active();

  /**
   * Formats one bottleneck report payload and sends `"Bottleneck"` through
   * the active process-global launcher link interface.
   */
  void LAUNCHLINK_ReportBottleneck(const SClientBottleneckInfo& info);

  /**
   * Sends one `"BottleneckCleared"` command through the active process-global
   * launcher link interface pointer (when available).
   */
  void LAUNCHLINK_ReportBottleneckCleared();

  /**
   * Sends one `"Desync"` command with `(beat, army, hash1, hash2)` payload over
   * the active process-global launcher link interface (when available).
   */
  void LAUNCHLINK_ReportDesync(int beat, int army, const fa::string& hash1, const fa::string& hash2);

  /**
   * Sends one `"Stats"` command with the provided army-stats payload through
   * the active process-global launcher link interface (when available).
   */
  void LAUNCHLINK_SubmitArmyStats(const fa::string& statsPayload);

  /**
   * Added in our engine implementation (issue #275): tells a launcher that passed `/rejoinoffer` that this client could
   * come back to this game, with what it needs to start it so: this client's source. `waitSeconds`: how long the match
   * waits for one player, all absences together; 0: the disconnection delay decides; negative: not known, left out.
   */
  void LAUNCHLINK_ReportRejoinOffer(const fa::string& localSource, const fa::string& seats, int waitSeconds);

  /**
   * Added in our engine implementation (issue #275): tells the launcher that started the game with `/rejoin` that it
   * didn't get into the match, and whether another try can't help.
   */
  void LAUNCHLINK_ReportRejoinFailed(bool forGood, const fa::string& reason);

  /**
   * Changed in our engine implementation: creates the process-global launcher link with the in-game launcher as its
   * other end, with no socket. The legacy launch's GPGNet socket is LAUNCHLINK_AttachSocket.
   */
  void LAUNCHLINK_AttachInProcess(CLauncherLink::InProcessSink toLauncher);

  /**
   * Added in our engine implementation (legacy launch, docs/network/LEGACY_GPGNET.md): creates the process-global
   * launcher link with a GPGNet socket to the FAF client's ICE adapter as its other end. Throws when a link exists
   * already.
   */
  void LAUNCHLINK_AttachSocket(u_long address, u_short port);

  /**
   * Added in our engine implementation: one message from the player's FAF lobby connection for the game,
   * queued for the link.
   */
  void LAUNCHLINK_FromLauncher(const char* name, fa::vector<SNetCommandArg>& args);

  /**
   * Clears the process-global launcher link interface shared-pointer lane.
   */
  void LAUNCHLINK_Shutdown();

  /**
   * Unwraps raw Lua callback context and forwards to `cfunc_LauncherLinkActiveL`.
   */
  int cfunc_LauncherLinkActive(lua_State* luaContext);

  /**
   * Publishes global `GpgNetActive()` Lua binder in the user init set.
   */
  CScrLuaInitForm* func_LauncherLinkActive_LuaFuncDef();

  /**
   * Validates no Lua args and pushes whether a process-global launcher link
   * interface pointer is active.
   */
  int cfunc_LauncherLinkActiveL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to `cfunc_LauncherLinkSendL`.
   */
  int cfunc_LauncherLinkSend(lua_State* luaContext);

  /**
   * Publishes global `GpgNetSend(command, args...)` Lua binder in the user
   * init set.
   */
  CScrLuaInitForm* func_LauncherLinkSend_LuaFuncDef();

  /**
   * Validates and marshals Lua args into `SNetCommandArg` lanes, then sends
   * one command through active process-global launcher link interface (if present).
   */
  int cfunc_LauncherLinkSendL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to `cfunc_LaunchLegacyClientL`.
   */
  int cfunc_LaunchLegacyClient(lua_State* luaContext);

  /**
   * Publishes global `Launchlauncher link()` binder into the user Lua init set.
   */
  CScrLuaInitForm* func_LaunchLegacyClient_LuaFuncDef();

  /**
   * Resolves the launcher link client executable path (dev override, registry, fallback) and launches it via
   * `ShellExecuteExW`, pushing the boolean launch result back to Lua.
   */
  int cfunc_LaunchLegacyClientL(LuaPlus::LuaState* state);
} // namespace moho
