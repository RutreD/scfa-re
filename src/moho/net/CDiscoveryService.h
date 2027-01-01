// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

#include "platform/Net.h"
#include "scfa/core/time/Timer.h"
#include "legacy/containers/Vector.h"
#include "moho/lua/CScrLuaObjectFactory.h"
#include "moho/net/INetDatagramHandler.h"
#include "moho/net/NetTransportEnums.h"
#include "moho/script/CScriptObject.h"
#include "moho/task/CTask.h"

struct lua_State;
namespace LuaPlus
{
  class LuaObject;
}

namespace moho
{
  class CScrLuaInitForm;
  class INetDatagramSocket;
  struct CMessage;

  /**
   * Runtime lane for one discovered game entry in discovery-service storage.
   *
   * `CDiscoveryService::Pull` builds the protocol, address, port and reply
   * timestamp on its stack, and the append helper copies that record.
   */
  struct DiscoveredGameRecord
  {
    ENetProtocolType mProtocol{ENetProtocolType::kNone};
    std::uint32_t mHostAddress{0};
    std::uint16_t mHostPort{0};
    float mLastReplyTimeSeconds{0.0f};
  };

  class CDiscoveryService : public CScriptObject, public INetDatagramHandler
  {
  public:
    /**
     * Initializes Lua/script base lanes, pull/push task subobjects, discovery
     * storage pointers, timer state, and datagram-socket wait-handle wiring.
     */
    explicit CDiscoveryService(const LuaPlus::LuaObject& clazz);

    /**
     * Releases datagram socket/wait-handle ownership, frees discovered-game heap storage, tears down embedded pull/push
     * task subobjects, then continues base `CScriptObject` destruction.
     */
    ~CDiscoveryService() override;

    scfa::RType* GetClass() const override;

    scfa::RRef GetDerivedObjectRef() override;

    /**
     * Vtable slot: slot 0 of `INetDatagramHandler`.
     */
    void OnDatagram(CMessage* msg, INetDatagramSocket* socket, u_long address, u_short port) override;

    /**
     * Returns current tracked-discovery-game count.
     */
    [[nodiscard]] int GetGameCount() const noexcept;

  private:
    /**
     * Appends `newRecord` to `mGames`. The real body is a thin two-branch dispatcher -- capacity-available fast path
     * copy-constructs in place and bumps the end pointer.
     */
    void AddDiscoveredGame(const DiscoveredGameRecord& newRecord);

  public:
    /**
     * The two task subobjects, placement-built by the constructor. Sized from
     * CTask (0x18 / 0x1C on x86) so the x64 build, where CTask is larger, does
     * not overrun the members that follow.
     */
    alignas(CTask) std::uint8_t mPullTaskStorage[sizeof(CTask)]{};
    alignas(CTask) std::uint8_t mPushTaskStorage
      [(sizeof(CTask) + sizeof(std::int32_t) + alignof(CTask) - 1) / alignof(CTask) * alignof(CTask)]{};

    fa::vector<DiscoveredGameRecord> mGames;
    scfa::time::Timer mTimer;
    float mNextDiscoveryBroadcastTimeSeconds{0.0f};
    INetDatagramSocket* mDatagramSocket{nullptr};
  };

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CDiscoveryServiceGetGameCountL`.
   */
  int cfunc_CDiscoveryServiceGetGameCount(lua_State* luaContext);

  /**
   * Publishes Lua binder metadata for `CDiscoveryService:GetGameCount()`.
   */
  CScrLuaInitForm* func_CDiscoveryServiceGetGameCount_LuaFuncDef();

  /**
   * Validates one `self` arg and returns tracked discovery-game count.
   */
  int cfunc_CDiscoveryServiceGetGameCountL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CDiscoveryServiceResetL`.
   */
  int cfunc_CDiscoveryServiceReset(lua_State* luaContext);

  /**
   * Publishes Lua binder metadata for `CDiscoveryService:Reset()`.
   */
  CScrLuaInitForm* func_CDiscoveryServiceReset_LuaFuncDef();

  /**
   * Validates one `self` arg and dispatches callback-based game-list reset.
   */
  int cfunc_CDiscoveryServiceResetL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CDiscoveryServiceDestroyL`.
   */
  int cfunc_CDiscoveryServiceDestroy(lua_State* luaContext);

  /**
   * Publishes Lua binder metadata for `CDiscoveryService:Destroy()`.
   */
  CScrLuaInitForm* func_CDiscoveryServiceDestroy_LuaFuncDef();

  /**
   * Validates one `self` arg, resolves optional object, and destroys it.
   */
  int cfunc_CDiscoveryServiceDestroyL(LuaPlus::LuaState* state);

  CScrLuaInitForm* register_CDiscoveryServiceGetGameCount_LuaFuncDef();

  CScrLuaInitForm* register_CDiscoveryServiceReset_LuaFuncDef();

  CScrLuaInitForm* register_CDiscoveryServiceDestroy_LuaFuncDef();
} // namespace moho
