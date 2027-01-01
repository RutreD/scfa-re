// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "platform/PlatformDefines.h"

#include <array>
#include <cstdint>
#include <stdexcept>
#include <string>

namespace moho
{
  class XException : public std::runtime_error
  {
  public:
    /**
     * Releases cached formatted message payload and tears down runtime_error state.
     */
    ~XException() noexcept override;

    /**
     * Builds runtime_error payload and captures current callstack snapshot.
     */
    explicit XException(const char* message);

    /**
     * Copies runtime_error payload, callstack lanes, and cached message.
     */
    XException(const XException& other);

    /**
     * Lazily builds and returns cached error text, appending original callstack text when available.
     */
    [[nodiscard]]
    const char* what() const noexcept override;

  protected:
    XException(const char* message, bool captureCallstack);

    std::array<std::uintptr_t, 32> mCallstack{};
    std::uint32_t mTopStack{0};
    mutable std::string mMsg{};
  };
} // namespace moho
