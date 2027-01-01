// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation (see UiPlacement.h).

#include "moho/ui/UiPlacement.h"

#include <optional>
#include <utility>

#include "moho/ui/UiRuntimeTypes.h"
#include "moho/ui/UiTransition.h"

namespace moho
{
  namespace
  {
    UiPlacement sHandling;               // of the control that handles an event now
    UiPlacement sDragged;                // of the one whose drag runs
    std::optional<float> sPixelsPerUnit; // of the window; none: a unit is a pixel of the picture
    float sEnlargement = 1.0f;           // of the picture in the window
    bool sCountsInWindow = false;

    [[nodiscard]] SMauiEventData InLayout(
      SMauiEventData event,
      const UiPlacement& placement
    ) noexcept
    {
      const math::Vector2f at = placement.ToLayout(event.mMousePos.x, event.mMousePos.y);
      event.mMousePos.x = at.x;
      event.mMousePos.y = at.y;
      return event;
    }
  } // namespace

  float UI_PixelsPerUnit() noexcept
  {
    if (sCountsInWindow) {
      return UI_WindowPixelsPerUnit();
    }
    return sPixelsPerUnit ? *sPixelsPerUnit / sEnlargement : 1.0f;
  }

  float UI_WindowPixelsPerUnit() noexcept
  {
    return sPixelsPerUnit.value_or(sEnlargement);
  }

  void UI_SetPictureEnlargement(
    const float enlargement
  ) noexcept
  {
    sEnlargement = enlargement;
  }

  void UI_CountInWindow(
    const bool inWindow
  ) noexcept
  {
    sCountsInWindow = inWindow;
  }

  float UI_PicturePixelAsDrawn() noexcept
  {
    return sCountsInWindow ? sEnlargement : 1.0f;
  }

  void UI_SetPixelsPerUnit(
    const std::optional<float> pixels
  ) noexcept
  {
    sPixelsPerUnit = pixels;
  }

  bool UI_HasPixelsPerUnit() noexcept
  {
    return sPixelsPerUnit.has_value();
  }

  float UI_PictureEnlargement() noexcept
  {
    return sEnlargement;
  }

  UiPlacement UI_PlacementOf(
    const CMauiControl* const control
  ) noexcept
  {
    if (control == nullptr) {
      return UiPlacement{};
    }
    return UI_PlacementInUnits(control).Under(UiPlacement{UI_PixelsPerUnit(), 0.0f, 0.0f});
  }

  UiPlacement UI_PlacementInUnits(
    const CMauiControl* const control
  ) noexcept
  {
    UiPlacement placement;
    if (!UI_HasPlacements()) {
      return placement;
    }
    for (const CMauiControl* c = control; c != nullptr; c = c->mParent) {
      if (c->mTransitions != nullptr) {
        placement = placement.Under(c->mTransitions->mPlacement);
      }
    }
    return placement;
  }

  bool UI_HitsOnScreen(
    CMauiControl* const control,
    const float x,
    const float y
  )
  {
    if (!UI_HasPlacements()) {
      const float pixels = UI_PixelsPerUnit();
      return control->HitTest(x / pixels, y / pixels);
    }
    const math::Vector2f at = UI_PlacementOf(control).ToLayout(x, y);
    return control->HitTest(at.x, at.y);
  }

  SMauiEventData UI_EventInLayout(
    const CMauiControl* const control,
    const SMauiEventData& event
  ) noexcept
  {
    return InLayout(event, UI_PlacementOf(control));
  }

  SMauiEventData UI_EventOnScreen(
    const CMauiControl* const control,
    const SMauiEventData& event
  ) noexcept
  {
    SMauiEventData onScreen = event;
    const math::Vector2f at = UI_PlacementOf(control).ToScreen(event.mMousePos.x, event.mMousePos.y);
    onScreen.mMousePos.x = at.x;
    onScreen.mMousePos.y = at.y;
    return onScreen;
  }

  UiEventPlacement::UiEventPlacement(
    const CMauiControl* const control
  ) noexcept
    : mBefore(std::exchange(sHandling, UI_PlacementOf(control)))
  {}

  UiEventPlacement::~UiEventPlacement()
  {
    sHandling = mBefore;
  }

  void UI_DragStarts() noexcept
  {
    sDragged = sHandling;
  }

  SMauiEventData UI_EventForDrag(
    const SMauiEventData& event
  ) noexcept
  {
    return InLayout(event, sDragged);
  }
} // namespace moho
