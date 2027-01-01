// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
//
// Another output: a row for each finding, for a program and not for people.
#pragma once

#include "application/ports/outbound/Report.h"

#include <ostream>
#include <span>

namespace architecture_guard::growth
{
  class RowReport final : public Report
  {
  public:
    explicit RowReport(
      std::ostream& out
    )
      : out_(out)
    {}

    void Tell(
      const Outcome& outcome,
      std::span<const Rule>
    ) override
    {
      for (const auto& [file, line, rule, refusal, subject, object] : outcome.findings) {
        out_ << file << '\t' << line << '\t' << rule << '\t' << refusal << '\t' << subject << '\t' << object << '\n';
      }
      out_ << (ResultOf(outcome) == Result::NotJudged ? "not judged\n" : "judged\n");
    }

    void Explain(
      const std::span<const Rule> rules
    ) override
    {
      for (const auto& rule : rules) {
        out_ << rule.id << '\n';
      }
    }

  private:
    std::ostream& out_;
  };
} // namespace architecture_guard::growth
