// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "scfa/view/ResolveScreen.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "scfa/view/RenderShare.h"

namespace scfa::view
{
  namespace
  {
    [[nodiscard]] bool HasArea(
      const Extent extent
    ) noexcept
    {
      return extent.width > 0 && extent.height > 0;
    }

    [[nodiscard]] const char* NameOf(
      const ResolutionBy by
    ) noexcept
    {
      switch (by) {
      case ResolutionBy::Fit:
        return "the resolution chosen";
      case ResolutionBy::Display:
        return "the display switched to it";
      case ResolutionBy::World:
        return "the window's, the resolution chosen is the world's alone";
      case ResolutionBy::Window:
        break;
      }
      return "the window's";
    }

    [[nodiscard]] const char* NameOf(
      const WorldShareBy by
    ) noexcept
    {
      switch (by) {
      case WorldShareBy::Default:
        return "Default";
      case WorldShareBy::Automatic:
        return "about 1.5 million pixels";
      case WorldShareBy::Adaptive:
        return "at most, Adaptive";
      case WorldShareBy::Card:
        return "all that the graphics card takes";
      case WorldShareBy::Choice:
        break;
      }
      return "chosen";
    }

    [[nodiscard]] int Percent(
      const float share
    ) noexcept
    {
      return static_cast<int>(std::lround(100.0f * share));
    }
  } // namespace

  ResolutionBy WhoShowsResolution(
    const ScreenChoices& choices,
    const ScreenAbilities& can
  ) noexcept
  {
    if (!HasArea(choices.resolution)) {
      return ResolutionBy::Window;
    }
    if (!can.switchesDisplay) {
      return ResolutionBy::World;
    }
    return can.fitsPicture && !choices.switchesDisplay ? ResolutionBy::Fit : ResolutionBy::Display;
  }

  ScreenPlan ResolveScreen(
    const ScreenChoices& choices,
    const DisplayRecord& display,
    const ScreenAbilities& can,
    const Extent window
  ) noexcept
  {
    ScreenPlan plan;
    plan.resolutionBy = WhoShowsResolution(choices, can);
    // A display that switched has a window of the resolution's size on it.
    plan.spaces = ScreenSpaces(window, plan.resolutionBy == ResolutionBy::Fit ? choices.resolution : window);
    if (plan.resolutionBy == ResolutionBy::Fit && !plan.spaces.Fitted()) {
      plan.resolutionBy = ResolutionBy::Window;
    }

    const Extent picture = plan.spaces.Picture();
    const PictureSizeShare chosen = plan.resolutionBy == ResolutionBy::World
      ? PictureShare(choices.resolution.width, choices.resolution.height, picture.width, picture.height)
      : PictureSizeShare{};
    const float asked = choices.worldShare < 0.0f && can.defaultIsWhole ? chosen.ofWindow
                                                                        : RequestedRenderScale(
                                                                            choices.worldShare,
                                                                            chosen,
                                                                            picture.width,
                                                                            picture.height,
                                                                            static_cast<float>(picture.width),
                                                                            static_cast<float>(picture.height)
                                                                          );
    plan.worldShare = RenderScaleWithin(asked, chosen);
    plan.worldShareBy = choices.adaptive ? WorldShareBy::Adaptive
      : choices.worldShare < 0.0f        ? WorldShareBy::Default
      : choices.worldShare == 0.0f       ? WorldShareBy::Automatic
                                         : WorldShareBy::Choice;
    if (const float most = std::max(can.largestShare, 1.0f); plan.worldShare > most) {
      plan.worldShare = most;
      plan.worldShareBy = WorldShareBy::Card;
    }

    plan.interfaceScale = display.scale > 0.0f ? display.scale : 1.0f;
    return plan;
  }

  std::string Describe(
    const ScreenPlan& plan
  )
  {
    const Extent window = plan.spaces.Window();
    const Extent picture = plan.spaces.Picture();
    const Area area = plan.spaces.PictureArea();
    std::string place;
    if (plan.spaces.Fitted()) {
      char at[80];
      std::snprintf(at, sizeof(at), " at %d,%d %dx%d", area.x, area.y, area.width, area.height);
      place = at;
    }
    char text[320];
    std::snprintf(
      text,
      sizeof(text),
      "window %dx%d; picture %dx%d (%s)%s; world %d %% (%s); interface at Auto %d %% (the display's scale)",
      window.width,
      window.height,
      picture.width,
      picture.height,
      NameOf(plan.resolutionBy),
      place.c_str(),
      Percent(plan.worldShare),
      NameOf(plan.worldShareBy),
      Percent(plan.interfaceScale)
    );
    return text;
  }
} // namespace scfa::view
