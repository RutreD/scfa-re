// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstdint>

#include "legacy/containers/Vector.h"
#include "moho/command/ICommandSink.h"
#include "moho/render/camera/GeomCamera3.h"
#include "platform/Platform.h"
#include "SSyncFilter.h"

namespace moho
{
  class CClientManagerImpl;
  class Sim;
  class CD3DPrimBatcher;
  class ISaveRequest;
  struct SSyncData;

  /**
   * Base simulation-thread interface.
   *
   * from CSimDriver vtable.
   */
  class ISTIDriver
  {
  public:
    /**
     * Initializes one simulation-driver base interface object.
     */
    ISTIDriver();

    virtual ~ISTIDriver();

    virtual void DisconnectClients() = 0;

    virtual void ShutDown() = 0;

    virtual CClientManagerImpl* GetClientManager() = 0;

    virtual void NoOp() = 0;

    /**
     * Main dispatch tick: save handling, mode transitions, and sim stepping.
     */
    virtual void Dispatch() = 0;

    virtual void IncrementOutstandingRequests() = 0;

    virtual void DecrementOutstandingRequestsAndSignal() = 0;

    virtual bool HasSyncData() = 0;

    virtual void GetSyncData(SSyncData*& outSyncData) = 0;

    virtual HANDLE GetSyncDataAvailableEvent() = 0;

    virtual double GetSimSpeed() = 0;

    virtual void SetArmyIndex(int armyIndex) = 0;

    virtual void SetGeomCams(const fa::vector<GeomCamera3>& geoCams) = 0;

    virtual void SetSyncFilterMaskA(const SSyncFilterMaskBlock& block) = 0;

    virtual void SetSyncFilterMaskB(const SSyncFilterMaskBlock& block) = 0;

    virtual void SetSyncFilterOptionFlag(bool value) = 0;

    virtual void RequestPause(std::int32_t* outCommandCookie = nullptr) = 0;

    virtual void Resume(std::int32_t* outCommandCookie = nullptr) = 0;

    virtual CmdId SingleStep() = 0;

    virtual CmdId CreateUnit(uint32_t armyIndex, const RResId& id, const SCoordsVec2& pos, float heading) = 0;

    virtual CmdId CreateProp(const char* id, const moho::math::Vector3f& loc) = 0;

    virtual CmdId DestroyEntity(EntId entityId) = 0;

    virtual CmdId WarpEntity(EntId entityId, const VTransform& transform) = 0;

    virtual CmdId ProcessInfoPair(EntId entityId, scfa::StrArg key, scfa::StrArg val) = 0;

    virtual CmdId
    IssueCommand(const BVSet<EntId, EntIdUniverse>& entities, const SSTICommandIssueData& data, bool clear) = 0;

    virtual CmdId
    IssueFactoryCommand(const BVSet<EntId, EntIdUniverse>& entities, const SSTICommandIssueData& data, bool clear) = 0;

    virtual CmdId IncreaseCommandCount(CmdId id, int count) = 0;

    /**
     * Returns the resulting command cookie (modeled here as a by-value CmdId).
     */
    virtual CmdId DecreaseCommandCount(CmdId id, int count) = 0;

    virtual CmdId SetCommandTarget(CmdId id, const SSTITarget& target) = 0;

    virtual CmdId SetCommandType(CmdId id, EUnitCommandType type) = 0;

    virtual CmdId SetCommandCells(
      CmdId id,
      const scfa::core::FastVector<SOCellPos>& cells,
      const moho::math::Vector3<float>& target
    ) = 0;

    virtual CmdId RemoveCommandFromUnitQueue(CmdId id, EntId unitId) = 0;

    virtual CmdId ExecuteLuaInSim(const char* lua, const LuaPlus::LuaObject& args) = 0;

    virtual CmdId
    LuaSimCallback(const char* fnName, const LuaPlus::LuaObject& args, const BVSet<EntId, EntIdUniverse>& entities) = 0;

    virtual CmdId ExecuteDebugCommand(
      const char* command,
      const moho::math::Vector3<float>& worldPos,
      uint32_t focusArmy,
      const BVSet<EntId, EntIdUniverse>& entities
    ) = 0;

    virtual Sim* ProcessEvents() = 0;

    virtual void ReleaseInterlockRef() = 0;

    virtual void RequestSaveGame(ISaveRequest* request) = 0;

    virtual void
    DrawNetworkStats(CD3DPrimBatcher* batcher, float anchorX, float anchorY, float scaleX, float scaleY) = 0;

    /**
     * Added in our engine implementation: the newest cookie (what `IssueCommand` and the others return) whose command
     * the data of `beat` holds. A lockstep driver's cookie is the beat itself.
     */
    [[nodiscard]] virtual CmdId TakenCookie(
      const std::int32_t beat
    )
    {
      return static_cast<CmdId>(beat);
    }
  };
} // namespace moho
