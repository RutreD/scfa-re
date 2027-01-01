// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/render/UiBackdrop.h"
#include "moho/ui/UiMapPreviewCache.h"
#include "moho/ui/CUIManager.h"
#include "moho/ui/UiPlacement.h"
#include "scfa/core/profiling/Profiler.h"

#include <Windows.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <new>
#include <vector>

#include "scfa/core/utils/Global.h"
#include "scfa/core/utils/Logging.h"
#include "scfa/gal/RenderProfiler.h"
#include "lua/LuaGcIncremental.h"
#include "lua/LuaMemAccounting.h"
#include "lua/LuaObject.h"
#include "moho/misc/StatItem.h"
#include "moho/misc/Stats.h"
#include "moho/render/d3d/CD3DPrimBatcher.h"
#include "moho/render/font/MsdfTextGpuRenderer.h"
#include "moho/console/TConVarbool.h"
#include "moho/lua/CScrLuaInitForm.h"
#include "moho/lua/CScrLuaObjectFactory.h"
#include "moho/app/FrameSpaces.h"
#include "moho/app/UserWorkerPool.h"
#include "platform/Window.h"
#include "scfa/gal/LongFrameLog.h"
#include "moho/sim/CWldSession.h"
#include "moho/ui/EMauiKeyCodeTypeInfo.h"
#include "moho/ui/TouchMouse.h"
#include "moho/ui/UiBusy.h"
#include "moho/ui/UiGameEvents.h"
#include "moho/ui/UiDisplayScale.h"
#include "moho/ui/UiShapeFallback.h"
#include "moho/ui/UiTransition.h"

namespace moho
{
  bool ui_ParallelMark = true;
  TConVar<bool> gTConVar_ui_ParallelMark(
    "ui_ParallelMark",
    "Mark UI Lua objects on CUserWorkerPool worker threads during garbage collection.",
    &ui_ParallelMark
  );

  bool ui_ParallelSweep = true;
  TConVar<bool> gTConVar_ui_ParallelSweep(
    "ui_ParallelSweep",
    "Sweep UI Lua objects on CUserWorkerPool worker threads during garbage collection.",
    &ui_ParallelSweep
  );

  bool ui_IdleGC = true;
  TConVar<bool>
    gTConVar_ui_IdleGC("ui_IdleGC", "Defer periodic UI Lua GC to the post-present frame idle window.", &ui_IdleGC);

  static bool sPendingUiGc = false;
  static float sPendingUiGcSeconds = 0.0f; // Added in our engine implementation: the incremental frame share's time

  struct UserGcDispatcherRegistrar
  {
    UserGcDispatcherRegistrar()
    {
      RegisterUserGcDispatcher(
        {[](std::size_t count, std::size_t grain, void (*fn)(void*, std::size_t, std::size_t), void* context) {
        CUserWorkerPool::Get().Run(count, grain, fn, context);
      },
         // Off the main thread (the scenario loader's blueprint state) the collection runs
         // serially: it would share the pool and the GC's user-side scratch with the UI's.
         []() {
        return CUserWorkerPool::IsDispatcherThread() ? CUserWorkerPool::ConfiguredWorkerCount() : 0u;
      },
         &ui_ParallelMark,
         &ui_ParallelSweep}
      );
    }
  } gUserGcDispatcherRegistrar;
} // namespace moho

namespace
{

  /**
   * Frames whose owning reference was dropped while a MAUI event was being
   * dispatched. Released by `ReleaseRetiredFrames` on the next UI tick.
   */
  std::vector<std::shared_ptr<moho::CMauiFrame>> gRetiredFrames;

  /**
   * Releases one half-open range of `boost::shared_ptr<CMauiFrame>` elements.
   */
  void ReleaseFrameSharedPtrRange(
    std::shared_ptr<moho::CMauiFrame>* begin,
    std::shared_ptr<moho::CMauiFrame>* end
  )
  {
    // Dropping the last owner here runs ~CMauiFrame inline. That is safe on a
    // tick, but not from script: `SetNewLuaState` is reached from Lua - the
    // splash calls EngineStartFrontEndUI from a control's HandleEvent - and the
    // event dispatch that got us there still holds raw pointers into this
    // frame. `CMauiControl::PostEvent` reads a control's parent *before* running
    // the handler and dispatches to it *after*, so freeing the frame here makes
    // that dispatch a virtual call through a released object. ~CMauiFrame would
    // also delete the window-library event mapper whose method is currently on the stack.
    //
    // The engine already defers control deletes for exactly this reason
    // (`Destroy` queues, `PurgeDeleted` frees on the tick); frames are the one
    // owner that escaped it, because they are held by shared_ptr rather than the
    // deleted-control list. Park the owning reference and drop it on the next
    // tick. The frames are already destroyed and unhooked by then - only the
    // `operator delete` moves.
    const bool deferDelete = moho::MAUI_EventDispatchInProgress();
    for (std::shared_ptr<moho::CMauiFrame>* it = begin; it != end; ++it) {
      if (deferDelete && *it) {
        gRetiredFrames.push_back(*it);
      }
      it->reset();
    }
  }

  /**
   * Drops every frame parked by `ReleaseFrameSharedPtrRange`. Called at the top
   * of the UI tick, where no event dispatch is on the stack.
   */
  void ReleaseRetiredFrames()
  {
    // Swap first: ~CMauiFrame runs script (`OnDestroy` on any control still
    // queued) and must not mutate the container being iterated.
    std::vector<std::shared_ptr<moho::CMauiFrame>> retired;
    retired.swap(gRetiredFrames);
  }

  /*
   * Constructs one `boost::shared_ptr<CMauiFrame>` from one raw frame pointer
   * in caller-provided storage.
   *
   * Nothing in the engine builds a frame's shared_ptr this way; the helper had no callers.
   */

  [[nodiscard]] bool IsValidFrameIndex(
    const moho::CUIManager& manager,
    const int frameIdx
  )
  {
    return frameIdx >= 0 && static_cast<std::size_t>(frameIdx) < manager.mFrames.Size();
  }

  /**
   * Republishes the whole engine-statistics tree as the `__EngineStats` global. `STAT_GetLuaTable` is the recursive
   * serializer: it assigns the node's own table, fills in `Name`/`Value` through `StatItem::ToLua`.
   */
  void PublishEngineStatsToLua(
    LuaPlus::LuaState* const state
  )
  {
    if (state == nullptr) {
      return;
    }

    // Built before the globals lookup.
    LuaPlus::LuaObject engineStatsTable{};
    {
      const scfa::gal::CpuProfileScope profileStats("UiStatsBuild"); // FAF instrumentation
      moho::STAT_GetLuaTable(state, moho::GetEngineStats()->mItem.get(), engineStatsTable);
    }

    LuaPlus::LuaObject globals = state->GetGlobals();
    globals.SetObject("__EngineStats", engineStatsTable);
  }

  /*
   * Added in our engine implementation (ui_EngineStatsOnDemand): `__EngineStats` is a fixed, empty proxy table whose
   * `__index` builds the statistics tree the first time a UI frame reads it and answers every read of that frame from
   * the same table. The original rebuilds the tree every frame whether or not any script looks at it, which was about
   * 0.14 ms and 264 of the UI's 302 Lua allocations a frame (issue 455's profile). Every reader in FAF's Lua reads a
   * field (`__EngineStats.Children`), so each still sees a whole tree built this frame; a script that keeps the
   * global in a local (`performance.lua`) now sees live values instead of the table of the frame it ran first.
   */
  bool ui_EngineStatsOnDemand = true;
  moho::TConVar<bool> gTConVar_ui_EngineStatsOnDemand(
    "ui_EngineStatsOnDemand",
    "Build the engine statistics table __EngineStats only when UI script reads it, once a frame at most (1, the "
    "default); 0 rebuilds it every frame as the original does.",
    &ui_EngineStatsOnDemand
  );

  /**
   * Counts UI frames from 1, so a stamp of 0 (a light userdata of null) never matches.
   */
  std::uintptr_t sEngineStatsFrame = 1U;
  /**
   * The UI state whose `__EngineStats` is the proxy; null while the plain table is published.
   */
  LuaPlus::LuaState* sEngineStatsProxyState = nullptr;

  int EngineStatsProxyIndex(
    lua_State* const L
  )
  {
    // 1: the proxy, 2: the key.
    if (lua_getmetatable(L, 1) == 0) {
      return 0;
    }
    const int metatable = lua_gettop(L);
    lua_pushstring(L, "__frame");
    lua_rawget(L, metatable);
    const bool fresh = lua_touserdata(L, -1) == reinterpret_cast<void*>(sEngineStatsFrame);
    lua_pop(L, 1);
    if (!fresh) {
      LuaPlus::LuaState* const state = moho::SCR_ResolveBindingState(L);
      LuaPlus::LuaObject engineStatsTable{};
      {
        const scfa::gal::CpuProfileScope profileStats("UiStatsBuild"); // FAF instrumentation
        moho::STAT_GetLuaTable(state, moho::GetEngineStats()->mItem.get(), engineStatsTable);
      }
      lua_pushstring(L, "__cache");
      engineStatsTable.PushStack(state);
      lua_rawset(L, metatable);
      lua_pushstring(L, "__frame");
      lua_pushlightuserdata(L, reinterpret_cast<void*>(sEngineStatsFrame));
      lua_rawset(L, metatable);
    }
    lua_pushstring(L, "__cache");
    lua_rawget(L, metatable);
    lua_pushvalue(L, 2);
    lua_gettable(L, -2);
    return 1;
  }

  void InstallEngineStatsProxy(
    LuaPlus::LuaState* const state
  )
  {
    lua_State* const L = state->m_state;
    const int top = lua_gettop(L);
    lua_pushstring(L, "__EngineStats");
    lua_newtable(L);
    lua_newtable(L);
    lua_pushstring(L, "__index");
    lua_pushcfunction(L, &EngineStatsProxyIndex);
    lua_rawset(L, -3);
    (void)lua_setmetatable(L, -2);
    lua_rawset(L, LUA_GLOBALSINDEX);
    lua_settop(L, top);
  }

  /**
   * Once a UI frame: the proxy when ui_EngineStatsOnDemand is on, else the whole tree as the original does.
   */
  void UpdateEngineStatsForLua(
    LuaPlus::LuaState* const state
  )
  {
    if (state == nullptr || state->m_state == nullptr) {
      return;
    }
    ++sEngineStatsFrame;
    if (sEngineStatsFrame == 0U) {
      sEngineStatsFrame = 1U;
    }
    if (ui_EngineStatsOnDemand) {
      if (sEngineStatsProxyState != state) {
        InstallEngineStatsProxy(state);
        sEngineStatsProxyState = state;
      }
      return;
    }
    sEngineStatsProxyState = nullptr;
    PublishEngineStatsToLua(state);
  }

  /**
   * The mouse cursor in the pixels of the picture that a head's window shows, or outside it.
   */
  [[nodiscard]] scfa::view::Point MouseInPicture(
    const ShellWindow& window
  )
  {
    const ShellPoint mouse = window.ScreenToClient(ShellGetMousePosition());
    return moho::APP_ScreenSpaces().ToPicture({mouse.x, mouse.y});
  }
} // namespace

/**
 * Initializes inline-storage vectors, cursor-link state, and defaults.
 */
moho::CUIManager::CUIManager()
  : mFrames()
  , mCursor()
  , mLuaState(nullptr)
  , mInputWindows()
  , mHostWindows()
  , mUIControlsAlpha(1.0f)
  , mGCTime(0.0f)
{}

/**
 * Core UI-manager teardown for cursor-link and frame shared-ownership lanes.
 */
void moho::CUIManager::DestroyCore()
{
  mCursor.ResetFromObject(nullptr);

  if (!mFrames.Empty()) {
    ReleaseFrameSharedPtrRange(mFrames.begin(), mFrames.end());
  }

  mFrames.ResetStorageToInline();

  // Teardown is the last safe point; nothing may stay parked past it.
  ReleaseRetiredFrames();
}

/**
 * Full deleting-destructor behavior before object deallocation.
 */
void moho::CUIManager::DeleteDtor()
{
  ClearFrames();
  mHostWindows.ResetStorageToInline();
  mInputWindows.ResetStorageToInline();
  DestroyCore();
}

bool moho::CUIManager::Init()
{
  if (!mFrames.Empty()) {
    scfa::Warnf("CUIManager::Init - called before the UI manager was cleaned up.");
    return false;
  }

  SetFrameLuaState(USER_GetLuaState());
  if (!UI_InitKeyHandler()) {
    scfa::Die("CUIManager::Init - key handler could not be set up.");
  }

  return true;
}

int moho::CUIManager::AddFrame(
  ShellWindow* const inputWindow,
  ShellWindow* const eventHostWindow
)
{
  if (inputWindow == nullptr) {
    return -1;
  }

  mInputWindows.PushBack(inputWindow);
  mHostWindows.PushBack(eventHostWindow);
  const int head = static_cast<int>(mInputWindows.Size() - 1);

  inputWindow->PushEventHandler(new CUIKeyHandler());
  return head;
}

void moho::CUIManager::SetFrameLuaState(
  LuaPlus::LuaState* const state
)
{
  // Added in our engine implementation (LuaGcIncremental.h): the state that stops being displayed (perhaps already
  // gone, so never read through here) keeps collecting through its allocations; the new one gets the frame share.
  lua::IncrementalGcSetDisplayed(state != nullptr ? state->m_state : nullptr);
  mLuaState = state;
}

bool moho::CUIManager::SetNewLuaState(
  LuaPlus::LuaState* const state
)
{
  UI_ClearInputCapture();
  UI_ClearCurrentDragger();

  if (!mFrames.Empty()) {
    const std::size_t sharedCount = std::min(mFrames.Size(), mInputWindows.Size());
    for (std::size_t index = 0; index < sharedCount; ++index) {
      if (mFrames[index] && mInputWindows[index] != nullptr) {
        (void)mInputWindows[index]->PopEventHandler(false);
      }
    }

    for (std::size_t index = 0; index < mFrames.Size(); ++index) {
      if (mFrames[index]) {
        mFrames[index]->Destroy();
      }
    }

    ReleaseFrameSharedPtrRange(mFrames.begin(), mFrames.end());
    mFrames.ResetStorageToInline();
  }

  // No hover tip shows any more, if the old state could not say so as its controls went: a finger's rest in the new UI
  // would click nothing for it (HeldTip::ReadsTip).
  touch::mouse::TipShown(false, false, 0);

  // The old state's cursor is deleted;
  // the new state's `SetupUI` makes its own. Its weak link clears itself.
  delete GetCursor();
  SetFrameLuaState(state);

  // FAF instrumentation (SCFA_GPU_PROFILE): the profiler counts this state's Lua allocations.
  if (scfa::gal::RenderProfiler::Enabled()) {
    lua::gProfiledAllocations.state =
      mLuaState != nullptr && mLuaState->m_state != nullptr ? mLuaState->m_state->l_G : nullptr;
  }

  if (mLuaState == nullptr) {
    return true;
  }

  // A fresh state only gets the empty placeholder; the tree itself is published
  // per tick from `UpdateFrameRate`. Doing the full serialize here would walk
  // the stat tree before any frame exists.
  LuaPlus::LuaObject globals = mLuaState->GetGlobals();
  (void)globals.CreateTable("__EngineStats", 0, 0);
  // A new state may reuse the old one's address; its placeholder still needs the proxy (ui_EngineStatsOnDemand).
  sEngineStatsProxyState = nullptr;

  for (std::size_t head = 0; head < mInputWindows.Size(); ++head) {
    std::shared_ptr<CMauiFrame> frame = CMauiFrame::Create(mLuaState);
    if (!frame) {
      scfa::Die("CUIManager::Init - root frame could not be created for head %d.", static_cast<int>(head));
    }

    mFrames.PushBack(frame);

    moho::CMauiFrame* const frameView = frame.get();
    frameView->mRenderPass = 8;

    // Changed in our engine implementation (issue #879): sized as the head's picture, which OnResize gives later too;
    // the original asked the input window, whose pixels can be more.
    const int width = D3D_GetDevice()->GetHeadWidth(static_cast<unsigned int>(head));
    const int height = D3D_GetDevice()->GetHeadHeight(static_cast<unsigned int>(head));

    frameView->SetBounds(
      static_cast<float>(width) / UI_PixelsPerUnit(), static_cast<float>(height) / UI_PixelsPerUnit()
    );

    if (frameView->mEventHandler != nullptr) {
      // Pushed, then told which window it is on: wheel events arrive in screen
      // coordinates and are converted to client space through that window.
      mInputWindows[head]->PushEventHandler(frameView->mEventHandler);
      frameView->mEventHandler->mWindow = mInputWindows[head];
    }

    frameView->mTargetHead = static_cast<std::int32_t>(head);
  }

  if (!MAUI_StartMainScript()) {
    scfa::Die("CUIManager::Init - main UI script could not be started.");
  }

  return true;
}

bool moho::CUIManager::HasFrames() const
{
  return !mFrames.Empty();
}

void moho::CUIManager::ClearFrames()
{
  if (!mFrames.Empty()) {
    const std::size_t sharedCount = std::min(mFrames.Size(), mInputWindows.Size());
    for (std::size_t index = 0; index < sharedCount; ++index) {
      if (mFrames[index] && mInputWindows[index] != nullptr) {
        (void)mInputWindows[index]->PopEventHandler(false);
      }
    }

    for (std::size_t index = 0; index < mFrames.Size(); ++index) {
      if (mFrames[index]) {
        mFrames[index]->Destroy();
      }
    }

    ReleaseFrameSharedPtrRange(mFrames.begin(), mFrames.end());
    mFrames.ResetStorageToInline();
  }

  for (std::size_t index = 0; index < mInputWindows.Size(); ++index) {
    ShellWindow* const inputWindow = mInputWindows[index];
    if (inputWindow == nullptr) {
      continue;
    }

    delete inputWindow->PopEventHandler(false);
  }

  mInputWindows.ResetStorageToInline();
  mHostWindows.ResetStorageToInline();
  SetFrameLuaState(nullptr);
}

namespace
{
  /**
   * Added in our engine implementation: tells the interface when Shift, Ctrl or Alt goes down or up during a game, by
   * gamemain.lua's `OnModifierKeysChanged(shift, ctrl, alt)` when it has one. While the window has no
   * focus, or the player types into a text box, none counts as down.
   */
  void TellUiOfModifierKeys(
    LuaPlus::LuaState* const state
  )
  {
    static std::array<bool, 3> sDown{};
    if (state == nullptr || moho::WLD_GetFrameAction() != moho::EWldFrameAction::Playing) {
      return;
    }
    const std::array<bool, 3> down{
      moho::MAUI_KeyIsDown(moho::MKEY_SHIFT),
      moho::MAUI_KeyIsDown(moho::MKEY_CONTROL),
      moho::MAUI_KeyIsDown(moho::MKEY_ALT)
    };
    if (down == sDown) {
      return;
    }
    sDown = down;
    moho::UI_CallGameEvent(state, "OnModifierKeysChanged", [&down](lua_State* const luaState) {
      for (const bool key : down) {
        lua_pushboolean(luaState, key ? 1 : 0);
      }
      return 3;
    });
  }
} // namespace

void moho::CUIManager::UpdateFrameRate(
  const float deltaSeconds
)
{
  SCFA_PROFILE_ZONE_NAMED("UI");
  // FAF instrumentation (SCFA_GPU_PROFILE): the tick's time, and the UI Lua state's
  // allocations and size, for the whole frame and for its OnFrame callbacks apart.
  const scfa::gal::CpuProfileScope profileTick("UiTick");
  const scfa::gal::FramePartScope part(scfa::gal::FramePart::Interface); // Added in our engine implementation
  // Added in our engine implementation (ui_KeyStateMemo): each frame looks at the keyboard anew, whoever took
  // messages from the system since the last.
  platform::window::NoteEventsTaken();
  ReleaseRetiredFrames();

  {
    SCFA_PROFILE_ZONE_NAMED("UI::FrameWindows");
    const scfa::gal::CpuProfileScope profileOnFrame("UiOnFrame");
    const lua::ProfiledAllocationsSince onFrameAllocations;
    for (std::size_t index = 0; index < mFrames.Size(); ++index) {
      if (mFrames[index]) {
        mFrames[index]->Frame(deltaSeconds);
      }
    }
    // Added in our engine implementation: transitions step here, once for every head (UiTransition.h).
    {
      const scfa::gal::CpuProfileScope profileTransitions("UiTransitions");
      UI_AdvanceTransitions(deltaSeconds);
      UI_MoveBackdropAreas();
    }
    {
      const scfa::gal::CpuProfileScope profileFallbacks("UiShapeFallbacks");
      UI_RunShapeFallbacks();
    }
    UI_TakeMapPictures(); // Added in our engine implementation (ui_SharpMapPictures)
    SCFA_PROFILE_COUNT("ui.lua.allocs.onframe", onFrameAllocations.Blocks());
    SCFA_PROFILE_COUNT("ui.lua.allocbytes.onframe", onFrameAllocations.Bytes());
  }

  if (CMauiCursor* const cursor = GetCursor()) {
    MAUI_UpdateCursor(cursor);
  }

  // Added in our engine implementation (UI scaling and DPI): tells the UI when the window's
  // display scale changed.
  UI_NoteDisplayScale(mLuaState);
  TellUiOfModifierKeys(mLuaState);

  if (mLuaState != nullptr) {
    UpdateEngineStatsForLua(mLuaState);

    mGCTime += deltaSeconds;

    // Added in our engine implementation (lua_IncrementalGC): a state on the incremental collector is asked every
    // 5 seconds, a cycle starts once its heap has grown a quarter or a minute has passed (never while one runs), and
    // every frame does a bounded share of it, in the idle window too.
    lua_State* const incremental = lua::IncrementalGcUsed(mLuaState->m_state) ? mLuaState->m_state : nullptr;
    if (mGCTime > 5.0f) {
      mGCTime -= 5.0f;
      if (incremental != nullptr) {
        const scfa::gal::CpuProfileScope profileGc("UiGc"); // FAF instrumentation
        const scfa::gal::FramePartScope partGc(scfa::gal::FramePart::ScriptCleanup);
        lua::IncrementalGcPeriodicRequest(incremental);
      } else if (ui_IdleGC) {
        sPendingUiGc = true;
      } else if (mLuaState->m_state != nullptr) {
        const scfa::gal::CpuProfileScope profileGc("UiGc"); // FAF instrumentation
        const scfa::gal::FramePartScope partGc(scfa::gal::FramePart::ScriptCleanup);
        lua_setgcthreshold(mLuaState->m_state, 0);
      }
    }
    if (incremental != nullptr) {
      if (ui_IdleGC) {
        sPendingUiGcSeconds += deltaSeconds;
      } else {
        const scfa::gal::CpuProfileScope profileGc("UiGc"); // FAF instrumentation
        const scfa::gal::FramePartScope partGc(scfa::gal::FramePart::ScriptCleanup);
        lua::IncrementalGcFrameStep(incremental, deltaSeconds);
      }
    }
  }

  STAT_Frame();
  UI_UpdateCommandFeedbackBlips(deltaSeconds);

  if (scfa::gal::RenderProfiler::Enabled()) {
    // Everything the UI state allocated since the last tick: events, beats and selection changes included.
    static lua::ProfiledAllocationsSince sSinceLastTick;
    SCFA_PROFILE_COUNT("ui.lua.allocs", sSinceLastTick.Blocks());
    SCFA_PROFILE_COUNT("ui.lua.allocbytes", sSinceLastTick.Bytes());
    sSinceLastTick = lua::ProfiledAllocationsSince{};
    if (mLuaState != nullptr && mLuaState->m_state != nullptr) {
      SCFA_PROFILE_COUNT("ui.lua.heapkb", mLuaState->m_state->l_G->nblocks / 1024U);
    }
  }
}

void moho::UI_ProcessIdleGC()
{
  // Added in our engine implementation (lua_IncrementalGC): the frame share of the displayed incremental state.
  if (sPendingUiGcSeconds > 0.0f) {
    const float seconds = sPendingUiGcSeconds;
    sPendingUiGcSeconds = 0.0f;
    if (CUIManager* const uiMgr = static_cast<CUIManager*>(UI_GetManager()); uiMgr != nullptr) {
      if (uiMgr->mLuaState != nullptr && lua::IncrementalGcUsed(uiMgr->mLuaState->m_state)) {
        const scfa::gal::CpuProfileScope profileGc("UiGc"); // FAF instrumentation
        const scfa::gal::FramePartScope partGc(scfa::gal::FramePart::ScriptCleanup);
        lua::IncrementalGcFrameStep(uiMgr->mLuaState->m_state, seconds);
      }
    }
  }
  if (!sPendingUiGc) {
    return;
  }
  sPendingUiGc = false;
  if (CUIManager* const uiMgr = static_cast<CUIManager*>(UI_GetManager())) {
    if (uiMgr->mLuaState != nullptr && uiMgr->mLuaState->m_state != nullptr) {
      const scfa::gal::CpuProfileScope profileGc("UiGc"); // FAF instrumentation
      const scfa::gal::FramePartScope partGc(scfa::gal::FramePart::ScriptCleanup);
      lua_setgcthreshold(uiMgr->mLuaState->m_state, 0);
    }
  }
}

bool moho::CUIManager::DoBeat()
{
  SCFA_PROFILE_ZONE_NAMED("UI::Beat");
  const scfa::gal::CpuProfileScope profileBeat("UiBeat"); // FAF instrumentation
  UI_FactoryCommandQueueHandlerBeat();
  UI_SelectedOrdersBeat(mLuaState); // Added in our engine implementation
  return UI_LuaBeat();
}

void moho::CUIManager::SetMinimized(
  const bool minimized
)
{
  for (std::size_t index = 0; index < mFrames.Size(); ++index) {
    if (mFrames[index]) {
      mFrames[index]->OnMinimized(minimized);
    }
  }
}

void moho::CUIManager::ClearChildren(
  const int frameIdx
)
{
  if (frameIdx == -1) {
    for (std::size_t index = 0; index < mFrames.Size(); ++index) {
      if (mFrames[index]) {
        mFrames[index]->ClearChildren();
      }
    }
    return;
  }

  if (!IsValidFrameIndex(*this, frameIdx) || !mFrames[static_cast<std::size_t>(frameIdx)]) {
    return;
  }

  mFrames[static_cast<std::size_t>(frameIdx)]->ClearChildren();
}

void moho::CUIManager::OnResize(
  const int frameIdx,
  const int width,
  const int height
)
{
  if (!IsValidFrameIndex(*this, frameIdx)) {
    return;
  }

  std::shared_ptr<CMauiFrame>& frame = mFrames[static_cast<std::size_t>(frameIdx)];
  if (!frame) {
    return;
  }

  const float pixels = UI_PixelsPerUnit();
  frame->SetBounds(static_cast<float>(width) / pixels, static_cast<float>(height) / pixels);
  MAUI_OnApplicationResize(
    frameIdx, frame->Layout(CMauiControl::kLayoutWidth), frame->Layout(CMauiControl::kLayoutHeight)
  );
}

void moho::CUIManager::SetPixelsPerUnit(
  const std::optional<float> pixels
)
{
  UI_SetPixelsPerUnit(pixels);
  FitFramesToHeads();
}

void moho::CUIManager::SetPictureEnlargement(
  const float enlargement
)
{
  UI_SetPictureEnlargement(enlargement);
  FitFramesToHeads();
}

void moho::CUIManager::FitFramesToHeads()
{
  const float pixels = UI_PixelsPerUnit();
  CD3DDevice* const device = D3D_GetDevice();
  for (std::size_t head = 0; device != nullptr && head < mFrames.Size(); ++head) {
    if (const std::shared_ptr<CMauiFrame>& frame = mFrames[head]; frame) {
      frame->SetBounds(
        static_cast<float>(device->GetHeadWidth(static_cast<unsigned int>(head))) / pixels,
        static_cast<float>(device->GetHeadHeight(static_cast<unsigned int>(head))) / pixels
      );
    }
  }
}

void moho::CUIManager::SetUIControlsAlpha(
  const float alpha
)
{
  mUIControlsAlpha = alpha;
}

float moho::CUIManager::GetUIControlsAlpha() const
{
  return mUIControlsAlpha;
}

void moho::CUIManager::SetCursor(
  CMauiCursor* const cursor
)
{
  mCursor.ResetFromObject(cursor);
}

moho::CMauiCursor* moho::CUIManager::GetCursor() const
{
  return mCursor.GetObjectPtr();
}

void moho::CUIManager::ValidateFrame(
  const int frameIdx
)
{
  if (!IsValidFrameIndex(*this, frameIdx)) {
    return;
  }

  std::shared_ptr<CMauiFrame>& frame = mFrames[static_cast<std::size_t>(frameIdx)];
  if (frame) {
    const scfa::gal::CpuProfileScope profileDepth("UiDepth"); // FAF instrumentation
    frame->Render();
  }
}

void moho::CUIManager::RenderFrames(
  const int head,
  CD3DPrimBatcher* const primBatcher
)
{
  // Added in our engine implementation: the vector pieces queued last frame go into the raster cache first.
  MSDF_DrawRasterCache(head);
  primBatcher->SetToViewport(head, *this);

  CD3DDevice* const device = D3D_GetDevice();
  device->SelectFxFile("primbatcher");
  device->SelectTechnique("TAlphaBlendLinearSampleNoDepth");

  primBatcher->mRebuildComposite = 0;

  if (IsValidFrameIndex(*this, head) && mFrames[static_cast<std::size_t>(head)]) {
    mFrames[static_cast<std::size_t>(head)]->RenderChildControls(primBatcher, 1);
  }

  primBatcher->Flush();
}

void moho::CUIManager::DrawUI(
  const int head,
  CD3DPrimBatcher* const primBatcher
)
{
  // Added in our engine implementation: the vector pieces queued last frame go into the raster cache first.
  MSDF_DrawRasterCache(head);
  SCFA_PROFILE_ZONE_NAMED("UI");
  primBatcher->SetToViewport(head, *this);

  CD3DDevice* const device = D3D_GetDevice();
  device->SelectFxFile("primbatcher");
  device->SelectTechnique("TAlphaBlendLinearSampleNoDepth");

  primBatcher->mRebuildComposite = 0;

  if (IsValidFrameIndex(*this, head) && mFrames[static_cast<std::size_t>(head)]) {
    mFrames[static_cast<std::size_t>(head)]->RenderChildControls(primBatcher, 4);
  }

  primBatcher->Flush();
}

void moho::CUIManager::DrawHead(
  const int head,
  CD3DPrimBatcher* const primBatcher
)
{
  // Added in our engine implementation: the vector pieces queued last frame go into the raster cache first.
  MSDF_DrawRasterCache(head);
  primBatcher->SetToViewport(head, *this);

  CD3DDevice* const device = D3D_GetDevice();
  device->SelectFxFile("primbatcher");
  device->SelectTechnique("TAlphaBlendLinearSampleNoDepth");

  primBatcher->mRebuildComposite = 0;

  if (IsValidFrameIndex(*this, head) && mFrames[static_cast<std::size_t>(head)]) {
    mFrames[static_cast<std::size_t>(head)]->RenderChildControls(primBatcher, 8);
  }

  // Added in our engine implementation: the busy spinner over everything while frames run long (UiBusy.h).
  CD3DDevice* const busyDevice = D3D_GetDevice();
  UI_DrawBusyIndicator(
    head,
    *primBatcher,
    static_cast<float>(busyDevice->GetHeadWidth(static_cast<unsigned int>(head))) / UI_PixelsPerUnit(),
    static_cast<float>(busyDevice->GetHeadHeight(static_cast<unsigned int>(head))) / UI_PixelsPerUnit()
  );

  primBatcher->Flush();
}

void moho::CUIManager::GetControlAtCursor(
  int* const outViewport,
  float* const outX,
  float* const outY,
  CMauiControl** const outControl
)
{
  // The out-parameters are written only on a hit; the callers initialise
  // them (DebugMouseOverControl does).
  for (std::size_t head = 0; head < mInputWindows.Size(); ++head) {
    const auto [pictureX, pictureY] = MouseInPicture(*mInputWindows[head]);
    const int x = static_cast<int>(static_cast<float>(pictureX) * UI_PicturePixelAsDrawn());
    const int y = static_cast<int>(static_cast<float>(pictureY) * UI_PicturePixelAsDrawn());
    const int width = D3D_GetDevice()->GetHeadWidth(static_cast<unsigned int>(head));
    const int height = D3D_GetDevice()->GetHeadHeight(static_cast<unsigned int>(head));

    if (ShellRect(ShellPoint(0, 0), ShellSize(width, height)).Inside(x, y)) {
      *outControl = CMauiControl::GetTopmostControl(mFrames[head].get(), static_cast<float>(x), static_cast<float>(y));
      *outX = static_cast<float>(x);
      *outY = static_cast<float>(y);
      *outViewport = static_cast<int>(head);
      return;
    }
  }
}

void moho::CUIManager::DumpControlsUnderMouse()
{
  for (std::size_t head = 0; head < mInputWindows.Size(); ++head) {
    const auto [localX, localY] = MouseInPicture(*mInputWindows[head]);

    scfa::Logf("\n\n--- Control dump for head #%d at cursor %d, %d", static_cast<int>(head), localX, localY);

    if (head < mFrames.Size() && mFrames[head]) {
      CMauiFrame::DumpControlsUnder(mFrames[head].get(), static_cast<float>(localX), static_cast<float>(localY));
    }
  }

  scfa::Logf("\n**** Mouse input goes to:");
  UI_DumpCurrentInputCapture();
}

void moho::CUIManager::DebugMouseOverControl(
  CD3DPrimBatcher* const primBatcher
)
{
  int viewport = 0;
  float mouseX = 0.0f;
  float mouseY = 0.0f;
  CMauiControl* control = nullptr;
  GetControlAtCursor(&viewport, &mouseX, &mouseY, &control);

  (void)viewport;
  (void)mouseX;
  (void)mouseY;

  if (control == nullptr) {
    return;
  }

  const std::shared_ptr<CD3DBatchTexture> texture = CD3DBatchTexture::FromSolidColor(0xFFFF00FFu);
  primBatcher->SetTexture(texture);

  const UiPlacement placement = UI_PlacementOf(control);
  const float left = control->Layout(moho::CMauiControl::kLayoutLeft) * placement.mScale + placement.mX;
  const float right = control->Layout(moho::CMauiControl::kLayoutRight) * placement.mScale + placement.mX;
  const float top = control->Layout(moho::CMauiControl::kLayoutTop) * placement.mScale + placement.mY;
  const float bottom = control->Layout(moho::CMauiControl::kLayoutBottom) * placement.mScale + placement.mY;

  const Vector3f topLeft{left, top, 0.0f};
  const Vector3f widthAxis{right - left, 0.0f, 0.0f};
  const Vector3f heightAxis{0.0f, bottom - top, 0.0f};
  DRAW_Rect(primBatcher, 5.0f, heightAxis, widthAxis, topLeft, 0xFFFF00FFu, nullptr, -1000.0f);
}
