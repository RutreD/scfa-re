// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef SCFA_CORE_DIAGNOSTICS_CRASHHOOKS_H
#define SCFA_CORE_DIAGNOSTICS_CRASHHOOKS_H

#include <cstddef>

namespace scfa::diag
{

  /**
   * Options for the CRT/SEH diagnostic hooks, resolved by the caller
   * (`moho::WinMain`) so the scfa core layer stays free of engine
   * command-line dependencies.
   */
  struct CrtDiagOptions
  {
    /**
     * `/heapcheck`: turn on periodic CRT heap validation. The validation
     * interval is still selected through SCFA_HEAPCHECK_EVERY (1/16/128/1024,
     * default 1024).
     */
    bool enableHeapCheck = false;
  };

  /**
   * Installs the diagnostic hooks that keep a faulting process observable: CRT report/invalid-parameter capture,
   * SIGABRT/std::terminate/purecall handlers.
   */
  void InstallCrtDiagnosticHooks(const CrtDiagOptions& options = {});

  /**
   * Log file path beside the executable (scfa_diag.log). Any thread and a crash handler may ask; every program's
   * entry asks first, so that they only read it.
   */
  const char* DiagLogPath();

  /**
   * Appends one line to scfa_diag.log; open/write/close, crash-safe. Format-checked by the compiler.
   */
  [[gnu::format(printf, 1, 2)]] void DiagLine(const char* format, ...);

  /**
   * Captures and symbolises the current thread's stack into scfa_diag.log.
   */
  void DiagLogStack(const char* tag);

  /**
   * Formats one address as `module+RVA [symbol+offset (file:line)]`. Always produces module+RVA even without symbols;
   * truncates instead of aborting when a name would overflow (see the sprintf_s note in the .cpp).
   */
  void DiagDescribeAddress(const void* address, char* out, std::size_t outBytes);

  /**
   * True when dbghelp is initialized for this process (lazy, once).
   */
  bool DiagSymbolsReady();

} // namespace scfa::diag

#endif // SCFA_CORE_DIAGNOSTICS_CRASHHOOKS_H
