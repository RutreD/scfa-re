// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/sim/SimSpeedTrace.h"

#include "moho/misc/StartupHelpers.h"
#include "moho/sim/EmbeddedSim.h"
#include "moho/sim/SimBeatTimes.h"
#include "scfa/core/utils/Logging.h"

#include <atomic>
#include <cstdio>
#include <print>
#include <string>
#include <vector>

moho::SimSpeedPlayedGameHook moho::gSimSpeedPlayedGame = nullptr;

namespace
{
  std::atomic<bool> gTraceOn{false};
  bool gPlayedOn = false;     // main thread only: a played game's trace for gSimSpeedPlayedGame
  bool gPlayable = false;     // main thread only: the session isn't a replay and /simspeedtrace is off
  std::FILE* gFile = nullptr; // main thread only
  std::uint64_t gOrigin = 0;  // SIM_LoadTraceNow at the session's start
  std::uint64_t gLastWrite = 0;
  std::uint32_t gTakes = 0;

  [[nodiscard]] double Microseconds(
    const std::uint64_t at
  ) noexcept
  {
    return at > gOrigin ? static_cast<double>(at - gOrigin) / 1000.0 : 0.0;
  }

  void WriteRecords()
  {
    if (gFile == nullptr) {
      return;
    }
    for (const moho::SSimLoadRecord& record : moho::SIM_LoadTraceDrain()) {
      switch (record.kind) {
      case moho::SSimLoadRecord::EKind::Load:
        std::println(
          gFile,
          "L {} {} {} {} {} {}",
          record.index,
          record.beat,
          record.tick,
          record.units,
          record.entities,
          record.luaKilobytes
        );
        break;
      case moho::SSimLoadRecord::EKind::Collection:
        std::println(gFile, "C {} {} {}", record.index, record.beat, record.tick);
        break;
      case moho::SSimLoadRecord::EKind::Dispatch:
        std::println(
          gFile,
          "D {} {} {:.1f} {} {} {:.1f}",
          record.index,
          record.beat,
          static_cast<double>(record.dispatchNanoseconds) / 1000.0,
          record.collections,
          record.firstCollection,
          Microseconds(record.atNanoseconds)
        );
        break;
      case moho::SSimLoadRecord::EKind::Take:
        std::println(
          gFile,
          "T {} {} {:.1f} {:.4f}",
          record.index,
          record.beat,
          Microseconds(record.atNanoseconds),
          static_cast<double>(record.simRate)
        );
        break;
      }
    }
    std::fflush(gFile);
  }
} // namespace

void moho::SIMSPEEDTRACE_SessionBegin(
  const bool isReplay
)
{
  SIMSPEEDTRACE_SessionEnd();
  fa::vector<fa::string> args;
  if (!CFG_GetArgOption("/simspeedtrace", 1, &args) || args.empty()) {
    // Issue #720: the embedded player's sim isn't paced by the window's session.
    gPlayable = !isReplay && !SIM_EmbeddedRuns();
    return;
  }
  gFile = std::fopen(args[0].c_str(), "w");
  if (gFile == nullptr) {
    scfa::Warnf("simspeedtrace: cannot write %s", args[0].c_str());
    return;
  }
  std::println(gFile, "# scfa load trace 3 (game pacing: D gets at_us, T index tick at_us rate)");
  gOrigin = SIM_LoadTraceNow();
  gLastWrite = gOrigin;
  gTakes = 0;
  SIM_LoadTraceStart();
  gTraceOn.store(true, std::memory_order_relaxed);
  scfa::Logf("simspeedtrace: recording the game's pacing to %s", args[0].c_str());
}

void moho::SIMSPEEDTRACE_Take(
  const std::int32_t tick,
  const float rate
)
{
  if (!gTraceOn.load(std::memory_order_relaxed)) {
    return;
  }
  SSimLoadRecord record;
  record.kind = SSimLoadRecord::EKind::Take;
  record.index = gTakes++;
  record.beat = static_cast<std::uint32_t>(tick);
  record.atNanoseconds = SIM_LoadTraceNow();
  record.simRate = rate;
  SIM_LoadTraceNote(record);
}

void moho::SIMSPEEDTRACE_Frame()
{
  if (!gTraceOn.load(std::memory_order_relaxed)) {
    return;
  }
  const std::uint64_t now = SIM_LoadTraceNow();
  if (now - gLastWrite >= 2'000'000'000ull) {
    gLastWrite = now;
    WriteRecords();
  }
}

void moho::SIMSPEEDTRACE_PlayedGameBegin()
{
  if (gPlayable && !gPlayedOn && gSimSpeedPlayedGame != nullptr && !SIM_LoadTraceOn()) {
    SIM_LoadTraceStart();
    gPlayedOn = true;
  }
}

void moho::SIMSPEEDTRACE_SessionEnd()
{
  gPlayable = false;
  if (gPlayedOn) {
    gPlayedOn = false;
    const std::vector<SSimLoadRecord> records = SIM_LoadTraceTake();
    if (gSimSpeedPlayedGame != nullptr) {
      gSimSpeedPlayedGame(records);
    }
  }
  if (!gTraceOn.exchange(false, std::memory_order_relaxed)) {
    return;
  }
  WriteRecords();
  (void)SIM_LoadTraceTake();
  std::fclose(gFile);
  gFile = nullptr;
}
