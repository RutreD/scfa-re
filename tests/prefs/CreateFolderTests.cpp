// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation (#1309): a folder that can't be made is warned about with its whole path.

#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "scfa/core/containers/String.h"
#include "scfa/core/utils/Logging.h"
#include "moho/misc/StartupHelpers.h"

namespace
{
  /**
   * Keeps the warnings about folders.
   */
  class FolderWarnings final : public scfa::LogTarget
  {
  public:
    FolderWarnings()
      : scfa::LogTarget(true)
    {}

    void OnMessage(
      scfa::LogSeverity,
      const fa::string& message,
      const fa::vector<fa::string>&,
      int
    ) override
    {
      const std::string text = message.c_str();
      if (text.contains("Could not create folder")) {
        mSeen.push_back(text);
      }
    }

    std::vector<std::string> mSeen;
  };
} // namespace

TEST(
  UserFolders,
  AFolderThatCantBeMadeIsNamedInFull
)
{
  const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
  const std::filesystem::path file = std::filesystem::temp_directory_path() / (L"scfa-Файл-" + std::to_wstring(stamp));
  std::ofstream(file) << "a file, so nothing can be made inside it";
  const std::filesystem::path folder = file / L"Папка";

  FolderWarnings warnings;
  moho::USER_CreateFolder(folder.wstring());
  ASSERT_EQ(warnings.mSeen.size(), 1u);
  const std::string path = scfa::STR_WideToUtf8(folder.wstring().c_str()).c_str();
  EXPECT_TRUE(path.contains("Папка")) << path;
  EXPECT_TRUE(warnings.mSeen[0].contains(path)) << warnings.mSeen[0];
  std::filesystem::remove(file);
}

TEST(
  UserFolders,
  AFolderThatIsThereWarnsNothing
)
{
  FolderWarnings warnings;
  moho::USER_CreateFolder(std::filesystem::temp_directory_path().wstring());
  EXPECT_TRUE(warnings.mSeen.empty());
}
