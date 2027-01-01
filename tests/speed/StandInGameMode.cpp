// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Stands in for libgamemode.so.0 in the tests (SpeedLinuxTests.cpp): the same calls, and a daemon of three numbers.

#include <sched.h>

extern "C" {
/**
 * What the tests set and read.
 */
struct StandInGameMode
{
  int status = 0;               ///< what a query answers: 0 off, 1 on for others, 2 on for this program, -1 no daemon
  bool takesProcessors = false; ///< a request leaves this thread one processor
  int starts = 0;
  int ends = 0;
  cpu_set_t before{};
};

__attribute__((visibility("default"))) StandInGameMode stand_in_game_mode;

__attribute__((visibility("default"))) const char* real_gamemode_error_string()
{
  return "nobody answers";
}

__attribute__((visibility("default"))) int real_gamemode_query_status()
{
  return stand_in_game_mode.status;
}

__attribute__((visibility("default"))) int real_gamemode_request_start()
{
  ++stand_in_game_mode.starts;
  stand_in_game_mode.status = 2;
  (void)::sched_getaffinity(0, sizeof(cpu_set_t), &stand_in_game_mode.before);
  if (stand_in_game_mode.takesProcessors) {
    for (int processor = 0; processor < CPU_SETSIZE; ++processor) {
      if (CPU_ISSET(processor, &stand_in_game_mode.before)) {
        cpu_set_t one;
        CPU_ZERO(&one);
        CPU_SET(processor, &one);
        (void)::sched_setaffinity(0, sizeof(one), &one);
        break;
      }
    }
  }
  return 0;
}

__attribute__((visibility("default"))) int real_gamemode_request_end()
{
  ++stand_in_game_mode.ends;
  stand_in_game_mode.status = 0;
  (void)::sched_setaffinity(0, sizeof(cpu_set_t), &stand_in_game_mode.before);
  return 0;
}
}
