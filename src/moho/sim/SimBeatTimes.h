// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstdint>
#include <vector>

namespace moho
{
  /**
   * Added in our engine implementation (headless `--tick-times`): while started, `Sim::AdvanceBeat` records how long
   * each beat took on the sim's thread, in nanoseconds of the steady clock.
   */
  void SIM_BeatTimesStart();

  /**
   * Stops recording and returns the times recorded since the start, in beat order.
   */
  [[nodiscard]] std::vector<std::uint64_t> SIM_BeatTimesTake();

  /**
   * Called by `Sim::AdvanceBeat`: the start of a beat in steady-clock nanoseconds, or 0 when not recording.
   */
  [[nodiscard]] std::uint64_t SIM_BeatTimeBegin() noexcept;

  /**
   * Called by `Sim::AdvanceBeat` at its end with what `SIM_BeatTimeBegin` returned (nothing happens for 0).
   */
  void SIM_BeatTimeEnd(std::uint64_t begin);

  /**
   * Added in our engine implementation (headless `--load-trace`, issue #779): one record of the sim's load. `index`
   * counts the beats `Sim::AdvanceBeat` ran since `SIM_LoadTraceStart` before this one, so for `Load` and
   * `Collection` it is the line of the same beat in a `--tick-times` file started at the same time; a `Dispatch`
   * record is made after its beat ran, so its `index` is one more, and `beat` joins it to the others.
   */
  struct SSimLoadRecord
  {
    enum class EKind : std::uint8_t
    {
      Load,       // every 10th beat, after it: units, entities, Lua heap
      Collection, // the beat ran the sim's 70-tick Lua collection
      Dispatch,   // the driver's time for one dispatched beat: commands, the beat and the sync
      Take,       // the game's display took a beat (`/simspeedtrace`): `beat` is the tick it shows, `simRate` the rate
    };

    EKind kind = EKind::Load;
    std::uint32_t index = 0;
    std::uint32_t beat = 0;
    std::uint32_t tick = 0;
    std::uint32_t units = 0;
    std::uint32_t entities = 0;
    std::uint32_t luaKilobytes = 0;
    std::uint64_t dispatchNanoseconds = 0;
    std::uint32_t collections = 0;     // Dispatch: full Lua collections the sim thread ran during it (any trigger)
    std::uint64_t firstCollection = 0; // Dispatch: the sim thread's collections before it, since the process started
    std::uint64_t markNanoseconds = 0; // Dispatch: its collections' mark phases, and the rest of them
    std::uint64_t sweepNanoseconds = 0;
    std::uint64_t collectedBytes = 0; // Dispatch: the Lua heap each of its collections started from, added up
    std::uint64_t atNanoseconds = 0;  // Dispatch: when it ended; Take: when the display took it (SIM_LoadTraceNow)
    float simRate = 0.0f;             // Take: the game's sim rate then, 1.0 at speed 0
  };

  /**
   * Every how many beats a `Load` record is taken.
   */
  inline constexpr std::uint32_t kSimLoadTraceEvery = 10;

  /**
   * Starts recording load records (clears earlier ones).
   */
  void SIM_LoadTraceStart();

  /**
   * Stops recording and returns the records since the start, in the order they were made.
   */
  [[nodiscard]] std::vector<SSimLoadRecord> SIM_LoadTraceTake();

  /**
   * The records since the start or the last drain, in order; recording goes on (`/simspeedtrace` writes them).
   */
  [[nodiscard]] std::vector<SSimLoadRecord> SIM_LoadTraceDrain();

  /**
   * The clock of `atNanoseconds`: steady time in nanoseconds.
   */
  [[nodiscard]] std::uint64_t SIM_LoadTraceNow() noexcept;

  /**
   * Whether load records are being taken: one relaxed atomic load.
   */
  [[nodiscard]] bool SIM_LoadTraceOn() noexcept;

  /**
   * The index the beat `Sim::AdvanceBeat` is running now gets in the records.
   */
  [[nodiscard]] std::uint32_t SIM_LoadTraceBeatIndex() noexcept;

  /**
   * Adds one record while recording; nothing otherwise.
   */
  void SIM_LoadTraceNote(const SSimLoadRecord& record);

  /**
   * Called by `Sim::AdvanceBeat` at its end while recording: the next beat gets the next index.
   */
  void SIM_LoadTraceEndBeat() noexcept;

  /**
   * The time `Sim::NoteLoadTrace` spent since the last call, in nanoseconds, and resets it: the driver takes it out of
   * the dispatch record, so the trace's own work doesn't count in the dispatch times it records.
   */
  [[nodiscard]] std::uint64_t SIM_LoadTraceTakeOwnNanoseconds() noexcept;
} // namespace moho
