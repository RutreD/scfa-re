// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "scfa/core/reflection/Reflection.h"
#include "legacy/containers/Vector.h"
#include "moho/entity/Entity.h"

namespace scfa
{
  template <class T>
  class RVectorType;

  /**
   * Reflection/indexing adapter for `fa::vector<moho::EntitySetTemplate<moho::Unit>>`.
   */
  template <>
  class RVectorType<moho::EntitySetTemplate<moho::Unit>> final : public scfa::RType, public scfa::RIndexed
  {
  public:
    /**
     * Tears down one `RVectorType<EntitySetTemplate<Unit>>` descriptor and
     * releases inherited `scfa::RType` reflection storage lanes.
     */
    ~RVectorType() override;

    [[nodiscard]] const char* GetName() const override;

    /**
     * Appends the element count to the base `RType::GetLexical` text.
     */
    [[nodiscard]] fa::string GetLexical(const scfa::RRef& ref) const override;
    [[nodiscard]] const scfa::RIndexed* IsIndexed() const override;
    void Init() override;

    /**
     * (`scfa::RIndexed` sub-vtable).
     */
    scfa::RRef SubscriptIndex(void* obj, int ind) const override;

    size_t GetCount(void* obj) const override;

    void SetCount(void* obj, int count) const override;

  private:
    /**
     * Canonical RVectorType<T> callbacks; emitted template addresses are
     * documented in the reconstruction report.
     */
    static void SerLoad(ReadArchive* archive, void* objectPtr, int version, RRef* ownerRef);
    static void SerSave(WriteArchive* archive, void* objectPtr, int version, RRef* ownerRef);
  };

  /**
   * Builds one reflected, dynamically-typed reference for `EntitySetTemplate<Unit>`, adjusting for multiple inheritance
   * via `IsDerivedFrom` when the dynamic type differs from the base.
   */
  scfa::RRef* MakeUnitSetDerivedRef(scfa::RRef* outRef, moho::EntitySetTemplate<moho::Unit>* value);

  [[nodiscard]] scfa::RType* ResolveEntitySetTemplateUnitVectorType();
} // namespace scfa

namespace moho
{
  /**
   * Constructs/preregisters RTTI for `vector<EntitySetTemplate<Unit>>`.
   */
  [[nodiscard]] scfa::RType* register_EntitySetTemplateUnitVectorType();

  /**
   * Registers `vector<EntitySetTemplate<Unit>>` reflection.
   */
  void register_EntitySetTemplateUnitVectorTypeStartup();
} // namespace moho
