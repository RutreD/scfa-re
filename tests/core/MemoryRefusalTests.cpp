// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// What the engine makes of refused memory (scfa/core/memory/MemoryRefusal.h, issue #1415): a request gives the whole
// object, or the game ends at the request whatever would have caught it, and only what RefusableRequest names goes on
// without. Where the system has a limit for it the refusals are real (CommitLimit.h).

#include "CommitLimit.h"

#include "legacy/containers/String.h"
#include "moho/core/TypePool.h"
#include "moho/path/PathCapProof.h"
#include "moho/render/RDebugOverlay.h"
#include "moho/sim/RRuleGameRules.h"
#include "moho/sim/SimWorkerPool.h"
#include "moho/unit/core/Unit.h"
#include "platform/PlatformDefines.h"
#include "remote/wire/SessionTables.h"
#include "scfa/core/containers/DList.h"
#include "scfa/core/memory/MemoryRefusal.h"
#include "scfa/core/reflection/NewObjectRef.h"
#include "scfa/core/streams/PipeStream.h"
#include "scfa/core/streams/ZLibOutputFilterStream.h"
#include "scfa/core/utils/Global.h"

#include <gtest/gtest.h>

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <iterator>
#include <new>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <utility>

#if SCFA_PLATFORM_WINDOWS
#include <windows.h>
#elif SCFA_PLATFORM_LINUX // only there the engine wraps the system's thread start
#include <cerrno>
#include <pthread.h>
#endif

using scfa::MemoryRefused;
using scfa::RefusableRequest;

namespace
{
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer)
  constexpr bool kOwnBlocks = false;
#else
  constexpr bool kOwnBlocks = true;
#endif

  constexpr int kEnded = 9;

  /**
   * The game's end without its window: the text on stderr, then the program ends with kEnded.
   */
  void EndWithTheText(
    const char* const message
  )
  {
    std::fprintf(stderr, "ended: %s\n", message);
    std::fflush(stderr);
    std::_Exit(kEnded);
  }

  /**
   * In the simulation: whether the game goes on after `work`.
   */
  template <class Work>
  void InTheSimulation(
    Work&& work
  )
  {
    (void)scfa::SetDieHandler(&EndWithTheText);
    {
      const scfa::RefusalEndsGame refusals;
      work();
    }
    std::fprintf(stderr, "went on\n");
    std::_Exit(0);
  }

  /**
   * Asks for blocks and hides every error, as a handler does that logs whatever it catches.
   */
  template <class Ask>
  void AskUntilNoneIsLeft(
    Ask&& ask
  )
  {
    if (kOwnBlocks) {
      const NoMemoryLeft none(64);
      if (none.Holds()) {
        for (int i = 0; i < 1'000'000; ++i) {
          try {
            ask();
          } catch (...) {}
        }
        return;
      }
    }
    std::fprintf(stderr, "the limit does not hold\n");
    std::_Exit(3);
  }
  constexpr const char* kRealRefusal = "ended: The system gave no memory: .+ bytes were asked for";

  /**
   * An object whose memory is always refused.
   */
  struct NeverMade
  {
    [[noreturn]] static void* operator new(
      const std::size_t size
    )
    {
      MemoryRefused::Throw(size);
    }
    static void operator delete(
      void*
    ) noexcept
    {}

    std::array<char, 4321> content{};
  };

  struct Overlay final : moho::RDebugOverlay
  {
    [[nodiscard]] scfa::RType* GetClass() const override
    {
      return nullptr;
    }
    scfa::RRef GetDerivedObjectRef() override
    {
      return {};
    }
  };

  struct TypeOfNeverMade final : scfa::RType
  {
    TypeOfNeverMade()
    {
      newRefFunc_ = [] {
        return scfa::NewObjectRef<NeverMade>();
      };
    }
    [[nodiscard]] const char* GetName() const override
    {
      return "NeverMade";
    }
  };

  /**
   * What the crash report's handlers would write for this exception.
   */
  std::string ReasonOf(
    const std::exception_ptr& ending
  )
  {
    try {
      std::rethrow_exception(ending);
    } catch (...) {
      const char* const reason = scfa::RefusalThatEnds();
      return reason != nullptr ? reason : "";
    }
  }
} // namespace

TEST(
  MemoryRefusal,
  TheTextNamesTheBytes
)
{
  EXPECT_STREQ(MemoryRefused(616).what(), "The system gave no memory: 616 bytes were asked for");
  EXPECT_EQ(MemoryRefused(616).Bytes(), 616u);
  EXPECT_STREQ(MemoryRefused(0).what(), "The system gave no memory (how much was asked for is not known)");
}

TEST(
  MemoryRefusal,
  WhatTheGameCanDoWithoutGivesItsAnswerOrTheRefusal
)
{
  const auto before = scfa::RefusedCount(RefusableRequest::ArchiveContent);
  const auto answer = scfa::AskForRefusable(RefusableRequest::ArchiveContent, [] {
    return 7;
  });
  ASSERT_TRUE(answer.has_value());
  EXPECT_EQ(*answer, 7);
  EXPECT_EQ(scfa::RefusedCount(RefusableRequest::ArchiveContent), before) << "nothing was refused";

  const auto refused = scfa::AskForRefusable(RefusableRequest::ArchiveContent, []() -> int {
    MemoryRefused::Throw(4321);
  });
  ASSERT_FALSE(refused.has_value());
  EXPECT_EQ(refused.error().Bytes(), 4321u);
  const auto fromALibrary = scfa::AskForRefusable(RefusableRequest::ArchiveContent, []() -> int {
    throw std::bad_alloc();
  });
  ASSERT_FALSE(fromALibrary.has_value());
  EXPECT_EQ(fromALibrary.error().Bytes(), 0u);
  EXPECT_EQ(scfa::RefusedCount(RefusableRequest::ArchiveContent), before + 1) << "the engine's own are counted";

  EXPECT_THROW(
    (void)scfa::AskForRefusable(
      RefusableRequest::ArchiveContent,
      []() -> int {
    throw std::runtime_error("damaged");
  }
    ),
    std::runtime_error
  ) << "another error is not memory";
  EXPECT_EQ(scfa::RefusedCount(RefusableRequest::ArchiveContent), before + 1);
}

/**
 * About a hundred handlers in the simulation log whatever they catch and go on.
 */
TEST(
  MemoryRefusalDeathTest,
  NoHandlerInTheSimulationGoesOnAfterOne
)
{
  GTEST_FLAG_SET(death_test_style, "threadsafe");
  EXPECT_EXIT(
    InTheSimulation([] {
    try {
      MemoryRefused::Throw(4321);
    } catch (const std::exception&) {}
  }),
    ::testing::ExitedWithCode(kEnded),
    "ended: The system gave no memory: 4321 bytes were asked for"
  );
  EXPECT_EXIT(
    InTheSimulation([] {
    try {
      MemoryRefused::Throw(4321);
    } catch (...) {}
  }),
    ::testing::ExitedWithCode(kEnded),
    "ended: The system gave no memory: 4321 bytes were asked for"
  );
}

/**
 * The blocks that do not come from plain new: a unit's lies on cache lines, a task's in the pool of its class.
 */
TEST(
  MemoryRefusalDeathTest,
  NoKindOfBlockIsRefusedInAnotherWay
)
{
  if (!kOwnBlocks || SCFA_PLATFORM_MACOS) { // no such limit there
    GTEST_SKIP() << "cannot work here: a sanitizer needs memory of its own for each block, and macOS keeps to no limit";
  }
  GTEST_FLAG_SET(death_test_style, "threadsafe");
  EXPECT_EXIT(
    InTheSimulation([] {
    AskUntilNoneIsLeft([] {
      (void)::operator new(4096);
    });
  }),
    ::testing::ExitedWithCode(kEnded),
    kRealRefusal
  );
  EXPECT_EXIT(
    InTheSimulation([] {
    AskUntilNoneIsLeft([] {
      (void)::operator new(4096, std::align_val_t{64});
    });
  }),
    ::testing::ExitedWithCode(kEnded),
    kRealRefusal
  );
  EXPECT_EXIT(
    InTheSimulation([] {
    AskUntilNoneIsLeft([] {
      (void)moho::Unit::operator new(sizeof(moho::Unit));
    });
  }),
    ::testing::ExitedWithCode(kEnded),
    kRealRefusal
  );
  EXPECT_EXIT(
    InTheSimulation([] {
    static moho::CTypePool pool(512);
    AskUntilNoneIsLeft([] {
      (void)pool.Allocate(512);
    });
  }),
    ::testing::ExitedWithCode(kEnded),
    kRealRefusal
  );
}

/**
 * A worker does what the thread that waits for it does: its part of a beat, or of something that is not needed.
 */
TEST(
  MemoryRefusalDeathTest,
  AWorkerHasTheRuleOfTheThreadThatWaits
)
{
  GTEST_FLAG_SET(death_test_style, "threadsafe");
  // Only a worker is refused, and the thread that waits for them takes no part before one was.
  struct Refusals
  {
    std::thread::id waits = std::this_thread::get_id();
    std::atomic<bool> begun{false};
  };
  constexpr auto refuse = [](void* const context, std::size_t, std::size_t) {
    auto& refusals = *static_cast<Refusals*>(context);
    if (std::this_thread::get_id() != refusals.waits) {
      refusals.begun.store(true);
      MemoryRefused::Throw(4321);
    }
    for (int waited = 0; !refusals.begun.load(); ++waited) {
      if (waited == 1000) {
        std::_Exit(4); // no worker came
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
  };
  EXPECT_EXIT(
    InTheSimulation([&] {
    moho::sim_Workers = 2;
    Refusals refusals;
    try {
      moho::CSimWorkerPool::Get().Run(64, 1, refuse, &refusals);
    } catch (...) {}
    std::this_thread::sleep_for(std::chrono::seconds(5)); // the worker ends the game
  }),
    ::testing::ExitedWithCode(kEnded),
    "ended: The system gave no memory: 4321 bytes were asked for"
  );
  EXPECT_EXIT(
    InTheSimulation([&] {
    moho::sim_Workers = 2;
    const scfa::MayBeRefused ahead(RefusableRequest::WorkAhead);
    Refusals refusals;
    try {
      moho::CSimWorkerPool::Get().Run(64, 1, refuse, &refusals);
    } catch (...) {}
    if (scfa::RefusedCount(RefusableRequest::WorkAhead) == 0) {
      std::_Exit(3);
    }
  }),
    ::testing::ExitedWithCode(0),
    "went on"
  );
}

/**
 * A damaged file asks for any size. Outside the simulation that is an error of the file, not the end of the game.
 */
TEST(
  MemoryRefusalDeathTest,
  OutsideTheSimulationOnlyALargeRequestIsAnError
)
{
  GTEST_FLAG_SET(death_test_style, "threadsafe");
  const auto inTheGame = [](const std::size_t bytes) {
    (void)scfa::SetDieHandler(&EndWithTheText);
    scfa::RefusalsEndTheProgram();
    std::thread([bytes] { // every thread of the game, also one that says nothing of itself
      try {
        MemoryRefused::Throw(bytes);
      } catch (const std::exception&) {}
    })
      .join();
    std::fprintf(stderr, "went on\n");
    std::_Exit(0);
  };
  EXPECT_EXIT(
    inTheGame(scfa::RefusalRule::kLarge - 1),
    ::testing::ExitedWithCode(kEnded),
    "ended: The system gave no memory: 1048575 bytes were asked for"
  );
  EXPECT_EXIT(inTheGame(0), ::testing::ExitedWithCode(kEnded), "ended: The system gave no memory .how much");
  EXPECT_EXIT(inTheGame(scfa::RefusalRule::kLarge), ::testing::ExitedWithCode(0), "went on");
  EXPECT_EXIT(
    InTheSimulation([] {
    MemoryRefused::ThrowForMany(static_cast<std::size_t>(-1), 8); // more than can be counted
  }),
    ::testing::ExitedWithCode(kEnded),
    "ended: The system gave no memory: .+ bytes were asked for"
  );
}

/**
 * The report asks for memory as well. Without it the reason still comes out.
 */
TEST(
  MemoryRefusalDeathTest,
  TheReasonComesOutWhenTheReportIsRefusedToo
)
{
  GTEST_FLAG_SET(death_test_style, "threadsafe");
  EXPECT_DEATH(
    InTheSimulation([] {
    (void)scfa::SetDieHandler([](const char*) {
      MemoryRefused::Throw(99);
    });
    MemoryRefused::Throw(4321);
  }),
    "The system gave no memory: 4321 bytes were asked for"
  );
}

/**
 * A program that has not said yet what to do with its last words, as a tool.
 */
TEST(
  MemoryRefusalDeathTest,
  TheReasonComesOutWithoutADieHandler
)
{
  GTEST_FLAG_SET(death_test_style, "threadsafe");
  EXPECT_DEATH(
    {
      (void)scfa::SetDieHandler(nullptr);
      scfa::RefusalsEndTheProgram();
      MemoryRefused::Throw(4321);
    },
    "The system gave no memory: 4321 bytes were asked for"
  );
}

/**
 * Without memory many threads are refused at once. The first one's report and window must not end with the second.
 */
TEST(
  MemoryRefusalDeathTest,
  OnlyTheFirstThreadEndsTheGame
)
{
  GTEST_FLAG_SET(death_test_style, "threadsafe");
  EXPECT_EXIT(
    {
      static std::atomic<int> sEnds{0};
      static std::atomic<bool> sSecondAsks{false};
      (void)scfa::SetDieHandler([](const char* const reason) { // as long as a player reads the window
        if (sEnds.fetch_add(1) != 0) {
          std::_Exit(3);
        }
        std::thread([] {
          sSecondAsks.store(true);
          MemoryRefused::Throw(99);
        }).detach();
        while (!sSecondAsks.load()) {
          std::this_thread::yield();
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        EndWithTheText(reason);
      });
      scfa::RefusalsEndTheProgram();
      MemoryRefused::Throw(4321);
    },
    ::testing::ExitedWithCode(kEnded),
    "ended: The system gave no memory: 4321 bytes were asked for"
  );
}

/**
 * The first end is another one here, as of an error that nobody caught.
 */
TEST(
  MemoryRefusalDeathTest,
  ARefusalDoesNotCutOffAnotherEnd
)
{
  GTEST_FLAG_SET(death_test_style, "threadsafe");
  EXPECT_EXIT(
    {
      (void)scfa::SetDieHandler([](const char*) {
        std::_Exit(3);
      });
      scfa::RefusalsEndTheProgram();
      (void)scfa::BeginTheEnd();
      std::atomic<bool> asks{false};
      std::thread([&asks] {
        asks.store(true);
        MemoryRefused::Throw(99);
      }).detach();
      while (!asks.load()) {
        std::this_thread::yield();
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(300));
      try {
        MemoryRefused::Throw(4321); // the report itself asks
      } catch (const MemoryRefused& refusal) {
        EndWithTheText(refusal.what());
      }
    },
    ::testing::ExitedWithCode(kEnded),
    "ended: The system gave no memory: 4321 bytes were asked for"
  );
}

TEST(
  MemoryRefusal,
  OneThatWasDealtWithIsNoReasonForALaterEnd
)
{
  std::thread([] {
    const scfa::WithRefusalRule throwing{scfa::RefusalRule()};
    try {
      MemoryRefused::Throw(4321);
    } catch (const std::bad_alloc& refusal) {
      scfa::RefusalRule::Meet(refusal);
    }
    EXPECT_EQ(scfa::RefusalThatEnds(), nullptr);
  }).join();
}

TEST(
  MemoryRefusalDeathTest,
  WhatIsNamedAndOtherErrorsGoOnInTheSimulation
)
{
  GTEST_FLAG_SET(death_test_style, "threadsafe");
  EXPECT_EXIT(
    InTheSimulation([] {
    try {
      const scfa::MayBeRefused ahead(RefusableRequest::WorkAhead);
      const scfa::RefusalEndsGame within; // a step of the simulation in it does not change that
      MemoryRefused::Throw(4321);
    } catch (...) {}
    (void)scfa::AskForRefusable(RefusableRequest::PeerConnection, []() -> int {
      MemoryRefused::Throw(4321);
    });
    try {
      throw std::runtime_error("an error in a script");
    } catch (const std::exception&) {}
    // A sanitizer ends the program at such a size with a report of its own.
    if (kOwnBlocks && ::operator new(static_cast<std::size_t>(-1) / 4 * 3, std::nothrow) != nullptr) {
      std::_Exit(3); // the C++ library's sorts ask this way and do without
    }
    if (
      scfa::RefusedCount(RefusableRequest::WorkAhead) != 1 || scfa::RefusedCount(RefusableRequest::PeerConnection) != 1
    ) {
      std::_Exit(4);
    }
  }),
    ::testing::ExitedWithCode(0),
    "went on"
  );
  EXPECT_EXIT(
    InTheSimulation([] {
    {
      const scfa::MayBeRefused ahead(RefusableRequest::WorkAhead);
    }
    try {
      MemoryRefused::Throw(4321);
    } catch (...) {}
  }),
    ::testing::ExitedWithCode(kEnded),
    "ended: The system gave no memory: 4321 bytes were asked for"
  ) << "what is named ends with its scope";
}

/**
 * The reason on the three ways out: the main function ends the game with what it caught, std::terminate asks for it.
 */
TEST(
  MemoryRefusalDeathTest,
  TheEndNamesTheBytes
)
{
  GTEST_FLAG_SET(death_test_style, "threadsafe");
  const auto main = [](const bool fromTheEngine) {
    (void)scfa::SetDieHandler(&EndWithTheText);
    try {
      if (fromTheEngine) {
        MemoryRefused::Throw(4321);
      }
      throw std::bad_alloc();
    } catch (const std::bad_alloc& refusal) {
      scfa::EndGameForRefusedMemory(refusal);
    }
  };
  EXPECT_EXIT(main(true), ::testing::ExitedWithCode(kEnded), "ended: The system gave no memory: 4321 bytes");
  EXPECT_EXIT(main(false), ::testing::ExitedWithCode(kEnded), "ended: The system gave no memory .how much");

  EXPECT_EXIT(
    {
      std::set_terminate([] {
        const char* const reason = scfa::RefusalThatEnds();
        EndWithTheText(reason != nullptr ? reason : "no reason");
      });
      []() noexcept {
        MemoryRefused::Throw(4321);
      }();
    },
    ::testing::ExitedWithCode(kEnded),
    "ended: The system gave no memory.*4321 bytes"
  );
}

TEST(
  MemoryRefusal,
  TheReasonIsTheErrorThatEndsTheGame
)
{
  (void)scfa::AskForRefusable(RefusableRequest::ArchiveContent, []() -> int {
    MemoryRefused::Throw(99);
  });
  EXPECT_EQ(scfa::RefusalThatEnds(), nullptr) << "it was dealt with";
  EXPECT_EQ(ReasonOf(std::make_exception_ptr(std::runtime_error("other"))), "");
  EXPECT_EQ(
    ReasonOf(std::make_exception_ptr(std::bad_alloc())),
    "The system gave no memory (how much was asked for is not known)"
  );
}

TEST(
  MemoryRefusal,
  AnOverlayIsMadeOrTheCallerHasTheRefusal
)
{
  EXPECT_THROW((void)scfa::NewObjectRef<NeverMade>(), MemoryRefused);

  scfa::DList<moho::RDebugOverlay> overlays;
  Overlay first;
  overlays.push_back(&first);
  TypeOfNeverMade type;
  EXPECT_THROW(overlays.push_back(&moho::RDebugOverlay::NewPtr(type)), MemoryRefused);
  EXPECT_EQ(overlays.pop_front(), &first);
  EXPECT_TRUE(overlays.empty()) << "something else is in the list";
}

/**
 * A size beyond 32 bits was cut to its low half, and the caller had a block of a few bytes.
 */
TEST(
  MemoryRefusal,
  ARequestBeyondFourGigabytesIsNotCut
)
{
#if SCFA_ARCH_64BIT
  if (!kOwnBlocks) {
    GTEST_SKIP() << "cannot work here: a sanitizer refuses such a size with a report of its own";
  }
  constexpr std::size_t kBeyondEverySystem = (std::size_t{1} << 62) + 24;
  EXPECT_EQ(::operator new(kBeyondEverySystem, std::nothrow), nullptr);
  const auto refused = scfa::AskForRefusable(RefusableRequest::ArchiveContent, [&] {
    return ::operator new(kBeyondEverySystem);
  });
  ASSERT_FALSE(refused.has_value());
  EXPECT_EQ(refused.error().Bytes(), kBeyondEverySystem);
#else
  GTEST_SKIP() << "cannot work here: a 32-bit program has no such size";
#endif
}

/**
 * The record came without its statistics, which the interface then read through a null pointer.
 */
TEST(
  MemoryRefusal,
  AUnitsRecordHasItsStatisticsOrIsRefused
)
{
  std::size_t made = 0;
  std::size_t refused = 0;
  std::size_t without = 0;
  bool held = false;
  if (kOwnBlocks) {
    NoMemoryLeft none(sizeof(void*));
    held = none.Holds();
    while (held && made < 3) {
      const auto root = scfa::AskForRefusable(RefusableRequest::ArchiveContent, [] {
        return moho::SSTIUnitConstantData().mStatsRoot != nullptr;
      });
      ++(!root.has_value() ? refused : *root ? made : without);
      if (!none.GiveBackOne()) {
        break;
      }
    }
  }
  if (!held) {
    GTEST_SKIP() << "cannot work here: a sanitizer needs memory of its own for each block, and macOS keeps to no limit";
  }
  EXPECT_EQ(without, 0u) << "a record without its statistics";
  EXPECT_GT(refused, 0u);
  EXPECT_EQ(made, 3u) << "memory is there again";
}

TEST(
  MemoryRefusal,
  ATextIsWholeOrRefusedAndTheOldOneStays
)
{
  constexpr std::size_t kLong = 1u << 20;
  const std::string wanted(kLong, 'n');
  const fa::string old("the text before, longer than what a text holds in itself");
  const fa::string half(std::string(kLong / 2, 'h').c_str());
  struct Case
  {
    const char* name;
    void (*change)(fa::string& text, const std::string& wanted);
  };
  constexpr Case kCases[] = {
    {"assign_owned",
     [](fa::string& text, const std::string& to) {
    text.assign_owned(to);
  }},
    {"assign",
     [](fa::string& text, const std::string& to) {
    text.assign(to.data(), to.size());
  }},
    {"assign of one letter",
     [](fa::string& text, const std::string& to) {
    text.assign(to.size(), to[0]);
  }},
    {"append",
     [](fa::string& text, const std::string& to) {
    (void)text.append(to.data(), to.size());
  }},
    {"append of one letter",
     [](fa::string& text, const std::string& to) {
    (void)text.append(to.size(), to[0]);
  }},
    {"resize",
     [](fa::string& text, const std::string& to) {
    (void)text.resize(to.size(), to[0]);
  }},
    {"+=",
     [](fa::string& text, const std::string& to) {
    text += to.c_str();
  }},
    {"reserve", [](fa::string& text, const std::string& to) {
    text.reserve(to.size());
  }},
  };
  std::array<bool, std::size(kCases)> refused{};
  std::array<fa::string, std::size(kCases)> texts;
  for (fa::string& text : texts) {
    text = old;
  }
  bool sumRefused = false;
  bool held = false;
  if (kOwnBlocks) {
    const NoMemoryLeft none(4096);
    held = none.Holds();
    for (std::size_t i = 0; held && i < texts.size(); ++i) {
      refused[i] = !scfa::AskForRefusable(RefusableRequest::ArchiveContent, [&] {
        kCases[i].change(texts[i], wanted);
        return true;
      }).has_value();
    }
    sumRefused = held && !scfa::AskForRefusable(RefusableRequest::ArchiveContent, [&] {
      return (half + half).size();
    }).has_value();
  }
  if (!held) {
    GTEST_SKIP() << "cannot work here: a sanitizer needs memory of its own for each block, and macOS keeps to no limit";
  }
  EXPECT_TRUE(sumRefused) << "operator+";
  for (std::size_t i = 0; i < texts.size(); ++i) {
    EXPECT_TRUE(refused[i]) << kCases[i].name;
    EXPECT_EQ(texts[i].view(), old.view()) << kCases[i].name << " changed the text it could not grow";
    kCases[i].change(texts[i], wanted); // memory is there again
    EXPECT_GE(texts[i].capacity(), kLong) << kCases[i].name;
  }
  EXPECT_EQ((half + half).view(), std::string(kLong, 'h'));
}

/**
 * zlib has requests of its own and answers a refusal with a number: that was an error of the packed data.
 */
TEST(
  MemoryRefusal,
  AStreamThatPacksOrUnpacksTellsOfRefusedMemory
)
{
  scfa::PipeStream packed;
  {
    scfa::ZLibOutputFilterStream stream(&packed, scfa::FLOP_Deflate);
    std::string text(64 * 1024, '\0');
    for (std::size_t i = 0; i < text.size(); ++i) {
      text[i] = static_cast<char>('a' + i * i % 23);
    }
    stream.VirtWrite(text.data(), text.size());
    stream.VirtClose(scfa::Stream::ModeSend);
  }
  packed.VirtFlush();
  std::string content(64 * 1024, '\0');
  content.resize(packed.VirtReadNonBlocking(content.data(), content.size()));
  ASSERT_FALSE(content.empty());
  scfa::PipeStream unpacked;
  scfa::ZLibOutputFilterStream unpacking(&unpacked, scfa::FLOP_Inflate);
  bool refused = false;
  bool windowRefused = false;
  bool held = false;
  if (kOwnBlocks) {
    const NoMemoryLeft none(1024, true);
    held = none.Holds();
    refused = held && !scfa::AskForRefusable(RefusableRequest::ArchiveContent, [&] {
      const scfa::ZLibOutputFilterStream stream(&packed, scfa::FLOP_Deflate);
      return true;
    }).has_value();
    // The memory for what was unpacked before is asked for in the middle: that was "damaged data".
    windowRefused = held && !scfa::AskForRefusable(RefusableRequest::ArchiveContent, [&] {
      unpacking.VirtWrite(content.data(), content.size());
      unpacking.VirtFlush();
      return true;
    }).has_value();
  }
  if (!held) {
    GTEST_SKIP() << "cannot work here: a sanitizer needs memory of its own for each block, and macOS keeps to no limit";
  }
  EXPECT_TRUE(refused);
  EXPECT_TRUE(windowRefused);
}

#if SCFA_PLATFORM_LINUX // only there the engine wraps the system's thread start
/**
 * The thread started without its processors and its rounding.
 */
TEST(
  MemoryRefusal,
  AThreadWithoutMemoryForItsSettingsDoesNotStart
)
{
  static std::atomic<bool> sRan{false};
  const auto before = scfa::RefusedCount(RefusableRequest::ThreadStart);
  int result = 0;
  bool held = false;
  if (kOwnBlocks) {
    const NoMemoryLeft none(sizeof(void*));
    held = none.Holds();
    if (held) {
      pthread_t thread{};
      result = ::pthread_create(&thread, nullptr, [](void*) -> void* {
        sRan.store(true);
        return nullptr;
      }, nullptr);
      if (result == 0) {
        (void)::pthread_join(thread, nullptr);
      }
    }
  }
  if (!held) {
    GTEST_SKIP() << "cannot work here: a sanitizer needs memory of its own for each block";
  }
  EXPECT_EQ(result, EAGAIN);
  EXPECT_FALSE(sRan.load());
  EXPECT_EQ(scfa::RefusedCount(RefusableRequest::ThreadStart), before + 1)
    << "refused by the system, not by the wrapper";
}
#endif

// Only Windows makes the thread-local objects of every file at a thread's start, and the 32-bit engine's heap counts.
#if SCFA_PLATFORM_WINDOWS && !SCFA_ARCH_64BIT
/**
 * The system and the graphics driver start threads of their own at any time. Such a thread searches no path and finds
 * no blueprint, and asked for the memory of both all the same: refused, it ended the game.
 */
TEST(
  MemoryRefusal,
  AThreadsStartAsksForNone
)
{
  // Or the program may be linked without the files that had such objects.
  (void)moho::PATH_CapCounts();
  (void)moho::RULE_FindEmitterBlueprintByName(nullptr, nullptr);
  const scfa::remote::wire::CSessionTableWriters names;

  struct Events
  {
    HANDLE started = ::CreateEventW(nullptr, TRUE, FALSE, nullptr);
    HANDLE counted = ::CreateEventW(nullptr, TRUE, FALSE, nullptr);
  } events;
  constexpr auto run = [](void* const context) -> DWORD {
    const Events& shared = *static_cast<const Events*>(context);
    (void)::SetEvent(shared.started);
    return ::WaitForSingleObject(shared.counted, INFINITE);
  };
  const HANDLE thread = ::CreateThread(nullptr, 0, run, &events, CREATE_SUSPENDED, nullptr);
  ASSERT_NE(thread, nullptr);

  scfa::HeapStats before{};
  scfa::HeapStats during{};
  scfa::GetHeapInfo(&before);
  (void)::ResumeThread(thread);
  (void)::WaitForSingleObject(events.started, INFINITE);
  scfa::GetHeapInfo(&during);
  (void)::SetEvent(events.counted);
  (void)::WaitForSingleObject(thread, INFINITE);
  for (const HANDLE handle : {thread, events.started, events.counted}) {
    (void)::CloseHandle(handle);
  }
  EXPECT_EQ(during.inUse, before.inUse);
}
#endif
