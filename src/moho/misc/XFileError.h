// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "platform/PlatformDefines.h"

#include <cstdint>
#include <string>

#include "XException.h"

namespace moho
{
  class XFileError : public XException
  {
  public:
    /**
     * Builds file-error exception payload and adopts provided callstack snapshot.
     */
    XFileError(const std::string& message, const std::uintptr_t* callstack, std::uint32_t frameCount);

    /**
     * Copy-constructs file error payload and inherited exception lanes.
     */
    XFileError(const XFileError& other);

    /**
     * Destroys file-error payload and base exception state.
     */
    ~XFileError() noexcept override;
  };
} // namespace moho
