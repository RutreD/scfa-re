// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <string_view>

namespace moho
{
  /**
   * Added in our engine implementation: the warning logged for a recorded checksum that differs from the sim's.
   * Headless and the replay tests read it back with ParseChecksumMismatch, so the wording lives only here.
   */
  inline constexpr char kChecksumMismatchFormat[] = "Beat %d checksum does not match: %s (sim) != %s (%s).";

  inline constexpr std::string_view kChecksumMismatchLead = "Beat ";
  inline constexpr std::string_view kChecksumMismatchMarker = " checksum does not match: ";

  /**
   * True when `line` holds that warning (anywhere in it); fills in its beat and the sim's checksum when given.
   */
  [[nodiscard]] inline bool ParseChecksumMismatch(
    const std::string_view line,
    int* const beat = nullptr,
    std::string_view* const simMd5 = nullptr
  ) noexcept
  {
    for (std::size_t at = line.find(kChecksumMismatchMarker); at != std::string_view::npos;
         at = line.find(kChecksumMismatchMarker, at + 1)) {
      std::size_t first = at;
      while (first > 0 && line[first - 1] >= '0' && line[first - 1] <= '9') {
        --first;
      }
      if (
        first == at || first < kChecksumMismatchLead.size() ||
        line.substr(first - kChecksumMismatchLead.size(), kChecksumMismatchLead.size()) != kChecksumMismatchLead
      ) {
        continue;
      }
      int value = 0;
      for (std::size_t i = first; i < at; ++i) {
        value = value * 10 + (line[i] - '0');
      }
      const std::size_t md5At = at + kChecksumMismatchMarker.size();
      const std::size_t md5End = line.find(' ', md5At);
      if (beat != nullptr) {
        *beat = value;
      }
      if (simMd5 != nullptr) {
        *simMd5 = line.substr(md5At, md5End == std::string_view::npos ? std::string_view::npos : md5End - md5At);
      }
      return true;
    }
    return false;
  }
} // namespace moho
