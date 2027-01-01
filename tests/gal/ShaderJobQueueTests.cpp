// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// scfa/gal/effects/ShaderJobQueue.h: the shader workers read the cached shaders of every effect first, then compile
// what the listed pipelines wait for, then the rest, each in the order it came. A job that throws costs neither the
// worker nor the threads that wait for its shader.

#include <gtest/gtest.h>

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <new>
#include <string>
#include <thread>
#include <vector>

#include "scfa/core/memory/MemoryRefusal.h"
#include "scfa/gal/effects/ShaderJobQueue.h"

using scfa::gal::effects::RunShaderJob;
using scfa::gal::effects::ShaderJobQueue;
using scfa::gal::effects::ShaderPreparationGuard;
using scfa::gal::effects::ShaderTurn;

namespace
{
  /**
   * The marks of a CompiledEntry, whose header needs the engine.
   */
  struct Entry
  {
    bool attempted = false;
    bool preparing = true;
    bool awaited = true;
    bool succeeded = false;
  };
} // namespace

TEST(
  GalShaderJobQueue,
  WhatAPipelineWaitsForGoesBeforeTheRestAndAfterTheCache
)
{
  std::string done;
  const auto writes = [&done](const char letter) {
    return [&done, letter] {
      done += letter;
    };
  };
  ShaderJobQueue jobs;
  EXPECT_TRUE(jobs.Empty());
  jobs.Push(ShaderTurn::Rest, writes('r'));
  jobs.Push(ShaderTurn::Rest, writes('s'));
  jobs.Push(ShaderTurn::Awaited, writes('a'));
  jobs.Push(ShaderTurn::CacheRead, writes('c'));
  jobs.Push(ShaderTurn::Awaited, writes('b'));
  jobs.Push(ShaderTurn::CacheRead, writes('d'));
  jobs.Pop()();
  jobs.Pop()();
  jobs.Pop()();
  jobs.Push(ShaderTurn::CacheRead, writes('e')); // an effect made meanwhile
  while (!jobs.Empty()) {
    jobs.Pop()();
  }
  EXPECT_EQ(done, "cdaebrs");
}

TEST(
  GalShaderJobQueue,
  AJobThatThrowsIsReportedAndTheNextOneRuns
)
{
  int ran = 0;
  std::vector<std::string> reports;
  const auto report = [&reports](const char* const what) {
    reports.emplace_back(what);
  };
  ShaderJobQueue jobs;
  jobs.Push(ShaderTurn::Rest, [] {
    throw std::bad_alloc();
  });
  jobs.Push(ShaderTurn::Rest, [] {
    throw 1;
  });
  jobs.Push(ShaderTurn::Rest, [&ran] {
    ++ran;
  });
  EXPECT_FALSE(RunShaderJob(jobs.Pop(), report));
  EXPECT_FALSE(RunShaderJob(jobs.Pop(), report));
  EXPECT_TRUE(RunShaderJob(jobs.Pop(), report));
  EXPECT_EQ(ran, 1);
  EXPECT_EQ(reports, (std::vector<std::string>{std::bad_alloc().what(), "not a std::exception"}));

  // Out of memory, the report may throw as well.
  EXPECT_FALSE(RunShaderJob([] {
    throw std::bad_alloc();
  }, [](const char*) {
    throw std::bad_alloc();
  }));
}

/**
 * In the game a refused request ends the program (scfa/core/memory/MemoryRefusal.h), but not that of a shader.
 */
TEST(
  GalShaderJobQueue,
  AShaderWithoutMemoryIsLeftOutAndTheGameGoesOn
)
{
  static int sEnds = 0;
  sEnds = 0;
  const std::uint32_t before = scfa::RefusedCount(scfa::RefusableRequest::Shader);
  const scfa::WithRefusalRule game(scfa::RefusalRule([](const std::bad_alloc&) {
    ++sEnds;
  }, scfa::RefusalRule::kEverySize));
  std::string told;
  EXPECT_FALSE(RunShaderJob([] {
    scfa::MemoryRefused::Throw(64);
  }, [&told](const char* const what) {
    told = what;
  }));
  EXPECT_EQ(told, "The system gave no memory: 64 bytes were asked for");
  EXPECT_EQ(sEnds, 0);
  EXPECT_EQ(scfa::RefusedCount(scfa::RefusableRequest::Shader), before + 1);
}

TEST(
  GalShaderPreparationGuard,
  AnExceptionFailsTheEntryAndWakesTheThreadThatWaits
)
{
  std::mutex mutex;
  std::condition_variable prepared;
  Entry entry;
  bool wokenPrepared = false;
  std::thread waiting([&] {
    std::unique_lock<std::mutex> lock(mutex);
    wokenPrepared = prepared.wait_for(lock, std::chrono::seconds(10), [&] {
      return !entry.preparing;
    });
  });
  EXPECT_THROW(
    {
      const ShaderPreparationGuard<Entry> guard(mutex, prepared, entry);
      throw std::bad_alloc();
    },
    std::bad_alloc
  );
  waiting.join();
  EXPECT_TRUE(wokenPrepared);
  EXPECT_TRUE(entry.attempted);
  EXPECT_FALSE(entry.preparing);
  EXPECT_FALSE(entry.awaited);
  EXPECT_FALSE(entry.succeeded);
}

TEST(
  GalShaderPreparationGuard,
  ARegularEndLeavesTheEntryAsItIs
)
{
  std::mutex mutex;
  std::condition_variable prepared;
  Entry entry{.attempted = false, .preparing = false, .awaited = true, .succeeded = true};
  {
    ShaderPreparationGuard<Entry> guard(mutex, prepared, entry);
    guard.Dismiss();
  }
  EXPECT_FALSE(entry.attempted);
  EXPECT_FALSE(entry.preparing);
  EXPECT_TRUE(entry.awaited);
  EXPECT_TRUE(entry.succeeded);
}
