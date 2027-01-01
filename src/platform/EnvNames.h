// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "platform/PlatformDefines.h"

#if SCFA_PLATFORM_WINDOWS
/**
 * The one Win32 call this header needs, declared as <Windows.h> declares it, so includers don't pull all of it in.
 */
extern "C" __declspec(dllimport) unsigned long __stdcall
GetEnvironmentVariableA(const char* lpName, char* lpBuffer, unsigned long nSize);
#else
#include <cstdlib>
#endif

/**
 * The engine's environment switches are SCFA_<name> since 2026-12-08; FAF_<name>, their name before, still works.
 * SCFA_ENV("SMALLPOOL") names the variable to read, for any reader (std::getenv, getenv_s,
 * GetEnvironmentVariableA): SCFA_SMALLPOOL when it is set, else FAF_SMALLPOOL when that is, else SCFA_SMALLPOOL.
 * Both names are string literals and the check allocates nothing, so it also works inside the allocator
 * (scfa/core/utils/Global.cpp reads SMALLPOOL on the first operator new) and from static initialisers.
 */
namespace platform::env
{
  /**
   * True when `name` is set in the process environment, also when it is set to an empty value.
   */
  inline bool IsSet(
    const char* const name
  ) noexcept
  {
#if SCFA_PLATFORM_WINDOWS
    // The CRT's getenv can allocate (it builds its narrow copy of the environment on first use), which
    // re-enters operator new when the allocator is the one asking; the Win32 call writes only into the
    // caller's buffer, here none.
    return ::GetEnvironmentVariableA(name, nullptr, 0) != 0;
#else
    return std::getenv(name) != nullptr;
#endif
  }

  /**
   * `newName` when it is set in the environment, else `oldName` when that is, else `newName`.
   */
  inline const char* Name(
    const char* const newName,
    const char* const oldName
  ) noexcept
  {
    if (IsSet(newName)) {
      return newName;
    }
    if (IsSet(oldName)) {
      return oldName;
    }
    return newName;
  }
} // namespace platform::env

#define SCFA_ENV(name) ::platform::env::Name("SCFA_" name, "FAF_" name)
