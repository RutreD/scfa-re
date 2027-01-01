// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation (dedicated-server plan WPL.4, WPR.11): resolving
// sound parameters and variables against the client's audio engines (banks, cues,
// global variables) and a sound handle's loop-cue state, moved unchanged out of
// CSndParams.cpp, CSndVar.cpp and HSound.cpp: only the client's sound manager plays
// sounds. The simulation keeps the parameters, variables and handles themselves.
#include "moho/audio/CSndParams.h"
#include "moho/audio/CSndVar.h"
#include "moho/audio/HSound.h"

#include <cstdint>
#include <memory>
#include <string>

#include "scfa/core/utils/Global.h"
#include "scfa/core/utils/Logging.h"
#include "moho/audio/AudioEngine.h"

/**
 * Added in our engine implementation: helpers shared with the file these
 * functions came from.
 */
namespace
{
  constexpr std::uint32_t kResolvePolicyMissingBank = 4u;
  constexpr std::uint32_t kResolvePolicyMissingCue = 3u;
  constexpr std::uint32_t kResolvePolicyMissingEngine = 2u;
  constexpr std::uint32_t kResolvePolicyResolved = 1u;
  constexpr std::uint32_t kResolvePolicyUnresolved = 0u;
  constexpr const char* kSndParamsSourcePath = __FILE__;
  constexpr int kSndParamsUnreachableLine = 387;
  /*
   * Promotes one weak `AudioEngine` handle to a shared handle when the engine
   * is still alive.
   *
   * Callers call `mEngine.lock()`.
   */
} // namespace

namespace moho
{
  /**
   * Returns a resolved engine handle according to cached resolve state and
   * current sound-configuration availability.
   */
  std::shared_ptr<AudioEngine>* CSndParams::GetEngine(
    std::shared_ptr<AudioEngine>* const outEngine
  ) const
  {
    if (outEngine == nullptr) {
      return outEngine;
    }

    const SoundConfiguration* const configuration = sSoundConfiguration.get();
    if (configuration == nullptr || configuration->mEngines.empty() || configuration->mNoSound != 0u) {
      *outEngine = {};
      return outEngine;
    }

    std::shared_ptr<AudioEngine> resolvedEngine = mEngine.lock();
    switch (mResolvePolicy) {
    case kResolvePolicyUnresolved:
      *outEngine = DoResolve();
      break;

    case kResolvePolicyResolved:
      if (resolvedEngine.get() != nullptr) {
        *outEngine = resolvedEngine;
      } else {
        *outEngine = DoResolve();
      }
      break;

    case kResolvePolicyMissingEngine:
      *outEngine = {};
      break;

    case kResolvePolicyMissingCue:
    case kResolvePolicyMissingBank:
      if (resolvedEngine.get() != nullptr) {
        *outEngine = {};
      } else {
        *outEngine = DoResolve();
      }
      break;

    default:
      scfa::HandleAssertFailure(
        "invariant broken: Reached the supposably unreachable.", kSndParamsUnreachableLine, kSndParamsSourcePath
      );
      *outEngine = {};
      break;
    }

    return outEngine;
  }

  /**
   * Resolves one engine/bank/cue tuple and caches ids/resolve policy for
   * subsequent cue playback requests.
   */
  std::shared_ptr<AudioEngine> CSndParams::DoResolve() const
  {
    std::shared_ptr<AudioEngine> resolvedEngine = mEngine.lock();
    if (resolvedEngine.get() == nullptr) {
      resolvedEngine = SND_FindEngine(mBank.c_str());
      mEngine = resolvedEngine;

      if (resolvedEngine.get() == nullptr) {
        scfa::Warnf("Failed to resolve bank '%s' to audio engine", mBank.c_str());
        mResolvePolicy = kResolvePolicyMissingEngine;
        return {};
      }
    }

    if (!resolvedEngine->GetBankIndex(mBank.c_str(), &mBankId)) {
      scfa::Warnf("Failed to resolve bank '%s'", mBank.c_str());
      mResolvePolicy = kResolvePolicyMissingBank;
      return {};
    }

    if (!resolvedEngine->GetCueIndex(mCue.c_str(), mBankId, &mCueId)) {
      scfa::Warnf("Failed to resolve cue '%s' in bank '%s'", mCue.c_str(), mBank.c_str());
      mResolvePolicy = kResolvePolicyMissingCue;
      return {};
    }

    if (mLodCutoff != nullptr && mLodCutoff->mResolved == 0u) {
      (void)mLodCutoff->DoResolve();
    }

    if (mRpcLoopVariable != nullptr && mRpcLoopVariable->mResolved == 0u) {
      (void)mRpcLoopVariable->DoResolve();
    }

    mResolvePolicy = kResolvePolicyResolved;
    return resolvedEngine;
  }

} // namespace moho

namespace moho
{
  /**
   * Resolves one global XACT variable index by name and caches the result.
   */
  bool CSndVar::DoResolve() const
  {
    mResolved = 1u;
    if (SND_GetGlobalVarIndex(mName.c_str(), &mState)) {
      return true;
    }

    const SoundConfiguration* const configuration = sSoundConfiguration.get();
    if (configuration != nullptr && !configuration->mEngines.empty() && configuration->mNoSound == 0u) {
      scfa::Warnf("SND: Variable %s was not found", mName.c_str());
    }

    return false;
  }

} // namespace moho

namespace moho
{
  /**
   * Resolves loop-engine state and signals completion when the cue has stopped
   * or no longer has a valid engine/cue context.
   */
  bool HSound::UpdateLoopCompletionState(
    const std::shared_ptr<AudioEngine>& engine
  )
  {
    if (mTriggered) {
      return false;
    }

    bool shouldSignal = true;
    if (mLoopCue != nullptr && engine.get() != nullptr) {
      shouldSignal = engine->IsStopped(mLoopCue);
    }

    if (!shouldSignal) {
      return false;
    }

    EventSetSignaled(true);
    return true;
  }
} // namespace moho
