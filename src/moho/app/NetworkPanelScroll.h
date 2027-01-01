// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation (issue #322): how far the network panel's open tab is scrolled.

#include "platform/shell/WheelRest.h"

#include <algorithm>

namespace moho
{
  class NetworkPanelScroll
  {
  public:
    static constexpr float kRowsInANotch = 3.0f;

    /**
     * A tab was chosen. A list starts at its top; the log stays where it was, counted back from its newest line.
     */
    void Open(
      const bool log
    )
    {
      mLog = log;
      mList = 0;
      mRest = {};
    }

    [[nodiscard]] int Rows() const
    {
      return mLog ? mBack : mList;
    }

    void Set(
      const int rows
    )
    {
      (mLog ? mBack : mList) = std::max(0, rows);
    }

    /**
     * The wheel over the panel, positive away from the player: up the list, back in the log.
     */
    void Turn(
      const float notches
    )
    {
      const int rows = mRest.Take(notches * kRowsInANotch);
      Set(Rows() + (mLog ? rows : -rows));
    }

  private:
    bool mLog = false;
    int mBack = 0;
    int mList = 0;
    platform::shell::WheelRest mRest;
  };
} // namespace moho
