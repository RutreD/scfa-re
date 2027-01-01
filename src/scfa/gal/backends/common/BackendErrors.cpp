// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation: see BackendErrors.h.

#include "BackendErrors.h"
#include "platform/EnvNames.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include "scfa/gal/Error.hpp"
#include "legacy/containers/String.h"

namespace scfa::gal::backend
{
  void ThrowError(
    const char* const file,
    const int line,
    const char* const message
  )
  {
    throw Error(fa::string(file != nullptr ? file : ""), line, fa::string(message != nullptr ? message : ""));
  }

  void ThrowHresult(
    const char* const file,
    const int line,
    const HRESULT result
  )
  {
    char message[256]{};
    std::snprintf(
      message,
      sizeof(message),
      "HRESULT 0x%08lX (%s)",
      static_cast<unsigned long>(result),
      ::scfa::D3DErrorToString(static_cast<long>(result))
    );
    if (result == E_OUTOFMEMORY) {
      throw OutOfMemory(fa::string(file != nullptr ? file : ""), line, fa::string(message));
    }
    ThrowError(file, line, message);
  }

  float Direct3D9PixelCentreShift() noexcept
  {
    static const float shift = [] {
      const char* const value = std::getenv(SCFA_ENV("GAL_D3D10_PIXEL_CENTRES"));
      return (value != nullptr && value[0] == '1') ? 0.0f : 0.5f;
    }();
    return shift;
  }

  bool Direct3D10TechniqueCull() noexcept
  {
    static const bool cull = [] {
      const char* const value = std::getenv(SCFA_ENV("GAL_D3D10_CULL"));
      return value != nullptr && value[0] == '1';
    }();
    return cull;
  }

  bool SetupFailureRequested(
    const char* const name
  )
  {
    const char* const value = std::getenv(SCFA_ENV("GAL_FAIL_SETUP"));
    if (value == nullptr || value[0] == '\0' || name == nullptr) {
      return false;
    }
    if (value[0] == '1' && value[1] == '\0') {
      return true;
    }
    const std::string list = value;
    const std::size_t length = std::strlen(name);
    for (std::size_t at = list.find(name); at != std::string::npos; at = list.find(name, at + 1U)) {
      const bool startsItem = (at == 0U) || list[at - 1U] == ',' || list[at - 1U] == ';' || list[at - 1U] == ' ';
      const std::size_t end = at + length;
      const bool endsItem = (end == list.size()) || list[end] == ',' || list[end] == ';' || list[end] == ' ';
      if (startsItem && endsItem) {
        return true;
      }
    }
    return false;
  }
} // namespace scfa::gal::backend
