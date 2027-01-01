// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Engine addition: https://github.com/Draiget/scfa-re/issues/881
#pragma once

struct objc_class;

namespace platform::window::mac
{
  /**
   * Tells a player who quits from macOS that does.
   *
   * SDL makes one event of both, in `terminate:` of its application class
   * (https://github.com/libsdl-org/SDL/blob/release-3.4.18/src/video/cocoa/SDL_cocoaevents.m#L55-L59). From now on
   * `terminate:` calls `playerQuits` when the player asks, and does what it did when the system does.
   *
   * @param application  the class of the application object
   * @param playerQuits  called on the main thread, inside SDL's event pump
   */
  void TakeOverTerminate(objc_class* application, void (*playerQuits)());

  /**
   * The same for the application that runs; after SDL_Init, which makes it.
   */
  void TakeOverTerminate(void (*playerQuits)());
} // namespace platform::window::mac
