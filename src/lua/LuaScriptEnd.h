// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <atomic>

// Added in our engine implementation: ends a script of the simulation once its game is over for this program.
//
// A script of a mod or a map that never comes back held the program when the player left: the simulation's thread can't
// be stopped from outside, and what it works on can't go while it runs. So whoever stops a simulation (CSimDriver) may
// ask that its scripts end: the interpreter then raises an ordinary script error at the place the script is at.
//
// Nothing of a running game follows from it. It is only asked for a simulation whose results nobody reads any more, and
// an interpreter that isn't asked reads the same jump table as before, so it tests nothing for it.
//
// What it can't end is a loop inside one engine function, and any script while lua_LeanInterpreter is 0.

struct lua_State;

namespace lua::script_end
{
  inline constexpr int kJumpTableSize = 64;

  /**
   * Whether the scripts of a thread have to end: owned by who can ask for it, read by that thread.
   */
  struct SWish
  {
    std::atomic<bool> wanted{false};
    std::atomic<unsigned int> ended{0}; // errors raised for it
  };

  /**
   * While it lives, the scripts that this thread runs end when `wish` says so.
   */
  class ThreadScope
  {
  public:
    explicit ThreadScope(SWish& wish) noexcept;
    ~ThreadScope();
    ThreadScope(const ThreadScope&) = delete;
    ThreadScope& operator=(const ThreadScope&) = delete;

  private:
    SWish* mBefore;
  };

  /**
   * While it lives, `wish` is wanted. The interpreters of every thread look at their thread's wish at each instruction
   * meanwhile, which is slow, so it lives only as long as a simulation takes to stop.
   */
  class Request
  {
  public:
    explicit Request(SWish& wish);
    ~Request();
    Request(const Request&) = delete;
    Request& operator=(const Request&) = delete;

  private:
    SWish& mWish;
  };

  /**
   * From here on `live`, the jump table that an interpreter reads, turns to `stop` in all its places while a Request
   * lives, and back to `plain`. The tables stay for the program's time.
   */
  void AddTable(void** live, void* const* plain, void* stop);
  /**
   * The live table of `plain`, the same at every call: a copy that was added so at the first one.
   */
  [[nodiscard]] void* const* LiveTable(void* const* plain, void* stop);

  /**
   * What the interpreter does at `stop`, with the frame's place saved: raises the error when this thread's scripts
   * have to end, and returns when they don't.
   */
  void Stop(lua_State* state);
  /**
   * For an instruction that goes to the line and count hooks: Stop with the frame's place at `pc`, then the count
   * hook's number of instructions still to go, one fewer.
   */
  [[nodiscard]] int NextHookCount(lua_State* state, const unsigned int* pc);
} // namespace lua::script_end
