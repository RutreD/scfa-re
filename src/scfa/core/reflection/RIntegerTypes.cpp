// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "scfa/core/reflection/RIntegerTypes.h"

#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include <type_traits>
#include <typeinfo>

#include "scfa/core/reflection/BadRefCast.h"

namespace
{

  [[nodiscard]] inline char* UpcastIntegerLane(
    scfa::RRef& ref,
    char*
  )
  {
    return ref.TryUpcastChar();
  }

  [[nodiscard]] inline signed char* UpcastIntegerLane(
    scfa::RRef& ref,
    signed char*
  )
  {
    return ref.TryUpcastSignedChar();
  }

  [[nodiscard]] inline unsigned char* UpcastIntegerLane(
    scfa::RRef& ref,
    unsigned char*
  )
  {
    return ref.TryUpcastUnsignedChar();
  }

  [[nodiscard]] inline short* UpcastIntegerLane(
    scfa::RRef& ref,
    short*
  )
  {
    return ref.TryUpcastShort();
  }

  [[nodiscard]] inline unsigned short* UpcastIntegerLane(
    scfa::RRef& ref,
    unsigned short*
  )
  {
    return ref.TryUpcastUnsignedShort();
  }

  [[nodiscard]] inline int* UpcastIntegerLane(
    scfa::RRef& ref,
    int*
  )
  {
    return ref.TryUpcastInt();
  }

  [[nodiscard]] inline unsigned int* UpcastIntegerLane(
    scfa::RRef& ref,
    unsigned int*
  )
  {
    return ref.TryUpcastUnsignedInt();
  }

  [[nodiscard]] inline long* UpcastIntegerLane(
    scfa::RRef& ref,
    long*
  )
  {
    return ref.TryUpcastLong();
  }

  [[nodiscard]] inline unsigned long* UpcastIntegerLane(
    scfa::RRef& ref,
    unsigned long*
  )
  {
    return ref.TryUpcastUnsignedLong();
  }

  template <class TValue>
  [[nodiscard]] TValue* TryUpcastIntegerValue(
    scfa::RRef* const sourceRef
  )
  {
    return UpcastIntegerLane(*sourceRef, static_cast<TValue*>(nullptr));
  }

  template <class TValue>
  [[nodiscard]] scfa::RRef CopyIntegerValueRef(
    scfa::RRef* const sourceRef
  )
  {
    TValue* valueCopy = static_cast<TValue*>(::operator new(sizeof(TValue)));
    try {
      if (valueCopy != nullptr) {
        *valueCopy = *TryUpcastIntegerValue<TValue>(sourceRef);
      }
    } catch (...) {
      ::operator delete(valueCopy);
      throw;
    }

    return scfa::MakeRRef<TValue>(valueCopy);
  }

  template <class TValue>
  [[nodiscard]] scfa::RRef MoveIntegerValueRef(
    void* const slotObject,
    scfa::RRef* const sourceRef
  )
  {
    TValue* slot = static_cast<TValue*>(slotObject);
    if (slot != nullptr) {
      *slot = *TryUpcastIntegerValue<TValue>(sourceRef);
    }

    return scfa::MakeRRef<TValue>(slot);
  }

  template <class TValue>
  [[nodiscard]] scfa::RRef ConstructIntegerValueRef(
    void* const slotObject
  )
  {
    return scfa::MakeRRef<TValue>(static_cast<TValue*>(slotObject));
  }

  template <class TValue>
  [[nodiscard]] scfa::RRef NewIntegerValueRef()
  {
    return scfa::MakeRRef<TValue>(static_cast<TValue*>(::operator new(sizeof(TValue))));
  }

  template <class TValue>
  void DeleteIntegerValue(
    void* const slotObject
  )
  {
    static_cast<void>(sizeof(TValue));
    ::operator delete(slotObject);
  }

  template <class TValue>
  void DestructIntegerValue(
    void* const slotObject
  )
  {
    static_cast<void>(sizeof(TValue));
    static_cast<void>(slotObject);
  }

  template <class TValue>
  [[nodiscard]] bool ParseLegacyIntegerLexicalBounded(
    const char* const text,
    const char* const end,
    TValue* const outValue
  ) noexcept
  {
    // A long has 32 bits here, as on Windows (platform/NumberText.h).
    using Held = std::conditional_t<
      std::is_same_v<TValue, long>,
      std::int32_t,
      std::conditional_t<std::is_same_v<TValue, unsigned long>, std::uint32_t, TValue>>;
    using UnsignedValue = std::make_unsigned_t<Held>;

    const char* cursor = text;
    bool isNegative = false;
    if (*cursor == '-') {
      isNegative = true;
      ++cursor;
    }

    std::uint32_t radix = 10u;
    if (*cursor == '0') {
      if (cursor[1] == 'x') {
        radix = 16u;
        cursor += 2;
      } else {
        radix = 8u;
      }
    }

    UnsignedValue value = 0;
    char ch = *cursor;
    do {
      int digit = 0;
      const unsigned char decimalDigit = static_cast<unsigned char>(ch - '0');
      if (decimalDigit <= 9u) {
        digit = static_cast<int>(ch - '0');
      } else {
        const unsigned char lowerAlphaDigit = static_cast<unsigned char>(ch - 'a');
        if (lowerAlphaDigit > 0x19u && ch != 'A') {
          return false;
        }
        digit = static_cast<int>(ch - 'W');
      }

      if (digit >= static_cast<int>(radix)) {
        return false;
      }

      value = static_cast<UnsignedValue>(
        static_cast<UnsignedValue>(value * static_cast<UnsignedValue>(radix)) + static_cast<UnsignedValue>(digit)
      );

      ++cursor;
      ch = *cursor;
    } while (ch != '\0' && cursor != end);

    if (isNegative) {
      value = static_cast<UnsignedValue>(0u - value);
    }

    *outValue = static_cast<TValue>(static_cast<Held>(value));
    return true;
  }

  /**
   * Parses one bounded lexical integer lane into one `char` destination.
   */
  [[nodiscard]] bool ParseRIntTypeCharLexical(
    const char* const text,
    const char* const end,
    char* const outValue
  ) noexcept
  {
    return ParseLegacyIntegerLexicalBounded<char>(text, end, outValue);
  }

  /**
   * Parses one bounded lexical integer lane into one `short` destination.
   */
  [[nodiscard]] bool ParseRIntTypeShortLexical(
    const char* const text,
    const char* const end,
    short* const outValue
  ) noexcept
  {
    return ParseLegacyIntegerLexicalBounded<short>(text, end, outValue);
  }

  /**
   * Parses one bounded lexical integer lane into one `long` destination.
   */
  [[nodiscard]] bool ParseRIntTypeLongLexical(
    const char* const text,
    const char* const end,
    long* const outValue
  ) noexcept
  {
    return ParseLegacyIntegerLexicalBounded<long>(text, end, outValue);
  }

  /**
   * Parses one bounded lexical integer lane into one `signed char` destination.
   */
  [[nodiscard]] bool ParseRIntTypeSignedCharLexical(
    const char* const text,
    const char* const end,
    signed char* const outValue
  ) noexcept
  {
    return ParseLegacyIntegerLexicalBounded<signed char>(text, end, outValue);
  }

  /**
   * Parses one bounded lexical integer lane into one `unsigned char`
   * destination.
   */
  [[nodiscard]] bool ParseRIntTypeUnsignedCharLexical(
    const char* const text,
    const char* const end,
    unsigned char* const outValue
  ) noexcept
  {
    return ParseLegacyIntegerLexicalBounded<unsigned char>(text, end, outValue);
  }

  /**
   * Parses one bounded lexical integer lane into one `unsigned short`
   * destination.
   */
  [[nodiscard]] bool ParseRIntTypeUnsignedShortLexical(
    const char* const text,
    const char* const end,
    unsigned short* const outValue
  ) noexcept
  {
    return ParseLegacyIntegerLexicalBounded<unsigned short>(text, end, outValue);
  }

  /**
   * Parses one bounded lexical integer lane into one `unsigned int`
   * destination.
   */
  [[nodiscard]] bool ParseRIntTypeUnsignedIntLexical(
    const char* const text,
    const char* const end,
    unsigned int* const outValue
  ) noexcept
  {
    return ParseLegacyIntegerLexicalBounded<unsigned int>(text, end, outValue);
  }

  /**
   * Parses one bounded lexical integer lane into one `unsigned long`
   * destination.
   */
  [[nodiscard]] bool ParseRIntTypeUnsignedLongLexical(
    const char* const text,
    const char* const end,
    unsigned long* const outValue
  ) noexcept
  {
    return ParseLegacyIntegerLexicalBounded<unsigned long>(text, end, outValue);
  }

  /**
   * Every reflected integer type binds the same six value-ref callbacks
   */
  template <class T>
  void BindIntegerRefCallbacks(
    scfa::RType* const typeInfo
  )
  {
    typeInfo->newRefFunc_ = &NewIntegerValueRef<T>;
    typeInfo->ctorRefFunc_ = &ConstructIntegerValueRef<T>;
    typeInfo->cpyRefFunc_ = &CopyIntegerValueRef<T>;
    typeInfo->movRefFunc_ = &MoveIntegerValueRef<T>;
    typeInfo->deleteFunc_ = &DeleteIntegerValue<T>;
    typeInfo->dtrFunc_ = &DestructIntegerValue<T>;
  }

} // namespace

// ---------------------------------------------------------------------------
// RIntType<T> template impls
// ---------------------------------------------------------------------------

/**
 * Reuses `scfa::RType` destruction semantics for integer reflection
 * specializations and participates in the deleting-thunk lane.
 */
template <class T>
RIntType<T>::~RIntType() = default;

/**
 * Formats the integer at `ref.mObj` as decimal into a 30-char fa::string and
 * truncates to the actual written length.
 */
template <class T>
fa::string RIntType<T>::GetLexical(
  const scfa::RRef& ref
) const
{
  const T value = *static_cast<const T*>(ref.mObj);
  fa::string result;
  result.resize(30, '\0');
  const int n = std::snprintf(result.raw_data_mut_unsafe(), 30u, "%lld", static_cast<long long>(value));
  result.resize(static_cast<std::size_t>(n));
  return result;
}

template <class T>
bool RIntType<T>::SetLexical(
  const scfa::RRef& ref,
  const char* const str
) const
{
  T* const destination = static_cast<T*>(ref.mObj);
  if constexpr (std::is_same_v<T, char>) {
    return ParseRIntTypeCharLexical(str, nullptr, destination);
  } else if constexpr (std::is_same_v<T, short>) {
    return ParseRIntTypeShortLexical(str, nullptr, destination);
  } else if constexpr (std::is_same_v<T, long>) {
    return ParseRIntTypeLongLexical(str, nullptr, destination);
  } else if constexpr (std::is_same_v<T, signed char>) {
    return ParseRIntTypeSignedCharLexical(str, nullptr, destination);
  } else if constexpr (std::is_same_v<T, unsigned char>) {
    return ParseRIntTypeUnsignedCharLexical(str, nullptr, destination);
  } else if constexpr (std::is_same_v<T, unsigned short>) {
    return ParseRIntTypeUnsignedShortLexical(str, nullptr, destination);
  } else if constexpr (std::is_same_v<T, unsigned int>) {
    return ParseRIntTypeUnsignedIntLexical(str, nullptr, destination);
  } else if constexpr (std::is_same_v<T, unsigned long>) {
    return ParseRIntTypeUnsignedLongLexical(str, nullptr, destination);
  } else {
    return ParseLegacyIntegerLexicalBounded<T>(str, nullptr, destination);
  }
}

/**
 * Binds the value-ref callbacks for `T` (addresses per type on the
 * declaration in RIntegerTypes.h).
 */
template <class T>
void RIntType<T>::Init()
{
  BindIntegerRefCallbacks<T>(this);
}

template class RIntType<char>;
template class RIntType<signed char>;
template class RIntType<unsigned char>;
template class RIntType<short>;
template class RIntType<unsigned short>;
template class RIntType<int>;
template class RIntType<unsigned int>;
template class RIntType<long>;
template class RIntType<unsigned long>;

// ---------------------------------------------------------------------------
// XTypeInfo registration boilerplate
// ---------------------------------------------------------------------------

#define IMPLEMENT_INT_TYPE_INFO(                                                                                       \
  NAME, T, NAME_STR, NEW_REF_FUNC, CPY_REF_FUNC, CTR_REF_FUNC, MOV_REF_FUNC, DEL_REF_FUNC, DTR_REF_FUNC                \
)                                                                                                                      \
  namespace                                                                                                            \
  {                                                                                                                    \
    [[nodiscard]] NAME& Acquire_##NAME()                                                                               \
    {                                                                                                                  \
      static NAME sInstance;                                                                                           \
      return sInstance;                                                                                                \
    }                                                                                                                  \
    struct Bootstrap_##NAME                                                                                            \
    {                                                                                                                  \
      Bootstrap_##NAME()                                                                                               \
      {                                                                                                                \
        register_##NAME##Startup();                                                                                    \
      }                                                                                                                \
    };                                                                                                                 \
    Bootstrap_##NAME gBootstrap_##NAME;                                                                                \
  }                                                                                                                    \
  NAME::NAME()                                                                                                         \
  {                                                                                                                    \
    scfa::PreRegisterRType(typeid(T), this);                                                                           \
  }                                                                                                                    \
  NAME::~NAME() = default;                                                                                             \
  const char* NAME::GetName() const                                                                                    \
  {                                                                                                                    \
    return NAME_STR;                                                                                                   \
  }                                                                                                                    \
  void NAME::Init()                                                                                                    \
  {                                                                                                                    \
    size_ = static_cast<int>(sizeof(T));                                                                               \
    newRefFunc_ = NEW_REF_FUNC;                                                                                        \
    cpyRefFunc_ = CPY_REF_FUNC;                                                                                        \
    deleteFunc_ = DEL_REF_FUNC;                                                                                        \
    ctorRefFunc_ = CTR_REF_FUNC;                                                                                       \
    movRefFunc_ = MOV_REF_FUNC;                                                                                        \
    dtrFunc_ = DTR_REF_FUNC;                                                                                           \
    Finish();                                                                                                          \
  }                                                                                                                    \
  void register_##NAME##Startup()                                                                                      \
  {                                                                                                                    \
    (void)Acquire_##NAME();                                                                                            \
  }

/**
 * Constructs and preregisters reflected integer-type metadata for `char`,
 * then initializes the descriptor with size/callback lanes and finalizes it.
 */
IMPLEMENT_INT_TYPE_INFO(
  charTypeInfo,
  char,
  "char",
  &NewIntegerValueRef<char>,
  &CopyIntegerValueRef<char>,
  &ConstructIntegerValueRef<char>,
  &MoveIntegerValueRef<char>,
  &DeleteIntegerValue<char>,
  &DestructIntegerValue<char>
)
/**
 * Constructs and preregisters reflected integer-type metadata for `signed char`,
 * then initializes the descriptor with size/callback lanes and finalizes it.
 */
IMPLEMENT_INT_TYPE_INFO(
  signedcharTypeInfo,
  signed char,
  "signed char",
  &NewIntegerValueRef<signed char>,
  &CopyIntegerValueRef<signed char>,
  &ConstructIntegerValueRef<signed char>,
  &MoveIntegerValueRef<signed char>,
  &DeleteIntegerValue<signed char>,
  &DestructIntegerValue<signed char>
)
/**
 * Constructs and preregisters reflected integer-type metadata for `unsigned char`,
 * then initializes the descriptor with size/callback lanes and finalizes it.
 */
IMPLEMENT_INT_TYPE_INFO(
  unsignedcharTypeInfo,
  unsigned char,
  "unsigned char",
  &NewIntegerValueRef<unsigned char>,
  &CopyIntegerValueRef<unsigned char>,
  &ConstructIntegerValueRef<unsigned char>,
  &MoveIntegerValueRef<unsigned char>,
  &DeleteIntegerValue<unsigned char>,
  &DestructIntegerValue<unsigned char>
)
/**
 * Constructs and preregisters reflected integer-type metadata for `short`,
 * then initializes the descriptor with size/callback lanes and finalizes it.
 */
IMPLEMENT_INT_TYPE_INFO(
  shortTypeInfo,
  short,
  "short",
  &NewIntegerValueRef<short>,
  &CopyIntegerValueRef<short>,
  &ConstructIntegerValueRef<short>,
  &MoveIntegerValueRef<short>,
  &DeleteIntegerValue<short>,
  &DestructIntegerValue<short>
)
/**
 * Constructs and preregisters reflected integer-type metadata for `unsigned short`,
 * then initializes the descriptor with size/callback lanes and finalizes it.
 */
IMPLEMENT_INT_TYPE_INFO(
  unsignedshortTypeInfo,
  unsigned short,
  "unsigned short",
  &NewIntegerValueRef<unsigned short>,
  &CopyIntegerValueRef<unsigned short>,
  &ConstructIntegerValueRef<unsigned short>,
  &MoveIntegerValueRef<unsigned short>,
  &DeleteIntegerValue<unsigned short>,
  &DestructIntegerValue<unsigned short>
)
/**
 * Constructs and preregisters reflected integer-type metadata for `int`,
 * then initializes the descriptor with size/callback lanes and finalizes it.
 */
IMPLEMENT_INT_TYPE_INFO(
  intTypeInfo,
  int,
  "int",
  &NewIntegerValueRef<int>,
  &CopyIntegerValueRef<int>,
  &ConstructIntegerValueRef<int>,
  &MoveIntegerValueRef<int>,
  &DeleteIntegerValue<int>,
  &DestructIntegerValue<int>
)
/**
 * Constructs and preregisters reflected integer-type metadata for `unsigned int`,
 * then initializes the descriptor with size/callback lanes and finalizes it.
 */
IMPLEMENT_INT_TYPE_INFO(
  unsignedintTypeInfo,
  unsigned int,
  "unsigned int",
  &NewIntegerValueRef<unsigned int>,
  &CopyIntegerValueRef<unsigned int>,
  &ConstructIntegerValueRef<unsigned int>,
  &MoveIntegerValueRef<unsigned int>,
  &DeleteIntegerValue<unsigned int>,
  &DestructIntegerValue<unsigned int>
)
/**
 * Constructs and preregisters reflected integer-type metadata for `long`,
 * then initializes the descriptor with size/callback lanes and finalizes it.
 */
IMPLEMENT_INT_TYPE_INFO(
  longTypeInfo,
  long,
  "long",
  &NewIntegerValueRef<long>,
  &CopyIntegerValueRef<long>,
  &ConstructIntegerValueRef<long>,
  &MoveIntegerValueRef<long>,
  &DeleteIntegerValue<long>,
  &DestructIntegerValue<long>
)
/**
 * Constructs and preregisters reflected integer-type metadata for `unsigned long`,
 * then initializes the descriptor with size/callback lanes and finalizes it.
 */
IMPLEMENT_INT_TYPE_INFO(
  unsignedlongTypeInfo,
  unsigned long,
  "unsigned long",
  &NewIntegerValueRef<unsigned long>,
  &CopyIntegerValueRef<unsigned long>,
  &ConstructIntegerValueRef<unsigned long>,
  &MoveIntegerValueRef<unsigned long>,
  &DeleteIntegerValue<unsigned long>,
  &DestructIntegerValue<unsigned long>
)

#undef IMPLEMENT_INT_TYPE_INFO
