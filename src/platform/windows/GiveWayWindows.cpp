// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The Windows half of platform/GiveWay.h.
#include "platform/GiveWay.h"

#include <Windows.h>

platform::GiveWay::GiveWay(
  [[maybe_unused]] const Thread thread
) noexcept
  : mBefore(::GetThreadPriority(::GetCurrentThread()))
{
  if (
    gGiveWay && mBefore != THREAD_PRIORITY_ERROR_RETURN && mBefore > THREAD_PRIORITY_BELOW_NORMAL &&
    ::SetThreadPriority(::GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL) != FALSE
  ) {
    mLowered = Lowered::ByPriority;
  }
}

platform::GiveWay::~GiveWay()
{
  if (mLowered == Lowered::ByPriority) {
    (void)::SetThreadPriority(::GetCurrentThread(), mBefore);
  }
}
