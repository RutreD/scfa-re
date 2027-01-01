// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include "moho/containers/SCoordsVec2.h"
#include "moho/misc/StartupHelpers.h"
#include <cstdint>
#include <string>
#include <vector>

#include <memory>
#include <memory>
#include "scfa/core/containers/FastVector.h"
#include "scfa/core/containers/Rect2.h"
#include "scfa/core/containers/String.h"
#include "scfa/core/utils/SharedPtrUtils.h"
#include "legacy/containers/Map.h"
#include "legacy/containers/String.h"
#include "legacy/containers/Vector.h"
#include "lua/LuaObject.h"
#include "moho/command/CmdDefs.h"
#include "moho/misc/WeakObject.h"
#include "moho/misc/WeakPtr.h"
#include "moho/math/VMatrix4.h"
#include "moho/render/IRenderWorldView.h"
#include "moho/render/d3d/CD3DDevice.h"
#include "moho/render/textures/CD3DBatchTexture.h"
#include "moho/sim/CWldSession.h"
#include "moho/resource/blueprints/RUnitBlueprintCapabilityEnums.h"
#include "moho/script/CScriptObject.h"
#include "moho/ui/UiFrameList.h"
#include "moho/ui/UiKeptBlocks.h"
#include "moho/ui/UiQuietFrames.h"
#include "moho/ui/ListRows.h"
#include "moho/ui/UiStateTypes.h"
#include "moho/math/Quaternion.h"

#include "platform/shell/Shell.h"
#include "platform/shell/event.h"
#include "platform/shell/window.h"

struct lua_State;

namespace LuaPlus
{
  class LuaState;
} // namespace LuaPlus

namespace scfa
{
  class BitArray2D;
  class RType;
  class RRef;
  template <class T>
  class MemBuffer;
} // namespace scfa

namespace moho
{
  extern bool ui_LayoutCache; // CMauiControl.cpp; CMauiControl::Layout reads it

  class CScrLuaInitForm;
  class CUIManager;
  class IClient;
  class IClientMgrUIInterface;
  class CUIWorldView;
  class ISelectionDragger;
  class CLuaWldUIProvider;
  class CUIWorldMesh;
  class CWldTerrainDecal;
  class RD3DTextureResource;
  class PrefetchData;
  class ID3DTextureSheet;
  class MeshInstance;
  class MeshMaterial;
  class CMauiCursor;
  class CMauiBitmap;
  class CMauiControl;
  class CMauiEdit;
  struct SHistogramColumn;
  class CMauiLuaDragger;
  class CMauiBorder;
  class CMauiFrame;
  class CMauiHistogram;
  class CMauiItemList;
  class CMauiMesh;
  class CMauiMovie;
  class CMauiScrollbar;
  class CMauiText;
  class CUIMapPreview;
  namespace mappicture
  {
    struct Order;
  }
  class CMovie;
  class CD3DFont;
  class CD3DPrimBatcher;
  class CD3DBatchTexture;
  class CameraImpl;
  class UserEntity;
  class UserUnit;
  class CWldSession;
  struct RMeshBlueprint;
  struct RUnitBlueprint;
  struct SClientBottleneckInfo;

  class IWldUIProvider
  {
  public:
    /**
     * Initializes one world-UI-provider base interface object.
     */
    IWldUIProvider();

    virtual ~IWldUIProvider() = default;

    virtual void StartLoadingDialog() = 0;

    virtual void UpdateLoadingDialog(float deltaSeconds) = 0;

    virtual void StopLoadingDialog() = 0;

    virtual void StartWaitingDialog() = 0;

    virtual void UpdateWaitingDialog(float deltaSeconds) = 0;

    virtual void StopWaitingDialog() = 0;

    virtual void OnStart() = 0;

    virtual void CreateGameInterface(bool createGameInterface) = 0;

    virtual void DestroyGameInterface() = 0;
  };

  /**
   * Lua-backed world UI provider that delegates lifecycle hooks into script.
   */
  class CLuaWldUIProvider final : public IWldUIProvider, public CScriptObject
  {
  public:
    static scfa::RType* sType;

    /**
     * Constructs one world-UI provider, binds the embedded script object, and
     * seeds the prefetch-texture cache lane to empty.
     */
    explicit CLuaWldUIProvider(LuaPlus::LuaObject* luaObject);

    /**
     * Releases cached prefetch handles, tears down the script subobject, and
     * restores the base provider vtable lane.
     */
    ~CLuaWldUIProvider() override;

    /**
     * Returns the cached RTTI descriptor for this provider class.
     */
    [[nodiscard]] scfa::RType* GetClass() const override;

    /**
     * Builds one reflected reference for this provider instance.
     */
    scfa::RRef GetDerivedObjectRef() override;

    /**
     * Dispatches the `StartLoadingDialog` Lua callback on the embedded script object.
     */
    void StartLoadingDialog() override;

    /**
     * Dispatches the `UpdateLoadingDialog` Lua callback with one float lane.
     */
    void UpdateLoadingDialog(float deltaSeconds) override;

    /**
     * Dispatches the `StopLoadingDialog` Lua callback on the embedded script object.
     */
    void StopLoadingDialog() override;

    /**
     * Dispatches the `StartWaitingDialog` Lua callback on the embedded script object.
     */
    void StartWaitingDialog() override;

    /**
     * Dispatches the `UpdateWaitingDialog` Lua callback with one float lane.
     */
    void UpdateWaitingDialog(float deltaSeconds) override;

    /**
     * Dispatches the `StopWaitingDialog` Lua callback on the embedded script object.
     */
    void StopWaitingDialog() override;

    /**
     * Dispatches the `OnStart` Lua callback on the embedded script object.
     */
    void OnStart() override;

    /**
     * Loads prefetch texture handles from Lua, caches them locally, then
     * dispatches the `CreateGameInterface` callback.
     */
    void CreateGameInterface(bool createGameInterface) override;

    /**
     * Dispatches the `DestroyGameInterface` Lua callback on the embedded script object.
     */
    void DestroyGameInterface() override;

  public:
    /**
     * The texture prefetches `CreateGameInterface` loads, held so the data
     * stays resident while the game UI is up.
     */
    fa::vector<std::shared_ptr<PrefetchData>> mPrefetchData;
  };

  /**
   * Global camera free-look toggle used by world-view dragger logic.
   */
  extern bool cam_Free;
  /**
   * Zoom threshold below which the world view stops treating a space-drag as a
   * camera rotation. `CUIWorldView::HandleEvent` compares it against
   * `CameraImpl::CameraGetTargetZoom()` and only spins the camera while
   * free-look is on or the camera is still zoomed in past this bound.
   */
  extern float ren_BgLowerBound;
  /**
   * Global toggle lane that disables mouse recentering while UI drag-scrub
   * mode is active.
   */
  extern bool ui_DisableCursorFixing;
  /**
   * Selects the sign the middle-mouse scrub accumulation is applied with, driven by the `SetInvertMidMouseButton` Lua
   * global.
   */
  void UI_SetInvertMidMouseScrub(bool invert) noexcept;
  /**
   * World-view unit pick tolerance (pixels); seeded to 4.0, overridden from
   * `/lua/ui/controls/worldview.lua`'s WorldViewParams by CUIWorldView's ctor.
   */
  extern float ui_SelectTolerance;
  /**
   * Camera zoom threshold below which props (trees, rocks, wrecks) can be
   * picked for reclaim. Default is 150.0.
   */
  extern float ui_ReclaimPropZoom;
  /**
   * World-view extractor snap tolerance (world units); seeded to 20.0,
   * overridden from WorldViewParams by CUIWorldView's ctor.
   */
  extern float ui_ExtractSnapTolerance;
  /**
   * Minimum on-screen extractor snap-search radius (pixels), clamping
   * `ui_ExtractSnapTolerance`'s depth-scaled projection in
   * `CUIWorldView::UpdateSelection`. Byte-verified shipped default is 20.0.
   */
  extern float ui_MinExtractSnapPixels;
  /**
   * Maximum on-screen extractor snap-search radius (pixels), clamping
   * `ui_ExtractSnapTolerance`'s depth-scaled projection in
   * `CUIWorldView::UpdateSelection`. Byte-verified shipped default is 90.0.
   */
  extern float ui_MaxExtractSnapPixels;
  /**
   * Added in our engine implementation: a building whose place another one takes goes to the nearest place beside it
   * (moho/ui/BuildSnap.h). Off as shipped; an option turns it on.
   */
  extern bool ui_SnapBlockedBuildings;
  /**
   * Minimum on-screen thickness (in the prim batcher's post-perspective units)
   * of the footprint outline `DrawUnitSkirt` emits, so a skirt stays visible
   * when the camera is far away. Registered as the `ui_FootprintMinThickness`
   * console variable by the `TConVar<float>` block.
   */
  extern float ui_FootprintMinThickness;
  /**
   * Default LOD scale (1.8) applied to a minimap CUIWorldView's camera.
   */
  extern float cam_DefaultMiniLOD;
  /**
   * Forces cursor visibility when the primary render head runs fullscreen.
   */
  extern bool ui_WindowedAlwaysShowsCursor;
  /**
   * Selects which selection dragger `NewSelectionDragger` constructs for a
   * left-mouse drag in select mode: `SelectionDragger2D` (screen-space
   * rubber-band) when true, `SelectionDragger3D` (world-space volume,
   * highlighted with terrain decals) when false. Default `true`.
   */
  extern bool ui_DragSelect2D;

  /**
   * World-units-per-frame the world view pans when a scroll key is held or the
   * cursor sits on a screen edge. Default `90.0f`.
   */
  extern float ui_KeyboardPanSpeed;

  /**
   * Factor `ui_KeyboardPanSpeed` is multiplied by while Ctrl is held.
   * Byte-verified shipped default `4.0f` (0x40800000).
   */
  extern float ui_KeyboardPanAccelerateMultiplier;

  /**
   * Spin delta the world view feeds `CameraImpl::CameraSpin` per frame while
   * Insert/Delete is held. Byte-verified shipped default `10.0f` (0x41200000).
   */
  extern float ui_KeyboardRotateSpeed;

  /**
   * Factor `ui_KeyboardRotateSpeed` is multiplied by while Ctrl is held.
   * Byte-verified shipped default `2.0f` (0x40000000).
   */
  extern float ui_KeyboardRotateAccelerateMultiplier;

  /**
   * Enables edge scrolling: with the cursor parked against a windowed head's
   * outer pixel row/column, the world view pans away from that edge.
   * Default `true`.
   */
  extern bool ui_ScreenEdgeScrollView;

  /**
   * Enables arrow-key scrolling of the world view. Default `true`.
   */
  extern bool ui_ArrowKeysScrollView;

  extern IWldUIProvider* sWldUIProvider;

  enum EMauiEventModifier : std::uint32_t
  {
    MEM_None = 0x00000000u,
    MEM_Shift = 0x00000001u,
    MEM_Ctrl = 0x00000002u,
    MEM_Alt = 0x00000004u,
    MEM_Left = 0x00000010u,
    MEM_Middle = 0x00000020u,
    MEM_Right = 0x00000040u,
  };

  enum EMauiScrollAxis : std::int32_t;

  enum EMauiKeyCode : std::int32_t;

  struct SMauiScrollValues
  {
    float mMinRange = 0.0f;
    float mMaxRange = 0.0f;
    float mMinVisible = 0.0f;
    float mMaxVisible = 0.0f;
  };

  struct SMauiMousePos
  {
    float x = 0.0f;
    float y = 0.0f;
  };

  struct SMauiEventData
  {
    EMauiEventType mEventType = MET_Unknown;
    SMauiMousePos mMousePos{};
    std::int32_t mWheelRotation = 0;
    std::int32_t mWheelData = 0;
    std::int32_t mKeyCode = 0;
    std::int32_t mRawKeyCode = 0;
    EMauiEventModifier mModifiers = MEM_None;
    CScriptObject* mSource = nullptr;
    /**
     * Added in our engine implementation: mKeyCode is a typed character, not an EMauiKeyCode.
     */
    bool mTypedText = false;
  };

  /**
   * Added in our engine implementation: whether a key event types its character. A letter above 300 has a special key's
   * number, and one typed with AltGr comes with Ctrl and Alt held.
   */
  [[nodiscard]] constexpr bool MAUI_TypesCharacter(
    const SMauiEventData& event
  ) noexcept
  {
    const auto modifiers = static_cast<std::uint32_t>(event.mModifiers);
    const bool control = (modifiers & static_cast<std::uint32_t>(MEM_Ctrl)) != 0u;
    const bool alt = (modifiers & static_cast<std::uint32_t>(MEM_Alt)) != 0u;
    return event.mTypedText && event.mKeyCode >= 0x20 && event.mKeyCode != 0x7F && event.mKeyCode <= 0x10FFFF &&
      (!control || alt);
  }

  /**
   * Base of every MAUI pointer-drag handler.
   *
   * Layout is vptr followed by the inherited `WeakObject` sub-object, the
   * object's weak-reference chain, so the complete base is 8 bytes.
   *
   * None of the three drag entry points is pure, so a derived dragger that
   * leaves a slot alone gets the base behavior.
   */
  class IMauiDragger : public WeakObject
  {
  public:
    /**
     * Clears the inherited `WeakObject` head so a freshly built dragger owns no weak references. Every derived
     * constructor runs this single store before installing its own vptr.
     */
    IMauiDragger() noexcept
      : WeakObject{}
    {}

    /**
     * Restores the base vtable and drains the inherited `WeakObject` chain that lives directly behind the vptr, zeroing
     * each node's owner slot and forward link as it is unlinked.
     */
    virtual ~IMauiDragger();

    /**
     * Nothing.
     */
    virtual void DragMove(const SMauiEventData* eventData);

    /**
     * Destroys the dragger (`delete this`).
     */
    virtual void DragRelease(const SMauiEventData* eventData);

    /**
     * Destroys the dragger. A dragger that is displaced as the current one is dropped on the spot unless it overrides
     * this (`delete this`).
     */
    virtual void OnCurrentDraggerReplaced();
  };

  /**
   * The dragger `Dragger()` hands back to script, and the only dragger whose
   * drag callbacks live in Lua rather than in the engine. MAUI installs it as
   * the active dragger through `PostDragger`, then routes every subsequent
   * pointer motion, release and cancellation to the `OnMove` / `OnRelease` /
   * `OnCancel` entries on its Lua table.
   *
   * Every front-end button click completes through here: `lua/maui/button.lua`
   * has no `ButtonRelease` branch at all, it creates one of these on press and
   * hangs `self:OnClick(...)` off the dragger's `OnRelease`.
   */
  class CMauiLuaDragger final : public CScriptObject, public IMauiDragger
  {
  public:
    static scfa::RType* sType;

    /**
     * Runs the `CScriptObject` base constructor, clears the dragger list-head
     * lane, and binds the Lua table that owns this dragger.
     */
    explicit CMauiLuaDragger(const LuaPlus::LuaObject& luaObject);

    /**
     * Detaches every node still linked to this dragger before the bases run.
     */
    ~CMauiLuaDragger() override;

    [[nodiscard]] static scfa::RType* StaticGetClass();

    [[nodiscard]] scfa::RType* GetClass() const override;

    /**
     * Packs `{this, GetClass()}` as a reflection reference handle, which is
     * what lets `SCR_FromLua_CMauiLuaDragger` recognise the object.
     */
    scfa::RRef GetDerivedObjectRef() override;

    /**
     * Invokes the script callback `OnMove(self, x, y)`.
     */
    void DragMove(const SMauiEventData* eventData) override;

    /**
     * Invokes the script callback `OnRelease(self, x, y)` - the callback that
     * carries `Button:OnClick`.
     */
    void DragRelease(const SMauiEventData* eventData) override;

    /**
     * Invokes the script callback `OnCancel(self)` when another dragger takes
     * over.
     */
    void OnCurrentDraggerReplaced() override;
  };

  /**
   * The world view's build-placement preview (`CUIWorldView::mBuildDrag`):
   * the translucent `UnitPlace` meshes stamped along a build drag, the
   * ghosts shown at queued mobile-build orders, the preview material and
   * terrain decal, and the drag endpoints. `UIBuildDragger` drives it while a
   * build drag is in progress.
   */
  struct CBuildDragPreview
  {
    /**
     * Initializes the world-view build-preview cache, invalid start/end
     * vectors, and empty preview mesh/material/decal state.
     */
    CBuildDragPreview();

    /**
     * Clears preview meshes, releases the preview material, and destroys the
     * position tree sentinel/storage.
     */
    ~CBuildDragPreview();

    /**
     * Clears active build-preview mesh/blueprint caches and destroys the
     * terrain decal used by the preview lane.
     */
    void ClearBuildPreviewCache();

    [[nodiscard]] std::shared_ptr<MeshInstance> CreateBuildPreviewMeshInstance(RUnitBlueprint* blueprint);

    /**
     * Creates one `UnitPlace` build-preview mesh instance for a unit blueprint
     * and appends it to the preview mesh/blueprint caches.
     */
    void AppendBuildPreviewMesh(RUnitBlueprint* blueprint);

    /**
     * Replaces one cached build-preview mesh/blueprint slot with a freshly
     * created `UnitPlace` mesh instance for the provided unit blueprint.
     */
    void ReplaceBuildPreviewMesh(std::size_t index, RUnitBlueprint* blueprint);

    /**
     * Rebuilds the translucent "ghost" mesh shown at every queued mobile-build order. Walks the session's command map,
     * skips orders a unit under their own cursor is already building.
     */
    void RefreshQueuedBuildGhosts();

    /**
     * Drives the whole build-drag preview for one frame. Re-reads what the left mouse button would currently do, drops
     * the cached preview meshes whenever the build target or the command mode changed.
     */
    void UpdateDragPreview();

    CWldSession* mSession = nullptr;
    RMeshBlueprint* mActiveBuildMesh = nullptr;
    fa::vector<std::shared_ptr<MeshInstance>> mMeshes;
    fa::vector<RUnitBlueprint*> mBlueprints;
    fa::map<CmdId, std::shared_ptr<MeshInstance>> mPreviewPositions;
    std::shared_ptr<MeshMaterial> mUnitPlaceMaterial;
    CWldTerrainDecal* mDecal = nullptr;
    ECommandMode mActiveCommandMode = COMMOD_None;
    moho::math::Vector3f mStart{};
    moho::math::Vector3f mEnd{};
    bool mPreviewInvalid = false;
    /**
     * Whether the ghosts at queued build orders are hidden: `DrawCommandGraph`
     * latches it to "a command graph exists" and, whenever that flips, copies
     * it into every `mPreviewPositions` mesh's hidden flag, so the ghosts give
     * way while the full graph is drawn.
     */
    bool mQueuedGhostsHidden = false;
    /**
     * Added in our engine implementation, in the tail padding (`ren_BuildGhostsPerBeat`): the beat
     * and order count the queued ghosts were last rebuilt for.
     */
    std::uint16_t mQueuedGhostStamp = 0xFFFFU;
  };

  /**
   * Drag-build dragger: the one MAUI installs while the player sweeps out a
   * run of buildings with the left button held.
   *
   * `DragRelease` runs `ReleaseDrag`, then the build-order issuing worker (as the
   * file-static `IssueBuildDragOrders` in UiRuntimeTypes.cpp), then resets both
   * world-view preview lanes to the invalid-vector sentinel, then
   * `delete this`.
   */
  class UIBuildDragger : public IMauiDragger
  {
  public:
    /**
     * Seeds build-drag start/end world positions from the current session
     * cursor world position and mirrors those lanes into the world-view state.
     */
    UIBuildDragger(CWldSession* session, CBuildDragPreview* worldView, CameraImpl* camera);

    /**
     * Forwards one drag-move tick to the shared `ReleaseDrag` helper, which re-resolves the active build blueprint and
     * snaps `mEnd` to the cursor's current world-surface intersection when the blueprint is a DRAGBUILD.
     */
    void DragMove(const SMauiEventData* eventData) override;

    /**
     * Ends the build drag: snaps `mEnd` one last time through the shared `ReleaseDrag` helper, converts the finished
     * drag line into its run of build orders.
     */
    void DragRelease(const SMauiEventData* eventData) override;

    /**
     * Drops the dragger when something else becomes the current dragger. The body is MSVC's `delete this` shape and is
     * byte-for-byte the same as the inherited `IMauiDragger::OnCurrentDraggerReplaced`.
     */
    void OnCurrentDraggerReplaced() override;

    /**
     * Polls the left-mouse command mode for the active session cursor; if the resolved blueprint is a member of the
     * rules "DRAGBUILD" entity category.
     */
    void ReleaseDrag(const SMauiEventData* eventData);

  public:
    /**
     * The vptr and `WeakObject::weakLinkHead_` both belong to the
     * `IMauiDragger` base; this class's own storage follows.
     */
    CWldSession* mWldSession = nullptr;
    CBuildDragPreview* mWldView = nullptr;
    CameraImpl* mCam = nullptr;
    moho::math::Vector3f mStart{};
    moho::math::Vector3f mEnd{};
    /**
     * Added in our engine implementation (`ui_SnapBlockedBuildings`): how far `mStart` is from the cursor's own place.
     */
    SCoordsVec2 mSnapShift{};
  };

  /**
   * The dragger MAUI installs while the player drags an existing command's
   * marker/waypoint on the command graph to redirect it. Both drag callbacks
   * funnel into the shared `func_ProcessCommandDrag` worker (CWldSession.cpp,
   * declared in CWldSession.h) - the class itself is thin cursor-tracking
   * state, matching `UIBuildDragger`'s own shape above.
   *
   * Fields: `mCam` turns the cursor into a surface point
   * (`CameraScreenToSurface`), `mCommandId` is the dragged command handed to
   * `func_ProcessCommandDrag` and `func_OnCommandDragEnd`, and `DragRelease`
   * passes the session's `mState` from `mSession`, as `UIBuildDragger` does
   * with its `mWldSession`.
   */
  class UICommandDragger : public IMauiDragger
  {
  public:
    /**
     * Binds the dragger to the session, camera and the command id being dragged, takes a counted reference on the
     * session's UI command graph (creating it when absent) and notifies the UI Lua layer that a command drag has begun.
     */
    UICommandDragger(CWldSession* session, CameraImpl* camera, CmdId commandId);

    /**
     * The constructor's unwind funclet runs the same `~shared_ptr`.
     */
    ~UICommandDragger() override;

    /**
     * Unprojects the event's screen mouse position through the bound camera into a world-surface point, then forwards
     * it to `func_ProcessCommandDrag` along with the dragged command's graph/id, `released = false`.
     */
    void DragMove(const SMauiEventData* eventData) override;

    /**
     * Unprojects the event's screen mouse position the same way `DragMove` does, forwards it to
     * `func_ProcessCommandDrag` with `released = true`, notifies the UI Lua layer via `func_OnCommandDragEnd`.
     */
    void DragRelease(const SMauiEventData* eventData) override;

    /**
     * Unlike the sibling `UIBuildDragger::OnCurrentDraggerReplaced` (a bare `delete this`).
     */
    void OnCurrentDraggerReplaced() override;

  public:
    /**
     * The vptr and WeakObject::weakLinkHead_ both belong to the
     * IMauiDragger base; this class's own storage follows.
     */
    CWldSession* mSession = nullptr;
    CameraImpl* mCam = nullptr;
    CmdId mCommandId{};
    /**
     * The strong reference this drag holds on the session's command graph.
     */
    std::shared_ptr<UICommandGraph> mGraph;
  };

  /**
   * Added in our engine implementation (`ui_QueueOverDying`): the command whose marker the player is dragging now, -1
   * for none.
   */
  [[nodiscard]] CmdId UI_DraggedCommandId();

  class CMauiFrame;

  /**
   * It adds no members.
   *
   * Its event table is EVT_KEY_UP(OnKeyUp),
   * EVT_KEY_DOWN(OnKeyDown), both the compiler's. The frame's
   * CMauiWxEventMapper is pushed after it, so it only sees the keys the MAUI
   * controls skipped.
   */
  class CUIKeyHandler : public ShellEvtHandler
  {
  public:
    /**
     * Nothing of its own; `wxEvtHandler::~wxEvtHandler` follows.
     */
    ~CUIKeyHandler() override;

    /**
     * Bails out, skipping the event, when a `CMauiControl` holds keyboard focus.
     */
    void OnKeyDown(ShellKeyEvent& event);

    /**
     * Skips the event; the handler takes no action on key-up.
     */
    void OnKeyUp(ShellKeyEvent& event);

    DECLARE_EVENT_TABLE()
  };

  /**
   * Turns the wx mouse and keyboard events of one input window into
   * `SMauiEventData` for the MAUI controls of one root frame.
   *
   * Its event table is EVT_MOUSE_EVENTS(OnMouseMove) - all
   * thirteen mouse types go to the one sink - then EVT_KEY_UP(OnKeyUp),
   * EVT_KEY_DOWN(OnKeyDown) and EVT_CHAR(OnChar).
   */
  class CMauiEventMapper : public ShellEvtHandler
  {
  public:
    explicit CMauiEventMapper(
      CMauiFrame* const frame
    )
      : mWindow(nullptr)
      , mFrame(frame)
    {}

    /**
     * Unlinks the global mouse-over control link and clears the mouse-capture
     * flag; `wxEvtHandler::~wxEvtHandler` follows.
     */
    ~CMauiEventMapper() override;

    /**
     * Builds one `SMauiEventData` from the mouse event, hit-tests for the topmost control under the cursor, emits
     * `MET_MouseEnter` / `MET_MouseExit` on hover changes.
     */
    void OnMouseMove(ShellMouseEvent& event);

    /**
     * Delivers `MET_KeyUp` to the keyboard-focus control, or the top
     * input-capture control when nothing has focus.
     */
    void OnKeyUp(ShellKeyEvent& event);

    /**
     * Delivers `MET_KeyDown` the same way.
     */
    void OnKeyDown(ShellKeyEvent& event);

    /**
     * Delivers `MET_Char` the same way.
     */
    void OnChar(ShellKeyEvent& event);

    ShellWindow* mWindow; // the input window this mapper was pushed onto
    CMauiFrame* mFrame;

    DECLARE_EVENT_TABLE()
  };

  /**
   * Lookup table mapping wxKeyCode (0..255) to fa::string name. Populated
   * at startup by `IN_InitKeyHandler` with "Unknown%02X" placeholders, then
   * overwritten from `/lua/keymap/keyNames.lua` via `CUIKeyHandlerLoadKeyMappings`.
   * Consumed by `IN_FindKeyNameIndex` / `IN_FindKeyNameIndexCi` to translate
   * key-binding token strings into wx key codes.
   */
  extern fa::string in_keyNames[256];

  /**
   * Case-insensitive linear scan of `in_keyNames` for one key name; returns
   * the matching wxKeyCode (0..255) or -1 when no slot matches.
   */
  [[nodiscard]] int IN_FindKeyNameIndexCi(const fa::string& needle);

  /**
   * Yields `in_keyNames[keyCode]`, or an empty string for a code outside the
   * 256-slot table.
   */
  [[nodiscard]] fa::scoped_string IN_GetKeyName(unsigned int keyCode);

  /**
   * Renders one packed key mask as the chord spelling `IN_BindKey` accepts:
   * the `Ctrl-` / `Alt-` / `Shift-` prefixes in that order, then the key name.
   */
  [[nodiscard]] fa::scoped_string IN_DescribeKeyBinding(std::uint32_t keyMask);

  /**
   * Whether the player has a key, by its Windows virtual-key code and the modifiers held
   * (platform::window::kModifierShift and the rest), for a console command.
   */
  [[nodiscard]] bool IN_KeyRunsCommand(int virtualKey, std::uint32_t modifiers, const char* command);

  /**
   * The `IN_DumpKeyBindings` console command ("Shows all the key bindings"): prints every entry of `gUiKeyActionMap` as
   * `"<chord> :: <console command> :: repeat = <true|false>"`. Takes no command arguments.
   */
  void IN_DumpKeyBindings(const fa::vector<fa::string>& args);

  /**
   * The `IN_DumpKeyNames` console command ("Shows all the key names."): prints every slot of `in_keyNames[0..255]` as
   * `"%04d = %s"`. Takes no command arguments (the incoming pointer is unused).
   */
  void IN_DumpKeyNames(const fa::vector<fa::string>& args);

  /**
   * Initializes `in_keyNames[0..255]` with "Unknown%02X" placeholder strings, then loads engine key-name and key-map
   * Lua data via `CUIKeyHandlerLoadKeyMappings`.
   */
  [[nodiscard]] bool IN_InitKeyHandler();

  /**
   * Iterates one Lua key-names table (string keys are hex code spellings like "0x20", values are name strings) and
   * overwrites `in_keyNames[parsedCode]` for each entry.
   */
  void CUIKeyHandlerSetKeyNameTable(const LuaPlus::LuaObject& keyNamesTable);

  /**
   * Imports `/lua/keymap/keyNames.lua`, passes its `keyNames` sub-table to `CUIKeyHandlerSetKeyNameTable` to populate
   * `in_keyNames`, then imports `/lua/keymap/keymapper.lua`, invokes `GetKeyMappings()`.
   */
  void CUIKeyHandlerLoadKeyMappings();

  /**
   * Parses one key-binding token string (`key[-modifier[-modifier...]]`) into one packed keycode/modifier mask lane.
   * The primary token is resolved through `IN_FindKeyNameIndexCi` against the runtime-loaded `in_keyNames` table.
   */
  int IN_ParseKeyModifiers(const fa::string& keyBindingSpec);

  /**
   * The `IN_BindKey` console command. Validates the token vector, parses token 1 as a key mask, joins every token from
   * index 2 with a trailing space, and assigns the result to the key-action map.
   */
  void IN_BindKey(const fa::vector<fa::string>& args);

  /**
   * The `IN_SetKeyName` console command ("Set a key name to map to a key code"). Parses token 1 as a hex key code,
   * rejects codes above 0xFF.
   */
  void IN_SetKeyName(const fa::vector<fa::string>& args);

  /**
   * Unwraps raw Lua callback state and forwards to
   * `cfunc_ClearCurrentFactoryForQueueDisplayL`.
   */
  int cfunc_ClearCurrentFactoryForQueueDisplay(lua_State* luaContext);

  /**
   * Publishes global `ClearCurrentFactoryForQueueDisplay()` Lua binder metadata.
   */
  CScrLuaInitForm* func_ClearCurrentFactoryForQueueDisplay_LuaFuncDef();

  int cfunc_ClearCurrentFactoryForQueueDisplayL(LuaPlus::LuaState* state);

  CScrLuaInitForm* register_ClearCurrentFactoryForQueueDisplay_LuaFuncDef();

  /**
   * Unwraps raw Lua callback state and forwards to `cfunc_IN_AddKeyMapTableL`.
   */
  int cfunc_IN_AddKeyMapTable(lua_State* luaContext);

  /**
   * Publishes global `IN_AddKeyMapTable(keyMapTable)` Lua binder metadata.
   */
  CScrLuaInitForm* func_IN_AddKeyMapTable_LuaFuncDef();

  int cfunc_IN_AddKeyMapTableL(LuaPlus::LuaState* state);

  CScrLuaInitForm* register_IN_AddKeyMapTable_LuaFuncDef();

  /**
   * Unwraps raw Lua callback state and forwards to
   * `cfunc_IN_RemoveKeyMapTableL`.
   */
  int cfunc_IN_RemoveKeyMapTable(lua_State* luaContext);

  /**
   * Publishes global `IN_RemoveKeyMapTable(keyMapTable)` Lua binder metadata.
   */
  CScrLuaInitForm* func_IN_RemoveKeyMapTable_LuaFuncDef();

  int cfunc_IN_RemoveKeyMapTableL(LuaPlus::LuaState* state);

  CScrLuaInitForm* register_IN_RemoveKeyMapTable_LuaFuncDef();

  /**
   * Publishes global `IN_ClearKeyMap()` Lua binder metadata.
   */
  CScrLuaInitForm* func_IN_ClearKeyMap_LuaFuncDef();

  CScrLuaInitForm* register_IN_ClearKeyMap_LuaFuncDef();

  /**
   * One `/lua/lazyvar.lua` object: a Lua table whose index 1 caches the
   * evaluated number and whose call operator re-evaluates it. The engine keeps
   * it as a `LuaObject` and reads or writes the number through it.
   *
   * It is a `LuaObject` itself, not storage around one: the constructor opens
   * with `LuaObject::LuaObject` on `this`, and every owner's destructor
   * destroys its lazy vars with `LuaObject::~LuaObject` directly -
   * `~CMauiControl`..
   */
  struct CScriptLazyVar_float : LuaPlus::LuaObject
  {
    CScriptLazyVar_float() = default;

    /**
     * Imports `/lua/lazyvar.lua` and initializes this lazy-var from
     * `lazyvar.Create(0.0)`.
     */
    explicit CScriptLazyVar_float(LuaPlus::LuaState* state);

    /**
     * Resolves lazy-var value lane `1`, evaluating the lazy callback when the
     * lane is nil and coercing error/non-number paths back to `0.0`.
     */
    [[nodiscard]] static float GetValue(const CScriptLazyVar_float* value) noexcept;

    /**
     * Calls the Lua-side `SetValue` method on this lazy-var with `next`.
     */
    static void SetValue(CScriptLazyVar_float* value, float next) noexcept;
  };

  class CMauiCursor : public CScriptObject
  {
  public:
    /**
     * Initializes cursor texture/hotspot runtime lanes and binds one Lua object
     * back-reference.
     */
    explicit CMauiCursor(LuaPlus::LuaObject* luaObject);

    /**
     * Returns the cached reflection descriptor for `CMauiCursor`, resolved via
     * RTTI on first use.
     */
    [[nodiscard]] scfa::RType* GetClass() const override;

    /**
     * Packs `{this, GetClass()}` as a reflection reference handle.
     */
    scfa::RRef GetDerivedObjectRef() override;

    /**
     * Per-type cached reflection descriptor (lazy-initialized by GetClass).
     */
    static scfa::RType* sType;

    /**
     * Loads one cursor texture and assigns it to the active cursor texture lane.
     */
    void SetTexture(const char* texturePath);

    /**
     * Loads one default cursor texture and swaps both active/default lanes when
     * the active lane still points at the previous default.
     */
    void SetDefaultTexture(const char* texturePath);

    /**
     * Restores active cursor texture/hotspot lanes from default cursor state.
     */
    void ResetToDefault();

    /**
     * Releases active/default cursor texture weak-owner lanes and destroys
     * the embedded script object runtime base.
     */
    virtual ~CMauiCursor();

  public:
    // The cursor's own state, right after the CScriptObject base. The constructor
    // clears both texture handles and the four
    // hotspot words and raises both flags; the destructor releases
    // mDefaultTexture, then mTexture, then runs ~CScriptObject, which is plain
    // reverse-declaration destruction.

    /**
     * The texture the cursor shows now.
     */
    std::shared_ptr<RD3DTextureResource> mTexture;
    /**
     * The texture `ResetToDefault` goes back to.
     */
    std::shared_ptr<RD3DTextureResource> mDefaultTexture;
    /**
     * The texture, hotspot or visibility changed since `MAUI_UpdateCursor`
     * last pushed them to the device; it clears this when it does.
     */
    bool mNeedsUpdate;
    bool mIsShowing;
    std::int32_t mHotspotX;
    std::int32_t mHotspotY;
    std::int32_t mDefaultHotspotX;
    std::int32_t mDefaultHotspotY;
  };

  struct UiTransitionState; // moho/ui/UiTransition.h

  class CMauiControl : public CScriptObject, public TDatListItem<CMauiControl, void>
  {
  public:
    static scfa::RType* sType;

    /**
     * Returns cached reflection type for `CMauiControl`, resolving via RTTI on
     * first use.
     */
    [[nodiscard]] static scfa::RType* StaticGetClass();

    /**
     * Constructs one control from Lua object + parent lanes and stores one
     * control kind tag used by Lua-side MAUI initialization.
     */
    CMauiControl(LuaPlus::LuaObject* luaObject, CMauiControl* parent, fa::string controlKind);

    /**
     * Invalidates parent ownership, destroys/unlinks child controls, tears down
     * control runtime lanes, then destroys embedded script-object state.
     */
    virtual ~CMauiControl();

    /**
     * Invokes script callback `OnInit` on this control object.
     */
    virtual void DoInit();
    /**
     * Marks the control invisible/detached, queues it into the root-frame
     * deleted-control list, dispatches `OnDestroy`, then destroys children.
     */
    virtual void Destroy();
    /**
     * Default no-op render dispatch for controls that do not draw.
     */
    virtual void DoRender(CD3DPrimBatcher* primBatcher, std::int32_t drawMask);
    /**
     * Calls `OnHide(hidden)` and, when not consumed, updates the hidden lane
     * and propagates the same hidden state to child controls.
     */
    virtual void SetHidden(bool hidden);

    /**
     * Added in our engine implementation: `Hide`, `Show` and `SetHidden` of a script (SetKeepsHidden).
     */
    void SetHiddenByScript(bool hidden);

    /**
     * Added in our engine implementation: whether a parent's Show leaves this control hidden when a script hid it.
     */
    void SetKeepsHidden(bool keeps) noexcept;
    /**
     * Returns hidden-state lane for this control.
     */
    [[nodiscard]] virtual bool IsHidden();
    /**
     * Returns whether `(x,y)` lies inside the control bounds.
     */
    [[nodiscard]] virtual bool HitTest(float x, float y);
    /**
     * Sets hit-test disabled state and optionally applies it recursively to
     * child controls.
     */
    virtual void DisableHitTest(bool disableHitTest, bool applyChildren);
    /**
     * Returns hit-test disabled state for this control.
     */
    [[nodiscard]] virtual bool IsHitTestDisabled();
    /**
     * Enables or disables clipping of descendant controls to this control's bounds.
     * Clips child quads (axis-aligned and rotated/convex) and lines; instanced MSDF glyphs remain axis-aligned.
     */
    void SetClip(bool clipChildren) noexcept;
    /**
     * Returns whether descendant controls are clipped to this control's bounds.
     */
    [[nodiscard]] bool GetClip() const noexcept;
    /**
     * Evaluates this control's current screen-space bounds (`Left`, `Top`, `Right`, `Bottom`).
     */
    [[nodiscard]] scfa::Rect2f GetBoundsRect();
    /**
     * Computes the intersected clip rectangle from all clipping ancestors.
     * Returns false when no ancestor clips this control.
     */
    [[nodiscard]] bool ComputeEffectiveClipRect(scfa::Rect2f& outClip);
    /**
     * Returns whether any live visible control currently enables child clipping.
     */
    [[nodiscard]] static bool HasAnyClippedControl() noexcept;
    /**
     * Builds Lua event payload and invokes `HandleEvent(self, event)` callback.
     */
    [[nodiscard]] virtual bool HandleEvent(const SMauiEventData& eventData);
    /**
     * Invokes script callback `OnFrame(deltaSeconds)` on this control object.
     */
    virtual void Frame(float deltaSeconds);
    /**
     * Routes one focus-acquire request through global MAUI focus ownership.
     */
    virtual void AcquireKeyboardFocus(bool blocksKeyDown);
    /**
     * Clears global keyboard focus when this control currently owns it.
     */
    virtual void AbandonKeyboardFocus();
    /**
     * Invokes `OnLoseKeyboardFocus` callback on this control script object.
     */
    virtual void LosingKeyboardFocus();
    /**
     * Invokes `OnKeyboardFocusChange` callback on this control script object.
     */
    virtual void OnKeyboardFocusChange();
    /**
     * Converts axis enum to lexical token and queries script-side
     * `IsScrollable(axisText)` callback.
     */
    [[nodiscard]] virtual bool IsScrollable(EMauiScrollAxis axis);
    /**
     * Calls script callback `GetScrollValues(axisLexical)` and returns `{minRange,maxRange,minVisible,maxVisible}`
     * numeric lanes when all four results are provided.
     */
    virtual SMauiScrollValues GetScrollValues(EMauiScrollAxis axis);
    /**
     * Invokes script callback `ScrollLines(axisText, amount)`.
     */
    virtual void ScrollLines(EMauiScrollAxis axis, float amount);
    /**
     * Invokes script callback `ScrollLines(axisText, amount)` for page-scroll
     * requests (binary callback name lane).
     */
    virtual void ScrollPages(EMauiScrollAxis axis, float amount);
    /**
     * Invokes script callback `ScrollSetTop(axisText, amount)`.
     */
    virtual void ScrollSetTop(EMauiScrollAxis axis, float amount);
    /**
     * Propagates minimized-state notifications to direct/indirect children.
     */
    virtual void OnMinimized(bool minimized);
    /**
     * Logs debug identity/state and resolved layout lazy-vars for this control.
     */
    virtual void Dump();

    /**
     * Unlinks each direct child from the intrusive child list and dispatches
     * virtual destroy on each child control.
     */
    void ClearChildren();

    /**
     * Refreshes per-control resolved depth values for this subtree, rebuilds the visible rendered-child lane when
     * invalidated or depth-changed, then sorts the lane by depth.
     */
    void Render();

    /**
     * Invokes `OnHide(self, hidden)` script callback and returns Lua bool
     * result when callback is present.
     */
    [[nodiscard]] bool OnHide(const bool& hidden);

    /**
     * Invokes `IsScrollable(self, axisText)` script callback and returns Lua
     * bool result when callback is present.
     */
    [[nodiscard]] bool GetIsScrollable(const char* axisLexical);

    /**
     * Dispatches one event to this control and then walks parent controls
     * until one handler returns true.
     */
    void PostEvent(const SMauiEventData& eventData);

    /**
     * Returns writable reference to the left-edge lazy-var lane.
     */
    [[nodiscard]] CScriptLazyVar_float& Left();

    /**
     * Updates frame-update-needed flag lane.
     */
    void SetNeedsFrameUpdate(bool needsFrameUpdate);

    /**
     * Marks this control and its parent chain as invalidated.
     */
    void Invalidate();

    /**
     * Reparents this control into a new parent-child intrusive list lane and
     * invalidates affected controls.
     */
    void SetParent(CMauiControl* newParent);

    /**
     * Returns the next control in depth-first order, constrained to one root
     * subtree.
     */
    [[nodiscard]] CMauiControl* DepthFirstSuccessor(CMauiControl* subtreeRoot);

    /**
     * Returns owning parent control lane.
     */
    [[nodiscard]] CMauiControl* GetParent() const;

    /**
     * Returns cached root-frame owner lane.
     */
    [[nodiscard]] CMauiFrame* GetRootFrame();

    /**
     * Returns current alpha lane used by control rendering.
     */
    [[nodiscard]] float GetAlpha();

    /**
     * Replaces the input ARGB alpha channel with this control's current alpha
     * lane while preserving RGB channels.
     */
    [[nodiscard]] std::uint32_t AdjustARGBAlpha(std::uint32_t color);

    /**
     * Updates integer render-pass lane.
     */
    void SetRenderPass(std::int32_t renderPass);

    /**
     * Added in our engine implementation: a new draw begins with this control, for one that changes often.
     */
    void SetDrawApart(bool apart) noexcept;

    /**
     * Returns integer render-pass lane.
     */
    [[nodiscard]] std::int32_t GetRenderPass();

    /**
     * Enables or disables the per-frame `OnRenderWorld(delta)` script callback, which a world view runs at the end of
     * its world-space overlay pass (`CUIWorldView::RenderWorldShapes`).
     */
    void SetCustomRender(bool enabled);

    /**
     * FAF community binary-patch addition (see `SetCustomRender`). Returns whether this control's custom per-frame
     * render callback is currently enabled.
     */
    [[nodiscard]] bool GetCustomRender() const;

    /**
     * Returns current frame-update-needed flag lane.
     */
    [[nodiscard]] bool NeedsFrameUpdate();

    /**
     * Calls one Lua function with this control and each direct child control.
     */
    void ApplyFunction(const LuaPlus::LuaObject& functionObject);

    /**
     * Returns one copied debug-name string from the control runtime lane.
     */
    [[nodiscard]] fa::string GetDebugName();

    /**
     * Copies one debug-name string into the control debug-name lane.
     */
    void SetDebugName(fa::string debugName);

    /**
     * Scans one control subtree and returns topmost depth-matching visible
     * control under `(x,y)`.
     */
    [[nodiscard]] static CMauiControl* GetTopmostControl(CMauiControl* root, float x, float y);

  public:
    /**
     * The TDatListItem<CMauiControl, void> base - this control's node in its
     * parent's `mChildrenList` - comes right after the CScriptObject, and the
     * control's own state follows it. The constructor builds these in this
     * order and the destructor tears them down in reverse, the list node last.
     */
    CMauiControl* mParent;
    TDatList<CMauiControl, void> mChildrenList;
    /**
     * Layout lazy vars, published to Lua as Left/Right/Top/Bottom/Width/Height/Depth.
     */
    CScriptLazyVar_float mLeftLV;
    CScriptLazyVar_float mRightLV;
    CScriptLazyVar_float mTopLV;
    CScriptLazyVar_float mBottomLV;
    CScriptLazyVar_float mWidthLV;
    CScriptLazyVar_float mHeightLV;
    CScriptLazyVar_float mDepthLV;
    /**
     * `mDepthLV`'s value, cached for depth sorting.
     */
    float mDepth;
    /**
     * Children in draw order, rebuilt when the control is invalidated.
     */
    fa::vector<CMauiControl*> mRenderedChildren;
    bool mInvalidated;
    bool mDisableHitTest;
    bool mIsHidden;
    bool mNeedsFrameUpdate;
    bool mInvisible;
    float mAlpha;
    std::uint32_t mVertexAlpha;
    std::int32_t mRenderPass;
    CMauiControl* mRootFrame;
    fa::string mDebugName;
    /**
     * Added in our engine implementation: this control's transitions (UiTransition.h), made on first use.
     */
    UiTransitionState* mTransitions = nullptr;
    /**
     * Added in our engine implementation: hidden, but drawn while a hide transition above it runs.
     */
    bool mLeaving = false;
    /**
     * Added in our engine implementation: clips descendant rendering and hit testing to this control's bounds.
     */
    bool mClipChildren = false;
    /**
     * Added in our engine implementation: showing the parent leaves it hidden when a script hid it (SetKeepsHidden).
     */
    bool mKeepsHidden = false;
    /**
     * Added in our engine implementation: what the last `Hide`, `Show` or `SetHidden` of a script asked for.
     */
    bool mHiddenByScript = false;
    /**
     * Added in our engine implementation: a new draw begins with this control (SetDrawApart).
     */
    bool mDrawApart = false;

    /**
     * Added in our engine implementation: the layout values in the order Layout() takes them.
     */
    enum LayoutField : int
    {
      kLayoutLeft = 0,
      kLayoutTop,
      kLayoutRight,
      kLayoutBottom,
      kLayoutWidth,
      kLayoutHeight,
      kLayoutDepth,
      kLayoutFields
    };
    /**
     * Added in our engine implementation: a layout value as its lazy var holds it, from this control's copy while
     * Lua has dirtied none of the seven since it was read (ui_LayoutCache).
     */
    [[nodiscard]] float Layout(
      const LayoutField field
    )
    {
      return ui_LayoutCache && mLayoutValid && !mLayoutObserverFailed ? mLayout[field] : LayoutRead(field);
    }
    /**
     * Added in our engine implementation: the copy of the seven layout values, the observer that marks it stale
     * (a lazy var reading all seven, whose OnDirty clears mLayoutValid), and whether the copy can be used.
     */
    float mLayout[kLayoutFields] = {};
    LuaPlus::LuaObject mLayoutObserver;
    bool mLayoutValid = false;
    bool mLayoutObserverFailed = false;
    /**
     * Reads left before the observer is tried again after it failed, and the wait after the next failure (doubling
     * to kLayoutRetryMax): a value Lua cannot work out stays so until Lua sets one, and each try raises a Lua error.
     */
    std::uint16_t mLayoutRetryIn = 0;
    std::uint16_t mLayoutRetryWait = 1;

    /**
     * Added in our engine implementation (ui_KeptBlocks, UiKeptBlocks.h): what this control draws changes. Called by
     * everything that sets a member DoRender reads, and when its layout changes; its block is drawn anew.
     */
    void LookChanged() noexcept
    {
      if (mWatched) {
        UI_WatchedChanged();
      }
      DrawingChanged();
    }

    /**
     * Added in our engine implementation: it is drawn differently this frame though its layout is the same.
     */
    void DrawingChanged() noexcept
    {
      mLookFrame = gUiKeptFrame;
      if (mKeptBlock != 0u) {
        UI_KeptBlockStale(mKeptBlock);
        mKeptBlock = 0u;
      }
    }

    /**
     * Added in our engine implementation: a transition acts on it this frame, which ends the block it lies in.
     */
    void EffectChanged() noexcept
    {
      DrawingChanged();
      if (mSpanBlock != 0u) {
        UI_KeptBlockStale(mSpanBlock);
        mSpanBlock = 0u;
      }
    }
    /**
     * The frame it last changed, and the block it is kept in (0: none).
     */
    std::uint32_t mLookFrame = 0;
    std::uint32_t mKeptBlock = 0;
    /**
     * Added in our engine implementation (ui_TransitionFast): the last UI_MarkTransitionSubtrees that found it under
     * a control with a transition.
     */
    std::uint32_t mEffectMark = 0;
    /**
     * Added in our engine implementation: the kept block a control that draws nothing lies in (0: none). A change of
     * its layout leaves that block alone; a transition starting on it ends it (EffectChanged).
     */
    std::uint32_t mSpanBlock = 0;
    /**
     * Added in our engine implementation (UiQuietFrames.h): ScfaUi_Edges reads it, so its changes are counted; and its
     * own OnFrame is called on such a change only.
     */
    bool mWatched = false;
    bool mFrameOnChange = false;

  private:
    [[nodiscard]] float LayoutRead(LayoutField field); // Layout when the copy can't be used yet
    [[nodiscard]] CScriptLazyVar_float& LayoutVar(LayoutField field);
    [[nodiscard]] bool WatchLayout();
  };

  /**
   * The text-entry control. Its second base is the dragger a click posts:
   * `IMauiDragger` (`DragMove`, `DragRelease`, `OnCurrentDraggerReplaced`).
   */
  class CMauiEdit : public CMauiControl, public IMauiDragger
  {
  public:
    /**
     * IMauiDragger slot 1. Extends the selection between the drag-start caret and the character nearest the current
     * mouse X, and moves the caret there.
     */
    void DragMove(const SMauiEventData* eventData) override;

    /**
     * IMauiDragger slot 3.
     *
     * Nothing: the edit is not deleted when another dragger takes over.
     */
    void OnCurrentDraggerReplaced() override;

    /**
     * Constructs one edit control from Lua object + parent lanes and initializes
     * default edit/font/caret state.
     */
    CMauiEdit(LuaPlus::LuaObject* luaObject, CMauiControl* parent);

    /**
     * Returns the cached reflection descriptor for `CMauiEdit`, resolved via
     * RTTI on first use.
     */
    [[nodiscard]] scfa::RType* GetClass() const override;

    /**
     * Packs `{this, GetClass()}` as a reflection reference handle.
     */
    scfa::RRef GetDerivedObjectRef() override;

    /**
     * Per-type cached reflection descriptor (lazy-initialized by GetClass).
     */
    static scfa::RType* sType;

    /**
     * Dispatches script `OnFrame(delta)` and updates the caret blink-phase
     * alpha lane from configured on/off alpha cycle parameters.
     */
    void Frame(float deltaSeconds) override;

    /**
     * Added in our engine implementation (issue #409): tells the main window where this box is, for an input method's
     * windows and a keyboard on the screen (platform::window::SetTextInputArea).
     */
    void PlaceTextInput(bool always);

    /**
     * Draws edit background, clipped text runs, selection highlight, drop
     * shadow, and caret geometry.
     */
    void DoRender(CD3DPrimBatcher* primBatcher, std::int32_t drawMask) override;

    /**
     * Routes mouse-button press/double-click lanes to click handling and
     * dispatches character events to edit-key processing.
     */
    [[nodiscard]] bool HandleEvent(const SMauiEventData& eventData) override;

    /**
     * Hides caret rendering and clears global keyboard focus when this edit
     * control currently owns it.
     */
    void AbandonKeyboardFocus() override;

    /**
     * Drops keyboard focus through the virtual abandon lane, then dispatches
     * `OnLoseKeyboardFocus` script callback.
     */
    void LosingKeyboardFocus() override;

    /**
     * Returns one copy of the current edit text lane.
     */
    [[nodiscard]] fa::string GetText();

    /**
     * Returns the currently selected UTF-8 substring from the edit text lane.
     */
    [[nodiscard]] fa::string GetSelection();

    /**
     * Applies one UTF-8 text lane (clamped by max chars), refreshes caret/clip
     * state, and emits `OnTextChanged` callback when reentrancy guard allows.
     */
    void SetText(const fa::string& text);

    /**
     * Clears current edit text/caret/selection lanes and emits
     * `OnTextChanged` when callback reentrancy guard allows.
     */
    void ClearText();

    /**
     * Updates caret position and adjusts clip-left/right window when the caret
     * crosses the visible text range.
     */
    void SetCaretPosition(int position);

    /**
     * Stores one max-char limit and truncates current edit text to that UTF-8
     * character count when needed.
     */
    void SetMaxChars(int newMaxChars);

    /**
     * Logs base CMauiControl state, then logs CMauiEdit-specific colors,
     * background visibility, max-char limit, and current text content.
     */
    void Dump() override;

    /**
     * Releases edit text/font ownership lanes, clears click-dragger intrusive
     * link nodes, and then tears down the `CMauiControl` base.
     */
    ~CMauiEdit() override;

  private:
    /**
     * Builds one Lua event payload and invokes `OnNonTextKeyPressed(key,event)`.
     */
    void NonTextKeyPressed(int keyCode, SMauiEventData* eventData);

    /**
     * Invokes `OnEnterPressed(self, text)` and returns the script bool result.
     */
    [[nodiscard]] bool EnterPressed();

    /**
     * Invokes `OnEscPressed(self, text)` and returns the script bool result.
     */
    [[nodiscard]] bool EscPressed();

    /**
     * Types one character over the current selection.
     */
    void InsertChar(char32_t character);

    /**
     * Deletes the current selection lane and inserts replacement UTF-8 text
     * (clamped against max-char limit) at the caret.
     */
    void ReplaceSelection(const fa::string& replacementText);

    /**
     * Deletes the current UTF-8 selection range, updates caret/clip lanes, and
     * emits `OnTextChanged` unless callback suppression is requested.
     */
    void DeleteSelection(bool suppressCallback);

    /**
     * Deletes either the selected range or one UTF-8 character at/left of the
     * caret, then refreshes clip state and emits `OnTextChanged`.
     */
    void DeleteCharAtCaret(bool deleteToRight);

    /**
     * Moves caret left by `amount` UTF-8 characters, clamped to start of text.
     */
    void MoveCaretLeft(int amount);

    /**
     * Extends or contracts current selection toward the left by `amount`
     * characters and updates caret/selection anchors accordingly.
     */
    void MoveSelectionLeft(int amount);

    /**
     * Extends or contracts current selection toward the right by `amount`
     * characters and updates caret/selection anchors accordingly.
     */
    void MoveSelectionRight(int amount);

    /**
     * Handles left-button click/double-click lanes by focusing the control,
     * posting dragger capture, and updating caret/word-selection lanes.
     */
    void HandleClickEvent(SMauiEventData* eventData);

    /**
     * Processes keyboard edit operations (caret movement, selection growth,
     * delete/backspace, clipboard shortcuts, and text/non-text key dispatch).
     */
    void HandleKeyEvent(SMauiEventData* eventData);

    /**
     * Computes release hit-testing against the clipped edit text and clears the
     * selection lane when the drag did not move away from its start position.
     */
    void DragRelease(const SMauiEventData* eventData) override;

    /**
     * Invokes script callback `OnTextChanged(self, newText, oldText)` when
     * present while holding the weak-object callback guard lane.
     */
    void TextChanged(const fa::string& newText, const fa::string& oldText);

  public:
    // ---------------------------------------------------------------------
    // This class used to declare no data members at all, so it inherited only
    // `CMauiControl`'s, and every access through the old `CMauiEdit` overlay -- which described
    // exactly this run -- wrote past the end of the heap block.
    //
    // Is the IMauiDragger base; the edit's own state follows.
    // ---------------------------------------------------------------------
    CD3DFont* mFont = nullptr;
    std::uint32_t mForegroundColor = 0;
    bool mBackgroundVisible = false;
    std::uint32_t mBackgroundColor = 0;
    std::uint32_t mHighlightForegroundColor = 0;
    std::uint32_t mHighlightBackgroundColor = 0;
    bool mDropShadow = false;
    bool mIsEnabled = false;
    fa::string mText{};
    std::int32_t mCaretPosition = 0;
    bool mCaretVisible = false;
    std::uint32_t mCaretColor = 0;
    std::uint32_t mCaretCycleCurrentAlpha = 0;
    float mCaretCycleSeconds = 0.0f;
    std::uint32_t mCaretCycleOnAlpha = 0;
    std::uint32_t mCaretCycleOffAlpha = 0;
    float mCaretCycleTime = 0.0f;
    std::int32_t mClipOffset = 0;
    std::int32_t mClipLength = 0;
    std::int32_t mSelectionStart = 0;
    std::int32_t mSelectionEnd = 0;
    std::int32_t mDragStart = 0;
    bool mTextChangeCallbackInProgress = false;
    std::int32_t mMaxChars = 0;
  };

  class CMauiFrame : public CMauiControl
  {
  public:
    /**
     * Constructs one frame root lane, initializes weak-self/deleted-control sentinel state, installs one wx
     * event-mapper owned by the frame, and marks this control as its own root-frame owner.
     */
    CMauiFrame(LuaPlus::LuaObject* luaObject, CMauiControl* parent);

    /**
     * Returns the cached reflection descriptor for `CMauiFrame`, resolved via
     * RTTI on first use.
     */
    [[nodiscard]] scfa::RType* GetClass() const override;

    /**
     * Packs `{this, GetClass()}` as a reflection reference handle.
     */
    scfa::RRef GetDerivedObjectRef() override;

    /**
     * Per-type cached reflection descriptor (lazy-initialized by GetClass).
     */
    static scfa::RType* sType;

    /**
     * Purges pending deleted controls, releases one frame-owned wx event mapper, unlinks the deleted-control sentinel,
     * and then tears down base control state.
     */
    ~CMauiFrame() override;

    /**
     * Deletes all controls queued in this frame's deleted-control intrusive
     * list and restores the list to empty-sentinel state.
     */
    void PurgeDeleted();

    /**
     * Imports `/lua/maui/frame.lua`, calls `Frame()`, converts the Lua return
     * payload to a `CMauiFrame*`, and returns it as shared ownership.
     */
    [[nodiscard]] static std::shared_ptr<CMauiFrame> Create(LuaPlus::LuaState* state);

    /**
     * Scans descendants and returns maximum control depth lane.
     */
    [[nodiscard]] float GetTopmostDepth();

    /**
     * Resets frame origin to `(0, 0)` and stores new width/height lazy-var
     * lanes from integer pixel bounds.
     */
    void SetBounds(float width, float height);

    /**
     * Logs base control debug state and this frame's event-handler lane id.
     */
    void Dump() override;

    /**
     * Walks this frame's flattened rendered-children lane and dispatches the virtual render call for every visible
     * child whose render-pass mask intersects the requested draw mask.
     */
    void RenderChildControls(CD3DPrimBatcher* primBatcher, std::int32_t drawMask);

    /**
     * Pins this frame via a weak-to-shared upgrade through `mSelfWeak`, walks each descendant control depth-first,
     * dispatches the per-control `Frame` virtual on every visible control that has `mNeedsFrameUpdate` set.
     */
    void Frame(float deltaSeconds) override;

    /**
     * Walks this frame subtree depth-first, hit-tests each control at `(x,y)`,
     * and dumps every control that is under the cursor.
     */
    static void DumpControlsUnder(CMauiFrame* frame, float x, float y);
    // ---------------------------------------------------------------------
    // This class used to declare no data members at all, so it inherited only
    // `CMauiControl`'s, and every access through the old `CMauiFrame` overlay -- which described
    // exactly this run -- wrote past the end of the heap block.
    // ---------------------------------------------------------------------
    std::weak_ptr<CMauiFrame> mSelfWeak;
    TDatList<CMauiControl, void> mDeletedControlList{};
    CMauiEventMapper* mEventHandler = nullptr;
    std::int32_t mTargetHead = -1;
    /**
     * Added in our engine implementation (UiFrameList.h): the controls under this frame that asked for frames.
     */
    UiFrameList<CMauiControl> mFrameList;
  };

  struct UiShapeLayer;     // moho/ui/UiShape.h
  struct UiPlot;           // moho/ui/UiShape.h
  struct MsdfRetained;     // moho/render/font/MsdfTextGpuRenderer.h
  struct MsdfRetainedText; // moho/render/font/MsdfTextGpuRenderer.h

  /**
   * Added in our engine implementation: controls that can't show aren't drawn (`ui_CoverCull`, CMauiFrame.cpp).
   */
  extern bool ui_CoverCull;

  class CMauiBitmap : public CMauiControl
  {
  public:
    /**
     * Constructs one bitmap control from Lua object + parent lanes and
     * initializes bitmap lazy-var/render state.
     */
    CMauiBitmap(LuaPlus::LuaObject* luaObject, CMauiControl* parent);

    /**
     * Returns the cached reflection descriptor for `CMauiBitmap`, resolved via
     * RTTI on first use.
     */
    [[nodiscard]] scfa::RType* GetClass() const override;

    /**
     * Packs `{this, GetClass()}` as a reflection reference handle.
     */
    scfa::RRef GetDerivedObjectRef() override;

    /**
     * Per-type cached reflection descriptor (lazy-initialized by GetClass).
     */
    static scfa::RType* sType;

    /**
     * Dispatches the bitmap `OnFrame` script callback and advances the active animation timer, wrapping to
     * `OnPatternEnd()` when the current frame duration elapses.
     */
    void Frame(float deltaSeconds) override;

    /**
     * Stops animated playback and dispatches `OnAnimationStopped` when active
     * multi-frame texture state is present.
     */
    void StopAnimationPlayback();

    /**
     * Runs base control bounds hit-test, then applies bitmap hit-mask or
     * per-pixel alpha hit-testing lanes when configured.
     */
    [[nodiscard]] bool HitTest(float x, float y) override;

    /**
     * Renders the current animation frame's texture batch over the control bounds, as a tiled quad when tiling is
     * enabled or a UV-clipped quad otherwise. No-op when no frames/textures are bound.
     */
    void DoRender(CD3DPrimBatcher* primBatcher, std::int32_t drawMask) override;

    /**
     * Copies texture-batch lanes from `sourceBitmap` into this bitmap and
     * refreshes bitmap width/height lazy-vars from frame `0`.
     */
    void ShareTextures(CMauiBitmap* sourceBitmap);

    /**
     * Appends one texture lane to this bitmap texture-batch list.
     */
    void SetTexture(const std::shared_ptr<CD3DBatchTexture>& texture);

    /**
     * Clamps requested frame index to available frame range and stores it.
     */
    std::int32_t SetFrame(std::int32_t frameIndex);

    /**
     * Rebuilds frame-pattern lanes from Lua-provided frame-order values.
     */
    void SetFramePattern(const fa::vector<std::int32_t>& framePattern);

    /**
     * Rebuilds frame-pattern lanes to play texture batches forward.
     */
    void SetForwardPattern();

    /**
     * Rebuilds frame-pattern lanes to play texture batches backward.
     */
    void SetBackwardPattern();

    /**
     * Rebuilds one ping-pong frame sequence that returns to frame `0`.
     */
    void SetPingPongPattern();

    /**
     * Rebuilds one loop-friendly ping-pong sequence that excludes endpoint
     * duplicates.
     */
    void SetLoopPingPongPattern();

    /**
     * Added in our engine implementation: queues `mShapeLayers` on the instanced pass; false when it can't.
     */
    bool DrawShapeLayers(CD3DPrimBatcher* primBatcher);
    /**
     * Added in our engine implementation: the layers and the plot queued over this rectangle.
     */
    bool QueueShapeLayers(CD3DPrimBatcher& batcher, float left, float top, float right, float bottom, float scale);
    /**
     * Added in our engine implementation: queues `mVecPicture` on the instanced pass; false when it can't.
     */
    bool DrawPicture(CD3DPrimBatcher* primBatcher);
    /**
     * Added in our engine implementation: true when the next draw is one opaque colour over all of the rectangle.
     */
    [[nodiscard]] bool CoversOpaquely(float left, float top, float right, float bottom);

  private:
    /**
     * Advances frame-pattern playback, handles loop/end behavior, and emits
     * `OnAnimationFinished`/`OnAnimationFrame` callbacks.
     */
    void OnPatternEnd();

  public:
    /**
     * Releases hit-mask/animation/lazy-var/runtime texture lanes before base
     * `CMauiControl` teardown.
     */
    ~CMauiBitmap() override;

    /**
     * Logs base CMauiControl state, then logs CMauiBitmap-specific texture batch count, current bitmap width/height, UV
     * rectangle, alpha hit-test flag, and animation playback state.
     */
    void Dump() override;

    // ---------------------------------------------------------------------
    // Bitmap state.
    // ---------------------------------------------------------------------
    fa::vector<std::shared_ptr<CD3DBatchTexture>> mTextureBatches;
    CScriptLazyVar_float mBitmapWidthLV{};
    CScriptLazyVar_float mBitmapHeightLV{};
    float mU0 = 0.0f;
    float mV0 = 0.0f;
    float mU1 = 0.0f;
    float mV1 = 0.0f;
    /**
     * Per-pixel hit mask, owned: the destructor deletes it before anything
     * else and `HitTest` reads it as a bit grid.
     */
    scfa::BitArray2D* mHitMask = nullptr;
    bool mUseAlphaHitTest = false;
    bool mIsTiled = false;
    float mFrameDurationSeconds = 0.0f;
    bool mIsPlaying = false;
    bool mDoLoop = false;
    std::int32_t mCurrentFrame = 0;
    float mCurrentFrameTimeSeconds = 0.0f;
    /**
     * The frame pattern, an ordinary `fa::vector`.
     */
    fa::vector<std::int32_t> mFrames;
    /**
     * Added in our engine implementation: vector layers drawn in place of the texture (`SetShapes`).
     */
    std::vector<UiShapeLayer> mShapeLayers;
    float mShapeScale = 1.0f;
    /**
     * Added in our engine implementation: a line graph or bars drawn as shapes (`SetPlot`, `SetBars`); empty or one.
     */
    std::vector<UiPlot> mPlots;
    /**
     * Added in our engine implementation: a picture of the vector pack drawn in place of the texture (`SetPicture`),
     * -1 for none, and its currentColor (ARGB).
     */
    std::int32_t mVecPicture = -1;
    std::uint32_t mVecColor = 0xffffffffu;
    float mVecStroke = 1.0f; // the picture's stroke widths times this
    /**
     * Added in our engine implementation: what the vector layers or picture queued last time, queued again while
     * the inputs that made it are the same; the serial moves on with every change of the layers or the plot.
     */
    std::shared_ptr<MsdfRetained> mRetained;
    std::uint32_t mRetainedInputs[12] = {};
    std::uint32_t mShapeSerial = 0u;
    /**
     * Added in our engine implementation: the shapes or plots changed, so what was drawn of them can't be reused.
     */
    void ShapesChanged() noexcept
    {
      ++mShapeSerial;
      LookChanged();
    }
  };

  class CMauiGroup : public CMauiControl
  {
  public:
    /**
     * Constructs one group control from Lua object + parent lanes.
     */
    CMauiGroup(LuaPlus::LuaObject* luaObject, CMauiControl* parent);

    /**
     * Returns the cached reflection descriptor for `CMauiGroup`, resolved via
     * RTTI on first use.
     */
    [[nodiscard]] scfa::RType* GetClass() const override;

    /**
     * Packs `{this, GetClass()}` as a reflection reference handle.
     */
    scfa::RRef GetDerivedObjectRef() override;

    /**
     * Per-type cached reflection descriptor (lazy-initialized by GetClass).
     */
    static scfa::RType* sType;

    /**
     * `CMauiGroup` adds no data members of its own, so the vtable-slot-2 scalar deleting destructor just tail-calls
     * `CMauiControl::~CMauiControl` then conditionally frees the object.
     */
    ~CMauiGroup() override = default;

    /**
     * No-op draw lane used by the group control vtable.
     */
    void DoRender(CD3DPrimBatcher* primBatcher, std::int32_t drawMask) override;
  };

  /**
   * One histogram data series ("column"): a packed colour (from
   * `SCR_DecodeColor`) and the series' values, an `fa::vector<float>`.
   */
  struct SHistogramColumn
  {
    std::uint32_t mColor = 0;
    fa::vector<float> mValues;
  };

  class CMauiHistogram : public CMauiControl
  {
  public:
    /**
     * Constructs one histogram control from Lua object + parent lanes and
     * initializes histogram graph/state defaults.
     */
    CMauiHistogram(LuaPlus::LuaObject* luaObject, CMauiControl* parent);

    /**
     * Returns the cached reflection descriptor for `CMauiHistogram`, resolved
     * via RTTI on first use.
     */
    [[nodiscard]] scfa::RType* GetClass() const override;

    /**
     * Packs `{this, GetClass()}` as a reflection reference handle.
     */
    scfa::RRef GetDerivedObjectRef() override;

    /**
     * Per-type cached reflection descriptor (lazy-initialized by GetClass).
     */
    static scfa::RType* sType;

    /**
     * Releases each histogram column's owned value buffer and the column array
     * itself, then resets the column-array lanes, before base teardown.
     */
    ~CMauiHistogram() override;

    /**
     * No-op histogram draw lane retained for vtable/override compatibility.
     */
    void DoRender(CD3DPrimBatcher* primBatcher, std::int32_t drawMask) override;

    /**
     * Logs base control debug state plus one histogram class banner line.
     */
    void Dump() override;

    // ---------------------------------------------------------------------
    // This class used to declare no data members at all, so it inherited only
    // `CMauiControl`'s, and every access through the old `CMauiHistogram` overlay -- which described exactly
    // this run -- wrote past the end of the heap block.
    // ---------------------------------------------------------------------
    std::int32_t mXIncrement = 0;
    std::int32_t mYIncrement = 0;
    /**
     * The data series.
     */
    fa::vector<SHistogramColumn> mColumns;
  };

  class CMauiItemList : public CMauiControl
  {
  public:
    /**
     * Constructs one item-list control from Lua object + parent lanes and
     * initializes default palette/selection/font state.
     */
    CMauiItemList(LuaPlus::LuaObject* luaObject, CMauiControl* parent);

    /**
     * Returns the cached reflection descriptor for `CMauiItemList`, resolved
     * via RTTI on first use.
     */
    [[nodiscard]] scfa::RType* GetClass() const override;

    /**
     * Packs `{this, GetClass()}` as a reflection reference handle.
     */
    scfa::RRef GetDerivedObjectRef() override;

    /**
     * Per-type cached reflection descriptor (lazy-initialized by GetClass).
     */
    static scfa::RType* sType;

    /**
     * Rebinds item-list font lane, falling back to default face/size when nil
     * is requested.
     */
    void SetFont(CD3DFont* font);

    /**
     * Draws the list background quad, then optional mouse-over and selection highlight row quads, then renders each
     * visible item string with the resolved (normal / highlight / selected) foreground color.
     */
    void DoRender(CD3DPrimBatcher* primBatcher, std::int32_t drawMask) override;

    /**
     * Computes one visible-row count from current control/font metrics and
     * clamps scroll-position lane against available item count.
     */
    [[nodiscard]] std::int32_t LinesVisible();

    /**
     * Scrolls to the bottommost list row by setting top-scroll to current
     * item count.
     */
    void ScrollToBottom();

    /**
     * Scrolls the item list so `index` is visible inside the current viewport.
     */
    void ShowItem(std::int32_t index);

    /**
     * Returns whether visible-row capacity is smaller than item count.
     */
    [[nodiscard]] bool NeedsScrollBar();

    /**
     * Returns item-list scroll extents and visible range for current
     * top-scroll lane.
     */
    [[nodiscard]] SMauiScrollValues GetScrollValues(EMauiScrollAxis axis) override;

    /**
     * Applies page-scroll delta from visible-row count and clamps top-scroll
     * lane to valid item-list bounds.
     */
    void ScrollPages(EMauiScrollAxis axis, float amount) override;

    /**
     * Applies line-scroll delta and clamps top-scroll lane to valid
     * item-list bounds.
     */
    void ScrollLines(EMauiScrollAxis axis, float amount) override;

    /**
     * Sets top-scroll lane from one absolute row index and clamps it to valid
     * item-list bounds.
     */
    void ScrollSetTop(EMauiScrollAxis axis, float amount) override;

    /**
     * Adds one string lane to the item-list payload.
     */
    void AddItem(fa::string text);

    /**
     * Replaces one existing item string lane by index and throws when index is
     * out of range.
     */
    void ModifyItem(std::uint32_t index, fa::string text);

    /**
     * Removes one item lane by index and adjusts current selection to preserve
     * post-delete selection semantics.
     */
    void DeleteItem(std::int32_t index);

    /**
     * The row at a height of the screen, or `-1` (ListRows.h).
     */
    [[nodiscard]] std::int32_t GetItem(float yCoordinate);

    /**
     * Added in our engine implementation (issue #1413): tells the scripts of every list whose row under the mouse has
     * changed which one it is now.
     */
    static void TellRowsUnderMouse();

    /**
     * Logs item-list palette lanes and current-selection text state.
     */
    void Dump() override;

    /**
     * Routes mouse motion/exit/click/wheel and navigation key events into list row-selection updates and emits matching
     * `OnMouseoverItem` / `OnClick` / `OnDoubleClick` / `OnKeySelect` script callbacks.
     */
    [[nodiscard]] bool HandleEvent(const SMauiEventData& eventData) override;

    /**
     * Releases list-item string storage and one intrusive font reference, then
     * continues base `CMauiControl` teardown.
     */
    ~CMauiItemList() override;
    // ---------------------------------------------------------------------
    // This class used to declare no data members at all, so it inherited only
    // `CMauiControl`'s, and every access through the old `CMauiItemList` overlay -- which described exactly
    // this run -- wrote past the end of the heap block.
    // ---------------------------------------------------------------------
    CD3DFont* mFont = nullptr;
    std::uint32_t mForegroundColor = 0;
    std::uint32_t mBackgroundColor = 0;
    std::uint32_t mSelectedForegroundColor = 0;
    std::uint32_t mSelectedBackgroundColor = 0;
    std::uint32_t mHighlightForegroundColor = 0;
    std::uint32_t mHighlightBackgroundColor = 0;
    fa::vector<fa::string> mItems;
    std::int32_t mCurSelection = -1;
    bool mShowSelection = false;
    bool mShowMouseoverItem = false;
    /**
     * Changed in our engine implementation (issue #1413): the rows' measures lie beside the place of the mouse, and
     * the row under it is found from them for each picture.
     */
    ListRows mRows;
    float mMouseY = 0.0f;         ///< where the mouse was last, while mMouseOver
    std::int32_t mHoverItem = -1; ///< the row under the mouse, as drawn
    std::int32_t mToldItem = -1;  ///< the row the script heard of last
    bool mMouseOver = false;
    bool mWaitsToTell = false; ///< in the queue of TellRowsUnderMouse

    /**
     * The mouse is over the list, at the event's place.
     */
    void NoteMouse(const SMauiEventData& eventData) noexcept;

    /**
     * Finds the row under the mouse, for a picture or a move, and queues the list for TellRowsUnderMouse when its
     * script doesn't know it.
     */
    void FollowMouse();

  private:
    [[nodiscard]] std::int32_t RowUnderMouse();
    /**
     * Tells the script the row under the mouse when it doesn't know it. The script may destroy the list.
     */
    void TellRow();
  };

  class CMauiMesh : public CMauiControl
  {
  public:
    /**
     * Constructs one mesh control from Lua object + parent lanes and initializes
     * mesh render/runtime state defaults.
     */
    CMauiMesh(LuaPlus::LuaObject* luaObject, CMauiControl* parent);

    /**
     * Keeps the thumbnail sheet the size of the control: creates it on the first frame, and releases and recreates it
     * (marking the thumbnail dirty) when the control's width or height no longer match.
     */
    void Frame(float deltaSeconds) override;

    /**
     * Replaces the active mesh blueprint lane from a Lua-supplied path.
     */
    void SetMesh(const char* meshBlueprintName);

    /**
     * Binds current mesh texture lane and draws one fullscreen quad over this
     * control rectangle with fixed UV mapping.
     */
    void DoRender(CD3DPrimBatcher* primBatcher, std::int32_t drawMask) override;

    /**
     * No-op dump lane retained for vtable/override compatibility.
     */
    void Dump() override;

    /**
     * Stores a new mesh orientation and marks the thumbnail dirty. Inlined into
     * its only caller, `cfunc_CMauiMeshSetOrientationL`.
     */
    void SetOrientation(const moho::math::Quaternionf& orientation);

    /**
     * Returns the cached reflection descriptor for the CMauiMesh type, looked up by RTTI on first use (overrides the
     * base CMauiControl accessor with the mesh-specific type cache).
     */
    [[nodiscard]] scfa::RType* GetClass() const override;

    /**
     * Packs {this, GetClass()} into a reflection reference handle.
     */
    [[nodiscard]] scfa::RRef GetDerivedObjectRef() override;

    /**
     * Per-type cached reflection descriptor (lazy-initialized by GetClass).
     */
    static scfa::RType* sType;

    /**
     * Releases the mesh preview texture shared-pointer lane and continues
     * base `CMauiControl` teardown.
     */
    ~CMauiMesh() override;

  private:
    /**
     * Locks the thumbnail sheet, zeroes `GetTextureSizeInBytes()` bytes of it
     * and unlocks it, so a new thumbnail starts from a transparent sheet.
     */
    void ClearThumbnailSheet();

  public:
    /**
     * Dynamic sheet the thumbnail renderer draws the mesh into and `DoRender`
     * shows; created by `ID3DDeviceResources::NewDynamicTextureSheet`.
     */
    std::shared_ptr<ID3DTextureSheet> mThumbnailSheet;
    /**
     * Set by `SetMesh`, `SetOrientation` and a sheet resize; `Frame` renders
     * and clears it.
     */
    bool mThumbnailDirty = false;
    RMeshBlueprint* mMeshBlueprint = nullptr;
    moho::math::Quaternionf mOrientation{};
    /**
     * `REN_RequestThumbnail`'s color argument; the constructor sets
     * 0xFFFFFFFF and nothing writes it afterwards.
     */
    std::uint32_t mThumbnailColor = 0;
  };

  class CMauiMovie : public CMauiControl
  {
  public:
    /**
     * Constructs one movie control from Lua object + parent lanes and
     * initializes movie playback/runtime fields.
     */
    CMauiMovie(LuaPlus::LuaObject* luaObject, CMauiControl* parent);

    /**
     * Returns the cached reflection descriptor for `CMauiMovie`, resolved via
     * RTTI on first use.
     */
    [[nodiscard]] scfa::RType* GetClass() const override;

    /**
     * Packs `{this, GetClass()}` as a reflection reference handle.
     */
    scfa::RRef GetDerivedObjectRef() override;

    /**
     * Per-type cached reflection descriptor (lazy-initialized by GetClass).
     */
    static scfa::RType* sType;

    /**
     * Loads/attaches one movie resource and reports success.
     */
    [[nodiscard]] bool LoadFile(const char* filename);

    /**
     * Advances movie playback state for one frame tick and dispatches
     * `OnFrame`/`OnStopped`/`OnFinished`/`OnSubtitle` script callbacks.
     */
    void Frame(float deltaSeconds) override;

    /**
     * Draws current movie texture over control bounds while playback is active.
     */
    void DoRender(CD3DPrimBatcher* primBatcher, std::int32_t drawMask) override;

    /**
     * Stops active movie playback while minimized and resumes playback when the
     * control is restored from minimized state.
     */
    void OnMinimized(bool minimized) override;

    /**
     * Updates movie looping state used by playback runtime.
     */
    void Loop(bool shouldLoop);

    /**
     * Starts movie playback when an internal movie resource is attached.
     */
    void Play();

    /**
     * Stops movie playback when an internal movie resource is attached.
     */
    void Stop();

    /**
     * Returns whether an internal movie resource is attached and loaded.
     */
    [[nodiscard]] bool IsLoaded() const;

    /**
     * Returns frame count from the attached movie resource.
     */
    [[nodiscard]] std::int32_t GetNumFrames() const;

    /**
     * Returns playback frame rate from the attached movie resource.
     */
    [[nodiscard]] float GetFrameRate() const;

    /**
     * Logs this movie label and current playback state (`true`/`false`).
     */
    void Dump() override;

    /**
     * Tears down one movie control in-place: destroys the two lazy-var lanes (`mMovieHeightLV`, `mMovieWidthLV`),
     * releases the subtitle-cache string storage.
     */
    ~CMauiMovie() override;

  public:
    // ---------------------------------------------------------------------
    // This class used to declare no data members at all, so it inherited only
    // `CMauiControl`'s, and every access through the old `CMauiMovie` overlay -- which describes
    // exactly this run -- wrote past the end of the block.
    // ---------------------------------------------------------------------
    CMovie* mMovie = nullptr;
    bool mIsPlaying = false;
    bool mDoLoop = false;
    bool mIsStopped = false;
    bool mIsMinimized = false;
    fa::string mSubtitleCache{};
    CScriptLazyVar_float mMovieWidthLV{};
    CScriptLazyVar_float mMovieHeightLV{};
  };

  class CMauiScrollbar : public CMauiControl, public IMauiDragger
  {
  public:
    /**
     * Constructs one scrollbar control from Lua object + parent lanes and
     * initializes scrollbar runtime state defaults.
     */
    CMauiScrollbar(LuaPlus::LuaObject* luaObject, CMauiControl* parent, EMauiScrollAxis axis);

    /**
     * Returns the cached reflection descriptor for `CMauiScrollbar`, resolved
     * via RTTI on first use.
     */
    [[nodiscard]] scfa::RType* GetClass() const override;

    /**
     * Packs `{this, GetClass()}` as a reflection reference handle.
     */
    scfa::RRef GetDerivedObjectRef() override;

    /**
     * Per-type cached reflection descriptor (lazy-initialized by GetClass).
     */
    static scfa::RType* sType;

    /**
     * Replaces any non-null scrollbar texture lanes (background, thumb-middle,
     * thumb-top, thumb-bottom).
     */
    void SetTextures(
      const std::shared_ptr<CD3DBatchTexture>& background,
      const std::shared_ptr<CD3DBatchTexture>& thumbMiddle,
      const std::shared_ptr<CD3DBatchTexture>& thumbTop,
      const std::shared_ptr<CD3DBatchTexture>& thumbBottom
    );

    /**
     * Draws the scrollbar background and textured thumb from the attached
     * scrollable control range.
     */
    void DoRender(CD3DPrimBatcher* primBatcher, std::int32_t drawMask) override;

    /**
     * Handles mouse press/wheel lanes for page-scroll and drag-capture against
     * the bound scrollable control.
     */
    [[nodiscard]] bool HandleEvent(const SMauiEventData& eventData) override;

    /**
     * Converts drag delta in screen space into scroll-range movement and
     * updates the scrollable top value.
     */
    void DragMove(const SMauiEventData* eventData) override;

    /**
     * No-op release hook for scrollbar dragger lane.
     */
    void DragRelease(const SMauiEventData* eventData) override;

    /**
     * No-op cancel/replace hook for scrollbar dragger lane.
     */
    void OnCurrentDraggerReplaced() override;

    /**
     * Tears down one scrollbar control in-place in reverse construction order: releases the four `CD3DBatchTexture`
     * shared-pointer lanes (background, thumb-middle, thumb-bottom, thumb-top).
     */
    ~CMauiScrollbar() override;

  public:
    // ---------------------------------------------------------------------
    // These members used to be reached through a `CMauiScrollbar` overlay on a
    // class that ended before them, so every access wrote past the end of the
    // block.
    // --------------------------------------------------------------------- The
    // control this scrollbar scrolls (`SetScrollable`).
    WeakPtr<CMauiControl> mScrollable;
    std::shared_ptr<CD3DBatchTexture> mThumbTop{};
    std::shared_ptr<CD3DBatchTexture> mThumbBottom{};
    std::shared_ptr<CD3DBatchTexture> mThumbMiddle{};
    std::shared_ptr<CD3DBatchTexture> mBackground{};
    float mDragStart = 0.0f;
    float mTopAtDragStart = 0.0f;
    EMauiScrollAxis mAxis{};
  };

  class CMauiText : public CMauiControl
  {
  public:
    /**
     * Constructs one text control from Lua object + parent lanes and initializes
     * text/font rendering state defaults.
     */
    CMauiText(LuaPlus::LuaObject* luaObject, CMauiControl* parent);

    /**
     * Returns the cached reflection descriptor for `CMauiText`, resolved via
     * RTTI on first use.
     */
    [[nodiscard]] scfa::RType* GetClass() const override;

    /**
     * Packs `{this, GetClass()}` as a reflection reference handle.
     */
    scfa::RRef GetDerivedObjectRef() override;

    /**
     * Per-type cached reflection descriptor (lazy-initialized by GetClass).
     */
    static scfa::RType* sType;

    /**
     * Rebinds text font lane and refreshes cached text/font metric lazy-vars.
     */
    void SetNewFont(CD3DFont* font);

    /**
     * Stores one new text lane and refreshes cached text-advance width when a
     * font is bound.
     */
    void SetText(const char* text);

    /**
     * Logs this text control label, ARGB color lane, and current text payload.
     */
    void Dump() override;

    /**
     * Renders this control's text along screen axes: computes the horizontal origin (optionally centered and
     * back-shifted by half the measured advance) and the baseline Y (optionally vertically centered).
     */
    void DoRender(CD3DPrimBatcher* primBatcher, std::int32_t drawMask) override;

    /**
     * Destroys the four text/font lazy-var LuaObject lanes, tidies the cached text string, releases the intrusive font
     * reference, and chains into the base CMauiControl teardown.
     */
    ~CMauiText() override;
    // ---------------------------------------------------------------------
    // This class used to declare no data members at all, so it inherited only
    // `CMauiControl`'s, and every access through the old `CMauiText` overlay -- which described
    // exactly this run -- wrote past the end of the heap block.
    // ---------------------------------------------------------------------
    CD3DFont* mFont = nullptr;
    fa::string mText{};
    std::uint32_t mColor = 0;
    bool mDropShadow = false;
    bool mClipToWidth = false;
    bool mCenteredHorizontally = false;
    bool mCenteredVertically = false;
    CScriptLazyVar_float mTextAdvanceLV{};
    CScriptLazyVar_float mFontAscentLV{};
    CScriptLazyVar_float mFontDescentLV{};
    CScriptLazyVar_float mFontExternalLeadingLV{};
    /**
     * Added in our engine implementation: the drop shadow's and the text's glyph quads as last drawn
     * (CD3DFont::RenderRetained).
     */
    std::shared_ptr<MsdfRetainedText> mRetainedShadow;
    std::shared_ptr<MsdfRetainedText> mRetainedText;
  };

  class CMauiBorder : public CMauiControl
  {
  public:
    static scfa::RType* sType;

    /**
     * Constructs one border control from Lua object + parent lanes and
     * initializes border texture/lazy-var state.
     */
    CMauiBorder(LuaPlus::LuaObject* luaObject, CMauiControl* parent);

    /**
     * Releases border lazy-var/object texture lanes before base
     * `CMauiControl` teardown.
     */
    ~CMauiBorder() override;

    /**
     * Returns cached reflection descriptor for `CMauiBorder`.
     */
    [[nodiscard]] static scfa::RType* StaticGetClass();

    /**
     * Returns cached reflection descriptor for this `CMauiBorder` instance.
     */
    [[nodiscard]] scfa::RType* GetClass() const override;

    /**
     * Packs `{this, GetClass()}` as a reflection reference handle.
     */
    [[nodiscard]] scfa::RRef GetDerivedObjectRef() override;

    /**
     * Replaces any non-null border texture lanes and updates border width/height
     * lazy-vars from the vertical and horizontal texture dimensions.
     */
    void SetTextures(
      const std::shared_ptr<CD3DBatchTexture>& vert,
      const std::shared_ptr<CD3DBatchTexture>& horz,
      const std::shared_ptr<CD3DBatchTexture>& ul,
      const std::shared_ptr<CD3DBatchTexture>& ur,
      const std::shared_ptr<CD3DBatchTexture>& ll,
      const std::shared_ptr<CD3DBatchTexture>& lr
    );

    /**
     * Logs this border label and current border width/height lazy-var values.
     */
    void Dump() override;

    /**
     * Draws textured border corners plus optional horizontal/vertical body strips
     * from lazy-var geometry lanes.
     */
    void DoRender(CD3DPrimBatcher* primBatcher, std::int32_t drawMask) override;
    // ---------------------------------------------------------------------
    // This class used to declare no data members at all, so it inherited only
    // `CMauiControl`'s, and every access through the old `CMauiBorder` overlay -- which described
    // exactly this run -- wrote past the end of the heap block.
    // ---------------------------------------------------------------------
    std::shared_ptr<CD3DBatchTexture> mTex1;
    std::shared_ptr<CD3DBatchTexture> mTexHorz;
    std::shared_ptr<CD3DBatchTexture> mTexUL;
    std::shared_ptr<CD3DBatchTexture> mTexUR;
    std::shared_ptr<CD3DBatchTexture> mTexLL;
    std::shared_ptr<CD3DBatchTexture> mTexLR;
    CScriptLazyVar_float mBorderWidthLV;
    CScriptLazyVar_float mBorderHeightLV;
  };

  class CUIMapPreview : public CMauiControl
  {
  public:
    /**
     * Constructs one map-preview control from Lua object + parent lanes and
     * initializes preview texture state.
     */
    CUIMapPreview(LuaPlus::LuaObject* luaObject, CMauiControl* parent);

    /**
     * Returns the cached reflection descriptor for `CUIMapPreview`, resolved
     * via RTTI on first use.
     */
    [[nodiscard]] scfa::RType* GetClass() const override;

    /**
     * Packs `{this, GetClass()}` as a reflection reference handle.
     */
    scfa::RRef GetDerivedObjectRef() override;

    /**
     * Per-type cached reflection descriptor (lazy-initialized by GetClass).
     */
    static scfa::RType* sType;

    /**
     * Releases the preview texture lane before the inherited control teardown
     * continues through `CMauiControl`.
     */
    ~CUIMapPreview() override;

    /**
     * Mirrors the deleting-destructor thunk lane for map-preview controls and
     * optionally frees the storage block.
     */
    static CUIMapPreview* DeleteWithFlag(CUIMapPreview* object, std::uint8_t deleteFlags) noexcept;

    /**
     * Clears existing preview texture ownership and loads one UI texture by
     * path through D3D device resources.
     */
    [[nodiscard]] bool SetTexture(const char* texturePath);

    /**
     * Clears existing preview texture ownership and loads preview texture from
     * map preview chunk metadata.
     */
    [[nodiscard]] bool SetTextureFromMap(const char* mapPath);

    /**
     * Releases any currently bound map-preview texture ownership.
     */
    void ClearTexture();

    /**
     * Renders the bound preview texture as an aspect-fit (letterbox/pillarbox) white-tinted textured quad centered
     * inside the control bounds. No-op when no texture is bound.
     */
    void DoRender(CD3DPrimBatcher* primBatcher, std::int32_t drawMask) override;

  public:
    // ---------------------------------------------------------------------
    // This class used to declare no data members at all, so it inherited only
    // `CMauiControl`'s, and every access through the old `CUIMapPreview`
    // overlay wrote past the end of the block. This one draws on the loading
    // screen, which is where it showed up.
    // ---------------------------------------------------------------------
    std::shared_ptr<ID3DTextureSheet> mTexture;

    // Added in our engine implementation: a map's stored picture has 256 pixels a side. Shown larger, a sharp one is
    // made by other threads (MapPictureWork.h) and takes its place when it is ready.
    /**
     * Asks for the sharp picture that fits `covered` pixels of the display, or takes the one there is.
     */
    void ChooseSharpPicture(int stored, float covered);
    /**
     * Shows the sharp picture asked for once it is ready.
     */
    void TakeSharpPicture();
    /**
     * Back to the stored picture.
     */
    void DropSharpPicture();

  private:
    std::string mMapPath;
    std::string mMapKey;         // PreviewKey; empty for a picture that isn't a map's
    int mSharpSide = 0;          // the side chosen last, 0 for the stored picture
    bool mAskOnceLoaded = false; // a game is loading, and a sharp picture would fit
    std::shared_ptr<ID3DTextureSheet> mSharp;
    std::shared_ptr<mappicture::Order> mOrder;
  };

  /**
   * Draws one unit footprint skirt outline: takes the blueprint's skirt rect around `position`, lifts it to whichever
   * is highest of the requested Y, the terrain elevation + 0.1 and the map's water plane.
   */
  void DrawUnitSkirt(
    const CHeightField* heightField,
    const RUnitBlueprint* blueprint,
    const GeomCamera3& camera,
    const moho::math::Vector3f& position,
    CWldSession* session,
    CD3DPrimBatcher* batcher,
    std::uint32_t color
  );

  /**
   * Draws a translucent magenta footprint skirt for every mobile-build order currently queued in the session's command
   * manager, so a shift-queued build chain shows where each structure will land.
   */
  void DrawAllUnitSkirts(CD3DPrimBatcher* batcher, CWldSession* session, const GeomCamera3& camera);

  /**
   * The 3D world view: the control the game renders the world into.
   *
   * Two bases, with nothing between them: `CMauiControl` and `IRenderWorldView`.
   * The primary table overrides four of `CMauiControl`'s methods - `DoRender`,
   * `SetHidden`, `HandleEvent` and `Frame` - plus the reflection pair and the
   * deleting destructor. The second overrides every `IRenderWorldView` method
   * but one.
   */
  class CUIWorldView : public CMauiControl, public IRenderWorldView
  {
  public:
    static scfa::RType* sType;

    /**
     * Returns the cached reflection type for `CUIWorldView`, resolving it via
     * RTTI on first use.
     */
    [[nodiscard]] static scfa::RType* StaticGetClass();

    /**
     * Constructs a world-view control in place: `CMauiControl` base, the render and command-mode lanes, the camera
     * (promoted to world camera or minimap when asked), registration of the render-world-view with the global viewport.
     */
    CUIWorldView(
      LuaPlus::LuaObject* luaObject,
      CMauiControl* parent,
      const char* cameraName,
      int depth,
      bool isMiniMap,
      const char* cameraTrack
    );

    /**
     * Cancels any active dragger, unregisters the render-world-view from the global viewport, unlinks the weak sentinel
     * that tracks this view, then releases the camera-track name, build-drag sub-object, command-graph reference.
     */
    ~CUIWorldView() override;

    [[nodiscard]] scfa::RType* GetClass() const override;

    [[nodiscard]] scfa::RRef GetDerivedObjectRef() override;

    /**
     * Refreshes the world-view viewport bounds from the layout lazy-vars when
     * drawing world content, otherwise dispatches the overlay draw callback.
     */
    void DoRender(CD3DPrimBatcher* primBatcher, std::int32_t drawMask) override;

    /**
     * Forwards the hidden state to the base and then removes (hiding) or adds
     * (showing) the render-world-view in the global viewport.
     */
    void SetHidden(bool hidden) override;

    /**
     * The world view's whole pointer-input front end. Tracks cursor enter/exit (dropping any in-progress camera
     * rotation and mid-mouse scrub on the way out), refreshes hover selection.
     */
    [[nodiscard]] bool HandleEvent(const SMauiEventData& eventData) override;

    /**
     * Rebuilds the world-view's hover/cursor state for one frame: raycasts the mouse through the terrain to get the
     * world hit point and, whenever the raycast lands on the terrain.
     */
    void UpdateSelection(const moho::math::Vector2f& mouseScreenPos);

    /**
     * The world view's per-frame update hook. Processes any active mid-mouse scrub, then - while the cursor is inside
     * this view and not scrubbing - refreshes hover selection and fires the `OnUpdateCursor` script hook.
     */
    void Frame(float deltaSeconds) override;

    /**
     * Draws every world-space overlay this view owns for one frame: resource icons, strategic icons, projectile icons
     * and arcs, mesh previews, command splats and the economy overlay, then the command graph.
     */
    void Render(CD3DPrimBatcher* batcher, int gameTick, float tickFraction, float frameSeconds) override;

    /**
     * With custom rendering on, runs the script's `OnRenderWorld(self, delta)` with the UI_DrawRect / UI_DrawCircle /
     * UI_DrawLine functions drawing into `batcher` in this view's world space.
     */
    void RenderWorldShapes(CD3DPrimBatcher* batcher);

    /**
     * Per-frame pre-render hook: refreshes the build-drag ghost placement for
     * this view. Minimap views skip it.
     */
    void Func1() override;

    /**
     * With SHIFT held on a non-minimap view, draws the queued-order graph plus the footprint skirts of every pending
     * mobile-build order; otherwise drops the cached graph handle. Always draws the local build-drag graph.
     */
    void RenderCommandGraph(CD3DPrimBatcher* batcher, int gameTick, float tickFraction, float frameSeconds) override;

    [[nodiscard]] CameraImpl* GetCamera() override;

    [[nodiscard]] GeomCamera3* GetCameraView() override;

    [[nodiscard]] moho::math::Vector3f* GetCameraOffset() override;

    [[nodiscard]] float CameraGetTargetZoom() override;

    [[nodiscard]] float GetMaxZoom() override;

    [[nodiscard]] float CameraGetZoom() override;

    [[nodiscard]] bool IsMiniMap() override;

    /**
     * Stores the orthographic toggle and mirrors it to the camera: going
     * orthographic disables camera shake, leaving it re-enables shake.
     */
    void SetOrthographic(bool orthographicEnabled) override;

    [[nodiscard]] bool CanShake() override;

  public:
    /**
     * The camera this view renders through, owned. The constructor seats it
     * with `reset` (then delete the old one through its scalar deleting
     * destructor), and member destruction deletes it last.
     */
    std::unique_ptr<CameraImpl> mCamera;
    /**
     * The viewport rect `DoRender` last pushed to the camera: left/top and then
     * the Width/Height lazy vars.
     */
    float mCachedViewLeft = -1.0f;
    float mCachedViewTop = -1.0f;
    float mCachedViewWidth = -1.0f;
    float mCachedViewHeight = -1.0f;
    bool mOrthographic = false;
    bool mIsMiniMap;
    bool mEnableResourceRendering = true;
    std::int32_t mInputLocks = 0;
    std::int32_t mWorldViewDepth;
    std::int32_t mState = 0;
    /**
     * Event type of the last right-button action this view processed, stored
     * and tested `== MET_ButtonDClick` so the release path can tell a
     * double-click order from a single-click one.
     */
    EMauiEventType mLastRightButtonEvent = MET_Unknown;
    CommandModeData mLeftMouseCommand;
    CommandModeData mCommandData;
    CWldSession* mWldSession;
    /**
     * This view's hold on the session's command graph while Shift shows it:
     * `RenderCommandGraph` takes it and lets go when Shift comes up. The
     * session keeps only a weak reference, so this is what keeps the graph,
     * and the ghost meshes hanging off it, alive.
     */
    std::shared_ptr<UICommandGraph> mComGraph;
    CBuildDragPreview mBuildDrag;
    bool mConvertToPatrolCursor = false;
    /**
     * Set on MET_MouseEnter and cleared on MET_MouseExit by `HandleEvent`: the
     * cursor is inside this view.
     */
    bool mCursorInside = false;
    /**
     * Space-drag camera rotation in progress. Raised on the first rotating
     * motion frame and dropped when the drag ends or the pointer leaves.
     * `Render` reads it to suppress the resource-splat pass.
     */
    bool mCameraRotationActive = false;
    /**
     * Cursor position the last rotation frame sampled, so the next frame can
     * hand `CameraSpin` a delta.
     */
    moho::math::Vector2f mLastCursorScreenPos;
    fa::string mCameraTrack;
    /**
     * The selection dragger this view has posted and draws each frame
     * (`ISelectionDragger::Render`, from `DoRender`). A weak link, so it
     * clears itself when the dragger deletes itself on release.
     */
    WeakPtr<ISelectionDragger> mSelectionDragger;
    bool mHighlightEnabled = true;
    bool mIconsVisible = true;
    bool mGlobalCameraCommands = false;
    /**
     * Added in our engine implementation: orders go to the ground, whatever unit is under the cursor.
     */
    bool mIgnoreUnits = false;
  };

  /**
   * The control that owns keyboard focus. A weak link, so a control that is
   * destroyed while focused simply drops out of it.
   */
  extern WeakPtr<CMauiControl> Maui_CurrentFocusControl;
  extern bool Maui_ControlHasFocus;

  /**
   * Updates global focus-owner intrusive link and notifies previous owner.
   */
  void MAUI_SetKeyboardFocus(CMauiControl* control, bool blocksKeyDown);

  /**
   * Added in our engine implementation (the Android client): tells the main window whether an edit box has the keyboard
   * (platform::window::SetTyping; a click on a box says more, CMauiEdit::HandleClickEvent).
   */
  void MAUI_UpdateTyping(bool focusMoved);

  /**
   * Returns current key-down state for one Maui key code when the GAL window
   * is foreground and keyboard focus does not block global key polling.
   */
  [[nodiscard]] bool MAUI_KeyIsDown(EMauiKeyCode keyCode);

  /**
   * Imports `/lua/ui/uimain.lua`, resolves `SetupUI`, and executes the entry
   * callback against the active UI Lua state.
   */
  [[nodiscard]] bool MAUI_StartMainScript();

  /**
   * Imports `/lua/ui/uimain.lua`, resolves `ToggleConsole`, and executes the
   * callback against the active UI Lua state.
   */
  void MAUI_ToggleConsole();

  /**
   * Commits pending cursor texture/visibility state to the D3D device when
   * the cursor default/show flags have changed.
   */
  void MAUI_UpdateCursor(CMauiCursor* cursor);

  /**
   * Unwraps raw Lua callback context and forwards to `cfunc__c_CreateCursorL`.
   */
  int cfunc__c_CreateCursor(lua_State* luaContext);

  /**
   * Publishes global Lua binder metadata for `_c_CreateCursor` into the user
   * Lua init-form registration set.
   */
  CScrLuaInitForm* func__c_CreateCursor_LuaFuncDef();

  /**
   * Validates `(luaobj, spec)` argument shape, allocates one `CMauiCursor` bound to the first Lua argument, and pushes
   * the resulting cursor Lua object back onto the stack.
   */
  int cfunc__c_CreateCursorL(LuaPlus::LuaState* state);

  /**
   * Invokes `/lua/ui/uimain.lua:NoteGameSpeedChanged(slotPlusOne, speed)`
   * against the active UI Lua state.
   */
  void UI_NoteGameSpeedChanged(std::int32_t slotZeroBased, std::int32_t gameSpeed);

  /**
   * Forwards game-speed UI notification only when a simulation driver is
   * active.
   */
  void UI_DriverNoteGameSpeedChanged(std::int32_t slotZeroBased, std::int32_t gameSpeed);

  /**
   * Invokes `/lua/ui/uimain.lua:NoteGameOver()` through the active UI Lua
   * state.
   */
  void UI_NoteGameOver();

  /**
   * Invokes `/lua/ui/uimain.lua:OnApplicationResize(frameIdx, width, height)`.
   */
  void MAUI_OnApplicationResize(std::int32_t frameIdx, float width, float height);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CMauiCursorSetDefaultTextureL`.
   */
  int cfunc_CMauiCursorSetDefaultTexture(lua_State* luaContext);

  /**
   * Publishes the `CMauiCursor:SetDefaultTexture(...)` Lua binder.
   */
  CScrLuaInitForm* func_CMauiCursorSetDefaultTexture_LuaFuncDef();

  /**
   * Reads one cursor object plus texture/hotspot Lua args and updates cursor
   * default texture/hotspot lanes.
   */
  int cfunc_CMauiCursorSetDefaultTextureL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CMauiCursorSetNewTextureL`.
   */
  int cfunc_CMauiCursorSetNewTexture(lua_State* luaContext);

  /**
   * Publishes the `CMauiCursor:SetNewTexture(...)` Lua binder.
   */
  CScrLuaInitForm* func_CMauiCursorSetNewTexture_LuaFuncDef();

  /**
   * Reads cursor texture/hotspot Lua args and applies them to one cursor.
   */
  int cfunc_CMauiCursorSetNewTextureL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CMauiCursorResetToDefaultL`.
   */
  int cfunc_CMauiCursorResetToDefault(lua_State* luaContext);

  /**
   * Publishes the `CMauiCursor:ResetToDefault()` Lua binder.
   */
  CScrLuaInitForm* func_CMauiCursorResetToDefault_LuaFuncDef();

  /**
   * Restores one cursor texture/hotspot state from default lanes.
   */
  int cfunc_CMauiCursorResetToDefaultL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to `cfunc_CMauiCursorHideL`.
   */
  int cfunc_CMauiCursorHide(lua_State* luaContext);

  /**
   * Publishes the `CMauiCursor:Hide()` Lua binder metadata lane.
   */
  CScrLuaInitForm* func_CMauiCursorHide_LuaFuncDef();

  /**
   * Marks one cursor hidden in runtime texture-state lanes.
   */
  int cfunc_CMauiCursorHideL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to `cfunc_CMauiCursorShowL`.
   */
  int cfunc_CMauiCursorShow(lua_State* luaContext);

  /**
   * Publishes the `CMauiCursor:Show()` Lua binder metadata lane.
   */
  CScrLuaInitForm* func_CMauiCursorShow_LuaFuncDef();

  /**
   * Marks one cursor visible in runtime texture-state lanes.
   */
  int cfunc_CMauiCursorShowL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CMauiControlDestroyL`.
   */
  int cfunc_CMauiControlDestroy(lua_State* luaContext);

  /**
   * Publishes the `CMauiControl:Destroy()` Lua binder.
   */
  CScrLuaInitForm* func_CMauiControlDestroy_LuaFuncDef();

  /**
   * Resolves optional `CMauiControl`, blocks root-frame destruction, and
   * destroys non-root controls.
   */
  int cfunc_CMauiControlDestroyL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CMauiControlGetParentL`.
   */
  int cfunc_CMauiControlGetParent(lua_State* luaContext);

  /**
   * Publishes the `CMauiControl:GetParent()` Lua binder.
   */
  CScrLuaInitForm* func_CMauiControlGetParent_LuaFuncDef();

  /**
   * Reads one `CMauiControl`, pushes parent control object when available, and
   * pushes `nil` otherwise.
   */
  int cfunc_CMauiControlGetParentL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CMauiControlClearChildrenL`.
   */
  int cfunc_CMauiControlClearChildren(lua_State* luaContext);

  /**
   * Publishes the `CMauiControl:ClearChildren()` Lua binder.
   */
  CScrLuaInitForm* func_CMauiControlClearChildren_LuaFuncDef();

  /**
   * Reads one `CMauiControl` and clears all child controls.
   */
  int cfunc_CMauiControlClearChildrenL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CMauiControlSetParentL`.
   */
  int cfunc_CMauiControlSetParent(lua_State* luaContext);

  /**
   * Publishes the `CMauiControl:SetParent(...)` Lua binder.
   */
  CScrLuaInitForm* func_CMauiControlSetParent_LuaFuncDef();

  /**
   * Reads `CMauiControl` + parent control args, updates parent ownership, and
   * returns the control object lane.
   */
  int cfunc_CMauiControlSetParentL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CMauiControlDisableHitTestL`.
   */
  int cfunc_CMauiControlDisableHitTest(lua_State* luaContext);

  /**
   * Publishes the `CMauiControl:DisableHitTest([recursive])` Lua binder.
   */
  CScrLuaInitForm* func_CMauiControlDisableHitTest_LuaFuncDef();

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CMauiControlSetClipL`.
   */
  int cfunc_CMauiControlSetClip(lua_State* luaContext);

  /**
   * Publishes the `CMauiControl:SetClip(clipChildren)` Lua binder.
   */
  CScrLuaInitForm* func_CMauiControlSetClip_LuaFuncDef();

  /**
   * Reads one `CMauiControl` and boolean and configures child clipping.
   */
  int cfunc_CMauiControlSetClipL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CMauiControlGetClipL`.
   */
  int cfunc_CMauiControlGetClip(lua_State* luaContext);

  /**
   * Publishes the `CMauiControl:GetClip()` Lua binder.
   */
  CScrLuaInitForm* func_CMauiControlGetClip_LuaFuncDef();

  /**
   * Reads one `CMauiControl` and returns whether child clipping is enabled.
   */
  int cfunc_CMauiControlGetClipL(LuaPlus::LuaState* state);

  /**
   * Reads one `CMauiControl` plus optional recursion boolean and disables hit
   * testing.
   */
  int cfunc_CMauiControlDisableHitTestL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CMauiControlEnableHitTestL`.
   */
  int cfunc_CMauiControlEnableHitTest(lua_State* luaContext);

  /**
   * Publishes the `CMauiControl:EnableHitTest([recursive])` Lua binder.
   */
  CScrLuaInitForm* func_CMauiControlEnableHitTest_LuaFuncDef();

  /**
   * Reads one `CMauiControl` plus optional recursion boolean and enables hit
   * testing.
   */
  int cfunc_CMauiControlEnableHitTestL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CMauiControlIsHitTestDisabledL`.
   */
  int cfunc_CMauiControlIsHitTestDisabled(lua_State* luaContext);

  /**
   * Publishes the `CMauiControl:IsHitTestDisabled()` Lua binder.
   */
  CScrLuaInitForm* func_CMauiControlIsHitTestDisabled_LuaFuncDef();

  /**
   * Reads one control and pushes `IsHitTestDisabled()` boolean result.
   */
  int cfunc_CMauiControlIsHitTestDisabledL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to `cfunc_CMauiControlHideL`.
   */
  int cfunc_CMauiControlHide(lua_State* luaContext);

  /**
   * Publishes the `CMauiControl:Hide()` Lua binder.
   */
  CScrLuaInitForm* func_CMauiControlHide_LuaFuncDef();

  /**
   * Reads one `CMauiControl` and sets hidden-state to `true`.
   */
  int cfunc_CMauiControlHideL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to `cfunc_CMauiControlShowL`.
   */
  int cfunc_CMauiControlShow(lua_State* luaContext);

  /**
   * Publishes the `CMauiControl:Show()` Lua binder.
   */
  CScrLuaInitForm* func_CMauiControlShow_LuaFuncDef();

  /**
   * Reads one `CMauiControl` and sets hidden-state to `false`.
   */
  int cfunc_CMauiControlShowL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CMauiControlSetHiddenL`.
   */
  int cfunc_CMauiControlSetHidden(lua_State* luaContext);

  /**
   * Publishes the `CMauiControl:SetHidden(hidden)` Lua binder.
   */
  CScrLuaInitForm* func_CMauiControlSetHidden_LuaFuncDef();

  /**
   * Reads one `CMauiControl` plus boolean hidden lane and applies it.
   */
  int cfunc_CMauiControlSetHiddenL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CMauiControlIsHiddenL`.
   */
  int cfunc_CMauiControlIsHidden(lua_State* luaContext);

  /**
   * Publishes the `CMauiControl:IsHidden()` Lua binder.
   */
  CScrLuaInitForm* func_CMauiControlIsHidden_LuaFuncDef();

  /**
   * Reads one `CMauiControl` and pushes its hidden-state to Lua.
   */
  int cfunc_CMauiControlIsHiddenL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CMauiControlGetRenderPassL`.
   */
  int cfunc_CMauiControlGetRenderPass(lua_State* luaContext);

  /**
   * Publishes the `CMauiControl:GetRenderPass()` Lua binder.
   */
  CScrLuaInitForm* func_CMauiControlGetRenderPass_LuaFuncDef();

  /**
   * Reads one `CMauiControl` and pushes its render-pass lane to Lua.
   */
  int cfunc_CMauiControlGetRenderPassL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CMauiControlSetRenderPassL`.
   */
  int cfunc_CMauiControlSetRenderPass(lua_State* luaContext);

  /**
   * Publishes the `CMauiControl:SetRenderPass(renderPass)` Lua binder.
   */
  CScrLuaInitForm* func_CMauiControlSetRenderPass_LuaFuncDef();

  /**
   * Reads one `CMauiControl` plus integer render-pass lane from Lua and
   * stores it into the control runtime view.
   */
  int cfunc_CMauiControlSetRenderPassL(LuaPlus::LuaState* state);

  /**
   * Added in our engine implementation: `CMauiControl:SetDrawApart(apart)`.
   */
  int cfunc_CMauiControlSetDrawApart(lua_State* luaContext);
  CScrLuaInitForm* func_CMauiControlSetDrawApart_LuaFuncDef();

  /**
   * Added in our engine implementation: `CMauiControl:SetKeepHidden(keep)`.
   */
  int cfunc_CMauiControlSetKeepHidden(lua_State* luaContext);
  CScrLuaInitForm* func_CMauiControlSetKeepHidden_LuaFuncDef();

  /**
   * FAF community binary-patch addition (FA-Binary-Patches section/DrawFunc.cpp `SetCustomRender`). Unwraps raw Lua
   * callback context and forwards to `cfunc_CUIWorldViewSetCustomRenderL`.
   */
  int cfunc_CUIWorldViewSetCustomRender(lua_State* luaContext);

  /**
   * FAF community binary-patch addition (see cfunc_CUIWorldViewSetCustomRender).
   *
   * Publishes the `WorldView:SetCustomRender(bool)` Lua binder on CUIWorldView.
   */
  CScrLuaInitForm* func_CUIWorldViewSetCustomRender_LuaFuncDef();

  /**
   * FAF community binary-patch addition (see cfunc_CUIWorldViewSetCustomRender). Reads one `CUIWorldView` plus any Lua
   * value (taken by truthiness) and turns the view's custom rendering on or off; returns nothing.
   */
  int cfunc_CUIWorldViewSetCustomRenderL(LuaPlus::LuaState* state);

  /**
   * `WorldView:ProjectMultiple(vectors)`: projects every vector of a table to screen space and returns a table with the
   * same keys and {x, y} values. FAF community binary-patch addition (FA-Binary-Patches section/WorldView.cpp).
   */
  int cfunc_CUIWorldViewProjectMultiple(lua_State* luaContext);
  CScrLuaInitForm* func_CUIWorldViewProjectMultiple_LuaFuncDef();
  int cfunc_CUIWorldViewProjectMultipleL(LuaPlus::LuaState* state);

  /**
   * `WorldView:IsInView(position)`: true when a unit-sized sphere at the point touches the camera's view volume; false
   * for points behind the camera, which `Project` mirrors.
   */
  int cfunc_CUIWorldViewIsInView(lua_State* luaContext);
  CScrLuaInitForm* func_CUIWorldViewIsInView_LuaFuncDef();
  int cfunc_CUIWorldViewIsInViewL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CMauiControlGetNameL`.
   */
  int cfunc_CMauiControlGetName(lua_State* luaContext);

  /**
   * Publishes the `CMauiControl:GetName()` Lua binder.
   */
  CScrLuaInitForm* func_CMauiControlGetName_LuaFuncDef();

  /**
   * Reads one `CMauiControl` and pushes its debug-name lane to Lua.
   */
  int cfunc_CMauiControlGetNameL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CMauiControlSetNameL`.
   */
  int cfunc_CMauiControlSetName(lua_State* luaContext);

  /**
   * Publishes the `CMauiControl:SetName(name)` Lua binder.
   */
  CScrLuaInitForm* func_CMauiControlSetName_LuaFuncDef();

  /**
   * Reads one `CMauiControl` plus debug-name string from Lua and stores it in
   * the control debug-name lane.
   */
  int cfunc_CMauiControlSetNameL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CMauiControlDumpL`.
   */
  int cfunc_CMauiControlDump(lua_State* luaContext);

  /**
   * Publishes the `CMauiControl:Dump()` Lua binder.
   */
  CScrLuaInitForm* func_CMauiControlDump_LuaFuncDef();

  /**
   * Reads one `CMauiControl`, invokes `Dump()`, and returns the original
   * control object.
   */
  int cfunc_CMauiControlDumpL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CMauiControlGetCurrentFocusControlL`.
   */
  int cfunc_CMauiControlGetCurrentFocusControl(lua_State* luaContext);

  /**
   * Publishes the `CMauiControl:GetCurrentFocusControl()` Lua binder.
   */
  CScrLuaInitForm* func_CMauiControlGetCurrentFocusControl_LuaFuncDef();

  /**
   * Pushes the currently focused control Lua object, or `nil` when no control
   * currently owns keyboard focus.
   */
  int cfunc_CMauiControlGetCurrentFocusControlL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CMauiControlAcquireKeyboardFocusL`.
   */
  int cfunc_CMauiControlAcquireKeyboardFocus(lua_State* luaContext);

  /**
   * Publishes the `CMauiControl:AcquireKeyboardFocus(...)` Lua binder.
   */
  CScrLuaInitForm* func_CMauiControlAcquireKeyboardFocus_LuaFuncDef();

  /**
   * Reads one `CMauiControl` plus boolean `blocksKeyDown` lane and forwards to
   * `CMauiControl::AcquireKeyboardFocus`.
   */
  int cfunc_CMauiControlAcquireKeyboardFocusL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CMauiControlAbandonKeyboardFocusL`.
   */
  int cfunc_CMauiControlAbandonKeyboardFocus(lua_State* luaContext);

  /**
   * Publishes the `CMauiControl:AbandonKeyboardFocus()` Lua binder.
   */
  CScrLuaInitForm* func_CMauiControlAbandonKeyboardFocus_LuaFuncDef();

  /**
   * Reads one `CMauiControl` and forwards to
   * `CMauiControl::AbandonKeyboardFocus`.
   */
  int cfunc_CMauiControlAbandonKeyboardFocusL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CMauiControlNeedsFrameUpdateL`.
   */
  int cfunc_CMauiControlNeedsFrameUpdate(lua_State* luaContext);

  /**
   * Publishes the `CMauiControl:NeedsFrameUpdate()` Lua binder.
   */
  CScrLuaInitForm* func_CMauiControlNeedsFrameUpdate_LuaFuncDef();

  /**
   * Reads one `CMauiControl` and pushes its frame-update flag lane to Lua.
   */
  int cfunc_CMauiControlNeedsFrameUpdateL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CMauiControlSetNeedsFrameUpdateL`.
   */
  int cfunc_CMauiControlSetNeedsFrameUpdate(lua_State* luaContext);

  /**
   * Publishes the `CMauiControl:SetNeedsFrameUpdate(...)` Lua binder.
   */
  CScrLuaInitForm* func_CMauiControlSetNeedsFrameUpdate_LuaFuncDef();

  /**
   * Resolves optional `CMauiControl` plus one boolean lane and updates the
   * control frame-update flag.
   */
  int cfunc_CMauiControlSetNeedsFrameUpdateL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CMauiControlGetRootFrameL`.
   */
  int cfunc_CMauiControlGetRootFrame(lua_State* luaContext);

  /**
   * Publishes the `CMauiControl:GetRootFrame()` Lua binder.
   */
  CScrLuaInitForm* func_CMauiControlGetRootFrame_LuaFuncDef();

  /**
   * Reads one `CMauiControl` and pushes root-frame Lua object lane.
   */
  int cfunc_CMauiControlGetRootFrameL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CMauiControlGetAlphaL`.
   */
  int cfunc_CMauiControlGetAlpha(lua_State* luaContext);

  /**
   * Publishes the `CMauiControl:GetAlpha()` Lua binder.
   */
  CScrLuaInitForm* func_CMauiControlGetAlpha_LuaFuncDef();

  /**
   * Reads one `CMauiControl` and pushes current alpha lane to Lua.
   */
  int cfunc_CMauiControlGetAlphaL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CMauiControlSetAlphaL`.
   */
  int cfunc_CMauiControlSetAlpha(lua_State* luaContext);

  /**
   * Publishes the `CMauiControl:SetAlpha(alpha[, children])` Lua binder.
   */
  CScrLuaInitForm* func_CMauiControlSetAlpha_LuaFuncDef();

  /**
   * Reads alpha (and optional recursive flag) and updates one control or its
   * full descendant closure alpha lanes.
   */
  int cfunc_CMauiControlSetAlphaL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CMauiControlApplyFunctionL`.
   */
  int cfunc_CMauiControlApplyFunction(lua_State* luaContext);

  /**
   * Publishes the `CMauiControl:ApplyFunction(func)` Lua binder.
   */
  CScrLuaInitForm* func_CMauiControlApplyFunction_LuaFuncDef();

  /**
   * Reads one control plus Lua function object and applies it to control +
   * direct children.
   */
  int cfunc_CMauiControlApplyFunctionL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CMauiControlHitTestL`.
   */
  int cfunc_CMauiControlHitTest(lua_State* luaContext);

  /**
   * Publishes the `CMauiControl:HitTest(x, y)` Lua binder.
   */
  CScrLuaInitForm* func_CMauiControlHitTest_LuaFuncDef();

  /**
   * Reads one control plus `(x,y)` numeric lanes and pushes hit-test result.
   */
  int cfunc_CMauiControlHitTestL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CMauiBitmapInternalSetSolidColorL`.
   */
  int cfunc_CMauiBitmapInternalSetSolidColor(lua_State* luaContext);

  /**
   * Publishes the `CMauiBitmap:InternalSetSolidColor(...)` Lua binder.
   */
  CScrLuaInitForm* func_CMauiBitmapInternalSetSolidColor_LuaFuncDef();

  /**
   * Resolves one bitmap object plus one color lane and applies a one-frame
   * solid-color texture pattern.
   */
  int cfunc_CMauiBitmapInternalSetSolidColorL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CMauiBitMapGetNumFramesL`.
   */
  int cfunc_CMauiBitMapGetNumFrames(lua_State* luaContext);

  /**
   * Publishes the `CMauiBitmap:GetNumFrames()` Lua binder.
   */
  CScrLuaInitForm* func_CMauiBitMapGetNumFrames_LuaFuncDef();

  /**
   * Resolves one bitmap object and pushes its frame-count lane.
   */
  int cfunc_CMauiBitMapGetNumFramesL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CMauiBitmapSetNewTextureL`.
   */
  int cfunc_CMauiBitmapSetNewTexture(lua_State* luaContext);

  /**
   * Publishes the `CMauiBitmap:SetNewTexture(...)` Lua binder.
   */
  CScrLuaInitForm* func_CMauiBitmapSetNewTexture_LuaFuncDef();

  /**
   * Rebuilds bitmap texture-batch lanes from one file path or frame-path table
   * and reapplies default forward frame pattern.
   */
  int cfunc_CMauiBitmapSetNewTextureL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to `cfunc_CMauiBitmapSetUVL`.
   */
  int cfunc_CMauiBitmapSetUV(lua_State* luaContext);

  /**
   * Publishes the `CMauiBitmap:SetUV(...)` Lua binder.
   */
  CScrLuaInitForm* func_CMauiBitmapSetUV_LuaFuncDef();

  /**
   * Reads one bitmap plus `(u0,v0,u1,v1)` lanes, clamps each to `[0,1]`, and
   * updates UV runtime lanes.
   */
  int cfunc_CMauiBitmapSetUVL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CMauiBitmapUseAlphaHitTestL`.
   */
  int cfunc_CMauiBitmapUseAlphaHitTest(lua_State* luaContext);

  /**
   * Publishes the `CMauiBitmap:UseAlphaHitTest(...)` Lua binder.
   */
  CScrLuaInitForm* func_CMauiBitmapUseAlphaHitTest_LuaFuncDef();

  /**
   * Reads one bitmap plus boolean lane and updates alpha-hit-test state.
   */
  int cfunc_CMauiBitmapUseAlphaHitTestL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to `cfunc_CMauiBitmapSetTiledL`.
   */
  int cfunc_CMauiBitmapSetTiled(lua_State* luaContext);

  /**
   * Publishes the `CMauiBitmap:SetTiled(...)` Lua binder.
   */
  CScrLuaInitForm* func_CMauiBitmapSetTiled_LuaFuncDef();

  /**
   * Reads one bitmap plus boolean lane and updates tiled-render state.
   */
  int cfunc_CMauiBitmapSetTiledL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to `cfunc_CMauiBitmapLoopL`.
   */
  int cfunc_CMauiBitmapLoop(lua_State* luaContext);

  /**
   * Publishes the `CMauiBitmap:Loop(...)` Lua binder.
   */
  CScrLuaInitForm* func_CMauiBitmapLoop_LuaFuncDef();

  /**
   * Reads one bitmap plus boolean lane and updates looping state.
   */
  int cfunc_CMauiBitmapLoopL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to `cfunc_CMauiBitmapPlayL`.
   */
  int cfunc_CMauiBitmapPlay(lua_State* luaContext);

  /**
   * Publishes the `CMauiBitmap:Play()` Lua binder.
   */
  CScrLuaInitForm* func_CMauiBitmapPlay_LuaFuncDef();

  /**
   * Starts animated playback when the bitmap owns a multi-frame texture lane.
   */
  int cfunc_CMauiBitmapPlayL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to `cfunc_CMauiBitmapStopL`.
   */
  int cfunc_CMauiBitmapStop(lua_State* luaContext);

  /**
   * Publishes the `CMauiBitmap:Stop()` Lua binder.
   */
  CScrLuaInitForm* func_CMauiBitmapStop_LuaFuncDef();

  /**
   * Stops animated playback and dispatches `OnAnimationStopped` when active.
   */
  int cfunc_CMauiBitmapStopL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CMauiBitmapSetFrameL`.
   */
  int cfunc_CMauiBitmapSetFrame(lua_State* luaContext);

  /**
   * Publishes the `CMauiBitmap:SetFrame(...)` Lua binder.
   */
  CScrLuaInitForm* func_CMauiBitmapSetFrame_LuaFuncDef();

  /**
   * Reads one `CMauiBitmap` plus frame index and applies clamped frame
   * selection.
   */
  int cfunc_CMauiBitmapSetFrameL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to `cfunc_CMauiBitmapGetFrameL`.
   */
  int cfunc_CMauiBitmapGetFrame(lua_State* luaContext);

  /**
   * Publishes the `CMauiBitmap:GetFrame()` Lua binder.
   */
  CScrLuaInitForm* func_CMauiBitmapGetFrame_LuaFuncDef();

  /**
   * Reads one bitmap and pushes current frame index lane.
   */
  int cfunc_CMauiBitmapGetFrameL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CMauiBitmapSetFrameRateL`.
   */
  int cfunc_CMauiBitmapSetFrameRate(lua_State* luaContext);

  /**
   * Publishes the `CMauiBitmap:SetFrameRate(...)` Lua binder.
   */
  CScrLuaInitForm* func_CMauiBitmapSetFrameRate_LuaFuncDef();

  /**
   * Reads one `CMauiBitmap` plus numeric frame-rate and updates its
   * frame-duration lane (`1.0 / fps`).
   */
  int cfunc_CMauiBitmapSetFrameRateL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CMauiBitmapSetForwardPatternL`.
   */
  int cfunc_CMauiBitmapSetForwardPattern(lua_State* luaContext);

  /**
   * Publishes the `CMauiBitmap:SetForwardPattern()` Lua binder.
   */
  CScrLuaInitForm* func_CMauiBitmapSetForwardPattern_LuaFuncDef();

  /**
   * Resolves one `CMauiBitmap` and rebuilds its forward frame pattern.
   */
  int cfunc_CMauiBitmapSetForwardPatternL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CMauiBitmapSetBackwardPatternL`.
   */
  int cfunc_CMauiBitmapSetBackwardPattern(lua_State* luaContext);

  /**
   * Publishes the `CMauiBitmap:SetBackwardPattern()` Lua binder.
   */
  CScrLuaInitForm* func_CMauiBitmapSetBackwardPattern_LuaFuncDef();

  /**
   * Resolves one `CMauiBitmap` and rebuilds its backward frame pattern.
   */
  int cfunc_CMauiBitmapSetBackwardPatternL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CMauiBitmapSetPingPongPatternL`.
   */
  int cfunc_CMauiBitmapSetPingPongPattern(lua_State* luaContext);

  /**
   * Publishes the `CMauiBitmap:SetPingPongPattern()` Lua binder.
   */
  CScrLuaInitForm* func_CMauiBitmapSetPingPongPattern_LuaFuncDef();

  /**
   * Resolves one `CMauiBitmap` and rebuilds its ping-pong frame pattern.
   */
  int cfunc_CMauiBitmapSetPingPongPatternL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CMauiBitmapSetLoopPingPongPatternL`.
   */
  int cfunc_CMauiBitmapSetLoopPingPongPattern(lua_State* luaContext);

  /**
   * Publishes the `CMauiBitmap:SetLoopPingPongPattern()` Lua binder.
   */
  CScrLuaInitForm* func_CMauiBitmapSetLoopPingPongPattern_LuaFuncDef();

  /**
   * Resolves one `CMauiBitmap` and rebuilds its loop ping-pong frame pattern.
   */
  int cfunc_CMauiBitmapSetLoopPingPongPatternL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CMauiBitmapSetFramePatternL`.
   */
  int cfunc_CMauiBitmapSetFramePattern(lua_State* luaContext);

  /**
   * Publishes the `CMauiBitmap:SetFramePattern(...)` Lua binder.
   */
  CScrLuaInitForm* func_CMauiBitmapSetFramePattern_LuaFuncDef();

  /**
   * Resolves one bitmap plus frame-index table and rebuilds frame-pattern
   * lanes.
   */
  int cfunc_CMauiBitmapSetFramePatternL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CMauiBitmapShareTexturesL`.
   */
  int cfunc_CMauiBitmapShareTextures(lua_State* luaContext);

  /**
   * Publishes the `CMauiBitmap:ShareTextures(...)` Lua binder.
   */
  CScrLuaInitForm* func_CMauiBitmapShareTextures_LuaFuncDef();

  /**
   * Reads two `CMauiBitmap` controls and shares texture-batch lanes from source
   * into destination bitmap runtime state.
   */
  int cfunc_CMauiBitmapShareTexturesL(LuaPlus::LuaState* state);

  /**
   * FAF community binary-patch addition (FA-Binary-Patches section/MauiBitmap.cpp).
   *
   * Unwraps raw Lua callback context and forwards to `cfunc_CMauiBitmapSetColorMaskL`.
   */
  int cfunc_CMauiBitmapSetColorMask(lua_State* luaContext);

  /**
   * FAF community binary-patch addition (see cfunc_CMauiBitmapSetColorMask).
   *
   * Publishes the `Bitmap:SetColorMask(color)` Lua binder.
   */
  CScrLuaInitForm* func_CMauiBitmapSetColorMask_LuaFuncDef();

  /**
   * FAF community binary-patch addition (see cfunc_CMauiBitmapSetColorMask).
   *
   * Parses one colour and puts its RGB into the bitmap's vertex colour, keeping the alpha.
   */
  int cfunc_CMauiBitmapSetColorMaskL(LuaPlus::LuaState* state);

  /**
   * Added in our engine implementation: Control:Transition and its siblings (UiTransition.h, UiTransitionLua.cpp).
   */
  CScrLuaInitForm* func_CMauiControlTransitions_LuaFuncDef();

  /**
   * Added in our engine implementation: `Bitmap:SetShapes(layers|nil[, scale])` (UiShape.h).
   */
  int cfunc_CMauiBitmapSetShapes(lua_State* luaContext);
  CScrLuaInitForm* func_CMauiBitmapSetShapes_LuaFuncDef();
  int cfunc_CMauiBitmapSetPlot(lua_State* luaContext);
  int cfunc_CMauiBitmapSetBars(lua_State* luaContext);
  int cfunc_CMauiBitmapSetPicture(lua_State* luaContext);
  CScrLuaInitForm* func_CMauiBitmapSetPicture_LuaFuncDef();
  CScrLuaInitForm* func_CMauiBitmapSetPlot_LuaFuncDef();
  CScrLuaInitForm* func_CMauiBitmapSetBars_LuaFuncDef();

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CMauiBorderSetNewTexturesL`.
   */
  int cfunc_CMauiBorderSetNewTextures(lua_State* luaContext);

  /**
   * Reads one `CMauiBorder` plus six optional texture-path lanes and forwards
   * resolved texture handles to `CMauiBorder::SetTextures`.
   */
  int cfunc_CMauiBorderSetNewTexturesL(LuaPlus::LuaState* state);

  /**
   * Publishes the `CMauiBorder:SetNewTextures(...)` Lua binder.
   */
  CScrLuaInitForm* func_CMauiBorderSetNewTextures_LuaFuncDef();

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CMauiBorderSetSolidColorL`.
   */
  int cfunc_CMauiBorderSetSolidColor(lua_State* luaContext);

  /**
   * Reads one `CMauiBorder` plus one color lane and assigns one shared
   * solid-color texture to all six border texture slots.
   */
  int cfunc_CMauiBorderSetSolidColorL(LuaPlus::LuaState* state);

  /**
   * Publishes the `CMauiBorder:SetSolidColor(...)` Lua binder.
   */
  CScrLuaInitForm* func_CMauiBorderSetSolidColor_LuaFuncDef();

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CMauiFrameGetTopmostDepthL`.
   */
  int cfunc_CMauiFrameGetTopmostDepth(lua_State* luaContext);

  /**
   * Publishes the `CMauiFrame:GetTopmostDepth()` Lua binder.
   */
  CScrLuaInitForm* func_CMauiFrameGetTopmostDepth_LuaFuncDef();

  /**
   * Reads one `CMauiFrame` and pushes the topmost depth lane.
   */
  int cfunc_CMauiFrameGetTopmostDepthL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CMauiFrameGetTargetHeadL`.
   */
  int cfunc_CMauiFrameGetTargetHead(lua_State* luaContext);

  /**
   * Publishes the `CMauiFrame:GetTargetHead()` Lua binder.
   */
  CScrLuaInitForm* func_CMauiFrameGetTargetHead_LuaFuncDef();

  /**
   * Reads one `CMauiFrame` and pushes integer target-head lane.
   */
  int cfunc_CMauiFrameGetTargetHeadL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CMauiFrameSetTargetHeadL`.
   */
  int cfunc_CMauiFrameSetTargetHead(lua_State* luaContext);

  /**
   * Publishes the `CMauiFrame:SetTargetHead(...)` Lua binder.
   */
  CScrLuaInitForm* func_CMauiFrameSetTargetHead_LuaFuncDef();

  /**
   * Reads one `CMauiFrame` plus numeric target-head lane and stores it into
   * the frame runtime view.
   */
  int cfunc_CMauiFrameSetTargetHeadL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CMauiHistogramSetXIncrementL`.
   */
  int cfunc_CMauiHistogramSetXIncrement(lua_State* luaContext);

  /**
   * Publishes the `CMauiHistogram:SetXIncrement(...)` Lua binder.
   */
  CScrLuaInitForm* func_CMauiHistogramSetXIncrement_LuaFuncDef();

  /**
   * Reads one `CMauiHistogram` plus integer X-increment lane and updates the
   * histogram runtime view.
   */
  int cfunc_CMauiHistogramSetXIncrementL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CMauiHistogramSetYIncrementL`.
   */
  int cfunc_CMauiHistogramSetYIncrement(lua_State* luaContext);

  /**
   * Publishes the `CMauiHistogram:SetYIncrement(...)` Lua binder.
   */
  CScrLuaInitForm* func_CMauiHistogramSetYIncrement_LuaFuncDef();

  /**
   * Reads one `CMauiHistogram` plus integer Y-increment lane and updates the
   * histogram runtime view.
   */
  int cfunc_CMauiHistogramSetYIncrementL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CMauiHistogramSetDataL`.
   */
  int cfunc_CMauiHistogramSetData(lua_State* luaContext);

  /**
   * Publishes the `CMauiHistogram:SetData(...)` Lua binder.
   */
  CScrLuaInitForm* func_CMauiHistogramSetData_LuaFuncDef();

  /**
   * Reads one `CMauiHistogram` plus data table and validates per-entry
   * color/data lanes.
   */
  int cfunc_CMauiHistogramSetDataL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CMauiLuaDraggerDestroyL`.
   */
  int cfunc_CMauiLuaDraggerDestroy(lua_State* luaContext);

  /**
   * Publishes the `CMauiLuaDragger:Destroy()` Lua binder.
   */
  CScrLuaInitForm* func_CMauiLuaDraggerDestroy_LuaFuncDef();

  /**
   * Unwraps raw Lua callback context and forwards to `cfunc_PostDraggerL`.
   */
  int cfunc_PostDragger(lua_State* luaContext);

  /**
   * Publishes the global `PostDragger(originFrame, keycode, dragger)` Lua
   * binder.
   */
  CScrLuaInitForm* func_PostDragger_LuaFuncDef();

  /**
   * Reads `(originFrame, keycode, dragger)` from Lua, normalizes keycode
   * routing values, and posts one dragger activation payload.
   */
  int cfunc_PostDraggerL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CMauiEditSetNewFontL`.
   */
  int cfunc_CMauiEditSetNewFont(lua_State* luaContext);

  /**
   * Publishes the `CMauiEdit:SetNewFont(...)` Lua binder.
   */
  CScrLuaInitForm* func_CMauiEditSetNewFont_LuaFuncDef();

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CMauiEditSetNewForegroundColorL`.
   */
  int cfunc_CMauiEditSetNewForegroundColor(lua_State* luaContext);

  /**
   * Publishes the `CMauiEdit:SetNewForegroundColor(...)` Lua binder.
   */
  CScrLuaInitForm* func_CMauiEditSetNewForegroundColor_LuaFuncDef();

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CMauiEditGetForegroundColorL`.
   */
  int cfunc_CMauiEditGetForegroundColor(lua_State* luaContext);

  /**
   * Publishes the `CMauiEdit:GetForegroundColor()` Lua binder.
   */
  CScrLuaInitForm* func_CMauiEditGetForegroundColor_LuaFuncDef();

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CMauiEditSetNewBackgroundColorL`.
   */
  int cfunc_CMauiEditSetNewBackgroundColor(lua_State* luaContext);

  /**
   * Publishes the `CMauiEdit:SetNewBackgroundColor(...)` Lua binder.
   */
  CScrLuaInitForm* func_CMauiEditSetNewBackgroundColor_LuaFuncDef();

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CMauiEditGetBackgroundColorL`.
   */
  int cfunc_CMauiEditGetBackgroundColor(lua_State* luaContext);

  /**
   * Publishes the `CMauiEdit:GetBackgroundColor()` Lua binder.
   */
  CScrLuaInitForm* func_CMauiEditGetBackgroundColor_LuaFuncDef();

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CMauiEditShowBackgroundL`.
   */
  int cfunc_CMauiEditShowBackground(lua_State* luaContext);

  /**
   * Publishes the `CMauiEdit:ShowBackground(...)` Lua binder.
   */
  CScrLuaInitForm* func_CMauiEditShowBackground_LuaFuncDef();

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CMauiEditIsBackgroundVisibleL`.
   */
  int cfunc_CMauiEditIsBackgroundVisible(lua_State* luaContext);

  /**
   * Publishes the `CMauiEdit:IsBackgroundVisible()` Lua binder.
   */
  CScrLuaInitForm* func_CMauiEditIsBackgroundVisible_LuaFuncDef();

  /**
   * Unwraps raw Lua callback context and forwards to `cfunc_CMauiEditClearTextL`.
   */
  int cfunc_CMauiEditClearText(lua_State* luaContext);

  /**
   * Publishes the `CMauiEdit:ClearText()` Lua binder.
   */
  CScrLuaInitForm* func_CMauiEditClearText_LuaFuncDef();

  /**
   * Reads one `CMauiEdit`, clears text/caret/selection lanes, and returns self.
   */
  int cfunc_CMauiEditClearTextL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to `cfunc_CMauiEditSetTextL`.
   */
  int cfunc_CMauiEditSetText(lua_State* luaContext);

  /**
   * Publishes the `CMauiEdit:SetText(...)` Lua binder.
   */
  CScrLuaInitForm* func_CMauiEditSetText_LuaFuncDef();

  /**
   * Reads one `CMauiEdit` plus text lane, applies text update, and returns self.
   */
  int cfunc_CMauiEditSetTextL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to `cfunc_CMauiEditGetTextL`.
   */
  int cfunc_CMauiEditGetText(lua_State* luaContext);

  /**
   * Publishes the `CMauiEdit:GetText()` Lua binder.
   */
  CScrLuaInitForm* func_CMauiEditGetText_LuaFuncDef();

  /**
   * Reads one `CMauiEdit` and pushes current text lane.
   */
  int cfunc_CMauiEditGetTextL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CMauiEditSetCaretPositionL`.
   */
  int cfunc_CMauiEditSetCaretPosition(lua_State* luaContext);

  /**
   * Publishes the `CMauiEdit:SetCaretPosition(...)` Lua binder.
   */
  CScrLuaInitForm* func_CMauiEditSetCaretPosition_LuaFuncDef();

  /**
   * Reads one `CMauiEdit` plus integer caret lane and updates caret/clip state.
   */
  int cfunc_CMauiEditSetCaretPositionL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CMauiEditGetCaretPositionL`.
   */
  int cfunc_CMauiEditGetCaretPosition(lua_State* luaContext);

  /**
   * Publishes the `CMauiEdit:GetCaretPosition()` Lua binder.
   */
  CScrLuaInitForm* func_CMauiEditGetCaretPosition_LuaFuncDef();

  /**
   * Reads one `CMauiEdit` and pushes current caret-position lane.
   */
  int cfunc_CMauiEditGetCaretPositionL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to `cfunc_CMauiEditShowCaretL`.
   */
  int cfunc_CMauiEditShowCaret(lua_State* luaContext);

  /**
   * Publishes the `CMauiEdit:ShowCaret(...)` Lua binder.
   */
  CScrLuaInitForm* func_CMauiEditShowCaret_LuaFuncDef();

  /**
   * Reads one `CMauiEdit` plus bool lane and updates caret-visibility lane.
   */
  int cfunc_CMauiEditShowCaretL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CMauiEditIsCaretVisibleL`.
   */
  int cfunc_CMauiEditIsCaretVisible(lua_State* luaContext);

  /**
   * Publishes the `CMauiEdit:IsCaretVisible()` Lua binder.
   */
  CScrLuaInitForm* func_CMauiEditIsCaretVisible_LuaFuncDef();

  /**
   * Reads one `CMauiEdit` and pushes caret-visible state.
   */
  int cfunc_CMauiEditIsCaretVisibleL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CMauiEditSetNewCaretColorL`.
   */
  int cfunc_CMauiEditSetNewCaretColor(lua_State* luaContext);

  /**
   * Publishes the `CMauiEdit:SetNewCaretColor(...)` Lua binder.
   */
  CScrLuaInitForm* func_CMauiEditSetNewCaretColor_LuaFuncDef();

  /**
   * Reads one `CMauiEdit` plus color lane and updates caret RGB lane.
   */
  int cfunc_CMauiEditSetNewCaretColorL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CMauiEditGetCaretColorL`.
   */
  int cfunc_CMauiEditGetCaretColor(lua_State* luaContext);

  /**
   * Publishes the `CMauiEdit:GetCaretColor()` Lua binder.
   */
  CScrLuaInitForm* func_CMauiEditGetCaretColor_LuaFuncDef();

  /**
   * Reads one `CMauiEdit` and pushes encoded caret color.
   */
  int cfunc_CMauiEditGetCaretColorL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CMauiEditSetCaretCycleL`.
   */
  int cfunc_CMauiEditSetCaretCycle(lua_State* luaContext);

  /**
   * Publishes the `CMauiEdit:SetCaretCycle(...)` Lua binder.
   */
  CScrLuaInitForm* func_CMauiEditSetCaretCycle_LuaFuncDef();

  /**
   * Reads one `CMauiEdit` plus cycle+alpha lanes and stores caret-cycle state.
   */
  int cfunc_CMauiEditSetCaretCycleL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to `cfunc_CMauiEditIsEnabledL`.
   */
  int cfunc_CMauiEditIsEnabled(lua_State* luaContext);

  /**
   * Publishes the `CMauiEdit:IsEnabled()` Lua binder.
   */
  CScrLuaInitForm* func_CMauiEditIsEnabled_LuaFuncDef();

  /**
   * Reads one `CMauiEdit` and pushes enabled-state lane.
   */
  int cfunc_CMauiEditIsEnabledL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to `cfunc_CMauiEditEnableInputL`.
   */
  int cfunc_CMauiEditEnableInput(lua_State* luaContext);

  /**
   * Publishes the `CMauiEdit:EnableInput()` Lua binder.
   */
  CScrLuaInitForm* func_CMauiEditEnableInput_LuaFuncDef();

  /**
   * Reads one `CMauiEdit`, enables input lane and shows caret, then returns self.
   */
  int cfunc_CMauiEditEnableInputL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to `cfunc_CMauiEditDisableInputL`.
   */
  int cfunc_CMauiEditDisableInput(lua_State* luaContext);

  /**
   * Publishes the `CMauiEdit:DisableInput()` Lua binder.
   */
  CScrLuaInitForm* func_CMauiEditDisableInput_LuaFuncDef();

  /**
   * Disables edit input/caret lanes, abandons keyboard focus, and returns self.
   */
  int cfunc_CMauiEditDisableInputL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CMauiEditSetNewHighlightForegroundColorL`.
   */
  int cfunc_CMauiEditSetNewHighlightForegroundColor(lua_State* luaContext);

  /**
   * Publishes the `CMauiEdit:SetNewHighlightForegroundColor(...)` Lua binder.
   */
  CScrLuaInitForm* func_CMauiEditSetNewHighlightForegroundColor_LuaFuncDef();

  /**
   * Decodes one highlight-foreground color from Lua and stores it in edit
   * runtime lanes.
   */
  int cfunc_CMauiEditSetNewHighlightForegroundColorL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CMauiEditGetHighlightForegroundColorL`.
   */
  int cfunc_CMauiEditGetHighlightForegroundColor(lua_State* luaContext);

  /**
   * Publishes the `CMauiEdit:GetHighlightForegroundColor()` Lua binder.
   */
  CScrLuaInitForm* func_CMauiEditGetHighlightForegroundColor_LuaFuncDef();

  /**
   * Reads one edit highlight-foreground color and pushes encoded Lua color.
   */
  int cfunc_CMauiEditGetHighlightForegroundColorL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CMauiEditSetNewHighlightBackgroundColorL`.
   */
  int cfunc_CMauiEditSetNewHighlightBackgroundColor(lua_State* luaContext);

  /**
   * Publishes the `CMauiEdit:SetNewHighlightBackgroundColor(...)` Lua binder.
   */
  CScrLuaInitForm* func_CMauiEditSetNewHighlightBackgroundColor_LuaFuncDef();

  /**
   * Decodes one highlight-background color from Lua and stores it in edit
   * runtime lanes.
   */
  int cfunc_CMauiEditSetNewHighlightBackgroundColorL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CMauiEditGetHighlightBackgroundColorL`.
   */
  int cfunc_CMauiEditGetHighlightBackgroundColor(lua_State* luaContext);

  /**
   * Publishes the `CMauiEdit:GetHighlightBackgroundColor()` Lua binder.
   */
  CScrLuaInitForm* func_CMauiEditGetHighlightBackgroundColor_LuaFuncDef();

  /**
   * Reads one edit highlight-background color and pushes encoded Lua color.
   */
  int cfunc_CMauiEditGetHighlightBackgroundColorL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to `cfunc_CMauiEditGetFontHeightL`.
   */
  int cfunc_CMauiEditGetFontHeight(lua_State* luaContext);

  /**
   * Publishes the `CMauiEdit:GetFontHeight()` Lua binder.
   */
  CScrLuaInitForm* func_CMauiEditGetFontHeight_LuaFuncDef();

  /**
   * Reads edit font lane and pushes integerized font height (`0` when missing).
   */
  int cfunc_CMauiEditGetFontHeightL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CMauiEditSetMaxCharsL`.
   */
  int cfunc_CMauiEditSetMaxChars(lua_State* luaContext);

  /**
   * Publishes the `CMauiEdit:SetMaxChars(...)` Lua binder.
   */
  CScrLuaInitForm* func_CMauiEditSetMaxChars_LuaFuncDef();

  /**
   * Reads one `CMauiEdit` plus integer arg, clamps minimum to 1, applies the
   * new max-char limit, and returns self.
   */
  int cfunc_CMauiEditSetMaxCharsL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CMauiEditGetMaxCharsL`.
   */
  int cfunc_CMauiEditGetMaxChars(lua_State* luaContext);

  /**
   * Publishes the `CMauiEdit:GetMaxChars()` Lua binder.
   */
  CScrLuaInitForm* func_CMauiEditGetMaxChars_LuaFuncDef();

  /**
   * Reads one `CMauiEdit` and pushes the current max-char limit.
   */
  int cfunc_CMauiEditGetMaxCharsL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CMauiEditAcquireFocusL`.
   */
  int cfunc_CMauiEditAcquireFocus(lua_State* luaContext);

  /**
   * Publishes the `CMauiEdit:AcquireFocus()` Lua binder.
   */
  CScrLuaInitForm* func_CMauiEditAcquireFocus_LuaFuncDef();

  /**
   * Reads one `CMauiEdit`, enables caret+keyboard focus when edit is enabled,
   * and returns self.
   */
  int cfunc_CMauiEditAcquireFocusL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CMauiEditAbandonFocusL`.
   */
  int cfunc_CMauiEditAbandonFocus(lua_State* luaContext);

  /**
   * Publishes the `CMauiEdit:AbandonFocus()` Lua binder.
   */
  CScrLuaInitForm* func_CMauiEditAbandonFocus_LuaFuncDef();

  /**
   * Reads one `CMauiEdit`, abandons keyboard focus, and returns self.
   */
  int cfunc_CMauiEditAbandonFocusL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CMauiEditSetDropShadowL`.
   */
  int cfunc_CMauiEditSetDropShadow(lua_State* luaContext);

  /**
   * Publishes the `CMauiEdit:SetDropShadow(...)` Lua binder.
   */
  CScrLuaInitForm* func_CMauiEditSetDropShadow_LuaFuncDef();

  /**
   * Reads one `CMauiEdit` plus bool arg, stores drop-shadow flag, and returns
   * self.
   */
  int cfunc_CMauiEditSetDropShadowL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CMauiEditGetStringAdvanceL`.
   */
  int cfunc_CMauiEditGetStringAdvance(lua_State* luaContext);

  /**
   * Publishes the `CMauiEdit:GetStringAdvance(...)` Lua binder.
   */
  CScrLuaInitForm* func_CMauiEditGetStringAdvance_LuaFuncDef();

  /**
   * Reads one `CMauiEdit` plus string arg and returns measured text advance
   * from edit font lane.
   */
  int cfunc_CMauiEditGetStringAdvanceL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_InternalCreateBitmapL`.
   */
  int cfunc_InternalCreateBitmap(lua_State* luaContext);

  /**
   * Publishes the global `InternalCreateBitmap(...)` Lua binder.
   */
  CScrLuaInitForm* func_InternalCreateBitmap_LuaFuncDef();

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_InternalCreateFrameL`.
   */
  int cfunc_InternalCreateFrame(lua_State* luaContext);

  /**
   * Publishes the global `InternalCreateFrame(luaobj)` Lua binder.
   */
  CScrLuaInitForm* func_InternalCreateFrame_LuaFuncDef();

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_InternalCreateDraggerL`.
   */
  int cfunc_InternalCreateDragger(lua_State* luaContext);

  /**
   * Publishes the global `InternalCreateDragger(luaobj)` Lua binder.
   */
  CScrLuaInitForm* func_InternalCreateDragger_LuaFuncDef();

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_InternalCreateBorderL`.
   */
  int cfunc_InternalCreateBorder(lua_State* luaContext);

  /**
   * Publishes the global `InternalCreateBorder(...)` Lua binder.
   */
  CScrLuaInitForm* func_InternalCreateBorder_LuaFuncDef();

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_InternalCreateEditL`.
   */
  int cfunc_InternalCreateEdit(lua_State* luaContext);

  /**
   * Publishes the global `InternalCreateEdit(...)` Lua binder.
   */
  CScrLuaInitForm* func_InternalCreateEdit_LuaFuncDef();

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_InternalCreateGroupL`.
   */
  int cfunc_InternalCreateGroup(lua_State* luaContext);

  /**
   * Publishes the global `InternalCreateGroup(...)` Lua binder.
   */
  CScrLuaInitForm* func_InternalCreateGroup_LuaFuncDef();

  /**
   * Reads `(luaobj,parent)`, constructs one group control, dispatches `OnInit`,
   * and pushes the created control object.
   */
  int cfunc_InternalCreateGroupL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_InternalCreateHistogramL`.
   */
  int cfunc_InternalCreateHistogram(lua_State* luaContext);

  /**
   * Publishes the global `InternalCreateHistogram(...)` Lua binder.
   */
  CScrLuaInitForm* func_InternalCreateHistogram_LuaFuncDef();

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_InternalCreateScrollbarL`.
   */
  int cfunc_InternalCreateScrollbar(lua_State* luaContext);

  /**
   * Publishes the global `InternalCreateScrollbar(...)` Lua binder.
   */
  CScrLuaInitForm* func_InternalCreateScrollbar_LuaFuncDef();

  /**
   * Reads `(luaobj,parent,axisText)`, constructs one scrollbar control,
   * dispatches `OnInit`, and pushes the created control object.
   */
  int cfunc_InternalCreateScrollbarL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_InternalCreateItemListL`.
   */
  int cfunc_InternalCreateItemList(lua_State* luaContext);

  /**
   * Publishes the global `InternalCreateItemList(...)` Lua binder.
   */
  CScrLuaInitForm* func_InternalCreateItemList_LuaFuncDef();

  /**
   * Reads `(luaobj,parent)`, constructs one `CMauiItemList`, dispatches
   * `OnInit`, and pushes the created control object.
   */
  int cfunc_InternalCreateItemListL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_InternalCreateMeshL`.
   */
  int cfunc_InternalCreateMesh(lua_State* luaContext);

  /**
   * Publishes the global `InternalCreateMesh(...)` Lua binder.
   */
  CScrLuaInitForm* func_InternalCreateMesh_LuaFuncDef();

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_InternalCreateMovieL`.
   */
  int cfunc_InternalCreateMovie(lua_State* luaContext);

  /**
   * Publishes the global `InternalCreateMovie(...)` Lua binder.
   */
  CScrLuaInitForm* func_InternalCreateMovie_LuaFuncDef();

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_InternalCreateTextL`.
   */
  int cfunc_InternalCreateText(lua_State* luaContext);

  /**
   * Publishes the global `InternalCreateText(...)` Lua binder.
   */
  CScrLuaInitForm* func_InternalCreateText_LuaFuncDef();

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_InternalCreateWldUIProviderL`.
   */
  int cfunc_InternalCreateWldUIProvider(lua_State* luaContext);

  /**
   * Publishes the global `InternalCreateWldUIProvider(luaobj)` Lua binder.
   */
  CScrLuaInitForm* func_InternalCreateWldUIProvider_LuaFuncDef();

  /**
   * Constructs one `CLuaWldUIProvider` from a Lua object lane, pushes the
   * created script object, and updates global provider ownership.
   */
  int cfunc_InternalCreateWldUIProviderL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_InternalCreateWorldMeshL`.
   */
  int cfunc_InternalCreateWorldMesh(lua_State* luaContext);

  /**
   * Publishes the global `InternalCreateWorldMesh(luaobj)` Lua binder.
   */
  CScrLuaInitForm* func_InternalCreateWorldMesh_LuaFuncDef();

  /**
   * Constructs one `CUIWorldMesh` from a Lua object lane and pushes the
   * created script object.
   */
  int cfunc_InternalCreateWorldMeshL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CMauiItemListSetNewFontL`.
   */
  int cfunc_CMauiItemListSetNewFont(lua_State* luaContext);

  /**
   * Publishes the `CMauiItemList:SetNewFont(...)` Lua binder.
   */
  CScrLuaInitForm* func_CMauiItemListSetNewFont_LuaFuncDef();

  /**
   * Reads one `CMauiItemList` plus `(family, pointsize)`, creates one font,
   * and applies it to item-list runtime state.
   */
  int cfunc_CMauiItemListSetNewFontL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CMauiItemListAddItemL`.
   */
  int cfunc_CMauiItemListAddItem(lua_State* luaContext);

  /**
   * Publishes the `CMauiItemList:AddItem(...)` Lua binder.
   */
  CScrLuaInitForm* func_CMauiItemListAddItem_LuaFuncDef();

  /**
   * Reads one `CMauiItemList` plus string arg and appends one item.
   */
  int cfunc_CMauiItemListAddItemL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CMauiItemListModifyItemL`.
   */
  int cfunc_CMauiItemListModifyItem(lua_State* luaContext);

  /**
   * Publishes the `CMauiItemList:ModifyItem(...)` Lua binder.
   */
  CScrLuaInitForm* func_CMauiItemListModifyItem_LuaFuncDef();

  /**
   * Reads one `CMauiItemList` plus `(index,text)` and updates one list item
   * when the provided index is non-negative.
   */
  int cfunc_CMauiItemListModifyItemL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CMauiItemListDeleteItemL`.
   */
  int cfunc_CMauiItemListDeleteItem(lua_State* luaContext);

  /**
   * Publishes the `CMauiItemList:DeleteItem(...)` Lua binder.
   */
  CScrLuaInitForm* func_CMauiItemListDeleteItem_LuaFuncDef();

  /**
   * Reads one `CMauiItemList` plus one index and deletes that item when index
   * is non-negative.
   */
  int cfunc_CMauiItemListDeleteItemL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CMauiItemListDeleteAllItemsL`.
   */
  int cfunc_CMauiItemListDeleteAllItems(lua_State* luaContext);

  /**
   * Publishes the `CMauiItemList:DeleteAllItems()` Lua binder.
   */
  CScrLuaInitForm* func_CMauiItemListDeleteAllItems_LuaFuncDef();

  /**
   * Clears all item lanes and resets current selection to no-selection.
   */
  int cfunc_CMauiItemListDeleteAllItemsL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CMauiItemListGetSelectionL`.
   */
  int cfunc_CMauiItemListGetSelection(lua_State* luaContext);

  /**
   * Publishes the `CMauiItemList:GetSelection()` Lua binder.
   */
  CScrLuaInitForm* func_CMauiItemListGetSelection_LuaFuncDef();

  /**
   * Reads one `CMauiItemList` and pushes current selected-index lane.
   */
  int cfunc_CMauiItemListGetSelectionL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CMauiItemListSetNewColorsL`.
   */
  int cfunc_CMauiItemListSetNewColors(lua_State* luaContext);

  /**
   * Publishes the `CMauiItemList:SetNewColors(...)` Lua binder.
   */
  CScrLuaInitForm* func_CMauiItemListSetNewColors_LuaFuncDef();

  /**
   * Reads one `CMauiItemList` plus optional color lanes and updates the
   * item-list color palette runtime fields.
   */
  int cfunc_CMauiItemListSetNewColorsL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CMauiItemListSetSelectionL`.
   */
  int cfunc_CMauiItemListSetSelection(lua_State* luaContext);

  /**
   * Publishes the `CMauiItemList:SetSelection(...)` Lua binder.
   */
  CScrLuaInitForm* func_CMauiItemListSetSelection_LuaFuncDef();

  /**
   * Reads one `CMauiItemList` plus integer index and updates the current
   * selection lane when the index is in range.
   */
  int cfunc_CMauiItemListSetSelectionL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CMauiItemListGetItemL`.
   */
  int cfunc_CMauiItemListGetItem(lua_State* luaContext);

  /**
   * Publishes the `CMauiItemList:GetItem(...)` Lua binder.
   */
  CScrLuaInitForm* func_CMauiItemListGetItem_LuaFuncDef();

  /**
   * Reads one `CMauiItemList` plus integer index and returns the selected item
   * string lane to Lua.
   */
  int cfunc_CMauiItemListGetItemL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CMauiItemListGetItemCountL`.
   */
  int cfunc_CMauiItemListGetItemCount(lua_State* luaContext);

  /**
   * Publishes the `CMauiItemList:GetItemCount()` Lua binder.
   */
  CScrLuaInitForm* func_CMauiItemListGetItemCount_LuaFuncDef();

  /**
   * Reads one `CMauiItemList` and returns its current item count.
   */
  int cfunc_CMauiItemListGetItemCountL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CMauiItemListEmptyL`.
   */
  int cfunc_CMauiItemListEmpty(lua_State* luaContext);

  /**
   * Publishes the `CMauiItemList:Empty()` Lua binder.
   */
  CScrLuaInitForm* func_CMauiItemListEmpty_LuaFuncDef();

  /**
   * Reads one `CMauiItemList` and returns whether the item storage is empty.
   */
  int cfunc_CMauiItemListEmptyL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CMauiItemListScrollToTopL`.
   */
  int cfunc_CMauiItemListScrollToTop(lua_State* luaContext);

  /**
   * Publishes the `CMauiItemList:ScrollToTop()` Lua binder.
   */
  CScrLuaInitForm* func_CMauiItemListScrollToTop_LuaFuncDef();

  /**
   * Reads one `CMauiItemList` and scrolls to top.
   */
  int cfunc_CMauiItemListScrollToTopL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CMauiListItemScrollToBottomL`.
   */
  int cfunc_CMauiListItemScrollToBottom(lua_State* luaContext);

  /**
   * Publishes the `CMauiItemList:ScrollToBottom()` Lua binder.
   */
  CScrLuaInitForm* func_CMauiListItemScrollToBottom_LuaFuncDef();

  /**
   * Reads one `CMauiItemList` and scrolls to bottom.
   */
  int cfunc_CMauiListItemScrollToBottomL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CMauiItemListShowItemL`.
   */
  int cfunc_CMauiItemListShowItem(lua_State* luaContext);

  /**
   * Publishes the `CMauiItemList:ShowItem(index)` Lua binder.
   */
  CScrLuaInitForm* func_CMauiItemListShowItem_LuaFuncDef();

  /**
   * Reads one `CMauiItemList` plus integer index and scrolls when that row is
   * outside the current visible range.
   */
  int cfunc_CMauiItemListShowItemL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CMauiItemListGetRowHeightL`.
   */
  int cfunc_CMauiItemListGetRowHeight(lua_State* luaContext);

  /**
   * Publishes the `CMauiItemList:GetRowHeight()` Lua binder.
   */
  CScrLuaInitForm* func_CMauiItemListGetRowHeight_LuaFuncDef();

  /**
   * Reads one `CMauiItemList` and returns line height from font metrics.
   */
  int cfunc_CMauiItemListGetRowHeightL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CMauiItemListShowMouseoverItemL`.
   */
  int cfunc_CMauiItemListShowMouseoverItem(lua_State* luaContext);

  /**
   * Publishes the `CMauiItemList:ShowMouseoverItem(bool)` Lua binder.
   */
  CScrLuaInitForm* func_CMauiItemListShowMouseoverItem_LuaFuncDef();

  /**
   * Reads one `CMauiItemList` plus boolean and toggles hover-item highlight.
   */
  int cfunc_CMauiItemListShowMouseoverItemL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CMauiItemListShowSelectionL`.
   */
  int cfunc_CMauiItemListShowSelection(lua_State* luaContext);

  /**
   * Publishes the `CMauiItemList:ShowSelection(bool)` Lua binder.
   */
  CScrLuaInitForm* func_CMauiItemListShowSelection_LuaFuncDef();

  /**
   * Reads one `CMauiItemList` plus boolean and toggles selection highlight.
   */
  int cfunc_CMauiItemListShowSelectionL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CMauiItemListNeedsScrollBarL`.
   */
  int cfunc_CMauiItemListNeedsScrollBar(lua_State* luaContext);

  /**
   * Publishes the `CMauiItemList:NeedsScrollBar()` Lua binder.
   */
  CScrLuaInitForm* func_CMauiItemListNeedsScrollBar_LuaFuncDef();

  /**
   * Reads one `CMauiItemList` and returns whether visible rows are fewer than
   * total item count.
   */
  int cfunc_CMauiItemListNeedsScrollBarL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CMauiItemListGetStringAdvanceL`.
   */
  int cfunc_CMauiItemListGetStringAdvance(lua_State* luaContext);

  /**
   * Publishes the `CMauiItemList:GetStringAdvance(...)` Lua binder.
   */
  CScrLuaInitForm* func_CMauiItemListGetStringAdvance_LuaFuncDef();

  /**
   * Reads one `CMauiItemList` plus string arg and returns measured text
   * advance from the item-list font lane.
   */
  int cfunc_CMauiItemListGetStringAdvanceL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to `cfunc_CMauiMeshSetMeshL`.
   */
  int cfunc_CMauiMeshSetMesh(lua_State* luaContext);

  /**
   * Publishes the `CMauiMesh:SetMesh(...)` Lua binder.
   */
  CScrLuaInitForm* func_CMauiMeshSetMesh_LuaFuncDef();

  /**
   * Reads one `CMauiMesh` plus mesh-path string and calls `SetMesh`.
   */
  int cfunc_CMauiMeshSetMeshL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CMauiMeshSetOrientationL`.
   */
  int cfunc_CMauiMeshSetOrientation(lua_State* luaContext);

  /**
   * Publishes the `CMauiMesh:SetOrientation(...)` Lua binder.
   */
  CScrLuaInitForm* func_CMauiMeshSetOrientation_LuaFuncDef();

  /**
   * Reads one `CMauiMesh` plus quaternion arg and stores mesh orientation.
   */
  int cfunc_CMauiMeshSetOrientationL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CMauiMovieInternalSetL`.
   */
  int cfunc_CMauiMovieInternalSet(lua_State* luaContext);

  /**
   * Publishes the `CMauiMovie:InternalSet(...)` Lua binder.
   */
  CScrLuaInitForm* func_CMauiMovieInternalSet_LuaFuncDef();

  /**
   * Reads one `CMauiMovie` plus filename string, calls `LoadFile`, and returns
   * one boolean success lane.
   */
  int cfunc_CMauiMovieInternalSetL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to `cfunc_CMauiMovieLoopL`.
   */
  int cfunc_CMauiMovieLoop(lua_State* luaContext);

  /**
   * Publishes the `CMauiMovie:Loop(...)` Lua binder.
   */
  CScrLuaInitForm* func_CMauiMovieLoop_LuaFuncDef();

  /**
   * Reads one `CMauiMovie` plus bool and updates loop state.
   */
  int cfunc_CMauiMovieLoopL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to `cfunc_CMauiMoviePlayL`.
   */
  int cfunc_CMauiMoviePlay(lua_State* luaContext);

  /**
   * Publishes the `CMauiMovie:Play()` Lua binder.
   */
  CScrLuaInitForm* func_CMauiMoviePlay_LuaFuncDef();

  /**
   * Reads one `CMauiMovie` and starts playback.
   */
  int cfunc_CMauiMoviePlayL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to `cfunc_CMauiMovieStopL`.
   */
  int cfunc_CMauiMovieStop(lua_State* luaContext);

  /**
   * Publishes the `CMauiMovie:Stop()` Lua binder.
   */
  CScrLuaInitForm* func_CMauiMovieStop_LuaFuncDef();

  /**
   * Reads one `CMauiMovie` and stops playback.
   */
  int cfunc_CMauiMovieStopL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CMauiMovieIsLoadedL`.
   */
  int cfunc_CMauiMovieIsLoaded(lua_State* luaContext);

  /**
   * Publishes the `CMauiMovie:IsLoaded()` Lua binder.
   */
  CScrLuaInitForm* func_CMauiMovieIsLoaded_LuaFuncDef();

  /**
   * Reads one `CMauiMovie` and returns its load state.
   */
  int cfunc_CMauiMovieIsLoadedL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CMauiMovieGetNumFramesL`.
   */
  int cfunc_CMauiMovieGetNumFrames(lua_State* luaContext);

  /**
   * Publishes the `CMauiMovie:GetNumFrames()` Lua binder.
   */
  CScrLuaInitForm* func_CMauiMovieGetNumFrames_LuaFuncDef();

  /**
   * Reads one `CMauiMovie` and returns frame count.
   */
  int cfunc_CMauiMovieGetNumFramesL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CMauiMovieGetFrameRateL`.
   */
  int cfunc_CMauiMovieGetFrameRate(lua_State* luaContext);

  /**
   * Publishes the `CMauiMovie:GetFrameRate()` Lua binder.
   */
  CScrLuaInitForm* func_CMauiMovieGetFrameRate_LuaFuncDef();

  /**
   * Reads one `CMauiMovie` and returns frame rate.
   */
  int cfunc_CMauiMovieGetFrameRateL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CMauiScrollbarSetScrollableL`.
   */
  int cfunc_CMauiScrollbarSetScrollable(lua_State* luaContext);

  /**
   * Publishes the `CMauiScrollbar:SetScrollable(...)` Lua binder.
   */
  CScrLuaInitForm* func_CMauiScrollbarSetScrollable_LuaFuncDef();

  /**
   * Reads one scrollbar and one control and binds scroll target.
   */
  int cfunc_CMauiScrollbarSetScrollableL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CMauiScrollbarSetNewTexturesL`.
   */
  int cfunc_CMauiScrollbarSetNewTextures(lua_State* luaContext);

  /**
   * Publishes the `CMauiScrollbar:SetNewTextures(...)` Lua binder.
   */
  CScrLuaInitForm* func_CMauiScrollbarSetNewTextures_LuaFuncDef();

  /**
   * Reads one `CMauiScrollbar` plus four optional texture-path lanes and forwards resolved textures (with warning-color
   * fallbacks) to `CMauiScrollbar::SetTextures`.
   */
  int cfunc_CMauiScrollbarSetNewTexturesL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CMauiScrollbarDoScrollLinesL`.
   */
  int cfunc_CMauiScrollbarDoScrollLines(lua_State* luaContext);

  /**
   * Publishes the `CMauiScrollbar:DoScrollLines(...)` Lua binder.
   */
  CScrLuaInitForm* func_CMauiScrollbarDoScrollLines_LuaFuncDef();

  /**
   * Reads one `CMauiScrollbar` plus numeric amount and forwards line-scroll to
   * its current scrollable control lane.
   */
  int cfunc_CMauiScrollbarDoScrollLinesL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CMauiScrollbarDoScrollPagesL`.
   */
  int cfunc_CMauiScrollbarDoScrollPages(lua_State* luaContext);

  /**
   * Publishes the `CMauiScrollbar:DoScrollPages(...)` Lua binder.
   */
  CScrLuaInitForm* func_CMauiScrollbarDoScrollPages_LuaFuncDef();

  /**
   * Reads one `CMauiScrollbar` plus numeric amount and forwards page-scroll to
   * its current scrollable control lane.
   */
  int cfunc_CMauiScrollbarDoScrollPagesL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CMauiTextSetNewFontL`.
   */
  int cfunc_CMauiTextSetNewFont(lua_State* luaContext);

  /**
   * Publishes the `CMauiText:SetNewFont(...)` Lua binder.
   */
  CScrLuaInitForm* func_CMauiTextSetNewFont_LuaFuncDef();

  /**
   * Reads one `CMauiText` plus `(family, pointsize)`, creates one font, and
   * applies it to text runtime lanes.
   */
  int cfunc_CMauiTextSetNewFontL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to `cfunc_CMauiTextGetTextL`.
   */
  int cfunc_CMauiTextGetText(lua_State* luaContext);

  /**
   * Publishes the `CMauiText:GetText()` Lua binder.
   */
  CScrLuaInitForm* func_CMauiTextGetText_LuaFuncDef();

  /**
   * Reads one `CMauiText` and returns its current text lane.
   */
  int cfunc_CMauiTextGetTextL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CMauiTextSetNewColorL`.
   */
  int cfunc_CMauiTextSetNewColor(lua_State* luaContext);

  /**
   * Publishes the `CMauiText:SetNewColor(...)` Lua binder.
   */
  CScrLuaInitForm* func_CMauiTextSetNewColor_LuaFuncDef();

  /**
   * Reads one `CMauiText` plus color arg and updates text color lane.
   */
  int cfunc_CMauiTextSetNewColorL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CMauiTextSetDropShadowL`.
   */
  int cfunc_CMauiTextSetDropShadow(lua_State* luaContext);

  /**
   * Publishes the `CMauiText:SetDropShadow(...)` Lua binder.
   */
  CScrLuaInitForm* func_CMauiTextSetDropShadow_LuaFuncDef();

  /**
   * Additions made in our engine implementation: draw scale of a text control, and
   * fonts from mods (issue #304).
   */
  int cfunc_CMauiTextSetTextScale(lua_State* luaContext);
  int cfunc_CMauiTextSetTextScaleL(LuaPlus::LuaState* state);
  CScrLuaInitForm* func_CMauiTextSetTextScale_LuaFuncDef();
  int cfunc_CMauiTextGetTextScale(lua_State* luaContext);
  int cfunc_CMauiTextGetTextScaleL(LuaPlus::LuaState* state);
  CScrLuaInitForm* func_CMauiTextGetTextScale_LuaFuncDef();
  int cfunc_CMauiTextSetEllipsis(lua_State* luaContext);
  int cfunc_CMauiTextSetEllipsisL(LuaPlus::LuaState* state);
  CScrLuaInitForm* func_CMauiTextSetEllipsis_LuaFuncDef();
  int cfunc_LoadFont(lua_State* luaContext);
  int cfunc_LoadFontL(LuaPlus::LuaState* state);
  CScrLuaInitForm* func_LoadFont_LuaFuncDef();

  /**
   * Reads one `CMauiText` plus bool and updates drop-shadow lane.
   */
  int cfunc_CMauiTextSetDropShadowL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CMauiTextSetCenteredHorizontallyL`.
   */
  int cfunc_CMauiTextSetCenteredHorizontally(lua_State* luaContext);

  /**
   * Publishes the `CMauiText:SetCenteredHorizontally(...)` Lua binder.
   */
  CScrLuaInitForm* func_CMauiTextSetCenteredHorizontally_LuaFuncDef();

  /**
   * Reads one `CMauiText` plus bool and updates horizontal-centering lane.
   */
  int cfunc_CMauiTextSetCenteredHorizontallyL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CMauiTextSetCenteredVerticallyL`.
   */
  int cfunc_CMauiTextSetCenteredVertically(lua_State* luaContext);

  /**
   * Publishes the `CMauiText:SetCenteredVertically(...)` Lua binder.
   */
  CScrLuaInitForm* func_CMauiTextSetCenteredVertically_LuaFuncDef();

  /**
   * Reads one `CMauiText` plus bool and updates vertical-centering lane.
   */
  int cfunc_CMauiTextSetCenteredVerticallyL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CMauiTextSetNewClipToWidthL`.
   */
  int cfunc_CMauiTextSetNewClipToWidth(lua_State* luaContext);

  /**
   * Publishes the `CMauiText:SetNewClipToWidth(...)` Lua binder.
   */
  CScrLuaInitForm* func_CMauiTextSetNewClipToWidth_LuaFuncDef();

  /**
   * Reads one `CMauiText` plus bool and updates clip-to-width lane.
   */
  int cfunc_CMauiTextSetNewClipToWidthL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to `cfunc_CMauiTextSetTextL`.
   */
  int cfunc_CMauiTextSetText(lua_State* luaContext);

  /**
   * Publishes the `CMauiText:SetText(...)` Lua binder.
   */
  CScrLuaInitForm* func_CMauiTextSetText_LuaFuncDef();

  /**
   * Reads one `CMauiText` plus text string and updates control text and
   * cached text advance.
   */
  int cfunc_CMauiTextSetTextL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CMauiTextGetStringAdvanceL`.
   */
  int cfunc_CMauiTextGetStringAdvance(lua_State* luaContext);

  /**
   * Publishes the `CMauiText:GetStringAdvance(...)` Lua binder.
   */
  CScrLuaInitForm* func_CMauiTextGetStringAdvance_LuaFuncDef();

  /**
   * Reads one `CMauiText` plus string arg and returns measured text advance
   * from the text-control font lane.
   */
  int cfunc_CMauiTextGetStringAdvanceL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_InternalCreateMapPreviewL`.
   */
  int cfunc_InternalCreateMapPreview(lua_State* luaContext);

  /**
   * Publishes the global `InternalCreateMapPreview(...)` Lua binder.
   */
  CScrLuaInitForm* func_InternalCreateMapPreview_LuaFuncDef();

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CUIMapPreviewSetTextureL`.
   */
  int cfunc_CUIMapPreviewSetTexture(lua_State* luaContext);

  /**
   * Publishes the `CUIMapPreview:SetTexture(...)` Lua binder.
   */
  CScrLuaInitForm* func_CUIMapPreviewSetTexture_LuaFuncDef();

  /**
   * Reads one `CUIMapPreview` plus texture-path string and returns one success
   * boolean from `CUIMapPreview::SetTexture`.
   */
  int cfunc_CUIMapPreviewSetTextureL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CUIMapPreviewSetTextureFromMapL`.
   */
  int cfunc_CUIMapPreviewSetTextureFromMap(lua_State* luaContext);

  /**
   * Publishes the `CUIMapPreview:SetTextureFromMap(...)` Lua binder.
   */
  CScrLuaInitForm* func_CUIMapPreviewSetTextureFromMap_LuaFuncDef();

  /**
   * Reads one `CUIMapPreview` plus map-path string and returns one success
   * boolean from `CUIMapPreview::SetTextureFromMap`.
   */
  int cfunc_CUIMapPreviewSetTextureFromMapL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CUIMapPreviewClearTextureL`.
   */
  int cfunc_CUIMapPreviewClearTexture(lua_State* luaContext);

  /**
   * Publishes the `CUIMapPreview:ClearTexture()` Lua binder.
   */
  CScrLuaInitForm* func_CUIMapPreviewClearTexture_LuaFuncDef();

  /**
   * Reads one `CUIMapPreview` and clears its currently bound preview texture.
   */
  int cfunc_CUIMapPreviewClearTextureL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to `cfunc_SetFrontEndDataL`.
   */
  int cfunc_SetFrontEndData(lua_State* luaContext);

  /**
   * Publishes the global `SetFrontEndData(...)` Lua binder.
   */
  CScrLuaInitForm* func_SetFrontEndData_LuaFuncDef();

  /**
   * Copies caller key/data lanes into user-state global `FrontEndData`.
   */
  int cfunc_SetFrontEndDataL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to `cfunc_GetFrontEndDataL`.
   */
  int cfunc_GetFrontEndData(lua_State* luaContext);

  /**
   * Publishes the global `GetFrontEndData(...)` Lua binder.
   */
  CScrLuaInitForm* func_GetFrontEndData_LuaFuncDef();

  /**
   * Resolves one key from caller Lua state against user-state `FrontEndData`
   * and pushes the copied lookup result back to caller state.
   */
  int cfunc_GetFrontEndDataL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to `cfunc_GetCursorL`.
   */
  int cfunc_GetCursor(lua_State* luaContext);

  /**
   * Publishes the global `GetCursor()` Lua binder.
   */
  CScrLuaInitForm* func_GetCursor_LuaFuncDef();

  /**
   * Returns active UI cursor script object when present; otherwise pushes `nil`.
   */
  int cfunc_GetCursorL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_SetUIControlsAlphaL`.
   */
  int cfunc_SetUIControlsAlpha(lua_State* luaContext);

  /**
   * Publishes the global `SetUIControlsAlpha(float)` Lua binder.
   */
  CScrLuaInitForm* func_SetUIControlsAlpha_LuaFuncDef();

  /**
   * Reads one float arg and updates active UI manager controls-alpha lane.
   */
  int cfunc_SetUIControlsAlphaL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_GetUIControlsAlphaL`.
   */
  int cfunc_GetUIControlsAlpha(lua_State* luaContext);

  /**
   * Publishes the global `GetUIControlsAlpha()` Lua binder.
   */
  CScrLuaInitForm* func_GetUIControlsAlpha_LuaFuncDef();

  /**
   * Reads active UI controls-alpha lane and pushes it, or `nil` if unavailable.
   */
  int cfunc_GetUIControlsAlphaL(LuaPlus::LuaState* state);

  /**
   * Publishes the global `FlushEvents()` Lua binder metadata.
   */
  CScrLuaInitForm* func_FlushEvents_LuaFuncDef();

  CScrLuaInitForm* register_FlushEvents_LuaFuncDef();

  /**
   * Unwraps the raw Lua callback context and forwards to
   * `cfunc_CUIWorldViewZoomScaleL`.
   */
  int cfunc_CUIWorldViewZoomScale(lua_State* luaContext);

  /**
   * Publishes the `CUIWorldView:ZoomScale(...)` Lua binder.
   */
  CScrLuaInitForm* func_CUIWorldViewZoomScale_LuaFuncDef();

  /**
   * Reads `CUIWorldView:ZoomScale` Lua args and forwards anchor and wheel
   * zoom lanes into the active world-view camera.
   */
  int cfunc_CUIWorldViewZoomScaleL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to `cfunc_UnProjectL`.
   */
  int cfunc_UnProject(lua_State* luaContext);

  /**
   * Publishes the global `UnProject(self, screenPos)` Lua binder.
   */
  CScrLuaInitForm* func_UnProject_LuaFuncDef();

  /**
   * Resolves one world-view camera and converts a screen-space `Vector2` into
   * a world-space `Vector3` surface point.
   */
  int cfunc_UnProjectL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CUIWorldViewProjectL`.
   */
  int cfunc_CUIWorldViewProject(lua_State* luaContext);

  /**
   * Publishes the `CUIWorldView:Project(self, worldPos)` Lua binder.
   */
  CScrLuaInitForm* func_CUIWorldViewProject_LuaFuncDef();

  /**
   * Projects one world-space `Vector3` into world-view control-space
   * coordinates and returns one `Vector2` (or nil when camera is absent).
   */
  int cfunc_CUIWorldViewProjectL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CUIWorldViewSetCartographicL`.
   */
  int cfunc_CUIWorldViewSetCartographic(lua_State* luaContext);

  /**
   * Publishes the `CUIWorldView:SetCartographic(bool)` Lua binder.
   */
  CScrLuaInitForm* func_CUIWorldViewSetCartographic_LuaFuncDef();

  /**
   * Updates one world-view orthographic/cartographic render mode flag.
   */
  int cfunc_CUIWorldViewSetCartographicL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CUIWorldViewIsCartographicL`.
   */
  int cfunc_CUIWorldViewIsCartographic(lua_State* luaContext);

  /**
   * Publishes the `CUIWorldView:IsCartographic()` Lua binder.
   */
  CScrLuaInitForm* func_CUIWorldViewIsCartographic_LuaFuncDef();

  /**
   * Returns whether one world-view currently renders in orthographic mode.
   */
  int cfunc_CUIWorldViewIsCartographicL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CUIWorldViewEnableResourceRenderingL`.
   */
  int cfunc_CUIWorldViewEnableResourceRendering(lua_State* luaContext);

  /**
   * Publishes the `CUIWorldView:EnableResourceRendering(bool)` Lua binder.
   */
  CScrLuaInitForm* func_CUIWorldViewEnableResourceRendering_LuaFuncDef();

  /**
   * Updates one world-view resource-rendering enable flag.
   */
  int cfunc_CUIWorldViewEnableResourceRenderingL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CUIWorldViewIsResourceRenderingEnabledL`.
   */
  int cfunc_CUIWorldViewIsResourceRenderingEnabled(lua_State* luaContext);

  /**
   * Publishes the `CUIWorldView:IsResourceRenderingEnabled()` Lua binder.
   */
  CScrLuaInitForm* func_CUIWorldViewIsResourceRenderingEnabled_LuaFuncDef();

  /**
   * Returns whether one world-view has resource rendering enabled.
   */
  int cfunc_CUIWorldViewIsResourceRenderingEnabledL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CUIWorldViewCameraResetL`.
   */
  int cfunc_CUIWorldViewCameraReset(lua_State* luaContext);

  /**
   * Publishes the `CUIWorldView:CameraReset()` Lua binder.
   */
  CScrLuaInitForm* func_CUIWorldViewCameraReset_LuaFuncDef();

  /**
   * `CUIWorldView:__init(parent, cameraName, depth, isMiniMap, trackCamera)` Lua constructor worker: validates 4-6
   * args, extracts the parent control, resolves the minimap/track-camera options.
   */
  int cfunc_CUIWorldView__initL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to `cfunc_CUIWorldView__initL`.
   */
  int cfunc_CUIWorldView__init(lua_State* luaContext);

  /**
   * Publishes the `CUIWorldView:__init(...)` Lua constructor binder.
   */
  CScrLuaInitForm* func_CUIWorldView__init_LuaFuncDef();

  /**
   * Resets one world-view camera and returns the world-view Lua object.
   */
  int cfunc_CUIWorldViewCameraResetL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CUIWorldViewGetsGlobalCameraCommandsL`.
   */
  int cfunc_CUIWorldViewGetsGlobalCameraCommands(lua_State* luaContext);

  /**
   * Publishes the `CUIWorldView:GetsGlobalCameraCommands(bool)` Lua binder.
   */
  CScrLuaInitForm* func_CUIWorldViewGetsGlobalCameraCommands_LuaFuncDef();

  /**
   * Updates one world-view global-camera-command flag and returns the
   * world-view Lua object.
   */
  int cfunc_CUIWorldViewGetsGlobalCameraCommandsL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CUIWorldViewGetRightMouseButtonOrderL`.
   */
  int cfunc_CUIWorldViewGetRightMouseButtonOrder(lua_State* luaContext);

  /**
   * Publishes the `CUIWorldView:GetRightMouseButtonOrder()` Lua binder.
   */
  CScrLuaInitForm* func_CUIWorldViewGetRightMouseButtonOrder_LuaFuncDef();

  /**
   * Resolves the active right-click action from world-session cursor context
   * and returns the order lexical token string (or nil when no order applies).
   */
  int cfunc_CUIWorldViewGetRightMouseButtonOrderL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CUIWorldViewHasHighlightCommandL`.
   */
  int cfunc_CUIWorldViewHasHighlightCommand(lua_State* luaContext);

  /**
   * Publishes the `CUIWorldView:HasHighlightCommand()` Lua binder.
   */
  CScrLuaInitForm* func_CUIWorldViewHasHighlightCommand_LuaFuncDef();

  /**
   * Returns whether the active world-session cursor currently has one
   * highlight command id.
   */
  int cfunc_CUIWorldViewHasHighlightCommandL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CUIWorldShowConvertToPatrolCursorL`.
   */
  int cfunc_CUIWorldShowConvertToPatrolCursor(lua_State* luaContext);

  /**
   * Publishes the `CUIWorldView:ShowConvertToPatrolCursor()` Lua binder.
   */
  CScrLuaInitForm* func_CUIWorldShowConvertToPatrolCursor_LuaFuncDef();

  /**
   * Returns one world-view flag controlling patrol-convert cursor display.
   */
  int cfunc_CUIWorldShowConvertToPatrolCursorL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CUIWorldViewUnlockInputL`.
   */
  int cfunc_CUIWorldViewUnlockInput(lua_State* luaContext);

  /**
   * Publishes the `CUIWorldView:UnlockInput(camera)` Lua binder.
   */
  CScrLuaInitForm* func_CUIWorldViewUnlockInput_LuaFuncDef();

  /**
   * Decrements one world-view input-lock counter lane.
   */
  int cfunc_CUIWorldViewUnlockInputL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CUIWorldViewLockInputL`.
   */
  int cfunc_CUIWorldViewLockInput(lua_State* luaContext);

  /**
   * Publishes the `CUIWorldView:LockInput(camera)` Lua binder.
   */
  CScrLuaInitForm* func_CUIWorldViewLockInput_LuaFuncDef();

  /**
   * Increments one world-view input-lock counter lane.
   */
  int cfunc_CUIWorldViewLockInputL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CUIWorldViewIsInputLockedL`.
   */
  int cfunc_CUIWorldViewIsInputLocked(lua_State* luaContext);

  /**
   * Publishes the `CUIWorldView:IsInputLocked(camera)` Lua binder.
   */
  CScrLuaInitForm* func_CUIWorldViewIsInputLocked_LuaFuncDef();

  /**
   * Returns whether one world-view input-lock counter lane is positive.
   */
  int cfunc_CUIWorldViewIsInputLockedL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CUIWorldViewSetHighlightEnabledL`.
   */
  int cfunc_CUIWorldViewSetHighlightEnabled(lua_State* luaContext);

  /**
   * Publishes the `CUIWorldView:SetHighlightEnabled(bool)` Lua binder.
   */
  CScrLuaInitForm* func_CUIWorldViewSetHighlightEnabled_LuaFuncDef();

  /**
   * Updates one world-view highlight-enabled boolean lane.
   */
  int cfunc_CUIWorldViewSetHighlightEnabledL(LuaPlus::LuaState* state);

  /**
   * Added in our engine implementation: publishes `CUIWorldView:SetIgnoreUnits(bool)`.
   */
  CScrLuaInitForm* func_CUIWorldViewSetIgnoreUnits_LuaFuncDef();

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CLuaWldUIProviderDestroyL`.
   */
  int cfunc_CLuaWldUIProviderDestroy(lua_State* luaContext);

  /**
   * Publishes the `WldUIProvider:Destroy()` Lua binder.
   */
  CScrLuaInitForm* func_CLuaWldUIProviderDestroy_LuaFuncDef();

  /**
   * Resolves one optional world-ui provider object and destroys it when alive.
   */
  int cfunc_CLuaWldUIProviderDestroyL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to `cfunc_CUIWorldMeshDestroyL`.
   */
  int cfunc_CUIWorldMeshDestroy(lua_State* luaContext);

  /**
   * Publishes the `WorldMesh:Destroy()` Lua binder.
   */
  CScrLuaInitForm* func_CUIWorldMeshDestroy_LuaFuncDef();

  /**
   * Unwraps raw Lua callback context and forwards to `cfunc_CUIWorldMeshSetMeshL`.
   */
  int cfunc_CUIWorldMeshSetMesh(lua_State* luaContext);

  /**
   * Publishes the `WorldMesh:SetMesh(...)` Lua binder.
   */
  CScrLuaInitForm* func_CUIWorldMeshSetMesh_LuaFuncDef();

  /**
   * Unwraps raw Lua callback context and forwards to `cfunc_CUIWorldMeshSetStanceL`.
   */
  int cfunc_CUIWorldMeshSetStance(lua_State* luaContext);

  /**
   * Publishes the `WorldMesh:SetStance(...)` Lua binder.
   */
  CScrLuaInitForm* func_CUIWorldMeshSetStance_LuaFuncDef();

  /**
   * Unwraps raw Lua callback context and forwards to `cfunc_CUIWorldMeshSetHiddenL`.
   */
  int cfunc_CUIWorldMeshSetHidden(lua_State* luaContext);

  /**
   * Publishes the `WorldMesh:SetHidden(bool)` Lua binder.
   */
  CScrLuaInitForm* func_CUIWorldMeshSetHidden_LuaFuncDef();

  /**
   * Unwraps raw Lua callback context and forwards to `cfunc_CUIWorldMeshIsHiddenL`.
   */
  int cfunc_CUIWorldMeshIsHidden(lua_State* luaContext);

  /**
   * Publishes the `bool WorldMesh:IsHidden()` Lua binder.
   */
  CScrLuaInitForm* func_CUIWorldMeshIsHidden_LuaFuncDef();

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CUIWorldMeshSetAuxiliaryParameterL`.
   */
  int cfunc_CUIWorldMeshSetAuxiliaryParameter(lua_State* luaContext);

  /**
   * Publishes the `WorldMesh:SetAuxiliaryParameter(float)` Lua binder.
   */
  CScrLuaInitForm* func_CUIWorldMeshSetAuxiliaryParameter_LuaFuncDef();

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CUIWorldMeshSetFractionCompleteParameterL`.
   */
  int cfunc_CUIWorldMeshSetFractionCompleteParameter(lua_State* luaContext);

  /**
   * Publishes the `WorldMesh:SetFractionCompleteParameter(float)` Lua binder.
   */
  CScrLuaInitForm* func_CUIWorldMeshSetFractionCompleteParameter_LuaFuncDef();

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CUIWorldMeshSetFractionHealthParameterL`.
   */
  int cfunc_CUIWorldMeshSetFractionHealthParameter(lua_State* luaContext);

  /**
   * Publishes the `WorldMesh:SetFractionHealthParameter(float)` Lua binder.
   */
  CScrLuaInitForm* func_CUIWorldMeshSetFractionHealthParameter_LuaFuncDef();

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CUIWorldMeshSetLifetimeParameterL`.
   */
  int cfunc_CUIWorldMeshSetLifetimeParameter(lua_State* luaContext);

  /**
   * Publishes the `WorldMesh:SetLifetimeParameter(float)` Lua binder.
   */
  CScrLuaInitForm* func_CUIWorldMeshSetLifetimeParameter_LuaFuncDef();

  /**
   * Unwraps raw Lua callback context and forwards to `cfunc_CUIWorldMeshSetColorL`.
   */
  int cfunc_CUIWorldMeshSetColor(lua_State* luaContext);

  /**
   * Publishes the `WorldMesh:SetColor(...)` Lua binder.
   */
  CScrLuaInitForm* func_CUIWorldMeshSetColor_LuaFuncDef();

  /**
   * Unwraps raw Lua callback context and forwards to `cfunc_CUIWorldMeshSetScaleL`.
   */
  int cfunc_CUIWorldMeshSetScale(lua_State* luaContext);

  /**
   * Publishes the `WorldMesh:SetScale(...)` Lua binder.
   */
  CScrLuaInitForm* func_CUIWorldMeshSetScale_LuaFuncDef();

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CUIWorldMeshGetInterpolatedPositionL`.
   */
  int cfunc_CUIWorldMeshGetInterpolatedPosition(lua_State* luaContext);

  /**
   * Publishes the `Vector WorldMesh:GetInterpolatedPosition()` Lua binder.
   */
  CScrLuaInitForm* func_CUIWorldMeshGetInterpolatedPosition_LuaFuncDef();

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CUIWorldMeshGetInterpolatedSphereL`.
   */
  int cfunc_CUIWorldMeshGetInterpolatedSphere(lua_State* luaContext);

  /**
   * Publishes the `Vector WorldMesh:GetInterpolatedSphere()` Lua binder.
   */
  CScrLuaInitForm* func_CUIWorldMeshGetInterpolatedSphere_LuaFuncDef();

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CUIWorldMeshGetInterpolatedAlignedBoxL`.
   */
  int cfunc_CUIWorldMeshGetInterpolatedAlignedBox(lua_State* luaContext);

  /**
   * Publishes the `Vector WorldMesh:GetInterpolatedAlignedBox()` Lua binder.
   */
  CScrLuaInitForm* func_CUIWorldMeshGetInterpolatedAlignedBox_LuaFuncDef();

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CUIWorldMeshGetInterpolatedOrientedBoxL`.
   */
  int cfunc_CUIWorldMeshGetInterpolatedOrientedBox(lua_State* luaContext);

  /**
   * Publishes the `Vector WorldMesh:GetInterpolatedOrientedBox()` Lua binder.
   */
  CScrLuaInitForm* func_CUIWorldMeshGetInterpolatedOrientedBox_LuaFuncDef();

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CUIWorldMeshGetInterpolatedScrollL`.
   */
  int cfunc_CUIWorldMeshGetInterpolatedScroll(lua_State* luaContext);

  /**
   * Publishes the `Vector WorldMesh:GetInterpolatedScroll()` Lua binder.
   */
  CScrLuaInitForm* func_CUIWorldMeshGetInterpolatedScroll_LuaFuncDef();

  /**
   * Resolves one optional `CUIWorldMesh` and destroys it when still alive.
   */
  int cfunc_CUIWorldMeshDestroyL(LuaPlus::LuaState* state);

  /**
   * Updates world-mesh stance from `(position[, orientation])` by forwarding
   * one identical start/end transform to mesh-instance stance state.
   */
  int cfunc_CUIWorldMeshSetStanceL(LuaPlus::LuaState* state);

  /**
   * Writes hidden flag lane on underlying `MeshInstance`.
   */
  int cfunc_CUIWorldMeshSetHiddenL(LuaPlus::LuaState* state);

  /**
   * Pushes current hidden flag from underlying `MeshInstance`.
   */
  int cfunc_CUIWorldMeshIsHiddenL(LuaPlus::LuaState* state);

  /**
   * Writes auxiliary scalar parameter lane on underlying `MeshInstance`.
   */
  int cfunc_CUIWorldMeshSetAuxiliaryParameterL(LuaPlus::LuaState* state);

  /**
   * Writes fraction-complete scalar parameter lane on underlying `MeshInstance`.
   */
  int cfunc_CUIWorldMeshSetFractionCompleteParameterL(LuaPlus::LuaState* state);

  /**
   * Writes fraction-health scalar parameter lane on underlying `MeshInstance`.
   */
  int cfunc_CUIWorldMeshSetFractionHealthParameterL(LuaPlus::LuaState* state);

  /**
   * Writes lifetime scalar parameter lane on underlying `MeshInstance`.
   */
  int cfunc_CUIWorldMeshSetLifetimeParameterL(LuaPlus::LuaState* state);

  /**
   * Decodes one Lua color payload and writes packed color lane on underlying
   * `MeshInstance`.
   */
  int cfunc_CUIWorldMeshSetColorL(LuaPlus::LuaState* state);

  /**
   * Writes local scale vector lane on underlying `MeshInstance`.
   */
  int cfunc_CUIWorldMeshSetScaleL(LuaPlus::LuaState* state);

  /**
   * Reads one `CUIWorldMesh` and returns current interpolated world position
   * vector from underlying `MeshInstance` state.
   */
  int cfunc_CUIWorldMeshGetInterpolatedPositionL(LuaPlus::LuaState* state);

  /**
   * Reads one `CUIWorldMesh` and returns current interpolated bounding sphere
   * payload (`vector` center + `radius`) from `MeshInstance` state.
   */
  int cfunc_CUIWorldMeshGetInterpolatedSphereL(LuaPlus::LuaState* state);

  /**
   * Reads one `CUIWorldMesh` and returns current interpolated axis-aligned
   * bounds payload from `MeshInstance` state.
   */
  int cfunc_CUIWorldMeshGetInterpolatedAlignedBoxL(LuaPlus::LuaState* state);

  /**
   * Reads one `CUIWorldMesh` and returns current interpolated oriented-box
   * payload from `MeshInstance` state.
   */
  int cfunc_CUIWorldMeshGetInterpolatedOrientedBoxL(LuaPlus::LuaState* state);

  /**
   * Reads one `CUIWorldMesh` and returns current interpolated UV scroll vector
   * from underlying `MeshInstance` state.
   */
  int cfunc_CUIWorldMeshGetInterpolatedScrollL(LuaPlus::LuaState* state);

  /**
   * Publishes the cursor's engine stats (`Camera_Cursor_*`, `Camera_FocusDistance`, `Minimap_*`) for the
   * world view's camera. `CUIWorldView::UpdateSelection` calls it with the cursor it resolved.
   */
  void UIWorldViewUpdateCursorEngineStats(CUIWorldView* worldView, const moho::math::Vector3f& cursorWorldPosition);

  /**
   * Unwraps raw Lua callback context and forwards to `cfunc_CUIWorldViewGetScreenPosL`.
   */
  int cfunc_CUIWorldViewGetScreenPos(lua_State* luaContext);

  /**
   * Publishes the `CUIWorldView:GetScreenPos(unit)` Lua binder.
   */
  CScrLuaInitForm* func_CUIWorldViewGetScreenPos_LuaFuncDef();

  /**
   * Unwraps raw Lua callback context and forwards to `cfunc_IsKeyDownL`.
   */
  int cfunc_IsKeyDown(lua_State* luaContext);

  /**
   * Publishes the global `IsKeyDown(keyCode)` Lua binder.
   */
  CScrLuaInitForm* func_IsKeyDown_LuaFuncDef();

  /**
   * Resolves one `EMauiKeyCode` enum from string and pushes key-down boolean.
   */
  int cfunc_IsKeyDownL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_KeycodeMauiToMSWL`.
   */
  int cfunc_KeycodeMauiToMSW(lua_State* luaContext);

  /**
   * Publishes the global `KeycodeMauiToMSW(int)` Lua binder.
   */
  CScrLuaInitForm* func_KeycodeMauiToMSW_LuaFuncDef();

  /**
   * Converts one Maui key code to the matching MSW key code and pushes it.
   */
  int cfunc_KeycodeMauiToMSWL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_KeycodeMSWToMauiL`.
   */
  int cfunc_KeycodeMSWToMaui(lua_State* luaContext);

  /**
   * Publishes the global `KeycodeMSWToMaui(int)` Lua binder.
   */
  CScrLuaInitForm* func_KeycodeMSWToMaui_LuaFuncDef();

  /**
   * Converts one MSW key code to the matching Maui key code and pushes it.
   */
  int cfunc_KeycodeMSWToMauiL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to `cfunc_AnyInputCaptureL`.
   */
  int cfunc_AnyInputCapture(lua_State* luaContext);

  /**
   * Publishes the global `AnyInputCapture()` Lua binder.
   */
  CScrLuaInitForm* func_AnyInputCapture_LuaFuncDef();

  /**
   * Returns whether the global input-capture stack currently has any valid
   * control.
   */
  int cfunc_AnyInputCaptureL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to `cfunc_GetInputCaptureL`.
   */
  int cfunc_GetInputCapture(lua_State* luaContext);

  /**
   * Publishes the global `GetInputCapture()` Lua binder.
   */
  CScrLuaInitForm* func_GetInputCapture_LuaFuncDef();

  /**
   * Returns the top control on the global input-capture stack, or `nil` when
   * no capture exists.
   */
  int cfunc_GetInputCaptureL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to `func_AddInputCaptureL`.
   */
  int func_AddInputCapture(lua_State* luaContext);

  /**
   * Publishes the global `AddInputCapture(control)` Lua binder.
   */
  CScrLuaInitForm* func_AddInputCapture_LuaFuncDef();

  /**
   * Reads one control arg and pushes it onto the global input-capture stack.
   */
  int func_AddInputCaptureL(LuaPlus::LuaState* state);

  /**
   * Removes the first matching control from the back of the global
   * input-capture stack.
   */
  void func_RemoveInputCapture(CMauiControl* control);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_RemoveInputCaptureL`.
   */
  int cfunc_RemoveInputCapture(lua_State* luaContext);

  /**
   * Publishes the global `RemoveInputCapture(control)` Lua binder.
   */
  CScrLuaInitForm* func_RemoveInputCapture_LuaFuncDef();

  /**
   * Reads one control arg and removes it from the global input-capture stack.
   */
  int cfunc_RemoveInputCaptureL(LuaPlus::LuaState* state);

  [[nodiscard]] bool UI_InitKeyHandler();
  void UI_ClearInputCapture();
  void UI_ClearCurrentDragger();

  /**
   * One row of the UI-side factory build-queue mirror.
   */
  struct FactoryQueueDisplayItem
  {
    /**
     * Assigns the blueprint id into the embedded legacy string, stores the
     * queued count and zeroes the command-id vector's data triple.
     */
    FactoryQueueDisplayItem(const fa::string& sourceBlueprintId, std::int32_t sourceCount);

    /**
     * Copy-constructs one queue row: legacy-string assign of the blueprint id,
     * raw count copy, then legacy-vector copy of the command-id lane.
     */
    FactoryQueueDisplayItem(const FactoryQueueDisplayItem& other);

    /**
     * Releases the command-id vector buffer, clears its triple, then releases
     * the blueprint-id string buffer and restores empty SSO state.
     */
    ~FactoryQueueDisplayItem() noexcept;

    FactoryQueueDisplayItem() noexcept;
    FactoryQueueDisplayItem& operator=(const FactoryQueueDisplayItem& other);

    fa::string blueprintId;
    std::int32_t count;
    fa::vector<CmdId> commands;
  };

  using FactoryQueueDisplaySnapshot = fa::vector<FactoryQueueDisplayItem>;

  /**
   * Defined in `UiRuntimeTypes.cpp`, which owns the queue lane.
   */
  extern FactoryQueueDisplaySnapshot sCurrentBuildQueue;

  /**
   * Both offsets and the `-8` owner decode are exactly
   * `moho::WeakPtr<UserUnit>`
   * (`WeakPtrOwnerLinkOffset<UserUnit>::value == 0x08`).
   */
  extern WeakPtr<UserUnit> sCurrentBuildFactory;

  /**
   * Compacts the current build-queue window by moving the half-open tail `[sourceBegin, sCurrentBuildQueue.end)` down
   * onto `destinationBegin`, destroying the vacated tail and republishing `_Mylast`.
   */
  FactoryQueueDisplayItem** RebaseFactoryQueueRangeAndTrimTail(
    FactoryQueueDisplayItem** outBegin,
    FactoryQueueDisplayItem* destinationBegin,
    FactoryQueueDisplayItem* sourceBegin
  );

  /**
   * Defined in `UserUnit.cpp`, which owns the user command-queue and command-issue-helper layouts this walks. Declared
   * here because the queue vector it fills is the UI-owned lane above.
   */
  void RebuildFactoryQueueDisplaySnapshot(FactoryQueueDisplaySnapshot& queue, WeakPtr<UserUnit>& factoryLink);

  /**
   * Defined in `UserUnit.cpp` beside the queue-rebuild worker above.
   */
  void BuildFactoryQueueLuaTable(
    const FactoryQueueDisplaySnapshot& queue,
    LuaPlus::LuaState* state,
    LuaPlus::LuaObject* outQueueTable
  );

  /**
   * Per-beat refresh of the factory build-queue mirror: rebuilds a snapshot for the currently displayed factory.
   */
  void UI_FactoryCommandQueueHandlerBeat();

  /**
   * Invokes `/lua/ui/game/gamemain.lua:OnBeat()` and reports success/failure.
   */
  [[nodiscard]] bool UI_LuaBeat();

  /**
   * When UI state is `UIS_game`, builds one modifiers table and invokes
   * `/lua/ui/game/chat.lua:ActivateChat(modifiers)`.
   */
  void UI_ActivateChat(bool shiftDown, bool ctrlDown, bool altDown);

  /**
   * Decodes one serialized Lua payload from network chat bytes and invokes
   * `/lua/ui/game/gamemain.lua:ReceiveChat(senderName, payloadObject)`.
   */
  void func_ReceiveChat(const fa::string& senderName, const scfa::MemBuffer<const char>& data);

  /**
   * Invokes `/lua/ui/uimain.lua:StopCursorText()` through the active UI Lua
   * state.
   */
  void UI_StopCursorText();

  /**
   * Unwraps raw Lua callback context and forwards to `cfunc_AddBlinkyBoxL`.
   */
  int cfunc_AddBlinkyBox(lua_State* luaContext);

  /**
   * Publishes global `AddBlinkyBox(entityId, onTime, offTime, totalTime)` Lua
   * binder metadata.
   */
  CScrLuaInitForm* func_AddBlinkyBox_LuaFuncDef();

  /**
   * Resolves one entity id and pushes one blinky-box runtime entry with the
   * supplied on/off/total timing lanes.
   */
  int cfunc_AddBlinkyBoxL(LuaPlus::LuaState* state);

  /**
   * Allocates and links one blinky-box runtime node onto the global intrusive
   * blinky list.
   */
  void func_PushBlinkyBox(UserEntity* entity, float onTime, float offTime, float totalTime);

  /**
   * Lua callback target for `func_AddCommandFeedbackBlip_LuaFuncDef`.
   */
  int cfunc_AddCommandFeedbackBlip(lua_State* luaContext);

  /**
   * Publishes global `AddCommandFeedbackBlip(meshInfoTable, duration)` Lua
   * binder metadata.
   */
  CScrLuaInitForm* func_AddCommandFeedbackBlip_LuaFuncDef();

  /**
   * Removes expired command-feedback blip nodes from the global blip list. Notes: Binary callsites pass an unused `0`
   * dword lane.
   */
  void RemoveCommandFeedbackBlips(std::int32_t unused);

  /**
   * Advances command-feedback blip timers, destroys expired blip meshes, then
   * compacts expired nodes from the global list.
   */
  void UI_UpdateCommandFeedbackBlips(float deltaSeconds);
  void UI_DumpCurrentInputCapture();

  /**
   * Constructs one Lua event table from one raw Maui event payload and emits
   * type/mouse/key/modifier/control lanes for script callbacks.
   */
  [[nodiscard]] LuaPlus::LuaObject*
  CreateLuaEventObject(SMauiEventData* eventData, LuaPlus::LuaObject* outEvent, LuaPlus::LuaState* state);

  /**
   * True while a MAUI event is being dispatched on this thread. The dispatch walks raw control pointers -
   * `CMauiControl::PostEvent` reads a control's parent before handing the event to script.
   */
  [[nodiscard]] bool MAUI_EventDispatchInProgress() noexcept;

  [[nodiscard]] const VMatrix4& UI_IdentityMatrix();

  /*
   * Per-T canonical-template-helper binding for the engine-instantiated
   * `vector<shared_ptr<MeshInstance>>::push_back(const&)` fast/slow-path body
   * (8-byte element stride: shared_ptr `(px, pi)` pair).
   *
   * The caller calls `mMeshes.push_back(meshInstance)`.
   */
} // namespace moho
