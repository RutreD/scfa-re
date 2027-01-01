// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
//
// For cmake/ScfaTrySettings.cmake: as a library that is not compiled for the linker to optimize. Nobody calls the second
// function, so neither it nor its text may be in the program.
int TryUsed(int number);
const char* TryUnused(void);

static const char kUnused[] = "scfa-try: unused";

int TryUsed(const int number)
{
  return number + 1;
}

const char* TryUnused(void)
{
  return kUnused;
}

/**
 * The row call-hash makes each C++ function call these two; the game has them in src/headless/CallHashHooks.cpp.
 */
void __cyg_profile_func_enter(void* function, void* caller);
void __cyg_profile_func_exit(void* function, void* caller);

void __cyg_profile_func_enter(void* const function, void* const caller)
{
  (void)function;
  (void)caller;
}

void __cyg_profile_func_exit(void* const function, void* const caller)
{
  (void)function;
  (void)caller;
}
