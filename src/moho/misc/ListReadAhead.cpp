// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/misc/ListReadAhead.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <exception>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>

#include "moho/console/CConCommand.h"
#include "moho/misc/FileWaitHandleSet.h"
#include "moho/misc/StartupHelpers.h"
#include "moho/sim/CVFSImpl.h"
#include "platform/PlatformDefines.h"
#include "scfa/core/streams/FileStream.h"
#include "scfa/core/utils/Logging.h"

namespace moho
{
  bool ui_ListReadAhead = true;
} // namespace moho

namespace
{
  moho::TConVar<bool> gTConVar_ui_ListReadAhead(
    "ui_ListReadAhead",
    "When the menu starts, several threads open the files that its lists of maps and mods read once (1, the default), "
    "so that the first list doesn't stop the menu; or not (0). Same lists. "
    "/nolistreadahead turns it off at startup.",
    &moho::ui_ListReadAhead
  );

  /**
   * What FAF's maputil.lua opens for each map, the last two only where they exist, and mods.lua for each mod.
   */
  [[nodiscard]] bool IsListFile(
    const std::filesystem::path& path
  )
  {
    std::string name = moho::DISK_PathText(path.filename());
    std::transform(name.begin(), name.end(), name.begin(), [](const char letter) {
      return letter >= 'A' && letter <= 'Z' ? static_cast<char>(letter - 'A' + 'a') : letter;
    });
    return name.ends_with("mod_info.lua") || name.ends_with("_scenario.lua") || name.ends_with("_options.lua") ||
      name.ends_with("_strings.lua");
  }

  /**
   * The file's length; throws when it can't be read. Shared for deletion, as the player can delete a map meanwhile.
   */
  [[nodiscard]] std::uint64_t ReadWhole(
    const std::filesystem::path& path
  )
  {
    constexpr unsigned int kOpenSharedForAll = 0x1Bu | scfa::FileStream::kShareDeleteAttribute;
    scfa::FileStream file(moho::DISK_PathText(path).c_str(), scfa::Stream::ModeReceive, kOpenSharedForAll, 0x1000);
    char buffer[16 * 1024];
    std::uint64_t bytes = 0;
    while (const std::size_t read = file.Read(buffer, sizeof(buffer))) {
      bytes += read;
    }
    return bytes;
  }

  /**
   * Every folder below is listed too, as the menu's own search does.
   */
  [[nodiscard]] moho::SListFilesRead ReadFolder(
    const std::filesystem::path& folder
  )
  {
    moho::SListFilesRead total;
    std::error_code error;
    std::filesystem::recursive_directory_iterator entry(
      folder, std::filesystem::directory_options::skip_permission_denied, error
    );
    for (; !error && entry != std::filesystem::recursive_directory_iterator(); entry.increment(error)) {
      if (std::error_code typeError; !entry->is_regular_file(typeError) || !IsListFile(entry->path())) {
        continue;
      }
      try {
        total.bytes += ReadWhole(entry->path());
        ++total.files;
      } catch (const std::exception&) {
        // Gone or held meanwhile: the menu finds out itself.
      }
    }
    return total;
  }
} // namespace

std::vector<std::filesystem::path> moho::UI_ListFolders(
  const fa::vector<SVFSMountPoint>& mountpoints
)
{
  std::vector<std::filesystem::path> folders;
  for (const SVFSMountPoint& mountpoint : mountpoints) {
    const std::string_view point = mountpoint.mMountpoint.view();
    if (mountpoint.mZipHandle == nullptr && (point.starts_with("/maps/") || point.starts_with("/mods/"))) {
      folders.push_back(DISK_PathFromText(mountpoint.mDir.c_str()));
    }
  }
  return folders;
}

moho::SListFilesRead moho::UI_ReadListFiles(
  const std::vector<std::filesystem::path>& folders,
  const std::size_t threads
)
{
  std::atomic<std::size_t> next{0};
  std::atomic<std::size_t> files{0};
  std::atomic<std::uint64_t> bytes{0};
  const auto read = [&folders, &next, &files, &bytes] {
    for (std::size_t index = next++; index < folders.size(); index = next++) {
      const SListFilesRead below = ReadFolder(folders[index]);
      files += below.files;
      bytes += below.bytes;
    }
  };

  std::vector<std::thread> readers;
  try {
    while (readers.size() + 1 < std::min(threads, folders.size())) {
      readers.emplace_back(read);
    }
  } catch (const std::system_error&) {
    // Fewer readers is only slower: this thread reads what is left.
  }
  read();
  for (std::thread& reader : readers) {
    reader.join();
  }
  return {files, bytes};
}

void moho::UI_StartListReadAhead()
{
#if SCFA_PLATFORM_WINDOWS       // system/files-and-paths#text-of-a-path
  static bool sStarted = false; // the interface's thread alone starts the menu
  if (!ui_ListReadAhead || CFG_GetArgOption("/nolistreadahead", 0u, nullptr) || std::exchange(sStarted, true)) {
    return;
  }
  const auto* const files = static_cast<const CVFSImpl*>(DISK_GetVFS());
  if (files == nullptr) {
    return;
  }

  // Detached: it holds nothing of the engine's, nobody waits for it, and a program that ends meanwhile ends it too.
  try {
    std::thread([folders = UI_ListFolders(files->mMountpoints)] {
      const auto start = std::chrono::steady_clock::now();
      const SListFilesRead read = UI_ReadListFiles(folders, 8);
      scfa::Logf(
        "ui_ListReadAhead: %zu files of the maps and mods in %zu folders read ahead in %.0f ms",
        read.files,
        folders.size(),
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count()
      );
    }).detach();
  } catch (const std::system_error&) {
    // Without a thread the menu reads the files itself, as before.
  }
#endif
}
