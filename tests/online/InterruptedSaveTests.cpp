// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// A replay or save whose program ends while the file gets its name, on a file system without a rename to a free name
// and without links (src/platform/NewFile.h): the name has the whole file or none. The kernel plays that file system,
// for a program of the test's own.
#include <gtest/gtest.h>

#include <cstddef>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <string>

#include <cerrno>
#include <csignal>

#include <fcntl.h>
#include <linux/filter.h>
#include <linux/fs.h>
#include <linux/seccomp.h>
#include <sys/file.h>
#include <sys/prctl.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

#include "moho/app/FetchedFiles.h"
#include "moho/app/KeptReplays.h"
#include "online/FafReplay.h"
#include "platform/NewFile.h"

namespace
{
  /**
   * What becomes of a plain rename.
   */
  enum class Rename : unsigned
  {
    Works = SECCOMP_RET_ALLOW,
    Fails = SECCOMP_RET_ERRNO | EIO,
    EndsTheProgram = SECCOMP_RET_KILL_PROCESS,
  };

  /**
   * From here on this program has a file system that can neither rename to a free name nor link.
   */
  [[nodiscard]] bool TakePlainFileSystem(
    const Rename rename,
    const bool locks
  )
  {
    constexpr unsigned kNoLinks = SECCOMP_RET_ERRNO | EPERM;
    constexpr unsigned kNoSuchRename = SECCOMP_RET_ERRNO | EINVAL;
    const auto answer = static_cast<unsigned>(rename);
    sock_filter steps[] = {
      BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(seccomp_data, nr)),
      BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, SYS_renameat2, 0, 4),
      BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(seccomp_data, args[4])),
      BPF_JUMP(BPF_JMP | BPF_JSET | BPF_K, RENAME_NOREPLACE, 0, 1),
      BPF_STMT(BPF_RET | BPF_K, kNoSuchRename),
      BPF_STMT(BPF_RET | BPF_K, answer),
      BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, SYS_flock, 0, 1),
      BPF_STMT(BPF_RET | BPF_K, locks ? unsigned{SECCOMP_RET_ALLOW} : SECCOMP_RET_ERRNO | ENOLCK),
      BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, SYS_linkat, 0, 1),
      BPF_STMT(BPF_RET | BPF_K, kNoLinks),
#ifdef SYS_link // newer processors have the calls that end in "at" alone
      BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, SYS_link, 0, 1),
      BPF_STMT(BPF_RET | BPF_K, kNoLinks),
      BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, SYS_rename, 0, 1),
      BPF_STMT(BPF_RET | BPF_K, answer),
#endif
#ifdef SYS_renameat
      BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, SYS_renameat, 0, 1),
      BPF_STMT(BPF_RET | BPF_K, answer),
#endif
      BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW),
    };
    const sock_fprog program{static_cast<unsigned short>(std::size(steps)), steps};
    return ::prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) == 0 &&
      ::prctl(PR_SET_SECCOMP, SECCOMP_MODE_FILTER, &program, 0, 0) == 0;
  }

  /**
   * Does `save` in a program of its own on such a file system; how that program ended, as waitpid says it.
   */
  [[nodiscard]] int SaveElsewhere(
    const Rename rename,
    const std::function<bool()>& save,
    const bool locks = true
  )
  {
    const pid_t child = ::fork();
    if (child == 0) {
      ::_exit(!TakePlainFileSystem(rename, locks) ? 2 : save() ? 0 : 1);
    }
    int ended = -1;
    EXPECT_EQ(::waitpid(child, &ended, 0), child);
    return ended;
  }

  class InterruptedSave : public ::testing::Test
  {
  protected:
    void SetUp() override
    {
      std::filesystem::remove_all(mRoot);
      std::filesystem::create_directories(mRoot);
    }

    void TearDown() override
    {
      std::error_code error;
      std::filesystem::remove_all(mRoot, error);
    }

    static void Write(
      const std::filesystem::path& file,
      const std::string& text
    )
    {
      std::filesystem::create_directories(file.parent_path());
      std::ofstream(file, std::ios::binary) << text;
    }

    [[nodiscard]] static std::string Read(
      const std::filesystem::path& file
    )
    {
      std::ifstream in(file, std::ios::binary);
      return {std::istreambuf_iterator<char>(in), {}};
    }

    /**
     * `save` ends at the rename that would name `name`, fails there, and then is done to its end.
     */
    static void ExpectNoneThenWhole(
      const std::filesystem::path& name,
      const std::function<bool()>& save,
      const std::function<bool()>& isWhole
    )
    {
      const int first = SaveElsewhere(Rename::EndsTheProgram, save);
      ASSERT_TRUE(WIFSIGNALED(first) && WTERMSIG(first) == SIGSYS)
        << "the program did not end at the rename: " << first;
      EXPECT_FALSE(std::filesystem::exists(name)) << std::filesystem::file_size(name) << " bytes have the name";

      const int failed = SaveElsewhere(Rename::Fails, save);
      EXPECT_TRUE(WIFEXITED(failed) && WEXITSTATUS(failed) == 1) << "the failure was not told: " << failed;
      EXPECT_FALSE(std::filesystem::exists(name));

      const int second = SaveElsewhere(Rename::Works, save);
      ASSERT_TRUE(WIFEXITED(second) && WEXITSTATUS(second) == 0) << "the save failed: " << second;
      EXPECT_TRUE(isWhole());
    }

    const std::filesystem::path mRoot = std::filesystem::path(::testing::TempDir()) / "scfa_interrupted_save";
  };

  TEST_F(
    InterruptedSave,
    TheLastWayShowsNoEmptyFile
  )
  {
    const std::filesystem::path file = mRoot / "file";
    const std::filesystem::path name = mRoot / "name";
    Write(file, "text");
    ExpectNoneThenWhole(name, [&] {
      return Read(file) == "text" && platform::RenameToFree(file, name) == true;
    }, [&] {
      return Read(name) == "text" && !std::filesystem::exists(file);
    });
  }

  /**
   * A lock that the file system refuses, and one that another program holds and does not give back.
   */
  TEST_F(
    InterruptedSave,
    NoLockStopsASave
  )
  {
    const std::filesystem::path file = mRoot / "file";
    const auto save = [&](const char* const name) {
      return platform::RenameToFree(file, mRoot / name) == true;
    };
    Write(file, "text");
    EXPECT_EQ(
      SaveElsewhere(
        Rename::Works,
        [&] {
      return save("refused");
    },
        false
      ),
      0
    );
    EXPECT_EQ(Read(mRoot / "refused"), "text");

    Write(file, "text");
    const int folder = ::open(mRoot.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    ASSERT_EQ(::flock(folder, LOCK_EX), 0);
    EXPECT_EQ(
      SaveElsewhere(
        Rename::Works,
        [&] {
      return save("held");
    }
      ),
      0
    );
    EXPECT_EQ(Read(mRoot / "held"), "text");
    ::close(folder);
  }

  TEST_F(
    InterruptedSave,
    AKeptReplayIsWholeOrNotThere
  )
  {
    using namespace std::string_literals;
    const std::string recording =
      "Supreme Commander v1.50.3841\0\r\n\0Replay v1.9\r\n/maps/a/a.scmap\0\r\n\x1a\0"s + std::string(200'000, 'x');
    moho::kept::Game game;
    game.uid = "28297458";
    game.login = "One";
    game.featuredMod = "faf";
    const std::filesystem::path name = mRoot / "28297458-One.fafreplay";
    ExpectNoneThenWhole(name, [&] {
      return moho::kept::Keep(mRoot, game, recording) == name;
    }, [&] {
      const auto kept = scfa::online::DecodeFafReplay(Read(name));
      return kept && kept->stream == recording;
    });
  }

  TEST_F(
    InterruptedSave,
    AReplayOfAnotherLanguagesFolderIsWholeOrNotThereAndStaysWhereItWas
  )
  {
    const std::filesystem::path games = mRoot / "My Games";
    const std::filesystem::path mine = games / "Gas Powered Games" / "Supreme Commander Forged Alliance";
    const std::filesystem::path old =
      mRoot / "Meine Spiele" / "Gas Powered Games" / "Supreme Commander Forged Alliance" / "replays" / "a.SCFAReplay";
    const std::filesystem::path name = mine / "replays" / "a.SCFAReplay";
    const std::string text(200'000, 'x');
    std::filesystem::create_directories(mine);
    for (const bool keep : {false, true}) {
      Write(old, text);
      ExpectNoneThenWhole(name, [&] {
        return Read(old) == text && moho::fetched::BringSaves(mine, keep) == 1u;
      }, [&] {
        return Read(name) == text && std::filesystem::exists(old) == keep;
      });
      std::filesystem::remove(name);
    }
  }
} // namespace
