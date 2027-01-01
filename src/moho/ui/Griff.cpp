// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation (issue #480): Griff, the touch scheme (docs/playing/TOUCH_CONTROLS.md "Griff",
// TouchInput): what its gestures do in the game, and where the handle over the selection goes. FAF's Lua reports each
// frame where the selection is on the screen (data/scfa/modules/lua/ui/griff/griff.lua); the handle goes beside it
// where the map is free, and the touch layer reads it to draw it and to know a finger on it (GriffInput.h,
// TouchLayer.cpp). A gesture's clicks are a mouse's, and Plus is the keyboard's Shift: FAF decides what they order, as
// for a mouse, and each click picks what is under it at its own place (CUIWorldView::HandleEvent). The camera moves as
// the UI moves it (griff.lua: its glide, its flight to the group, the pinch), not the simulation. They come to the main
// thread as tasks, in the order of the rest of the input (src/platform/sdl/TouchSdl.h). The draft holds buildings
// planned at world places (GriffDraft.h) until the tick orders them by FAF's build mode and a mouse's click per plan.
// What a gesture orders is watched (griff.lua), for the undo that takes it back where that saves work (GriffUndo.h),
// with FAF's own inputs again; FAF's own feedback blip marks each order's place. All Griff shows lives in FAF's UI, in
// FAF's look: the rail's buttons, the undo's and the draft's tick and cross as FAF's order buttons, the hints where FAF
// prints its messages, the waypoint a resting finger marked (griffhud.lua); the handle, a resting finger's ring, a
// stroke, the draft's plans as FAF's build preview ghosts and Box's box (griffmap.lua, GriffShown.cpp); the groups'
// icons (griffgroups.lua). While the draft is open the map's view draws the ground each building takes as FAF's build
// mode does (GriffSkirts.h, DraftSkirts). The touch layer keeps the fingers and says how the buttons look (Griff_Hud).

#include "moho/ui/GriffInput.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <exception>
#include <iterator>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include <Windows.h>

#include "moho/ui/GriffAttack.h"
#include "moho/ui/GriffCameraClear.h"
#include "moho/ui/GriffCamera.h"
#include "moho/ui/GriffCrowd.h"
#include "moho/ui/GriffDraft.h"
#include "moho/ui/GriffEdge.h"
#include "moho/ui/GriffGroups.h"
#include "moho/ui/GriffLasso.h"
#include "moho/ui/GriffPlace.h"
#include "moho/ui/GriffSkirts.h"
#include "moho/ui/GriffTap.h"
#include "moho/ui/GriffUndo.h"

#include "moho/ui/GriffShown.h"
#include "moho/ui/TouchClicks.h"
#include "moho/ui/TouchMouse.h"
#include "platform/sdl/TouchSdl.h"
#include "moho/ui/TouchTaskPlaces.h"
#include "moho/ui/TouchWorldView.h"
#include "scfa/core/utils/Logging.h"
#include "moho/command/CommandIssueHelper.h"
#include "moho/command/UserCommandQueue.h"
#include "moho/command/UserTarget.h"
#include "moho/console/CConCommand.h"
#include "moho/lua/CScrLuaBinder.h"
#include "moho/render/camera/CameraImpl.h"
#include "moho/resource/blueprints/RMeshBlueprint.h"
#include "moho/resource/blueprints/RUnitBlueprint.h"
#include "moho/sim/CFormation.h"
#include "moho/sim/CWldSession.h"
#include "moho/sim/PlannedFactoryProxy.h"
#include "moho/sim/UserArmy.h"
#include "moho/ui/UiPrivate.h"
#include "moho/unit/core/UserUnit.h"

/**
 * The window system's touch host (src/platform/sdl/TouchSdl.h).
 */
namespace host = platform::window::touch;

namespace moho
{
  /**
   * CWldSessionRender.cpp's: the size of the strategic icons (FAF's option strat_icon_scale).
   */
  extern float ui_StrategicIconScale;
} // namespace moho

namespace
{
  using moho::griff::place::Box;
  using moho::griff::tap::kRailBox;
  using moho::griff::tap::kRailQueue;
  using moho::touch::task::Argument;
  using moho::touch::task::Coordinate;
  using moho::touch::task::Places;
  using moho::touch::task::SignedCoordinate;

  /**
   * The session's selected units: the user units of its selection (CWldSession::GetSelection), as the PC's commands
   * take it.
   */
  [[nodiscard]] std::vector<moho::UserUnit*> SelectedUnits(
    const moho::CWldSession& session
  )
  {
    std::vector<moho::UserUnit*> units;
    for (moho::UserEntity* const entity : session.GetSelection()) {
      if (moho::UserUnit* const unit = entity != nullptr ? entity->IsUserUnit() : nullptr; unit != nullptr) {
        units.push_back(unit);
      }
    }
    return units;
  }

  /**
   * The unit that is the whole selection, by its id; none where nothing or more is selected.
   */
  [[nodiscard]] std::optional<int> OnlySelected(
    const moho::CWldSession& session
  )
  {
    const std::vector<moho::UserUnit*> units = SelectedUnits(session);
    return units.size() == 1 ? std::optional<int>(static_cast<int>(units.front()->mParams.mEntityId)) : std::nullopt;
  }

  /**
   * TouchInput::kStep: a tap's step on its ladder.
   */
  constexpr int kStepTap = 0;
  constexpr int kStepAgain = 1;
  constexpr int kStepAllOfType = 2;
  constexpr int kStepAttackMove = 3;
  constexpr int kStepAllMobile = 4;
  constexpr int kStepTypeInView = 5;
  constexpr int kStepGroupAgain = 6;

  /**
   * TouchInput::kTap: what a tap was, for its ladder.
   */
  constexpr int kTapUi = 1;
  constexpr int kTapOwn = 2;
  constexpr int kTapGround = 3;
  constexpr int kTapEmpty = 4;
  constexpr int kTapOther = 5;
  constexpr int kTapGroup = 6;

  /**
   * The stroke's ends (platform::touch::stroke::kEnd) that the game decides, and its flag for FAF's attack-move armed;
   * griff.lua's StrokeKind answers the others.
   */
  constexpr int kEndPanel = 8;
  constexpr int kEndMinimap = 9;
  constexpr int kEndAttackMove = 64;

  /**
   * What the game says to the touch layer (moho::griff::input::Said).
   */
  constexpr int kSaidTap = moho::griff::input::kSaidTap;
  constexpr int kSaidGroupStored = moho::griff::input::kSaidGroupStored;
  constexpr int kSaidCommitted = moho::griff::input::kSaidCommitted;
  constexpr int kSaidPan = moho::griff::input::kSaidPan;
  constexpr int kSaidOrdered = moho::griff::input::kSaidOrdered;
  constexpr int kSaidUndone = moho::griff::input::kSaidUndone;
  constexpr int kSaidFormation = moho::griff::input::kSaidFormation;
  constexpr int kSaidDraftRest = moho::griff::input::kSaidDraftRest;
  constexpr int kSaidDistributes = moho::griff::input::kSaidDistributes;

  /**
   * The hints: griff.lua's Hint words them where FAF prints its own messages. The control groups' (10 to 12) come from
   * their hook, the stroke's Cancelled from the touch layer.
   */
  constexpr int kHintNoFreeResource = 1;
  constexpr int kHintTaken = 2;
  constexpr int kHintFull = 3;
  constexpr int kHintNoPlan = 4;
  constexpr int kHintNoEngineer = 5;
  constexpr int kHintAllOnBuildings = 6;
  constexpr int kHintSomeOnBuildings = 7;
  constexpr int kHintFirstTickOrCross = 8;
  constexpr int kHintNotOrdered = 9;
  constexpr int kHintCancelled = 13;
  constexpr int kHintUndoneInPart = 14;
  constexpr int kHintNotUndone = 15;
  constexpr int kHintNotDeleted = 16;

  /**
   * A draft gesture's phase (TouchInput::kDraftShow, kDraftEnd, kDraftAbort).
   */
  constexpr int kDraftShow = 0;
  constexpr int kDraftEnd = 1;
  constexpr int kDraftAbort = 2;

  /**
   * The answer of TapKind in griff.lua.
   */
  constexpr int kOwnUnit = 1;
  constexpr int kSelection = 2;
  constexpr int kUnitUnder = 4;
  constexpr int kTroopsSelected = 8;
  constexpr int kMoveOrder = 16;
  constexpr int kMobileSelected = 32;

  /**
   * What a rest and a drag on the ground give with mobile units selected: FAF's formation, the right button's drag
   * (true, Griff v4), or a selection box, as with nothing selected (false). The user has not decided which yet
   * (2026-11-15): this is the one place that chooses. A selection without mobile units (factories alone) boxes either
   * way, and the rest's lift is FAF's right click there either way.
   */
  constexpr bool kRestDragGivesFormation = true;

  /**
   * The ring of the handle's rest whose lift gives FAF's Distribute orders (moho::griff::tap::RestLook): its drag is
   * the handle's route, a move, so the formation's.
   */
  constexpr moho::griff::tap::RestLook kRestDistribute = moho::griff::tap::RestLook::kFormation;

  /**
   * griff.lua's yes and no for Ask, whose 0 is no answer.
   */
  constexpr int kYes = 2;

  /**
   * The answer of Pulls in griff.lua.
   */
  constexpr int kPullsEnemies = 1;
  constexpr int kPullsWrecks = 2;

  constexpr char kGriffLua[] = "UI_Lua import('/scfa/modules/lua/ui/griff/griff.lua').";
  constexpr char kTapKind[] = "UI_Lua import('/scfa/modules/lua/ui/griff/griff.lua').TapKind()";
  constexpr char kTapForKey[] = "UI_Lua import('/scfa/modules/lua/ui/griff/griff.lua').TapForKey()";
  constexpr char kTroops[] = "UI_Lua import('/scfa/modules/lua/ui/griff/griff.lua').Troops()";
  constexpr char kPulls[] = "UI_Lua import('/scfa/modules/lua/ui/griff/griff.lua').Pulls()";
  constexpr char kStrokeKind[] = "UI_Lua import('/scfa/modules/lua/ui/griff/griff.lua').StrokeKind()";
  constexpr char kStartAttackMove[] = "UI_Lua import('/scfa/modules/lua/ui/griff/griff.lua').StartAttackMove()";
  constexpr char kAttackMoveArmed[] = "UI_Lua import('/scfa/modules/lua/ui/griff/griff.lua').AttackMoveArmed()";
  constexpr char kOffersPatrol[] = "UI_Lua import('/scfa/modules/lua/ui/griff/griff.lua').OffersPatrol()";
  constexpr char kStartPatrol[] = "UI_Lua import('/scfa/modules/lua/ui/griff/griff.lua').StartPatrol()";
  constexpr char kEndCommandMode[] = "UI_Lua import('/scfa/modules/lua/ui/griff/griff.lua').EndCommandMode()";
  constexpr char kShiftLetGo[] = "UI_Lua import('/scfa/modules/lua/ui/griff/griff.lua').ShiftLetGo()";
  constexpr char kDeselect[] = "UI_Lua import('/scfa/modules/lua/ui/griff/griff.lua').Deselect()";
  constexpr char kStopCamera[] = "UI_Lua import('/scfa/modules/lua/ui/griff/griff.lua').StopCamera()";
  constexpr char kPinchEnd[] = "UI_Lua import('/scfa/modules/lua/ui/griff/griff.lua').PinchEnd()";
  constexpr char kTypeInView[] = "UI_Lua import('/scfa/modules/lua/ui/griff/griff.lua').SelectTypeInView()";
  constexpr char kDraftEnded[] = "UI_Lua import('/scfa/modules/lua/ui/griff/griff.lua').DraftEnded()";
  constexpr char kDraftBack[] = "UI_Lua import('/scfa/modules/lua/ui/griff/griff.lua').DraftBack()";
  constexpr char kCommitBegin[] = "UI_Lua import('/scfa/modules/lua/ui/griff/griff.lua').CommitBegin()";
  constexpr char kCommitEnd[] = "UI_Lua import('/scfa/modules/lua/ui/griff/griff.lua').CommitEnd()";
  constexpr char kLookBack[] = "UI_Lua import('/scfa/modules/lua/ui/griff/griff.lua').LookBack()";
  constexpr char kUndoBegin[] = "UI_Lua import('/scfa/modules/lua/ui/griff/griff.lua').UndoBegin()";
  constexpr char kUndoEnd[] = "UI_Lua import('/scfa/modules/lua/ui/griff/griff.lua').UndoEnd()";
  /**
   * FAF's key actions select_all_units_of_same_type and, with MOBILE for its ALLUNITS (a rough grab of the army,
   * not the base), select_all_onscreen.
   */
  constexpr char kAllOfType[] = "UI_ExpandCurrentSelection";
  constexpr char kAllMobile[] = "UI_SelectByCategory +inview MOBILE";
  /**
   * FAF's key action spreadattack, G (its shift_spreadattack, Shift-G, has the same): Distribute orders
   * (keyactions.lua).
   */
  constexpr char kDistributeOrders[] =
    "UI_Lua import(\"/lua/ui/game/hotkeys/distribute-queue.lua\").DistributeOrders(true)";

  // --- What the touch layer has set, in the picture's pixels ---------------------------------------

  std::atomic<bool> gOn{false};
  /**
   * The handle's radius, how far from its middle a finger is on it, its room from the group's units, and how far from
   * its middle the tip of its arrow at a group elsewhere is.
   */
  std::atomic<float> gRadius{0};
  std::atomic<float> gTouchRadius{0};
  std::atomic<float> gGap{0};
  std::atomic<float> gArrowReach{0};
  /**
   * The tap help's reach and what counts as a small control (TouchLayer.cpp kTapReachMm, kTapSmallMm).
   */
  std::atomic<float> gTapReach{0};
  std::atomic<float> gTapSmallSide{0};
  /**
   * How far beside a unit a tap picks it: without troops selected, and with them.
   */
  std::atomic<float> gNearReach{0};
  std::atomic<float> gNearReachWithTroops{0};
  /**
   * Griff Enhanced's, nothing in plain Griff (moho::griff::input::Sizes): how far above a resting finger the draft's
   * plan stands, how far beside an enemy or a wreck a finger is on it, whether a drag takes a marked waypoint along,
   * whether a drag from a group's circle draws its route, and how far around a further tap finds a unit of another
   * kind.
   */
  std::atomic<float> gAimLift{0};
  std::atomic<float> gPull{0};
  /**
   * How far beside a building a route's line still attacks it (moho::griff::attack). 0: no route does.
   */
  std::atomic<float> gAttackReach{0};
  std::atomic<bool> gDragsWaypoints{false};
  std::atomic<bool> gDrawsFromGroups{false};
  std::atomic<float> gCrowdReach{0};
  /**
   * How near the view's edge a finger's box or waypoint moves the map on (moho::griff::edge). 0: nowhere.
   */
  std::atomic<float> gEdgeZone{0};
  /**
   * The speed a second under which the camera's glide stops.
   */
  std::atomic<float> gGlideStop{0};
  /**
   * How far from a finger the draft looks for a free deposit for an extractor.
   */
  std::atomic<float> gDepositReach{0};

  /**
   * The touch layer's own pieces over the picture (moho::griff::input::SetCovers): the draft's tick and cross, and the
   * place of the undo's button a moment after it went (FAF's UI holds the button itself, and the rail's). A finger on
   * one is the touch layer's: the handle keeps clear of them, and nothing of the game's lies under them for a gesture,
   * as under FAF's panels.
   */
  std::mutex gCoversMutex;
  std::vector<Box> gCovers;

  [[nodiscard]] bool Covered(
    const float x,
    const float y
  )
  {
    const std::lock_guard<std::mutex> lock(gCoversMutex);
    return std::any_of(gCovers.begin(), gCovers.end(), [x, y](const Box& cover) {
      return cover.Contains(x, y);
    });
  }

  [[nodiscard]] bool Covered(
    const int x,
    const int y
  )
  {
    return Covered(static_cast<float>(x), static_cast<float>(y));
  }

  /**
   * What the player opened of FAF's that shows, as griff.lua reports it where it changed (opened.lua): its windows,
   * its popups, the multifunction panel's dropouts and the tabs' content, left, top, right and bottom of each in the
   * picture's pixels. The touch layer's pieces step aside from them (moho::griff::input::Opened).
   */
  std::mutex gOpenedMutex;
  std::vector<float> gOpened;

  // --- What the game says to the touch layer -----------------------------------------------------

  std::mutex gSaidMutex;
  std::deque<std::array<int, 3>> gSaid;
  /**
   * Who hears it (moho::griff::input::SetListener).
   */
  std::atomic<void (*)()> gHeard{nullptr};

  void HeardTask(
    const Argument
  )
  {
    if (void (*const heard)() = gHeard.load()) {
      heard();
    }
  }

  /**
   * The touch layer hears it in a task of its own (moho::griff::input::TakeSaid), after the task that says it.
   */
  void Say(
    const int what,
    const int first,
    const int second
  )
  {
    {
      const std::lock_guard<std::mutex> lock(gSaidMutex);
      gSaid.push_back({what, first, second});
    }
    host::RunNewestOnGameThread(&HeardTask, 0);
  }

  // --- The map ----------------------------------------------------------------------------------

  [[nodiscard]] moho::CMauiControl* UiRoot()
  {
    return moho::g_UIManager != nullptr && !moho::g_UIManager->mFrames.Empty() ? moho::g_UIManager->mFrames[0].get()
                                                                               : nullptr;
  }

  [[nodiscard]] moho::CMauiControl* InputRoot()
  {
    moho::CMauiControl* const capture = ResolveTopInputCaptureControl();
    return capture != nullptr ? capture : UiRoot();
  }

  /**
   * The world view a press here comes to, the minimap's too, or none where the UI over it takes it: a press goes on to
   * the parents, past what does not take it, such as a marker on the map. None under the touch layer's own pieces.
   */
  [[nodiscard]] moho::CUIWorldView* WorldViewAt(
    const float x,
    const float y
  )
  {
    moho::CMauiControl* const root = InputRoot();
    if (root == nullptr || Covered(x, y)) {
      return nullptr;
    }
    for (moho::CMauiControl* control = moho::CMauiControl::GetTopmostControl(root, x, y); control != nullptr;
         control = control->GetParent()) {
      if (auto* const view = dynamic_cast<moho::CUIWorldView*>(control)) {
        return view;
      }
    }
    return nullptr;
  }

  /**
   * Whether a press here comes to the map itself: not to a panel over it, not to the minimap.
   */
  [[nodiscard]] bool OnMap(
    const float x,
    const float y
  )
  {
    moho::CUIWorldView* const view = WorldViewAt(x, y);
    return view != nullptr && !view->IsMiniMap();
  }

  /**
   * Whether the fingers move the camera here: while the game goes on, and after its end on the map, which a replay
   * that is over, or a game the player stays in, still shows to be looked over.
   */
  [[nodiscard]] bool CameraAt(
    const int x,
    const int y
  )
  {
    return moho::UI_GamePlaying() || OnMap(static_cast<float>(x), static_cast<float>(y));
  }

  /**
   * The view whose camera the fingers move from here (src/moho/ui/GriffCamera.h): the right one of FAF's split screen
   * where the place is on it, else the main one, also on the minimap and on a panel over the map.
   */
  [[nodiscard]] moho::griff::camera::View CameraViewAt(
    const int x,
    const int y
  )
  {
    moho::CUIWorldView* const view = WorldViewAt(static_cast<float>(x), static_cast<float>(y));
    const moho::CameraImpl* const camera = view != nullptr ? view->GetCamera() : nullptr;
    return moho::griff::camera::ViewOfCamera(camera != nullptr ? camera->mName.c_str() : "");
  }

  /**
   * Whether a press here comes to a Checkbox of FAF's, which acts on the press (moho::griff::tap::DragPressesNothing):
   * the control under it or a parent whose Lua object has Checkbox's ToggleCheck (maui/checkbox.lua).
   */
  [[nodiscard]] bool PressComesToCheckbox(
    const float x,
    const float y
  )
  {
    moho::CMauiControl* const root = InputRoot();
    return root != nullptr &&
      moho::griff::tap::DragPressesNothing(
             moho::CMauiControl::GetTopmostControl(root, x, y), [](moho::CMauiControl* const control) {
      return control->GetParent();
    }, [](moho::CMauiControl* const control) {
      LuaPlus::LuaObject toggle;
      control->FindScript(&toggle, "ToggleCheck");
      return toggle.IsFunction();
    }
      );
  }

  /**
   * Whether FAF's Lua has armed a command mode, which the next click on the map gives. Only with the session's UI up.
   */
  [[nodiscard]] bool CommandModeArmed()
  {
    moho::UICommandModeData mode{};
    moho::UI_GetCommandMode(mode);
    return !mode.mMode.empty();
  }

  /**
   * FAF's attack-move mode for the next click, as its orders panel's button arms it, where that button is offered for
   * the selection (griff.lua StartAttackMove): whether it is armed. With none armed before.
   */
  [[nodiscard]] bool ArmAttackMove()
  {
    moho::CON_Execute(kStartAttackMove);
    return CommandModeArmed();
  }

  /**
   * FAF's patrol mode for the next click, as its orders panel's button arms it (griff.lua StartPatrol): whether it is
   * armed.
   */
  [[nodiscard]] bool ArmPatrol()
  {
    moho::CON_Execute(kStartPatrol);
    return CommandModeArmed();
  }

  /**
   * Runs a function of griff.lua, `format` with up to four numbers, as its console command.
   */
  void CallGriff(
    const char* const format,
    const int first,
    const int second,
    const int third,
    const int fourth = 0
  )
  {
    char call[96];
    std::snprintf(call, sizeof call, format, first, second, third, fourth);
    char command[160];
    std::snprintf(command, sizeof command, "%s%s", kGriffLua, call);
    moho::CON_Execute(command);
  }

  /**
   * A hint of Griff's (kHint, with its number where it counts), where FAF prints its own messages (griff.lua Hint),
   * while the session's UI is up. On the game's thread.
   */
  void Hint(
    const int kind,
    const int number = 0
  )
  {
    if (moho::UI_GamePlaying()) {
      CallGriff("Hint(%d, %d)", kind, number, 0);
    }
  }

  // --- The handle -------------------------------------------------------------------------------

  /**
   * A control's box as its layout last worked it out; false where it has not since it last changed. Only FAF's own use
   * works a layout out: from here it could come before FAF has laid the control out.
   */
  [[nodiscard]] bool LaidOutBox(
    moho::CMauiControl* const control,
    Box& box
  )
  {
    const auto cached = [](const moho::CScriptLazyVar_float& lazy, float& value) {
      if (lazy.m_state == nullptr) {
        return false;
      }
      const LuaPlus::LuaObject number = lazy.GetByIndex(1);
      if (!number.IsNumber()) {
        return false;
      }
      value = static_cast<float>(number.GetNumber());
      return true;
    };
    return cached(control->mLeftLV, box.left) && cached(control->mTopLV, box.top) &&
      cached(control->mRightLV, box.right) && cached(control->mBottomLV, box.bottom);
  }

  /**
   * The free map for the handle: the main map of this view, less what lies over it where the handle would hide it and
   * a finger on the handle would be another's: FAF's panels.
   */
  [[nodiscard]] moho::griff::place::FreeMap FreeMapOver(
    const Box& view,
    moho::CUIWorldView** const mainMap = nullptr,
    std::vector<Box>* const fafs = nullptr
  )
  {
    if (mainMap != nullptr) {
      *mainMap = nullptr;
    }
    moho::CMauiControl* const root = UiRoot();
    if (root == nullptr) {
      return {};
    }
    struct Seen
    {
      Box box;
      float depth;
    };
    std::vector<Seen> seen;
    // What is drawn on a map, as a label over a unit, or is a part of the minimap: the walk comes to a parent first.
    std::unordered_set<const moho::CMauiControl*> onAMap;
    const float middleX = (view.left + view.right) / 2;
    const float middleY = (view.top + view.bottom) / 2;
    bool found = false;
    float mapDepth = 0;
    for (moho::CMauiControl* control = root; control != nullptr; control = control->DepthFirstSuccessor(root)) {
      const moho::CMauiControl* const parent = control->GetParent();
      if (
        parent != nullptr && (onAMap.count(parent) != 0 || dynamic_cast<const moho::CUIWorldView*>(parent) != nullptr)
      ) {
        onAMap.insert(control);
        continue;
      }
      // What cannot be seen covers nothing, such as a panel that stands faded out; nor does what is not laid out yet.
      if (control->IsHidden() || control->GetAlpha() <= 0) {
        continue;
      }
      Box box;
      if (auto* const map = dynamic_cast<moho::CUIWorldView*>(control); map != nullptr && !map->IsMiniMap()) {
        if (!found && LaidOutBox(map, box) && box.Contains(middleX, middleY)) {
          found = true;
          mapDepth = map->mDepth;
          if (mainMap != nullptr) {
            *mainMap = map;
          }
        }
        continue;
      }
      const bool drawsNothing = control->IsHitTestDisabled() &&
        (dynamic_cast<moho::CMauiGroup*>(control) != nullptr || dynamic_cast<moho::CMauiFrame*>(control) != nullptr);
      if (drawsNothing || !LaidOutBox(control, box)) {
        continue;
      }
      seen.push_back(Seen{box, control->mDepth});
    }
    if (!found) {
      return {};
    }
    std::vector<Box> covers;
    for (const Seen& over : seen) {
      if (over.depth >= mapDepth) {
        covers.push_back(over.box);
      }
    }
    if (fafs != nullptr) {
      *fafs = covers;
    }
    {
      const std::lock_guard<std::mutex> lock(gCoversMutex);
      covers.insert(covers.end(), gCovers.begin(), gCovers.end());
    }
    return moho::griff::place::FreeMap(view, std::move(covers));
  }

  struct Handle
  {
    bool shown = false;
    /**
     * Not beside the group, which is out of view or under a panel: the handle points at it.
     */
    bool off = false;
    float x = 0;
    float y = 0;
    float groupX = 0;
    float groupY = 0;
    int count = 0;
  };

  /**
   * The groups' circles a finger's drag can start on, as large as they take it, with their groups' numbers
   * (moho::griff::groups::NumberOf), and whether one of them is the whole selection's.
   */
  struct Circles
  {
    std::vector<moho::griff::groups::Icon> places;
    std::vector<std::uint64_t> numbers;
    bool selection = false;
    moho::griff::place::RouteStarts routes;
  };

  std::mutex gHandleMutex;
  Handle gHandle;
  moho::griff::place::Cross gFree;
  Circles gCircles;
  /**
   * The group whose circle a finger took while Griff's own clicks ran, 0 for none: it is the selection once they are
   * over (FinishClicks), before any later task of the finger's.
   */
  std::uint64_t gCircleWaits = 0;

  /**
   * The handle for the group whose units take `units` on the screen, about their middle (moho::griff::place::Place).
   */
  [[nodiscard]] Handle Place(
    const moho::griff::place::FreeMap& free,
    const int count,
    const float middleX,
    const float middleY,
    const Box& units,
    const Box& view
  )
  {
    const moho::griff::place::Sizes sizes{gTouchRadius.load(), gRadius.load() + gGap.load(), gArrowReach.load()};
    const moho::griff::place::Spot spot = moho::griff::place::Place(free, sizes, middleX, middleY, units, view);
    Handle handle;
    handle.shown = spot.shown;
    handle.off = spot.off;
    handle.x = spot.x;
    handle.y = spot.y;
    handle.groupX = middleX;
    handle.groupY = middleY;
    handle.count = count;
    return handle;
  }

  constexpr char kWantedHelp[] =
    "Griff_Wanted() - whether the touch scheme Griff is on (Touch_SetScheme), so that it wants Griff_Box";
  constexpr char kBoxHelp[] =
    "Griff_Box(count, middleX, middleY, left, top, right, bottom, viewLeft, viewTop, viewRight, viewBottom) - "
    "the selection's units on the screen, for Griff's handle, and the map's view; count 0: nothing is selected";
  constexpr char kFrameHelp[] = "Griff_Frame() - a frame of the session's UI, for Griff's work after its paint";
  constexpr char kAnswerHelp[] = "Griff_Answer(number) - griff.lua's answer to the engine's question";
  constexpr char kEndedHelp[] = "Griff_Ended() - Griff's game is over: what it set of FAF's goes back";

  int Wanted(
    lua_State* const lua
  )
  {
    lua_pushboolean(lua, gOn.load() ? 1 : 0);
    return 1;
  }

  /**
   * The selection as griff.lua reported it in this frame, for the handle once the frame is drawn. On the game's
   * thread.
   */
  struct Selection
  {
    bool direct = false;
    int count = 0;
    float middleX = 0;
    float middleY = 0;
    Box units;
    /**
     * The map's view; none when the report had none.
     */
    bool viewKnown = false;
    Box view;
  };

  Selection gSelection;

  /**
   * Griff Enhanced's taps in a crowd (src/moho/ui/GriffCrowd.h).
   */
  struct Crowd
  {
    moho::griff::crowd::Choice choice;
    /**
     * The last tap that took a unit of another kind, by its number, and the unit that was selected before it, which
     * the ladder's next rung is for.
     */
    int tap = 0;
    int before = 0;
    /**
     * Where the next one comes, which the handle keeps clear of.
     */
    std::optional<moho::griff::crowd::FurtherTap> further;
  };

  Crowd gCrowd;

  // --- The draft: plans at world places --------------------------------------------------------

  /**
   * The draft, on the game's thread: from a build icon of FAF's construction panel (griff.lua BuildIconClicked) to the
   * tick, the cross or the two fingers' tap.
   */
  moho::griff::draft::Draft gDraft;
  /**
   * The blueprints of the draft's buildings by their ids, for FAF's own check of a place.
   */
  std::unordered_map<std::string, moho::RUnitBlueprint*> gDraftBlueprints;
  /**
   * What a finger shows of what it would add: the line from the newest plan, each place with whether it is free; and
   * the plan a finger that rests would place, of the picked building, and whether its ground is taken there, where it
   * shows as FAF's ghost does over ground its check refuses.
   */
  std::vector<std::pair<moho::griff::draft::Place, bool>> gDraftLine;
  bool gAimShown = false;
  moho::griff::draft::Place gAim;
  bool gAimTaken = false;
  /**
   * The finger that rests is on the map, not on FAF's UI.
   */
  bool gAimOnMap = false;
  /**
   * The world place under the finger where the draft's move began.
   */
  moho::griff::draft::Place gMoveFrom;
  /**
   * Which plans stand on taken ground (PlansTaken), of these plans, as it was found then.
   */
  struct TakenPlans
  {
    std::vector<moho::griff::draft::Plan> plans;
    std::vector<bool> taken;
    std::int64_t at = 0;
  };
  TakenPlans gTaken;

  // --- Clicks at world places: the tick's plans, the undo's orders given again ---------------------------------------

  /**
   * A step of Griff's own clicks, in a run: the clicks of a run go to the units selected for it (`select`, at the
   * run's first step; empty: the selection stays), each in FAF's mode for it (the call of griff.lua's that arms it).
   * A building (FAF's build mode, `builds`: the tick's, the undo's) is ordered at its world place without a click
   * (UI_BuildAt), added to what the units do or not (`shift`), which the tick's first that FAF orders replaces unless
   * all are appended. The undo's others are aimed: a step comes a frame after its cursor went to its place and its
   * mode was armed, once FAF's cursor knows what lies there (CursorAt): a click of the mode for its `way` with Shift
   * or without (`shift`), on an entity (`target`, a unit: `onUnit`) only while FAF's cursor picks it, at the place it
   * is then; or a removal, FAF's Shift+Ctrl right release on the waypoint of `command`, which takes it from its
   * `units`, only while FAF's cursor hovers that very command.
   */
  struct ClickStep
  {
    bool removal = false;
    std::string arm;
    moho::griff::undo::Place place;
    int run = 0;
    std::vector<int> select;
    bool builds = false;
    moho::griff::undo::Way way = moho::griff::undo::Way::kNone;
    bool shift = true;
    int target = moho::griff::undo::kNoTarget;
    bool onUnit = false;
    int command = 0;
    std::vector<int> units;
  };

  /**
   * The clicks that run (ClickStepTask), one a task, so that each sees what the one before did, and what comes after
   * the last of them (`finish`), also once the game is over. An aimed place the free map does not show gets the camera
   * first, as high and turned as it is, and its click after the next frame that drew it there. One that no frame
   * brought onto the free map is not clicked (`unreached`), nor is a step the clicks did not come to, as they ended
   * without a frame, a game or after a throw. An aimed step waits for FAF's cursor at most kClickFrames frames
   * (`aims`): a target it never picked is `missed`, a command it never hovered `unremoved`. The orders FAF's UI gave
   * for a step are counted (Griff_Ordered), up to the next one, which comes after its input: a step that gave none was
   * `refused`, as where the ground was taken meanwhile, one that gave an order on another entity than its target
   * `missed`. A removal is checked in its units' queues after its input. Units of a run that FAF selected as another
   * unit (a transport carrying them) are `leftOut`. How many releases and clicks were made (`acted`), and how many
   * orders FAF's UI gave while the clicks ran (`orders`).
   */
  struct Clicks
  {
    std::vector<ClickStep> steps;
    bool appendAll = false;
    void (*finish)() = nullptr;
    std::size_t next = 0;
    int run = -1;
    int orderedInRun = 0;
    bool holdsShift = false;
    bool looked = false;
    int waited = 0;
    int aims = 0;
    int aimX = 0;
    int aimY = 0;
    bool counting = false;
    bool removing = false;
    int removedCommand = 0;
    std::vector<int> removedUnits;
    std::vector<int> released;
    std::int64_t releasedAt = 0;
    bool redrawn = false;
    bool lifted = false;
    int ordered = 0;
    int orderedTarget = moho::griff::undo::kNoTarget;
    int unreached = 0;
    int refused = 0;
    int missed = 0;
    int unremoved = 0;
    int leftOut = 0;
    int acted = 0;
    int orders = 0;
  };

  Clicks gClicks;
  /**
   * Griff's own clicks run, the draft's tick's or the undo's: the fingers rest meanwhile
   * (moho::griff::input::Clicking, ClicksRun), as a gesture's click between them would act with their selection, in
   * their mode, or move the camera they aim by.
   */
  std::atomic<bool> gClicking{false};
  /**
   * How many runs of Griff's own clicks have begun (moho::griff::input::ClickRuns): a gesture one came into gives
   * nothing more, also once they are over (TouchInput), as its input would act on what they did.
   */
  std::atomic<int> gClickRuns{0};
  /**
   * A step may wait for the next frame, in which FAF lays its panels out for the units just selected and the camera
   * moves: the frames' number (griff.lua counts each frame of the session's UI, Griff_Frame), the one the step waits
   * after, and since when it waits (0: it does not), for the clicks' patience.
   */
  bool gClicksWait = false;
  std::uint32_t gFrame = 0;
  std::uint32_t gClicksAfterFrame = 0;
  std::atomic<std::int64_t> gClicksWaitSince{0};

  // --- What a gesture ordered: its undo ------------------------------------------------------------------------------

  /**
   * One of a unit's command queues as a gesture began, and what the gesture's orders did to it: its orders then (as
   * FAF's UI held them, each command by its own id) and those of them the sim had not taken yet (`unsynced`), its
   * newest edit as last seen (moho::griff::undo::TookOrder tells the queue an order went into by it), whether an order
   * of the gesture's went into it, the commands they put there (`given`), and whether one replaced it (FAF's Clear).
   * From the first that replaced it the sim runs the queue as it was until the sync reaches that order's beat
   * (`command`, `beat`), a network delay after the input: what the sim holds of it is read each frame until then
   * (`taken`, with the game's tick as of that read), and kept from then on (`landed`), also where the replacement left
   * the queue empty (a Stop) or the sim gave orders of its own after it (the attack-move's AggressiveMove); whether
   * the sim may have ticked between that read and the replacement's beat (`stale`, moho::griff::undo::Stale).
   */
  struct Queue
  {
    std::vector<moho::griff::undo::Entry> before;
    std::vector<moho::griff::undo::Unsynced> unsynced;
    moho::griff::undo::Edit edit;
    bool ordered = false;
    std::vector<moho::griff::undo::Entry> given;
    bool replaced = false;
    bool snapshot = false;
    bool landed = false;
    int command = 0;
    moho::CmdId beat = 0;
    std::vector<moho::griff::undo::Entry> taken;
    int readTick = 0;
    bool stale = false;
  };

  /**
   * A unit as a gesture began: its own queue, a factory's rally route apart (UserUnit::GetFactoryCommandQueue: the
   * route the units it builds take on; its own holds what it builds), and the building it was building (its focus).
   */
  struct Stored
  {
    Queue own;
    Queue route;
    int focus = moho::griff::undo::kNoTarget;
  };

  /**
   * The gesture whose orders are watched (WatchOrders to EndWatch), by its number (0: none): the selection's units as
   * it began (none for the tap ladder's attack-move, which `joins` the move's record and notes its orders there),
   * whether it is the draft's tick, which makes no group of its units (GroupOrdered), whether its orders went to units
   * it knew no queue of (not selected as it began), the units its Guards went to, the upgrades FAF ordered them for
   * those Guards (AssistsUpgrade), whether it ordered at all, whether an order of its waits on this client
   * (UserUnit::HoldOrder), in no queue the undo knows, so that it gets none, and the groups its orders took units from
   * (GroupOrdered).
   */
  struct Watch
  {
    int number = 0;
    bool joins = false;
    bool tick = false;
    std::unordered_map<int, Stored> stored;
    bool unknown = false;
    std::unordered_set<int> guarded;
    int upgrades = 0;
    bool any = false;
    bool held = false;
    std::vector<moho::griff::groups::Earlier> earlier;
  };

  Watch gWatch;
  int gWatches = 0;

  /**
   * What a record's undo puts back: a gesture's orders, or what a gesture of Griff's own changed (Offer).
   */
  using moho::griff::undo::Kept;

  /**
   * The last gesture that ordered, which the undo's button takes back: its number (0: none), whether the button asked
   * for its undo, which comes once the sim took the gesture and no clicks run, its units as it began with what its
   * orders did to their queues, whether it ordered units it knew no queue of, the units its Guards went to and the
   * upgrades FAF ordered for them; the watches it holds (the tap ladder's attack-move joins the move's) and the groups
   * their orders took units from, where an undo that takes all of it back puts them again
   * (moho::griff::groups::Book::Undone). One level: the next gesture's replaces it, and any other order ends it. A
   * record of Griff's own holds what its gesture changed instead (`kept`): the draft as it was, with its buildings'
   * blueprints; a control group's number and the units it held; a dragged waypoint's command and what it was aimed at.
   */
  struct Record
  {
    int number = 0;
    Kept kept = Kept::kOrders;
    bool asked = false;
    std::unordered_map<int, Stored> stored;
    bool unknown = false;
    std::unordered_set<int> guarded;
    int upgrades = 0;
    std::vector<std::uint32_t> gestures;
    std::vector<moho::griff::groups::Earlier> earlier;
    moho::griff::draft::Draft draft;
    std::unordered_map<std::string, moho::RUnitBlueprint*> blueprints;
    int group = 0;
    std::vector<int> held;
    int command = 0;
    moho::UserTarget target;
  };

  Record gRecord;
  int gRecords = 0;

  /**
   * The undo whose clicks run: its record, the orders it could not give again or take out, those it gave back or left
   * as the units' own without knowing it (moho::griff::undo::Plan::unsure), and the targets of the Guards it gives
   * back, for which FAF's assist-to-upgrade may order an upgrade as it did for the units' own Guards (AssistsUpgrade).
   */
  struct Undoing
  {
    Record record;
    int dropped = 0;
    int unsure = 0;
    std::unordered_set<int> again;
  };

  /**
   * What kSaidUndone says an undo did.
   */
  constexpr int kUndoneWhole = 0;
  constexpr int kUndoneInPart = 1;
  constexpr int kNotUndone = 2;

  Undoing gUndoing;

  /**
   * The undos whose clicks are over in the game's last few ticks, for FAF's assist-to-upgrade, which may order the
   * upgrade of a target of one of their Guards only after they said what they did (moho::griff::undo::Undones).
   */
  moho::griff::undo::Undones gUndone;

  /**
   * The commands of the Guards FAF's UI gave while Ctrl was down, in this game: FAF copies the queue of an engineer
   * such a Guard targets into the guarding units' (commandmode.lua OnGuardCopy, by its option
   * assist_to_copy_command_queue), which no finger and no click of the game's holds, a keyboard's may
   * (moho::griff::undo::Entry::answered).
   */
  std::unordered_set<int> gGuardsWithCtrl;

  [[nodiscard]] std::int64_t Now()
  {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch())
      .count();
  }

  /**
   * What the touch layer reads of the draft (moho::griff::input::DraftShown), as the last frame drew it.
   */
  std::mutex gDraftShownMutex;
  std::vector<float> gDraftShown{0};

  /**
   * platform::touch::Draft's numbers: a plan's flags, and how many numbers come before the plans and for each.
   */
  constexpr float kPlanNewest = 1;
  constexpr float kPlanOnDeposit = 2;
  constexpr float kPlanTaken = 4;
  constexpr float kPlanFree = 8;
  constexpr std::size_t kDraftHead = 6;
  constexpr std::size_t kDraftItem = 8;

  /**
   * Under and over every place of a map, for what is asked of it by its places alone.
   */
  constexpr float kEveryHeight = 10000;

  /**
   * A map's view and its place on the picture: plans are projected through its camera, a finger's place unprojected.
   */
  struct MapView
  {
    moho::CUIWorldView* view = nullptr;
    Box box;
  };

  [[nodiscard]] bool MapOf(
    moho::CUIWorldView* const view,
    MapView& map
  )
  {
    if (view == nullptr || view->IsMiniMap() || view->GetCamera() == nullptr || !LaidOutBox(view, map.box)) {
      return false;
    }
    map.view = view;
    return true;
  }

  /**
   * The map a finger at this place is on: none where FAF's UI or the minimap takes it.
   */
  [[nodiscard]] bool MapAt(
    const int x,
    const int y,
    MapView& map
  )
  {
    return MapOf(WorldViewAt(static_cast<float>(x), static_cast<float>(y)), map);
  }

  /**
   * The main map of the reported view, whatever lies over a finger's place: a line or a move goes on under a panel.
   */
  [[nodiscard]] bool MainMap(
    MapView& map
  )
  {
    const Selection selection = gSelection;
    moho::CMauiControl* const root = UiRoot();
    if (!selection.viewKnown || root == nullptr) {
      return false;
    }
    const float middleX = (selection.view.left + selection.view.right) / 2;
    const float middleY = (selection.view.top + selection.view.bottom) / 2;
    for (moho::CMauiControl* control = root; control != nullptr; control = control->DepthFirstSuccessor(root)) {
      Box box;
      if (
        auto* const view = dynamic_cast<moho::CUIWorldView*>(control);
        view != nullptr && !view->IsMiniMap() && LaidOutBox(view, box) && box.Contains(middleX, middleY)
      ) {
        return MapOf(view, map);
      }
    }
    return false;
  }

  /**
   * A world place on the picture through the map's camera as it is (CUIWorldView:Project, which counts from the map's
   * corner).
   */
  [[nodiscard]] bool Project(
    const MapView& map,
    const float x,
    const float y,
    const float z,
    float& screenX,
    float& screenY
  )
  {
    const moho::math::Vector2f at = map.view->GetCamera()->CameraGetView().Project(
      moho::math::Vector3f(x, y, z), 0, map.box.right - map.box.left, map.box.bottom - map.box.top, 0
    );
    screenX = map.box.left + at.x;
    screenY = map.box.top + at.y;
    return std::isfinite(screenX) && std::isfinite(screenY);
  }

  /**
   * The world place a click on the picture there lands on (UnProject, as FAF's own drags use it); false where none.
   */
  [[nodiscard]] bool Unproject(
    const MapView& map,
    const int screenX,
    const int screenY,
    moho::griff::draft::Place& place
  )
  {
    const moho::math::Vector3f at = map.view->GetCamera()->CameraScreenToSurface(
      moho::math::Vector2f(static_cast<float>(screenX), static_cast<float>(screenY))
    );
    if (!std::isfinite(at.x) || !std::isfinite(at.z)) {
      return false;
    }
    place = moho::griff::draft::Place{at.x, at.z};
    return true;
  }

  /**
   * The height of what a click there lands on: the ground, or the water over it.
   */
  [[nodiscard]] float SurfaceAt(
    const float x,
    const float z
  )
  {
    moho::CWldSession* const session = moho::WLD_GetActiveSession();
    if (session == nullptr || session->mWldMap == nullptr || session->mWldMap->mTerrainRes == nullptr) {
      return 0;
    }
    moho::IWldTerrainRes* const terrain = session->mWldMap->mTerrainRes;
    const float ground = terrain->GetHeightField()->GetElevation(x, z);
    return terrain->IsWaterEnabled() ? (std::max)(ground, terrain->GetWaterElevation()) : ground;
  }

  /**
   * FAF's own check of a building's place, the one its ghost turns red by: the structures and queued buildings it sees
   * there and the ground (USERUNIT_CanBeBuiltAt). Where it says no, FAF's click there orders nothing.
   */
  [[nodiscard]] bool GroundFree(
    const moho::griff::draft::Building& building,
    const float x,
    const float z
  )
  {
    moho::CWldSession* const session = moho::WLD_GetActiveSession();
    const auto blueprint = gDraftBlueprints.find(building.id);
    if (session == nullptr || blueprint == gDraftBlueprints.end() || blueprint->second == nullptr) {
      return false;
    }
    moho::SOccupationResult occupation{};
    return moho::USERUNIT_CanBeBuiltAt(
      *session, blueprint->second, moho::SCoordsVec2{x, z}, false, &occupation, nullptr
    );
  }

  /**
   * Of each plan of the draft whether its ground is taken. Four parts of a frame ask it: the touch layer, the ghosts,
   * their skirts and their rings. FAF's check is asked again when a plan changed, else once a beat of the sim, as what
   * it sees changes no oftener: a large draft would hold up the frame otherwise.
   */
  [[nodiscard]] const std::vector<bool>& PlansTaken()
  {
    constexpr std::int64_t kBeat = 100;
    const std::int64_t now = Now();
    if (gTaken.plans != gDraft.Plans() || now - gTaken.at >= kBeat) {
      gTaken.taken = gDraft.Taken(GroundFree);
      gTaken.plans = gDraft.Plans();
      gTaken.at = now;
    }
    return gTaken.taken;
  }

  /**
   * The deposits a building of this kind stands on, as FAF's build check knows them, in FAF's order: their middles,
   * not yet on the picture; none for a building that needs none.
   */
  [[nodiscard]] std::vector<moho::griff::draft::Candidate> DepositsOf(
    const moho::griff::draft::Deposit kind
  )
  {
    std::vector<moho::griff::draft::Candidate> candidates;
    moho::CWldSession* const session = moho::WLD_GetActiveSession();
    if (session == nullptr || session->mSimResources.get() == nullptr || kind == moho::griff::draft::Deposit::kNone) {
      return candidates;
    }
    const moho::EDepositType type = kind == moho::griff::draft::Deposit::kMass ? moho::kMass : moho::kHydrocarbon;
    // As USERUNIT_CanBeBuiltAt reaches them.
    const auto* const resources = reinterpret_cast<const moho::ISimResources*>(session->mSimResources.get());
    for (const moho::ResourceDeposit& deposit : resources->GetDeposits()) {
      if (deposit.depositType != type) {
        continue;
      }
      moho::griff::draft::Candidate candidate;
      candidate.place = moho::griff::draft::Place{
        static_cast<float>(deposit.footprintRect.x0 + deposit.footprintRect.x1) * 0.5f,
        static_cast<float>(deposit.footprintRect.z0 + deposit.footprintRect.z1) * 0.5f
      };
      candidates.push_back(candidate);
    }
    return candidates;
  }

  /**
   * The deposits a building of this kind stands on, with their middles on the picture.
   */
  [[nodiscard]] std::vector<moho::griff::draft::Candidate> Deposits(
    const MapView& map,
    const moho::griff::draft::Deposit kind
  )
  {
    std::vector<moho::griff::draft::Candidate> candidates;
    for (moho::griff::draft::Candidate& candidate : DepositsOf(kind)) {
      const float x = candidate.place.x;
      const float z = candidate.place.z;
      if (Project(map, x, SurfaceAt(x, z), z, candidate.screenX, candidate.screenY)) {
        candidates.push_back(candidate);
      }
    }
    return candidates;
  }

  /**
   * A building's place for the touch layer: its middle on the picture and the box its skirt's corners take there, with
   * its number and flags (kDraftItem numbers).
   */
  void Show(
    std::vector<float>& shown,
    const MapView& map,
    const moho::griff::draft::Building& building,
    const moho::griff::draft::Place& at,
    const float id,
    const float flags
  )
  {
    const float y = SurfaceAt(at.x, at.z);
    float x = 0;
    float screenY = 0;
    if (!Project(map, at.x, y, at.z, x, screenY)) {
      return;
    }
    float left = x;
    float top = screenY;
    float right = x;
    float bottom = screenY;
    const moho::griff::draft::Rect skirt = moho::griff::draft::SkirtRect(building, at.x, at.z);
    const std::pair<float, float> corners[] = {
      {skirt.x0, skirt.z0}, {skirt.x1, skirt.z0}, {skirt.x0, skirt.z1}, {skirt.x1, skirt.z1}
    };
    for (const auto& [cornerX, cornerZ] : corners) {
      float cornerScreenX = 0;
      float cornerScreenY = 0;
      if (Project(map, cornerX, y, cornerZ, cornerScreenX, cornerScreenY)) {
        left = (std::min)(left, cornerScreenX);
        right = (std::max)(right, cornerScreenX);
        top = (std::min)(top, cornerScreenY);
        bottom = (std::max)(bottom, cornerScreenY);
      }
    }
    shown.insert(shown.end(), {id, x, screenY, left, top, right, bottom, flags});
  }

  /**
   * The draft as this frame drew it, for the touch layer (moho::griff::input::DraftShown), which knows a finger on a
   * plan by it: whether it is open, whether its building stands on a deposit, how many plans.
   */
  void PublishDraft(
    const moho::griff::place::FreeMap& free,
    moho::CUIWorldView* const mainMap
  )
  {
    std::vector<float> shown{0};
    MapView map;
    if (gDraft.Open()) {
      shown = {
        1, gDraft.Picked().deposit != moho::griff::draft::Deposit::kNone ? 1.0f : 0.0f, 0, 0, 0, gAimOnMap ? 1.0f : 0.0f
      };
    }
    if (gDraft.Open() && MapOf(mainMap, map)) {
      const std::vector<moho::griff::draft::Plan>& plans = gDraft.Plans();
      const std::vector<bool>& taken = PlansTaken();
      for (std::size_t at = 0; at < plans.size(); ++at) {
        const moho::griff::draft::Plan& plan = plans[at];
        const moho::griff::draft::Building& building = gDraft.BuildingOf(plan);
        float flags = at + 1 == plans.size() ? kPlanNewest : 0;
        flags += building.deposit != moho::griff::draft::Deposit::kNone ? kPlanOnDeposit : 0;
        flags += taken[at] ? kPlanTaken : 0;
        const std::size_t before = shown.size();
        Show(shown, map, building, moho::griff::draft::Place{plan.x, plan.z}, static_cast<float>(plan.id), flags);
        // Its middle on the free map: a finger there is on the plan, not on a panel over it.
        if (shown.size() > before && free.Free(shown[before + 1], shown[before + 2])) {
          shown.back() += kPlanFree;
        }
      }
      shown[2] = static_cast<float>((shown.size() - kDraftHead) / kDraftItem);
      const std::size_t lineFrom = shown.size();
      if (const moho::griff::draft::Plan* const start = gDraft.LineStart(); start != nullptr) {
        for (const auto& [place, groundFree] : gDraftLine) {
          Show(shown, map, gDraft.BuildingOf(*start), place, 0, groundFree ? 0 : kPlanTaken);
        }
      }
      shown[3] = static_cast<float>((shown.size() - lineFrom) / kDraftItem);
      if (gAimShown) {
        const std::size_t aimFrom = shown.size();
        Show(shown, map, gDraft.Picked(), gAim, 0, gAimTaken ? kPlanTaken : 0);
        shown[4] = shown.size() > aimFrom ? 1.0f : 0.0f;
      }
    }
    const std::lock_guard<std::mutex> lock(gDraftShownMutex);
    gDraftShown = std::move(shown);
  }

  /**
   * The flags of a place Griff_Plans gives griffmap.lua, which draws it as the ghost of FAF's build preview.
   */
  constexpr int kGhostNewest = 1;
  constexpr int kGhostTaken = 2;
  constexpr int kGhostLine = 4;
  constexpr int kGhostAim = 8;

  /**
   * What the draft shows, while it is open: each plan, the line a finger draws from the newest and the plan a resting
   * finger would place, each `visit`ed with its building, its world place and its flags: the newest.
   */
  template <typename Visit>
  void EachShown(
    Visit&& visit
  )
  {
    const std::vector<moho::griff::draft::Plan>& plans = gDraft.Plans();
    const std::vector<bool>& taken = PlansTaken();
    for (std::size_t at = 0; at < plans.size(); ++at) {
      const moho::griff::draft::Plan& plan = plans[at];
      const int flags = (at + 1 == plans.size() ? kGhostNewest : 0) + (taken[at] ? kGhostTaken : 0);
      visit(gDraft.BuildingOf(plan), moho::griff::draft::Place{plan.x, plan.z}, flags);
    }
    if (const moho::griff::draft::Plan* const start = gDraft.LineStart(); start != nullptr) {
      for (const auto& [place, groundFree] : gDraftLine) {
        visit(gDraft.BuildingOf(*start), place, kGhostLine + (groundFree ? 0 : kGhostTaken));
      }
    }
    if (gAimShown) {
      visit(gDraft.Picked(), gAim, kGhostAim + (gAimTaken ? kGhostTaken : 0));
    }
  }

  constexpr char kPlansHelp[] =
    "Griff_Plans(places, ids) - Griff's draft for its ghosts: x, y, z and flags of each plan, line "
    "place and aim into places, their buildings' ids into ids; how many";
  constexpr char kGhostHelp[] =
    "Griff_Ghost(blueprintId) - the mesh of a building of Griff's draft and its scale, for its ghost";

  /**
   * The draft as griffmap.lua draws it, each frame of the session's UI: what it shows (EachShown), at its place in the
   * world (on the ground or the water over it), its building's id apart, and its flags. Nothing without a draft.
   */
  int Plans(
    lua_State* const lua
  )
  {
    int count = 0;
    if (gDraft.Open() && lua_istable(lua, 1) && lua_istable(lua, 2)) {
      EachShown([lua, &count](
                  const moho::griff::draft::Building& building, const moho::griff::draft::Place& at, const int flags
                ) {
        ++count;
        const float values[] = {at.x, SurfaceAt(at.x, at.z), at.z, static_cast<float>(flags)};
        for (int value = 0; value < 4; ++value) {
          lua_pushnumber(lua, values[value]);
          lua_rawseti(lua, 1, 4 * (count - 1) + value + 1);
        }
        lua_pushstring(lua, building.id.c_str());
        lua_rawseti(lua, 2, count);
      });
    }
    lua_pushnumber(lua, static_cast<lua_Number>(count));
    return 1;
  }

  /**
   * A blueprint of the draft's by its building's id; none for a building the draft does not hold.
   */
  [[nodiscard]] moho::RUnitBlueprint* DraftBlueprint(
    const std::string& id
  )
  {
    const auto blueprint = gDraftBlueprints.find(id);
    return blueprint != gDraftBlueprints.end() ? blueprint->second : nullptr;
  }

  /**
   * A building's mesh, as FAF's build preview takes it (CBuildDragPreview): none where it has no level of detail.
   */
  [[nodiscard]] moho::RMeshBlueprint* MeshOf(
    const moho::RUnitBlueprint* const blueprint
  )
  {
    moho::CWldSession* const session = moho::WLD_GetActiveSession();
    if (session == nullptr || session->mRules == nullptr || blueprint == nullptr) {
      return nullptr;
    }
    moho::RMeshBlueprint* const mesh = session->mRules->GetMeshBlueprint(blueprint->Display.MeshBlueprint);
    return mesh != nullptr && mesh->mLods.begin() != mesh->mLods.end() ? mesh : nullptr;
  }

  /**
   * A building of the draft's for its ghost: the mesh of its top level of detail and the building's scale, as FAF's
   * build preview takes them; nothing for a building the draft does not hold.
   */
  int Ghost(
    lua_State* const lua
  )
  {
    const char* const id = lua_tostring(lua, 1);
    moho::RUnitBlueprint* const blueprint = id != nullptr ? DraftBlueprint(id) : nullptr;
    moho::RMeshBlueprint* const mesh = MeshOf(blueprint);
    if (mesh == nullptr) {
      return 0;
    }
    lua_pushstring(lua, mesh->mLods.begin()->mMeshName.c_str());
    lua_pushnumber(lua, blueprint->Display.UniformScale);
    return 2;
  }

  /**
   * The draft for the build mode's skirts as the map's view draws (moho::griff::skirts::gDraft): the picked building's
   * mesh and what the draft shows (EachShown).
   */
  bool DraftSkirts(
    moho::griff::skirts::Draft& skirts
  )
  {
    if (!gDraft.Open()) {
      return false;
    }
    skirts.mesh = MeshOf(DraftBlueprint(gDraft.Picked().id));
    EachShown(
      [&skirts](const moho::griff::draft::Building& building, const moho::griff::draft::Place& at, const int flags) {
      if (const moho::RUnitBlueprint* const blueprint = DraftBlueprint(building.id); blueprint != nullptr) {
        const std::uint32_t color =
          (flags & kGhostTaken) != 0 ? moho::griff::skirts::kRefused : moho::griff::skirts::kFree;
        skirts.buildings.push_back(moho::griff::skirts::Building{blueprint, at.x, SurfaceAt(at.x, at.z), at.z, color});
      }
    }
    );
    return true;
  }

  /**
   * The map's view asks for the draft's skirts from the game's start; without a draft it gets none.
   */
  [[maybe_unused]] const bool gSkirtsAsked = (moho::griff::skirts::gDraft = &DraftSkirts, true);

  constexpr char kWaypointHelp[] =
    "Griff_Waypoint(x, y, z, units) - as FAF's command graph draws an order of so many "
    "units at this world place on the main map: its waypoint's half side and its order line's "
    "width, in world units";

  /**
   * What FAF's command graph draws at a world place for an order of `units` selected units, one waypoint after
   * another.
   */
  int Waypoint(
    lua_State* const lua
  )
  {
    MapView map;
    if (!MainMap(map)) {
      return 0;
    }
    const moho::math::Vector3f place{
      static_cast<float>(lua_tonumber(lua, 1)),
      static_cast<float>(lua_tonumber(lua, 2)),
      static_cast<float>(lua_tonumber(lua, 3))
    };
    const float units = (std::max)(1.0f, static_cast<float>(lua_tonumber(lua, 4)));
    const float laneUnits = (std::min)(units, static_cast<float>(moho::ui_CommandGraphMaxNodeUnits));
    const float width = map.view->GetCamera()->CameraGetView().viewport.ProjectViewportWidthRow2(place);
    if (!(width > 0)) {
      return 0;
    }
    lua_pushnumber(
      lua, std::clamp(std::sqrt(laneUnits) / width, moho::ui_MinWaypointSize, moho::ui_MaxWaypointSize) * width
    );
    lua_pushnumber(lua, ((std::min)(std::sqrt(units), 10.0f) + 2 * width) * moho::ui_WaypointLineScale);
    return 2;
  }

  moho::CScrLuaBinder gPlansBinder(moho::SCR_UserLuaInitSet(), "Griff_Plans", &Plans, nullptr, "<global>", kPlansHelp);
  moho::CScrLuaBinder gGhostBinder(moho::SCR_UserLuaInitSet(), "Griff_Ghost", &Ghost, nullptr, "<global>", kGhostHelp);
  moho::CScrLuaBinder
    gWaypointBinder(moho::SCR_UserLuaInitSet(), "Griff_Waypoint", &Waypoint, nullptr, "<global>", kWaypointHelp);

  void ClickStepTask(Argument);
  void TryUndo();
  void DraftCommitTask(Argument plus);
  void ForgetRest();
  void ForgetGroups();
  [[nodiscard]] bool DrawsFromIcons();
  [[nodiscard]] Circles CirclesOver(const moho::griff::place::FreeMap& free);
  [[nodiscard]] bool ClicksRun();
  void ReadTaken(std::unordered_map<int, Stored>& stored);
  void DropRecord();
  void EndRecord();
  [[nodiscard]] bool Outwaited(std::int64_t since, std::int64_t now);

  /**
   * A tick that waits until no clicks run and no finger's drag holds FAF's dragger (DraftCommitTask): whether Plus
   * counted for it, plus one; 0: none.
   */
  Argument gCommitAsked = 0;

  /**
   * FAF's Distribute orders that waits for a frame drawn with the cursor at the group's middle (DistributeTask): where
   * the cursor is, the frame it waits after, and since when (0: none waits). Meanwhile Griff holds the cursor, and the
   * pointer's leave that the handle's lift asked for waits (moho::touch::clicks::GriffHoldsCursor).
   */
  struct Distributing
  {
    POINT cursor{};
    std::uint32_t afterFrame = 0;
    std::int64_t since = 0;
  };

  Distributing gDistributing;
  void DistributeAfterFrame();
  void ScrollAtEdge();

  /**
   * No Distribute orders waits for its frame any more: the pointer's leave that waited for it comes now.
   */
  void StopDistributing()
  {
    gDistributing = Distributing{};
    moho::touch::clicks::CursorFreed();
  }

  /**
   * How FAF's panels along the view's edges are told (moho::griff::camera_clear::Rules), the pixels as parts of the
   * view's height: the pieces of a panel overlap by more than 0.4 % (3 of the phone's 768 lines, where FAF's unit view
   * lies 2 of them on its orders panel); a panel stands at an edge within 1 %, its brackets reach 2 % past it, and a
   * panel covers at most half of the view.
   */
  constexpr float kPanelOverlap = 0.004f;
  constexpr float kPanelTouch = 0.01f;
  constexpr float kPanelPast = 0.02f;
  constexpr float kPanelMost = 0.5f;
  /**
   * Frames between the measures of the panels' margins, each a walk over the UI of its own: they change only as panels
   * come.
   */
  constexpr std::uint32_t kMarginFrames = 30;
  std::uint32_t gMarginsFrame = 0;

  /**
   * What the game's panels along the main map's view's edges cover of it, for the world camera's clamp.
   */
  void MeasureMargins(
    const Box& view,
    const std::vector<Box>& fafs
  )
  {
    std::vector<float> opened;
    {
      const std::lock_guard<std::mutex> lock(gOpenedMutex);
      opened = gOpened;
    }
    const auto inOpened = [&opened](const Box& box) {
      for (std::size_t at = 0; at + 3 < opened.size(); at += 4) {
        if (
          box.left >= opened[at] && box.top >= opened[at + 1] && box.right <= opened[at + 2] &&
          box.bottom <= opened[at + 3]
        ) {
          return true;
        }
      }
      return false;
    };
    std::vector<moho::griff::camera_clear::Rect> pieces;
    for (const Box& box : fafs) {
      if (!inOpened(box)) {
        pieces.push_back(moho::griff::camera_clear::Rect{box.left, box.top, box.right, box.bottom});
      }
    }
    const float height = view.bottom - view.top;
    const moho::griff::camera_clear::Rules rules{
      kPanelOverlap * height, kPanelTouch * height, kPanelPast * height, kPanelMost
    };
    const moho::griff::camera_clear::Margins now = moho::griff::camera_clear::Measure(
      pieces, moho::griff::camera_clear::Rect{view.left, view.top, view.right, view.bottom}, rules
    );
    moho::griff::camera_clear::gWorldCamera =
      moho::griff::camera_clear::Larger(moho::griff::camera_clear::gWorldCamera, now);
    gMarginsFrame = gFrame;
  }

  // --- Griff's Esc: the cross -------------------------------------------------------------------------

  /**
   * Whether units are selected, as FAF's GetSelectedUnits has them.
   */
  [[nodiscard]] bool Selected()
  {
    moho::CWldSession* const session = moho::WLD_GetActiveSession();
    if (session == nullptr) {
      return false;
    }
    const std::vector<moho::UserUnit*> units = SelectedUnits(*session);
    return !units.empty();
  }

  /**
   * What Griff's Esc, the cross, puts away now (moho::griff::tap::EscapeFor): the draft, an armed command mode, the
   * selection.
   */
  [[nodiscard]] moho::griff::tap::Escape EscapeNow()
  {
    return moho::griff::tap::EscapeFor(gDraft.Open(), CommandModeArmed(), Selected());
  }

  /**
   * Whether the cross shows, as each frame's work after its paint finds Esc (EscapeNow): griffhud.lua draws it by this
   * (Griff_Escapes) and the touch layer lays the view that takes its finger (moho::griff::input::Escapes).
   */
  std::atomic<bool> gEscapes{false};

  /**
   * The handle for the reported selection, and the free map's cross, after the frame's drawing: FAF's Lua changes
   * layouts in its frame.
   */
  void PlaceHandle();

  /**
   * After each frame's paint: the handle placed, then the touch layer reads it (moho::griff::input::SetListener), in a
   * task of its own.
   */
  void PlaceTask(
    const Argument
  )
  {
    PlaceHandle();
    host::RunNewestOnGameThread(&HeardTask, 0);
  }

  void PlaceHandle()
  {
    // The clicks' next step once a frame after the one it waits after is drawn: this task comes after each frame's
    // paint, and one of the frame the step began in may still wait.
    if (gClicking && gClicksWait && gFrame != gClicksAfterFrame) {
      gClicksWait = false;
      gClicksWaitSince = 0;
      host::RunOnGameThread(&ClickStepTask, 0);
    }
    const Selection selection = gSelection;
    try {
      if (gDistributing.since != 0 && gFrame != gDistributing.afterFrame) {
        DistributeAfterFrame();
      }
      ReadTaken(gWatch.stored);
      ReadTaken(gRecord.stored);
      if (gRecord.asked) {
        TryUndo();
      }
      if (gCommitAsked != 0) {
        DraftCommitTask(gCommitAsked - 1);
      }
      gEscapes = moho::UI_GamePlaying() && EscapeNow() != moho::griff::tap::Escape::kNothing;
      const bool drafting = gDraft.Open();
      if (selection.viewKnown && gFrame - gMarginsFrame >= kMarginFrames) {
        std::vector<Box> panels;
        (void)FreeMapOver(selection.view, nullptr, &panels);
        MeasureMargins(selection.view, panels);
      }
      if (!selection.viewKnown || (!drafting && selection.count <= 0 && !DrawsFromIcons())) {
        {
          const std::lock_guard<std::mutex> lock(gHandleMutex);
          if (selection.count <= 0 || drafting) {
            gHandle = Handle{};
          }
          gCircles = Circles{};
        }
        if (drafting) {
          PublishDraft(moho::griff::place::FreeMap{}, nullptr);
        }
        return;
      }
      moho::CUIWorldView* mainMap = nullptr;
      moho::griff::place::FreeMap free = FreeMapOver(selection.view, &mainMap);
      const moho::griff::place::Cross cross = moho::griff::place::CrossAt(free, selection.view);
      Circles circles = drafting ? Circles{} : CirclesOver(free);
      Box units = selection.units;
      // A crowd point left from Griff Enhanced moves nothing once the scheme has no crowd reach.
      if (
        const moho::CWldSession* const session = moho::WLD_GetActiveSession(); session != nullptr &&
        selection.count == 1 && gCrowdReach.load() > 0 && gCrowd.further.has_value() &&
        OnlySelected(*session) == gCrowd.further->unit
      ) {
        units = gCrowd.further->KeptClear(units, selection.middleX, selection.middleY, gCrowdReach.load());
      }
      // Where the selection is one group whose circle takes the drag, the handle would be the same thing twice.
      const Handle handle = selection.count > 0 && !drafting && !circles.selection && !selection.direct
        ? Place(free, selection.count, selection.middleX, selection.middleY, units, selection.view)
        : Handle{};
      if (selection.direct && selection.count > 0 && !drafting && !CommandModeArmed()) {
        MapView map;
        auto* const session = moho::WLD_GetActiveSession();
        if (session != nullptr && MapOf(mainMap, map)) {
          auto& routes = circles.routes;
          routes.map = std::move(free);
          routes.members.reserve(selection.count);
          routes.reach = gTouchRadius.load();
          const auto& selected = session->GetSelection();
          if (selection.count == 1 && selected.Size() == 1) {
            // A close-up factory or a tall experimental can be much larger than the touch radius.
            routes.singleBody = selection.units;
          }
          for (moho::UserEntity* const entity : selected) {
            auto* const unit = entity != nullptr ? entity->IsUserUnit() : nullptr;
            if (unit == nullptr || unit->IsDead() || unit->GetAttachmentParent() != nullptr) {
              continue;
            }
            auto seen = unit->GetInterpolatedPosition(session->mTimeSinceLastTick);
            seen.y += moho::ShownIconLift(*unit, *map.view->GetCamera());
            float x = 0;
            float y = 0;
            if (Project(map, seen.x, seen.y, seen.z, x, y) && map.box.Contains(x, y)) {
              routes.members.emplace_back(x, y);
            }
          }
        }
      }
      if (drafting) {
        PublishDraft(free, mainMap);
      }
      const std::lock_guard<std::mutex> lock(gHandleMutex);
      gHandle = handle;
      gFree = cross;
      gCircles = std::move(circles);
    } catch (const std::exception& exception) {
      scfa::Warnf("Griff: %s", exception.what());
      gEscapes = false;
      const std::lock_guard<std::mutex> lock(gHandleMutex);
      gHandle = Handle{};
      gCircles = Circles{};
    }
  }

  int ReportBox(
    lua_State* const lua
  )
  {
    const auto number = [lua](const int index) {
      return static_cast<float>(lua_tonumber(lua, index));
    };
    Selection selection;
    if (lua_gettop(lua) >= 11) {
      selection.count = static_cast<int>(lua_tonumber(lua, 1));
      selection.middleX = number(2);
      selection.middleY = number(3);
      selection.units = Box{number(4), number(5), number(6), number(7)};
      selection.viewKnown = true;
      selection.view = Box{number(8), number(9), number(10), number(11)};
      selection.direct = lua_gettop(lua) >= 12 && lua_toboolean(lua, 12) != 0;
    }
    gSelection = selection;
    return 0;
  }

  /**
   * A frame of the session's UI (griff.lua, first each frame and apart from its report, which an error stops for the
   * game): the clicks' steps wait for frames by their number, so they never wait on the report.
   */
  int Frame(
    lua_State*
  )
  {
    ++gFrame;
    if (gClicksWait && gFrame != gClicksAfterFrame) {
      gClicksWaitSince = 0;
    }
    ScrollAtEdge();
    // The frame's Lua runs before its paint, in which the game draws it (CScApp::Main asks for the paint).
    host::RunWhenIdle(&PlaceTask, 0);
    return 0;
  }

  /**
   * What griff.lua answered last: the game's thread asks it and waits (Ask).
   */
  int gAnswer = 0;

  int Answer(
    lua_State* const lua
  )
  {
    gAnswer = static_cast<int>(lua_tonumber(lua, 1));
    return 0;
  }

  // --- FAF's reach for a unit beside a tap ------------------------------------------------------

  /**
   * What Griff set FAF's ui_SelectTolerance to last, the half side of the square about the cursor in which the world
   * view picks a unit, and what it was before: the player's, as FAF's options set it, which goes back when Griff's
   * game ends.
   */
  bool gToleranceSet = false;
  float gTolerance = 0;
  float gPlayersTolerance = 0;

  /**
   * The console's command for the reach, in digits that it reads back as this very float: so the game knows its own
   * value at the next down, and the player's goes back as it was.
   */
  void ExecuteTolerance(
    const float value
  )
  {
    moho::CON_Execute(("ui_SelectTolerance " + moho::griff::tap::FloatText(value)).c_str());
  }

  /**
   * FAF's own console variable, as a PC player sets it, and only when it changes.
   */
  void SetTolerance(
    const float wanted
  )
  {
    const float now = moho::ui_SelectTolerance;
    if (now == wanted) {
      return;
    }
    // Set by someone else since Griff's last: the player's, or FAF's own as it leaves its reclaim mode.
    if (!gToleranceSet || now != gTolerance) {
      gPlayersTolerance = now;
    }
    gToleranceSet = true;
    gTolerance = wanted;
    ExecuteTolerance(wanted);
  }

  /**
   * What a finger beside it means, as the selection's right click or an armed order is for it (`pulls`, griff.lua
   * Pulls), and FAF's cursor is on then (Griff Enhanced; moho::UI_SetCursorPull). From a finger's down to Griff's own
   * clicks, which are where they are.
   */
  void SetPull(
    const int pulls
  )
  {
    moho::UI_SetCursorPull(gPull.load(), (pulls & kPullsEnemies) != 0, (pulls & kPullsWrecks) != 0);
  }

  /**
   * No draft any more on the game's side: its plans, its buildings, what a finger showed of it; the touch layer hears
   * it with the next read. The tick's clicks, which hold what they click, end by themselves.
   */
  void ForgetDraft()
  {
    gDraft.Close();
    gDraftBlueprints.clear();
    gDraftLine.clear();
    gTaken = TakenPlans{};
    gAimShown = false;
    gAimOnMap = false;
    const std::lock_guard<std::mutex> lock(gDraftShownMutex);
    gDraftShown = {0};
  }

  int Ended(
    lua_State*
  )
  {
    if (gToleranceSet && moho::ui_SelectTolerance == gTolerance) {
      ExecuteTolerance(gPlayersTolerance);
    }
    gToleranceSet = false;
    SetPull(0);
    ForgetDraft();
    gEscapes = false;
    gCrowd = Crowd{};
    {
      const std::lock_guard<std::mutex> lock(gOpenedMutex);
      gOpened.clear();
    }
    // A rest's mark and its Shift go with the game, as does a Distribute orders that waits for a frame.
    ForgetRest();
    StopDistributing();
    // The orders of this game: no watch, record or undo button any more; an undo the button asked for that waits is not
    // done.
    gWatch = Watch{};
    DropRecord();
    gUndone.Clear();
    gGuardsWithCtrl.clear();
    // Its groups, and the camera's room past the map's edges, which the next game measures anew.
    ForgetGroups();
    moho::griff::camera_clear::gWorldCamera = moho::griff::camera_clear::Margins{};
    // The last game's selection and its handle: the next game's first frame reports its own.
    gSelection = Selection{};
    {
      const std::lock_guard<std::mutex> lock(gHandleMutex);
      gHandle = Handle{};
      gFree = moho::griff::place::Cross{};
      gCircles = Circles{};
    }
    // Clicks that wait for a frame get none any more: their next step ends them, Shift too.
    if (gClicking) {
      gClicksWait = false;
      gClicksWaitSince = 0;
      host::RunOnGameThread(&ClickStepTask, 0);
    }
    return 0;
  }

  // --- The draft's binders: what griff.lua tells it and asks of it ---------------------------------

  constexpr char kDraftHelp[] =
    "Griff_Draft(blueprintId) - Griff's draft opens with this building, or takes it for its next plans";
  constexpr char kDraftPlansHelp[] = "Griff_DraftPlans() - how many plans Griff's draft holds; -1 without a draft";
  constexpr char kDraftRefusedHelp[] = "Griff_DraftRefused() - an order mode was refused while the draft has plans: a "
                                       "hint asks for its tick or cross first";
  constexpr char kDraftEndHelp[] = "Griff_DraftEnd() - Griff's empty draft ends, as an order mode is armed";

  /**
   * What goes into a console command when the draft is ticked (StartBuild): FAF's ids are letters, digits and
   * underscores.
   */
  [[nodiscard]] bool PlainId(
    const char* const id
  )
  {
    if (id == nullptr || *id == 0) {
      return false;
    }
    for (const char* at = id; *at != 0; ++at) {
      const char letter = *at;
      if (!((letter >= 'a' && letter <= 'z') || (letter >= 'A' && letter <= 'Z') || (letter >= '0' && letter <= '9') ||
            letter == '_')) {
        return false;
      }
    }
    return true;
  }

  /**
   * What the draft takes of the blueprint `id`: its footprint, its skirt and the deposit it wants.
   */
  [[nodiscard]] moho::RUnitBlueprint* BlueprintBuilding(
    const char* const id,
    moho::griff::draft::Building& building
  )
  {
    moho::CWldSession* const session = moho::WLD_GetActiveSession();
    if (!PlainId(id) || session == nullptr || session->mRules == nullptr) {
      return nullptr;
    }
    moho::RResId resource{};
    (void)scfa::STR_SetFilename(&resource.name, scfa::StrArg(id));
    moho::RUnitBlueprint* const blueprint = session->mRules->GetUnitBlueprint(resource);
    if (blueprint == nullptr) {
      return nullptr;
    }
    building.id = id;
    building.footprintX = (std::max)(1, static_cast<int>(blueprint->mFootprint.mSizeX));
    building.footprintZ = (std::max)(1, static_cast<int>(blueprint->mFootprint.mSizeZ));
    building.skirtOffsetX = blueprint->Physics.SkirtOffsetX;
    building.skirtOffsetZ = blueprint->Physics.SkirtOffsetZ;
    building.skirtSizeX = blueprint->Physics.SkirtSizeX;
    building.skirtSizeZ = blueprint->Physics.SkirtSizeZ;
    switch (blueprint->Physics.BuildRestriction) {
    case moho::RULEUBR_OnMassDeposit:
      building.deposit = moho::griff::draft::Deposit::kMass;
      break;
    case moho::RULEUBR_OnHydrocarbonDeposit:
      building.deposit = moho::griff::draft::Deposit::kHydrocarbon;
      break;
    default:
      building.deposit = moho::griff::draft::Deposit::kNone;
      break;
    }
    return blueprint;
  }

  /**
   * The draft is open with this building picked: the next frame shows it, but a finger that comes before needs to know
   * at once.
   */
  void ShowDraftOpen(
    const moho::griff::draft::Building& picked
  )
  {
    const float deposit = picked.deposit != moho::griff::draft::Deposit::kNone ? 1.0f : 0.0f;
    const std::lock_guard<std::mutex> lock(gDraftShownMutex);
    if (gDraftShown.empty() || gDraftShown[0] == 0) {
      gDraftShown = {1, deposit, 0, 0, 0, 0};
    } else {
      gDraftShown[1] = deposit;
    }
  }

  /**
   * A building of FAF's construction panel goes into the draft (griff.lua BuildIconClicked), not while Griff's own
   * clicks run, whose draft it is.
   */
  int PickForDraft(
    lua_State* const lua
  )
  {
    const char* const id = lua_tostring(lua, 1);
    moho::CWldSession* const session = moho::WLD_GetActiveSession();
    if (gClicking || !PlainId(id) || session == nullptr || session->mRules == nullptr) {
      return 0;
    }
    moho::griff::draft::Building building;
    moho::RUnitBlueprint* const blueprint = BlueprintBuilding(id, building);
    if (blueprint == nullptr) {
      scfa::Warnf("Griff: no blueprint %s for the draft", id);
      return 0;
    }
    if (moho::griff::undo::OpeningEndsRecord(gDraft.Open(), gRecord.kept)) {
      EndRecord();
    }
    gDraftBlueprints[building.id] = blueprint;
    gDraft.Pick(building);
    ShowDraftOpen(building);
    return 0;
  }

  int DraftPlans(
    lua_State* const lua
  )
  {
    lua_pushnumber(lua, gDraft.Open() ? static_cast<lua_Number>(gDraft.Plans().size()) : -1);
    return 1;
  }

  int DraftRefused(
    lua_State*
  )
  {
    Hint(kHintFirstTickOrCross);
    return 0;
  }

  int DraftEnd(
    lua_State*
  )
  {
    if (!gClicking) {
      ForgetDraft();
    }
    return 0;
  }

  constexpr char kEscapesHelp[] =
    "Griff_Escapes() - whether Griff's Esc, the cross, shows: the draft, an armed command mode "
    "or the selection to put away";

  int Escapes(
    lua_State* const lua
  )
  {
    lua_pushboolean(lua, gEscapes.load() ? 1 : 0);
    return 1;
  }

  moho::CScrLuaBinder
    gWantedBinder(moho::SCR_UserLuaInitSet(), "Griff_Wanted", &Wanted, nullptr, "<global>", kWantedHelp);
  moho::CScrLuaBinder gBoxBinder(moho::SCR_UserLuaInitSet(), "Griff_Box", &ReportBox, nullptr, "<global>", kBoxHelp);
  moho::CScrLuaBinder gFrameBinder(moho::SCR_UserLuaInitSet(), "Griff_Frame", &Frame, nullptr, "<global>", kFrameHelp);
  moho::CScrLuaBinder
    gAnswerBinder(moho::SCR_UserLuaInitSet(), "Griff_Answer", &Answer, nullptr, "<global>", kAnswerHelp);
  moho::CScrLuaBinder gEndedBinder(moho::SCR_UserLuaInitSet(), "Griff_Ended", &Ended, nullptr, "<global>", kEndedHelp);
  moho::CScrLuaBinder
    gDraftBinder(moho::SCR_UserLuaInitSet(), "Griff_Draft", &PickForDraft, nullptr, "<global>", kDraftHelp);
  moho::CScrLuaBinder gDraftPlansBinder(
    moho::SCR_UserLuaInitSet(),
    "Griff_DraftPlans",
    &DraftPlans,
    nullptr,
    "<global>",
    kDraftPlansHelp
  );
  moho::CScrLuaBinder gDraftRefusedBinder(
    moho::SCR_UserLuaInitSet(),
    "Griff_DraftRefused",
    &DraftRefused,
    nullptr,
    "<global>",
    kDraftRefusedHelp
  );
  moho::CScrLuaBinder
    gDraftEndBinder(moho::SCR_UserLuaInitSet(), "Griff_DraftEnd", &DraftEnd, nullptr, "<global>", kDraftEndHelp);
  moho::CScrLuaBinder
    gEscapesBinder(moho::SCR_UserLuaInitSet(), "Griff_Escapes", &Escapes, nullptr, "<global>", kEscapesHelp);

  // --- Griff's pieces in FAF's UI (griffhud.lua) ---------------------------------------------------------------------

  constexpr char kHudHelp[] =
    "Griff_Hud() - how the touch layer has Griff's rail, undo button and draft's tick and cross: looks, undo, undoLeft";
  constexpr char kHudPlacesHelp[] =
    "Griff_HudPlaces(left, top, right, bottom, aside, ...) - where griffhud.lua drew Box, "
    "Plus, the undo's button, the draft's tick and cross and the tick with Plus's +";

  /**
   * How the touch layer has the rail's Box and Plus (platform::touch::Rail::Look, two bits each, Box's first: idle,
   * held, lit), a finger on the draft's tick, its cross, the undo's button and the tick with Plus's +
   * (moho::griff::input::kHudHeld), and the undo's button (moho::griff::input::kHudUndo: none, offered with the part
   * of its time left, waiting for its undo), for griffhud.lua, which draws them (moho::griff::input::SetHud).
   */
  std::atomic<int> gHudLooks{0};
  std::atomic<int> gUndoShown{0};
  std::atomic<float> gUndoLeft{0};

  /**
   * Where griffhud.lua drew what a finger takes on the touch layer's side, Box, Plus, the undo's button, the draft's
   * tick, its cross and the tick with Plus's +: left, top, right and bottom in the picture's pixels and 1 where
   * something the player opened of FAF's lies over it, or FAF's UI is hidden, for each
   * (moho::griff::input::HudPlaces); all 0 until it said.
   */
  constexpr std::size_t kHudPlaces = 30;
  static_assert(
    kHudPlaces == moho::griff::input::kHudPiece * moho::griff::input::kHudPieces,
    "moho::griff::input::HudPlaces holds them all"
  );
  std::mutex gHudPlacesMutex;
  std::array<float, kHudPlaces> gHudPlaces{};

  int Hud(
    lua_State* const lua
  )
  {
    lua_pushnumber(lua, static_cast<lua_Number>(gHudLooks.load()));
    lua_pushnumber(lua, static_cast<lua_Number>(gUndoShown.load()));
    lua_pushnumber(lua, static_cast<lua_Number>(gUndoLeft.load()));
    return 3;
  }

  int HudPlaces(
    lua_State* const lua
  )
  {
    std::array<float, kHudPlaces> places{};
    for (std::size_t at = 0; at < kHudPlaces && static_cast<int>(at) < lua_gettop(lua); ++at) {
      places[at] = static_cast<float>(lua_tonumber(lua, static_cast<int>(at) + 1));
    }
    const std::lock_guard<std::mutex> lock(gHudPlacesMutex);
    gHudPlaces = places;
    return 0;
  }

  moho::CScrLuaBinder gHudBinder(moho::SCR_UserLuaInitSet(), "Griff_Hud", &Hud, nullptr, "<global>", kHudHelp);
  moho::CScrLuaBinder
    gHudPlacesBinder(moho::SCR_UserLuaInitSet(), "Griff_HudPlaces", &HudPlaces, nullptr, "<global>", kHudPlacesHelp);

  // --- What the player opened of FAF's (opened.lua) ------------------------------------------------------------------

  constexpr char kOpenedHelp[] = "Griff_Opened(left, top, right, bottom, ...) - what the player opened of FAF's that "
                                 "shows, which Griff's pieces step aside from";

  /**
   * What the player opened of FAF's that shows now, four numbers a box; none: nothing.
   */
  int ReportOpened(
    lua_State* const lua
  )
  {
    const int count = lua_gettop(lua) / 4 * 4;
    std::vector<float> opened;
    opened.reserve(static_cast<std::size_t>(count));
    for (int at = 1; at <= count; ++at) {
      opened.push_back(static_cast<float>(lua_tonumber(lua, at)));
    }
    const std::lock_guard<std::mutex> lock(gOpenedMutex);
    gOpened = std::move(opened);
    return 0;
  }

  moho::CScrLuaBinder
    gOpenedBinder(moho::SCR_UserLuaInitSet(), "Griff_Opened", &ReportOpened, nullptr, "<global>", kOpenedHelp);

  // --- The queues: what FAF's UI holds of the units' orders ----------------------------------------------------------

  /**
   * A unit of this game by its entity id, while it lives.
   */
  [[nodiscard]] moho::UserUnit* UnitOf(
    const int id
  )
  {
    moho::CWldSession* const session = moho::WLD_GetActiveSession();
    moho::UserEntity* const entity =
      session != nullptr ? session->LookupEntityId(static_cast<moho::EntId>(id)) : nullptr;
    return entity != nullptr ? entity->IsUserUnit() : nullptr;
  }

  /**
   * A command of this game's by its id, while a unit still has it in its queue.
   */
  [[nodiscard]] moho::UserCommandIssueHelper* CommandOf(
    const int id
  )
  {
    moho::CWldSession* const session = moho::WLD_GetActiveSession();
    return session != nullptr ? moho::FindCommandIssueHelperInSession(session, id) : nullptr;
  }

  [[nodiscard]] int IdOf(
    const moho::UserEntity& entity
  )
  {
    return static_cast<int>(entity.mParams.mEntityId);
  }

  /**
   * A command's target for the undo's rules.
   */
  [[nodiscard]] moho::griff::undo::Aim AimOf(
    const moho::UserTarget& target
  )
  {
    if (target.targetType != moho::UserTargetType::Entity) {
      return {.x = target.position.x, .z = target.position.z};
    }
    const moho::UserEntity* const entity = target.targetEntity.GetObjectPtr();
    return entity != nullptr ? moho::griff::undo::Aim{.entity = IdOf(*entity)} : moho::griff::undo::Aim{.gone = true};
  }

  /**
   * One of a unit's command queues: its own, or a factory's rally route (none for other units).
   */
  [[nodiscard]] moho::UserCommandQueue* CommandsOf(
    moho::UserUnit& unit,
    const bool route
  )
  {
    return route ? unit.GetFactoryCommandQueue() : unit.GetCommandQueue();
  }

  /**
   * A command of a queue as the undo reads it: by its own id, the engine's whole one; where FAF draws its waypoint,
   * which is where the entity it targets is for one on an entity; the building it builds.
   */
  [[nodiscard]] moho::griff::undo::Entry EntryOf(
    moho::UserCommandIssueHelper& helper
  )
  {
    moho::griff::undo::Entry entry;
    entry.id = static_cast<int>(helper.mConstantData.cmd);
    moho::EUnitCommandType type = moho::ResolveCommandIssueHelperCommandType(helper);
    scfa::RRef typeRef{};
    typeRef = scfa::MakeRRef<moho::EUnitCommandType>(&type);
    entry.type = typeRef.GetLexical().c_str();
    const moho::math::Vector3f at = moho::ResolveCommandGraphAnchorWorldPosition(helper);
    entry.place = moho::griff::undo::Place{at.x, at.y, at.z};
    const moho::SSTITarget& target = helper.mVariableData.mTarget1;
    if (target.mType == moho::EAiTargetType::AITARGET_Entity) {
      entry.target = static_cast<int>(target.mEntityId);
    }
    if (type == moho::EUnitCommandType::UNITCOMMAND_BuildMobile && helper.mConstantData.blueprint != nullptr) {
      const char* const id = helper.mConstantData.blueprint->mBlueprintId.c_str();
      entry.blueprint = PlainId(id) ? id : "";
    }
    const std::string_view data = helper.mConstantData.unk2.view();
    if (type == moho::EUnitCommandType::UNITCOMMAND_Script && data.find("AttackMove") != std::string_view::npos) {
      entry.task = "AttackMove";
    }
    return entry;
  }

  /**
   * A queue's orders as FAF's UI holds them now: what the sim took, with the UI's edits it has not taken yet over it.
   */
  [[nodiscard]] std::vector<moho::griff::undo::Entry> QueueOf(
    moho::UserCommandQueue* const commands
  )
  {
    std::vector<moho::griff::undo::Entry> queue;
    if (commands == nullptr) {
      return queue;
    }
    for (const moho::WeakPtr<moho::UserCommandIssueHelper>& link : *moho::GetUserUnitManagerQueueLinks(commands)) {
      if (moho::UserCommandIssueHelper* const helper = link.GetObjectPtr(); helper != nullptr) {
        queue.push_back(EntryOf(*helper));
      }
    }
    return queue;
  }

  /**
   * What the sim holds of a queue as of the last sync, without the UI's edits: its primary links, which the sync sets
   * from the unit's commands (ResyncUserCommandQueueLinks).
   */
  [[nodiscard]] std::vector<moho::griff::undo::Entry> HeldOf(
    moho::UserCommandQueue& commands
  )
  {
    std::vector<moho::griff::undo::Entry> queue;
    for (const moho::WeakPtr<moho::UserCommandIssueHelper>& link : commands.primaryLinks) {
      if (moho::UserCommandIssueHelper* const helper = link.GetObjectPtr(); helper != nullptr) {
        queue.push_back(EntryOf(*helper));
      }
    }
    return queue;
  }

  /**
   * An edit of a queue's as FAF's UI made it (moho::griff::undo::Edit).
   */
  [[nodiscard]] moho::griff::undo::Edit EditFrom(
    const moho::UserManagerHelperEntry& edit
  )
  {
    moho::griff::undo::Edit made;
    switch (edit.mEdit) {
    case moho::EUserQueueEdit::Add:
      made.kind = moho::griff::undo::EditKind::kAdd;
      break;
    case moho::EUserQueueEdit::Reset:
      made.kind = moho::griff::undo::EditKind::kReset;
      break;
    case moho::EUserQueueEdit::Remove:
      made.kind = moho::griff::undo::EditKind::kRemove;
      break;
    }
    made.command = edit.mHelper != nullptr ? static_cast<int>(edit.mHelper->mConstantData.cmd) : 0;
    made.beat = static_cast<int>(edit.mCommandId);
    return made;
  }

  /**
   * A queue's newest edit as FAF's UI made it, as long as the sim has not taken it (moho::griff::undo::Edit).
   */
  [[nodiscard]] moho::griff::undo::Edit EditOf(
    const moho::UserCommandQueue& commands
  )
  {
    return commands.issueQueue.empty() ? moho::griff::undo::Edit{} : EditFrom(commands.issueQueue.back());
  }

  /**
   * Whether the sync has reached a beat for a queue: no edit of that beat waits in the queue (UserUnit::Tick drops
   * them as the sync reaches their beat; a later replacing order of the gesture's clears them too).
   */
  [[nodiscard]] bool SyncReached(
    const moho::UserCommandQueue& commands,
    const int command,
    const moho::CmdId beat
  )
  {
    const auto waits = [beat](const moho::CmdId due) {
      return due - beat <= 0;
    };
    for (std::size_t at = 0; at < commands.issueQueue.size(); ++at) {
      if (waits(commands.issueQueue[at].mCommandId)) {
        return false;
      }
    }
    const moho::UserCommandIssueHelper* const helper =
      moho::FindCommandIssueHelperInSession(moho::WLD_GetActiveSession(), static_cast<moho::CmdId>(command));
    if (helper != nullptr) {
      for (std::size_t at = 0; at < helper->mLocalQueue.size(); ++at) {
        if (waits(helper->mLocalQueue[at].mCmdId)) {
          return false;
        }
      }
    }
    return true;
  }

  /**
   * The game's tick as of the syncs applied so far (CWldSession::mGameTick, which a paused game holds); 0 without a
   * game.
   */
  [[nodiscard]] int GameTick()
  {
    const moho::CWldSession* const session = moho::WLD_GetActiveSession();
    return session != nullptr ? session->mGameTick : 0;
  }

  /**
   * A read of what the sim holds of a replaced queue (`taken`), before its replacement landed.
   */
  void Read(
    moho::UserCommandQueue& commands,
    Queue& queue
  )
  {
    queue.taken = HeldOf(commands);
    queue.readTick = GameTick();
    for (moho::griff::undo::Unsynced& order : queue.unsynced) {
      order.read = order.read || SyncReached(commands, order.command, static_cast<moho::CmdId>(order.beat));
    }
  }

  /**
   * What the sim holds of the queues the gesture's orders replaced, read each frame until the replacement landed: from
   * then on it is what the units still held when it did.
   */
  void ReadTaken(
    std::unordered_map<int, Stored>& stored
  )
  {
    for (auto& [id, kept] : stored) {
      const bool reading = (kept.own.snapshot && !kept.own.landed) || (kept.route.snapshot && !kept.route.landed);
      moho::UserUnit* const unit = reading ? UnitOf(id) : nullptr;
      for (const bool route : {false, true}) {
        Queue& queue = route ? kept.route : kept.own;
        if (!queue.snapshot || queue.landed) {
          continue;
        }
        moho::UserCommandQueue* const commands = unit != nullptr ? CommandsOf(*unit, route) : nullptr;
        if (commands == nullptr || SyncReached(*commands, queue.command, queue.beat)) {
          const moho::CWldSession* const session = moho::WLD_GetActiveSession();
          queue.landed = true;
          queue.stale = session != nullptr &&
            moho::griff::undo::Stale(queue.readTick, session->mGameTick, session->mLastBeatWasTick != 0);
        } else {
          Read(*commands, queue);
        }
      }
    }
  }

  /**
   * Whether the sim has taken what the UI ordered the units: none of their queues' edits is pending, so their queues
   * are the sim's (UserCommandQueue::issueQueue), a factory's own and its rally route alike.
   */
  [[nodiscard]] bool SimTook(
    const std::unordered_map<int, Stored>& stored
  )
  {
    return std::all_of(stored.begin(), stored.end(), [](const auto& item) {
      moho::UserUnit* const unit = item.second.own.ordered || item.second.route.ordered ? UnitOf(item.first) : nullptr;
      if (unit == nullptr) {
        return true;
      }
      for (const bool route : {false, true}) {
        const moho::UserCommandQueue* const commands = CommandsOf(*unit, route);
        if (commands != nullptr && !commands->issueQueue.empty()) {
          return false;
        }
      }
      return true;
    });
  }

  /**
   * The selection's units as a gesture begins, for its undo: each queue's orders.
   */
  [[nodiscard]] std::unordered_map<int, Stored> StoreSelection()
  {
    std::unordered_map<int, Stored> stored;
    moho::CWldSession* const session = moho::WLD_GetActiveSession();
    if (session == nullptr) {
      return stored;
    }
    const std::vector<moho::UserUnit*> units = SelectedUnits(*session);
    for (moho::UserUnit* const unit : units) {
      Stored& kept = stored[IdOf(*unit)];
      for (const bool route : {false, true}) {
        moho::UserCommandQueue* const commands = CommandsOf(*unit, route);
        Queue& queue = route ? kept.route : kept.own;
        queue.before = QueueOf(commands);
        if (commands == nullptr) {
          continue;
        }
        queue.edit = EditOf(*commands);
        std::vector<moho::griff::undo::Edit> edits;
        for (const moho::UserManagerHelperEntry& edit : commands->issueQueue) {
          if (edit.mHelper != nullptr) {
            edits.push_back(EditFrom(edit));
          }
        }
        queue.unsynced = moho::griff::undo::UnsyncedOf(edits, queue.before, HeldOf(*commands));
      }
      kept.focus = static_cast<int>(unit->mUnitVarDat.mFocusUnit);
    }
    return stored;
  }

  /**
   * An order of the watched gesture's went to a unit selected as it began: into the queue whose newest edit it is now
   * (moho::griff::undo::TookOrder), which it replaced if `clear`.
   */
  void NoteOrder(
    const int id,
    Stored& kept,
    const bool clear
  )
  {
    moho::UserUnit* const unit = UnitOf(id);
    if (unit == nullptr) {
      return;
    }
    for (const bool route : {false, true}) {
      moho::UserCommandQueue* const commands = CommandsOf(*unit, route);
      Queue& queue = route ? kept.route : kept.own;
      const moho::griff::undo::Edit edit = commands != nullptr ? EditOf(*commands) : moho::griff::undo::Edit{};
      // An Add is the queue's newest edit, so the queue is there and its last edit names the order's command.
      if (!moho::griff::undo::TookOrder(queue.edit, edit) || commands->issueQueue.back().mHelper == nullptr) {
        continue;
      }
      queue.edit = edit;
      queue.ordered = true;
      queue.given.push_back(EntryOf(*commands->issueQueue.back().mHelper));
      if (!clear || queue.replaced) {
        continue;
      }
      queue.replaced = true;
      const moho::UserManagerHelperEntry& reset = commands->issueQueue.front();
      if (reset.mEdit == moho::EUserQueueEdit::Reset) {
        queue.snapshot = true;
        queue.beat = reset.mCommandId;
        queue.command = edit.command;
        Read(*commands, queue);
      }
    }
  }

  /**
   * The selection's units now.
   */
  [[nodiscard]] std::vector<int> SelectedIds()
  {
    std::vector<int> ids;
    moho::CWldSession* const session = moho::WLD_GetActiveSession();
    if (session != nullptr) {
      const std::vector<moho::UserUnit*> units = SelectedUnits(*session);
      for (moho::UserUnit* const unit : units) {
        ids.push_back(IdOf(*unit));
      }
    }
    return ids;
  }

  /**
   * Units for griff.lua, a Lua list of their ids: {12,34}.
   */
  [[nodiscard]] std::string UnitList(
    const std::vector<int>& units
  )
  {
    std::string list = "{";
    for (std::size_t at = 0; at < units.size(); ++at) {
      list += (at == 0 ? "" : ",") + std::to_string(units[at]);
    }
    return list + "}";
  }

  // --- The groups: Supreme Commander 2's, of the units a gesture ordered or a factory order made ---------------------

  /**
   * Each of one's own mobile units' group (src/moho/ui/GriffGroups.h): the gesture that ordered it last, or the run of
   * the factory that made it where no gesture has ordered it since.
   */
  moho::griff::groups::Book gGroups;

  /**
   * The factories one's own orders gave builds to (FAF's BuildFactory), with their runs: the units one makes one after
   * another of one kind while its queue does not run empty, one group each (moho::griff::groups::Runs).
   */
  moho::griff::groups::Runs<moho::RUnitBlueprint> gRuns;

  /**
   * The group icons the last frame placed (Griff_Groups), each with its group's origin: a tap goes by them. And which
   * of them is the whole selection's, none but its group's units; -1 for none.
   */
  std::vector<moho::griff::groups::Icon> gIcons;
  std::vector<moho::griff::groups::Origin> gIconOrigins;
  int gIconOfSelection = -1;

  /**
   * The group the ladder's first tap selected by its icon, by that tap's number: its next rung selects it again and
   * brings the camera, wherever the icon has gone meanwhile.
   */
  int gGroupTap = 0;
  moho::griff::groups::Origin gGroupTapped;

  void ClearIcons()
  {
    gIcons.clear();
    gIconOrigins.clear();
    gIconOfSelection = -1;
  }

  /**
   * The game is over: its groups go.
   */
  void ForgetGroups()
  {
    gGroups.Clear();
    gRuns.Clear();
    ClearIcons();
    gGroupTap = 0;
  }

  /**
   * Griff Enhanced: there are icons a finger's drag may start on.
   */
  bool DrawsFromIcons()
  {
    return gDrawsFromGroups.load() && !gIcons.empty();
  }

  /**
   * Griff Enhanced: the circles a finger's drag can start on: the icons with all of their reach on the free map, so
   * that a finger on a panel beside one is the panel's. The reach is a tap's while troops are selected, and for the
   * whole selection's, in whose place there is no handle, the handle's at least.
   */
  Circles CirclesOver(
    const moho::griff::place::FreeMap& free
  )
  {
    Circles circles;
    if (!DrawsFromIcons()) {
      return circles;
    }
    for (std::size_t at = 0; at < gIcons.size(); ++at) {
      const bool selection = static_cast<int>(at) == gIconOfSelection;
      moho::griff::groups::Icon place = gIcons[at];
      place.radius += gNearReachWithTroops.load();
      if (selection) {
        place.radius = std::max(place.radius, gTouchRadius.load());
      }
      if (free.DiscFree(place.x, place.y, place.radius)) {
        circles.places.push_back(place);
        circles.numbers.push_back(moho::griff::groups::NumberOf(gIconOrigins[at]));
        circles.selection = circles.selection || selection;
      }
    }
    return circles;
  }

  /**
   * The side of a group's icon, in the strategic icons' pixels, which FAF's option strat_icon_scale scales: FAF's
   * largest unit icon's, a selected land unit's (its 16 at rest).
   */
  constexpr float kIconSide = 20;

  /**
   * One of the focus army's mobile units that lives: what a group holds.
   */
  [[nodiscard]] bool Groupable(
    const moho::UserUnit& unit
  )
  {
    const moho::CWldSession* const session = moho::WLD_GetActiveSession();
    const moho::RUnitBlueprint* const blueprint = unit.GetBlueprint();
    return session != nullptr && unit.mArmy != nullptr && unit.mArmy == session->GetFocusArmy() && !unit.IsDead() &&
      blueprint != nullptr && blueprint->IsMobile();
  }

  /**
   * A watched gesture's order went to these units: those of them that a group holds are the gesture's group, and where
   * they were before goes with the watch, for its undo (Book::Undone).
   */
  void GroupOrdered(
    const std::vector<int>& units
  )
  {
    if (gWatch.tick) {
      return;
    }
    std::vector<int> grouped;
    for (const int id : units) {
      if (const moho::UserUnit* const unit = UnitOf(id); unit != nullptr && Groupable(*unit)) {
        grouped.push_back(id);
      }
    }
    const std::vector<moho::griff::groups::Earlier> moved =
      gGroups.Ordered(static_cast<std::uint32_t>(gWatch.number), grouped);
    gWatch.earlier.insert(gWatch.earlier.end(), moved.begin(), moved.end());
  }

  /**
   * Each frame: the units the factories finished go to their runs' groups, before a factory whose queue is empty ends
   * its run (moho::griff::groups::Runs ends it once what the factory builds is finished).
   */
  void KeepGroups()
  {
    for (const int id : gRuns.Built()) {
      moho::UserUnit* const unit = UnitOf(id);
      if (unit != nullptr && !unit->IsDead() && unit->IsBeingBuilt()) {
        continue;
      }
      const bool made = unit != nullptr && Groupable(*unit);
      if (const std::uint32_t run = gRuns.Finished(id, made ? unit->GetBlueprint() : nullptr); run != 0) {
        gGroups.Made(id, run);
      }
    }
    for (const int id : gRuns.Factories()) {
      moho::UserUnit* const factory = UnitOf(id);
      if (factory == nullptr || factory->IsDead()) {
        gRuns.Gone(id);
        continue;
      }
      if (factory->mUnitVarDat.mCommands.empty()) {
        gRuns.Emptied(id);
      }
      if (
        moho::UserUnit* const built = UnitOf(static_cast<int>(factory->mUnitVarDat.mFocusUnit));
        built != nullptr && built->IsBeingBuilt()
      ) {
        gRuns.Building(id, IdOf(*built));
      }
    }
    std::vector<int> gone;
    for (const auto& [origin, units] : gGroups.UnitsByOrigin()) {
      for (const int id : units) {
        if (const moho::UserUnit* const unit = UnitOf(id); unit == nullptr || !Groupable(*unit)) {
          gone.push_back(id);
        }
      }
    }
    for (const int id : gone) {
      gGroups.Gone(id);
    }
  }

  /**
   * The colour the game draws one's own strategic icons in (CWldSession::RenderStrategicIcons): the army's, or FAF's
   * team colour where those are on; as a colour of FAF's UI, its hex digits.
   */
  [[nodiscard]] std::string IconColour(
    const moho::CWldSession& session,
    const moho::UserArmy& army
  )
  {
    const std::size_t index = static_cast<std::size_t>(army.mArmyIndex);
    const bool team = session.mTeamColorMode && army.mArmyIndex >= 0 && index < moho::kTeamColorPaletteSize;
    const std::uint32_t colour = team ? moho::teamcolors[index] : army.mVarDat.mPlayerColorBgra;
    char text[16];
    std::snprintf(text, sizeof text, "%08x", static_cast<unsigned>(colour));
    return text;
  }

  constexpr char kGroupsHelp[] = "Griff_Groups(places) - each frame: Griff's groups kept, and with `places` their "
                                 "icons, four numbers each into it (x, y, "
                                 "count, all selected); answers how many, their side in the picture's pixels and the "
                                 "colour of one's own strategic icons";

  /**
   * Each frame of the session's UI (griffgroups.lua): the groups kept; then, with a table for them, the icons of the
   * groups the game draws strategic icons for, at their units' middle on the main map's view.
   */
  int Groups(
    lua_State* const lua
  )
  {
    KeepGroups();
    ClearIcons();
    const auto answer = [lua](const std::size_t count, const float side, const std::string& colour) {
      lua_pushnumber(lua, static_cast<lua_Number>(count));
      lua_pushnumber(lua, side);
      lua_pushstring(lua, colour.c_str());
      return 3;
    };
    moho::CWldSession* const session = moho::WLD_GetActiveSession();
    moho::UserArmy* const army = session != nullptr ? session->GetFocusArmy() : nullptr;
    MapView map;
    if (
      !lua_istable(lua, 1) || army == nullptr || !MainMap(map) || !map.view->mIconsVisible || !moho::ui_RenderIcons ||
      !moho::ui_NisRenderIcons
    ) {
      return answer(0, 0, "");
    }
    moho::CameraImpl* const camera = map.view->GetCamera();
    const moho::VMatrix4& viewport = camera->CameraGetView().viewport;
    const moho::math::Vector3f focus = camera->GetTargetPosition();
    // The renderer's zoom: the view's width at the focus, with the camera's LOD scale (its viewport's row 1).
    const float zoom =
      viewport.r[1].x * focus.x + viewport.r[1].y * focus.y + viewport.r[1].z * focus.z + viewport.r[1].w;
    const float maxZoom = camera->GetMaxZoom();
    const float side = kIconSide * moho::ui_StrategicIconScale;
    const std::size_t selectedUnits = SelectedUnits(*session).size();
    int at = 1;
    for (const auto& [origin, units] : gGroups.UnitsByOrigin()) {
      if (units.size() < moho::griff::groups::kGroupUnits) {
        continue;
      }
      bool drawn = moho::ui_AlwaysRenderStrategicIcons;
      bool selected = true;
      float sumX = 0;
      float sumY = 0;
      float sumZ = 0;
      // KeepGroups left the book only units that live.
      for (const int id : units) {
        moho::UserUnit* const unit = UnitOf(id);
        const moho::RMeshBlueprint* const mesh = unit->mVariableData.mMeshBlueprint;
        drawn = drawn || mesh == nullptr || moho::griff::groups::DrawsIcon(zoom, mesh->mIconFadeInZoom, maxZoom);
        selected = selected && session->mSelection.Find(unit) != session->mSelection.end();
        const moho::math::Vector3f place = unit->GetInterpolatedPosition(session->mTimeSinceLastTick);
        sumX += place.x;
        // Where the unit's own icon is.
        sumY += place.y + moho::StrategicIconLift(*unit, *unit->mParams.mBlueprint);
        sumZ += place.z;
      }
      const float count = static_cast<float>(units.size());
      float x = 0;
      float y = 0;
      if (!drawn || !Project(map, sumX / count, sumY / count, sumZ / count, x, y) || !map.box.Contains(x, y)) {
        continue;
      }
      for (const float value : {x, y, count, selected ? 1.0f : 0.0f}) {
        lua_pushnumber(lua, value);
        lua_rawseti(lua, 1, at++);
      }
      if (selected && units.size() == selectedUnits) {
        gIconOfSelection = static_cast<int>(gIcons.size());
      }
      gIcons.push_back(moho::griff::groups::Icon{x, y, side / 2});
      gIconOrigins.push_back(origin);
    }
    return answer(gIcons.size(), side, IconColour(*session, *army));
  }

  moho::CScrLuaBinder
    gGroupsBinder(moho::SCR_UserLuaInitSet(), "Griff_Groups", &Groups, nullptr, "<global>", kGroupsHelp);

  // --- The orders' binders: what griff.lua tells of the orders FAF's UI gives ----------------------------------------

  constexpr char kOrderedHelp[] = "Griff_Ordered(commandType, attackMove, clear, unitIds, targetId) - "
                                  "FAF's UI gave an order: a watched gesture's is its record's, any other ends that";

  [[nodiscard]] int Whole(
    lua_State* const lua,
    const int index
  )
  {
    return static_cast<int>(lua_tonumber(lua, index));
  }

  [[nodiscard]] std::string Text(
    lua_State* const lua,
    const int index
  )
  {
    const char* const text = lua_tostring(lua, index);
    return text != nullptr ? text : "";
  }

  /**
   * An entity's id as FAF's UI Lua gives it, a string of its digits (the game's Lua numbers would round the larger
   * ones); kNoTarget for none.
   */
  [[nodiscard]] int EntityIdOf(
    const std::string& text
  )
  {
    char* end = nullptr;
    const unsigned long long id = std::strtoull(text.c_str(), &end, 10);
    return end != text.c_str() && *end == 0 ? static_cast<int>(static_cast<std::uint32_t>(id))
                                            : moho::griff::undo::kNoTarget;
  }

  /**
   * A list of entity ids as griff.lua gives it: their strings, with commas between.
   */
  [[nodiscard]] std::vector<int> EntityIdsOf(
    const std::string& text
  )
  {
    std::vector<int> ids;
    std::size_t from = 0;
    while (from < text.size()) {
      const std::size_t comma = (std::min)(text.find(',', from), text.size());
      if (const int id = EntityIdOf(text.substr(from, comma - from)); id != moho::griff::undo::kNoTarget) {
        ids.push_back(id);
      }
      from = comma + 1;
    }
    return ids;
  }

  void FinishUndo();

  /**
   * The undo of record `number` is over and did what `said` says (kUndoneWhole, kUndoneInPart, kNotUndone): the touch
   * layer hears it (kSaidUndone).
   */
  void SayUndone(
    const int number,
    const int said
  )
  {
    Say(kSaidUndone, number, said);
    if (said == kUndoneInPart) {
      Hint(kHintUndoneInPart);
    } else if (said == kNotUndone) {
      Hint(kHintNotUndone);
    }
  }

  /**
   * The record goes: an undo the button asked for it that waits is not done, and the touch layer hears so, never that
   * it just went.
   */
  void DropRecord()
  {
    if (gRecord.number != 0 && gRecord.asked) {
      SayUndone(gRecord.number, kNotUndone);
    }
    gRecord = Record{};
  }

  /**
   * The undo's record is gone: an order came that no gesture's watch counted, or one whose undo would save nothing,
   * and only the last order counts; or what a record of Griff's own keeps would undo what came after its gesture.
   */
  void EndRecord()
  {
    if (gRecord.number != 0) {
      DropRecord();
      Say(kSaidOrdered, 0, 0);
    }
  }

  /**
   * A record of Griff's own (Kept), which ordered nothing: the undo's button takes it back from now on, one level, as
   * a gesture's orders (EndWatch), and any order ends it as ever.
   */
  void Offer(
    Record record
  )
  {
    DropRecord();
    gRecord = std::move(record);
    gRecord.number = ++gRecords;
    Say(kSaidOrdered, gRecord.number, 0);
  }

  /**
   * Whether the record is a gesture's orders, which the tap ladder's attack-move in place of a move joins.
   */
  [[nodiscard]] bool OrdersRecorded()
  {
    return gRecord.number != 0 && gRecord.kept == Kept::kOrders;
  }

  /**
   * Whether FAF's capping may ring this unit for a Guard of engineers on it (capping.lua AssistToCap, 3835): a
   * structure that extracts mass, a radar, an omni sensor or an artillery structure, by its options.
   */
  [[nodiscard]] bool CappingRings(
    const moho::UserEntity& unit
  )
  {
    const moho::CWldSession* const session = moho::WLD_GetActiveSession();
    const moho::REntityBlueprint* const blueprint = unit.mParams.mBlueprint;
    if (session == nullptr || session->mRules == nullptr || blueprint == nullptr) {
      return true;
    }
    const auto in = [&](const char* const category) {
      const moho::EntityCategorySet* const set = session->mRules->GetEntityCategory(category);
      return set == nullptr || set->ContainsBit(blueprint->mBlueprintOrdinal);
    };
    return in("STRUCTURE") && (in("MASSEXTRACTION") || in("RADAR") || in("OMNI") || in("ARTILLERY"));
  }

  /**
   * FAF's assist-to-upgrade (its options assist_to_upgrade and assist_to_upgrade_radar): its UI orders an extractor's
   * or a radar's upgrade a frame or more after a Guard on it (commandmode.lua OnGuardIssued forks UpgradeUnit, which.
   */
  [[nodiscard]] bool AssistsUpgrade(
    const std::string& type,
    const bool clear,
    const std::vector<int>& units
  )
  {
    if (!moho::griff::undo::AssistUpgrade(type, clear, units.size())) {
      return false;
    }
    const int target = units.front();
    if (gWatch.number != 0 && gWatch.guarded.count(target) != 0) {
      ++gWatch.upgrades;
      return true;
    }
    for (Record* const record : {&gRecord, &gUndoing.record}) {
      if (record->number != 0 && record->guarded.count(target) != 0) {
        ++record->upgrades;
        return true;
      }
    }
    if (gUndoing.record.number != 0 && gUndoing.again.count(target) != 0) {
      return true;
    }
    std::vector<int> turned;
    const bool undone = gUndone.Upgraded(target, GameTick(), turned);
    for (const int number : turned) {
      SayUndone(number, kUndoneInPart);
    }
    return undone;
  }

  /**
   * Of every order FAF's UI gives: a Guard given with Ctrl noted (gGuardsWithCtrl), its count for the clicks that run,
   * with the entity it targets.
   */
  int Ordered(
    lua_State* const lua
  )
  {
    const std::string type = Text(lua, 1);
    const bool attackMove = Whole(lua, 2) != 0;
    const bool clear = Whole(lua, 3) != 0;
    const std::vector<int> units = EntityIdsOf(Text(lua, 4));
    const int target = EntityIdOf(Text(lua, 5));
    // FAF's copy of an engineer's queue goes with a Guard given with Ctrl (OnGuardCopy, which reads the key as this
    // does, after it): the Guard's command, each unit's newest edit now, is noted for the undo's plan.
    if (type == "Guard" && target != moho::griff::undo::kNoTarget && moho::MAUI_KeyIsDown(moho::MKEY_CONTROL)) {
      for (const int id : units) {
        moho::UserUnit* const unit = UnitOf(id);
        moho::UserCommandQueue* const commands = unit != nullptr ? unit->GetCommandQueue() : nullptr;
        const moho::griff::undo::Edit edit = commands != nullptr ? EditOf(*commands) : moho::griff::undo::Edit{};
        if (edit.kind == moho::griff::undo::EditKind::kAdd) {
          gGuardsWithCtrl.insert(edit.command);
        }
      }
    }
    if (AssistsUpgrade(type, clear, units)) {
      return 0;
    }
    if (gClicking) {
      ++gClicks.ordered;
      ++gClicks.orders;
      gClicks.orderedTarget = target;
    }
    // The factories given builds, whose units are their runs' groups (KeepGroups).
    if (type == "BuildFactory") {
      for (const int factory : units) {
        gRuns.Ordered(factory);
      }
    }
    if (gWatch.number != 0 && moho::griff::undo::Takeable(type, attackMove)) {
      GroupOrdered(units);
      const bool held = std::ranges::any_of(units, [](const int id) {
        const moho::UserUnit* const unit = UnitOf(id);
        return unit != nullptr && unit->HoldsOrders();
      });
      if (held) {
        gWatch.held = true;
        EndRecord();
        return 0;
      }
      std::unordered_map<int, Stored>& stored = gWatch.joins ? gRecord.stored : gWatch.stored;
      for (const int unit : units) {
        if (const auto kept = stored.find(unit); kept != stored.end()) {
          NoteOrder(unit, kept->second, clear);
        } else {
          gWatch.unknown = true;
        }
      }
      if (type == "Guard" && target != moho::griff::undo::kNoTarget) {
        gWatch.guarded.insert(target);
      }
      gWatch.any = true;
    } else if (!(gClicking && gClicks.finish == &FinishUndo)) {
      EndRecord();
    }
    return 0;
  }

  moho::CScrLuaBinder
    gOrderedBinder(moho::SCR_UserLuaInitSet(), "Griff_Ordered", &Ordered, nullptr, "<global>", kOrderedHelp);

  constexpr char kGroupStoredHelp[] =
    "Griff_GroupStored(group, appended, before, after) - a group of Griff's control groups "
    "was stored, by Plus's append (or while FAF's option to steal from other control groups "
    "is On) or not: the ids of the units it held before and of those now";

  /**
   * A group stored by a rest on its slot (the hook of FAF's controlgroups.lua, after its hint): the touch layer buzzes
   * once.
   */
  int GroupStored(
    lua_State* const lua
  )
  {
    Say(kSaidGroupStored, 0, 0);
    const int group = Whole(lua, 1);
    const bool appended = Whole(lua, 2) != 0;
    std::vector<int> before = EntityIdsOf(Text(lua, 3));
    switch (moho::griff::undo::OutcomeOfStore(
      gRecord.kept, gRecord.group, group, appended, before, EntityIdsOf(Text(lua, 4))
    )) {
    case moho::griff::undo::StoreOutcome::kOffer: {
      Record stored;
      stored.kept = Kept::kGroup;
      stored.group = group;
      stored.held = std::move(before);
      Offer(std::move(stored));
      break;
    }
    case moho::griff::undo::StoreOutcome::kEnd:
      EndRecord();
      break;
    case moho::griff::undo::StoreOutcome::kKeep:
      break;
    }
    return 0;
  }

  moho::CScrLuaBinder gGroupStoredBinder(
    moho::SCR_UserLuaInitSet(),
    "Griff_GroupStored",
    &GroupStored,
    nullptr,
    "<global>",
    kGroupStoredHelp
  );

  /**
   * Runs griff.lua's function, which answers by Griff_Answer; 0 when it did not.
   */
  [[nodiscard]] int Ask(
    const char* const command
  )
  {
    gAnswer = 0;
    moho::CON_Execute(command);
    return gAnswer;
  }

  /**
   * Runs a call of griff.lua's of any length, such as one with a list of units.
   */
  void CallGriffLine(
    const std::string& call
  )
  {
    moho::CON_Execute((std::string(kGriffLua) + call).c_str());
  }

  /**
   * Whether the command mode armed is FAF's attack-move, as its orders panel's button arms it (griff.lua
   * AttackMoveArmed).
   */
  [[nodiscard]] bool AttackMoveArmed()
  {
    return CommandModeArmed() && Ask(kAttackMoveArmed) == kYes;
  }

  // --- The watch over a gesture's orders -----------------------------------------------------------------------------

  /**
   * The watched gesture is over: if it ordered, it is the record the undo's button takes back from now on, one level,
   * and the touch layer hears of it (kSaidOrdered).
   */
  void EndWatch()
  {
    if (gWatch.number == 0) {
      return;
    }
    Watch watch = std::move(gWatch);
    gWatch = Watch{};
    if (!watch.any || watch.held) {
      return;
    }
    const bool joined = watch.joins && OrdersRecorded();
    if (!joined) {
      DropRecord();
      gRecord.number = ++gRecords;
      gRecord.stored = std::move(watch.stored);
    }
    gRecord.gestures.push_back(static_cast<std::uint32_t>(watch.number));
    gRecord.earlier.insert(gRecord.earlier.end(), watch.earlier.begin(), watch.earlier.end());
    gRecord.unknown = gRecord.unknown || watch.unknown;
    gRecord.guarded.insert(watch.guarded.begin(), watch.guarded.end());
    gRecord.upgrades += watch.upgrades;
    Say(kSaidOrdered, gRecord.number, 0);
  }

  /**
   * A gesture that may order begins: what FAF's UI orders from now on is its own, until the watch with its number ends
   * (EndWatchTask), or the next gesture's begins.
   */
  [[nodiscard]] int WatchOrders(
    const bool join
  )
  {
    if (gClicking) {
      return 0;
    }
    EndWatch();
    gWatch.number = ++gWatches;
    gWatch.joins = join && OrdersRecorded();
    if (!gWatch.joins) {
      gWatch.stored = StoreSelection();
    }
    return gWatch.number;
  }

  void EndWatchTask(
    const Argument watch
  )
  {
    try {
      if (gWatch.number != 0 && static_cast<Argument>(gWatch.number) == watch && moho::UI_GamePlaying()) {
        EndWatch();
      }
    } catch (const std::exception& exception) {
      scfa::Warnf("Griff: %s", exception.what());
    }
  }

  /**
   * The watch ends after the input that the task running now gives: its clicks.
   */
  void EndWatchAfterInput(
    const int watch
  )
  {
    if (watch != 0) {
      host::RunOnGameThread(&EndWatchTask, static_cast<Argument>(watch));
    }
  }

  /**
   * A first finger came down here: what a rest of the gesture before it found is over (RestTask); on the map or the
   * minimap the camera's glide or flight stops.
   */
  void DownTask(
    const Argument places
  )
  {
    const int x = Coordinate(places, 0);
    const int y = Coordinate(places, 1);
    const bool box = Coordinate(places, 2) != 0;
    try {
      ForgetRest();
      if (!moho::UI_GamePlaying() || ClicksRun()) {
        return;
      }
      if (WorldViewAt(static_cast<float>(x), static_cast<float>(y)) != nullptr) {
        moho::CON_Execute(kStopCamera);
      }
      if (!CommandModeArmed()) {
        const bool troops = !box && Ask(kTroops) == kYes;
        SetTolerance(troops ? gNearReachWithTroops.load() : gNearReach.load());
      }
      if (gPull.load() > 0) {
        SetPull(box ? 0 : Ask(kPulls));
      }
    } catch (const std::exception& exception) {
      scfa::Warnf("Griff: %s", exception.what());
    }
  }

  // --- The clicks, on the game's thread ------------------------------------------------------

  /**
   * Shift's holders: a held Plus, and an action that Plus counts for, around its clicks. The key goes down with the
   * first and up with the last, so a held Plus stays held through the action.
   */
  int gShiftHolders = 0;

  void HoldShift()
  {
    if (gShiftHolders++ == 0) {
      host::Key(VK_SHIFT, TRUE);
    }
  }

  /**
   * After Shift went up, in the task after its key: a command mode that orders with Shift used ends, as FAF ends it at
   * its next beat once Shift is up (griff.lua ShiftLetGo), which a paused game does not have.
   */
  void ShiftLetGoTask(
    const Argument
  )
  {
    try {
      if (moho::UI_GamePlaying()) {
        moho::CON_Execute(kShiftLetGo);
      }
    } catch (const std::exception& exception) {
      scfa::Warnf("Griff: %s", exception.what());
    }
  }

  void ReleaseShift()
  {
    if (gShiftHolders > 0 && --gShiftHolders == 0) {
      host::Key(VK_SHIFT, FALSE);
      // From a task its input and tasks come next, in order (host::RunOnGameThread): FAF has taken the clicks and
      // the key by then.
      host::RunOnGameThread(&ShiftLetGoTask, 0);
    }
  }

  /**
   * A mouse's click there, press and release.
   */
  void Click(
    const int button,
    const int x,
    const int y
  )
  {
    host::TouchButton(button, TRUE, x, y);
    host::TouchButton(button, FALSE, x, y);
  }

  /**
   * A click as a mouse's with Shift held, if `shift`, for the next action of a lit or held Plus.
   */
  void ClickWith(
    const bool shift,
    const int button,
    const int x,
    const int y
  )
  {
    if (shift) {
      HoldShift();
    }
    Click(button, x, y);
    if (shift) {
      ReleaseShift();
    }
  }

  /**
   * The UI's click where a tap or a rest goes, with the tap help (moho::touch::clicks::ClickNear), with Shift's if
   * `shift`.
   */
  void ClickUi(
    const bool shift,
    const float x,
    const float y,
    const int button
  )
  {
    if (shift) {
      HoldShift();
    }
    moho::touch::clicks::ClickNear(x, y, gTapReach.load(), gTapSmallSide.load(), button);
    if (shift) {
      ReleaseShift();
    }
  }

  /**
   * Whether a tap here on the map meant a small control beside it, which the tap help clicks instead (UI_TapTarget):
   * as with the mouse scheme, a tap 2 mm beside a tech tab is the tab's.
   */
  [[nodiscard]] bool MeantSmallControl(
    const float x,
    const float y
  )
  {
    float targetX = x;
    float targetY = y;
    return moho::UI_TapTarget(x, y, gTapReach.load(), gTapSmallSide.load(), &targetX, &targetY) &&
      (targetX != x || targetY != y);
  }

  /**
   * Whether a tap here is on the world, the map's or the minimap's, and not on a small control beside it.
   */
  [[nodiscard]] bool TapsWorld(
    const int x,
    const int y
  )
  {
    return WorldViewAt(static_cast<float>(x), static_cast<float>(y)) != nullptr &&
      !MeantSmallControl(static_cast<float>(x), static_cast<float>(y));
  }

  /**
   * Whether a tap here is the UI's: a panel's, the minimap's, or a small control's beside it.
   */
  [[nodiscard]] bool UiTap(
    const int x,
    const int y
  )
  {
    return !OnMap(static_cast<float>(x), static_cast<float>(y)) ||
      MeantSmallControl(static_cast<float>(x), static_cast<float>(y));
  }

  /**
   * A tap of the touch layer's (moho::griff::input::SmartTap): where its finger was, the rail's bits, its step on the
   * ladder, the ladder's first tap, and its number for the answer.
   */
  struct Tap
  {
    int x = 0;
    int y = 0;
    int rail = 0;
    int step = kStepTap;
    int baseX = 0;
    int baseY = 0;
    int number = 0;
  };

  std::mutex gTapsMutex;
  std::deque<Tap> gTaps;

  /**
   * What a kStepTap was, for the ladder (TouchInput::TapLadder), and with Box counting, which the touch layer then
   * leaves to this answer.
   */
  void AnswerTap(
    const Tap& tap,
    const int kind,
    const moho::griff::tap::Outcome outcome = moho::griff::tap::Outcome::kOther
  )
  {
    const int used = (tap.rail & kRailBox) != 0 ? moho::griff::tap::Used(tap.rail, outcome) : 0;
    Say(kSaidTap, tap.number, kind | used << 8);
  }

  /**
   * A group's units as the book holds them now, by its origin; none where it is no group any more.
   */
  [[nodiscard]] std::vector<int> GroupUnits(
    const moho::griff::groups::Origin& origin
  )
  {
    const auto& groups = gGroups.UnitsByOrigin();
    const auto group = groups.find(origin);
    return group != groups.end() && group->second.size() >= moho::griff::groups::kGroupUnits ? group->second
                                                                                             : std::vector<int>{};
  }

  /**
   * How a group's icon takes a tap (griff.lua SelectGroup): its units are the selection, or join it (Plus), or with
   * Box join it or, where all of them are selected, leave it, as Box's tap does with one's own unit.
   */
  enum class GroupTap
  {
    kSelect = 0,
    kAdd = 1,
    kToggle = 2,
  };

  /**
   * A group by its icon (griff.lua SelectGroup), as `how` says, and with `camera` the camera goes to it as to a
   * control group selected twice. Nothing where it is no group any more.
   */
  void SelectGroup(
    const moho::griff::groups::Origin& origin,
    const GroupTap how,
    const bool camera
  )
  {
    const std::vector<int> units = GroupUnits(origin);
    if (!units.empty()) {
      CallGriffLine(
        "SelectGroup(" + UnitList(units) + ", " + std::to_string(static_cast<int>(how)) + ", " +
        (camera ? "true" : "false") + ")"
      );
    }
  }

  /**
   * A finger begins a route or a rest on a group's circle (moho::griff::input::TakeCircle): the group is the
   * selection, and as a selection that changes ends FAF's armed attack-move, one that is the group already stays as it
   * is. Where it is no group any more nothing is selected, so that the finger's route orders none of the units
   * selected before.
   */
  void TakeCircleTask(
    const Argument circle
  )
  {
    try {
      if (!moho::UI_GamePlaying()) {
        return;
      }
      if (ClicksRun()) {
        gCircleWaits = circle;
        return;
      }
      const moho::griff::groups::Origin origin = moho::griff::groups::OriginOf(circle);
      std::vector<int> units = GroupUnits(origin);
      if (units.empty()) {
        moho::CON_Execute(kDeselect);
        return;
      }
      std::vector<int> selected = SelectedIds();
      std::sort(units.begin(), units.end());
      std::sort(selected.begin(), selected.end());
      if (units == selected) {
        return;
      }
      SelectGroup(origin, GroupTap::kSelect, false);
      // The selection as the next frame reports it, for a rest that asks about its middle before that.
      const auto icon = std::find(gIconOrigins.begin(), gIconOrigins.end(), origin);
      gIconOfSelection = icon != gIconOrigins.end() ? static_cast<int>(icon - gIconOrigins.begin()) : -1;
      gSelection.count = 0;
      if (gIconOfSelection >= 0) {
        const moho::griff::groups::Icon& place = gIcons[static_cast<std::size_t>(gIconOfSelection)];
        gSelection.count = static_cast<int>(units.size());
        gSelection.middleX = place.x;
        gSelection.middleY = place.y;
        gSelection.units = Box{place.x, place.y, place.x, place.y};
      }
      // Nor is there the handle of the selection before.
      const std::lock_guard<std::mutex> lock(gHandleMutex);
      gHandle = Handle{};
    } catch (const std::exception& exception) {
      scfa::Warnf("Griff: %s", exception.what());
    }
  }

  /**
   * One's own units that a finger on the map may mean, the nearest first as FAF's cursor measures it: those a click
   * can select with their bounds within `reach` of it. What is in a transport, a factory or a carrier is not there
   * for a click, nor is a planned factory.
   */
  [[nodiscard]] std::vector<moho::griff::crowd::Unit> OwnUnitsAround(
    const float x,
    const float y,
    const float reach
  )
  {
    MapView map;
    moho::CWldSession* const session = moho::WLD_GetActiveSession();
    if (session == nullptr || !MapAt(static_cast<int>(x), static_cast<int>(y), map)) {
      return {};
    }
    const moho::GeomCamera3& camera = map.view->GetCamera()->CameraGetView();
    moho::CGeomSolid3 around = camera.Unproject(scfa::Rect2f{x - reach, y - reach, x + reach, y + reach});
    scfa::fastvector<moho::UserEntity*> found;
    (void)session->GetEntitySpatialDbStorage()->CollectInVolume(found, moho::ENTITYTYPE_Unit, &around);

    std::vector<std::pair<float, moho::griff::crowd::Unit>> byDistance;
    for (moho::UserEntity* const entity : found) {
      moho::UserUnit* const unit = entity->IsUserUnit();
      if (
        unit == nullptr || !session->CanSelectUnit(unit) || unit->IsBeingBuilt() ||
        entity->GetAttachmentParent() != nullptr || moho::PlannedFactoryManager::IsPlannedProxyUnit(unit)
      ) {
        continue;
      }
      // Measured as FAF's click measures (CUIWorldView::UpdateSelection): to the strategic icon where it draws.
      moho::math::Vector3f seen = entity->GetInterpolatedPosition(0.0f);
      seen.y += moho::ShownIconLift(*entity, *map.view->GetCamera());
      const moho::math::Vector2f at = camera.Project(seen);
      const float dx = at.x - x;
      const float dy = at.y - y;
      byDistance.push_back(
        {dx * dx + dy * dy, {.id = IdOf(*entity), .kind = entity->mParams.mBlueprint, .x = dx, .y = dy}}
      );
    }
    std::stable_sort(byDistance.begin(), byDistance.end(), [](const auto& one, const auto& other) {
      return one.first < other.first;
    });
    std::vector<moho::griff::crowd::Unit> units;
    for (const auto& [distance, unit] : byDistance) {
      units.push_back(unit);
    }
    return units;
  }

  /**
   * One of one's own units is the selection, as after a click on it; false where it is no more.
   */
  bool SelectOne(
    moho::CWldSession& session,
    const int id
  )
  {
    moho::UserUnit* const unit = UnitOf(id);
    if (unit == nullptr) {
      return false;
    }
    fa::vector<moho::UserUnit*> units;
    units.push_back(unit);
    session.SetSelectionUnits(units);
    return true;
  }

  /**
   * Griff Enhanced: a further tap on the unit selected takes the nearest one of another kind under the finger, where
   * there is one; false where the tap is FAF's click.
   */
  [[nodiscard]] bool SelectNextInCrowd(
    const Tap& tap
  )
  {
    const float reach = gCrowdReach.load();
    moho::CWldSession* const session = moho::WLD_GetActiveSession();
    if (reach <= 0 || session == nullptr) {
      return false;
    }
    const std::vector<moho::griff::crowd::Unit> under =
      OwnUnitsAround(static_cast<float>(tap.x), static_cast<float>(tap.y), reach);
    const std::optional<int> selected = OnlySelected(*session);
    const std::optional<int> next = gCrowd.choice.Next(under, selected);
    if (!next.has_value() || !SelectOne(*session, *next)) {
      // FAF's click takes the nearest.
      gCrowd.further = !under.empty() ? moho::griff::crowd::FurtherTapFor(under, under.front().id) : std::nullopt;
      return false;
    }
    gCrowd.further = moho::griff::crowd::FurtherTapFor(under, *next);
    gCrowd.tap = tap.number;
    gCrowd.before = *selected;
    return true;
  }

  /**
   * A tap where the finger was and the cursor has rested (TouchInput): FAF's click by what it lands on. The UI's
   * controls take it, with the tap help; a command mode that FAF's orders panel armed takes it (its attack-move too).
   */
  void TapByPlace(
    const Tap& tap
  )
  {
    const int x = tap.x;
    const int y = tap.y;
    const bool queue = (tap.rail & kRailQueue) != 0;
    const bool box = (tap.rail & kRailBox) != 0;
    // Griff Enhanced's key action that waits for a tap on the map, or on the minimap, runs at this one. No click: it
    // would end the mode as a right click does, which puts the action away.
    if (CommandModeArmed() && TapsWorld(x, y) && Ask(kTapForKey) == kYes) {
      AnswerTap(tap, kTapOther);
      return;
    }
    // With Box counting, the UI's tap and an armed mode's are none of Box's: it stays lit, Plus goes out.
    if (UiTap(x, y)) {
      ClickUi(queue, static_cast<float>(x), static_cast<float>(y), host::kButtonLeft);
      AnswerTap(tap, kTapUi);
      return;
    }
    if (CommandModeArmed()) {
      ClickWith(queue, host::kButtonLeft, x, y);
      AnswerTap(tap, kTapOther);
      return;
    }
    // What the cursor is over, where it rested: the finger's place.
    const int kind = Ask(kTapKind);
    const bool own = (kind & kOwnUnit) != 0;
    const bool troops = (kind & kTroopsSelected) != 0;
    if (moho::griff::groups::IconTakesTap(troops, (kind & kUnitUnder) != 0 && !own)) {
      const float reach = moho::griff::groups::IconReach(troops, gTapReach.load(), gNearReachWithTroops.load());
      if (
        const int icon = moho::griff::groups::IconAt(gIcons, static_cast<float>(x), static_cast<float>(y), reach);
        icon >= 0
      ) {
        gGroupTap = tap.number;
        gGroupTapped = gIconOrigins[static_cast<std::size_t>(icon)];
        SelectGroup(gGroupTapped, box ? GroupTap::kToggle : queue ? GroupTap::kAdd : GroupTap::kSelect, false);
        AnswerTap(tap, kTapGroup, box ? moho::griff::tap::Outcome::kBoxToggled : moho::griff::tap::Outcome::kOther);
        return;
      }
    }
    const bool selection = (kind & kSelection) != 0;
    if (box) {
      if (own) {
        ClickWith(true, host::kButtonLeft, x, y);
      }
      AnswerTap(
        tap, kTapOther, own ? moho::griff::tap::Outcome::kBoxToggled : moho::griff::tap::Outcome::kBoxFoundNothing
      );
      return;
    }
    if (own && !(queue && troops)) {
      if (!queue && SelectNextInCrowd(tap)) {
        AnswerTap(tap, kTapOwn);
        return;
      }
      ClickWith(queue, host::kButtonLeft, x, y);
      AnswerTap(tap, queue ? kTapOther : kTapOwn);
      return;
    }
    ClickWith(queue, selection ? host::kButtonRight : host::kButtonLeft, x, y);
    int answer = kTapOther;
    if (!selection) {
      answer = (kind & kUnitUnder) != 0 ? kTapOther : kTapEmpty;
    } else if ((kind & kMoveOrder) != 0 && !queue) {
      answer = kTapGround;
    }
    AnswerTap(tap, answer);
  }

  /**
   * A tap of the ladder above its first rung, by what its first tap was, whatever lies under this one: the UI's click
   * again where the first went, which the host makes the game's double click.
   */
  void TapByStep(
    const Tap& tap
  )
  {
    switch (tap.step) {
    case kStepTypeInView:
      // A double tap means the unit that was selected as it began, not the one its first tap took from the crowd.
      if (
        moho::CWldSession* const session = moho::WLD_GetActiveSession(); session != nullptr && tap.number == gCrowd.tap
      ) {
        SelectOne(*session, gCrowd.before);
      }
      moho::CON_Execute(kTypeInView);
      break;
    case kStepAgain:
      if (UiTap(tap.baseX, tap.baseY)) {
        ClickUi(false, static_cast<float>(tap.baseX), static_cast<float>(tap.baseY), host::kButtonLeft);
      } else {
        Click(host::kButtonLeft, tap.baseX, tap.baseY);
      }
      break;
    case kStepAllOfType:
      moho::CON_Execute(kAllOfType);
      break;
    case kStepAttackMove:
      // FAF cannot change an order's kind: a new attack-move replaces the move, which replaced the queue too.
      if (CommandModeArmed()) {
        moho::CON_Execute(kEndCommandMode);
      }
      Click(ArmAttackMove() ? host::kButtonLeft : host::kButtonRight, tap.baseX, tap.baseY);
      break;
    case kStepAllMobile:
      moho::CON_Execute(kAllMobile);
      break;
    case kStepGroupAgain:
      if (tap.number == gGroupTap) {
        SelectGroup(gGroupTapped, GroupTap::kSelect, true);
      }
      break;
    default:
      break;
    }
  }

  void SmartTapTask(
    const Argument
  )
  {
    Tap tap;
    {
      const std::lock_guard<std::mutex> lock(gTapsMutex);
      if (gTaps.empty()) {
        return;
      }
      tap = gTaps.front();
      gTaps.pop_front();
    }
    try {
      if (moho::UI_GamePlaying()) {
        const bool again = tap.step == kStepAgain;
        if (
          ClicksRun() ||
          ((tap.step == kStepTap || again) && Covered(again ? tap.baseX : tap.x, again ? tap.baseY : tap.y))
        ) {
          // The undo's or the tick's clicks run, which a click of the finger's would come between; or one of the touch
          // layer's pieces came over the place the finger went down at: the piece's, never the game's.
          if (tap.step == kStepTap) {
            AnswerTap(tap, kTapOther, moho::griff::tap::Outcome::kBoxFoundNothing);
          }
          return;
        }
        // A tap's own click, the ladder's attack-move in place of the move, and FAF's double click, which a UI's button
        // may order by, are watched; the ladder's other rungs only select.
        const bool orders = tap.step == kStepTap || again || tap.step == kStepAttackMove;
        const int watch = orders ? WatchOrders(tap.step == kStepAttackMove) : 0;
        if (tap.step == kStepTap) {
          TapByPlace(tap);
        } else {
          TapByStep(tap);
        }
        EndWatchAfterInput(watch);
      } else if (tap.step == kStepTap || tap.step == kStepAgain) {
        // No game behind the UI any more, such as at its end under FAF's last dialogs: a tap is the UI's, as the
        // mouse's.
        const bool again = tap.step == kStepAgain;
        ClickUi(
          false,
          static_cast<float>(again ? tap.baseX : tap.x),
          static_cast<float>(again ? tap.baseY : tap.y),
          host::kButtonLeft
        );
        if (!again) {
          AnswerTap(tap, kTapUi);
        }
      }
    } catch (const std::exception& exception) {
      scfa::Warnf("Griff: %s", exception.what());
    }
  }

  /**
   * Two fingers' tap: an armed command mode goes, as a right click puts it away; with none, the selection goes. Not
   * between Griff's own clicks, whose mode and selection it is.
   */
  void DeselectTask(
    const Argument
  )
  {
    try {
      if (moho::UI_GamePlaying() && !ClicksRun()) {
        moho::CON_Execute(CommandModeArmed() ? kEndCommandMode : kDeselect);
      }
    } catch (const std::exception& exception) {
      scfa::Warnf("Griff: %s", exception.what());
    }
  }

  /**
   * Two fingers' second tap (moho::griff::input::ZoomPop, griff.lua), which on a panel or the minimap does nothing
   * more than the first. Not between Griff's own clicks, which aim by the camera.
   */
  void ZoomPopTask(
    const Argument places
  )
  {
    try {
      const int x = Coordinate(places, 0);
      const int y = Coordinate(places, 1);
      if (OnMap(static_cast<float>(x), static_cast<float>(y)) && !ClicksRun()) {
        CallGriff("ZoomPop(%d, %d, %d)", x, y, static_cast<int>(CameraViewAt(x, y)));
      }
    } catch (const std::exception& exception) {
      scfa::Warnf("Griff: %s", exception.what());
    }
  }

  /**
   * A hint of the touch layer's (moho::griff::input::Hint): its kind and number.
   */
  void HintTask(
    const Argument places
  )
  {
    try {
      Hint(Coordinate(places, 0), Coordinate(places, 1));
    } catch (const std::exception& exception) {
      scfa::Warnf("Griff: %s", exception.what());
    }
  }

  /**
   * The camera to the selection; argument 1: a flight, else at once. Not while Griff's own clicks run, which aim by
   * it.
   */
  void ToGroupTask(
    const Argument fly
  )
  {
    try {
      if (moho::UI_GamePlaying() && !ClicksRun()) {
        CallGriff("ToGroup(%d)", fly != 0 ? 1 : 0, 0, 0);
      }
    } catch (const std::exception& exception) {
      scfa::Warnf("Griff: %s", exception.what());
    }
  }

  // --- The handle's rest: FAF's Distribute orders --------------------------------------------------------------------

  /**
   * The group's middle on the picture as griff.lua reported it in the last frame, the handle's group's (Report), where
   * it is on the main map: a cursor there is the map's.
   */
  [[nodiscard]] bool GroupMiddleOnMap(
    int& x,
    int& y
  )
  {
    const Selection selection = gSelection;
    x = static_cast<int>(std::lround(selection.middleX));
    y = static_cast<int>(std::lround(selection.middleY));
    return selection.count > 0 && OnMap(static_cast<float>(x), static_cast<float>(y));
  }

  /**
   * A finger rests on the handle (moho::griff::input::HandleRest, number `rest`): whether its lift gives FAF's
   * Distribute orders, with the cursor at the group's middle.
   */
  void HandleRestTask(
    const Argument rest
  )
  {
    bool distributes = false;
    try {
      int x = 0;
      int y = 0;
      if (moho::UI_GamePlaying() && !ClicksRun() && GroupMiddleOnMap(x, y)) {
        char call[64];
        std::snprintf(call, sizeof call, "CanDistribute(%d, %d)", x, y);
        distributes = Ask((std::string(kGriffLua) + call).c_str()) == kYes;
      }
      if (distributes) {
        moho::griff::shown::Set(moho::griff::shown::kRest, {static_cast<float>(kRestDistribute)});
      }
    } catch (const std::exception& exception) {
      scfa::Warnf("Griff: %s", exception.what());
      distributes = false;
    }
    Say(kSaidDistributes, static_cast<int>(rest), distributes ? 1 : 0);
  }

  /**
   * The lift of the handle's rest that distributes (moho::griff::input::Distribute): the cursor goes to the group's
   * middle, where it stays for a drawn frame.
   */
  void DistributeTask(
    const Argument
  )
  {
    StopDistributing();
    try {
      int x = 0;
      int y = 0;
      if (!moho::UI_GamePlaying() || ClicksRun()) {
        return;
      }
      if (!GroupMiddleOnMap(x, y)) {
        Hint(kHintCancelled);
        return;
      }
      host::MouseMove(x, y);
      Distributing waits;
      // Where the cursor went, within the game's clip of it: a later move would take it elsewhere.
      (void)::GetCursorPos(&waits.cursor);
      waits.afterFrame = gFrame;
      waits.since = Now();
      gDistributing = waits;
    } catch (const std::exception& exception) {
      scfa::Warnf("Griff: %s", exception.what());
    }
  }

  /**
   * After a frame drew the cursor at the group's middle: FAF's own key action G, Distribute orders, which takes the
   * selection's non-factory unit nearest the cursor's world place.
   */
  void DistributeAfterFrame()
  {
    const Distributing waited = gDistributing;
    gDistributing = Distributing{};
    if (moho::UI_GamePlaying() && !ClicksRun()) {
      POINT cursor{};
      (void)::GetCursorPos(&cursor);
      if (cursor.x != waited.cursor.x || cursor.y != waited.cursor.y || Outwaited(waited.since, Now())) {
        Hint(kHintCancelled);
      } else {
        moho::CON_Execute(kDistributeOrders);
        EndRecord();
      }
    }
    moho::touch::clicks::CursorFreed();
  }

  // --- Drags, the pan's glide and the pinch ---------------------------------------------------------

  /**
   * What a finger's drag pressed, for its end.
   */
  enum class Drag
  {
    kNone,
    kPan,
    kBox,
    kAddingBox,
    kPanel,
    kFormation,
    kQueuedFormation,
    kWaypoint,
  };

  Drag gDrag = Drag::kNone;
  /**
   * Griff Enhanced: what moves the map on while a finger's box, waypoint or draft is at the view's edge; none in any
   * other drag. A formation's drag only turns it, about a place that has to stay in view.
   */
  std::optional<moho::griff::edge::Scroll> gEdgeScroll;

  /**
   * The draft's drag under way, whose task shows it where the finger is; none in FAF's own drags.
   */
  struct DraftDrag
  {
    void (*show)(Argument) = nullptr;
    Argument places = 0;
    /**
     * The finger's place, and whether the map has moved under it.
     */
    int x = 0;
    int y = 0;
    bool scrolled = false;
  };

  DraftDrag gDraftDrag;

  /**
   * The drag that has just begun moves the map at the view's edges.
   */
  void StartEdgeScroll()
  {
    if (const float zone = gEdgeZone.load(); zone > 0) {
      gEdgeScroll.emplace(zone);
    }
  }

  /**
   * The map moves on for a finger here if it is at the view's edge, and whether it does: as by FAF's own scroll for a
   * mouse at the window's edge, with its option, but by the time that passed and slower where the finger only comes
   * near the edge.
   */
  bool PanAtEdge(
    moho::griff::edge::Scroll& scroll,
    const MapView& map,
    const float x,
    const float y
  )
  {
    if (!moho::ui_ScreenEdgeScrollView) {
      return false;
    }
    const moho::griff::edge::Pan pan = scroll.Step(map.box, x, y, Now());
    if (pan.x == 0 && pan.y == 0) {
      return false;
    }
    map.view->GetCamera()->CameraPan(moho::math::Vector2f(pan.x, pan.y));
    return true;
  }

  /**
   * A frame of the drag.
   */
  void ScrollAtEdge()
  {
    MapView map;
    if (!gEdgeScroll.has_value() || !MainMap(map)) {
      return;
    }
    // The finger rests on the glass while the map moves under it: its drag hears of the new place as of a move.
    if (gDraftDrag.show != nullptr) {
      if (!gDraft.Open()) {
        gDraftDrag = DraftDrag{};
        gEdgeScroll.reset();
        return;
      }
      const bool pans =
        PanAtEdge(*gEdgeScroll, map, static_cast<float>(gDraftDrag.x), static_cast<float>(gDraftDrag.y));
      gDraftDrag.scrolled = gDraftDrag.scrolled || pans;
      if (gDraftDrag.scrolled) {
        // To the drag's end, as the camera follows its pan for a while.
        gDraftDrag.show(gDraftDrag.places);
      }
      return;
    }
    int x = 0;
    int y = 0;
    host::CursorPos(x, y);
    if (PanAtEdge(*gEdgeScroll, map, static_cast<float>(x), static_cast<float>(y))) {
      host::MouseMove(x, y);
    }
  }
  /**
   * The watch over a formation's order, which its lift gives.
   */
  int gFormationWatch = 0;
  /**
   * The views whose cameras a pan and a pinch move, and their glides.
   */
  moho::griff::camera::Fingers gCameraFingers;

  /**
   * The camera of `view` glides on at this velocity, in the picture's pixels a second (griff.lua Glide), or stays
   * where it is.
   */
  void Glide(
    const int velocityX,
    const int velocityY,
    const moho::griff::camera::View view
  )
  {
    if (velocityX != 0 || velocityY != 0) {
      CallGriff(
        "Glide(%d, %d, %d, %d)",
        velocityX,
        velocityY,
        static_cast<int>(gGlideStop.load() + 0.5f),
        static_cast<int>(view)
      );
    }
  }

  /**
   * The order whose waypoint a finger drags (Drag::kWaypoint), as it was before: the record of Griff's own that the
   * drag becomes.
   */
  Record gDragged;

  /**
   * FAF's drag aimed this order again (moho::griff::undo::gAimed). The finger's own drag says itself what it changed
   * (WaypointDraggedTask).
   */
  void Aimed(
    const int command
  )
  {
    if (
      gRecord.number != 0 && gDragged.command != command &&
      moho::griff::undo::AimingEndsRecord(gRecord.kept, gRecord.command, command)
    ) {
      EndRecord();
    }
  }

  [[maybe_unused]] const bool gAimedAsked = (moho::griff::undo::gAimed = &Aimed, true);

  /**
   * A waypoint's drag is over: where it aimed the order at something else, the undo's button aims it back, if what it
   * was on still lives.
   */
  void WaypointDraggedTask(
    const Argument
  )
  {
    try {
      Record dragged = std::move(gDragged);
      gDragged = Record{};
      const moho::UserCommandIssueHelper* const helper = CommandOf(dragged.command);
      if (!moho::UI_GamePlaying() || helper == nullptr) {
        return;
      }
      const moho::griff::undo::Aim before = AimOf(dragged.target);
      const moho::griff::undo::Aim now = AimOf(moho::CommandTarget(*helper));
      if (moho::griff::undo::DragSavesWork(before, now)) {
        Offer(std::move(dragged));
      } else if (!(before == now)) {
        Aimed(dragged.command);
      }
    } catch (const std::exception& exception) {
      scfa::Warnf("Griff: %s", exception.what());
    }
  }

  /**
   * What the finger's drag pressed goes up here; a pan's camera glides on at the velocity, not while Griff's own
   * clicks run, which aim by the camera.
   */
  void EndDrag(
    const int x,
    const int y,
    const int velocityX,
    const int velocityY
  )
  {
    gEdgeScroll.reset();
    switch (gDrag) {
    case Drag::kPan:
      host::TouchButton(host::kButtonMiddle, FALSE, x, y);
      if ((velocityX != 0 || velocityY != 0) && !ClicksRun()) {
        Glide(velocityX, velocityY, gCameraFingers.Panned());
      }
      break;
    case Drag::kBox:
    case Drag::kPanel:
      host::TouchButton(host::kButtonLeft, FALSE, x, y);
      break;
    case Drag::kAddingBox:
      host::TouchButton(host::kButtonLeft, FALSE, x, y);
      ReleaseShift();
      break;
    case Drag::kWaypoint:
      host::TouchButton(host::kButtonLeft, FALSE, x, y);
      ReleaseShift();
      // After the release, at which FAF's drag aims the order.
      host::RunOnGameThread(&WaypointDraggedTask, 0);
      break;
    case Drag::kFormation:
    case Drag::kQueuedFormation:
      // FAF orders the formation as the right button goes up, facing the way the drag went.
      host::TouchButton(host::kButtonRight, FALSE, x, y);
      if (gDrag == Drag::kQueuedFormation) {
        ReleaseShift();
      }
      EndWatchAfterInput(gFormationWatch);
      gFormationWatch = 0;
      break;
    case Drag::kNone:
      break;
    }
    gDrag = Drag::kNone;
  }

  /**
   * GiveUpDrag's waypoint: back where its order is, and then the button and Shift go up.
   */
  void GiveUpWaypointTask(
    const Argument places
  )
  {
    try {
      gDragged = Record{};
      moho::UI_CancelCommandDrag();
    } catch (const std::exception& exception) {
      scfa::Warnf("Griff: %s", exception.what());
    }
    host::TouchButton(host::kButtonLeft, FALSE, Coordinate(places, 0), Coordinate(places, 1));
    ReleaseShift();
  }

  /**
   * GiveUpDrag's formation.
   */
  void GiveUpFormationTask(
    const Argument places
  )
  {
    try {
      if (moho::CMauiControl* const root = UiRoot(); root != nullptr) {
        for (moho::CMauiControl* control = root; control != nullptr; control = control->DepthFirstSuccessor(root)) {
          if (auto* const view = dynamic_cast<moho::CUIWorldView*>(control)) {
            view->mCommandData.mMode = moho::COMMOD_None;
          }
        }
      }
      if (
        moho::CWldSession* const session = moho::WLD_GetActiveSession();
        session != nullptr && session->mCurFormation != nullptr
      ) {
        session->mCurFormation->mReady = false;
        session->mCurFormation->Reset();
      }
      host::TouchButton(host::kButtonRight, FALSE, Coordinate(places, 0), Coordinate(places, 1));
      if (Coordinate(places, 2) != 0) {
        ReleaseShift();
      }
    } catch (const std::exception& exception) {
      scfa::Warnf("Griff: %s", exception.what());
    }
  }

  /**
   * The finger's drag goes without its lift (moho::griff::input::DragGiveUp: a second finger on FAF's formation or on
   * a waypoint's drag, the system taking the fingers, a new first finger): FAF's formation is given up, not ordered,
   * and the waypoint stays where it was.
   */
  void GiveUpDrag(
    const int x,
    const int y
  )
  {
    if (gDrag == Drag::kWaypoint) {
      gEdgeScroll.reset();
      // After the drag's moves, which come first.
      host::RunOnGameThread(&GiveUpWaypointTask, Places(x, y));
      gDrag = Drag::kNone;
      return;
    }
    if (gDrag != Drag::kFormation && gDrag != Drag::kQueuedFormation) {
      EndDrag(x, y, 0, 0);
      return;
    }
    host::RunOnGameThread(&GiveUpFormationTask, Places(x, y, gDrag == Drag::kQueuedFormation ? 1 : 0));
    // Nothing was ordered: the watch ends with no record.
    EndWatchAfterInput(gFormationWatch);
    gFormationWatch = 0;
    gDrag = Drag::kNone;
  }

  /**
   * A finger's drag (moho::griff::input::Drag): where it came down, where it is now, after a rest, the rail's bits,
   * its number.
   */
  struct DragStart
  {
    int x = 0;
    int y = 0;
    int nowX = 0;
    int nowY = 0;
    bool rested = false;
    int rail = 0;
    int number = 0;
  };

  std::mutex gDragsMutex;
  std::deque<DragStart> gDrags;

  // --- A finger's rest on the map: a waypoint to delete, a formation's right button ----------------------------------

  /**
   * What a finger that rests on the map found (RestTask), until its gesture goes on: a waypoint of the selection's
   * orders, marked for deletion, with Shift held so that FAF draws its command graph and FAF's cursor on the waypoint
   * (`aimX`, `aimY`); or the ground, where FAF's right click is a plain move for the selection, where the rest's right
   * button gives a formation (at the drag that follows, or as a click at the lift); or nothing of either.
   */
  enum class Rest
  {
    kNone,
    kWaypoint,
    kGround,
  };

  struct Resting
  {
    Rest kind = Rest::kNone;
    /**
     * On the ground, whether the drag that follows is FAF's formation (kRestDragGivesFormation, with mobile units
     * selected).
     */
    bool formation = false;
    int command = 0;
    int aimX = 0;
    int aimY = 0;
  };

  Resting gRest;

  /**
   * The rest's gesture went on, or went: a marked waypoint's Shift goes up, and its mark with it; its ring goes.
   */
  void ForgetRest()
  {
    if (gRest.kind == Rest::kWaypoint) {
      ReleaseShift();
    }
    gRest = Resting{};
    moho::griff::shown::Set(moho::griff::shown::kRest, {});
  }

  /**
   * The waypoint of the selection's orders nearest to a finger at this place on the map, within the tap help's reach:
   * one FAF draws in its command graph (moho::griff::undo::Removable), at the place it draws it.
   */
  [[nodiscard]] bool MarkWaypoint(
    const int x,
    const int y
  )
  {
    moho::CWldSession* const session = moho::WLD_GetActiveSession();
    MapView map;
    if (session == nullptr || !MapAt(x, y, map)) {
      return false;
    }
    const float reach = gTapReach.load();
    float nearest = reach * reach;
    Resting found;
    const std::vector<moho::UserUnit*> units = SelectedUnits(*session);
    for (moho::UserUnit* const unit : units) {
      for (const bool route : {false, true}) {
        moho::UserCommandQueue* const commands = CommandsOf(*unit, route);
        if (commands == nullptr) {
          continue;
        }
        for (const moho::WeakPtr<moho::UserCommandIssueHelper>& link : *moho::GetUserUnitManagerQueueLinks(commands)) {
          moho::UserCommandIssueHelper* const helper = link.GetObjectPtr();
          if (helper == nullptr) {
            continue;
          }
          const moho::griff::undo::Entry entry = EntryOf(*helper);
          float screenX = 0;
          float screenY = 0;
          if (
            !moho::griff::undo::Removable(entry) ||
            !Project(map, entry.place.x, entry.place.y, entry.place.z, screenX, screenY)
          ) {
            continue;
          }
          const float distance = (screenX - x) * (screenX - x) + (screenY - y) * (screenY - y);
          if (distance <= nearest) {
            nearest = distance;
            found = Resting{
              .kind = Rest::kWaypoint,
              .command = entry.id,
              .aimX = static_cast<int>(std::lround(screenX)),
              .aimY = static_cast<int>(std::lround(screenY))
            };
          }
        }
      }
    }
    if (found.kind != Rest::kWaypoint) {
      return false;
    }
    gRest = found;
    HoldShift();
    host::MouseMove(gRest.aimX, gRest.aimY);
    return true;
  }

  /**
   * How a resting finger's ring looks (moho::griff::tap::RestLook, griffmap.lua): what its drag gives, by what the
   * rest found, or nothing on a Checkbox of FAF's (`checkbox`). A waypoint that the drag takes along goes by the left
   * button's drag.
   */
  void ShowRest(
    const bool checkbox
  )
  {
    const moho::griff::tap::RestLook look =
      moho::griff::tap::RestLookOf(checkbox, gRest.kind == Rest::kWaypoint && !gDragsWaypoints.load(), gRest.formation);
    moho::griff::shown::Set(moho::griff::shown::kRest, {static_cast<float>(look)});
  }

  /**
   * FAF's cursor is on nothing that it is only beside (SetPull), now and for the rest's gesture: a rest is for the
   * ground under the finger, a formation or a box beside an enemy too.
   */
  void EndPull(
    const int x,
    const int y
  )
  {
    if (gPull.load() <= 0) {
      return;
    }
    SetPull(0);
    if (moho::CUIWorldView* const view = WorldViewAt(static_cast<float>(x), static_cast<float>(y)); view != nullptr) {
      view->UpdateSelection(moho::math::Vector2f(static_cast<float>(x), static_cast<float>(y)));
    }
  }

  /**
   * A finger rested here on the map (moho::griff::input::Rest), without Box: on a waypoint of the selection's orders
   * it is marked for deletion; on the ground, where FAF's right click is a plain move for the selection.
   */
  void RestTask(
    const Argument places
  )
  {
    const int x = Coordinate(places, 0);
    const int y = Coordinate(places, 1);
    try {
      ForgetRest();
      // The map of a game that goes on, as what a rest finds there is for orders. After the game's end DragTask still
      // takes the map, where the drag that may follow this rest boxes.
      const bool map = moho::UI_GamePlaying() && OnMap(static_cast<float>(x), static_cast<float>(y));
      if (map && !ClicksRun() && !Covered(x, y)) {
        EndPull(x, y);
        if (!CommandModeArmed() && !MarkWaypoint(x, y)) {
          // What the cursor is over, where it rests: the finger's place since its down.
          const int kind = Ask(kTapKind);
          if ((kind & kSelection) != 0 && (kind & kMoveOrder) != 0) {
            gRest.kind = Rest::kGround;
            gRest.formation = kRestDragGivesFormation && (kind & kMobileSelected) != 0;
          }
        }
      }
      ShowRest(!map && PressComesToCheckbox(static_cast<float>(x), static_cast<float>(y)));
    } catch (const std::exception& exception) {
      scfa::Warnf("Griff: %s", exception.what());
    }
  }

  /**
   * The rest's gesture went without its lift or a drag: a second finger came, or the system took the fingers.
   */
  void RestGoneTask(
    const Argument
  )
  {
    ForgetRest();
  }

  /**
   * Whether a press of `button` at the marked waypoint comes to it: FAF's cursor hovers it, and the press would not
   * pair with the press before it as the host's double click, which FAF's world view takes otherwise.
   */
  [[nodiscard]] bool MarkedTakes(
    const int button
  )
  {
    moho::CWldSession* const session = moho::WLD_GetActiveSession();
    return gRest.kind == Rest::kWaypoint && session != nullptr && session->CursorInfo().mIsDragger == gRest.command &&
      host::DoubleClickWait(button, gRest.aimX, gRest.aimY) == 0;
  }

  [[nodiscard]] bool DeleteMarked()
  {
    if (!MarkedTakes(host::kButtonRight)) {
      return false;
    }
    host::Key(VK_CONTROL, TRUE);
    host::MouseButton(host::kButtonRight, TRUE, gRest.aimX, gRest.aimY);
    host::MouseButton(host::kButtonRight, FALSE, gRest.aimX, gRest.aimY);
    host::Key(VK_CONTROL, FALSE);
    return true;
  }

  constexpr char kMarkedHelp[] = "Griff_Marked() - the waypoint a resting finger marked for deletion: x, y, z where "
                                 "FAF draws it, and whether FAF's cursor hovers it";

  /**
   * The marked waypoint (RestTask) for griffhud.lua, which marks it with FAF's Cancel icon while lifting would take it
   * out: where FAF draws it now (it goes with what its command targets).
   */
  int Marked(
    lua_State* const lua
  )
  {
    moho::CWldSession* const session = moho::WLD_GetActiveSession();
    if (gRest.kind != Rest::kWaypoint || session == nullptr) {
      return 0;
    }
    moho::UserCommandIssueHelper* const helper = moho::FindCommandIssueHelperInSession(session, gRest.command);
    if (helper == nullptr) {
      return 0;
    }
    const moho::math::Vector3f at = moho::ResolveCommandGraphAnchorWorldPosition(*helper);
    if (!std::isfinite(at.x) || !std::isfinite(at.y) || !std::isfinite(at.z)) {
      return 0;
    }
    lua_pushnumber(lua, at.x);
    lua_pushnumber(lua, at.y);
    lua_pushnumber(lua, at.z);
    lua_pushboolean(lua, session->CursorInfo().mIsDragger == gRest.command ? 1 : 0);
    return 4;
  }

  moho::CScrLuaBinder
    gMarkedBinder(moho::SCR_UserLuaInitSet(), "Griff_Marked", &Marked, nullptr, "<global>", kMarkedHelp);

  /**
   * Griff Enhanced: the waypoint that the rest marked goes with the finger, by FAF's own drag of it, the left button's
   * with Shift held, pressed where FAF's cursor hovers it.
   */
  [[nodiscard]] bool DragMarked(
    const DragStart& drag
  )
  {
    if (
      !gDragsWaypoints.load() || !drag.rested || !moho::UI_GamePlaying() || ClicksRun() ||
      !MarkedTakes(host::kButtonLeft)
    ) {
      return false;
    }
    const moho::UserCommandIssueHelper* const helper = CommandOf(gRest.command);
    if (helper == nullptr) {
      return false;
    }
    gDragged = Record{};
    gDragged.kept = Kept::kWaypoint;
    gDragged.command = gRest.command;
    gDragged.target = moho::CommandTarget(*helper);
    // Shift stays down from the mark (ForgetRest) to the drag's end.
    HoldShift();
    gDrag = Drag::kWaypoint;
    StartEdgeScroll();
    host::TouchButton(host::kButtonLeft, TRUE, gRest.aimX, gRest.aimY);
    host::MouseMove(drag.nowX, drag.nowY);
    // As a formation, it is given up where its fingers go without a lift.
    Say(kSaidFormation, drag.number, 0);
    return true;
  }

  /**
   * A finger's drag from where it came down, as the place wants it: on the map the middle button's, which pans the
   * camera, pressed where the finger is now so that the map does not jump by the slop it went; with Box.
   */
  void DragTask(
    const Argument
  )
  {
    DragStart drag;
    {
      const std::lock_guard<std::mutex> lock(gDragsMutex);
      if (gDrags.empty()) {
        return;
      }
      drag = gDrags.front();
      gDrags.pop_front();
    }
    EndDrag(drag.x, drag.y, 0, 0);
    try {
      if (DragMarked(drag)) {
        ForgetRest();
        return;
      }
    } catch (const std::exception& exception) {
      scfa::Warnf("Griff: %s", exception.what());
    }
    // What the rest before the drag found is this drag's, once: the rest's gesture goes on as the drag.
    const Rest rest = drag.rested ? gRest.kind : Rest::kNone;
    const bool formation = drag.rested && gRest.formation;
    ForgetRest();
    bool map = false;
    bool checkbox = false;
    // The view a pan's press comes to, whose camera the engine's drag moves.
    moho::griff::camera::View panned = moho::griff::camera::View::kMain;
    try {
      // A box, a panel's drag or a pan would come between the undo's or the tick's clicks; and one of the touch layer's
      // pieces that came over where the finger went down takes it.
      if (moho::UI_GamePlaying() && (ClicksRun() || Covered(drag.x, drag.y))) {
        return;
      }
      // Also after the game's end, whose map is still looked over (CameraAt): its rests find nothing (RestTask), so
      // there a drag pans, or boxes after a rest.
      map = OnMap(static_cast<float>(drag.x), static_cast<float>(drag.y));
      checkbox = !map && PressComesToCheckbox(static_cast<float>(drag.x), static_cast<float>(drag.y));
      if (map) {
        panned = CameraViewAt(drag.nowX, drag.nowY);
      }
    } catch (const std::exception& exception) {
      scfa::Warnf("Griff: %s", exception.what());
    }
    if (checkbox) {
      // A slide from the button presses nothing, as a mouse's: the pointer only goes with the finger.
    } else if (!map) {
      gDrag = Drag::kPanel;
      host::TouchButton(host::kButtonLeft, TRUE, drag.x, drag.y);
    } else if (rest == Rest::kWaypoint) {
      // The finger slid off the waypoint it marked: the mark went with Shift, and nothing is deleted.
    } else if (rest == Rest::kGround && formation && (drag.rail & kRailBox) == 0) {
      const bool queued = (drag.rail & kRailQueue) != 0;
      if (queued) {
        HoldShift();
      }
      gFormationWatch = WatchOrders(false);
      gDrag = queued ? Drag::kQueuedFormation : Drag::kFormation;
      host::TouchButton(host::kButtonRight, TRUE, drag.x, drag.y);
      // The touch layer gives a formation up where its fingers go without a lift (moho::griff::input::DragGiveUp).
      Say(kSaidFormation, drag.number, 0);
    } else if (drag.rested || (drag.rail & kRailBox) != 0) {
      const bool adding = (drag.rail & kRailQueue) != 0;
      if (adding) {
        HoldShift();
      }
      gDrag = adding ? Drag::kAddingBox : Drag::kBox;
      StartEdgeScroll();
      host::TouchButton(host::kButtonLeft, TRUE, drag.x, drag.y);
    } else {
      gDrag = Drag::kPan;
      gCameraFingers.Pan(panned);
      host::TouchButton(host::kButtonMiddle, TRUE, drag.nowX, drag.nowY);
      Say(kSaidPan, drag.number, 0);
    }
  }

  /**
   * The drag ends at a place, with the velocity a pan glides on at (SignedCoordinate).
   */
  void DragEndTask(
    const Argument places
  )
  {
    try {
      EndDrag(Coordinate(places, 0), Coordinate(places, 1), SignedCoordinate(places, 2), SignedCoordinate(places, 3));
    } catch (const std::exception& exception) {
      scfa::Warnf("Griff: %s", exception.what());
    }
  }

  /**
   * The drag goes without its lift, at a place (GiveUpDrag).
   */
  void DragGiveUpTask(
    const Argument places
  )
  {
    try {
      GiveUpDrag(Coordinate(places, 0), Coordinate(places, 1));
    } catch (const std::exception& exception) {
      scfa::Warnf("Griff: %s", exception.what());
    }
  }

  /**
   * The camera keeps what lies at a place under the fingers (griff.lua): from here on, at the pinch's start or when
   * one of two fingers lifted; and as they move.
   */
  void Pinch(
    const char* const format,
    const Argument places
  )
  {
    try {
      const int x = Coordinate(places, 0);
      const int y = Coordinate(places, 1);
      if (CameraAt(x, y) && !ClicksRun()) {
        const moho::griff::camera::View view = gCameraFingers.Pinch([x, y] {
          return CameraViewAt(x, y);
        });
        CallGriff(format, x, y, Coordinate(places, 2), static_cast<int>(view));
      }
    } catch (const std::exception& exception) {
      scfa::Warnf("Griff: %s", exception.what());
    }
  }

  void PinchStartTask(
    const Argument places
  )
  {
    Pinch("PinchStart(%d, %d, %d, %d)", places);
  }

  void PinchTask(
    const Argument places
  )
  {
    Pinch("Pinch(%d, %d, %d)", places);
  }

  /**
   * The fingers' lift ends the pinch griff.lua has (one that reached it), also one that the game's end came in the
   * middle of, while its session's UI is there to end it; the camera of its view glides on at the fingers' velocity.
   */
  void PinchEndTask(
    const Argument places
  )
  {
    try {
      const std::optional<moho::griff::camera::View> view = gCameraFingers.Lift();
      if (view && moho::WLD_GetActiveSession() != nullptr) {
        moho::CON_Execute(kPinchEnd);
        if (!ClicksRun()) {
          Glide(SignedCoordinate(places, 0), SignedCoordinate(places, 1), *view);
        }
      }
    } catch (const std::exception& exception) {
      scfa::Warnf("Griff: %s", exception.what());
    }
  }

  /**
   * A finger rested and lifted: on a waypoint it marked (RestTask), FAF's removal of that order, as a PC player's
   * Shift+Ctrl right click on it, and a hint where FAF's cursor did not hover it then.
   */
  void RestTapTask(
    const Argument places
  )
  {
    Tap tap;
    tap.x = Coordinate(places, 0);
    tap.y = Coordinate(places, 1);
    tap.rail = Coordinate(places, 2);
    try {
      const bool playing = moho::UI_GamePlaying();
      if (playing && (ClicksRun() || Covered(tap.x, tap.y))) {
        ForgetRest();
        if ((tap.rail & kRailBox) != 0) {
          AnswerTap(tap, kTapOther, moho::griff::tap::Outcome::kBoxFoundNothing);
        }
        return;
      }
      // FAF's release needs Shift down still, which the mark holds until it is forgotten.
      const Rest rest = gRest.kind;
      if (playing && rest == Rest::kWaypoint && !DeleteMarked()) {
        Hint(kHintNotDeleted);
      }
      ForgetRest();
      if (rest == Rest::kWaypoint) {
        return;
      }
      if (playing && OnMap(static_cast<float>(tap.x), static_cast<float>(tap.y))) {
        if (rest == Rest::kGround && (tap.rail & kRailBox) == 0) {
          const int watch = WatchOrders(false);
          ClickWith((tap.rail & kRailQueue) != 0, host::kButtonRight, tap.x, tap.y);
          EndWatchAfterInput(watch);
        } else if ((tap.rail & kRailBox) != 0) {
          TapByPlace(tap);
        }
        return;
      }
      // A rest that read a control's tip clicks nothing. Else a right click on a panel may order, as on the minimap:
      // watched.
      if (!moho::touch::mouse::RestReadsTip()) {
        const int watch = playing ? WatchOrders(false) : 0;
        ClickUi((tap.rail & kRailQueue) != 0, static_cast<float>(tap.x), static_cast<float>(tap.y), host::kButtonRight);
        EndWatchAfterInput(watch);
      }
      if ((tap.rail & kRailBox) != 0) {
        // Box, which the touch layer left to the answer, was none of this: it stays lit, and Plus goes out.
        AnswerTap(tap, kTapUi);
      }
    } catch (const std::exception& exception) {
      scfa::Warnf("Griff: %s", exception.what());
    }
  }

  void ShiftTask(
    const Argument down
  )
  {
    if (down != 0) {
      HoldShift();
    } else {
      ReleaseShift();
    }
  }

  // --- A stroke's end ---------------------------------------------------------------------------

  /**
   * The stroke the game last answered for, and what a click at its end would order (platform::touch::stroke::kEnd):
   * the touch layer reads both at once.
   */
  std::atomic<std::int64_t> gStrokeAnswer{0};

  /**
   * What FAF would order by a click at the stroke's end, once the hover's move has come to the world view, which picks
   * what is under the cursor at each event: a panel, the minimap, or what griff.lua says of FAF's right click there.
   */
  void StrokeAnswerTask(
    const Argument places
  )
  {
    const int x = Coordinate(places, 0);
    const int y = Coordinate(places, 1);
    const int stroke = Coordinate(places, 2);
    try {
      if (!moho::UI_GamePlaying()) {
        return;
      }
      moho::CUIWorldView* const view = WorldViewAt(static_cast<float>(x), static_cast<float>(y));
      const int end = view == nullptr ? kEndPanel
        : view->IsMiniMap()           ? kEndMinimap | (AttackMoveArmed() ? kEndAttackMove : 0)
                                      : Ask(kStrokeKind);
      gStrokeAnswer.store(static_cast<std::int64_t>(stroke) << 32 | static_cast<std::uint32_t>(end));
    } catch (const std::exception& exception) {
      scfa::Warnf("Griff: %s", exception.what());
    }
  }

  /**
   * The cursor hovers at the stroke's end, without a button: FAF shows its order cursor there and what is under it.
   * The answer comes in the task after the move's events. Not while Griff's own clicks run, whose cursor it is.
   */
  void StrokeHoverTask(
    const Argument places
  )
  {
    try {
      if (ClicksRun()) {
        return;
      }
      host::MouseMove(Coordinate(places, 0), Coordinate(places, 1));
      host::RunOnGameThread(&StrokeAnswerTask, places);
    } catch (const std::exception& exception) {
      scfa::Warnf("Griff: %s", exception.what());
    }
  }

  // --- A route ----------------------------------------------------------------------------------

  /**
   * Griff Enhanced: a stroke's points on the map, while a finger draws it.
   */
  struct StrokePlaces
  {
    int stroke = 0;
    std::vector<moho::math::Vector3f> places;
    /**
     * The camera's view that the touch layer has the points on the glass by.
     */
    moho::GeomCamera3 view;
    std::optional<moho::griff::edge::Scroll> scroll;
    /**
     * The camera has moved since the stroke began: its points may be beyond the picture, or under what lies over the
     * map there now.
     */
    bool moved = false;
    /**
     * The stroke came to the second view of a split screen, or the camera jumped away from it: from here on it is one
     * on the glass alone, which ends at the view's edge.
     */
    bool onGlass = false;
  };

  StrokePlaces gStrokePlaces;

  /**
   * Whether this is the other view of a split screen, which has a camera of its own.
   */
  [[nodiscard]] bool OnSecondView(
    moho::CUIWorldView* const view,
    const MapView& main
  )
  {
    return view != nullptr && view != main.view && !view->IsMiniMap();
  }

  /**
   * Where a place on the glass is on the map, through this view of it.
   */
  [[nodiscard]] moho::math::Vector3f SurfaceThrough(
    const moho::GeomCamera3& view,
    const float x,
    const float y
  )
  {
    const moho::CWldSession* const session = moho::WLD_GetActiveSession();
    const moho::STIMap* const terrain = session != nullptr ? session->GetSTIMap() : nullptr;
    return terrain != nullptr ? terrain->SurfaceIntersection(view.Unproject(moho::math::Vector2f(x, y)), nullptr)
                              : moho::math::Vector3f::NaN();
  }

  struct RoutePoint
  {
    POINT glass{};
    /**
     * Where on the map a waypoint before the route's end was drawn: its order is one for the ground there, whatever
     * stands on it and wherever the camera looks now. The end has none: it is a click on what is under the finger.
     */
    std::optional<moho::math::Vector3f> place = std::nullopt;
    /**
     * Of a route to the enemy (AttackOf): the unit attacked instead, and whether the place's order is an attack-move.
     */
    std::optional<int> target = std::nullopt;
    bool attackMove = false;
  };

  struct Route
  {
    std::vector<RoutePoint> points;
    int rail = 0;
    /**
     * The stroke that drew it.
     */
    int stroke = 0;
    /**
     * A loop: FAF's patrol, where it offers one.
     */
    bool patrol = false;
    /**
     * FAF's attack-move was armed as it began (its orders panel's button): each waypoint is an attack-move.
     */
    bool attackMove = false;
    /**
     * How many of its steps' tasks are still to come, one for each point the stroke gave.
     */
    std::size_t tasks = 0;
    /**
     * One of its orders was given: the next is appended to it.
     */
    bool ordered = false;
  };

  /**
   * What the touch layer has given and the game's thread has not begun.
   */
  std::mutex gRoutesMutex;
  std::deque<Route> gRoutes;

  /**
   * On the game's thread: the route whose steps run, a click each. Each step is a task of its own, so that it sees
   * what the click before it has done: an attack-move's or a patrol's mode, which FAF ends after an order that
   * replaces, comes back for the next.
   */
  Route gRoute;
  std::size_t gNextPoint = 0;
  /**
   * What pulls FAF's cursor at the route's end, as its stroke's label said it (SetPull); its waypoints before that are
   * where the finger went, whatever is beside them.
   */
  int gRoutePulls = 0;
  bool gRouteHoldsShift = false;
  /**
   * The watch over the route's orders, one undo for all of its clicks.
   */
  int gRouteWatch = 0;

  /**
   * What a route's line makes of something these units may attack: the line meets it on the ground it takes, and
   * beside that as far as a finger is out by. Without its range (RangeFrom).
   */
  [[nodiscard]] moho::griff::attack::Target TargetFor(
    moho::UserUnit& unit,
    const MapView& map
  )
  {
    const moho::math::Vector3f at = unit.GetInterpolatedPosition(0.0f);
    const float pixel = map.view->GetCamera()->CameraGetView().viewport.ProjectViewportWidthRow2(at);
    scfa::Rect2f skirt{};
    (void)unit.GetSkirt(&skirt);
    moho::griff::attack::Target target;
    target.id = IdOf(unit);
    target.at = {at.x, at.z};
    target.meets =
      (std::max)(0.0f, pixel) * gAttackReach.load() + (std::min)(skirt.x1 - skirt.x0, skirt.z1 - skirt.z0) / 2;
    return target;
  }

  /**
   * From how far the first of these units can fire at it.
   */
  [[nodiscard]] float RangeFrom(
    const std::vector<moho::UserUnit*>& attackers,
    const moho::UserUnit& unit
  )
  {
    float range = 0;
    for (const moho::UserUnit* const attacker : attackers) {
      range = (std::max)(range, attacker->RangeOn(unit));
    }
    return range;
  }

  /**
   * Griff Enhanced: what a route orders that ends at the enemy (GriffAttack.h), with FAF's cursor on its end; none
   * where it goes as drawn. `line`: where the stroke began, its waypoints and its end, on the main map.
   */
  [[nodiscard]] std::optional<moho::griff::attack::Plan> AttackOf(
    const std::vector<moho::griff::attack::Place>& line,
    const MapView& map
  )
  {
    namespace attack = moho::griff::attack;
    moho::CWldSession* const session = moho::WLD_GetActiveSession();
    const moho::UserArmy* const army = session != nullptr ? session->GetFocusUserArmy() : nullptr;
    if (gAttackReach.load() <= 0 || army == nullptr || line.size() < 2) {
      return std::nullopt;
    }
    std::vector<moho::UserUnit*> attackers = SelectedUnits(*session);
    std::erase_if(attackers, [](const moho::UserUnit* const unit) {
      const moho::IUnit& bridge = *moho::GetIUnitBridge(unit);
      return !bridge.IsMobile() || (bridge.GetAttributes().commandCapsMask & moho::RULEUCC_Attack) == 0;
    });
    if (attackers.empty()) {
      return std::nullopt;
    }
    const auto isEnemys = [army](const moho::UserUnit& unit) {
      return unit.mArmy != nullptr && army->IsEnemy(static_cast<std::uint32_t>(unit.mArmy->mArmyIndex));
    };

    attack::End end = attack::End::kGround;
    std::optional<attack::Target> under;
    moho::UserEntity* const hovered = session->CursorInfo().HoveredEntity();
    moho::UserUnit* const unit = hovered != nullptr ? hovered->IsUserUnit() : nullptr;
    if (unit == nullptr) {
      // The ground, or a tree or a rock on it; but what FAF's right click there reclaims is meant.
      moho::CommandModeData click{};
      (void)func_GetRightMouseButtonAction(&click, &session->CursorInfo(), 0, session);
      if (click.mCommandCaps != moho::RULEUCC_Move) {
        return std::nullopt;
      }
    } else if (unit->mArmy == nullptr) {
      return std::nullopt;
    } else {
      const bool friends = unit->mArmy == army || army->IsAlly(static_cast<std::uint32_t>(unit->mArmy->mArmyIndex));
      const bool wall = unit->IsIdentified() && unit->IsInCategory("WALL");
      under = TargetFor(*unit, map);
      under->range = RangeFrom(attackers, *unit);
      if (under->range <= 0) {
        under.reset();
      }
      if (wall ? friends : !isEnemys(*unit) || !under.has_value()) {
        return std::nullopt;
      }
      end = wall ? attack::End::kWall : attack::End::kEnemy;
    }

    float beside = 0;
    moho::math::AxisAlignedBox3f around{
      {line.front().x, -kEveryHeight, line.front().z}, {line.front().x, kEveryHeight, line.front().z}
    };
    const moho::GeomCamera3& camera = map.view->GetCamera()->CameraGetView();
    for (const attack::Place& place : line) {
      const float pixel = camera.viewport.ProjectViewportWidthRow2({place.x, SurfaceAt(place.x, place.z), place.z});
      beside = (std::max)(beside, pixel * gAttackReach.load());
      around.Min.x = (std::min)(around.Min.x, place.x);
      around.Min.z = (std::min)(around.Min.z, place.z);
      around.Max.x = (std::max)(around.Max.x, place.x);
      around.Max.z = (std::max)(around.Max.z, place.z);
    }
    around.Min.x -= beside;
    around.Min.z -= beside;
    around.Max.x += beside;
    around.Max.z += beside;
    scfa::fastvector<moho::UserEntity*> found;
    (void)session->GetEntitySpatialDbStorage()->CollectInBox(found, around);
    std::vector<attack::Target> buildings;
    for (moho::UserEntity* const entity : found) {
      moho::UserUnit* const unit = entity->IsUserUnit();
      // What is built onto another building, as its upgrade is, goes with it. A radar contact that nobody has seen yet
      // is left out: the attacks shown would tell that it is a building.
      if (
        unit != nullptr && isEnemys(*unit) && unit->IsIdentified() && unit->IsInCategory("STRUCTURE") &&
        !unit->IsInCategory("WALL") && unit->GetAttachmentParent() == nullptr && moho::UI_CursorPicks(*unit)
      ) {
        attack::Target target = TargetFor(*unit, map);
        // The range is asked of each of the units, so only for what the line meets.
        if (attack::MeetingOf(line, target.at).distance <= target.meets) {
          target.range = RangeFrom(attackers, *unit);
          buildings.push_back(target);
        }
      }
    }
    return attack::PlanOf(line, buildings, end, under);
  }

  constexpr char kAttackHelp[] =
    "Griff_Attack(line, targets) - what a route along these world places (x and z of each, "
    "from where it began to its end under the cursor) attacks: how many of its waypoints are "
    "walked, how many targets, whose x, y, z come into targets, and whether an attack-move to "
    "its end follows; nothing where it goes as drawn";

  /**
   * What the stroke that a finger draws attacks once it lifts, for the map to show (griffmap.lua).
   */
  int Attack(
    lua_State* const lua
  )
  {
    MapView map;
    const moho::CWldSession* const session = moho::WLD_GetActiveSession();
    if (!lua_istable(lua, 1) || !lua_istable(lua, 2) || session == nullptr || !MainMap(map)) {
      return 0;
    }
    // As the lift decides it (BeginRouteTask): a route that ends on the second view goes as drawn.
    const moho::math::Vector2f end = session->CursorInfo().mMouseScreenPos;
    if (WorldViewAt(end.x, end.y) != map.view) {
      return 0;
    }
    std::vector<float> numbers;
    for (int at = 1;; ++at) {
      lua_rawgeti(lua, 1, at);
      const bool number = lua_isnumber(lua, -1) != 0;
      numbers.push_back(static_cast<float>(lua_tonumber(lua, -1)));
      lua_pop(lua, 1);
      if (!number) {
        break;
      }
    }
    std::vector<moho::griff::attack::Place> line;
    for (std::size_t at = 0; at + 2 < numbers.size(); at += 2) {
      line.push_back({numbers[at], numbers[at + 1]});
    }
    const std::optional<moho::griff::attack::Plan> plan = AttackOf(line, map);
    if (!plan.has_value()) {
      return 0;
    }
    int at = 0;
    for (const int id : plan->targets) {
      const moho::math::Vector3f place = UnitOf(id)->GetInterpolatedPosition(0.0f);
      for (const float lane : {place.x, place.y, place.z}) {
        lua_pushnumber(lua, lane);
        lua_rawseti(lua, 2, ++at);
      }
    }
    lua_pushnumber(lua, static_cast<lua_Number>(plan->walked));
    lua_pushnumber(lua, static_cast<lua_Number>(plan->targets.size()));
    lua_pushboolean(lua, plan->goesOn ? 1 : 0);
    return 3;
  }

  moho::CScrLuaBinder
    gAttackBinder(moho::SCR_UserLuaInitSet(), "Griff_Attack", &Attack, nullptr, "<global>", kAttackHelp);

  /**
   * Griff Enhanced: the steps of the route that begins, where it ends at the enemy: its first waypoints, the attacks
   * and the attack-move to its end (AttackOf). `end` is the end's place on the picture, on the main map `map`.
   */
  void AttackOnRoute(
    const MapView& map,
    const POINT end
  )
  {
    // What is under the end now: the finger's last move may not have come to the cursor.
    const moho::math::Vector2f glass(static_cast<float>(end.x), static_cast<float>(end.y));
    SetPull(gRoutePulls);
    map.view->UpdateSelection(glass);
    SetPull(0);
    const moho::math::Vector3f ground = map.view->GetCamera()->CameraScreenToSurface(glass);
    std::vector<moho::griff::attack::Place> line;
    // Where the stroke began, which is no waypoint of its own.
    if (gStrokePlaces.stroke == gRoute.stroke && !gStrokePlaces.places.empty()) {
      line.push_back({gStrokePlaces.places.front().x, gStrokePlaces.places.front().z});
    }
    const std::size_t start = line.size();
    for (const RoutePoint& point : gRoute.points) {
      const moho::math::Vector3f& place = point.place.has_value() ? *point.place : ground;
      if (!moho::math::Vector3f::IsntNaN(place)) {
        return;
      }
      line.push_back({place.x, place.z});
    }
    if (start == 0) {
      // The plan counts waypoints from the second point on.
      line.insert(line.begin(), line.front());
    }
    const std::optional<moho::griff::attack::Plan> plan = AttackOf(line, map);
    if (!plan.has_value()) {
      return;
    }
    gRoute.points.resize(plan->walked);
    for (const int id : plan->targets) {
      gRoute.points.push_back(RoutePoint{.target = id});
    }
    if (plan->goesOn) {
      gRoute.points.push_back(RoutePoint{.glass = end, .place = ground, .attackMove = true});
    }
  }

  /**
   * What a route gives: a stroke that ends on a panel other than the minimap gives nothing, which a hint says; on its
   * way, only what is on the map itself is a waypoint.
   */
  void BeginRouteTask(
    const Argument
  )
  {
    gRoute = Route{};
    gNextPoint = 0;
    gRouteWatch = 0;
    Route given;
    {
      const std::lock_guard<std::mutex> lock(gRoutesMutex);
      if (gRoutes.empty()) {
        return;
      }
      given = std::move(gRoutes.front());
      gRoutes.pop_front();
    }
    try {
      if (!moho::UI_GamePlaying() || given.points.empty() || ClicksRun()) {
        return;
      }
      const POINT end = given.points.back().glass;
      moho::CUIWorldView* const under = WorldViewAt(static_cast<float>(end.x), static_cast<float>(end.y));
      if (under == nullptr) {
        Hint(kHintCancelled);
        return;
      }
      gRoute.rail = given.rail;
      gRoute.stroke = given.stroke;
      gRoute.tasks = given.points.size();
      gRoute.patrol = given.patrol && Ask(kOffersPatrol) == kYes;
      gRoute.attackMove = !gRoute.patrol && AttackMoveArmed();
      MapView main;
      const bool moved =
        given.stroke == gStrokePlaces.stroke && gStrokePlaces.moved && !(MainMap(main) && OnSecondView(under, main));
      for (std::size_t at = 0; at + 1 < given.points.size(); ++at) {
        RoutePoint point = given.points[at];
        MapView on;
        if (!moved && !MapAt(point.glass.x, point.glass.y, on)) {
          continue;
        }
        point.place = SurfaceThrough(
          moved ? gStrokePlaces.view : on.view->GetCamera()->CameraGetView(),
          static_cast<float>(point.glass.x),
          static_cast<float>(point.glass.y)
        );
        if (moho::math::Vector3f::IsntNaN(*point.place)) {
          gRoute.points.push_back(point);
        }
      }
      // The end is where the finger is: a click there, on what is under it.
      gRoute.points.push_back(given.points.back());
      // Its clicks are right clicks, or an attack-move's or a patrol's left clicks in the mode each arms, which a
      // command mode armed before would take for its own: but FAF's attack-move, which the route's clicks are then.
      if (CommandModeArmed() && !gRoute.attackMove) {
        moho::CON_Execute(kEndCommandMode);
      }
      gRoutePulls = gPull.load() > 0 && !gRoute.patrol ? Ask(kPulls) : 0;
      SetPull(0);
      if (!gRoute.patrol && !gRoute.attackMove && MainMap(main) && under == main.view) {
        AttackOnRoute(main, end);
      }
      gRouteWatch = WatchOrders(false);
    } catch (const std::exception& exception) {
      scfa::Warnf("Griff: %s", exception.what());
      gRoute = Route{};
    }
  }

  /**
   * The next waypoint, a move of the route's kind to the ground there, or its end, FAF's right click where the finger
   * lifted: the first one replacing what the units were doing unless Plus counts, the others appended (Shift, held to
   * the route's end). Of a route to the enemy the attack on the next target, or the attack-move to its end.
   */
  void RouteStep()
  {
    const RoutePoint& next = gRoute.points[gNextPoint];
    const POINT point = next.glass;
    const bool appended = gRoute.ordered || (gRoute.rail & kRailQueue) != 0;
    ++gNextPoint;
    try {
      if (gNextPoint == gRoute.points.size()) {
        SetPull(gRoutePulls);
      }
      if (appended && !gRouteHoldsShift) {
        HoldShift();
        gRouteHoldsShift = true;
      }
      if (next.target.has_value()) {
        // One that died since is no order, and the next is the first then.
        moho::UserUnit* const target = UnitOf(*next.target);
        gRoute.ordered = (target != nullptr && moho::UI_AttackOn(*target, appended)) || gRoute.ordered;
        return;
      }
      gRoute.ordered = true;
      // A mode that FAF ended after a replacing order is armed again; where FAF offers no attack-move, a right click.
      if (next.place.has_value()) {
        if (gRoute.patrol || gRoute.attackMove || next.attackMove) {
          (void)(CommandModeArmed() || (gRoute.patrol ? ArmPatrol() : ArmAttackMove()));
        }
        moho::UI_OrderAt(next.place->x, next.place->y, next.place->z, appended);
      } else if (gRoute.patrol) {
        Click(CommandModeArmed() || ArmPatrol() ? host::kButtonLeft : host::kButtonRight, point.x, point.y);
      } else if (gRoute.attackMove && (CommandModeArmed() || ArmAttackMove())) {
        Click(host::kButtonLeft, point.x, point.y);
      } else {
        Click(host::kButtonRight, point.x, point.y);
      }
    } catch (const std::exception& exception) {
      scfa::Warnf("Griff: %s", exception.what());
      gNextPoint = gRoute.points.size();
    }
  }

  /**
   * A step a task, and in the last one what is left: a route to the enemy may have more steps than its stroke gave
   * waypoints.
   */
  void RouteStepTask(
    const Argument
  )
  {
    const std::size_t later = gRoute.tasks > 0 ? --gRoute.tasks : 0;
    bool first = true;
    while (gNextPoint < gRoute.points.size() && (first || later == 0)) {
      first = false;
      RouteStep();
    }
  }

  /**
   * After the last waypoint's input: Shift as it was, and the route's orders are one undo.
   */
  void EndRouteTask(
    const Argument
  )
  {
    if (gRouteHoldsShift) {
      ReleaseShift();
      gRouteHoldsShift = false;
    }
    // With Plus still held FAF keeps the patrol's or the attack-move's mode that the route armed, not the player: the
    // next tap would be one too.
    try {
      if (gRoute.ordered && !gRoute.attackMove && gShiftHolders > 0 && CommandModeArmed()) {
        moho::CON_Execute(kEndCommandMode);
      }
    } catch (const std::exception& exception) {
      scfa::Warnf("Griff: %s", exception.what());
    }
    gRoute = Route{};
    gNextPoint = 0;
    const int watch = gRouteWatch;
    gRouteWatch = 0;
    EndWatchTask(static_cast<Argument>(watch));
  }

  // --- The draft's gestures ------------------------------------------------------------------------

  /**
   * What the draft says when a plan did not land.
   */
  void SayPlaced(
    const moho::griff::draft::Placed placed
  )
  {
    switch (placed) {
    case moho::griff::draft::Placed::kNoFreeDeposit:
      Hint(kHintNoFreeResource);
      break;
    case moho::griff::draft::Placed::kTaken:
      Hint(kHintTaken);
      break;
    case moho::griff::draft::Placed::kFull:
      Hint(kHintFull);
      break;
    case moho::griff::draft::Placed::kPlaced:
      break;
    }
  }

  /**
   * A plan of the picked building for a finger at this place on the map: a deposit's building on the free deposit
   * nearest to it within reach, any other where the finger is, on FAF's grid.
   */
  void PlaceAt(
    const MapView& map,
    const int x,
    const int y
  )
  {
    const moho::griff::draft::Deposit deposit = gDraft.Picked().deposit;
    if (deposit != moho::griff::draft::Deposit::kNone) {
      SayPlaced(gDraft.PlaceOnDeposit(
        Deposits(map, deposit), static_cast<float>(x), static_cast<float>(y), gDepositReach.load(), GroundFree
      ));
      return;
    }
    moho::griff::draft::Place at;
    if (Unproject(map, x, y, at)) {
      SayPlaced(gDraft.PlaceAt(at.x, at.z, GroundFree));
    }
  }

  /**
   * Where PlaceAt would put a plan for a finger there, without putting it: false where it would put none. A building
   * that stands on no deposit has its place under the finger also where its ground is taken (`taken`).
   */
  [[nodiscard]] bool WouldPlace(
    const MapView& map,
    const int x,
    const int y,
    moho::griff::draft::Place& place,
    bool& taken
  )
  {
    const moho::griff::draft::Building& building = gDraft.Picked();
    taken = false;
    if (gDraft.Full()) {
      return false;
    }
    if (building.deposit != moho::griff::draft::Deposit::kNone) {
      const std::vector<moho::griff::draft::Candidate> deposits = Deposits(map, building.deposit);
      const int nearest =
        gDraft.NearestFree(deposits, static_cast<float>(x), static_cast<float>(y), gDepositReach.load(), GroundFree);
      if (nearest < 0) {
        return false;
      }
      place = deposits[static_cast<std::size_t>(nearest)].place;
      return true;
    }
    moho::griff::draft::Place at;
    if (!Unproject(map, x, y, at)) {
      return false;
    }
    place = gDraft.Snapped(at.x, at.z);
    taken = gDraft.OnPlan(building, place.x, place.z) || !GroundFree(building, place.x, place.z);
    return true;
  }

  /**
   * A tap in the draft (TouchInput::kDraftTap): on the UI the UI's click, with the tap help; a lit Plus stays for the
   * tick (a held Plus is Shift as ever).
   */
  void DraftTapTask(
    const Argument places
  )
  {
    const int x = Coordinate(places, 0);
    const int y = Coordinate(places, 1);
    const int plan = Coordinate(places, 2) | Coordinate(places, 3) << 16;
    try {
      const bool playing = moho::UI_GamePlaying();
      if (playing && (ClicksRun() || Covered(x, y))) {
        return;
      }
      if (!playing || UiTap(x, y)) {
        // The UI's click, which may order, as the orders panel's Stop does: watched.
        const int watch = playing ? WatchOrders(false) : 0;
        ClickUi(false, static_cast<float>(x), static_cast<float>(y), host::kButtonLeft);
        EndWatchAfterInput(watch);
        return;
      }
      MapView map;
      if (!gDraft.Open() || !MapAt(x, y, map)) {
        return;
      }
      if (plan != 0 && gDraft.Remove(plan)) {
        return;
      }
      PlaceAt(map, x, y);
    } catch (const std::exception& exception) {
      scfa::Warnf("Griff: %s", exception.what());
    }
  }

  /**
   * The world place a finger's place stands for in a line or a move, through the main map, whatever lies over it
   * there; none while Griff's own clicks run.
   */
  [[nodiscard]] bool DraftPlaceUnder(
    const int x,
    const int y,
    moho::griff::draft::Place& place
  )
  {
    MapView map;
    return !ClicksRun() && gDraft.Open() && MainMap(map) && Unproject(map, x, y, place);
  }

  /**
   * The draft's line or move goes on with the finger here, at the view's edges too (ScrollAtEdge).
   */
  void DraftDragged(
    void (*const show)(Argument),
    const Argument places,
    const int x,
    const int y
  )
  {
    if (gDraftDrag.show == nullptr) {
      StartEdgeScroll();
    }
    gDraftDrag = {.show = show, .places = places, .x = x, .y = y, .scrolled = gDraftDrag.scrolled};
  }

  void EndDraftDrag()
  {
    gDraftDrag = DraftDrag{};
    gEdgeScroll.reset();
  }

  /**
   * A drag from the newest plan: the line to the finger shown (the moves coalesce), added where it lifted, or given
   * up.
   */
  void DraftLineTask(
    const Argument places
  )
  {
    DraftDragged(&DraftLineTask, places, Coordinate(places, 0), Coordinate(places, 1));
    try {
      gDraftLine.clear();
      moho::griff::draft::Place at;
      if (DraftPlaceUnder(Coordinate(places, 0), Coordinate(places, 1), at)) {
        gDraftLine = gDraft.LineTo(at.x, at.z, GroundFree);
      }
    } catch (const std::exception& exception) {
      scfa::Warnf("Griff: %s", exception.what());
    }
  }

  void DraftLineEndTask(
    const Argument places
  )
  {
    EndDraftDrag();
    try {
      gDraftLine.clear();
      moho::griff::draft::Place at;
      if (
        DraftPlaceUnder(Coordinate(places, 0), Coordinate(places, 1), at) && !gDraft.AddLine(at.x, at.z, GroundFree)
      ) {
        Hint(kHintFull);
      }
    } catch (const std::exception& exception) {
      scfa::Warnf("Griff: %s", exception.what());
    }
  }

  void DraftLineAbortTask(
    const Argument
  )
  {
    EndDraftDrag();
    gDraftLine.clear();
  }

  /**
   * A drag from another plan: the whole draft follows the finger from where it came down (the first two words), by
   * whole world units; the moves coalesce, the end keeps it, a second finger puts it back.
   */
  void DraftMoveTask(
    const Argument places
  )
  {
    DraftDragged(&DraftMoveTask, places, Coordinate(places, 2), Coordinate(places, 3));
    try {
      if (!gDraft.Moving()) {
        if (!DraftPlaceUnder(Coordinate(places, 0), Coordinate(places, 1), gMoveFrom)) {
          return;
        }
        gDraft.MoveBegin();
      }
      moho::griff::draft::Place at;
      if (DraftPlaceUnder(Coordinate(places, 2), Coordinate(places, 3), at)) {
        gDraft.MoveBy(at.x - gMoveFrom.x, at.z - gMoveFrom.z);
      }
    } catch (const std::exception& exception) {
      scfa::Warnf("Griff: %s", exception.what());
    }
  }

  void DraftMoveEndTask(
    const Argument places
  )
  {
    DraftMoveTask(places);
    EndDraftDrag();
    gDraft.MoveEnd();
  }

  void DraftMoveAbortTask(
    const Argument
  )
  {
    EndDraftDrag();
    gDraft.MoveAbort();
  }

  /**
   * Where the plan of a finger that rests in the draft stands on the map's picture: under the finger, or with Griff
   * Enhanced above it, clear of the fingertip, as far as the map goes up.
   */
  [[nodiscard]] int AimedY(
    const MapView& map,
    const int y
  )
  {
    return (std::max)(static_cast<int>(map.box.top), y - static_cast<int>(gAimLift.load()));
  }

  /**
   * A finger that rests in the draft on no plan: the plan its lift would place shown where it stands (AimedY), as it
   * moves (the moves coalesce), also where its ground is taken (WouldPlace); at the lift that plan.
   */
  void DraftAimTask(
    const Argument places
  )
  {
    try {
      MapView map;
      const int x = Coordinate(places, 0);
      const int y = Coordinate(places, 1);
      gAimOnMap = !ClicksRun() && gDraft.Open() && MapAt(x, y, map);
      bool taken = false;
      gAimShown = gAimOnMap && WouldPlace(map, x, AimedY(map, y), gAim, taken);
      gAimTaken = taken;
    } catch (const std::exception& exception) {
      scfa::Warnf("Griff: %s", exception.what());
      gAimShown = false;
    }
  }

  void DraftAimEndTask(
    const Argument places
  )
  {
    gAimShown = false;
    gAimOnMap = false;
    const int x = Coordinate(places, 0);
    const int y = Coordinate(places, 1);
    try {
      const bool playing = moho::UI_GamePlaying();
      // Nothing between Griff's own clicks, the UI's right click as little as a plan.
      if (playing && (ClicksRun() || Covered(x, y))) {
        return;
      }
      if (!playing || !OnMap(static_cast<float>(x), static_cast<float>(y))) {
        // A rest that read a control's tip clicks nothing, as outside the draft (RestTapTask).
        if (!moho::touch::mouse::RestReadsTip()) {
          const int watch = playing ? WatchOrders(false) : 0;
          ClickUi(false, static_cast<float>(x), static_cast<float>(y), host::kButtonRight);
          EndWatchAfterInput(watch);
        }
        return;
      }
      MapView map;
      if (gDraft.Open() && MapAt(x, y, map)) {
        PlaceAt(map, x, AimedY(map, y));
      }
    } catch (const std::exception& exception) {
      scfa::Warnf("Griff: %s", exception.what());
    }
  }

  void DraftAimGoneTask(
    const Argument
  )
  {
    gAimShown = false;
    gAimOnMap = false;
  }

  /**
   * A finger rests in the draft, Griff's rest (moho::griff::input::DraftRest: its place and number): whether it is on
   * FAF's UI, where the rest is the panel's as outside the draft.
   */
  void DraftRestTask(
    const Argument places
  )
  {
    const float x = static_cast<float>(Coordinate(places, 0));
    const float y = static_cast<float>(Coordinate(places, 1));
    bool onUi = false;
    try {
      onUi = !moho::UI_GamePlaying() || !OnMap(x, y);
    } catch (const std::exception& exception) {
      scfa::Warnf("Griff: %s", exception.what());
    }
    Say(kSaidDraftRest, Coordinate(places, 2), onUi ? 1 : 0);
  }

  /**
   * Box over deposits with an extractor picked: every free deposit of its kind whose middle is in the box on the
   * picture gets a plan (FAF's own box is not pressed).
   */
  void DraftBoxTask(
    const Argument places
  )
  {
    try {
      MapView map;
      if (
        ClicksRun() || !gDraft.Open() || gDraft.Picked().deposit == moho::griff::draft::Deposit::kNone || !MainMap(map)
      ) {
        return;
      }
      const int left = (std::min)(Coordinate(places, 0), Coordinate(places, 2));
      const int right = (std::max)(Coordinate(places, 0), Coordinate(places, 2));
      const int top = (std::min)(Coordinate(places, 1), Coordinate(places, 3));
      const int bottom = (std::max)(Coordinate(places, 1), Coordinate(places, 3));
      std::vector<moho::griff::draft::Candidate> inside;
      for (const moho::griff::draft::Candidate& candidate : Deposits(map, gDraft.Picked().deposit)) {
        if (
          candidate.screenX >= left && candidate.screenX <= right && candidate.screenY >= top &&
          candidate.screenY <= bottom
        ) {
          inside.push_back(candidate);
        }
      }
      bool full = false;
      gDraft.PlaceOnDeposits(inside, GroundFree, full);
      if (full) {
        Hint(kHintFull);
      }
    } catch (const std::exception& exception) {
      scfa::Warnf("Griff: %s", exception.what());
    }
  }

  // --- Clicks at world places: the tick's plans, the undo's orders given again ---------------------------------------

  /**
   * How many frames a click waits for the camera that went to its place.
   */
  constexpr int kClickFrames = 10;
  /**
   * How far inside the map and from any panel a click goes: FAF scrolls the view with a cursor on its edge pixel.
   */
  constexpr float kClickRoom = 2;
  /**
   * How long the clicks wait for a frame at most, in ms. Past it the frames do not come (griff.lua's stopped, the
   * touch layer in the back), and the clicks would hold the fingers, Shift, the selection and the camera for good.
   */
  constexpr std::int64_t kClicksPatience = 2000;
  /**
   * How long a removal waits at most, in ms, for the sim to take a release whose waypoint FAF's cursor picks until
   * then: a network game takes it its lag later (FAF's 500 ms and a beat). The gesture's orders the undo waits for
   * without an end (TryUndo), as its fingers are free meanwhile.
   */
  constexpr std::int64_t kSimPatience = 2000;
  /**
   * The camera to a world place, as high and turned as it is (griff.lua LookAt).
   */
  void LookAt(
    const moho::griff::undo::Place& place
  )
  {
    char call[96];
    std::snprintf(
      call,
      sizeof call,
      "LookAt(%.3f, %.3f, %.3f)",
      static_cast<double>(place.x),
      static_cast<double>(place.y),
      static_cast<double>(place.z)
    );
    CallGriffLine(call);
  }

  /**
   * Whether a wait for a frame since `since` (0: none) has outlasted the clicks' patience.
   */
  [[nodiscard]] bool Outwaited(
    const std::int64_t since,
    const std::int64_t now
  )
  {
    return since != 0 && now - since > kClicksPatience;
  }

  /**
   * The next step comes after the next frame (PlaceTask).
   */
  void WaitForFrame()
  {
    gClicksWait = true;
    gClicksAfterFrame = gFrame;
    gClicksWaitSince = Now();
  }

  /**
   * Whether a press of the game's (`button`) at this pixel waits: it would make a double click with the press before
   * it, whoever gave that (a finger, the game), as the host's rule says (host::DoubleClickWait).
   */
  [[nodiscard]] bool PressWaits(
    const int button,
    const int x,
    const int y
  )
  {
    if (host::DoubleClickWait(button, x, y) == 0) {
      return false;
    }
    WaitForFrame();
    return true;
  }

  /**
   * The clicks begin after the next frame, in which FAF lays its panels out for the units just selected for them. The
   * camera holds still for them, which they aim by: a glide or a flight stops (griff.lua StopCamera).
   */
  void StartClicks(
    Clicks clicks
  )
  {
    gClicks = std::move(clicks);
    SetPull(0);
    gClicking = true;
    ++gClickRuns;
    moho::UI_CancelBuildDrag();
    moho::CON_Execute(kStopCamera);
    WaitForFrame();
  }

  /**
   * The clicks are over, or the game is: Shift as it was (the key down again first where a step lifted it for a frame,
   * whatever else holds it), the camera where it was, then the tick's or the undo's own end; and the group whose
   * circle a finger took meanwhile is the selection.
   */
  void FinishClicks()
  {
    gClicking = false;
    gClicksWait = false;
    gClicksWaitSince = 0;
    if (gClicks.lifted) {
      host::Key(VK_SHIFT, TRUE);
    }
    if (gClicks.holdsShift) {
      ReleaseShift();
    }
    if (gClicks.looked && moho::UI_GamePlaying()) {
      moho::CON_Execute(kLookBack);
    }
    if (gClicks.finish != nullptr) {
      gClicks.finish();
    }
    gClicks = Clicks{};
    if (const std::uint64_t circle = std::exchange(gCircleWaits, 0); circle != 0) {
      TakeCircleTask(circle);
    }
  }

  /**
   * Whether Griff's own clicks run, for a task that would act between them, which then does nothing. Clicks that have
   * waited for a frame past their patience are over first, as their own end has them.
   */
  bool ClicksRun()
  {
    if (gClicking && gClicksWait && Outwaited(gClicksWaitSince.load(), Now())) {
      const int left = static_cast<int>(gClicks.steps.size() - gClicks.next);
      scfa::Warnf(
        "Griff: no frame came for the clicks in %lld ms, %d of %d not made",
        static_cast<long long>(kClicksPatience),
        left,
        static_cast<int>(gClicks.steps.size())
      );
      gClicks.unreached += left;
      FinishClicks();
    }
    return gClicking;
  }

  /**
   * To the next step: what the one before waited for or aimed at goes with it.
   */
  void NextStep()
  {
    ++gClicks.next;
    gClicks.waited = 0;
    gClicks.aims = 0;
    gClicks.redrawn = false;
  }

  /**
   * The step is not made, and counted where it says why (`count`): no frame brought its place onto the free map
   * (unreached), FAF's cursor never picked its target (missed) or hovered its command (unremoved).
   */
  void SkipStep(
    int& count
  )
  {
    ++count;
    NextStep();
    host::RunOnGameThread(&ClickStepTask, 0);
  }

  /**
   * A run's units selected at its first step (griff.lua UndoSelect). A run that gives orders back counts the units
   * left out; a removal's needs no selection but for the waypoints FAF's cursor prefers.
   */
  [[nodiscard]] bool SelectRun(
    const ClickStep& step
  )
  {
    CallGriffLine("UndoSelect(" + UnitList(step.select) + ")");
    const std::vector<int> selected = SelectedIds();
    std::vector<int> kept;
    for (const int id : step.select) {
      if (std::find(selected.begin(), selected.end(), id) != selected.end()) {
        kept.push_back(id);
      } else if (!step.removal && UnitOf(id) != nullptr) {
        ++gClicks.leftOut;
      }
    }
    if (kept.size() < selected.size()) {
      CallGriffLine("UndoSelect(" + UnitList(kept) + ")");
    }
    return step.removal || !kept.empty();
  }

  /**
   * Whether a unit holds a command in one of its queues (as FAF's UI holds them, with the UI's edits over the sim's).
   */
  [[nodiscard]] bool Holds(
    moho::UserUnit& unit,
    const moho::UserCommandIssueHelper* const helper
  )
  {
    return moho::UserUnitManagerContainsCommandIssueHelper(unit.GetCommandQueue(), helper) ||
      moho::UserUnitManagerContainsCommandIssueHelper(unit.GetFactoryCommandQueue(), helper);
  }

  /**
   * Whether FAF's release took a command out of the units it went to: none holds it any more.
   */
  [[nodiscard]] bool TakenOut(
    const int command,
    const std::vector<int>& units
  )
  {
    moho::CWldSession* const session = moho::WLD_GetActiveSession();
    const moho::UserCommandIssueHelper* const helper = moho::FindCommandIssueHelperInSession(session, command);
    if (helper == nullptr) {
      return true;
    }
    for (const int id : units) {
      moho::UserUnit* const unit = UnitOf(id);
      if (unit == nullptr || !Holds(*unit, helper)) {
        continue;
      }
      const moho::UserCommandQueue* const commands = unit->GetCommandQueue();
      bool sent = false;
      for (std::size_t at = 0; commands != nullptr && at < commands->issueQueue.size() && !sent; ++at) {
        const moho::UserManagerHelperEntry& edit = commands->issueQueue[at];
        sent = edit.mEdit == moho::EUserQueueEdit::Remove && edit.mHelper == helper;
      }
      if (!sent) {
        return false;
      }
    }
    return true;
  }

  /**
   * Whether FAF's cursor, which went to an aimed step's place a frame ago, is where the step wants it: on the command
   * a removal takes out, on the unit a click targets.
   */
  [[nodiscard]] bool CursorAt(
    const ClickStep& step
  )
  {
    moho::CWldSession* const session = moho::WLD_GetActiveSession();
    if (session == nullptr) {
      return false;
    }
    const moho::MouseInfo& cursor = session->CursorInfo();
    if (step.removal) {
      return cursor.mIsDragger == step.command;
    }
    if (step.onUnit) {
      const moho::UserEntity* const hovered = session->GetHoveredUserEntity();
      return hovered != nullptr && IdOf(*hovered) == step.target;
    }
    if (step.way == moho::griff::undo::Way::kMove) {
      moho::UserCommandIssueHelper* const hovered = moho::FindCommandIssueHelperInSession(session, cursor.mIsDragger);
      return !moho::CanRestartSelectionMoveCommandAsPatrol(session->mSelection, hovered);
    }
    return true;
  }

  [[nodiscard]] std::string ArmCall(const moho::griff::undo::Click& click);

  /**
   * FAF's Shift+Ctrl right release where its cursor is, on the waypoint of `command`, which it takes from `units`
   * (Shift is held for the removals' run); the next task checks it.
   */
  void Release(
    const int command,
    std::vector<int> units
  )
  {
    host::Key(VK_CONTROL, TRUE);
    host::MouseButton(host::kButtonRight, TRUE, gClicks.aimX, gClicks.aimY);
    host::MouseButton(host::kButtonRight, FALSE, gClicks.aimX, gClicks.aimY);
    host::Key(VK_CONTROL, FALSE);
    gClicks.removing = true;
    gClicks.removedCommand = command;
    gClicks.removedUnits = std::move(units);
    gClicks.released.push_back(command);
    gClicks.releasedAt = Now();
    ++gClicks.acted;
  }

  /**
   * A removal's place where FAF's cursor hovers another command than the step's: one waypoint within the reach of
   * FAF's cursor of another, of the selection's units both.
   */
  [[nodiscard]] bool TakeInstead(
    const int hovered
  )
  {
    moho::CWldSession* const session = moho::WLD_GetActiveSession();
    moho::UserCommandIssueHelper* const helper = moho::FindCommandIssueHelperInSession(session, hovered);
    if (
      helper == nullptr ||
      std::find(gClicks.released.begin(), gClicks.released.end(), hovered) != gClicks.released.end()
    ) {
      return false;
    }
    for (std::size_t at = gClicks.next + 1; at < gClicks.steps.size(); ++at) {
      if (gClicks.steps[at].removal && gClicks.steps[at].command == hovered) {
        if (!PressWaits(host::kButtonRight, gClicks.aimX, gClicks.aimY)) {
          Release(hovered, gClicks.steps[at].units);
          host::RunOnGameThread(&ClickStepTask, 0);
        }
        return true;
      }
    }
    std::vector<int> removed;
    for (const ClickStep& step : gClicks.steps) {
      if (step.removal) {
        removed.push_back(step.command);
      }
    }
    std::vector<int> units;
    for (moho::UserUnit* const unit : *moho::ResolveCommandIssueCursorEntities(*helper)) {
      moho::UserCommandQueue* const own = unit->GetCommandQueue();
      const std::vector<moho::griff::undo::Entry> queue =
        QueueOf(moho::UserUnitManagerContainsCommandIssueHelper(own, helper) ? own : unit->GetFactoryCommandQueue());
      if (std::none_of(queue.begin(), queue.end(), [hovered](const moho::griff::undo::Entry& entry) {
        return entry.id == hovered;
      })) {
        continue;
      }
      if (!moho::griff::undo::ComesBackAfter(queue, hovered, removed)) {
        return false;
      }
      units.push_back(IdOf(*unit));
    }
    if (units.empty()) {
      return false;
    }
    if (PressWaits(host::kButtonRight, gClicks.aimX, gClicks.aimY)) {
      return true;
    }
    const moho::griff::undo::Entry kept = EntryOf(*helper);
    const moho::griff::undo::Way way = moho::griff::undo::WayOf(kept);
    ClickStep back;
    back.arm = ArmCall(moho::griff::undo::Click{way, kept.place, moho::griff::undo::kNoTarget, "", true});
    back.place = kept.place;
    back.run = gClicks.steps.back().run + 1;
    back.select = units;
    back.way = way;
    Release(hovered, std::move(units));
    gClicks.steps.push_back(std::move(back));
    host::RunOnGameThread(&ClickStepTask, 0);
    return true;
  }

  /**
   * What FAF orders for the step being made counts, up to the next one (ClickStepTask).
   */
  void CountOrders()
  {
    gClicks.counting = true;
    gClicks.ordered = 0;
    gClicks.orderedTarget = moho::griff::undo::kNoTarget;
    ++gClicks.acted;
  }

  /**
   * An aimed step's click where FAF's cursor is, at the aim, or its release there.
   */
  void Act(
    const ClickStep& step
  )
  {
    if (PressWaits(step.removal ? host::kButtonRight : host::kButtonLeft, gClicks.aimX, gClicks.aimY)) {
      return;
    }
    if (step.removal) {
      Release(step.command, step.units);
    } else {
      if (step.shift && !gClicks.holdsShift) {
        HoldShift();
        gClicks.holdsShift = true;
      }
      const bool lift = !step.shift && gShiftHolders > 0;
      if (lift) {
        host::Key(VK_SHIFT, FALSE);
      }
      host::MouseButton(host::kButtonLeft, TRUE, gClicks.aimX, gClicks.aimY);
      host::MouseButton(host::kButtonLeft, FALSE, gClicks.aimX, gClicks.aimY);
      if (lift) {
        host::Key(VK_SHIFT, TRUE);
      }
      CountOrders();
    }
    NextStep();
    host::RunOnGameThread(&ClickStepTask, 0);
  }

  /**
   * The next step. First what the last one's input did: what FAF ordered for a click (until FAF orders by one, the
   * tick's next click is the run's first, which replaces), whether a release took its command out.
   */
  void ClickStepTask(
    const Argument
  )
  {
    if (!gClicking) {
      return;
    }
    try {
      if (gClicks.counting) {
        gClicks.counting = false;
        const ClickStep& clicked = gClicks.steps[gClicks.next - 1];
        if (gClicks.ordered == 0) {
          ++gClicks.refused;
        } else {
          ++gClicks.orderedInRun;
          if (clicked.target != moho::griff::undo::kNoTarget && gClicks.orderedTarget != clicked.target) {
            ++gClicks.missed;
          }
        }
      }
      if (gClicks.removing) {
        gClicks.removing = false;
        if (!TakenOut(gClicks.removedCommand, gClicks.removedUnits)) {
          ++gClicks.unremoved;
        }
      }
      if (!moho::UI_GamePlaying() || gClicks.next >= gClicks.steps.size()) {
        gClicks.unreached += static_cast<int>(gClicks.steps.size() - gClicks.next);
        FinishClicks();
        return;
      }
      // Shift down again after the frame without it that drew FAF's command graph anew (below), a frame before the
      // cursor counts on it.
      if (gClicks.lifted) {
        gClicks.lifted = false;
        host::Key(VK_SHIFT, TRUE);
        WaitForFrame();
        return;
      }
      const ClickStep& step = gClicks.steps[gClicks.next];
      if (step.run != gClicks.run) {
        gClicks.run = step.run;
        gClicks.orderedInRun = 0;
        if (!step.select.empty()) {
          if (!SelectRun(step)) {
            while (gClicks.next < gClicks.steps.size() && gClicks.steps[gClicks.next].run == step.run) {
              NextStep();
            }
            host::RunOnGameThread(&ClickStepTask, 0);
            return;
          }
          // The undo's runs hold Shift through all of their clicks, from a frame before the first: FAF draws the
          // command graph whose waypoints its release picks only while Shift is down
          // (CUIWorldView::RenderCommandGraph).
          if (gClicks.appendAll && !gClicks.holdsShift) {
            HoldShift();
            gClicks.holdsShift = true;
          }
          WaitForFrame();
          return;
        }
      }
      if (step.builds) {
        // The order FAF's click would give there, without the click: it needs no place on the free map, so the camera
        // stays where the player has it.
        CallGriffLine(step.arm);
        CountOrders();
        moho::UI_BuildAt(
          step.place.x, step.place.y, step.place.z, step.shift && (gClicks.appendAll || gClicks.orderedInRun > 0)
        );
        NextStep();
        host::RunOnGameThread(&ClickStepTask, 0);
        return;
      }
      // Where the step goes now: the waypoint of a removal's command, read again each pass, as it goes with what the
      // command targets (a unit walking on); a click's target where it is now.
      moho::griff::undo::Place place = step.place;
      moho::CWldSession* const session = moho::WLD_GetActiveSession();
      if (step.removal) {
        moho::UserCommandIssueHelper* const helper = moho::FindCommandIssueHelperInSession(session, step.command);
        const bool released =
          std::find(gClicks.released.begin(), gClicks.released.end(), step.command) != gClicks.released.end();
        const auto holds = [helper](const int id) {
          moho::UserUnit* const unit = UnitOf(id);
          return unit != nullptr && Holds(*unit, helper);
        };
        const bool held = helper != nullptr && !released && std::any_of(step.units.begin(), step.units.end(), holds);
        if (!held) {
          // Done by its units meanwhile, or released already in another's place: there is nothing to take out.
          NextStep();
          host::RunOnGameThread(&ClickStepTask, 0);
          return;
        }
        const moho::math::Vector3f at = moho::ResolveCommandGraphAnchorWorldPosition(*helper);
        if (!std::isfinite(at.x) || !std::isfinite(at.z)) {
          // On an entity FAF's UI does not find: FAF draws its waypoint nowhere.
          SkipStep(gClicks.unremoved);
          return;
        }
        place = moho::griff::undo::Place{at.x, at.y, at.z};
      } else if (step.target != moho::griff::undo::kNoTarget) {
        moho::UserEntity* const target =
          session != nullptr ? session->LookupEntityId(static_cast<moho::EntId>(step.target)) : nullptr;
        if (target == nullptr) {
          SkipStep(gClicks.missed);
          return;
        }
        const moho::math::Vector3f& at = target->mVariableData.mCurTransform.pos_;
        place = moho::griff::undo::Place{at.x, at.y, at.z};
      }
      const Selection selection = gSelection;
      moho::CUIWorldView* mainMap = nullptr;
      const moho::griff::place::FreeMap free =
        selection.viewKnown ? FreeMapOver(selection.view, &mainMap) : moho::griff::place::FreeMap{};
      MapView map;
      float x = 0;
      float y = 0;
      if (MapOf(mainMap, map) && Project(map, place.x, place.y, place.z, x, y) && free.DiscFree(x, y, kClickRoom)) {
        const int clickX = static_cast<int>(std::lround(x));
        const int clickY = static_cast<int>(std::lround(y));
        // Where FAF's cursor is found right, the click goes there, unless the ground it clicks is shown elsewhere now:
        // then the cursor goes to the place again, as below.
        if (
          gClicks.aims > 0 && CursorAt(step) &&
          moho::griff::undo::ClicksAtAim(step.removal || step.onUnit, gClicks.aimX, gClicks.aimY, clickX, clickY)
        ) {
          Act(step);
          return;
        }
        const int hovered = session != nullptr ? session->CursorInfo().mIsDragger : -1;
        if (gClicks.aims > 0 && step.removal && TakeInstead(hovered)) {
          return;
        }
        // A command released already keeps its waypoint where FAF's cursor picks it, before others of the
        // selection's, until the sim took its removal and FAF let its command go: the step waits for that, within the
        // sim's patience, and counts none of those frames. FAF's graph keeps the waypoint of a command it let go,
        // too, until it draws the graph anew, which it does after a frame without Shift
        // (CUIWorldView::RenderCommandGraph lets it go): the key goes up for a frame, once a step, as Act's lift,
        // whatever else holds Shift (a held Plus, gShiftHolders).
        const bool released =
          std::find(gClicks.released.begin(), gClicks.released.end(), hovered) != gClicks.released.end();
        const bool alive = released && moho::FindCommandIssueHelperInSession(session, hovered) != nullptr;
        const bool waits = step.removal && alive && Now() - gClicks.releasedAt < kSimPatience;
        if (step.removal && released && !alive && !gClicks.redrawn && gClicks.holdsShift) {
          host::Key(VK_SHIFT, FALSE);
          gClicks.lifted = true;
          gClicks.redrawn = true;
          WaitForFrame();
          return;
        }
        if (gClicks.aims > kClickFrames && !waits) {
          SkipStep(step.removal ? gClicks.unremoved : gClicks.missed);
          return;
        }
        if (gClicks.aims == 0 && !step.removal) {
          CallGriffLine(step.arm);
        }
        host::MouseMove(clickX, clickY);
        gClicks.aimX = clickX;
        gClicks.aimY = clickY;
        if (!waits || gClicks.aims == 0) {
          ++gClicks.aims;
        }
        WaitForFrame();
        return;
      }
      if (gClicks.waited == 0) {
        LookAt(place);
        gClicks.looked = true;
      }
      if (++gClicks.waited > kClickFrames) {
        SkipStep(step.removal ? gClicks.unremoved : gClicks.unreached);
        return;
      }
      WaitForFrame();
    } catch (const std::exception& exception) {
      scfa::Warnf("Griff: %s", exception.what());
      gClicks.unreached += static_cast<int>(gClicks.steps.size() - gClicks.next);
      FinishClicks();
    }
  }

  // --- The tick: FAF's build mode and an order per plan --------------------------------------------------------------

  /**
   * The watch over the tick's orders: one undo for all of its clicks.
   */
  int gCommitWatch = 0;

  /**
   * The tick is over: its orders are one undo, FAF's build mode it left ended, the selection as the player had it, the
   * draft closed; the touch layer hears of plans no click ordered and of the rail's buttons the tick used.
   */
  void FinishCommit()
  {
    if (moho::UI_GamePlaying()) {
      EndWatchTask(static_cast<Argument>(gCommitWatch));
      moho::CON_Execute(kCommitEnd);
      moho::CON_Execute(kDraftEnded);
    }
    gCommitWatch = 0;
    const int notOrdered = gClicks.unreached + gClicks.refused;
    if (notOrdered > 0) {
      Hint(kHintNotOrdered, notOrdered);
    }
    Say(kSaidCommitted, gClicks.appendAll ? kRailQueue : 0, 0);
    ForgetDraft();
  }

  /**
   * The tick (argument 1: Plus counts): no plans, no engineers, or nothing that can be built says so.
   */
  void DraftCommitTask(
    const Argument plus
  )
  {
    gCommitAsked = 0;
    try {
      if (!moho::UI_GamePlaying()) {
        return;
      }
      const bool clicking = ClicksRun();
      if (!gDraft.Open()) {
        return;
      }
      if (clicking || gDrag != Drag::kNone || gRecord.asked) {
        gCommitAsked = plus + 1;
        return;
      }
      if (gDraft.Plans().empty()) {
        Hint(kHintNoPlan);
        return;
      }
      if (Ask(kCommitBegin) != kYes) {
        Hint(kHintNoEngineer);
        return;
      }
      const std::vector<moho::griff::draft::Plan> buildable = gDraft.Buildable(GroundFree);
      if (buildable.empty()) {
        Hint(kHintAllOnBuildings);
        moho::CON_Execute(kCommitEnd);
        return;
      }
      if (buildable.size() < gDraft.Plans().size()) {
        Hint(kHintSomeOnBuildings, static_cast<int>(gDraft.Plans().size() - buildable.size()));
      }
      Clicks clicks;
      for (const moho::griff::draft::Plan& plan : buildable) {
        ClickStep step;
        const moho::griff::draft::Building& building = gDraft.BuildingOf(plan);
        const moho::griff::draft::Place at =
          moho::griff::draft::OrderPlace(building, moho::griff::draft::Place{plan.x, plan.z});
        step.arm = "StartBuild('" + building.id + "')";
        step.place = moho::griff::undo::Place{at.x, SurfaceAt(at.x, at.z), at.z};
        step.builds = true;
        clicks.steps.push_back(std::move(step));
      }
      clicks.appendAll = plus != 0;
      clicks.finish = &FinishCommit;
      // The builders CommitBegin selected are the tick's units: their queues as they are now, for its undo.
      gCommitWatch = WatchOrders(false);
      gWatch.tick = gCommitWatch != 0;
      StartClicks(std::move(clicks));
    } catch (const std::exception& exception) {
      scfa::Warnf("Griff: %s", exception.what());
    }
  }

  // --- The undo: its button takes the last gesture's orders back -----------------------------------------------------

  /**
   * The call of griff.lua's that arms FAF's mode for an order given again: the construction panel's build mode for its
   * building.
   */
  [[nodiscard]] std::string ArmCall(
    const moho::griff::undo::Click& click
  )
  {
    if (click.way == moho::griff::undo::Way::kBuild) {
      return "StartBuild('" + click.blueprint + "')";
    }
    return "Arm(" + std::to_string(static_cast<int>(click.way)) + ")";
  }

  /**
   * The undo's record, whose undo was not done and nothing of it clicked, holds as it was: the button offers it again
   * for its time, as the touch layer is told the record anew (Undo.ordered after Undo.undone).
   */
  void OfferAgain()
  {
    gRecord.asked = false;
    Say(kSaidOrdered, gRecord.number, 0);
  }

  /**
   * The undo's clicks are over: FAF's mode they left ended, the selection the player had.
   */
  void FinishUndo()
  {
    const bool playing = moho::UI_GamePlaying();
    if (playing) {
      moho::CON_Execute(kUndoEnd);
    }
    const int notDone = gUndoing.dropped + gUndoing.unsure + gUndoing.record.upgrades + gClicks.unreached +
      gClicks.refused + gClicks.missed + gClicks.unremoved + gClicks.leftOut;
    const bool whole = notDone == 0 && !gUndoing.record.unknown;
    const bool none = gClicks.acted == 0 && !gClicks.steps.empty();
    const int said = whole ? kUndoneWhole : none ? kNotUndone : kUndoneInPart;
    SayUndone(gUndoing.record.number, said);
    // The gesture taken back whole: its units are in the groups they were in before it, where no other gesture took
    // them.
    if (whole) {
      gGroups.Undone(gUndoing.record.gestures, gUndoing.record.earlier);
    }
    if (playing) {
      const std::unordered_set<int>& guarded = gUndoing.record.guarded;
      gUndone.Finished(
        gUndoing.record.number,
        std::vector<int>(guarded.begin(), guarded.end()),
        std::vector<int>(gUndoing.again.begin(), gUndoing.again.end()),
        said == kUndoneWhole,
        GameTick()
      );
    }
    if (said == kNotUndone && gClicks.orders == 0 && playing) {
      gRecord = std::move(gUndoing.record);
      OfferAgain();
    }
    gUndoing = Undoing{};
  }

  /**
   * The undo's steps, once the sim took the gesture: of the record's units that live, each queue an order of the
   * gesture's went into (a factory's own and its rally route apart), as it began.
   */
  [[nodiscard]] std::vector<ClickStep> PlanUndoSteps(
    const Record& record,
    int& dropped,
    int& unsure,
    std::unordered_set<int>& again
  )
  {
    std::vector<ClickStep> steps;
    moho::CWldSession* const session = moho::WLD_GetActiveSession();
    if (session == nullptr) {
      return steps;
    }
    const auto living = [session](const int id) {
      return session->LookupEntityId(static_cast<moho::EntId>(id));
    };
    std::vector<moho::griff::undo::Unit> units;
    moho::griff::undo::Targets targets;
    std::vector<int> ids;
    for (const auto& kept : record.stored) {
      ids.push_back(kept.first);
    }
    std::sort(ids.begin(), ids.end());
    for (const int id : ids) {
      const Stored& kept = record.stored.at(id);
      moho::UserUnit* const unit = UnitOf(id);
      if (unit == nullptr) {
        continue;
      }
      moho::UserUnit* const building = UnitOf(kept.focus);
      const int site = building != nullptr && building->IsBeingBuilt() ? kept.focus : moho::griff::undo::kNoTarget;
      for (const bool route : {false, true}) {
        const Queue& queue = route ? kept.route : kept.own;
        moho::UserCommandQueue* const commands = CommandsOf(*unit, route);
        if (!queue.ordered || commands == nullptr) {
          continue;
        }
        moho::griff::undo::Unit planned;
        planned.id = id;
        planned.replaced = queue.replaced;
        planned.refilled = route;
        planned.before = queue.before;
        for (moho::griff::undo::Entry& entry : planned.before) {
          entry.pending =
            moho::griff::undo::PendingOf(queue.unsynced, entry.id, queue.snapshot, static_cast<int>(queue.beat));
          // A Guard FAF's UI may have answered with commands of the sim's own: on a unit its capping may ring, or given
          // with Ctrl; one on a unit gone may have been either.
          if (entry.type == "Guard" && entry.target != moho::griff::undo::kNoTarget) {
            const moho::UserEntity* const guarded = living(entry.target);
            entry.answered = guarded == nullptr || CappingRings(*guarded) || gGuardsWithCtrl.count(entry.id) != 0;
          }
        }
        // Where no view of the sim's was read (the replacing order put no Reset at the queue's front, which
        // ISSUE_Command and ISSUE_FactoryCommand always do), what the queue held as the gesture began stands for what
        // the sim held.
        planned.taken = queue.snapshot ? queue.taken : queue.before;
        planned.stale = queue.snapshot && queue.stale;
        planned.now = QueueOf(commands);
        planned.given = queue.given;
        planned.site = route ? moho::griff::undo::kNoTarget : site;
        std::vector<int> aimedAt{planned.site};
        for (const std::vector<moho::griff::undo::Entry>* const orders : {&planned.before, &planned.taken}) {
          for (const moho::griff::undo::Entry& entry : *orders) {
            aimedAt.push_back(entry.target);
          }
        }
        for (const int target : aimedAt) {
          if (
            moho::UserEntity* const entity = target != moho::griff::undo::kNoTarget ? living(target) : nullptr;
            entity != nullptr
          ) {
            const moho::math::Vector3f& at = entity->mVariableData.mCurTransform.pos_;
            targets[target] = moho::griff::undo::Place{at.x, at.y, at.z};
          }
        }
        units.push_back(std::move(planned));
      }
    }
    const moho::griff::undo::Plan plan = moho::griff::undo::PlanUndo(units, targets);
    dropped = plan.dropped;
    unsure = plan.unsure;
    std::vector<int> removing;
    for (const moho::griff::undo::Removal& removal : plan.removals) {
      for (const int unit : removal.units) {
        if (std::find(removing.begin(), removing.end(), unit) == removing.end()) {
          removing.push_back(unit);
        }
      }
    }
    for (const moho::griff::undo::Removal& removal : plan.removals) {
      ClickStep step;
      step.removal = true;
      step.command = removal.command;
      step.units = removal.units;
      step.select = steps.empty() ? removing : std::vector<int>{};
      steps.push_back(std::move(step));
    }
    for (std::size_t group = 0; group < plan.groups.size(); ++group) {
      const std::vector<moho::griff::undo::Click>& clicks = plan.groups[group].clicks;
      for (std::size_t at = 0; at < clicks.size(); ++at) {
        const moho::griff::undo::Click& click = clicks[at];
        ClickStep step;
        step.arm = ArmCall(click);
        step.place = click.place;
        step.run = static_cast<int>(group) + 1;
        step.select = at == 0 ? plan.groups[group].units : std::vector<int>{};
        step.way = click.way;
        step.shift = click.shift;
        step.target = click.target;
        step.onUnit = click.target != moho::griff::undo::kNoTarget && UnitOf(click.target) != nullptr;
        step.builds = click.way == moho::griff::undo::Way::kBuild;
        if (click.way == moho::griff::undo::Way::kGuard && click.target != moho::griff::undo::kNoTarget) {
          again.insert(click.target);
        }
        steps.push_back(std::move(step));
      }
    }
    return steps;
  }

  /**
   * The undo the button asked for, once the sim took what the gesture ordered its units, so that its plan reads the
   * queues the sim holds (a paused game's after it resumed, a lagging one's its lag later).
   */
  void TryUndo()
  {
    if (ClicksRun() || !gRecord.asked || gRecord.number == 0 || !moho::UI_GamePlaying() || gDrag != Drag::kNone) {
      return;
    }
    ReadTaken(gRecord.stored);
    if (!SimTook(gRecord.stored)) {
      return;
    }
    if (!gSelection.viewKnown) {
      SayUndone(gRecord.number, kNotUndone);
      OfferAgain();
      return;
    }
    Clicks clicks;
    int dropped = 0;
    int unsure = 0;
    std::unordered_set<int> again;
    try {
      clicks.steps = PlanUndoSteps(gRecord, dropped, unsure, again);
    } catch (const std::exception& exception) {
      scfa::Warnf("Griff: %s", exception.what());
      SayUndone(gRecord.number, kNotUndone);
      OfferAgain();
      return;
    }
    gUndoing = Undoing{};
    gUndoing.record = std::move(gRecord);
    gUndoing.dropped = dropped;
    gUndoing.unsure = unsure;
    gUndoing.again = std::move(again);
    gRecord = Record{};
    // FAF's capping answers a Guard of engineers on a structure with rings of its own, by its memory of the player's
    // taps and the Shift held: griff.lua holds it off while the undo's clicks run, and says so. Where it could not, a
    // Guard given back on a structure it may ring may bring rings nobody ordered, and counts.
    if (Ask(kUndoBegin) != kYes) {
      gUndoing.unsure +=
        static_cast<int>(std::count_if(gUndoing.again.begin(), gUndoing.again.end(), [](const int target) {
        const moho::UserUnit* const unit = UnitOf(target);
        return unit != nullptr && CappingRings(*unit);
      }));
    }
    clicks.finish = &FinishUndo;
    clicks.appendAll = true;
    StartClicks(std::move(clicks));
  }

  /**
   * The undo of a draft the cross or two fingers' tap dropped (Kept::kDraft): it is open again as it was, its builders
   * with it, and an order mode armed since the drop ends, as none stays armed while plans wait (griff.lua DraftBack).
   */
  void DraftBack()
  {
    Record record = std::move(gRecord);
    gRecord = Record{};
    if (!moho::UI_GamePlaying()) {
      SayUndone(record.number, kNotUndone);
      return;
    }
    gDraft = std::move(record.draft);
    gDraftBlueprints = std::move(record.blueprints);
    ShowDraftOpen(gDraft.Picked());
    moho::CON_Execute(kDraftBack);
    SayUndone(record.number, kUndoneWhole);
  }

  /**
   * The undo of a control group a rest stored over (Kept::kGroup): the units it held that live are the group again, as
   * FAF stores a selection (griff.lua GroupBack), at once, as nothing is clicked or ordered.
   */
  void GroupBack()
  {
    Record record = std::move(gRecord);
    gRecord = Record{};
    const bool back = moho::UI_GamePlaying() &&
      Ask((std::string(kGriffLua) + "GroupBack(" + std::to_string(record.group) + ", " + UnitList(record.held) + ")")
            .c_str()) == kYes;
    SayUndone(record.number, back ? kUndoneWhole : kNotUndone);
  }

  /**
   * The undo of a waypoint a finger dragged (Kept::kWaypoint): its order is aimed again at what it was, as FAF's drag
   * aims it, where the order still waits and the unit it was on, if any, lives.
   */
  void WaypointBack()
  {
    const Record record = std::move(gRecord);
    gRecord = Record{};
    moho::UserCommandIssueHelper* const helper = moho::UI_GamePlaying() ? CommandOf(record.command) : nullptr;
    const moho::griff::undo::Aim before = AimOf(record.target);
    if (helper != nullptr && !before.gone) {
      moho::ISSUE_SetCommandTarget(helper, record.target);
    }
    // Where the order's rules refuse the target (ISSUE_SetCommandTarget), nothing is undone.
    const bool back = helper != nullptr && !before.gone && AimOf(moho::CommandTarget(*helper)) == before;
    SayUndone(record.number, back ? kUndoneWhole : kNotUndone);
  }

  /**
   * The undo's button was tapped for record `number`: a gesture's orders taken back, now or once the tick's or another
   * undo's clicks are over; what a gesture of Griff's own changed put back at once.
   */
  void UndoTask(
    const Argument number
  )
  {
    try {
      if (gRecord.number == 0 || static_cast<Argument>(gRecord.number) != number) {
        return;
      }
      switch (gRecord.kept) {
      case Kept::kOrders:
        gRecord.asked = true;
        TryUndo();
        break;
      case Kept::kDraft:
        DraftBack();
        break;
      case Kept::kGroup:
        GroupBack();
        break;
      case Kept::kWaypoint:
        WaypointBack();
        break;
      }
    } catch (const std::exception& exception) {
      scfa::Warnf("Griff: %s", exception.what());
    }
  }

  /**
   * The cross, or two fingers' tap in the draft: it goes, with nothing ordered, and one of plans enough is a record of
   * Griff's own (moho::griff::undo::DropSavesWork), which the undo's button brings back as it was.
   */
  void DraftDropTask(
    const Argument
  )
  {
    gCommitAsked = 0;
    try {
      if (ClicksRun() || !gDraft.Open()) {
        return;
      }
      const bool playing = moho::UI_GamePlaying();
      Record dropped;
      if (playing && moho::griff::undo::DropSavesWork(gDraft.Plans().size())) {
        dropped.kept = Kept::kDraft;
        dropped.draft = gDraft;
        dropped.draft.MoveEnd();
        dropped.blueprints = gDraftBlueprints;
      }
      ForgetDraft();
      if (playing) {
        moho::CON_Execute(kDraftEnded);
      }
      if (dropped.kept == Kept::kDraft) {
        Offer(std::move(dropped));
      }
    } catch (const std::exception& exception) {
      scfa::Warnf("Griff: %s", exception.what());
    }
  }

  /**
   * A tap on the cross, Griff's Esc (EscapeNow): the draft goes as the cross dropped it, else FAF's armed command mode
   * ends, else the selection goes, as FAF's HandleEsc puts them away.
   */
  void EscapeTask(
    const Argument
  )
  {
    try {
      const moho::griff::tap::Escape escape = EscapeNow();
      if (escape == moho::griff::tap::Escape::kDropDraft) {
        DraftDropTask(0);
      } else if (escape != moho::griff::tap::Escape::kNothing && moho::UI_GamePlaying() && !ClicksRun()) {
        moho::CON_Execute(escape == moho::griff::tap::Escape::kEndCommandMode ? kEndCommandMode : kDeselect);
      }
    } catch (const std::exception& exception) {
      scfa::Warnf("Griff: %s", exception.what());
    }
  }

  /**
   * A draft gesture's task by its phase (TouchInput::kDraftShow, kDraftEnd, kDraftAbort): shown as the finger moves,
   * which coalesces, its end, or given up.
   */
  void RunDraft(
    const int phase,
    void (*show)(Argument),
    void (*end)(Argument),
    void (*abort)(Argument),
    const Argument places
  )
  {
    if (phase == kDraftShow) {
      host::RunNewestOnGameThread(show, places);
    } else if (phase == kDraftEnd) {
      host::RunOnGameThread(end, places);
    } else if (phase == kDraftAbort) {
      host::RunOnGameThread(abort, places);
    }
  }

  /**
   * A velocity for a task's argument (SignedCoordinate).
   */
  [[nodiscard]] int Velocity(
    const float pixelsASecond
  )
  {
    return static_cast<int>(std::clamp(pixelsASecond, -32767.0f, 32767.0f));
  }
} // namespace

void moho::griff::input::SetGriff(
  const bool on,
  const Sizes& sizes
)
{
  gRadius.store(sizes.radius);
  gTouchRadius.store(sizes.touchRadius);
  gGap.store(sizes.gap);
  gArrowReach.store(sizes.arrowReach);
  gTapReach.store(sizes.tapReach);
  gTapSmallSide.store(sizes.tapSmallSide);
  gNearReach.store(sizes.nearReach);
  gNearReachWithTroops.store(sizes.nearReachWithTroops);
  gGlideStop.store(sizes.glideStop);
  gDepositReach.store(sizes.depositReach);
  gAimLift.store(sizes.aimLift);
  gPull.store(sizes.pull);
  gAttackReach.store(sizes.attackReach);
  moho::griff::lasso::gLeastWidth.store(sizes.lasso);
  gDragsWaypoints.store(sizes.dragsWaypoints);
  gDrawsFromGroups.store(sizes.drawsFromGroups);
  gCrowdReach.store(sizes.crowdReach);
  gEdgeZone.store(sizes.edge);
  // The next finger's down says what pulls; a scheme without a pull, and Griff's end, have none left over.
  SetPull(0);
  gOn.store(on);
  moho::griff::camera_clear::gApplies.store(on);
}

void moho::griff::input::SetCovers(
  const int* const boxes,
  const int count
)
{
  std::vector<Box> covers;
  for (int at = 0; at < count; ++at) {
    const int* const box = boxes + 4 * at;
    covers.push_back(
      Box{
        static_cast<float>(box[0]), static_cast<float>(box[1]), static_cast<float>(box[2]), static_cast<float>(box[3])
      }
    );
  }
  const std::lock_guard<std::mutex> lock(gCoversMutex);
  gCovers = std::move(covers);
}

moho::griff::input::Handle moho::griff::input::HandleNow()
{
  ::Handle now;
  moho::griff::place::Cross free;
  {
    const std::lock_guard<std::mutex> lock(gHandleMutex);
    now = gHandle;
    free = gFree;
  }
  const std::int64_t answer = gStrokeAnswer.load();
  Handle handle;
  handle.shown = now.shown && gOn.load();
  handle.x = now.x;
  handle.y = now.y;
  handle.groupX = now.groupX;
  handle.groupY = now.groupY;
  handle.count = now.count;
  handle.off = now.off;
  handle.freeLeft = free.left;
  handle.freeTop = free.top;
  handle.freeRight = free.right;
  handle.stroke = static_cast<int>(answer >> 32);
  handle.strokeEnd = static_cast<int>(answer & 0xFFFFFFFF);
  return handle;
}

bool moho::griff::input::OnSelectedUnit(
  const int x,
  const int y
)
{
  const std::lock_guard<std::mutex> lock(gHandleMutex);
  return gOn.load() && gCircles.routes.Hit(static_cast<float>(x), static_cast<float>(y));
}

std::uint64_t moho::griff::input::CircleAt(
  const int x,
  const int y
)
{
  // The circles of the last frame stay until the next one: a switch to plain Griff between the two takes them at once.
  if (!gOn.load() || !gDrawsFromGroups.load()) {
    return 0;
  }
  const std::lock_guard<std::mutex> lock(gHandleMutex);
  const int circle = moho::griff::groups::IconAt(gCircles.places, static_cast<float>(x), static_cast<float>(y), 0);
  return circle >= 0 ? gCircles.numbers[static_cast<std::size_t>(circle)] : 0;
}

std::vector<std::array<int, 3>> moho::griff::input::TakeSaid()
{
  const std::lock_guard<std::mutex> lock(gSaidMutex);
  std::vector<std::array<int, 3>> said(gSaid.begin(), gSaid.end());
  gSaid.clear();
  return said;
}

void moho::griff::input::SetListener(
  void (*const heard)()
)
{
  gHeard.store(heard);
}

void moho::griff::input::Down(
  const int x,
  const int y,
  const bool box
)
{
  host::RunOnGameThread(&DownTask, Places(x, y, box ? 1 : 0));
}

void moho::griff::input::SmartTap(
  const int x,
  const int y,
  const int rail,
  const int step,
  const int baseX,
  const int baseY,
  const int tap
)
{
  {
    const std::lock_guard<std::mutex> lock(gTapsMutex);
    gTaps.push_back(::Tap{x, y, rail, step, baseX, baseY, tap});
  }
  host::RunOnGameThread(&SmartTapTask, 0);
}

void moho::griff::input::Deselect()
{
  host::RunOnGameThread(&DeselectTask, 0);
}

void moho::griff::input::ZoomPop(
  const int x,
  const int y
)
{
  host::RunOnGameThread(&ZoomPopTask, Places(x, y));
}

void moho::griff::input::ToGroup(
  const bool fly
)
{
  host::RunOnGameThread(&ToGroupTask, fly ? 1 : 0);
}

void moho::griff::input::TakeCircle(
  const std::uint64_t circle
)
{
  host::RunOnGameThread(&TakeCircleTask, circle);
}

void moho::griff::input::HandleRest(
  const int rest
)
{
  host::RunOnGameThread(&HandleRestTask, static_cast<Argument>(rest & 0xFFFF));
}

void moho::griff::input::Distribute()
{
  host::RunOnGameThread(&DistributeTask, 0);
}

void moho::griff::input::Route(
  const int* const places,
  const int count,
  const int rail,
  const bool patrol,
  const int stroke
)
{
  if (count <= 0) {
    return;
  }
  ::Route route;
  route.rail = rail;
  route.stroke = stroke;
  route.patrol = patrol;
  for (int at = 0; at < count; ++at) {
    route.points.push_back(RoutePoint{.glass = {places[2 * at], places[2 * at + 1]}, .place = std::nullopt});
  }
  {
    const std::lock_guard<std::mutex> lock(gRoutesMutex);
    gRoutes.push_back(std::move(route));
  }
  host::RunOnGameThread(&BeginRouteTask, 0);
  for (int at = 0; at < count; ++at) {
    host::RunOnGameThread(&RouteStepTask, 0);
  }
  host::RunOnGameThread(&EndRouteTask, 0);
}

bool moho::griff::input::StrokeOnMap(
  const int stroke,
  const float x,
  const float y,
  float* const xs,
  float* const ys,
  const int count
)
{
  const float zone = gEdgeZone.load();
  MapView map;
  if (zone <= 0 || count <= 0 || !moho::UI_GamePlaying() || ClicksRun() || !MainMap(map)) {
    return false;
  }
  try {
    StrokePlaces& drawn = gStrokePlaces;
    const moho::GeomCamera3& view = map.view->GetCamera()->CameraGetView();
    if (drawn.stroke != stroke || (drawn.places.empty() && !drawn.onGlass)) {
      drawn = StrokePlaces{};
      drawn.stroke = stroke;
      drawn.view = view;
      drawn.scroll.emplace(zone);
      drawn.onGlass = OnSecondView(WorldViewAt(xs[0], ys[0]), map);
    }
    moho::CUIWorldView* const under = WorldViewAt(x, y);
    if (drawn.onGlass || OnSecondView(under, map)) {
      drawn.onGlass = true;
      drawn.moved = false;
      return false;
    }
    // The points that came since the last frame, and the last one before them, which may have followed the finger.
    const auto known = (std::min)(drawn.places.size(), static_cast<std::size_t>(count));
    drawn.places.resize(known > 0 ? known - 1 : 0);
    for (std::size_t at = drawn.places.size(); at < static_cast<std::size_t>(count); ++at) {
      moho::math::Vector3f place = SurfaceThrough(drawn.view, xs[at], ys[at]);
      if (!moho::math::Vector3f::IsntNaN(place)) {
        // The sky, over a camera near the ground: the stroke waits on its last ground, and keeps the places before.
        if (drawn.places.empty()) {
          return false;
        }
        place = drawn.places.back();
      }
      drawn.places.push_back(place);
    }
    // The map goes on as long as the camera sees all of the stroke: its points are places on the glass to the touch
    // layer. Not on the minimap, where a route may end.
    const moho::math::Vector3f last = drawn.places.back();
    const float distance = moho::griff::lasso::DistanceFromPlane(view.viewProjection, last);
    if (!(distance > 0)) {
      drawn.onGlass = true;
      drawn.moved = false;
      return false;
    }
    const bool seen = std::all_of(drawn.places.begin(), drawn.places.end(), [&](const moho::math::Vector3f& place) {
      return moho::griff::lasso::InSight(distance, moho::griff::lasso::DistanceFromPlane(view.viewProjection, place));
    });
    if (seen && (under == nullptr || !under->IsMiniMap())) {
      (void)PanAtEdge(*drawn.scroll, map, x, y);
    }
    if (std::memcmp(&view.viewProjection, &drawn.view.viewProjection, sizeof(view.viewProjection)) == 0) {
      return false;
    }
    drawn.view = view;
    drawn.moved = true;
    for (std::size_t at = 0; at < drawn.places.size(); ++at) {
      // One that another move of the camera, such as its zoom, brought beside or behind it ends the line towards it
      // before the camera's plane.
      const moho::math::Vector3f& place = drawn.places[at];
      const float part =
        moho::griff::lasso::SeenPart(distance, moho::griff::lasso::DistanceFromPlane(view.viewProjection, place));
      const moho::math::Vector2f glass = view.Project(last + ((place - last) * part));
      xs[at] = glass.x;
      ys[at] = glass.y;
    }
    return true;
  } catch (const std::exception& exception) {
    scfa::Warnf("Griff: %s", exception.what());
    return false;
  }
}

void moho::griff::input::StrokeHover(
  const int x,
  const int y,
  const int stroke
)
{
  host::RunOnGameThread(&StrokeHoverTask, Places(x, y, stroke & 0xFFFF));
}

void moho::griff::input::Drag(
  const int x,
  const int y,
  const int nowX,
  const int nowY,
  const bool rested,
  const int rail,
  const int drag
)
{
  {
    const std::lock_guard<std::mutex> lock(gDragsMutex);
    gDrags.push_back(DragStart{x, y, nowX, nowY, rested, rail, drag});
  }
  host::RunOnGameThread(&DragTask, 0);
}

void moho::griff::input::DragEnd(
  const int x,
  const int y,
  const float velocityX,
  const float velocityY
)
{
  host::RunOnGameThread(&DragEndTask, Places(x, y, Velocity(velocityX), Velocity(velocityY)));
}

void moho::griff::input::DragGiveUp(
  const int x,
  const int y
)
{
  host::RunOnGameThread(&DragGiveUpTask, Places(x, y));
}

void moho::griff::input::RestTap(
  const int x,
  const int y,
  const int rail
)
{
  host::RunOnGameThread(&RestTapTask, Places(x, y, rail));
}

void moho::griff::input::Rest(
  const int x,
  const int y
)
{
  host::RunOnGameThread(&RestTask, Places(x, y));
}

void moho::griff::input::RestGone()
{
  host::RunOnGameThread(&RestGoneTask, 0);
}

void moho::griff::input::Pinch(
  const bool start,
  const int x,
  const int y,
  const int distance
)
{
  if (start) {
    host::RunOnGameThread(&PinchStartTask, Places(x, y, distance));
  } else {
    host::RunNewestOnGameThread(&PinchTask, Places(x, y, distance));
  }
}

void moho::griff::input::PinchEnd(
  const float velocityX,
  const float velocityY
)
{
  host::RunOnGameThread(&PinchEndTask, Places(Velocity(velocityX), Velocity(velocityY)));
}

void moho::griff::input::HoldShift(
  const bool down
)
{
  host::RunOnGameThread(&ShiftTask, down ? 1 : 0);
}

std::vector<float> moho::griff::input::DraftShown()
{
  const std::lock_guard<std::mutex> lock(gDraftShownMutex);
  return gDraftShown;
}

void moho::griff::input::DraftTap(
  const int x,
  const int y,
  const int plan
)
{
  host::RunOnGameThread(&DraftTapTask, Places(x, y, plan & 0xFFFF, (plan >> 16) & 0xFFFF));
}

void moho::griff::input::DraftLine(
  const int phase,
  const int x,
  const int y
)
{
  RunDraft(phase, &DraftLineTask, &DraftLineEndTask, &DraftLineAbortTask, Places(x, y));
}

void moho::griff::input::DraftMove(
  const int phase,
  const int fromX,
  const int fromY,
  const int x,
  const int y
)
{
  RunDraft(phase, &DraftMoveTask, &DraftMoveEndTask, &DraftMoveAbortTask, Places(fromX, fromY, x, y));
}

void moho::griff::input::DraftAim(
  const int phase,
  const int x,
  const int y
)
{
  RunDraft(phase, &DraftAimTask, &DraftAimEndTask, &DraftAimGoneTask, Places(x, y));
}

void moho::griff::input::DraftRest(
  const int x,
  const int y,
  const int rest
)
{
  host::RunOnGameThread(&DraftRestTask, Places(x, y, rest));
}

void moho::griff::input::DraftBox(
  const int x0,
  const int y0,
  const int x1,
  const int y1
)
{
  host::RunOnGameThread(&DraftBoxTask, Places(x0, y0, x1, y1));
}

void moho::griff::input::DraftCommit(
  const bool plus
)
{
  host::RunOnGameThread(&DraftCommitTask, plus ? 1 : 0);
}

void moho::griff::input::DraftDrop()
{
  host::RunOnGameThread(&DraftDropTask, 0);
}

void moho::griff::input::Escape()
{
  host::RunOnGameThread(&EscapeTask, 0);
}

bool moho::griff::input::Escapes()
{
  return gEscapes.load();
}

std::vector<float> moho::griff::input::Opened()
{
  const std::lock_guard<std::mutex> lock(gOpenedMutex);
  return gOpened;
}

void moho::griff::input::Hint(
  const int kind,
  const int number
)
{
  host::RunOnGameThread(&HintTask, Places(kind, number));
}

void moho::griff::input::SetHud(
  const int looks,
  const int undo,
  const float undoLeft
)
{
  gHudLooks.store(looks);
  gUndoShown.store(undo);
  gUndoLeft.store(undoLeft);
}

std::array<float, moho::griff::input::kHudPiece * moho::griff::input::kHudPieces> moho::griff::input::HudPlaces()
{
  const std::lock_guard<std::mutex> lock(gHudPlacesMutex);
  return gHudPlaces;
}

void moho::griff::input::Undo(
  const int number
)
{
  host::RunOnGameThread(&UndoTask, static_cast<Argument>(number));
}

bool moho::griff::input::Clicking()
{
  return gClicking.load() && !Outwaited(gClicksWaitSince.load(), Now());
}

int moho::griff::input::ClickRuns()
{
  return gClickRuns.load();
}

bool moho::touch::clicks::GriffClicking() noexcept
{
  return gClicking.load();
}

bool moho::touch::clicks::GriffHoldsCursor() noexcept
{
  // As the clicks' wait, only within their patience: without frames (the touch layer in the back) the leave is not held
  // for good.
  return gDistributing.since != 0 && !Outwaited(gDistributing.since, Now());
}
