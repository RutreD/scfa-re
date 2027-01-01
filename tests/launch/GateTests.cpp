// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The checks that stop a build (cmake/gates): what they refuse, and that they look at what has changed and at nothing
// else. The system is one in memory, whose tools print what llvm-nm and llvm-objdump print; the real ones read the
// planted object of tests/linux/LibmGatePlanted.cpp in every build.

#include "cmake/gates/MathCalls.h"
#include "cmake/gates/System.h"
#include "cmake/gates/X87Includes.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <format>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace
{
  using scfa::gates::Failure;
  using scfa::gates::Words;
  using scfa::gates::math::Answer;
  using scfa::gates::math::Question;

  constexpr const char* kPlanted = "planted.o";
  constexpr const char* kFacts = "facts.txt";
  constexpr const char* kAllowed = "allowed.txt";

  /**
   * Files in memory. The text of an object is a line "<symbol> <function>" for each call in it.
   */
  class MemorySystem final : public scfa::gates::System
  {
  public:
    std::map<std::string, std::string> files;
    std::map<std::string, std::string> states{{"nm", "nm 1"}, {"objdump", "objdump 1"}, {"clang", "clang 1"}};
    Words looked;            ///< the objects that nm was asked for among others
    std::size_t started = 0; ///< how many programs
    std::string broken;      ///< the program that fails
    std::string replaced;    ///< the object that another build replaces once it is read

    std::optional<std::string> Load(
      const std::string& path
    ) override
    {
      const auto found = files.find(path);
      return found == files.end() ? std::nullopt : std::optional(found->second);
    }
    void Replace(
      const std::string& path,
      const std::string& bytes
    ) override
    {
      files[path] = bytes;
    }
    void Remove(
      const std::string& path
    ) override
    {
      files.erase(path);
    }
    std::string StateOf(
      const std::string& path
    ) override
    {
      return states.at(path);
    }
    std::string Beside(
      const std::string& path
    ) override
    {
      return path + ".own";
    }
    void ForEach(
      std::size_t count,
      const std::function<void(std::size_t)>& work
    ) override
    {
      for (std::size_t at = 0; at < count; ++at) {
        work(at);
      }
    }

    std::string Run(
      const Words& command
    ) override
    {
      ++started;
      if (command.front() == broken) {
        throw Failure(broken + " is broken");
      }
      if (!replaced.empty()) {
        files.at(replaced) = "one\n";
      }
      std::string text;
      if (command.front() == "nm" && command[2] == "-A") {
        for (std::size_t at = 4; at < command.size(); ++at) {
          looked.push_back(command[at]);
          for (const auto& [symbol, function] : CallsOf(command[at])) {
            text += std::format("{}:                  U {}\n", command[at], symbol);
          }
        }
      } else if (command.front() == "nm") {
        for (const auto& [symbol, function] : CallsOf(command.back())) {
          text += std::format("                 U {}\n", symbol);
        }
      } else if (command.front() == "objdump" && command[1] == "-dr") {
        text = "\n" + command.back() + ":\tfile format elf64-littleaarch64\n\nDisassembly of section .text:\n";
        for (const auto& [symbol, function] : CallsOf(command.back())) {
          if (function != "data") {
            text += std::format("\n0000000000000000 <{}>:\n       0:      \tbl\t0x0 <{}>\n", function, function);
            text += std::format("\t\t0000000000000000:  R_AARCH64_CALL26\t{}\n", symbol);
          }
        }
      } else if (command.front() == "objdump") {
        text = "\nRELOCATION RECORDS FOR [.data]:\nOFFSET           TYPE                     VALUE\n";
        for (const auto& [symbol, function] : CallsOf(command.back())) {
          if (function == "data") {
            text += std::format("0000000000000000 R_AARCH64_ABS64          {}\n", symbol);
          }
        }
      }
      return text;
    }

  private:
    [[nodiscard]] std::vector<std::pair<std::string, std::string>> CallsOf(
      const std::string& path
    ) const
    {
      std::vector<std::pair<std::string, std::string>> calls;
      std::string_view text = files.at(path);
      while (!text.empty()) {
        const std::string_view line = text.substr(0, text.find('\n'));
        const std::size_t blank = line.find(' ');
        if (blank != std::string_view::npos) {
          calls.emplace_back(line.substr(0, blank), line.substr(blank + 1));
        }
        text.remove_prefix(std::min(line.size() + 1, text.size()));
      }
      return calls;
    }
  };

  /**
   * A build of three objects that passes: a.o calls nothing, b.o a function that is allowed, c.o nothing of math.
   */
  class MathGate : public testing::Test
  {
  protected:
    MathGate()
    {
      system.files = {
        {"gates", "the program"},
        {kAllowed, "# reviewed\npow fa::pow(double, double) # by hand\n"},
        {kPlanted,
         "sin _GLOBAL__sub_I_LibmGatePlanted.cpp\ncos _GLOBAL__sub_I_LibmGatePlanted.cpp\n"
         "sin libm_gate_planted::GuardedSine()\nsin data\n"},
        {"a.o", "one\n"},
        {"b.o", "pow fa::pow(double, double)\n"},
        {"c.o", "memcpy f(int)\n"},
      };
    }

    Answer Check()
    {
      return scfa::gates::math::Check(system, question);
    }
    /**
     * What a check looks at, sorted, after which nothing is counted yet.
     */
    Words LooksAt()
    {
      system.looked.clear();
      static_cast<void>(Check());
      std::ranges::sort(system.looked);
      return std::exchange(system.looked, {});
    }

    MemorySystem system;
    Question question{
      .program = "gates",
      .nm = "nm",
      .objdump = "objdump",
      .compiler = "clang",
      .target = "",
      .allowed = kAllowed,
      .planted = kPlanted,
      .objects = {"a.o", "b.o", "c.o"},
      .facts = kFacts,
    };
  };

  const Words kAll{"a.o", "b.o", "c.o", "planted.o"};

  TEST_F(
    MathGate,
    LooksAtNothingTwice
  )
  {
    EXPECT_EQ(LooksAt(), kAll);
    system.started = 0;
    EXPECT_EQ(LooksAt(), Words{});
    EXPECT_EQ(system.started, 0u) << "a tool was started though no object changed";
  }

  TEST_F(
    MathGate,
    LooksAtTheChangedObjectAloneAndRefusesItsCall
  )
  {
    static_cast<void>(Check());
    system.files["a.o"] = "sin moho::Unit::Turn(float)\n";
    system.looked.clear();
    const Answer answer = Check();
    EXPECT_EQ(answer.looked, 1u);
    EXPECT_EQ(system.looked, Words{"a.o"});
    EXPECT_EQ(answer.refused, Words{"sin moho::Unit::Turn(float)    (a.o)"});
  }

  /**
   * As a cache or a copy can put an object back: nothing but its bytes says that it is another one.
   */
  TEST_F(
    MathGate,
    SeesOtherBytesOfTheSameSize
  )
  {
    system.files["a.o"] = "memcpy f(int)\n1";
    static_cast<void>(Check());
    system.files["a.o"] = "cos    f(int)\n1";
    ASSERT_EQ(system.files["a.o"].size(), std::string("memcpy f(int)\n1").size());
    EXPECT_EQ(Check().refused.size(), 1u);
  }

  TEST_F(
    MathGate,
    RefusesAgainWhatNobodyCured
  )
  {
    system.files["a.o"] = "sin f(int)\n";
    EXPECT_EQ(Check().refused.size(), 1u);
    const Answer again = Check();
    EXPECT_EQ(again.refused.size(), 1u);
    EXPECT_EQ(again.looked, 0u);
    system.files["a.o"] = "one\n";
    EXPECT_TRUE(Check().refused.empty());
  }

  TEST_F(
    MathGate,
    ANewARenamedAndADeletedObject
  )
  {
    static_cast<void>(Check());
    system.files["d.o"] = "tan f(int)\n";
    question.objects.emplace_back("d.o");
    system.looked.clear();
    EXPECT_EQ(Check().refused, Words{"tan f(int)    (d.o)"});
    EXPECT_EQ(system.looked, Words{"d.o"});

    system.files["e.o"] = system.files.extract("d.o").mapped();
    question.objects.back() = "e.o";
    system.looked.clear();
    EXPECT_EQ(Check().refused, Words{"tan f(int)    (e.o)"});
    EXPECT_EQ(system.looked, Words{}) << "the same bytes under another name";

    question.objects.pop_back();
    EXPECT_TRUE(Check().refused.empty());
    EXPECT_FALSE(system.files[kFacts].contains("tan")) << "what is kept of an object that is gone";
  }

  TEST_F(
    MathGate,
    AChangedListIsComparedWithEveryObjectAndReadsNone
  )
  {
    static_cast<void>(Check());
    system.files[kAllowed] = "pow g()\n";
    system.looked.clear();
    EXPECT_EQ(Check().refused, Words{"pow fa::pow(double, double)    (b.o)"});
    EXPECT_EQ(system.looked, Words{});
  }

  TEST_F(
    MathGate,
    AnotherProgramToolOrTargetLooksAtEverythingAgain
  )
  {
    static_cast<void>(Check());
    system.files["gates"] = "another program";
    EXPECT_EQ(LooksAt(), kAll) << "the program";
    for (const char* const tool : {"nm", "objdump", "clang"}) {
      system.states[tool] += " and a new time";
      EXPECT_EQ(LooksAt(), kAll) << tool;
    }
    question.target = "aarch64-linux-android";
    EXPECT_EQ(LooksAt(), kAll) << "the target";
    EXPECT_EQ(LooksAt(), Words{});
  }

  /**
   * Its library has no sinf, and the headers call sin for it.
   */
  TEST_F(
    MathGate,
    WindowsOnX86HasTheFunctionsForDoublesAlone
  )
  {
    system.files[kAllowed] += "sinf g(float)\n";
    system.files["a.o"] = "sin g(float)\n";
    for (const char* const other : {"", "x86_64-pc-windows-msvc", "i686-linux-android"}) {
      question.target = other;
      EXPECT_EQ(Check().refused, Words{"sin g(float)    (a.o)"}) << other;
    }
    question.target = "i686-pc-windows-msvc";
    EXPECT_EQ(Check().refused, Words{});
    system.files["a.o"] = "sin h(float)\ncos g(float)\npowf fa::pow(double, double)\n";
    EXPECT_EQ(Check().refused.size(), 3u) << "another function, another symbol, and a float one for doubles";
  }

  TEST_F(
    MathGate,
    ACheckThatEndedHalfWayLeavesNothingThatCounts
  )
  {
    system.broken = "objdump";
    EXPECT_THROW(static_cast<void>(Check()), Failure);
    EXPECT_FALSE(system.files.contains(kFacts));
    system.broken.clear();
    EXPECT_EQ(LooksAt(), kAll);

    const std::string whole = system.files[kFacts];
    for (std::size_t size = 0; size + 1 < whole.size(); ++size) { // without its last line end it is whole
      system.files[kFacts] = whole.substr(0, size);
      ASSERT_EQ(LooksAt(), kAll) << "of " << whole.size() << " bytes only " << size;
    }
  }

  TEST_F(
    MathGate,
    FactsThatSomethingElseChangedCountForNothing
  )
  {
    system.files["a.o"] = "sin f(int)\n";
    ASSERT_EQ(Check().refused.size(), 1u);
    const std::string whole = system.files[kFacts];
    std::size_t lines = 0;
    for (std::size_t at = 0; at < whole.size(); at = whole.find('\n', at) + 1, ++lines) {
      system.files[kFacts] = whole.substr(0, at) + whole.substr(whole.find('\n', at) + 1);
      ASSERT_EQ(Check().refused.size(), 1u) << "without line " << lines;
      ASSERT_EQ(system.files[kFacts], whole) << "without line " << lines;
    }
    EXPECT_GT(lines, 6u);
  }

  TEST_F(
    MathGate,
    StopsWhenAnObjectChangesWhileItIsRead
  )
  {
    system.files["a.o"] = "sin f(int)\n";
    system.replaced = "a.o";
    EXPECT_THROW(static_cast<void>(Check()), Failure);
    EXPECT_FALSE(system.files.contains(kFacts)) << "the call of the old object is kept as nothing";
  }

  TEST_F(
    MathGate,
    APathMayHaveAColonAndABlank
  )
  {
    system.files["build: copy/d.o"] = "tan f(int)\n";
    question.objects.emplace_back("build: copy/d.o");
    EXPECT_EQ(Check().refused, Words{"tan f(int)    (build: copy/d.o)"});
  }

  TEST_F(
    MathGate,
    TheListOfObjectsIsWholeOrNothing
  )
  {
    const std::string whole = "a.o\r\nb.o\n\nend\n";
    for (std::size_t size = 0; size + 1 < whole.size(); ++size) { // without its last line end it is whole
      system.files["list"] = whole.substr(0, size);
      EXPECT_THROW(static_cast<void>(scfa::gates::ListIn(system, "list")), Failure) << size;
    }
    system.files["list"] = whole;
    EXPECT_EQ(scfa::gates::ListIn(system, "list"), (Words{"a.o", "b.o"}));
    system.files["list"] = "end\n";
    EXPECT_THROW(static_cast<void>(scfa::gates::ListIn(system, "list")), Failure);
    EXPECT_THROW(static_cast<void>(scfa::gates::ListIn(system, "none")), Failure);
  }

  TEST_F(
    MathGate,
    StopsWhenItNoLongerSeesWhatIsPlanted
  )
  {
    system.files[kPlanted] = "sin libm_gate_planted::GuardedSine()\n";
    EXPECT_THROW(static_cast<void>(Check()), Failure);
    EXPECT_FALSE(system.files.contains(kFacts)) << "what a blind check has seen is kept";
  }

  TEST_F(
    MathGate,
    StopsWhenItSeesNoReviewedCallOrAnObjectIsMissing
  )
  {
    system.files["b.o"] = "two\n";
    EXPECT_THROW(static_cast<void>(Check()), Failure);
    system.files.erase("b.o");
    EXPECT_THROW(static_cast<void>(Check()), Failure);
  }

  TEST_F(
    MathGate,
    MakesMachineCodeOfIntermediateCodeThatNamesAnOperation
  )
  {
    static_cast<void>(Check());
    // The compiler of this system makes nothing, so that the call shows that it was asked.
    system.files["a.o"] = "BC\xc0\xde llvm.sqrt.f64 llvm.sinister.f64";
    EXPECT_EQ(Check().looked, 1u);
    system.files["a.o"] = "BC\xc0\xde llvm.sin.v2f64";
    EXPECT_THROW(static_cast<void>(Check()), Failure);
  }

  TEST(
    MathCalls,
    TheNamesOfTheLibrary
  )
  {
    using scfa::gates::math::IsMathFunction;
    for (const char* const name :
         {"sin", "sinf", "sinl", "erf", "erff", "erfl", "__sincos_stret", "atan2pif", "expl"}) {
      EXPECT_TRUE(IsMathFunction(name)) << name;
    }
    for (const char* const name :
         {"", "f", "l", "sqrt", "floor", "sinff", "__sincos_stretf", "_sin", "fabsf", "sind"}) {
      EXPECT_FALSE(IsMathFunction(name)) << name;
    }
  }

  TEST(
    MathCalls,
    AFunctionHasOneNameOnEachSystem
  )
  {
    using scfa::gates::math::Normalized;
    for (const char* const name : {"f(int)", "f(int) (.cold)", "f(int) (.cold.1)", "f(int) (.cold.12)"}) {
      EXPECT_EQ(Normalized(name), "f(int)");
    }
    EXPECT_EQ(Normalized("f(int) (.cold.1) g"), "f(int) (.cold.1) g");
    EXPECT_EQ(
      Normalized("g(std::__ndk1::vector<std::__ndk1::span<int> >)"), "g(std::__1::vector<std::__1::span<int>>)"
    );
    // As Windows writes them, and as the list does.
    for (const auto& [windows, here] : std::to_array<std::pair<const char*, const char*>>({
           {"double __cdecl fa::asin(double)", "fa::asin(double)"},
           {"public: virtual void __cdecl moho::CSimDriver::GetSyncData(struct moho::SSyncData *&)",
            "moho::CSimDriver::GetSyncData(moho::SSyncData*&)"},
           {"void __cdecl `anonymous namespace'::ApplySharedStart(struct 0x5A7AE12D::SkewClock &, int, int, class "
            "moho::CClientManagerImpl &)",
            "(anonymous namespace)::ApplySharedStart((anonymous namespace)::SkewClock&, int, int, "
            "moho::CClientManagerImpl&)"},
           // the number of a file loses its leading zeros
           {"void __cdecl `anonymous namespace'::Start(struct 0x2F5CD22::SkewClock &)",
            "(anonymous namespace)::Start((anonymous namespace)::SkewClock&)"},
           {"public: float __thiscall A::Raw(struct A::SUnit const &, unsigned __int64)const ",
            "A::Raw(A::SUnit const&, unsigned long) const"},
           {"class B<enum E, void (__cdecl *)(int)> __cdecl f<class C>(void)", "f<C>()"},
           {"int __cdecl g(struct superclass __cdecl *, class_x)", "g(superclass __cdecl*, class_x)"},
           {"_GLOBAL__sub_I_A.cpp", "_GLOBAL__sub_I_A.cpp"},
           // A lambda is of the function that it stands in, and its number is one of the file.
           {"public: auto __cdecl `private: void __cdecl A::f(struct B &, "
            "int)'::`1'::<lambda_10>::operator()(void)const ",
            "A::f(B&, int)"},
           {"public: auto __cdecl `public: auto __cdecl `void __cdecl `anonymous namespace'::f(void)'::`2'::<lambda_1>"
            "::operator()(int)const '::`1'::<lambda_2>::operator()(void)const ",
            "(anonymous namespace)::f()"},
           {"A::f(B&, int)::$_0::operator()() const", "A::f(B&, int)"},
           {"A::f() const::$_12::operator()(int) const::$_13::operator()() const", "A::f() const"},
           {"(anonymous namespace)::$_3::operator()(int) const", "(anonymous namespace)::$_3::operator()(int) const"},
           {"g<f(int)::$_0>(f(int)::$_0&)", "g<f(int)::$_0>(f(int)::$_0&)"},
           {"auto __cdecl <lambda_3>::operator()(int)const ", "<lambda_3>::operator()(int) const"},
         })) {
      EXPECT_EQ(Normalized(windows), here);
    }
  }

  /**
   * As the tools of Apple print an object: sections with a segment, '_' before each name, labels of the assembler.
   */
  TEST(
    MathCalls,
    OfAMachOObject
  )
  {
    const auto calls = scfa::gates::math::CallsIn(
      "a.o:\tfile format mach-o arm64\n\nDisassembly of section __TEXT,__text:\n\n0000000000000000 <ltmp0>:\n"
      "       0:      \tbl\t0x0 <ltmp0>\n\t\t0000000000000000:  ARM64_RELOC_BRANCH26\t_sinf\n"
      "0000000000000010 <moho::Later()>:\n\t\t0000000000000010:  ARM64_RELOC_BRANCH26\t_cos-0x4\n"
      "\nDisassembly of section __TEXT,__StaticInit:\n\n0000000000000020 <ltmp3>:\n"
      "\t\t0000000000000020:  ARM64_RELOC_BRANCH26\t_tan\n"
      "0000000000000030 <__GLOBAL__sub_I_A.cpp>:\n\t\t0000000000000030:  ARM64_RELOC_BRANCH26\t_exp\n",
      "RELOCATION RECORDS FOR [__text]:\nOFFSET TYPE VALUE\n0000000000000000 ARM64_RELOC_BRANCH26     _sinf\n\n"
      "RELOCATION RECORDS FOR [__const]:\nOFFSET TYPE VALUE\n0000000000000000 ARM64_RELOC_UNSIGNED     _pow\n",
      scfa::gates::math::Format::MachO,
      [](std::string_view address) {
      return address == "0000000000000000" ? "moho::First()" : "";
    }
    );
    EXPECT_EQ(
      calls,
      (scfa::gates::math::Calls{
        {"sinf", "moho::First()"},
        {"cos", "moho::Later()"},
        {"tan", "_GLOBAL__sub_I_"},
        {"exp", "_GLOBAL__sub_I_A.cpp"},
        {"pow", "(an address in data)"}
      })
    );
  }

  /**
   * As the tools print an object of Windows: a section for each function, and '_' before a name of C on x86.
   */
  TEST(
    MathCalls,
    OfAWindowsObject
  )
  {
    const auto calls = scfa::gates::math::CallsIn(
      "a.obj:\tfile format coff-x86-64\n\nDisassembly of section .text:\n\n"
      "0000000000000000 <public: void __cdecl A::Tick(struct B *)>:\n"
      "       0:      \tcallq\t0x5 <public: void __cdecl A::Tick(struct B *)+0x5>\n"
      "\t\t0000000000000001:  IMAGE_REL_AMD64_REL32\tsinf\n"
      "\t\t0000000000000008:  IMAGE_REL_AMD64_REL32\t__imp_hypotf\n"
      "0000000000000010 <_f>:\n\t\t00000012:  IMAGE_REL_I386_REL32\t_cos\n"
      "\t\t00000018:  IMAGE_REL_I386_DIR32\t__imp___hypot\n\t\t00000020:  IMAGE_REL_I386_REL32\t_floor\n"
      "0000000000000030 <__GLOBAL__sub_I_A.cpp>:\n\t\t00000032:  IMAGE_REL_I386_REL32\t_tan\n",
      "RELOCATION RECORDS FOR [.text]:\nOFFSET TYPE VALUE\n0000000000000001 IMAGE_REL_AMD64_REL32 sinf\n\n"
      "RELOCATION RECORDS FOR [.rdata]:\nOFFSET TYPE VALUE\n0000000000000000 IMAGE_REL_AMD64_ADDR64 pow\n",
      scfa::gates::math::Format::Coff,
      [](std::string_view) {
      return std::string{};
    }
    );
    EXPECT_EQ(
      calls,
      (scfa::gates::math::Calls{
        {"sinf", "A::Tick(B*)"},
        {"hypotf", "A::Tick(B*)"},
        {"cos", "_f"},
        {"hypot", "_f"},
        {"tan", "_GLOBAL__sub_I_A.cpp"},
        {"pow", "(an address in data)"}
      })
    );
  }

  /**
   * The compiler writes beside the code how often a recorded game called each function. That is no address in data.
   */
  TEST(
    MathCalls,
    OfAnElfObjectWithAProfile
  )
  {
    const auto calls = scfa::gates::math::CallsIn(
      "a.o:\tfile format elf64-x86-64\n\nDisassembly of section .text.hot.:\n\n0000000000000000 <moho::Tick()>:\n"
      "       0:      \tcallq\t0x5 <moho::Tick()+0x5>\n\t\t0000000000000001:  R_X86_64_PLT32\texpf-0x4\n",
      "RELOCATION RECORDS FOR [.text.hot.]:\nOFFSET TYPE VALUE\n0000000000000001 R_X86_64_PLT32 expf-0x4\n\n"
      "RELOCATION RECORDS FOR [.llvm.call-graph-profile]:\nOFFSET TYPE VALUE\n0000000000000000 R_X86_64_NONE expf\n\n"
      "RELOCATION RECORDS FOR [.data]:\nOFFSET TYPE VALUE\n0000000000000000 R_X86_64_64 sin\n",
      scfa::gates::math::Format::Elf,
      [](std::string_view) {
      return std::string{};
    }
    );
    EXPECT_EQ(calls, (scfa::gates::math::Calls{{"expf", "moho::Tick()"}, {"sin", "(an address in data)"}}));
  }

  TEST(
    X87Includes,
    StayInTheirLayers
  )
  {
    struct Case
    {
      const char* file;
      const char* text;
      bool wrong;
    };
    const auto cases = std::to_array<Case>({
      {"src/moho/sim/Sim.cpp", "#include \"legacy/math/X87Math.h\"\n", false},
      {"src/moho/sim/Sim.cpp", "#include \"legacy/math/X87Soft.h\"\n", true},
      {"src/moho/sim/Sim.cpp", "int a;\n \t# \t include\t<legacy/math/x87/fast/A.h>", true},
      {"src/moho/sim/Sim.cpp", "#include \"../math/x87/common/A.h\"\r\n", true},
      {"src/moho/sim/Sim.cpp", "#include \"legacy/math/X87MathSoft.h\"\n", true},
      {"src/legacy/math/X87Math.h", "#include \"legacy/math/X87MathSoft.h\"\n", false},
      {"src/moho/sim/Sim.cpp", "#include \"legacy/math/X87Fma.h\"\n", true},
      {"src/legacy/math/X87Math.cpp", "#include \"legacy/math/X87Fma.h\"\n", false},
      {"src/legacy/math/x87/X87SoftFma.cpp", "#include \"legacy/math/X87Fma.h\"\n", false},
      {"src/moho/sim/Sim.cpp", "#include \"legacy/math/X87Routines.h\"\n", true},
      {"src/legacy/math/X87Math.cpp", "#include \"legacy/math/X87Routines.h\"\n", false},
      {"src/moho/sim/Sim.cpp", "#include \"legacy/math/x87/X87SoftTrig.cpp\"\n", true},
      {"tests/x87_soft/X87VisibleTests.cpp", "#include \"legacy/math/x87/X87SoftTrig.cpp\"\n", false},
      {"tests/x87_soft/X87SoftTests.cpp", "#include \"legacy/math/x87/X87FastRoutines.h\"\n", true},
      {"src/moho/sim/Sim.cpp", "// #include \"legacy/math/X87Soft.h\"\n", false},
      {"src/legacy/math/x87/fast/A.h", "#include \"legacy/math/x87/common/B.h\"\n", false},
      {"src/legacy/math/x87/fast/A.h", "#include \"legacy/math/x87/model/B.h\"\n", true},
      {"src/legacy/math/x87/fast/A.h", "#include \"legacy/math/x87/intel/B.h\"\n", true},
      {"src/legacy/math/x87/model/A.h", "#include \"legacy/math/x87/fast/B.h\"\n", true},
      {"src/legacy/math/x87/model/A.h", "#include \"legacy/math/x87/intel/B.h\"\n", false},
      {"src/legacy/math/x87/fast/A.h", "#include \"B.h\"\n", true},
      {"src/legacy/math/x87/fast/A.h", "#include \"platform/NanSign.h\"\n#include <cmath>\n", false},
      {"src/legacy/math/x87/X87SoftTrig.cpp", "#include \"legacy/math/x87/fast/A.h\"\n", false},
    });
    for (const Case& one : cases) {
      EXPECT_EQ(!scfa::gates::x87::Wrong(one.file, one.text).empty(), one.wrong) << one.file << ": " << one.text;
    }
  }

  TEST(
    X87Includes,
    EachSourceIsReadAndNoneMayBeMissing
  )
  {
    MemorySystem system;
    system.files = {{"r/a.h", "#include <cmath>\n"}, {"r/b.cpp", "#include \"legacy/math/X87Soft.h\"\n"}};
    EXPECT_EQ(scfa::gates::x87::Check(system, "r", {"a.h", "b.cpp"}).size(), 1u);
    EXPECT_THROW(static_cast<void>(scfa::gates::x87::Check(system, "r", {"a.h", "c.cpp"})), Failure);
  }
} // namespace
