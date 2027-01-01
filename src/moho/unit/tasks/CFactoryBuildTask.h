// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "moho/core/TypePool.h"
#include <cstddef>
#include <cstdint>

#include "moho/misc/WeakPtr.h"
#include "moho/task/CCommandTask.h"
#include "moho/unit/tasks/CBuildTaskHelper.h"

namespace scfa
{
  class ReadArchive;
  class WriteArchive;
} // namespace scfa

namespace moho
{
  class CUnitCommand;
  class Entity;
  struct RUnitBlueprint;
  class Unit;

  /**
   * Source hint: c:\work\rts\main\code\src\sim\AiUnitBuild.cpp
   *
   * Factory build task: drives factory-style unit construction from a command
   * queue dispatch, tracking blueprint, build helper, rally point, and originating
   * command state.
   */
  class CFactoryBuildTask : public CCommandTask
  {
  public:
    SCFA_TYPE_POOLED(
      CFactoryBuildTask
    ) // Added in our engine implementation (sim_TypePools): its own dense pool

    /**
     * Initializes one detached factory-build task with empty dispatch, blueprint,
     * helper, rally-point, and command lanes.
     */
    CFactoryBuildTask();

    /**
     * Initializes one dispatch-bound factory build task, linking blueprint,
     * rally point unit weak pointer, and originating command weak pointer.
     */
    CFactoryBuildTask(
      CCommandTask* dispatchTask,
      const RUnitBlueprint* blueprint,
      CUnitCommand* command,
      Unit* rallyPointUnit
    );

    ~CFactoryBuildTask() override;

    /**
     * Drives the factory build task state machine: spawns target unit,
     * links build focus, and advances helper work-progress.
     */
    int Execute() override;

    /**
     * Added in our engine implementation: the part of the step that sets the factory to its new unit;
     * returns the frames to wait, 0 to go on in the same step.
     */
    [[nodiscard]] int BeginBuild(Unit& newUnit);

    /**
     * Deserializes the factory-build task lanes in binary order: command-task base, dispatch pointer, blueprint
     * pointer, helper, rally unit, counters, and command weak lane.
     */
    void MemberDeserialize(scfa::ReadArchive* archive);

    /**
     * Serializes the factory-build task lanes in binary order: command-task base, dispatch pointer, blueprint pointer,
     * helper, rally unit, counters, and command weak lane.
     */
    void MemberSerialize(scfa::WriteArchive* archive) const;

    /**
     * Allocates one `CFactoryBuildTask` and runs dispatch-bound construction.
     */
    [[nodiscard]] static CFactoryBuildTask*
    Create(CCommandTask* dispatchTask, const RUnitBlueprint* blueprint, CUnitCommand* command, Unit* rallyPointUnit);

  public:
    CBuildTaskHelper mBuildHelper;
    std::int32_t mBuildCount;
    bool mHasCommand;
    WeakPtr<CUnitCommand> mCommand;
    CCommandTask* mDispatch; // the task that started this one: a dispatch, or the guard task of an assisting unit
    const RUnitBlueprint* mBlueprint;
    WeakPtr<Unit> mRallyPointUnit;
  };

  /**
   * Added in our engine implementation: the last unit of the chain `unit` assists, or the last new one when the chain
   * leads back to a unit already in it.
   */
  [[nodiscard]] Unit* LastGuardedUnit(Unit* unit);

  /**
   * Added in our engine implementation: whether the chain that `unit` assists has `other` in it, or `unit` is `other`.
   */
  [[nodiscard]] bool AssistChainReaches(Unit* unit, const Unit* other);
} // namespace moho
