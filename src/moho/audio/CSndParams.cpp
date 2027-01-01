// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/lua/ScrLuaUserData.h"
#include "moho/audio/CSndParams.h"
#include "moho/lua/CScrLuaInitForm.h"

#include <cstdint>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <string>
#include <typeinfo>
#include "legacy/containers/Map.h"
#include <vector>

#include "scfa/core/algorithms/MD5.h"
#include "scfa/core/containers/ReadArchive.h"
#include "scfa/core/containers/WriteArchive.h"
#include "scfa/core/reflection/BadRefCast.h"
#include "scfa/core/reflection/Reflection.h"
#include "scfa/core/utils/Global.h"
#include "scfa/core/utils/Logging.h"
#include "legacy/containers/List.h"
#include "lua/LuaObject.h"
#include "moho/audio/HSound.h"
#include "moho/audio/SParamKey.h"
#include "moho/lua/CScrLuaClassBinder.h"
#include "moho/lua/CScrLuaBinder.h"
#include "moho/lua/CScrLuaObjectFactory.h"

#include "scfa/core/reflection/StaticInitPhase.h"

namespace
{
  constexpr std::uint32_t kResolvePolicyUnresolved = 0u;
  constexpr std::uint32_t kSndParamsHashSalt = 0x7BEF2693u;

  /**
   * The shipped subsystem guards all seven globals with the single
   * `boost::mutex` below, which every one of the eight accessors takes --
   * including this file's `RegisterSndParamsInstance` and CSndVar.cpp's three
   * lanes.
   */
  std::recursive_mutex gSndParamsRegistryMutex;

  /**
   * `allocator<_Node>::allocate`, self-linked by the constructor
   * group. Reached only by `RegisterSndParamsInstance`.
   */
  fa::list<moho::CSndParams*> gSndParamsRegistry;

  /**
   * Keyed on the salted parameter hash, and a multimap: the shipped insert
   * descends `key < node->key ? left: right` with no equivalence probe at all
   * before linking, which is `insert_equal`. Key, the descriptor
   * pointer.
   */
  fa::multimap<std::uint32_t, moho::CSndParams*> gSndParamsHashCache;

  /**
   * The cache is an RB-tree keyed on the descriptor pointer.
   */
  using SharedAmbientLoopMap = fa::map<moho::CSndParams*, moho::HSndEntityLoop*>;

  /**
   * group through `boost::mutex::mutex`, which sets `m_critical_section = true` and
   * stores a fresh CRITICAL_SECTION, so `do_lock` takes the `EnterCriticalSection`
   * branch.
   *
   * Only the CRITICAL_SECTION backing makes that legal, which is why this tree
   * models the two registry lanes with `std::recursive_mutex` instead. Folding the
   * three locks back into this one is a lock-topology change that wants its own
   * pass. With the two registry lanes on their own lock, this one has one section
   * and it never re-enters, so a plain mutex is enough here.
   */
  std::mutex gSharedAmbientLoopMutex;

  /**
   * `allocator<_Node>::allocate`, initialised by the constructor
   * group. Reached by `GetOrCreateSharedAmbientLoop`.
   */
  SharedAmbientLoopMap gSharedAmbientLoopsByParams{};

  moho::HSndEntityLoop gDefaultSharedAmbientLoop;

  struct CSndParamsTemp
  {
    fa::string mCue1;
    fa::string mBank;
    fa::string mLodCutoff;
    fa::string mCue2;
  };

  /**
   * Registers one `CSndParams` instance into the process-global parameter
   * registry lane guarded by the sound-parameter mutex.
   */
  void RegisterSndParamsInstance(
    moho::CSndParams* const params
  )
  {
    if (params == nullptr) {
      return;
    }

    std::lock_guard<std::recursive_mutex> lock(gSndParamsRegistryMutex);
    gSndParamsRegistry.push_back(params);
  }

  constexpr const char* kSoundHelpText = "Sound( {cue,bank,cutoff} ) - Make a sound parameters object";
  constexpr const char* kRpcSoundHelpText = "RPCSound( {cue,bank,cutoff} ) - Make a sound parameters object";
  constexpr const char* kGetCueBankHelpText = "cue,bank = GetCueBank(params)";

  [[nodiscard]] fa::string SndVarNameOrEmpty(
    const moho::CSndVar* const value
  )
  {
    return value != nullptr ? value->mName : fa::string("");
  }

  [[nodiscard]] std::uint32_t HashStringWithSalt(
    const fa::string& value,
    const std::uint32_t salt
  )
  {
    const std::string hashInput(value.c_str(), value.size());
    return scfa::Hash(hashInput, salt);
  }

  [[nodiscard]] std::uint32_t HashSParamKey(
    const moho::SParamKey& key
  )
  {
    std::uint32_t hash = HashStringWithSalt(key.mCueName, kSndParamsHashSalt);
    hash = HashStringWithSalt(key.mBankName, hash);
    hash = HashStringWithSalt(key.mLodCutoffVariableName, hash);
    hash = HashStringWithSalt(key.mRpcLoopVariableName, hash);
    return hash;
  }

  /**
   * Copies one live `CSndParams` descriptor into its serializable `SParamKey`
   * key representation.
   */
  [[nodiscard]] moho::SParamKey BuildSParamKeyFromParams(
    const moho::CSndParams& params
  )
  {
    moho::SParamKey key{};
    key.mCueName = params.mCue;
    key.mBankName = params.mBank;
    key.mLodCutoffVariableName = SndVarNameOrEmpty(params.mLodCutoff);
    key.mRpcLoopVariableName = SndVarNameOrEmpty(params.mRpcLoopVariable);
    return key;
  }

  /**
   * Returns true when two sound-parameter keys match across all four string
   * lanes (`Cue`, `Bank`, `LodCutoff`, `RPC loop var`).
   */
  [[nodiscard]] bool SParamKeyMatches(
    const moho::SParamKey& lhs,
    const moho::SParamKey& rhs
  )
  {
    return lhs.mCueName == rhs.mCueName && lhs.mBankName == rhs.mBankName &&
      lhs.mLodCutoffVariableName == rhs.mLodCutoffVariableName && lhs.mRpcLoopVariableName == rhs.mRpcLoopVariableName;
  }

  /**
   * Releases all four temporary string lanes used during Lua sound-parameter
   * parsing and restores empty SSO state.
   */
  void ResetSndParamsTemp(
    CSndParamsTemp& temp
  )
  {
    temp.mCue2.tidy(true, 0U);
    temp.mLodCutoff.tidy(true, 0U);
    temp.mBank.tidy(true, 0U);
    temp.mCue1.tidy(true, 0U);
  }

  [[nodiscard]] moho::CSndParams* FindCachedSndParamsByHashLocked(
    const moho::SParamKey& key,
    const std::uint32_t hash
  )
  {
    const auto [first, last] = gSndParamsHashCache.equal_range(hash);
    for (auto it = first; it != last; ++it) {
      moho::CSndParams* const params = it->second;
      if (params == nullptr) {
        continue;
      }

      const moho::SParamKey cachedKey = BuildSParamKeyFromParams(*params);
      if (SParamKeyMatches(cachedKey, key)) {
        return params;
      }
    }

    return nullptr;
  }

  /**
   * Inserts one `(hash -> CSndParams*)` cache association into the global
   * sound-parameter lookup lane.
   */
  void InsertSndParamsCacheEntryLocked(
    const std::uint32_t hash,
    moho::CSndParams* const params
  )
  {
    (void)gSndParamsHashCache.insert({hash, params});
  }

  /**
   * Looks up one `CSndParams` by hashed `SParamKey` and creates/registers a new
   * descriptor when no matching key is cached.
   */
  [[nodiscard]] moho::CSndParams* FindOrCreateSndParamsByKey(
    const moho::SParamKey& key
  )
  {
    std::lock_guard<std::recursive_mutex> lock(gSndParamsRegistryMutex);

    const std::uint32_t hash = HashSParamKey(key);
    if (moho::CSndParams* const cached = FindCachedSndParamsByHashLocked(key, hash); cached != nullptr) {
      return cached;
    }

    moho::CSndVar* const lodCutoffVar = moho::SND_FindOrCreateVariable(key.mLodCutoffVariableName);
    moho::CSndVar* const rpcLoopVar = moho::SND_FindOrCreateVariable(key.mRpcLoopVariableName);
    const std::weak_ptr<moho::AudioEngine> weakEngine{};
    moho::CSndParams* const created =
      new moho::CSndParams(key.mBankName, key.mCueName, lodCutoffVar, rpcLoopVar, weakEngine);
    InsertSndParamsCacheEntryLocked(hash, created);
    return created;
  }

  [[nodiscard]] LuaPlus::LuaState* ResolveBindingState(
    lua_State* const luaContext
  ) noexcept
  {
    return luaContext != nullptr ? luaContext->stateUserData : nullptr;
  }

  /**
   * Returns one cached ambient-loop handle for the provided `CSndParams`
   * descriptor, creating and caching a new handle on first use.
   */
  [[nodiscard]] moho::HSndEntityLoop* GetOrCreateSharedAmbientLoop(
    moho::CSndParams* const params
  )
  {
    if (params == nullptr) {
      return &gDefaultSharedAmbientLoop;
    }

    std::lock_guard<std::mutex> lock(gSharedAmbientLoopMutex);

    const auto existing = gSharedAmbientLoopsByParams.find(params);
    if (existing != gSharedAmbientLoopsByParams.end()) {
      return existing->second;
    }

    // `operator new`, then the three fields in order: no list
    // head, index -1, and the descriptor that keyed the entry.
    auto* const loop = new moho::HSndEntityLoop(params);
    (void)gSharedAmbientLoopsByParams.insert({params, loop});
    return loop;
  }

  [[nodiscard]] fa::string ReadRequiredTableStringField(
    LuaPlus::LuaState* const state,
    const int tableIndex,
    const char* const fieldName
  )
  {
    lua_State* const rawState = state->m_state;
    const int savedTop = lua_gettop(rawState);
    lua_pushstring(rawState, fieldName);
    lua_gettable(rawState, tableIndex);
    LuaPlus::LuaStackObject fieldObject(state, lua_gettop(rawState));
    const char* const fieldValue = lua_tostring(rawState, fieldObject.m_stackIndex);
    if (fieldValue == nullptr) {
      LuaPlus::LuaStackObject::TypeError(&fieldObject, "string");
    }

    const fa::string out = fieldValue != nullptr ? fa::string(fieldValue) : fa::string("");
    lua_settop(rawState, savedTop);
    return out;
  }

  [[nodiscard]] fa::string ReadOptionalTableStringField(
    LuaPlus::LuaState* const state,
    const int tableIndex,
    const char* const fieldName
  )
  {
    lua_State* const rawState = state->m_state;
    const int savedTop = lua_gettop(rawState);
    lua_pushstring(rawState, fieldName);
    lua_gettable(rawState, tableIndex);
    LuaPlus::LuaStackObject fieldObject(state, lua_gettop(rawState));

    LuaPlus::LuaObject fieldValueObject(fieldObject);
    if (fieldValueObject.IsNil()) {
      lua_settop(rawState, savedTop);
      return fa::string("");
    }

    const char* const fieldValue = lua_tostring(rawState, fieldObject.m_stackIndex);
    if (fieldValue == nullptr) {
      LuaPlus::LuaStackObject::TypeError(&fieldObject, "string");
    }

    const fa::string out = fieldValue != nullptr ? fa::string(fieldValue) : fa::string("");
    lua_settop(rawState, savedTop);
    return out;
  }

  /**
   * Parses one Lua `{Cue,Bank,LodCutoff}` table into `SParamKey`, optionally
   * mirrors `Cue` into RPC loop variable lane, then resolves cached params.
   */
  [[nodiscard]] moho::CSndParams* BuildSndParamsFromLuaTable(
    LuaPlus::LuaStackObject& tableObject,
    const bool hasRpcLoopVar
  )
  {
    CSndParamsTemp temp{};
    temp.mCue1 = ReadRequiredTableStringField(tableObject.m_state, tableObject.m_stackIndex, "Cue");
    temp.mBank = ReadRequiredTableStringField(tableObject.m_state, tableObject.m_stackIndex, "Bank");
    temp.mLodCutoff = ReadOptionalTableStringField(tableObject.m_state, tableObject.m_stackIndex, "LodCutoff");
    temp.mCue2 = hasRpcLoopVar ? temp.mCue1 : fa::string("");

    moho::SParamKey key{};
    key.mCueName = temp.mCue1;
    key.mBankName = temp.mBank;
    key.mLodCutoffVariableName = temp.mLodCutoff;
    key.mRpcLoopVariableName = temp.mCue2;

    moho::CSndParams* const params = FindOrCreateSndParamsByKey(key);
    ResetSndParamsTemp(temp);
    return params;
  }

  class CSndParamsPointerMetatableFactory final : public moho::CScrLuaObjectFactory
  {
  public:
    static CSndParamsPointerMetatableFactory& Instance()
    {
      static CSndParamsPointerMetatableFactory sInstance;
      return sInstance;
    }

  protected:
    /**
     * Builds the Lua metatable shell used for `CSndParams*` userdata objects.
     */
    LuaPlus::LuaObject Create(
      LuaPlus::LuaState* const state
    ) override
    {
      return moho::SCR_CreateSimpleMetatable(state);
    }

  private:
    CSndParamsPointerMetatableFactory()
      : CScrLuaObjectFactory(CScrLuaObjectFactory::AllocateFactoryObjectIndex())
    {}
  };

  /**
   * Upcasts one reflected reference to a `CSndParams*` slot and throws
   * `BadRefCast` on mismatch.
   */
  [[nodiscard]] moho::CSndParams** TryUpcastCSndParamsSlotOrThrow(
    const scfa::RRef& source
  )
  {
    scfa::RType* const targetType = moho::CSndParams::GetPointerType();
    const scfa::RRef upcast = scfa::REF_UpcastPtr(source, targetType);
    auto* const paramsSlot = static_cast<moho::CSndParams**>(upcast.mObj);
    if (!paramsSlot) {
      const char* const sourceName = source.mType ? source.mType->GetName() : "null";
      const char* const targetName = targetType ? targetType->GetName() : "null";
      throw scfa::BadRefCast(nullptr, sourceName, targetName);
    }
    return paramsSlot;
  }

} // namespace

namespace moho
{
  scfa::RType* CSndParams::sPointerType = nullptr;

  /**
   * Wraps one `CSndParams*` slot in Lua userdata and attaches the
   * `CSndParams` metatable.
   */
  LuaPlus::LuaObject* func_NewCSndParams(
    LuaPlus::LuaState* const state,
    LuaPlus::LuaObject* const outObject,
    CSndParams** const paramsSlot
  )
  {
    LuaPlus::LuaObject metatable = CSndParamsPointerMetatableFactory::Instance().Get(state);
    *outObject = LuaPlus::LuaObject();

    scfa::RRef paramsRef{};
    paramsRef = scfa::MakeRRef<moho::CSndParams*>(paramsSlot);
    outObject->AssignNewUserData(state, paramsRef);
    outObject->SetMetaTable(metatable);
    return outObject;
  }

  /**
   * Resolves one Lua object/table `_c_object` lane and returns the
   * `CSndParams*` slot pointer.
   */
  CSndParams** func_GetCObj_CSndParams(
    LuaPlus::LuaObject object
  )
  {
    if (object.IsTable()) {
      object = object.GetByName("_c_object");
    }

    const scfa::RRef userDataRef = moho::SCR_UserDataRef(object);
    return TryUpcastCSndParamsSlotOrThrow(userDataRef);
  }

  /**
   * Caches cue/bank names, optional cue variables, and one weak engine handle
   * used by lazy cue resolution.
   */
  CSndParams::CSndParams(
    const fa::string& bankName,
    const fa::string& cueName,
    CSndVar* const lodCutoffVar,
    CSndVar* const rpcLoopVar,
    const std::weak_ptr<AudioEngine>& engine
  )
    : mBank(bankName)
    , mCue(cueName)
    , mLodCutoff(lodCutoffVar)
    , mRpcLoopVariable(rpcLoopVar)
    , mResolvePolicy(kResolvePolicyUnresolved)
    , mBankId(0xFFFFu)
    , mCueId(0xFFFFu)
    , mEngine(engine)
  {
    RegisterSndParamsInstance(this);
  }

  /**
   * Releases one `CSndParams` descriptor's owned string and weak-engine lanes.
   */
  CSndParams::~CSndParams() = default;

  namespace
  {
    /**
     * Constructs the `RPointerType<CSndParams>` descriptor once and
     * preregisters it under the `CSndParams*` type-info key.
     */
    scfa::RType* PreregisterCSndParamsPointerType()
    {
      static scfa::RPointerType<moho::CSndParams> sDescriptor;
      scfa::PreRegisterRType(typeid(moho::CSndParams*), &sDescriptor);
      return &sDescriptor;
    }
  } // namespace

  /**
   * On first call, pre-registers the static `RPointerType<CSndParams>` descriptor. After that, lazily caches the
   * `LookupRType(typeid(CSndParams*))` result in `sPointerType` and returns it.
   */
  scfa::RType* CSndParams::GetPointerType()
  {
    static const bool sOnceInit = (PreregisterCSndParamsPointerType(), true);
    (void)sOnceInit;

    scfa::RType* cached = sPointerType;
    if (cached == nullptr) {
      cached = scfa::LookupRType(typeid(CSndParams*));
      sPointerType = cached;
    }

    return cached;
  }

  /**
   * Unwraps raw Lua callback context and forwards to `cfunc_SoundL`.
   */
  int cfunc_Sound(
    lua_State* const luaContext
  )
  {
    return cfunc_SoundL(ResolveBindingState(luaContext));
  }

  /**
   * Builds one `CSndParams` from a Lua `{Cue,Bank,LodCutoff}` table and
   * returns it as a Lua object.
   */
  int cfunc_SoundL(
    LuaPlus::LuaState* const state
  )
  {
    if (state == nullptr || state->m_state == nullptr) {
      return 0;
    }

    moho::SCR_ExpectExactArgs(state, 1, kSoundHelpText);

    LuaPlus::LuaStackObject paramsTable(state, 1);
    CSndParams* const params = BuildSndParamsFromLuaTable(paramsTable, false);
    LuaPlus::LuaObject wrapped{};
    CSndParams* paramsSlot = params;
    (void)func_NewCSndParams(state, &wrapped, &paramsSlot);
    wrapped.PushStack(state);
    return 1;
  }

  /**
   * Publishes the global Lua binder definition for `Sound`.
   */
  CScrLuaInitForm* func_Sound_LuaFuncDef()
  {
    static CScrLuaBinder binder(moho::SCR_CoreLuaInitSet(), "Sound", &cfunc_Sound, nullptr, "<global>", kSoundHelpText);
    return &binder;
  }

  /**
   * Unwraps raw Lua callback context and forwards to `cfunc_RPCSoundL`.
   */
  int cfunc_RPCSound(
    lua_State* const luaContext
  )
  {
    return cfunc_RPCSoundL(ResolveBindingState(luaContext));
  }

  /**
   * Builds one RPC-loop-enabled `CSndParams` from Lua and returns it.
   */
  int cfunc_RPCSoundL(
    LuaPlus::LuaState* const state
  )
  {
    if (state == nullptr || state->m_state == nullptr) {
      return 0;
    }

    moho::SCR_ExpectExactArgs(state, 1, kRpcSoundHelpText);

    LuaPlus::LuaStackObject paramsTable(state, 1);
    CSndParams* const params = BuildSndParamsFromLuaTable(paramsTable, true);
    LuaPlus::LuaObject wrapped{};
    CSndParams* paramsSlot = params;
    (void)func_NewCSndParams(state, &wrapped, &paramsSlot);
    wrapped.PushStack(state);
    return 1;
  }

  /**
   * Publishes the global Lua binder definition for `RPCSound`.
   */
  CScrLuaInitForm* func_RPCSound_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_CoreLuaInitSet(), "RPCSound", &cfunc_RPCSound, nullptr, "<global>", kRpcSoundHelpText
    );
    return &binder;
  }

  /**
   * Unwraps raw Lua callback context and forwards to `cfunc_GetCueBankL`.
   */
  int cfunc_GetCueBank(
    lua_State* const luaContext
  )
  {
    return cfunc_GetCueBankL(ResolveBindingState(luaContext));
  }

  /**
   * Extracts cue/bank strings from one `CSndParams` Lua object and returns both.
   */
  int cfunc_GetCueBankL(
    LuaPlus::LuaState* const state
  )
  {
    if (state == nullptr || state->m_state == nullptr) {
      return 0;
    }

    moho::SCR_ExpectExactArgs(state, 1, kGetCueBankHelpText);

    LuaPlus::LuaStackObject paramsArg(state, 1);
    LuaPlus::LuaObject paramsObject(paramsArg);
    CSndParams** const paramsSlot = func_GetCObj_CSndParams(paramsObject);
    CSndParams* const params = *paramsSlot;

    lua_pushstring(state->m_state, params->mCue.c_str());
    lua_pushstring(state->m_state, params->mBank.c_str());
    return 2;
  }

  /**
   * Thin API wrapper around the shared ambient-loop cache lookup path.
   */
  HSndEntityLoop* SND_GetSharedAmbientHandle(
    CSndParams* const params
  )
  {
    return GetOrCreateSharedAmbientLoop(params);
  }

  /**
   * Publishes the global Lua binder definition for `GetCueBank`.
   */
  CScrLuaInitForm* func_GetCueBank_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_CoreLuaInitSet(), "GetCueBank", &cfunc_GetCueBank, nullptr, "<global>", kGetCueBankHelpText
    );
    return &binder;
  }
} // namespace moho

// Phase-1 pre-registration: run these descriptor registrations ahead of
// every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
SCFA_PREREGISTER_INIT(
  PreregisterCSndParamsPointerType_ce959d,
  moho::PreregisterCSndParamsPointerType
)

namespace
{
  /**
   * Publishes HSound's method table as `moho.sound_methods`;
   * Lua reaches playing sound handles through this table.
   */
  moho::CScrLuaInitForm* register_moho_sound_methods()
  {
    static moho::CScrLuaClassBinder binder(
      moho::SCR_CoreLuaInitSet(),
      "moho.sound_methods",
      &moho::CScrLuaMetatableFactory<moho::HSound>::Instance(),
      "HSound",
      ""
    );
    return &binder;
  }

  /**
   * Drives this file's Lua binder definitions.
   *
   * Each `func_*_LuaFuncDef` builds a function-local `CScrLuaBinder` and links
   * it into its init-form set.
   *
   * This object is that call, and the source-level invocation that keeps these
   * definitions off the linker's dead-strip list.
   */
  struct CSndParamsLuaFuncDefBootstrap
  {
    CSndParamsLuaFuncDefBootstrap()
    {
      (void)::moho::func_Sound_LuaFuncDef();
      (void)::moho::func_RPCSound_LuaFuncDef();
      (void)::moho::func_GetCueBank_LuaFuncDef();
      (void)register_moho_sound_methods();
    }
  };

  const CSndParamsLuaFuncDefBootstrap gCSndParamsLuaFuncDefBootstrap{};
} // namespace

namespace moho
{
  void CSndParams::MemberConstruct(
    scfa::ReadArchive& archive,
    const int,
    const scfa::RRef&,
    scfa::SerConstructResult& result
  )
  {
    SParamKey key{};
    const scfa::RRef owner{};
    archive.Read(scfa::RTypeOf<moho::SParamKey>(), &key, owner);
    result.SetOwned(scfa::MakeRRef(FindOrCreateSndParamsByKey(key)), 1u);
  }

  void CSndParams::MemberSaveConstructArgs(
    scfa::WriteArchive& archive,
    const int,
    const scfa::RRef&,
    scfa::SerSaveConstructArgsResult& result
  )
  {
    const SParamKey key = BuildSParamKeyFromParams(*this);
    archive.Write(scfa::RTypeOf<moho::SParamKey>(), &key, scfa::RRef{});
    result.SetOwned(1u);
  }

  struct CSndParamsSaveConstruct : scfa::SerSaveConstructHelper<CSndParams>
  {};

  struct CSndParamsConstruct : scfa::SerConstructHelper<CSndParams>
  {};

  // Added in our engine implementation, server mode: see the declaration.
#if SCFA_SERVER_MODE
  CSndParams* SND_FindOrCreateParams(
    const fa::string& bankName,
    const fa::string& cueName,
    const fa::string& lodCutoffName,
    const fa::string& rpcLoopName
  )
  {
    SParamKey key{};
    key.mCueName = cueName;
    key.mBankName = bankName;
    key.mLodCutoffVariableName = lodCutoffName;
    key.mRpcLoopVariableName = rpcLoopName;
    return FindOrCreateSndParamsByKey(key);
  }
#endif
} // namespace moho

namespace
{
  moho::CSndParamsSaveConstruct gCSndParamsSaveConstruct;

  moho::CSndParamsConstruct gCSndParamsConstruct;
} // namespace
