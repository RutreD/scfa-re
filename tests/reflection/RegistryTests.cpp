// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The reflection type registry (Reflection.cpp, ReflectionTypes.cpp): registration by type_info and by name, the
// one-time Init of a looked-up type, field tables sorted by name, bases flattened into the field table at their
// offset, base relations and the offset to a base, and enum types (REnumType).
//
// The expected offsets come from the compiler's own layout of the test types (offsetof, static_cast to a base), so
// they hold on x86 and x64 alike.

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <typeinfo>
#include <utility>
#include <vector>
#include <gtest/gtest.h>
#include <gtest/gtest-spi.h>

#include "scfa/core/containers/Rect2.h"
#include "scfa/core/reflection/BadRefCast.h"
#include "scfa/core/reflection/Reflection.h"
#include "moho/entity/Entity.h"
#include "moho/entity/Prop.h"
#include "moho/unit/core/Unit.h"

#if SCFA_PLATFORM_WINDOWS
#include "moho/ui/UiStateTypes.h"
#endif

namespace scfa_reflection_tests
{
  struct ReflBase
  {
    int a = 0;
    float b = 0.0f;
  };

  struct ReflOther
  {
    int c = 0;
  };

  struct ReflDerived : ReflBase, ReflOther
  {
    int d = 0;
  };

  struct ReflPad
  {
    double pad = 0.0;
  };

  struct ReflGrand : ReflPad, ReflDerived
  {
    int e = 0;
  };

  struct ReflLeft : ReflBase
  {};

  struct ReflRight : ReflBase
  {};

  struct ReflDiamond : ReflLeft, ReflRight
  {};

  struct ReflSorted
  {
    int zeta = 0;
    int alpha = 0;
    int mid = 0;
  };

  struct ReflCounted
  {
    int value = 0;
  };

  /**
   * A type that no test but `RegisterAllTypesFinishesEveryPreregisteredType` makes known. Its descriptor is made inside
   * that test: beside the others the program's set-up would register it first, and the test would show nothing.
   */
  struct ReflLate
  {
    int value;
  };

  struct ReflNeverRegistered
  {};

  enum ReflFlags : std::int32_t
  {
    TF_Alpha = 1,
    TF_Beta = 2,
    TF_Gamma = 4,
  };
} // namespace scfa_reflection_tests

namespace
{
  using namespace scfa_reflection_tests;
  using namespace std::string_view_literals;

  int gCountedInits = 0;

  /**
   * A test type: its name, its size and whatever `AddMembers` registers, then `Finish`.
   */
  template <class T>
  class TestTypeInfo final : public scfa::RType
  {
  public:
    using AddMembersFn = void (*)(scfa::RType&);

    TestTypeInfo(
      const char* const name,
      const AddMembersFn addMembers
    )
      : mName(name)
      , mAddMembers(addMembers)
    {
      scfa::PreRegisterRType(typeid(T), this);
    }

    [[nodiscard]] const char* GetName() const override
    {
      return mName;
    }

    void Init() override
    {
      size_ = static_cast<int>(sizeof(T));
      scfa::RType::Init();
      mAddMembers(*this);
      Finish();
    }

  private:
    const char* mName;
    AddMembersFn mAddMembers;
  };

  template <class Derived, class Base>
  void AddTestBase(
    scfa::RType& type
  )
  {
    scfa::RType* const base = scfa::RTypeOf<Base>();
    type.AddBase(scfa::RField{base->GetName(), base, scfa::BaseSubobjectOffset<Derived, Base>()});
  }

  TestTypeInfo<ReflBase> gBaseType("scfa_reflection_tests::ReflBase", [](scfa::RType& type) {
    type.AddField<int>("a", offsetof(ReflBase, a));
    type.AddField<float>("b", offsetof(ReflBase, b), 3, "the b field");
  });

  TestTypeInfo<ReflOther> gOtherType("scfa_reflection_tests::ReflOther", [](scfa::RType& type) {
    type.AddField<int>("c", offsetof(ReflOther, c));
  });

  TestTypeInfo<ReflDerived> gDerivedType("scfa_reflection_tests::ReflDerived", [](scfa::RType& type) {
    AddTestBase<ReflDerived, ReflBase>(type);
    AddTestBase<ReflDerived, ReflOther>(type);
    type.AddField<int>("d", offsetof(ReflDerived, d));
  });

  TestTypeInfo<ReflPad> gPadType("scfa_reflection_tests::ReflPad", [](scfa::RType&) {});

  TestTypeInfo<ReflGrand> gGrandType("scfa_reflection_tests::ReflGrand", [](scfa::RType& type) {
    AddTestBase<ReflGrand, ReflPad>(type);
    AddTestBase<ReflGrand, ReflDerived>(type);
  });

  TestTypeInfo<ReflLeft> gLeftType("scfa_reflection_tests::ReflLeft", [](scfa::RType& type) {
    AddTestBase<ReflLeft, ReflBase>(type);
  });

  TestTypeInfo<ReflRight> gRightType("scfa_reflection_tests::ReflRight", [](scfa::RType& type) {
    AddTestBase<ReflRight, ReflBase>(type);
  });

  TestTypeInfo<ReflDiamond> gDiamondType("scfa_reflection_tests::ReflDiamond", [](scfa::RType& type) {
    AddTestBase<ReflDiamond, ReflLeft>(type);
    AddTestBase<ReflDiamond, ReflRight>(type);
  });

  TestTypeInfo<ReflSorted> gSortedType("scfa_reflection_tests::ReflSorted", [](scfa::RType& type) {
    type.AddField<int>("zeta", offsetof(ReflSorted, zeta));
    type.AddField<int>("alpha", offsetof(ReflSorted, alpha));
    type.AddField<int>("mid", offsetof(ReflSorted, mid));
  });

  class FlagsTypeInfo final : public scfa::REnumType
  {
  public:
    FlagsTypeInfo()
    {
      scfa::PreRegisterRType(typeid(ReflFlags), this);
    }

    [[nodiscard]] const char* GetName() const override
    {
      return "scfa_reflection_tests::ReflFlags";
    }

    void Init() override
    {
      size_ = static_cast<int>(sizeof(ReflFlags));
      scfa::RType::Init();
      mPrefix = "TF_";
      AddEnum(StripPrefix("TF_Alpha"), TF_Alpha);
      AddEnum(StripPrefix("TF_Beta"), TF_Beta);
      AddEnum(StripPrefix("TF_Gamma"), TF_Gamma);
      Finish();
    }
  };

  FlagsTypeInfo gFlagsType;

  /**
   * A type named in the scfa namespace, for the lookup of names a save wrote under the old gpg namespace.
   */
  struct RenamedNamespaceProbe
  {
    int value;
  };

  class RenamedNamespaceProbeTypeInfo final : public scfa::RType
  {
  public:
    RenamedNamespaceProbeTypeInfo()
    {
      scfa::PreRegisterRType(typeid(RenamedNamespaceProbe), this);
    }

    [[nodiscard]] const char* GetName() const override
    {
      return "scfa::RegistryTestsRenamedNamespaceProbe";
    }

    void Init() override
    {
      size_ = static_cast<int>(sizeof(RenamedNamespaceProbe));
      scfa::RType::Init();
      Finish();
    }
  };

  RenamedNamespaceProbeTypeInfo gRenamedNamespaceProbeType;

  /**
   * A type that is not preregistered, for the checks a registered one can no longer take.
   */
  class LooseType final : public scfa::RType
  {
  public:
    [[nodiscard]] const char* GetName() const override
    {
      return "scfa_reflection_tests::Loose";
    }
  };

  std::vector<std::string> FieldNames(
    const scfa::RType* const type
  )
  {
    std::vector<std::string> names;
    for (const scfa::RField& field : type->fields_) {
      names.emplace_back(field.mName);
    }
    return names;
  }

  // ---------------------------------------------------------------------------------------------
  // The registry
  // ---------------------------------------------------------------------------------------------

  template <class T>
  void ExpectPrimitive(
    const char* const name
  )
  {
    scfa::RType* const type = scfa::RTypeOf<T>();
    ASSERT_NE(type, nullptr) << name;
    EXPECT_STREQ(type->GetName(), name);
    EXPECT_EQ(type->size_, static_cast<int>(sizeof(T))) << name;
    EXPECT_TRUE(type->finished_) << name;
    EXPECT_TRUE(type->initFinished_) << name;
    EXPECT_EQ(scfa::REF_FindTypeNamed(name), type) << name;
    EXPECT_EQ(scfa::LookupRType(typeid(T)), type) << name;
    EXPECT_EQ(type->IsEnumType(), nullptr) << name;
    EXPECT_EQ(type->IsIndexed(), nullptr) << name;
    EXPECT_EQ(type->IsPointer(), nullptr) << name;
  }

  TEST(
    ReflectionRegistry,
    PrimitiveTypesHaveTheBinarysNames
  )
  {
    // The names the type infos return (boolTypeInfo, stringTypeInfo): a saved archive
    // names its types by these strings.
    ExpectPrimitive<bool>("bool");
    ExpectPrimitive<char>("char");
    ExpectPrimitive<signed char>("signed char");
    ExpectPrimitive<unsigned char>("unsigned char");
    ExpectPrimitive<short>("short");
    ExpectPrimitive<unsigned short>("unsigned short");
    ExpectPrimitive<int>("int");
    ExpectPrimitive<unsigned int>("unsigned int");
    ExpectPrimitive<long>("long");
    ExpectPrimitive<unsigned long>("unsigned long");
    ExpectPrimitive<float>("float");
    ExpectPrimitive<fa::string>("string");
  }

  TEST(
    ReflectionRegistry,
    OldBoostPointerNamesBecomeTheCurrentOnes
  )
  {
    const auto current = [](const char* const name) {
      return std::string(scfa::REF_CurrentTypeName(name).c_str());
    };
    EXPECT_EQ(current("boost::shared_ptr<Moho::CIntelGrid>"), "shared_ptr<Moho::CIntelGrid>");
    EXPECT_EQ(current("boost::weak_ptr<Moho::INetNATTraversalProvider>"), "weak_ptr<Moho::INetNATTraversalProvider>");
    // Containers wrap their element's name, so the old names also sit inside other names.
    EXPECT_EQ(current("list<boost::shared_ptr<Moho::STrigger>>"), "list<shared_ptr<Moho::STrigger>>");
    EXPECT_EQ(
      current("vector<boost::shared_ptr<boost::weak_ptr<Moho::Entity>>>"), "vector<shared_ptr<weak_ptr<Moho::Entity>>>"
    );
    // Anything else comes back as it was.
    EXPECT_EQ(current("shared_ptr<Moho::CIntelGrid>"), "shared_ptr<Moho::CIntelGrid>");
    EXPECT_EQ(current("Moho::Entity"), "Moho::Entity");
    EXPECT_EQ(current("boost::thread"), "boost::thread");
    EXPECT_EQ(current(""), "");
    EXPECT_EQ(current(nullptr), "");
    EXPECT_EQ(current("std::string"), "string");
    EXPECT_EQ(current("vector<std::string>"), "vector<string>");
    EXPECT_EQ(current("std::stringstream"), "std::stringstream");
    EXPECT_EQ(current("Moho::std::string_view"), "Moho::std::string_view");
    EXPECT_EQ(scfa::REF_FindTypeNamed("std::string"), scfa::RTypeOf<fa::string>());
    EXPECT_EQ(current("TStr"), "TString");
    EXPECT_EQ(current("map<TStr,int>"), "map<TString,int>");
    EXPECT_EQ(current("TString"), "TString");
    EXPECT_EQ(current("TStrings"), "TStrings");
    EXPECT_EQ(current("gpg::MemBuffer<const char>"), "scfa::MemBuffer<char const>");
    // Types of the former gpg namespace, also inside other names; a longer word that only ends in gpg stays.
    EXPECT_EQ(current("gpg::MemBuffer<char>"), "scfa::MemBuffer<char>");
    EXPECT_EQ(current("vector<gpg::fastvector<int>>"), "vector<scfa::fastvector<int>>");
    EXPECT_EQ(current("mygpg::Thing"), "mygpg::Thing");
    const scfa::RType* const probe = scfa::RTypeOf<RenamedNamespaceProbe>();
    ASSERT_NE(probe, nullptr);
    EXPECT_EQ(scfa::REF_FindTypeNamed("scfa::RegistryTestsRenamedNamespaceProbe"), probe);
    EXPECT_EQ(scfa::REF_FindTypeNamed("gpg::RegistryTestsRenamedNamespaceProbe"), probe);
    EXPECT_EQ(current("moho::CUnitPodAssist"), "CUnitPodAssist");
    EXPECT_EQ(current("moho::CUnitWaitForFerryTask"), "CUnitWaitForFerryTask");
    EXPECT_EQ(current("moho::CUnitPodAssistX"), "moho::CUnitPodAssistX");
    EXPECT_EQ(current("Moho::CUnitPodAssist"), "Moho::CUnitPodAssist");
    // An old name whose current form isn't registered finds nothing.
    EXPECT_EQ(scfa::REF_FindTypeNamed("boost::shared_ptr<scfa_reflection_tests::NoSuchType>"), nullptr);
  }

  TEST(
    ReflectionRegistry,
    UnknownAndNullNamesFindNothing
  )
  {
    EXPECT_EQ(scfa::REF_FindTypeNamed(nullptr), nullptr);
    EXPECT_EQ(scfa::REF_FindTypeNamed(""), nullptr);
    EXPECT_EQ(scfa::REF_FindTypeNamed("scfa_reflection_tests::NoSuchType"), nullptr);
    EXPECT_EQ(scfa::REF_FindTypeNamed("INT"), nullptr); // names match exactly
    EXPECT_EQ(
      scfa::REF_FindFirstTypeNamed({nullptr, "scfa_reflection_tests::NoSuchType", "int"}), scfa::RTypeOf<int>()
    );
    EXPECT_EQ(scfa::REF_FindFirstTypeNamed({"scfa_reflection_tests::NoSuchType"}), nullptr);
  }

  TEST(
    ReflectionRegistry,
    LookingUpAnUnregisteredTypeThrows
  )
  {
    try {
      (void)scfa::LookupRType(typeid(ReflNeverRegistered));
      FAIL() << "no throw";
    } catch (const std::runtime_error& error) {
      EXPECT_NE(std::string(error.what()).find("The RType for"), std::string::npos) << error.what();
      EXPECT_NE(std::string(error.what()).find("was requested before registration took place."), std::string::npos)
        << error.what();
    }
  }

  TEST(
    ReflectionRegistry,
    ALookedUpTypeIsInitialisedAndIndexedOnce
  )
  {
    // Made here and not beside the other types, which the program's set-up has registered before the first test.
    static TestTypeInfo<ReflCounted> countedType("scfa_reflection_tests::ReflCounted", [](scfa::RType&) {
      ++gCountedInits;
    });

    // Preregistration alone neither initialises the type nor makes it findable by name. --gtest_repeat comes here
    // again with the type registered.
    static bool firstRun = true;
    if (std::exchange(firstRun, false)) {
      EXPECT_FALSE(countedType.finished_);
      EXPECT_EQ(scfa::REF_FindTypeNamed("scfa_reflection_tests::ReflCounted"), nullptr);
      EXPECT_EQ(gCountedInits, 0);
    }

    scfa::RType* const type = scfa::LookupRType(typeid(ReflCounted));
    ASSERT_EQ(type, &countedType);
    EXPECT_EQ(gCountedInits, 1);
    EXPECT_EQ(scfa::LookupRType(typeid(ReflCounted)), type);
    EXPECT_EQ(gCountedInits, 1);
    EXPECT_EQ(scfa::REF_FindTypeNamed("scfa_reflection_tests::ReflCounted"), type);
    EXPECT_EQ(type->size_, static_cast<int>(sizeof(ReflCounted)));

    int seen = 0;
    const scfa::TypeVec& all = scfa::GetRTypeVec();
    for (std::size_t index = 0; index < all.size(); ++index) {
      if (all[index] == type) {
        ++seen;
        EXPECT_EQ(scfa::REF_GetTypeIndexed(static_cast<int>(index)), type);
      }
    }
    EXPECT_EQ(seen, 1);
  }

  TEST(
    ReflectionRegistry,
    RegisterAllTypesFinishesEveryPreregisteredType
  )
  {
    // The program's set-up has registered all others.
    static TestTypeInfo<ReflLate> lateType("scfa_reflection_tests::ReflLate", [](scfa::RType&) {});
    static bool firstRun = true;
    if (std::exchange(firstRun, false)) {
      EXPECT_FALSE(lateType.finished_);
    }
    EXPECT_NO_THROW(scfa::REF_RegisterAllTypes());
    EXPECT_TRUE(lateType.initFinished_);
    EXPECT_EQ(scfa::REF_FindTypeNamed("scfa_reflection_tests::ReflLate"), &lateType);

    std::size_t unfinished = 0;
    for (const auto& entry : scfa::GetRTypePreregisteredMap()) {
      if (entry.second == nullptr || !entry.second->finished_ || !entry.second->initFinished_) {
        ++unfinished;
        ADD_FAILURE() << "not finished: " << entry.first->name();
      }
    }
    EXPECT_EQ(unfinished, 0u);
    EXPECT_EQ(scfa::REF_GetTypeCount(), scfa::GetRTypeMap().size());
    EXPECT_GE(scfa::GetRTypeVec().size(), scfa::REF_GetTypeCount());
  }

  TEST(
    ReflectionRegistry,
    EveryRegisteredNameFindsItsOwnType
  )
  {
    // An archive names a type by string and the reader finds it with REF_FindTypeNamed (ReadArchive's type
    // handle), so two types under one name would load one as the other.
    scfa::REF_RegisterAllTypes();
    std::set<std::string> clashes;
    for (const scfa::RType* const type : scfa::GetRTypeVec()) {
      ASSERT_NE(type, nullptr);
      if (scfa::REF_FindTypeNamed(type->GetName()) != type) {
        clashes.insert(type->GetName());
      }
    }
    std::string list;
    for (const std::string& name : clashes) {
      list += name + "\n";
    }
    EXPECT_TRUE(clashes.empty()) << clashes.size() << " names shared by more than one type:\n" << list;
  }

  TEST(
    ReflectionRegistry,
    RTypeIsItselfAReflectedObject
  )
  {
    scfa::RType* const typeClass = scfa::RType::StaticGetClass();
    ASSERT_NE(typeClass, nullptr);
    EXPECT_EQ(typeClass, scfa::RTypeOf<scfa::RType>());
    EXPECT_STREQ(typeClass->GetName(), "RType");

    scfa::RType* const intType = scfa::RTypeOf<int>();
    EXPECT_EQ(intType->GetClass(), typeClass);
    EXPECT_TRUE(intType->IsA(typeClass));
    EXPECT_FALSE(intType->IsA(scfa::RTypeOf<float>()));

    const scfa::RRef self = intType->GetDerivedObjectRef();
    EXPECT_EQ(self.mObj, intType);
    EXPECT_EQ(self.mType, typeClass);
  }

  TEST(
    ReflectionRegistry,
    NewRefWithoutAConstructorThrowsBadRefCast
  )
  {
    scfa::RType* const floatType = scfa::RTypeOf<float>();
    ASSERT_EQ(floatType->newRefFunc_, nullptr);
    try {
      (void)floatType->NewRef();
      FAIL() << "no throw";
    } catch (const scfa::BadRefCast& error) {
      EXPECT_STREQ(error.what(), "NewRef() needs a type with a registered constructor");
    }
  }

  TEST(
    ReflectionRegistry,
    BaseLexicalIsTheNameAndAddress
  )
  {
    ReflSorted object;
    const scfa::RRef ref{&object, scfa::RTypeOf<ReflSorted>()};
    const fa::string text = ref.GetLexical();
    constexpr std::string_view kPrefix = "scfa_reflection_tests::ReflSorted at 0x";
    EXPECT_EQ(text.view().substr(0, kPrefix.size()), kPrefix) << text.c_str();
    EXPECT_GT(text.view().size(), kPrefix.size()) << text.c_str();
    EXPECT_FALSE(ref.SetLexical("anything"));
  }

  TEST(
    ReflectionRegistry,
    Rect2TypesNameTheirEdgesXAndY
  )
  {
    for (scfa::RType* const type : {scfa::RTypeOf<scfa::Rect2i>(), scfa::RTypeOf<scfa::Rect2f>()}) {
      ASSERT_NE(type, nullptr);
      EXPECT_EQ(FieldNames(type), (std::vector<std::string>{"x0", "x1", "y0", "y1"})) << type->GetName();
      EXPECT_EQ(type->size_, 16);
      const scfa::RField* const y0 = type->GetFieldNamed("y0");
      const scfa::RField* const y1 = type->GetFieldNamed("y1");
      ASSERT_NE(y0, nullptr);
      ASSERT_NE(y1, nullptr);
      EXPECT_EQ(y0->mOffset, static_cast<int>(offsetof(scfa::Rect2i, z0)));
      EXPECT_EQ(y1->mOffset, static_cast<int>(offsetof(scfa::Rect2i, z1)));
      EXPECT_EQ(type->GetFieldNamed("z0"), nullptr);
    }
    EXPECT_STREQ(scfa::RTypeOf<scfa::Rect2i>()->GetName(), "Rect2i");
    EXPECT_STREQ(scfa::RTypeOf<scfa::Rect2f>()->GetName(), "Rect2f");
    EXPECT_EQ(scfa::RTypeOf<scfa::Rect2i>()->GetFieldNamed("x0")->mType, scfa::RTypeOf<int>());
    EXPECT_EQ(scfa::RTypeOf<scfa::Rect2f>()->GetFieldNamed("x0")->mType, scfa::RTypeOf<float>());
  }

  // ---------------------------------------------------------------------------------------------
  // Fields, bases and casts
  // ---------------------------------------------------------------------------------------------

  TEST(
    ReflectionTypeLayout,
    FieldsAreSortedByNameAndFoundByName
  )
  {
    scfa::RType* const type = scfa::RTypeOf<ReflSorted>();
    EXPECT_EQ(FieldNames(type), (std::vector<std::string>{"alpha", "mid", "zeta"}));
    for (const char* const name : {"alpha", "mid", "zeta"}) {
      const scfa::RField* const field = type->GetFieldNamed(name);
      ASSERT_NE(field, nullptr) << name;
      EXPECT_STREQ(field->mName, name);
      EXPECT_EQ(field->mType, scfa::RTypeOf<int>());
    }
    EXPECT_EQ(type->GetFieldNamed("alpha")->mOffset, static_cast<int>(offsetof(ReflSorted, alpha)));
    EXPECT_EQ(type->GetFieldNamed("zeta")->mOffset, static_cast<int>(offsetof(ReflSorted, zeta)));
    EXPECT_EQ(type->GetFieldNamed("aaa"), nullptr);
    EXPECT_EQ(type->GetFieldNamed("mi"), nullptr);
    EXPECT_EQ(type->GetFieldNamed("zz"), nullptr);
    EXPECT_EQ(scfa::RTypeOf<ReflPad>()->GetFieldNamed("pad"), nullptr); // no fields at all
  }

  TEST(
    ReflectionTypeLayout,
    RRefWalksFieldsAtTheirAddresses
  )
  {
    ReflSorted object{1, 2, 3};
    const scfa::RRef ref{&object, scfa::RTypeOf<ReflSorted>()};
    ASSERT_EQ(ref.GetNumFields(), 3);
    EXPECT_STREQ(ref.GetFieldName(0), "alpha");
    EXPECT_STREQ(ref.GetFieldName(2), "zeta");
    EXPECT_EQ(ref.GetField(0).mObj, &object.alpha);
    EXPECT_EQ(ref.GetField(1).mObj, &object.mid);
    EXPECT_EQ(ref.GetField(2).mObj, &object.zeta);
    EXPECT_EQ(ref.GetField(1).GetLexical().view(), "3"sv);
    EXPECT_TRUE(ref.GetField(1).SetLexical("-9"));
    EXPECT_EQ(object.mid, -9);
    EXPECT_EQ(ref.GetNumBases(), 0);
    EXPECT_EQ(ref.GetRType(), scfa::RTypeOf<ReflSorted>());
    EXPECT_EQ(ref.GetCount(), 0u);
  }

  TEST(
    ReflectionTypeLayout,
    BasesFlattenTheirFieldsAtTheBaseOffset
  )
  {
    scfa::RType* const type = scfa::RTypeOf<ReflDerived>();
    ASSERT_EQ(type->bases_.size(), 2u);
    EXPECT_EQ(type->bases_[0].mType, scfa::RTypeOf<ReflBase>());
    EXPECT_STREQ(type->bases_[0].mName, "scfa_reflection_tests::ReflBase");
    EXPECT_EQ(type->bases_[1].mType, scfa::RTypeOf<ReflOther>());

    EXPECT_EQ(FieldNames(type), (std::vector<std::string>{"a", "b", "c", "d"}));
    ReflDerived object;
    const auto offsetOf = [&](const void* const member) {
      return static_cast<int>(reinterpret_cast<const char*>(member) - reinterpret_cast<const char*>(&object));
    };
    EXPECT_EQ(type->GetFieldNamed("a")->mOffset, offsetOf(&object.a));
    EXPECT_EQ(type->GetFieldNamed("b")->mOffset, offsetOf(&object.b));
    EXPECT_EQ(type->GetFieldNamed("c")->mOffset, offsetOf(&object.c));
    EXPECT_EQ(type->GetFieldNamed("d")->mOffset, offsetOf(&object.d));

    // A base field keeps its flags and description.
    EXPECT_EQ(type->GetFieldNamed("b")->mFlags, 3);
    EXPECT_STREQ(type->GetFieldNamed("b")->mDesc, "the b field");
    EXPECT_EQ(type->GetFieldNamed("a")->mFlags, 0);
    EXPECT_EQ(type->GetFieldNamed("a")->mDesc, nullptr);

    const scfa::RRef ref{&object, type};
    ASSERT_EQ(ref.GetNumBases(), 2);
    EXPECT_EQ(ref.GetBase(0).mObj, static_cast<ReflBase*>(&object));
    EXPECT_EQ(ref.GetBase(1).mObj, static_cast<ReflOther*>(&object));
    EXPECT_EQ(ref.GetBase(1).mType, scfa::RTypeOf<ReflOther>());
  }

  TEST(
    ReflectionTypeLayout,
    IsDerivedFromAddsTheOffsetsAlongThePath
  )
  {
    scfa::RType* const grand = scfa::RTypeOf<ReflGrand>();
    scfa::RType* const derived = scfa::RTypeOf<ReflDerived>();
    scfa::RType* const other = scfa::RTypeOf<ReflOther>();
    scfa::RType* const base = scfa::RTypeOf<ReflBase>();

    std::int32_t offset = -1;
    EXPECT_TRUE(grand->IsDerivedFrom(grand, &offset));
    EXPECT_EQ(offset, 0);
    offset = -1;
    EXPECT_TRUE(grand->IsDerivedFrom(derived, &offset));
    EXPECT_EQ(offset, (scfa::BaseSubobjectOffset<ReflGrand, ReflDerived>()));
    offset = -1;
    EXPECT_TRUE(grand->IsDerivedFrom(other, &offset));
    EXPECT_EQ(offset, (scfa::BaseSubobjectOffset<ReflGrand, ReflOther>()));
    EXPECT_NE(offset, 0); // ReflPad first, then ReflOther after ReflBase: a real offset
    offset = -1;
    EXPECT_TRUE(grand->IsDerivedFrom(base, &offset));
    EXPECT_EQ(offset, (scfa::BaseSubobjectOffset<ReflGrand, ReflBase>()));

    EXPECT_TRUE(derived->IsDerivedFrom(other, nullptr));
    EXPECT_FALSE(base->IsDerivedFrom(derived, nullptr));
    EXPECT_FALSE(other->IsDerivedFrom(base, nullptr));
    EXPECT_FALSE(grand->IsDerivedFrom(scfa::RTypeOf<int>(), &offset));
  }

  TEST(
    ReflectionTypeLayout,
    AnAmbiguousBaseThrowsOnlyWhenTheOffsetIsAsked
  )
  {
    // A second matching base path throws.
    scfa::RType* const diamond = scfa::RTypeOf<ReflDiamond>();
    scfa::RType* const base = scfa::RTypeOf<ReflBase>();
    std::int32_t offset = 0;
    try {
      (void)diamond->IsDerivedFrom(base, &offset);
      FAIL() << "no throw";
    } catch (const std::runtime_error& error) {
      EXPECT_STREQ(error.what(), "Unclear base classes");
    }
    EXPECT_TRUE(diamond->IsDerivedFrom(base, nullptr));
    offset = -1;
    EXPECT_TRUE(diamond->IsDerivedFrom(scfa::RTypeOf<ReflRight>(), &offset));
    EXPECT_EQ(offset, (scfa::BaseSubobjectOffset<ReflDiamond, ReflRight>()));
  }

  TEST(
    ReflectionTypeLayout,
    UpcastFindsTheBaseSubobject
  )
  {
    ReflGrand object;
    const scfa::RRef ref{&object, scfa::RTypeOf<ReflGrand>()};

    EXPECT_EQ(scfa::REF_UpcastPtr(ref, scfa::RTypeOf<ReflOther>()).mObj, static_cast<ReflOther*>(&object));
    EXPECT_EQ(scfa::REF_UpcastPtr(ref, scfa::RTypeOf<ReflOther>()).mType, scfa::RTypeOf<ReflOther>());
    EXPECT_EQ(scfa::REF_UpcastPtr(ref, scfa::RTypeOf<ReflBase>()).mObj, static_cast<ReflBase*>(&object));
    EXPECT_EQ(ref.Upcast<ReflDerived>(), static_cast<ReflDerived*>(&object));
    EXPECT_EQ(ref.Upcast<ReflPad>(), static_cast<ReflPad*>(&object));
    EXPECT_EQ(ref.Upcast<ReflGrand>(), &object);
    EXPECT_EQ(ref.Upcast<ReflSorted>(), nullptr);

    // Not a base: an empty reference. A null object: null of the target type.
    const scfa::RRef none = scfa::REF_UpcastPtr(ref, scfa::RTypeOf<ReflSorted>());
    EXPECT_EQ(none.mObj, nullptr);
    EXPECT_EQ(none.mType, nullptr);
    const scfa::RRef null =
      scfa::REF_UpcastPtr(scfa::RRef{nullptr, scfa::RTypeOf<ReflGrand>()}, scfa::RTypeOf<ReflOther>());
    EXPECT_EQ(null.mObj, nullptr);
    EXPECT_EQ(null.mType, scfa::RTypeOf<ReflOther>());
    const scfa::RRef untyped = scfa::REF_UpcastPtr(scfa::RRef{&object, nullptr}, scfa::RTypeOf<ReflOther>());
    EXPECT_EQ(untyped.mObj, nullptr);
    EXPECT_EQ(untyped.mType, nullptr);
  }

  TEST(
    ReflectionTypeLayout,
    EngineUnitAndPropSitOnEntityAtTheirLayoutOffsets
  )
  {
    // The registrations of real engine classes against the compiler's layout of
    // the same classes.
    scfa::RType* const unit = scfa::RTypeOf<moho::Unit>();
    scfa::RType* const prop = scfa::RTypeOf<moho::Prop>();
    scfa::RType* const entity = scfa::RTypeOf<moho::Entity>();
    ASSERT_NE(unit, nullptr);
    ASSERT_NE(prop, nullptr);
    ASSERT_NE(entity, nullptr);
    EXPECT_STREQ(unit->GetName(), "Unit");
    EXPECT_STREQ(prop->GetName(), "Prop");
    EXPECT_STREQ(entity->GetName(), "Entity");

    std::int32_t offset = -1;
    EXPECT_TRUE(unit->IsDerivedFrom(entity, &offset));
    EXPECT_EQ(offset, (scfa::BaseSubobjectOffset<moho::Unit, moho::Entity>()));
    offset = -1;
    EXPECT_TRUE(prop->IsDerivedFrom(entity, &offset));
    EXPECT_EQ(offset, (scfa::BaseSubobjectOffset<moho::Prop, moho::Entity>()));
    EXPECT_FALSE(entity->IsDerivedFrom(unit, nullptr));
    EXPECT_FALSE(prop->IsDerivedFrom(unit, nullptr));
    EXPECT_GE(unit->size_, static_cast<int>(sizeof(moho::Entity)));
  }

  TEST(
    ReflectionTypeLayout,
    VersionIsSetOnceAndAConflictAsserts
  )
  {
    LooseType type;
    EXPECT_EQ(type.version_, 0);
    type.Version(2);
    EXPECT_EQ(type.version_, 2);
    type.Version(2);
    EXPECT_EQ(type.version_, 2);
    EXPECT_NONFATAL_FAILURE(type.Version(3), "version_ == 0 || version_ == version");
  }

  TEST(
    ReflectionTypeLayout,
    AddingToAFinishedTypeAsserts
  )
  {
    LooseType type;
    type.initFinished_ = true;
    EXPECT_NONFATAL_FAILURE((void)type.AddField<int>("late", 0), "!initFinished_");
    EXPECT_NONFATAL_FAILURE(type.AddBase(scfa::RField{"base", scfa::RTypeOf<ReflBase>(), 0}), "!initFinished_");
    EXPECT_NONFATAL_FAILURE(type.Finish(), "!initFinished_");
  }

  TEST(
    ReflectionTypeLayout,
    AxisAlignedBoxFieldsAreSixFloats
  )
  {
    LooseType type;
    type.AddBlueprintAxisAlignedBox3f();
    ASSERT_EQ(type.fields_.size(), 6u);
    const char* const names[] = {"min0", "min1", "min2", "max0", "max1", "max2"};
    for (std::size_t index = 0; index < 6u; ++index) {
      EXPECT_STREQ(type.fields_[index].mName, names[index]);
      EXPECT_EQ(type.fields_[index].mOffset, static_cast<int>(index * 4u));
      EXPECT_EQ(type.fields_[index].mType, scfa::RTypeOf<float>());
    }
  }

  TEST(
    ReflectionTypeLayout,
    AddBaseIfPresentSkipsAMissingBase
  )
  {
    LooseType type;
    scfa::AddBaseIfPresent(&type, nullptr, 8);
    EXPECT_TRUE(type.bases_.empty());
    scfa::AddBaseIfPresent(&type, scfa::RTypeOf<ReflBase>(), 8);
    ASSERT_EQ(type.bases_.size(), 1u);
    EXPECT_EQ(type.bases_[0].mOffset, 8);
    ASSERT_EQ(type.fields_.size(), 2u); // a and b, moved by the base offset
    EXPECT_EQ(type.fields_[0].mOffset, 8 + static_cast<int>(offsetof(ReflBase, a)));
    EXPECT_EQ(type.fields_[1].mOffset, 8 + static_cast<int>(offsetof(ReflBase, b)));
  }

  TEST(
    ReflectionTypeLayout,
    FieldRecordsStartEmpty
  )
  {
    const scfa::RField empty;
    EXPECT_EQ(empty.mName, nullptr);
    EXPECT_EQ(empty.mType, nullptr);
    EXPECT_EQ(empty.mOffset, 0);
    EXPECT_EQ(empty.mFlags, 0);
    EXPECT_EQ(empty.mDesc, nullptr);
    const scfa::RField full{"n", scfa::RTypeOf<int>(), 12, 3, "d"};
    EXPECT_EQ(full.mOffset, 12);
    EXPECT_EQ(full.mFlags, 3);
    EXPECT_STREQ(full.mDesc, "d");

    const LooseType type;
    EXPECT_FALSE(type.finished_);
    EXPECT_FALSE(type.initFinished_);
    EXPECT_EQ(type.size_, 0);
    EXPECT_EQ(type.serSaveFunc_, nullptr);
    EXPECT_EQ(type.serLoadFunc_, nullptr);
    EXPECT_EQ(type.newRefFunc_, nullptr);
    EXPECT_TRUE(type.fields_.empty());
  }

  // ---------------------------------------------------------------------------------------------
  // Enum types
  // ---------------------------------------------------------------------------------------------

  TEST(
    ReflectionEnum,
    OptionsKeepTheirOrderWithThePrefixStripped
  )
  {
    const scfa::REnumType* const type = scfa::RTypeOf<ReflFlags>()->IsEnumType();
    ASSERT_NE(type, nullptr);
    EXPECT_EQ(type, &gFlagsType);
    const auto& options = type->GetEnumOptions();
    ASSERT_EQ(options.size(), 3u);
    EXPECT_STREQ(options[0].mName, "Alpha");
    EXPECT_EQ(options[0].mValue, 1);
    EXPECT_STREQ(options[2].mName, "Gamma");
    EXPECT_EQ(options[2].mValue, 4);

    EXPECT_STREQ(type->StripPrefix("TF_Beta"), "Beta");
    EXPECT_STREQ(type->StripPrefix("Beta"), "Beta");
    EXPECT_STREQ(type->StripPrefix("tf_Beta"), "tf_Beta"); // the prefix matches with case

    int value = 0;
    EXPECT_TRUE(type->GetEnumValue("gAmMa", &value));
    EXPECT_EQ(value, 4);
    EXPECT_FALSE(type->GetEnumValue("Delta", &value));
    EXPECT_EQ(value, 4);
  }

  TEST(
    ReflectionEnum,
    LexicalFormIsTheOptionNameOrTheNumber
  )
  {
    ReflFlags flags = TF_Beta;
    const scfa::RRef ref{&flags, scfa::RTypeOf<ReflFlags>()};
    EXPECT_EQ(ref.GetLexical().view(), "Beta"sv);
    flags = static_cast<ReflFlags>(7);
    EXPECT_EQ(ref.GetLexical().view(), "7"sv);
    flags = static_cast<ReflFlags>(-3);
    EXPECT_EQ(ref.GetLexical().view(), "-3"sv);
  }

  TEST(
    ReflectionEnum,
    SetLexicalTakesNamesNumbersAndOrs
  )
  {
    ReflFlags flags = TF_Alpha;
    const scfa::RRef ref{&flags, scfa::RTypeOf<ReflFlags>()};

    EXPECT_TRUE(ref.SetLexical("beta"));
    EXPECT_EQ(flags, TF_Beta);
    EXPECT_TRUE(ref.SetLexical("TF_Gamma"));
    EXPECT_EQ(flags, TF_Gamma);
    EXPECT_TRUE(ref.SetLexical("Alpha|Gamma"));
    EXPECT_EQ(static_cast<int>(flags), 5);
    EXPECT_TRUE(ref.SetLexical("TF_Alpha|TF_Beta|Gamma"));
    EXPECT_EQ(static_cast<int>(flags), 7);
    EXPECT_TRUE(ref.SetLexical("16"));
    EXPECT_EQ(static_cast<int>(flags), 16);
    EXPECT_TRUE(ref.SetLexical("Beta|8"));
    EXPECT_EQ(static_cast<int>(flags), 10);

    flags = TF_Alpha;
    EXPECT_FALSE(ref.SetLexical("Delta"));
    EXPECT_FALSE(ref.SetLexical("Alpha|Delta"));
    EXPECT_FALSE(ref.SetLexical("Alph")); // a name must match whole
    EXPECT_EQ(flags, TF_Alpha);           // a refused text leaves the value
    EXPECT_FALSE(ref.SetLexical(nullptr));
    EXPECT_FALSE(scfa::RTypeOf<ReflFlags>()->SetLexical(scfa::RRef{nullptr, scfa::RTypeOf<ReflFlags>()}, "Beta"));
  }

#if SCFA_PLATFORM_WINDOWS
  TEST(
    ReflectionEnum,
    CurrentUiStateRefNamesTheEngineEnum
  )
  {
    const moho::EUIState saved = moho::sUIState;
    scfa::RRef ref{};
    ASSERT_EQ(scfa::RRef::CurrentUIState(&ref), &ref);
    EXPECT_EQ(ref.mObj, &moho::sUIState);
    EXPECT_STREQ(ref.GetName(), "EUIState");
    ASSERT_NE(ref.mType->IsEnumType(), nullptr);

    moho::sUIState = moho::UIS_lobby;
    EXPECT_EQ(ref.GetLexical().view(), "lobby"sv);
    EXPECT_TRUE(ref.SetLexical("UIS_game"));
    EXPECT_EQ(moho::sUIState, moho::UIS_game);
    EXPECT_TRUE(ref.SetLexical("frontend"));
    EXPECT_EQ(moho::sUIState, moho::UIS_frontend);
    moho::sUIState = saved;
  }
#endif
} // namespace
