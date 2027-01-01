// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// The one thing netlink asks the engine for about threads: place the calling
// thread at the class the frame and the simulation take. netlink is a library
// and includes no platform code, so the engine hands the function in (a
// LinkCallbacks field, a WebRtcChannel constructor argument) as it hands in
// every other callback; handed nothing, a link places nothing. Added in our
// engine implementation (issue #959).

#include <functional>

namespace scfa::netlink
{
  /**
   * It asks the system for a thread's class and does nothing else: it runs inside a C library's callback, so it must
   * not throw, wait or call into a link. (A Close from it is only safe on the thread that sends delayed copies.)
   */
  using ThreadPlacer = std::function<void()>;

  /**
   * Calls `placer` once on this thread, at the first callback a library runs
   * on it. No lock; past that first call each packet pays one thread_local
   * test. A thread that a library shares is placed for all its work:
   * libjuice's one thread serves every link, and libdatachannel's workers, one
   * for each processor, serve every data channel. What this does not reach:
   * - a caller on whose thread a link gathers candidates is not placed, though
   *   libjuice calls back there (Link.cpp);
   * - a libdatachannel worker hands packets on inside the library before its
   *   first callback here. Until then it has its creator's class, on macOS the
   *   default one. With ten workers on an Apple M4, all had been placed after the
   *   first 30 packets;
   * - usrsctp's timer thread, which repeats what got lost, never calls back.
   */
  inline void PlaceThisThreadOnce(
    const ThreadPlacer& placer
  )
  {
    thread_local bool placed = false;
    if (!placed && placer) { // a link that was handed nothing leaves a shared thread to the next one
      placed = true;
      placer();
    }
  }
} // namespace scfa::netlink
