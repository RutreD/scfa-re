// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation (issue #480): what the touch layer (TouchLayer.cpp) gives the touch scheme Griff's
// half in the engine (Griff.cpp), and what it reads of it. A call gives a task on the game's thread
// (src/platform/sdl/TouchSdl.h) in the order of the input, and a read takes what the game last published. Places are
// the picture's pixels. Any thread, unless it says otherwise.

#include <array>
#include <cstdint>
#include <vector>

namespace moho::griff::input
{
  /**
   * What the game says to the layer (Said): what a tap was, a group stored, the tick's clicks over, a drag it made a
   * pan or a formation of (or one that takes a waypoint along, which a second finger gives up as a formation), an
   * order's record for the undo and its end, whether the draft's rest is on FAF's UI, whether the handle's rest
   * distributes.
   */
  enum Said : int
  {
    kSaidTap = 1,
    kSaidGroupStored = 3,
    kSaidCommitted = 4,
    kSaidPan = 5,
    kSaidOrdered = 6,
    kSaidUndone = 7,
    kSaidFormation = 8,
    kSaidDraftRest = 9,
    kSaidDistributes = 10,
  };

  /**
   * A hint where FAF prints its own messages (griff.lua Hint): the layer's, a stroke given up.
   */
  constexpr int kHintCancelled = 13;

  /**
   * The undo's button as FAF's UI draws it (SetHud): none, offered, or tapped and waiting.
   */
  constexpr int kHudUndoNone = 0;
  constexpr int kHudUndoOffered = 1;
  constexpr int kHudUndoWaiting = 2;
  /**
   * With a finger on the draft's tick, its cross, the undo's button and the tick with Plus's +: the looks' bits above
   * the rail's two of each button.
   */
  constexpr int kHudHeldTick = 16;
  constexpr int kHudHeldCross = 32;
  constexpr int kHudHeldUndo = 64;
  constexpr int kHudHeldTickPlus = 128;
  /**
   * HudPlaces: five numbers for each of Box, Plus, the undo's button, the draft's tick, its cross and the tick with
   * Plus's +.
   */
  constexpr int kHudPiece = 5;
  constexpr int kHudPieces = 6;

  /**
   * Griff's sizes in the picture's pixels: the handle's radius, how far from its middle a finger is on it, its room
   * from the group's units and how far from its middle its arrow reaches; the tap help's reach and what counts as a
   * small control; how far beside a unit a tap picks it, without troops and with them; the speed a second under which
   * the camera's glide stops; how far from a finger the draft finds a deposit. Then Griff Enhanced's, nothing in plain
   * Griff: how far above a resting finger the draft's plan stands, how far beside an enemy or a wreck a finger is on
   * it, whether a drag takes the waypoint along that its rest marked, whether a group's circle takes a drag as the
   * handle does, how far around a further tap finds a unit of another kind, and how near the view's edge a finger that
   * draws moves the map on.
   */
  struct Sizes
  {
    float radius = 0;
    float touchRadius = 0;
    float gap = 0;
    float arrowReach = 0;
    float tapReach = 0;
    float tapSmallSide = 0;
    float nearReach = 0;
    float nearReachWithTroops = 0;
    float glideStop = 0;
    float depositReach = 0;
    float aimLift = 0;
    float pull = 0;
    /**
     * How far beside a building a route's line still attacks it (moho::griff::attack); 0: no route does.
     */
    float attackReach = 0;
    /**
     * How wide a line is at least that selects what it goes around (moho::griff::lasso); 0: none does.
     */
    float lasso = 0;
    bool dragsWaypoints = false;
    bool drawsFromGroups = false;
    float crowdReach = 0;
    float edge = 0;
  };

  /**
   * The scheme is on or off, with its sizes.
   */
  void SetGriff(bool on, const Sizes& sizes);
  /**
   * Where the layer's own pieces lie over the picture, boxes of left, top, right and bottom: the handle keeps clear of
   * them, and a gesture finds none of the game's under them.
   */
  void SetCovers(const int* boxes, int count);

  /**
   * The handle as the last frame placed it, with the free map's left, top and right at its middle, and the stroke last
   * answered for with what its end is on (stroke::kEnd).
   */
  struct Handle
  {
    bool shown = false;
    float x = 0;
    float y = 0;
    float groupX = 0;
    float groupY = 0;
    int count = 0;
    /**
     * It points at the group from elsewhere.
     */
    bool off = false;
    float freeLeft = 0;
    float freeTop = 0;
    float freeRight = 0;
    int stroke = 0;
    int strokeEnd = 0;
  };

  /**
   * The handle now; `shown` false when there is none, no room for it, or the scheme is off.
   */
  [[nodiscard]] Handle HandleNow();

  /**
   * Finger-down in picture pixels, against the last painted selection.
   */
  [[nodiscard]] bool OnSelectedUnit(int x, int y);

  /**
   * The number of the group whose circle takes a finger's drag at this place, as the last frame drew them; 0 where
   * there is none, and always without Sizes::drawsFromGroups.
   */
  [[nodiscard]] std::uint64_t CircleAt(int x, int y);

  /**
   * What the game said since the last call, three numbers each: a Said, and its two numbers.
   */
  [[nodiscard]] std::vector<std::array<int, 3>> TakeSaid();

  /**
   * Who hears that the game said something: called on the game's thread, after the word, outside any of the layer's
   * calls (a task of its own). Set once, before the game's input.
   */
  void SetListener(void (*heard)());

  // --- A finger's gestures (TouchInput::Mouse) -----------------------------------------------------------------------

  void Down(int x, int y, bool box);
  void SmartTap(int x, int y, int rail, int step, int baseX, int baseY, int tap);
  void Deselect();
  /**
   * Griff Enhanced: two fingers tapped a second time right after a Deselect: the selection is back, and FAF's
   * zoom-pop, its key action zoom_pop, at this place of the map.
   */
  void ZoomPop(int x, int y);
  /**
   * The camera goes to the selection, by a flight or at once.
   */
  void ToGroup(bool fly);
  /**
   * The group of this number (CircleAt) is the selection, for the route or the rest a finger begins on its circle.
   */
  void TakeCircle(std::uint64_t circle);
  void HandleRest(int rest);
  void Distribute();
  /**
   * A route's waypoints, `count` places as x, y pairs; `rail`: the kRail bits that count for it; `patrol`: a loop;
   * `stroke`: the number of the stroke that drew it (StrokeOnMap), whose places beyond the picture's edges count.
   */
  void Route(const int* places, int count, int rail, bool patrol, int stroke);
  /**
   * Griff Enhanced: a frame with a finger here that draws stroke number `stroke`, its points at these places
   * (TouchInput::Mouse::StrokeOnMap): the map goes on at the view's edge, and the points go with it. On the main
   * thread.
   */
  [[nodiscard]] bool StrokeOnMap(int stroke, float x, float y, float* xs, float* ys, int count);
  void StrokeHover(int x, int y, int stroke);
  void Drag(int x, int y, int nowX, int nowY, bool rested, int rail, int drag);
  /**
   * A pan's camera glides on at this velocity in the picture's pixels a second.
   */
  void DragEnd(int x, int y, float velocityX, float velocityY);
  void DragGiveUp(int x, int y);
  void RestTap(int x, int y, int rail);
  void Rest(int x, int y);
  void RestGone();
  void Pinch(bool start, int x, int y, int distance);
  void PinchEnd(float velocityX, float velocityY);
  /**
   * Plus held, or let go: Shift's key, in the order of the clicks.
   */
  void HoldShift(bool down);

  // --- The draft -----------------------------------------------------------------------------------------------------

  /**
   * The draft as the last frame drew it (platform::touch::Draft's numbers).
   */
  [[nodiscard]] std::vector<float> DraftShown();
  void DraftTap(int x, int y, int plan);
  void DraftLine(int phase, int x, int y);
  void DraftMove(int phase, int fromX, int fromY, int x, int y);
  void DraftAim(int phase, int x, int y);
  void DraftRest(int x, int y, int rest);
  void DraftBox(int x0, int y0, int x1, int y1);
  /**
   * The tick, with Plus counting or not.
   */
  void DraftCommit(bool plus);
  void DraftDrop();

  // --- FAF's UI's pieces (griffhud.lua) ------------------------------------------------------------------------------

  /**
   * A tap on the cross, Griff's Esc.
   */
  void Escape();
  /**
   * Whether the cross shows, as the last frame found Esc.
   */
  [[nodiscard]] bool Escapes();
  /**
   * What the player opened of FAF's that shows (platform::touch::Opened's numbers).
   */
  [[nodiscard]] std::vector<float> Opened();
  void Hint(int kind, int number);
  /**
   * How the rail's Box and Plus look (platform::touch::Rail::Look, two bits each, Box's first) with kHudHeld bits, the
   * undo's button (kHudUndo) and the part of its time left, which griffhud.lua draws.
   */
  void SetHud(int looks, int undo, float undoLeft);
  /**
   * Where griffhud.lua drew Box, Plus, the undo's button, the draft's tick, its cross and the tick with Plus's +:
   * left, top, right, bottom and 1 where something the player opened of FAF's lies over it, FAF's UI is hidden or (the
   * tick with Plus's +) griffhud.lua does not show it, for each.
   */
  [[nodiscard]] std::array<float, kHudPiece * kHudPieces> HudPlaces();
  /**
   * The undo's button was tapped for record `number`.
   */
  void Undo(int number);

  /**
   * Whether Griff's own clicks run, the draft's tick's or the undo's: the fingers rest meanwhile. Clicks that have
   * waited for a frame past their patience count as over.
   */
  [[nodiscard]] bool Clicking();
  /**
   * How many runs of Griff's own clicks have begun.
   */
  [[nodiscard]] int ClickRuns();
} // namespace moho::griff::input
