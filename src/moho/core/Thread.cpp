// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "Thread.h"

#include "platform/Platform.h"

#include <memory>
#include <new>
using namespace moho;

namespace
{
  std::uint32_t dwThreadId = 0;
}

/**
 * Captures the current thread id as the process main-thread lane.
 */
void moho::THREAD_InitInvoke()
{
  dwThreadId = GetCurrentThreadId();
}

/**
 * Returns the cached main-thread id lane.
 */
uint32_t moho::THREAD_GetMainThreadId()
{
  return dwThreadId;
}

/**
 * boost::function<void(),std::allocator<void>>,uint32_t
 *
 * Queues one callback as APC on the resolved target thread.
 */
void moho::THREAD_InvokeAsync(
  std::function<void()> fn,
  const uint32_t threadId
)
{
  std::unique_ptr<InvokePayload> payload(new InvokePayload{std::move(fn)});
  const DWORD tid = ResolveTid(threadId);
  const HANDLE hThread = ::OpenThread(kThreadAccessFa, FALSE, tid);
  if (!hThread) {
    return;
  }

  if (::QueueUserAPC(&pfnAPC, hThread, reinterpret_cast<ULONG_PTR>(payload.get())) != 0) {
    (void)payload.release(); // pfnAPC frees it
  }
  ::CloseHandle(hThread);
}

/**
 * Selects one cpu from the process affinity mask and pins the current thread. Changed in our engine implementation:
 * not on Linux and Android, where the lowest CPU is a slow core on most phones and the pin would hold the thread there.
 */
void moho::THREAD_SetAffinity(
  [[maybe_unused]] const bool preferLowest
) noexcept
{
#if SCFA_PLATFORM_WINDOWS // system/threads-and-programs#urgency-of-a-thread
  DWORD_PTR procMask = 0;
  DWORD_PTR sysMask = 0;

  // Query process and system affinity masks
  if (!::GetProcessAffinityMask(::GetCurrentProcess(), &procMask, &sysMask)) {
    return; // keep current affinity on failure
  }

  if (procMask == 0) {
    return; // nothing to choose
  }

  constexpr unsigned bitCount = sizeof(procMask) * 8U;
  DWORD_PTR chosen = 0;

  if (preferLowest) {
    // Scan from LSB to MSB
    for (unsigned b = 0; b < bitCount; ++b) {
      const DWORD_PTR bit = (static_cast<DWORD_PTR>(1) << b);
      if (procMask & bit) {
        chosen = bit;
        break;
      }
    }
  } else {
    // Scan from MSB to LSB
    for (int b = static_cast<int>(bitCount) - 1; b >= 0; --b) {
      const DWORD_PTR bit = (static_cast<DWORD_PTR>(1) << b);
      if (procMask & bit) {
        chosen = bit;
        break;
      }
    }
  }

  if (chosen != 0) {
    // Bind current thread to the chosen CPU; return value is previous mask (ignored)
    (void)::SetThreadAffinityMask(::GetCurrentThread(), chosen);
  }
#endif
}

/**
 * Runs one APC callback payload and frees transport storage.
 */
void __stdcall moho::pfnAPC(
  const ULONG_PTR dwData
)
{
  const std::unique_ptr<InvokePayload> payload(reinterpret_cast<InvokePayload*>(dwData));
  if (payload && payload->fn) {
    payload->fn();
  }
}

DWORD moho::ResolveTid(
  const std::uint32_t threadId
) noexcept
{
  if (threadId) {
    return threadId;
  }
  if (dwThreadId) {
    return dwThreadId;
  }
  return ::GetCurrentThreadId();
}
