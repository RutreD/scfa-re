// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/lua/CScrLuaObjectFactory.h"
#include "platform/EnvNames.h"

#include <vector>

#include "moho/console/CConCommand.h"
#include "moho/lua/CScrLuaClassBinder.h"
#include "moho/lua/CScrLuaInitForm.h"

#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <typeinfo>
#include <unordered_map>
#include <unordered_set>

#include "scfa/core/containers/String.h"
#include "scfa/core/reflection/Reflection.h"
#include "scfa/core/streams/MemBufferStream.h"
#include "scfa/core/utils/Logging.h"
#include "legacy/exceptions/StdExcept.h"
#include "lua/LuaTableIterator.h"
#include "moho/console/CConCommand.h"
#include "moho/misc/FileWaitHandleSet.h"
#include "moho/lua/ScriptChunkCache.h"
#include "moho/misc/StartupHelpers.h"
#include "moho/sim/CVFSImpl.h"
#include "platform/NanSign.h"

/**
 * The Lua core's own table and string primitives (defined in lua/LuaObject.cpp), for SCR_Copy's
 * table walk.
 */
extern "C" {
Table* luaH_new(lua_State* L, int narray, int lnhash);
TString* luaS_newlstr(lua_State* L, const char* str, size_t len);
int luaO_log2(unsigned int x);
void luaV_settable(lua_State* L, const LuaPlus::TObject* t, LuaPlus::TObject* key, LuaPlus::TObject* val);
}

namespace
{
  constexpr const char* kFactoryObjectsGlobalName = "__factory_objects";
  bool lua_SessionSharedBlueprints = true;
  moho::TConVar<bool> gTConVar_lua_SessionSharedBlueprints(
    "lua_SessionSharedBlueprints",
    "The session's Lua copy of the blueprints keeps one table for each blueprint, reached by its number and by its id "
    "as in the rules' own state (1, the default), or two separate copies (0). The sim's copy always has two.",
    &lua_SessionSharedBlueprints
  );

  thread_local std::unordered_map<const void*, LuaPlus::LuaObject>* tCopiedTables = nullptr;

  constexpr const char* kActiveModsGlobalName = "__active_mods";
  constexpr const char* kLocationFieldName = "location";
  constexpr const char* kHookDirFieldName = "hookdir";
  constexpr const char* kDefaultHookDirPath = "/hook";
  constexpr const char kConcatSyntheticNewline[] = "\n";
  fa::vector<fa::string> gScriptHookDirectories{};

  struct LuaFileLoaderDat final
  {
    scfa::MemBuffer<const char> buf{};
    bool done{false};
  };

  struct LuaConcatLoadData final
  {
    scfa::MemBuffer<const char> currentChunk{};
    const fa::vector<fa::string>* files{nullptr};
    std::uint32_t nextFileIndex{0};
    bool pendingTrailingNewline{false};
  };

  [[nodiscard]] const char* ReflectedTypeNameOrNull(
    const scfa::RType* const type
  ) noexcept
  {
    return type ? type->GetName() : "null";
  }

  [[nodiscard]] const char* LuaObjectTypeName(
    const LuaPlus::LuaObject& object
  )
  {
    lua_State* const lstate = object.GetActiveCState();
    if (!lstate) {
      return "unknown";
    }
    return lua_typename(lstate, object.m_object.tt);
  }

  [[nodiscard]] bool LuaObjectTryToString(
    const LuaPlus::LuaObject& object,
    std::string& outText
  )
  {
    LuaPlus::LuaState* const activeState = object.GetActiveState();
    if (!activeState) {
      return false;
    }

    lua_State* const lstate = activeState->GetCState();
    if (!lstate) {
      return false;
    }

    const int savedTop = lua_gettop(lstate);
    object.PushStack(activeState);
    const char* const valueText = lua_tostring(lstate, -1);
    const bool convertible = valueText != nullptr;
    if (convertible) {
      outText.assign(valueText);
    }
    lua_settop(lstate, savedTop);
    return convertible;
  }

  bool sim_BlueprintFieldShortcuts = true;
  moho::TConVar<bool> gTConVar_sim_BlueprintFieldShortcuts(
    "sim_BlueprintFieldShortcuts",
    "Blueprint fields: a number goes straight into a float field, and a plain value is set without the field's "
    "log context (1, the default), or every value goes through its text with the context built first (0). Same "
    "values and warnings either way.",
    &sim_BlueprintFieldShortcuts
  );

  bool sim_BlueprintCopyDirect = true;
  moho::TConVar<bool> gTConVar_sim_BlueprintCopyDirect(
    "sim_BlueprintCopyDirect",
    "Copy the rules' blueprint tables into a session or sim Lua state by walking them directly (1, the default), or "
    "through a LuaObject per key and value (0). Same tables, laid out alike, either way.",
    &sim_BlueprintCopyDirect
  );

  /**
   * Added in our engine implementation: a Lua number stored into a `float` without its text. The text path prints the
   * number with tostring's "%.14g" and reads it back with `atof` before narrowing to float.
   */
  [[nodiscard]] bool TrySetFloatDirectly(
    const LuaPlus::LuaObject& value,
    const scfa::RRef& destination
  )
  {
    static const scfa::RType* const floatType = scfa::LookupRType(typeid(float));
    if (
      !sim_BlueprintFieldShortcuts || value.m_object.tt != LUA_TNUMBER || destination.mType != floatType ||
      std::isnan(value.m_object.value.n)
    ) {
      return false;
    }
    *static_cast<float*>(destination.mObj) = platform::NanFromPc(value.m_object.value.n);
    return true;
  }

  /**
   * Added in our engine implementation: SCR_LuaBuildObject's conversion of a plain value - a string or number through
   * `SetLexical`, a boolean as "1" or "0" - without its warnings.
   */
  [[nodiscard]] bool TrySetPlainValue(
    const LuaPlus::LuaObject& value,
    const scfa::RRef& destination
  )
  {
    if (TrySetFloatDirectly(value, destination)) {
      return true;
    }
    std::string lexicalValue;
    if (LuaObjectTryToString(value, lexicalValue)) {
      return destination.mType->SetLexical(destination, lexicalValue.c_str());
    }
    if (value.IsBoolean()) {
      return destination.mType->SetLexical(destination, value.GetBoolean() ? "1" : "0");
    }
    return false;
  }

  bool sim_BlueprintTableShortcuts = true;
  moho::TConVar<bool> gTConVar_sim_BlueprintTableShortcuts(
    "sim_BlueprintTableShortcuts",
    "Blueprint fields: a table is first built without the field's log context and set again inside it only if "
    "something in it cannot be set (1, the default), or always built inside the context (0). Same values and "
    "warnings either way.",
    &sim_BlueprintTableShortcuts
  );

  /**
   * Added in our engine implementation: SCR_LuaBuildObject for a field's table without the log context it formats for
   * every table field, and without its warnings: it stops at the first value it cannot set and returns false.
   */
  [[nodiscard]] bool TryBuildQuietly(
    LuaPlus::LuaObject value,
    const scfa::RRef& destination
  )
  {
    if (!value.IsTable()) {
      return TrySetPlainValue(value, destination);
    }
    if (destination.mType->IsEnumType()) {
      return false;
    }

    if (const scfa::RIndexed* const indexedType = destination.mType->IsIndexed()) {
      const int count = value.GetN();
      if (static_cast<int>(indexedType->GetCount(destination.mObj)) != count) {
        indexedType->SetCount(destination.mObj, count);
      }
      for (int index = 0; index < count; ++index) {
        if (!TryBuildQuietly(value[index + 1], indexedType->SubscriptIndex(destination.mObj, index))) {
          return false;
        }
      }
      return true;
    }

    // As SCR_LuaBuildObject with ignoreMissingFields, which every nested table is built with.
    LuaPlus::LuaTableIterator iter(&value, 1);
    while (!iter.m_isDone) {
      std::string keyName;
      if (!LuaObjectTryToString(LuaPlus::LuaObject(iter.GetKey()), keyName)) {
        return false;
      }
      if (const scfa::RField* const field = destination.mType->GetFieldNamed(keyName.c_str())) {
        const scfa::RRef fieldDestination{static_cast<std::uint8_t*>(destination.mObj) + field->mOffset, field->mType};
        if (!TryBuildQuietly(LuaPlus::LuaObject(iter.GetValue()), fieldDestination)) {
          return false;
        }
      }
      iter.Next();
    }
    return true;
  }

  /**
   * Upcasts one reflected reference to `float` and returns the typed pointee
   * on success, otherwise null.
   */
  [[nodiscard]] const float* TryUpcastFloatScalar(
    const scfa::RRef& source
  )
  {
    static scfa::RType* sType = nullptr;
    if (sType == nullptr) {
      sType = scfa::LookupRType(typeid(float));
    }

    const scfa::RRef upcast = scfa::REF_UpcastPtr(source, sType);
    return upcast.mObj != nullptr ? static_cast<const float*>(upcast.mObj) : nullptr;
  }

  /**
   * Upcasts one reflected reference to `int` and returns the typed pointee on
   * success, otherwise null.
   */
  [[nodiscard]] const int* TryUpcastIntScalar(
    const scfa::RRef& source
  )
  {
    static scfa::RType* sType = nullptr;
    if (sType == nullptr) {
      sType = scfa::LookupRType(typeid(int));
    }

    const scfa::RRef upcast = scfa::REF_UpcastPtr(source, sType);
    return upcast.mObj != nullptr ? static_cast<const int*>(upcast.mObj) : nullptr;
  }

  /**
   * Upcasts one reflected reference to `unsigned int` and returns the typed
   * pointee on success, otherwise null.
   */
  [[nodiscard]] const unsigned int* TryUpcastUnsignedIntScalar(
    const scfa::RRef& source
  )
  {
    static scfa::RType* sType = nullptr;
    if (sType == nullptr) {
      sType = scfa::LookupRType(typeid(unsigned int));
    }

    const scfa::RRef upcast = scfa::REF_UpcastPtr(source, sType);
    return upcast.mObj != nullptr ? static_cast<const unsigned int*>(upcast.mObj) : nullptr;
  }

  /**
   * Upcasts one reflected reference to `char` and returns the typed pointee on
   * success, otherwise null.
   */
  [[nodiscard]] const char* TryUpcastCharScalar(
    const scfa::RRef& source
  )
  {
    static scfa::RType* sType = nullptr;
    if (sType == nullptr) {
      sType = scfa::LookupRType(typeid(char));
    }

    const scfa::RRef upcast = scfa::REF_UpcastPtr(source, sType);
    return upcast.mObj != nullptr ? static_cast<const char*>(upcast.mObj) : nullptr;
  }

  /**
   * Upcasts one reflected reference to `unsigned char` and returns the typed
   * pointee on success, otherwise null.
   */
  [[nodiscard]] const unsigned char* TryUpcastUnsignedCharScalar(
    const scfa::RRef& source
  )
  {
    static scfa::RType* sType = nullptr;
    if (sType == nullptr) {
      sType = scfa::LookupRType(typeid(unsigned char));
    }

    const scfa::RRef upcast = scfa::REF_UpcastPtr(source, sType);
    return upcast.mObj != nullptr ? static_cast<const unsigned char*>(upcast.mObj) : nullptr;
  }

  /**
   * Upcasts one reflected reference to `bool` and returns the typed pointee on
   * success, otherwise null.
   */
  [[nodiscard]] const bool* TryUpcastBoolScalar(
    const scfa::RRef& source
  )
  {
    static scfa::RType* sType = nullptr;
    if (sType == nullptr) {
      sType = scfa::LookupRType(typeid(bool));
    }

    const scfa::RRef upcast = scfa::REF_UpcastPtr(source, sType);
    return upcast.mObj != nullptr ? static_cast<const bool*>(upcast.mObj) : nullptr;
  }

  [[nodiscard]] LuaPlus::LuaObject MakeNilObject(
    LuaPlus::LuaState* const state
  )
  {
    LuaPlus::LuaObject nilObject{};
    if (state != nullptr) {
      nilObject.AssignNil(state);
    }
    return nilObject;
  }

  [[nodiscard]] bool ResolveMountedScriptPath(
    const char* const sourcePath,
    fa::string& outPath
  )
  {
    moho::FILE_EnsureWaitHandleSet();
    moho::FWaitHandleSet* const waitHandleSet = moho::FILE_GetWaitHandleSet();
    if (waitHandleSet == nullptr || waitHandleSet->mHandle == nullptr) {
      outPath.assign_owned(sourcePath != nullptr ? sourcePath : "");
      return !outPath.empty();
    }

    waitHandleSet->mHandle->FindFile(&outPath, sourcePath != nullptr ? sourcePath : "", nullptr);
    return !outPath.empty();
  }

  /**
   * Added in our engine implementation: `lua_HookProbeCache`. Every doscript looks for a hook file
   * under each hook directory and each active mod, and nearly all of those lookups find nothing,
   * after walking every mount. One listing per hook directory and file extension answers them. A
   * listing lasts until the file lookups are invalidated, and it isn't used with /EnableDiskWatch,
   * where files come and go, or with /nohookcache.
   */
  bool lua_HookProbeCache = true;
  moho::TConVar<bool> gTConVar_lua_HookProbeCache(
    "lua_HookProbeCache",
    "Answer doscript's hook file lookups from one listing per hook directory (1, the default), or look each one up "
    "through every mount (0). Same files either way. /nohookcache turns it off at startup.",
    &lua_HookProbeCache
  );

  [[nodiscard]] bool HookProbeVerify()
  {
    static const bool verify = [] {
      const char* const value = std::getenv(SCFA_ENV("HOOK_PROBE_VERIFY"));
      return value != nullptr && value[0] == '1';
    }();
    return verify;
  }

  /**
   * False when no file can be there, so that the lookup can be skipped.
   */
  [[nodiscard]] bool HookFileMightExist(
    const char* const hookRoot,
    const char* const hookPath,
    const char* const scriptPath
  )
  {
    static const bool startupOff =
      moho::CFG_GetArgOption("/EnableDiskWatch", 0u, nullptr) || moho::CFG_GetArgOption("/nohookcache", 0u, nullptr);
    moho::FWaitHandleSet* const waitHandleSet = moho::FILE_GetWaitHandleSet();
    if (
      !lua_HookProbeCache || startupOff || waitHandleSet == nullptr || waitHandleSet->mHandle == nullptr ||
      scriptPath == nullptr || scriptPath[0] != '/'
    ) {
      return true;
    }

    std::string root(hookRoot != nullptr ? hookRoot : "");
    root.append(hookPath != nullptr ? hookPath : "");
    std::string path = root + scriptPath;
    for (char& c : path) {
      if (c >= 'A' && c <= 'Z') {
        c = static_cast<char>(c - 'A' + 'a');
      } else if (c == '\\') {
        return true;
      }
    }
    if (path.contains("//") || path.contains("/.")) {
      return true;
    }

    // Each listing is of one extension (`*.lua`), cached per root and extension. Paths without a
    // plain extension take the full lookup.
    const std::size_t lastSlash = path.rfind('/');
    const std::size_t lastDot = path.rfind('.');
    if (
      lastDot == std::string::npos || lastDot < lastSlash || lastDot + 1U == path.size() ||
      path.find_first_of("*?") != std::string::npos
    ) {
      return true;
    }
    const std::string pattern = "*" + path.substr(lastDot);
    const std::string listingKey = root + "|" + pattern;

    static std::mutex sMutex;
    static std::unordered_map<std::string, std::unordered_set<std::string>> sListings;
    static std::uint64_t sGeneration = 0;
    const std::lock_guard<std::mutex> lock(sMutex);
    const std::uint64_t generation = moho::DISK_FileLookupGeneration();
    if (generation != sGeneration) {
      sListings.clear();
      sGeneration = generation;
    }
    auto listing = sListings.find(listingKey);
    if (listing == sListings.end()) {
      fa::vector<fa::string> files;
      waitHandleSet->mHandle->EnumerateFiles(root.c_str(), pattern.c_str(), true, &files);
      std::unordered_set<std::string> names;
      names.reserve(files.size());
      for (const fa::string& file : files) {
        names.emplace(file.c_str());
      }
      listing = sListings.emplace(listingKey, std::move(names)).first;
    }
    return listing->second.contains(path);
  }

  void TryAppendHookScriptPath(
    fa::vector<fa::string>& outFiles,
    const char* const scriptPath,
    const fa::string& candidatePath,
    const bool mightExist
  )
  {
    if (!mightExist && !HookProbeVerify()) {
      return;
    }
    fa::string resolvedPath{};
    if (!ResolveMountedScriptPath(candidatePath.c_str(), resolvedPath) || resolvedPath.empty()) {
      return;
    }
    if (!mightExist) {
      scfa::Warnf("hook probe verify: the listing misses %s", candidatePath.c_str());
    }

    scfa::Logf("Linked %s with %s", scriptPath != nullptr ? scriptPath : "", candidatePath.c_str());
    outFiles.push_back(resolvedPath);
  }

  [[nodiscard]] fa::string BuildHookCandidatePath(
    const char* const rootPath,
    const char* const hookPath,
    const char* const scriptPath
  )
  {
    fa::string candidate(rootPath != nullptr ? rootPath : "");
    candidate.append(hookPath != nullptr ? hookPath : "");
    candidate.append(scriptPath != nullptr ? scriptPath : "");
    return candidate;
  }

  void CollectActiveModHookScripts(
    LuaPlus::LuaState* const state,
    const char* const scriptPath,
    fa::vector<fa::string>& outFiles
  )
  {
    const LuaPlus::LuaObject activeMods = state->GetGlobal(kActiveModsGlobalName);
    if (!activeMods) {
      return;
    }

    for (int modIndex = 1;; ++modIndex) {
      const LuaPlus::LuaObject modObject = activeMods[modIndex];
      if (!modObject) {
        break;
      }

      const LuaPlus::LuaObject locationObject = modObject[kLocationFieldName];
      if (!locationObject) {
        continue;
      }

      const char* const modLocation = locationObject.ToString();
      if (modLocation == nullptr || *modLocation == '\0') {
        continue;
      }

      const LuaPlus::LuaObject hookDirObject = modObject[kHookDirFieldName];
      const char* hookDir = hookDirObject ? hookDirObject.ToString() : kDefaultHookDirPath;
      if (hookDir == nullptr || *hookDir == '\0') {
        hookDir = kDefaultHookDirPath;
      }

      const fa::string candidatePath = BuildHookCandidatePath(modLocation, hookDir, scriptPath);
      TryAppendHookScriptPath(
        outFiles, scriptPath, candidatePath, HookFileMightExist(modLocation, hookDir, scriptPath)
      );
    }
  }

  /**
   * Returns one mapped-file chunk exactly once for `lua_load`, then reports EOF.
   */
  const char* func_LuaFileLoader(
    lua_State* const state,
    void* const userData,
    std::size_t* const outSize
  )
  {
    (void)state;
    auto* const loaderData = static_cast<LuaFileLoaderDat*>(userData);

    const char* const begin = loaderData->buf.mBegin;
    if (begin == nullptr) {
      return nullptr;
    }

    const std::size_t byteCount = static_cast<std::size_t>(loaderData->buf.mEnd - begin);
    if (byteCount == 0u || loaderData->done) {
      return nullptr;
    }

    *outSize = byteCount;
    loaderData->done = true;
    return loaderData->buf.mBegin;
  }

  /**
   * Streams concatenated script data to `lua_load`, mapping each file in order
   * and injecting one synthetic newline between chunks when needed.
   */
  const char* ReadLoadConcatChunk(
    LuaConcatLoadData* const data,
    std::size_t* const outSize
  )
  {
    if (data->pendingTrailingNewline) {
      data->pendingTrailingNewline = false;
      *outSize = 1u;
      return kConcatSyntheticNewline;
    }

    while (true) {
      const fa::vector<fa::string>* const files = data->files;
      if (files == nullptr || data->nextFileIndex >= files->size()) {
        return nullptr;
      }

      const fa::string& filePath = (*files)[data->nextFileIndex];
      ++data->nextFileIndex;

      // Added in our engine implementation (res_PrecompileScripts): the text a helper has read already.
      data->currentChunk = moho::SCR_TakePrecompiledText(filePath.view());
      if (data->currentChunk.mBegin == nullptr) {
        data->currentChunk = moho::DISK_MemoryMapFile(filePath.c_str());
      }
      if (data->currentChunk.mBegin == nullptr) {
        scfa::Warnf("Can\'t read lua file \"%s\"", filePath.c_str());
        continue;
      }

      if (data->currentChunk.mEnd == data->currentChunk.mBegin) {
        continue;
      }

      data->pendingTrailingNewline = data->currentChunk.mEnd[-1] != '\n';
      *outSize = static_cast<std::size_t>(data->currentChunk.mEnd - data->currentChunk.mBegin);
      return data->currentChunk.mBegin;
    }
  }

  /**
   * Lua chunk-reader shim that forwards concat-loader state into
   * `ReadLoadConcatChunk`.
   */
  const char* func_LoadConcat(
    lua_State* const state,
    void* const userData,
    std::size_t* const outSize
  )
  {
    (void)state;
    if (userData == nullptr) {
      return nullptr;
    }

    return ReadLoadConcatChunk(static_cast<LuaConcatLoadData*>(userData), outSize);
  }

  /**
   * Parses a Lua key->bool table into a `|`-delimited lexical enum string and
   * writes it through the reflected destination type.
   */
  [[nodiscard]] bool ParseEnumFlagTable(
    LuaPlus::LuaObject tableObject,
    const scfa::RRef& destination
  )
  {
    std::string lexicalValue;

    LuaPlus::LuaState* const activeState = tableObject.GetActiveState();
    LuaPlus::LuaTableIterator iter(&tableObject, 1);
    while (!iter.m_isDone) {
      LuaPlus::LuaObject keyObject(iter.GetKey());
      std::string keyText;
      if (!LuaObjectTryToString(keyObject, keyText)) {
        scfa::Die("Bad key for lua enum, needed a string, got %s", LuaObjectTypeName(keyObject));
      }

      LuaPlus::LuaObject valueObject(iter.GetValue());
      valueObject.PushStack(activeState);
      const bool includeKey = lua_toboolean(activeState->m_state, -1) != 0;
      lua_settop(activeState->m_state, -2);

      if (includeKey) {
        if (!lexicalValue.empty()) {
          lexicalValue.push_back('|');
        }
        lexicalValue += keyText;
      }

      iter.Next();
    }

    if (lexicalValue.empty()) {
      lexicalValue = "0";
    }

    if (!destination.mType->SetLexical(destination, lexicalValue.c_str())) {
      scfa::Die(
        "Invalid value for %s at %p: %s",
        ReflectedTypeNameOrNull(destination.mType),
        destination.mObj,
        lexicalValue.c_str()
      );
    }

    return true;
  }
} // namespace

namespace moho
{
  int32_t CScrLuaObjectFactory::sNumIds = 0;
  CScrLuaMetatableFactory<CScriptObject*> CScrLuaMetatableFactory<CScriptObject*>::sInstance{};

  LuaPlus::LuaObject SCR_CreateSimpleMetatable(
    LuaPlus::LuaState* const state
  )
  {
    LuaPlus::LuaObject metatable;
    metatable.AssignNewTable(state, 0, 0);
    metatable.SetObject("__index", metatable);
    return metatable;
  }

  /**
   * Added in our engine implementation: see the header.
   */
  void SCR_ExpectExactArgs(
    LuaPlus::LuaState* const state,
    const int expectedArgs,
    const char* const helpText
  )
  {
    const int argumentCount = lua_gettop(state->m_state);
    if (argumentCount != expectedArgs) {
      LuaPlus::LuaState::Error(state, "%s\n  requires %d args, but got %d", helpText, expectedArgs, argumentCount);
    }
  }

  /**
   * Calls global `import(modulePath)` and returns its result, restoring the Lua stack top on the way out
   * (LuaAutoBlock).
   */
  LuaPlus::LuaObject SCR_Import(
    LuaPlus::LuaState* const state,
    const scfa::StrArg modulePath
  )
  {
    const LuaPlus::LuaAutoBlock autoBlock(state);
    try {
      lua_State* const lstate = state->m_state;
      lua_pushstring(lstate, "import");
      lua_gettable(lstate, LUA_GLOBALSINDEX);
      lua_pushstring(lstate, modulePath);
      lua_call(lstate, 1, 1);
      return LuaPlus::LuaObject(state, -1);
    } catch (const fa::runtime_error& error) {
      scfa::Warnf("Fault importing %s:\n%s", modulePath, error.what());
      return LuaPlus::LuaObject(state);
    }
  }

  LuaPlus::LuaObject SCR_ImportLuaModule(
    LuaPlus::LuaState* const state,
    const char* const modulePath
  )
  {
    // A failed import answers a nil object bound to `state`. An unbound object
    // would pass the callers' `IsNil()` guards, and the `GetByName` after them
    // then throws "m_state" (issue #379: a broken /lua/formations.lua ended the
    // game on the first formation drag).
    lua_State* const lstate = (state != nullptr) ? state->GetCState() : nullptr;
    if (!lstate) {
      return {};
    }
    if (!modulePath || !*modulePath) {
      return LuaPlus::LuaObject(state);
    }

    const int savedTop = lua_gettop(lstate);
    lua_getglobal(lstate, "import");
    if (!lua_isfunction(lstate, -1)) {
      lua_settop(lstate, savedTop);
      return LuaPlus::LuaObject(state);
    }

    lua_pushstring(lstate, modulePath);
    if (LuaCallProtected(lstate, 1, 1) != 0) {
      lua_settop(lstate, savedTop);
      return LuaPlus::LuaObject(state);
    }

    LuaPlus::LuaObject moduleObject{LuaPlus::LuaStackObject(state, -1)};
    lua_settop(lstate, savedTop);
    return moduleObject;
  }

  /**
   * Every engine call site this stands in for reads the field with LuaPlus::LuaObject::GetByName, behind an IsTable
   * check where the receiver could be anything else.
   */
  LuaPlus::LuaObject SCR_GetLuaTableField(
    LuaPlus::LuaState* const state,
    const LuaPlus::LuaObject& tableObj,
    const char* const fieldName
  )
  {
    // Same nil-not-unbound answer as SCR_ImportLuaModule, so `IsNil()`
    // guards on the result hold.
    if (!state) {
      return {};
    }
    if (!fieldName || !*fieldName || !tableObj.IsTable()) {
      return LuaPlus::LuaObject(state);
    }

    return tableObj.GetByName(fieldName);
  }

  LuaPlus::LuaObject SCR_GetLuaTableFieldOrThrow(
    const LuaPlus::LuaObject& tableObj,
    const char* const fieldName,
    const char* const missingTableMessage,
    const char* const missingFieldFormat
  )
  {
    if (tableObj.IsNil()) {
      throw std::runtime_error(missingTableMessage != nullptr ? missingTableMessage : "Lua table is unavailable.");
    }

    if (!tableObj.IsTable()) {
      throw std::runtime_error(
        scfa::STR_Printf(
          missingFieldFormat != nullptr ? missingFieldFormat : "Lua table field \"%s\" is unavailable.",
          fieldName != nullptr ? fieldName : ""
        )
          .c_str()
      );
    }

    LuaPlus::LuaState* const state = tableObj.GetActiveState();
    LuaPlus::LuaObject fieldObject = SCR_GetLuaTableField(state, tableObj, fieldName);
    if (fieldObject.IsNil()) {
      throw std::runtime_error(
        scfa::STR_Printf(
          missingFieldFormat != nullptr ? missingFieldFormat : "Lua table field \"%s\" is unavailable.",
          fieldName != nullptr ? fieldName : ""
        )
          .c_str()
      );
    }

    return fieldObject;
  }

  /**
   * Returns one Lua-quoted string literal with escaping for matching quote
   * char, backslash, tab/newline, and non-printable bytes.
   */
  fa::string SCR_QuoteLuaString(
    const scfa::StrArg text
  )
  {
    const char* const source = text != nullptr ? text : "";

    fa::string quoted{};
    const char quoteChar = std::strchr(source, '\'') != nullptr ? '"' : '\'';
    quoted.push_back(quoteChar);

    for (const char* cursor = source; *cursor != '\0'; ++cursor) {
      const char ch = *cursor;
      if (ch == quoteChar || ch == '\\') {
        quoted.push_back('\\');
        quoted.push_back(ch);
        continue;
      }

      if (ch == '\n') {
        quoted.append("\\n");
        continue;
      }

      if (ch == '\t') {
        quoted.append("\\t");
        continue;
      }

      const unsigned char u = static_cast<unsigned char>(ch);
      if (u < 32u || u > 126u) {
        quoted.append(scfa::STR_Printf("\\%03d", static_cast<int>(static_cast<signed char>(ch))).view());
        continue;
      }

      quoted.push_back(ch);
    }

    quoted.push_back(quoteChar);
    return quoted;
  }

  fa::string SCR_ToString(
    const LuaPlus::LuaObject& object
  )
  {
    scfa::MemBufferStream stream(256u);
    LuaPlus::LuaObject copy = object;
    (void)copy.ToByteStream(stream);

    const std::size_t serializedSize = stream.BytesWritten();
    if (serializedSize == 0u || stream.mWriteStart == nullptr) {
      return {};
    }

    return fa::string(stream.mWriteStart, serializedSize);
  }

  /**
   * Deep-copies one Lua object into `state`, recursively cloning tables and
   * cloning userdata with reflected move handlers when crossing root-state
   * boundaries.
   */
  namespace
  {
    /**
     * Added in our engine implementation: SCR_Copy's table case without a LuaObject per key and value. The entries are
     * visited in LuaTableIterator's order - the array part, then the hash nodes.
     */
    void CopyTableEntries(
      lua_State* const L,
      const Table* const source,
      const LuaPlus::TObject& target,
      LuaPlus::LuaState* const sourceState,
      LuaPlus::LuaState* const targetState
    )
    {
      // `holder` keeps a value copied through SCR_Copy alive until it is in the table.
      const auto copy = [&](const LuaPlus::TObject& value, LuaPlus::LuaObject& holder) {
        LuaPlus::TObject out = value; // a boolean or number is the same value in either universe
        if (value.tt == LUA_TSTRING) {
          const auto* const text = static_cast<const TString*>(value.value.p);
          TString* const interned = luaS_newlstr(L, text->str, text->len);
          out.tt = interned->tt;
          out.value.p = interned;
        } else if (value.tt != LUA_TBOOLEAN && value.tt != LUA_TNUMBER) {
          LuaPlus::LuaObject original{};
          original.AssignTObject(sourceState, const_cast<LuaPlus::TObject*>(&value));
          holder = SCR_Copy(original, targetState);
          out = holder.m_object;
        }
        return out;
      };
      const auto copyEntry = [&](const LuaPlus::TObject& key, const LuaPlus::TObject& value) {
        LuaPlus::LuaObject keyHolder{};
        LuaPlus::TObject keyCopy = copy(key, keyHolder);
        if (value.tt == LUA_TTABLE) {
          // lua_SessionSharedBlueprints: inside an SCR_CopySharedTablesScope a table reached twice is
          // copied once, as SCR_Copy's own table case does (keyed, as there, by lua_topointer's answer).
          const void* const sharedKey = static_cast<const void*>(value.value.p);
          if (tCopiedTables != nullptr) {
            if (const auto found = tCopiedTables->find(sharedKey); found != tCopiedTables->end()) {
              LuaPlus::TObject shared = found->second.m_object;
              luaV_settable(L, &target, &keyCopy, &shared);
              return;
            }
          }
          Table* const childTable = luaH_new(L, 0, luaO_log2(0u) + 1);
          LuaPlus::TObject child{};
          child.tt = childTable->tt;
          child.value.p = childTable;
          luaV_settable(L, &target, &keyCopy, &child);
          if (tCopiedTables != nullptr) {
            LuaPlus::LuaObject held{};
            held.AssignTObject(targetState, &child);
            tCopiedTables->emplace(sharedKey, held);
          }
          CopyTableEntries(L, static_cast<const Table*>(value.value.p), child, sourceState, targetState);
          return;
        }
        LuaPlus::LuaObject valueHolder{};
        LuaPlus::TObject valueCopy = copy(value, valueHolder);
        luaV_settable(L, &target, &keyCopy, &valueCopy);
      };

      for (int index = 0; index < source->sizearray; ++index) {
        if (source->array[index].tt != LUA_TNIL) {
          copyEntry(LuaPlus::TObject(index + 1), source->array[index]);
        }
      }
      for (int index = 0; index < (1 << source->lsizenode); ++index) {
        if (source->node[index].i_val.tt != LUA_TNIL) {
          copyEntry(source->node[index].Key(), source->node[index].i_val);
        }
      }
    }
  } // namespace

  SCR_CopySharedTablesScope::SCR_CopySharedTablesScope()
  {
    if (lua_SessionSharedBlueprints && tCopiedTables == nullptr) {
      tCopiedTables = new std::unordered_map<const void*, LuaPlus::LuaObject>();
      mActive = true;
    }
  }

  SCR_CopySharedTablesScope::~SCR_CopySharedTablesScope()
  {
    if (mActive) {
      delete tCopiedTables;
      tCopiedTables = nullptr;
    }
  }

  LuaPlus::LuaObject SCR_Copy(
    const LuaPlus::LuaObject& source,
    LuaPlus::LuaState* const state
  )
  {
    LuaPlus::LuaObject out{};
    if (source.m_state == nullptr) {
      return out;
    }

    switch (source.Type()) {
    case LUA_TNIL:
      out.AssignNil(state);
      return out;

    case LUA_TBOOLEAN:
      out.AssignBoolean(state, source.GetBoolean());
      return out;

    case LUA_TNUMBER:
      out.AssignNumber(state, source.GetNumber());
      return out;

    case LUA_TSTRING:
      if (source.m_state == state->m_rootState) {
        out = source;
      } else {
        out.AssignString(state, source.GetString());
      }
      return out;

    case LUA_TTABLE: {
      const void* sharedKey = nullptr;
      if (tCopiedTables != nullptr) {
        LuaPlus::LuaState* const sourceState = source.GetActiveState();
        lua_State* const rawSource = sourceState->GetCState();
        const int savedTop = lua_gettop(rawSource);
        source.PushStack(sourceState);
        sharedKey = lua_topointer(rawSource, -1);
        lua_settop(rawSource, savedTop);
        const auto found = tCopiedTables->find(sharedKey);
        if (found != tCopiedTables->end()) {
          return found->second;
        }
      }
      out.AssignNewTable(state, 0, 0);
      if (sharedKey != nullptr) {
        tCopiedTables->emplace(sharedKey, out);
      }
      // Added in our engine implementation (sim_BlueprintCopyDirect): across universes - the
      // rules' blueprints into a session or sim state - the entries are copied directly
      // (CopyTableEntries), which builds the same tables.
      if (sim_BlueprintCopyDirect && source.m_state != state->m_rootState) {
        CopyTableEntries(
          out.GetActiveCState(), static_cast<const Table*>(source.m_object.value.p), out.m_object, source.m_state, state
        );
        return out;
      }
      LuaPlus::LuaObject mutableSource(source);
      for (LuaPlus::LuaTableIterator iter(mutableSource, 1); !iter.m_isDone; iter.Next()) {
        const LuaPlus::LuaObject keyCopy = SCR_Copy(iter.GetKey(), state);
        const LuaPlus::LuaObject valueCopy = SCR_Copy(iter.GetValue(), state);
        out.SetObject(keyCopy, valueCopy);
      }
      return out;
    }

    case LUA_TUSERDATA:
      if (source.m_state == state->m_rootState) {
        out = source;
        return out;
      }

      {
        // The reference lives in the userdata HEADER, not in its payload:
        // `Udata::len` carries the `scfa::RType*` and the value itself starts
        // one header further on. Reading `*(scfa::RRef*)lua_touserdata(...)`
        // instead took the first eight payload bytes as if they were a
        // reference, so this clone copied from a bogus address through
        // whatever type those bytes happened to spell.
        const scfa::RRef userDataRef = source.GetUserData();

        if (userDataRef.mType->movRefFunc_ == nullptr) {
          scfa::Die("Cannot copy %s userdata.", userDataRef.mType->GetName());
        }

        (void)out.AssignNewUserData(state, userDataRef);
      }
      return out;

    default:
      if (source.m_state != state->m_rootState) {
        scfa::Die("Can't pass lua objects of type %s from one state to another.", source.TypeName());
      }

      out = source;
      return out;
    }
  }

  /**
   * Recursively merges one reflected source object/reference into an existing Lua object, handling primitive upcasts,
   * pointers, indexed ranges, and named reflected fields.
   */
  void SCR_RObjectToLuaMerge(
    const scfa::RRef& source,
    LuaPlus::LuaObject& destination
  )
  {
    LuaPlus::LuaState* const state = destination.GetActiveState();
    if (state == nullptr || source.mType == nullptr) {
      return;
    }

    if (const float* const value = TryUpcastFloatScalar(source); value != nullptr) {
      destination.AssignNumber(state, *value);
      return;
    }

    if (const int* const value = TryUpcastIntScalar(source); value != nullptr) {
      destination.AssignNumber(state, static_cast<double>(*value));
      return;
    }

    if (const unsigned int* const value = TryUpcastUnsignedIntScalar(source); value != nullptr) {
      destination.AssignNumber(state, static_cast<double>(*value));
      return;
    }

    if (const char* const value = TryUpcastCharScalar(source); value != nullptr) {
      destination.AssignNumber(state, static_cast<double>(*value));
      return;
    }

    if (const unsigned char* const value = TryUpcastUnsignedCharScalar(source); value != nullptr) {
      destination.AssignNumber(state, static_cast<double>(*value));
      return;
    }

    if (const bool* const value = TryUpcastBoolScalar(source); value != nullptr) {
      destination.AssignBoolean(state, *value);
      return;
    }

    if (source.mType->IsPointer() != nullptr) {
      if (source.GetCount() > 0u) {
        SCR_RObjectToLuaMerge(source[0], destination);
      } else {
        destination.AssignNil(state);
      }
      return;
    }

    if (source.mType->IsIndexed() != nullptr) {
      const int count = static_cast<int>(source.GetCount());
      if (!destination.IsTable()) {
        destination.AssignNewTable(state, count, 0u);
      }

      const int existingCount = destination.GetN();
      for (int index = 1; index <= count; ++index) {
        LuaPlus::LuaObject elementObject = destination[index];
        SCR_RObjectToLuaMerge(source[static_cast<unsigned int>(index - 1)], elementObject);
        destination.SetObject(index, elementObject);
      }

      if (existingCount > count) {
        LuaPlus::LuaObject nilObject = MakeNilObject(state);
        for (int index = count + 1; index <= existingCount; ++index) {
          destination.SetObject(index, nilObject);
        }
      }
      return;
    }

    const int fieldCount = source.GetNumFields();
    if (fieldCount > 0) {
      if (!destination.IsTable()) {
        destination.AssignNewTable(state, 0, static_cast<unsigned int>(fieldCount));
      }

      for (int fieldIndex = 0; fieldIndex < fieldCount; ++fieldIndex) {
        const char* const fieldName = source.GetFieldName(fieldIndex);
        if (fieldName == nullptr || *fieldName == '\0') {
          continue;
        }

        LuaPlus::LuaObject fieldObject = destination[fieldName];
        SCR_RObjectToLuaMerge(source.GetField(fieldIndex), fieldObject);
        destination.SetObject(fieldName, fieldObject);
      }
      return;
    }

    const fa::string lexicalValue = source.GetLexical();
    destination.AssignString(state, lexicalValue.c_str());
  }

  /**
   * Parses one enum lexical token into the destination reflected reference. When parsing fails, builds a full "Valid
   * Options" list from the enum descriptor and raises a Lua error.
   */
  void SCR_GetEnum(
    LuaPlus::LuaState* const state,
    const scfa::StrArg enumString,
    scfa::RRef& ref
  )
  {
    const char* const lexicalValue = enumString != nullptr ? enumString : "";
    if (ref.SetLexical(lexicalValue)) {
      return;
    }

    fa::string validOptions{};
    if (const scfa::REnumType* const enumType = ref.mType != nullptr ? ref.mType->IsEnumType() : nullptr; enumType) {
      const fa::vector<scfa::REnumType::ROptionValue>& options = enumType->GetEnumOptions();
      for (const scfa::REnumType::ROptionValue* it = options.begin(); it != options.end(); ++it) {
        validOptions.append(scfa::STR_Printf("   %s\n", it->mName != nullptr ? it->mName : "").view());
      }
    }

    const fa::string errorMessage =
      scfa::STR_Printf("Invalid enum value %s\nValid Options are:\n%s", lexicalValue, validOptions.c_str());
    LuaPlus::LuaState::Error(state, "%s", errorMessage.c_str());
  }

  /**
   * Loads and executes one Lua chunk from `scriptText`, warns on compile/runtime
   * failures, and restores the caller's original Lua stack top.
   */
  bool SCR_LuaDoString(
    const char* const scriptText,
    LuaPlus::LuaState* const state
  )
  {
    if (!scriptText || !state || !state->m_state) {
      return false;
    }

    lua_State* const rawState = state->m_state;
    const int savedTop = lua_gettop(rawState);
    const int loadStatus = luaL_loadbuffer(rawState, scriptText, std::strlen(scriptText), scriptText);
    const int runStatus = (loadStatus == 0) ? LuaCallProtected(rawState, 0, LUA_MULTRET) : 0;

    if (loadStatus != 0 || runStatus != 0) {
      LuaPlus::LuaStackObject errorObject{};
      errorObject.m_state = state;
      errorObject.m_stackIndex = -1;

      const char* errorText = lua_tostring(rawState, -1);
      if (errorText == nullptr) {
        LuaPlus::LuaStackObject::TypeError(&errorObject, "string");
        errorText = lua_tostring(rawState, -1);
      }

      scfa::Warnf("Fault running lua command: %s", errorText != nullptr ? errorText : "<unknown>");
      lua_settop(rawState, savedTop);
      return false;
    }

    lua_settop(rawState, savedTop);
    return true;
  }

  /**
   * Memory-maps `filename` via DISK_MemoryMapFile, builds an `@filename` chunk label, lua_loads the buffer through the
   * single-shot file loader, optionally sets a caller fenv, runs the chunk.
   */
  bool SCR_LuaDoFile(
    LuaPlus::LuaState* const state,
    const char* const filename,
    LuaPlus::LuaObject* const env
  )
  {
    if (state == nullptr || state->m_state == nullptr || filename == nullptr) {
      return false;
    }

    lua_State* const rawState = state->m_state;
    const int savedTop = lua_gettop(rawState);

    // Map the script source into memory.
    scfa::MemBuffer<const char> mappedFile = moho::DISK_MemoryMapFile(filename);
    if (mappedFile.mBegin == nullptr) {
      scfa::Warnf("Can\'t read lua file \"%s\"", filename);
      lua_settop(rawState, savedTop);
      return false;
    }

    // Drive lua_load with the single-shot file loader.
    LuaFileLoaderDat loaderData{};
    loaderData.buf = mappedFile;
    loaderData.done = false;

    const fa::string chunkName = scfa::STR_Printf("@%s", filename);
    const int loadStatus = lua_load(rawState, func_LuaFileLoader, &loaderData, chunkName.c_str());

    if (loadStatus != 0) {
      LuaPlus::LuaStackObject errorObject{};
      errorObject.m_state = state;
      errorObject.m_stackIndex = -1;

      const char* errorText = lua_tostring(rawState, -1);
      if (errorText == nullptr) {
        LuaPlus::LuaStackObject::TypeError(&errorObject, "string");
      }

      scfa::Warnf("Opening \"%s\" failed: %s", filename, errorText);
      lua_settop(rawState, savedTop);
      return false;
    }

    if (env != nullptr) {
      env->PushStack(state);
      lua_setfenv(rawState, -2);
    }

    // `lua_call` is this fork's protected call and returns the status directly
    // (see LuaPrimitives.h). Reaching for the prebuilt lua_pcall instead put a
    // stock-layout walker over our lua_State and, because that one protects
    // with setjmp, let the C++ error unwind straight past here.
    if (LuaCallProtected(rawState, 0, 0) != 0) {
      LuaPlus::LuaStackObject errorStackObject{};
      errorStackObject.m_state = state;
      errorStackObject.m_stackIndex = -1;
      const char* const errorText = errorStackObject.GetString();
      scfa::Warnf("Calling \"%s\" failed: %s", filename, errorText);
      lua_settop(rawState, savedTop);
      return false;
    }

    lua_settop(rawState, savedTop);
    return true;
  }

  /**
   * Executes one script path through `func_LuaDoScript`, restores the Lua
   * stack top on both success/failure paths, and reports caught exceptions.
   */
  bool SCR_LuaDoScript(
    LuaPlus::LuaState* const state,
    const scfa::StrArg scriptPath,
    LuaPlus::LuaObject* const outEnvironment
  )
  {
    if (state == nullptr || state->m_state == nullptr) {
      return false;
    }

    const char* const filePath = scriptPath != nullptr ? scriptPath : "";
    lua_State* const rawState = state->m_state;
    const int savedTop = lua_gettop(rawState);

    try {
      func_LuaDoScript(state, filePath, outEnvironment);
    } catch (const std::exception& exception) {
      scfa::Warnf("Fault in file %s : %s", filePath, exception.what() != nullptr ? exception.what() : "");
      lua_settop(rawState, savedTop);
      return false;
    } catch (...) {
      scfa::Warnf("Fault in file %s : %s", filePath, "<unknown>");
      lua_settop(rawState, savedTop);
      return false;
    }

    lua_settop(rawState, savedTop);
    return true;
  }

  /**
   * Concatenates mapped script files, compiles the merged chunk, optionally
   * applies one environment table, then executes the loaded chunk.
   */
  void SCR_LuaDoFileConcat(
    LuaPlus::LuaState* const state,
    LuaPlus::LuaObject* const outEnvironment,
    fa::vector<fa::string> files
  )
  {
    if (files.empty()) {
      scfa::Warnf("SCR_LuaDoFileConcat: No files supplied.");
      return;
    }

    LuaConcatLoadData loadData{};
    loadData.files = &files;
    loadData.nextFileIndex = 0;
    loadData.pendingTrailingNewline = false;

    const fa::string chunkName = scfa::STR_Printf("@%s", files.front().c_str());
    int loadStatus = 0;
    if (SCR_ScriptChunkCacheActive()) {
      // Added in our engine implementation (res_ScriptChunkCache): the text lua_load would
      // stream, then its function from the script cache when that holds the same text.
      std::string source;
      std::size_t blockSize = 0;
      while (const char* const block = ReadLoadConcatChunk(&loadData, &blockSize)) {
        source.append(block, blockSize);
      }
      loadStatus = SCR_LoadScriptChunk(state->m_state, source, chunkName.c_str());
    } else {
      loadStatus = lua_load(state->m_state, func_LoadConcat, &loadData, chunkName.c_str());
    }
    if (loadStatus != 0) {
      LuaPlus::LuaStackObject errorObject{};
      errorObject.m_state = state;
      errorObject.m_stackIndex = -1;

      const char* const errorText = lua_tostring(state->m_state, -1);
      if (errorText == nullptr) {
        LuaPlus::LuaStackObject::TypeError(&errorObject, "string");
      }

      scfa::Warnf("SCR_LuaDoFileConcat: Opening \"%s\" failed: %s", files.front().c_str(), errorText);
      return;
    }

    if (outEnvironment != nullptr) {
      outEnvironment->PushStack(state);
      lua_setfenv(state->m_state, -2);
    }

    // Swallowing the error leaves the module's environment holding only what
    // import() seeded it with, and every later lookup into that module quietly
    // takes a fallback path instead.
    LuaCallUnprotected(state->m_state, 0, 0);
  }

  /**
   * Resolves a base script path, appends legacy hook directories and active-mod
   * hook overlays, then executes the concatenated file chain.
   */
  void func_LuaDoScript(
    LuaPlus::LuaState* const state,
    const char* const scriptPath,
    LuaPlus::LuaObject* const outEnvironment
  )
  {
    if (state == nullptr || scriptPath == nullptr || *scriptPath == '\0') {
      return;
    }

    fa::string resolvedPath{};
    if (!ResolveMountedScriptPath(scriptPath, resolvedPath) || resolvedPath.empty()) {
      const fa::string errorText = scfa::STR_Printf("Could not find file %s", scriptPath);
      LuaPlus::LuaState::Error(state, "%s", errorText.c_str());
    }

    fa::vector<fa::string> files{};
    files.push_back(resolvedPath);

    for (const fa::string& hookDirectory : gScriptHookDirectories) {
      const fa::string candidatePath = BuildHookCandidatePath(hookDirectory.c_str(), "", scriptPath);
      TryAppendHookScriptPath(
        files, scriptPath, candidatePath, HookFileMightExist(hookDirectory.c_str(), "", scriptPath)
      );
    }

    CollectActiveModHookScripts(state, scriptPath, files);
    SCR_LuaDoFileConcat(state, outEnvironment, files);
  }

  /**
   * Registers one hook directory prefix used during `doscript` hook lookup.
   */
  void SCR_AddHookDirectory(
    const char* const hookDirectory
  )
  {
    gScriptHookDirectories.push_back(fa::string(hookDirectory != nullptr ? hookDirectory : ""));
  }

  void SCR_SetHookDirectories(
    const fa::vector<fa::string>& hookDirectories
  )
  {
    gScriptHookDirectories = hookDirectories;
  }

  /**
   * Recursively applies Lua values into one reflected destination object using
   * lexical conversion, indexed recursion, enum-flag parsing, and field walks.
   */
  bool SCR_LuaBuildObject(
    LuaPlus::LuaObject valueObject,
    const scfa::RRef& destination,
    const bool ignoreMissingFields
  )
  {
    if (TrySetFloatDirectly(valueObject, destination)) {
      return true;
    }
    std::string lexicalValue;
    if (LuaObjectTryToString(valueObject, lexicalValue)) {
      if (destination.mType->SetLexical(destination, lexicalValue.c_str())) {
        return true;
      }

      scfa::Warnf(
        "Invalid value for %s at %p: %s %s",
        ReflectedTypeNameOrNull(destination.mType),
        destination.mObj,
        LuaObjectTypeName(valueObject),
        lexicalValue.c_str()
      );
      return false;
    }

    if (valueObject.IsBoolean()) {
      const char* const booleanValue = valueObject.GetBoolean() ? "1" : "0";
      if (destination.mType->SetLexical(destination, booleanValue)) {
        return true;
      }

      scfa::Warnf(
        "Invalid value for %s at %p: %s %s",
        ReflectedTypeNameOrNull(destination.mType),
        destination.mObj,
        LuaObjectTypeName(valueObject),
        booleanValue
      );
      return false;
    }

    if (!valueObject.IsTable()) {
      scfa::Warnf(
        "Invalid type for %s at %p: %s",
        ReflectedTypeNameOrNull(destination.mType),
        destination.mObj,
        LuaObjectTypeName(valueObject)
      );
      return false;
    }

    if (destination.mType->IsEnumType()) {
      return ParseEnumFlagTable(valueObject, destination);
    }

    const scfa::RIndexed* const indexedType = destination.mType->IsIndexed();
    if (indexedType) {
      const int count = valueObject.GetN();
      if (static_cast<int>(indexedType->GetCount(destination.mObj)) != count) {
        indexedType->SetCount(destination.mObj, count);
      }

      bool recovered = true;
      for (int index = 0; index < count; ++index) {
        scfa::RRef elementDestination = indexedType->SubscriptIndex(destination.mObj, index);
        LuaPlus::LuaObject elementValue = valueObject[index + 1];
        if (!SCR_LuaBuildObject(elementValue, elementDestination, true)) {
          recovered = false;
        }
      }
      return recovered;
    }

    bool recovered = true;
    (void)valueObject.GetActiveState();
    LuaPlus::LuaTableIterator iter(&valueObject, 1);
    while (!iter.m_isDone) {
      LuaPlus::LuaObject keyObject(iter.GetKey());
      std::string keyName;
      if (!LuaObjectTryToString(keyObject, keyName)) {
        scfa::Warnf(
          "Bad key initializing %s at %p, expected string but got %s",
          ReflectedTypeNameOrNull(destination.mType),
          destination.mObj,
          LuaObjectTypeName(keyObject)
        );
        recovered = false;
      } else {
        const scfa::RField* const field = destination.mType->GetFieldNamed(keyName.c_str());
        if (field) {
          scfa::RRef fieldDestination{
            static_cast<std::uint8_t*>(destination.mObj) + field->mOffset,
            field->mType,
          };

          LuaPlus::LuaObject fieldValue(iter.GetValue());
          // Added in our engine implementation: a plain value (sim_BlueprintFieldShortcuts) or a
          // table (sim_BlueprintTableShortcuts) is set without the field's log context, whose
          // formatted text cost a third of blueprint loading; one that fails is set again inside
          // the context, so its warnings read as before.
          const bool quietlySet = fieldValue.IsTable()
            ? sim_BlueprintTableShortcuts && TryBuildQuietly(fieldValue, fieldDestination)
            : sim_BlueprintFieldShortcuts && TrySetPlainValue(fieldValue, fieldDestination);
          if (!quietlySet) {
            const fa::string fieldContext = scfa::STR_Printf(
              "Initializing field %s of %s at %p", keyName.c_str(), destination.GetName(), destination.mObj
            );
            scfa::ScopedLogContext scope(fieldContext);

            if (!SCR_LuaBuildObject(fieldValue, fieldDestination, true)) {
              recovered = false;
            }
          }
        } else if (!ignoreMissingFields) {
          scfa::Warnf("No such field %s in %s at %p", keyName.c_str(), destination.GetName(), destination.mObj);
          recovered = false;
        }
      }

      iter.Next();
    }

    return recovered;
  }

  CScrLuaObjectFactory::CScrLuaObjectFactory()
    : mFactoryObjectIndex(++sNumIds)
  {}

  CScrLuaObjectFactory::CScrLuaObjectFactory(
    const CScrLuaObjectFactory& other
  )
    : mFactoryObjectIndex(other.mFactoryObjectIndex)
  {}

  CScrLuaObjectFactory& CScrLuaObjectFactory::operator=(
    const CScrLuaObjectFactory& other
  )
  {
    mFactoryObjectIndex = other.mFactoryObjectIndex;
    return *this;
  }

  CScrLuaObjectFactory::CScrLuaObjectFactory(
    const int32_t factoryObjectIndex
  )
    : mFactoryObjectIndex(factoryObjectIndex)
  {}

  int32_t CScrLuaObjectFactory::AllocateFactoryObjectIndex()
  {
    return ++sNumIds;
  }

  /**
   * Added in our engine implementation: see CScrLuaObjectFactory::Get.
   */
  bool lua_FastFactoryLookup = true;
  TConVar<bool> gTConVar_lua_FastFactoryLookup(
    "lua_FastFactoryLookup",
    "An engine object's shared Lua table (a category's or vector's metatable) is read from __factory_objects with "
    "two raw table reads when it is there, instead of building the lookup through Lua references (same table).",
    &lua_FastFactoryLookup
  );

  /**
   * Looks up `__factory_objects`, lazily creates the table when missing, and
   * memoizes one object per factory index via `Create(state)`.
   */
  LuaPlus::LuaObject CScrLuaObjectFactory::Get(
    LuaPlus::LuaState* const state
  )
  {
    // Added in our engine implementation (lua_FastFactoryLookup): the object already made, read raw. Both reads below
    // are raw when the key is present, so this returns the same table; anything else takes the full path.
    if (lua_FastFactoryLookup && state != nullptr) {
      const LuaPlus::TObject* const slot = state->RawGlobalIndexSlot(kFactoryObjectsGlobalName, mFactoryObjectIndex);
      if (slot != nullptr) {
        return LuaPlus::LuaObject(state, const_cast<LuaPlus::TObject*>(slot));
      }
    }

    LuaPlus::LuaObject factoryObjects;
    factoryObjects = state->GetGlobal(kFactoryObjectsGlobalName);
    if (factoryObjects.IsNil()) {
      factoryObjects.AssignNewTable(state, 0, 0);
      LuaPlus::LuaObject globals = state->GetGlobals();
      globals.SetObject(kFactoryObjectsGlobalName, factoryObjects);
    }

    LuaPlus::LuaObject value = factoryObjects.GetByIndex(mFactoryObjectIndex);
    if (value.IsNil()) {
      value = Create(state);
      factoryObjects.SetObject(mFactoryObjectIndex, value);
    }

    return value;
  }

  /**
   * Added in our engine implementation, see the declaration.
   */
  std::size_t CScrLuaObjectFactory::RebindLoadedFactoryObjects(
    LuaPlus::LuaState* const state
  )
  {
    if (state == nullptr) {
      return 0;
    }
    const LuaPlus::LuaObject loaded = state->GetGlobal(kFactoryObjectsGlobalName);
    if (!loaded.IsTable()) {
      return 0;
    }

    struct Slot
    {
      std::int32_t index;
      LuaPlus::LuaObject table;
    };
    std::vector<Slot> slots;
    bool differs = false;
    for (const char* const setName : {"Core", "Sim"}) {
      CScrLuaInitFormSet* const set = SCR_FindLuaInitFormSet(setName);
      if (set == nullptr) {
        continue;
      }
      for (CScrLuaInitForm* form = set->mForms; form != nullptr; form = form->mNextInSet) {
        const auto* const binder = dynamic_cast<const CScrLuaClassBinder*>(form);
        if (binder == nullptr || binder->mClassFactory == nullptr || binder->GetName() == nullptr) {
          continue;
        }
        // The dotted name, as CScrLuaClassBinder::Run walks it.
        LuaPlus::LuaObject table = state->GetGlobals();
        const char* segment = binder->GetName();
        for (const char* dot = std::strchr(segment, '.'); table.IsTable(); dot = std::strchr(segment, '.')) {
          if (dot == nullptr) {
            table = table.GetByName(segment);
            break;
          }
          table = table.GetByName(std::string(segment, static_cast<std::size_t>(dot - segment)).c_str());
          segment = dot + 1;
        }
        if (!table.IsTable()) {
          continue;
        }
        const std::int32_t index = binder->mClassFactory->mFactoryObjectIndex;
        if (!(loaded.GetByIndex(index) == table)) {
          differs = true;
        }
        slots.push_back(Slot{index, table});
      }
    }
    if (!differs) {
      return 0;
    }

    LuaPlus::LuaObject rebuilt;
    rebuilt.AssignNewTable(state, 0, 0);
    for (const Slot& slot : slots) {
      rebuilt.SetObject(slot.index, slot.table);
    }
    LuaPlus::LuaObject globals = state->GetGlobals();
    globals.SetObject(kFactoryObjectsGlobalName, rebuilt);
    return slots.size();
  }

  CScrLuaMetatableFactory<CScriptObject*>& CScrLuaMetatableFactory<CScriptObject*>::Instance()
  {
    return sInstance;
  }

  LuaPlus::LuaObject CScrLuaMetatableFactory<CScriptObject*>::Create(
    LuaPlus::LuaState* const state
  )
  {
    return SCR_CreateSimpleMetatable(state);
  }

  CScrLuaMetatableFactory<CScriptObject*>::CScrLuaMetatableFactory()
    : CScrLuaObjectFactory()
  {}
} // namespace moho
