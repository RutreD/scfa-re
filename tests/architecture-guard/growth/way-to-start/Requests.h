// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
//
// Another way to start: a program that stays, and checks each time that somebody writes it a line.
#pragma once

#include "application/ports/inbound/ProjectCheck.h"

#include <istream>
#include <string>
#include <vector>

namespace architecture_guard::growth
{
  /**
   * Follows the lines `check` and `explain` until they end, and returns the result of each check.
   */
  inline std::vector<Result> FollowRequests(
    std::istream& requests,
    ProjectCheck& check,
    const std::vector<std::string>& needed
  )
  {
    std::vector<Result> results;
    for (std::string request; std::getline(requests, request);) {
      if (request == "check") {
        results.push_back(ResultOf(check.Check(needed)));
      } else if (request == "explain") {
        check.Explain();
      } else {
        results.push_back(Result::NotJudged); // a request that nobody understands is no pass
      }
    }
    return results;
  }
} // namespace architecture_guard::growth
