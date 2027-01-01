// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/misc/StartupHelpers.h"
#include "platform/EnvNames.h"
#include "moho/lua/CScrLuaInitForm.h"

#include "legacy/algorithms/Sort.h"
#include "legacy/containers/AutoPtr.h"
#include "legacy/containers/Set.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <atomic>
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

#include "scfa/core/diagnostics/BuildInfo.h"
#include "scfa/core/utils/EmbeddedFiles.h"
#include "scfa/core/utils/Global.h"
#include "scfa/core/utils/Logging.h"
#include "scfa/core/reflection/Reflection.h"
#include "lua/LuaTableIterator.h"
#include "moho/client/Localization.h"
#include "moho/console/CConCommand.h"
#include "moho/lua/CScrLuaBinder.h"
#include "moho/lua/CScrLuaObjectFactory.h"
#include "moho/misc/CommandLineWords.h"
#include "moho/misc/GameFilesUpdate.h"
#include "moho/misc/ScfaLuaOverrides.h"
#include "moho/misc/FileWaitHandleSet.h"
#include "moho/misc/CDiskWatch.h"
#include "moho/sim/CVFSImpl.h"
#include "moho/misc/XFileError.h"
#include "moho/misc/LaunchInfoBase.h"
#include "moho/sim/Sim.h"
#include "moho/sim/STIMap.h"
#include "moho/sim/SpecialFileType.h"
#include "moho/core/CpuBudget.h"
#include "moho/core/ThreadPlacement.h"
#include "moho/task/CTaskThread.h"
#include "lua/LuaCrashDump.h"
#include "platform/CacheFolder.h"
#include "platform/NumberText.h"

extern int __argc;
extern char** __argv;

namespace
{
  std::mutex gDiskPathStateLock;
  std::filesystem::path gLaunchDirectory;
  /**
   * Added in our engine implementation: the mount table the file system was last built from
   * (DISK_MountDirectoryNow builds it again with more), and the file systems it replaced, kept for
   * threads still reading through them.
   */
  fa::vector<moho::SVFSMountPoint> gMountedPoints;
  std::size_t gStartupMountCount = 0; // gMountedPoints from the data-path script; the rest came later
  std::vector<moho::CVirtualFileSystem*> gRetiredFileSystems;
  bool gMountTableKnown = false;
  std::filesystem::path gDataPathScriptFile;
  std::vector<std::wstring> gAllowedProtocols;
  moho::SAppIdentity gAppIdentity{};
  [[maybe_unused]] std::uint8_t gAqtimeInstrumentationMode = 1; // only written, as in the retail game
  std::once_flag gAppIdentityInitOnce;
  /**
   * The loaded preferences. `USER_LoadPreferences` assigns its local `auto_ptr`
   * into it and `USER_GetPreferences` `reset`s it with defaults.
   */
  fa::auto_ptr<moho::IUserPrefs> sPreferences;
  std::atomic<bool> sSuppressPreferenceSaves{false};

  constexpr const char* kOptionPrefixes[] = {"/", "-", "+", "\\"};
  constexpr const char* kAdapterAliases[] = {"adapter"};
  constexpr const char* kMaximizeAliases[] = {"maximize", "maximized"};
  constexpr const char* kDualAliases[] = {"dual", "multi", "two"};
  constexpr const char* kHeadAliases[] = {"head", "monitor", "mon", "display"};
  constexpr const char* kFullscreenAliases[] = {"fullscreen"};
  constexpr const char* kWindowedAliases[] = {"windowed", "window", "size"};
  constexpr std::array<std::uint32_t, 4> kDefaultGameIdParts{0xFA42B43Au, 0x68BC5B02u, 0x4F701F15u, 0x7C3E8FB0u};

  constexpr moho::CfgAliasSet kOptionPrefixesSet{kOptionPrefixes, sizeof(kOptionPrefixes) / sizeof(kOptionPrefixes[0])};
  constexpr moho::CfgAliasSet kAdapterAliasesSet{kAdapterAliases, sizeof(kAdapterAliases) / sizeof(kAdapterAliases[0])};
  constexpr moho::CfgAliasSet kMaximizeAliasesSet{
    kMaximizeAliases,
    sizeof(kMaximizeAliases) / sizeof(kMaximizeAliases[0])
  };
  constexpr moho::CfgAliasSet kDualAliasesSet{kDualAliases, sizeof(kDualAliases) / sizeof(kDualAliases[0])};
  constexpr moho::CfgAliasSet kHeadAliasesSet{kHeadAliases, sizeof(kHeadAliases) / sizeof(kHeadAliases[0])};
  constexpr moho::CfgAliasSet kFullscreenAliasesSet{
    kFullscreenAliases,
    sizeof(kFullscreenAliases) / sizeof(kFullscreenAliases[0])
  };
  constexpr moho::CfgAliasSet kWindowedAliasesSet{
    kWindowedAliases,
    sizeof(kWindowedAliases) / sizeof(kWindowedAliases[0])
  };
  constexpr char kSHGetFolderPathHelpText[] = "(name, create?) -- Interface to Win32 SHGetFolderPath api";
  constexpr char kGetMovieDurationHelpText[] = "GetMovieDuration(localFileName)";
  constexpr char kUnknownShGetFolderPathIdErrorText[] = "Invalid id for SHGetFolderPath: %s";
  constexpr char kShGetFolderPathFailedErrorText[] = "SHGetFolderPath errors: %x";
  constexpr char kUnreachableAssertText[] = "Entered the supposedly unreachable.";
  constexpr char kScrUnsafeSourcePath[] = __FILE__;
  constexpr int kScrUnsafeUnknownPathLine = 95;
  constexpr float kWordFloatScale = 65536.0f;

  /**
   * Puts source in destination's place, or moves it there when there is none. A file that another program, or the game
   * this one takes over from, holds for a moment is tried again. False, with the error logged, when it stays held.
   */
  bool CopyOrReplacePreferenceFile(
    const wchar_t* const sourcePath,
    const wchar_t* const destinationPath
  )
  {
    if (sourcePath == nullptr || destinationPath == nullptr) {
      return false;
    }

    constexpr int kAttempts = 6;
    constexpr DWORD kWaitMs = 20u;
    bool replaces = false;
    DWORD errorCode = ERROR_SUCCESS;
    for (int attempt = 0; attempt < kAttempts; ++attempt) {
      if (attempt > 0) {
        ::Sleep(kWaitMs);
      }
      // Asked each time: a replacement that failed halfway can leave no old file, and then the new one is moved.
      replaces = ::PathFileExistsW(destinationPath) != FALSE;
      const BOOL done = replaces ? ::ReplaceFileW(destinationPath, sourcePath, nullptr, 0u, nullptr, nullptr)
                                 : ::MoveFileW(sourcePath, destinationPath);
      if (done != FALSE) {
        return true;
      }
      errorCode = ::GetLastError();
      if (::PathFileExistsW(sourcePath) == FALSE) {
        break; // nothing left to put there
      }
    }

    // Some errors come after the new file took the old one's place.
    if (replaces && ::PathFileExistsW(sourcePath) == FALSE && ::PathFileExistsW(destinationPath) != FALSE) {
      return true;
    }
    scfa::Warnf(
      replaces ? "could not replace file %s with %s [error %x]" : "could not move file to %s from %s [error %x]",
      scfa::STR_WideToUtf8(destinationPath).c_str(),
      scfa::STR_WideToUtf8(sourcePath).c_str(),
      errorCode
    );
    return false;
  }

  /**
   * Returns true when `value` can be serialized into valid preferences Lua text;
   * logs a warning and returns false for unsupported types so callers omit the
   * entry instead of writing an incomplete assignment.
   */
  [[nodiscard]] bool IsSupportedPreferenceValue(
    const LuaPlus::LuaObject& value
  )
  {
    const int type = value.Type();
    if (type == LUA_TBOOLEAN || type == LUA_TNUMBER || type == LUA_TSTRING || type == LUA_TTABLE) {
      return true;
    }
    LuaPlus::LuaState* const activeState = value.GetActiveState();
    lua_State* const rawState = activeState != nullptr ? activeState->m_state : nullptr;
    const char* const typeName = rawState != nullptr ? lua_typename(rawState, type) : "<unknown>";
    scfa::Warnf("Tried to store an unsupported type into prefs: %s", typeName != nullptr ? typeName : "<unknown>");
    return false;
  }

  /**
   * Serializes one Lua key/value lane to preferences text, recursively formatting
   * nested tables using indentation.
   */
  void SerializePreferenceLuaEntry(
    std::ostream& output,
    const fa::string& indent,
    LuaPlus::LuaObject keyObject,
    LuaPlus::LuaObject valueObject
  )
  {
    if (keyObject.Type() == LUA_TSTRING) {
      const char* const keyText = keyObject.GetString();
      if (scfa::STR_IsIdent(keyText != nullptr ? keyText : "")) {
        output << (keyText != nullptr ? keyText : "");
      } else {
        const fa::string quotedKey = moho::SCR_QuoteLuaString(keyText != nullptr ? keyText : "");
        output << '[' << quotedKey.c_str() << ']';
      }
      output << " = ";
    }

    switch (valueObject.Type()) {
    case LUA_TBOOLEAN:
      output << (valueObject.GetBoolean() ? "true" : "false");
      break;

    case LUA_TNUMBER: {
      const char* const valueText = valueObject.ToString();
      output << (valueText != nullptr ? valueText : "0");
      break;
    }

    case LUA_TSTRING: {
      const char* const valueText = valueObject.GetString();
      const fa::string quotedValue = moho::SCR_QuoteLuaString(valueText != nullptr ? valueText : "");
      output << quotedValue.c_str();
      break;
    }

    case LUA_TTABLE: {
      output << "{";
      fa::string nestedIndent = indent;
      nestedIndent.append("    ");

      int entryIndex = 0;
      for (LuaPlus::LuaTableIterator iter(&valueObject, 1); !iter.m_isDone; iter.Next()) {
        LuaPlus::LuaObject nestedValue(iter.GetValue());
        if (!IsSupportedPreferenceValue(nestedValue)) {
          continue;
        }
        if (entryIndex > 0) {
          output << ',';
        }

        output << '\n' << nestedIndent.c_str();
        LuaPlus::LuaObject nestedKey(iter.GetKey());
        SerializePreferenceLuaEntry(output, nestedIndent, nestedKey, nestedValue);
        ++entryIndex;
      }

      if (entryIndex == 0) {
        output << " }";
      } else {
        output << '\n' << indent.c_str() << '}';
      }
      break;
    }

    default:
      break;
    }
  }

  /**
   * Iterates root preferences table entries and emits one serialized Lua line
   * per entry to the target output stream.
   */
  void SerializePreferenceRootTable(
    std::ostream& output,
    LuaPlus::LuaObject preferenceTable
  )
  {
    LuaPlus::LuaTableIterator iter(&preferenceTable, 1);
    while (!iter.m_isDone) {
      fa::string indent;
      LuaPlus::LuaObject valueObject(iter.GetValue());
      LuaPlus::LuaObject keyObject(iter.GetKey());
      if (IsSupportedPreferenceValue(valueObject)) {
        SerializePreferenceLuaEntry(output, indent, keyObject, valueObject);
        output << '\n';
      }
      iter.Next();
    }
  }

  struct UnsafePathEntry
  {
    const char* key = nullptr;
    int csidl = 0;
  };

  constexpr UnsafePathEntry kUnsafePaths[] = {
    {"DESKTOP", 0},
    {"PERSONAL", 5},
    {"CSIDL_FAVORITES", 6},
    {"CSIDL_STARTUP", 7},
    {"CSIDL_RECENT", 8},
    {"SENDTO", 9},
    {"BITBUCKET", 10},
    {"STARTMENU", 11},
    {"MYDOCUMENTS", 12},
    {"MYMUSIC", 13},
    {"MYVIDEO", 14},
    {"DESKTOPDIRECTORY", 16},
    {"FONTS", 20},
    {"TEMPLATES", 21},
    {"COMMON_STARTMENU", 22},
    {"COMMON_PROGRAMS", 23},
    {"COMMON_STARTUP", 24},
    {"COMMON_DESKTOPDIRECTORY", 25},
    {"APPDATA", 26},
    {"LOCAL_APPDATA", 28},
    {"COMMON_FAVORITES", 31},
    {"COMMON_APPDATA", 35},
    {"PROGRAM_FILES", 38},
    {"MYPICTURES", 39},
    {"PROFILE", 40},
    {"SYSTEMX86", 41},
    {"PROGRAM_FILESX86", 42},
    {"PROGRAM_FILES_COMMON", 43},
    {"PROGRAM_FILES_COMMONX86", 44},
    {"COMMON_TEMPLATES", 45},
    {"COMMON_DOCUMENTS", 46},
    {"COMMON_MUSIC", 53},
    {"COMMON_PICTURES", 54},
    {"COMMON_VIDEO", 55},
    {nullptr, 0}
  };

  wchar_t gShGetFolderPathBuffer[MAX_PATH]{};

  [[nodiscard]] LuaPlus::LuaState* ResolveBindingLuaState(
    lua_State* const luaContext
  ) noexcept
  {
    return luaContext ? luaContext->stateUserData : nullptr;
  }

  [[nodiscard]] moho::CScrLuaInitFormSet& UnsafeLuaInitSet()
  {
    // Every file that wants this set must resolve the one that already
    // exists. Declaring a fresh static here creates a second set with the
    // same name, and SCR_FindLuaInitFormSet returns only the first - so
    // half the binders never get run.
    if (moho::CScrLuaInitFormSet* const existing = moho::SCR_FindLuaInitFormSet("Unsafe"); existing != nullptr) {
      return *existing;
    }

    static moho::CScrLuaInitFormSet sSet("Unsafe");
    return sSet;
  }

  [[nodiscard]] const UnsafePathEntry* FindUnsafePathByKey(
    const char* const key
  ) noexcept
  {
    if (key == nullptr) {
      return nullptr;
    }

    for (const UnsafePathEntry& entry : kUnsafePaths) {
      if (entry.key == nullptr) {
        break;
      }

      if (std::strcmp(key, entry.key) == 0) {
        return &entry;
      }
    }

    return nullptr;
  }

  template <lua_CFunction TFunction>
  void RegisterProcessControlLuaFunction(
    lua_State* const state,
    const char* const globalName
  ) noexcept
  {
    if (state == nullptr || globalName == nullptr || globalName[0] == '\0') {
      return;
    }

    lua_pushstring(state, globalName);
    lua_pushcclosure(state, TFunction, 0);
    lua_settable(state, LUA_GLOBALSINDEX);
  }

  [[nodiscard]] float MaskWordToFloat(
    const std::uint32_t value
  ) noexcept
  {
    const std::uint32_t low = value & 0xFFFFu;
    const std::uint32_t high = value >> 16u;
    return (static_cast<float>(high) * kWordFloatScale) + static_cast<float>(low);
  }

  /**
   * Reads one numeric priority-class argument from Lua and calls
   * `SetPriorityClass` on the current process.
   */
  int __cdecl lua_SetProcessPriority(
    lua_State* const state
  )
  {
    if (state == nullptr) {
      return 0;
    }

    const auto priorityClass = static_cast<DWORD>(static_cast<std::uint32_t>(luaL_checknumber(state, 1)));
    // Changed in our engine implementation: the replay viewer's hidden process runs the game's init file, which
    // asks for high priority. It stays below normal, or it competes with the game it works for.
    if (moho::CFG_GetArgOption("--keyframe-quiet", 0, nullptr)) {
      lua_pushboolean(state, 1);
      return 1;
    }
    const HMODULE kernelModule = ::GetModuleHandleA("kernel32.dll");
    using SetPriorityClassFn = BOOL(WINAPI*)(HANDLE, DWORD);
    auto* const setPriorityClass = kernelModule != nullptr
      ? reinterpret_cast<SetPriorityClassFn>(::GetProcAddress(kernelModule, "SetPriorityClass"))
      : nullptr;
    const BOOL result = setPriorityClass != nullptr ? setPriorityClass(::GetCurrentProcess(), priorityClass) : FALSE;
    lua_pushboolean(state, result != FALSE ? 1 : 0);
    return 1;
  }

  /**
   * Reads one numeric affinity mask argument from Lua and applies it to
   * the current process.
   */
  int __cdecl lua_SetProcessAffinity(
    lua_State* const state
  )
  {
    if (state == nullptr) {
      return 0;
    }

    const DWORD_PTR affinityMask = static_cast<DWORD_PTR>(static_cast<std::uint32_t>(luaL_checknumber(state, 1)));
    // Changed in our engine implementation: a server given its CPUs keeps them (ThreadPlacement.h), and
    // the worker pools see a new mask at once (CpuBudget.h).
    const bool result = moho::ProcessCpusAreLocked() || moho::SetProcessCpus(affinityMask);
    lua_pushboolean(state, result ? 1 : 0);
    return 1;
  }

  /**
   * Pushes `GetProcessAffinityMask` success flag plus current process/system
   * affinity masks as Lua numbers.
   */
  int __cdecl lua_GetProcessAffinity(
    lua_State* const state
  )
  {
    if (state == nullptr) {
      return 0;
    }

    DWORD_PTR processAffinityMask = 0;
    DWORD_PTR systemAffinityMask = 0;
    const BOOL result = ::GetProcessAffinityMask(::GetCurrentProcess(), &processAffinityMask, &systemAffinityMask);
    lua_pushboolean(state, result != FALSE ? 1 : 0);
    lua_pushnumber(state, MaskWordToFloat(static_cast<std::uint32_t>(processAffinityMask)));
    lua_pushnumber(state, MaskWordToFloat(static_cast<std::uint32_t>(systemAffinityMask)));
    return 3;
  }

  /**
   * Injects process-control Lua globals into an initialized Lua state.
   */
  void patch_InitLuaState(
    LuaPlus::LuaState* const state,
    const std::int32_t standardLibraries
  )
  {
    (void)standardLibraries;
    if (state == nullptr || state->m_state == nullptr) {
      return;
    }

    RegisterProcessControlLuaFunction<lua_GetProcessAffinity>(state->m_state, "GetProcessAffinityMask");
    RegisterProcessControlLuaFunction<lua_SetProcessAffinity>(state->m_state, "SetProcessAffinityMask");
    RegisterProcessControlLuaFunction<lua_SetProcessPriority>(state->m_state, "SetProcessPriority");
  }

  [[nodiscard]] const fa::string& SaveGameExtName()
  {
    static const fa::string kSaveGameExt("SaveGame");
    return kSaveGameExt;
  }

  [[nodiscard]] const fa::string& ReplayExtName()
  {
    static const fa::string kReplayExt("Replay");
    return kReplayExt;
  }

  [[nodiscard]] const fa::string& CampaignSaveExtName()
  {
    static const fa::string kCampaignSaveExt("CampaignSave");
    return kCampaignSaveExt;
  }

  [[nodiscard]]
  std::filesystem::path MakeAbsolutePath(
    const std::filesystem::path& path
  )
  {
    std::error_code ec;
    std::filesystem::path absolutePath = std::filesystem::absolute(path, ec);
    if (ec) {
      return {};
    }

    std::filesystem::path canonicalPath = std::filesystem::weakly_canonical(absolutePath, ec);
    if (ec) {
      return absolutePath;
    }

    return canonicalPath;
  }

  void SetIdentityString(
    fa::string& out,
    const char* const value
  )
  {
    out.assign_owned(value != nullptr ? value : "");
  }

  [[nodiscard]] bool IsValidAliasSet(
    const moho::CfgAliasSet& aliases
  )
  {
    return aliases.values != nullptr && aliases.count != 0;
  }

  [[nodiscard]] bool TryGetAliasedArgOption(
    const std::string& option,
    const std::uint32_t requiredArgCount,
    fa::vector<fa::string>* const outArgs
  )
  {
    if (option.empty()) {
      return false;
    }
    return moho::CFG_GetArgOption(option.c_str(), requiredArgCount, outArgs);
  }

  [[noreturn]] void ThrowStartupFileError(
    const char* const functionName,
    const char* const message
  )
  {
    std::uintptr_t callstack[32]{};
    const std::uint32_t frameCount = moho::PLAT_GetCallStack(nullptr, 32u, callstack);
    const fa::string errorText = scfa::STR_Printf(
      "%s: %s", functionName != nullptr ? functionName : "Moho::File", message != nullptr ? message : "File error."
    );
    throw moho::XFileError(errorText.to_std(), callstack, frameCount);
  }

  [[noreturn]] void ThrowFileDirCrtError(
    const char* const crtFunctionName
  )
  {
    const fa::string errnoDescription = moho::FILE_GetErrorFromErrno(errno);
    const fa::string detail = scfa::STR_Printf(
      "%s error: %s", crtFunctionName != nullptr ? crtFunctionName : "_getcwd", errnoDescription.c_str()
    );
    ThrowStartupFileError("Moho::FILE_Dir", detail.c_str());
  }

  /**
   * Returns the first element pointer for the allowed-protocol storage lane.
   */
  [[nodiscard]]
  const std::wstring* AllowedProtocolsBeginUnsafe()
  {
    return gAllowedProtocols.empty() ? nullptr : gAllowedProtocols.data();
  }

  /**
   * Returns one-past-last pointer for the allowed-protocol storage lane.
   */
  [[nodiscard]]
  const std::wstring* AllowedProtocolsEndUnsafe()
  {
    return gAllowedProtocols.empty() ? nullptr : gAllowedProtocols.data() + gAllowedProtocols.size();
  }

  /**
   * Returns the count of configured allowed URL protocols.
   */
  [[nodiscard]]
  std::size_t AllowedProtocolsCountUnsafe()
  {
    return gAllowedProtocols.size();
  }

  /**
   * Copies the process-global allowed protocol list into one output vector.
   */
  void CopyAllowedProtocols(
    std::vector<std::wstring>& outProtocols
  )
  {
    std::lock_guard<std::mutex> lock(gDiskPathStateLock);
    outProtocols.clear();
    const std::size_t count = AllowedProtocolsCountUnsafe();
    if (count == 0u) {
      return;
    }

    const std::wstring* const first = AllowedProtocolsBeginUnsafe();
    const std::wstring* const last = AllowedProtocolsEndUnsafe();
    if (first == nullptr || last == nullptr || first > last) {
      return;
    }

    outProtocols.assign(first, last);
  }

  [[nodiscard]]
  std::vector<std::wstring> CollectAllowedProtocolsFromLua(
    LuaPlus::LuaState* const state
  )
  {
    std::vector<std::wstring> protocols;
    if (state == nullptr) {
      return protocols;
    }

    LuaPlus::LuaObject protocolTable = state->GetGlobal("protocols");
    if (!protocolTable.IsTable()) {
      return protocols;
    }

    LuaPlus::LuaTableIterator iter(&protocolTable, 1);
    while (iter) {
      const char* const protocolName = iter.GetValue().GetString();
      if (protocolName != nullptr && protocolName[0] != '\0') {
        protocols.push_back(scfa::STR_Utf8ToWide(protocolName));
      }
      iter.Next();
    }

    return protocols;
  }

  /**
   * Reads the mount table the data-path script leaves in the global `path`. Each entry is a table carrying `dir` and
   * `mountpoint`, in table order, which is mount order.
   */
  [[nodiscard]] fa::vector<moho::SVFSMountPoint> CollectMountPointsFromLua(
    LuaPlus::LuaState* const state
  )
  {
    fa::vector<moho::SVFSMountPoint> mountPoints;
    if (state == nullptr) {
      return mountPoints;
    }

    LuaPlus::LuaObject pathTable = state->GetGlobal("path");
    if (!pathTable.IsTable()) {
      return mountPoints;
    }

    LuaPlus::LuaTableIterator iter(&pathTable, 1);
    while (iter) {
      LuaPlus::LuaObject entry = iter.GetValue();
      if (entry.IsTable()) {
        const char* const dir = entry["dir"].GetString();
        const char* const mountpoint = entry["mountpoint"].GetString();
        if (dir != nullptr && dir[0] != '\0') {
          mountPoints.push_back(moho::SVFSMountPoint(dir, mountpoint != nullptr ? mountpoint : "/"));
        }
      }
      iter.Next();
    }

    return mountPoints;
  }

  /**
   * Appends every directory the script lists in the global `hook`.
   */
  void CollectHookDirectoriesFromLua(
    LuaPlus::LuaState* const state,
    fa::vector<fa::string>& hookDirectories
  )
  {
    if (state == nullptr) {
      return;
    }

    LuaPlus::LuaObject hookTable = state->GetGlobal("hook");
    if (!hookTable.IsTable()) {
      return;
    }

    LuaPlus::LuaTableIterator iter(&hookTable, 1);
    while (iter) {
      const char* const hookDirectory = iter.GetValue().GetString();
      if (hookDirectory != nullptr && hookDirectory[0] != '\0') {
        hookDirectories.push_back(fa::string(hookDirectory));
      }
      iter.Next();
    }
  }

  /**
   * Added in our engine implementation: the folder holding the running executable, or empty
   * when it can't be read.
   */
  [[nodiscard]] std::filesystem::path EngineExecutableDirectory()
  {
    std::array<wchar_t, MAX_PATH> modulePath{};
    const DWORD length = ::GetModuleFileNameW(nullptr, modulePath.data(), static_cast<DWORD>(modulePath.size()));
    if (length == 0U || length >= modulePath.size()) {
      return {};
    }
    return std::filesystem::path(modulePath.data()).parent_path();
  }

  /**
   * Added in our engine implementation: builds the file system over `mountPoints` and puts in the FAF UI Lua that
   * scfa-re ships (scfa-lua.nx2 next to the executable, moho/misc/ScfaLuaOverrides.h).
   */
  [[nodiscard]] moho::CVirtualFileSystem* CreateEngineFileSystem(
    const fa::vector<moho::SVFSMountPoint>& mountPoints,
    const std::filesystem::path& launchDirectory
  )
  {
    // VFS_Create makes a CVFSImpl.
    auto* const vfs = static_cast<moho::CVFSImpl*>(moho::VFS_Create(mountPoints, launchDirectory));
    if (const std::filesystem::path executableDirectory = EngineExecutableDirectory(); !executableDirectory.empty()) {
      moho::SCFALUA_Apply(*vfs, executableDirectory);
    }
    return vfs;
  }

  /**
   * Added in our engine implementation: mounts the engine's own data at /scfa as a hook directory, whose scripts are
   * appended to the gamedata scripts of the same path. Done here because the init files belong to the FAF client.
   */
  void AppendEngineHookFolder(
    fa::vector<moho::SVFSMountPoint>& mountPoints,
    fa::vector<fa::string>* const hookDirectories
  )
  {
    const std::filesystem::path executableDirectory = EngineExecutableDirectory();
    if (executableDirectory.empty()) {
      return;
    }
    // The data is scfa.nx2, which the executable carries (issue #700, scfa/core/utils/EmbeddedFiles.h), or the `scfa`
    // folder (data/scfa in the repository) and scfa-ui.nx2 (the interface's typeface and logo,
    // cmake/ScfaUiArchive.cmake) next to it. In a development build the folder replaces the carried data; a release
    // build keeps its own, so files an older package left there can't mix with it. Never both: a hook removed from the
    // folder would still be found in the archive. An executable without the data (Linux, macOS, Android) uses the loose
    // files.
    std::error_code error;
    const std::filesystem::path folder = executableDirectory / L"scfa";
    const std::filesystem::path textures = executableDirectory / L"scfa-ui.nx2";
    const bool hasFolder = std::filesystem::is_directory(folder, error);
    const bool hasTextures = std::filesystem::is_regular_file(textures, error);
    std::wstring embedded;
    if (!hasFolder || scfa::diag::BuildIsRelease()) {
      embedded = scfa::EmbeddedDataArchive();
    }
    if (!embedded.empty()) {
      const fa::string archiveUtf8 = scfa::STR_WideToUtf8(embedded.c_str());
      mountPoints.push_back(moho::SVFSMountPoint(archiveUtf8.c_str(), "/scfa"));
      if (hookDirectories != nullptr) {
        hookDirectories->push_back("/scfa");
        scfa::Logf("engine hooks: %s, carried in the exe, mounted at /scfa", archiveUtf8.c_str());
        if (hasFolder || hasTextures) {
          scfa::Warnf(
            "engine hooks: this release uses the data it carries; the scfa folder and scfa-ui.nx2 next to it are left "
            "out (delete them)"
          );
        }
      }
      return;
    }
    if (hasTextures) {
      const fa::string texturesUtf8 = scfa::STR_WideToUtf8(textures.wstring().c_str());
      mountPoints.push_back(moho::SVFSMountPoint(texturesUtf8.c_str(), "/scfa"));
    }
    if (!hasFolder) {
      return;
    }
    const fa::string folderUtf8 = scfa::STR_WideToUtf8(folder.wstring().c_str());
    mountPoints.push_back(moho::SVFSMountPoint(folderUtf8.c_str(), "/scfa"));
    if (hookDirectories != nullptr) {
      hookDirectories->push_back("/scfa");
      scfa::Logf("engine hooks: %s mounted at /scfa", folderUtf8.c_str());
    }
  }

  /**
   * Builds one Lua string object using the preferences Lua state.
   */
  [[nodiscard]] LuaPlus::LuaObject BuildPreferenceStringObject(
    LuaPlus::LuaState* const state,
    const fa::string& value
  )
  {
    LuaPlus::LuaObject out;
    out.AssignString(state, value.c_str() != nullptr ? value.c_str() : "");
    return out;
  }

  /**
   * Builds one Lua array object from a string list, inserting one
   * `StringObject` element per index starting at 1.
   */
  [[nodiscard]] LuaPlus::LuaObject BuildPreferenceStringArrayObject(
    LuaPlus::LuaState* const state,
    const fa::list<fa::string>& values
  )
  {
    LuaPlus::LuaObject out;
    out.AssignNewTable(state, 0, 0);

    int luaIndex = 1;
    for (fa::list<fa::string>::const_iterator it = values.begin(); it != values.end(); ++it, ++luaIndex) {
      LuaPlus::LuaObject itemObject = BuildPreferenceStringObject(state, *it);
      out.Insert(luaIndex, itemObject);
    }

    return out;
  }

  /**
   * Builds one Lua boolean object using the preferences Lua state.
   */
  [[nodiscard]] LuaPlus::LuaObject BuildPreferenceBooleanObject(
    LuaPlus::LuaState* const state,
    const bool value
  )
  {
    LuaPlus::LuaObject out;
    out.AssignBoolean(state, value);
    return out;
  }

  /**
   * Builds one Lua integer object using the preferences Lua state.
   */
  [[nodiscard]] LuaPlus::LuaObject BuildPreferenceIntegerObject(
    LuaPlus::LuaState* const state,
    const std::int32_t value
  )
  {
    LuaPlus::LuaObject out;
    out.AssignInteger(state, value);
    return out;
  }

  /**
   * Builds one Lua number object using the preferences Lua state.
   */
  [[nodiscard]] LuaPlus::LuaObject BuildPreferenceNumberObject(
    LuaPlus::LuaState* const state,
    const float value
  )
  {
    LuaPlus::LuaObject out;
    out.AssignNumber(state, value);
    return out;
  }

  /**
   * Copy-constructs one Lua object lane from an existing source object.
   */
  [[nodiscard]] LuaPlus::LuaObject BuildPreferenceCopiedObject(
    const LuaPlus::LuaObject& source
  )
  {
    return LuaPlus::LuaObject(source);
  }

  /**
   * Splits dotted option path (`a.b.c`), walks/creates nested Lua tables, and
   * writes the final leaf as a Lua boolean object.
   */
  void SetPreferenceBooleanRecursive(
    LuaPlus::LuaState* const state,
    LuaPlus::LuaObject* const rootTable,
    const fa::string& dottedKey,
    const bool value
  )
  {
    if (state == nullptr || rootTable == nullptr) {
      return;
    }

    fa::vector<fa::string> tokens;
    fa::string token;
    const char* cursor = dottedKey.c_str();
    while (scfa::STR_GetToken(cursor, ".", token)) {
      tokens.push_back(token);
    }

    const fa::string* const begin = tokens.begin();
    const fa::string* const end = tokens.end();
    if (begin == nullptr || end == nullptr || begin == end) {
      return;
    }

    LuaPlus::LuaObject current(*rootTable);
    int index = 0;
    const int count = static_cast<int>(tokens.size());
    for (const fa::string* it = begin; it != end; ++it, ++index) {
      const char* const keyText = it->c_str() != nullptr ? it->c_str() : "";
      LuaPlus::LuaObject lane = current[keyText];

      if (index >= (count - 1)) {
        LuaPlus::LuaObject boolObject = BuildPreferenceBooleanObject(state, value);
        current.SetObject(keyText, boolObject);
      } else {
        if (lane.IsNil()) {
          lane.AssignNewTable(state, 0, 0);
          current.SetObject(keyText, lane);
        }
        current = current[keyText];
      }
    }
  }

  /**
   * Splits dotted option path (`a.b.c`), walks/creates nested Lua tables, and
   * writes the final leaf as a Lua integer object.
   */
  void SetPreferenceIntegerRecursive(
    LuaPlus::LuaState* const state,
    LuaPlus::LuaObject* const rootTable,
    const fa::string& dottedKey,
    const std::int32_t value
  )
  {
    if (state == nullptr || rootTable == nullptr) {
      return;
    }

    fa::vector<fa::string> tokens;
    fa::string token;
    const char* cursor = dottedKey.c_str();
    while (scfa::STR_GetToken(cursor, ".", token)) {
      tokens.push_back(token);
    }

    const fa::string* const begin = tokens.begin();
    const fa::string* const end = tokens.end();
    if (begin == nullptr || end == nullptr || begin == end) {
      return;
    }

    LuaPlus::LuaObject current(*rootTable);
    int index = 0;
    const int count = static_cast<int>(tokens.size());
    for (const fa::string* it = begin; it != end; ++it, ++index) {
      const char* const keyText = it->c_str() != nullptr ? it->c_str() : "";
      LuaPlus::LuaObject lane = current[keyText];

      if (index >= (count - 1)) {
        LuaPlus::LuaObject integerObject = BuildPreferenceIntegerObject(state, value);
        current.SetObject(keyText, integerObject);
      } else {
        if (lane.IsNil()) {
          lane.AssignNewTable(state, 0, 0);
          current.SetObject(keyText, lane);
        }
        current = current[keyText];
      }
    }
  }

  /**
   * Splits dotted option path (`a.b.c`), walks/creates nested Lua tables, and
   * writes the final leaf as a Lua number object.
   */
  void SetPreferenceNumberRecursive(
    LuaPlus::LuaState* const state,
    LuaPlus::LuaObject* const rootTable,
    const fa::string& dottedKey,
    const float value
  )
  {
    if (state == nullptr || rootTable == nullptr) {
      return;
    }

    fa::vector<fa::string> tokens;
    fa::string token;
    const char* cursor = dottedKey.c_str();
    while (scfa::STR_GetToken(cursor, ".", token)) {
      tokens.push_back(token);
    }

    const fa::string* const begin = tokens.begin();
    const fa::string* const end = tokens.end();
    if (begin == nullptr || end == nullptr || begin == end) {
      return;
    }

    LuaPlus::LuaObject current(*rootTable);
    int index = 0;
    const int count = static_cast<int>(tokens.size());
    for (const fa::string* it = begin; it != end; ++it, ++index) {
      const char* const keyText = it->c_str() != nullptr ? it->c_str() : "";
      LuaPlus::LuaObject lane = current[keyText];

      if (index >= (count - 1)) {
        LuaPlus::LuaObject numberObject = BuildPreferenceNumberObject(state, value);
        current.SetObject(keyText, numberObject);
      } else {
        if (lane.IsNil()) {
          lane.AssignNewTable(state, 0, 0);
          current.SetObject(keyText, lane);
        }
        current = current[keyText];
      }
    }
  }

  /**
   * Splits dotted option path (`a.b.c`) and walks/creates nested Lua tables,
   * then writes the final leaf as a Lua string object.
   */
  void SetPreferenceStringRecursive(
    LuaPlus::LuaState* const state,
    LuaPlus::LuaObject* const rootTable,
    const fa::string& dottedKey,
    const fa::string& value
  )
  {
    if (state == nullptr || rootTable == nullptr) {
      return;
    }

    fa::vector<fa::string> tokens;
    fa::string token;
    const char* cursor = dottedKey.c_str();
    while (scfa::STR_GetToken(cursor, ".", token)) {
      tokens.push_back(token);
    }

    const fa::string* const begin = tokens.begin();
    const fa::string* const end = tokens.end();
    if (begin == nullptr || end == nullptr || begin == end) {
      return;
    }

    LuaPlus::LuaObject current(*rootTable);
    int index = 0;
    const int count = static_cast<int>(tokens.size());
    for (const fa::string* it = begin; it != end; ++it, ++index) {
      const char* const keyText = it->c_str() != nullptr ? it->c_str() : "";
      LuaPlus::LuaObject lane = current[keyText];

      if (index >= (count - 1)) {
        LuaPlus::LuaObject stringObject = BuildPreferenceStringObject(state, value);
        current.SetObject(keyText, stringObject);
      } else {
        if (lane.IsNil()) {
          lane.AssignNewTable(state, 0, 0);
          current.SetObject(keyText, lane);
        }
        current = current[keyText];
      }
    }
  }

  /**
   * Splits dotted option path (`a.b.c`) and walks/creates nested Lua tables,
   * then writes the final leaf as a Lua string-array object.
   */
  void SetPreferenceStringArrayRecursive(
    LuaPlus::LuaState* const state,
    LuaPlus::LuaObject* const rootTable,
    const fa::string& dottedKey,
    const fa::list<fa::string>& values
  )
  {
    if (state == nullptr || rootTable == nullptr) {
      return;
    }

    fa::vector<fa::string> tokens;
    fa::string token;
    const char* cursor = dottedKey.c_str();
    while (scfa::STR_GetToken(cursor, ".", token)) {
      tokens.push_back(token);
    }

    const fa::string* const begin = tokens.begin();
    const fa::string* const end = tokens.end();
    if (begin == nullptr || end == nullptr || begin == end) {
      return;
    }

    LuaPlus::LuaObject current(*rootTable);
    int index = 0;
    const int count = static_cast<int>(tokens.size());
    for (const fa::string* it = begin; it != end; ++it, ++index) {
      const char* const keyText = it->c_str() != nullptr ? it->c_str() : "";
      LuaPlus::LuaObject lane = current[keyText];

      if (index >= (count - 1)) {
        LuaPlus::LuaObject arrayObject = BuildPreferenceStringArrayObject(state, values);
        current.SetObject(keyText, arrayObject);
      } else {
        if (lane.IsNil()) {
          lane.AssignNewTable(state, 0, 0);
          current.SetObject(keyText, lane);
        }
        current = current[keyText];
      }
    }
  }

  /**
   * Splits dotted option path (`a.b.c`) and walks/creates nested Lua tables,
   * then writes the final leaf as a copied Lua object lane.
   */
  void SetPreferenceObjectRecursive(
    LuaPlus::LuaState* const state,
    LuaPlus::LuaObject* const rootTable,
    const fa::string& dottedKey,
    const LuaPlus::LuaObject& value
  )
  {
    if (state == nullptr || rootTable == nullptr) {
      return;
    }

    fa::vector<fa::string> tokens;
    fa::string token;
    const char* cursor = dottedKey.c_str();
    while (scfa::STR_GetToken(cursor, ".", token)) {
      tokens.push_back(token);
    }

    const fa::string* const begin = tokens.begin();
    const fa::string* const end = tokens.end();
    if (begin == nullptr || end == nullptr || begin == end) {
      return;
    }

    LuaPlus::LuaObject current(*rootTable);
    int index = 0;
    const int count = static_cast<int>(tokens.size());
    for (const fa::string* it = begin; it != end; ++it, ++index) {
      const char* const keyText = it->c_str() != nullptr ? it->c_str() : "";
      LuaPlus::LuaObject lane = current[keyText];

      if (index >= (count - 1)) {
        LuaPlus::LuaObject copiedObject = BuildPreferenceCopiedObject(value);
        current.SetObject(keyText, copiedObject);
      } else {
        if (lane.IsNil()) {
          lane.AssignNewTable(state, 0, 0);
          current.SetObject(keyText, lane);
        }
        current = current[keyText];
      }
    }
  }

  /**
   * Runs the data-path script (init_faf.lua and the like) on a Lua state of its own and collects what it defines: the
   * allowed protocols, the mount table with the engine's own hook folder appended, and the hook directories when
   * `hookDirectories` is given. False when the script fails.
   */
  [[nodiscard]] bool RunDataPathScript(
    const std::filesystem::path& absoluteLaunchDirectory,
    const std::filesystem::path& absoluteScriptPath,
    std::vector<std::wstring>& allowedProtocols,
    fa::vector<moho::SVFSMountPoint>& mountPoints,
    fa::vector<fa::string>* const hookDirectories
  )
  {
    // Reaching for the UI manager's state instead was wrong twice over: nothing
    // has created it this early in startup, so it came back null and none of the
    // script's globals were ever read.
    LuaPlus::LuaState localStartupState{LuaPlus::LuaState::LIB_OSIO};
    lua::NameLuaVm(localStartupState.m_state, "Startup"); // diagnostics label only
    LuaPlus::LuaState* const startupState = &localStartupState;
    if (startupState->m_state == nullptr) {
      return false;
    }

    {
      patch_InitLuaState(startupState, LuaPlus::LuaState::LIB_OSIO);

      // Expose the "unsafe" bindings - the ones that reach the filesystem and the shell - to this state before the
      // script runs. init_faf.lua calls SHGetFolderPath at line 602 to find the shader cache.
      UnsafeLuaInitSet().RunInits(startupState);

      // Publish the two globals the data-path script reads. Both are set on the
      // globals table straight after patch_InitLuaState and before the script runs:
      // "LaunchDir" and "InitFileDir", each going through GetGlobals().SetString.
      // The value in both cases is a path rendered to a string - the launch
      // directory for the first, and the directory holding the script for the
      // second.
      //
      // Without them SupComDataPath.lua's `dofile(InitFileDir .. '\\init_faf.lua')`
      // concatenated a nil and the script never ran.
      // UTF-8, as every path the script gets (SHGetFolderPath) and passes on (issue #833).
      const std::string launchDirectoryText = moho::DISK_PathText(absoluteLaunchDirectory);
      const std::string initFileDirectoryText = moho::DISK_PathText(absoluteScriptPath.parent_path());
      LuaPlus::LuaObject startupGlobals = startupState->GetGlobals();
      startupGlobals.SetString("LaunchDir", launchDirectoryText.c_str());
      startupGlobals.SetString("InitFileDir", initFileDirectoryText.c_str());

      // Run the data-path script before reading anything out of it. Without this its globals were never defined, so the
      // protocol list below came back empty too and the mount table was never there to read.
      const fa::string scriptPathUtf8(moho::DISK_PathText(absoluteScriptPath).c_str());
      if (!moho::SCR_LuaDoFile(startupState, scriptPathUtf8.c_str(), nullptr)) {
        return false;
      }

      allowedProtocols = CollectAllowedProtocolsFromLua(startupState);
      mountPoints = CollectMountPointsFromLua(startupState);
      if (hookDirectories != nullptr) {
        CollectHookDirectoriesFromLua(startupState, *hookDirectories);
      }
      AppendEngineHookFolder(mountPoints, hookDirectories);
    }
    return true;
  }
} // namespace

namespace moho
{
  /**
   * SCFA_PREFS_NOLOCK=1 (test only, tests/prefs) gives each thread a lock of its own, so the threads no longer exclude
   * each other and the race the lock prevents comes back.
   */
  std::recursive_mutex& USER_PreferencesLock()
  {
    static const bool sPerThread = [] {
      char value[4] = {};
      return ::GetEnvironmentVariableA(SCFA_ENV("PREFS_NOLOCK"), value, sizeof(value)) == 1u && value[0] == '1';
    }();
    if (sPerThread) {
      thread_local std::recursive_mutex tLock;
      return tLock;
    }
    static std::recursive_mutex sLock;
    return sLock;
  }

  /**
   * The preferences live in a private Lua state as one root table, loaded from
   * and saved back to `mFilePath`.
   */
  class CUserPrefs final : public IUserPrefs
  {
  public:
    /**
     * Opens a base-library Lua state and gives it an empty root table.
     */
    CUserPrefs()
      : mFileName()
      , mFilePath()
      , mState(LuaPlus::LuaState::LIB_BASE)
      , mRoot()
    {
      lua::NameLuaVm(mState.m_state, "UserPrefs"); // diagnostics label only
      mRoot.AssignNewTable(&mState, 0, 0);
    }

    /**
     * Member destruction: the root table, the Lua state, then both strings.
     */
    ~CUserPrefs() override;

    /**
     * Returns the preferences file name.
     */
    fa::string* GetStr1() override;

    /**
     * Returns the resolved preferences path.
     */
    fa::string* GetStr2() override;

    /**
     * Looks up one key from the root preferences table and returns fallback when
     * the key is nil; otherwise returns Lua boolean conversion of that value.
     */
    bool GetBoolean(
      const fa::string& key,
      const bool fallback
    ) override
    {
      const std::lock_guard<std::recursive_mutex> lock(USER_PreferencesLock());
      const LuaPlus::LuaObject value = LookupKey(key);
      if (value.IsNil()) {
        return fallback;
      }

      return value.GetBoolean();
    }

    /**
     * Looks up one key from the root preferences table and returns fallback when
     * the key is nil; otherwise returns Lua integer conversion of that value.
     */
    std::int32_t GetInteger(
      const fa::string& key,
      const std::int32_t fallback
    ) override
    {
      const std::lock_guard<std::recursive_mutex> lock(USER_PreferencesLock());
      const LuaPlus::LuaObject value = LookupKey(key);
      if (value.IsNil()) {
        return fallback;
      }

      return value.GetInteger();
    }

    /**
     * Looks up one key from the root preferences table and returns fallback when
     * the key is nil; otherwise returns Lua number conversion of that value.
     */
    float GetNumber(
      const fa::string& key,
      const float fallback
    ) override
    {
      const std::lock_guard<std::recursive_mutex> lock(USER_PreferencesLock());
      const LuaPlus::LuaObject value = LookupKey(key);
      if (value.IsNil()) {
        return fallback;
      }

      return static_cast<float>(value.GetNumber());
    }

    /**
     * Reads one preference value as Lua string-convertible text and parses it
     * as hexadecimal (optional `0x` prefix), returning fallback on conversion failure.
     */
    std::uint32_t GetHex(
      const fa::string& key,
      const std::uint32_t fallback
    ) override
    {
      const std::lock_guard<std::recursive_mutex> lock(USER_PreferencesLock());
      const LuaPlus::LuaObject value = LookupKey(key);
      if (!value.IsConvertibleToString()) {
        return fallback;
      }

      const char* hexText = value.ToString();
      if (hexText == nullptr || hexText[0] == '\0') {
        return fallback;
      }

      if (_strnicmp(hexText, "0x", 2) == 0) {
        hexText += 2;
      }

      return static_cast<std::uint32_t>(scfa::STR_Xtoi(hexText));
    }

    /**
     * Reads one preference value from the local root table and returns either
     * the resolved string value or the provided fallback when key lookup is nil.
     */
    fa::string GetString(
      const fa::string& key,
      const fa::string& fallback
    ) override
    {
      const std::lock_guard<std::recursive_mutex> lock(USER_PreferencesLock());
      const LuaPlus::LuaObject value = LookupKey(key);
      if (value.IsNil()) {
        return fallback;
      }

      fa::string outValue;
      outValue.assign_owned(value.GetString());
      return outValue;
    }

    /**
     * Starts from one fallback string-array copy, then appends each string from
     * the local root table value when the resolved key is a Lua array-table.
     */
    fa::list<fa::string> GetStringArr(
      const fa::string& key,
      const fa::list<fa::string>& fallback
    ) override
    {
      const std::lock_guard<std::recursive_mutex> lock(USER_PreferencesLock());
      fa::list<fa::string> outValues = fallback;

      const LuaPlus::LuaObject value = LookupKey(key);
      if (value.IsNil() || !value.IsTable()) {
        return outValues;
      }

      const int count = value.GetN();
      for (int index = 1; index <= count; ++index) {
        fa::string itemValue;
        itemValue.assign_owned(value.GetByIndex(index).GetString());
        outValues.push_back(itemValue);
      }

      return outValues;
    }

    /**
     * Forwards to `SetPreferenceBooleanRecursive` over `mState`/`mRoot`.
     */
    void SetBoolean(
      const fa::string& key,
      const bool value
    ) override
    {
      const std::lock_guard<std::recursive_mutex> lock(USER_PreferencesLock());
      SetPreferenceBooleanRecursive(&mState, &mRoot, key, value);
    }

    /**
     * Forwards to `SetPreferenceIntegerRecursive` over `mState`/`mRoot`.
     */
    void SetInteger(
      const fa::string& key,
      const std::int32_t value
    ) override
    {
      const std::lock_guard<std::recursive_mutex> lock(USER_PreferencesLock());
      SetPreferenceIntegerRecursive(&mState, &mRoot, key, value);
    }

    /**
     * Forwards to `SetPreferenceNumberRecursive` over `mState`/`mRoot`.
     */
    void SetNumber(
      const fa::string& key,
      const float value
    ) override
    {
      const std::lock_guard<std::recursive_mutex> lock(USER_PreferencesLock());
      SetPreferenceNumberRecursive(&mState, &mRoot, key, value);
    }

    /**
     * Formats one unsigned integer as `0x%08x` and writes it through the
     * recursive string preference setter.
     */
    void SetHex(
      const fa::string& key,
      const std::uint32_t value
    ) override
    {
      const std::lock_guard<std::recursive_mutex> lock(USER_PreferencesLock());
      const fa::string valueText = scfa::STR_Printf("0x%08x", static_cast<unsigned int>(value));
      SetPreferenceStringRecursive(&mState, &mRoot, key, valueText);
    }

    /**
     * Forwards to `SetPreferenceStringRecursive` over `mState`/`mRoot`.
     */
    void SetString(
      const fa::string& key,
      const fa::string& value
    ) override
    {
      const std::lock_guard<std::recursive_mutex> lock(USER_PreferencesLock());
      SetPreferenceStringRecursive(&mState, &mRoot, key, value);
    }

    /**
     * Forwards to `SetPreferenceStringArrayRecursive` over `mState`/`mRoot`.
     */
    void SetStringArr(
      const fa::string& key,
      const fa::list<fa::string>& values
    ) override
    {
      const std::lock_guard<std::recursive_mutex> lock(USER_PreferencesLock());
      SetPreferenceStringArrayRecursive(&mState, &mRoot, key, values);
    }

    /**
     * Resolves one option value from the currently selected profile: `profile.profiles[profile.current].options[key]`.
     * The value stays bound to the preferences state.
     */
    LuaPlus::LuaObject LookupCurrentOption(
      const fa::string& key
    ) override
    {
      const std::lock_guard<std::recursive_mutex> lock(USER_PreferencesLock());
      LuaPlus::LuaObject currentProfile = mRoot.Lookup("profile.current");
      if (currentProfile.IsNil()) {
        return currentProfile;
      }

      LuaPlus::LuaObject profiles = mRoot.Lookup("profile.profiles");
      if (profiles.IsNil()) {
        return profiles;
      }

      const int profileIndex = static_cast<int>(currentProfile.GetNumber());
      LuaPlus::LuaObject profileObject = profiles[profileIndex];
      LuaPlus::LuaObject optionsObject = profileObject.Lookup("options");
      if (optionsObject.IsNil() || !optionsObject.IsTable()) {
        return optionsObject;
      }

      return optionsObject.Lookup(key.c_str());
    }

    /**
     * Resolves one root preference table entry by key from `mRoot`.
     */
    LuaPlus::LuaObject LookupKey(
      const fa::string& key
    ) override
    {
      const std::lock_guard<std::recursive_mutex> lock(USER_PreferencesLock());
      if (mRoot.IsNil()) {
        return LuaPlus::LuaObject(mRoot);
      }

      return mRoot.Lookup(key.c_str());
    }

    /**
     * Copy-constructs a LuaObject from mRoot into the caller's return buffer.
     */
    LuaPlus::LuaObject GetPreferenceTable() override
    {
      const std::lock_guard<std::recursive_mutex> lock(USER_PreferencesLock());
      return mRoot;
    }

    /**
     * Forwards to `SetPreferenceObjectRecursive` over `mState`/`mRoot`.
     */
    void SetObject(
      const fa::string& key,
      void* const valueObject
    ) override
    {
      const std::lock_guard<std::recursive_mutex> lock(USER_PreferencesLock());
      SetPreferenceObjectRecursive(&mState, &mRoot, key, *static_cast<LuaPlus::LuaObject*>(valueObject));
    }

    /**
     * Returns the underlying Lua state object pointer used by preferences.
     */
    void* GetState() override;

    [[nodiscard]] LuaPlus::LuaState* GetStateMutable() noexcept
    {
      return &mState;
    }

    [[nodiscard]] LuaPlus::LuaObject* GetPreferenceTableMutable() noexcept
    {
      return &mRoot;
    }

    void ResetPreferenceTable() noexcept
    {
      mRoot.AssignNewTable(&mState, 0, 0);
    }

  private:
    fa::string mFileName; // `USER_LoadPreferences`' file name
    fa::string mFilePath; // the full UTF-8 path it resolved to
    LuaPlus::LuaState mState;
    LuaPlus::LuaObject mRoot;
  };

  /**
   * Stores the CUserPrefs vptr, destroys `mRoot`, `mState`,
   * `mFilePath` and `mFileName`, then restores the IUserPrefs vptr.
   */
  CUserPrefs::~CUserPrefs() = default;

  /**
   * Returns the preferences file name.
   */
  fa::string* CUserPrefs::GetStr1()
  {
    return &mFileName;
  }

  /**
   * Returns the resolved preferences path.
   */
  fa::string* CUserPrefs::GetStr2()
  {
    return &mFilePath;
  }

  /**
   * Returns the underlying Lua state object pointer used by preferences.
   */
  void* CUserPrefs::GetState()
  {
    return &mState;
  }
} // namespace moho

// Added in our engine implementation (dedicated-server plan WPL.4): set by the
// client before main (moho/app/StartupClientHelpers.cpp); null in a headless
// build.
moho::SimCreatedRenderHook moho::sSimCreatedRenderHook = nullptr;
moho::MapHeightsRenderHook moho::sMapHeightsRenderHook = nullptr;
/**
 * The one `CMovieManager` is the client's (moho/app/StartupClientHelpers.cpp): MOV_GetDuration asks this for it.
 */
moho::MovieManagerPresentHook moho::sMovieManagerPresent = nullptr;

/**
 * Added in our engine implementation (dedicated-server plan WPL.4): the
 * `graphics_Fidelity` option stays with the sim side, whose effect manager
 * gates emitters by it (CEffectManagerImpl.cpp); the client's fidelity setup
 * writes it. Device caps and the options apply later.
 */
std::int32_t moho::graphics_Fidelity = 2;

namespace
{
  /**
   * Here for a headless build too: a replay's checksums are the same at every level.
   */
  moho::TConVar<int>
    gTConVar_graphics_Fidelity("graphics_Fidelity", "current graphics fidelity setting", &moho::graphics_Fidelity);
} // namespace

/**
 * FAForever launch-patch wrapper around `Sim::Create`. After the sim is built, it scans the terrain heightfield for its
 * min/max 16-bit samples, publishes the derived map-height lanes (`patch_maxMapHeight`/`patch_minMapHeight`).
 */
moho::Sim* moho::Sim_Create_exxt(
  const std::shared_ptr<moho::LaunchInfoBase>& launchInfo
)
{
  moho::Sim* const sim = moho::Sim::Create(launchInfo);

  // Added in our engine implementation (dedicated-server plan WPL.4): the
  // heightfield scan for the range/vision renderers and their init are the
  // client's (moho/app/StartupClientHelpers.cpp registers them before main); a
  // headless build has none.
  if (sSimCreatedRenderHook != nullptr) {
    sSimCreatedRenderHook(*sim);
  }

  return sim;
}

/**
 * Initializes one user-preferences base interface object.
 */
moho::IUserPrefs::IUserPrefs() = default;

const moho::CfgAliasSet& moho::CFG_GetOptionPrefixes()
{
  return kOptionPrefixesSet;
}

const moho::CfgAliasSet& moho::CFG_GetAdapterOptionAliases()
{
  return kAdapterAliasesSet;
}

const moho::CfgAliasSet& moho::CFG_GetMaximizeOptionAliases()
{
  return kMaximizeAliasesSet;
}

const moho::CfgAliasSet& moho::CFG_GetDualOptionAliases()
{
  return kDualAliasesSet;
}

const moho::CfgAliasSet& moho::CFG_GetHeadOptionAliases()
{
  return kHeadAliasesSet;
}

const moho::CfgAliasSet& moho::CFG_GetFullscreenOptionAliases()
{
  return kFullscreenAliasesSet;
}

const moho::CfgAliasSet& moho::CFG_GetWindowedOptionAliases()
{
  return kWindowedAliasesSet;
}

/**
 * Scans prefixed alias pairs (`prefix + left + right`) and returns true on the
 * first command-line option that resolves through `CFG_GetArgOption`.
 */
bool moho::CFG_GetArgOptionComposedAliases(
  const CfgAliasSet& leftAliases,
  const CfgAliasSet& rightAliases,
  const std::uint32_t requiredArgCount,
  fa::vector<fa::string>* const outArgs
)
{
  if (!IsValidAliasSet(leftAliases) || !IsValidAliasSet(rightAliases)) {
    return false;
  }

  const CfgAliasSet& prefixes = CFG_GetOptionPrefixes();
  for (std::size_t prefixIdx = 0; prefixIdx < prefixes.count; ++prefixIdx) {
    const char* const prefix = prefixes.values[prefixIdx];
    if (prefix == nullptr) {
      continue;
    }

    for (std::size_t leftIdx = 0; leftIdx < leftAliases.count; ++leftIdx) {
      const char* const left = leftAliases.values[leftIdx];
      if (left == nullptr || left[0] == '\0') {
        continue;
      }

      for (std::size_t rightIdx = 0; rightIdx < rightAliases.count; ++rightIdx) {
        const char* const right = rightAliases.values[rightIdx];
        if (right == nullptr || right[0] == '\0') {
          continue;
        }

        std::string option;
        option.reserve(std::strlen(prefix) + std::strlen(left) + std::strlen(right));
        option.append(prefix);
        option.append(left);
        option.append(right);
        if (TryGetAliasedArgOption(option, requiredArgCount, outArgs)) {
          return true;
        }
      }
    }
  }

  return false;
}

/**
 * Scans prefixed single aliases (`prefix + alias`) and returns true on the
 * first command-line option that resolves through `CFG_GetArgOption`.
 */
bool moho::CFG_GetArgOptionAliases(
  const CfgAliasSet& aliases,
  const std::uint32_t requiredArgCount,
  fa::vector<fa::string>* const outArgs
)
{
  if (!IsValidAliasSet(aliases)) {
    return false;
  }

  const CfgAliasSet& prefixes = CFG_GetOptionPrefixes();
  for (std::size_t prefixIdx = 0; prefixIdx < prefixes.count; ++prefixIdx) {
    const char* const prefix = prefixes.values[prefixIdx];
    if (prefix == nullptr) {
      continue;
    }

    for (std::size_t aliasIdx = 0; aliasIdx < aliases.count; ++aliasIdx) {
      const char* const alias = aliases.values[aliasIdx];
      if (alias == nullptr || alias[0] == '\0') {
        continue;
      }

      std::string option;
      option.reserve(std::strlen(prefix) + std::strlen(alias));
      option.append(prefix);
      option.append(alias);
      if (TryGetAliasedArgOption(option, requiredArgCount, outArgs)) {
        return true;
      }
    }
  }

  return false;
}

bool moho::CFG_HasMaximizeOption()
{
  return CFG_GetArgOptionAliases(CFG_GetMaximizeOptionAliases(), 0, nullptr);
}

/**
 * Initializes one adapter-mode entry virtual ownership lane without touching
 * scalar width/height/refresh lanes.
 */
moho::Resolution::Resolution() = default;

/**
 * Initializes one adapter-mode entry from explicit width/height/refresh
 * integer lanes.
 */
moho::Resolution::Resolution(
  const std::int32_t requestedWidth,
  const std::int32_t requestedHeight,
  const std::int32_t requestedFramesPerSecond
)
  : width(requestedWidth)
  , height(requestedHeight)
  , framesPerSecond(requestedFramesPerSecond)
{}

/**
 * Copy-constructs one adapter-mode entry from another `Resolution`.
 */
moho::Resolution::Resolution(
  const Resolution& other
)
  : width(other.width)
  , height(other.height)
  , framesPerSecond(other.framesPerSecond)
{}

namespace
{
} // namespace

/**
 * Parses `width,height,fps` CSV text into three integer lanes.
 */
bool moho::CFG_ParseResolutionTriple(
  const scfa::StrArg value,
  ResolutionTriple* const outResolution
)
{
  if (outResolution == nullptr) {
    return false;
  }

  outResolution->width = 0;
  outResolution->height = 0;
  outResolution->framesPerSecond = 0;

  const char* cursor = value != nullptr ? value : "";
  if (cursor[0] == '\0') {
    return false;
  }

  fa::string token;
  fa::vector<fa::string> tokens;
  while (scfa::STR_GetToken(cursor, ",", token)) {
    tokens.push_back(token);
  }

  if (tokens.size() != 3) {
    return false;
  }

  outResolution->width = platform::ReadInt(tokens[0].c_str());
  outResolution->height = platform::ReadInt(tokens[1].c_str());
  outResolution->framesPerSecond = platform::ReadInt(tokens[2].c_str());
  return true;
}

/**
 * Replaces the startup company-name lane.
 */
void moho::USER_SetCompanyName(
  const scfa::StrArg companyName
)
{
  SetIdentityString(gAppIdentity.mCompanyName, companyName);
}

/**
 * Replaces the startup app/product-name lane.
 */
void moho::USER_SetAppName(
  const scfa::StrArg appName
)
{
  SetIdentityString(gAppIdentity.mProductName, appName);
}

/**
 * Replaces the startup app-extension/prefs-prefix lane.
 */
void moho::USER_SetAppExtensionPrefix(
  const scfa::StrArg extensionPrefix
)
{
  SetIdentityString(gAppIdentity.mPreferencePrefix, extensionPrefix);
}

/**
 * Writes the fixed 4-word game-id tuple used by save/profile identity logic.
 */
void moho::USER_SetGameId()
{
  gAppIdentity.mGameIdParts[0] = kDefaultGameIdParts[0];
  gAppIdentity.mGameIdParts[1] = kDefaultGameIdParts[1];
  gAppIdentity.mGameIdParts[2] = kDefaultGameIdParts[2];
  gAppIdentity.mGameIdParts[3] = kDefaultGameIdParts[3];
}

/**
 * Writes fixed app/company/pref strings and 4-word savegame id tuple.
 */
void moho::APP_InitializeIdentity()
{
  std::call_once(gAppIdentityInitOnce, [] {
    USER_SetCompanyName("Gas Powered Games");
    USER_SetAppName("Supreme Commander Forged Alliance");
    USER_SetAppExtensionPrefix("SCFA");
    USER_SetGameId();
  });
}

const fa::string& moho::APP_GetCompanyName()
{
  APP_InitializeIdentity();
  return gAppIdentity.mCompanyName;
}

const fa::string& moho::APP_GetProductName()
{
  APP_InitializeIdentity();
  return gAppIdentity.mProductName;
}

const fa::string& moho::APP_GetPreferencePrefix()
{
  APP_InitializeIdentity();
  return gAppIdentity.mPreferencePrefix;
}

std::uint32_t moho::APP_GetGameIdPart(
  const std::size_t index
)
{
  APP_InitializeIdentity();
  if (index >= 4) {
    return 0;
  }
  return gAppIdentity.mGameIdParts[index];
}

/**
 * Stores the AQtime instrumentation mode byte used by startup gates.
 */
void moho::APP_SetAqtimeInstrumentationMode(
  const std::uint8_t mode
)
{
  gAqtimeInstrumentationMode = mode;
}

/**
 * Finds a command-line option case-insensitively and optionally copies
 * its following positional arguments.
 */
namespace
{
  /**
   * Added in our engine implementation (in-game launcher plan, WP4): a launcher match's switches (CFG_SetLaunchArgs).
   * Function-local statics, as CFG_GetArgOption can run while other files' globals are still being made.
   */
  std::mutex& LaunchArgsLock()
  {
    static std::mutex lock;
    return lock;
  }

  std::vector<std::string>& LaunchArgs()
  {
    static std::vector<std::string> args;
    return args;
  }

#if defined(SCFA_EXTERNAL_LAUNCH_LINK) && SCFA_EXTERNAL_LAUNCH_LINK
  constexpr bool kExternalLaunchLink = true;
#else
  constexpr bool kExternalLaunchLink = false;
#endif

  /**
   * Set by the startup check (moho/app/OutsideLaunch.cpp): the command line's `/scfahandoff` may be used.
   */
  std::atomic<bool> gExternalLaunchLinkAllowed{false};

  /**
   * Set by the startup check (moho/app/OutsideLaunch.cpp): the command line's `/gpgnet` may be used (legacy launch).
   */
  std::atomic<bool> gLegacyGpgNetAllowed{false};

  /**
   * Set by the startup check (moho/app/OutsideLaunch.cpp): FAF's client started this run (issue #712).
   */
  std::atomic<bool> gFafClientStart{false};

  /**
   * Set by the startup check (moho/app/OutsideLaunch.cpp): FAF's client can be signed in to FAF beside this run.
   */
  std::atomic<bool> gFafClientMayBeSignedIn{false};

  /**
   * FAF's GPGNet switch: from the in-game launcher's match switches, as FAF's lobby script's marker
   * (online/LaunchArgs.cpp), or from the real command line when the startup check allowed the legacy launch.
   */
  bool IsGpgNetOption(
    const scfa::StrArg option
  )
  {
    return scfa::STR_CompareNoCase(option, "/gpgnet") == 0;
  }

  /**
   * A launcher's handoff (online/LauncherHandoff.h): from the real command line only when the startup check allows.
   */
  bool IsLauncherLinkOption(
    const scfa::StrArg option
  )
  {
    return scfa::STR_CompareNoCase(option, "/scfahandoff") == 0;
  }

  /**
   * CFG_GetArgOption's search in the launcher match's switches: the same matching as on the command line.
   */
  bool FindLaunchArgOption(
    const scfa::StrArg option,
    const std::uint32_t requiredArgCount,
    fa::vector<fa::string>* const outArgs
  )
  {
    std::lock_guard<std::mutex> lock(LaunchArgsLock());
    const std::vector<std::string>& args = LaunchArgs();
    for (std::size_t index = 0; index < args.size(); ++index) {
      if (scfa::STR_CompareNoCase(args[index].c_str(), option) != 0) {
        continue;
      }
      if (args.size() - index - 1 < requiredArgCount) {
        continue;
      }
      if (outArgs != nullptr) {
        outArgs->clear();
        outArgs->reserve(requiredArgCount);
        for (std::uint32_t argIndex = 0; argIndex < requiredArgCount; ++argIndex) {
          outArgs->push_back(fa::string(args[index + 1 + argIndex].c_str()));
        }
      }
      return true;
    }
    return false;
  }
} // namespace

void moho::CFG_SetLaunchArgs(
  std::vector<std::string> args
)
{
  std::lock_guard<std::mutex> lock(LaunchArgsLock());
  LaunchArgs() = std::move(args);
}

void moho::CFG_ClearLaunchArgs()
{
  std::lock_guard<std::mutex> lock(LaunchArgsLock());
  LaunchArgs().clear();
}

bool moho::CFG_HasLaunchArgs()
{
  std::lock_guard<std::mutex> lock(LaunchArgsLock());
  return !LaunchArgs().empty();
}

bool moho::CFG_AcceptsExternalLaunchLink()
{
  return kExternalLaunchLink;
}

void moho::CFG_SetExternalLaunchLinkAllowed(
  const bool allowed
)
{
  gExternalLaunchLinkAllowed.store(allowed, std::memory_order_relaxed);
}

void moho::CFG_SetLegacyGpgNetAllowed(
  const bool allowed
)
{
  gLegacyGpgNetAllowed.store(allowed, std::memory_order_relaxed);
}

bool moho::CFG_LegacyGpgNetAllowed()
{
  return gLegacyGpgNetAllowed.load(std::memory_order_relaxed);
}

void moho::CFG_SetFafClientStart(
  const bool started
)
{
  gFafClientStart.store(started, std::memory_order_relaxed);
}

bool moho::CFG_FafClientStart()
{
  return gFafClientStart.load(std::memory_order_relaxed);
}

void moho::CFG_SetFafClientMayBeSignedIn(
  const bool signedIn
)
{
  gFafClientMayBeSignedIn.store(signedIn, std::memory_order_relaxed);
}

bool moho::CFG_FafClientMayBeSignedIn()
{
  return gFafClientMayBeSignedIn.load(std::memory_order_relaxed);
}

bool moho::CFG_GetArgOption(
  const scfa::StrArg option,
  const std::uint32_t requiredArgCount,
  fa::vector<fa::string>* const outArgs
)
{
  if (option == nullptr || option[0] == '\0') {
    return false;
  }

  // Added in our engine implementation (in-game launcher plan, WP4): a match the in-game launcher started
  // reads its switches here first. Empty otherwise, so the loop below is the whole search.
  if (FindLaunchArgOption(option, requiredArgCount, outArgs)) {
    return true;
  }

  // Changed in our engine implementation: `/gpgnet` (the legacy launch) and a launcher's handoff on the real command
  // line are answered only when the startup check allowed them (moho/app/OutsideLaunch.h): the handoff from an
  // official signed release or a test build (build.ps1 -Name), `/gpgnet` from any build.
  if (IsGpgNetOption(option) && !gLegacyGpgNetAllowed.load(std::memory_order_relaxed)) {
    return false;
  }
  if (IsLauncherLinkOption(option) && !gExternalLaunchLinkAllowed.load(std::memory_order_relaxed)) {
    return false;
  }

  for (int index = 1; index < __argc; ++index) {
    const char* const argument = __argv[index];
    if (argument == nullptr || scfa::STR_CompareNoCase(argument, option) != 0) {
      continue;
    }

    const int availableArgCount = __argc - index - 1;
    if (availableArgCount < 0 || static_cast<std::uint32_t>(availableArgCount) < requiredArgCount) {
      continue;
    }

    if (outArgs != nullptr) {
      outArgs->clear();
      outArgs->reserve(requiredArgCount);
      for (std::uint32_t argIndex = 0; argIndex < requiredArgCount; ++argIndex) {
        const char* const value = __argv[index + 1 + static_cast<int>(argIndex)];
        outArgs->push_back(fa::string(value != nullptr ? value : ""));
      }
    }

    return true;
  }

  return false;
}

std::filesystem::path moho::DISK_PathFromText(
  const scfa::StrArg text
)
{
#if SCFA_PLATFORM_WINDOWS // system/files-and-paths#text-of-a-path
  return std::filesystem::path(scfa::STR_PathTextToWide(text != nullptr ? text : ""));
#else
  return std::filesystem::path(text != nullptr ? text : "");
#endif
}

std::string moho::DISK_PathText(
  const std::filesystem::path& path
)
{
#if SCFA_PLATFORM_WINDOWS // system/files-and-paths#text-of-a-path
  return std::string(scfa::STR_WideToUtf8(path.c_str()).c_str());
#else
  return path.string();
#endif
}

std::string moho::DISK_GenericPathText(
  const std::filesystem::path& path
)
{
  return DISK_PathText(path.generic_string<std::filesystem::path::value_type>());
}

std::filesystem::path moho::CFG_GetArgPath(
  const scfa::StrArg option
)
{
  fa::vector<fa::string> args;
  if (!CFG_GetArgOption(option, 1, &args) || args.empty()) {
    return {};
  }
  if (FindLaunchArgOption(option, 1, nullptr)) {
    return DISK_PathFromText(args[0].c_str()); // the launcher's switches are UTF-8
  }
#if SCFA_PLATFORM_WINDOWS // system/files-and-paths#text-of-a-path
  // `__argv` holds the command line in the code page: the same option read from the wide one keeps every letter.
  int count = 0;
  LPWSTR* const wide = ::CommandLineToArgvW(::GetCommandLineW(), &count);
  if (wide != nullptr) {
    std::filesystem::path found;
    for (int index = 1; index + 1 < count && found.empty(); ++index) {
      if (scfa::STR_CompareNoCase(scfa::STR_WideToUtf8(wide[index]).c_str(), option) == 0) {
        found = wide[index + 1];
      }
    }
    ::LocalFree(wide);
    if (!found.empty()) {
      return found;
    }
  }
  // Not on the command line: a program put it into `__argv` itself, in the code page.
  return std::filesystem::path(args[0].c_str());
#else
  return std::filesystem::path(args[0].c_str());
#endif
}

bool moho::CFG_HasProcessArg(
  const scfa::StrArg option
)
{
  for (int index = 1; index < __argc; ++index) {
    if (__argv != nullptr && __argv[index] != nullptr && scfa::STR_CompareNoCase(__argv[index], option) == 0) {
      return true;
    }
  }
  return false;
}

/**
 * Concatenates process command-line arguments (argv[1..]) with single-space
 * separators and trims the trailing separator.
 */
fa::string moho::CFG_GetArgs()
{
  std::string joinedArgs;
  for (int index = 1; index < __argc; ++index) {
    if (__argv == nullptr || __argv[index] == nullptr) {
      continue;
    }

    joinedArgs.append(__argv[index]);
    joinedArgs.push_back(' ');
  }

  if (!joinedArgs.empty()) {
    joinedArgs.pop_back();
  }

  fa::string result;
  result.assign_owned(joinedArgs);
  return result;
}

/**
 * Resolves one unsafe-path id (`DESKTOP`, `APPDATA`, etc.) into a CSIDL and
 * pushes the resolved path string with a trailing backslash.
 */
int moho::cfunc_SHGetFolderPathL(
  LuaPlus::LuaState* const state
)
{
  if (state == nullptr || state->m_state == nullptr) {
    return 0;
  }

  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 1, kSHGetFolderPathHelpText);

  LuaPlus::LuaStackObject idArg(state, 1);
  const char* keyText = lua_tostring(rawState, 1);
  if (keyText == nullptr) {
    LuaPlus::LuaStackObject::TypeError(&idArg, "string");
    keyText = "";
  }

  const UnsafePathEntry* const pathEntry = FindUnsafePathByKey(keyText);
  if (pathEntry == nullptr) {
    LuaPlus::LuaState::Error(state, kUnknownShGetFolderPathIdErrorText, keyText);
    scfa::HandleAssertFailure(kUnreachableAssertText, kScrUnsafeUnknownPathLine, kScrUnsafeSourcePath);
    return 0;
  }

  const HRESULT status = ::SHGetFolderPathW(nullptr, pathEntry->csidl, nullptr, 0, gShGetFolderPathBuffer);
  if (status != S_OK) {
    LuaPlus::LuaState::Error(state, kShGetFolderPathFailedErrorText, status);
  }

  fa::string utf8Path = scfa::STR_WideToUtf8(gShGetFolderPathBuffer);
  if (utf8Path.empty() || utf8Path[utf8Path.size() - 1u] != '\\') {
    utf8Path.push_back('\\');
  }

  lua_pushstring(rawState, utf8Path.c_str());
  (void)lua_gettop(rawState);
  return 1;
}

/**
 * Lua C callback thunk that unwraps `lua_State*` and forwards to
 * `cfunc_SHGetFolderPathL`.
 */
int moho::cfunc_SHGetFolderPath(
  lua_State* const luaContext
)
{
  return cfunc_SHGetFolderPathL(ResolveBindingLuaState(luaContext));
}

/**
 * Returns/creates the unsafe Lua binder definition for `SHGetFolderPath`.
 */
moho::CScrLuaInitForm* moho::func_SHGetFolderPath_LuaFuncDef()
{
  static CScrLuaBinder binder(
    UnsafeLuaInitSet(), "SHGetFolderPath", &moho::cfunc_SHGetFolderPath, nullptr, "<global>", kSHGetFolderPathHelpText
  );
  return &binder;
}

/**
 * Startup thunk that forwards registration to
 * `func_SHGetFolderPath_LuaFuncDef`.
 */
moho::CScrLuaInitForm* moho::register_SHGetFolderPath_LuaFuncDef()
{
  return func_SHGetFolderPath_LuaFuncDef();
}

namespace
{
  /**
   * Runs the three registration thunks this file owns at static-init time -
   * each has an entry in the CRT initialiser array.
   *
   * Without this the thunks were defined and never called, so the binders they
   * build never linked themselves into their sets and the functions did not
   * exist in any Lua state. init_faf.lua died on
   * `attempt to call global 'SHGetFolderPath' (a nil value)` at line 602 -
   * silently.
   */
  struct StartupHelpersLuaFunctionBootstrap
  {
    StartupHelpersLuaFunctionBootstrap()
    {
      (void)moho::register_SHGetFolderPath_LuaFuncDef();

      // The rest of this file's binders. These have no register_ thunk, so
      // the definition itself is what has to be named - and until it is, the
      // binder is never constructed and the global never exists. GetPreference
      // is the one that showed: /lua/user/prefs.lua reads it while the splash
      // screen is coming up, and config.lua's __index on _G turns the miss
      // into a raised error.
      (void)moho::func_GetMovieDuration_LuaFuncDef();
    }
  };

  const StartupHelpersLuaFunctionBootstrap gStartupHelpersLuaFunctionBootstrap{};
} // namespace

/**
 * Lua C callback thunk that unwraps `lua_State*` and forwards to
 * `cfunc_GetMovieDurationL`.
 */
int moho::cfunc_GetMovieDuration(
  lua_State* const luaContext
)
{
  return cfunc_GetMovieDurationL(ResolveBindingLuaState(luaContext));
}

/**
 * Returns/creates the global Lua binder definition for `GetMovieDuration`
 * in the core init set.
 */
moho::CScrLuaInitForm* moho::func_GetMovieDuration_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_CoreLuaInitSet(),
    "GetMovieDuration",
    &moho::cfunc_GetMovieDuration,
    nullptr,
    "<global>",
    kGetMovieDurationHelpText
  );
  return &binder;
}

/**
 * Reads one movie path argument, validates string type, and returns
 * duration in seconds through `MOV_GetDuration`.
 */
int moho::cfunc_GetMovieDurationL(
  LuaPlus::LuaState* const state
)
{
  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 1, kGetMovieDurationHelpText);

  LuaPlus::LuaStackObject moviePathArg(state, 1);
  const char* moviePath = lua_tostring(rawState, 1);
  if (moviePath == nullptr) {
    moviePathArg.TypeError("string");
    moviePath = "";
  }

  const float durationSeconds = MOV_GetDuration(moviePath);
  lua_pushnumber(rawState, durationSeconds);
  (void)lua_gettop(rawState);
  return 1;
}

namespace
{
  constexpr std::uint32_t kInvalidPathBoundary = std::numeric_limits<std::uint32_t>::max();

  struct PathComponentCursor
  {
    fa::string mToken;
    const fa::string* mPath = nullptr;
    std::uint32_t mOffset = 0;
  };

  [[nodiscard]] bool IsSlashToken(
    const char ch
  ) noexcept
  {
    return ch == '/' || ch == '\\';
  }

  [[nodiscard]] std::uint32_t ClampPathIndex(
    const fa::string& path,
    std::uint32_t index
  ) noexcept
  {
    const std::uint32_t size = static_cast<std::uint32_t>(path.size());
    return index > size ? size : index;
  }

  /**
   * Appends one trailing `/` separator unless path already ends in `:` or `/`.
   */
  void func_StringFilenameAppendSlash(
    fa::string* const path
  )
  {
    if (path == nullptr || path->empty()) {
      return;
    }

    const char last = (*path)[path->size() - 1u];
    if (last != ':' && last != '/') {
      (void)path->append(1u, '/');
    }
  }

  /**
   * Appends one filename segment, normalizing `\\` separators into `/`.
   */
  fa::string* func_StringAppendFilename(
    const char* source,
    fa::string* const path
  )
  {
    if (path == nullptr) {
      return nullptr;
    }

    const char* cursor = source != nullptr ? source : "";
    if (cursor[0] == '/' && cursor[1] == '/' && cursor[2] == ':') {
      cursor += 3;
    }

    if (!path->empty() && cursor[0] != '\0' && !IsSlashToken(cursor[0])) {
      func_StringFilenameAppendSlash(path);
    }

    for (char token = cursor[0]; token != '\0'; token = *++cursor) {
      const char normalized = token == '\\' ? '/' : token;
      (void)path->append(1u, normalized);
    }

    return path;
  }

  /**
   * Returns root-boundary index for one path prefix window, or `-1` when
   * no root boundary exists.
   */
  [[nodiscard]] std::uint32_t PathRootBoundaryIndex(
    const fa::string& path,
    const std::uint32_t upto
  )
  {
    const std::uint32_t clamped = ClampPathIndex(path, upto);
    const std::size_t size = path.size();

    if (clamped > 2u && size > 2u) {
      if (path[1] == ':' && path[2] == '/') {
        return 2u;
      }
    }

    if (clamped == 2u) {
      if (size > 1u && path[0] == '/' && path[1] == '/') {
        return kInvalidPathBoundary;
      }

      if (size == 0u) {
        return kInvalidPathBoundary;
      }
      return path[0] == '/' ? 0u : kInvalidPathBoundary;
    }

    if (clamped > 3u && size > 2u) {
      if (path[0] == '/' && path[1] == '/' && path[2] == '/') {
        const std::size_t serverSplit = path.find('/', 2u);
        if (serverSplit == fa::string::npos || serverSplit >= clamped) {
          return kInvalidPathBoundary;
        }
        return static_cast<std::uint32_t>(serverSplit);
      }
    }

    if (clamped == 0u) {
      return kInvalidPathBoundary;
    }

    return (!path.empty() && path[0] == '/') ? 0u : kInvalidPathBoundary;
  }

  /**
   * Searches backwards for one token sequence and returns the final-match
   * index at or before `max`.
   */
  [[nodiscard]]
  std::uint32_t func_StringSearchFromEnd(
    const std::uint32_t max,
    const fa::string& path,
    const char* const search,
    const std::uint32_t searchLen
  )
  {
    const std::uint32_t size = static_cast<std::uint32_t>(path.size());
    if (searchLen == 0u) {
      return max < size ? max : size;
    }
    if (search == nullptr || searchLen > size) {
      return kInvalidPathBoundary;
    }

    std::uint32_t pos = size - searchLen;
    if (max < pos) {
      pos = max;
    }

    for (;;) {
      bool matches = true;
      for (std::uint32_t i = 0u; i < searchLen; ++i) {
        if (path[static_cast<std::size_t>(pos + i)] != search[i]) {
          matches = false;
          break;
        }
      }

      if (matches) {
        return pos;
      }
      if (pos == 0u) {
        return kInvalidPathBoundary;
      }
      --pos;
    }
  }

  /**
   * Returns start index of the final filename segment in one path.
   */
  [[nodiscard]] std::uint32_t func_PathFilenamePos(
    const fa::string& path,
    const std::uint32_t upto
  )
  {
    const std::uint32_t clamped = ClampPathIndex(path, upto);
    if (clamped == 2u && path.size() > 1u && path[0] == '/' && path[1] == '/') {
      return 0u;
    }

    if (clamped > 0u && static_cast<std::size_t>(clamped - 1u) < path.size() && path[clamped - 1u] == '/') {
      return clamped - 1u;
    }

    const char slashToken = '/';
    const std::uint32_t slashPos =
      clamped == 0u ? kInvalidPathBoundary : func_StringSearchFromEnd(clamped - 1u, path, &slashToken, 1u);
    if (slashPos != kInvalidPathBoundary) {
      if (slashPos == 1u && !path.empty() && path[0] == '/') {
        return 0u;
      }
      return slashPos + 1u;
    }

    const char backslashToken = '\\';
    const std::uint32_t backslashPos =
      clamped == 0u ? kInvalidPathBoundary : func_StringSearchFromEnd(clamped - 1u, path, &backslashToken, 1u);
    if (backslashPos != kInvalidPathBoundary) {
      if (backslashPos == 1u && !path.empty() && path[0] == '/') {
        return 0u;
      }
      return backslashPos + 1u;
    }

    const char colonToken = ':';
    const std::uint32_t colonSearchStart = clamped > 1u ? (clamped - 2u) : 0u;
    const std::uint32_t colonPos = func_StringSearchFromEnd(colonSearchStart, path, &colonToken, 1u);
    if (colonPos == kInvalidPathBoundary) {
      return 0u;
    }
    if (colonPos == 1u && !path.empty() && path[0] == '/') {
      return 0u;
    }
    return static_cast<std::uint32_t>(colonPos + 1u);
  }

  /**
   * Parses one leading root token span and reports token start/length.
   */
  void ParsePathRootTokenSpan(
    const fa::string& path,
    std::uint32_t* const outStart,
    std::uint32_t* const outLength
  )
  {
    if (outStart != nullptr) {
      *outStart = 0u;
    }
    if (outLength != nullptr) {
      *outLength = 0u;
    }

    const std::uint32_t size = static_cast<std::uint32_t>(path.size());
    if (size == 0u) {
      return;
    }

    if (size >= 2u && path[0] == '/' && path[1] == '/') {
      if (size == 2u || path[2] != '/') {
        std::uint32_t cursor = 2u;
        std::uint32_t length = 2u;
        while (cursor < size) {
          const char token = path[cursor];
          if (token == ':' || token == '/') {
            break;
          }
          ++length;
          ++cursor;
        }

        if (cursor < size && path[cursor] == ':') {
          ++length;
        }

        if (outLength != nullptr) {
          *outLength = length;
        }
        return;
      }
    }

    if (path[0] != '/') {
      std::uint32_t length = 0u;
      std::uint32_t cursor = 0u;
      while (cursor < size) {
        const char token = path[cursor];
        if (token == ':' || token == '/') {
          break;
        }
        ++length;
        ++cursor;
      }

      if (cursor < size && path[cursor] == ':') {
        ++length;
      }

      if (outLength != nullptr) {
        *outLength = length;
      }
      return;
    }

    std::uint32_t start = 0u;
    while ((start + 1u) < size && path[start + 1u] == '/') {
      ++start;
    }
    if (outStart != nullptr) {
      *outStart = start;
    }
    if (outLength != nullptr) {
      *outLength = 1u;
    }
  }

  /**
   * Extracts one leading root/prefix token and initializes path cursor state.
   */
  [[nodiscard]] PathComponentCursor InitPathPrefixCursor(
    const fa::string& path
  )
  {
    PathComponentCursor cursor{};
    cursor.mPath = &path;

    std::uint32_t rootStart = 0u;
    std::uint32_t rootLength = 0u;
    ParsePathRootTokenSpan(path, &rootStart, &rootLength);

    cursor.mOffset = rootStart;
    cursor.mToken = path.substr(rootStart, rootLength);
    return cursor;
  }

  /**
   * Returns true when a slash boundary at `index` can be treated as a
   * collapsible path separator (non-root edge case).
   */
  [[nodiscard]] bool IsCollapsiblePathSlashBoundary(
    const fa::string& path,
    const std::uint32_t index
  )
  {
    if (path.empty()) {
      return false;
    }

    std::uint32_t cursor = index;
    while (cursor != 0u && path[cursor - 1u] == '/') {
      --cursor;
    }

    if (cursor == 0u) {
      return false;
    }

    if (cursor > 2u && path.size() > 1u && path[1] == '/') {
      const std::size_t split = path.find('/', 2u);
      if (split != fa::string::npos && split == cursor) {
        return false;
      }
    }

    if (cursor == 2u) {
      return path.size() > 1u && path[1] != ':';
    }
    return true;
  }

  /**
   * Initializes reverse path-component cursor for one source path.
   */
  [[nodiscard]] PathComponentCursor InitReversePathComponentCursor(
    const fa::string& path
  )
  {
    PathComponentCursor cursor{};
    cursor.mPath = &path;
    cursor.mOffset = static_cast<std::uint32_t>(path.size());
    return cursor;
  }

  /**
   * Replaces one cursor token with a single-character marker (`/` or `.`).
   */
  fa::string* SetPathTokenMarker(
    fa::string* const outToken,
    const char marker
  )
  {
    if (outToken == nullptr) {
      return nullptr;
    }

    outToken->clear();
    (void)outToken->append(1u, marker);
    return outToken;
  }

  /**
   * Advances one reverse path-component cursor and updates the current token.
   */
  [[nodiscard]] PathComponentCursor& AdvanceReversePathComponentCursor(
    PathComponentCursor& cursor
  )
  {
    if (cursor.mPath == nullptr) {
      cursor.mToken.clear();
      cursor.mOffset = 0u;
      return cursor;
    }

    const fa::string& path = *cursor.mPath;
    std::uint32_t pathIndex = ClampPathIndex(path, cursor.mOffset);
    const std::uint32_t rootBoundary = PathRootBoundaryIndex(path, pathIndex);
    const std::uint32_t size = static_cast<std::uint32_t>(path.size());

    if (
      pathIndex == size && size > 1u && path[pathIndex - 1u] == '/' && IsCollapsiblePathSlashBoundary(path, pathIndex)
    ) {
      --pathIndex;
      cursor.mOffset = pathIndex;
      (void)SetPathTokenMarker(&cursor.mToken, '.');
      return cursor;
    }

    if (pathIndex > 0u) {
      std::uint32_t tail = pathIndex - 1u;
      while (pathIndex > 0u) {
        if (tail == rootBoundary) {
          break;
        }
        if (path[pathIndex - 1u] != '/') {
          break;
        }
        --pathIndex;
        if (tail == 0u) {
          break;
        }
        --tail;
      }
    }

    const std::uint32_t tokenStart = func_PathFilenamePos(path, pathIndex);
    cursor.mOffset = tokenStart;
    cursor.mToken = path.substr(tokenStart, pathIndex - tokenStart);
    return cursor;
  }

  // AdvanceReversePathComponentCursor above is the real body, with three real
  // source-level callers in this file (PostIncrementReversePath ComponentCursor
  // and the two calls further below).

  /**
   * Builds one normalized path from cursor token using filename-append rules.
   */
  [[nodiscard]] fa::string BuildNormalizedCursorPathToken(
    const PathComponentCursor& cursor
  )
  {
    fa::string output{};
    (void)func_StringAppendFilename(cursor.mToken.c_str(), &output);
    return output;
  }

  /**
   * Returns true when two path-component cursors are positioned differently.
   */
  [[nodiscard]] bool PathComponentCursorNotEqual(
    const PathComponentCursor& lhs,
    const PathComponentCursor& rhs
  )
  {
    return lhs.mPath != rhs.mPath || lhs.mOffset != rhs.mOffset;
  }

  /**
   * Returns true when two path-component cursors are at identical position.
   */
  [[nodiscard]] bool PathComponentCursorEqual(
    const PathComponentCursor& lhs,
    const PathComponentCursor& rhs
  )
  {
    return lhs.mPath == rhs.mPath && lhs.mOffset == rhs.mOffset;
  }

  /**
   * Identity helper (compiler artifact).
   */
  template <typename T>
  [[nodiscard]] T* IdentityPointerLaneA(
    T* const value
  ) noexcept
  {
    return value;
  }

  /**
   * Identity helper (compiler artifact).
   */
  template <typename T>
  [[nodiscard]] T* IdentityPointerLaneB(
    T* const value
  ) noexcept
  {
    return value;
  }
} // namespace

/**
 * Compares two canonicalized paths by reverse component order. The comparison
 * starts from the leaf token and walks toward each path root.
 */
bool moho::PATH_ReverseComponentLess(
  const fa::string& lhs,
  const fa::string& rhs
)
{
  PathComponentCursor lhsCursor = InitReversePathComponentCursor(lhs);
  PathComponentCursor lhsEnd = InitPathPrefixCursor(lhs);
  PathComponentCursor rhsCursor = InitReversePathComponentCursor(rhs);
  PathComponentCursor rhsEnd = InitPathPrefixCursor(rhs);

  while (PathComponentCursorNotEqual(lhsCursor, lhsEnd) && PathComponentCursorNotEqual(rhsCursor, rhsEnd)) {
    const fa::string lhsToken = BuildNormalizedCursorPathToken(lhsCursor);
    const fa::string rhsToken = BuildNormalizedCursorPathToken(rhsCursor);
    if (lhsToken.view() < rhsToken.view()) {
      return true;
    }
    if (rhsToken.view() < lhsToken.view()) {
      return false;
    }

    (void)AdvanceReversePathComponentCursor(lhsCursor);
    (void)AdvanceReversePathComponentCursor(rhsCursor);
  }

  return PathComponentCursorEqual(lhsCursor, lhsEnd) && PathComponentCursorNotEqual(rhsCursor, rhsEnd);
}

/**
 * Returns `inputPath` unchanged when it already has an extension, otherwise
 * appends `suggestedExt` (with leading `.` normalization).
 */
fa::string moho::FILE_SuggestedExt(
  const scfa::StrArg inputPath,
  const scfa::StrArg suggestedExt
)
{
  fa::string output;
  output.assign_owned(inputPath != nullptr ? inputPath : "");
  if (output.empty()) {
    return output;
  }

  const std::string path = output.to_std();
  const std::size_t slashPos = path.find_last_of("/\\");
  const std::size_t dotPos = path.find_last_of('.');
  const bool hasExtension = dotPos != std::string::npos && (slashPos == std::string::npos || dotPos > slashPos);
  if (hasExtension) {
    return output;
  }

  const char* ext = suggestedExt != nullptr ? suggestedExt : "";
  if (ext[0] == '\0') {
    return output;
  }

  if (ext[0] != '.') {
    output.append(1, '.');
  }
  output.append(ext, std::strlen(ext));
  return output;
}

/**
 * Returns true when path begins with a single local-root slash (`/`) and is
 * not UNC-like (`//`) and not slash-drive (`/:` form).
 */
bool moho::FILE_IsLocal(
  const scfa::StrArg filename
)
{
  if (filename == nullptr) {
    return false;
  }
  if (filename[0] != '/') {
    return false;
  }

  const char second = filename[1];
  return second != ':' && second != '/';
}

/**
 * Resolves one resource path against one base directory path, preserving
 * drive/UNC prefixes and validating incompatible base/target combinations.
 */
fa::string moho::FILE_MakeAbsolute(
  const scfa::StrArg dir,
  const scfa::StrArg filename
)
{
  if (dir == nullptr || dir[0] == '\0') {
    ThrowStartupFileError("Moho::FILE_MakeAbsolute", "Void argument.");
  }
  if (filename == nullptr || filename[0] == '\0') {
    ThrowStartupFileError("Moho::FILE_MakeAbsolute", "Void argument.");
  }

  fa::string dirStr;
  dirStr.assign_owned(dir);
  fa::string fileStr;
  fileStr.assign_owned(filename);
  scfa::STR_Replace(dirStr, "\\", "/", std::numeric_limits<unsigned int>::max());
  scfa::STR_Replace(fileStr, "\\", "/", std::numeric_limits<unsigned int>::max());

  const bool fileUnc = FILE_HasUNC(fileStr.c_str());
  const bool fileDrive = FILE_HasDrive(fileStr.c_str());
  const bool dirUnc = FILE_HasUNC(dirStr.c_str());
  const bool dirDrive = FILE_HasDrive(dirStr.c_str());

  if (!fileUnc && !fileDrive) {
    const char* const basePath = fileStr.c_str();
    if (basePath[0] != '/') {
      ThrowStartupFileError("Moho::FILE_MakeAbsolute", "base path must be complete");
    }
  }

  if (dirUnc) {
    const char* const basePath = fileStr.c_str();
    if (basePath[0] == '/' && !fileUnc) {
      ThrowStartupFileError("Moho::FILE_MakeAbsolute", "An absolute UNC path does not fit a posix-style base");
    }
  }

  if (dirDrive) {
    const char* const basePath = fileStr.c_str();
    if (basePath[0] == '/' && !fileUnc) {
      ThrowStartupFileError("Moho::FILE_MakeAbsolute", "Path with drive letter is at odds with a posix-style base");
    }
  }

  if (fileUnc) {
    const char* const inputPath = dirStr.c_str();
    if (inputPath[0] == '/' && !dirUnc) {
      ThrowStartupFileError("Moho::FILE_MakeAbsolute", "posix-style absolute path is at odds with a UNC base");
    }
  }

  dirStr = scfa::STR_Chop(dirStr.c_str(), '/');
  fileStr = scfa::STR_Chop(fileStr.c_str(), '/');

  if (dirUnc || dirDrive) {
    return dirStr;
  }

  fa::string builder;
  if (fileUnc || fileDrive) {
    const std::string fileText = fileStr.to_std();
    const std::size_t prefixLen = std::min<std::size_t>(2u, fileText.size());
    builder.assign_owned(fileText.substr(0u, prefixLen));
    fileStr.assign_owned(fileText.substr(prefixLen));
  }

  if (!FILE_IsAbsolute(dirStr.c_str())) {
    if (builder.empty() && !FILE_IsAbsolute(fileStr.c_str())) {
      builder.append(1u, '/');
    }
    builder.append(fileStr.c_str(), fileStr.size());
    builder.append(1u, '/');
  }

  builder.append(dirStr.c_str(), dirStr.size());
  return builder;
}

/**
 * Returns true when `filename` starts with `<alpha>:` drive prefix.
 */
bool moho::FILE_HasDrive(
  const scfa::StrArg filename
)
{
  if (filename == nullptr || filename[0] == '\0') {
    return false;
  }

  const char driveLetter = filename[0];
  const bool isAlphaDrive = (driveLetter >= 'A' && driveLetter <= 'Z') || (driveLetter >= 'a' && driveLetter <= 'z');
  return isAlphaDrive && filename[1] == ':';
}

/**
 * Returns true when `filename` starts with UNC prefix (`//` or `\\`).
 */
bool moho::FILE_HasUNC(
  const scfa::StrArg filename
)
{
  if (filename == nullptr || filename[0] == '\0' || filename[1] == '\0') {
    return false;
  }

  const char first = filename[0];
  const char second = filename[1];
  return (first == '/' && second == '/') || (first == '\\' && second == '\\');
}

/**
 * Returns true when `filename` is an absolute path.
 */
bool moho::FILE_IsAbsolute(
  const scfa::StrArg filename
)
{
  if (filename == nullptr || filename[0] == '\0') {
    return false;
  }

  if (FILE_HasUNC(filename)) {
    return true;
  }

  const char firstToken = FILE_HasDrive(filename) ? filename[2] : filename[0];
  return firstToken == '/' || firstToken == '\\';
}

/**
 * Parses alphabetical drive prefix and returns 1..26 (`A/a` -> 1). Throws
 * `XFileError` for null argument, missing drive prefix, or invalid drive char.
 */
int moho::GetDrive(
  const scfa::StrArg filename
)
{
  if (filename == nullptr || filename[0] == '\0') {
    ThrowStartupFileError("Moho::GetDrive", "Void argument.");
  }
  if (!FILE_HasDrive(filename)) {
    ThrowStartupFileError("Moho::GetDrive", "No volume");
  }

  const char drive = filename[0];
  if (drive >= 'A' && drive <= 'Z') {
    return (drive - 'A') + 1;
  }
  if (drive >= 'a' && drive <= 'z') {
    return (drive - 'a') + 1;
  }

  ThrowStartupFileError("Moho::GetDrive", "Unknown drive.");
}

/**
 * Returns extension pointer (characters after final `.` in the last path
 * segment) or null when no extension exists.
 */
const char* moho::FILE_Ext(
  const scfa::StrArg filename
)
{
  if (filename == nullptr || filename[0] == '\0') {
    ThrowStartupFileError("Moho::FILE_Ext", "Void argument.");
  }

  const char* cursor = filename + std::strlen(filename);
  while (cursor > filename) {
    const char token = *--cursor;
    if (token == '/' || token == '\\') {
      break;
    }
    if (token == '.') {
      return cursor + 1;
    }
  }
  return nullptr;
}

/**
 * Rebuilds `filename` with forced extension: removes existing extension from
 * last path segment, then appends `.` + `ext` when `ext` is non-empty.
 */
fa::string moho::FILE_ForcedExt(
  const scfa::StrArg filename,
  const scfa::StrArg ext
)
{
  if (filename == nullptr || filename[0] == '\0') {
    ThrowStartupFileError("Moho::FILE_ForcedExt", "Void argument.");
  }

  fa::string output;
  const char* const extension = FILE_Ext(filename);
  const std::size_t baseLength =
    extension != nullptr ? static_cast<std::size_t>(extension - filename - 1) : std::strlen(filename);
  output.append(filename, baseLength);

  if (ext != nullptr && ext[0] != '\0') {
    output.append(1u, '.');
    output.append(ext, std::strlen(ext));
  }
  return output;
}

/**
 * Normalizes slash separators and returns path-directory prefix text.
 */
fa::string moho::FILE_DirPrefix(
  const scfa::StrArg filename,
  const bool /*unusedFlag*/
)
{
  if (filename == nullptr || filename[0] == '\0') {
    ThrowStartupFileError("Moho::FILE_DirPrefix", "Void argument.");
  }

  fa::string normalized;
  normalized.assign_owned(filename);
  scfa::STR_Replace(normalized, "\\", "/", std::numeric_limits<unsigned int>::max());

  const std::string normalizedStd = normalized.to_std();
  const std::size_t slashPos = normalizedStd.find_last_of('/');
  if (slashPos == std::string::npos) {
    fa::string out;
    out.assign_owned("");
    return out;
  }

  const std::size_t dotPos = normalizedStd.find_last_of('.');
  if (dotPos == std::string::npos || dotPos <= slashPos) {
    if (slashPos == (normalizedStd.size() - 1u)) {
      if (!(FILE_HasDrive(normalized.c_str()) && slashPos == 2u)) {
        normalized.assign_owned(normalizedStd.substr(0, slashPos));
      }
    }
    return normalized;
  }

  const std::size_t prefixLen = FILE_HasDrive(normalized.c_str()) && slashPos == 2u ? 3u : slashPos;
  fa::string out;
  out.assign_owned(normalizedStd.substr(0, prefixLen));
  return out;
}

/**
 * Resolves a system-directory path prefix from a potentially relative filename.
 */
fa::string moho::FILE_Dir(
  const scfa::StrArg filename
)
{
  if (filename == nullptr || filename[0] == '\0') {
    ThrowStartupFileError("Moho::FILE_Dir", "Void argument.");
  }
#if SCFA_PLATFORM_POSIX // system/files-and-paths#text-of-a-path
  // Added in our engine implementation: a system path here starts with '/' and has no drive. The check below
  // would refuse every one, InternalSaveGame's save path among them, and the end of this function would put the
  // current drive, which POSIX does not have (_getdrive() is 0), before it. The Linux client, issue #255.
  if (filename[0] == '/') {
    return FILE_DirPrefix(filename);
  }
#endif
  if (filename[0] == '/' && filename[1] != ':' && filename[1] != '/') {
    ThrowStartupFileError("Moho::FILE_Dir", "System path required, got local.");
  }

  fa::string fileStr;
  fileStr.assign_owned(filename);
  scfa::STR_Replace(fileStr, "\\", "/", std::numeric_limits<unsigned int>::max());

  const bool hasDrive = FILE_HasDrive(filename);
  const bool hasUnc = FILE_HasUNC(filename);
  constexpr int kPathBufferLen = 260;
  char cwdBuffer[kPathBufferLen]{};
  char resolvedBuffer[kPathBufferLen]{};

  if (hasDrive || hasUnc) {
    const std::string normalized = fileStr.to_std();
    const char* resolvedPath = nullptr;
    if (normalized.size() <= 2u) {
      if (_getdcwd(GetDrive(filename), cwdBuffer, kPathBufferLen) == nullptr) {
        ThrowFileDirCrtError("_getdcwd");
      }
      resolvedPath = cwdBuffer;
    } else if (normalized[2] == '/' || hasUnc) {
      resolvedPath = filename;
    } else {
      if (_getdcwd(GetDrive(filename), cwdBuffer, kPathBufferLen) == nullptr) {
        ThrowFileDirCrtError("_getdcwd");
      }
      const std::string suffix = normalized.substr(2u);
      std::snprintf(resolvedBuffer, sizeof(resolvedBuffer), "%s/%s", cwdBuffer, suffix.c_str());
      resolvedPath = resolvedBuffer;
    }
    return FILE_DirPrefix(resolvedPath);
  }

  if (!fileStr.empty() && fileStr.c_str()[0] != '/') {
    if (_getcwd(cwdBuffer, kPathBufferLen) == nullptr) {
      ThrowFileDirCrtError("_getcwd");
    }
    std::snprintf(resolvedBuffer, sizeof(resolvedBuffer), "%s/%s", cwdBuffer, fileStr.c_str());
    return FILE_DirPrefix(resolvedBuffer);
  }

  const char driveChar = static_cast<char>(_getdrive() + 0x60);
  const fa::string absolutePath = scfa::STR_Printf("%c:%s", driveChar, fileStr.c_str());
  return FILE_DirPrefix(absolutePath.c_str());
}

/**
 * Returns the final path segment and optionally strips extension text.
 */
fa::string moho::FILE_Base(
  const scfa::StrArg filename,
  const bool stripExtension
)
{
  if (filename == nullptr || filename[0] == '\0') {
    ThrowStartupFileError("Moho::FILE_Base", "Void argument.");
  }

  const char* base = filename;
  for (const char* cursor = filename; *cursor != '\0'; ++cursor) {
    if (*cursor == '/' || *cursor == '\\') {
      base = cursor + 1;
    }
  }

  std::size_t baseLength = std::strlen(base);
  if (stripExtension) {
    const char* lastDot = nullptr;
    for (const char* cursor = base; *cursor != '\0'; ++cursor) {
      if (*cursor == '.') {
        lastDot = cursor;
      }
    }
    if (lastDot != nullptr) {
      baseLength = static_cast<std::size_t>(lastDot - base);
    }
  }

  fa::string out;
  out.append(base, baseLength);
  return out;
}

/**
 * Canonicalizes separators and collapses `.` / `..` path components.
 */
fa::string moho::FILE_CollapsePath(
  const scfa::StrArg filename,
  bool* const success
)
{
  if (filename == nullptr || filename[0] == '\0') {
    ThrowStartupFileError("Moho::FILE_CollapsePath", "Void argument.");
  }

  fa::string fileStr;
  fileStr.assign_owned(filename);
  scfa::STR_Replace(fileStr, "\\", "/", std::numeric_limits<unsigned int>::max());

  const std::string normalized = fileStr.to_std();
  std::string mutablePath = normalized;

  if (success != nullptr) {
    *success = true;
  }

  const bool hasUnc = FILE_HasUNC(filename);
  const bool hasDrive = FILE_HasDrive(filename);
  fa::vector<fa::string> components;

  fa::string out;
  if (hasUnc || hasDrive) {
    out.assign_owned(normalized.substr(0, std::min<std::size_t>(2u, normalized.size())));
  }

  char* cursor = mutablePath.empty() ? nullptr : mutablePath.data();
  if (cursor != nullptr && (hasUnc || hasDrive)) {
    cursor += std::min<std::size_t>(2u, mutablePath.size());
  }

  if (cursor != nullptr && cursor[0] != '\0') {
    for (;;) {
      char* separator = std::strchr(cursor, '/');
      if (separator != nullptr) {
        *separator = '\0';
      }

      if (cursor[0] != '\0') {
        if (cursor[0] == '.' && cursor[1] == '\0') {
          // Skip no-op segment.
        } else if (cursor[0] == '.' && cursor[1] == '.' && cursor[2] == '\0') {
          if (components.empty()) {
            const bool isAbsoluteSlashRoot = !normalized.empty() && normalized[0] == '/' && !hasUnc;
            const bool isAbsoluteDriveRoot = hasDrive && normalized.size() > 2u && normalized[2] == '/';
            if (!isAbsoluteSlashRoot && !isAbsoluteDriveRoot) {
              fa::string unresolvedParent;
              unresolvedParent.assign_owned(cursor);
              components.push_back(unresolvedParent);
              if (success != nullptr) {
                *success = false;
              }
            }
          } else {
            components.pop_back();
          }
        } else {
          fa::string component;
          component.assign_owned(cursor);
          components.push_back(component);
        }
      }

      if (separator == nullptr || separator[1] == '\0') {
        break;
      }
      cursor = separator + 1;
    }
  }

  const bool isSlashAbsolute = !normalized.empty() && normalized[0] == '/' && !hasUnc;
  if (isSlashAbsolute || hasDrive) {
    out.append(1u, '/');
  }

  for (std::size_t index = 0; index < components.size(); ++index) {
    const fa::string& component = components[index];
    out.append(component.c_str(), component.size());
    if ((index + 1u) < components.size() || FILE_HasDrive(component.c_str())) {
      out.append(1u, '/');
    }
  }

  return out;
}

/**
 * Maps platform errno values from disk helpers to human-readable text.
 */
fa::string moho::FILE_GetErrorFromErrno(
  const int err
)
{
  fa::string description;
  switch (err) {
  case 2:
    description.assign_owned("File not there");
    break;
  case 13:
    description.assign_owned("No permission");
    break;
  case 17:
    description.assign_owned("Path already in use");
    break;
  case 22:
    description.assign_owned("Illegal characters in file name");
    break;
  case 24:
    description.assign_owned("Open file limit hit.");
    break;
  default:
    description.assign_owned("Unknown disk fault");
    break;
  }

  return description;
}

fa::string moho::USER_GetAppLocalDataDir()
{
  fa::string outDir;

  wchar_t localAppDataPath[MAX_PATH]{};
  if (::SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA, nullptr, 0, localAppDataPath) < 0) {
    return outDir;
  }

  std::filesystem::path appLocalDir(localAppDataPath);
  appLocalDir /= "Gas Powered Games";
  appLocalDir /= "Supreme Commander Forged Alliance";
  outDir.assign_owned(DISK_GenericPathText(appLocalDir));
  return outDir;
}

/**
 * Returns `<USER_GetAppLocalDataDir()> + "\\cache"` and ensures the cache directory exists. [DELIBERATE-FIX]
 * `/cachedir <dir>` replaces that directory. A private directory per instance removes the race.
 */
fa::string moho::USER_GetAppCacheDir()
{
  fa::string outDir;
  std::filesystem::path cachePath = CFG_GetArgPath("/cachedir");
  if (cachePath.empty()) {
    const std::filesystem::path cacheRoot = platform::CacheFolder();
    if (cacheRoot.empty()) {
      return outDir;
    }
    cachePath = cacheRoot / "Gas Powered Games" / "Supreme Commander Forged Alliance" / "cache";
  }

  std::error_code createDirectoryError;
  std::filesystem::create_directories(cachePath, createDirectoryError);

  outDir.assign_owned(DISK_GenericPathText(cachePath));
  return outDir;
}

/**
 * Deletes cache directory contents using silent shell delete flags.
 */
void moho::USER_PurgeAppCacheDir()
{
  const fa::string cachePath = USER_GetAppCacheDir();
  if (cachePath.empty()) {
    return;
  }

  std::wstring deletePattern = scfa::STR_Utf8ToWide(cachePath.c_str());
  std::ranges::replace(deletePattern, L'/', L'\\');
  if (!deletePattern.ends_with(L'\\')) {
    deletePattern += L'\\';
  }
  deletePattern += L'*';

  // SHFileOperation expects a double-null terminated multi-string.
  deletePattern.push_back(L'\0');

  SHFILEOPSTRUCTW operation{};
  operation.wFunc = FO_DELETE;
  operation.pFrom = deletePattern.c_str();
  operation.fFlags = FOF_SILENT | FOF_NOCONFIRMATION | FOF_NOERRORUI;
  if (::SHFileOperationW(&operation) != 0) {
    scfa::Warnf("USER_PurgeAppCacheDir: cache purge failed for \"%s\".", cachePath.c_str());
  }
  DISK_InvalidateFileLookups(); // Added in our engine implementation (res_CacheFileLookups)
}

/**
 * Returns `<APP preference prefix> + "SaveGame"`.
 */
fa::string moho::USER_GetSaveGameExt()
{
  return APP_GetPreferencePrefix() + SaveGameExtName();
}

/**
 * Returns `<APP preference prefix> + "Replay"`.
 */
fa::string moho::USER_GetReplayExt()
{
  return APP_GetPreferencePrefix() + ReplayExtName();
}

/**
 * Returns `<APP preference prefix> + "CampaignSave"`.
 */
fa::string moho::USER_GetCampaignSaveExt()
{
  return APP_GetPreferencePrefix() + CampaignSaveExtName();
}

namespace
{
} // namespace

/**
 * Returns startup preference toggle `debug.enable_debug_facilities`.
 */
bool moho::USER_DebugFacilitiesEnabled()
{
  static const fa::string kDebugFacilitiesKey("debug.enable_debug_facilities");
  if (IUserPrefs* const preferences = USER_GetPreferences(); preferences != nullptr) {
    return preferences->GetBoolean(kDebugFacilitiesKey, false);
  }
  return false;
}

/**
 * Returns `/maps/<map>/<map>_scenario.lua` for plain map tokens, or the
 * input unchanged when it is already a path-like scenario reference.
 */
fa::string moho::FindMapScenario(
  const scfa::StrArg mapName
)
{
  fa::string scenarioPath;
  scenarioPath.assign_owned(mapName != nullptr ? mapName : "");

  if (scenarioPath.empty()) {
    return scenarioPath;
  }

  const char* const rawMapName = scenarioPath.c_str();
  if (rawMapName == nullptr || std::strchr(rawMapName, '/') != nullptr || std::strchr(rawMapName, '\\') != nullptr) {
    return scenarioPath;
  }

  const fa::string usual = scfa::STR_Printf("/maps/%s/%s_scenario.lua", rawMapName, rawMapName);
  // Added in our engine implementation: the map vault ends a map's folder with its version ("x.v0012"), which its files
  // don't have.
  const std::string baseName = MapNameWithoutVersion(rawMapName);
  if (baseName != rawMapName && !FILE_GetFileInfo(usual.c_str(), nullptr, false)) {
    const fa::string versioned = scfa::STR_Printf("/maps/%s/%s_scenario.lua", rawMapName, baseName.c_str());
    if (FILE_GetFileInfo(versioned.c_str(), nullptr, false)) {
      return versioned;
    }
  }
  return usual;
}

namespace
{
} // namespace

/**
 * Resolves executable launch directory from `argv[0]`.
 */
std::filesystem::path moho::DISK_GetLaunchDir()
{
#if SCFA_PLATFORM_WINDOWS // system/files-and-paths#text-of-a-path
  // Added in our engine implementation (issue #833): argv[0] read wide, as `__argv` loses letters the code page lacks.
  int count = 0;
  if (LPWSTR* const wide = ::CommandLineToArgvW(::GetCommandLineW(), &count); wide != nullptr) {
    std::wstring fullPath(32768, L'\0');
    const bool resolved = count > 0 && ::_wfullpath(fullPath.data(), wide[0], fullPath.size()) != nullptr;
    ::LocalFree(wide);
    if (resolved) {
      return std::filesystem::path(fullPath.c_str()).parent_path();
    }
  }
#endif
  std::array<char, MAX_PATH> executablePathBuffer{};
  const char* const argv0 = (__argv != nullptr && __argv[0] != nullptr) ? __argv[0] : ".";
  if (_fullpath(executablePathBuffer.data(), argv0, executablePathBuffer.size()) == nullptr) {
    executablePathBuffer.fill('\0');
    executablePathBuffer[0] = '.';
  }

  // Take the directory straight off the resolved path rather than routing it
  // through a canonizing helper: this is the launch directory, and the callers
  // want it exactly as _fullpath resolved it.
  //
  // An earlier note here blamed a 15-character truncation in fa::string for
  // "G:\projects\faf-main\output\..." arriving as "gZ\projects\faf". The "gZ"
  // half of that was really scfa::STR_ToLower mapping ':' to 'Z' through a
  // signed range test - see the comment on that function.
  return std::filesystem::path(executablePathBuffer.data()).parent_path();
}

/**
 * Moves one file/folder path into shell recycle bin without UI prompts.
 */
void moho::DISK_Recycle(
  const scfa::StrArg sourcePath
)
{
  SHFILEOPSTRUCTW fileOperation{};
  fileOperation.wFunc = FO_DELETE;
  fileOperation.fFlags = FOF_SILENT | FOF_NOCONFIRMATION | FOF_ALLOWUNDO | FOF_NOERRORUI;

  const std::wstring widePath = scfa::STR_Utf8ToWide(sourcePath != nullptr ? sourcePath : "");
  std::array<wchar_t, MAX_PATH + 2> recyclePath{};
  const std::size_t copyCount = (std::min)(widePath.size(), recyclePath.size() - 2);
  std::copy_n(widePath.c_str(), copyCount, recyclePath.data());
  recyclePath[copyCount] = L'\0';
  recyclePath[copyCount + 1] = L'\0';

  fileOperation.pFrom = recyclePath.data();
  fileOperation.pTo = nullptr;
  (void)::SHFileOperationW(&fileOperation);
  DISK_InvalidateFileLookups(); // Added in our engine implementation (res_CacheFileLookups)
}

/**
 * Validates and records launch-directory/data-script bootstrap paths for early startup services. `/init <file>`
 * replaces the caller's default script name (SupComDataPath.lua); the FAF client launches with `/init init_faf.lua`.
 */
bool moho::DISK_SetupDataAndSearchPaths(
  fa::string dataPathScriptName,
  const std::filesystem::path& launchDir
)
{
  // The script name is replaced by the `/init` argument when one is given, read as a path (issue #833: a folder named
  // with letters the code page lacks).
  std::filesystem::path requestedScriptPath = CFG_GetArgPath("/init");
  if (requestedScriptPath.empty()) {
    requestedScriptPath = DISK_PathFromText(dataPathScriptName.c_str());
  }
  const std::string requestedScriptText = DISK_PathText(requestedScriptPath);

  const std::filesystem::path absoluteLaunchDirectory =
    MakeAbsolutePath(launchDir.empty() ? std::filesystem::current_path() : launchDir);
  if (absoluteLaunchDirectory.empty()) {
    return false;
  }

  if (requestedScriptPath.empty()) {
    return false;
  }
  std::filesystem::path absoluteScriptPath = MakeAbsolutePath(
    requestedScriptPath.is_absolute() ? requestedScriptPath : absoluteLaunchDirectory / requestedScriptPath
  );
  if (absoluteScriptPath.empty()) {
    return false;
  }

  std::error_code ec;
  if (!std::filesystem::exists(absoluteScriptPath, ec) || ec) {
    // Added in our engine implementation (issue #379): the x64 exe runs from
    // bin_x64, next to FAF's bin folder, but the FAF client writes every featured
    // mod's init file (init_nomads.lua, init_coop.lua, ...) into bin only. A
    // relative `/init` name missing next to the exe is looked up in that sibling
    // bin folder - which runs from bin - would have found it. InitFileDir then
    // names bin.
    std::filesystem::path fallbackScriptPath;
    if (!requestedScriptPath.is_absolute()) {
      fallbackScriptPath = MakeAbsolutePath(absoluteLaunchDirectory.parent_path() / "bin" / requestedScriptPath);
    }
    std::error_code fallbackEc;
    if (fallbackScriptPath.empty() || !std::filesystem::exists(fallbackScriptPath, fallbackEc) || fallbackEc) {
      scfa::Warnf(
        "DISK_SetupDataAndSearchPaths: init script \"%s\" not found at \"%s\"%s%s%s",
        requestedScriptText.c_str(),
        DISK_PathText(absoluteScriptPath).c_str(),
        fallbackScriptPath.empty() ? "" : " or \"",
        fallbackScriptPath.empty() ? "" : DISK_PathText(fallbackScriptPath).c_str(),
        fallbackScriptPath.empty() ? "" : "\""
      );
      return false;
    }
    scfa::Logf(
      "init script \"%s\" is not next to the exe; using \"%s\"",
      requestedScriptText.c_str(),
      DISK_PathText(fallbackScriptPath).c_str()
    );
    absoluteScriptPath = fallbackScriptPath;
  }

  // Added in our engine implementation (standalone install): FAF game files the launcher downloaded last time
  // go into place now, before the script mounts them (moho/misc/GameFilesUpdate.h).
  if (
    const std::string applied = GAMEFILES_ApplyStaged(absoluteScriptPath, GameFilesApplyWait::GameBefore);
    !applied.empty()
  ) {
    scfa::Logf("%s", applied.c_str());
  }

  std::vector<std::wstring> allowedProtocols;
  fa::vector<moho::SVFSMountPoint> mountPoints;

  fa::vector<fa::string> hookDirectories;
  if (!RunDataPathScript(
        absoluteLaunchDirectory, absoluteScriptPath, allowedProtocols, mountPoints, &hookDirectories
      )) {
    return false;
  }
  for (const fa::string& hookDirectory : hookDirectories) {
    SCR_AddHookDirectory(hookDirectory.c_str());
  }

  {
    std::lock_guard<std::mutex> lock(gDiskPathStateLock);
    gLaunchDirectory = absoluteLaunchDirectory;
    gDataPathScriptFile = absoluteScriptPath;
    gAllowedProtocols = std::move(allowedProtocols);
    gMountedPoints = mountPoints;
    gStartupMountCount = mountPoints.size();
    gMountTableKnown = true;
  }

  // Mount it.
  if (
    moho::CVirtualFileSystem* const previous =
      moho::DISK_ExchangeVFS(CreateEngineFileSystem(mountPoints, absoluteLaunchDirectory));
    previous != nullptr
  ) {
    delete previous;
  }

  return true;
}

namespace
{
  /**
   * Installs a file system built over `mountPoints` and retires the one before it, not destroyed: another thread may
   * still read through it.
   */
  std::size_t InstallFileSystem(
    const fa::vector<moho::SVFSMountPoint>& mountPoints,
    const std::filesystem::path& launchDirectory
  )
  {
    moho::CVirtualFileSystem* const previous =
      moho::DISK_ExchangeVFS(CreateEngineFileSystem(mountPoints, launchDirectory));
    if (previous != nullptr) {
      std::lock_guard<std::mutex> lock(gDiskPathStateLock);
      gRetiredFileSystems.push_back(previous);
    }
    const fa::vector<fa::string> changed = moho::DISK_TakeReplacedArchiveEntries();
    moho::DISK_NotifyChanged(changed);
    return changed.size();
  }

  /**
   * A mount point as two are compared: case, the kind of slash and one at the end aside.
   */
  std::string NormalMountpoint(
    std::string text
  )
  {
    for (char& c : text) {
      c = c == '\\' ? '/' : static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    while (text.size() > 1 && text.back() == '/') {
      text.pop_back();
    }
    return text;
  }
} // namespace

std::string moho::DISK_RemountGameData()
{
  std::filesystem::path script;
  std::filesystem::path launchDirectory;
  std::size_t lateMounts = 0;
  fa::vector<moho::SVFSMountPoint> late;
  {
    std::lock_guard<std::mutex> lock(gDiskPathStateLock);
    if (!gMountTableKnown) {
      return "the game data was never mounted";
    }
    script = gDataPathScriptFile;
    launchDirectory = gLaunchDirectory;
    // Folders mounted after start-up (DISK_MountDirectoriesNow) stay mounted.
    lateMounts = gMountedPoints.size() > gStartupMountCount ? gMountedPoints.size() - gStartupMountCount : 0;
    for (std::size_t i = gMountedPoints.size() - lateMounts; i < gMountedPoints.size(); ++i) {
      late.push_back(gMountedPoints[i]);
    }
  }

  // The staged files go into place over the mounted ones: a mounted archive is open with FILE_SHARE_DELETE, so it can
  // be renamed aside while this file system still reads it. A file another program holds refuses the whole update.
  const std::string applied = GAMEFILES_ApplyStaged(script, GameFilesApplyWait::None);
  if (!applied.empty()) {
    scfa::Logf("%s", applied.c_str());
  }
  const moho::GameFilesApply& result = GAMEFILES_LastApply();
  if (!result.ok) {
    return applied.empty() ? std::string("nothing was staged") : applied;
  }

  std::vector<std::wstring> allowedProtocols;
  fa::vector<moho::SVFSMountPoint> mountPoints;
  if (!RunDataPathScript(launchDirectory, script, allowedProtocols, mountPoints, nullptr)) {
    // The files are in place; the next start mounts them.
    return "the data-path script failed after the update; the next start mounts the new files";
  }
  const std::size_t startupCount = mountPoints.size();
  for (const moho::SVFSMountPoint& point : late) {
    mountPoints.push_back(point);
  }
  {
    std::lock_guard<std::mutex> lock(gDiskPathStateLock);
    gAllowedProtocols = std::move(allowedProtocols);
    gMountedPoints = mountPoints;
    gStartupMountCount = startupCount;
  }
  // A new file system over the same table: the replaced archives are opened anew, the rest kept.
  const std::size_t changed = InstallFileSystem(mountPoints, launchDirectory);
  scfa::Logf("DISK: game data mounted again: %zu changed archive entries reloaded", changed);
  return {};
}

std::string moho::DISK_SwitchGameData(
  const std::filesystem::path& initScript
)
{
  std::filesystem::path launchDirectory;
  fa::vector<moho::SVFSMountPoint> late;
  {
    std::lock_guard<std::mutex> lock(gDiskPathStateLock);
    if (!gMountTableKnown) {
      return "the game data was never mounted";
    }
    launchDirectory = gLaunchDirectory;
    // Folders mounted after start-up (DISK_MountDirectoriesNow) stay mounted.
    for (std::size_t i = std::min(gStartupMountCount, gMountedPoints.size()); i < gMountedPoints.size(); ++i) {
      late.push_back(gMountedPoints[i]);
    }
  }

  // The script runs before anything changes: a broken one leaves the files that are mounted.
  std::vector<std::wstring> allowedProtocols;
  fa::vector<moho::SVFSMountPoint> mountPoints;
  fa::vector<fa::string> hookDirectories;
  if (!RunDataPathScript(launchDirectory, initScript, allowedProtocols, mountPoints, &hookDirectories)) {
    return "the init file " + DISK_PathText(initScript.filename()) + " failed";
  }
  const std::size_t startupCount = mountPoints.size();
  for (const moho::SVFSMountPoint& point : late) {
    mountPoints.push_back(point);
  }

  {
    std::lock_guard<std::mutex> lock(gDiskPathStateLock);
    gDataPathScriptFile = initScript;
    gAllowedProtocols = std::move(allowedProtocols);
    gMountedPoints = mountPoints;
    gStartupMountCount = startupCount;
  }
  SCR_SetHookDirectories(hookDirectories);
  const std::size_t changed = InstallFileSystem(mountPoints, launchDirectory);
  scfa::Logf(
    "DISK: game data of %s mounted, %zu hook directories, %zu changed archive entries reloaded",
    DISK_PathText(initScript.filename()).c_str(),
    hookDirectories.size(),
    changed
  );
  return {};
}

bool moho::DISK_MountDirectoryNow(
  const std::filesystem::path& directory,
  const char* const mountpoint
)
{
  return DISK_MountDirectoriesNow({{directory, std::string(mountpoint)}});
}

bool moho::DISK_MountDirectoriesNow(
  const std::vector<std::pair<std::filesystem::path, std::string>>& folders
)
{
  fa::vector<moho::SVFSMountPoint> mountPoints;
  std::filesystem::path launchDirectory;
  {
    std::lock_guard<std::mutex> lock(gDiskPathStateLock);
    if (!gMountTableKnown) {
      return false;
    }
    for (const auto& [directory, mountpoint] : folders) {
      const std::u8string folder = directory.generic_u8string();
      gMountedPoints.push_back(moho::SVFSMountPoint(reinterpret_cast<const char*>(folder.c_str()), mountpoint.c_str()));
    }
    mountPoints = gMountedPoints;
    launchDirectory = gLaunchDirectory;
  }
  // An archive FAF's client replaced meanwhile is read anew here too, and what came from it loads again.
  (void)InstallFileSystem(mountPoints, launchDirectory);
  return true;
}

int moho::DISK_UnmountNow(
  const char* const mountpoint
)
{
  const std::string wanted = NormalMountpoint(mountpoint != nullptr ? mountpoint : "");
  fa::vector<moho::SVFSMountPoint> mountPoints;
  std::filesystem::path launchDirectory;
  int removed = 0;
  {
    std::lock_guard<std::mutex> lock(gDiskPathStateLock);
    if (!gMountTableKnown || wanted.empty() || wanted == "/") {
      return 0;
    }
    fa::vector<moho::SVFSMountPoint> kept;
    for (const moho::SVFSMountPoint& point : gMountedPoints) {
      if (NormalMountpoint(point.mMountpoint.c_str()) == wanted) {
        ++removed;
      } else {
        kept.push_back(point);
      }
    }
    if (removed == 0) {
      return 0;
    }
    gMountedPoints = kept;
    mountPoints = gMountedPoints;
    launchDirectory = gLaunchDirectory;
  }
  (void)InstallFileSystem(mountPoints, launchDirectory);
  return removed;
}

int moho::DISK_MoveMountNow(
  const char* const mountpoint,
  const char* const target
)
{
  const std::string wanted = NormalMountpoint(mountpoint);
  fa::vector<moho::SVFSMountPoint> mountPoints;
  std::filesystem::path launchDirectory;
  int moved = 0;
  {
    std::lock_guard<std::mutex> lock(gDiskPathStateLock);
    for (moho::SVFSMountPoint& point : gMountedPoints) {
      if (NormalMountpoint(point.mMountpoint.c_str()) == wanted) {
        point.mMountpoint = target;
        ++moved;
      }
    }
    if (moved == 0) {
      return 0;
    }
    mountPoints = gMountedPoints;
    launchDirectory = gLaunchDirectory;
  }
  (void)InstallFileSystem(mountPoints, launchDirectory);
  return moved;
}

/**
 * Returns a by-value copy of startup-configured allowed URL protocol names.
 */
std::vector<std::wstring> moho::DISK_GetAllowedProtocols()
{
  std::vector<std::wstring> protocols;
  CopyAllowedProtocols(protocols);
  return protocols;
}

std::filesystem::path moho::DISK_GetLaunchDirectory()
{
  std::lock_guard<std::mutex> lock(gDiskPathStateLock);
  return gLaunchDirectory;
}

std::filesystem::path moho::DISK_GetDataPathScriptFile()
{
  std::lock_guard<std::mutex> lock(gDiskPathStateLock);
  return gDataPathScriptFile;
}

namespace
{
#if SCFA_PLATFORM_WINDOWS // system/files-and-paths#text-of-a-path
  constexpr wchar_t kPreferencePathSeparator = L'\\';
#else
  constexpr wchar_t kPreferencePathSeparator = L'/';
#endif
} // namespace

void moho::USER_CreateFolder(
  const std::wstring& path
)
{
  if (::CreateDirectoryW(path.c_str(), nullptr) != FALSE) {
    return;
  }
  const DWORD errorCode = ::GetLastError(); // before the conversion below can change it
  if (errorCode != ERROR_ALREADY_EXISTS) {
    scfa::Warnf(
      "Could not create folder: %s [error %lu]",
      scfa::STR_WideToUtf8(path.c_str()).c_str(),
      static_cast<unsigned long>(errorCode)
    );
  }
}

/**
 * Creates one fresh user-preferences runtime, resolves and ensures the `%LOCALAPPDATA%\\<Company>\\<App>` preference
 * directory, attempts to load the requested preference file with version validation.
 */
void moho::USER_LoadPreferences(
  const fa::string& preferenceFileName
)
{
  fa::auto_ptr<CUserPrefs> preferences(new CUserPrefs());
  bool loadedPrimaryPreferences = false;

  wchar_t appDataPath[MAX_PATH]{};
  // CSIDL_LOCAL_APPDATA, not CSIDL_APPDATA. This is where Forged
  // Alliance has always kept Game.prefs, and it is the directory the data-path
  // script mounts as /preferences. Resolving the roaming folder instead made
  // the engine ignore the player's existing preferences and start a second,
  // empty Game.prefs beside them - no profiles, no settings.
  if (::SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA, nullptr, 0, appDataPath) < 0) {
    scfa::Warnf("could not determine the user's AppData directory");
  } else {
    std::wstring preferenceDirectory = appDataPath;
    preferenceDirectory.push_back(kPreferencePathSeparator);
    preferenceDirectory.append(scfa::STR_Utf8ToWide(APP_GetCompanyName().c_str()));

    USER_CreateFolder(preferenceDirectory);

    preferenceDirectory.push_back(kPreferencePathSeparator);
    preferenceDirectory.append(scfa::STR_Utf8ToWide(APP_GetProductName().c_str()));

    USER_CreateFolder(preferenceDirectory);

    PLAT_InitErrorReportOutputDir(preferenceDirectory.c_str());

    std::wstring preferencePathWide = preferenceDirectory;
    preferencePathWide.push_back(kPreferencePathSeparator);
    preferencePathWide.append(scfa::STR_Utf8ToWide(preferenceFileName.c_str()));

    preferences->GetStr1()->assign(preferenceFileName, 0, fa::string::npos);

    const fa::string preferencePathUtf8 = scfa::STR_WideToUtf8(preferencePathWide.c_str());
    preferences->GetStr2()->assign(preferencePathUtf8, 0, fa::string::npos);

    PLAT_RegisterFileForErrorReport(preferencePathWide.c_str());

    if (::PathFileExistsW(preferencePathWide.c_str()) != FALSE) {
      LuaPlus::LuaObject* const preferenceRoot = preferences->GetPreferenceTableMutable();
      const bool loadedFromFile =
        SCR_LuaDoFile(preferences->GetStateMutable(), preferences->GetStr2()->c_str(), preferenceRoot);

      if (loadedFromFile) {
        const fa::string versionKey("version.major");
        loadedPrimaryPreferences = (preferences->GetInteger(versionKey, 0) == 1);
      }

      if (!loadedPrimaryPreferences) {
        preferences->ResetPreferenceTable();

        const std::wstring badPreferencePath = preferencePathWide + L".bad";
        scfa::Warnf(
          "Cannot load your preferences (corrupted or outdated file.)  The current file will be renamed: [%s]",
          scfa::STR_WideToUtf8(badPreferencePath.c_str()).c_str()
        );
        CopyOrReplacePreferenceFile(preferencePathWide.c_str(), badPreferencePath.c_str());
      }
    }
  }

  if (!loadedPrimaryPreferences) {
    const std::filesystem::path installedPrefsPath =
      (DISK_GetLaunchDir() / ".." / "Installed.Prefs").lexically_normal();
    const std::string installedPrefsText = DISK_PathText(installedPrefsPath);

    LuaPlus::LuaObject* const preferenceRoot = preferences->GetPreferenceTableMutable();
    if (!SCR_LuaDoFile(preferences->GetStateMutable(), installedPrefsText.c_str(), preferenceRoot)) {
      scfa::Warnf("unable to read Installed.Prefs; using empty initial prefs");
      preferences->ResetPreferenceTable();
    }
  }

  const fa::string versionKey("version.major");
  preferences->SetInteger(versionKey, 1);

  sPreferences = preferences;
}

/**
 * Returns process-global user-preferences object, creating default runtime
 * state on first use.
 */
moho::IUserPrefs* moho::USER_GetPreferences()
{
  if (sPreferences.get() == nullptr) {
    scfa::Warnf("preferences not loaded before the first use, making defaults");
    sPreferences.reset(new CUserPrefs());
  }
  return sPreferences.get();
}

void moho::USER_SuppressPreferenceSaves(
  const bool suppress
) noexcept
{
  sSuppressPreferenceSaves.store(suppress, std::memory_order_release);
}

/**
 * Serializes the current preferences table into `<prefs>.<process id>.new`, closes the
 * stream, and atomically replaces the persisted preferences file.
 */
void moho::USER_SavePreferences()
{
  if (sSuppressPreferenceSaves.load(std::memory_order_acquire)) {
    return;
  }
  IUserPrefs* const preferences = sPreferences.get();
  if (preferences == nullptr) {
    scfa::Warnf("preferences were not loaded before first save, nothing stored");
    return;
  }

  const fa::string* const preferencesPathUtf8 = preferences->GetStr2();
  const char* const preferencesPathText = preferencesPathUtf8 != nullptr ? preferencesPathUtf8->c_str() : "";
  const std::wstring preferencesPathWide =
    scfa::STR_Utf8ToWide(preferencesPathText != nullptr ? preferencesPathText : "");
  // Include our PID so two overlapping processes (for example across a restart) never share the same temp file.
  const std::wstring temporaryPathWide =
    preferencesPathWide + L"." + std::to_wstring(::GetCurrentProcessId()) + L".new";

  std::ofstream outputStream{std::filesystem::path(temporaryPathWide)};
  if (!outputStream.is_open()) {
    const std::wstring warningWide = std::wstring(L"Could not open preference file: ") + temporaryPathWide;
    const fa::string warningUtf8 = scfa::STR_WideToUtf8(warningWide.c_str());
    scfa::Warnf("%s", warningUtf8.c_str());
    return;
  }

  {
    const std::lock_guard<std::recursive_mutex> lock(USER_PreferencesLock());
    SerializePreferenceRootTable(outputStream, preferences->GetPreferenceTable());
  }

  outputStream.close(); // the last bytes leave the buffer only here, and a full disk may refuse just them
  if (!outputStream) {
    ::DeleteFileW(temporaryPathWide.c_str());
    scfa::Warnf("Could not write preference file: %s", scfa::STR_WideToUtf8(temporaryPathWide.c_str()).c_str());
    return;
  }

  // Without the old file the new one is the only copy of the settings: it stays.
  if (
    !CopyOrReplacePreferenceFile(temporaryPathWide.c_str(), preferencesPathWide.c_str()) &&
    ::PathFileExistsW(preferencesPathWide.c_str()) != FALSE
  ) {
    ::DeleteFileW(temporaryPathWide.c_str());
  }
}

/**
 * Resolves one movie path through mounted VFS state, parses Sofdec header
 * metadata, and returns duration in seconds for valid SFD payloads.
 */
float moho::MOV_GetDuration(
  const scfa::StrArg sourcePath
)
{
  // Added in our engine implementation (dedicated-server plan WPL.4):
  // `sMovieManager.get() == nullptr`, asked through the client's hook; without
  // a client there is no movie component.
  if (sMovieManagerPresent == nullptr || !sMovieManagerPresent()) {
    scfa::Warnf("Movie subsystem not initialized.");
    return 0.0f;
  }

  FILE_EnsureWaitHandleSet();
  FWaitHandleSet* const waitHandleSet = FILE_GetWaitHandleSet();

  fa::string resolvedPath{};
  (void)waitHandleSet->mHandle->FindFile(&resolvedPath, sourcePath, nullptr);
  if (resolvedPath.empty()) {
    scfa::Warnf("Movie file \"%s\" was not found.", sourcePath);
    return 0.0f;
  }

  const scfa::MemBuffer<const char> mappedMovieData = DISK_MemoryMapFile(resolvedPath.c_str());
  if (mappedMovieData.mBegin == nullptr) {
    return 0.0f;
  }

  MwsfdHdrInf header{};
  ::mwPlyGetHdrInf(
    mappedMovieData.mBegin, static_cast<std::int32_t>(mappedMovieData.mEnd - mappedMovieData.mBegin), &header
  );
  if ((header.ftype == kMwsfcreStreamVideoOnly || header.ftype == kMwsfcreStreamMps) && header.playable != 0) {
    return static_cast<float>(header.frameCount) / (static_cast<float>(header.fps) * 0.001f);
  }

  scfa::Warnf("%s is not a legal SFD file.", sourcePath);
  return 0.0f;
}

/**
 * Changed in our engine implementation: with each file's time and size, which the listing has already read, and apart
 * from the choice of the folder.
 * GUARDED(platform):
 * https://github.com/Draiget/scfa-re/blob/master/docs/platforms/system/files-and-paths.md#order-of-a-folder
 */
void moho::USER_ListSpecialFiles(
  const std::string& directory,
  const std::string& extension,
  fa::map<fa::string, fa::vector<SSpecialFile>>& outFilesByProfile
)
{
  const std::wstring profilePattern = scfa::STR_Utf8ToWide((directory + "*").c_str());
  WIN32_FIND_DATAW profileFindData{};
  const HANDLE profileFindHandle = ::FindFirstFileW(profilePattern.c_str(), &profileFindData);
  if (profileFindHandle == INVALID_HANDLE_VALUE) {
    return;
  }

  do {
    if ((profileFindData.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0u) {
      continue;
    }

    const std::string profileName = scfa::STR_WideToUtf8(profileFindData.cFileName).to_std();
    const std::string filePattern = directory + profileName + "\\*." + extension;
    const std::wstring wideFilePattern = scfa::STR_Utf8ToWide(filePattern.c_str());

    WIN32_FIND_DATAW fileFindData{};
    const HANDLE fileFindHandle = ::FindFirstFileW(wideFilePattern.c_str(), &fileFindData);
    if (fileFindHandle == INVALID_HANDLE_VALUE) {
      continue;
    }

    fa::vector<SSpecialFile>& files = outFilesByProfile[profileName.c_str()];
    do {
      SSpecialFile file;
      file.name = scfa::STR_WideToUtf8(fileFindData.cFileName);
      file.written =
        (std::uint64_t{fileFindData.ftLastWriteTime.dwHighDateTime} << 32) | fileFindData.ftLastWriteTime.dwLowDateTime;
      file.size = fileFindData.nFileSizeLow;
      file.attributes = fileFindData.dwFileAttributes;
      files.push_back(file);
    } while (::FindNextFileW(fileFindHandle, &fileFindData) != FALSE);

    if (::GetLastError() != ERROR_NO_MORE_FILES) {
      ::FindClose(fileFindHandle);
      throw std::runtime_error("Failed while finding files");
    }

    ::FindClose(fileFindHandle);
    fa::sort(files.begin(), files.end(), [](const SSpecialFile& lhs, const SSpecialFile& rhs) {
      return scfa::STR_FileNameOrderLess(lhs.name.c_str(), rhs.name.c_str());
    });
  } while (::FindNextFileW(profileFindHandle, &profileFindData) != FALSE);

  if (::GetLastError() != ERROR_NO_MORE_FILES) {
    ::FindClose(profileFindHandle);
    throw std::runtime_error("Failed while finding prefs directories");
  }

  ::FindClose(profileFindHandle);
}
