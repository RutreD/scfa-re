// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef SCFA_CORE_DIAGNOSTICS_FIRSTUSETEXT_H
#define SCFA_CORE_DIAGNOSTICS_FIRSTUSETEXT_H

#include <atomic>
#include <cstddef>

namespace scfa::diag
{
  /**
   * @brief Added in our engine implementation: a text made at its first use, which any thread may ask for at any time,
   * a crash handler included.
   *
   * Nobody waits. Who comes while the text is being made, another thread or a crash in the middle of making it, makes
   * the same text in a spare buffer. The spare buffers belong to the object and not to the threads, because a thread's
   * own storage is allocated at its first use on macOS and in a loaded library, as the Android client is.
   *
   * It has no constructor to run, so it is ready before the program's static objects are.
   */
  template <std::size_t Bytes>
  class FirstUseText
  {
  public:
    /**
     * `write(char* out, std::size_t bytes)` writes the text: the same one each time, with no lock and no allocation.
     */
    template <class Write>
    [[nodiscard]] const char* Get(
      const Write write
    ) noexcept
    {
      int state = mState.load(std::memory_order_acquire);
      if (state == kEmpty && mState.compare_exchange_strong(state, kFilling, std::memory_order_acquire)) {
        write(mText, Bytes);
        mState.store(kReady, std::memory_order_release);
        return mText;
      }
      if (state == kReady) {
        return mText;
      }
      // More callers than buffers at once share one, and write the same bytes into it.
      char* const spare = mSpares[mNextSpare.fetch_add(1, std::memory_order_relaxed) % kSpares];
      write(spare, Bytes);
      return spare;
    }

  private:
    enum : int
    {
      kEmpty,
      kFilling,
      kReady,
    };
    static constexpr unsigned kSpares = 16;

    std::atomic<int> mState{kEmpty};
    std::atomic<unsigned> mNextSpare{0};
    char mText[Bytes]{};
    char mSpares[kSpares][Bytes]{};
  };
} // namespace scfa::diag

#endif // SCFA_CORE_DIAGNOSTICS_FIRSTUSETEXT_H
