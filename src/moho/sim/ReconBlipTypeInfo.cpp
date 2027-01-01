// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/sim/ReconBlipTypeInfo.h"

#include <cstdlib>
#include <new>
#include <typeinfo>

#include "scfa/core/containers/ArchiveSerialization.h"
#include "scfa/core/containers/String.h"
#include "moho/entity/Entity.h"
#include "moho/sim/ReconBlip.h"
#include "scfa/core/reflection/StaticInitPhase.h"

namespace
{
  class SPerArmyReconInfoTypeInfo final : public scfa::RType
  {
  public:
    [[nodiscard]] const char* GetName() const override
    {
      return "SPerArmyReconInfo";
    }

    /**
     * Size, base init, then version 1, which `SPerArmyReconInfo::MemberSerialize`
     * requires: without it every save with a recon blip failed on "unsupported version.".
     */
    void Init() override
    {
      size_ = sizeof(moho::SPerArmyReconInfo);
      scfa::RType::Init();
      version_ = 1;
      Finish();
    }
  };

  [[nodiscard]] scfa::RType* ResolveSPerArmyReconInfoType()
  {
    static scfa::RType* cached = nullptr;
    if (!cached) {
      cached = scfa::LookupRType(typeid(moho::SPerArmyReconInfo));
      if (!cached) {
        cached = scfa::REF_FindTypeNamed("SPerArmyReconInfo");
      }
    }
    return cached;
  }

  class SPerArmyReconInfoVectorType final : public scfa::RType, public scfa::RIndexed
  {
  public:
    ~SPerArmyReconInfoVectorType() override = default;

    [[nodiscard]] const char* GetName() const override;

    /**
     * Formats vector lexical text and appends the runtime per-army recon count.
     */
    [[nodiscard]] fa::string GetLexical(
      const scfa::RRef& ref
    ) const override
    {
      const fa::string base = scfa::RType::GetLexical(ref);
      return scfa::STR_Printf("%s, size=%d", base.c_str(), static_cast<int>(GetCount(ref.mObj)));
    }

    [[nodiscard]] const scfa::RIndexed* IsIndexed() const override
    {
      return this;
    }

    /**
     * Records the element byte-size (16 = `sizeof(fa::vector< moho::SPerArmyReconInfo>)`), version 1.
     */
    void Init() override
    {
      size_ = sizeof(fa::vector<moho::SPerArmyReconInfo>);
      version_ = 1;
      serSaveFunc_ = &scfa::SaveVectorSPerArmyReconInfo;
      serLoadFunc_ = &scfa::LoadVectorSPerArmyReconInfo;
    }

    scfa::RRef SubscriptIndex(
      void* const obj,
      const int ind
    ) const override
    {
      auto* const storage = static_cast<fa::vector<moho::SPerArmyReconInfo>*>(obj);

      scfa::RRef out{};
      out.mObj = nullptr;
      out.mType = ResolveSPerArmyReconInfoType();
      if (!storage || ind < 0 || static_cast<std::size_t>(ind) >= storage->size()) {
        return out;
      }

      out.mObj = &(*storage)[static_cast<std::size_t>(ind)];
      return out;
    }

    size_t GetCount(
      void* const obj
    ) const override
    {
      const auto* const storage = static_cast<const fa::vector<moho::SPerArmyReconInfo>*>(obj);
      return storage ? storage->size() : 0u;
    }

    void SetCount(
      void* const obj,
      const int count
    ) const override
    {
      auto* const storage = static_cast<fa::vector<moho::SPerArmyReconInfo>*>(obj);
      SCFA_ASSERT(storage != nullptr);
      SCFA_ASSERT(count >= 0);
      if (!storage || count < 0) {
        return;
      }

      const moho::SPerArmyReconInfo zeroFill{};
      storage->resize(static_cast<std::size_t>(count), zeroFill);
    }
  };

  using moho::ReconBlipTypeInfo;

  [[nodiscard]] moho::ReconBlipTypeInfo* AcquireReconBlipTypeInfo()
  {
    static moho::ReconBlipTypeInfo sInstance;
    return &sInstance;
  }

  [[nodiscard]] SPerArmyReconInfoTypeInfo* AcquireSPerArmyReconInfoTypeInfo()
  {
    static SPerArmyReconInfoTypeInfo sInstance;
    return &sInstance;
  }

  [[nodiscard]] SPerArmyReconInfoVectorType* AcquireSPerArmyReconInfoVectorType()
  {
    static SPerArmyReconInfoVectorType sInstance;
    return &sInstance;
  }

  /**
   * Builds `vector<SPerArmyReconInfo>` once and returns it.
   */
  const char* SPerArmyReconInfoVectorType::GetName() const
  {
    static const fa::string sName = scfa::STR_Printf("vector<%s>", ResolveSPerArmyReconInfoType()->GetName());
    return sName.c_str();
  }

  struct ReconBlipTypeInfoBootstrap
  {
    ReconBlipTypeInfoBootstrap()
    {
      moho::register_ReconBlipTypeInfo();
      (void)moho::register_SPerArmyReconInfoTypeInfo();
      (void)moho::register_RVectorType_SPerArmyReconInfo();
    }
  };

  [[maybe_unused]] ReconBlipTypeInfoBootstrap gReconBlipTypeInfoBootstrap;
} // namespace

namespace moho
{
  ReconBlipTypeInfo::ReconBlipTypeInfo()
  {
    scfa::PreRegisterRType(typeid(ReconBlip), this);
  }

  ReconBlipTypeInfo::~ReconBlipTypeInfo() = default;

  const char* ReconBlipTypeInfo::GetName() const
  {
    return "ReconBlip";
  }

  void ReconBlipTypeInfo::Init()
  {
    size_ = sizeof(ReconBlip);
    AddBase_Entity(this);
    scfa::RType::Init();
    Finish();
  }

  void ReconBlipTypeInfo::AddBase_Entity(
    scfa::RType* const typeInfo
  )
  {
    static scfa::RType* cachedEntityType = nullptr;
    if (!cachedEntityType) {
      cachedEntityType = scfa::LookupRType(typeid(Entity));
    }

    scfa::AddReflectedBaseType(typeInfo, cachedEntityType);
  }

  /**
   * Constructs the `ReconBlipTypeInfo` helper and installs process-exit
   * cleanup.
   */
  void register_ReconBlipTypeInfo()
  {
    (void)AcquireReconBlipTypeInfo();
  }

  /**
   * Constructs/preregisters RTTI for `SPerArmyReconInfo`.
   */
  scfa::RType* preregister_SPerArmyReconInfoTypeInfo()
  {
    auto* const type = AcquireSPerArmyReconInfoTypeInfo();
    scfa::PreRegisterRType(typeid(SPerArmyReconInfo), type);
    return type;
  }

  /**
   * Registers `SPerArmyReconInfo` RTTI and installs process-exit cleanup.
   */
  void register_SPerArmyReconInfoTypeInfo()
  {
    (void)preregister_SPerArmyReconInfoTypeInfo();
  }

  /**
   * Constructs/preregisters reflection metadata for
   * `fa::vector<SPerArmyReconInfo>`.
   */
  scfa::RType* preregister_RVectorType_SPerArmyReconInfo()
  {
    auto* const type = AcquireSPerArmyReconInfoVectorType();
    scfa::PreRegisterRType(typeid(fa::vector<SPerArmyReconInfo>), type);
    return type;
  }

  /**
   * Registers `vector<SPerArmyReconInfo>` reflection metadata and installs
   * process-exit cleanup.
   */
  void register_RVectorType_SPerArmyReconInfo()
  {
    (void)preregister_RVectorType_SPerArmyReconInfo();
  }
} // namespace moho

// Phase-1 pre-registration: run these descriptor registrations ahead of
// every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
SCFA_PREREGISTER_INIT(
  register_ReconBlipTypeInfo_3acb48,
  moho::register_ReconBlipTypeInfo
)
SCFA_PREREGISTER_INIT(
  register_SPerArmyReconInfoTypeInfo_3acb48,
  moho::register_SPerArmyReconInfoTypeInfo
)

SCFA_PREREGISTER_INIT(
  preregister_SPerArmyReconInfoTypeInfo_3acb48,
  moho::preregister_SPerArmyReconInfoTypeInfo
)
SCFA_PREREGISTER_INIT(
  preregister_RVectorType_SPerArmyReconInfo_3acb48,
  moho::preregister_RVectorType_SPerArmyReconInfo
)
