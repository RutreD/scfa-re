// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation (issue #1113, docs/graphics/RESOLUTION_AND_SIZE.md, "How it works"): the plan of
// the screen. What the player chose, the display and the graphics card go in, the sizes in effect come out, each with
// what decided it. Numbers alone, so each case is a test without a window.

#include <string>

#include "scfa/view/DisplayRecord.h"
#include "scfa/view/ScreenSpaces.h"

namespace scfa::view
{
  /**
   * @brief What the player chose, or left on Auto.
   */
  struct ScreenChoices
  {
    Extent resolution{};          // 0x0: the display's own, and in a window the window's
    bool switchesDisplay = false; // "Switch the display's mode"
    /**
     * @brief The 3D resolution as a share of the picture's sides, 1 at 100 %; 0 is Automatic and less is Default.
     */
    float worldShare = 1.0f;
    bool adaptive = false; // `worldShare` is then the largest one
  };

  /**
   * @brief What the graphics card and the system can do.
   */
  struct ScreenAbilities
  {
    bool fitsPicture = false;    // the renderer can bring a picture of any size into the window
    bool switchesDisplay = true; // the system lets a game change the display's mode
    bool defaultIsWhole = false; // the world is drawn at full size unless a share was chosen
    float largestShare = 1.0f;   // of the picture's sides, for a world drawn larger than it
  };

  /**
   * @brief Who brings a chosen resolution to the display.
   */
  enum class ResolutionBy
  {
    Window,  // nobody has to: the picture is as large as the window
    Fit,     // the game fits the picture into the window
    Display, // the display switches to it
    World,   // the display keeps its mode and the picture the window's size: it is the size of the 3D picture alone
  };

  /**
   * @brief What decided the 3D resolution.
   */
  enum class WorldShareBy
  {
    Choice,
    Default,
    Automatic,
    Adaptive, // it may be less in any frame
    Card,     // less than was chosen: the card does not take more
  };

  struct ScreenPlan
  {
    ScreenSpaces spaces;
    ResolutionBy resolutionBy = ResolutionBy::Window;
    float worldShare = 1.0f; // of the picture's sides, the largest that a frame has
    WorldShareBy worldShareBy = WorldShareBy::Choice;
    /**
     * @brief Where Interface size starts at Auto: pixels of the window to a unit of the interface. It is the display's
     * own scale, whatever the picture's size is.
     */
    float interfaceScale = 1.0f;

    friend bool operator==(const ScreenPlan&, const ScreenPlan&) noexcept = default;
  };

  /**
   * @brief Who brings a resolution to the display in full screen, before it is known how large the window gets.
   */
  [[nodiscard]] ResolutionBy WhoShowsResolution(const ScreenChoices& choices, const ScreenAbilities& can) noexcept;

  /**
   * @brief The sizes in effect, in a window of that size on that display.
   */
  [[nodiscard]] ScreenPlan ResolveScreen(
    const ScreenChoices& choices,
    const DisplayRecord& display,
    const ScreenAbilities& can,
    Extent window
  ) noexcept;

  /**
   * @brief A line for the log: each size, and what decided it.
   */
  [[nodiscard]] std::string Describe(const ScreenPlan& plan);
} // namespace scfa::view
