// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include "legacy/thread/Condition.h"
#include <cstddef>
#include <cstdint>
#include "platform/Platform.h"

namespace moho
{
  struct CWaitHandle
  {
    HANDLE* begin; // begin()
    HANDLE* end;   // end()
    HANDLE* cap;   // capacity end

    /**
     * Resets begin/end/capacity pointers to an empty-vector state.
     */
    void reset() noexcept;

    /**
     * Returns the current number of stored HANDLE entries.
     */
    [[nodiscard]] size_t size() const noexcept;

    [[nodiscard]] size_t capacity() const noexcept;

    /**
     * Insert `count` copies of *value at position `pos` (vector::insert fill).
     * Only the first three fields (begin/end/cap) are used here.
     */
    HANDLE* AppendHandle(HANDLE* pos, unsigned count, const HANDLE* value);
  };

  class CWaitHandleSet
  {
  public:
    CWaitHandleSet();

    /**
     * Tears down runtime wait-handle storage and closes the wake event.
     */
    ~CWaitHandleSet();

    /**
     * @param handle
     */
    void AddHandle(HANDLE handle);

    /**
     * @param handle
     */
    void RemoveHandle(HANDLE handle);

    /**
     * Wait for either a registered handle or window messages.
     */
    void MsgWaitEx(DWORD timeoutMs);

    /**
     * Compatibility wrapper retained while callsites migrate to MsgWaitEx naming.
     */
    void Wait(DWORD timeoutMs);

  public:
    fa::mutex lock;
    CWaitHandle handleSet;
    /**
     * In FA layout: incremented while MsgWaitForMultipleObjectsEx is active.
     */
    std::int32_t activeWaiters;
    fa::condition objectSender;
    /**
     * In FA layout: number of AddHandle/RemoveHandle mutators in-flight.
     */
    std::int32_t mutatorCount;
    fa::condition objectReceiver;
  };

} // namespace moho
