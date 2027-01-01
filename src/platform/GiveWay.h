// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "platform/PlatformDefines.h"

namespace platform
{
  /**
   * The switch user_GiveWay: off, a GiveWay that is made from then on does nothing.
   */
  inline bool gGiveWay = true;

  /**
   * @brief While it lives, the calling thread gives way to the frame and the simulation when the processor is full.
   *
   * For work that nobody waits for, and only while the thread holds no lock that the frame or the simulation takes.
   * The thread gets its priority back at the end, also after an exception: on Windows std::async takes its threads from
   * a pool, and the next job on this one may be a pipeline that a frame waits for. A thread that already gives way
   * stays as it is. Not for a thread that a LoaderLift may raise, which would undo the lift.
   *
   * On Linux a program without a right to it can't raise a thread again. There a thread that ends with its work gets a
   * lower nice value, and any other SCHED_BATCH, which leaves a job that computes without a pause its full share.
   */
  class GiveWay
  {
  public:
    /**
     * Whose thread it is.
     */
    enum class Thread
    {
      Stays,       ///< it works on afterwards
      OfThisAsync, ///< of the std::async whose whole work this is; outside Windows it ends with it
    };

    explicit GiveWay(Thread thread = Thread::Stays) noexcept;
    ~GiveWay();
    GiveWay(const GiveWay&) = delete;
    GiveWay& operator=(const GiveWay&) = delete;

  private:
    /**
     * How it was lowered, and so what to give back.
     */
    enum class Lowered
    {
      Not,
      ByPriority, ///< the priority of Windows, the class of macOS, the policy of Linux and Android
      ByNice,     ///< the nice value of Linux and Android
    };

    int mBefore = 0; ///< the system's word for the thread's priority before, to be given back
    Lowered mLowered = Lowered::Not;
  };
} // namespace platform
