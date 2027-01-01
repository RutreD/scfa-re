// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

#include "moho/misc/WeakPtr.h"
#include "moho/path/SNavGoal.h"
#include "moho/task/CCommandTask.h"

namespace scfa
{
  class ReadArchive;
  class RRef;
  class RType;
  class WriteArchive;
} // namespace scfa

namespace moho
{
  class IAiCommandDispatchImpl;
  class Unit;

  /**
   * Runtime owner for wait-for-ferry task command lanes.
   */
  class CUnitWaitForFerryTask : public CCommandTask
  {
  public:
    /**
     * `CUnitWaitForFerryTaskTypeInfo::NewRef` and its `CtrRef` sibling: dispatch lane, ferry link and the whole move
     * goal cleared to zero. Default-constructs one task for the reflection factory.
     */
    CUnitWaitForFerryTask();
    static scfa::RType* sType;

    /**
     * Initializes one wait-for-ferry task lane from dispatch context, stores ferry weak-link ownership, copies
     * navigation goal payload, and primes unit focus/state for ferry assignment.
     */
    CUnitWaitForFerryTask(Unit* ferryUnit, IAiCommandDispatchImpl* dispatch, const SNavGoal& moveGoal);

    /**
     * Clears owner weak-link assignments for ferry/focus lanes, frees pending
     * occupancy-grid reservation, and drops the wait-for-ferry state bit.
     */
    ~CUnitWaitForFerryTask() override;

    /**
     * Per-tick state machine for the wait-for-ferry command lane. Validates the target ferry beacon (alive,
     * non-sentinel), then dispatches by `mTaskState`:.
     */
    int Execute() override;

    /**
     * Allocates one wait-for-ferry task object and forwards constructor arguments into in-place construction. Returns
     * nothing: a script of the constructor can end the order, which deletes the new task at once.
     */
    static void Create(IAiCommandDispatchImpl* dispatch, const SNavGoal& moveGoal, Unit* ferryUnit);

    /**
     * Writes wait-for-ferry task state to an archive in binary lane order: 1. base `CCommandTask` subobject (by
     * reflected type). 2. raw `CCommandTask* mDispatch` as `unowned` tracked-pointer. 3.
     */
    void MemberSerialize(scfa::WriteArchive* archive) const;

    /**
     * Loads wait-for-ferry task state from an archive in binary lane order: 1. base `CCommandTask` subobject (by
     * reflected type). 2. raw `CCommandTask* mDispatch` as `unowned` tracked-pointer via 3.
     */
    void MemberDeserialize(scfa::ReadArchive* archive);

  public:
    IAiCommandDispatchImpl* mDispatch;
    WeakPtr<Unit> mFerryUnit;
    SNavGoal mMoveGoal;
  };
} // namespace moho

namespace scfa
{

} // namespace scfa
