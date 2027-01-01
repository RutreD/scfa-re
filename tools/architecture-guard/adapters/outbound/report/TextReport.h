// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
//
// Tells the outcome to people, in sentences that are made from the records and from the texts of the rules.
#pragma once

#include "application/ports/outbound/Report.h"

#include <iosfwd>

namespace architecture_guard
{
  class TextReport final : public Report
  {
  public:
    explicit TextReport(std::ostream& out);
    void Tell(const Outcome& outcome, std::span<const Rule> rules) override;
    /**
     * Writes the rules as Markdown, the way their page shows them.
     */
    void Explain(std::span<const Rule> rules) override;

  private:
    std::ostream& out_;
  };
} // namespace architecture_guard
