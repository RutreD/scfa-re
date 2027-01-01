// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef SCFA_CORE_DIAGNOSTICS_REPORTNAMES_H
#define SCFA_CORE_DIAGNOSTICS_REPORTNAMES_H

#include <atomic>
#include <cstddef>

namespace scfa::diag
{
  /**
   * @brief Added in our engine implementation: the paths of the newest crash report and of its dump, which any thread
   * may ask for while the next report is being named.
   *
   * Each report's names are written in a place of their own and shown to others once they are whole, both at once. They
   * stay as they are until kKept more reports are named. Nobody waits and nothing is allocated.
   */
  template <std::size_t Bytes>
  class ReportNames
  {
  public:
    struct Names
    {
      char report[Bytes]{};
      char dump[Bytes]{};
    };

    static constexpr unsigned kKept = 16;

    /**
     * Names a new report: `write(Names& out)` writes both paths. Called by the one thread that writes the report.
     */
    template <class Write>
    const Names& Name(
      const Write write
    ) noexcept
    {
      Names& names = Next();
      write(names);
      mNewest.store(&names, std::memory_order_release);
      return names;
    }

    /**
     * The newest report's names; before the first report, those that one written now would have.
     */
    template <class Write>
    [[nodiscard]] const Names& Newest(
      const Write write
    ) noexcept
    {
      const Names* newest = mNewest.load(std::memory_order_acquire);
      if (newest != nullptr) {
        return *newest;
      }
      Names& names = Next();
      write(names);
      return mNewest.compare_exchange_strong(newest, &names, std::memory_order_acq_rel) ? names : *newest;
    }

  private:
    [[nodiscard]] Names& Next() noexcept
    {
      return mNames[mNext.fetch_add(1, std::memory_order_relaxed) % kKept];
    }

    std::atomic<const Names*> mNewest{nullptr};
    std::atomic<unsigned> mNext{0};
    Names mNames[kKept]{};
  };
} // namespace scfa::diag

#endif // SCFA_CORE_DIAGNOSTICS_REPORTNAMES_H
