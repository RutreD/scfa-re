// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

#include "scfa/core/reflection/Reflection.h"
#include "scfa/core/utils/SharedPtrUtils.h"
#include "legacy/containers/String.h"
#include "legacy/containers/Vector.h"
#include "moho/containers/BVIntSet.h"
#include "moho/sim/SSTICommandSource.h"

namespace scfa
{
  class ReadArchive;
} // namespace scfa

namespace moho
{
  class RRuleGameRules;
  struct CWldProps;
  struct SSessionSaveData;
  class STIMap;

  struct SLaunchCommandSources
  {
    fa::vector<SSTICommandSource> mSrcs;
    std::int32_t v4 = 0;
    std::int32_t mOriginalSource = -1;
  };

  struct ArmyLaunchInfo
  {
    /**
     * Nothing: the army's launch info is rebuilt at load, not archived.
     * `scfa::SerSaveLoadHelper<ArmyLaunchInfo>::Deserialize` and `Serialize` are a bare `ret`.
     */
    void MemberDeserialize(
      scfa::ReadArchive*
    )
    {}
    void MemberSerialize(
      scfa::WriteArchive*
    ) const
    {}

    static scfa::RType* sType;

    /**
     * Initializes the embedded unit-source bitset lane to the empty runtime
     * state expected by `ArmyLaunchInfo` callers.
     */
    ArmyLaunchInfo();

    BVIntSet mUnitSources;
  };

  class LaunchInfoNew;
  class LaunchInfoLoad;

  class LaunchInfoBase
  {
  public:
    /**
     * Saves this object's members.
     */
    void MemberSerialize(scfa::WriteArchive* archive);

    /**
     * Loads this object's members.
     */
    void MemberDeserialize(scfa::ReadArchive* archive);

    static scfa::RType* sType;

    LaunchInfoBase();

    virtual ~LaunchInfoBase();

    [[nodiscard]] virtual LaunchInfoNew* GetNew();

    [[nodiscard]] virtual LaunchInfoLoad* GetLoad();

    virtual void Create(std::shared_ptr<void>& outCreated) = 0;

    [[nodiscard]] static scfa::RType* StaticGetClass();

  public:
    RRuleGameRules* mGameRules;
    STIMap* mMap;
    fa::string mGameMods;
    fa::string mScenarioInfo;
    fa::vector<ArmyLaunchInfo> mArmyLaunchInfo;
    SLaunchCommandSources mCommandSources;
    fa::string mLanguage;
    bool mCheatsEnabled;
  };

  class LaunchInfoNew final : public LaunchInfoBase
  {
  public:
    static scfa::RType* sType;

    LaunchInfoNew();

    ~LaunchInfoNew() override;

    [[nodiscard]] LaunchInfoNew* GetNew() override;

    void Create(std::shared_ptr<void>& outCreated) override;

    /**
     * Loads `LaunchInfoNew` lanes by deserializing `LaunchInfoBase`, then
     * string-vector payload and initialization seed.
     */
    void MemberDeserialize(scfa::ReadArchive* archive);

    /**
     * Saves `LaunchInfoNew` lanes by serializing `LaunchInfoBase`, then
     * string-vector payload and initialization seed.
     */
    void MemberSerialize(scfa::WriteArchive* archive) const;

  public:
    /**
     * Borrowed from CWldMap; the session hands the loaded map's prop list
     * straight over and Sim::Setup walks it to spawn each entry.
     */
    CWldProps* mProps;
    fa::vector<fa::string> mStrVec;
    std::int32_t mInitSeed;
  };

  class LaunchInfoLoad final : public LaunchInfoBase
  {
  public:
    LaunchInfoLoad();

    ~LaunchInfoLoad() override;

    [[nodiscard]] LaunchInfoLoad* GetLoad() override;

    void Create(std::shared_ptr<void>& outCreated) override;

  public:
    scfa::ReadArchive* mReadArchive;
    std::shared_ptr<SSessionSaveData> mLoadSessionData;
    std::shared_ptr<LaunchInfoBase> mSharedLaunchInfo;
  };

  class ArmyLaunchInfoTypeInfo final : public scfa::RType
  {
  public:
    ~ArmyLaunchInfoTypeInfo() override;

    /**
     * Returns the reflected RTTI name string for `ArmyLaunchInfo`.
     */
    [[nodiscard]] const char* GetName() const override;

    /**
     * Initializes size/version lanes for `ArmyLaunchInfo` reflection metadata.
     */
    void Init() override;
  };

  class LaunchInfoNewTypeInfo final : public scfa::RType
  {
  public:
    /**
     * Preregisters RTTI metadata for `LaunchInfoNew`.
     */
    LaunchInfoNewTypeInfo();

    ~LaunchInfoNewTypeInfo() override;

    /**
     * Returns the reflected RTTI name string for `LaunchInfoNew`.
     */
    [[nodiscard]] const char* GetName() const override;

    /**
     * Sets reflected size/callback lanes and binds `LaunchInfoBase` as base type.
     */
    void Init() override;

    static void __stdcall AddBase_LaunchInfoBase(scfa::RType* typeInfo);

    static scfa::RRef NewRef();

    static scfa::RRef CtrRef(void* objectStorage);

    static void Delete(void* objectStorage);

    static void Destruct(void* objectStorage);
  };

  /**
   * `Deserialize`/`Serialize` already forward into
   * `LaunchInfoNew::MemberDeserialize`/`MemberSerialize`, matching the template
   * exactly.
   */
  struct LaunchInfoNewSerializer : scfa::SerSaveLoadHelper<LaunchInfoNew>
  {};

  /**
   * Constructs/preregisters RTTI metadata for `vector<ArmyLaunchInfo>`.
   */
  [[nodiscard]] scfa::RType* preregister_ArmyLaunchInfoVectorTypeStartup();

  void register_LaunchInfoNewTypeInfo();

  class LaunchInfoBaseTypeInfo final : public scfa::RType
  {
  public:
    ~LaunchInfoBaseTypeInfo() override;

    [[nodiscard]] const char* GetName() const override;

    void Init() override;
  };

  /**
   * Appends one `ArmyLaunchInfo` entry to the launch-info army-vector lane. The
   * entry is copied; the source value remains valid after the call.
   */
  void AppendArmyLaunchInfo(fa::vector<ArmyLaunchInfo>& armyLaunchInfo, const ArmyLaunchInfo& entry);

} // namespace moho

namespace scfa
{
  RRef* RRef_LaunchInfoBase(RRef* outRef, moho::LaunchInfoBase* value);
} // namespace scfa
