// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstdint>

namespace moho
{
  /**
   * Added in our engine implementation (issue #1472): whether a peer that announced nothing keeps its acknowledgements
   * back, worked out from how long they take. What counts is the share of answers that came too late for the quick
   * resend and in time for one that waits for such a peer.
   */
  class CLateAnswers
  {
  public:
    void Note(
      const float answerMs,
      const float quickMs,
      const float patientMs
    )
    {
      if (patientMs <= quickMs) {
        return; // the quick resend waits long enough
      }
      const bool late = answerMs > quickMs && answerMs <= patientMs;
      mShare += ((late ? 1.0f : 0.0f) - mShare) * kWeight;
    }

    [[nodiscard]] bool Late() const
    {
      return mShare > kManyLate;
    }

  private:
    static constexpr float kWeight = 1.0f / 32.0f; // of one answer: about the last 32 count
    static constexpr float kManyLate = 0.1f;
    float mShare = 0.0f;
  };

  /**
   * Added in our engine implementation (issue #1472): the answer to a packet that was sent again, by our serials.
   */
  struct SResendAnswer
  {
    std::uint16_t firstSerial = 0;
    std::uint16_t resentSerial = 0;
    std::uint16_t answered = 0; // the serial that the answer names, 0: none
    bool answersACopy = false;
    float afterMs = 0.0f; // from the first send
    float patientMs = 0.0f;
  };

  /**
   * Whether the first send was lost, as far as its sender can tell. It wasn't when the answer names something from
   * between the two sends. An answer to something older came late itself and says nothing. One within the patient wait
   * may be to both sends and name the later; if it was a loss, then on a link so short that a copy, which leaves after
   * net_DuplicateGapMs, wouldn't have come before the resend.
   */
  [[nodiscard]] inline bool ShowsALoss(
    const SResendAnswer& answer
  )
  {
    if (answer.afterMs <= answer.patientMs) {
      return false;
    }
    const auto from = [&](const std::uint16_t serial) {
      return static_cast<std::int16_t>(answer.answered - serial);
    };
    return answer.answered == 0 || answer.answersACopy || from(answer.firstSerial) < 0 ||
      from(answer.resentSerial) >= 0;
  }
} // namespace moho
