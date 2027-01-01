// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later

// What AddressSanitizer passes over in macOS itself. Every test program of the memory tests has this file from
// cmake/deps/googletest. Each line names one function of the system that is known to be wrong, with its issue: a whole
// library, or strndup by itself, would hide faults of ours.

/**
 * Asked by AddressSanitizer at its start.
 *
 * pdf_lexer_scan of CoreGraphics copies the text of a PDF with strndup and reads one byte past its block. SDL loads
 * some of the system's cursors from such a file (https://github.com/Draiget/scfa-re/issues/1455).
 */
extern "C" [[gnu::used, gnu::visibility("default")]] const char* __asan_default_suppressions();

const char* __asan_default_suppressions()
{
  return "interceptor_via_fun:pdf_lexer_scan\n";
}
