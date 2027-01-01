// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/task/CTask.h"
#include "moho/task/CTaskThread.h"

#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <limits>
#include <string>
#include <vector>

namespace
{
  class AttachmentTask final : public moho::CTask
  {
  public:
    explicit AttachmentTask(
      moho::CTaskStage& stage
    )
      : CTask(new moho::CTaskThread(&stage), false)
    {}

    int Execute() override
    {
      if (++calls > 8) {
        ADD_FAILURE() << "Stage keeps retrying without progress";
        return 1; // keep a regression from spinning for billions of visits
      }
      if (parent && !parent->advanced) {
        return -4;
      }
      advanced = true;
      return 1;
    }

    const AttachmentTask* parent = nullptr;
    bool advanced = false;
    int calls = 0;
  };

  class CountingTask final : public moho::CTask
  {
  public:
    explicit CountingTask(
      moho::CTaskThread* const thread
    )
      : CTask(thread, false)
    {}

    int Execute() override
    {
      ++calls;
      return 1;
    }

    int calls = 0;
  };

  /**
   * Its step makes the task below it drop everything above, itself included, as a killed builder's command does.
   */
  class SelfInterruptingTask final : public moho::CTask
  {
  public:
    SelfInterruptingTask(
      CountingTask& below,
      const int answer,
      const bool deleted = true
    )
      : CTask(below.mOwnerThread, deleted)
      , mBelow(below)
      , mAnswer(answer)
    {}

    int Execute() override
    {
      const int answer = mAnswer;
      mBelow.TaskInterruptSubtasks();
      return answer;
    }

  private:
    CountingTask& mBelow;
    int mAnswer;
  };

#if SCFA_ARCH_64BIT
  /**
   * Notes each run in a shared list, asks to sleep when told to, and can wake another task while it runs.
   */
  class SleepyTask final : public moho::CTask
  {
  public:
    SleepyTask(
      moho::CTaskStage& stage,
      std::string& log,
      const char name
    )
      : CTask(new moho::CTaskThread(&stage), false)
      , runs(log)
      , letter(name)
    {}

    int Execute() override
    {
      runs += letter;
      if (wakes != nullptr) {
        moho::TaskSleepWake(wakes->mOwnerThread);
        wakes = nullptr;
      }
      if (idle) {
        moho::TaskSleepRequest(mOwnerThread);
      }
      return 1;
    }

    std::string& runs;
    char letter;
    bool idle = false;
    SleepyTask* wakes = nullptr;
  };

  /**
   * Notes each run, then waits as many frames as told, and can end another thread of its stage while it runs.
   */
  class WaitingTask final : public moho::CTask
  {
  public:
    WaitingTask(
      moho::CTaskStage& stage,
      std::string& log,
      const char name,
      const int frames
    )
      : CTask(new moho::CTaskThread(&stage), true)
      , runs(log)
      , letter(name)
      , wait(frames)
    {}

    int Execute() override
    {
      runs += letter;
      const void* const notes[] = {this, &runs};
      moho::TaskWalkNote(notes);
      if (ends != nullptr) {
        delete ends->mOwnerThread;
        ends = nullptr;
      }
      return wait;
    }

    std::string& runs;
    char letter;
    int wait;
    WaitingTask* ends = nullptr;
  };

  /**
   * Walks a stage of its own, as a unit's attacker does.
   */
  class OwnStageTask final : public moho::CTask
  {
  public:
    explicit OwnStageTask(
      moho::CTaskStage& stage
    )
      : CTask(new moho::CTaskThread(&stage), true)
    {}
    ~OwnStageTask() override
    {
      own.Teardown();
    }

    int Execute() override
    {
      std::vector<const void*> notes{&own, nullptr};
      for (std::size_t line = 0; many && line < 13u; ++line) {
        notes.push_back(lines.data() + line * 64u);
      }
      moho::TaskWalkNote(notes);
      own.UserFrame();
      return 1;
    }

    moho::CTaskStage own;
    bool many = false; // notes more than two addresses, as a weapon does, and more than a thread keeps
    std::array<char, 64u * 13u> lines{};
  };

  /**
   * The runs of many small stages inside one walk, with waits of all lengths and threads that end others.
   */
  std::string RunsOfSmallStages()
  {
    moho::CTaskStage stage;
    std::string runs;
    std::vector<OwnStageTask*> owners;
    std::vector<WaitingTask*> tasks;
    for (int i = 0; i < 20; ++i) {
      owners.push_back(new OwnStageTask(stage));
      owners.back()->many = i % 3 == 0;
      for (int k = 0; k < 3; ++k) {
        const char name = static_cast<char>('!' + i * 3 + k);
        // In every fourth stage all tasks wait, so some of its walks visit nobody.
        const int wait = k == 0 && i % 4 != 0 ? 1 : 2 + (i * 7 + k * 5) % 23;
        tasks.push_back(new WaitingTask(owners.back()->own, runs, name, wait));
      }
    }
    for (int walk = 0; walk < 60; ++walk) {
      if (walk == 5) {
        tasks[0]->ends = tasks[1];  // of its own stage
        tasks[30]->ends = tasks[3]; // of a stage behind or ahead
        tasks[33]->ends = tasks[57];
      } else if (walk == 9) {
        tasks[45]->wait = 40;
      }
      stage.UserFrame();
      runs += '\n';
    }
    stage.Teardown();
    return runs;
  }
#endif
} // namespace

TEST(
  TaskStage,
  FinishedTaskDeletedInItsOwnStepLeavesTheOneBelowRunning
)
{
  moho::CTaskStage stage;
  CountingTask below(new moho::CTaskThread(&stage));
  new SelfInterruptingTask(below, -1);

  stage.UserFrame();

  EXPECT_EQ(below.mOwnerThread->mTaskTop, &below);
  EXPECT_EQ(below.calls, 1);
  stage.Teardown();
}

TEST(
  TaskStage,
  FinishedTaskInterruptedInItsOwnStepLeavesTheOneBelowRunning
)
{
  moho::CTaskStage stage;
  CountingTask below(new moho::CTaskThread(&stage));
  SelfInterruptingTask kept(below, -1, false);

  stage.UserFrame();

  EXPECT_EQ(kept.mOwnerThread, nullptr);
  EXPECT_EQ(below.mOwnerThread->mTaskTop, &below);
  EXPECT_EQ(below.calls, 1);
  stage.Teardown();
}

TEST(
  TaskStage,
  WaitingTaskDeletedInItsOwnStepLetsTheOneBelowRunNextFrame
)
{
  moho::CTaskStage stage;
  CountingTask below(new moho::CTaskThread(&stage));
  new SelfInterruptingTask(below, 1);

  stage.UserFrame();
  EXPECT_EQ(below.calls, 0);
  stage.UserFrame();

  EXPECT_EQ(below.calls, 1);
  stage.Teardown();
}

TEST(
  TaskStage,
  ChildFollowsParentInSameWalk
)
{
  moho::CTaskStage stage;
  AttachmentTask child(stage), parent(stage), root(stage);
  child.parent = &parent;
  parent.parent = &root;

  stage.UserFrame();

  EXPECT_TRUE(child.advanced);
  EXPECT_EQ(child.calls, 3);
  EXPECT_EQ(parent.calls, 2);
  EXPECT_EQ(root.calls, 1);
  stage.Teardown();
}

#if SCFA_ARCH_64BIT
TEST(
  TaskStage,
  WokenParentRejoinsBeforeChildRetry
)
{
  moho::CTaskStage stage;
  AttachmentTask child(stage), parent(stage);
  child.parent = &parent;
  parent.mOwnerThread->mPendingFrames = 1;
  stage.SleepTimed(parent.mOwnerThread);
  stage.Wake(parent.mOwnerThread);

  stage.UserFrame();

  EXPECT_TRUE(child.advanced);
  EXPECT_EQ(child.calls, 2);
  EXPECT_EQ(parent.calls, 1);
  stage.Teardown();
}
#endif

#if SCFA_ARCH_64BIT
/**
 * What sim_TaskSleep's users (land navigators, steering) rely on: an idle task is left out until it is woken, and then
 * runs where it would have run had it never left.
 */
TEST(
  TaskStage,
  SleepingTaskRunsAgainAtItsPlaceAfterAWake
)
{
  moho::CTaskStage stage;
  std::string runs;
  SleepyTask first(stage, runs, 'a'), sleeper(stage, runs, 'b'), last(stage, runs, 'c');
  const auto walk = [&] {
    runs.clear();
    stage.UserFrame();
    return runs;
  };
  std::string order = walk();
  ASSERT_EQ(order.size(), 3u);
  ASSERT_EQ(order[1], 'b');
  SleepyTask& before = order[0] == 'a' ? first : last;
  SleepyTask& after = order[0] == 'a' ? last : first;
  const std::string without{before.letter, after.letter};

  sleeper.idle = true;
  EXPECT_EQ(walk(), order); // it asks now
  EXPECT_EQ(walk(), without);
  EXPECT_EQ(walk(), without);

  before.wakes = &sleeper; // its place is still ahead: it runs in this walk
  EXPECT_EQ(walk(), order);
  EXPECT_EQ(walk(), without); // idle still, so it left again

  after.wakes = &sleeper; // its place is behind: the next walk
  EXPECT_EQ(walk(), without);
  EXPECT_EQ(walk(), order);

  sleeper.idle = false;
  moho::TaskSleepWake(sleeper.mOwnerThread); // between two walks
  EXPECT_EQ(walk(), order);
  EXPECT_EQ(walk(), order);
  stage.Teardown();
}
#endif

#if SCFA_ARCH_64BIT
/**
 * Each unit's weapon tasks are walked in a small stage of their own inside the units' walk. Loading ahead across those
 * stages, and leaving waiting tasks out, must not change who runs when.
 */
TEST(
  TaskStage,
  SmallStagesInsideAWalkRunTheSameWithAndWithoutTheirSwitches
)
{
  const bool waits = moho::sim_SubsetTimedWaits;
  std::string plain;
  for (const bool ahead : {false, true}) {
    for (const bool timed : {false, true}) {
      for (const bool quiet : {false, true}) {
        moho::task_WalkAheadNested = ahead;
        moho::sim_SubsetTimedWaits = timed;
        moho::task_QuietStages = quiet;
        const std::string runs = RunsOfSmallStages();
        if (plain.empty()) {
          plain = runs;
          EXPECT_GT(plain.size(), 1000u);
        }
        EXPECT_EQ(runs, plain) << "task_WalkAheadNested " << ahead << ", sim_SubsetTimedWaits " << timed
                               << ", task_QuietStages " << quiet;
      }
    }
  }
  moho::task_WalkAheadNested = true;
  moho::task_QuietStages = true;
  moho::sim_SubsetTimedWaits = waits;
}
#endif

#if SCFA_ARCH_64BIT
/**
 * A stage counts as quiet only while a walk of it would visit nobody: not with a thread in its list, one that was woken
 * or one whose wait ends in that walk. The walks it leaves out still count as walks.
 */
TEST(
  TaskStage,
  AStageIsQuietOnlyWhenItsNextWalkVisitsNobody
)
{
  moho::CTaskStage stage;
  std::string runs;
  EXPECT_TRUE(stage.NextWalkIsQuiet());
  auto* const waiting = new WaitingTask(stage, runs, 'w', 4);
  EXPECT_FALSE(stage.NextWalkIsQuiet());
  stage.UserFrame(); // it runs, and waits three frames
  std::string quiet;
  for (int walk = 0; walk < 8; ++walk) {
    quiet += stage.NextWalkIsQuiet() ? 'q' : '-';
    stage.UserFrame();
  }
  EXPECT_EQ(quiet, "qq-qq-qq");
  EXPECT_EQ(runs, "www");

  waiting->mOwnerThread->SetPendingFrames(1); // a write to its wait brings it back
  EXPECT_FALSE(stage.NextWalkIsQuiet());
  stage.UserFrame();
  EXPECT_EQ(runs, "wwww");
  stage.UserFrame(); // looks once more for the end of the wait that was written over
  EXPECT_TRUE(stage.NextWalkIsQuiet());
  stage.Teardown();

  SleepyTask sleeper(stage, runs, 's');
  sleeper.idle = true;
  stage.UserFrame();
  EXPECT_TRUE(stage.NextWalkIsQuiet());
  moho::TaskSleepWake(sleeper.mOwnerThread);
  EXPECT_FALSE(stage.NextWalkIsQuiet());
  stage.Teardown();
}
#endif

#if SCFA_ARCH_64BIT
/**
 * What a walk loads ahead must be what the next walk reads eight threads later, across the small stages too.
 */
TEST(
  TaskStage,
  NotesOfALastWalkNameTheThreadEightPlacesLater
)
{
  moho::CTaskStage stage;
  std::string runs;
  std::vector<OwnStageTask*> owners;
  std::vector<WaitingTask*> tasks;
  for (int i = 0; i < 12; ++i) {
    owners.push_back(new OwnStageTask(stage));
    owners.back()->many = i % 2 == 0;
    for (int k = 0; k < 3; ++k) {
      tasks.push_back(new WaitingTask(owners.back()->own, runs, 'a', 1));
    }
  }
  stage.UserFrame();
  stage.UserFrame();

  // The order of a walk is its own: read it from the lists.
  std::vector<const moho::CTaskThread*> outer, inner;
  for (const moho::CTaskThread* const thread : stage.mThreads.owners()) {
    outer.push_back(thread);
    for (const moho::CTaskThread* const small : static_cast<OwnStageTask*>(thread->mTaskTop)->own.mThreads.owners()) {
      inner.push_back(small);
    }
  }
  ASSERT_EQ(outer.size(), 12u);
  ASSERT_EQ(inner.size(), 36u);
  for (std::size_t i = 0; i + 8u < outer.size(); ++i) {
    const auto* const ahead = static_cast<OwnStageTask*>(outer[i + 8u]->mTaskTop);
    EXPECT_EQ(outer[i]->mAheadThread, outer[i + 8u]);
    EXPECT_EQ(outer[i]->mAheadTask, ahead);
    ASSERT_TRUE(outer[i]->mAheadHasNotes);
    EXPECT_EQ(outer[i]->mAheadNotes[0], &ahead->own);
    for (std::size_t k = 1; k < moho::CTaskThread::kNotes; ++k) {
      const void* const noted = ahead->many ? ahead->lines.data() + (k - 1u) * 64u : nullptr;
      EXPECT_EQ(outer[i]->mAheadNotes[k], noted);
      if (!ahead->many) {
        break; // what follows the first null is not read
      }
    }
  }
  for (std::size_t i = 0; i + 8u < inner.size(); ++i) {
    EXPECT_EQ(inner[i]->mAheadThread, inner[i + 8u]);
    EXPECT_EQ(inner[i]->mAheadTask, inner[i + 8u]->mTaskTop);
    ASSERT_TRUE(inner[i]->mAheadHasNotes);
    EXPECT_EQ(inner[i]->mAheadNotes[0], inner[i + 8u]->mTaskTop);
  }
  stage.Teardown();
}
#endif

TEST(
  TaskStage,
  ParkedParentDoesNotSpin
)
{
  moho::CTaskStage stage;
  AttachmentTask child(stage), parent(stage);
  child.parent = &parent;
  parent.mOwnerThread->Stage();

  stage.UserFrame();

  EXPECT_EQ(parent.calls, 0);
  EXPECT_EQ(child.calls, 1);
  EXPECT_FALSE(child.advanced);
  EXPECT_EQ(child.mOwnerThread->mPendingFrames, std::numeric_limits<int>::max());
  stage.UserFrame();
  EXPECT_EQ(child.calls, 1);
  stage.Teardown();
}

TEST(
  TaskStage,
  BlockedWaitsKeepCounterOrderAndTies
)
{
  moho::CTaskStage stage;
  AttachmentTask later(stage), first(stage), second(stage);
  later.parent = &first;
  first.parent = &second;
  second.parent = &first;
  later.mOwnerThread->mPendingFrames = 1;

  stage.UserFrame();
#if SCFA_ARCH_64BIT
  stage.FlushSleepers();
#endif

  EXPECT_EQ(stage.mThreads.mNext, first.mOwnerThread);
  EXPECT_EQ(first.mOwnerThread->mNext, second.mOwnerThread);
  EXPECT_EQ(second.mOwnerThread->mNext, later.mOwnerThread);
  for (const auto* task : {&later, &first, &second}) {
    EXPECT_FALSE(task->advanced);
    EXPECT_EQ(task->mOwnerThread->mPendingFrames, std::numeric_limits<int>::max());
  }
  stage.Teardown();
}
