// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

namespace scfa::core
{
  template <class T>
  struct IntrusiveLink
  {
    /**
     * Layout here is intentionally opaque; game uses doubly-linked ring.
     */
    T prev{nullptr};
    T next{nullptr};
  };
} // namespace scfa::core
