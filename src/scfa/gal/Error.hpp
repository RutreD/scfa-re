// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <exception>

#include "legacy/containers/String.h"

namespace scfa
{
  /**
   * HRESULT Maps a large set of DirectX/COM HRESULT values to stable engine-facing diagnostic text, returning `"n/a"`
   * for unknown values.
   */
  const char* __stdcall D3DErrorToString(long code);

  /**
   * HRESULT Maps a large set of DirectX/COM HRESULT values to stable engine-facing wide diagnostic text, returning
   * `L"n/a"` for unknown values.
   */
  const wchar_t* __stdcall D3DErrorToWideString(long code);
} // namespace scfa

namespace scfa::gal
{
  class Error : public std::exception
  {
  public:
    /**
     * Initializes one `scfa::gal::Error` payload with canonical "<unknown>" source/file lane and "<undefined>" message
     * lane, used as the default allocation-failure exception body in GAL backend paths.
     */
    Error();

    /**
     * Builds an exception payload from source-file, line, and message strings.
     */
    Error(const fa::string& file, int line, const fa::string& message);

    /**
     * Owns the scalar-deleting destructor thunk for Error exception objects.
     */
    ~Error() override;

    /**
     * Returns a raw pointer to the stored error message payload.
     */
    const char* what() const noexcept override;

    /**
     * Returns the stored source line captured for this error payload.
     */
    int GetLine() const noexcept;

    /**
     * Returns the raw source-file string pointer captured at the throw
     * site (SSO/heap aware).
     */
    const char* GetFile() const noexcept;

  public:
    fa::string file_;
    int line_ = 0;
    fa::string message_;
  };

  /**
   * Host or graphics memory was exhausted. Other device failures must still reach the caller.
   */
  class OutOfMemory final : public Error
  {
  public:
    using Error::Error;
  };
} // namespace scfa::gal
