// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstdint>
#include <functional>
#include <type_traits>

#include "scfa/core/containers/FastVector.h"
#include "scfa/core/containers/String.h"
#include "moho/audio/SAudioRequest.h"

namespace moho
{
  class CSndParams;
  class UserArmy;
  class VTransform;

  class IUserSoundManager
  {
  public:
    /**
     * Initializes one user-sound-manager base interface object.
     */
    IUserSoundManager();

    virtual void UpdateSoundRequests(const scfa::fastvector<SAudioRequest>& requests) = 0;

    virtual void Frame(float simDeltaSeconds, float frameSeconds) = 0;

    virtual void SetListenerArmy(UserArmy* listenerArmy) = 0;

    virtual void Play(const fa::string& bankName, const fa::string& cueName) = 0;

    virtual void Play2D(const CSndParams& params) = 0;

    virtual void SetListenerTransform(const VTransform& transform) = 0;

    virtual void StopAllSounds() = 0;

    virtual void SetVolume(scfa::StrArg category, float value) = 0;

    virtual float GetVolume(scfa::StrArg category) = 0;
  };

  /**
   * Returns the process-global user sound manager, creating/replacing it on first use.
   */
  [[nodiscard]] IUserSoundManager* USER_GetSound();

  /**
   * Added in our engine implementation (snd_CreateEarly): builds the user sound manager (USER_GetSound's) on a helper
   * thread, so the audio engine comes up while the main thread goes on to create the window and the graphics device.
   */
  void USER_StartSoundEarly();

  /**
   * Waits for the build USER_StartSoundEarly started, if any.
   */
  void USER_FinishSoundEarly();

  /**
   * Whether the build USER_StartSoundEarly started may still be making audio engines.
   */
  [[nodiscard]] bool USER_SoundBuildPending();

  /**
   * Runs `work` with the user sound manager: on the thread building it while that build runs (after the build, in the
   * order given), here otherwise. For work whose caller needs nothing back, such as AudioSetLanguage.
   */
  void USER_WithSound(std::function<void(IUserSoundManager*)> work);

  /**
   * After a change of the mounted files while the game runs: opens the sound and voice banks that came with them.
   */
  void USER_OpenNewSoundBanks();

  static_assert(std::is_polymorphic<IUserSoundManager>::value, "IUserSoundManager must remain polymorphic");
} // namespace moho
