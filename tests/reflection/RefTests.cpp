// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// RRef and the primitive reflected types: the lexical (text) form of bool, the integers, float and string, the
// value-lane callbacks the integer types install, the checked upcasts that throw BadRefCast, and the
// RRef_*/PackRRef_*/Assign*Ref adapters of ReflectionRefAdapters.cpp.

#include <cctype>
#include <climits>
#include <cstdint>
#include <cstring>
#include <functional>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <typeinfo>
#include <vector>
#include <gtest/gtest.h>

#include "scfa/core/containers/ArchiveTokenTypeInfo.h"
#include "scfa/core/reflection/BadRefCast.h"
#include "scfa/core/reflection/Reflection.h"
#include "scfa/core/reflection/SerializationError.h"
#include "legacy/containers/String.h"
#include "moho/ai/CAiReconDBImpl.h"

namespace
{
  using namespace std::string_view_literals;

  // ---------------------------------------------------------------------------------------------
  // Lexical forms
  // ---------------------------------------------------------------------------------------------

  template <class T>
  std::string LexicalOf(
    T value
  )
  {
    const scfa::RRef ref{&value, scfa::RTypeOf<T>()};
    return std::string(ref.GetLexical().view());
  }

  /**
   * Parses `text` into a `T` that starts as `start`; returns whether it was taken and the value after.
   */
  template <class T>
  std::pair<bool, T> Parse(
    const char* const text,
    const T start
  )
  {
    T value = start;
    const scfa::RRef ref{&value, scfa::RTypeOf<T>()};
    const bool taken = ref.SetLexical(text);
    return {taken, value};
  }

  TEST(
    ReflectionPrimitives,
    BoolTextIsTrueOrFalse
  )
  {
    EXPECT_EQ(LexicalOf(true), "true");
    EXPECT_EQ(LexicalOf(false), "false");

    for (const char* const yes : {"1", "true", "TRUE", "yes", "Yes"}) {
      EXPECT_EQ(Parse<bool>(yes, false), (std::pair<bool, bool>{true, true})) << yes;
    }
    for (const char* const no : {"0", "false", "False", "no", "NO"}) {
      EXPECT_EQ(Parse<bool>(no, true), (std::pair<bool, bool>{true, false})) << no;
    }
    for (const char* const bad : {"2", "", "y", "truth", " true"}) {
      EXPECT_EQ(Parse<bool>(bad, true), (std::pair<bool, bool>{false, true})) << bad;
      EXPECT_EQ(Parse<bool>(bad, false), (std::pair<bool, bool>{false, false})) << bad;
    }
  }

  TEST(
    ReflectionPrimitives,
    IntegerTextIsDecimal
  )
  {
    EXPECT_EQ(LexicalOf<char>(-5), "-5");
    EXPECT_EQ(LexicalOf<signed char>(-128), "-128");
    EXPECT_EQ(LexicalOf<unsigned char>(200), "200");
    EXPECT_EQ(LexicalOf<short>(-300), "-300");
    EXPECT_EQ(LexicalOf<unsigned short>(65535), "65535");
    EXPECT_EQ(LexicalOf<int>(INT_MIN), "-2147483648");
    EXPECT_EQ(LexicalOf<int>(0), "0");
    EXPECT_EQ(LexicalOf<unsigned int>(123456u), "123456");
    EXPECT_EQ(LexicalOf<long>(-7L), "-7");
    EXPECT_EQ(LexicalOf<unsigned long>(42UL), "42");
  }

  TEST(
    ReflectionPrimitives,
    DISABLED_UnsignedTextUsesTheBinarysSignedFormat
  )
  {
    // RIntType<T>::GetLexical (RIntegerTypes.cpp) formats with "%lld" after widening, which prints
    // "4294967295". Minimal input: an unsigned int holding 0xFFFFFFFF, or an unsigned long holding
    // 0x80000000.
    EXPECT_EQ(LexicalOf<unsigned int>(0xFFFFFFFFu), "-1");
    EXPECT_EQ(LexicalOf<unsigned long>(0x80000000UL), "-2147483648");
  }

  TEST(
    ReflectionPrimitives,
    IntegerParserTakesDecimalHexAndOctal
  )
  {
    EXPECT_EQ(Parse<int>("123", 0), (std::pair<bool, int>{true, 123}));
    EXPECT_EQ(Parse<int>("-45", 0), (std::pair<bool, int>{true, -45}));
    EXPECT_EQ(Parse<int>("0x1f", 0), (std::pair<bool, int>{true, 31}));
    EXPECT_EQ(Parse<int>("0xff", 0), (std::pair<bool, int>{true, 255}));
    EXPECT_EQ(Parse<int>("-0x10", 0), (std::pair<bool, int>{true, -16}));
    EXPECT_EQ(Parse<int>("017", 0), (std::pair<bool, int>{true, 15}));
    EXPECT_EQ(Parse<int>("0", 9), (std::pair<bool, int>{true, 0}));
    EXPECT_EQ(Parse<int>("2147483647", 0), (std::pair<bool, int>{true, INT_MAX}));
    EXPECT_EQ(Parse<unsigned int>("4294967295", 0u), (std::pair<bool, unsigned int>{true, 0xFFFFFFFFu}));
    EXPECT_EQ(Parse<short>("-300", 0), (std::pair<bool, short>{true, static_cast<short>(-300)}));
    EXPECT_EQ(Parse<unsigned short>("0xbeef", 0), (std::pair<bool, unsigned short>{true, 0xBEEF}));
    EXPECT_EQ(Parse<long>("-99", 0L), (std::pair<bool, long>{true, -99L}));
    EXPECT_EQ(Parse<unsigned long>("077", 0UL), (std::pair<bool, unsigned long>{true, 63UL}));
    EXPECT_EQ(Parse<signed char>("-7", 0), (std::pair<bool, signed char>{true, static_cast<signed char>(-7)}));
    EXPECT_EQ(Parse<char>("65", 0), (std::pair<bool, char>{true, 'A'}));
  }

  TEST(
    ReflectionPrimitives,
    IntegerParserWrapsAtTheTypesWidth
  )
  {
    EXPECT_EQ(Parse<unsigned char>("300", 0), (std::pair<bool, unsigned char>{true, 44}));
    EXPECT_EQ(Parse<signed char>("200", 0), (std::pair<bool, signed char>{true, static_cast<signed char>(-56)}));
    EXPECT_EQ(Parse<unsigned short>("65537", 0), (std::pair<bool, unsigned short>{true, 1}));
  }

  TEST(
    ReflectionPrimitives,
    IntegerParserRefusesOtherTextAndKeepsTheValue
  )
  {
    for (const char* const bad : {"", "-", "08", "0x", "0X10", "12z", "1.5", " 1", "+1", "0xg"}) {
      EXPECT_EQ(Parse<int>(bad, 77), (std::pair<bool, int>{false, 77})) << '"' << bad << '"';
      EXPECT_EQ(Parse<unsigned char>(bad, 7), (std::pair<bool, unsigned char>{false, 7})) << '"' << bad << '"';
    }
  }

  TEST(
    ReflectionPrimitives,
    IntegerParserTakesAnUpperCaseAAsTheBinaryDoes
  )
  {
    // After 'a'..'z' only 'A' passes, and its digit is 'A' - 0x57 = -22.
    EXPECT_EQ(Parse<int>("1A", 0), (std::pair<bool, int>{true, 10 - 22}));
    EXPECT_EQ(Parse<int>("1B", 0), (std::pair<bool, int>{false, 0}));
  }

  TEST(
    ReflectionPrimitives,
    FloatTextIsPrintfF
  )
  {
    EXPECT_EQ(LexicalOf(1.5f), "1.500000");
    EXPECT_EQ(LexicalOf(-0.25f), "-0.250000");
    EXPECT_EQ(LexicalOf(0.0f), "0.000000");
    EXPECT_EQ(LexicalOf(1234567.0f), "1234567.000000");

    EXPECT_EQ(Parse<float>("2.25", 0.0f), (std::pair<bool, float>{true, 2.25f}));
    EXPECT_EQ(Parse<float>("-1e3", 0.0f), (std::pair<bool, float>{true, -1000.0f}));
    EXPECT_EQ(Parse<float>("junk", 5.0f), (std::pair<bool, float>{true, 0.0f}));
    EXPECT_EQ(Parse<float>("3.5abc", 0.0f), (std::pair<bool, float>{true, 3.5f}));
  }

  TEST(
    ReflectionPrimitives,
    StringTextIsTheStringItself
  )
  {
    fa::string text("hello world");
    const scfa::RRef ref{&text, scfa::RTypeOf<fa::string>()};
    EXPECT_EQ(ref.GetLexical().view(), "hello world"sv);
    EXPECT_TRUE(ref.SetLexical("replaced, longer than the small-string buffer of sixteen"));
    EXPECT_EQ(text.view(), "replaced, longer than the small-string buffer of sixteen"sv);
    EXPECT_TRUE(ref.SetLexical(""));
    EXPECT_EQ(text.view(), ""sv);
  }

  // ---------------------------------------------------------------------------------------------
  // Integer value lanes
  // ---------------------------------------------------------------------------------------------

  template <class T>
  void ExpectIntegerLanes(
    const T sample
  )
  {
    scfa::RType* const type = scfa::RTypeOf<T>();
    ASSERT_NE(type->newRefFunc_, nullptr) << type->GetName();
    ASSERT_NE(type->cpyRefFunc_, nullptr) << type->GetName();
    ASSERT_NE(type->ctorRefFunc_, nullptr) << type->GetName();
    ASSERT_NE(type->movRefFunc_, nullptr) << type->GetName();
    ASSERT_NE(type->deleteFunc_, nullptr) << type->GetName();
    ASSERT_NE(type->dtrFunc_, nullptr) << type->GetName();

    scfa::RRef fresh = type->NewRef();
    ASSERT_NE(fresh.mObj, nullptr);
    EXPECT_EQ(fresh.mType, type);
    *static_cast<T*>(fresh.mObj) = sample;

    scfa::RRef copy = type->cpyRefFunc_(&fresh);
    ASSERT_NE(copy.mObj, nullptr);
    EXPECT_NE(copy.mObj, fresh.mObj);
    EXPECT_EQ(copy.mType, type);
    EXPECT_EQ(*static_cast<T*>(copy.mObj), sample);

    T slot{};
    const scfa::RRef moved = type->movRefFunc_(&slot, &fresh);
    EXPECT_EQ(moved.mObj, &slot);
    EXPECT_EQ(moved.mType, type);
    EXPECT_EQ(slot, sample);

    const scfa::RRef constructed = type->ctorRefFunc_(&slot);
    EXPECT_EQ(constructed.mObj, &slot);
    EXPECT_EQ(constructed.mType, type);
    type->dtrFunc_(&slot); // trivially destructible: nothing to undo
    EXPECT_EQ(slot, sample);

    // A source of another type is refused before anything is written.
    float other = 1.0f;
    scfa::RRef wrong{&other, scfa::RTypeOf<float>()};
    EXPECT_THROW((void)type->cpyRefFunc_(&wrong), scfa::BadRefCast);
    EXPECT_THROW((void)type->movRefFunc_(&slot, &wrong), scfa::BadRefCast);
    EXPECT_EQ(slot, sample);

    copy.Delete();
    fresh.Delete();
  }

  TEST(
    ReflectionPrimitives,
    IntegerTypesCreateCopyMoveAndDeleteValues
  )
  {
    ExpectIntegerLanes<char>('x');
    ExpectIntegerLanes<signed char>(-3);
    ExpectIntegerLanes<unsigned char>(250);
    ExpectIntegerLanes<short>(-1234);
    ExpectIntegerLanes<unsigned short>(54321);
    ExpectIntegerLanes<int>(-123456);
    ExpectIntegerLanes<unsigned int>(0xDEADBEEFu);
    ExpectIntegerLanes<long>(-77L);
    ExpectIntegerLanes<unsigned long>(77UL);
  }

  // ---------------------------------------------------------------------------------------------
  // RRef
  // ---------------------------------------------------------------------------------------------

  TEST(
    ReflectionRef,
    AnEmptyRefIsNamedNull
  )
  {
    const scfa::RRef empty;
    EXPECT_EQ(empty.mObj, nullptr);
    EXPECT_EQ(empty.mType, nullptr);
    EXPECT_EQ(empty.GetObject(), nullptr);
    EXPECT_STREQ(empty.GetName(), "null");
    EXPECT_STREQ(empty.GetTypeName(), "null");

    int value = 3;
    const scfa::RRef ref{&value, scfa::RTypeOf<int>()};
    EXPECT_EQ(ref.GetObject(), &value);
    EXPECT_STREQ(ref.GetName(), "int");
    EXPECT_EQ(ref.GetRType(), scfa::RTypeOf<int>());
    EXPECT_EQ(ref.IsIndexed(), nullptr);
    EXPECT_EQ(ref.IsPointer(), nullptr);
    EXPECT_EQ(ref.GetCount(), 0u);
  }

  TEST(
    ReflectionRef,
    TypedConstructorsPickThePrimitiveType
  )
  {
    char c = 'a';
    short s = 1;
    long l = 2;
    signed char sc = 3;
    unsigned short us = 4;
    EXPECT_EQ(scfa::RRef(&c).mType, scfa::RTypeOf<char>());
    EXPECT_EQ(scfa::RRef(&c).mObj, &c);
    EXPECT_EQ(scfa::RRef(&s).mType, scfa::RTypeOf<short>());
    EXPECT_EQ(scfa::RRef(&l).mType, scfa::RTypeOf<long>());
    EXPECT_EQ(scfa::RRef(&sc).mType, scfa::RTypeOf<signed char>());
    EXPECT_EQ(scfa::RRef(&us).mType, scfa::RTypeOf<unsigned short>());
    EXPECT_EQ(scfa::RRef(&us).mObj, &us);

    scfa::ArchiveToken token = scfa::ArchiveToken::NewObjectToken;
    const scfa::RRef tokenRef(&token);
    EXPECT_EQ(tokenRef.mObj, &token);
    EXPECT_STREQ(tokenRef.GetName(), "ArchiveToken");
  }

  TEST(
    ReflectionRef,
    CheckedUpcastsReturnTheirOwnType
  )
  {
    char c = 0;
    short s = 0;
    int i = 0;
    signed char sc = 0;
    unsigned char uc = 0;
    unsigned short us = 0;
    unsigned int ui = 0;
    long l = 0;
    unsigned long ul = 0;
    EXPECT_EQ(scfa::MakeRRef(&c).TryUpcastChar(), &c);
    EXPECT_EQ(scfa::MakeRRef(&s).TryUpcastShort(), &s);
    EXPECT_EQ(scfa::MakeRRef(&i).TryUpcastInt(), &i);
    EXPECT_EQ(scfa::MakeRRef(&sc).TryUpcastSignedChar(), &sc);
    EXPECT_EQ(scfa::MakeRRef(&uc).TryUpcastUnsignedChar(), &uc);
    EXPECT_EQ(scfa::MakeRRef(&us).TryUpcastUnsignedShort(), &us);
    EXPECT_EQ(scfa::MakeRRef(&ui).TryUpcastUnsignedInt(), &ui);
    EXPECT_EQ(scfa::MakeRRef(&l).TryUpcastLong(), &l);
    EXPECT_EQ(scfa::MakeRRef(&ul).TryUpcastUnsignedLong(), &ul);
  }

  std::string CastMessage(
    const std::function<void()>& cast
  )
  {
    try {
      cast();
    } catch (const scfa::BadRefCast& error) {
      return error.what();
    }
    return "(no throw)";
  }

  TEST(
    ReflectionRef,
    ACheckedUpcastOfAnotherTypeThrowsBadRefCast
  )
  {
    float f = 1.0f;
    const scfa::RRef floatRef{&f, scfa::RTypeOf<float>()};
    EXPECT_EQ(
      CastMessage([&] {
      (void)floatRef.TryUpcastInt();
    }),
      "type fault: can't convert float to int"
    );
    EXPECT_EQ(
      CastMessage([&] {
      (void)floatRef.TryUpcastChar();
    }),
      "type fault: can't convert float to char"
    );
    EXPECT_EQ(
      CastMessage([&] {
      (void)floatRef.TryUpcastShort();
    }),
      "type fault: can't convert float to short"
    );
    EXPECT_EQ(
      CastMessage([&] {
      (void)floatRef.TryUpcastUnsignedLong();
    }),
      "type fault: can't convert float to unsigned long"
    );

    int i = 0;
    const scfa::RRef intRef{&i, scfa::RTypeOf<int>()};
    EXPECT_EQ(
      CastMessage([&] {
      (void)intRef.TryUpcastLong();
    }),
      "type fault: can't convert int to long"
    );
    EXPECT_EQ(
      CastMessage([&] {
      (void)intRef.TryUpcastUnsignedInt();
    }),
      "type fault: can't convert int to unsigned int"
    );
    EXPECT_EQ(
      CastMessage([&] {
      (void)intRef.TryUpcastSignedChar();
    }),
      "type fault: can't convert int to signed char"
    );
    EXPECT_EQ(
      CastMessage([&] {
      (void)intRef.TryUpcastUnsignedChar();
    }),
      "type fault: can't convert int to unsigned char"
    );
    EXPECT_EQ(
      CastMessage([&] {
      (void)intRef.TryUpcastUnsignedShort();
    }),
      "type fault: can't convert int to unsigned short"
    );

    const scfa::RRef untyped{&i, nullptr};
    EXPECT_EQ(
      CastMessage([&] {
      (void)untyped.TryUpcastInt();
    }),
      "type fault: can't convert null to int"
    );
  }

  TEST(
    ReflectionRef,
    BadRefCastMessages
  )
  {
    EXPECT_STREQ(scfa::BadRefCast("plain").what(), "plain");
    EXPECT_STREQ(scfa::BadRefCast(nullptr, "A", "B").what(), "type fault: can't convert A to B");
    EXPECT_STREQ(scfa::BadRefCast("cast ", "A", "B").what(), "cast A to B");
    EXPECT_STREQ(scfa::BadRefCast(nullptr, nullptr, nullptr).what(), "type fault: can't convert  to ");
    const std::runtime_error source("from runtime");
    EXPECT_STREQ(scfa::BadRefCast(source).what(), "from runtime");
    const scfa::BadRefCast asBase("x");
    EXPECT_NE(dynamic_cast<const std::runtime_error*>(&asBase), nullptr);
  }

  TEST(
    ReflectionRef,
    SerializationErrorMessages
  )
  {
    EXPECT_STREQ(scfa::SerializationError("broken archive").what(), "broken archive");
    EXPECT_STREQ(scfa::SerializationError(std::runtime_error("wrapped")).what(), "wrapped");
    try {
      throw scfa::SerializationError("thrown");
    } catch (const std::runtime_error& error) {
      EXPECT_STREQ(error.what(), "thrown");
    }
  }

  TEST(
    ReflectionRef,
    DeleteOfANullObjectDoesNothing
  )
  {
    scfa::RRef none{nullptr, scfa::RTypeOf<int>()};
    none.Delete();
    scfa::RRef fresh = scfa::RTypeOf<int>()->NewRef();
    *static_cast<int*>(fresh.mObj) = 5;
    fresh.Delete(); // through int's delete lane
  }

  // ---------------------------------------------------------------------------------------------
  // RRef adapters (ReflectionRefAdapters.cpp)
  // ---------------------------------------------------------------------------------------------

  TEST(
    ReflectionRefAdapters,
    ValueAdaptersKeepTheObject
  )
  {
    scfa::RRef out{};
    int i = 1;
    EXPECT_EQ(scfa::PackRRef_int(&out, &i), &out);
    EXPECT_EQ(out.mObj, &i);
    EXPECT_STREQ(out.GetName(), "int");

    bool b = true;
    EXPECT_EQ(scfa::PackRRef_bool(&out, &b), &out);
    EXPECT_EQ(out.mObj, &b);
    EXPECT_STREQ(out.GetName(), "bool");
    EXPECT_EQ(out.GetLexical().view(), "true"sv);

    unsigned int ui = 2;
    EXPECT_EQ(scfa::AssignUIntRef(&out, &ui), &out);
    EXPECT_EQ(out.mObj, &ui);
    EXPECT_STREQ(out.GetName(), "unsigned int");

    unsigned long ul = 3;
    EXPECT_EQ(scfa::AssignULongRef(&out, &ul), &out);
    EXPECT_EQ(out.mObj, &ul);
    EXPECT_STREQ(out.GetName(), "unsigned long");

    scfa::ArchiveToken token = scfa::ArchiveToken::ObjectStart;
    const scfa::RRef tokenRef = scfa::RRef_ArchiveToken(&token);
    EXPECT_EQ(tokenRef.mObj, &token);
    EXPECT_EQ(tokenRef.GetLexical().view(), "OBJECT_START"sv);
  }

  struct AdapterCase
  {
    const char* adapter;
    const char* typeName;
    std::function<scfa::RRef*(scfa::RRef*)> call;
  };

  std::vector<AdapterCase> NullObjectCases()
  {
    // clang-format off
    return {
      {"RRef_CFootPlantManipulator", "CFootPlantManipulator", [](scfa::RRef* o) { return scfa::RRef_CFootPlantManipulator(o, nullptr); }},
      {"AssignCFootPlantManipulatorRef", "CFootPlantManipulator", [](scfa::RRef* o) { return scfa::AssignCFootPlantManipulatorRef(o, nullptr); }},
      {"RRef_CRotateManipulator", "CRotateManipulator", [](scfa::RRef* o) { return scfa::RRef_CRotateManipulator(o, nullptr); }},
      {"RRef_CStorageManipulator", "CStorageManipulator", [](scfa::RRef* o) { return scfa::RRef_CStorageManipulator(o, nullptr); }},
      {"RRef_CThrustManipulator", "CThrustManipulator", [](scfa::RRef* o) { return scfa::RRef_CThrustManipulator(o, nullptr); }},
      {"PackRRef_CAcquireTargetTask_P", "CAcquireTargetTask*", [](scfa::RRef* o) { return scfa::PackRRef_CAcquireTargetTask_P(o, nullptr); }},
      {"RRef_CEffectManagerImpl", "CEffectManagerImpl", [](scfa::RRef* o) { return scfa::RRef_CEffectManagerImpl(o, nullptr); }},
      {"PackRRef_CEffectManagerImpl", "CEffectManagerImpl", [](scfa::RRef* o) { return scfa::PackRRef_CEffectManagerImpl(o, nullptr); }},
      {"PackRRef_IEffect", "IEffect", [](scfa::RRef* o) { return scfa::PackRRef_IEffect(o, nullptr); }},
      {"PackRRef_CEfxBeam", "CEfxBeam", [](scfa::RRef* o) { return scfa::PackRRef_CEfxBeam(o, nullptr); }},
      {"PackRRef_CountedPtr_CParticleTexture", "CountedPtr<CParticleTexture>", [](scfa::RRef* o) { return scfa::PackRRef_CountedPtr_CParticleTexture(o, nullptr); }},
      {"PackRRef_SEfxCurve", "SEfxCurve", [](scfa::RRef* o) { return scfa::PackRRef_SEfxCurve(o, nullptr); }},
      {"RRef_CEfxEmitter", "CEfxEmitter", [](scfa::RRef* o) { return scfa::RRef_CEfxEmitter(o, nullptr); }},
      {"PackRRef_CEfxEmitter", "CEfxEmitter", [](scfa::RRef* o) { return scfa::PackRRef_CEfxEmitter(o, nullptr); }},
      {"RRef_CEfxTrailEmitter", "CEfxTrailEmitter", [](scfa::RRef* o) { return scfa::RRef_CEfxTrailEmitter(o, nullptr); }},
      {"PackRRef_CEfxTrailEmitter", "CEfxTrailEmitter", [](scfa::RRef* o) { return scfa::PackRRef_CEfxTrailEmitter(o, nullptr); }},
      {"PackRRef_IEffect_P", "IEffect*", [](scfa::RRef* o) { return scfa::PackRRef_IEffect_P(o, nullptr); }},
      {"AssignCollisionBeamEntityRef", "CollisionBeamEntity", [](scfa::RRef* o) { return scfa::AssignCollisionBeamEntityRef(o, nullptr); }},
      {"PackRRef_Prop", "Prop", [](scfa::RRef* o) { return scfa::PackRRef_Prop(o, nullptr); }},
      {"PackRRef_Entity_P", "Entity*", [](scfa::RRef* o) { return scfa::PackRRef_Entity_P(o, nullptr); }},
      {"PackRRef_WeakPtr_Entity", "WeakPtr<Entity>", [](scfa::RRef* o) { return scfa::PackRRef_WeakPtr_Entity(o, nullptr); }},
      {"AssignEntityDBRef", "EntityDB", [](scfa::RRef* o) { return scfa::AssignEntityDBRef(o, nullptr); }},
      {"PackRRef_SPhysConstantsA", "SPhysConstants", [](scfa::RRef* o) { return scfa::PackRRef_SPhysConstantsA(o, nullptr); }},
      {"PackRRef_SPhysConstantsB", "SPhysConstants", [](scfa::RRef* o) { return scfa::PackRRef_SPhysConstantsB(o, nullptr); }},
      {"AssignSPhysBodyRef", "SPhysBody", [](scfa::RRef* o) { return scfa::AssignSPhysBodyRef(o, nullptr); }},
      {"PackRRef_Unit", "Unit", [](scfa::RRef* o) { return scfa::PackRRef_Unit(o, nullptr); }},
      {"PackRRef_IUnit", "IUnit", [](scfa::RRef* o) { return scfa::PackRRef_IUnit(o, nullptr); }},
      {"PackRRef_WeakPtr_IUnit", "WeakPtr<IUnit>", [](scfa::RRef* o) { return scfa::PackRRef_WeakPtr_IUnit(o, nullptr); }},
      {"PackRRef_PathQueue", "PathQueue", [](scfa::RRef* o) { return scfa::PackRRef_PathQueue(o, nullptr); }},
      {"RRef_MotorSinkAway", "MotorSinkAway", [](scfa::RRef* o) { return scfa::RRef_MotorSinkAway(o, nullptr); }},
      {"PackRRef_RBlueprint", "RBlueprint", [](scfa::RRef* o) { return scfa::PackRRef_RBlueprint(o, nullptr); }},
      {"AssignRRuleGameRulesRef", "RRuleGameRules", [](scfa::RRef* o) { return scfa::AssignRRuleGameRulesRef(o, nullptr); }},
      {"AssignSRuleFootprintsBlueprintRef", "SRuleFootprintsBlueprint", [](scfa::RRef* o) { return scfa::AssignSRuleFootprintsBlueprintRef(o, nullptr); }},
      {"PackRRef_ResourceDeposit", "ResourceDeposit", [](scfa::RRef* o) { return scfa::PackRRef_ResourceDeposit(o, nullptr); }},
      {"PackRRef_REmitterBlueprint", "REmitterBlueprint", [](scfa::RRef* o) { return scfa::PackRRef_REmitterBlueprint(o, nullptr); }},
      {"PackRRef_RBeamBlueprint", "RBeamBlueprint", [](scfa::RRef* o) { return scfa::PackRRef_RBeamBlueprint(o, nullptr); }},
      {"PackRRef_RTrailBlueprint", "RTrailBlueprint", [](scfa::RRef* o) { return scfa::PackRRef_RTrailBlueprint(o, nullptr); }},
      {"AssignEntityCategoryRef", "EntityCategory", [](scfa::RRef* o) { return scfa::AssignEntityCategoryRef(o, nullptr); }},
      {"AssignCOGridRef", "COGrid", [](scfa::RRef* o) { return scfa::AssignCOGridRef(o, nullptr); }},
      {"PackRRef_CArmyImpl", "CArmyImpl", [](scfa::RRef* o) { return scfa::PackRRef_CArmyImpl(o, nullptr); }},
      {"PackRRef_SimArmy_P", "SimArmy*", [](scfa::RRef* o) { return scfa::PackRRef_SimArmy_P(o, nullptr); }},
      {"PackRRef_SimArmy", "SimArmy", [](scfa::RRef* o) { return scfa::PackRRef_SimArmy(o, nullptr); }},
      {"PackRRef_LaunchInfoNew", "LaunchInfoNew", [](scfa::RRef* o) { return scfa::PackRRef_LaunchInfoNew(o, nullptr); }},
      {"RRef_ArmyLaunchInfo", "ArmyLaunchInfo", [](scfa::RRef* o) { return scfa::RRef_ArmyLaunchInfo(o, nullptr); }},
      {"PackRRef_ArmyLaunchInfo", "ArmyLaunchInfo", [](scfa::RRef* o) { return scfa::PackRRef_ArmyLaunchInfo(o, nullptr); }},
      {"PackRRef_CSimResources", "CSimResources", [](scfa::RRef* o) { return scfa::PackRRef_CSimResources(o, nullptr); }},
      {"PackRRef_CAiBrain", "CAiBrain", [](scfa::RRef* o) { return scfa::PackRRef_CAiBrain(o, nullptr); }},
      {"RRef_SAssignedLocInfo", "SAssignedLocInfo", [](scfa::RRef* o) { return scfa::RRef_SAssignedLocInfo(o, nullptr); }},
      {"PackRRef_SAssignedLocInfo", "SAssignedLocInfo", [](scfa::RRef* o) { return scfa::PackRRef_SAssignedLocInfo(o, nullptr); }},
      {"RRef_SPickUpInfo", "SPickUpInfo", [](scfa::RRef* o) { return scfa::RRef_SPickUpInfo(o, nullptr); }},
      {"PackRRef_CUnitCommand", "CUnitCommand", [](scfa::RRef* o) { return scfa::PackRRef_CUnitCommand(o, nullptr); }},
      {"PackRRef_CUnitCommand_P", "CUnitCommand*", [](scfa::RRef* o) { return scfa::PackRRef_CUnitCommand_P(o, nullptr); }},
      {"PackRRef_WeakPtr_CUnitCommand", "WeakPtr<CUnitCommand>", [](scfa::RRef* o) { return scfa::PackRRef_WeakPtr_CUnitCommand(o, nullptr); }},
      {"PackRRef_CUnitCommandQueue", "CUnitCommandQueue", [](scfa::RRef* o) { return scfa::PackRRef_CUnitCommandQueue(o, nullptr); }},
      {"PackRRef_UnitWeapon", "UnitWeapon", [](scfa::RRef* o) { return scfa::PackRRef_UnitWeapon(o, nullptr); }},
      {"RRef_UnitWeaponInfo", "UnitWeaponInfo", [](scfa::RRef* o) { return scfa::RRef_UnitWeaponInfo(o, nullptr); }},
      {"PackRRef_UnitWeapon_P", "UnitWeapon*", [](scfa::RRef* o) { return scfa::PackRRef_UnitWeapon_P(o, nullptr); }},
      {"AssignIdPoolRef", "IdPool", [](scfa::RRef* o) { return scfa::AssignIdPoolRef(o, nullptr); }},
      {"RRef_SOffsetInfo", "SOffsetInfo", [](scfa::RRef* o) { return scfa::RRef_SOffsetInfo(o, nullptr); }},
      {"PackRRef_SOffsetInfo", "SOffsetInfo", [](scfa::RRef* o) { return scfa::PackRRef_SOffsetInfo(o, nullptr); }},
      {"AssignHPathCellRef", "HPathCell", [](scfa::RRef* o) { return scfa::AssignHPathCellRef(o, nullptr); }},
      {"AssignCArmyStatItemPointerRef", "CArmyStatItem*", [](scfa::RRef* o) { return scfa::AssignCArmyStatItemPointerRef(o, nullptr); }},
      {"PackRRef_CEconomyEvent_P", "CEconomyEvent*", [](scfa::RRef* o) { return scfa::PackRRef_CEconomyEvent_P(o, nullptr); }},
      {"AssignCEconomyEventRef", "CEconomyEvent", [](scfa::RRef* o) { return scfa::AssignCEconomyEventRef(o, nullptr); }},
      {"PackRRef_CDecalBuffer", "CDecalBuffer", [](scfa::RRef* o) { return scfa::PackRRef_CDecalBuffer(o, nullptr); }},
      {"PackRRef_CDecalHandle_P", "CDecalHandle*", [](scfa::RRef* o) { return scfa::PackRRef_CDecalHandle_P(o, nullptr); }},
      {"PackRRef_CDecalHandle", "CDecalHandle", [](scfa::RRef* o) { return scfa::PackRRef_CDecalHandle(o, nullptr); }},
      {"PackRRef_CAiAttackerImpl", "CAiAttackerImpl", [](scfa::RRef* o) { return scfa::PackRRef_CAiAttackerImpl(o, nullptr); }},
      {"PackRRef_CAiTransportImpl", "CAiTransportImpl", [](scfa::RRef* o) { return scfa::PackRRef_CAiTransportImpl(o, nullptr); }},
      {"PackRRef_CAiSteeringImpl", "CAiSteeringImpl", [](scfa::RRef* o) { return scfa::PackRRef_CAiSteeringImpl(o, nullptr); }},
      {"PackRRef_CAiSiloBuildImpl", "CAiSiloBuildImpl", [](scfa::RRef* o) { return scfa::PackRRef_CAiSiloBuildImpl(o, nullptr); }},
      {"PackRRef_SAiReservedTransportBone", "SAiReservedTransportBone", [](scfa::RRef* o) { return scfa::PackRRef_SAiReservedTransportBone(o, nullptr); }},
      {"PackRRef_SAttachPoint", "SAttachPoint", [](scfa::RRef* o) { return scfa::PackRRef_SAttachPoint(o, nullptr); }},
      {"PackRRef_SPointVector", "SPointVector", [](scfa::RRef* o) { return scfa::PackRRef_SPointVector(o, nullptr); }},
      {"PackRRef_RDebugNavPath", "RDebugNavPath", [](scfa::RRef* o) { return scfa::PackRRef_RDebugNavPath(o, nullptr); }},
      {"PackRRef_RDebugNavWaypoints", "RDebugNavWaypoints", [](scfa::RRef* o) { return scfa::PackRRef_RDebugNavWaypoints(o, nullptr); }},
      {"PackRRef_RDebugNavSteering", "RDebugNavSteering", [](scfa::RRef* o) { return scfa::PackRRef_RDebugNavSteering(o, nullptr); }},
      {"PackRRef_RDebugWeapons", "RDebugWeapons", [](scfa::RRef* o) { return scfa::PackRRef_RDebugWeapons(o, nullptr); }},
      {"AssignCIntelRef", "CIntel", [](scfa::RRef* o) { return scfa::AssignCIntelRef(o, nullptr); }},
      {"AssignCIntelPosHandleRef", "CIntelPosHandle", [](scfa::RRef* o) { return scfa::AssignCIntelPosHandleRef(o, nullptr); }},
      {"AssignPositionHistoryRef", "PositionHistory", [](scfa::RRef* o) { return scfa::AssignPositionHistoryRef(o, nullptr); }},
      {"PackRRef_CUnitMotion", "CUnitMotion", [](scfa::RRef* o) { return scfa::PackRRef_CUnitMotion(o, nullptr); }},
      {"PackRRef_Shield", "Shield", [](scfa::RRef* o) { return scfa::PackRRef_Shield(o, nullptr); }},
      {"PackRRef_Shield_P", "Shield*", [](scfa::RRef* o) { return scfa::PackRRef_Shield_P(o, nullptr); }},
      {"AssignCRandomStreamRef", "CRandomStream", [](scfa::RRef* o) { return scfa::AssignCRandomStreamRef(o, nullptr); }},
      {"AssignCPlatoonRef", "CPlatoon", [](scfa::RRef* o) { return scfa::AssignCPlatoonRef(o, nullptr); }},
      {"AssignTableRef", "Table", [](scfa::RRef* o) { return scfa::AssignTableRef(o, nullptr); }},
    };
    // clang-format on
  }

  TEST(
    ReflectionRefAdapters,
    NullObjectsKeepTheDeclaredType
  )
  {
    for (const AdapterCase& adapter : NullObjectCases()) {
      scfa::RRef out{reinterpret_cast<void*>(0x1), nullptr}; // overwritten
      EXPECT_EQ(adapter.call(&out), &out) << adapter.adapter;
      EXPECT_EQ(out.mObj, nullptr) << adapter.adapter;
      ASSERT_NE(out.mType, nullptr) << adapter.adapter;
      EXPECT_STREQ(out.GetName(), adapter.typeName) << adapter.adapter;
    }
  }

  template <class E>
  void ExpectEnumAdapter(
    const char* const adapter,
    scfa::RRef* (*const call)(scfa::RRef*, E*),
    const char* const typeName
  )
  {
    E value = static_cast<E>(0);
    scfa::RRef out{};
    EXPECT_EQ(call(&out, &value), &out) << adapter;
    EXPECT_EQ(out.mObj, &value) << adapter;
    ASSERT_NE(out.mType, nullptr) << adapter;
    EXPECT_STREQ(out.GetName(), typeName) << adapter;
    EXPECT_NE(out.mType->IsEnumType(), nullptr) << adapter;
    EXPECT_EQ(out.mType->size_, 4) << adapter;
  }

  TEST(
    ReflectionRefAdapters,
    EnumAdaptersPointAtTheEnumType
  )
  {
    ExpectEnumAdapter("AssignESTITargetTypeRef", &scfa::AssignESTITargetTypeRef, "ESTITargetType");
    ExpectEnumAdapter("AssignESquadClassRef", &scfa::AssignESquadClassRef, "ESquadClass");
    ExpectEnumAdapter("AssignEUnitCommandTypeRefPrimary", &scfa::AssignEUnitCommandTypeRefPrimary, "EUnitCommandType");
    ExpectEnumAdapter(
      "AssignEUnitCommandTypeRefSecondary", &scfa::AssignEUnitCommandTypeRefSecondary, "EUnitCommandType"
    );
    ExpectEnumAdapter("PackRRef_EUnitState", &scfa::PackRRef_EUnitState, "EUnitState");
    ExpectEnumAdapter("PackRRef_EFireState", &scfa::PackRRef_EFireState, "EFireState");
    ExpectEnumAdapter("AssignESpecialFileTypeRefAdapter", &scfa::AssignESpecialFileTypeRefAdapter, "ESpecialFileType");
    ExpectEnumAdapter("AssignEGenericIconTypeRef", &scfa::AssignEGenericIconTypeRef, "EGenericIconType");
#if SCFA_PLATFORM_WINDOWS
    ExpectEnumAdapter("AssignEMauiScrollAxisRef", &scfa::AssignEMauiScrollAxisRef, "EMauiScrollAxis");
    ExpectEnumAdapter("AssignEMauiEventTypeRef", &scfa::AssignEMauiEventTypeRef, "EMauiEventType");
#endif
  }

  /**
   * REF_EnumNameCacheEnabled: every name, its other spellings, joined names and bad names parse to the same value and
   * the same result with the memo off and on, the second of two parses in a row coming from the memo.
   */
  TEST(
    ReflectionEnums,
    NameMemoGivesTheScanValue
  )
  {
    moho::EUnitState probe{};
    scfa::RRef typeRef{};
    (void)scfa::PackRRef_EUnitState(&typeRef, &probe);
    const scfa::REnumType* const enumType = typeRef.mType->IsEnumType();
    ASSERT_NE(enumType, nullptr);

    std::vector<std::string> texts;
    const auto& options = enumType->GetEnumOptions();
    for (const scfa::REnumType::ROptionValue* it = options.begin(); it != options.end(); ++it) {
      const std::string name = it->mName != nullptr ? it->mName : "";
      std::string lower = name;
      for (char& c : lower) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
      }
      texts.push_back(name);
      texts.push_back(lower);
      texts.push_back(name + "|" + (options.begin()->mName != nullptr ? options.begin()->mName : ""));
    }
    for (const char* const odd :
         {"", "NoSuchState", "7", "3|4", "a name longer than the forty characters of a memo slot"}) {
      texts.emplace_back(odd);
    }

    const auto parseAll = [&] {
      std::vector<std::pair<bool, int>> results;
      for (const std::string& text : texts) {
        // Twice in a row: with the memo on, the second parse of a name that parsed comes from the memo.
        for (int pass = 0; pass < 2; ++pass) {
          int value = -12345;
          const scfa::RRef ref{&value, typeRef.mType};
          const bool taken = ref.SetLexical(text.c_str());
          results.emplace_back(taken, value);
        }
      }
      return results;
    };

    const bool* const saved = scfa::REF_EnumNameCacheEnabled;
    bool enabled = false;
    scfa::REF_EnumNameCacheEnabled = &enabled;
    const auto scanned = parseAll();
    enabled = true;
    const auto first = parseAll();
    const auto second = parseAll();
    scfa::REF_EnumNameCacheEnabled = saved;

    EXPECT_EQ(first, scanned);
    EXPECT_EQ(second, scanned);
    EXPECT_GT(options.size(), 10u);
  }

  /**
   * A freed block is soon handed out again, so a type that only destroys its objects takes a new address for each.
   */
  TEST(
    ReflectionRefs,
    DeletingAReconDatabaseGivesItsMemoryBack
  )
  {
#if __has_feature(address_sanitizer)
    GTEST_SKIP() << "cannot work here: AddressSanitizer keeps freed blocks, so each object gets a new address";
#endif
    constexpr std::size_t kRounds = 500;
    scfa::RType* const type = scfa::RTypeOf<moho::CAiReconDBImpl>();
    std::set<const void*> addresses;
    for (std::size_t round = 0; round != kRounds; ++round) {
      scfa::RRef fresh = type->NewRef();
      ASSERT_NE(fresh.mObj, nullptr);
      addresses.insert(fresh.mObj);
      fresh.Delete();
    }
    EXPECT_LT(addresses.size(), kRounds / 2);
  }
} // namespace
