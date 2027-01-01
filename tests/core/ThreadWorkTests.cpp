// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// A thread's priority on Linux, macOS and Android, read back from the system
// (https://github.com/Draiget/scfa-re/issues/930): SetThreadPriority once reported success there and did nothing, so
// the loaders ran beside the simulation as its equals.
#include "platform/PlatformDefines.h"

#if SCFA_PLATFORM_POSIX

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstring>
#include <csignal>
#include <fstream>
#include <functional>
#include <iterator>
#include <latch>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <utility>

#include <Windows.h>

#include <gtest/gtest.h>
#include <sys/wait.h>
#if SCFA_PLATFORM_MACOS // quality-of-service classes
#include <mach/mach.h>
#include <pthread.h>
#include <pthread/qos.h>
#else
#include <linux/filter.h>
#include <linux/seccomp.h>
#include <poll.h>
#include <sched.h>
#include <sys/ioctl.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <unistd.h>
#endif

#include "moho/core/ThreadPlacement.h"
#include "platform/LoaderLift.h"
#include "platform/posix/SystemPosix.h"
#include "scfa/core/utils/Logging.h"
#include "scfa/gal/PipelineDefer.h"

namespace
{
  /**
   * The urgency the system gives the calling thread; more is sooner.
   */
  int Urgency()
  {
#if SCFA_PLATFORM_MACOS // quality-of-service classes
    return static_cast<int>(::qos_class_self());
#else
    return ::sched_getscheduler(0) == SCHED_BATCH ? 0 : 1; // a batch thread that wakes pushes no running one aside
#endif
  }

  /**
   * The urgency of a fresh thread after `prepare`; what is set on this one would stay for the next test.
   */
  int UrgencyAfter(
    const std::function<void()>& prepare
  )
  {
    int urgency = 0;
    std::thread([&] {
      prepare();
      urgency = Urgency();
    }).join();
    return urgency;
  }

  /**
   * The urgency of a fresh thread after SetThreadPriority(priority), read back from the system.
   */
  int UrgencyOfPriority(
    const int priority
  )
  {
    return UrgencyAfter([priority] {
      EXPECT_TRUE(::SetThreadPriority(::GetCurrentThread(), priority));
    });
  }

  /**
   * The urgency of a fresh thread placed as `role`, read back from the system.
   */
  int UrgencyOfRole(
    const moho::EThreadRole role
  )
  {
    return UrgencyAfter([role] {
      moho::PlaceCurrentThread(role);
    });
  }
} // namespace

// The exact values: an order alone would also hold on macOS when a role told the system nothing.
TEST(
  ThreadWork,
  EachWorkHasItsUrgency
)
{
  using enum moho::EThreadRole;
#if SCFA_PLATFORM_MACOS // quality-of-service classes
  constexpr int kFrame = QOS_CLASS_USER_INTERACTIVE;
  constexpr int kSim = QOS_CLASS_USER_INTERACTIVE; // as Windows, Linux and Android hold frame and sim equal
  constexpr int kLoader = QOS_CLASS_DEFAULT; // the classes below may be kept off the fast cores and slowed at the disk
#else
  constexpr int kFrame = 1;
  constexpr int kSim = 1; // as every new thread: ALoaderTakesTheProcessorFromNoOne shows that a role sets it
  constexpr int kLoader = 0;
#endif
  static_assert(kLoader < kSim && kSim == kFrame);
  EXPECT_EQ(UrgencyOfRole(Main), kFrame);
  EXPECT_EQ(UrgencyOfRole(Issue), kFrame);
  EXPECT_EQ(UrgencyOfPriority(THREAD_PRIORITY_HIGHEST), kFrame);
  EXPECT_EQ(UrgencyOfRole(Sim), kSim);
  EXPECT_EQ(UrgencyOfPriority(THREAD_PRIORITY_BELOW_NORMAL), kLoader);
  EXPECT_EQ(UrgencyOfPriority(THREAD_PRIORITY_IDLE), kLoader);
}

/**
 * The simulation waits for its workers and the frame for its own: a lower one would hold the higher one up.
 */
TEST(
  ThreadWork,
  AHelperIsAsUrgentAsTheThreadThatWaitsForIt
)
{
  using enum moho::EThreadRole;
  EXPECT_EQ(UrgencyOfRole(SimWorker), UrgencyOfRole(Sim));
  EXPECT_EQ(UrgencyOfRole(SimCollector), UrgencyOfRole(Sim));
  EXPECT_EQ(UrgencyOfRole(UserWorker), UrgencyOfRole(Main));
}

/**
 * The frame that a draw is missing from cannot wait until the simulation leaves a core free
 * (https://github.com/Draiget/scfa-re/issues/1059).
 */
TEST(
  ThreadWork,
  APipelineThatAFrameMissesIsAsUrgentAsTheFrame
)
{
  using scfa::gal::EPipelineNeed;
  const auto urgencyOfBuild = [](const EPipelineNeed need) {
    int urgency = -1;
    // On Linux a new thread is as urgent as the one that starts it, so a lowered one shows who asked for more.
    (void)UrgencyAfter([&] {
      ASSERT_TRUE(platform::posix::SetThreadWork(platform::posix::ThreadWork::Loader));
      urgency = scfa::gal::BuildOnWorker(need, &Urgency).get();
    });
    return urgency;
  };
  EXPECT_EQ(urgencyOfBuild(EPipelineNeed::Now), UrgencyOfRole(moho::EThreadRole::Main));
  EXPECT_LE(urgencyOfBuild(EPipelineNeed::Ahead), UrgencyOfPriority(THREAD_PRIORITY_BELOW_NORMAL));
  scfa::gal::gPipelineHurry = false; // ren_PipelineHurry 0
  EXPECT_LE(urgencyOfBuild(EPipelineNeed::Now), UrgencyOfPriority(THREAD_PRIORITY_BELOW_NORMAL));
  scfa::gal::gPipelineHurry = true;
}

#if !SCFA_PLATFORM_MACOS // scheduling policies and nice values
/**
 * A lowered nice value cannot be taken back, and a frame may wait for the loader: it keeps its share and only never
 * takes the processor from a running thread.
 */
TEST(
  ThreadWork,
  ALoaderTakesTheProcessorFromNoOne
)
{
  const auto policyAfter = [](const std::function<void()>& prepare) {
    int policy = 0;
    (void)UrgencyAfter([&] {
      prepare();
      policy = ::sched_getscheduler(0);
    });
    return policy;
  };
  EXPECT_EQ(
    policyAfter([] {
    ::SetThreadPriority(::GetCurrentThread(), THREAD_PRIORITY_IDLE);
  }),
    SCHED_BATCH
  );
  using enum moho::EThreadRole;
  for (const moho::EThreadRole role : {Main, Sim, Issue, SimWorker, SimCollector, UserWorker}) {
    EXPECT_EQ(
      policyAfter([role] {
      ::SetThreadPriority(::GetCurrentThread(), THREAD_PRIORITY_IDLE);
      moho::PlaceCurrentThread(role);
    }),
      SCHED_OTHER
    );
  }
}

/**
 * A child starts with its creator's policy: lowered by a loader, it is batch at its first call, and asking
 * for the frame there must still give it the ordinary policy, not success at batch.
 */
TEST(
  ThreadWork,
  AChildOfALoweredThreadAsksForTheFrameAndGetsIt
)
{
  int childPolicy = -1;
  bool childAsked = false;
  (void)UrgencyAfter([&] {
    ASSERT_TRUE(platform::posix::SetThreadWork(platform::posix::ThreadWork::Loader));
    ASSERT_EQ(::sched_getscheduler(0), SCHED_BATCH);
    std::thread([&] {
      childAsked = platform::posix::SetThreadWork(platform::posix::ThreadWork::Frame);
      childPolicy = ::sched_getscheduler(0);
    }).join();
  });
  EXPECT_TRUE(childAsked);
  EXPECT_EQ(childPolicy, SCHED_OTHER);
}

/**
 * A loader that wakes, as from a read, takes the processor again until the last frame that waits for it goes on.
 */
TEST(
  ThreadWork,
  ALoaderIsOrdinaryWhileAFrameWaitsForIt
)
{
  platform::LoaderId ended;
  std::thread([&] {
    const auto own = [] {
      return std::pair(::sched_getscheduler(0), ::getpriority(PRIO_PROCESS, static_cast<id_t>(::gettid())));
    };
    ASSERT_TRUE(platform::posix::SetThreadWork(platform::posix::ThreadWork::Loader));
    EXPECT_EQ(own(), std::pair(SCHED_BATCH, 0)); // a lowered nice value could not be taken back
    ended = platform::LoaderId::Current();
    {
      auto first = std::make_unique<platform::LoaderLift>(ended);
      const platform::LoaderLift second(ended);
      EXPECT_EQ(own(), std::pair(SCHED_OTHER, 0));
      first.reset();
      EXPECT_EQ(own(), std::pair(SCHED_OTHER, 0));
    }
    EXPECT_EQ(own(), std::pair(SCHED_BATCH, 0));
  }).join();
  const platform::LoaderLift nothing(ended); // its thread id may be another thread's by now
}

namespace
{
  /**
   * Makes the system refuse the calling thread, for as long as it lives, every change of a scheduling policy. False
   * only where an x86 system is emulated on another processor, as by Rosetta: it knows no filters.
   */
  bool RefusePolicies()
  {
    sock_filter program[] = {
      BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(seccomp_data, nr)),
      BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, __NR_sched_setscheduler, 0, 1),
      BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ERRNO | EPERM),
      BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW)
    };
    const sock_fprog filter{.len = static_cast<unsigned short>(std::size(program)), .filter = program};
    EXPECT_EQ(::prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0), 0);
    const bool refuses = ::prctl(PR_SET_SECCOMP, SECCOMP_MODE_FILTER, &filter) == 0;
    EXPECT_TRUE(refuses || errno == EINVAL) << std::strerror(errno);
    return refuses;
  }

  bool CanRefusePolicies()
  {
    bool can = false;
    std::thread([&] {
      can = RefusePolicies();
    }).join();
    return can;
  }

  /**
   * A loader that sleeps on another thread until its end, as one that reads a file.
   */
  class SleepingLoader
  {
  public:
    SleepingLoader()
      : mThread([this] {
        EXPECT_TRUE(platform::posix::SetThreadWork(platform::posix::ThreadWork::Loader));
        mId = platform::LoaderId::Current();
        mThreadId = ::gettid();
        mReady.count_down();
        mEnd.wait();
      })
    {
      mReady.wait();
    }

    ~SleepingLoader()
    {
      mEnd.count_down();
      mThread.join();
    }

    SleepingLoader(const SleepingLoader&) = delete;
    SleepingLoader& operator=(const SleepingLoader&) = delete;

    [[nodiscard]] const platform::LoaderId& Id() const
    {
      return mId;
    }

    [[nodiscard]] int Policy() const
    {
      return ::sched_getscheduler(mThreadId);
    }

  private:
    platform::LoaderId mId;
    pid_t mThreadId = 0;
    std::latch mReady{1};
    std::latch mEnd{1};
    std::thread mThread; // the last: it uses the rest
  };
} // namespace

// A draw comes to miss a pipeline that is being built ahead: every frame asks for it, until it is there.
TEST(
  ThreadWork,
  APipelineBuiltAheadIsLiftedWhenADrawMissesIt
)
{
  std::latch begun(1);
  std::latch end(1);
  pid_t builder = 0;
  scfa::gal::PipelineBuild<int> build;
  std::thread([&] { // a new thread has the policy of the one that starts it
    ASSERT_TRUE(platform::posix::SetThreadWork(platform::posix::ThreadWork::Loader));
    build = scfa::gal::BuildOnWorker(scfa::gal::EPipelineNeed::Ahead, [&] {
      builder = ::gettid();
      begun.count_down();
      end.wait();
      return 7;
    });
  })
    .join();
  begun.wait();
  EXPECT_EQ(::sched_getscheduler(builder), SCHED_BATCH);
  build.Hurry();
  EXPECT_EQ(::sched_getscheduler(builder), SCHED_OTHER);
  build.Hurry();
  EXPECT_EQ(::sched_getscheduler(builder), SCHED_OTHER);
  end.count_down();
  EXPECT_EQ(scfa::gal::TakeBuiltPipeline(build), 7);
  build.Hurry(); // done: there is no thread to lift
}

/**
 * The first frame that misses it can come before its thread has run, the next one does not.
 */
TEST(
  ThreadWork,
  APipelineThatIsMissedBeforeItsThreadRunsIsLiftedByTheNextFrame
)
{
  scfa::gal::PipelineWorker worker;
  worker.Hurry();
  std::thread([&] {
    ASSERT_TRUE(platform::posix::SetThreadWork(platform::posix::ThreadWork::Loader));
    worker.Begin();
    EXPECT_EQ(::sched_getscheduler(0), SCHED_BATCH);
    worker.Hurry();
    EXPECT_EQ(::sched_getscheduler(0), SCHED_OTHER);
  }).join();
}

/**
 * Two threads wait at once, and one gives up by an exception: the other still has its lift, whoever came first.
 */
TEST(
  ThreadWork,
  ALoaderIsLiftedUntilTheLastOfTwoWaitingThreadsGoesOn
)
{
  for (const bool firstLeavesFirst : {true, false}) {
    const SleepingLoader loader;
    ASSERT_EQ(loader.Policy(), SCHED_BATCH);
    std::latch leave[2] = {std::latch(1), std::latch(1)};
    std::latch lifted[2] = {std::latch(1), std::latch(1)};
    const auto wait = [&](const int which) {
      try {
        const platform::LoaderLift lift(loader.Id());
        lifted[which].count_down();
        leave[which].wait();
        throw which;
      } catch (const int) { // the lift has ended by now
      }
    };
    std::thread first(wait, 0);
    lifted[0].wait();
    EXPECT_EQ(loader.Policy(), SCHED_OTHER);
    std::thread second(wait, 1);
    lifted[1].wait();
    leave[firstLeavesFirst ? 0 : 1].count_down();
    (firstLeavesFirst ? first : second).join();
    EXPECT_EQ(loader.Policy(), SCHED_OTHER);
    leave[firstLeavesFirst ? 1 : 0].count_down();
    (firstLeavesFirst ? second : first).join();
    EXPECT_EQ(loader.Policy(), SCHED_BATCH);
  }
}

/**
 * The system refuses the first waiting thread to give the policy back: the next one does it, or the loader would stay
 * the simulation's equal for the rest of the game.
 */
TEST(
  ThreadWork,
  APolicyThatCouldNotBeGivenBackIsGivenBackByTheNextLift
)
{
  if (!CanRefusePolicies()) {
    GTEST_SKIP() << "an emulated processor: the system can't be made to refuse";
  }
  const SleepingLoader loader;
  std::thread([&] {
    const platform::LoaderLift lift(loader.Id());
    (void)RefusePolicies();
  }).join();
  EXPECT_EQ(loader.Policy(), SCHED_OTHER) << "the refusal was not planted";
  {
    const platform::LoaderLift lift(loader.Id());
    EXPECT_EQ(loader.Policy(), SCHED_OTHER);
  }
  EXPECT_EQ(loader.Policy(), SCHED_BATCH);
  // A lift that the system refuses leaves the loader as it was, at its end too.
  std::thread([&] {
    (void)RefusePolicies();
    const platform::LoaderLift lift(loader.Id());
    EXPECT_EQ(loader.Policy(), SCHED_BATCH);
  }).join();
  EXPECT_EQ(loader.Policy(), SCHED_BATCH);
}

/**
 * A first waiting thread that the system refuses the lift must not take it from the second one, which may have it.
 */
TEST(
  ThreadWork,
  AWaitingThreadLiftsWhatTheFirstOneCouldNot
)
{
  if (!CanRefusePolicies()) {
    GTEST_SKIP() << "an emulated processor: the system can't be made to refuse";
  }
  const SleepingLoader loader;
  std::latch waits(1);
  std::latch leave(1);
  std::thread refused([&] {
    (void)RefusePolicies();
    const platform::LoaderLift lift(loader.Id());
    waits.count_down();
    leave.wait();
  });
  waits.wait();
  EXPECT_EQ(loader.Policy(), SCHED_BATCH) << "the refusal was not planted";
  {
    const platform::LoaderLift lift(loader.Id());
    EXPECT_EQ(loader.Policy(), SCHED_OTHER);
    leave.count_down();
    refused.join();
    EXPECT_EQ(loader.Policy(), SCHED_OTHER);
  }
  EXPECT_EQ(loader.Policy(), SCHED_BATCH);
}

/**
 * A refusal must show in a player's log, but not once for each thread that packets arrive on.
 */
TEST(
  ThreadWork,
  ARefusedNetworkThreadIsOneLineInTheLog
)
{
  if (!CanRefusePolicies()) {
    GTEST_SKIP() << "an emulated processor: the system can't be made to refuse";
  }
  static std::atomic<int> sTold = 0; // of the process, as the line is: the test may be repeated in it
  struct Lines final : scfa::LogTarget
  {
    Lines()
      : LogTarget(true)
    {}

    void OnMessage(
      scfa::LogSeverity,
      const fa::string& message,
      const fa::vector<fa::string>&,
      int
    ) override
    {
      sTold += std::string(message.c_str()).contains("refused a network thread") ? 1 : 0;
    }
  } const lines;
  for (int thread = 0; thread < 2; ++thread) {
    (void)UrgencyAfter([] {
      ASSERT_TRUE(platform::posix::SetThreadWork(platform::posix::ThreadWork::Loader));
      (void)RefusePolicies();
      moho::PlaceNetworkThread();
      EXPECT_EQ(::sched_getscheduler(0), SCHED_BATCH) << "the refusal was not planted";
    });
  }
  EXPECT_EQ(sTold, 1);
}

/**
 * `ps` and `pidof` find a program by its first thread's name.
 */
TEST(
  ThreadWork,
  AThreadGetsItsNameAndTheProgramKeepsIts
)
{
  const auto nameOf = [](const pid_t thread) {
    std::string name;
    std::getline(std::ifstream("/proc/self/task/" + std::to_string(thread) + "/comm"), name);
    return name;
  };
  const std::string program = nameOf(::getpid());
  platform::posix::SetThreadName("Main");
  EXPECT_EQ(nameOf(::getpid()), program);
  std::string worker;
  std::thread([&] {
    platform::posix::SetThreadName("A name of more than 15 characters");
    worker = nameOf(::gettid());
  }).join();
  EXPECT_EQ(worker, "A name of more ");
}
#endif

#if SCFA_PLATFORM_MACOS // quality-of-service overrides
namespace
{
  /**
   * The scheduler's base priority of a fresh thread after `prepare`, alone and while a frame waits for it.
   */
  struct SPriorities
  {
    int alone = 0;
    int waitedFor = 0;
    int after = 0;
  };

  int PriorityOf(
    const mach_port_t port
  )
  {
    thread_extended_info_data_t info{};
    mach_msg_type_number_t count = THREAD_EXTENDED_INFO_COUNT;
    EXPECT_EQ(::thread_info(port, THREAD_EXTENDED_INFO, reinterpret_cast<thread_info_t>(&info), &count), KERN_SUCCESS);
    return info.pth_priority;
  }

  SPriorities PrioritiesOf(
    const std::function<void()>& prepare,
    const platform::posix::ThreadWork waiterWork = platform::posix::ThreadWork::Frame
  )
  {
    std::atomic<bool> ready = false;
    std::atomic<bool> stop = false;
    platform::LoaderId loader;
    std::thread thread([&] {
      loader = platform::LoaderId::Current();
      prepare();
      ready = true;
      ready.notify_one();
      stop.wait(false);
    });
    ready.wait(false);
    // Read before the join, which lifts the joined thread itself.
    const auto priority = [port = ::pthread_mach_thread_np(thread.native_handle())] {
      return PriorityOf(port);
    };
    SPriorities seen;
    seen.alone = priority();
    std::thread([&] {
      EXPECT_TRUE(platform::posix::SetThreadWork(waiterWork));
      const platform::LoaderLift lift(loader);
      seen.waitedFor = priority();
    }).join();
    seen.after = priority();
    stop = true;
    stop.notify_one();
    thread.join();
    return seen;
  }
} // namespace

// The classes read back above are only what was asked for. The kernel takes the two highest for the default one in a
// process without an application's role, as this one is when a terminal starts it.
TEST(
  ThreadWork,
  TheSchedulerPutsFrameAndSimFirstAndLiftsAWaitedForLoader
)
{
  using enum platform::posix::ThreadWork;
  ASSERT_TRUE(platform::posix::TakeApplicationRole());
  const auto prioritiesOf = [](const platform::posix::ThreadWork work) {
    return PrioritiesOf([work] {
      EXPECT_TRUE(platform::posix::SetThreadWork(work));
    });
  };
  const SPriorities frame = prioritiesOf(Frame);
  const SPriorities utility = PrioritiesOf([] {
    (void)::pthread_set_qos_class_self_np(QOS_CLASS_UTILITY, 0);
  });
  if (frame.alone == utility.alone) {
    GTEST_SKIP() << "this process was started with every class capped, as by `taskpolicy -c utility`";
  }
  const SPriorities sim = prioritiesOf(Sim);
  const SPriorities loader = prioritiesOf(Loader);
  EXPECT_EQ(frame.alone, sim.alone);
  EXPECT_GT(sim.alone, loader.alone);
  EXPECT_EQ(loader.waitedFor, frame.alone);
  // A simulation thread waiting for a loader lifts it to the simulation's own class (LoaderLift.cpp:84).
  const SPriorities loaderForSim = PrioritiesOf([work = Loader] {
    EXPECT_TRUE(platform::posix::SetThreadWork(work));
  }, Sim);
  EXPECT_EQ(loaderForSim.waitedFor, sim.alone);
  EXPECT_EQ(loaderForSim.after, loaderForSim.alone);
  EXPECT_EQ(loader.after, loader.alone);
}

/**
 * A draw misses a pipeline that is being built ahead, and every frame says so until it is there.
 */
TEST(
  ThreadWork,
  APipelineBuiltAheadGetsTheFramesPriorityWhenADrawMissesIt
)
{
  ASSERT_TRUE(platform::posix::TakeApplicationRole());
  std::latch begun(1);
  std::latch end(1);
  mach_port_t builder = MACH_PORT_NULL;
  std::thread([&] {
    EXPECT_TRUE(platform::posix::SetThreadWork(platform::posix::ThreadWork::Frame));
    auto build = scfa::gal::BuildOnWorker(scfa::gal::EPipelineNeed::Ahead, [&] {
      builder = ::pthread_mach_thread_np(::pthread_self());
      begun.count_down();
      end.wait();
      return 7;
    });
    begun.wait();
    const int frame = PriorityOf(::pthread_mach_thread_np(::pthread_self()));
    const int ahead = PriorityOf(builder);
    EXPECT_LE(ahead, frame);
    scfa::gal::gPipelineHurry = false; // ren_PipelineHurry 0
    build.Hurry();
    EXPECT_EQ(PriorityOf(builder), ahead);
    scfa::gal::gPipelineHurry = true;
    build.Hurry();
    build.Hurry();
    EXPECT_EQ(PriorityOf(builder), frame);
    end.count_down();
    EXPECT_EQ(scfa::gal::TakeBuiltPipeline(build), 7);
    build.Hurry(); // done: there is no thread to lift
  }).join();
}
#endif

/**
 * The process that prepares a replay's keyframes must not hold the viewer up, whatever its threads ask for.
 */
TEST(
  ThreadWork,
  AProgramStartedBehindGivesWayAndWorksInItsFolder
)
{
#if SCFA_PLATFORM_MACOS // the priority of "utility"
  constexpr const char* kIsBehind = "[ $(ps -o pri= -p $$) -le 20 ]";
#else
  const std::string isBehind =
    "[ $(nice) -eq " + std::to_string(std::min(::getpriority(PRIO_PROCESS, 0) + 10, 19)) + " ]";
  const char* const kIsBehind = isBehind.c_str();
#endif
  const auto exitOf = [](const std::string& condition) {
    const auto child = platform::posix::StartBehind("/bin/sh", {"named", "-c", condition}, "/");
    EXPECT_TRUE(child) << child.error_or("");
    int status = -1;
    EXPECT_EQ(::waitpid(child.value_or(0), &status, 0), child.value_or(0));
    return WEXITSTATUS(status);
  };
  EXPECT_EQ(exitOf(kIsBehind), 0);
  EXPECT_EQ(exitOf("[ \"$PWD\" = / ]"), 0);
  EXPECT_EQ(exitOf("[ \"$0\" = named ]"), 0);
  EXPECT_EQ(exitOf("exit 3"), 3);
}

namespace
{
  /**
   * The end of `child`, waited for here as the game never does.
   */
  std::string EndOf(
    const pid_t child
  )
  {
    siginfo_t info{};
    EXPECT_EQ(::waitid(P_PID, static_cast<id_t>(child), &info, WEXITED | WNOWAIT), 0);
    const std::optional<platform::posix::End> end = platform::posix::EndOf(child);
    EXPECT_TRUE(end.has_value());
    EXPECT_EQ(::waitpid(child, nullptr, WNOHANG), -1) << "it is still there";
    EXPECT_EQ(platform::posix::EndOf(child).value_or(platform::posix::End{.what = "it runs"}).what, "");
    EXPECT_EQ(end && !end->began, end && end->what.starts_with("it did not start"));
    return end ? end->what : "it runs";
  }
} // namespace

// The viewer logs that it prepares keyframes and looks for them, so it has to hear that nothing runs, and why.
TEST(
  ThreadWork,
  AProgramStartedBehindTellsHowItEnded
)
{
  const auto shell = [](const char* const condition) {
    const auto child = platform::posix::StartBehind("/bin/sh", {"named", "-c", condition}, "");
    EXPECT_TRUE(child) << child.error_or("");
    return child.value_or(0);
  };
  EXPECT_EQ(EndOf(shell("exit 0")), "");
  EXPECT_EQ(EndOf(shell("exit 3")), "it ended with status 3");
  EXPECT_EQ(EndOf(shell("kill -9 $$")), "it was ended by signal 9");
  const pid_t runs = shell("read -r never < /dev/zero");
  EXPECT_FALSE(platform::posix::EndOf(runs).has_value());
  EXPECT_EQ(::kill(runs, SIGKILL), 0);
  EXPECT_EQ(EndOf(runs), "it was ended by signal 9");

  const auto reasonOf = [](const char* const program, const char* const folder) {
    const auto child = platform::posix::StartBehind(program, {"named", "-c", "exit 0"}, folder);
#if SCFA_PLATFORM_MACOS // posix_spawn says so itself
    EXPECT_FALSE(child.has_value());
    return child.error_or("");
#else
    EXPECT_TRUE(child.has_value());
    return child ? EndOf(*child) : child.error();
#endif
  };
#if SCFA_PLATFORM_MACOS // posix_spawn tells the reason of the system
  EXPECT_TRUE(reasonOf("/no such program", "").contains(std::strerror(ENOENT)));
  EXPECT_TRUE(reasonOf("/bin/sh", "/no such folder").contains(std::strerror(ENOENT)));
#else
  EXPECT_EQ(reasonOf("/no such program", ""), "it did not start: the program could not be run");
  EXPECT_EQ(reasonOf("/bin/sh", "/no such folder"), "it did not start: its folder could not be opened");
#endif
}

#if !SCFA_PLATFORM_MACOS // seccomp_unotify(2)
/**
 * A slow disk can hold a program up before its first instruction. The viewer's frame must not wait for that.
 */
TEST(
  ThreadWork,
  AProgramThatIsHeldUpAtItsStartHoldsNobodyUp
)
{
  if (!CanRefusePolicies()) {
    GTEST_SKIP() << "an emulated processor: the system can't be made to hold a program up";
  }
  std::atomic<int> listener = -2; // not asked yet
  std::atomic<pid_t> child = 0;
  std::thread viewer([&] { // the filter stays with this thread and what it starts
    sock_filter program[] = {
      BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(seccomp_data, nr)),
      BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, __NR_execve, 0, 1),
      BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_USER_NOTIF),
      BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW)
    };
    const sock_fprog filter{.len = static_cast<unsigned short>(std::size(program)), .filter = program};
    EXPECT_EQ(::prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0), 0);
    listener =
      static_cast<int>(::syscall(__NR_seccomp, SECCOMP_SET_MODE_FILTER, SECCOMP_FILTER_FLAG_NEW_LISTENER, &filter));
    listener.notify_one();
    if (listener >= 0) {
      child = platform::posix::StartBehind("/bin/sh", {"named", "-c", "exit 0"}, "").value_or(-1);
      child.notify_one();
    }
  });
  listener.wait(-2);
  if (listener < 0) {
    viewer.join();
    FAIL() << "the system gives no listener for a filter";
  }
  pollfd asks{.fd = listener, .events = POLLIN, .revents = 0};
  while (::poll(&asks, 1, 100) == 0 && child >= 0) { // until it stands at its start, or could not be made at all
  }
  if (child < 0) {
    viewer.join();
    (void)::close(listener);
    FAIL() << "the system makes no child";
  }
  seccomp_notif held{};
  ASSERT_EQ(::ioctl(listener, SECCOMP_IOCTL_NOTIF_RECV, &held), 0) << std::strerror(errno);
  // The child stands at its start until the answer below. Bounded, so that a caller that waits for it ends as a
  // failure.
  for (int look = 0; look < 1500 && child == 0; ++look) {
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  const pid_t started = child;
  EXPECT_GT(started, 0) << "the caller waits for the program";
  if (started > 0) {
    EXPECT_FALSE(platform::posix::EndOf(started).has_value());
  }
  seccomp_notif_resp goOn{};
  goOn.id = held.id;
  goOn.flags = SECCOMP_USER_NOTIF_FLAG_CONTINUE;
  EXPECT_EQ(::ioctl(listener, SECCOMP_IOCTL_NOTIF_SEND, &goOn), 0) << std::strerror(errno);
  viewer.join();
  EXPECT_EQ(EndOf(child), "");
  (void)::close(listener);
}
#endif

/**
 * The threads the packet paths run on ask for the frame's class through the one placer
 * (PlaceNetworkThread, moho/core/ThreadPlacement.cpp): the ticker, the launcher link, the server's run
 * thread and the stall cover call it at their entry, and the engine hands it to netlink and to the client
 * link's pump thread. Whether netlink calls the placer it was handed, once on each of its threads, is
 * tested with netlink's own tests (tests/netlink/ThreadPlacerTests.cpp), which need no engine.
 */
TEST(
  ThreadWork,
  ANetworkThreadStartsAsALoaderAndIsPlaced
)
{
  // The network asks for the frame's class, as the simulation's: equal to both, above a loader's.
  EXPECT_EQ(
    UrgencyAfter([] {
    ASSERT_TRUE(platform::posix::SetThreadWork(platform::posix::ThreadWork::Loader));
    moho::PlaceNetworkThread();
  }),
    UrgencyOfRole(moho::EThreadRole::Main)
  );
  EXPECT_EQ(
    UrgencyAfter([] {
    moho::PlaceNetworkThread();
  }),
    UrgencyOfRole(moho::EThreadRole::Sim)
  );
  EXPECT_GT(UrgencyOfRole(moho::EThreadRole::Sim), UrgencyOfPriority(THREAD_PRIORITY_BELOW_NORMAL));
}

#endif
