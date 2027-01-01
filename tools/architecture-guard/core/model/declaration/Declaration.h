// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
//
// What a module says of itself: its layers from the inside to the outside, their parts, and what each part may use.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace architecture_guard
{
  constexpr std::size_t kNone = static_cast<std::size_t>(-1);

  /**
   * Whom a line of the declaration is about: the module, or the layer or part that was named last above it.
   */
  enum class Owner : std::uint8_t
  {
    Module,
    Layer,
    Part
  };

  /**
   * A word that a declaration may say. Each rule brings those that it reads.
   */
  struct Word
  {
    std::string_view word;
    Owner owner;
    std::string_view onlyValue; ///< Empty for a word that takes any value.
    std::string_view means;
    bool ofLetters = false; ///< A value holds only what a name can: letters, digits and `_`.
  };

  struct Layer
  {
    std::string folder;
    int line;
    std::string duty;
  };

  struct Part
  {
    std::string folder; ///< From the module's root. Only files that lie directly in it are the part's.
    int line;
    std::size_t layer; ///< Or kNone when no layer stands above it.
    std::string duty;
  };

  /**
   * One word with one value. A line with several values gives an entry for each, one without gives an empty value.
   */
  struct Entry
  {
    std::string word;
    std::string value;
    int line;
    Owner owner;
    std::size_t at; ///< Which layer or part.
  };

  struct Declaration
  {
    std::string file;
    std::string root; ///< The folder of `file`: the module is what lies in it.
    std::string module;
    std::string duty;
    std::vector<Layer> layers;
    std::vector<Part> parts;
    std::vector<Entry> entries;
  };

  /**
   * The number of the part in `folder`, or kNone.
   */
  std::size_t PartIn(const Declaration& declaration, std::string_view folder);

  /**
   * Whether the declaration permits `value` by `word` to the part `part`: to itself, or to all parts of its layer.
   */
  bool Permits(const Declaration& declaration, std::size_t part, std::string_view word, std::string_view value);

  /**
   * Whether the declaration says `word` with `value` of the layer `layer`.
   */
  bool SaysOfLayer(const Declaration& declaration, std::size_t layer, std::string_view word, std::string_view value);

  /**
   * `path`, which begins at the project's root, as the declaration writes it: from the module's root.
   */
  std::string_view InModule(const Declaration& declaration, std::string_view path);
} // namespace architecture_guard
