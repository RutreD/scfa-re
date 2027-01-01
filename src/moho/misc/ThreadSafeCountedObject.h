// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

namespace moho
{
  class ThreadSafeCountedObject
  {
  public:
    /**
     * Resets this object's vtable to `ThreadSafeCountedObject` and optionally
     * deletes `this`.
     */
    virtual ~ThreadSafeCountedObject();

  protected:
    ThreadSafeCountedObject() = default;

  public:
    /**
     * Intrusive reference counter lane (thread-safe owners use interlocked ops).
     */
    std::int32_t mRefCount;
  };
} // namespace moho
