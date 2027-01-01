// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation: sealed console lines. A line typed into the
// console opens a sealed text only when it is the right one; the text never
// appears in the source.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace moho::console_trail
{
  /**
   * What a typed line derives: the key of every sealed text and claim it can open.
   */
  using LineSecret = std::array<std::uint8_t, 32>;
  using SealNonce = std::array<std::uint8_t, 24>;
  using SealMac = std::array<std::uint8_t, 16>;

  /**
   * One sealed text as the engine keeps it.
   */
  struct SealedText
  {
    std::uint8_t step = 0;
    SealNonce nonce{};
    SealMac mac{};
    const std::uint8_t* cipher = nullptr;
    std::size_t size = 0;
  };

  /**
   * A sealed text once opened: when it applies and what to print before and after.
   */
  struct StepText
  {
    std::int64_t openUnix = 0;
    std::string beforeOpen;
    std::string withUid;
    std::string withoutUid;
  };

  /**
   * Lower-case letters and digits of the line; a trailing `@<digits>` word is the player id instead (-1 without).
   */
  [[nodiscard]] std::string NormalizeLine(std::string_view line, std::int32_t& uid);

  /**
   * The slow derivation every check pays once (Argon2id, 16 MiB); false when its memory can't be had.
   */
  [[nodiscard]] bool DeriveLineSecret(std::string_view normalized, LineSecret& out);

  /**
   * Seals `text` for `step` under `secret` (used to make the sealed texts and by the tests).
   */
  [[nodiscard]] std::vector<std::uint8_t>
  SealText(const LineSecret& secret, std::uint8_t step, const SealNonce& nonce, std::string_view text, SealMac& mac);

  /**
   * Opens a sealed text; false when the secret is not the one it was sealed with.
   */
  [[nodiscard]] bool OpenText(const LineSecret& secret, const SealedText& sealed, std::string& text);

  /**
   * The claim code for `uid` at `step`, as two groups of five characters.
   */
  [[nodiscard]] std::string ClaimCode(const LineSecret& secret, std::uint8_t step, std::int32_t uid);

  /**
   * Splits an opened text: the open time in Unix seconds, then three parts separated by U+001E.
   */
  [[nodiscard]] bool ParseStepText(std::string_view text, StepText& out);

  /**
   * Replaces every `token` in `text` with `value`.
   */
  void ReplaceToken(std::string& text, std::string_view token, std::string_view value);

  /**
   * Wipes key material.
   */
  void WipeSecret(LineSecret& secret) noexcept;
} // namespace moho::console_trail
