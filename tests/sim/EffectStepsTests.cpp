// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation: the records of a manager's effects (CEffectSteps, sim_EffectSteps) stay in the
// order in which the effects came, and an effect finds its own, whatever was removed in between.

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <random>
#include <vector>

#include <gtest/gtest.h>

#include "moho/effects/rendering/CEffectImpl.h"
#include "moho/effects/rendering/EffectSteps.h"
#include "moho/effects/rendering/IEffect.h"

namespace
{
  using moho::CEffectSteps;
  using moho::IEffect;

  constexpr std::size_t kNone = CEffectSteps::kNoIndex;

  /**
   * The effects of the table in its order, without the empty records.
   */
  std::vector<const IEffect*> InOrder(
    CEffectSteps& steps
  )
  {
    std::vector<const IEffect*> effects;
    for (std::size_t i = 0; i < steps.Size(); ++i) {
      if (steps.At(i).mEffect != nullptr) {
        effects.push_back(steps.At(i).mEffect);
      }
    }
    return effects;
  }

  TEST(
    EffectSteps,
    EveryEffectFindsItsRecordWhateverWasRemoved
  )
  {
    std::mt19937 random(1);
    std::vector<std::unique_ptr<IEffect>> effects(300);
    for (auto& effect : effects) {
      effect = std::make_unique<IEffect>();
    }
    CEffectSteps steps;
    std::vector<const IEffect*> expected; // the plain list that the table stands for
    std::size_t longest = 0;
    for (int round = 0; round < 20'000; ++round) {
      IEffect* const effect = effects[random() % effects.size()].get();
      const auto place = std::find(expected.begin(), expected.end(), effect);
      // Two of three are in the table in the long run, then nearly none, so the gaps are closed often.
      if (random() % 3 < ((round / 2'000) % 2 == 0 ? 2u : 1u)) {
        if (place == expected.end()) {
          expected.push_back(effect);
        }
        steps.Append(effect); // a second time changes nothing
      } else {
        if (place != expected.end()) {
          expected.erase(place);
        }
        steps.Remove(effect); // one that is not there changes nothing
      }
      if (random() % 16 == 0) {
        steps.Compact();
      }
      longest = std::max(longest, steps.Size());
      if (round % 50 != 0) {
        continue;
      }
      ASSERT_EQ(InOrder(steps), expected) << "round " << round;
      for (const auto& each : effects) {
        const std::size_t index = steps.IndexOf(each.get());
        const bool there = std::find(expected.begin(), expected.end(), each.get()) != expected.end();
        ASSERT_EQ(index != kNone, there) << "round " << round;
        ASSERT_TRUE(!there || steps.At(index).mEffect == each.get()) << "round " << round;
      }
    }
    EXPECT_LT(longest, 2 * effects.size()) << "the gaps were never closed";
  }

  TEST(
    EffectSteps,
    ATouchIsForTheOwnRecordOnly
  )
  {
    IEffect first;
    IEffect second;
    CEffectSteps steps;
    steps.Append(&first);
    steps.Append(&second);
    steps.At(0).mKind = steps.At(1).mKind = CEffectSteps::kOther;
    steps.Touch(&second);
    EXPECT_EQ(steps.At(0).mKind, CEffectSteps::kOther);
    EXPECT_EQ(steps.At(1).mKind, CEffectSteps::kUnread);
  }

  TEST(
    EffectSteps,
    AnEffectOfATableThatIsGoneIsInNoOther
  )
  {
    IEffect old;
    IEffect other;
    CEffectSteps steps;
    EXPECT_EQ(steps.IndexOf(&old), kNone);
    EXPECT_EQ(steps.IndexOf(nullptr), kNone);
    steps.Append(&old);
    steps.Clear();
    EXPECT_EQ(steps.IndexOf(&old), kNone);
    steps.Append(&other); // where the record of the old one was
    EXPECT_EQ(steps.IndexOf(&old), kNone);
    steps.Remove(&old);
    EXPECT_EQ(steps.IndexOf(&other), 0u);
    steps.Append(&old);
    EXPECT_EQ(steps.IndexOf(&old), 1u);
  }

  /**
   * An address no entity is at: a step that reads it ends the test program.
   */
  moho::Entity* NoEntity(
    const std::uintptr_t place
  )
  {
    return reinterpret_cast<moho::Entity*>(0x1000u + place * 16u);
  }

  /**
   * The record of an emitter that is on the entity at `target` and does not end by itself; the effect's own link is
   * empty, as it is once the entity is gone.
   */
  CEffectSteps::SStep& OnEntity(
    CEffectSteps& steps,
    IEffect& effect,
    moho::Entity* const target
  )
  {
    steps.Append(&effect);
    CEffectSteps::SStep& step = steps.At(steps.IndexOf(&effect));
    step.mKind = CEffectSteps::kEmitterAttached;
    step.mLifetime = -1.0f;
    step.mTarget = target;
    return step;
  }

  TEST(
    EffectSteps,
    AnEntityGoneBetweenTwoWalksIsNotRead
  )
  {
    moho::CEffectImpl effect;
    CEffectSteps steps;
    CEffectSteps::SStep& step = OnEntity(steps, effect, NoEntity(1));
    steps.BeginWalk();
    constexpr std::uintptr_t kSpared = 259;
    for (std::uintptr_t i = 0; i < 500; ++i) {
      if (const std::uintptr_t place = (i * 37) % 500; place != kSpared) { // each once, in no order
        steps.NoteGone(NoEntity(place));
      }
    }
    EXPECT_FALSE(steps.IsGone(NoEntity(1))) << "known from the next walk on";
    steps.BeginWalk();
    for (std::uintptr_t place = 0; place < 1000; ++place) {
      EXPECT_EQ(steps.IsGone(NoEntity(place)), place < 500 && place != kSpared) << place;
    }
    EXPECT_FALSE(steps.StepOnRecord(step, true, true, 1u)) << "the effect's own step ends it";
    EXPECT_EQ(step.mLife, 0u);
  }

  TEST(
    EffectSteps,
    AnEntityGoneDuringAWalkIsNotRead
  )
  {
    moho::CEffectImpl effect;
    CEffectSteps steps;
    CEffectSteps::SStep& step = OnEntity(steps, effect, NoEntity(1));
    steps.BeginWalk();
    steps.mWalking = true;
    steps.NoteGone(NoEntity(2));
    steps.NoteGone(NoEntity(1)); // in the step of an effect before this one
    EXPECT_TRUE(steps.IsGone(NoEntity(1)));
    EXPECT_FALSE(steps.StepOnRecord(step, true, true, 1u));
    steps.mWalking = false;
    steps.BeginWalk(); // the same for a record that had its step before the entity went
    EXPECT_TRUE(steps.IsGone(NoEntity(1)));
    EXPECT_FALSE(steps.StepOnRecord(step, true, true, 2u));
  }

  TEST(
    EffectSteps,
    ANewEntityAtAFreedAddressIsReadAgainAfterOneWalk
  )
  {
    CEffectSteps steps;
    steps.NoteGone(NoEntity(1));
    steps.BeginWalk();
    EXPECT_TRUE(steps.IsGone(NoEntity(1))) << "for one walk its effects take their full steps";
    steps.BeginWalk();
    EXPECT_FALSE(steps.IsGone(NoEntity(1)));
  }

  /**
   * sim_EffectStepsOnWorkers: the sim thread hands an effect out without reading it, so its record has to say that its
   * class may tick on a worker.
   */
  TEST(
    EffectSteps,
    OnlyARecordOfAnEmitterABeamOrATrailGoesToAWorker
  )
  {
    moho::CEffectImpl effect; // of no class that may
    CEffectSteps::SStep step;
    step.mEffect = &effect;
    EXPECT_FALSE(CEffectSteps::TicksOnWorkers(step)) << "not read yet: the effect itself answers";

    CEffectSteps steps;
    steps.Append(&effect);
    steps.Read(steps.At(0u), 1u);
    EXPECT_EQ(steps.At(0u).mKind, CEffectSteps::kOther);
    EXPECT_FALSE(CEffectSteps::TicksOnWorkers(steps.At(0u)));

    step.mKind = CEffectSteps::kOther;
    step.mFlags = CEffectSteps::kWorkerClass;
    EXPECT_TRUE(CEffectSteps::TicksOnWorkers(step));
    for (const auto kind :
         {CEffectSteps::kEmitter, CEffectSteps::kBeam, CEffectSteps::kEmitterAttached, CEffectSteps::kBeamFollow}) {
      step.mKind = kind;
      step.mFlags = 0u;
      EXPECT_TRUE(CEffectSteps::TicksOnWorkers(step));
    }
  }
} // namespace
