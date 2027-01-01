// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Numbers and their texts are those of Windows on every system (src/platform/NumberText.h, issue #1087). On Windows
// each row is also asked of its own C library, so the rows are what Windows answers and not what somebody wrote down.

#include <bit>
#include <cerrno>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <format>
#include <limits>
#include <string>
#include <string_view>
#include <thread>

#include <gtest/gtest.h>

#include "platform/NanSign.h"
#include "platform/NumberText.h"
#include "platform/SimulationThread.h"
#include "platform/PlatformDefines.h"

namespace
{
  constexpr std::int32_t kLeast = std::numeric_limits<std::int32_t>::min();
  constexpr std::int32_t kMost = std::numeric_limits<std::int32_t>::max();
  constexpr std::uint32_t kAll = std::numeric_limits<std::uint32_t>::max();

  struct SWhole
  {
    const char* text;
    int base;
    std::int32_t asInt;
    std::uint32_t asUnsigned;
    int length;           // of the text that was read
    bool outsideInt;      // errno says so
    bool outsideUnsigned; // as well
  };

  constexpr SWhole kWholes[] = {
    {"0", 10, 0, 0u, 1, false, false},
    {"42", 10, 42, 42u, 2, false, false},
    {" \t\n\v\f\r+7 ", 10, 7, 7u, 8, false, false},
    {"-1", 10, -1, kAll, 2, false, false},
    {"-1", 16, -1, kAll, 2, false, false},
    {"2147483647", 10, kMost, 2147483647u, 10, false, false},
    {"2147483648", 10, kMost, 2147483648u, 10, true, false},
    {"-2147483648", 10, kLeast, 2147483648u, 11, false, false},
    {"-2147483649", 10, kLeast, 2147483647u, 11, true, false},
    {"4294967295", 10, kMost, kAll, 10, true, false},
    {"4294967296", 10, kMost, kAll, 10, true, true},
    {"-4294967295", 10, kLeast, 1u, 11, true, false},
    {"-4294967296", 10, kLeast, kAll, 11, true, true},
    {"5000000000", 10, kMost, kAll, 10, true, true},
    {"99999999999999999999999", 10, kMost, kAll, 23, true, true},
    {"-99999999999999999999999", 10, kLeast, kAll, 24, true, true},
    {"FFFFFFFF", 16, kMost, kAll, 8, true, false},
    {"0xfffffffff!", 16, kMost, kAll, 11, true, true},
    {"-FFFFFFFFF", 16, kLeast, kAll, 10, true, true},
    {"zz", 36, 1295, 1295u, 2, false, false},
    {"0x10", 10, 0, 0u, 1, false, false},
    {"101", 2, 5, 5u, 3, false, false},
    {"0b101", 2, 0, 0u, 1, false, false}, // newer C libraries read 5
    {" -0B1", 2, 0, 0u, 3, false, false},
    {"0b1", 0, 0, 0u, 1, false, false},
    {"0x", 16, 0, 0u, 0, false, false}, // others read the 0
    {" -0Xg", 16, 0, 0u, 0, false, false},
    {"0x", 0, 0, 0u, 0, false, false},
    {"0x", 10, 0, 0u, 1, false, false},
    {"0x", 36, 33, 33u, 2, false, false},
    {"-0x1F", 0, -31, 4294967265u, 5, false, false},
    {"017", 0, 15, 15u, 3, false, false},
    {"0b1", 16, 177, 177u, 3, false, false},
    {"12unit", 10, 12, 12u, 2, false, false},
    {"3.9", 10, 3, 3u, 1, false, false},
    {"", 10, 0, 0u, 0, false, false},
    {"abc", 10, 0, 0u, 0, false, false},
    {"- 5", 10, 0, 0u, 0, false, false},
    {"--5", 10, 0, 0u, 0, false, false},
  };

  TEST(
    NumberText,
    AWholeNumberHas32Bits
  )
  {
    for (const SWhole& row : kWholes) {
      SCOPED_TRACE(std::format("'{}' to the base {}", row.text, row.base));
      char* end = nullptr;
      errno = 0;
      EXPECT_EQ(platform::ReadInt(row.text, &end, row.base), row.asInt);
      EXPECT_EQ(end - row.text, row.length);
      EXPECT_EQ(errno, row.outsideInt ? ERANGE : 0);
      errno = 0;
      EXPECT_EQ(platform::ReadUnsigned(row.text, &end, row.base), row.asUnsigned);
      EXPECT_EQ(end - row.text, row.length);
      EXPECT_EQ(errno, row.outsideUnsigned ? ERANGE : 0);
      if (row.base == 10) {
        EXPECT_EQ(platform::ReadInt(row.text), row.asInt);
      }
#if SCFA_PLATFORM_WINDOWS
      errno = 0;
      EXPECT_EQ(std::strtol(row.text, &end, row.base), row.asInt);
      EXPECT_EQ(end - row.text, row.length);
      EXPECT_EQ(errno, row.outsideInt ? ERANGE : 0);
      errno = 0;
      EXPECT_EQ(std::strtoul(row.text, &end, row.base), row.asUnsigned);
      EXPECT_EQ(end - row.text, row.length);
      EXPECT_EQ(errno, row.outsideUnsigned ? ERANGE : 0);
      if (row.base == 10) {
        EXPECT_EQ(std::atoi(row.text), row.asInt);
      }
#endif
    }
  }

  /**
   * An error from before stays, as the C library leaves it.
   */
  TEST(
    NumberText,
    ANumberInsideLeavesErrnoAlone
  )
  {
    errno = EINVAL;
    EXPECT_EQ(platform::ReadInt("12"), 12);
    EXPECT_EQ(errno, EINVAL);
    EXPECT_EQ(platform::ReadUnsigned("12"), 12u);
    EXPECT_EQ(errno, EINVAL);
    errno = 0;
  }

  struct SReal
  {
    const char* text;
    std::uint64_t bits; // as Windows gives them
    int length;
  };

  constexpr SReal kReals[] = {
    {"nan", 0x7FFFFFFFFFFFFFFFull, 3},
    {"-NaN", 0xFFFFFFFFFFFFFFFFull, 4},
    {"nan(ind)", 0xFFF8000000000000ull, 8},
    {"-nan(ind)", 0xFFF8000000000000ull, 9},
    {"nan(snan)", 0x7FF0000000000001ull, 9},
    {"nan(x1)", 0x7FFFFFFFFFFFFFFFull, 7},
    {"inf", 0x7FF0000000000000ull, 3},
    {"-Infinity!", 0xFFF0000000000000ull, 9},
    {"1e999", 0x7FF0000000000000ull, 5},
    {"-0", 0x8000000000000000ull, 2},
    {"0.1", 0x3FB999999999999Aull, 3},
    {".5", 0x3FE0000000000000ull, 2},
    {"1.5e2x", 0x4062C00000000000ull, 5},
    {"1,5", 0x3FF0000000000000ull, 1}, // the point is the C locale's
    {"0x10", 0x4030000000000000ull, 4},
    {"4.9406564584124654e-324", 0x0000000000000001ull, 23},
    {"one", 0x0000000000000000ull, 0},
  };

  TEST(
    NumberText,
    ANaNIsReadAsOnWindows
  )
  {
    for (const SReal& row : kReals) {
      SCOPED_TRACE(row.text);
      char* end = nullptr;
      // On x86 a double comes back in an x87 register, which makes a signaling NaN quiet, as the float below is on
      // each.
      const bool isNaN = std::isnan(std::bit_cast<double>(row.bits));
      const std::uint64_t quiet = SCFA_ARCH_X86 && isNaN ? 0x0008000000000000ull : 0;
      EXPECT_EQ(std::bit_cast<std::uint64_t>(platform::ReadNumber(row.text, &end)), row.bits | quiet);
      EXPECT_EQ(end - row.text, row.length);
      const float asFloat = static_cast<float>(std::bit_cast<double>(row.bits));
      EXPECT_EQ(
        std::bit_cast<std::uint32_t>(platform::NanToPc(platform::ReadFloat(row.text))),
        std::bit_cast<std::uint32_t>(asFloat)
      );
    }
  }

  struct SText
  {
    const char* form;
    std::uint32_t bits;
    const char* text;
  };

  constexpr SText kTexts[] = {
    {"%f", 0xFFC00000u, "-nan(ind)"},
    {"%.2f", 0xFFC00000u, "-nan(ind)"},
    {"%12.2f", 0xFFC00000u, "   -nan(ind)"},
    {"%-12g|", 0x7FC00000u, "nan         |"},
    {"%G", 0xFFC00000u, "-NAN(IND)"},
    {"%f", 0x7FC00000u, "nan"},
    {"%f", 0xFFFFFFFFu, "-nan"},
    {"%E", 0xFFFFFFFFu, "-NAN"},
    {"%08.3f", 0xFFFFFFFFu, "    -nan"},
    {"%-6g|", 0xFFFFFFFFu, "-nan  |"},
    {"%+f", 0x7FC00000u, "+nan"},
    {"% f", 0x7FC00000u, " nan"},
    {"% +G", 0x7FFFFFFFu, "+NAN"},
    {"%+g", 0xFFC00000u, "-nan(ind)"},
    {"%+-6g|", 0x7F800000u, "+inf  |"},
    {"%#.0f", 0x7FC00000u, "n.an"},
    {"%#.0e", 0xFFFFFFFFu, "-.nan"},
    {"%#.0f", 0xFFC00000u, "-.nan(ind)"},
    {"%#07.0f", 0xFFFFFFFFu, "-00.nan"},
    {"%#07.0f", 0x7FFFFFFFu, "   n.an"},
    {"%#+.0E", 0x7F800000u, "+I.NF"},
    {"%#.0g", 0x7F800000u, "inf"},
    {"%.2f", 0xFF800000u, "-inf"},
    {"%.14g", 0x3DCCCCCDu, "0.10000000149012"},
    {"%.2f", 0x7F7FFFFFu, "340282346638528859811704183484516925440.00"},
    {"%g", 0x80000000u, "-0"},
    {"%e", 0x00000001u, "1.401298e-45"},
    {"%.0f", 0x3F000000u, "0"}, // a half goes to the even one
    {"%.0f", 0x3FC00000u, "2"},
    {"%g", 0x7F800000u, "inf"},
    {"%g", 0x3F9D70A4u, "1.23"},
  };

  TEST(
    NumberText,
    ANumberIsWrittenAsOnWindows
  )
  {
    for (const SText& row : kTexts) {
      char text[64]{};
      const int length =
        platform::WriteNumber(text, sizeof(text), row.form, static_cast<double>(std::bit_cast<float>(row.bits)));
      EXPECT_EQ(std::string(text), row.text) << row.form << std::format(" of {:08X}", row.bits);
      EXPECT_EQ(length, static_cast<int>(std::string(row.text).size()));
    }
  }

  /**
   * FNV-1a over texts, a zero behind each.
   */
  class CTextHash
  {
  public:
    void Add(
      const std::string_view text
    )
    {
      for (const char c : text) {
        mHash = (mHash ^ static_cast<unsigned char>(c)) * 1099511628211ull;
      }
      mHash *= 1099511628211ull;
    }

    [[nodiscard]] std::uint64_t Value() const
    {
      return mHash;
    }

  private:
    std::uint64_t mHash = 14695981039346656037ull;
  };

  constexpr const char* kFlags[] = {"", "#", "0", "+", " ", "-", "#0", "-0", "+0", "# ", "#+"};

  /**
   * Thousands of forms, so a hash for each conversion stands for its texts: the ones that Windows' own library gives.
   */
  TEST(
    NumberText,
    EveryFormGivesTheTextOfWindows
  )
  {
    constexpr std::uint64_t kValues[] = {
      0x7FF8000000000000ull,
      0xFFFFFFFFFFFFFFFFull,
      0xFFF8000000000000ull,
      0x7FF0000000000000ull,
      0xFFF0000000000000ull,
      0x0000000000000000ull,
      0x8000000000000000ull,
      0x3FF8000000000000ull,
      0xC05EDD2F1A9FBE77ull,
      0x44B52D02C7E14AF6ull,
      0x0000000000000001ull,
    };
    struct SConversion
    {
      char letter;
      std::uint64_t hash;
    };
    char text[512];
    const auto sweep = [&text](const char letter, const auto& write) {
      CTextHash hash;
      for (const char* const flags : kFlags) {
        for (const char* const width : {"", "7", "12"}) {
          for (const char* const precision : {"", ".", ".0", ".1", ".3", ".14", ".50"}) {
            const std::string form = std::format("%{}{}{}{}", flags, width, precision, letter);
            write(form.c_str(), hash);
          }
        }
      }
      return hash.Value();
    };
    constexpr SConversion kNumbers[] = {
      {'e', 0xE0391F2292884729ull},
      {'E', 0x7B2FE63A1710B069ull},
      {'f', 0x5AC4AA87AD420344ull},
      {'g', 0xAF017782BC3A86EDull},
      {'G', 0x49A633AC52F0E7EDull},
    };
    for (const auto& [letter, expected] : kNumbers) {
      const std::uint64_t hash = sweep(letter, [&](const char* const form, CTextHash& into) {
        for (const std::uint64_t bits : kValues) {
          const int length = platform::WriteNumber(text, sizeof(text), form, std::bit_cast<double>(bits));
          EXPECT_EQ(length, static_cast<int>(std::string_view(text).size())) << form;
          into.Add(text);
        }
      });
      EXPECT_EQ(hash, expected) << std::format("%{} gave 0x{:016X}", letter, hash);
    }
    const std::uint64_t texts = sweep('s', [&](const char* const form, CTextHash& into) {
      for (const char* const value : {"", "ab", "-ab", "1234567890"}) {
        (void)platform::WriteText(text, sizeof(text), form, value);
        into.Add(text);
      }
    });
    EXPECT_EQ(texts, 0x4829C7A906937A7Full) << std::format("%s gave 0x{:016X}", texts);
    const std::uint64_t characters = sweep('c', [&](const char* const form, CTextHash& into) {
      (void)platform::WriteCharacter(text, sizeof(text), form, 'x');
      into.Add(text);
    });
    EXPECT_EQ(characters, 0xA5083BAEEDA6734Full) << std::format("%c gave 0x{:016X}", characters);
    constexpr SConversion kWhole[] = {
      {'d', 0x696A9CF266836DEBull},
      {'i', 0x696A9CF266836DEBull},
      {'o', 0xFC81458A919817C0ull},
      {'u', 0x8660A62EDCFC54AAull},
      {'x', 0x6102196060AD515Dull},
      {'X', 0x78D1F067DD68C4FDull},
    };
    for (const auto& [letter, expected] : kWhole) {
      const std::uint64_t hash = sweep(letter, [&](const char* const form, CTextHash& into) {
        for (const std::int32_t value : {0, 5, -5, kMost, kLeast}) {
          if (letter == 'd' || letter == 'i') { // a script's go to the C library, as they are alike
            (void)std::snprintf(text, sizeof(text), form, value);
          } else {
            (void)platform::WriteUnsigned(text, sizeof(text), form, static_cast<unsigned int>(value));
          }
          into.Add(text);
        }
      });
      EXPECT_EQ(hash, expected) << std::format("%{} gave 0x{:016X}", letter, hash);
    }
  }

  /**
   * One float of 43,000 with each sign and size, in the two forms that scripts and the engine write most.
   */
  TEST(
    NumberText,
    FloatsAreWrittenAndReadAsOnWindows
  )
  {
    CTextHash written;
    char text[64];
    for (std::uint64_t bits = 0; bits <= kAll; bits += 42'943) {
      const auto value = std::bit_cast<float>(static_cast<std::uint32_t>(bits));
      if (!std::isfinite(value)) {
        continue; // above
      }
      for (const char* const form : {"%.14g", "%.9g"}) {
        (void)platform::WriteNumber(text, sizeof(text), form, static_cast<double>(value));
        written.Add(text);
        char* end = nullptr;
        ASSERT_EQ(static_cast<float>(platform::ReadNumber(text, &end)), value) << text;
        ASSERT_EQ(*end, '\0') << text;
      }
    }
    EXPECT_EQ(written.Value(), 0xE7554C99E61522CCull) << std::format("gave 0x{:016X}", written.Value());
  }

#if SCFA_PLATFORM_LINUX // where a library changes the locale of the program
  TEST(
    NumberText,
    AThreadOfTheSimulationHasTheCLocale
  )
  {
    // Also where no other locale is installed: the thread has one of its own, and the main one does not.
    bool own = false;
    std::thread([&own] {
      platform::SetUpSimulationThread();
      own = ::uselocale(static_cast<locale_t>(nullptr)) != LC_GLOBAL_LOCALE;
    }).join();
    EXPECT_TRUE(own);
    EXPECT_EQ(::uselocale(static_cast<locale_t>(nullptr)), LC_GLOBAL_LOCALE);

    const std::string before = std::setlocale(LC_ALL, nullptr);
    const char* comma = nullptr;
    for (const char* const name : {"de_DE.UTF-8", "fr_FR.UTF-8", "ru_RU.UTF-8", "pl_PL.UTF-8"}) {
      comma = comma != nullptr ? comma : std::setlocale(LC_ALL, name);
    }
    if (comma == nullptr) {
      GTEST_SKIP() << "this computer has no locale with a comma";
    }
    double held = 0.0;
    double free = 0.0;
    std::thread([&] {
      free = platform::ReadNumber("1.5");
      platform::SetUpSimulationThread();
      held = platform::ReadNumber("1.5");
    }).join();
    std::setlocale(LC_ALL, before.c_str());
    EXPECT_EQ(free, 1.0); // so the locale is one that matters
    EXPECT_EQ(held, 1.5);
  }
#endif
} // namespace
