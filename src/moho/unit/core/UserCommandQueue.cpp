// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/unit/core/UserUnitPrivate.h"
#include "moho/ui/UserWaypointFollowers.h"

namespace
{

  /**
   * Removes this command's issue-helper entry from the active session's command-issue map, if present. Real
   * `fa::map<CmdId, UserCommandIssueHelper*>::erase(const key_type&)` call on `CommandManager::mCommands`.
   */
  void DiscardActiveSessionCommandIssueHelper(
    const UserCommandIssueHelper& helper
  ) noexcept
  {
    CWldSession* const session = WLD_GetActiveSession();
    if (session == nullptr || session->mCommandManager == nullptr) {
      return;
    }

    session->mCommandManager->mCommands.erase(static_cast<CmdId>(helper.mConstantData.cmd));
  }

  /**
   * Changed in our engine implementation (server mode): lockstep never frees a helper before its issue beat, so a
   * pending queue edit may hold its raw helper.
   */
  void ForgetPendingQueueEditsOfHelper(
    UserCommandIssueHelper& helper
  ) noexcept
  {
    fa::deque<UserCommandIssueLocalEvent>& events = helper.mLocalQueue;
    for (std::size_t index = 0; index != events.size(); ++index) {
      const UserCommandIssueLocalEvent& event = events[index];
      if (event.mType != ECommandIssueEvent::SelectUnit && event.mType != ECommandIssueEvent::DeselectUnit) {
        continue;
      }

      // `WeakSet` iteration skips units that are already dead.
      for (UserUnit* const unit : event.mUnits) {
        moho::ForgetHelperInQueueEdits(unit->GetCommandQueue(), helper);
        moho::ForgetHelperInQueueEdits(unit->GetFactoryCommandQueue(), helper);
      }
    }
  }
} // namespace

namespace moho
{
  /**
   * Changed in our engine implementation (server mode): clears `mHelper` on every pending edit of `queue` that names
   * `helper`, then marks the resolved links dirty.
   */
  void ForgetHelperInQueueEdits(
    UserCommandQueue* const queue,
    const UserCommandIssueHelper& helper
  ) noexcept
  {
    if (queue == nullptr) {
      return;
    }

    bool changed = false;
    for (UserManagerHelperEntry& pending : queue->issueQueue) {
      if (pending.mHelper == &helper) {
        pending.mHelper = nullptr;
        changed = true;
      }
    }

    if (changed) {
      queue->resolvedLinksDirty = 1u;
      queue->resolvedLinks.ResetStorageToInline();
    }
  }

  /**
   * Returns the active user-command queue length (element count) by rebuilding and resolving the current queue vector,
   * then computing `(end - begin)`.
   */
  [[nodiscard]] std::int32_t GetUserUnitManagerQueueSize(
    UserCommandQueue* const managerPtr
  ) noexcept
  {
    const scfa::fastvector_n<WeakPtr<UserCommandIssueHelper>, 2>* const queueVector =
      RebuildAndGetUserUnitManagerQueue(managerPtr);
    return static_cast<std::int32_t>(queueVector->size());
  }
} // namespace moho

namespace
{

  /**
   * Rebuilds one cached command-issue cursor entity weak-set when dirty: seeds from stored cursor entity-id lanes, then
   * replays queued issue events (`type 0` merge, `type 3` erase) into the cache and returns that set.
   */
  [[nodiscard]] WeakSet<UserUnit>* GetEntitiesUnderCursor(
    UserCommandIssueHelper& helper
  ) noexcept
  {
    if (helper.mVariableDataDirty != 0u) {
      helper.mVariableDataDirty = 0u;
      helper.mCursorEntitySet.Clear();

      // Every stored id, found or not, goes through `Add`; a miss, or an entity that is no unit, adds a dead
      // entry the next walk drops.
      for (const EntId entityId : helper.mVariableData.mEntIds) {
        UserEntity* const entity = FindSessionEntityById(WLD_GetActiveSession(), static_cast<std::int32_t>(entityId));
        (void)helper.mCursorEntitySet.Add(entity != nullptr ? entity->IsUserUnit() : nullptr);
      }

      fa::deque<UserCommandIssueLocalEvent>& events = helper.mLocalQueue;
      for (std::size_t index = 0; index != events.size(); ++index) {
        UserCommandIssueLocalEvent& event = events[index];
        if (event.mType == ECommandIssueEvent::DeselectUnit) {
          for (UserUnit* const unit : event.mUnits) {
            (void)helper.mCursorEntitySet.Remove(unit);
          }
        } else if (event.mType == ECommandIssueEvent::SelectUnit) {
          helper.mCursorEntitySet.Add(event.mUnits.begin(), event.mUnits.end());
        }
      }
    }

    return &helper.mCursorEntitySet;
  }
} // namespace

namespace moho
{

  /**
   * Records one pending Add edit for `manager` ({cmdId, Add, helper, index}), enqueues the helper's select-unit update
   * event against the manager's owner unit, and marks the resolved links dirty.
   */
  void UserUnitManagerAdd(
    UserCommandQueue* const manager,
    UserCommandIssueHelper* const helper,
    const CmdId cmdId,
    const CmdId index
  )
  {
    manager->issueQueue.push_back(UserManagerHelperEntry(cmdId, EUserQueueEdit::Add, helper, index));

    QueueCommandIssueSelectUnitEvent(helper, cmdId, manager->ownerUnit);

    manager->resolvedLinksDirty = 1u;
    manager->resolvedLinks.ResetStorageToInline();
  }

  /**
   * Clears one user-unit command-issue queue and pushes a Reset edit {commandType, Reset, null, -1}, marks the
   * resolved-link range dirty, and restores it to inline storage.
   */
  void ResetUserUnitManagerState(
    UserCommandQueue* const managerPtr,
    const std::int32_t commandType
  )
  {
    if (managerPtr == nullptr) {
      return;
    }

    auto& manager = *managerPtr;
    manager.issueQueue.clear();
    manager.issueQueue.push_back(UserManagerHelperEntry(commandType, EUserQueueEdit::Reset, nullptr, -1));

    manager.resolvedLinksDirty = 1u;
    manager.resolvedLinks.ResetStorageToInline();
  }

  /**
   * the declaration in UserUnit.h.
   */
  void RecordUnitManagerCommandHelperRemoval(
    UserCommandIssueHelper* const helper,
    UserCommandQueue* const manager,
    const std::int32_t tag
  ) noexcept
  {
    WAYPOINT_OnOrdered(*manager->ownerUnit); // Added in our engine implementation (ui_EngineersFollowWaypoint)
    manager->issueQueue.push_back(UserManagerHelperEntry(tag, EUserQueueEdit::Remove, helper, -1));

    QueueCommandIssueDeselectUnitEvent(helper, static_cast<CmdId>(tag), manager->ownerUnit);

    manager->resolvedLinksDirty = 1u;
    manager->resolvedLinks.ResetStorageToInline();
  }

  /**
   * See the declaration in CommandIssueHelper.h.
   */
  UserCommandIssueLocalEvent::UserCommandIssueLocalEvent(
    const CmdId cmdId,
    const ECommandIssueEvent type
  )
    : mCmdId(cmdId)
    , mType(type)
    , mUnits()
    , mCount(0)
    , mTarget()
    , mCells()
  {}

  /**
   * Copies command constant data, initializes variable command payload
   * state and local queue lanes, and creates an empty cursor weak-set.
   */
  UserCommandIssueHelper::UserCommandIssueHelper(
    const SSTICommandConstantData& constantData,
    const std::uint8_t deleteWhenDue,
    const std::int32_t dueSeqNo
  )
    : WeakObject()
    , mConstantData(constantData)
    , mVariableData()
    , mDeleteWhenDue(deleteWhenDue)
    , mVariableDataDirty(1u)
    , mDueSeqNo(dueSeqNo)
    , mLocalQueue{}
    , mCursorEntitySet()
  {}

  /**
   * Retires this helper once its due sequence is reached, otherwise drains
   * due local command-issue events and marks variable data dirty.
   */
  void UserCommandIssueHelper::AdvanceLocalEventsToBeat(
    const std::int32_t beat
  ) noexcept
  {
    const auto dueDelta =
      static_cast<std::int32_t>(static_cast<std::uint32_t>(mDueSeqNo) - static_cast<std::uint32_t>(beat));
    if (mDeleteWhenDue != 0u && dueDelta <= 0) {
      this->~UserCommandIssueHelper();
      ::operator delete(this);
      return;
    }

    // Every edit the sim has now confirmed is dropped from the front.
    while (!mLocalQueue.empty()) {
      const auto eventDelta = static_cast<std::int32_t>(
        static_cast<std::uint32_t>(mLocalQueue.front().mCmdId) - static_cast<std::uint32_t>(beat)
      );
      if (eventDelta > 0) {
        break;
      }

      mLocalQueue.pop_front();
      mVariableDataDirty = 1u;
    }
  }

  /**
   * Removes this helper's command-id entry from the active session command map, releases cursor/entity weak-set storage
   * and local queued issue events, and then relies on typed command payload members for teardown.
   */
  UserCommandIssueHelper::~UserCommandIssueHelper() noexcept
  {
    if (mFollowed != 0u) { // Added in our engine implementation (ui_EngineersFollowWaypoint)
      WAYPOINT_OnOrderGone(mConstantData.cmd);
    }
    DiscardActiveSessionCommandIssueHelper(*this);
    ForgetPendingQueueEditsOfHelper(*this);
    // `mCursorEntitySet`, then `mLocalQueue`, are destroyed as members, and the
    // `WeakObject` base drops the weak references last.
  }

  UserCommandIssueHelper* FindCommandIssueHelperInSession(
    CWldSession* const session,
    const CmdId commandId
  ) noexcept
  {
    return FindSessionCommandIssueHelperById(session, commandId);
  }

  EUnitCommandType ResolveCommandIssueHelperCommandType(
    const UserCommandIssueHelper& helper
  ) noexcept
  {
    return ResolveHelperCommandType(helper);
  }

  WeakSet<UserUnit>* ResolveCommandIssueCursorEntities(
    UserCommandIssueHelper& helper
  ) noexcept
  {
    return GetEntitiesUnderCursor(helper);
  }

  /**
   * Rebuilds/resolves one user-unit command queue and returns whether it
   * currently contains the supplied command-issue helper.
   */
  scfa::fastvector_n<WeakPtr<UserCommandIssueHelper>, 2>* GetUserUnitManagerQueueLinks(
    UserCommandQueue* const manager
  ) noexcept
  {
    return RebuildAndGetUserUnitManagerQueue(manager);
  }

  bool UserUnitManagerContainsCommandIssueHelper(
    UserCommandQueue* const manager,
    const UserCommandIssueHelper* const helper
  ) noexcept
  {
    if (manager == nullptr || helper == nullptr) {
      return false;
    }

    const scfa::fastvector_n<WeakPtr<UserCommandIssueHelper>, 2>* const queueVector =
      RebuildAndGetUserUnitManagerQueue(manager);
    if (queueVector == nullptr) {
      return false;
    }

    const auto* const helperView = helper;
    for (const WeakPtr<UserCommandIssueHelper>& link : *queueVector) {
      if (link.GetObjectPtr() == helperView) {
        return true;
      }
    }

    return false;
  }

  /**
   * the doc comment on the declaration in UserUnit.h.
   */
  UserCommandIssueHelper* GetUserUnitManagerLastQueuedHelper(
    UserCommandQueue* const manager
  ) noexcept
  {
    if (manager == nullptr) {
      return nullptr;
    }

    return GetLastQueuedUserCommandHelper(manager);
  }

  UserCommandIssueHelper* FindColocatedQueuedBuildOrderInManager(
    UserCommandQueue* const manager,
    const moho::math::Vector3f& dragPosition,
    const REntityBlueprint* const candidateBlueprint
  ) noexcept
  {
    scfa::fastvector_n<WeakPtr<UserCommandIssueHelper>, 2>* const queueVector =
      RebuildAndGetUserUnitManagerQueue(manager);
    if (queueVector == nullptr || queueVector->empty() || candidateBlueprint == nullptr) {
      return nullptr;
    }

    const SOCellPos dragCell = candidateBlueprint->mFootprint.ToCellPos(dragPosition);

    for (const WeakPtr<UserCommandIssueHelper>& link : *queueVector) {
      UserCommandIssueHelper* const entryHelper = link.GetObjectPtr();
      if (entryHelper == nullptr) {
        continue;
      }

      auto* const queuedHelper = entryHelper;
      if (queuedHelper->mConstantData.blueprint != candidateBlueprint) {
        continue;
      }

      const moho::math::Vector3f anchor = ResolveCommandGraphAnchorWorldPosition(*queuedHelper);
      if (candidateBlueprint->mFootprint.ToCellPos(anchor) == dragCell) {
        return queuedHelper;
      }
    }

    return nullptr;
  }

  UserCommandIssueHelper* GetUserUnitManagerQueueTailHelperRaw(
    UserCommandQueue* const manager
  ) noexcept
  {
    scfa::fastvector_n<WeakPtr<UserCommandIssueHelper>, 2>* const queueVector =
      RebuildAndGetUserUnitManagerQueue(manager);
    if (queueVector == nullptr || queueVector->empty()) {
      return nullptr;
    }

    return queueVector->back().GetObjectPtr();
  }

  bool UserUnitManagerQueueHasUniformCommandType(
    UserCommandQueue* const manager,
    const EUnitCommandType commandType
  ) noexcept
  {
    scfa::fastvector_n<WeakPtr<UserCommandIssueHelper>, 2>* const queueVector =
      RebuildAndGetUserUnitManagerQueue(manager);
    if (queueVector == nullptr) {
      return true;
    }

    for (const WeakPtr<UserCommandIssueHelper>& link : *queueVector) {
      // Skips a link whose command was released (server mode can drop one a queue
      // still names), as AddCommandQueueToCommandGraph does.
      UserCommandIssueHelper* const helper = link.GetObjectPtr();
      if (helper == nullptr) {
        continue;
      }

      if (ResolveHelperCommandType(*helper) != commandType) {
        return false;
      }
    }

    return true;
  }

  void RestartQueuedCommandsFromHelper(
    UserCommandQueue* const manager,
    UserCommandIssueHelper* const helper,
    const EUnitCommandType matchCommandType,
    const EUnitCommandType restartCommandType
  ) noexcept
  {
    scfa::fastvector_n<WeakPtr<UserCommandIssueHelper>, 2>* const queueVector =
      RebuildAndGetUserUnitManagerQueue(manager);
    if (queueVector == nullptr) {
      return;
    }

    bool foundHelper = false;
    for (const WeakPtr<UserCommandIssueHelper>& link : *queueVector) {
      UserCommandIssueHelper* const entryHelper = link.GetObjectPtr();
      if (entryHelper == nullptr) {
        continue;
      }

      if (entryHelper == helper) {
        foundHelper = true;
      }
      if (!foundHelper || ResolveHelperCommandType(*entryHelper) != matchCommandType) {
        continue;
      }

      auto& queuedHelper = *entryHelper;
      CmdId newCmdId = queuedHelper.mConstantData.cmd;
      if (ISTIDriver* const simDriver = WLD_GetDriver(); simDriver != nullptr) {
        newCmdId = simDriver->SetCommandType(newCmdId, restartCommandType);
      }
      ReissueCommandIssueEntryAsType(queuedHelper, newCmdId, restartCommandType);
    }
  }
} // namespace moho

/**
 * See the declaration in UserCommandQueue.h.
 */
UserCommandQueue::UserCommandQueue(
  UserUnit* const owner
)
  : ownerUnit(owner)
  , primaryLinks()
  , issueQueue()
  , resolvedLinks()
  , resolvedLinksDirty(0u)
{}
