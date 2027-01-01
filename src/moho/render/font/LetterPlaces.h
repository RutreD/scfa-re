// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation (issue #1113): where the letters of a text stand that is measured by one font and
// drawn by the same face at another size.
#pragma once

#include <cstddef>
#include <vector>

namespace moho
{
  /**
   * Each word starts and ends where the measuring font has it. Inside a word the letters take the drawing font's
   * proportions: the measuring one's whole-pixel widths, enlarged, would leave gaps of different sizes between them.
   */
  class LetterPlaces
  {
  public:
    struct Letter
    {
      char32_t glyph = 0;
      float place = 0.0f; // from the text's start, in the measuring font's units
    };

    void Clear()
    {
      mLetters.clear();
      mFirst = 0;
      mStart = mMeasured = mDrawn = 0.0f;
    }

    /**
     * @param measured The letter's advance in the font that measures the text.
     * @param drawn Its advance in the font that draws it, in any unit.
     */
    void Add(
      const char32_t glyph,
      const float measured,
      const float drawn
    )
    {
      if (glyph == U' ') {
        EndWord();
        mLetters.push_back({glyph, mStart});
        mFirst = mLetters.size();
        mStart += measured;
        return;
      }
      mLetters.push_back({glyph, mDrawn});
      mMeasured += measured;
      mDrawn += drawn;
    }

    /**
     * Ends the last word; after it, Letters() and Advance() are the whole text's.
     */
    void EndWord()
    {
      const float stretch = mDrawn > 0.0f ? mMeasured / mDrawn : 0.0f;
      for (; mFirst < mLetters.size(); ++mFirst) {
        mLetters[mFirst].place = mStart + mLetters[mFirst].place * stretch;
      }
      mStart += mMeasured;
      mMeasured = mDrawn = 0.0f;
    }

    [[nodiscard]] const std::vector<Letter>& Letters() const noexcept
    {
      return mLetters;
    }

    /**
     * Where the letter after the first `count` ones starts; the text's end when there is none.
     */
    [[nodiscard]] float PlaceAfter(
      const std::size_t count
    ) const noexcept
    {
      return count < mLetters.size() ? mLetters[count].place : Advance();
    }

    /**
     * How many letters end at `place` or before it.
     */
    [[nodiscard]] std::size_t CountUntil(
      const float place
    ) const noexcept
    {
      std::size_t count = 0;
      while (count < mLetters.size() && PlaceAfter(count + 1) <= place) {
        ++count;
      }
      return count;
    }

    [[nodiscard]] float Advance() const noexcept
    {
      return mStart;
    }

  private:
    std::vector<Letter> mLetters;
    std::size_t mFirst = 0; // the word's first letter
    float mStart = 0.0f;    // where the word starts
    float mMeasured = 0.0f; // the word so far, by each font
    float mDrawn = 0.0f;
  };
} // namespace moho
