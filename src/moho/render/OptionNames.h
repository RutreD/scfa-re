// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <string>
#include <string_view>

/**
 * Added in our engine implementation: the words that the title of an option may use (issue #1113). The registry of
 * render features (RenderFeatures.h) and the rows built in Lua (data/scfa/lua/options/options.lua, `quantity`) name
 * what a row changes, and the tests ask TitleFault for every title.
 */
namespace moho::render
{
  /**
   * What an option changes, as far as its title has to say so.
   */
  enum class Quantity : int
  {
    Other = 0,  // none of the three below, and the title uses none of their words
    Resolution, // with how many pixels something is drawn: sharper and slower
    Size,       // how large something is on the display; the speed stays
    FrameRate
  };

  namespace names
  {
    /**
     * `title` in small letters; the words looked for are English.
     */
    [[nodiscard]] constexpr std::string Small(
      const std::string_view title
    )
    {
      std::string text(title);
      for (char& letter : text) {
        letter = letter >= 'A' && letter <= 'Z' ? static_cast<char>(letter - 'A' + 'a') : letter;
      }
      return text;
    }

    /**
     * Whether `text` has a word that begins with `start`.
     */
    [[nodiscard]] constexpr bool HasWordFrom(
      const std::string_view text,
      const std::string_view start
    )
    {
      for (std::size_t at = text.find(start); at != std::string_view::npos; at = text.find(start, at + 1)) {
        if (at == 0 || text[at - 1] < 'a' || text[at - 1] > 'z') {
          return true;
        }
      }
      return false;
    }
  } // namespace names

  /**
   * What is wrong with `title` for a row that changes `quantity`; empty when nothing is.
   *
   * GUARDED(behaviour): the title of an option says which quantity it changes, always with the same word.
   * - **Place:** https://github.com/Draiget/scfa-re/blob/master/docs/graphics/RESOLUTION_AND_SIZE.md#two-words
   * - **Right:** "resolution" for how many pixels are drawn, "size" for how large something is, "frame rate".
   * - **Never:** "scale". It has meant both, and a player can't tell whether it costs speed.
   * - **Use:** Feature::quantity, or `quantity` of a row in options.lua
   * - **Test:** OptionNames.EveryFeatureSaysWhatItChanges, LuaLauncherFiles.EveryRowBuiltInLuaSaysWhatItChanges
   */
  [[nodiscard]] constexpr std::string_view TitleFault(
    const std::string_view title,
    const Quantity quantity
  )
  {
    const std::string text = names::Small(title);
    if (names::HasWordFrom(text, "scale") || names::HasWordFrom(text, "scaling")) {
      return "says \"scale\", which can mean a resolution or a size";
    }
    const auto says = [&](const std::string_view word, const Quantity its) {
      return names::HasWordFrom(text, word) == (quantity == its);
    };
    if (!says("resolution", Quantity::Resolution)) {
      return "\"resolution\" is the word of a row that changes one, and of no other";
    }
    if (!says("size", Quantity::Size)) {
      return "\"size\" is the word of a row that changes one, and of no other";
    }
    if (!says("frame rate", Quantity::FrameRate)) {
      return "\"frame rate\" is the word of a row that changes one, and of no other";
    }
    return {};
  }
} // namespace moho::render
