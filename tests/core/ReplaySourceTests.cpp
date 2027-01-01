// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Save Replay (src/moho/misc/ReplaySource.cpp, issue #1473): the copy is the match that played last, from where it was
// written, and never an older match's file.
#include <gtest/gtest.h>

#include <array>
#include <chrono>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <istream>
#include <iterator>
#include <memory>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <streambuf>
#include <string>
#include <utility>

#include "CoreTestSupport.h"
#include "moho/app/LauncherPaths.h"
#include "moho/misc/ReplaySource.h"
#include "platform/PlatformDefines.h"
#include "scfa/core/streams/FileStream.h"
#include "scfa/core/utils/Logging.h"

#if SCFA_PLATFORM_LINUX // inotify, which Android has too
#include <sys/inotify.h>
#include <unistd.h>
#endif

namespace
{
  using scfa_core_tests::PatternBytes;
  using scfa_core_tests::ReadWholeFile;
  using scfa_core_tests::TempDir;
  using scfa_core_tests::WriteWholeFile;

  /**
   * Counts the warnings that have the text.
   */
  class CWarnings final : public scfa::LogTarget
  {
  public:
    explicit CWarnings(
      std::string text
    )
      : scfa::LogTarget(true)
      , mText(std::move(text))
    {}

    void OnMessage(
      const scfa::LogSeverity level,
      const fa::string& message,
      const fa::vector<fa::string>&,
      int
    ) override
    {
      if (level == scfa::LogSeverity::Warn && std::string(message.c_str()).find(mText) != std::string::npos) {
        ++mCount;
      }
    }

    [[nodiscard]] int Count() const
    {
      return mCount;
    }

  private:
    std::string mText;
    int mCount = 0;
  };

  class ReplaySource : public ::testing::Test
  {
  protected:
    void SetUp() override
    {
      std::filesystem::create_directories(mDir.Path() / "player");
      WriteWholeFile(LastGame(), kOlder);
    }

    void TearDown() override
    {
      moho::REPLAY_SetMatchRecording(nullptr);
    }

    [[nodiscard]] std::string Folder() const
    {
      return (mDir.Path() / "player").string() + "/";
    }
    [[nodiscard]] std::string LastGame() const
    {
      return Folder() + "LastGame.SCFAReplay";
    }

    /**
     * A match loads and its recording opens at `target`, as OpenReplaySink and VCR_CreateReplay do it.
     */
    [[nodiscard]] static std::unique_ptr<scfa::Stream> LoadMatch(
      const std::string& target,
      moho::CMatchStart& start
    )
    {
      start.SetRecording(nullptr);
      auto recording = moho::REPLAY_Recording(target);
      std::unique_ptr<scfa::Stream> sink =
        std::make_unique<scfa::FileStream>(target.c_str(), scfa::Stream::ModeSend, 0u, 4096);
      sink = moho::REPLAY_WatchRecording(std::move(sink), recording);
      start.SetRecording(std::move(recording));
      return sink;
    }

    /**
     * The same, and a session takes its simulation.
     */
    [[nodiscard]] static std::unique_ptr<scfa::Stream> StartMatch(
      const std::string& target
    )
    {
      moho::CMatchStart start;
      auto sink = LoadMatch(target, start);
      start.Take();
      return sink;
    }

    /**
     * A match whose load is given up after its simulation started: the recording closes as it should, and no session
     * took it.
     */
    void GiveUpLoad(
      const std::string& target
    ) const
    {
      moho::CMatchStart start;
      auto sink = LoadMatch(target, start);
      sink->Write(kOlder.data(), kOlder.size());
      sink.reset();
    }

    [[nodiscard]] static std::string Refusal(
      const std::string& folder
    )
    {
      const auto saved = moho::REPLAY_SaveMatchRecording(folder, "kept.SCFAReplay");
      return saved ? "saved" : saved.error();
    }

    [[nodiscard]] std::string SealFile() const
    {
      return mDir.File("replay.seal");
    }

    /**
     * As the simulating program opens it.
     */
    [[nodiscard]] std::unique_ptr<scfa::Stream> OpenProgramsRecording() const
    {
      return moho::REPLAY_SealRecording(
        std::make_unique<scfa::FileStream>(LastGame().c_str(), scfa::Stream::ModeSend, 0u, 4096), LastGame(), SealFile()
      );
    }

    [[nodiscard]] bool NothingKept() const
    {
      return !std::filesystem::exists(Folder() + "kept.SCFAReplay");
    }

    const std::string kOlder = PatternBytes(9000u, 7u);
    const std::string kNothing;
    const std::string kPlayed = PatternBytes(10001u, 11u); // more than the file stream holds back at once
    TempDir mDir;
  };

  TEST_F(
    ReplaySource,
    AMatchRecordedElsewhereIsSavedFromThere
  )
  {
    const std::string target = mDir.File("chosen.SCFAReplay");
    auto sink = StartMatch(target);
    sink->Write(kPlayed.data(), kPlayed.size());
    sink.reset();
    const auto watching = moho::REPLAY_SaveMatchRecording(Folder(), "kept.SCFAReplay", true);
    EXPECT_EQ(watching ? "saved" : watching.error(), "The replay can be saved once you have left the game.");
    EXPECT_TRUE(NothingKept());
    EXPECT_EQ(Refusal(Folder()), "saved");
    EXPECT_EQ(ReadWholeFile(Folder() + "kept.SCFAReplay"), kPlayed);
    EXPECT_EQ(ReadWholeFile(target), kPlayed);
    EXPECT_EQ(ReadWholeFile(LastGame()), kOlder);
  }

  TEST_F(
    ReplaySource,
    AMatchRecordedUnderTheUsualNameIsSaved
  )
  {
    auto sink = StartMatch(LastGame());
    sink->Write(kPlayed.data(), kPlayed.size());
    sink.reset();
    EXPECT_EQ(Refusal(Folder()), "saved");
    EXPECT_EQ(ReadWholeFile(Folder() + "kept.SCFAReplay"), kPlayed);
    // The first save of a player whose replays all went elsewhere makes the folder.
    const std::string fresh = (mDir.Path() / "another").string() + "/";
    EXPECT_EQ(Refusal(fresh), "saved");
    EXPECT_EQ(ReadWholeFile(fresh + "kept.SCFAReplay"), kPlayed);
  }

  TEST_F(
    ReplaySource,
    AReplayThatIsStillWrittenIsNotSaved
  )
  {
    auto sink = StartMatch(mDir.File("chosen.SCFAReplay"));
    sink->Write(kPlayed.data(), kPlayed.size());
    EXPECT_EQ(Refusal(Folder()), "The replay can be saved once the game has ended.");
    EXPECT_TRUE(NothingKept());
    sink.reset();
    EXPECT_EQ(Refusal(Folder()), "saved");
  }

  TEST_F(
    ReplaySource,
    AMatchWithoutAReplayHereNeverGivesTheOneBefore
  )
  {
    auto before = StartMatch(mDir.File("chosen.SCFAReplay"));
    before->Write(kPlayed.data(), kPlayed.size());
    // The next match starts while the last one's file is still open, and isn't recorded: its file was refused.
    moho::REPLAY_SetMatchRecording(nullptr);
    before.reset();
    EXPECT_EQ(Refusal(Folder()), "This game has no replay on this computer.");
    EXPECT_TRUE(NothingKept());
  }

  /**
   * Issue #1477: the recording of a load given up was saved as the match that had been played.
   */
  TEST_F(
    ReplaySource,
    ALoadGivenUpLeavesTheMatchBeforeIt
  )
  {
    auto played = StartMatch(mDir.File("chosen.SCFAReplay"));
    played->Write(kPlayed.data(), kPlayed.size());
    played.reset();
    GiveUpLoad(mDir.File("given-up.SCFAReplay"));
    EXPECT_EQ(Refusal(Folder()), "saved");
    EXPECT_EQ(ReadWholeFile(Folder() + "kept.SCFAReplay"), kPlayed);
  }

  TEST_F(
    ReplaySource,
    ALoadGivenUpIsNoMatch
  )
  {
    GiveUpLoad(mDir.File("given-up.SCFAReplay"));
    EXPECT_EQ(Refusal(Folder()), "This game has no replay on this computer.");
    EXPECT_TRUE(NothingKept());
  }

  /**
   * Both recorded under one name: what stands there now isn't the match, whatever its time says.
   */
  TEST_F(
    ReplaySource,
    ALoadGivenUpInTheMatchsOwnFileIsNotSaved
  )
  {
    using std::filesystem::last_write_time;
    auto sink = StartMatch(LastGame());
    sink->Write(kPlayed.data(), kPlayed.size());
    sink.reset();
    const auto closed = last_write_time(LastGame());
    GiveUpLoad(LastGame());
    last_write_time(LastGame(), closed);
    EXPECT_EQ(Refusal(Folder()), "The replay couldn't be copied.");
    EXPECT_TRUE(NothingKept());
  }

  TEST_F(
    ReplaySource,
    AMatchIsTheLastOneOnceASessionTakesIt
  )
  {
    StartMatch(mDir.File("chosen.SCFAReplay")).reset();
    moho::CMatchStart start;
    auto sink = LoadMatch(mDir.File("next.SCFAReplay"), start);
    moho::CMatchStart taken = std::move(start); // from the early simulation to its session
    start = moho::CMatchStart{};
    taken.Take();
    EXPECT_EQ(Refusal(Folder()), "The replay can be saved once the game has ended.");
    sink->Write(kPlayed.data(), kPlayed.size());
    sink.reset();
    EXPECT_EQ(Refusal(Folder()), "saved");
    EXPECT_EQ(ReadWholeFile(Folder() + "kept.SCFAReplay"), kPlayed);
    moho::CMatchStart{}.Take(); // the battle behind the launcher, or a replay
    EXPECT_EQ(Refusal(Folder()), "saved");
    moho::CMatchStart unrecorded;
    unrecorded.SetRecording(nullptr);
    unrecorded.Take();
    EXPECT_EQ(Refusal(Folder()), "This game has no replay on this computer.");
  }

  TEST_F(
    ReplaySource,
    AReplayThatIsGoneIsNotSaved
  )
  {
    const std::string target = mDir.File("chosen.SCFAReplay");
    StartMatch(target).reset();
    std::filesystem::remove(target);
    EXPECT_EQ(Refusal(Folder()), "The replay couldn't be copied.");
    EXPECT_TRUE(NothingKept());
  }

  /**
   * Two games of one player share the usual name, and the other one ends later. Its file can have the same length and
   * the same time, and be the same file or another one (issue #1488).
   */
  TEST_F(
    ReplaySource,
    AFileThatAnotherGameWroteSinceIsNotSaved
  )
  {
    using std::filesystem::last_write_time;
    const std::string others = PatternBytes(kPlayed.size(), 23u);
    ASSERT_NE(others, kPlayed);
    for (const bool inPlace : {true, false}) {
      for (const bool sameTime : {true, false}) {
        auto sink = StartMatch(LastGame());
        sink->Write(kPlayed.data(), kPlayed.size());
        sink.reset();
        const auto closed = last_write_time(LastGame());
        const std::string written = inPlace ? LastGame() : mDir.File("new.part");
        WriteWholeFile(written, others);
        last_write_time(written, sameTime ? closed : closed + std::chrono::seconds(5));
        if (!inPlace) {
          std::filesystem::rename(written, LastGame());
        }
        WriteWholeFile(Folder() + "kept.SCFAReplay", kOlder); // a file the player has under that name stays
        EXPECT_EQ(Refusal(Folder()), "The replay couldn't be copied.") << inPlace << sameTime;
        EXPECT_EQ(ReadWholeFile(Folder() + "kept.SCFAReplay"), kOlder) << inPlace << sameTime;
      }
    }
    // Only what the player has: no half copy.
    EXPECT_EQ(std::distance(std::filesystem::directory_iterator(mDir.Path() / "player"), {}), 2);
  }

  TEST_F(
    ReplaySource,
    AReplayThatWasOnlyTouchedIsSaved
  )
  {
    using std::filesystem::last_write_time;
    auto sink = StartMatch(LastGame());
    sink->Write(kPlayed.data(), kPlayed.size());
    sink.reset();
    const auto touched = last_write_time(LastGame()) - std::chrono::hours(2);
    last_write_time(LastGame(), touched); // a backup put back
    EXPECT_EQ(Refusal(Folder()), "saved");
    EXPECT_EQ(ReadWholeFile(Folder() + "kept.SCFAReplay"), kPlayed);
    EXPECT_EQ(last_write_time(Folder() + "kept.SCFAReplay"), last_write_time(LastGame())); // when it was played
  }

  /**
   * A file that another game writes over while it is read: after `changesAfter` bytes it has the other match's.
   */
  class CChangingFile final : public std::streambuf
  {
  public:
    CChangingFile(
      const std::string& first,
      const std::string& then,
      const std::size_t changesAfter
    )
      : mContent(first.substr(0, changesAfter) + then.substr(changesAfter))
    {
      setg(mContent.data(), mContent.data(), mContent.data() + mContent.size());
    }

  private:
    std::string mContent;
  };

  TEST_F(
    ReplaySource,
    AFileThatChangesWhileItIsCopiedIsNoReplay
  )
  {
    const std::string match = PatternBytes(900'000u, 5u); // several pieces
    const std::string others = PatternBytes(match.size(), 6u);
    moho::CReplaySealer sealer;
    sealer.Add(match.data(), 1000u);
    sealer.Add(match.data() + 1000, match.size() - 1000);
    for (const std::size_t changesAfter : {std::size_t{0}, std::size_t{300'000}, match.size() - 1, match.size()}) {
      CChangingFile file(match, others, changesAfter);
      std::istream from(&file);
      std::ostringstream to;
      const bool whole = moho::REPLAY_CopySealed(from, to, sealer.Seal());
      EXPECT_EQ(whole, changesAfter == match.size()) << changesAfter;
      EXPECT_EQ(to.str() == match, whole) << changesAfter;
    }
    std::istringstream cutShort(match.substr(0, match.size() - 1));
    std::ostringstream to;
    EXPECT_FALSE(moho::REPLAY_CopySealed(cutShort, to, sealer.Seal()));
    std::istringstream whole(match);
    std::ostringstream full;
    full.setstate(std::ios::badbit);
    EXPECT_FALSE(moho::REPLAY_CopySealed(whole, full, sealer.Seal()));
  }

#if SCFA_PLATFORM_LINUX // inotify
  /**
   * What is checked has to be what is copied: whoever opens the file a second time may get another game's.
   */
  TEST_F(
    ReplaySource,
    TheFileIsOpenedOnce
  )
  {
    const std::string target = mDir.File("chosen.SCFAReplay");
    auto sink = StartMatch(target);
    sink->Write(kPlayed.data(), kPlayed.size());
    sink.reset();
    const int watch = ::inotify_init1(IN_NONBLOCK);
    ASSERT_GE(watch, 0);
    // The reads too: the system tells of two equal events in a row once.
    ASSERT_GE(::inotify_add_watch(watch, target.c_str(), IN_OPEN | IN_ACCESS), 0);
    EXPECT_EQ(Refusal(Folder()), "saved");
    alignas(inotify_event) std::array<char, 64 * sizeof(inotify_event)> told; // of one file: no names between them
    const ssize_t size = ::read(watch, told.data(), told.size());
    int opens = 0;
    for (ssize_t at = 0; at < size; at += sizeof(inotify_event)) {
      opens += reinterpret_cast<const inotify_event*>(told.data() + at)->mask == IN_OPEN ? 1 : 0; // as inotify(7) does
    }
    EXPECT_EQ(opens, 1);
    ::close(watch);
  }
#endif

  TEST_F(
    ReplaySource,
    AReplayRecordedUnderTheChosenNameStaysAsItIs
  )
  {
    auto sink = StartMatch(Folder() + "kept.SCFAReplay");
    sink->Write(kPlayed.data(), kPlayed.size());
    sink.reset();
    EXPECT_EQ(Refusal(Folder()), "saved");
    EXPECT_EQ(ReadWholeFile(Folder() + "kept.SCFAReplay"), kPlayed);
  }

  /**
   * The same file by another spelling: the command line's name against the profile folder's.
   */
  TEST_F(
    ReplaySource,
    AReplayRecordedThereByAnotherSpellingStaysAsItIs
  )
  {
    auto sink = StartMatch((mDir.Path() / "player" / ".." / "player" / "kept.SCFAReplay").string());
    sink->Write(kPlayed.data(), kPlayed.size());
    sink.reset();
    EXPECT_EQ(Refusal(Folder()), "saved");
    EXPECT_EQ(ReadWholeFile(Folder() + "kept.SCFAReplay"), kPlayed);
  }

  /**
   * A file on a full disk: it takes its first writes and no more.
   */
  class CFullDisk final : public scfa::Stream
  {
  public:
    explicit CFullDisk(
      const bool whenItCloses,
      const int beats = 0 // that still fit
    )
      : mWhenItCloses(whenItCloses)
      , mBeats(beats)
    {}

    void VirtWrite(
      const char*,
      std::size_t
    ) override
    {
      if (!mWhenItCloses && mBeats <= 0) {
        throw std::runtime_error("There is not enough space on the disk.");
      }
    }

    void VirtFlush() override
    {
      if (mWhenItCloses && mBeats <= 0) {
        throw std::runtime_error("There is not enough space on the disk.");
      }
      --mBeats;
    }

  private:
    bool mWhenItCloses;
    int mBeats;
  };

  TEST_F(
    ReplaySource,
    AReplayThatWasCutShortIsNotSaved
  )
  {
    for (const bool whenItCloses : {false, true}) {
      const std::string target = mDir.File("chosen.SCFAReplay");
      WriteWholeFile(target, kPlayed.substr(0, 4096));
      auto recording = moho::REPLAY_Recording(target);
      auto sink = moho::REPLAY_WatchRecording(std::make_unique<CFullDisk>(whenItCloses), recording);
      moho::REPLAY_SetMatchRecording(recording);
      // The match plays on without its replay: nobody hears of it, then or at the next write (issue #1486).
      sink->Write(kPlayed.data(), kPlayed.size());
      EXPECT_EQ(recording->state, whenItCloses ? moho::ERecordingState::Written : moho::ERecordingState::Failed);
      sink->VirtFlush();
      EXPECT_EQ(recording->state, moho::ERecordingState::Failed);
      sink->Write(kPlayed.data(), kPlayed.size());
      sink->VirtFlush();
      sink.reset();
      EXPECT_EQ(Refusal(Folder()), "The replay couldn't be copied.") << whenItCloses;
      EXPECT_TRUE(NothingKept());
    }
  }

#if SCFA_PLATFORM_LINUX // /dev/full, a file that is always full
  TEST_F(
    ReplaySource,
    AFileOnAFullDiskEndsTheRecordingOnly
  )
  {
    for (const std::size_t size :
         {std::size_t{10u}, kPlayed.size()}) { // less than the file stream holds back, and more
      auto recording = moho::REPLAY_Recording("/dev/full");
      std::unique_ptr<scfa::Stream> file =
        std::make_unique<scfa::FileStream>("/dev/full", scfa::Stream::ModeSend, 0u, 4096);
      auto sink = moho::REPLAY_WatchRecording(std::move(file), recording);
      sink->Write(kPlayed.data(), size);
      sink->VirtFlush();
      EXPECT_EQ(recording->state, moho::ERecordingState::Failed) << size;
      sink->Write(kPlayed.data(), size);
      sink.reset();
      EXPECT_EQ(recording->state, moho::ERecordingState::Failed) << size;
    }
  }
#endif

  /**
   * The link to the launcher closes in the match.
   */
  TEST_F(
    ReplaySource,
    ALauncherThatIsGoneEndsTheRecordingOnly
  )
  {
    auto recording = moho::REPLAY_Recording("gpgnet://127.0.0.1:15000/28297458/One.SCFAreplay");
    auto sink = moho::REPLAY_WatchRecording(std::make_unique<CFullDisk>(false), recording);
    sink->Write(kPlayed.data(), kPlayed.size());
    sink->VirtFlush();
    EXPECT_EQ(recording->state, moho::ERecordingState::Failed);
  }

  TEST_F(
    ReplaySource,
    AReplaySentToALauncherIsNotSaved
  )
  {
    moho::REPLAY_SetMatchRecording(moho::REPLAY_Recording("gpgnet://127.0.0.1:15000/28297458/One.SCFAreplay"));
    EXPECT_EQ(Refusal(Folder()), "This game's replay went to its launcher, so it can't be saved here.");
    EXPECT_TRUE(NothingKept());
  }

  /**
   * The simulating program records under the usual name, where an older match's replay may stand.
   */
  TEST_F(
    ReplaySource,
    AProgramsReplayIsSavedOnlyWhenItWroteOne
  )
  {
    // The last one starts with the seal of the match before it in the folder.
    const std::array<const std::string*, 4> programs{nullptr, &kNothing, &kPlayed, nullptr};
    for (const std::string* const wrote : programs) {
      std::filesystem::remove(Folder() + "kept.SCFAReplay");
      {
        const moho::CProgramRecording program(LastGame(), SealFile());
        moho::REPLAY_SetMatchRecording(program.Get());
        if (wrote != nullptr) {
          OpenProgramsRecording()->Write(wrote->data(), wrote->size());
        }
        EXPECT_EQ(Refusal(Folder()), "The replay can be saved once you have left the game.");
      }
      EXPECT_EQ(Refusal(Folder()), wrote == &kPlayed ? "saved" : "The replay couldn't be copied.");
      EXPECT_EQ(NothingKept(), wrote != &kPlayed);
    }
    EXPECT_EQ(ReadWholeFile(LastGame()), kPlayed);
    moho::REPLAY_SetMatchRecording(moho::CProgramRecording(mDir.File("never.SCFAReplay"), SealFile()).Get());
    EXPECT_EQ(Refusal(Folder()), "The replay couldn't be copied.");
  }

  /**
   * A replay file as far as it was written, which Windows lets nobody read while it is open.
   */
  class CWrittenSoFar final : public scfa::Stream
  {
  public:
    explicit CWrittenSoFar(
      std::string& file
    )
      : mFile(file)
    {}

    void VirtWrite(
      const char* const data,
      const std::size_t size
    ) override
    {
      mFile.append(data, size);
    }

  private:
    std::string& mFile;
  };

  /**
   * The game ends its simulating program at any moment when the player leaves: the replay has the match up to the last
   * beat that was sealed.
   */
  TEST_F(
    ReplaySource,
    AProgramThatIsEndedLeavesItsReplaySoFar
  )
  {
    std::string written;
    const auto sink = moho::REPLAY_SealRecording(std::make_unique<CWrittenSoFar>(written), "the replay", SealFile());
    for (const std::size_t upTo : {std::size_t{100}, std::size_t{5000}, kPlayed.size()}) {
      sink->Write(kPlayed.data() + written.size(), upTo - written.size());
      sink->VirtFlush();
      const std::optional<moho::SReplaySeal> seal = moho::REPLAY_ReadSeal(SealFile());
      ASSERT_TRUE(seal.has_value());
      EXPECT_EQ(seal->bytes, upTo);
      std::istringstream file(written + "a beat it had no time to seal");
      std::ostringstream copy;
      EXPECT_TRUE(moho::REPLAY_CopySealed(file, copy, *seal));
      EXPECT_EQ(copy.str(), kPlayed.substr(0, upTo));
    }
  }

  TEST_F(
    ReplaySource,
    AProgramsReplayOfAnotherGameIsNotSaved
  )
  {
    {
      const moho::CProgramRecording program(LastGame(), SealFile());
      moho::REPLAY_SetMatchRecording(program.Get());
      OpenProgramsRecording()->Write(kPlayed.data(), kPlayed.size());
      WriteWholeFile(LastGame(), PatternBytes(kPlayed.size(), 23u)); // between its end and this look
    }
    EXPECT_EQ(Refusal(Folder()), "The replay couldn't be copied.");
    EXPECT_TRUE(NothingKept());
  }

  TEST_F(
    ReplaySource,
    AProgramOnAFullDiskLeavesNoSeal
  )
  {
    for (const bool whenItCloses : {false, true}) {
      WriteWholeFile(SealFile(), std::string(40, 's'));
      auto sink = moho::REPLAY_SealRecording(std::make_unique<CFullDisk>(whenItCloses), "the replay", SealFile());
      sink->Write(kPlayed.data(), kPlayed.size());
      sink->VirtFlush();
      EXPECT_FALSE(moho::REPLAY_ReadSeal(SealFile()).has_value()) << whenItCloses;
      sink->Write(kPlayed.data(), kPlayed.size());
      sink.reset();
      EXPECT_FALSE(moho::REPLAY_ReadSeal(SealFile()).has_value()) << whenItCloses;
    }
    for (const bool whenItCloses : {false, true}) {
      auto sink = moho::REPLAY_SealRecording(std::make_unique<CFullDisk>(whenItCloses, 2), "the replay", SealFile());
      for (int beat = 1; beat <= 2; ++beat) {
        sink->Write(kPlayed.data(), kPlayed.size());
        sink->VirtFlush();
        ASSERT_TRUE(moho::REPLAY_ReadSeal(SealFile()).has_value()) << whenItCloses << beat;
      }
      sink->Write(kPlayed.data(), kPlayed.size());
      sink->VirtFlush();
      EXPECT_FALSE(moho::REPLAY_ReadSeal(SealFile()).has_value()) << whenItCloses; // it would offer half a match
    }
    WriteWholeFile(SealFile(), std::string(39, 's'));
    EXPECT_FALSE(moho::REPLAY_ReadSeal(SealFile()).has_value()); // cut short
  }

  /**
   * The program's own replay goes on without its seal, and its log says why nobody else can save it.
   */
  TEST_F(
    ReplaySource,
    ASealThatCantBeWrittenIsReported
  )
  {
    const CWarnings warnings("its seal");
    auto sink = moho::REPLAY_SealRecording(
      std::make_unique<scfa::FileStream>(LastGame().c_str(), scfa::Stream::ModeSend, 0u, 4096),
      LastGame(),
      mDir.Path() / "no such folder" / "replay.seal"
    );
    for (int beat = 0; beat < 3; ++beat) {
      sink->Write(kPlayed.data(), kPlayed.size());
      sink->VirtFlush();
    }
    sink.reset();
    EXPECT_EQ(ReadWholeFile(LastGame()), kPlayed + kPlayed + kPlayed);
    EXPECT_EQ(warnings.Count(), 1);
  }

  TEST_F(
    ReplaySource,
    OnlyAFileIsARecordingHere
  )
  {
    EXPECT_EQ(moho::REPLAY_Recording(""), nullptr);
    const auto stream = moho::REPLAY_Recording("gpgnet://127.0.0.1:15000/28297458/One.SCFAreplay");
    ASSERT_NE(stream, nullptr);
    EXPECT_EQ(stream->file, "");
    for (const char* const file : {"C:\\replays\\a.SCFAReplay", "replays/a.SCFAReplay", "a.SCFAReplay"}) {
      const auto recording = moho::REPLAY_Recording(file);
      ASSERT_NE(recording, nullptr) << file;
      const std::filesystem::path whole = moho::NativeFolder(recording->file);
      EXPECT_TRUE(whole.is_absolute()) << recording->file;
      EXPECT_EQ(whole.filename(), "a.SCFAReplay") << recording->file;
    }
  }
} // namespace
