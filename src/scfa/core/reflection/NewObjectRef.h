// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation (issue #1415): the objects a reflected type makes for the archive reader and the
// debug overlays. The reference is never empty: a refusal of its memory ends the game or throws, by the thread's
// RefusalRule (scfa/core/memory/MemoryRefusal.h).

#include <utility>

#include "scfa/core/reflection/Reflection.h"

namespace scfa
{
  /**
   * A new `T`, made with `new T(arguments...)`. The caller owns it, through the type's delete function.
   */
  template <class T, class... Arguments>
  [[nodiscard]] RRef NewObjectRef(
    Arguments&&... arguments
  )
  {
    return MakeRRef<T>(new T(std::forward<Arguments>(arguments)...));
  }

  /**
   * A copy of `source`, owned as NewObjectRef's object is.
   */
  template <class T>
  [[nodiscard]] RRef CopyObjectRef(
    const T& source
  )
  {
    return MakeRRef<T>(new T(source));
  }
} // namespace scfa
