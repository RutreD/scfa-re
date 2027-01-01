// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation: the text that waits for the `/log` file (BackgroundLogFile.cpp), apart from the
// file, so that tests/core/LogTextQueueTests.cpp checks the order of the writes.
#pragma once

#include <cstddef>
#include <mutex>
#include <string>
#include <string_view>

namespace scfa
{
  /**
   * Text that any thread appends and any thread writes out. It is taken out only by the thread that may write, so the
   * writes have the order of the appends; a thread that only appends never waits for a write.
   */
  class LogTextQueue
  {
  public:
    /**
     * Returns how much text waits now.
     */
    std::size_t Append(
      const std::string_view text
    )
    {
      const std::lock_guard<std::mutex> guard(mTextLock);
      mPending.append(text);
      return mPending.size();
    }

    /**
     * Hands all waiting text to `write`, once and in one piece; no call when none waits.
     */
    template <typename Write>
    void WriteOut(
      Write&& write
    )
    {
      const std::lock_guard<std::mutex> writing(mWriteLock);
      mWriting.clear();
      {
        const std::lock_guard<std::mutex> guard(mTextLock);
        mWriting.swap(mPending);
      }
      if (!mWriting.empty()) {
        write(mWriting);
      }
    }

    /**
     * `WriteOut` for the crash path: skipped when another thread has a lock, and neither takes nor frees memory.
     */
    template <typename Write>
    void TryWriteOut(
      Write&& write
    ) noexcept
    {
      const std::unique_lock<std::mutex> writing(mWriteLock, std::try_to_lock);
      const std::unique_lock<std::mutex> text(mTextLock, std::try_to_lock);
      if (writing.owns_lock() && text.owns_lock() && !mPending.empty()) {
        write(mPending);
        mPending.clear();
      }
    }

    [[nodiscard]] std::size_t Waiting() const
    {
      const std::lock_guard<std::mutex> guard(mTextLock);
      return mPending.size();
    }

  private:
    /**
     * Both at once are taken in this order only.
     */
    std::mutex mWriteLock;
    mutable std::mutex mTextLock; // mPending
    std::string mPending;
    std::string mWriting; // under mWriteLock; the two trade their memory, so a write allocates nothing
  };
} // namespace scfa
