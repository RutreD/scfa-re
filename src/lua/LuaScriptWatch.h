// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <atomic>
#include <cstdint>
#include <memory>

// Added in our engine implementation: ends an interface script that never comes back (ui_ScriptSeconds).
//
// A script in an endless loop used to freeze the game for good. A thread now looks at the interface's thread a few
// times a second, and one more at the thread that loads a game while that runs scripts of the interface. When one call
// into Lua has kept that thread busy for longer than ui_ScriptSeconds, the interpreter raises an ordinary script error
// at the place the script is at, and the caller handles it as any other error of a script. A `pcall` inside the loop
// catches it, so it comes again until the whole call has ended.
//
// Only states given to `Watch` are looked at, which are the interface's. The simulation's never is: how long a script
// takes differs from PC to PC, so an end by time would make the players' games differ. A watched state's
// interpreter reads a jump table of its own (LuaExecuteTail.inl, LuaExecuteLean.inl), which this module can point at
// the stop. So neither the simulation's scripts nor the interface's test anything for it, instruction by instruction.
//
// What it can't end is a loop inside one engine function: the error comes when that function has returned to the
// script.

struct lua_State;

namespace lua::script_watch
{
  /**
   * The bit of a global_State's hookmask that marks a watched state. No hook uses it.
   */
  inline constexpr unsigned char kWatchedBit = 0x40;

  class Watcher;

  /**
   * The game with a window says so on the thread that runs its interface. Elsewhere nothing is ever watched.
   */
  void WatchThisThread();

  /**
   * From here on scripts of `state`, which this thread runs, are watched. Nothing on a thread that isn't watched.
   */
  void Watch(lua_State* state);

  /**
   * While it lives, this thread, which loads a game, runs the scripts of the game's new interface state and is watched
   * beside the interface's own. Nothing without `WatchThisThread` on that one.
   */
  class LoadingScope
  {
  public:
    explicit LoadingScope(lua_State* state);
    ~LoadingScope();
    LoadingScope(const LoadingScope&) = delete;
    LoadingScope& operator=(const LoadingScope&) = delete;

  private:
    std::unique_ptr<Watcher> mWatcher;
  };

  namespace detail
  {
    /**
     * One watched thread: where its scripts are, written by it and read by the one that looks.
     */
    struct SThread
    {
      std::atomic<std::uint64_t> call{0};        // counts the outermost calls into Lua
      std::atomic<std::uint32_t> depth{0};       // calls into Lua inside one another, 0 outside of scripts
      std::atomic<bool> inEngineFunction{false}; // the script waits for an engine function
      std::atomic<bool> stopWanted{false};       // written by the one that looks
    };

    extern constinit thread_local SThread* tThread; // null: this thread's scripts aren't watched
  } // namespace detail

  /**
   * Whether calls into this state are watched now: a watched state, on a watched thread, with the limit on.
   */
  [[nodiscard]] bool Watching(const lua_State* state) noexcept;

  /**
   * One call into Lua while `Watching`, by the frame of the interpreter that runs it.
   */
  class CallScope
  {
  public:
    CallScope() noexcept
      : mThread(*detail::tThread)
      , mWasInEngineFunction(mThread.inEngineFunction.load(std::memory_order_relaxed))
    {
      const std::uint32_t depth = mThread.depth.load(std::memory_order_relaxed);
      if (depth == 0) {
        mThread.call.fetch_add(1, std::memory_order_relaxed);
      }
      mThread.inEngineFunction.store(false, std::memory_order_relaxed);
      mThread.depth.store(depth + 1, std::memory_order_relaxed);
    }

    ~CallScope()
    {
      mThread.depth.store(mThread.depth.load(std::memory_order_relaxed) - 1, std::memory_order_relaxed);
      mThread.inEngineFunction.store(mWasInEngineFunction, std::memory_order_relaxed);
    }

    CallScope(const CallScope&) = delete;
    CallScope& operator=(const CallScope&) = delete;

  private:
    detail::SThread& mThread;
    bool mWasInEngineFunction;
  };

  /**
   * The interpreter tells when a watched script calls an engine function, and when that function has returned.
   */
  inline void InEngineFunction(
    const bool now
  ) noexcept
  {
    detail::tThread->inEngineFunction.store(now, std::memory_order_relaxed);
  }

  /**
   * Whether a script of this watched thread has to end.
   */
  [[nodiscard]] inline bool StopWanted() noexcept
  {
    return detail::tThread->stopWanted.load(std::memory_order_relaxed);
  }

  inline constexpr int kJumpTableSize = 64;

  /**
   * The jump table that a watched state's interpreter reads: a copy of `plain`, all of whose entries become `stop`
   * while a script has to end. The same table for the same `plain` on the same thread.
   */
  [[nodiscard]] void* const* JumpTable(void* const* plain, void* stop);

  /**
   * What the interpreter does at `stop`, with the frame's place saved: raises the error when the call that has to end
   * still runs, and returns when it has ended by itself. Once a call was stopped twice, the tables stay on `stop` until
   * it is over.
   */
  void Stop(lua_State* state);

  /**
   * How many of this thread's scripts were ended: a caller that sees it rise knows why its script failed.
   */
  [[nodiscard]] std::uint32_t Stops() noexcept;
} // namespace lua::script_watch
