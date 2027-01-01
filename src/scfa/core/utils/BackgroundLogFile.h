// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <ostream>

/**
 * Added in our engine implementation: the `/log` file written on a thread of its own (`log_Background`).
 *
 * The log target flushes the stream after every message (StreamLogTarget::OnMessage), on the thread that logged. That
 * write usually takes microseconds; when the disk or a virus scanner holds it, the frame waits with it (124 ms and 1.6
 * s measured in a frame). Here the stream keeps the text in memory and a writer thread puts it in the file, at once
 * after a flush, or every 100 ms at the latest.
 */
namespace scfa
{
  /**
   * Added in our engine implementation: write the log file on its own thread (true, the default), or in the
   * logging thread at every flush, as the original (false; `/logsync` at startup, console variable
   * `log_Background`). Read at every flush.
   */
  extern bool log_Background;

  /**
   * Opens `path` for writing (truncated, text mode as `std::ofstream` opens it) and returns a stream over it whose
   * flushes hand the text to the writer thread; null when the file can't be opened.
   */
  [[nodiscard]] std::ostream* OpenBackgroundLogFile(const char* path);

  /**
   * Writes what waits for the writer thread now, from the calling thread. For the crash path and the end of the
   * process; does nothing while another thread holds the text (a crash inside the logger).
   */
  void FlushBackgroundLog() noexcept;

  /**
   * Ends the writer thread, as the last thing of the program. A message after it is written by who logs it.
   */
  void StopBackgroundLog();
} // namespace scfa
