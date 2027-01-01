// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation (dedicated-server plan WPL.4, WPR.11): the
// client-only part of moho/misc/StartupHelpers.cpp, moved unchanged: window and
// device options, the movie manager and its volume, adapter, fidelity, shadow
// and anti-aliasing setup, the user Lua state's command-line, texture,
// movie-volume, options and preference functions, and the range/vision renderer
// init that follows sim creation. Listed in sources.cmake right after
// StartupHelpers.cpp; its bootstrap registers its user-set forms in the order
// StartupHelpers.cpp did.

#include "moho/lua/CScrLuaInitForm.h"
#include "platform/EnvNames.h"
#include "platform/DisplayModes.h"
#include "platform/PictureSizes.h"
#include "platform/Window.h"
#include "moho/movie/sfd/IndependentSfdBackend.h"
#include "moho/misc/CommandLineWords.h"
#include "moho/misc/StartupHelpers.h"
#include "moho/app/CScApp.h"
#include "moho/app/DefaultSize.h"
#include "moho/app/LauncherPaths.h"
#include "legacy/containers/AutoPtr.h"
#include "legacy/containers/Set.h"
#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <fstream>
#include <ios>
#include <limits>
#include <map>
#include <mutex>
#include <new>
#include <vector>
#include <ostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <system_error>
#include <direct.h>
#include <Windows.h>
#include <mmsystem.h>
#include <mmreg.h>
#include <dsound.h>
#include <shellapi.h>
#include <ShlObj.h>
#include <Shlwapi.h>
#include "scfa/core/diagnostics/CommandLineRedact.h"
#include "scfa/core/utils/Global.h"
#include "scfa/core/utils/Logging.h"
#if SCFA_PLATFORM_WINDOWS // the Direct3D 10 backend: Windows only (issue #255)
#include "scfa/gal/backends/d3d10/DeviceD3D10.hpp"
#endif
// The Direct3D 9 backend is Windows-only (the Linux client, issue #255).
#if SCFA_PLATFORM_WINDOWS
#include "scfa/gal/backends/d3d9/DeviceD3D9.hpp"
#endif
#if SCFA_PLATFORM_POSIX
#include "platform/posix/SdlMovieSink.h" // movie sound on SDL3 (issue #255)
#endif
#include "scfa/gal/Device.hpp"
#include "scfa/gal/DeviceContext.hpp"
#include "scfa/gal/Error.hpp"
#include "scfa/core/reflection/Reflection.h"
#include "lua/LuaTableIterator.h"
#include "moho/app/WinApp.h"
#include "moho/app/AppRuntimeTypes.h"
#include "moho/console/CConCommand.h"
#include "moho/lua/CScrLuaBinder.h"
#include "moho/lua/CScrLuaObjectFactory.h"
#include "moho/misc/FileWaitHandleSet.h"
#include "moho/sim/CVFSImpl.h"
#include "moho/misc/XFileError.h"
#include "moho/render/textures/CD3DBatchTexture.h"
#include "moho/render/d3d/CD3DDevice.h"
#include "moho/render/RangeRenderer.h"
#include "moho/render/VisionRenderer.h"
#include "moho/render/WRenViewport.h"
#include "moho/misc/LaunchInfoBase.h"
#include "moho/sim/Sim.h"
#include "moho/sim/STIMap.h"
#include "moho/sim/SpecialFileType.h"
#include "moho/task/CTaskThread.h"
#include "moho/ui/CUIManager.h"
#include "lua/LuaCrashDump.h"
extern int __argc;
extern char** __argv;

using namespace moho;

/**
 * Added in our engine implementation: helpers shared with the file these
 * functions came from.
 */
namespace
{
  constexpr char kApplyMethodName[] = "Apply";
  constexpr char kCreateProfileMethodName[] = "CreateProfile";
  constexpr char kGetCurrentProfileMethodName[] = "GetCurrentProfile";
  constexpr char kGetOptionMethodName[] = "GetOption";
  constexpr char kOptionsApplyLuaRunErrorPrefix[] = "Failure running '/lua/options/optionslogic.lua':Apply %s";
  constexpr char kOptionsLogicModulePath[] = "/lua/options/optionslogic.lua";
  constexpr char kOptionsSetCustomDataLuaRunErrorPrefix[] =
    "Failure running '/lua/options/optionslogic.lua':OPTIONS_SetCustomData %s";
  constexpr char kProfileCurrentIndexKey[] = "current";
  constexpr char kProfileNameFieldName[] = "Name";
  constexpr char kProfileNetNameFieldName[] = "NetName";
  constexpr char kProfileProfilesPath[] = "profile.profiles";
  constexpr char kProfileRootKey[] = "profile";
  constexpr char kSetCustomDataMethodName[] = "SetCustomData";
  constexpr char kUserPrefsGetOptionLuaRunErrorPrefix[] = "Error running '/lua/user/prefs.lua:GetOption' : %s";
  constexpr char kUserPrefsLuaRunErrorPrefix[] = "Error running '/lua/user/prefs.lua' : %s";
  constexpr char kUserPrefsModulePath[] = "/lua/user/prefs.lua";
  [[nodiscard]] const fa::string& ReplayDirName()
  {
    static const fa::string kReplayDir("replays");
    return kReplayDir;
  }
  [[nodiscard]] const fa::string& SaveGameDirName()
  {
    static const fa::string kSaveGameDir("savegames");
    return kSaveGameDir;
  }
  [[nodiscard]] const fa::string& ScreenshotDirName()
  {
    static const fa::string kScreenshotDir("screenshots");
    return kScreenshotDir;
  }
  /**
   * Added in our engine implementation: MakeFolder for those who can go on without the folder. Windows' controlled
   * folder access, its protection against ransomware, keeps the programs it doesn't know out of the documents.
   */
  void TryMakeFolder(
    const std::string& engineFolder
  )
  {
    try {
      moho::MakeFolder(engineFolder);
    } catch (const std::runtime_error& error) {
      scfa::Warnf("%s", error.what());
    }
  }
  /**
   * Ordering for the adapter-mode dedup tree: width, then height, then refresh
   * rate.
   */
  struct ResolutionLess
  {
    [[nodiscard]] static bool operator()(
      const moho::Resolution& lhs,
      const moho::Resolution& rhs
    ) noexcept
    {
      if (lhs.width != rhs.width) {
        return lhs.width < rhs.width;
      }
      if (lhs.height != rhs.height) {
        return lhs.height < rhs.height;
      }
      return lhs.framesPerSecond < rhs.framesPerSecond;
    }
  };

  /**
   * The dedup is an RB-tree of `Resolution`, built on the stack by
   * `SetupPrimaryAdapterSettings` and `SetupSecondaryAdapterSettings` and torn
   * down when they return. The tree only suppresses repeats -- the option
   * states are published in the adapter's own order as the scan walks it.
   */
  using AdapterModeDedup = fa::set<moho::Resolution, ResolutionLess>;

  [[nodiscard]] bool IsModeAboveWindowMinimum(
    const scfa::gal::HeadAdapterMode& mode
  )
  {
    return mode.width >= static_cast<std::uint32_t>(moho::kSmallestScreen.width) &&
      mode.height >= static_cast<std::uint32_t>(moho::kSmallestScreen.height);
  }

  void AddOptionStateInteger(
    LuaPlus::LuaState* const state,
    LuaPlus::LuaObject* const statesTable,
    const std::int32_t index,
    const char* const text,
    const std::int32_t key
  )
  {
    if (state == nullptr || statesTable == nullptr) {
      return;
    }

    LuaPlus::LuaObject stateEntry(state);
    stateEntry.AssignNewTable(state, 0, 0);
    stateEntry.SetString("text", text != nullptr ? text : "");
    stateEntry.SetInteger("key", key);
    statesTable->SetObject(index, stateEntry);
  }
  void AddOptionStateString(
    LuaPlus::LuaState* const state,
    LuaPlus::LuaObject* const statesTable,
    const std::int32_t index,
    const char* const text,
    const char* const key
  )
  {
    if (state == nullptr || statesTable == nullptr) {
      return;
    }

    LuaPlus::LuaObject stateEntry(state);
    stateEntry.AssignNewTable(state, 0, 0);
    stateEntry.SetString("text", text != nullptr ? text : "");
    stateEntry.SetString("key", key != nullptr ? key : "");
    statesTable->SetObject(index, stateEntry);
  }
  [[nodiscard]] fa::string BuildModeKey(
    const scfa::gal::HeadAdapterMode& mode
  )
  {
    return scfa::STR_Printf("%u,%u,%u", mode.width, mode.height, mode.refreshRate);
  }
  /**
   * Formats one adapter mode label as `"<width>x<height>(<refresh>)"` for
   * startup option state text. `switches`: the display switches to the mode, whose rate then counts.
   */
  [[nodiscard]] fa::string BuildModeLabel(
    const scfa::gal::HeadAdapterMode& mode,
    const bool switches
  )
  {
    std::ostringstream stream;
    stream << mode.width << 'x' << mode.height;
    // Without a rate: a size of the picture, which sets none, or a rate the system does not tell.
    if (switches && mode.refreshRate != 0U) {
      stream << '(' << mode.refreshRate << ')';
    }
    return fa::string(stream.str().c_str());
  }
  [[nodiscard]] LuaPlus::LuaObject BuildOptionRoot(
    LuaPlus::LuaState* const state
  )
  {
    LuaPlus::LuaObject root(state);
    root.AssignNewTable(state, 0, 0);

    LuaPlus::LuaObject states(state);
    states.AssignNewTable(state, 0, 0);
    root.SetObject("states", states);

    return root;
  }
  /**
   * @brief Whether this start runs on one head, for the options list: the live head count where the device has
   * one, else the count startup makes from the kept texts (`moho::HeadsMadeAtStartup`) — the same number, and
   * the one reading `SC_PrimaryAdapter` acts on (`moho::OneHeadMade` in ResolutionCommands.cpp).
   */
  [[nodiscard]] bool OneHeadMadeNow();

  /**
   * Whether full screen at a resolution switches the display to it, or the display keeps its mode.
   */
  [[nodiscard]] bool FullscreenSwitchesDisplay()
  {
    return platform::window::ChangesDisplayMode() && !moho::APP_FitsResolution();
  }

  /**
   * The list both adapter option builders publish: the device's display modes for `adapterIndex` (gal::Device slot 5),
   * less the modes under the minimum window size and repeats.
   */
  [[nodiscard]] fa::vector<scfa::gal::HeadAdapterMode> CollectAdapterModes(
    const int adapterIndex
  )
  {
    fa::vector<scfa::gal::HeadAdapterMode> adapterModes;
    // Changed in our engine implementation (issue #566): the first head's modes are the window system's for the
    // display the game goes full screen on (the Display option, else the one the window is on), on every renderer.
    // Vulkan lists no modes of its own, so its Primary Adapter list held only Windowed and full screen could not
    // be chosen again; DXGI's list joined every output of the card. The device's own list stays for the second
    // head, for Direct3D 9 and 10, whose exclusive full screen takes only a mode (refresh rate included) its
    // adapter lists, and for the first head when the window system knows no modes.
    scfa::gal::Device* const device = scfa::gal::Device::GetInstance();
    const scfa::gal::DeviceContext* const context = device != nullptr ? device->GetDeviceContext() : nullptr;
    const bool exclusiveFullscreen = context != nullptr &&
      (context->mDeviceType == scfa::gal::DeviceApi::Direct3D9 ||
       context->mDeviceType == scfa::gal::DeviceApi::Direct3D10);
    if (adapterIndex == 0 && !exclusiveFullscreen) {
      int display = moho::APP_ChosenDisplay();
      if (display == 0 && moho::sMainWindow != nullptr) {
        display = platform::window::DisplayOfWindow(moho::sMainWindow->GetPlatformWindow());
      }
      std::vector<platform::window::DisplayMode> choices = platform::window::ListDisplayModes(display);
      // The profile's choice is listed also when the display has no such mode any more: the options screen puts another
      // one in place of a choice it can't find.
      moho::ResolutionTriple held{};
      (void)moho::CFG_ParseResolutionTriple(moho::OPTIONS_GetString("primary_adapter").c_str(), &held);
      const platform::window::DisplayMode chosen{held.width, held.height, held.framesPerSecond};
      if (FullscreenSwitchesDisplay()) {
        choices = platform::window::WithHeldMode(std::move(choices), chosen);
      } else {
        const bool mayBeSwitchedTo = platform::window::ChangesDisplayMode();
        choices = platform::window::PictureSizes(choices, chosen, mayBeSwitchedTo);
        // Where the old default key means borderless (one head, `OneHeadMadeNow`), the real 1024x768 stays
        // selectable under `1024,768,0`; the old key gets its own row only where the profile holds it. On Windows and
        // Linux the old key still is that size, so its row is the size's own. A profile without it gets `1024,768,0`
        // for the size there too: it tells a player's choice from the default that FAF writes into each new profile.
        const bool legacyHeld = moho::OPTIONS_GetString("primary_adapter").view() == moho::kLegacyPictureDefaultKey;
        if (OneHeadMadeNow() && !(legacyHeld && mayBeSwitchedTo)) {
          choices = platform::window::WithSizeRowRate(
            std::move(choices),
            moho::kSmallestScreen.width,
            moho::kSmallestScreen.height,
            0,
            legacyHeld
              ? platform::window::
                  DisplayMode{moho::kSmallestScreen.width, moho::kSmallestScreen.height, platform::window::kPictureSizeRate}
              : platform::window::DisplayMode{}
          );
        }
      }
      for (const platform::window::DisplayMode& mode : choices) {
        adapterModes.push_back(
          scfa::gal::HeadAdapterMode{
            static_cast<std::uint32_t>(mode.width),
            static_cast<std::uint32_t>(mode.height),
            static_cast<std::uint32_t>(std::max(0, mode.refreshHz))
          }
        );
      }
    }
    if (adapterModes.empty() && device != nullptr) {
      device->GetModesForAdapter(adapterModes, adapterIndex);
    }

    fa::vector<scfa::gal::HeadAdapterMode> modes;
    AdapterModeDedup published;
    for (const scfa::gal::HeadAdapterMode& adapterMode : adapterModes) {
      if (!IsModeAboveWindowMinimum(adapterMode)) {
        continue;
      }
      const moho::Resolution mode(
        static_cast<std::int32_t>(adapterMode.width),
        static_cast<std::int32_t>(adapterMode.height),
        static_cast<std::int32_t>(adapterMode.refreshRate)
      );
      if (published.contains(mode)) {
        continue;
      }
      (void)published.insert(mode);
      modes.push_back(adapterMode);
    }

    return modes;
  }
  /**
   * Routes Sofdec middleware errors into scfa warning logs.
   */
  int __cdecl ScfaSofDecError(
    std::uint32_t /*ignored*/,
    const char* const message
  )
  {
    scfa::Warnf("SofDec failure: %s", message);
    return 0;
  }

  /**
   * SCFA_HRTIMER=0 turns the 1 ms timer off; without it the number after /hrtimer decides, and the default is on.
   */
  [[nodiscard]] bool FineTimerWanted()
  {
    const char* const variable = std::getenv(SCFA_ENV("HRTIMER"));
    if (variable != nullptr && std::strcmp(variable, "0") == 0) {
      return false;
    }

    fa::vector<fa::string> values;
    const bool given = moho::CFG_GetArgOption("/hrtimer", 1, &values);
    return !given || values.empty() || std::atoi(values[0].c_str()) != 0;
  }

  /**
   * Asks Windows for 1 ms waits, once per process; our movie backend's ADXM_SetupThrd leaves that to its caller.
   */
  void UseFineTimer()
  {
    static std::once_flag sAsked;
    std::call_once(sAsked, [] {
      const char* outcome = "off";
      if (FineTimerWanted()) {
        outcome = ::timeBeginPeriod(1u) == TIMERR_NOERROR ? "on" : "failed";
      }
      scfa::Logf("time: 1 ms timer resolution %s", outcome);
    });
  }

  constexpr char kAntiAliasingKey[] = "antialiasing";
  constexpr char kCommandLineOverrideModeKey[] = "overridden";
  constexpr char kDebugFacilitiesEnabledHelpText[] =
    "bool DebugFacilitiesEnabled() - returns true if debug facilities are enabled.";
  constexpr char kDisabledModeKey[] = "disabled";
  constexpr char kFidelityKey[] = "fidelity";
  constexpr char kGetAntiAliasingOptionsHelpText[] = "obj GetAntiAliasingOptions()";
  constexpr char kGetCommandLineArgHelpText[] = "CommandArgTable GetCommandLineArg(option, number)";
  constexpr char kGetMovieVolumeHelpText[] = "GetMovieVolume()";
  constexpr char kGetOptionsHelpText[] = "obj GetOptions()";
  constexpr char kGetPreferenceHelpText[] = "obj GetPreference(string, [default])";
  constexpr char kGetTextureDimensionsHelpText[] = "width, height GetTextureDimensions(filename, border = 1)";
  constexpr char kHasCommandLineArgHelpText[] = "HasCommandLineArg(option)";
  constexpr char kLuaExpectedArgRangeWarning[] = "%s\n  accepts %d to %d arguments, but received %d";
  constexpr float kMovieSofdecVideoRefreshHz = 59.939999f;
  /**
   * The top of `SetMovieVolume`'s "0.0 - 2.0" range.
   */
  constexpr float kMovieVolumeScriptMax = 2.0f;
  constexpr char kPrimaryAdapterKey[] = "primary_adapter";
  constexpr char kSavePreferencesHelpText[] = "SavePreferences()";
  constexpr char kSecondaryAdapterKey[] = "secondary_adapter";

  bool OneHeadMadeNow()
  {
    scfa::gal::Device* const device = scfa::gal::Device::GetInstance();
    if (device != nullptr) {
      if (const scfa::gal::DeviceContext* const context = device->GetDeviceContext(); context != nullptr) {
        return moho::OneHeadMade(context->GetHeadCount());
      }
    }
    return moho::OneHeadAtStartup(
      moho::ClassifyPrimaryAdapter(moho::OPTIONS_GetString(kPrimaryAdapterKey).view()),
      !moho::OPTIONS_GetString(kSecondaryAdapterKey).equals_no_case(kDisabledModeKey),
      platform::window::ListDisplays().size() >= 2
    );
  }
  constexpr char kSetMovieVolumeHelpText[] = "SetMovieVolume(volume): 0.0 - 2.0";
  constexpr char kSetPreferenceHelpText[] = "SetPreference(string, obj)";
  constexpr char kShadowQualityKey[] = "shadow_quality";
  constexpr char kWindowedModeKey[] = "windowed";
  void RefreshFidelitySupportLanes(
    const scfa::gal::DeviceContext* const context
  )
  {
    if (context == nullptr) {
      return;
    }

    moho::graphics_FidelitySupported = context->mPixelShaderProfile > 5 ? 2 : 1;
    moho::shadow_FidelitySupported = context->mPixelShaderProfile > 5 ? 3 : 2;
  }
  [[nodiscard]] LuaPlus::LuaState* ResolveBindingLuaState(
    lua_State* const luaContext
  ) noexcept
  {
    return luaContext ? luaContext->stateUserData : nullptr;
  }
  [[nodiscard]] LuaPlus::LuaState* ResolveStartupLuaState()
  {
    if (moho::g_UIManager != nullptr && moho::g_UIManager->mLuaState != nullptr) {
      return moho::g_UIManager->mLuaState;
    }

    return moho::USER_GetLuaState();
  }
  /**
   * The one `CMovieManager`. `SetupBasicMovieManager` is its
   * `reset(new CMovieManager)` and `DestroyMovieManagerSingleton` its
   * `reset()`.
   */
  fa::auto_ptr<moho::CMovieManager> sMovieManager;
} // namespace

std::int32_t moho::wnd_MinCmdLineWidth = 1024;
std::int32_t moho::wnd_MinCmdLineHeight = 720;
std::int32_t moho::wnd_MinDragWidth = 1024;
std::int32_t moho::wnd_MinDragHeight = 768;
/**
 * Changed in our engine implementation: 1024x768 in the original game, which used the pair as the smallest size of a
 * full screen too (kSmallestScreen).
 */
std::int32_t moho::wnd_DefaultCreateWidth = moho::kDefaultScreen.width;
std::int32_t moho::wnd_DefaultCreateHeight = moho::kDefaultScreen.height;

/**
 * graphics_Fidelity: moho/misc/StartupHelpers.cpp (CEffectManagerImpl reads it).
 * Device caps and the options apply later.
 */
std::int32_t moho::graphics_FidelitySupported = 2;
std::int32_t moho::shadow_Fidelity = 2;
std::int32_t moho::shadow_FidelitySupported = 3;
bool moho::d3d_UseRefRast = false;
bool moho::d3d_ForceSoftwareVP = false;
bool moho::d3d_NoPureDevice = false;
bool moho::d3d_ForceDirect3DDebugEnabled = false;
bool moho::d3d_WindowsCursor = false;
std::uint32_t moho::sAdapterNotCLOverridden = 1;
bool moho::sDeviceLock = false;

/**
 * Resolves one command-line option with requested argument count. Returns a Lua array table of copied argument strings
 * when found, otherwise returns boolean false.
 */
int moho::cfunc_GetCommandLineArgL(
  LuaPlus::LuaState* const state
)
{
  if (state == nullptr || state->m_state == nullptr) {
    return 0;
  }

  moho::SCR_ExpectExactArgs(state, 2, kGetCommandLineArgHelpText);

  LuaPlus::LuaStackObject optionArg(state, 1);
  const char* const optionText = optionArg.GetString();
  // The text is Lua's, a mod's among it: a '%' in it read arguments that were never passed. "%n" wrote through one
  // on POSIX; the Windows CRT refuses it (an empty line).
  scfa::Logf("%s", optionText != nullptr ? optionText : "");

  LuaPlus::LuaStackObject requestedCountArg(state, 2);
  const int requestedArgCount = requestedCountArg.GetInteger();

  // Added in our engine implementation (issue #336): the options that carry a secret (the upload token, the server
  // token, the launcher's nonce) are for this client alone. Lua, mods' included, gets `false` for them, as if they
  // were not given, so no script can log them, show them or send them to other players.
  if (optionText != nullptr && scfa::diag::IsSecretOption(optionText)) {
    static bool sNoted = false;
    if (!sNoted) {
      sNoted = true;
      scfa::Logf("GetCommandLineArg: options that carry a secret are not given to Lua");
    }
    LuaPlus::LuaObject hidden(state);
    hidden.AssignBoolean(state, false);
    hidden.PushStack(state);
    return 1;
  }

  fa::vector<fa::string> optionValues;
  // Changed in our engine implementation: the next option is no value, so `/clan /country` has no clan.
  const bool foundOption = CFG_GetArgOption(optionText, static_cast<std::uint32_t>(requestedArgCount), &optionValues) &&
    (requestedArgCount != 1 || optionValues.empty() || !IsOptionWord(optionValues[0].c_str()));

  LuaPlus::LuaObject result(state);
  if (foundOption) {
    result.AssignNewTable(state, requestedArgCount, 0);

    if (requestedArgCount > 0) {
      const int cappedCount = std::min(requestedArgCount, static_cast<int>(optionValues.size()));
      for (int index = 0; index < cappedCount; ++index) {
        // Issue #336: values run on into the next options; they end before an option that carries a secret.
        if (scfa::diag::IsSecretOption(optionValues[static_cast<std::size_t>(index)].c_str())) {
          break;
        }
        LuaPlus::LuaObject value(state);
        value.AssignString(state, optionValues[static_cast<std::size_t>(index)].c_str());
        // `LuaObject::Insert(i, value)` (Lua `table.insert`), not a raw store.
        result.Insert(index + 1, value);
      }
    }
  } else {
    result.AssignBoolean(state, false);
  }

  result.PushStack(state);
  return 1;
}

/**
 * Lua C callback thunk that unwraps `lua_State*` and forwards to
 * `cfunc_GetCommandLineArgL`.
 */
int moho::cfunc_GetCommandLineArg(
  lua_State* const luaContext
)
{
  return cfunc_GetCommandLineArgL(ResolveBindingLuaState(luaContext));
}

/**
 * Returns/creates the global Lua binder definition for `GetCommandLineArg`.
 */
moho::CScrLuaInitForm* moho::func_GetCommandLineArg_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "GetCommandLineArg",
    &moho::cfunc_GetCommandLineArg,
    nullptr,
    "<global>",
    kGetCommandLineArgHelpText
  );
  return &binder;
}

/**
 * Resolves one command-line option and pushes whether it is present.
 */
int moho::cfunc_HasCommandLineArgL(
  LuaPlus::LuaState* const state
)
{
  if (state == nullptr || state->m_state == nullptr) {
    return 0;
  }

  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 1, kHasCommandLineArgHelpText);

  LuaPlus::LuaStackObject optionArg(state, 1);
  const char* const optionText = optionArg.GetString();

  fa::vector<fa::string> optionValues;
  const bool foundOption = CFG_GetArgOption(optionText, 0, &optionValues);
  lua_pushboolean(rawState, foundOption ? 1 : 0);
  return 1;
}

/**
 * Lua C callback thunk that unwraps `lua_State*` and forwards to
 * `cfunc_HasCommandLineArgL`.
 */
int moho::cfunc_HasCommandLineArg(
  lua_State* const luaContext
)
{
  return cfunc_HasCommandLineArgL(ResolveBindingLuaState(luaContext));
}

/**
 * Returns/creates the global Lua binder definition for `HasCommandLineArg`.
 */
moho::CScrLuaInitForm* moho::func_HasCommandLineArg_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "HasCommandLineArg",
    &moho::cfunc_HasCommandLineArg,
    nullptr,
    "<global>",
    kHasCommandLineArgHelpText
  );
  return &binder;
}

/**
 * Startup thunk that forwards registration to
 * `func_GetCommandLineArg_LuaFuncDef`.
 */
moho::CScrLuaInitForm* moho::register_GetCommandLineArg_LuaFuncDef()
{
  return func_GetCommandLineArg_LuaFuncDef();
}

/**
 * Startup thunk that forwards registration to
 * `func_HasCommandLineArg_LuaFuncDef`.
 */
moho::CScrLuaInitForm* moho::register_HasCommandLineArg_LuaFuncDef()
{
  return func_HasCommandLineArg_LuaFuncDef();
}

/**
 * Loads one texture by filename and optional border and returns
 * `(width, height)` on success, otherwise `nil`.
 */
int moho::cfunc_GetTextureDimensionsL(
  LuaPlus::LuaState* const state
)
{
  if (state == nullptr || state->m_state == nullptr) {
    return 0;
  }

  lua_State* const rawState = state->m_state;
  const int argumentCount = lua_gettop(rawState);
  if (argumentCount < 1 || argumentCount > 2) {
    LuaPlus::LuaState::Error(state, kLuaExpectedArgRangeWarning, kGetTextureDimensionsHelpText, 1, 2, argumentCount);
  }

  std::uint32_t border = 1u;
  if (argumentCount >= 2) {
    // The original looks for the border in a third argument, which it refuses above: a border always failed there.
    LuaPlus::LuaStackObject borderArg(state, 2);
    if (lua_type(rawState, 2) != LUA_TNUMBER) {
      LuaPlus::LuaStackObject::TypeError(&borderArg, "integer");
    }

    const double borderAsDouble = lua_tonumber(rawState, 2);
    const auto borderAsSignedInt = static_cast<int>(borderAsDouble);
    border = static_cast<std::uint32_t>(borderAsSignedInt);
  }

  LuaPlus::LuaStackObject filenameArg(state, 1);
  const char* filename = lua_tostring(rawState, 1);
  if (filename == nullptr) {
    LuaPlus::LuaStackObject::TypeError(&filenameArg, "string");
    filename = "";
  }

  const std::shared_ptr<CD3DBatchTexture> texture = sBatchTextureFromFile(filename, border);
  if (texture) {
    lua_pushnumber(rawState, static_cast<float>(static_cast<int>(texture->mWidth)));
    (void)lua_gettop(rawState);
    lua_pushnumber(rawState, static_cast<float>(static_cast<int>(texture->mHeight)));
    (void)lua_gettop(rawState);
    return 2;
  }

  lua_pushnil(rawState);
  (void)lua_gettop(rawState);
  return 1;
}

/**
 * Lua C callback thunk that unwraps `lua_State*` and forwards to
 * `cfunc_GetTextureDimensionsL`.
 */
int moho::cfunc_GetTextureDimensions(
  lua_State* const luaContext
)
{
  return cfunc_GetTextureDimensionsL(ResolveBindingLuaState(luaContext));
}

/**
 * Returns/creates the global Lua binder definition for
 * `GetTextureDimensions` in the user init set.
 */
moho::CScrLuaInitForm* moho::func_GetTextureDimensions_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "GetTextureDimensions",
    &moho::cfunc_GetTextureDimensions,
    nullptr,
    "<global>",
    kGetTextureDimensionsHelpText
  );
  return &binder;
}

/**
 * Lua C callback thunk that unwraps `lua_State*` and forwards to
 * `cfunc_SetMovieVolumeL`.
 */
int moho::cfunc_SetMovieVolume(
  lua_State* const luaContext
)
{
  return cfunc_SetMovieVolumeL(ResolveBindingLuaState(luaContext));
}

/**
 * Returns/creates the global Lua binder definition for `SetMovieVolume`.
 */
moho::CScrLuaInitForm* moho::func_SetMovieVolume_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "SetMovieVolume",
    &moho::cfunc_SetMovieVolume,
    nullptr,
    "<global>",
    kSetMovieVolumeHelpText
  );
  return &binder;
}

/**
 * Reads one volume argument, validates numeric type, and hands it to
 * `MOV_SetVolume`.
 */
int moho::cfunc_SetMovieVolumeL(
  LuaPlus::LuaState* const state
)
{
  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 1, kSetMovieVolumeHelpText);

  LuaPlus::LuaStackObject volumeArg(state, 1);
  if (lua_type(rawState, 1) != LUA_TNUMBER) {
    volumeArg.TypeError("number");
  }

  MOV_SetVolume(static_cast<float>(lua_tonumber(rawState, 1)));
  return 0;
}

/**
 * Lua C callback thunk that unwraps `lua_State*` and forwards to
 * `cfunc_GetMovieVolumeL`.
 */
int moho::cfunc_GetMovieVolume(
  lua_State* const luaContext
)
{
  return cfunc_GetMovieVolumeL(ResolveBindingLuaState(luaContext));
}

/**
 * Returns/creates the global Lua binder definition for `GetMovieVolume`.
 */
moho::CScrLuaInitForm* moho::func_GetMovieVolume_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "GetMovieVolume",
    &moho::cfunc_GetMovieVolume,
    nullptr,
    "<global>",
    kGetMovieVolumeHelpText
  );
  return &binder;
}

/**
 * Validates zero-argument call shape and pushes `MOV_GetVolume()`.
 */
int moho::cfunc_GetMovieVolumeL(
  LuaPlus::LuaState* const state
)
{
  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 0, kGetMovieVolumeHelpText);

  lua_pushnumber(rawState, MOV_GetVolume());
  (void)lua_gettop(rawState);
  return 1;
}

/**
 * Lua C callback thunk that unwraps `lua_State*` and forwards to
 * `cfunc_GetAntiAliasingOptionsL`.
 */
int moho::cfunc_GetAntiAliasingOptions(
  lua_State* const luaContext
)
{
  return cfunc_GetAntiAliasingOptionsL(ResolveBindingLuaState(luaContext));
}

/**
 * Returns/creates the global Lua binder definition for
 * `GetAntiAliasingOptions` in the user init set.
 */
moho::CScrLuaInitForm* moho::func_GetAntiAliasingOptions_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "GetAntiAliasingOptions",
    &moho::cfunc_GetAntiAliasingOptions,
    nullptr,
    "<global>",
    kGetAntiAliasingOptionsHelpText
  );
  return &binder;
}

/**
 * Builds and returns a Lua array-like table of anti-aliasing option keys from
 * active head sample modes (`0` disabled plus packed mode entries).
 */
int moho::cfunc_GetAntiAliasingOptionsL(
  LuaPlus::LuaState* const state
)
{
  if (state == nullptr || state->m_state == nullptr) {
    return 0;
  }

  moho::SCR_ExpectExactArgs(state, 0, kGetAntiAliasingOptionsHelpText);

  LuaPlus::LuaObject optionsTable(state);
  optionsTable.AssignNewTable(state, 0, 0);
  optionsTable.SetInteger(1, 0);

  scfa::gal::Device* const device = scfa::gal::Device::GetInstance();
  scfa::gal::DeviceContext* const context = device ? device->GetDeviceContext() : nullptr;
  const scfa::gal::Head* const head =
    (context != nullptr && context->GetHeadCount() > 0) ? &context->GetHead(0) : nullptr;

  if (head != nullptr) {
    const scfa::gal::HeadSampleOption* const begin = head->mStrs.begin();
    const scfa::gal::HeadSampleOption* const end = head->mStrs.end();
    if (begin != nullptr && end != nullptr) {
      std::int32_t tableIndex = 2;
      for (const scfa::gal::HeadSampleOption* it = begin; it != end; ++it) {
        // Sample count above the quality, the order CScApp unpacks.
        const std::uint32_t packedMode =
          (static_cast<std::uint32_t>(it->sampleType) << 5u) | static_cast<std::uint32_t>(it->sampleQuality);
        optionsTable.SetInteger(tableIndex++, static_cast<std::int32_t>(packedMode));
      }
    }
  }

  optionsTable.PushStack(state);
  return 1;
}

/**
 * Lua C callback thunk that unwraps `lua_State*` and forwards to
 * `cfunc_GetOptionsL`.
 */
int moho::cfunc_GetOptions(
  lua_State* const luaContext
)
{
  return cfunc_GetOptionsL(ResolveBindingLuaState(luaContext));
}

/**
 * Returns/creates the global Lua binder definition for `GetOptions` in the
 * user init set.
 */
moho::CScrLuaInitForm* moho::func_GetOptions_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(), "GetOptions", &moho::cfunc_GetOptions, nullptr, "<global>", "obj GetOptions()"
  );
  return &binder;
}

/**
 * Reads one options key string and pushes the current preference value.
 */
int moho::cfunc_GetOptionsL(
  LuaPlus::LuaState* const state
)
{
  if (state == nullptr || state->m_state == nullptr) {
    return 0;
  }

  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 1, kGetOptionsHelpText);

  LuaPlus::LuaStackObject keyArg(state, 1);
  const char* keyText = lua_tostring(rawState, 1);
  if (keyText == nullptr) {
    LuaPlus::LuaStackObject::TypeError(&keyArg, "string");
    keyText = "";
  }

  fa::string optionKey{};
  optionKey.assign_owned(keyText);

  // The option object lives on the preferences state; SCR_Copy rebuilds it on
  // the caller's state so numbers stay numbers. The preferences lock covers the
  // lookup and the copy (#247).
  LuaPlus::LuaObject valueObject;
  {
    const std::lock_guard<std::recursive_mutex> lock(USER_PreferencesLock());
    valueObject = SCR_Copy(USER_GetPreferences()->LookupCurrentOption(optionKey), state);
  }
  valueObject.PushStack(state);
  return 1;
}

/**
 * Lua C callback thunk that unwraps `lua_State*` and forwards to
 * `cfunc_GetPreferenceL`.
 */
int moho::cfunc_GetPreference(
  lua_State* const luaContext
)
{
  return cfunc_GetPreferenceL(ResolveBindingLuaState(luaContext));
}

/**
 * Returns/creates the global Lua binder definition for `GetPreference`
 * in the user init set.
 */
moho::CScrLuaInitForm* moho::func_GetPreference_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(), "GetPreference", &moho::cfunc_GetPreference, nullptr, "<global>", kGetPreferenceHelpText
  );
  return &binder;
}

/**
 * Resolves one preference key and returns its Lua object value, with optional
 * default object fallback from arg #2.
 */
int moho::cfunc_GetPreferenceL(
  LuaPlus::LuaState* const state
)
{
  if (state == nullptr || state->m_state == nullptr) {
    return 0;
  }

  lua_State* const rawState = state->m_state;
  const int argumentCount = lua_gettop(rawState);
  if (argumentCount < 1 || argumentCount > 2) {
    LuaPlus::LuaState::Error(state, kLuaExpectedArgRangeWarning, kGetPreferenceHelpText, 1, 2, argumentCount);
  }

  lua_settop(rawState, 2);

  LuaPlus::LuaStackObject keyArg(state, 1);
  const char* keyText = lua_tostring(rawState, 1);
  if (keyText == nullptr) {
    LuaPlus::LuaStackObject::TypeError(&keyArg, "string");
    keyText = "";
  }

  fa::string key;
  key.assign_owned(keyText);

  LuaPlus::LuaObject preferenceObject(state);
  preferenceObject.AssignNil(state);

  if (IUserPrefs* const preferences = USER_GetPreferences(); preferences != nullptr) {
    // The preferences table lives on the preferences LuaState, so the looked-up
    // value is bound to that state and cannot be pushed onto the caller's -
    // PushStack rejects it on `state->l_G == m_state->m_state->l_G`.
    const std::lock_guard<std::recursive_mutex> lock(USER_PreferencesLock()); // #247
    preferenceObject = SCR_Copy(preferences->LookupKey(key), state);
  }

  if (preferenceObject.IsNil()) {
    preferenceObject = LuaPlus::LuaObject(LuaPlus::LuaStackObject(state, 2));
  }

  preferenceObject.PushStack(state);
  return 1;
}

/**
 * Lua C callback thunk that unwraps `lua_State*` and forwards to
 * `cfunc_SetPreferenceL`.
 */
int moho::cfunc_SetPreference(
  lua_State* const luaContext
)
{
  return cfunc_SetPreferenceL(ResolveBindingLuaState(luaContext));
}

/**
 * Returns/creates the global Lua binder definition for `SetPreference`
 * in the user init set.
 */
moho::CScrLuaInitForm* moho::func_SetPreference_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(), "SetPreference", &moho::cfunc_SetPreference, nullptr, "<global>", kSetPreferenceHelpText
  );
  return &binder;
}

/**
 * Reads `(key, value)` from Lua and stores the preference object under `key`.
 */
int moho::cfunc_SetPreferenceL(
  LuaPlus::LuaState* const state
)
{
  if (state == nullptr || state->m_state == nullptr) {
    return 0;
  }

  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 2, kSetPreferenceHelpText);

  LuaPlus::LuaObject valueObject(LuaPlus::LuaStackObject(state, 2));

  LuaPlus::LuaStackObject keyArg(state, 1);
  const char* keyText = lua_tostring(rawState, 1);
  if (keyText == nullptr) {
    LuaPlus::LuaStackObject::TypeError(&keyArg, "string");
    keyText = "";
  }

  fa::string key;
  key.assign_owned(keyText);

  if (IUserPrefs* const preferences = USER_GetPreferences(); preferences != nullptr) {
    // The value arrives on the caller's Lua state, and the preference tree
    // lives on the preferences' own one, so it has to be copied across before
    // it can be stored. LuaObject::SetObject asserts that a table and the
    // value written into it share a state, and passing the caller's object
    // straight through tripped that on every SetPreference - which is as far
    // as userInit.lua got.
    const std::lock_guard<std::recursive_mutex> lock(USER_PreferencesLock()); // #247
    auto* const prefsState = static_cast<LuaPlus::LuaState*>(preferences->GetState());
    LuaPlus::LuaObject copiedValue = moho::SCR_Copy(valueObject, prefsState);
    preferences->SetObject(key, &copiedValue);
  }

  return 0;
}

/**
 * Validates zero-argument call shape and persists current user preferences.
 */
int moho::cfunc_SavePreferences(
  lua_State* const luaContext
)
{
  LuaPlus::LuaState* const state = LuaPlus::LuaState::CastState(luaContext);
  moho::SCR_ExpectExactArgs(state, 0, kSavePreferencesHelpText);

  USER_SavePreferences();
  return 0;
}

/**
 * Returns/creates the global Lua binder definition for `SavePreferences`
 * in the user init set.
 */
moho::CScrLuaInitForm* moho::func_SavePreferences_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "SavePreferences",
    &moho::cfunc_SavePreferences,
    nullptr,
    "<global>",
    kSavePreferencesHelpText
  );
  return &binder;
}

/**
 * Lua C callback thunk that unwraps `lua_State*` and forwards to
 * `cfunc_DebugFacilitiesEnabledL`.
 */
int moho::cfunc_DebugFacilitiesEnabled(
  lua_State* const luaContext
)
{
  return cfunc_DebugFacilitiesEnabledL(ResolveBindingLuaState(luaContext));
}

/**
 * Returns/creates the global Lua binder definition for
 * `DebugFacilitiesEnabled` in the user init set.
 */
moho::CScrLuaInitForm* moho::func_DebugFacilitiesEnabled_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "DebugFacilitiesEnabled",
    &moho::cfunc_DebugFacilitiesEnabled,
    nullptr,
    "<global>",
    kDebugFacilitiesEnabledHelpText
  );
  return &binder;
}

/**
 * Validates zero-argument call shape and returns whether debug facilities
 * are enabled.
 */
int moho::cfunc_DebugFacilitiesEnabledL(
  LuaPlus::LuaState* const state
)
{
  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 0, kDebugFacilitiesEnabledHelpText);

  lua_pushboolean(rawState, USER_DebugFacilitiesEnabled() ? 1 : 0);
  (void)lua_gettop(rawState);
  return 1;
}

/**
 * Opens DirectSound, hands it to the ADX middleware along with the default file system and thread setup, raises the
 * process timer resolution to 1 ms as that thread setup did, routes middleware errors to the log.
 */
moho::CMovieManager::CMovieManager()
  : mDirectSound(nullptr)
  , mPrimaryBuffer(nullptr)
{
  CreateDirectSound();

  ::ADXPC_SetupSoundDirectSound8(mDirectSound);
  ::ADXPC_SetupFileSystem(nullptr);
  ::ADXM_SetupThrd(nullptr);
  UseFineTimer();

  MwsfdInitPrm initParams{};
  initParams.vhz = kMovieSofdecVideoRefreshHz;
  initParams.disp_cycle = 1;
  initParams.disp_latency = 1;
  initParams.dec_svr = MWSFD_DEC_SVR_MAIN;

  ::ADXM_SetCbErr(&ScfaSofDecError, 0);
  ::mwPlyInitSfdFx(&initParams);
  mVolume = 0.0f;
}

/**
 * Unless `/nosound` is given, creates the DirectSound device at priority level on the main window and a 48 kHz 16-bit
 * stereo buffer with volume control.
 */
void moho::CMovieManager::CreateDirectSound()
{
  if (CFG_GetArgOption("/nosound", 0, nullptr)) {
    return;
  }

#if !SCFA_PLATFORM_WINDOWS
  // The Linux client (issue #255) has no DirectSound: the movie player's sound goes to an SDL3
  // audio stream (platform/posix/SdlMovieSink.cpp), and the device it is handed only says so.
  mDirectSound = platform::posix::MovieSoundDevice();
#else
  if (FAILED(::DirectSoundCreate(nullptr, &mDirectSound, nullptr))) {
    scfa::Logf("Could not create DirectSound.");
    return;
  }

  const HWND mainWindow = reinterpret_cast<HWND>(static_cast<std::uintptr_t>(sMainWindow->GetHandle()));
  if (FAILED(mDirectSound->SetCooperativeLevel(mainWindow, DSSCL_PRIORITY))) {
    scfa::Warnf("Could not set the cooperative level.");
    mDirectSound->Release();
    mDirectSound = nullptr;
    return;
  }

  WAVEFORMATEX waveFormat{};
  waveFormat.wFormatTag = WAVE_FORMAT_PCM;
  waveFormat.nChannels = 2;
  waveFormat.nSamplesPerSec = 48000;
  waveFormat.nAvgBytesPerSec = 192000;
  waveFormat.nBlockAlign = 4;
  waveFormat.wBitsPerSample = 16;

  DSBUFFERDESC bufferDesc{};
  bufferDesc.dwSize = sizeof(bufferDesc);
  bufferDesc.dwFlags = DSBCAPS_CTRLVOLUME;
  bufferDesc.dwBufferBytes = 576000;
  bufferDesc.lpwfxFormat = &waveFormat;
  if (FAILED(mDirectSound->CreateSoundBuffer(&bufferDesc, &mPrimaryBuffer, nullptr))) {
    scfa::Warnf("Could not create the primary sound buffer.");
    mDirectSound->Release();
    mDirectSound = nullptr;
  }
#endif
}

/**
 * Shuts Sofdec and the ADX manager down, releases the sound buffer and the
 * DirectSound device, and runs the ADX PC shutdown hook last.
 */
moho::CMovieManager::~CMovieManager()
{
  ::mwPlyFinishSfdFx();
  ::ADXM_Finish();
  ReleaseDirectSound();
  ::ADXPC_NoOpShutdownCallback();
}

/**
 * Releases the sound buffer, then the DirectSound device, nulling each. The
 * destructor and its deleting copy carry it inline.
 */
void moho::CMovieManager::ReleaseDirectSound()
{
  ::ADXPC_SetupSoundDirectSound8(nullptr);
#if SCFA_PLATFORM_WINDOWS
  if (mPrimaryBuffer != nullptr) {
    mPrimaryBuffer->Release();
    mPrimaryBuffer = nullptr;
  }
  if (mDirectSound != nullptr) {
    mDirectSound->Release();
    mDirectSound = nullptr;
  }
#else
  mDirectSound = nullptr; // the movie sound token (platform/posix/SdlMovieSink.h) owns nothing
#endif
}

/**
 * Stores a linear volume, capped at 1, as DirectSound attenuation in hundredths of a decibel: `DSBVOLUME_MIN` (-100 dB)
 * for 0 up to 0 for full volume, truncated to a whole unit.
 */
void moho::CMovieManager::SetVolume(
  float volume
)
{
  volume = std::min(1.0f, volume);
  mVolume = static_cast<float>(static_cast<std::int32_t>(DSBVOLUME_MIN - volume * DSBVOLUME_MIN));
  moho::sfd::SetVolume(static_cast<long>(mVolume));
}

/**
 * Publishes primary-adapter option states and default selection data for the
 * startup options UI.
 */
void moho::SetupPrimaryAdapterSettings()
{
  LuaPlus::LuaState* const state = ResolveStartupLuaState();
  if (state == nullptr) {
    return;
  }

  if (scfa::gal::Device* const device = scfa::gal::Device::GetInstance()) {
    RefreshFidelitySupportLanes(device->GetDeviceContext());
  }

  LuaPlus::LuaObject optionRoot = BuildOptionRoot(state);
  LuaPlus::LuaObject statesTable = optionRoot.GetByName("states");

  if (sAdapterNotCLOverridden != 0) {
    AddOptionStateString(state, &statesTable, 1, "<LOC OPTIONS_0070>Windowed", kWindowedModeKey);
    // Added in our engine implementation (issue #566): full screen at the display's own mode,
    // without a mode change.
    AddOptionStateString(state, &statesTable, 2, "Borderless window (desktop resolution)", moho::kBorderlessModeKey);

    fa::vector<scfa::gal::HeadAdapterMode> modes = CollectAdapterModes(0);
    // Where the display keeps its mode, the old default on one head is borderless: its entry stays, labelled
    // so (asked for only behind this gate, so other systems call as before). One head is the heads this start
    // made (`OneHeadMadeNow`), the same count `SC_PrimaryAdapter` reads — not the kept second adapter alone,
    // which decides the count only at startup.
    const bool oneHeadMade = !platform::window::ChangesDisplayMode() && OneHeadMadeNow();
    std::int32_t nextStateIndex = 3;
    const scfa::gal::HeadAdapterMode* const begin = modes.begin();
    const scfa::gal::HeadAdapterMode* const end = modes.end();
    if (begin != nullptr && end != nullptr) {
      for (const scfa::gal::HeadAdapterMode* it = begin; it != end; ++it) {
        const fa::string value = BuildModeKey(*it);
        fa::string label = BuildModeLabel(*it, FullscreenSwitchesDisplay());
        const std::string_view oldDefaultLabel =
          moho::LegacyPictureDefaultLabel(value.view(), oneHeadMade, !platform::window::ChangesDisplayMode());
        if (!oldDefaultLabel.empty()) {
          label.assign_owned(oldDefaultLabel);
        }
        AddOptionStateString(state, &statesTable, nextStateIndex, label.c_str(), value.c_str());
        ++nextStateIndex;
      }
    }

    // Changed in our engine implementation (issue #566): a new profile starts
    // borderless at the display's own resolution, 1024x768 full screen, changes
    // the display's mode.
    LuaPlus::LuaObject defaultValue(state);
    defaultValue.AssignString(state, moho::kBorderlessModeKey);
    OPTIONS_SetCustomData(kPrimaryAdapterKey, optionRoot, defaultValue);
    return;
  }

  AddOptionStateString(state, &statesTable, 1, "<LOC _Command_Line_Override>", kCommandLineOverrideModeKey);

  LuaPlus::LuaObject defaultValue(state);
  defaultValue.AssignString(state, kCommandLineOverrideModeKey);
  OPTIONS_SetCustomData(kPrimaryAdapterKey, optionRoot, defaultValue);
}

/**
 * Added in our engine implementation (issue #566): the Display option's states (key `display_monitor`): Automatic (0,
 * the display the window is on) and each display by its number, name and size.
 */
void moho::SetupDisplayAndCardSettings()
{
  LuaPlus::LuaState* const state = ResolveStartupLuaState();
  if (state == nullptr) {
    return;
  }

  {
    LuaPlus::LuaObject optionRoot = BuildOptionRoot(state);
    LuaPlus::LuaObject statesTable = optionRoot.GetByName("states");
    AddOptionStateInteger(state, &statesTable, 1, "Automatic (where the window is)", 0);
    const std::vector<platform::window::DisplayInfo> displays = platform::window::ListDisplays();
    for (std::size_t index = 0; index < displays.size(); ++index) {
      const platform::window::DisplayInfo& display = displays[index];
      // What a bug report needs: the displays the game sees, and how many full-screen modes each lists.
      scfa::Logf(
        "display %u: %s, %dx%d at %.5g Hz, %u full-screen modes%s",
        static_cast<unsigned>(index + 1U),
        display.name.c_str(),
        display.pixelWidth,
        display.pixelHeight,
        display.refreshHz,
        static_cast<unsigned>(platform::window::ListDisplayModes(static_cast<int>(index + 1U)).size()),
        display.primary ? ", primary" : ""
      );
      const fa::string text = scfa::STR_Printf(
        "%u: %s (%dx%d)%s",
        static_cast<unsigned>(index + 1U),
        display.name.empty() ? "Display" : display.name.c_str(),
        display.pixelWidth,
        display.pixelHeight,
        display.primary ? ", primary" : ""
      );
      AddOptionStateInteger(
        state, &statesTable, static_cast<std::int32_t>(index + 2U), text.c_str(), static_cast<std::int32_t>(index + 1U)
      );
    }
    LuaPlus::LuaObject defaultValue(state);
    defaultValue.AssignNumber(state, 0.0);
    OPTIONS_SetCustomData("display_monitor", optionRoot, defaultValue);
  }

  {
    LuaPlus::LuaObject optionRoot = BuildOptionRoot(state);
    LuaPlus::LuaObject statesTable = optionRoot.GetByName("states");
    AddOptionStateString(state, &statesTable, 1, "Automatic (the fastest)", "auto");
    std::vector<std::string> cards;
    if (scfa::gal::Device* const device = scfa::gal::Device::GetInstance()) {
      device->GetAdapterNames(cards);
    }
    std::vector<std::string> listed; // two cards of one model are one choice: the first of them
    for (const std::string& card : cards) {
      if (std::find(listed.begin(), listed.end(), card) != listed.end()) {
        continue;
      }
      listed.push_back(card);
      AddOptionStateString(
        state, &statesTable, static_cast<std::int32_t>(listed.size() + 1U), card.c_str(), card.c_str()
      );
    }
    LuaPlus::LuaObject defaultValue(state);
    defaultValue.AssignString(state, "auto");
    OPTIONS_SetCustomData("graphics_adapter", optionRoot, defaultValue);
  }
}

/**
 * Publishes secondary-adapter option states. When command-line adapter
 * override is active, publishes only the override lane.
 */
void moho::SetupSecondaryAdapterSettings(
  const bool adapterNotCommandLineOverridden
)
{
  LuaPlus::LuaState* const state = ResolveStartupLuaState();
  if (state == nullptr) {
    return;
  }

  LuaPlus::LuaObject optionRoot = BuildOptionRoot(state);
  LuaPlus::LuaObject statesTable = optionRoot.GetByName("states");

  if (sAdapterNotCLOverridden == 0) {
    AddOptionStateString(state, &statesTable, 1, "<LOC _Command_Line_Override>", kCommandLineOverrideModeKey);

    LuaPlus::LuaObject defaultValue(state);
    defaultValue.AssignString(state, kCommandLineOverrideModeKey);
    OPTIONS_SetCustomData(kSecondaryAdapterKey, optionRoot, defaultValue);
    return;
  }

  AddOptionStateString(state, &statesTable, 1, "<LOC _Disabled>", kDisabledModeKey);
  std::int32_t nextStateIndex = 2;

  if (!adapterNotCommandLineOverridden) {
    fa::vector<scfa::gal::HeadAdapterMode> modes = CollectAdapterModes(1);
    const scfa::gal::HeadAdapterMode* const begin = modes.begin();
    const scfa::gal::HeadAdapterMode* const end = modes.end();
    if (begin != nullptr && end != nullptr) {
      for (const scfa::gal::HeadAdapterMode* it = begin; it != end; ++it) {
        const fa::string label = BuildModeLabel(*it, platform::window::ChangesDisplayMode());
        const fa::string value = BuildModeKey(*it);
        AddOptionStateString(state, &statesTable, nextStateIndex, label.c_str(), value.c_str());
        ++nextStateIndex;
      }
    }
  }

  LuaPlus::LuaObject defaultValue(state);
  defaultValue.AssignString(state, kDisabledModeKey);
  OPTIONS_SetCustomData(kSecondaryAdapterKey, optionRoot, defaultValue);
}

/**
 * Publishes fidelity option states and default selection.
 */
void moho::SetupFidelitySettings()
{
  LuaPlus::LuaState* const state = ResolveStartupLuaState();
  if (state == nullptr) {
    return;
  }

  scfa::gal::Device* const device = scfa::gal::Device::GetInstance();
  const scfa::gal::DeviceContext* const context = device != nullptr ? device->GetDeviceContext() : nullptr;
  RefreshFidelitySupportLanes(context);

  LuaPlus::LuaObject optionRoot = BuildOptionRoot(state);
  LuaPlus::LuaObject statesTable = optionRoot.GetByName("states");

  AddOptionStateInteger(state, &statesTable, 1, "<LOC _Low>", 0);
  AddOptionStateInteger(state, &statesTable, 2, "<LOC _Medium>", 1);

  if (graphics_FidelitySupported > 1) {
    AddOptionStateInteger(state, &statesTable, 3, "<LOC _High>", 2);
  }

  LuaPlus::LuaObject defaultValue(state);
  defaultValue.AssignNumber(state, 1.0);
  OPTIONS_SetCustomData(kFidelityKey, optionRoot, defaultValue);
}

/**
 * Publishes shadow-quality option states and default selection.
 */
void moho::SetupShadowQualitySettings()
{
  LuaPlus::LuaState* const state = ResolveStartupLuaState();
  if (state == nullptr) {
    return;
  }

  scfa::gal::Device* const device = scfa::gal::Device::GetInstance();
  const scfa::gal::DeviceContext* const context = device != nullptr ? device->GetDeviceContext() : nullptr;
  RefreshFidelitySupportLanes(context);

  LuaPlus::LuaObject optionRoot = BuildOptionRoot(state);
  LuaPlus::LuaObject statesTable = optionRoot.GetByName("states");

  AddOptionStateInteger(state, &statesTable, 1, "<LOC _Off>", 0);
  AddOptionStateInteger(state, &statesTable, 2, "<LOC _Low>", 1);
  AddOptionStateInteger(state, &statesTable, 3, "<LOC _Medium>", 2);

  if (shadow_FidelitySupported > 2) {
    AddOptionStateInteger(state, &statesTable, 4, "<LOC _High>", 3);
  }

  LuaPlus::LuaObject defaultValue(state);
  defaultValue.AssignNumber(state, 1.0);
  OPTIONS_SetCustomData(kShadowQualityKey, optionRoot, defaultValue);
}

/**
 * Publishes anti-aliasing option states from active head sample-options list.
 */
void moho::SetupAntiAliasingSettings()
{
  LuaPlus::LuaState* const state = ResolveStartupLuaState();
  if (state == nullptr) {
    return;
  }

  LuaPlus::LuaObject optionRoot = BuildOptionRoot(state);
  LuaPlus::LuaObject statesTable = optionRoot.GetByName("states");
  AddOptionStateInteger(state, &statesTable, 1, "<LOC OPTIONS_0029>Off", 0);

  scfa::gal::Device* const device = scfa::gal::Device::GetInstance();
  const scfa::gal::DeviceContext* const context = device != nullptr ? device->GetDeviceContext() : nullptr;
  if (context != nullptr && context->GetHeadCount() > 0) {
    const scfa::gal::Head& head = context->GetHead(0);
    const scfa::gal::HeadSampleOption* const begin = head.mStrs.begin();
    const scfa::gal::HeadSampleOption* const end = head.mStrs.end();
    if (begin != nullptr && end != nullptr) {
      std::int32_t nextStateIndex = 2;
      for (const scfa::gal::HeadSampleOption* it = begin; it != end; ++it) {
        // Sample count above the quality: 2 samples are 64, as retail saved
        // them and as ApplyPackedAntiAliasing reads them back.
        const std::uint32_t packedMode = (it->sampleType << 5) | it->sampleQuality;
        AddOptionStateInteger(
          state, &statesTable, nextStateIndex, it->label.c_str(), static_cast<std::int32_t>(packedMode)
        );
        ++nextStateIndex;
      }
    }
  }

  LuaPlus::LuaObject defaultValue(state);
  defaultValue.AssignNumber(state, 0.0);
  OPTIONS_SetCustomData(kAntiAliasingKey, optionRoot, defaultValue);
}

/**
 * Emits one executable build timestamp line to the in-game console.
 */
namespace moho
{
  /**
   * Declared in StartupHelpers.h. Derived by Sim::Create_exxt from the loaded
   * heightmap's sample range and read by RangeRenderer::Init and
   * VisionRenderer::Init when they build their ring geometry.
   */
  float patch_maxMapHeight = 0.0f;
  float patch_minMapHeight = 0.0f;

  void PrintExecutableTimestampToConsole()
  {
    CON_Printf("Executable timestamp: %s", "Mon Jun 22 14:06:14 2009");
  }
} // namespace moho

/**
 * Creates the movie manager, destroying any previous one first.
 */
void moho::SetupBasicMovieManager()
{
  sMovieManager.reset(new CMovieManager());
}

/**
 * Destroys the movie manager. `CScApp::Destroy` carries this inline.
 */
void moho::DestroyMovieManagerSingleton()
{
  sMovieManager.reset();
}

/**
 * Clamps a script volume to [0, 2] and hands it to the movie manager, if there
 * is one. `cfunc_SetMovieVolumeL` carries this inline.
 */
void moho::MOV_SetVolume(
  float volume
)
{
  volume = std::max(std::min(kMovieVolumeScriptMax, volume), 0.0f);
  if (CMovieManager* const manager = sMovieManager.get(); manager != nullptr) {
    manager->SetVolume(volume);
  }
}

/**
 * Returns the movie manager's stored volume, or 1 without a manager. `cfunc_GetMovieVolumeL` carries this inline. The
 * stored value is DirectSound attenuation (-10000..0), not the 0..2 that `MOV_SetVolume` took.
 */
float moho::MOV_GetVolume()
{
  const CMovieManager* const manager = sMovieManager.get();
  return manager != nullptr ? manager->GetVolume() : 1.0f;
}

namespace
{
  /**
   * The client half of Sim_Create_exxt (StartupHelpers.cpp): scans the terrain heightfield for its extreme 16-bit
   * samples, publishes the map-height lanes the range and vision renderers build their rings from.
   */
  void InitRenderersForMapHeights(
    const moho::CHeightField& heights
  )
  {
    // Scan the terrain heightfield for its extreme 16-bit samples.
    const moho::CHeightField* const heightField = &heights;
    const std::int32_t sampleCount = heightField->height * heightField->width;
    const std::uint16_t* const samples = heightField->data;

    std::uint16_t minSample = 0xFFFFu;
    std::uint16_t maxSample = 0u;
    for (std::int32_t i = 0; i < sampleCount; ++i) {
      const std::uint16_t sample = samples[i];
      if (minSample > sample) {
        minSample = sample;
      }
      if (maxSample < sample) {
        maxSample = sample;
      }
    }

    // Binary mapping: the max-height lane is derived from the smallest sample
    // (minus a 5-unit offset) and the min-height lane from the largest sample.
    moho::patch_maxMapHeight = (static_cast<float>(minSample) * 0.0078125f) - 5.0f;
    moho::patch_minMapHeight = static_cast<float>(maxSample) * 0.0078125f;

    // Initialize the active viewport's range/vision renderers.
    if (moho::CD3DDevice* const device = moho::D3D_GetDevice(); device != nullptr) {
      if (moho::WRenViewport* const viewport = device->GetViewport(); viewport != nullptr) {
        viewport->mRangeRenderer.Init();
        viewport->mVisionRenderer.Init();
      }
    }
  }

  void InitRenderersForCreatedSim(
    moho::Sim& sim
  )
  {
    InitRenderersForMapHeights(*sim.mMapData->mHeightField);
  }

  [[maybe_unused]] const bool gSimCreatedRenderHookSet =
    (moho::sSimCreatedRenderHook = &InitRenderersForCreatedSim,
     moho::sMapHeightsRenderHook = &InitRenderersForMapHeights,
     true);

  /**
   * MOV_GetDuration's `sMovieManager.get() != nullptr` (StartupHelpers.cpp).
   */
  bool MovieManagerPresent()
  {
    return sMovieManager.get() != nullptr;
  }

  [[maybe_unused]] const bool gMovieManagerPresentSet = (moho::sMovieManagerPresent = &MovieManagerPresent, true);
} // namespace

namespace
{
  /**
   * Added in our engine implementation (dedicated-server plan WPL.4): this
   * file's Lua binders, the calls StartupHelpers.cpp's
   * StartupHelpersLuaFunctionBootstrap made for them, in the same order (see
   * that object for why a bootstrap is needed).
   */
  struct StartupClientHelpersLuaFunctionBootstrap
  {
    StartupClientHelpersLuaFunctionBootstrap()
    {
      (void)moho::register_GetCommandLineArg_LuaFuncDef();
      (void)moho::register_HasCommandLineArg_LuaFuncDef();
      (void)moho::func_GetTextureDimensions_LuaFuncDef();
      (void)moho::func_SetMovieVolume_LuaFuncDef();
      (void)moho::func_GetMovieVolume_LuaFuncDef();
      (void)moho::func_GetAntiAliasingOptions_LuaFuncDef();
      (void)moho::func_GetOptions_LuaFuncDef();
      (void)moho::func_GetPreference_LuaFuncDef();
      (void)moho::func_SetPreference_LuaFuncDef();
      (void)moho::func_SavePreferences_LuaFuncDef();
      (void)moho::func_DebugFacilitiesEnabled_LuaFuncDef();
    }
  };

  const StartupClientHelpersLuaFunctionBootstrap gStartupClientHelpersLuaFunctionBootstrap{};
} // namespace

/**
 * Selects one profile by name from `profile.profiles`, updates that profile's `NetName`, and sets `profile.current`;
 * when the profile name is missing, imports `/lua/user/prefs.lua` and invokes `CreateProfile(profileName)`.
 */
void moho::USER_SetCurrentProfile(
  const fa::string& profileName
)
{
  try {
    IUserPrefs* const preferences = USER_GetPreferences();
    if (preferences == nullptr) {
      return;
    }

    // Every object below lives on the preferences state (#247: USER_PreferencesLock).
    const std::lock_guard<std::recursive_mutex> lock(USER_PreferencesLock());
    LuaPlus::LuaObject rootPreferences = preferences->GetPreferenceTable();
    LuaPlus::LuaObject profileTable = rootPreferences.Lookup(kProfileProfilesPath);

    int selectedProfileIndex = -1;
    if (profileTable.IsTable()) {
      LuaPlus::LuaTableIterator iter(&profileTable, 1);
      while (!iter.m_isDone) {
        LuaPlus::LuaObject profileObject = iter.GetValue();
        LuaPlus::LuaObject nameObject = profileObject[kProfileNameFieldName];
        if (nameObject.IsString()) {
          const char* const candidateName = nameObject.GetString();
          if (profileName == (candidateName != nullptr ? candidateName : "")) {
            selectedProfileIndex = iter.GetKey().GetInteger();
            break;
          }
        }
        iter.Next();
      }
    }

    if (selectedProfileIndex == -1) {
      LuaPlus::LuaState* const state = USER_GetLuaState();
      LuaPlus::LuaObject prefsModule = SCR_Import(state, kUserPrefsModulePath);
      LuaPlus::LuaObject createProfileFnObject = prefsModule[kCreateProfileMethodName];
      LuaPlus::LuaFunction<LuaPlus::LuaObject> createProfileFn(createProfileFnObject);
      LuaPlus::LuaObject createdProfile = createProfileFn(profileName.c_str());
      (void)createdProfile;
      return;
    }

    LuaPlus::LuaObject selectedProfile = profileTable[selectedProfileIndex];
    selectedProfile.SetString(kProfileNetNameFieldName, profileName.c_str());

    LuaPlus::LuaObject profileRoot = rootPreferences[kProfileRootKey];
    profileRoot.SetInteger(kProfileCurrentIndexKey, selectedProfileIndex);
  } catch (const std::exception& exception) {
    scfa::Warnf(kUserPrefsLuaRunErrorPrefix, exception.what() != nullptr ? exception.what() : "");
  }
}

/**
 * Ensures user documents directories exist for:
 * `<Documents>\\My Games\\<Company>\\<Product>`.
 */
void moho::USER_EnsureDocumentDirectories()
{
  const fa::string folder = USER_GetAppDocDir();
  if (folder.empty()) {
    scfa::Warnf("Could not get the My Documents root");
    return;
  }
  TryMakeFolder(folder.to_std());
}

/**
 * `<Documents>\\My Games\\<Company>\\<Product>\\`; nothing without a Documents folder. Changed in our engine
 * implementation: "My Games" in every language, where a name in the game's own made another folder for each.
 */
fa::string moho::USER_GetAppDocDir()
{
  fa::string outDir;

  wchar_t documentsPath[MAX_PATH]{};
  if (::SHGetFolderPathW(nullptr, CSIDL_PERSONAL, nullptr, 0, documentsPath) < 0) {
    return outDir;
  }

  outDir = scfa::STR_WideToUtf8(documentsPath);
  (void)outDir.append("\\My Games\\");
  (void)outDir.append(moho::APP_GetCompanyName().view());
  outDir.push_back('\\');
  (void)outDir.append(moho::APP_GetProductName().view());
  outDir.push_back('\\');
  return outDir;
}

/**
 * Returns `<USER_GetAppDocDir()> + "savegames\\"`.
 */
fa::string moho::USER_GetSaveGameDir()
{
  return USER_GetAppDocDir() + SaveGameDirName() + "\\";
}

/**
 * Returns `<USER_GetAppDocDir()> + "replays\\"`.
 */
fa::string moho::USER_GetReplayDir()
{
  return USER_GetAppDocDir() + ReplayDirName() + "\\";
}

/**
 * Returns `<USER_GetAppDocDir()> + "screenshots\\"` and ensures the
 * screenshot directory exists. Changed in our engine implementation: without the folder the game goes
 * on without the picture; the key for it ended the program.
 */
fa::string moho::USER_GetScreenshotDir()
{
  fa::string outDir = USER_GetAppDocDir() + ScreenshotDirName() + "\\";
  TryMakeFolder(outDir.to_std());
  return outDir;
}

/**
 * Resolves the special-file directory/extension pair, ensures the root folder exists and lists its files by profile.
 */
void moho::USER_GetSpecialFiles(
  const ESpecialFileType specialFileType,
  std::string& outDirectory,
  std::string& outExtension,
  fa::map<fa::string, fa::vector<SSpecialFile>>& outFilesByProfile
)
{
  switch (specialFileType) {
  case ESpecialFileType::SaveGame:
    outDirectory = USER_GetSaveGameDir().to_std();
    outExtension = USER_GetSaveGameExt().to_std();
    break;
  case ESpecialFileType::Replay:
    outDirectory = USER_GetReplayDir().to_std();
    outExtension = USER_GetReplayExt().to_std();
    break;
  case ESpecialFileType::CampaignSave:
    outDirectory = USER_GetSaveGameDir().to_std();
    outExtension = USER_GetCampaignSaveExt().to_std();
    break;
  case ESpecialFileType::Screenshot:
  default: {
    ESpecialFileType reflectedType = specialFileType;
    scfa::RRef enumRef{};
    enumRef = scfa::MakeRRef<moho::ESpecialFileType>(&reflectedType);
    const fa::string lexical = enumRef.GetLexical();
    throw std::runtime_error(scfa::STR_Printf("Unsupported special file type %s", lexical.c_str()).to_std());
  }
  }

  TryMakeFolder(outDirectory); // without it there are no files in it, which is no error
  USER_ListSpecialFiles(outDirectory, outExtension, outFilesByProfile);
}

/**
 * Reads one options value from `/lua/user/prefs.lua:GetOption` and returns it
 * as an integer lane.
 */
std::int32_t moho::OPTIONS_GetInt(
  const scfa::StrArg key
)
{
  // The option is resolved through the Lua helper, not read straight off the
  // preference root - `GetOption` looks the key up inside the *current
  // profile's* `options` table. A direct `IUserPrefs::GetInteger(key)` used to
  // stand here, which searches the top level of `Game.prefs` where no option
  // key exists at all, so every engine option read as 0 (and, in
  // OPTIONS_GetString below, as "") for the whole session regardless of what
  // the player had configured.
  try {
    LuaPlus::LuaState* const state = USER_GetLuaState();
    LuaPlus::LuaObject prefsModule = SCR_Import(state, kUserPrefsModulePath);
    LuaPlus::LuaObject getOptionFnObject = prefsModule[kGetOptionMethodName];
    LuaPlus::LuaFunction<LuaPlus::LuaObject> getOptionFn(getOptionFnObject);
    LuaPlus::LuaObject optionValue = getOptionFn(key);
    return optionValue.GetInteger();
  } catch (const std::exception& exception) {
    scfa::Warnf(kUserPrefsGetOptionLuaRunErrorPrefix, exception.what() != nullptr ? exception.what() : "");
    return 0;
  }
}

/**
 * Reads one options value from `/lua/user/prefs.lua:GetOption` and returns it
 * as an owned `fa::string`.
 */
fa::string moho::OPTIONS_GetString(
  const scfa::StrArg key
)
{
  // Same `/lua/user/prefs.lua:GetOption` bridge as OPTIONS_GetInt above.
  // Reading the preference root directly instead (what used to be here) never
  // finds an option key, so `primary_adapter` came back empty and `CScApp`
  // could not tell windowed mode from a resolution triple - it fell through to
  // the two-head branch and built the render head at the default size no matter
  // what the player had chosen.
  try {
    LuaPlus::LuaState* const state = USER_GetLuaState();
    LuaPlus::LuaObject prefsModule = SCR_Import(state, kUserPrefsModulePath);
    LuaPlus::LuaObject getOptionFnObject = prefsModule[kGetOptionMethodName];
    LuaPlus::LuaFunction<LuaPlus::LuaObject> getOptionFn(getOptionFnObject);
    LuaPlus::LuaObject optionValue = getOptionFn(key);
    // An option the profile never set is nil (a new profile, a feature added since): the empty string, not an error in
    // the log each time the renderer asks for the level of a feature.
    const char* const optionText = !optionValue.IsNil() ? optionValue.GetString() : nullptr;
    fa::string result;
    result.assign_owned(optionText != nullptr ? optionText : "");
    return result;
  } catch (const std::exception& exception) {
    scfa::Warnf(kUserPrefsGetOptionLuaRunErrorPrefix, exception.what() != nullptr ? exception.what() : "");
    fa::string fallback;
    fallback.assign_owned("");
    return fallback;
  }
}

/**
 * Invokes `/lua/user/prefs.lua:GetOption(key)` and returns the value as one
 * boolean lane; on Lua bridge failure logs a warning and returns `false`.
 */
bool moho::OPTIONS_GetBool(
  const scfa::StrArg key
)
{
  try {
    LuaPlus::LuaState* const state = USER_GetLuaState();
    LuaPlus::LuaObject prefsModule = SCR_Import(state, kUserPrefsModulePath);
    LuaPlus::LuaObject getOptionFnObject = prefsModule[kGetOptionMethodName];
    LuaPlus::LuaFunction<LuaPlus::LuaObject> getOptionFn(getOptionFnObject);
    LuaPlus::LuaObject optionValue = getOptionFn(key);
    return optionValue.GetBoolean();
  } catch (const std::exception& exception) {
    scfa::Warnf(kUserPrefsGetOptionLuaRunErrorPrefix, exception.what() != nullptr ? exception.what() : "");
    return false;
  }
}

/**
 * Invokes `/lua/options/optionslogic.lua:Apply(true)` and discards the return
 * object. Lua bridge failures are logged without aborting startup flow.
 */
void moho::OPTIONS_Apply()
{
  try {
    LuaPlus::LuaState* const state = USER_GetLuaState();
    LuaPlus::LuaObject optionsModule = SCR_Import(state, kOptionsLogicModulePath);
    LuaPlus::LuaObject applyFnObject = optionsModule[kApplyMethodName];
    LuaPlus::LuaFunction<LuaPlus::LuaObject> applyFn(applyFnObject);
    // `call LuaPlus__LuaFunction__Call_True_Obj`: the single argument is the
    // boolean `true` - Apply's `startup` flag. Calling it with no arguments
    // (what used to be here) made `startup` false, and
    // `/lua/options/options.lua`'s primary_adapter handler is written as
    //
    //     set = function(key, value, startup)
    //         if not startup then ConExecute("SC_PrimaryAdapter " .. value) end
    //
    // so every launch re-ran the adapter console command. In windowed mode
    // that command resizes the frame to `Windows.Main.Previous.width/height`,
    // a pair of keys nothing in the engine or in lua/ ever writes, so it fell
    // back to wnd_DefaultCreateWidth/Height and shrank the window to 1024x768
    // on startup no matter what size the player had saved.
    LuaPlus::LuaObject callResult = applyFn(true);
    (void)callResult;
  } catch (const std::exception& exception) {
    scfa::Warnf(kOptionsApplyLuaRunErrorPrefix, exception.what() != nullptr ? exception.what() : "");
  }
}

/**
 * Invokes `/lua/options/optionslogic.lua:SetCustomData` for one option key
 * using `(customData, defaultValue)` Lua object lanes.
 */
void moho::OPTIONS_SetCustomData(
  const scfa::StrArg key,
  const LuaPlus::LuaObject& customData,
  const LuaPlus::LuaObject& defaultValue
)
{
  try {
    LuaPlus::LuaState* const state = customData.GetActiveState();
    LuaPlus::LuaObject optionsModule = SCR_Import(state, kOptionsLogicModulePath);
    LuaPlus::LuaObject setCustomDataFnObject = optionsModule[kSetCustomDataMethodName];
    LuaPlus::LuaFunction<LuaPlus::LuaObject> setCustomDataFn(setCustomDataFnObject);
    LuaPlus::LuaObject callResult = setCustomDataFn(key, customData, defaultValue);
    (void)callResult;
  } catch (const std::exception& exception) {
    scfa::Warnf(kOptionsSetCustomDataLuaRunErrorPrefix, exception.what() != nullptr ? exception.what() : "");
  }
}

/**
 * Invokes `/lua/user/prefs.lua:GetCurrentProfile()` and returns the profile
 * `Name` field.
 */
fa::string moho::OPTIONS_GetCurrentProfileName()
{
  fa::string profileName{};
  profileName.assign_owned("");

  try {
    LuaPlus::LuaState* const state = USER_GetLuaState();
    LuaPlus::LuaObject prefsModule = SCR_Import(state, kUserPrefsModulePath);
    LuaPlus::LuaObject getCurrentProfileFnObject = prefsModule[kGetCurrentProfileMethodName];
    LuaPlus::LuaFunction<LuaPlus::LuaObject> getCurrentProfileFn(getCurrentProfileFnObject);
    LuaPlus::LuaObject currentProfileObject = getCurrentProfileFn();
    LuaPlus::LuaObject profileNameObject = currentProfileObject[kProfileNameFieldName];

    const char* const profileNameText = profileNameObject.GetString();
    profileName.assign_owned(profileNameText != nullptr ? profileNameText : "");
  } catch (const std::exception& exception) {
    scfa::Warnf(kUserPrefsLuaRunErrorPrefix, exception.what() != nullptr ? exception.what() : "");
  }

  return profileName;
}

/**
 * Imports `/lua/SinglePlayerLaunch.lua` and invokes
 * `StartCommandLineSession(mapName, isPerfTest)`.
 */
bool moho::StartCommandLineSession(
  const scfa::StrArg mapName,
  const bool isPerfTest
)
{
  const char* const effectiveMapName = mapName != nullptr ? mapName : "";

  try {
    LuaPlus::LuaState* const state = USER_GetLuaState();
    if (state == nullptr) {
      throw std::runtime_error("USER_GetLuaState() returned null.");
    }

    const LuaPlus::LuaObject launchModule = SCR_ImportLuaModule(state, "/lua/SinglePlayerLaunch.lua");
    if (launchModule.IsNil()) {
      throw std::runtime_error("Unable to import '/lua/SinglePlayerLaunch.lua'.");
    }

    const LuaPlus::LuaObject launchFunction = SCR_GetLuaTableField(state, launchModule, "StartCommandLineSession");
    if (launchFunction.IsNil()) {
      throw std::runtime_error("Missing StartCommandLineSession Lua entrypoint.");
    }

    LuaPlus::LuaFunction<void> startCommandLineSession(launchFunction);
    startCommandLineSession(effectiveMapName, isPerfTest);
    return true;
  } catch (const std::exception& exception) {
    const fa::string message = scfa::STR_Printf(
      "Could not launch %s:\n%s", effectiveMapName, exception.what() != nullptr ? exception.what() : ""
    );
    scfa::Warnf("%s", message.c_str());
    WIN_OkBox("Ack!", message.c_str());
    return false;
  } catch (...) {
    const fa::string message = scfa::STR_Printf("Unable to launch %s:\nunknown error", effectiveMapName);
    scfa::Warnf("%s", message.c_str());
    WIN_OkBox("Ack!", message.c_str());
    return false;
  }
}
