// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The gates that give a NaN the bits of a PC (src/platform/NanSign.h), and that nothing in the engine goes round them.
// No engine code, so it builds in seconds.

#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <filesystem>
#include <format>
#include <fstream>
#include <initializer_list>
#include <regex>
#include <string>
#include <utility>

#include <gtest/gtest.h>

#include "NanSignRule.h"
#include "platform/NanSign.h"
#include "moho/math/Quaternion.h"
#include "moho/math/Simd.h"
#include "moho/math/Vector3.h"

namespace
{
  using namespace nan_sign_tests;

  /**
   * Each is a call, so that the processor computes and takes the operands in this order.
   */
  [[nodiscard, gnu::noinline]] float Sum(
    float a,
    float b
  )
  {
    return a + b;
  }
  [[nodiscard, gnu::noinline]] float Difference(
    float a,
    float b
  )
  {
    return a - b;
  }
  [[nodiscard, gnu::noinline]] float Product(
    float a,
    float b
  )
  {
    return a * b;
  }
  [[nodiscard, gnu::noinline]] float Quotient(
    float a,
    float b
  )
  {
    return a / b;
  }
  [[nodiscard, gnu::noinline]] float Minus(
    float a,
    float
  )
  {
    return -a;
  }
  [[nodiscard, gnu::noinline]] float Size(
    float a,
    float
  )
  {
    return platform::Abs(a);
  }
  [[nodiscard, gnu::noinline]] float WithSign(
    float a,
    float b
  )
  {
    return platform::CopySign(a, b);
  }
  [[nodiscard, gnu::noinline]] float Root(
    float a,
    float
  )
  {
    return __builtin_sqrtf(a);
  }
  [[nodiscard, gnu::noinline]] float ThroughDouble(
    float a,
    float b
  )
  {
    return static_cast<float>(static_cast<double>(a) * static_cast<double>(b));
  }

  [[nodiscard, gnu::noinline]] float MinusOfProduct(
    float a,
    float b
  )
  {
    return platform::Minus(a * b);
  }
  [[nodiscard, gnu::noinline]] float ProductOfMinus(
    float a,
    float b
  )
  {
    return platform::Minus(a) * b;
  }

  constexpr std::uint32_t kSign = 0x80000000u;

  /**
   * What each gives on x86, in the bits.
   */
  struct Operation
  {
    const char* name;
    float (*engine)(float, float);
    std::uint32_t (*onPc)(float result, std::uint32_t a, std::uint32_t b);
  };
  constexpr std::array<Operation, 11> kOperations{{
    {"a + b", Sum, OnPc},
    {"a - b", Difference, OnPc},
    {"a * b", Product, OnPc},
    {"a / b", Quotient, OnPc},
    {"-a",
     Minus,
     [](float, std::uint32_t a, std::uint32_t) {
    return a ^ kSign;
  }},
    {"abs a",
     Size,
     [](float, std::uint32_t a, std::uint32_t) {
    return a & ~kSign;
  }},
    {"a with the sign of b",
     WithSign,
     [](float, std::uint32_t a, std::uint32_t b) {
    return (a & ~kSign) | (b & kSign);
  }},
    {"root of a",
     Root,
     [](float result, std::uint32_t a, std::uint32_t) {
    return OnPc(result, a, a);
  }},
    {"a * b as a double", ThroughDouble, OnPc},
    // platform::Minus: a NaN keeps its sign, as in the original game. A plain minus turns it, and ARM64 joins it to the
    // product.
    {"-0 - a * b", MinusOfProduct, OnPc},
    {"(-0 - a) * b", ProductOfMinus, OnPc},
  }};

  /**
   * Of two NaNs the first operand goes on, and a compiler may swap the operands: so which one it is differs from build
   * to build, on PCs too, and no test can say it.
   */
  [[nodiscard]] bool TwoNaNs(
    const std::uint32_t a,
    const std::uint32_t b
  )
  {
    return a != b && std::isnan(std::bit_cast<float>(a)) && std::isnan(std::bit_cast<float>(b));
  }

  TEST(
    NanSign,
    EachOperationOfTheEngineLeavesWithTheBitsOfAPc
  )
  {
    for (const Operation& operation : kOperations) {
      for (const std::uint32_t a : kNumbers) {
        for (const std::uint32_t b : kNumbers) {
          if (TwoNaNs(a, b)) {
            continue;
          }
          const float result = operation.engine(
            platform::NanFromPc(std::bit_cast<float>(a)), platform::NanFromPc(std::bit_cast<float>(b))
          );
          EXPECT_EQ(Bits(platform::NanToPc(result)), operation.onPc(result, a, b))
            << std::format("{}, a {:08X}, b {:08X}, gave {:08X}", operation.name, a, b, Bits(result));
        }
      }
    }
  }

  /**
   * The engine computes on with a NaN for many operations before a gate, and one wrong sign on the way would show
   * there. The last sum of all bits is the one of an x86-64 processor.
   */
  TEST(
    NanSign,
    LongChainsOfOperationsLeaveWithTheBitsOfAPc
  )
  {
    std::uint64_t random = 978;
    const auto next = [&random] {
      random = random * 6364136223846793005u + 1442695040888963407u;
      return static_cast<std::uint32_t>(random >> 33);
    };
    std::uint64_t sum = 0;
    int withoutValue = 0;
    for (int chain = 0; chain < 200'000; ++chain) {
      std::array<std::uint32_t, 4> onPc{};
      std::array<float, 4> engine{};
      for (std::size_t slot = 0; slot < onPc.size(); ++slot) {
        onPc[slot] = kNumbers[next() % kNumbers.size()];
        engine[slot] = platform::NanFromPc(std::bit_cast<float>(onPc[slot]));
      }
      for (int step = 0; step < 24; ++step) {
        const Operation& operation = kOperations[next() % kOperations.size()];
        const std::size_t a = next() % onPc.size();
        const std::size_t b = next() % onPc.size();
        const std::size_t to = next() % onPc.size();
        if (TwoNaNs(onPc[a], onPc[b])) {
          continue;
        }
        const float result = operation.engine(engine[a], engine[b]);
        onPc[to] = operation.onPc(result, onPc[a], onPc[b]);
        engine[to] = result;
      }
      for (std::size_t slot = 0; slot < onPc.size(); ++slot) {
        const std::uint32_t left = Bits(platform::NanToPc(engine[slot]));
        ASSERT_EQ(left, onPc[slot]) << "chain " << chain;
        withoutValue += std::isnan(engine[slot]) ? 1 : 0;
        sum = (sum ^ left) * 1099511628211u;
      }
    }
    EXPECT_GT(withoutValue, 100'000);
    EXPECT_EQ(sum, 0x4DD396E46D6B6CA5u) << std::format("the sum is {:016X}", sum);
  }

  /**
   * Four lanes at once give what platform::Abs gives for each.
   */
  TEST(
    NanSign,
    TheSizesOfFourLanesAreThoseOfOne
  )
  {
    for (const std::uint32_t a : kNumbers) {
      const float lanes[4] = {std::bit_cast<float>(a), 1.0f, std::bit_cast<float>(a ^ kSign), -2.0f};
      float sizes[4];
      moho::math::simd::Store4(sizes, moho::math::simd::Abs(moho::math::simd::Load4(lanes)));
      for (int i = 0; i < 4; ++i) {
        EXPECT_EQ(Bits(sizes[i]), Bits(platform::Abs(lanes[i]))) << std::format("{:08X} lane {}", a, i);
      }
    }
  }

  /**
   * The minus of a vector is the original's subtraction in each lane, which leaves a NaN its sign.
   */
  TEST(
    NanSign,
    TheMinusOfAVectorIsThatOfEachLane
  )
  {
    for (const std::uint32_t a : kNumbers) {
      const float x = std::bit_cast<float>(a);
      const float lanes[4] = {x, 1.0f, std::bit_cast<float>(a ^ kSign), -2.0f};
      float turned[4];
      moho::math::simd::Store4(turned, moho::math::simd::Neg(moho::math::simd::Load4(lanes)));
      const moho::math::Vector3f vector = -moho::math::Vector3f(lanes[0], lanes[1], lanes[2]);
      const moho::math::Quaternionf quaternion = -moho::math::Quaternionf(lanes[0], lanes[1], lanes[2], lanes[3]);
      const float all[] = {
        turned[0],
        turned[1],
        turned[2],
        turned[3],
        vector.x,
        vector.y,
        vector.z,
        lanes[3],
        quaternion.w,
        quaternion.x,
        quaternion.y,
        quaternion.z
      };
      for (int i = 0; i < 12; ++i) {
        const float expected = i == 7 ? lanes[3] : platform::Minus(lanes[i % 4]);
        EXPECT_EQ(Bits(all[i]), Bits(expected)) << std::format("{:08X} value {}", a, i);
      }
      if (std::isnan(x)) {
        EXPECT_EQ(Bits(turned[0]), a);
      }
    }
  }

  /**
   * For a number platform::Minus is the minus, a zero's sign included.
   */
  TEST(
    NanSign,
    MinusTurnsEveryNumber
  )
  {
    static_assert(platform::Minus(2.5f) == -2.5f && platform::Minus(-0.25) == 0.25);
    for (const std::uint32_t a : kNumbers) {
      const float value = std::bit_cast<float>(a);
      if (!std::isnan(value)) {
        EXPECT_EQ(Bits(platform::Minus(value)), a ^ kSign);
        EXPECT_EQ(platform::Minus(static_cast<double>(value)), -static_cast<double>(value));
      }
    }
  }

  /**
   * Each number comes back from a gate as it went in, one by one and in a structure.
   */
  TEST(
    NanSign,
    TheGatesGiveBackWhatTheyTook
  )
  {
    using Vector = std::array<float, 3>;
    for (const std::uint32_t a : kNumbers) {
      const float engine = platform::NanFromPc(std::bit_cast<float>(a));
      EXPECT_EQ(Bits(platform::NanToPc(engine)), a);
      EXPECT_EQ(platform::SignBit(engine), (a & kSign) != 0u);
      const Vector turned = platform::NansToPc(Vector{engine, 1.0f, engine});
      EXPECT_EQ(Bits(turned[0]), a);
      EXPECT_EQ(Bits(turned[1]), 0x3F800000u);
      EXPECT_EQ(Bits(turned[2]), a);
      EXPECT_EQ(Bits(platform::NansFromPc(turned)[2]), Bits(engine));
    }
    EXPECT_EQ(Bits(platform::NanToPc(platform::kPositiveNaN)), 0x7FC00000u);
    EXPECT_EQ(Bits(platform::NanToPc(static_cast<float>(platform::kInvalidResult))), 0xFFC00000u);
  }

  /**
   * The tests that read the source, for a program that runs away from it (android-sim.yml).
   */
  class NanSignSource : public ::testing::Test
  {
  protected:
    void SetUp() override
    {
      if (!std::filesystem::exists(std::filesystem::path(SCFA_NAN_SIGN_SOURCE_DIR) / "src/platform/NanSign.h")) {
        GTEST_SKIP() << "the source is not here: " << SCFA_NAN_SIGN_SOURCE_DIR;
      }
    }
  };

  /**
   * The lines of the files below `folders` that `wrong` finds and `right` does not, comments left out.
   */
  [[nodiscard]] std::string LinesWith(
    const std::initializer_list<const char*> folders,
    const std::regex& wrong,
    const std::regex& right,
    const std::initializer_list<const char*> hints, // one of them is in each line that `wrong` finds: most have none
    const std::initializer_list<const char*> apart = {} // parts of paths that the rule leaves out, each for a reason
  )
  {
    std::string found;
    for (const char* const folder : folders) {
      const std::filesystem::path root = std::filesystem::path(SCFA_NAN_SIGN_SOURCE_DIR) / folder;
      for (const auto& entry : std::filesystem::recursive_directory_iterator(root)) {
        const std::string kind = entry.path().extension().string();
        if (kind != ".cpp" && kind != ".h" && kind != ".inl") {
          continue;
        }
        const std::string path = entry.path().generic_string();
        if (std::ranges::any_of(apart, [&](const char* const part) {
          return path.contains(part);
        })) {
          continue;
        }
        std::ifstream file(entry.path());
        int number = 0;
        for (std::string line; std::getline(file, line);) {
          ++number;
          if (std::ranges::none_of(hints, [&](const char* const hint) {
            return line.contains(hint);
          })) {
            continue;
          }
          const std::size_t first = line.find_first_not_of(" \t");
          if (first == std::string::npos || line[first] == '*' || line.compare(first, 2, "/*") == 0) {
            continue;
          }
          line.resize(std::min(line.size(), line.find("//")));
          if (std::regex_search(line, wrong) && !std::regex_search(line, right)) {
            found += std::format("{}:{}: {}\n", entry.path().filename().string(), number, line.substr(first));
          }
        }
      }
    }
    return found;
  }

  TEST_F(
    NanSignSource,
    TheEngineHasOnePositiveNaN
  )
  {
    const std::regex wrong(R"(quiet_NaN|signaling_NaN|\bNAN\b|__builtin_nan|0x7[fF][cC]00)");
    EXPECT_EQ(
      LinesWith(
        {"src/moho", "src/scfa/core", "src/lua", "src/legacy", "src/server", "src/remote"},
        wrong,
        std::regex(R"(-NAN\(IND\))"),
        {"NaN", "NAN", "nan", "0x7"}
      ),
      ""
    ) << "Use platform::kPositiveNaN (src/platform/NanSign.h): on ARM64 this one looks like the NaN that an operation "
         "makes, and leaves for the checksum or a script with the wrong sign.";
  }

  TEST_F(
    NanSignSource,
    TheSimulationTakesNoSignByItself
  )
  {
    const std::regex wrong(R"((^|[^A-Za-z0-9_])_?(fabsf?|copysignf?|signbit)\s*\()");
    EXPECT_EQ(
      LinesWith(
        {"src/moho/ai",
         "src/moho/animation",
         "src/moho/collision",
         "src/moho/command",
         "src/moho/console",
         "src/moho/containers",
         "src/moho/debug",
         "src/moho/effects",
         "src/moho/entity",
         "src/moho/math",
         "src/moho/misc",
         "src/moho/net",
         "src/moho/path",
         "src/moho/projectile",
         "src/moho/resource",
         "src/moho/script",
         "src/moho/serialization",
         "src/moho/sim",
         "src/moho/task",
         "src/moho/terrain",
         "src/moho/unit",
         "src/scfa/core",
         "src/lua",
         "src/legacy",
         "src/server",
         "src/remote"},
        wrong,
        std::regex("__builtin_|[A-Za-z]_fabs"),
        {"fabs", "copysign", "signbit"},
        {
          "/terrain/water/",          // the water that is drawn
          "/legacy/math/Libm.cpp",    // asin, where 0.5 <= |x| < 1
          "/moho/net/Common.cpp",     // the times of the messages
          "/server/ServerMain.cpp",   // whether a number of a JSON text is whole
          "/remote/FrameBuilder.cpp", // here and below: a size is compared, and no message holds it
          "/remote/PoseTracker.cpp",
          "/remote/client/",
          "/remote/wire/EntityFrame.cpp",
          "/remote/wire/Quantize.cpp",
        }
      ),
      ""
    ) << "Use Abs, CopySign or SignBit of src/platform/NanSign.h: on ARM64 a NaN has the opposite sign of a PC's.";
  }

  /**
   * The compiler makes a turned sign of `-0.0f - x` and of `x * -1.0f`, where the original computes and a NaN keeps its
   * sign (https://github.com/Draiget/scfa-re/issues/986). A plain `-x` stays where the original turns the sign itself.
   */
  TEST_F(
    NanSignSource,
    TheSimulationWritesTheOriginalsMinus
  )
  {
    EXPECT_EQ(
      LinesWith(
        {"src/moho", "src/scfa/core", "src/lua", "src/legacy", "src/server", "src/remote"},
        std::regex(R"((-0\.0f? *- *[A-Za-z_(])|([*/]=? *-1\.0f?\b)|(-1\.0f? *\*))"),
        std::regex("^$"),
        {"-0.0", "-1.0"},
        {"/moho/app/", "/moho/mesh/", "/moho/render/", "/moho/terrain/", "/moho/ui/"} // what is only drawn
      ),
      ""
    ) << "Use platform::Minus (src/platform/NanSign.h), or the minus of the vector types, which does the same.";
  }

  /**
   * A plain `-x` turns the sign of a NaN too. It is right where the original turns the sign itself, which takes a look
   * at its code: each of those is in the list, beside whole numbers, whose names are there as well.
   */
  TEST_F(
    NanSignSource,
    EachPlainMinusOfTheSimulationIsKnown
  )
  {
    const std::regex wrong(
      R"((^|[=(,?:{<>|&*/+[]|return) *-(?!k[A-Z]|std::numeric_limits|scfa::pInf|FLT_MAX|MAX_WBITS)[A-Za-z_(])"
    );
    const std::regex known(
      // the sign turned by the original
      R"(-(pitch|mPitch)\) \* kHalfScale|= -fa::atan2|= -fa::sin\(pitch\)|^ *-fa::sin\(elevationAngle\),|, -thighRoll\))"
      R"(|CopySign\(mAccel, -speed\)|atan2\(-boneAxis\.x|FRand\(-(jitter|maxZigZag|halfRange[XYZ]),)"
      R"(|\{-sh, 0\.0f, ch\}|cp, -sp\}|\{cr, -sr,|-(zLane|xLane);)"
      // the minus of a vector, which is the original's
      R"(|bestAxis = -bestAxis;|Direction\((lhs|rhs), -bestAxis\)|relativeOrientation = -relativeOrientation;)"
      // compared, drawn, printed or made a whole number: the sign of a NaN goes no further
      R"(|< -Extent\[i\]|\? -[xz][12] : |-gravity\.y\)|step\.x, -step\.z\)|-direction\.x \* kCommand|-finalWidth)"
      R"(|return -static_cast<double>\(gSkewClock|, -simDriver->GetSimSpeed\(\)|^ *return -\(?t[xyz]|, -x\);)"
      R"(|r\.r\[3\]\.[xyz] = -\()"
      // whole numbers, and a text
      R"(|-(radius|step|newStep|ring|border|amount|bitDelta|retCount)\b|-\((resumeArgCount|signedSeconds|totalSeconds) \+ 1|\(-below\))"
    );
    EXPECT_EQ(
      LinesWith(
        {"src/moho/ai",      "src/moho/animation",     "src/moho/collision",
         "src/moho/command", "src/moho/console",       "src/moho/containers",
         "src/moho/debug",   "src/moho/effects",       "src/moho/entity",
         "src/moho/math",    "src/moho/misc",          "src/moho/net",
         "src/moho/path",    "src/moho/projectile",    "src/moho/resource",
         "src/moho/script",  "src/moho/serialization", "src/moho/sim",
         "src/moho/task",    "src/moho/unit"},
        wrong,
        known,
        {"-"},
        {"/math/x87/", "/math/X87", "/math/Libm", "/math/GeomQueries.cpp"}
        // the x87 processor and libraries, checked apart
      ),
      ""
    ) << "Look at what the original does here. Where it subtracts from -0.0 or multiplies by -1.0: platform::Minus "
         "(src/platform/NanSign.h). Where it turns the sign: a row in this list.";
  }

  TEST_F(
    NanSignSource,
    EachNumberOfAScriptComesThroughAGate
  )
  {
    const std::regex wrong(R"(value\.n\s*=[^=])");
    const std::regex right(
      // Whole numbers, what the parsers read, and results with the sign of their operand.
      R"(value\.n = (platform::|static_cast<(float|lua_Number)>\((index|value|number|key|newCount|actualArgCount|functionState->nk|LuaDebugGetTObjectSize\(object\)|va_arg\(argp, int\))( \+ 1)?\);|parsed;|numberValue;|index;|r;|LuaBitwiseResult\(|-0\.0f - ))"
    );
    EXPECT_EQ(LinesWith({"src/lua"}, wrong, right, {"value.n = "}), "")
      << "A number of the engine needs platform::NanToPc, the result of a script's operation platform::ScriptResult.";
    EXPECT_EQ(LinesWith({"src/moho"}, std::regex(R"(value\.n\b)"), std::regex("NanFromPc|isnan"), {"value.n"}), "")
      << "A number that is read from a script needs platform::NanFromPc, best through the functions of Lua.";
  }

  /**
   * The server's messages and the sums of its records.
   */
  TEST_F(
    NanSignSource,
    EachFloatOfAServersMessageComesThroughAGate
  )
  {
    const std::regex wrong(R"((bit_cast<float>|bit_cast<std::u?int32_t>|sizeof\((float|value)\)))");
    EXPECT_EQ(
      LinesWith(
        {"src/remote", "src/server"},
        wrong,
        std::regex(
          R"(NanToPc|NanFromPc|FloatToWire|FloatFromWire|static_assert|bit_cast<std::int32_t>\((k|child)|std::vector<|constexpr)"
        ),
        {"bit_cast", "sizeof(float)", "sizeof(value)"},
        {
          "/server/RoomScriptData.cpp",          // a script's bytes, which hold a PC's bits as they are
          "/remote/ViewPackets.cpp",             // a key inside one process
          "/remote/ViewAudit.cpp",               // walks over the bytes of a message, and compares two of one program
          "/remote/client/NetworkSimDriver.cpp", // the camera's matrix into the report that EncodeCameras turns
          "/remote/client/ServerViewClient.cpp", // GameInfo, turned behind the copy
          "/remote/client/SyncRebuilder.cpp",    // whether two values here are the same
        }
      ),
      ""
    ) << "Use FloatToWire and FloatFromWire of src/remote/wire/WireFloat.h.";
  }

  /**
   * Files that are used in place or copied whole. BinaryReader and BinaryWriter need no rule: they take no float and no
   * structure by its bytes (tests/core/BinaryIoTests.cpp).
   */
  TEST_F(
    NanSignSource,
    EachFloatOfAFileComesThroughAGate
  )
  {
    EXPECT_EQ(
      LinesWith({"src/moho/animation"}, std::regex(R"(\brecord\.m(Basis|Rest|Local))"), std::regex("^$"), {"record.m"}),
      ""
    ) << "The floats of a bone's record hold a PC's bits: platform::NansFromPc.";
    EXPECT_NE(
      LinesWith({"src/moho/resource"}, std::regex(R"(TurnNansOfScaFile\(fileData)"), std::regex("^$"), {"TurnNans"}), ""
    ) << "An animation is used in place, so LoadScaFile turns its floats.";
  }

  TEST_F(
    NanSignSource,
    EachFloatOfAnOrderComesThroughAGate
  )
  {
    const std::regex wrong(
      R"((stream\.Write|reader\.ReadExact)\(.*\b(pos|mPos|heading|location|transform|targetPosition|worldPos|mOri|unk4C)\b)"
    );
    EXPECT_EQ(LinesWith({"src/moho/net", "src/moho/misc"}, wrong, std::regex("Floats"), {".Write(", ".ReadExact("}), "")
      << "An order holds floats as a PC does: WriteFloats in CMarshaller, ReadFloats in CDecoder.";
  }
} // namespace
