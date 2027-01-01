// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "scfa/core/containers/FastVector.h"
#include "scfa/core/reflection/Reflection.h"

namespace moho
{
  struct SOCellPos;
} // namespace moho

namespace scfa
{
  template <class T>
  class RFastVectorType;

  /**
   * Reflection/indexing adapter for `scfa::fastvector<unsigned int>`.
   */
  template <>
  class RFastVectorType<unsigned int> final : public scfa::RType, public scfa::RIndexed
  {
  public:
    /**
     * Constructs and preregisters the reflection descriptor for
     * `scfa::fastvector<unsigned int>`.
     */
    RFastVectorType();

    ~RFastVectorType() override;

    [[nodiscard]] const char* GetName() const override;

    [[nodiscard]] fa::string GetLexical(const scfa::RRef& ref) const override;

    [[nodiscard]] const scfa::RIndexed* IsIndexed() const override;

    void Init() override;

    scfa::RRef SubscriptIndex(void* obj, int ind) const override;

    size_t GetCount(void* obj) const override;

    void SetCount(void* obj, int count) const override;
  };

  /**
   * Constructs the `fastvector<unsigned int>` reflection descriptor.
   */
  void register_RFastVectorType_uint();

  [[nodiscard]] RType* ResolveFastVectorUIntType();

  /**
   * Resizes reflected dword-array fastvector storage and fills newly appended lanes with `*fillValue`.
   */
  void FastVectorUIntResize(const unsigned int* fillValue, unsigned int newSize, void* objectStorage);

  /**
   * Resizes reflected `moho::SOCellPos` fastvector storage and fills newly appended lanes with `*fillValue`.
   */
  void FastVectorSOCellPosResize(const moho::SOCellPos* fillValue, unsigned int newSize, void* objectStorage);
} // namespace scfa
