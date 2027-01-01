// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

namespace LuaPlus
{
  class LuaState;
}
struct lua_Debug;

namespace moho
{
  /**
   * Abstract paused-thread bridge queued by script debug pause handlers.
   */
  class PausedThread
  {
  public:
    virtual ~PausedThread() = 0;
    [[nodiscard]] virtual std::uint32_t GetThreadId() const = 0;
    [[nodiscard]] virtual LuaPlus::LuaState* GetLuaState() const = 0;
    [[nodiscard]] virtual lua_Debug* GetDebugFrame() const = 0;
    [[nodiscard]] virtual std::uintptr_t WaitUntilResumedAndDelete() = 0;
    [[nodiscard]] virtual bool Resume() = 0;
  };

  /**
   * Paused-thread implementation for the engine main thread.
   */
  class PausedMainThread final : public PausedThread
  {
  public:
    /**
     * Captures current thread id, stores Lua state/debug-frame pointers, and allocates one
     * auto-reset resume event.
     */
    PausedMainThread(LuaPlus::LuaState* luaState, lua_Debug* debugFrame);

    /**
     * Closes the resume event lane and tears down the paused-thread object.
     */
    ~PausedMainThread() override;

    [[nodiscard]] std::uint32_t GetThreadId() const override;

    [[nodiscard]] LuaPlus::LuaState* GetLuaState() const override;

    [[nodiscard]] lua_Debug* GetDebugFrame() const override;

    /**
     * Pumps wx pending/idle work until resumed, then self-deletes.
     */
    [[nodiscard]] std::uintptr_t WaitUntilResumedAndDelete() override;

    [[nodiscard]] bool Resume() override;

  public:
    void* mResumeEvent;
    std::uint32_t mThreadId;
    LuaPlus::LuaState* mLuaState;
    lua_Debug* mDebugFrame;
  };

  /**
   * Paused-thread implementation for non-main script threads.
   */
  class PausedChildThread final : public PausedThread
  {
  public:
    /**
     * Stores paused thread id and Lua state/debug-frame pointers and allocates one auto-reset
     * resume event.
     */
    PausedChildThread(std::uint32_t pausedThreadId, LuaPlus::LuaState* luaState, lua_Debug* debugFrame);

    /**
     * Closes the resume event lane and tears down the paused-thread object.
     */
    ~PausedChildThread() override;

    [[nodiscard]] std::uint32_t GetThreadId() const override;

    [[nodiscard]] LuaPlus::LuaState* GetLuaState() const override;

    [[nodiscard]] lua_Debug* GetDebugFrame() const override;

    /**
     * Blocks until resumed, then self-deletes.
     */
    [[nodiscard]] std::uintptr_t WaitUntilResumedAndDelete() override;

    [[nodiscard]] bool Resume() override;

  public:
    void* mResumeEvent;
    std::uint32_t mThreadId;
    LuaPlus::LuaState* mLuaState;
    lua_Debug* mDebugFrame;
  };

} // namespace moho
