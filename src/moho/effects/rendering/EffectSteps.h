// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace moho
{
  class Entity;
  class IEffect;
  class IEffectManager;
  class Sim;

  extern bool sim_EffectSteps;
  extern bool sim_EffectStepsAttached;
  extern bool sim_EffectStepsTarget;
  extern bool sim_EffectStepsOnWorkers;

  /**
   * Added in our engine implementation (`sim_EffectSteps`, 64-bit): the active effects of the sim's effect manager as
   * one dense array of 24-byte records, in the order of `mActiveEffects` (effects are only ever appended to that list
   * and unlinked from it, so appending here and leaving an empty slot on removal keeps the same order).
   *
   * A step in which an emitter or a beam would only age (no camera, not attached, not ending) is done on its record
   * alone: the record then holds the newer life count (emitter `mLife`) or lifetime (beam `BEAM_LIFETIME`), and the
   * 2.3 KB emitter, 0.8 KB beam and the list links behind them are not read at all. Every other step writes the record
   * back, runs the effect's own `OnTick` and reads the record again from the effect.
   *
   * Everything else that reads or writes an effect's parameters, attachment or life first calls `EFFECT_StepTouched`
   * (the `CEffectImpl` parameter and attachment functions, the emitter's curve functions and both serializers), which
   * writes the record back and marks it to be read again. Effects read and write only themselves in their `OnTick`
   * (the condition `sim_ParallelEffects` already relies on), so touches from inside the effect walk are ignored: the
   * walk reads the record again after the effect's `OnTick`.
   */
  class CEffectSteps
  {
  public:
    enum EKind : std::uint8_t
    {
      kUnread = 0, // read from the effect before its next step
      kOther = 1,  // always the effect's own OnTick
      kEmitter = 2,
      kBeam = 3,
      kEmitterAttached = 4, // sim_EffectStepsAttached: an emitter on an entity
      kBeamFollow = 5,      // sim_EffectStepsAttached: a new beam on an entity that updates beams
    };

    struct SStep
    {
      IEffect* mEffect = nullptr; // null: removed
      float mLifetime = 0.0f;     // emitter EFFECT_LIFETIME, beam BEAM_LIFETIME
      float mTickCount = 0.0f;    // emitter EFFECT_TICKCOUNT
      std::uint32_t mLife = 0u;   // emitter mLife
      EKind mKind = kUnread;
      std::uint8_t mOwned = 0u;        // mLife / mLifetime are newer than the effect's
      std::uint8_t mFlags = 0u;        // kEmitIfVisible, kPosSettled, kBeamAttached; of a kOther record: kWorkerClass
      std::uint8_t mFidelities = 0x7u; // the effect's mFidelities
      // sim_EffectStepsTarget: the entity an attached emitter or a following beam is on, so a record step reads no part
      // of the effect. No link: the address is looked up among the entities that are gone before it is used (IsGone).
      Entity* mTarget = nullptr;
    };
    static_assert(sizeof(SStep) == 32u || sizeof(void*) == 4u, "SStep is 32 bytes on 64-bit");

    static constexpr std::uint8_t kEmitIfVisible = 1u; // EFFECT_EMITIFVISIBLE > 0
    static constexpr std::uint8_t kPosSettled = 2u; // the every-third-step position refresh already gave mPos its value
    static constexpr std::uint8_t kBeamAttached = 4u; // beam mNewAttachment
    static constexpr std::uint8_t kWorkerClass = 8u;  // an emitter, a beam or a trail (EFFECT_TicksOnWorkers)

    /**
     * The table of `manager`, or null: only the sim's manager has one, and only while sim_EffectSteps is on.
     */
    [[nodiscard]] static CEffectSteps* Of(const IEffectManager* manager) noexcept;
    /**
     * The table of `manager`, made if it has none.
     */
    [[nodiscard]] static CEffectSteps& Make(const IEffectManager* manager);
    static void Drop(const IEffectManager* manager) noexcept;
    /**
     * An entity of `sim` is being destroyed: the records on it must not read it any more.
     */
    static void EntityGone(const Sim* sim, const Entity* entity);

    void Append(IEffect* effect);
    void Remove(IEffect* effect) noexcept;
    void Touch(const IEffect* effect) noexcept;
    void Clear() noexcept;
    /**
     * Writes every record back and marks it to be read again (before a save writes the effects).
     */
    void TouchAll() noexcept;

    /**
     * An entity is gone: from now on (in a walk) or from the next walk on, until the walk after that one.
     */
    void NoteGone(const Entity* entity);
    /**
     * Whether an entity at this address was destroyed since the records were read. A new entity at the same address
     * can be taken for the old one: its effect then takes a full step, which gives the same result.
     */
    [[nodiscard]] bool IsGone(const Entity* entity) const noexcept;
    /**
     * Before a walk: takes over the entities that are gone since the last one.
     */
    void BeginWalk();
    /**
     * Steps for one manager tick. `noCameras`: the sim has no sync cameras. `lifetimeOnly`: EFFECT_LifetimeOnly.
     * Returns whether the record's step is done; when false, the caller writes back (`TakeBack`).
     */
    [[nodiscard]] bool StepOnRecord(SStep& step, bool noCameras, bool lifetimeOnly, std::uint32_t curTick) noexcept;
    void TakeBack(SStep& step) noexcept;
    void Read(SStep& step, std::uint32_t curTick) noexcept;
    /**
     * Asks for what the step of the record at `index` will read: its entity, or its effect when that takes a full
     * step (not when `effectsElsewhere`: another thread takes it).
     */
    void LoadAhead(std::size_t index, bool effectsElsewhere) const noexcept;
    /**
     * EFFECT_TicksOnWorkers for the record's effect, which is read only when the record is not.
     */
    [[nodiscard]] static bool TicksOnWorkers(const SStep& step) noexcept;
    /**
     * Drops the empty slots when they are half of the table (between walks only): an empty slot costs the walk
     * next to nothing.
     */
    void Compact();

    [[nodiscard]] std::size_t Size() const noexcept
    {
      return mSteps.size();
    }
    [[nodiscard]] SStep& At(
      const std::size_t index
    ) noexcept
    {
      return mSteps[index];
    }
    static constexpr std::size_t kNoIndex = static_cast<std::size_t>(-1);
    /**
     * The effect's record, or kNoIndex.
     */
    [[nodiscard]] std::size_t IndexOf(const IEffect* effect) const noexcept;

    /**
     * True while the manager walks this table: touches are ignored then (see the class note).
     */
    bool mWalking = false;

  private:
    void ReadKind(SStep& step, std::uint32_t curTick) noexcept;
    /**
     * The entity a record step tests: the record's own, or the effect's when that one is gone or was not kept.
     */
    [[nodiscard]] Entity* StepTarget(const SStep& step) const noexcept;

    std::vector<SStep> mSteps;
    /**
     * An effect's record moves when Compact closes the gaps, so the effect keeps a slot that stays (mStepSlot).
     */
    static constexpr std::uint32_t kNoSlot = 0xFFFFFFFFu;
    std::vector<std::uint32_t> mSlots;   // the slot of each record, beside mSteps
    std::vector<std::uint32_t> mIndices; // the record of each slot; of a free one, the next free one
    std::uint32_t mFreeSlot = kNoSlot;   // the last one that became free
    std::size_t mEmpty = 0u;
    std::vector<const Entity*> mGoneNext;      // since the last walk began
    std::vector<const Entity*> mGone;          // between the last two walks and in this one, sorted by address
    std::array<std::uint64_t, 64> mGoneBits{}; // a bit for each of mGone, by a hash of the address
  };

  /**
   * The classes whose OnTick is known to write only the effect itself, the particle buffer and the destroyed list
   * (through DestroyEffect on itself).
   */
  [[nodiscard]] bool EFFECT_TicksOnWorkers(const IEffect& effect) noexcept;

  /**
   * Writes the effect's record back into it and marks it to be read again; nothing for an effect without one.
   */
  void EFFECT_StepTouched(const IEffect* effect) noexcept;
} // namespace moho
