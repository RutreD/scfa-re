// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <algorithm>
#include <cerrno>
#include <cstddef>
#include <expected>
#include <memory>
#include <utility>
#include <vector>

#include "../PlatformDefines.h"

#if SCFA_PLATFORM_LINUX // /proc/self/task
#include <cstdlib>
#include <dirent.h>
#include <sys/stat.h>
#include <sys/types.h>
#endif

namespace platform::posix
{
  /**
   * Why giving a process's set to every thread stopped, with the system's own error (`errno`).
   */
  struct AssignmentError
  {
    int error = 0;
    bool threadRefused = false; ///< a living thread refused the set: the refusal, not the list, is to blame
  };

  /**
   * Gives `target` to every thread of one process, round by round and with no memory of thread ids between
   * rounds except the last round that counted: each round lists the threads, reads each one's set, gives
   * `target` to each that has another and reads it back. Linux can leave a living thread out of one list while
   * another ends (`next_tid` in
   * https://github.com/torvalds/linux/blob/v7.0/fs/proc/base.c), and a thread that ends as another starts
   * keeps a list's size whole while hiding a living one, so the loop ends only when two rounds in a row
   * changed nothing, met no ended thread, listed at least as many threads as `count` read at each round's
   * start and listed the same ids, sorted before comparing. The first round that fails one of these starts
   * the two again. `maxRounds` bounds all rounds together; spent, the loop returns `EAGAIN`.
   *
   * `count`, `read` and `setOfThread` return the system's errno when they cannot give their value, and a
   * value that could not be read is never one that compares equal to another. `give` returns a refusal's
   * errno the same way. A set a giving kept counts as unchanged only when it is `equal` to what the thread
   * had and `within` the target; a processor outside the target, put there from outside after the giving,
   * counts as a change. A thread gone between the list and the reading or the giving (`ESRCH`) needs
   * nothing, but its round then cannot count toward the two. A count, a list or a set that could not be read
   * ends the loop at once with its own error. A living thread's refusal ends it after its round, with
   * `threadRefused` set, so the threads behind it in the list are given the set all the same.
   */
  template <class Id, class Set, class Count, class Read, class SetOfThread, class Give, class Equal, class Within>
  [[nodiscard]] std::expected<void, AssignmentError> GiveSetToAllThreads(
    const Count& count,
    const Read& read,
    const SetOfThread& setOfThread,
    const Give& give,
    const Equal& equal,
    const Within& within,
    const Set& target,
    const std::size_t maxRounds
  )
  {
    std::vector<Id> previous; // the sorted ids of the last round that counted, when one did
    bool previousCounted = false;
    for (std::size_t round = 0; round < maxRounds; ++round) {
      const auto threads = count();
      if (!threads) {
        return std::unexpected(AssignmentError{threads.error(), false});
      }
      const auto listed = read();
      if (!listed) {
        return std::unexpected(AssignmentError{listed.error(), false});
      }
      bool gave = false;
      bool ended = false;
      int refusal = 0; // the first one of this round
      for (const Id thread : *listed) {
        const auto has = setOfThread(thread);
        if (!has) {
          if (has.error() == ESRCH) {
            ended = true;
            continue; // gone since the list: it needs nothing, and this round cannot count
          }
          return std::unexpected(AssignmentError{has.error(), false});
        }
        if (equal(*has, target)) {
          continue;
        }
        const auto given = give(thread, target);
        if (!given) {
          if (given.error() == ESRCH) {
            ended = true;
            continue;
          }
          refusal = refusal == 0 ? given.error() : refusal;
          continue;
        }
        const auto kept = setOfThread(thread); // read back what the system kept for this thread
        if (!kept) {
          if (kept.error() == ESRCH) {
            ended = true;
            continue;
          }
          return std::unexpected(AssignmentError{kept.error(), false});
        }
        gave = gave || !equal(*kept, *has) || !within(*kept, target);
        // the system may keep less of the set for one thread, each time the same; a processor outside the
        // target was put there from outside after the giving
      }
      if (refusal != 0) {
        return std::unexpected(AssignmentError{refusal, true});
      }
      if (gave || ended || listed->size() < *threads) {
        previous.clear();
        previousCounted = false;
        continue;
      }
      std::vector<Id> sorted = *listed;
      std::sort(sorted.begin(), sorted.end());
      if (previousCounted && sorted == previous) {
        return {};
      }
      previous = std::move(sorted);
      previousCounted = true;
    }
    return std::unexpected(AssignmentError{EAGAIN, false});
  }

#if SCFA_PLATFORM_LINUX // this process's own threads, as /proc/self/task lists and counts them
  /**
   * How many threads this process has, as the kernel counts them in /proc/self/task, or the system's errno.
   */
  [[nodiscard]] inline std::expected<std::size_t, int> ProcessThreadCount() noexcept
  {
    struct stat folder{};
    if (::stat("/proc/self/task", &folder) != 0) {
      return std::unexpected(errno == 0 ? EIO : errno);
    }
    return folder.st_nlink > 2 ? static_cast<std::size_t>(folder.st_nlink - 2) : std::size_t{0};
  }

  /**
   * This process's thread ids from one reading of /proc/self/task, read with `readDir` (as `::readdir` reads),
   * or the errno the reading ended at: `errno` is cleared before each reading, which tells an error from the
   * directory's own end, and a reading that ends at an error gives no short list. A caller that looks again
   * later takes this one plain reading; one that must miss no thread reads it round by round.
   */
  template <class ReadDir>
  [[nodiscard]] inline std::expected<std::vector<pid_t>, int> ReadProcessThreadIds(
    const ReadDir& readDir
  )
  {
    const std::unique_ptr<DIR, decltype([](DIR* const folder) {
      (void)::closedir(folder);
    })>
      threads(::opendir("/proc/self/task"));
    if (!threads) {
      return std::unexpected(errno == 0 ? EIO : errno);
    }
    std::vector<pid_t> ids;
    while (true) {
      errno = 0;
      const dirent* const entry = readDir(threads.get());
      if (entry == nullptr) {
        if (errno != 0) {
          return std::unexpected(errno);
        }
        return ids;
      }
      if (const pid_t thread = std::atoi(entry->d_name); thread != 0) { // 0: "." and ".."
        ids.push_back(thread);
      }
    }
  }

  [[nodiscard]] inline std::expected<std::vector<pid_t>, int> ReadProcessThreadIds()
  {
    return ReadProcessThreadIds(::readdir);
  }
#endif
} // namespace platform::posix
