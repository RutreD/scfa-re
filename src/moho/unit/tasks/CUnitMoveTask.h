// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "moho/core/TypePool.h"
#include <cstddef>
#include <cstdint>

#include "moho/misc/Listener.h"
#include "moho/misc/WeakPtr.h"
#include "moho/path/SNavGoal.h"
#include "moho/task/CCommandTask.h"
#include "moho/unit/Broadcaster.h"
#include "moho/unit/ECommandEvent.h"

namespace scfa
{
  class ReadArchive;
  class RRef;
  class RType;
  class WriteArchive;
} // namespace scfa

namespace moho
{
  class CUnitCommand;
  enum class EUnitCommandType : std::int32_t;
  enum EAiNavigatorEvent : std::int32_t;
  enum EFormationdStatus : std::int32_t;
  struct SOCellPos;

  class CUnitMoveTask :
    public CCommandTask,
    public Listener<EAiNavigatorEvent>,
    public Listener<EFormationdStatus>,
    public Listener<ECommandEvent>
  {
  public:
    SCFA_TYPE_POOLED(
      CUnitMoveTask
    ) // Added in our engine implementation (sim_TypePools): its own dense pool

    static scfa::RType* sType;

    /**
     * Deserializes move-task runtime state (base command-task lane, dispatch
     * command pointer, move goal, command weak-link lane, and state flags).
     */
    void MemberDeserialize(scfa::ReadArchive* archive);

    /**
     * Serializes move-task runtime state (base command-task lane, dispatch
     * command pointer, move goal, command weak-link lane, and state flags).
     */
    void MemberSerialize(scfa::WriteArchive* archive) const;

    /**
     * Initializes one detached move-task with self-linked listener nodes and
     * empty dispatch/goal/command lanes.
     */
    CUnitMoveTask();

    /**
     * Initializes move-task dispatch state, links navigator-listener lane, and
     * seeds one initial movement goal from command/target context.
     */
    CUnitMoveTask(
      CCommandTask* dispatchTask,
      const SNavGoal& moveGoal,
      std::uint8_t requiresTransportCategoryCheck,
      CUnitCommand* sourceCommand,
      std::uint8_t moveVariant
    );

    /**
     * Complete-object destructor. Detaches all three intrusive listener lanes (command-event, formation-status,
     * navigator), splices the ferry-transport weak link and the command weak reference out of their owner chains.
     */
    ~CUnitMoveTask() override;

    /**
     * Returns true when the unit is in a single-command lane suitable for
     * dynamic target-position move-goal derivation.
     */
    [[nodiscard]] bool ShouldUseCurrentCommandTargetPosition() const;

    /**
     * Issues a follow-up call-transport task once for the owning unit when ferry-assigned transport context is valid,
     * and unlinks the navigator listener lane before dispatching.
     */
    int Execute() override;

    /**
     * Applies navigator-event result transitions, clears instant-command lane,
     * and resumes owner-thread execution immediately.
     */
    void OnEvent(EAiNavigatorEvent event) override;

    /**
     * Intentional no-op; `CUnitMoveTask` does not react to formation-status
     * events (unlike sibling command tasks such as `CUnitPatrolTask`).
     */
    void OnEvent(EFormationdStatus event) override;

    /**
     * Rebuilds `mMoveGoal` from the bound command whenever this task is not itself a ferry-transport move variant
     * (`mMoveVariant == 0`), the unit still has a navigator, and the command weak reference still resolves.
     */
    void OnEvent(ECommandEvent event) override;

  public:
    WeakPtr<CUnitCommand> mCommandRef;
    CCommandTask* mDispatchTask;
    SNavGoal mMoveGoal;
    std::uint8_t mNextCmdIsInstant;
    std::uint8_t mRequiresTransportCategoryCheck;
    std::uint8_t mIsOccupying;
    std::uint8_t mTransportDispatchIssued;
    std::uint8_t mMoveVariant;
    std::uint8_t mHasPreparedDynamicGoal;
  };

  /**
   * Returns whether one unit command type is treated as an instant command lane
   * by move-task teardown/relink logic.
   */
  [[nodiscard]] bool CommandIsInstant(EUnitCommandType commandType) noexcept;

  /**
   * Sets one navigator goal for `dispatchTask->mUnit`, then allocates and
   * constructs one `CUnitMoveTask` when navigator state is available.
   * Added in our engine implementation: false when a script ended the order, which deletes the task that asked too.
   */
  [[nodiscard]] bool NewMoveTask(
    const SNavGoal& goal,
    CCommandTask* dispatchTask,
    std::uint8_t requiresTransportCategoryCheck,
    CUnitCommand* sourceCommand,
    std::uint8_t moveVariant
  );

} // namespace moho

namespace scfa
{

} // namespace scfa
