// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation (issue #1113): from how far a display is looked at.

#include <string>

#include "scfa/view/DisplayRecord.h"

namespace scfa::view
{
  /**
   * @brief What a display is for. It only chooses where the interface's size starts.
   */
  enum class DisplayKind
  {
    Monitor,
    Television,
    Hand, // the game takes the fingers on it
  };

  /**
   * @brief What decided, in the order in which it is asked.
   */
  enum class DisplaySign
  {
    SystemOfTelevision,
    BuiltIn,
    Name,
    DisplayPort,
    Size,
    NoTrueSize,
    None,
  };

  struct DisplayJudgement
  {
    DisplayKind kind = DisplayKind::Monitor;
    DisplaySign sign = DisplaySign::None;

    friend constexpr bool operator==(const DisplayJudgement&, const DisplayJudgement&) noexcept = default;
  };

  /**
   * @brief The kind of a display by the first sign that tells it (docs/graphics/RESOLUTION_AND_SIZE.md, "The rule").
   */
  [[nodiscard]] DisplayJudgement JudgeDisplay(const DisplayRecord& display) noexcept;

  /**
   * @brief Of two displays that show the same picture, the one that it is made for: the television, if one of them is
   * one, as its viewer is the farther one.
   */
  [[nodiscard]] const DisplayRecord& FartherOf(const DisplayRecord& one, const DisplayRecord& other) noexcept;

  /**
   * @brief A line for the log: what the system told, and what follows.
   */
  [[nodiscard]] std::string Describe(const DisplayRecord& display, const DisplayJudgement& judgement);
} // namespace scfa::view
