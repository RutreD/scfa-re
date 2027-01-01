// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

#include "scfa/core/containers/FastVector.h"
#include "moho/audio/ISoundManager.h"

namespace scfa
{
  class ReadArchive;
  class RRef;
  class SerConstructResult;
  class SerSaveConstructArgsResult;
  class WriteArchive;
} // namespace scfa

namespace moho
{
  class Sim;

  /**
   * Added in our engine implementation (dedicated-server plan WPL.4, WPL.5): whether the
   * client's sound configuration names at least one engine and sound is not switched off
   * -- the test Sim::Sim makes before creating its sound manager.
   * moho/audio/AudioEngine.cpp (client) sets it during static initialisation; defined in
   * moho/sim/Sim.cpp. Null in programs without the client's audio: no sound manager.
   */
  using SoundEnabledHook = bool (*)();
  extern SoundEnabledHook sSoundEnabled;
  /**
   * Added in our engine implementation, server mode: a game server's sim makes its sound manager without audio of
   * its own, as its requests are what the players' clients play (remote/wire/DecalSoundLanes.h). The sim plays the
   * same either way: lockstep players with and without sound stay in sync. Defined in moho/sim/Sim.cpp; set by the
   * server program.
   */
  extern bool sSimSoundsForClients;

  /**
   * Whether a sim of this program has a sound manager: only then does what it plays reach a view.
   */
  [[nodiscard]] inline bool SimHasSounds()
  {
    return sSimSoundsForClients || (sSoundEnabled != nullptr && sSoundEnabled());
  }

  class CSimSoundManager : public ISoundManager
  {
  public:
    /**
     * Saves this object's members.
     */
    void MemberSerialize(scfa::WriteArchive* archive) const;

    /**
     * Loads this object's members.
     */
    void MemberDeserialize(scfa::ReadArchive* archive);

    /**
     * Initializes one `CSimSoundManager` runtime object with owner-sim pointer,
     * inline request-vector lanes, and self-linked active-loop sentinel.
     */
    explicit CSimSoundManager(Sim* ownerSim);

    /**
     * Queues opcode-0 (one-shot) audio request using entity position/layer.
     */
    void AddEntitySound(Entity* entity, CSndParams* params) override;

    /**
     * Copies pending requests into caller storage, then resets local queue back to inline storage. The destination is
     * the sync packet's own eight-slot inline lane (`SSyncData::mAudioRequests`).
     */
    void DrainRequests(scfa::fastvector_n<SAudioRequest, 8>& outRequests) override;

    /**
     * Queues opcode-1 loop-start request and links handle into active list.
     */
    TDatListItem<HSound, void>* AddLoop(HSound* sound) override;

    /**
     * If handle is currently tracked, queues opcode-2 loop-stop request and
     * unlinks the handle from active list.
     */
    TDatListItem<HSound, void>* StopLoop(HSound* sound) override;

    /**
     * void
     *
     * Iterates active loop list and dispatches virtual slot 3 for each entry.
     */
    void Shutdown() override;

    /**
     * Reads the owning `Sim` and builds a new `CSimSoundManager` for an archive load and hands it back unowned; its
     * members are loaded over it afterwards. Inlined into `SerConstructHelper<CSimSoundManager>::Construct`.
     */
    static void MemberConstruct(
      scfa::ReadArchive& archive,
      int version,
      const scfa::RRef& ownerRef,
      scfa::SerConstructResult& result
    );

    /**
     * Saves `mOwnerSim` unowned for `MemberConstruct` to read back. Inlined
     * into `SerSaveConstructHelper<CSimSoundManager>::SaveConstructArgs`.
     */
    void MemberSaveConstructArgs(
      scfa::WriteArchive& archive,
      int version,
      const scfa::RRef& ownerRef,
      scfa::SerSaveConstructArgsResult& result
    );

    /**
     * Unlinks the active-loop ring.
     */
    ~CSimSoundManager() override;

    Sim* mOwnerSim;
    scfa::fastvector_n<SAudioRequest, 64> mRequests;
    TDatList<HSound, void> mActiveLoops;
  };
} // namespace moho
