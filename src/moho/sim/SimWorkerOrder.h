// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <string>
#include <vector>

namespace moho
{
  /**
   * Added in our engine implementation, debug only: `sim_WorkerOrderCheck`, user-side like `sim_Workers`. Above 0 every
   * parallel sim phase still takes its parallel path (`sim_Workers` must be above 0), but the dispatching thread runs
   * all its pieces itself, in an order other than the serial one that is the same in every run. No worker takes any.
   *
   * - 1 runs the pieces last to first; 2 and up shuffle them, seeded from the value and the phase's own count.
   * - Odd values run the pieces of `StartAsync` inside that call and stream jobs as they are published (as early as
   *   workers could). Even values run them inside `FinishAsync`, `FinishAll` or `Close` (as late as they may).
   *
   * Pieces keep their boundaries, so by the contract of CSimWorkerPool every value gives the serial result. A phase
   * whose result depends on the order it ran in gives the same wrong result again each time the value is used.
   *
   * What it does not show:
   * - A phase that did not run in another order. `Report()` must have a line for it with `reordered` above 0: a phase
   *   that stayed serial (below its grain, nested, no workers) has no line at all, and `NOT COVERED` is as bad.
   *   The jobs of a stream run in groups of several phases, counted for the phase of the group's first job; `moved`
   *   counts, for each phase, its own jobs that changed places in any group and were not cancelled.
   * - An error that the comparison does not hold. Sim checksums and `--state-digests` have no client-only data (poses,
   *   effects, decals, short records), and the phases of the server's views run only with the view options of headless.
   * - All pieces run on the dispatching thread, where `IsSimWorkerThread()` is false. Code that only a worker runs (its
   *   own visit marks in COGrid, the blip search without the index in CAiReconDBImpl, `MOHO_ASSERT_NOT_SIM_WORKER`) is
   *   not run at all, so an error there passes with every value. Play the game with workers and the value 0 as well.
   * - Path searches run ahead (`sim_ParallelPath`): odd values run each one as it is queued, so no two wait.
   *   Even values shuffle them, but `sim_ParallelPathCancel`, on by default, cancels the shuffled ones before they
   *   search. Results of searches in another order are used only with an even value and `sim_ParallelPathCancel=0`.
   *
   * Only builds with `SCFA_WORKER_ORDER_CHECK` have it, as those of the tests: with the stored profile, a changed
   * dispatch function is optimized without its record, which cost a game with workers more than the switch is worth.
   */
  extern int sim_WorkerOrderCheck;

  namespace worker_order
  {
    /**
     * Where a dispatch's pieces ran: inside a `Run`, or as early or as late as an open dispatch allows.
     */
    enum class EPlace
    {
      Run,
      Early,
      Late,
    };

    /**
     * Whether `value` runs the pieces of an open dispatch as early as it can.
     */
    [[nodiscard]] constexpr bool RunsEarly(
      const int value
    ) noexcept
    {
      return (value & 1) != 0;
    }

    /**
     * The order to run the next dispatch's `pieces` in, for `value` above 0; counts it for `phase`, its function.
     */
    [[nodiscard]] std::vector<std::size_t> NextOrder(int value, const void* phase, std::size_t pieces, EPlace place);

    /**
     * A piece of `phase`'s present dispatch was cancelled and did nothing: the dispatch counts as reordered only
     * while two of its pieces are left.
     */
    void NoteCancelled(const void* phase);

    /**
     * The next job of a stream's reordered group is one of `phase`, `moved` when it runs in another job's place. The
     * group's first job may be of another phase, which `NextOrder` counted it for.
     */
    void NoteJob(const void* phase, bool moved);

    /**
     * Every piece of `phase`'s present dispatch has run: one cancelled from here on ran by itself and is not counted.
     */
    void EndDispatch(const void* phase);

    /**
     * One line per phase seen: how many dispatches had two or more pieces, and how many of them ran in another order.
     */
    [[nodiscard]] std::string Report();
  } // namespace worker_order
} // namespace moho
