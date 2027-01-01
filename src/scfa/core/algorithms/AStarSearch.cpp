// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation: the switch for the flat A* node table
// (AStarSearch.h).

#include "scfa/core/algorithms/AStarSearch.h"
#include "platform/EnvNames.h"

#include <Windows.h>

#include <cwchar>

#include "scfa/core/utils/Logging.h"

namespace
{
  /**
   * `/astartable 0` on the command line or SCFA_ASTARTABLE=0, as `/smallpool 0` is read.
   */
  [[nodiscard]] bool TurnedOff() noexcept
  {
    char value[4] = {};
    const DWORD written = ::GetEnvironmentVariableA(SCFA_ENV("ASTARTABLE"), value, static_cast<DWORD>(sizeof(value)));
    if (written == 1u && value[0] == '0') {
      return true;
    }
    const wchar_t* const commandLine = ::GetCommandLineW();
    const wchar_t* const flag = (commandLine != nullptr) ? std::wcsstr(commandLine, L"/astartable") : nullptr;
    if (flag == nullptr) {
      return false;
    }
    const wchar_t* cursor = flag + std::wcslen(L"/astartable");
    while (*cursor == L' ' || *cursor == L'\t' || *cursor == L'=') {
      ++cursor;
    }
    return *cursor == L'0';
  }
} // namespace

std::atomic<int> scfa::detail::gAStarFlatNodeTableState{0};

int scfa::detail::AStarFlatNodeTableDecide() noexcept
{
  static const int decided = [] {
    const bool on = !TurnedOff();
    scfa::Logf("path: flat A* node table %s", on ? "on" : "off");
    return on ? 1 : 2;
  }();
  gAStarFlatNodeTableState.store(decided, std::memory_order_relaxed);
  return decided;
}
