// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

/**
 * Added in our engine implementation (issue #1355): the engine's part of the benchmark that Options > Video starts. The
 * scenes, the camera and the result's window are Lua (data/scfa/modules/lua/ui/game/benchmark.lua), which counts frames
 * with the functions Benchmark.cpp gives it: ScfaBenchmark_Start, _Measure and _Stop.
 */
namespace moho
{
  /**
   * Whether a benchmark runs: the game then draws as many frames as it can (no frame rate limit, no vertical sync) and
   * keeps one render resolution instead of one that follows the frame rate.
   */
  [[nodiscard]] bool REN_BenchmarkRuns() noexcept;

  /**
   * A frame of the main loop begins, `seconds` after the last one, which drew nothing with a minimized window. A
   * benchmark whose game has ended ends here.
   */
  void REN_BenchmarkFrame(bool inSession, bool minimized, float seconds);
} // namespace moho
