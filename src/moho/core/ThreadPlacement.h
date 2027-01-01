// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstdint>
#include <expected>
#include <string>

#include "platform/PlatformDefines.h"

/**
 * GUARDED(platform): all of this file: the threads of the frame and of the simulation come first.
 * - **Place:**
 * https://github.com/Draiget/scfa-re/blob/master/docs/platforms/system/threads-and-programs.md#urgency-of-a-thread
 * - **Differs:** Windows has priorities and groups of processors, Linux and Android a nice value and a set of
 * processors, macOS classes of work.
 * - **Right:** the frame and the simulation run first, and no result follows from it.
 * - **Use:** moho::PlaceCurrentThread and moho::PlaceNetworkThread.
 * - **Never:** SetThreadPriority, nice or an affinity in the code of a thread.
 * - **Test:** ThreadWork.EachWorkHasItsUrgency, ThreadWork.TheSchedulerPutsFrameAndSimFirstAndLiftsAWaitedForLoader
 */
namespace moho
{
  /**
   * Added in our engine implementation: the threads `PlaceCurrentThread` knows
   * how to place.
   */
  enum class EThreadRole
  {
    Main,         // WinMain: rendering, UI, sync apply
    Sim,          // CSimDriver::ThreadCreateSim
    Issue,        // CSimDriver::ThreadRun
    SimWorker,    // CSimWorkerPool
    SimCollector, // CSimWorkerPool's collectors; can outnumber the plan's CPUs, so the OS places them
    UserWorker,   // CUserWorkerPool
  };

  /**
   * Added in our engine implementation: `sys_ThreadPlacement`, a process-local console
   * variable seeded from `/threadplacement N` on the command line (-1 until first use).
   * - 0: the OS decides, as the original did;
   * - 1: ideal-processor hints (`SetThreadIdealProcessorEx`), which the scheduler may still
   *      override when the core is busy;
   * - 2: hard affinity to one logical processor (`SetThreadGroupAffinity`).
   * Each thread is placed when it starts, the main thread at startup. Placement cannot change
   * results: every thread that does sim arithmetic sets its FPU state explicitly.
   */
  extern int sys_ThreadPlacement;

  /**
   * Added in our engine implementation: what one thread works for, and where it runs by the value of
   * `sys_ThreadPlacement` it was made for.
   */
  struct SThreadPlacement
  {
    EThreadRole mRole = EThreadRole::Main;
    int mMode = 0; // 0: the OS decides
    std::uint16_t mGroup = 0;
    std::uint8_t mNumber = 0;
  };

  /**
   * Added in our engine implementation: the attributes `BuildPlan` sorts physical cores by before assigning roles.
   */
  struct SPlacementCoreRank
  {
    std::uint32_t mNode = 0;
    std::uint8_t mEfficiencyClass = 0; // higher is faster (Windows PROCESSOR_RELATIONSHIP::EfficiencyClass)
    std::uint64_t mL3CacheBytes = 0;
    std::uint32_t mL3Domain = 0; // groups cores that share an L3 cache record
    std::uint16_t mGroup = 0;
    std::uint8_t mFirstCpu = 0;
  };

  /**
   * Added in our engine implementation: strict weak ordering for core preference:
   * 1. NUMA node ascending;
   * 2. efficiency class descending (P-cores before E-cores on hybrid CPUs);
   * 3. L3 cache size descending (V-Cache CCD before standard CCD on X3D CPUs);
   * 4. L3 domain ascending (keep dedicated threads and first sim workers inside one L3 domain);
   * 5. hardware core 0 (group 0, cpu 0) last within its tier, as it takes most interrupts and DPCs.
   */
  [[nodiscard]] bool PreferCoreForPlacement(const SPlacementCoreRank& a, const SPlacementCoreRank& b) noexcept;

  /**
   * Added in our engine implementation: the placement of a thread according to `sys_ThreadPlacement`, whose value
   * counts at this call. The first thread that asks in mode 1 or 2 makes the plan, once, from
   * `GetLogicalProcessorInformationEx`.
   */
  [[nodiscard]] SThreadPlacement PlacementFor(EThreadRole role, unsigned int index = 0);

  /**
   * Tells the system what the calling thread works for (platform::posix::SetThreadWork; Windows keeps every thread at
   * its normal priority) and places it. Reads neither the setting nor the plan.
   */
  void PlaceCurrentThread(const SThreadPlacement& placement);

  /**
   * Places the calling thread by its role.
   */
  void PlaceCurrentThread(EThreadRole role, unsigned int index = 0);

  /**
   * Tells the system the calling thread works for the frame and the simulation
   * (the same class on every system), without placing it on a core: for the
   * threads other players' packets arrive and are sent on, which no role owns
   * (the ticker, the launcher link, the server's run thread and the stall cover
   * call this at their entry, and the engine hands it to netlink and to the
   * client link's pump thread for libjuice's, libdatachannel's and that thread's
   * callbacks). The Windows UDP connector is not one of them: it keeps the
   * priority 2 it had before this placement, unchanged here.
   *
   * A refusal is one line in the log for the whole process, and the thread works on at the class it has.
   */
  void PlaceNetworkThread() noexcept;

  /**
   * Added in our engine implementation: `--cpus <list>` for a server sharing a machine, for example "8-15" or
   * "0,2,4,6". The error says why it refused: the list is none, the system refused these CPUs with its own
   * words for the refusal, or (POSIX) the list of this process's threads stayed incomplete while they were
   * given the CPUs.
   */
  [[nodiscard]] std::expected<void, std::string> AssignProcessCpus(const char* cpuList);

  /**
   * Added in our engine implementation: a server decides its CPUs from outside, through `--cpus`, taskset or a
   * container's CPU set. The game never calls it, so it keeps FAF's behaviour.
   */
  void LockAssignedProcessCpus();

  /**
   * True when `LockAssignedProcessCpus` found the process confined.
   */
  [[nodiscard]] bool ProcessCpusAreLocked() noexcept;

#if SCFA_PLATFORM_ANDROID // a phone's cores differ in speed, and Android sets an app's threads on others
  /**
   * Added in our engine implementation: keeps the threads that draw and simulate (PlaceCurrentThread) on a phone's fast
   * cores (FastCores.h) while `sys_FastCores` is on and `sys_ThreadPlacement` pins none, and gives every other thread
   * all of them, so that loading, sound
   * and the network find room on the slow ones. Called each frame on the main thread and looks once a second: Android
   * gives a process's threads other CPUs as the player leaves the app and comes back (kernels before Linux 6.2 forget a
   * thread's own with that), and a core it pauses comes back too.
   */
  void KeepToFastCores();
#endif
} // namespace moho
