// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/ui/UiPrivate.h"
#include "moho/render/UiBackdrop.h"
#include "moho/ui/UiKeptBlocks.h"
#include "moho/ui/UiQuietFrames.h"
#include "moho/ui/UiTransition.h"
#include "moho/ui/UiShownList.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <memory>
#include <optional>
#include <unordered_map>
#include <vector>

#include "lua/LuaMemAccounting.h"
#include "lua/LuaScriptWatch.h"
#include "moho/render/d3d/CD3DPrimBatcher.h"
#include "moho/render/font/MsdfTextGpuRenderer.h"
#include "scfa/gal/RenderProfiler.h"

namespace
{
  /*
   * FAF instrumentation (SCFA_GPU_PROFILE), totalled per Lua function prototype and
   * engine control class, so every closure made by one line of script (one per map
   * marker, say) adds to one entry named by its source line, and controls whose engine
   * Frame does the work behind an empty script OnFrame (maui's default) are told apart
   * by class. The 15 costliest are logged with each profile block.
   */
  struct OnFrameSite
  {
    std::string name;
    std::int64_t ticks = 0;
    std::uint64_t calls = 0U;
    std::uint64_t allocBlocks = 0U; // the UI Lua state's allocations during its calls
    std::uint64_t allocBytes = 0U;
  };

  struct OnFrameSiteKey
  {
    const void* function = nullptr;
    const void* controlClass = nullptr;

    bool operator==(const OnFrameSiteKey&) const = default;
  };

  struct OnFrameSiteKeyHash
  {
    std::size_t operator()(
      const OnFrameSiteKey& key
    ) const noexcept
    {
      return std::hash<const void*>{}(key.function) * 31U ^ std::hash<const void*>{}(key.controlClass);
    }
  };

  std::unordered_map<OnFrameSiteKey, OnFrameSite, OnFrameSiteKeyHash>& OnFrameSites()
  {
    static std::unordered_map<OnFrameSiteKey, OnFrameSite, OnFrameSiteKeyHash> sSites;
    return sSites;
  }

  void LogOnFrameSites(
    const double frames
  )
  {
    std::vector<OnFrameSite*> sorted;
    for (auto& entry : OnFrameSites()) {
      if (entry.second.calls != 0U) {
        sorted.push_back(&entry.second);
      }
    }
    std::sort(sorted.begin(), sorted.end(), [](const OnFrameSite* a, const OnFrameSite* b) {
      return a->ticks > b->ticks;
    });
    constexpr std::size_t kLogged = 15U;
    for (std::size_t index = 0; index < sorted.size() && index < kLogged; ++index) {
      const OnFrameSite& site = *sorted[index];
      scfa::Logf(
        "  onframe %-72s %7.2f calls %8.4f ms per frame %7.1f allocs %8.0f bytes",
        site.name.c_str(),
        static_cast<double>(site.calls) / frames,
        scfa::gal::RenderProfiler::TicksToMilliseconds(site.ticks) / frames,
        static_cast<double>(site.allocBlocks) / frames,
        static_cast<double>(site.allocBytes) / frames
      );
    }
    for (OnFrameSite* const site : sorted) {
      site->ticks = 0;
      site->calls = 0U;
      site->allocBlocks = 0U;
      site->allocBytes = 0U;
    }
  }

  /**
   * The key and name of the script function `control` runs as OnFrame.
   */
  OnFrameSite& FindOnFrameSite(
    moho::CMauiControl* const control
  )
  {
    LuaPlus::LuaObject function{};
    control->FindScript(&function, "OnFrame");
    const std::type_info& controlClass = typeid(*control);
    OnFrameSiteKey key{nullptr, &controlClass};
    if (function.IsFunction()) {
      const auto* const closure = static_cast<const Closure*>(function.m_object.value.p);
      key.function =
        closure->c.isC != 0U ? reinterpret_cast<const void*>(closure->c.f) : static_cast<const void*>(closure->l.p);
    }
    auto& sites = OnFrameSites();
    auto found = sites.find(key);
    if (found != sites.end()) {
      return found->second;
    }
    OnFrameSite site;
    site.name = "<no script OnFrame>";
    if (key.function != nullptr) {
      site.name = "<C function>";
      LuaPlus::LuaState* const state = function.GetActiveState();
      if (state != nullptr && state->m_state != nullptr) {
        function.PushStack(state);
        lua_Debug info{};
        if (lua_getinfo(state->m_state, ">S", &info) != 0 && info.linedefined > 0 && info.source != nullptr) {
          // The path inside the game's archive ("lua\ui\game\unitview.lua"); a loose file (a mod, a hook
          // folder) keeps its last 70 characters, which hold the mod's folder.
          std::string source = info.source[0] == '@' ? info.source + 1 : info.source;
          for (const char* const archive : {".nx2\\", ".nx2/", ".scd\\", ".scd/"}) {
            if (const std::size_t at = source.rfind(archive); at != std::string::npos) {
              source.erase(0, at + std::strlen(archive));
              break;
            }
          }
          if (source.size() > 70U) {
            source = "..." + source.substr(source.size() - 67U);
          }
          site.name = source + ":" + std::to_string(info.linedefined);
        }
      }
    }
    // "class moho::CMauiBitmap" -> " CMauiBitmap"
    std::string className = controlClass.name();
    if (const std::size_t colon = className.rfind(':'); colon != std::string::npos) {
      className.erase(0, colon + 1U);
    } else if (const std::size_t space = className.rfind(' '); space != std::string::npos) {
      className.erase(0, space + 1U);
    }
    site.name += " " + className;
    if (sites.empty()) {
      scfa::gal::RenderProfiler::Get().AddReportHook(&LogOnFrameSites);
    }
    return sites.emplace(key, std::move(site)).first->second;
  }

  /**
   * Runs one control's frame call under the profiler and returns the ticks the call itself took.
   */
  std::int64_t ProfiledControlFrame(
    moho::CMauiControl* const control,
    const float deltaSeconds
  )
  {
    OnFrameSite& site = FindOnFrameSite(control);
    const lua::ProfiledAllocationsSince allocations;
    const std::int64_t start = scfa::gal::RenderProfiler::NowTicks();
    control->Frame(deltaSeconds);
    const std::int64_t took = scfa::gal::RenderProfiler::NowTicks() - start;
    site.ticks += took;
    ++site.calls;
    site.allocBlocks += allocations.Blocks();
    site.allocBytes += allocations.Bytes();
    return took;
  }

  /**
   * Added in our engine implementation (ui_RenderSites): the draw walk's time by control class, logged with each
   * profile block.
   */
  struct RenderSite
  {
    std::string name;
    std::int64_t ticks = 0;
    std::uint64_t calls = 0U;
  };

  std::unordered_map<const void*, RenderSite>& RenderSites()
  {
    static std::unordered_map<const void*, RenderSite> sSites;
    return sSites;
  }

  void LogRenderSites(
    const double frames
  )
  {
    std::vector<RenderSite*> sorted;
    for (auto& entry : RenderSites()) {
      if (entry.second.calls != 0U) {
        sorted.push_back(&entry.second);
      }
    }
    std::sort(sorted.begin(), sorted.end(), [](const RenderSite* a, const RenderSite* b) {
      return a->ticks > b->ticks;
    });
    for (RenderSite* const site : sorted) {
      scfa::Logf(
        "  render %-48s %8.2f calls %8.4f ms per frame",
        site->name.c_str(),
        static_cast<double>(site->calls) / frames,
        scfa::gal::RenderProfiler::TicksToMilliseconds(site->ticks) / frames
      );
      site->ticks = 0;
      site->calls = 0U;
    }
  }

  RenderSite& FindRenderSite(
    const void* const key,
    const char* const name
  )
  {
    auto& sites = RenderSites();
    if (const auto found = sites.find(key); found != sites.end()) {
      return found->second;
    }
    if (sites.empty()) {
      scfa::gal::RenderProfiler::Get().AddReportHook(&LogRenderSites);
    }
    RenderSite site;
    site.name = name;
    return sites.emplace(key, std::move(site)).first->second;
  }

  constexpr const char* kCMauiFrameGetTopmostDepthHelpText = "float GetTopmostDepth()";
  constexpr const char* kCMauiFrameGetTargetHeadHelpText = "int GetTargetHead()";
  constexpr const char* kCMauiFrameSetTargetHeadHelpText = "CMauiFrame:SetTargetHead(targetHead)";
  constexpr const char* kInternalCreateFrameHelpText =
    "InternalCreateFrame(luaobj) -- For internal use by CreateFrame()";

  [[nodiscard]] moho::CMauiFrame* ResolveFrameFromLuaObjectOrError(
    const LuaPlus::LuaObject& object,
    LuaPlus::LuaState* state
  )
  {
    constexpr const char* kExpectedGameObjectError = "A game object is required. (Did you use '.' where ':' belongs?)";
    constexpr const char* kDestroyedGameObjectError = "Game object has been discarded";
    constexpr const char* kIncorrectGameObjectTypeError =
      "Wrong type of game object.  (Did you call it using '.' instead of ':'?)";

    moho::CScriptObject** const scriptObjectSlot = moho::SCR_ScriptObjectSlot(object);
    if (!scriptObjectSlot) {
      luaL_error(state ? state->GetActiveCState() : nullptr, kExpectedGameObjectError);
      return nullptr;
    }

    moho::CScriptObject* const scriptObject = *scriptObjectSlot;
    if (!scriptObject) {
      luaL_error(state ? state->GetActiveCState() : nullptr, kDestroyedGameObjectError);
      return nullptr;
    }

    const scfa::RRef sourceRef = moho::SCR_MakeScriptObjectRef(scriptObject);
    const scfa::RRef upcast = scfa::REF_UpcastPtr(sourceRef, scfa::RTypeOf<moho::CMauiFrame>());
    if (!upcast.mObj) {
      luaL_error(state ? state->GetActiveCState() : nullptr, kIncorrectGameObjectTypeError);
      return nullptr;
    }

    return static_cast<moho::CMauiFrame*>(upcast.mObj);
  }

  /**
   * Assigns one retained frame owner into one weak self-owner lane.
   */
  std::weak_ptr<moho::CMauiFrame>* AssignFrameWeakSelfFromSharedOwner(
    const std::shared_ptr<moho::CMauiFrame>& owner,
    std::weak_ptr<moho::CMauiFrame>* const destination
  )
  {
    if (destination == nullptr) {
      return nullptr;
    }

    *destination = owner;
    return destination;
  }
} // namespace

scfa::RType* moho::CMauiFrame::sType = nullptr;

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CMauiFrameGetTopmostDepthL`.
 */
int moho::cfunc_CMauiFrameGetTopmostDepth(
  lua_State* const luaContext
)
{
  return cfunc_CMauiFrameGetTopmostDepthL(ResolveBindingState(luaContext));
}

/**
 * Publishes the `CMauiFrame:GetTopmostDepth()` Lua binder.
 */
moho::CScrLuaInitForm* moho::func_CMauiFrameGetTopmostDepth_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "GetTopmostDepth",
    &moho::cfunc_CMauiFrameGetTopmostDepth,
    &moho::CScrLuaMetatableFactory<moho::CMauiFrame>::Instance(),
    "CMauiFrame",
    kCMauiFrameGetTopmostDepthHelpText
  );
  return &binder;
}

/**
 * Reads one `CMauiFrame` and pushes the topmost depth lane.
 */
int moho::cfunc_CMauiFrameGetTopmostDepthL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 1, kCMauiFrameGetTopmostDepthHelpText);

  LuaPlus::LuaObject frameObject(LuaPlus::LuaStackObject(state, 1));
  CMauiFrame* const frame = SCR_FromLua_CMauiFrame(frameObject, state);
  lua_pushnumber(state->m_state, frame->GetTopmostDepth());
  (void)lua_gettop(state->m_state);
  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CMauiFrameGetTargetHeadL`.
 */
int moho::cfunc_CMauiFrameGetTargetHead(
  lua_State* const luaContext
)
{
  return cfunc_CMauiFrameGetTargetHeadL(ResolveBindingState(luaContext));
}

/**
 * Publishes the `CMauiFrame:GetTargetHead()` Lua binder.
 */
moho::CScrLuaInitForm* moho::func_CMauiFrameGetTargetHead_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "GetTargetHead",
    &moho::cfunc_CMauiFrameGetTargetHead,
    &moho::CScrLuaMetatableFactory<moho::CMauiFrame>::Instance(),
    "CMauiFrame",
    kCMauiFrameGetTargetHeadHelpText
  );
  return &binder;
}

/**
 * Reads one `CMauiFrame` and pushes integer target-head lane.
 */
int moho::cfunc_CMauiFrameGetTargetHeadL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 1, kCMauiFrameGetTargetHeadHelpText);

  LuaPlus::LuaObject frameObject(LuaPlus::LuaStackObject(state, 1));
  CMauiFrame* const frame = SCR_FromLua_CMauiFrame(frameObject, state);
  lua_pushnumber(state->m_state, static_cast<float>(frame->mTargetHead));
  (void)lua_gettop(state->m_state);
  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CMauiFrameSetTargetHeadL`.
 */
int moho::cfunc_CMauiFrameSetTargetHead(
  lua_State* const luaContext
)
{
  return cfunc_CMauiFrameSetTargetHeadL(ResolveBindingState(luaContext));
}

/**
 * Publishes the `CMauiFrame:SetTargetHead(...)` Lua binder.
 */
moho::CScrLuaInitForm* moho::func_CMauiFrameSetTargetHead_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "SetTargetHead",
    &moho::cfunc_CMauiFrameSetTargetHead,
    &moho::CScrLuaMetatableFactory<moho::CMauiFrame>::Instance(),
    "CMauiFrame",
    kCMauiFrameSetTargetHeadHelpText
  );
  return &binder;
}

/**
 * Reads one `CMauiFrame` plus numeric target-head lane and stores it into the
 * frame runtime view.
 */
int moho::cfunc_CMauiFrameSetTargetHeadL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 2, kCMauiFrameSetTargetHeadHelpText);

  LuaPlus::LuaObject frameObject(LuaPlus::LuaStackObject(state, 1));
  CMauiFrame* const frame = SCR_FromLua_CMauiFrame(frameObject, state);

  LuaPlus::LuaStackObject targetHeadArg(state, 2);
  if (lua_type(state->m_state, 2) != LUA_TNUMBER) {
    LuaPlus::LuaStackObject::TypeError(&targetHeadArg, "number");
  }

  frame->mTargetHead = static_cast<std::int32_t>(lua_tonumber(state->m_state, 2));
  lua_settop(state->m_state, 1);
  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_InternalCreateFrameL`.
 */
int moho::cfunc_InternalCreateFrame(
  lua_State* const luaContext
)
{
  return cfunc_InternalCreateFrameL(ResolveBindingState(luaContext));
}

/**
 * Publishes the global `InternalCreateFrame(luaobj)` Lua binder.
 */
moho::CScrLuaInitForm* moho::func_InternalCreateFrame_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "InternalCreateFrame",
    &moho::cfunc_InternalCreateFrame,
    nullptr,
    "<global>",
    kInternalCreateFrameHelpText
  );
  return &binder;
}

/**
 * Reads `(luaobj)`, constructs one root `CMauiFrame` (no parent), dispatches
 * `DoInit`, and pushes the created control's Lua object.
 */
int moho::cfunc_InternalCreateFrameL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 1, kInternalCreateFrameHelpText);

  LuaPlus::LuaObject luaObject(LuaPlus::LuaStackObject(state, 1));
  // constructor in place.
  auto* const frame = AllocateZeroedUiObject<CMauiFrame>(0x134u);
  new (frame) CMauiFrame(&luaObject, nullptr);
  frame->DoInit();
  frame->mLuaObj.PushStack(state);
  return 1;
}

namespace moho
{
  bool ui_CoverCull = true;

  TConVar<bool> gTConVar_ui_CoverCull(
    "ui_CoverCull",
    "Interface: 1 (default) draws nothing under the last control of a pass that paints the whole screen one opaque "
    "colour, as none of it can show; 0 draws every shown control.",
    &ui_CoverCull
  );

  bool ui_CoverMemo = true;

  TConVar<bool> gTConVar_ui_CoverMemo(
    "ui_CoverMemo",
    "Interface: 1 (default) has ui_CoverCull look for a covering bitmap through every shown control only when the "
    "shown list or the frame changed, or every 30 frames, and else check again the one it found; 0 looks every frame. "
    "Covers found later only draw controls nothing shows; no pixel changes.",
    &ui_CoverMemo
  );

  bool ui_KeptBlocks = true;

  TConVar<bool> gTConVar_ui_KeptBlocks(
    "ui_KeptBlocks",
    "Interface: 1 (default) keeps the drawing of neighbouring controls that have not changed for a while as one block "
    "and draws it again without visiting them; 0 visits every shown control each frame. The same pixels.",
    &ui_KeptBlocks
  );

  bool ui_QuietFrames = true;

  TConVar<bool> gTConVar_ui_QuietFrames(
    "ui_QuietFrames",
    "Interface: 1 (default) calls the per-frame Lua of the panel frames and their glass only when a panel moved, "
    "faded, "
    "was shown or hidden (and every 15th frame); 0 calls it every frame. The same results.",
    &ui_QuietFrames
  );

  bool ui_QuietFramesVerify = false;

  TConVar<bool> gTConVar_ui_QuietFramesVerify(
    "ui_QuietFramesVerify",
    "Interface check, slower: 1 makes the calls ui_QuietFrames leaves out as well and logs each that finds a panel "
    "changed; 0 (default) off.",
    &ui_QuietFramesVerify
  );

  namespace
  {
    std::uint64_t sWatchedChanges = 0u;
    bool sQuietFrameChecked = false;
    std::unordered_map<const CMauiControl*, UiQuietFrames> sQuietFrames; // of controls with mFrameOnChange
  } // namespace

  void UI_WatchedChanged() noexcept
  {
    ++sWatchedChanges;
  }

  std::uint64_t UI_WatchedChanges() noexcept
  {
    return sWatchedChanges + UI_ShownListChanges(); // both only grow
  }

  bool UI_QuietFrameChecked() noexcept
  {
    return sQuietFrameChecked;
  }

  void UI_FrameOnChange(
    CMauiControl& control,
    const int most
  )
  {
    control.mFrameOnChange = true;
    sQuietFrames[&control].Ask(most);
  }

  void UI_QuietFramesForget(
    const CMauiControl& control
  )
  {
    if (control.mWatched) {
      UI_WatchedChanged();
    }
    if (control.mFrameOnChange) {
      sQuietFrames.erase(&control);
    }
  }

  bool UI_SkipQuietFrame(
    CMauiControl& control,
    float& seconds
  )
  {
    sQuietFrameChecked = false;
    if (!control.mFrameOnChange) {
      return false;
    }
    const auto found = sQuietFrames.find(&control);
    if (!ui_QuietFrames || found == sQuietFrames.end()) {
      return false;
    }
    const float frame = seconds;
    if (!found->second.Skip(UI_WatchedChanges(), seconds)) {
      return false;
    }
    if (ui_QuietFramesVerify) {
      sQuietFrameChecked = true;
      seconds = frame;
      return false;
    }
    UI_KeepBackdropAreas();
    SCFA_PROFILE_COUNT("ui.onframe.quiet", 1);
    return true;
  }

  /**
   * Added in our engine implementation: names the controls that still draw through the batcher, each of which
   * splits the interface's instanced draw in two.
   */
  int ui_BatcherWho = 0;

  TConVar<int> gTConVar_ui_BatcherWho(
    "ui_BatcherWho",
    "Interface check: logs the next N controls that draw through the batcher instead of the instanced interface "
    "renderer (each such control splits that renderer's draw). 0 (default) off.",
    &ui_BatcherWho
  );

  /**
   * Added in our engine implementation: says which controls a draw pass still visits one by one, and why.
   */
  int ui_KeptWho = 0;

  TConVar<int> gTConVar_ui_KeptWho(
    "ui_KeptWho",
    "Interface check: logs the next N controls a draw pass looks at one by one, outside its kept blocks or while it "
    "makes them (ui_KeptBlocks): the block of each, whether the visit was recorded for a block, whether it draws "
    "from its state alone, whether its piece was kept, and the frames since it last changed. 0 (default) off.",
    &ui_KeptWho
  );

  bool ui_DrawApart = true;

  TConVar<bool> gTConVar_ui_DrawApart(
    "ui_DrawApart",
    "Interface: 1 (default) begins a new draw at a control that asks for it (Control:SetDrawApart), so what is "
    "drawn before it is still the last frame's and comes from its layer (ui_DrawLayers); 0 draws "
    "them together, and all of it is drawn anew each time the control changes. The same pixels.",
    &ui_DrawApart
  );

  bool ui_RenderSites = false;

  TConVar<bool> gTConVar_ui_RenderSites(
    "ui_RenderSites",
    "Interface check: 1 times the draw walk by control class, and its kept blocks, and logs them with each profile "
    "block (SCFA_GPU_PROFILE). 0 (default) off.",
    &ui_RenderSites
  );

  bool ui_FrameList = true;

  TConVar<bool> gTConVar_ui_FrameList(
    "ui_FrameList",
    "Interface: 1 (default) keeps the controls that asked for a per-frame call in a list and goes through those; 0 "
    "looks at every control each frame. The same calls in the same order.",
    &ui_FrameList
  );

  bool ui_FrameListVerify = false;

  TConVar<bool> gTConVar_ui_FrameListVerify(
    "ui_FrameListVerify",
    "Interface check, slower: 1 looks at every control each frame as well and logs a kept list (ui_FrameList) that "
    "differs from what it finds; 0 (default) off.",
    &ui_FrameListVerify
  );

  namespace
  {
    std::uint64_t sFrameListChanges = 0u;
  } // namespace

  void UI_FrameListStale() noexcept
  {
    ++sFrameListChanges;
  }

  std::uint64_t UI_FrameListChanges() noexcept
  {
    return sFrameListChanges;
  }

  bool ui_TransitionFast = true;

  TConVar<bool> gTConVar_ui_TransitionFast(
    "ui_TransitionFast",
    "Interface: 1 (default) keeps the list of shown controls and the kept blocks while a transition runs, and asks "
    "only the controls under one for its effect; 0 walks every control and asks each. The same pixels.",
    &ui_TransitionFast
  );

  bool ui_TransitionFastHide = true;

  TConVar<bool> gTConVar_ui_TransitionFastHide(
    "ui_TransitionFastHide",
    "Interface: 1 (default, with ui_TransitionFast) keeps the fast path also while a control fades out before it is "
    "hidden; 0 walks every control for as long as one does. The same pixels.",
    &ui_TransitionFastHide
  );

  bool ui_TransitionFastVerify = false;

  TConVar<bool> gTConVar_ui_TransitionFastVerify(
    "ui_TransitionFastVerify",
    "Interface check, slower: 1 asks every drawn control for its transition effect and logs one that has an effect "
    "though ui_TransitionFast took it for a control without; 0 (default) off.",
    &ui_TransitionFastVerify
  );

  bool ui_KeptBlocksVerify = false;

  TConVar<bool> gTConVar_ui_KeptBlocksVerify(
    "ui_KeptBlocksVerify",
    "Interface check, slower: 1 visits the controls of every kept block and compares what they draw with the block, "
    "and logs each block that differs; 0 (default) off.",
    &ui_KeptBlocksVerify
  );

  namespace
  {
    /**
     * Records and draws a pass's kept blocks (UiKeptBlocks.h) with the instanced interface renderer.
     */
    class KeptBlockClient final : public UiKeptClient
    {
    public:
      KeptBlockClient(
        CD3DPrimBatcher& batcher,
        UiEffectBatch& effects
      )
        : mRenderer(MsdfTextGpuRenderer::Get())
        , mBatcher(batcher)
        , mEffects(effects)
      {}

      std::unique_ptr<UiKeptContent> Make() override
      {
        return std::make_unique<MsdfKeptQuads>();
      }
      bool Append(
        UiKeptContent& content
      ) override
      {
        return mRenderer.AppendPiece(static_cast<MsdfKeptQuads&>(content));
      }
      bool Usable(
        const UiKeptContent& content
      ) override
      {
        // a block holds only controls without a transition effect; the control before it may have had one, and a
        // block is judged by the view it would be drawn with
        mEffects.Use(UiDrawEffect{});
        return mRenderer.KeptUsable(mBatcher, static_cast<const MsdfKeptQuads&>(content));
      }
      void Draw(
        const UiKeptContent& content
      ) override
      {
        mEffects.Use(UiDrawEffect{});
        mRenderer.QueueKept(mBatcher, static_cast<const MsdfKeptQuads&>(content));
      }
      bool Matches(
        const UiKeptContent& content,
        std::size_t& at
      ) override
      {
        return mRenderer.PieceMatches(static_cast<const MsdfKeptQuads&>(content), at);
      }
      bool Complete(
        const UiKeptContent& content,
        const std::size_t at
      ) override
      {
        return at == static_cast<const MsdfKeptQuads&>(content).quads.size();
      }

    private:
      MsdfTextGpuRenderer& mRenderer;
      CD3DPrimBatcher& mBatcher;
      UiEffectBatch& mEffects;
    };

    /**
     * Its layout is read here, also when it drew nothing, so a later change is reported (LookChanged).
     */
    [[nodiscard]] bool LayoutWatched(
      CMauiControl& control
    )
    {
      (void)control.Layout(CMauiControl::kLayoutLeft);
      return control.mLayoutValid && !control.mLayoutObserverFailed;
    }

    /**
     * The control's class draws from its members and layout alone, so it draws the same until one changes.
     */
    [[nodiscard]] bool DrawsFromItsState(
      CMauiControl& control
    )
    {
      const scfa::RType* const type = control.GetClass();
      if (type == CMauiText::sType) {
        const CD3DFont* const font = static_cast<const CMauiText&>(control).mFont;
        if (font != nullptr && !font->GlyphsSettled()) {
          return false;
        }
      } else if (type != CMauiBitmap::sType) {
        return false;
      }
      // in one pass only, as a control is in one block
      const std::int32_t passes = control.mRenderPass & (1 | 4 | 8);
      if ((passes & (passes - 1)) != 0 || control.GetCustomRender()) {
        return false;
      }
      // what it draws is cut to its clipping parents too
      for (CMauiControl* parent = control.GetParent(); CMauiControl::HasAnyClippedControl() && parent != nullptr;
           parent = parent->GetParent()) {
        if (parent->GetClip() && !LayoutWatched(*parent)) {
          return false;
        }
      }
      return LayoutWatched(control);
    }

    /**
     * A plain group: it draws nothing, so nothing it is told changes a block it lies in.
     */
    [[nodiscard]] bool DrawsNothing(
      const CMauiControl& control
    )
    {
      return control.GetClass() == CMauiGroup::sType && !control.GetCustomRender();
    }

    UiKeptPlan& FindKeptPlan(
      const void* const root,
      const std::int32_t drawMask
    )
    {
      struct RootPlan
      {
        const void* root = nullptr;
        std::int32_t drawMask = 0;
        UiKeptPlan plan;
      };
      static std::array<RootPlan, 8> plans;
      static std::size_t next = 0uz;
      for (RootPlan& entry : plans) {
        if (entry.root == root && entry.drawMask == drawMask) {
          return entry.plan;
        }
      }
      RootPlan& entry = plans[next];
      next = (next + 1uz) % plans.size();
      entry.root = root;
      entry.drawMask = drawMask;
      entry.plan.Clear();
      return entry.plan;
    }

    constexpr std::uint32_t kCoverRescanFrames = 30u;

    /**
     * The last cover search of a pass: the shown list's generation and the frame it ran on, how many frames since,
     * and the index of the cover it found (none: npos). Only the index is kept, so a destroyed control is never read.
     */
    struct CoverMemo
    {
      const void* root = nullptr;
      std::int32_t drawMask = 0;
      std::uint64_t generation = 0;
      scfa::Rect2f frame{};
      std::uint32_t age = 0;
      std::size_t index = static_cast<std::size_t>(-1);
      bool passLists = false;
    };

    CoverMemo& FindCoverMemo(
      const void* const root,
      const std::int32_t drawMask
    )
    {
      thread_local std::array<CoverMemo, 8> memos{};
      thread_local std::size_t next = 0uz;
      for (CoverMemo& memo : memos) {
        if (memo.root == root && memo.drawMask == drawMask) {
          return memo;
        }
      }
      CoverMemo& memo = memos[next];
      next = (next + 1uz) % memos.size();
      memo = CoverMemo{};
      memo.root = root;
      memo.drawMask = drawMask;
      return memo;
    }
  } // namespace
} // namespace moho

/**
 * Walks the rendered-child lane and dispatches `DoRender` for each visible
 * child whose render-pass mask intersects the requested draw mask.
 */
void moho::CMauiFrame::RenderChildControls(
  CD3DPrimBatcher* const primBatcher,
  const std::int32_t drawMask
)
{
  if (mInvisible) {
    return;
  }

  // Added in our engine implementation: with transitions running, each control is drawn with its own and its
  // ancestors' effect, and a subtree whose hide transition runs is drawn though hidden (UiTransition.h).
  const bool transitions = UI_TransitionsRunning();
  // Added in our engine implementation (ui_TransitionFast): only the controls under one with a transition are asked
  // for their effect, and they alone leave the kept blocks, so the rest of the interface is drawn as at rest. The
  // controls a hide transition still draws stand on the list of shown ones (ui_TransitionFastHide); with that off
  // such a transition keeps the walk through every control.
  const bool fastTransitions =
    transitions && ui_TransitionFast && (ui_TransitionFastHide || !UI_TransitionsDrawHidden());
  const std::uint32_t effectMark = fastTransitions ? UI_MarkTransitionSubtrees() : 0u;
  UiEffectBatch effects(primBatcher);

  struct ClipResetGuard
  {
    CD3DPrimBatcher* batcher = nullptr;
    ~ClipResetGuard()
    {
      if (batcher != nullptr) {
        batcher->ClearClipRect();
      }
    }
  };

  const bool anyClipped = CMauiControl::HasAnyClippedControl() && primBatcher != nullptr;
  ClipResetGuard clipGuard{anyClipped ? primBatcher : nullptr};

  // Cache effective clips by nearest clipping ancestor across this render pass, plus fast parent hit.
  struct ClipAncestorCacheEntry
  {
    const CMauiControl* control = nullptr;
    scfa::Rect2f effectiveClip{};
  };
  std::array<ClipAncestorCacheEntry, 16> clipCache{};
  std::size_t clipCacheCount = 0uz;
  CMauiControl* lastParent = nullptr;
  bool lastParentClipped = false;
  scfa::Rect2f lastParentClip{};

  // Added in our engine implementation: the shown controls kept between frames (UiShownList.h) in place of the whole
  // list; it holds the controls a hide transition still draws. Copied into a reused buffer, as drawing may hide one.
  thread_local std::vector<CMauiControl*> shownCopy;
  thread_local bool shownCopyInUse = false;
  bool useShown = false;
  if ((!transitions || fastTransitions) && !shownCopyInUse) {
    if (const std::vector<CMauiControl*>* const shown = UI_ShownListOfPass(this, drawMask); shown != nullptr) {
      shownCopy.assign(shown->begin(), shown->end());
      useShown = true;
      shownCopyInUse = true;
    }
  }
  struct ShownCopyRelease
  {
    bool held;
    ~ShownCopyRelease()
    {
      if (held) {
        shownCopyInUse = false;
      }
    }
  } const shownCopyRelease{useShown};

  // Added in our engine implementation (ui_CoverCull): what lies under the last control that paints the whole frame
  // one opaque colour in this pass can't show, so it isn't drawn; a world view still is, as its draw sets its camera.
  std::size_t firstShown = 0uz;
  if (ui_CoverCull && useShown) {
    const scfa::Rect2f frame = GetBoundsRect();
    const auto covers = [&](CMauiControl* const control) {
      if (control == nullptr || control->IsHidden() || (drawMask & control->mRenderPass) == 0) {
        return false;
      }
      if (fastTransitions && control->mEffectMark == effectMark) {
        return false; // faded or moved, it may show what lies under it
      }
      if (const scfa::RType* const type = control->GetClass(); type != CMauiBitmap::sType) {
        return false;
      }
      bool clipped = false;
      for (const CMauiControl* parent = control->GetParent(); anyClipped && parent != nullptr && !clipped;
           parent = parent->mParent) {
        clipped = parent->mClipChildren;
      }
      return !clipped && static_cast<CMauiBitmap*>(control)->CoversOpaquely(frame.x0, frame.z0, frame.x1, frame.z1);
    };
    // Added in our engine implementation (ui_CoverMemo): the search again only when what it read may have changed;
    // a cover it found is checked every frame, as drawing less than shows would be wrong.
    constexpr std::size_t kNone = static_cast<std::size_t>(-1);
    CoverMemo& memo = FindCoverMemo(this, drawMask);
    const std::uint64_t generation = UI_ShownListGeneration(this);
    bool search = !ui_CoverMemo || memo.generation != generation || memo.passLists != ui_PassLists ||
      ++memo.age >= kCoverRescanFrames || std::memcmp(&memo.frame, &frame, sizeof(frame)) != 0;
    if (!search && memo.index != kNone) {
      if (memo.index < shownCopy.size() && covers(shownCopy[memo.index])) {
        firstShown = memo.index;
      } else {
        search = true;
      }
    }
    if (search) {
      memo.generation = generation;
      memo.passLists = ui_PassLists; // its index is into the pass's own list
      memo.frame = frame;
      memo.age = 0u;
      memo.index = kNone;
      for (std::size_t i = shownCopy.size(); i-- > 0uz;) {
        if (covers(shownCopy[i])) {
          firstShown = i;
          memo.index = i;
          break;
        }
      }
    }
  }

  // Added in our engine implementation (ui_KeptBlocks): what has not changed for a while is drawn as blocks.
  UiKeptPlan* kept = nullptr;
  if (primBatcher != nullptr && useShown) {
    if (ui_KeptBlocks && ui_RetainedDraw && ui_LayoutCache && MsdfTextGpuRenderer::Get().IsActive()) {
      kept = &FindKeptPlan(this, drawMask);
      const UiKeptKey key{
        UI_ShownListGeneration(this),
        MsdfTextGpuRenderer::KeptSwitches() ^ (ui_CoverCull ? 1u : 0u) ^ (ui_PassLists ? 2u : 0u) ^
          (ui_DrawApart ? 8u : 0u) ^
          (anyClipped ? 4u : 0u), // a running transition makes hidden clipping controls count
        firstShown,
        UI_KeptEpoch()
      };
      kept->Begin(key, gUiKeptFrame, ui_KeptBlocksVerify);
    } else if (!ui_KeptBlocks) {
      FindKeptPlan(this, drawMask).Clear();
    }
  }
  std::optional<KeptBlockClient> keptClient;
  if (kept != nullptr) {
    keptClient.emplace(*primBatcher, effects);
  }
  std::uint32_t keptMismatches = kept != nullptr ? kept->Mismatches() : 0u;

  const bool renderSites = ui_RenderSites && scfa::gal::RenderProfiler::Enabled();
  static const char kKeptSite = 0;

  for (std::uint32_t childIndex = 0;; ++childIndex) {
    if (kept != nullptr) {
      const std::int64_t before = renderSites ? scfa::gal::RenderProfiler::NowTicks() : 0;
      for (std::size_t past = kept->Next(childIndex, *keptClient); past != childIndex;
           past = kept->Next(childIndex, *keptClient)) {
        childIndex = static_cast<std::uint32_t>(past);
      }
      if (renderSites) {
        RenderSite& site = FindRenderSite(&kKeptSite, "<kept blocks>");
        site.ticks += scfa::gal::RenderProfiler::NowTicks() - before;
        ++site.calls;
      }
    }
    CMauiControl* const* const renderedBegin = useShown ? shownCopy.data() : mRenderedChildren.begin();
    if (renderedBegin == nullptr) {
      break;
    }

    const std::int32_t renderedCount = useShown ? static_cast<std::int32_t>(shownCopy.size())
                                                : static_cast<std::int32_t>(mRenderedChildren.end() - renderedBegin);
    if (childIndex >= static_cast<std::uint32_t>(renderedCount)) {
      break;
    }

    CMauiControl* const childControl = renderedBegin[childIndex];
    if (childControl == nullptr || (childControl->IsHidden() && !(transitions && childControl->mLeaving))) {
      continue;
    }

    if ((drawMask & childControl->mRenderPass) == 0) {
      continue;
    }

    if (childIndex < firstShown && childControl->GetClass() != CUIWorldView::StaticGetClass()) {
      SCFA_PROFILE_COUNT("ui.covered", 1);
      continue;
    }

    // a group that draws nothing takes its effect too: the draws are then cut where the walk through every control
    // cuts them. Which controls share a draw decides whether it is kept as a layer (ui_DrawLayers), and a layer's
    // two blends round a translucent picture one level apart from a direct draw's one
    const bool underTransition = transitions && (!fastTransitions || childControl->mEffectMark == effectMark);
    if (transitions) {
      if (ui_TransitionFastVerify && !underTransition && !UI_TransitionEffect(childControl).IsIdentity()) {
        static int sWarnings = 0;
        if (sWarnings < 20) {
          ++sWarnings;
          const fa::string name = childControl->GetDebugName();
          scfa::Warnf(
            "ui_TransitionFastVerify: %s has a transition effect and was taken for one without", name.c_str()
          );
        }
      }
      if (!effects.Use(underTransition ? UI_TransitionEffect(childControl) : UiDrawEffect{})) {
        // faded out or scaled to nothing; it still ends a kept block, or one would reach over it and be drawn in
        // its place when it comes back
        if (kept != nullptr) {
          std::uint32_t noBlock = 0u;
          kept->Visited(childIndex, noBlock, kept->Frame(), false, *keptClient);
        }
        continue;
      }
    }

    if (anyClipped) {
      scfa::Rect2f clip{};
      bool clipped = false;
      CMauiControl* const childParent = childControl->GetParent();
      if (childParent != nullptr) {
        if (childParent == lastParent) {
          clipped = lastParentClipped;
          clip = lastParentClip;
        } else {
          CMauiControl* clipper = childParent;
          while (clipper != nullptr && !clipper->mClipChildren) {
            clipper = clipper->mParent;
          }
          if (clipper != nullptr) {
            bool cacheHit = false;
            for (std::size_t i = 0uz; i < clipCacheCount; ++i) {
              if (clipCache[i].control == clipper) {
                clipped = true;
                clip = clipCache[i].effectiveClip;
                cacheHit = true;
                break;
              }
            }
            if (!cacheHit) {
              clip = clipper->GetBoundsRect();
              scfa::Rect2f ancestorClip{};
              if (clipper->ComputeEffectiveClipRect(ancestorClip)) {
                clip.x0 = (std::max)(clip.x0, ancestorClip.x0);
                clip.z0 = (std::max)(clip.z0, ancestorClip.z0);
                clip.x1 = (std::min)(clip.x1, ancestorClip.x1);
                clip.z1 = (std::min)(clip.z1, ancestorClip.z1);
              }
              if (clipCacheCount < clipCache.size()) {
                clipCache[clipCacheCount++] = {clipper, clip};
              }
              clipped = true;
            }
          }
          lastParent = childParent;
          lastParentClipped = clipped;
          lastParentClip = clip;
        }
      }
      if (clipped) {
        if (clip.x1 <= clip.x0 || clip.z1 <= clip.z0) {
          continue;
        }
        primBatcher->SetClipRect(clip);
      } else if (primBatcher->HasClipRect()) {
        primBatcher->ClearClipRect();
      }
    }

    const bool apart = ui_DrawApart && childControl->mDrawApart;
    if (apart) {
      MSDF_FlushPendingText();
    }

    SCFA_PROFILE_COUNT("ui.rendered", 1);
    const std::size_t batchedBefore = primBatcher != nullptr ? primBatcher->mVertices.size() : 0uz;
    const std::uint32_t flushesBefore = gPrimBatcherFlushes;
    const auto batcherWho = [&] {
      if (ui_BatcherWho <= 0 || primBatcher == nullptr) {
        return;
      }
      const std::size_t batched = primBatcher->mVertices.size();
      if (batched == batchedBefore && gPrimBatcherFlushes == flushesBefore) {
        return;
      }
      --ui_BatcherWho;
      const fa::string name = childControl->GetDebugName();
      const scfa::Rect2f at = childControl->GetBoundsRect();
      scfa::Logf(
        "ui_BatcherWho: pass %d index %u %s at %.0f,%.0f %.0fx%.0f vertices %zu>%zu flushes %u",
        drawMask,
        childIndex,
        name.c_str(),
        at.x0,
        at.z0,
        at.x1 - at.x0,
        at.z1 - at.z0,
        batchedBefore,
        batched,
        gPrimBatcherFlushes - flushesBefore
      );
    };
    const auto renderChild = [&] {
      if (!renderSites) {
        childControl->DoRender(primBatcher, drawMask);
        return;
      }
      const std::type_info& controlClass = typeid(*childControl);
      const std::int64_t before = scfa::gal::RenderProfiler::NowTicks();
      childControl->DoRender(primBatcher, drawMask);
      const std::int64_t took = scfa::gal::RenderProfiler::NowTicks() - before;
      RenderSite& site = FindRenderSite(&controlClass, controlClass.name());
      site.ticks += took;
      ++site.calls;
    };
    if (kept == nullptr) {
      renderChild();
      batcherWho();
      continue;
    }
    MsdfTextGpuRenderer& renderer = MsdfTextGpuRenderer::Get();
    const bool records = kept->Records(childIndex);
    if (records) {
      renderer.BeginPiece();
    }
    renderChild();
    batcherWho();
    const bool empty = records && DrawsNothing(*childControl);
    const bool fromState = records && !empty && DrawsFromItsState(*childControl);
    const bool pieceKept = fromState && renderer.PieceKept();
    const bool keepable = (empty || pieceKept) && !underTransition && !apart;
    renderer.EndPiece();
    kept->Visited(
      childIndex,
      // a control that draws nothing has no drawing a block could hold, yet a transition starting on it must end the
      // block it lies in (UI_MarkTransitionSubtrees), so it remembers that block apart
      empty ? childControl->mSpanBlock : childControl->mKeptBlock,
      apart ? kept->Frame() : (empty ? 0u : childControl->mLookFrame), // a block never reaches over its draw's start
      keepable,
      *keptClient
    );
    if (kept->Mismatches() != keptMismatches) {
      const fa::string name = childControl->GetDebugName();
      scfa::Warnf("ui_KeptBlocksVerify: %s draws other than its block (pass %d)", name.c_str(), drawMask);
      keptMismatches = kept->Mismatches();
    }
    if (ui_KeptWho > 0 && !(records ? empty : DrawsNothing(*childControl))) {
      --ui_KeptWho;
      const fa::string name = childControl->GetDebugName();
      scfa::Logf(
        "ui_KeptWho: frame %u pass %d index %u %s block %u recorded %d state %d piece %d unchanged for %u frames",
        kept->Frame(),
        drawMask,
        childIndex,
        name.c_str(),
        childControl->mKeptBlock,
        records ? 1 : 0,
        (records ? fromState : DrawsFromItsState(*childControl)) ? 1 : 0,
        pieceKept ? 1 : 0,
        kept->Frame() - childControl->mLookFrame
      );
    }
  }
  if (kept != nullptr) {
    kept->End(*keptClient);
    if (kept->Mismatches() != keptMismatches) {
      scfa::Warnf("ui_KeptBlocksVerify: a block at the end of the list holds more than its controls draw");
    }
    SCFA_PROFILE_COUNT("ui.kept.blocks", static_cast<double>(kept->BlockCount()));
    if (ui_KeptBlocksVerify) {
      SCFA_PROFILE_COUNT("ui.kept.compared", static_cast<double>(kept->Compared()));
    }
  }
}

/**
 * Builds one frame control lane, seeds weak-self + deleted-control sentinel fields, creates one frame-owned wx event
 * mapper, and marks this control as requiring one frame update from itself as root owner.
 */
moho::CMauiFrame::CMauiFrame(
  LuaPlus::LuaObject* const luaObject,
  CMauiControl* const parent
)
  : CMauiControl(luaObject, parent, "frame")
{

  // Construct the weak self-reference; do not assign to it. This is fresh
  // memory - CMauiControl's ctor does not touch these bytes - so
  // weak_ptr::operator= would call weak_release() on whatever `pi_` happened to
  // hold and write through it.
  new (&mSelfWeak) std::weak_ptr<CMauiFrame>{};

  auto* const deletedListHead = static_cast<CMauiControlListNode*>(&mDeletedControlList);
  mDeletedControlList.mNext = deletedListHead;
  mDeletedControlList.mPrev = deletedListHead;

  mTargetHead = 0;
  mEventHandler = new CMauiEventMapper(this);

  SetNeedsFrameUpdate(true);
  mRootFrame = this;
}

/**
 * Purges pending deleted controls, releases one frame-owned wx event mapper, unlinks the deleted-control sentinel, and
 * then tears down base control state.
 */
moho::CMauiFrame::~CMauiFrame()
{
  PurgeDeleted();

  if (mEventHandler != nullptr) {
    delete mEventHandler;
    mEventHandler = nullptr;
  }

  mSelfWeak = std::weak_ptr<CMauiFrame>{};
}

/**
 * Deletes all controls queued in this frame's deleted-control intrusive list
 * and restores the list to empty-sentinel state.
 */
void moho::CMauiFrame::PurgeDeleted()
{
  // Never free while an event is being dispatched: the walk in
  // CMauiControl::PostEvent holds raw parent pointers across the script call
  // that destroyed them. The controls stay on the deleted list and the next
  // tick collects them.
  if (MauiEventDispatchInProgress()) {
    return;
  }

  auto* const deletedListHead = static_cast<CMauiControlListNode*>(&mDeletedControlList);
  while (deletedListHead->mNext != deletedListHead) {
    CMauiControlListNode* const deletedNode = deletedListHead->mPrev;
    deletedNode->ListUnlink();

    if (CMauiControl* const deletedControl = ControlFromParentListNode(deletedNode); deletedControl != nullptr) {
      delete deletedControl;
    }
  }
}

/**
 * Scans descendants and returns maximum control depth lane.
 */
float moho::CMauiFrame::GetTopmostDepth()
{
  float topmostDepth = scfa::nInf;
  for (CMauiControl* controlCursor = DepthFirstSuccessor(this); controlCursor != nullptr;
       controlCursor = controlCursor->DepthFirstSuccessor(this)) {
    const float controlDepth = controlCursor->Layout(moho::CMauiControl::kLayoutDepth);
    if (topmostDepth <= controlDepth) {
      topmostDepth = controlDepth;
    }
  }
  return topmostDepth;
}

/**
 * Logs base control debug state and this frame's event-handler address.
 */
void moho::CMauiFrame::Dump()
{
  CMauiControl::Dump();
  scfa::Logf("Root Frame, head=%p\n", static_cast<const void*>(mEventHandler));
}

/**
 * Resets frame origin to `(0,0)` and stores the size, in units, into the
 * width/height lazy-var lanes.
 */
void moho::CMauiFrame::SetBounds(
  const float width,
  const float height
)
{
  CScriptLazyVar_float::SetValue(&mLeftLV, 0.0f);
  CScriptLazyVar_float::SetValue(&mTopLV, 0.0f);
  CScriptLazyVar_float::SetValue(&mWidthLV, width);
  CScriptLazyVar_float::SetValue(&mHeightLV, height);
}

/**
 * Pins this frame as a shared owner by upgrading `mSelfWeak` to a temporary `shared_ptr` so the frame and its subtree
 * survive re-entrant per-control `Frame` callbacks.
 */
void moho::CMauiFrame::Frame(
  const float deltaSeconds
)
{

  // Pin this frame's shared owner for the duration of the tick so descendants
  // cannot tear down the root while they're still iterating.
  std::shared_ptr<CMauiFrame> selfLock(mSelfWeak);

  // FAF instrumentation (SCFA_GPU_PROFILE).
  const bool profiling = scfa::gal::RenderProfiler::Enabled();
  std::uint32_t ticked = 0U;
  // The walk's own time apart from the calls it makes, and what the per-call bookkeeping adds while profiling.
  const std::int64_t walkStart = profiling ? scfa::gal::RenderProfiler::NowTicks() : 0;
  std::int64_t callTicks = 0;
  std::int64_t probeTicks = 0;

  struct Tree
  {
    CMauiControl* root;
    [[nodiscard]] CMauiControl* Next(
      CMauiControl* const control
    ) const
    {
      return control->DepthFirstSuccessor(root);
    }
    [[nodiscard]] bool Asks(
      const CMauiControl* const control
    ) const
    {
      return control->mNeedsFrameUpdate;
    }
    [[nodiscard]] bool Invisible(
      const CMauiControl* const control
    ) const
    {
      return control->mInvisible;
    }
    [[nodiscard]] std::uint64_t Changes() const
    {
      return UI_FrameListChanges();
    }
  };
  Tree tree{this};
  auto call = [&](CMauiControl* const control) {
    float seconds = deltaSeconds;
    if (UI_SkipQuietFrame(*control, seconds)) {
      return;
    }
    ++ticked;
    const std::uint32_t stopsBefore = lua::script_watch::Stops();
    if (profiling) {
      const std::int64_t before = scfa::gal::RenderProfiler::NowTicks();
      const std::int64_t took = ProfiledControlFrame(control, seconds);
      callTicks += took;
      probeTicks += scfa::gal::RenderProfiler::NowTicks() - before - took;
    } else {
      control->Frame(seconds);
    }
    // Added in our engine implementation (ui_ScriptSeconds): it would hold up every frame from here on.
    if (lua::script_watch::Stops() != stopsBefore) {
      control->SetNeedsFrameUpdate(false);
      scfa::Warnf("The control whose OnFrame was stopped gets no more frames.");
    }
  };

  // Added in our engine implementation (UiFrameList.h): the kept list of the controls that ask, or the walk itself.
  UiFrameListCounts counts;
  CMauiControl* const firstControl = DepthFirstSuccessor(this);
  if (ui_FrameList) {
    counts = mFrameList.Run(firstControl, tree, call, ui_FrameListVerify);
    if (counts.differed) {
      SCFA_PROFILE_COUNT("ui.framelist.missed", 1);
      static int sWarnings = 0;
      if (sWarnings < 20) {
        ++sWarnings;
        scfa::Warnf("ui_FrameListVerify: the kept list of controls that ask for frames differs from the tree");
      }
    }
  } else {
    mFrameList.Forget();
    UiFrameList<CMauiControl>::Walk(firstControl, tree, call, counts);
  }

  // the controls under this root; with the kept list, as counted by the walk that made it
  SCFA_PROFILE_COUNT("ui.controls", counts.tree);
  SCFA_PROFILE_COUNT("ui.controls.invisible", counts.treeInvisible);
  SCFA_PROFILE_COUNT("ui.controls.walked", counts.visited);
  SCFA_PROFILE_COUNT("ui.onframe.calls", ticked);
  if (profiling) {
    const std::int64_t walkTicks = scfa::gal::RenderProfiler::NowTicks() - walkStart - callTicks - probeTicks;
    SCFA_PROFILE_COUNT("ui.onframe.walk.ns", scfa::gal::RenderProfiler::TicksToMilliseconds(walkTicks) * 1.0e6);
    SCFA_PROFILE_COUNT("ui.onframe.probe.ns", scfa::gal::RenderProfiler::TicksToMilliseconds(probeTicks) * 1.0e6);
  }

  const scfa::gal::CpuProfileScope profilePurge("UiPurge");
  PurgeDeleted();
  // Added in our engine implementation (the Android client): an edit box destroyed with the focus took it
  // without a word to the window, whose keyboard on the screen would stay up.
  MAUI_UpdateTyping(false);
  // selfLock dtor releases the pin here.
}

/**
 * Imports `/lua/maui/frame.lua`, calls `Frame()`, converts the return payload
 * to `CMauiFrame*`, and initializes the frame's weak self-owner lane.
 */
std::shared_ptr<moho::CMauiFrame> moho::CMauiFrame::Create(
  LuaPlus::LuaState* const state
)
{
  std::shared_ptr<CMauiFrame> outFrame{};
  if (state == nullptr || state->m_state == nullptr) {
    return outFrame;
  }

  lua_State* const rawState = state->m_state;
  const int savedTop = lua_gettop(rawState);

  LuaPlus::LuaObject moduleObject = SCR_Import(state, "/lua/maui/frame.lua");
  LuaPlus::LuaObject frameFactory = moduleObject.GetByName("Frame");
  frameFactory.PushStack(state);

  const int callStatus = LuaCallProtected(rawState, 0, 1);
  if (callStatus != 0) {
    const char* errorText = lua_tostring(rawState, -1);
    if (errorText == nullptr) {
      LuaPlus::LuaStackObject errorObject(state, -1);
      errorObject.TypeError("string");
      errorText = "<non-string>";
    }
    scfa::Warnf("Failure inside CMauiFrame::Create(): %s", errorText);
    lua_settop(rawState, savedTop);
    return outFrame;
  }

  LuaPlus::LuaObject frameLuaObject(state, -1);
  CMauiFrame* const frame = ResolveFrameFromLuaObjectOrError(frameLuaObject, state);
  if (frame != nullptr) {
    outFrame = std::shared_ptr<CMauiFrame>(frame);
    (void)AssignFrameWeakSelfFromSharedOwner(outFrame, &frame->mSelfWeak);
  }

  lua_settop(rawState, savedTop);
  return outFrame;
}

/**
 * Walks one frame subtree depth-first, hit-tests each control at `(x, y)`,
 * and calls `Dump()` on every control that matches.
 */
void moho::CMauiFrame::DumpControlsUnder(
  CMauiFrame* const frame,
  const float x,
  const float y
)
{
  for (CMauiControl* control = frame; control != nullptr; control = control->DepthFirstSuccessor(frame)) {
    if (UI_HitsOnScreen(control, x, y)) {
      control->Dump();
    }
  }
}

/**
 * Returns the cached reflection descriptor for `CMauiFrame`, resolved via
 * RTTI on first use.
 */
scfa::RType* moho::CMauiFrame::GetClass() const
{
  if (!sType) {
    sType = scfa::LookupRType(typeid(CMauiFrame));
  }
  return sType;
}

/**
 * Packs `{this, GetClass()}` as a reflection reference handle.
 */
scfa::RRef moho::CMauiFrame::GetDerivedObjectRef()
{
  return scfa::MakeSelfRef(this);
}
