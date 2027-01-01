// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation: platform::RenameToFree on a rename that replaces nothing
// (src/platform/NewFile.h).

#include "platform/NewFile.h"
#include "platform/PlatformDefines.h"

#include <cerrno>
#include <cstdio>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#if SCFA_PLATFORM_LINUX // the kernel's names: Android's library is built for a version without the call
#include <linux/fs.h>
#include <sys/syscall.h>
#endif

namespace
{
  /**
   * What a step of the system said, 0 for done.
   */
  [[nodiscard]] std::expected<bool, std::error_code> Answer(
    const int why
  )
  {
    if (why == 0) {
      return true;
    }
    if (why == EEXIST) {
      return false;
    }
    return std::unexpected(std::error_code(why, std::generic_category()));
  }

  /**
   * One step of the system. ENOSYS, EINVAL or ENOTSUP: this system, or the file system, has none.
   */
  [[nodiscard]] int RenameInOneStep(
    const char* const from,
    const char* const to
  )
  {
#if SCFA_PLATFORM_LINUX // the kernel's names: Android's library is built for a version without the call
    return ::syscall(SYS_renameat2, AT_FDCWD, from, AT_FDCWD, to, RENAME_NOREPLACE) == 0 ? 0 : errno;
#elif SCFA_PLATFORM_MACOS // Apple's own call for it
    return ::renamex_np(from, to, RENAME_EXCL) == 0 ? 0 : errno;
#endif
  }

  /**
   * Keeps our other programs and threads from naming a file in the folder. The system drops it when this program ends.
   *
   * It may be refused, or be held by something else: after a second the save goes on without it.
   */
  class FolderLock
  {
  public:
    explicit FolderLock(
      const std::filesystem::path& folder
    )
      : mFolder(::open(folder.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC))
    {
      for (int tries = 0; tries < 1000 && ::flock(mFolder, LOCK_EX | LOCK_NB) != 0; ++tries) {
        if (errno != EWOULDBLOCK && errno != EINTR) {
          return;
        }
        ::usleep(1000);
      }
    }
    FolderLock(const FolderLock&) = delete;
    FolderLock& operator=(const FolderLock&) = delete;
    ~FolderLock()
    {
      if (mFolder >= 0) {
        ::close(mFolder);
      }
    }

  private:
    int mFolder;
  };
} // namespace

std::expected<bool, std::error_code> platform::LinkToFree(
  const std::filesystem::path& from,
  const std::filesystem::path& to
)
{
  if (::link(from.c_str(), to.c_str()) != 0) {
    return Answer(errno);
  }
  if (::unlink(from.c_str()) != 0) {
    const int why = errno;
    ::unlink(to.c_str());
    return Answer(why);
  }
  return true;
}

std::expected<bool, std::error_code> platform::LockToFree(
  const std::filesystem::path& from,
  const std::filesystem::path& to
)
{
  const FolderLock lock(to.has_parent_path() ? to.parent_path() : ".");
  struct stat taken;
  if (::lstat(to.c_str(), &taken) == 0) {
    return false;
  }
  return Answer(errno != ENOENT || std::rename(from.c_str(), to.c_str()) != 0 ? errno : 0);
}

std::expected<bool, std::error_code> platform::RenameToFree(
  const std::filesystem::path& from,
  const std::filesystem::path& to
)
{
  const int why = RenameInOneStep(from.c_str(), to.c_str());
  if (why != ENOSYS && why != EINVAL && why != ENOTSUP) {
    return Answer(why);
  }
  const auto linked = LinkToFree(from, to);
  return linked ? linked : LockToFree(from, to); // no links here either, or a reason that the last way meets too
}
