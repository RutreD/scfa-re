// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation: how this Linux system hands out memory pages of 2 MB. Memory that was asked for
// with madvise(MADV_HUGEPAGE) gets one even when no 2 MB block is free: with the usual settings the first write to it
// then waits until the kernel has moved other memory out of the way, which takes milliseconds to tens of them.
// Where the system gives 2 MB pages to everyone ("always"), a range is therefore never asked for: it gets such a page
// at once or 4 KB pages at once.

#include "platform/PlatformDefines.h"

#include <cstddef>
#include <string_view>

#if SCFA_PLATFORM_LINUX // the system's files and advice about transparent huge pages
#include <fcntl.h>
#include <sys/mman.h>
#include <unistd.h>
#endif

namespace scfa
{
  /**
   * What the system's settings mean for a range of memory.
   */
  struct LargePageRule
  {
    bool given = false;   // there are pages of 2 MB, unasked or on request
    bool unasked = false; // every suitable range gets them without a request
    bool waits = false;   // a first write may wait for one: of any range if unasked, else of a range that asked
  };

  /**
   * The rule by the contents of `enabled`, `defrag` and `hpage_pmd_size`; the word in brackets is the one in force.
   * ARM64 kernels with memory pages of 16 or 64 KB have large ones of 32 or 512 MB, too much for a few blocks.
   */
  [[nodiscard]] constexpr LargePageRule LargePageRuleOf(
    const std::string_view enabled,
    const std::string_view defrag,
    const std::string_view size
  ) noexcept
  {
    LargePageRule rule;
    rule.unasked = enabled.contains("[always]");
    rule.given = (rule.unasked || enabled.contains("[madvise]")) && size == "2097152\n";
    rule.waits =
      rule.unasked ? defrag.contains("[always]") : !defrag.contains("[defer]") && !defrag.contains("[never]");
    return rule;
  }

#if SCFA_PLATFORM_LINUX // the files above
  /**
   * The rule of this system, read once.
   */
  [[nodiscard]] inline LargePageRule SystemLargePages() noexcept
  {
    static const LargePageRule rule = []() noexcept {
      char texts[3][64];
      std::string_view read[3];
      constexpr const char* kFiles[3] = {
        "/sys/kernel/mm/transparent_hugepage/enabled",
        "/sys/kernel/mm/transparent_hugepage/defrag",
        "/sys/kernel/mm/transparent_hugepage/hpage_pmd_size"
      };
      for (int index = 0; index < 3; ++index) {
        const int file = ::open(kFiles[index], O_RDONLY | O_CLOEXEC);
        if (file < 0) {
          return LargePageRule{};
        }
        const ssize_t length = ::read(file, texts[index], sizeof(texts[index]));
        (void)::close(file);
        read[index] = {texts[index], length > 0 ? static_cast<std::size_t>(length) : 0u};
      }
      return LargePageRuleOf(read[0], read[1], read[2]);
    }();
    return rule;
  }

  /**
   * Asks for 2 MB pages in a range, where that is needed to get them.
   */
  inline void AskForLargePages(
    void* const start,
    const std::size_t bytes
  ) noexcept
  {
    const LargePageRule rule = SystemLargePages();
    if (rule.given && !rule.unasked) {
      (void)::madvise(start, bytes, MADV_HUGEPAGE);
    }
  }
#endif
} // namespace scfa
