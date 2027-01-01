// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "platform/PlatformDefines.h"

#include <ctime>
#include <optional>

namespace platform
{
  /**
   * Added in our engine implementation: a time as the clock on the wall shows it, safe on every thread.
   * GUARDED(platform): the C library has one function for it on Windows and another elsewhere.
   * - **Place:** https://github.com/Draiget/scfa-re/blob/master/docs/platforms/system/time.md#local-time
   * - **Differs:** localtime_s and localtime_r take their arguments the other way round and tell a failure differently.
   * - **Right:** the local time, or nothing for a time that the calendar can't hold.
   * - **Use:** platform::LocalTime, for the name of a file or a line for a person.
   * - **Never:** a decision of the simulation by it: every computer has its own.
   * - **Test:** PlatformLocalTime.GivesTheTimeThatMktimeTakesBack
   */
  [[nodiscard]] inline std::optional<std::tm> LocalTime(
    const std::time_t when
  )
  {
    std::tm local{};
#if SCFA_PLATFORM_WINDOWS
    const bool converted = ::localtime_s(&local, &when) == 0;
#else
    const bool converted = ::localtime_r(&when, &local) != nullptr;
#endif
    return converted ? std::optional<std::tm>(local) : std::nullopt;
  }
} // namespace platform
