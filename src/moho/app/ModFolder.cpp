// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/app/ModFolder.h"

#include <system_error>

#include "moho/app/LauncherPaths.h"
#include "moho/misc/CVirtualFileSystem.h"
#include "moho/misc/FileWaitHandleSet.h"
#include "scfa/core/containers/String.h"

std::expected<std::filesystem::path, std::string> moho::ModFolderOnDisk(
  const std::string& location
)
{
  return FolderOnDisk(location + "/mod_info.lua");
}

std::expected<std::filesystem::path, std::string> moho::FolderOnDisk(
  const std::string& file
)
{
  fa::string info;
  if (CVirtualFileSystem* const vfs = DISK_GetVFS()) {
    (void)vfs->FindFile(&info, file.c_str(), nullptr);
  }
  if (info.empty()) {
    return std::unexpected("it isn't there any more");
  }
  // In an archive the path goes on inside the file.
  const std::filesystem::path folder = NativeFolder(info.to_std()).parent_path();
  std::error_code error;
  if (!std::filesystem::is_directory(folder, error)) {
    return std::unexpected("it is in an archive");
  }
  // The file system lowers its paths. canonical() would give the name as it is, but a linked folder's target with it.
  const fa::string lowered = scfa::STR_ToLower(PathToUtf8(folder.filename()).c_str());
  std::filesystem::directory_iterator entry(folder.parent_path(), error);
  for (; !error && entry != std::filesystem::directory_iterator(); entry.increment(error)) {
    if (scfa::STR_ToLower(PathToUtf8(entry->path().filename()).c_str()).view() == lowered.view()) {
      return entry->path();
    }
  }
  return folder;
}
