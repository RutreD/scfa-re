// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "adapters/outbound/readers/cpp/CppReader.h"
#include "adapters/outbound/readers/cpp/CppToken.h"
#include "core/facts/kinds/definitions/DefinitionFact.h"
#include "core/facts/kinds/hand-links/HandLinkFact.h"
#include "core/facts/kinds/includes/IncludeFact.h"
#include "core/facts/kinds/language-modules/LanguageModuleFact.h"
#include "core/facts/kinds/types/TypeFact.h"
#include "core/facts/kinds/words/WordFact.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <string>
#include <vector>

using namespace architecture_guard;

namespace
{
  using Lines = std::vector<std::string>;

  struct Read
  {
    Lines includes; ///< `line path`, or `line <path>`
    Lines words;    ///< `line name`, or `line "word"` for one that stands in texts alone
    /**
     * `line what`, with ` = whole` behind it where that is another one, or `line ? what` for one that nobody can name.
     */
    Lines byHand;
    Lines defined; ///< `line name`, or `line name?` for one that only a variable has
    Lines types;   ///< `line name`, or `line {name}` for a definition
    Lines modules; ///< `line what`
  };

  Read ReadCpp(
    const std::string_view text
  )
  {
    constexpr FileId kFile{0};
    NamePool names;
    FactShelf facts;
    const CppReader reader;
    reader.Lay(facts);
    reader.Read(text, kFile, names, facts);
    Read read;
    const auto line = [](const int at, const std::string_view what) {
      return std::to_string(at) + " " + std::string(what);
    };
    for (const auto& fact : facts.Of<IncludeFact>(kFile)) {
      const std::string path(names.Spelled(fact.path));
      read.includes.push_back(line(fact.line, fact.angled && !path.empty() ? "<" + path + ">" : path));
    }
    for (const auto& fact : facts.Of<WordFact>(kFile)) {
      const std::string word(names.Spelled(fact.word));
      read.words.push_back(line(fact.line, fact.text ? "\"" + word + "\"" : word));
    }
    for (const auto& fact : facts.Of<HandLinkFact>(kFile)) {
      const std::string whole(fact.whole == fact.what ? "" : " = " + std::string(names.Spelled(fact.whole)));
      read.byHand.push_back(line(fact.line, (fact.named ? "" : "? ") + std::string(names.Spelled(fact.what)) + whole));
    }
    for (const auto& fact : facts.Of<DefinitionFact>(kFile)) {
      read.defined.push_back(line(fact.line, names.Spelled(fact.name)) + (fact.byBrackets ? "?" : ""));
    }
    for (const auto& fact : facts.Of<TypeFact>(kFile)) {
      const std::string name(names.Spelled(fact.name));
      read.types.push_back(line(fact.line, fact.defined ? "{" + name + "}" : name));
    }
    for (const auto& fact : facts.Of<LanguageModuleFact>(kFile)) {
      read.modules.push_back(line(fact.line, names.Spelled(fact.what)));
    }
    return read;
  }
} // namespace

TEST(
  ArchitectureGuardCppReader,
  FindsEachWayToTakeInAFile
)
{
  const std::pair<std::string_view, Lines> cases[]{
    {"#include \"a/b.h\"\n", {"1 a/b.h"}},
    {"#include <a/b.h>", {"1 <a/b.h>"}},
    {"\xef\xbb\xbf#include <a>\r\n", {"1 <a>"}},
    {"  /* why */ # /* so */ include /* it */ <a> // <b>\n", {"1 <a>"}},
    {"%:include <a>\n", {"1 <a>"}},
    {"#include_next <a>\n#import \"b.h\"\n#embed \"c.bin\"\n", {"1 ", "2 b.h", "3 c.bin"}},
    {"#inc\\\nlude \\\n <a>\n#include <b>\n", {"3 <a>", "4 <b>"}},
    {"#include HEADER\n#include <a>\n", {"1 ", "2 <a>"}},
    {"#include <a\n#include \"b\n", {"1 ", "2 "}},
    {"#if X\n#include <a>\n#else\n#include <b>\n#endif\n", {"2 <a>", "4 <b>"}},
    {"int a;\r#include <a>\r\n#include <b>\r// why\r#include <c>", {"2 <a>", "3 <b>", "5 <c>"}},
    {"#inc\\\rlude <a>\r", {"2 <a>"}},
    {"#error don't\n#include <a>\n", {"2 <a>"}},
    // Lines are not joined in a raw text, so neither line ends it.
    {"auto a = R\"x()\\\nx\"\n#include <a>\n)x\";\n#include <b>\n", {"5 <b>"}},
    {"auto a = R\"()\\\n\"\n#include <a>\n)\"; \n#include <b>\n", {"5 <b>"}},
    // Not raw: each ends with its line at the latest.
    {"xR\"(\"\n#include <a>\n)\"", {"2 <a>"}},
    {"uuR\"(\"\n#include <a>\n)\"", {"2 <a>"}},
    {"R\"not a mark(\n#include <a>\n)not a mark\"", {"2 <a>"}},
    {"R\"seventeen_letters(\n#include <a>\n)seventeen_letters\"", {"2 <a>"}},
    {"R\"a\\b(\n#include <a>\n)a\\b\"", {"2 <a>"}},
  };
  for (const auto& [text, includes] : cases) {
    EXPECT_EQ(ReadCpp(text).includes, includes) << text;
  }
}

TEST(
  ArchitectureGuardCppReader,
  TakesNoCommentOrTextForAnInclude
)
{
  for (const std::string_view text : {
         "// #include <a>\n",
         "// goes on \\\n#include <a>\n",
         "/*\n#include <a>\n*/",
         "auto a = R\"(\n#include <a>\n)\";",
         "auto a = u8R\"x(\n)\"\n#include <a>\n)x\";",
         "auto a = \"\\\"\\\n#include <a>\";",
         "auto a = 1'000 + '\"';",
         "x #include <a>\n",
         "int import = 1; f(import, \"a\");",
         "/* not closed\n#include <a>",
         "auto a = R\"mark(not closed\n#include <a>",
         "auto a = R\"sixteen_letters_(\n#include <a>\n)sixteen_letters_\";",
         "auto a = LR\"(\n#include <a>\n)\" uR\"(\n#include <a>\n)\" UR\"(\n#include <a>\n)\";",
         "import = 1;\nimport(a);\nimport::a();",
       }) {
    EXPECT_EQ(ReadCpp(text).includes, Lines{}) << text;
  }
  EXPECT_EQ(ReadCpp("auto a = 1'000'000; '\\''; \"\\\\\";\n#include <a>\n").includes, Lines{"2 <a>"});
}

TEST(
  ArchitectureGuardCppReader,
  KeepsEachWordOnceWithItsFirstLine
)
{
  EXPECT_EQ(
    ReadCpp("#define ONE two // three\nint two = 0x1F + ONE;\nauto t = \"four two five\";\nint five;\n").words,
    (Lines{"1 ONE", "1 two", "2 int", "3 auto", "3 \"four\"", "3 t", "4 five"})
  );
}

TEST(
  ArchitectureGuardCppReader,
  FindsWhatReachesOutsideCodeWithoutAHeader
)
{
  const std::pair<std::string_view, Lines> cases[]{
    {"extern int a;\n", {"1 a"}},
    {"\nextern \"C\" void a();\n", {"2 a"}},
    {"namespace a\n{ namespace b::c {\nextern int d, *e;\n} extern void f(int g = {}); }",
     {"3 a::b::c::d", "3 a::b::c::e", "4 a::f"}},
    {"namespace a { extern \"C\" int b(void); }", {"1 b = a::b"}},
    {"namespace { extern int a; extern \"C\" int b(); }", {"1 b"}},
    {"extern \"C\" {\nint a();\nstruct B;\nint c;\nextern int d;\ntypedef int e();\nint f() { return 1; }\n}",
     {"2 a", "5 d"}},
    {"extern \"C++\" {\nint a();\nextern int b;\n}", {"3 b"}},
    {"void a() { extern int b; b = 1; }", {"1 b"}},
    {"struct A { int a = [] { extern int b; return b; }(); };", {"1 b"}},
    {"extern int (*a)(int), (&b)[2]; extern auto c() -> int;", {"1 a", "1 b", "1 c"}},
    {"extern thread_local std::map<int, long> a; extern struct B b;", {"1 a", "1 b"}},
    {"extern \"C\" [[noreturn]] __attribute__((cold)) void __cdecl a(\n  int b\n) noexcept;", {"1 a"}},
    {"MACRO(1)\nextern int a;\nMACRO extern int b;", {"2 a", "3 b"}},
    {"const extern int a; int extern b; const int extern c, *d;", {"1 a", "1 b", "1 c", "1 d"}},
    {"namespace x { void extern a(int b); struct B extern c; std::map<int, B> extern d; }",
     {"1 x::a", "1 x::c", "1 x::d"}},
    {"#if X\nextern int a\n#else\nextern int b\n#endif\n;", {"2 a", "4 b"}},
    {"#if X\nnamespace a {\n#else\nnamespace b {\n#endif\nextern int c; }\nextern int d;", {"6 b::c", "7 d"}},
    {"extern A a; A a(1); extern A b(c);", {"1 a", "1 b"}},
    {"extern bool operator==(A, B);", {"1 ? operator"}},
    {"extern NAME;", {"1 ? extern"}},
    {"void a() __asm__(\"b\");", {"1 asm"}},
    {"int a() { __asm { nop } }", {"1 asm"}},
    {"asm(\".symver a, b\");\nint c() { asm volatile(\"\" \"nop\"); }", {"1 asm", "2 asm"}},
    {"__declspec(dllimport) void a();\nextern \"C\" __declspec(dllimport) int __stdcall b(\n  int\n);", {"1 a", "2 b"}},
    {"__attribute__((__dllimport__)) extern int a;", {"1 a"}},
    {"static int a() __attribute__((weakref(\"b\")));\nint c() __attribute__((__weakref__(\"d\")));", {"1 b", "2 d"}},
    {"int a() __attribute__((ifunc(\"b\"))), c() __attribute__((__ifunc__));", {"1 b", "1 ? __ifunc__"}},
    {"#pragma comment(lib, \"a.lib\")\n#pragma comment( linker, \"/include:a b\" )",
     {"1 comment(lib,\"a.lib\")", "2 ? comment(linker,\"/include:ab\")"}},
    {"#pragma section(\".CRT$XIB\", read)\n#pragma const_seg(\".a\")\n#pragma const_seg()",
     {"1 section(\".CRT$XIB\",read)", "2 const_seg(\".a\")"}},
    {"#pragma weak a\n#pragma redefine_extname a b\n#pragma GCC poison a", {"1 ? pragma", "2 ? pragma", "3 ? pragma"}},
    {"_Pragma(\"weak a\")\n_Pragma(\"comment(lib, \\\"a\\\")\")\n__pragma(comment(lib, \"b\"))",
     {"1 ? pragma", "2 comment(lib,\"a\")", "3 comment(lib,\"b\")"}},
    {"#pragma clang attribute push(__attribute__((ifunc(\"a\"))), apply_to = function)", {"1 ? pragma"}},
    {"#define A extern\n#define B(x) extern int x;\n#define C(x) extern int a_##x;", {"1 ? A", "2 ? B", "3 ? C"}},
    {"#define A(x) extern x& TheApp();\n#define D __declspec(dllimport)\n#define E extern \"C\" {",
     {"1 A", "2 ? D", "3 ? E"}},
    {"namespace std\n{ int system(const char*); struct a; }", {"2 std::system", "2 std::a"}},
    {"namespace std::pmr { class a; }\nnamespace std { extern int b; }", {"1 std::pmr::a", "2 std::b"}},
  };
  for (const auto& [text, byHand] : cases) {
    EXPECT_EQ(ReadCpp(text).byHand, byHand) << text;
  }
  for (const auto word : kByHand) {
    const auto whole = " " + std::string(word);
    EXPECT_TRUE(
      std::ranges::any_of(
        cases,
        [&](const auto& each) {
      return std::ranges::any_of(ReadCpp(each.first).words, [&](const std::string& said) {
        return said.ends_with(whole);
      });
    }
      )
    ) << "no row shows the word "
      << word;
  }
}

TEST(
  ArchitectureGuardCppReader,
  LetsPassWhatReachesNothingOutside
)
{
  for (const std::string_view text : {
         "#pragma once\n#pragma pack(push, 1)\n#pragma warning(disable : 4)\n#pragma function(a)\n",
         R"(#pragma fp_contract(off)
#pragma STDC FP_CONTRACT OFF
#pragma clang fp contract(off)
)",
         "#pragma clang diagnostic push\n#pragma GCC diagnostic ignored \"-Wa\"\n",
         "#pragma clang attribute push(__attribute__((hot)), apply_to = function)\n#pragma clang attribute pop\n",
         "_Pragma(\"clang diagnostic push\") __pragma(warning(push))",
         "#define A(x) _Pragma(\"clang diagnostic push\") x\n#define B(x) extern \"C\" { int x = 1; }",
         "extern \"C\" void a() {}\nextern \"C\" int b(int c) noexcept { return c; }",
         "extern \"C\" { int a() { return 1; } int b = 2, c; const int d[]{1}; }",
         "extern \"C\" const int a = 1;\nextern const char* const b[]{\"c\"};",
         "extern \"C\" { namespace a { struct B { int c(); }; } }",
         "namespace std { template <> struct hash<A> { size_t operator()(const A&) const; }; }",
         "template <> struct std::hash<A> { size_t operator()(const A&) const; };",
         "namespace std { template <> inline void swap(A& a, A& b) noexcept { a.swap(b); } }",
         "extern template class A<int>;\nextern \"C\" using a = int(int);",
         "void a(int& b) { __asm__(\"\" : \"+x\"(b)); asm volatile(\"\" ::: \"memory\"); }",
         "using namespace std;\nnamespace files = std::filesystem;\n",
         "// extern\nauto a = \"extern\"; int external; static int f(int);",
       }) {
    EXPECT_EQ(ReadCpp(text).byHand, Lines{}) << text;
  }
}

TEST(
  ArchitectureGuardCppReader,
  FindsWhatNamespacesDefine
)
{
  // A constructor is none that a declaration elsewhere could mean: its class has to be known there.
  EXPECT_EQ(
    ReadCpp(
      "int a;\nnamespace b { int c = 1, *d;\nvoid e() { int f; }\nvoid g(); extern int h; }\nstatic int i;\n"
      "namespace { int j; }\nextern \"C\" int k() {}\nint l::m::n = 1;\nstruct O { int p; } q;\n"
      "O::O() : r{1}, s(2) {}\nextern int t = 1;\n#define U int v;\nO w(1, a), x(a, \"\"), y(a), z();\n"
      "extern const O aa(1);\nconst extern int ab;\nconst extern int ac = 1;\nvoid ad(O), ae(int af = 1);\n"
    )
      .defined,
    (Lines{
      "1 a",
      "2 b::c",
      "2 b::d",
      "3 b::e",
      "7 k",
      "8 l::m::n",
      "9 q",
      "11 t",
      "13 w",
      "13 x",
      "13 y?",
      "14 aa",
      "16 ac",
      "17 ad?",
      "17 ae?"
    })
  );
}

TEST(
  ArchitectureGuardCppReader,
  FindsEachTypeThatAFileDefinesOrNames
)
{
  const std::pair<std::string_view, Lines> cases[]{
    {"class A;\nnamespace b::c { struct D; union E; enum F : int; enum class G; }",
     {"1 A", "2 b::c::D", "2 b::c::E", "2 b::c::F", "2 b::c::G"}},
    {"void a(class B&, const struct C* c = nullptr);", {"1 B", "1 C"}},
    {"struct A { friend class B; enum C c; void d(union E); };", {"1 {A}", "1 B", "1 C", "1 E"}},
    {"void a() { struct B* b; std::vector<class C> c; }", {"1 B", "1 C"}},
    {"class [[nodiscard]] A;\nclass SOME_API B;\nstruct alignas(8) C {};\nstruct SOME_API(1) D;\nstruct E f;",
     {"1 A", "2 SOME_API", "2 B", "3 {C}", "4 D", "5 E"}},
    {"class A {}; struct B : A {}; union C final {}; enum D { d }; enum class E : int { e }; typedef struct F {} G;",
     {"1 {A}", "1 {B}", "1 {C}", "1 {D}", "1 {E}", "1 {F}"}},
    {"template <class A> class B;\ntemplate <typename C, template <class> class D> struct E {};", {"1 B", "2 {E}"}},
    {"class A;\n#if X\nclass A\n#else\nclass A final\n#endif\n{};", {"1 A", "5 {A}"}},
    {"bool a(int* b) { return b[0] < 1; }\nclass C;\nbool d = 2 > 1;", {"2 C"}},
    {"auto a = []<class B>(B b) { return b; };\nclass C;", {"2 C"}},
    // None of these brings in a type that the file does not know already.
    {"struct A { class B; struct C {}; void d(class B&, struct C); };", {"1 {A}"}},
    {"namespace { class A; struct B {}; void c(class A&, struct B&); }", {}},
    {"void a() { struct B {}; struct B b; }", {}},
    {"template <> struct A<int> {}; struct A<long> b; struct ::c::D e; enum c::F g;", {}},
    {"struct { int a; } b; enum { c }; enum : int { d };", {}},
    {"#define A class B;\n// class C;\nauto d = \"class E;\"; int classF;", {}},
  };
  for (const auto& [text, types] : cases) {
    EXPECT_EQ(ReadCpp(text).types, types) << text;
  }
}

TEST(
  ArchitectureGuardCppReader,
  FindsEachModuleOfTheLanguage
)
{
  const std::pair<std::string_view, Lines> cases[]{
    {"import a.b;\nexport import b;\n import \"c.h\";", {"1 import a.b", "2 export import b", "3 import \"c.h\""}},
    {"import <a>;\nexport import <d/e.h>;\nimport :d.e;", {"1 import <a>", "2 export import <d/e.h>", "3 import :d.e"}},
    {"import f . /* so */ g : h [[why]];", {"1 import f.g:h[[why]]"}},
    {"module;\n#include <a>\nexport module a:b;", {"1 module", "3 export module a:b"}},
    {"int a; import b; int c() {} import d;", {"1 import b", "1 import d"}},
    {"namespace a {} module b;\nimport c\n;import d;", {"1 module b", "2 import c", "3 import d"}},
    {"@import A.B;\nint a; @import C;", {"1 @import A.B", "2 @import C"}},
    {"#if X\nimport a;\n#endif\n", {"2 import a"}},
    {"#define B import c;\n", {"1 import c"}},
    {"import = 1;\nimport(a);\nimport::a();\nmodule::b();\nmodule = 2;\nmodule(c);", {}},
    {"int import; f(import, \"a\"); int module; a.import; b->module;", {}},
    {"// import a;\nauto a = \"\\\nimport b;\";", {}},
  };
  for (const auto& [text, modules] : cases) {
    const auto read = ReadCpp(text);
    EXPECT_EQ(read.modules, modules) << text;
  }
}

TEST(
  ArchitectureGuardCppReader,
  KnowsItsFilesByTheirEnding
)
{
  const CppReader reader;
  for (const std::string_view path : {"a/B.cpp", "B.h", "a.b/c.inl", "x.mm"}) {
    EXPECT_TRUE(reader.Reads(path)) << path;
  }
  for (const std::string_view path : {"a/h", "a.h/b", "a.txt", "CMakeLists.txt", ""}) {
    EXPECT_FALSE(reader.Reads(path)) << path;
  }
}
