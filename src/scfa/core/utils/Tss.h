// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <memory>

namespace scfa::core
{
  /**
   * Each `TssPtr<T, Deleter>` type has one slot per thread, so the engine keeps one object per type (it has one,
   * `LogContext::tss`). The slot is allocated once per thread and never freed: `LogContext`'s destructor runs from
   * an atexit handler after the main thread's `thread_local` destructors and still reads it, and finds it empty.
   * When a thread ends, its value is deleted with `Deleter`.
   */
  template <class T, class Deleter = std::default_delete<T>>
  class TssPtr
  {
  public:
    using element_type = T;
    using deleter_type = Deleter;

    constexpr TssPtr() noexcept = default;

    /**
     * Deletes the current thread's value, if any.
     */
    ~TssPtr() noexcept
    {
      reset(nullptr);
    }

    TssPtr(const TssPtr&) = delete;
    TssPtr& operator=(const TssPtr&) = delete;

    /**
     * The current thread's value (may be null).
     */
    T* get() const noexcept
    {
      return Slot();
    }

    /**
     * Replaces the current thread's value and deletes the previous one with `Deleter`.
     */
    void reset(
      T* const value = nullptr
    ) noexcept
    {
      T*& slot = Slot();
      T* const previous = slot;
      slot = value;
      if (previous != nullptr && previous != value) {
        Deleter{}(previous);
      }
    }

    T& operator*() const
    {
      return *get();
    }
    T* operator->() const
    {
      return get();
    }

  private:
    /**
     * The current thread's slot; never freed, see the class comment.
     */
    static T*& Storage() noexcept
    {
      static thread_local T** const slot = new T*(nullptr);
      return *slot;
    }

    /**
     * Deletes the thread's value when the thread ends; the slot stays, empty.
     */
    struct ThreadExit
    {
      ~ThreadExit() noexcept
      {
        T*& slot = Storage();
        T* const value = slot;
        slot = nullptr;
        if (value != nullptr) {
          Deleter{}(value);
        }
      }
    };

    static T*& Slot() noexcept
    {
      static thread_local ThreadExit threadExit;
      (void)threadExit;
      return Storage();
    }
  };
} // namespace scfa::core
