// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later

#include "headless/SimSpeedWorker.h"

#include <exception>
#include <utility>

namespace
{
  constexpr std::size_t kMostAnswers = 32;

  [[nodiscard]] std::string Key(
    const scfa::headless::SSimSpeedQuestion& question
  )
  {
    const scfa::headless::SSimSpeedGame& game = question.game;
    std::string key = std::string(question.compact ? "c" : "") + std::to_string(game.players) + "|" +
      (game.ai ? "1" : "0") + "|" + std::to_string(game.mapSize) + "|" + std::to_string(game.requested) + "|" +
      std::to_string(game.lagMs);
    for (const std::string& text : question.curves) {
      key += "|" + text;
    }
    return key;
  }
} // namespace

scfa::headless::SimSpeedWorker::SimSpeedWorker(
  SSimSpeedMakers makers
)
  : mMakers(std::move(makers))
{}

scfa::headless::SimSpeedWorker::~SimSpeedWorker()
{
  Stop();
}

void scfa::headless::SimSpeedWorker::Stop()
{
  {
    const std::lock_guard<std::mutex> lock(mLock);
    mStopping = true;
    mQueued.reset();
  }
  if (mThread.joinable()) {
    mThread.join();
  }
}

bool scfa::headless::SimSpeedWorker::Answering() const
{
  const std::lock_guard<std::mutex> lock(mLock);
  return mQueued.has_value() || !mRunningKey.empty();
}

bool scfa::headless::SimSpeedWorker::Working() const
{
  const std::lock_guard<std::mutex> lock(mLock);
  return mRunning;
}

std::optional<scfa::headless::SSimSpeedAnswer> scfa::headless::SimSpeedWorker::Ask(
  const SSimSpeedQuestion& question
)
{
  std::string key = Key(question);
  const std::lock_guard<std::mutex> lock(mLock);
  if (const auto found = mAnswers.find(key); found != mAnswers.end()) {
    if (found->second.finishing && !mRunning) {
      try {
        QueueLocked({std::move(key), question}); // another question came before it was finished
      } catch (const std::exception& e) {
        SSimSpeedAnswer answer = found->second;
        answer.refused = e.what();
        return answer;
      }
    }
    return found->second;
  }
  if (mRunningKey != key && (!mQueued || mQueued->key != key)) {
    QueueLocked({std::move(key), question});
  }
  return std::nullopt;
}

void scfa::headless::SimSpeedWorker::QueueLocked(
  SJob job
)
{
  if (mStopping) {
    return;
  }
  mQueued = std::move(job);
  if (mRunning) {
    return;
  }
  if (mThread.joinable()) {
    mThread.join(); // the last run has ended: mRunning is cleared only as it returns
  }
  try {
    if (mMakers.beforeStart) {
      mMakers.beforeStart();
    }
    mThread = std::thread([this] {
      Run();
    });
    mRunning = true; // the thread waits for mLock before it looks
  } catch (...) {
    mQueued.reset(); // the system gave no thread: the caller hears of it, and the next question tries again
    throw;
  }
}

void scfa::headless::SimSpeedWorker::Run()
{
  for (;;) {
    SJob job;
    {
      const std::lock_guard<std::mutex> lock(mLock);
      if (!mQueued || mStopping) {
        mRunning = false;
        return;
      }
      job = std::move(*mQueued);
      mQueued.reset();
      if (!mAnswers.contains(job.key)) {
        mRunningKey = job.key;
      }
    }
    Answer(job);
  }
}

void scfa::headless::SimSpeedWorker::Answer(
  const SJob& job
)
{
  std::vector<SProbeCurve> parsed(job.question.curves.size());
  SSimSpeedMakers::Curves curves(parsed.size(), nullptr);
  SSimSpeedAnswer answer;
  answer.known.assign(parsed.size(), false);
  for (std::size_t i = 0; i < parsed.size(); ++i) {
    if (!job.question.curves[i].empty() && PROBE_ParseCurve(job.question.curves[i], parsed[i])) {
      curves[i] = &parsed[i];
      answer.known[i] = true;
    }
  }
  bool made = false;
  {
    const std::lock_guard<std::mutex> lock(mLock);
    if (const auto found = mAnswers.find(job.key); found != mAnswers.end()) {
      answer = found->second;
      made = true;
    }
  }
  try {
    if (!made) {
      answer.prediction = mMakers.predict(job.question, curves);
      answer.finishing = answer.prediction.estimates;
      Keep(job.key, answer);
    }
    if (!answer.finishing) {
      return;
    }
    made = true;
    std::optional<SSimSpeedGamePrediction> exact = mMakers.finish(job.question, curves, answer.prediction, [this] {
      const std::lock_guard<std::mutex> lock(mLock);
      return mQueued.has_value() || mStopping;
    });
    if (!exact) {
      return;
    }
    answer.prediction = std::move(*exact);
  } catch (const std::exception& e) {
    mMakers.warn(std::string(made ? "the prediction keeps its estimates: " : "no prediction: ") + e.what());
    if (!made) {
      const std::lock_guard<std::mutex> lock(mLock);
      mRunningKey.clear();
      return;
    }
  }
  answer.finishing = false;
  Keep(job.key, std::move(answer));
}

void scfa::headless::SimSpeedWorker::Keep(
  const std::string& key,
  SSimSpeedAnswer answer
)
{
  const std::lock_guard<std::mutex> lock(mLock);
  if (mAnswers.size() >= kMostAnswers && !mAnswers.contains(key)) {
    mAnswers.clear();
  }
  mAnswers[key] = std::move(answer);
  mRunningKey.clear();
}
