// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstdint>
#include "scfa/core/containers/String.h"
#include "scfa/core/reflection/Reflection.h"

/**
 * Generic integer reflection type templates.
 *
 * They share the same `GetLexical`/`SetLexical` shape and only differ in the
 * underlying integer type and the size value passed to `Init`.
 *
 * The corresponding `XTypeInfo` class registers itself in the scfa pre-RType
 * map under the appropriate typeid.
 */

template <class T>
class RIntType : public scfa::RType
{
public:
  /**
   * Releases `scfa::RType` field/base vectors and participates in scalar-delete
   * thunk paths for concrete integer type-info specializations.
   */
  ~RIntType() override;

  /**
   * Binds integer-ref New/Copy/Ctor/Move/Delete/Destruct callbacks for the
   * concrete integer specialization.
   */
  void Init() override;

  /**
   * Returns string form of `*ref.mObj` cast to `long long`.
   */
  [[nodiscard]] fa::string GetLexical(const scfa::RRef& ref) const override;
  /**
   * Parses `str` as integer and stores at `*ref.mObj`.
   */
  bool SetLexical(const scfa::RRef& ref, const char* str) const override;
};

/**
 * Concrete instantiations - signed
 */
using RIntType_char = RIntType<char>;
using RIntType_schar = RIntType<signed char>;
using RIntType_short = RIntType<short>;
using RIntType_int = RIntType<int>;
using RIntType_long = RIntType<long>;

/**
 * Concrete instantiations - unsigned
 */
using RIntType_uchar = RIntType<unsigned char>;
using RIntType_ushort = RIntType<unsigned short>;
using RIntType_uint = RIntType<unsigned int>;
using RIntType_ulong = RIntType<unsigned long>;

#define DECLARE_INT_TYPE_INFO(NAME, T)                                                                                 \
  class NAME : public RIntType<T>                                                                                      \
  {                                                                                                                    \
  public:                                                                                                              \
    NAME();                                                                                                            \
    ~NAME() override;                                                                                                  \
    [[nodiscard]] const char* GetName() const override;                                                                \
    void Init() override;                                                                                              \
  };                                                                                                                   \
  void register_##NAME##Startup();

/**
 * Registers and initializes reflection metadata type for `char`.
 */
DECLARE_INT_TYPE_INFO(
  charTypeInfo,
  char
)
/**
 * Registers and initializes reflection metadata type for `signed char`.
 */
DECLARE_INT_TYPE_INFO(
  signedcharTypeInfo,
  signed char
)
/**
 * Registers and initializes reflection metadata type for `unsigned char`.
 */
DECLARE_INT_TYPE_INFO(
  unsignedcharTypeInfo,
  unsigned char
)
/**
 * Registers and initializes reflection metadata type for `short`.
 */
DECLARE_INT_TYPE_INFO(
  shortTypeInfo,
  short
)
/**
 * Registers and initializes reflection metadata type for `unsigned short`.
 */
DECLARE_INT_TYPE_INFO(
  unsignedshortTypeInfo,
  unsigned short
)
/**
 * Registers and initializes reflection metadata type for `int`.
 */
DECLARE_INT_TYPE_INFO(
  intTypeInfo,
  int
)
/**
 * Registers and initializes reflection metadata type for `unsigned int`.
 */
DECLARE_INT_TYPE_INFO(
  unsignedintTypeInfo,
  unsigned int
)
/**
 * Registers and initializes reflection metadata type for `long`.
 */
DECLARE_INT_TYPE_INFO(
  longTypeInfo,
  long
)
/**
 * Registers and initializes reflection metadata type for `unsigned long`.
 */
DECLARE_INT_TYPE_INFO(
  unsignedlongTypeInfo,
  unsigned long
)

#undef DECLARE_INT_TYPE_INFO
