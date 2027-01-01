// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation: which font file the stand-in for GDI (src/platform/posix/GdiOverFreeType.cpp)
// takes for a name. The interface asks for a bold face by its full name, "Arial Bold".
#include <Windows.h>

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace
{
  void Register(
    const std::string& file
  )
  {
    const auto path = std::filesystem::path(SCFA_TEST_FONT).parent_path() / file;
    std::ifstream in(path, std::ios::binary);
    std::vector<char> bytes{std::istreambuf_iterator<char>(in), {}};
    ASSERT_FALSE(bytes.empty()) << path;
    DWORD faces = 0;
    ASSERT_NE(AddFontMemResourceEx(bytes.data(), static_cast<DWORD>(bytes.size()), nullptr, &faces), nullptr);
    ASSERT_EQ(faces, 1u);
  }

  /**
   * The family of the font that GDI gives for `name`.
   */
  std::wstring FamilyFor(
    const char* const name
  )
  {
    const HFONT font = CreateFontA(-20, 0, 0, 0, FW_NORMAL, 0, 0, 0, 0, 0, 0, 0, 0, name);
    const HDC dc = CreateCompatibleDC(nullptr);
    const HGDIOBJ before = SelectObject(dc, font);
    wchar_t family[LF_FACESIZE]{};
    GetTextFaceW(dc, LF_FACESIZE, family);
    SelectObject(dc, before);
    DeleteDC(dc);
    DeleteObject(font);
    return family;
  }
} // namespace

TEST(
  GdiFontNames,
  AFaceIsFoundByItsFullName
)
{
  // The one that a fallback would take comes first.
  Register("Exo2-SemiBold.ttf");
  Register("Exo2-Bold.ttf");
  EXPECT_EQ(FamilyFor("Exo 2 SemiBold"), L"Exo 2 SemiBold");
  // Its family is "Exo 2", as Arial Bold's is "Arial".
  EXPECT_EQ(FamilyFor("Exo 2 Bold"), L"Exo 2");
  EXPECT_EQ(FamilyFor("EXO 2 BOLD"), L"Exo 2");
}
