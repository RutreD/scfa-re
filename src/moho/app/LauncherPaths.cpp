// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/app/LauncherPaths.h"

#include <algorithm>
#include <cstdlib>
#include <stdexcept>
#include <system_error>

#include "platform/PlatformDefines.h"
#if SCFA_PLATFORM_POSIX
#include "platform/posix/NativePath.h"
#endif

std::filesystem::path moho::NativeFolder(
  const std::string& engineFolder
)
{
  std::string folder = engineFolder;
  while (folder.size() > 1 && (folder.back() == '/' || folder.back() == '\\')) {
    folder.pop_back();
  }
#if SCFA_PLATFORM_POSIX
  return platform::posix::NativePath(folder.c_str());
#else
  return PathFromUtf8(folder);
#endif
}

void moho::MakeFolder(
  const std::string& engineFolder
)
{
  const std::filesystem::path folder = NativeFolder(engineFolder);
  std::error_code error;
  std::filesystem::create_directory(folder, error);
  if (error == std::errc::no_such_file_or_directory) {
    std::filesystem::create_directories(folder, error);
  }
  if (error) {
    throw std::runtime_error("Could not create directory " + engineFolder + ": " + error.message());
  }
}

std::vector<std::filesystem::path> moho::FafDataFolders(
  const std::vector<std::filesystem::path>& initFiles
)
{
  std::vector<std::filesystem::path> folders;
  std::vector<std::filesystem::path> seen;
  const auto add = [&](const std::filesystem::path& folder) {
    std::error_code error;
    const std::filesystem::path canonical = std::filesystem::weakly_canonical(folder, error);
    const std::filesystem::path& key = error ? folder : canonical;
    if (std::ranges::find(seen, key) == seen.end()) {
      seen.push_back(key);
      folders.push_back(folder);
    }
  };
  std::error_code error;
  for (const std::filesystem::path& initFile : initFiles) {
    if (initFile.empty()) {
      continue;
    }
    const std::filesystem::path data = std::filesystem::absolute(initFile, error).parent_path().parent_path();
    add(data);
#if SCFA_PLATFORM_POSIX
    // Only the link scfa-launch made: FAF's own gamedata may be a link to somewhere else in turn.
    if (const std::filesystem::path link = std::filesystem::read_symlink(data / "gamedata", error); !error) {
      add((data / link).lexically_normal().parent_path());
    }
#endif
  }
#if SCFA_PLATFORM_POSIX
  if (const std::filesystem::path home = PathFromEnv("HOME"); home.is_absolute()) {
#if SCFA_PLATFORM_ANDROID // Android stores FAF data in visible faf/ (dotfiles are hidden); keep .faforever fallback
    add(home / "faf");
#endif
    add(home / ".faforever");
  }
#else
  if (const std::filesystem::path programData = PathFromEnv("ProgramData"); !programData.empty()) {
    add(programData / "FAForever");
  }
#endif
  return folders;
}
