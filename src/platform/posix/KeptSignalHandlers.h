// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <array>
#include <cstddef>

#include <dlfcn.h>
#include <signal.h>

namespace platform::posix
{
  /**
   * Added in our engine implementation: what the program does with each signal, to put back when a library takes them.
   * LLVM inside libdxcompiler does so at its first compile, and an abort() then ended the game without a crash report.
   */
  class KeptSignalHandlers
  {
  public:
    /**
     * Notes what is set now. Call it before the library runs.
     */
    void Read()
    {
      for (std::size_t index = 0; index < kSignals.size(); ++index) {
        mKnown[index] = ::sigaction(kSignals[index], nullptr, &mActions[index]) == 0;
      }
    }

    /**
     * Puts back each signal whose handler is code of the library that holds `address`. Returns how many.
     */
    int TakeBackFrom(
      const void* const address
    ) const
    {
      Dl_info library{};
      if (::dladdr(address, &library) == 0) {
        return 0;
      }
      int count = 0;
      for (std::size_t index = 0; index < kSignals.size(); ++index) {
        struct sigaction now{};
        Dl_info holder{};
        // The default and the ignored action are no addresses of code: dladdr finds nothing there.
        if (
          mKnown[index] && ::sigaction(kSignals[index], nullptr, &now) == 0 &&
          ::dladdr(reinterpret_cast<const void*>(now.sa_handler), &holder) != 0 &&
          holder.dli_fbase == library.dli_fbase && ::sigaction(kSignals[index], &mActions[index], nullptr) == 0
        ) {
          ++count;
        }
      }
      return count;
    }

  private:
    /**
     * Those LLVM takes and every system here has.
     */
    static constexpr std::array kSignals{
      SIGHUP,
      SIGINT,
      SIGPIPE,
      SIGTERM,
      SIGUSR1,
      SIGUSR2,
      SIGILL,
      SIGTRAP,
      SIGABRT,
      SIGFPE,
      SIGBUS,
      SIGSEGV,
      SIGQUIT,
      SIGSYS,
      SIGXCPU,
      SIGXFSZ
    };

    std::array<struct sigaction, kSignals.size()> mActions{};
    std::array<bool, kSignals.size()> mKnown{};
  };
} // namespace platform::posix
