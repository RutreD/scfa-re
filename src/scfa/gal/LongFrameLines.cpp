// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation (see LongFrameLog.h): the text of the long frame log, apart from the clock and the
// log it goes to, so that its test needs neither.

#include <algorithm>
#include <cstdio>

#include "scfa/gal/LongFrameLog.h"

namespace scfa::gal
{
  namespace
  {
    constexpr const char* kPartNames[kFrameParts] = {
      "other",
      "sim step",
      "interface",
      "script cleanup",
      "models read",
      "textures loaded",
      "draw thread",
      "present",
      "wait for the card",
    };
  } // namespace

  std::optional<std::string> LongFrameLines::Frame(
    const double wallMilliseconds,
    const double limitMilliseconds,
    const FramePartTimes& parts,
    const double now
  )
  {
    const double usual = mUsual;
    // About the last hundred frames; a pause counts little, so that the next one is still told.
    constexpr double kWeight = 0.01;
    mUsual = usual > 0.0 ? usual + (std::min(wallMilliseconds, 4.0 * usual) - usual) * kWeight : wallMilliseconds;
    const bool minuteOver = now - mMinuteStart >= 60.0;
    if (minuteOver && mLeftOut != 0U) {
      char text[160]{};
      std::snprintf(
        text, sizeof(text), "%u more long frames in that minute, the longest %.1f ms", mLeftOut, mLongestLeftOut
      );
      mLeftOut = 0U;
      mLongestLeftOut = 0.0;
      return std::string(text);
    }
    if (!(limitMilliseconds > 0.0) || !(wallMilliseconds > std::max(limitMilliseconds, 1.5 * usual))) {
      return std::nullopt;
    }
    if (minuteOver) {
      mMinuteStart = now;
      mLines = 0U;
    }
    if (mLines == kLinesPerMinute) {
      ++mLeftOut;
      mLongestLeftOut = std::max(mLongestLeftOut, wallMilliseconds);
      return std::nullopt;
    }
    ++mLines;

    std::array<std::size_t, kFrameParts> order{};
    for (std::size_t index = 0U; index < kFrameParts; ++index) {
      order[index] = index;
    }
    std::stable_sort(order.begin(), order.end(), [&parts](const std::size_t a, const std::size_t b) {
      return parts[a].milliseconds > parts[b].milliseconds;
    });
    char text[96]{};
    std::snprintf(text, sizeof(text), "long frame, %.1f ms: ", wallMilliseconds);
    std::string line(text);
    bool first = true;
    for (const std::size_t index : order) {
      const FramePartTime& part = parts[index];
      if (!first && part.milliseconds < 1.0) {
        break;
      }
      std::snprintf(text, sizeof(text), "%s%s %.1f ms", first ? "" : ", ", kPartNames[index], part.milliseconds);
      line += text;
      if (part.calls > 1U) {
        std::snprintf(text, sizeof(text), " (%u)", part.calls);
        line += text;
      }
      first = false;
    }
    return line;
  }
} // namespace scfa::gal
