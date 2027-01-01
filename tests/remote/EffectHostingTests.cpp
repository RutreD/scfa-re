// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Plan WP9.3 (hosting): the sim's effect classes run in a manager with no sim (moho/effects/rendering/
// CHostedEffectManager.h) over a host and follow targets (EffectHost.h), and the server-mode client's follow target
// (remote/client/EffectHosting.h). No window, no GPU: emitters without textures, beams without a camera.

#include <chrono>
#include <cmath>
#include <cstdint>
#include <initializer_list>
#include <limits>
#include <memory>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

#include "moho/animation/CAniPose.h"
#include "moho/animation/CAniSkel.h"
#include "moho/effects/rendering/CEffectImpl.h"
#include "moho/effects/rendering/CEfxBeam.h"
#include "moho/effects/rendering/CHostedEffectManager.h"
#include "moho/misc/StartupHelpers.h"
#include "moho/effects/rendering/EffectHost.h"
#include "moho/effects/rendering/EffectOps.h"
#include "moho/effects/rendering/EffectTickObserver.h"
#include "moho/effects/rendering/SEfxCurve.h"
#include "moho/particles/SParticleBuffer.h"
#include "moho/render/CDecalTypes.h"
#include "moho/render/EBeamParam.h"
#include "moho/render/EEmitterCurve.h"
#include "moho/render/EEmitterParam.h"
#include "moho/resource/RResId.h"
#include "moho/resource/blueprints/RBeamBlueprint.h"
#include "moho/resource/blueprints/RUnitBlueprint.h"
#include "moho/sim/RRuleGameRules.h"
#include "moho/sim/SimDriver.h"
#include "moho/sim/SimWorkerPool.h"
#include "moho/unit/core/Unit.h"
#include "remote/client/EffectHosting.h"
#include "remote/client/ServerViewClient.h"
#include "remote/client/SyncRebuilder.h"
#include "remote/wire/EffectLane.h"
#include "server/EffectOpEncoder.h"
#include "server/EffectOpRecorder.h"

namespace
{
  using moho::VTransform;

  /**
   * A host with no camera, no focus army and no map: what the effect classes read, under the test's control.
   */
  class CFakeHost final : public moho::IEffectHost
  {
  public:
    moho::SParticleBuffer* ParticleBuffer() override
    {
      if (!buffer) {
        buffer.reset(new moho::SParticleBuffer());
      }
      return buffer.get();
    }
    std::uint32_t CurTick() const override
    {
      return tick;
    }
    const fa::vector<moho::GeomCamera3>& Cameras() const override
    {
      return cameras;
    }
    bool HasFocusArmy() const override
    {
      return false;
    }
    bool FocusArmyDetects(
      const moho::math::Vector3f&
    ) const override
    {
      return true;
    }
    float WaterElevationAt(
      float,
      float
    ) const override
    {
      return -10000.0f;
    }
    float TerrainElevationAt(
      float,
      float
    ) const override
    {
      return 0.0f;
    }

    std::shared_ptr<moho::SParticleBuffer> buffer;
    fa::vector<moho::GeomCamera3> cameras;
    std::uint32_t tick = 1;
  };

  /**
   * An entity at a fixed place, whose death the test decides.
   */
  class CFakeTarget final : public moho::IEffectFollowTarget
  {
  public:
    explicit CFakeTarget(
      const float x,
      const float y,
      const float z
    )
    {
      current.pos_ = moho::math::Vector3f(x, y, z);
      pending = current;
    }
    bool Dying() const override
    {
      return dying;
    }
    const VTransform& Current() const override
    {
      return current;
    }
    const VTransform& Pending() const override
    {
      return pending;
    }
    float PendingVelocityScale() const override
    {
      return 1.0f;
    }
    const VTransform& History(
      int
    ) const override
    {
      return current;
    }
    VTransform BoneLocal(
      int
    ) const override
    {
      return VTransform{};
    }
    VTransform BoneWorld(
      int
    ) const override
    {
      return current;
    }
    bool UpdatesBeams() const override
    {
      return true;
    }
    void ResetHistory() const override
    {
      ++resets;
    }

    VTransform current;
    VTransform pending;
    bool dying = false;
    mutable int resets = 0;
  };

  /**
   * An emitter without a blueprint made to emit `rate` particles a tick, for ever.
   */
  void MakeEmit(
    moho::IEffect& effect,
    const float rate
  )
  {
    effect.SetFloatParam(moho::EFFECT_LIFETIME, -1.0f);
    effect.SetFloatParam(moho::EFFECT_REPEATTIME, 100.0f);
    effect.SetFloatParam(moho::EFFECT_FRAMECOUNT, 1.0f);
    effect.SetFloatParam(moho::EFFECT_TEXTURE_STRIPCOUNT, 1.0f);
    moho::SEfxCurve curve;
    curve.mBoundsMin = moho::math::Vector2f(0.0f, 0.0f);
    curve.mBoundsMax = moho::math::Vector2f(100.0f, rate);
    curve.mKeys.push_back(moho::math::Vector3f(0.0f, rate, 0.0f));
    effect.SetCurveParam(moho::EMITTER_EMITRATE_CURVE, &curve);
  }
} // namespace

TEST(
  EffectHosting,
  AnEmitterOnAnEntityEmitsIntoTheHostsBufferWhereTheEntityIs
)
{
  CFakeHost host;
  moho::CHostedEffectManager manager(host);
  auto target = std::make_shared<CFakeTarget>(10.0f, 5.0f, 20.0f);

  moho::IEffect* const effect = manager.HostEmitterOnEntity(target, nullptr, 0);
  ASSERT_NE(effect, nullptr);
  EXPECT_EQ(manager.Follows(*effect, false), target.get());
  EXPECT_EQ(manager.Follows(*effect, true), nullptr);
  EXPECT_EQ(target->resets, 1) << "an attach starts the entity's history again, as Entity::InitPositionHistory";
  EXPECT_EQ(effect->GetManager(), &manager);
  MakeEmit(*effect, 3.0f);

  manager.Tick();
  ASSERT_TRUE(host.buffer);
  ASSERT_EQ(host.buffer->mParticles.size(), 3u);
  for (const moho::SWorldParticle& particle : host.buffer->mParticles) {
    EXPECT_FLOAT_EQ(particle.mPos.x, 10.0f);
    EXPECT_FLOAT_EQ(particle.mPos.y, 5.0f);
    EXPECT_FLOAT_EQ(particle.mPos.z, 20.0f);
  }
  EXPECT_EQ(manager.ActiveCount(), 1u);
}

TEST(
  EffectHosting,
  AnEmitterEndsWithItsEntityAndThePurgeReportsIt
)
{
  CFakeHost host;
  moho::CHostedEffectManager manager(host);
  std::vector<const moho::IEffect*> ended;
  manager.SetEndedHandler([&ended](const moho::IEffect& effect) {
    ended.push_back(&effect);
  });
  auto target = std::make_shared<CFakeTarget>(1.0f, 2.0f, 3.0f);
  moho::IEffect* const effect = manager.HostAttachedEmitter(target, 4, nullptr, 0);
  ASSERT_NE(effect, nullptr);
  EXPECT_EQ(static_cast<moho::CEffectImpl*>(effect)->mEntityInfo.mParentBoneIndex, 4);
  MakeEmit(*effect, 1.0f);

  manager.Tick();
  manager.PurgeDestroyedEffects();
  EXPECT_TRUE(ended.empty());

  target->dying = true; // as `DestroyQueuedFlag`: `ProcessLifetime` destroys the effect
  manager.Tick();
  EXPECT_TRUE(ended.empty()) << "nothing is deleted before the purge";
  manager.PurgeDestroyedEffects();
  ASSERT_EQ(ended.size(), 1u);
  EXPECT_EQ(ended[0], effect);
  EXPECT_EQ(manager.ActiveCount(), 0u);
  EXPECT_EQ(manager.FollowingCount(), 0u);
}

/**
 * FAF's sim Lua holds effects in weak tables: one that ends at another tick on Low than on High is a desync.
 */
TEST(
  EffectHosting,
  AnEffectTheGraphicsLevelLeavesOutEndsWhenItEndsAtEveryLevel
)
{
  moho::RBeamBlueprint blueprint;
  EXPECT_EQ(moho::EFFECT_Fidelities(&blueprint), 0x7u);
  EXPECT_EQ(moho::EFFECT_Fidelities(nullptr), 0x7u);
  blueprint.LowFidelity = 0u; // as cybran_gate_02_emit.bp
  const std::uint8_t notOnLow = moho::EFFECT_Fidelities(&blueprint);
  EXPECT_EQ(notOnLow, 0x6u);

  struct SLife
  {
    int ticks = 0;
    std::size_t particles = 0u;
  };
  // At `first` up to tick `switchAt`, then at `then`: as a player who changes the level during a game.
  const auto live = [notOnLow](const std::int32_t first, const int switchAt, const std::int32_t then) {
    const std::int32_t before = moho::graphics_Fidelity;
    CFakeHost host;
    moho::CHostedEffectManager manager(host);
    moho::IEffect* const effect = manager.HostEmitterAt(moho::math::Vector3<float>(1.0f, 2.0f, 3.0f), nullptr, 0);
    static_cast<moho::CEffectImpl*>(effect)->mFidelities = notOnLow;
    MakeEmit(*effect, 1.0f);
    effect->SetFloatParam(moho::EFFECT_LIFETIME, 40.0f);
    SLife life;
    for (; manager.ActiveCount() != 0u && life.ticks < 100; ++life.ticks) {
      moho::graphics_Fidelity = life.ticks < switchAt ? first : then;
      manager.Tick();
      manager.PurgeDestroyedEffects();
    }
    life.particles = host.buffer ? host.buffer->mParticles.size() : 0u;
    moho::graphics_Fidelity = before;
    return life;
  };

  const SLife high = live(2, 0, 2);
  const SLife low = live(0, 0, 0);
  const SLife raised = live(0, 30, 2); // past the 24 ticks a seen emitter catches up on
  const SLife lowered = live(2, 30, 0);
  EXPECT_LT(high.ticks, 100);
  EXPECT_EQ(low.ticks, high.ticks);
  EXPECT_EQ(raised.ticks, high.ticks);
  EXPECT_EQ(lowered.ticks, high.ticks);
  EXPECT_GT(high.particles, 0u);
  EXPECT_EQ(low.particles, 0u);
  EXPECT_GT(raised.particles, 0u);
}

TEST(
  EffectHosting,
  AnEmitterPlacedAtAnEntityStaysWhereItWasMade
)
{
  CFakeHost host;
  moho::CHostedEffectManager manager(host);
  CFakeTarget target(7.0f, 8.0f, 9.0f);
  moho::IEffect* const effect = manager.HostEmitterAtEntity(target, nullptr, 0);
  ASSERT_NE(effect, nullptr);
  const auto& impl = static_cast<const moho::CEffectImpl&>(*effect);
  EXPECT_FLOAT_EQ(impl.mParams.start_[0], 7.0f);
  EXPECT_FLOAT_EQ(impl.mParams.start_[1], 8.0f);
  EXPECT_FLOAT_EQ(impl.mParams.start_[2], 9.0f);
  EXPECT_EQ(manager.Follows(*effect, false), nullptr);
  EXPECT_EQ(manager.FollowingCount(), 0u);
  EXPECT_EQ(impl.mNewAttachment, 0u);

  target.dying = true; // it doesn't follow, so it doesn't end with the entity
  MakeEmit(*effect, 2.0f);
  manager.Tick();
  EXPECT_EQ(manager.ActiveCount(), 1u);
  ASSERT_TRUE(host.buffer);
  EXPECT_EQ(host.buffer->mParticles.size(), 2u);
  EXPECT_FLOAT_EQ(host.buffer->mParticles[0].mPos.x, 7.0f);
}

TEST(
  EffectHosting,
  ABeamBetweenTwoEntitiesFollowsBothEnds
)
{
  CFakeHost host;
  moho::CHostedEffectManager manager(host);
  auto source = std::make_shared<CFakeTarget>(1.0f, 0.0f, 1.0f);
  auto end = std::make_shared<CFakeTarget>(9.0f, 0.0f, 9.0f);
  moho::RBeamBlueprint blueprint;
  moho::IEffect* const effect = manager.HostAttachedBeamBetween(source, 0, end, -3, &blueprint, 0);
  ASSERT_NE(effect, nullptr);
  const auto& beam = static_cast<const moho::CEfxBeam&>(*effect);
  EXPECT_EQ(manager.Follows(*effect, false), source.get());
  EXPECT_EQ(manager.Follows(*effect, true), end.get());
  EXPECT_EQ(beam.mEnd.mParentBoneIndex, 0) << "a negative end bone is clamped, as AttachEntityToEntity";

  manager.Tick(); // no camera: refreshed (`Update`), not drawn
  EXPECT_TRUE(beam.mBeam.mFromStart);
  EXPECT_FLOAT_EQ(beam.mBeam.mCurStart.pos_.x, 1.0f);
  EXPECT_FLOAT_EQ(beam.mBeam.mCurEnd.pos_.x, 9.0f);
  EXPECT_TRUE(!host.buffer || host.buffer->mBeams.empty());

  end->current.pos_ = moho::math::Vector3f(5.0f, 0.0f, 5.0f);
  manager.Tick();
  EXPECT_FLOAT_EQ(beam.mBeam.mCurEnd.pos_.x, 5.0f);

  source->dying = true;
  manager.Tick();
  manager.PurgeDestroyedEffects();
  EXPECT_EQ(manager.ActiveCount(), 0u);
}

TEST(
  EffectHosting,
  TheClientsTargetKeepsTheSimsHistoryAndTransforms
)
{
  using scfa::remote::client::CClientFollowTarget;
  CClientFollowTarget target;
  CClientFollowTarget::SState state;
  state.current.pos_ = moho::math::Vector3f(1.0f, 0.0f, 0.0f);
  state.pending.pos_ = moho::math::Vector3f(2.0f, 0.0f, 0.0f);
  target.Update(state);
  EXPECT_FLOAT_EQ(target.Current().pos_.x, 1.0f);
  EXPECT_FLOAT_EQ(target.Pending().pos_.x, 2.0f);
  EXPECT_FLOAT_EQ(target.History(0).pos_.x, 1.0f);

  // It moved: as `Entity::AdvanceCoords`, the ring takes the old position and then the new one.
  state.current.pos_ = moho::math::Vector3f(2.0f, 0.0f, 0.0f);
  state.pending.pos_ = moho::math::Vector3f(3.0f, 0.0f, 0.0f);
  target.Update(state);
  EXPECT_FLOAT_EQ(target.History(0).pos_.x, 2.0f);
  EXPECT_FLOAT_EQ(target.History(1).pos_.x, 1.0f);

  // Still: the ring doesn't move.
  target.Update(state);
  EXPECT_FLOAT_EQ(target.History(0).pos_.x, 2.0f);
  EXPECT_FLOAT_EQ(target.History(1).pos_.x, 1.0f);

  // `Entity::InitPositionHistory`: every sample the default transform.
  target.ResetHistory();
  EXPECT_FLOAT_EQ(target.History(0).pos_.x, 0.0f);
  EXPECT_FLOAT_EQ(target.History(3).pos_.x, 0.0f);

  // No mesh and no blueprint: a bone is the entity itself (`Entity::GetBoneWorldTransform`).
  const VTransform bone = target.BoneWorld(2);
  EXPECT_NEAR(bone.pos_.x, 2.0f, 1e-6f);
  EXPECT_NEAR(bone.pos_.y, 0.0f, 1e-6f);
  const VTransform root = target.BoneWorld(-1);
  EXPECT_FLOAT_EQ(root.pos_.x, 2.0f);
  EXPECT_TRUE(target.UpdatesBeams()) << "with no prop blueprint a beam on it keeps updating";

  EXPECT_FALSE(target.Dying());
  target.MarkGone();
  EXPECT_TRUE(target.Dying());
  EXPECT_FLOAT_EQ(target.Current().pos_.x, 2.0f) << "a gone entity keeps its last state";
}

TEST(
  EffectHosting,
  AUnitsRootBoneIsHalfItsHeightOnThePendingTransform
)
{
  using scfa::remote::client::CClientFollowTarget;
  CClientFollowTarget target;
  CClientFollowTarget::SState state;
  state.isUnit = true;
  state.current.pos_ = moho::math::Vector3f(4.0f, 1.0f, 4.0f);
  state.pending.pos_ = moho::math::Vector3f(5.0f, 1.0f, 4.0f);
  target.Update(state);
  // `Unit::GetBoneWorldTransform` without a pose: the anchor on the pending transform; no blueprint, no lift.
  const VTransform root = target.BoneWorld(-1);
  EXPECT_NEAR(root.pos_.x, 5.0f, 1e-6f);
  EXPECT_NEAR(root.pos_.y, 1.0f, 1e-6f);
  // `Unit::GetBoneLocalTransform` without a pose: identity.
  const VTransform local = target.BoneLocal(3);
  EXPECT_FLOAT_EQ(local.pos_.x, 0.0f);
  EXPECT_FLOAT_EQ(local.orient_.w, 1.0f);
}

/**
 * An own unit the screen draws ahead of the data: its effects follow where it is drawn, its bones included, not the
 * data's place the pose was posed at, which stands the lead behind.
 */
TEST(
  EffectHosting,
  ALedUnitsEffectsFollowWhereItIsDrawn
)
{
  using scfa::remote::client::CClientFollowTarget;
  auto pose = std::make_shared<moho::CAniPose>(moho::CAniSkel::GetDefaultSkeleton(), 1.0f);
  VTransform data{};
  data.pos_ = moho::math::Vector3f(10.0f, 1.0f, 4.0f);
  pose->SetWorldTransform(data);
  CClientFollowTarget::SState state;
  state.isUnit = true;
  state.current = data;
  state.pending = data;
  state.pose = pose;
  CClientFollowTarget target;
  target.Update(state);
  EXPECT_NEAR(target.BoneWorld(0).pos_.x, 10.0f, 1e-5f); // not led: the pose's bone, where the data has it

  state.led = true;
  state.current.pos_ = moho::math::Vector3f(13.0f, 1.0f, 4.0f);
  state.pending.pos_ = moho::math::Vector3f(14.0f, 1.0f, 4.0f);
  target.Update(state);
  EXPECT_NEAR(target.Current().pos_.x, 13.0f, 1e-6f);
  EXPECT_NEAR(target.Pending().pos_.x, 14.0f, 1e-6f);
  const VTransform bone = target.BoneWorld(0);
  EXPECT_NEAR(bone.pos_.x, 14.0f, 1e-5f);
  EXPECT_NEAR(bone.pos_.z, 4.0f, 1e-5f);
}

namespace
{
  /**
   * Plan WPR.10: what the tick observer is told, effect by effect.
   */
  class CRecordingObserver final : public moho::IEffectTickObserver
  {
  public:
    void OnEffectTicked(
      const moho::IEffect& effect,
      const moho::SEffectTick& tick
    ) override
    {
      ticks.push_back({&effect, tick});
    }
    void OnEffectEnding(
      const moho::IEffect& effect,
      const moho::EEffectEnd why
    ) override
    {
      endings.push_back({&effect, why});
    }
    void OnEffectDestroyed(
      const moho::IEffect& effect
    ) override
    {
      destroyed.push_back(&effect);
    }

    std::vector<std::pair<const moho::IEffect*, moho::SEffectTick>> ticks;
    std::vector<std::pair<const moho::IEffect*, moho::EEffectEnd>> endings;
    std::vector<const moho::IEffect*> destroyed;
  };

  /**
   * Sets the observer for one test, and always takes it away again.
   */
  struct SObserving
  {
    explicit SObserving(
      moho::IEffectTickObserver& observer
    )
    {
      moho::gEffectTickObserver = &observer;
    }
    ~SObserving()
    {
      moho::gEffectTickObserver = nullptr;
    }
  };

  std::uint32_t sOpsSeen = 0;
  void CountOps(
    moho::EEffectOp,
    const moho::SEffectOpArgs&
  )
  {
    ++sOpsSeen;
  }
} // namespace

TEST(
  EffectHosting,
  TheTickObserverIsToldEachTicksParticlesThePlaceAndTheEnd
)
{
  CFakeHost host;
  moho::CHostedEffectManager manager(host);
  auto target = std::make_shared<CFakeTarget>(3.0f, 4.0f, 5.0f);
  moho::IEffect* const effect = manager.HostEmitterOnEntity(target, nullptr, 0);
  ASSERT_NE(effect, nullptr);
  MakeEmit(*effect, 3.0f);

  CRecordingObserver observer;
  {
    const SObserving observing(observer);
    manager.Tick();
    ASSERT_EQ(observer.ticks.size(), 1u);
    EXPECT_EQ(observer.ticks[0].first, effect);
    EXPECT_EQ(observer.ticks[0].second.particles, 3u) << "what this tick put in the host's buffer";
    EXPECT_EQ(observer.ticks[0].second.trails, 0u);
    EXPECT_FALSE(observer.ticks[0].second.hidden);
    ASSERT_TRUE(observer.ticks[0].second.positioned);
    EXPECT_FLOAT_EQ(observer.ticks[0].second.position[0], 3.0f);
    EXPECT_FLOAT_EQ(observer.ticks[0].second.position[2], 5.0f);
    ASSERT_TRUE(host.buffer);
    EXPECT_EQ(host.buffer->mParticles.size(), 3u);

    target->dying = true;
    manager.Tick();
    ASSERT_EQ(observer.endings.size(), 1u);
    EXPECT_EQ(observer.endings[0].second, moho::EEffectEnd::EntityGone);
    ASSERT_EQ(observer.destroyed.size(), 1u) << "DestroyEffect tells it, once";
    EXPECT_EQ(observer.destroyed[0], effect);
    ASSERT_EQ(observer.ticks.size(), 2u);
    EXPECT_EQ(observer.ticks[1].second.particles, 0u);
    manager.PurgeDestroyedEffects();
  }

  // Without an observer the same tick reports nothing and emits the same.
  auto again = std::make_shared<CFakeTarget>(0.0f, 0.0f, 0.0f);
  moho::IEffect* const quiet = manager.HostEmitterOnEntity(again, nullptr, 0);
  ASSERT_NE(quiet, nullptr);
  MakeEmit(*quiet, 2.0f);
  host.buffer.reset();
  manager.Tick();
  EXPECT_EQ(observer.ticks.size(), 2u);
  ASSERT_TRUE(host.buffer);
  EXPECT_EQ(host.buffer->mParticles.size(), 2u);
}

TEST(
  EffectHosting,
  AnEmitterNoCameraSeesIsReportedHidden
)
{
  CFakeHost host; // no camera
  moho::CHostedEffectManager manager(host);
  moho::IEffect* const effect = manager.HostEmitterAt(moho::math::Vector3<float>(1.0f, 2.0f, 3.0f), nullptr, 0);
  ASSERT_NE(effect, nullptr);
  MakeEmit(*effect, 1.0f);
  effect->SetFloatParam(moho::EFFECT_EMITIFVISIBLE, 1.0f);
  CRecordingObserver observer;
  const SObserving observing(observer);
  manager.Tick();
  ASSERT_EQ(observer.ticks.size(), 1u);
  EXPECT_TRUE(observer.ticks[0].second.hidden);
  EXPECT_EQ(observer.ticks[0].second.particles, 0u);
}

TEST(
  EffectHosting,
  AHostedManagersDestroysAreNotTheSimsOps
)
{
  // The sim's op hook records the sim's effect ops for the server; a client's hosted manager destroys its own effects
  // (lifetime, entity, the lane's drops), which must not reach it (a headless run hosts both in one process).
  CFakeHost host;
  moho::CHostedEffectManager manager(host);
  moho::IEffect* const effect = manager.HostEmitterAt(moho::math::Vector3<float>(0.0f, 0.0f, 0.0f), nullptr, 0);
  ASSERT_NE(effect, nullptr);
  sOpsSeen = 0;
  moho::gEffectOpHook = &CountOps;
  manager.DestroyEffect(effect);
  moho::gEffectOpHook = nullptr;
  manager.PurgeDestroyedEffects();
  EXPECT_EQ(sOpsSeen, 0u);
}

TEST(
  EffectHosting,
  ACollisionBeamsLengthPutsItsBoneOneAtTheBeamsEnd
)
{
  using scfa::remote::client::CClientFollowTarget;
  auto beamEntity = std::make_shared<CClientFollowTarget>();
  CClientFollowTarget::SState state; // no mesh, no unit: what a collision beam entity is on the client
  state.current.pos_ = moho::math::Vector3f(10.0f, 2.0f, 10.0f);
  state.pending = state.current;
  beamEntity->Update(state);
  EXPECT_NEAR(beamEntity->BoneLocal(1).pos_.z, 0.0f, 1e-6f) << "no length yet: an entity's bone";

  // `CollisionBeamEntity::CheckCollision` gives the beam effect its length; the client learns it from that op.
  beamEntity->LearnBeamLength(25.0f);
  ASSERT_TRUE(beamEntity->HasBeamLength());
  const VTransform local = beamEntity->BoneLocal(1);
  EXPECT_FLOAT_EQ(local.pos_.z, 25.0f);
  EXPECT_FLOAT_EQ(local.orient_.w, 1.0f);
  EXPECT_FLOAT_EQ(beamEntity->BoneLocal(0).pos_.z, 0.0f);
  EXPECT_FLOAT_EQ(beamEntity->BoneLocal(2).pos_.z, 0.0f) << "only bone 1 is moved locally (0x006731A0)";
  // `GetBoneWorldTransform`: any bone but 0 along the transform's +Z; identity
  // orientation here.
  EXPECT_FLOAT_EQ(beamEntity->BoneWorld(1).pos_.z, 35.0f);
  EXPECT_FLOAT_EQ(beamEntity->BoneWorld(0).pos_.z, 10.0f);

  // The end splash: an emitter on bone 1 emits at the beam's end.
  CFakeHost host;
  moho::CHostedEffectManager manager(host);
  moho::IEffect* const splash = manager.HostAttachedEmitter(beamEntity, 1, nullptr, 0);
  ASSERT_NE(splash, nullptr);
  MakeEmit(*splash, 1.0f);
  manager.Tick();
  ASSERT_TRUE(host.buffer);
  ASSERT_EQ(host.buffer->mParticles.size(), 1u);
  EXPECT_NEAR(host.buffer->mParticles[0].mPos.x, 10.0f, 1e-4f);
  EXPECT_NEAR(host.buffer->mParticles[0].mPos.z, 35.0f, 1e-4f);

  // A unit, or an entity with a mesh, is no collision beam: a length on a beam that follows it changes nothing.
  CClientFollowTarget unit;
  CClientFollowTarget::SState unitState;
  unitState.isUnit = true;
  unit.Update(unitState);
  unit.LearnBeamLength(9.0f);
  EXPECT_FALSE(unit.HasBeamLength());
}

TEST(
  EffectHosting,
  ABeamFromCreateParametersTakesItsColourAndUvFromTheLane
)
{
  using scfa::remote::wire::SEffectLaneOp;
  SEffectLaneOp op;
  op.op = moho::EEffectOp::CreateBeam;
  op.bone = -1;
  op.army = 2;
  op.param = 4;
  op.values = {1, 2, 3, 4, 5, 6, 7, 0.5f, 2, 0.25f, 0.5f, 0.75f, 1.5f, 0.1f, 0.2f, 3.0f};
  const std::string texture = "/textures/particles/beam_white_01.dds";
  moho::SCreateBeamParams params;
  ASSERT_TRUE(scfa::remote::client::BeamParamsFromOp(op, &texture, params));
  EXPECT_FLOAT_EQ(params.mEnd.z, 6.0f);
  EXPECT_FLOAT_EQ(params.mWidth, 0.5f);
  EXPECT_FLOAT_EQ(params.mSpawnTransform.mOrientation[0], 0.25f);
  EXPECT_FLOAT_EQ(params.mSpawnTransform.mOrientation[3], 1.5f);
  EXPECT_FLOAT_EQ(params.mSpawnTransform.mPosition.z, 3.0f);
  EXPECT_EQ(params.mBlendMode, 4);
  EXPECT_STREQ(params.mTexture.c_str(), texture.c_str());

  // The beam takes them as the sim's does: the colour at start and end, the UV
  // lanes.
  CFakeHost host;
  moho::CHostedEffectManager manager(host);
  moho::IEffect* const beam = manager.HostBeamWithParams(params, nullptr, -1);
  ASSERT_NE(beam, nullptr);
  const auto& impl = static_cast<const moho::CEffectImpl&>(*beam);
  EXPECT_FLOAT_EQ(impl.mParams.start_[moho::BEAM_STARTCOLOR_R], 0.25f);
  EXPECT_FLOAT_EQ(impl.mParams.start_[moho::BEAM_ENDCOLOR_A], 1.5f);
  EXPECT_FLOAT_EQ(impl.mParams.start_[moho::BEAM_USHIFT], 0.1f);
  EXPECT_FLOAT_EQ(impl.mParams.start_[moho::BEAM_REPEATRATE], 3.0f);

  // An older server's 9 floats: the parameters' defaults (white, no shift).
  op.values.resize(9);
  moho::SCreateBeamParams older;
  ASSERT_TRUE(scfa::remote::client::BeamParamsFromOp(op, nullptr, older));
  EXPECT_FLOAT_EQ(older.mSpawnTransform.mOrientation[0], 1.0f);
  EXPECT_FLOAT_EQ(older.mSpawnTransform.mOrientation[3], 0.0f);
  EXPECT_FLOAT_EQ(older.mSpawnTransform.mPosition.x, 0.0f);
  op.values.resize(8);
  EXPECT_FALSE(scfa::remote::client::BeamParamsFromOp(op, nullptr, older));
}

TEST(
  EffectHosting,
  ABeamsColourAndUvGoFromTheSimsCreateThroughTheLaneToTheClientsBeam
)
{
  // `UnitWeapon::DoInstaHit` gives its beam a colour: the recorder flattens it with the rest, the lane carries it, and
  // the client builds the same create parameters.
  moho::SCreateBeamParams sim;
  sim.mStart = moho::math::Vector3<float>(1.0f, 2.0f, 3.0f);
  sim.mEnd = moho::math::Vector3<float>(4.0f, 5.0f, 6.0f);
  sim.mLifetime = 2.0f;
  sim.mWidth = 0.3f;
  sim.mTexture = "/textures/particles/beam_white_01.dds";
  sim.mSpawnTransform.mOrientation = {0.9f, 0.1f, 0.2f, 0.7f};
  sim.mSpawnTransform.mPosition = moho::math::Vector3<float>(0.5f, 0.25f, 4.0f);
  sim.mBlendMode = 2;
  moho::SEffectOpArgs args{.effect = reinterpret_cast<const moho::IEffect*>(0x1000), .beam = &sim};
  std::vector<float> floats;
  scfa::server::FlattenEffectOpArgs(args, floats);
  ASSERT_EQ(args.valueCount, 16u) << "start, end, lifetime, width, texture scale, colour, U and V shift, repeat rate";

  scfa::server::CEffectOpEncoder encoder;
  encoder.Record(moho::EEffectOp::CreateBeam, args);
  scfa::server::CEffectLaneNames names;
  std::vector<std::uint8_t> lane;
  names.Write(encoder.EndBeat(), lane);
  scfa::remote::wire::CEffectLaneReader reader;
  std::vector<scfa::remote::wire::SEffectLaneOp> ops;
  ASSERT_TRUE(reader.Read(lane, ops));
  ASSERT_EQ(ops.size(), 1u);
  ASSERT_EQ(ops[0].values.size(), 16u);

  moho::SCreateBeamParams client;
  ASSERT_TRUE(scfa::remote::client::BeamParamsFromOp(ops[0], reader.Name(true, ops[0].texture), client));
  EXPECT_EQ(client.mSpawnTransform.mOrientation, sim.mSpawnTransform.mOrientation);
  EXPECT_FLOAT_EQ(client.mSpawnTransform.mPosition.x, 0.5f);
  EXPECT_FLOAT_EQ(client.mSpawnTransform.mPosition.y, 0.25f);
  EXPECT_FLOAT_EQ(client.mSpawnTransform.mPosition.z, 4.0f);
  EXPECT_FLOAT_EQ(client.mWidth, 0.3f);
  EXPECT_EQ(client.mBlendMode, 2);
  EXPECT_STREQ(client.mTexture.c_str(), sim.mTexture.c_str());
}

TEST(
  EffectHosting,
  RebaseParticleBufferAlignsParticlesTrailsAndBeams
)
{
  using scfa::remote::client::RebaseParticleBuffer;
  using scfa::remote::client::SHostedEffectSpan;

  const auto yawQuat = [](const float radians) {
    return moho::math::Quaternionf(std::cos(radians * 0.5f), 0.0f, std::sin(radians * 0.5f), 0.0f);
  };
  constexpr float kHalfPi = 1.57079632679f;

  // When the view arrived, the unit was moving along +X facing +X.
  const VTransform bakedLast(moho::math::Vector3f(10.0f, 0.0f, 5.0f), yawQuat(kHalfPi));
  const VTransform bakedCur(moho::math::Vector3f(12.0f, 0.0f, 5.0f), yawQuat(kHalfPi));
  // By the time the view was displayed, a new order turned it 90 degrees onto +Z at (20, 0, 8) -> (20, 0, 10).
  const VTransform targetLast(moho::math::Vector3f(20.0f, 0.0f, 8.0f), yawQuat(0.0f));
  const VTransform targetCur(moho::math::Vector3f(20.0f, 0.0f, 10.0f), yawQuat(0.0f));

  moho::SParticleBuffer buffer;

  // Particle 0: untracked (e.g. enemy unit), must stay untouched.
  moho::SWorldParticle enemy;
  enemy.mPos = moho::math::Vector3f(1.0f, 2.0f, 3.0f);
  enemy.mInterop = 0.5f;
  buffer.mParticles.push_back(enemy);

  // Particle 1: emitted at local offset (+1, 0, 0) from unit at interp = 0.0 (bakedLast -> (10, 0, 4)).
  moho::SWorldParticle p0;
  p0.mPos = moho::math::Vector3f(10.0f, 0.0f, 4.0f);
  p0.mInterop = 0.0f;
  buffer.mParticles.push_back(p0);

  // Particle 2: emitted at unit center midway (interp = 0.5 -> (11, 0, 5)).
  moho::SWorldParticle pMid;
  pMid.mPos = moho::math::Vector3f(11.0f, 0.0f, 5.0f);
  pMid.mInterop = 0.5f;
  buffer.mParticles.push_back(pMid);

  // Particle 3: emitted at unit center at interp = 1.0 (bakedCur -> (12, 0, 5)).
  moho::SWorldParticle p1;
  p1.mPos = moho::math::Vector3f(12.0f, 0.0f, 5.0f);
  p1.mInterop = 1.0f;
  buffer.mParticles.push_back(p1);

  // Particle 4: catchup particle from older history (`mInterop < 0`), must stay untouched.
  moho::SWorldParticle catchup;
  catchup.mPos = moho::math::Vector3f(7.0f, 0.0f, 5.0f);
  catchup.mInterop = -1.0f;
  buffer.mParticles.push_back(catchup);

  // Trail 0: current-tick segment (`mStartAge == -1`), spans from bakedLast to bakedCur with tangents along +X.
  moho::SWorldTrail trail;
  trail.mStartPos = bakedLast.pos_;
  trail.mEndPos = bakedCur.pos_;
  trail.mStartTangent = moho::math::Vector3f(1.0f, 0.0f, 0.0f);
  trail.mEndTangent = moho::math::Vector3f(1.0f, 0.0f, 0.0f);
  trail.mStartAge = -1.0f;
  buffer.mTrails.push_back(trail);

  // Trail 1: catch-up segment from position history (`mStartAge == -2`), must stay untouched.
  moho::SWorldTrail catchupTrail;
  catchupTrail.mStartPos = moho::math::Vector3f(3.0f, 0.0f, 4.0f);
  catchupTrail.mEndPos = moho::math::Vector3f(3.5f, 0.0f, 4.0f);
  catchupTrail.mStartAge = -2.0f;
  buffer.mTrails.push_back(catchupTrail);

  // Beam 0: start attached to this own unit (`mCurStart` holds `Current()`/`bakedLast`, `mLastStart` holds
  // `Pending()`/`bakedCur`, as `CEfxBeam::Update` fills them), end attached to an enemy at (50, 0, 50).
  moho::SWorldBeam beam;
  beam.mFromStart = true;
  beam.mCurStart = bakedLast;
  beam.mLastStart = bakedCur;
  beam.mCurEnd = VTransform(moho::math::Vector3f(50.0f, 0.0f, 50.0f), yawQuat(0.0f));
  beam.mLastEnd = VTransform(moho::math::Vector3f(50.0f, 0.0f, 50.0f), yawQuat(0.0f));
  buffer.mBeams.push_back(beam);

  SHostedEffectSpan span;
  span.entityId = 1;
  span.firstParticle = 1;
  span.particleCount = 4;
  span.firstTrail = 0;
  span.trailCount = 2;
  span.firstBeam = 0;
  span.beamCount = 1;
  span.beamEnd = false;
  span.bakedLast = bakedLast;
  span.bakedCur = bakedCur;

  EXPECT_TRUE(RebaseParticleBuffer(buffer, span, targetLast, targetCur));

  // Enemy particle unchanged.
  EXPECT_FLOAT_EQ(buffer.mParticles[0].mPos.x, 1.0f);
  EXPECT_FLOAT_EQ(buffer.mParticles[0].mPos.z, 3.0f);
  // Local offset rotated with the unit from (0, 0, -1) in yaw(+pi/2) -> (+1, 0, 0) in unit space -> (21, 0, 8) in
  // yaw(0).
  EXPECT_NEAR(buffer.mParticles[1].mPos.x, 21.0f, 1e-4f);
  EXPECT_NEAR(buffer.mParticles[1].mPos.z, 8.0f, 1e-4f);
  // Center midway lands midway between targetLast (20, 0, 8) and targetCur (20, 0, 10).
  EXPECT_NEAR(buffer.mParticles[2].mPos.x, 20.0f, 1e-4f);
  EXPECT_NEAR(buffer.mParticles[2].mPos.z, 9.0f, 1e-4f);
  // Center at interp = 1 lands on targetCur (20, 0, 10).
  EXPECT_NEAR(buffer.mParticles[3].mPos.x, 20.0f, 1e-4f);
  EXPECT_NEAR(buffer.mParticles[3].mPos.z, 10.0f, 1e-4f);
  // Catchup particle untouched.
  EXPECT_FLOAT_EQ(buffer.mParticles[4].mPos.x, 7.0f);
  EXPECT_FLOAT_EQ(buffer.mParticles[4].mPos.z, 5.0f);
  // Current-tick trail endpoints rebased and tangents rotated from +X (yaw +pi/2) to +Z (yaw 0); catch-up untouched.
  EXPECT_NEAR(buffer.mTrails[0].mStartPos.x, 20.0f, 1e-4f);
  EXPECT_NEAR(buffer.mTrails[0].mStartPos.z, 8.0f, 1e-4f);
  EXPECT_NEAR(buffer.mTrails[0].mEndPos.x, 20.0f, 1e-4f);
  EXPECT_NEAR(buffer.mTrails[0].mEndPos.z, 10.0f, 1e-4f);
  EXPECT_NEAR(buffer.mTrails[0].mStartTangent.x, 0.0f, 1e-4f);
  EXPECT_NEAR(buffer.mTrails[0].mStartTangent.z, 1.0f, 1e-4f);
  EXPECT_NEAR(buffer.mTrails[0].mEndTangent.x, 0.0f, 1e-4f);
  EXPECT_NEAR(buffer.mTrails[0].mEndTangent.z, 1.0f, 1e-4f);
  EXPECT_FLOAT_EQ(buffer.mTrails[1].mStartPos.x, 3.0f);
  EXPECT_FLOAT_EQ(buffer.mTrails[1].mEndPos.x, 3.5f);
  // Beam start rebased matching `mCurStart`=`targetLast`, `mLastStart`=`targetCur`; enemy end untouched.
  EXPECT_NEAR(buffer.mBeams[0].mCurStart.pos_.x, 20.0f, 1e-4f);
  EXPECT_NEAR(buffer.mBeams[0].mCurStart.pos_.z, 8.0f, 1e-4f);
  EXPECT_NEAR(buffer.mBeams[0].mLastStart.pos_.x, 20.0f, 1e-4f);
  EXPECT_NEAR(buffer.mBeams[0].mLastStart.pos_.z, 10.0f, 1e-4f);
  EXPECT_FLOAT_EQ(buffer.mBeams[0].mCurEnd.pos_.x, 50.0f);
  EXPECT_FLOAT_EQ(buffer.mBeams[0].mLastEnd.pos_.z, 50.0f);
  // No-op rebase returns false when transforms match, including antipodal quaternions (`q` vs `-q`).
  span.bakedLast = targetLast;
  span.bakedCur = targetCur;
  EXPECT_FALSE(RebaseParticleBuffer(buffer, span, targetLast, targetCur));
  VTransform negatedLast = targetLast;
  negatedLast.orient_.w = -negatedLast.orient_.w;
  negatedLast.orient_.x = -negatedLast.orient_.x;
  negatedLast.orient_.y = -negatedLast.orient_.y;
  negatedLast.orient_.z = -negatedLast.orient_.z;
  EXPECT_FALSE(RebaseParticleBuffer(buffer, span, negatedLast, targetCur));

  // Catch-up empty beam buffer returns false even when transforms differ (must not signal beams changed).
  moho::SParticleBuffer emptyBeams;
  SHostedEffectSpan emptyBeamSpan;
  emptyBeamSpan.firstBeam = 0;
  emptyBeamSpan.beamCount = 1;
  emptyBeamSpan.bakedLast = bakedLast;
  emptyBeamSpan.bakedCur = bakedCur;
  EXPECT_FALSE(RebaseParticleBuffer(emptyBeams, emptyBeamSpan, targetLast, targetCur));

  // Particle `mInterop` scaled by `velocityScale` (0.5 * 0.5 = 0.25, and 0.5 * 2.0 clamped to 1.0).
  moho::SParticleBuffer scaled;
  moho::SWorldParticle halfScale;
  halfScale.mPos = moho::math::Vector3f(10.0f, 0.0f, 5.0f);
  halfScale.mInterop = 0.5f;
  scaled.mParticles.push_back(halfScale);
  moho::SWorldParticle doubleScale;
  doubleScale.mPos = moho::math::Vector3f(10.0f, 0.0f, 5.0f);
  doubleScale.mInterop = 0.5f;
  scaled.mParticles.push_back(doubleScale);
  const VTransform plainBakedLast(moho::math::Vector3f(10.0f, 0.0f, 5.0f), yawQuat(0.0f));
  const VTransform plainBakedCur(moho::math::Vector3f(10.0f, 0.0f, 5.0f), yawQuat(0.0f));
  const VTransform plainTargetLast(moho::math::Vector3f(20.0f, 0.0f, 5.0f), yawQuat(0.0f));
  const VTransform plainTargetCur(moho::math::Vector3f(24.0f, 0.0f, 5.0f), yawQuat(0.0f));
  SHostedEffectSpan spanHalf{
    .firstParticle = 0,
    .particleCount = 1,
    .velocityScale = 0.5f,
    .bakedLast = plainBakedLast,
    .bakedCur = plainBakedCur
  };
  SHostedEffectSpan spanDouble{
    .firstParticle = 1,
    .particleCount = 1,
    .velocityScale = 2.0f,
    .bakedLast = plainBakedLast,
    .bakedCur = plainBakedCur
  };
  EXPECT_TRUE(RebaseParticleBuffer(scaled, spanHalf, plainTargetLast, plainTargetCur));
  EXPECT_TRUE(RebaseParticleBuffer(scaled, spanDouble, plainTargetLast, plainTargetCur));
  EXPECT_NEAR(scaled.mParticles[0].mPos.x, 21.0f, 1e-4f); // 20 + (24 - 20) * 0.25
  EXPECT_NEAR(scaled.mParticles[1].mPos.x, 24.0f, 1e-4f); // 20 + (24 - 20) * min(1.0, 1.0)
}

TEST(
  EffectHosting,
  TickTrackedRebasesSingleAndTwoEntityBeams
)
{
  using scfa::remote::client::RebaseParticleBuffer;
  using scfa::remote::client::SHostedEffectSpan;

  const auto yawQuat = [](const float radians) {
    return moho::math::Quaternionf(std::cos(radians * 0.5f), 0.0f, std::sin(radians * 0.5f), 0.0f);
  };
  constexpr float kHalfPi = 1.57079632679f;

  CFakeHost host;
  host.cameras.push_back(moho::GeomCamera3{});
  moho::CHostedEffectManager manager(host);

  auto source = std::make_shared<CFakeTarget>(10.0f, 0.0f, 5.0f);
  source->current.orient_ = yawQuat(kHalfPi); // facing +X
  source->pending.pos_ = moho::math::Vector3f(12.0f, 0.0f, 5.0f);
  source->pending.orient_ = yawQuat(kHalfPi);

  auto enemy = std::make_shared<CFakeTarget>(40.0f, 0.0f, 30.0f);

  // Single-entity beam (`mFromStart == false`) extending 5 units along the unit's local +Z.
  moho::SCreateBeamParams singleParams;
  singleParams.mLifetime = -1.0f;
  moho::IEffect* const singleFx = manager.HostBeamWithParams(singleParams, source, 0);
  ASSERT_NE(singleFx, nullptr);
  singleFx->SetFloatParam(moho::BEAM_LENGTH, 5.0f);

  // Two-entity beam (`mFromStart == true`) from `source` to `enemy`.
  moho::RBeamBlueprint bp;
  moho::IEffect* const pairFx = manager.HostAttachedBeamBetween(source, 0, enemy, 0, &bp, 0);
  ASSERT_NE(pairFx, nullptr);

  // Self-attached beam (`mFromStart == true`) with both endpoints on `source`.
  moho::IEffect* const selfFx = manager.HostAttachedBeamBetween(source, 0, source, 0, &bp, 0);
  ASSERT_NE(selfFx, nullptr);

  std::size_t b0 = 0;
  std::vector<SHostedEffectSpan> spans;
  manager.TickTracked([&](const moho::IEffectFollowTarget*, const moho::IEffectFollowTarget*) {
    b0 = host.buffer ? host.buffer->mBeams.size() : 0u;
  }, [&](const moho::IEffectFollowTarget* const start, const moho::IEffectFollowTarget* const end) {
    if (!host.buffer) {
      return;
    }
    const std::size_t b1 = host.buffer->mBeams.size();
    if (b1 <= b0) {
      return;
    }
    if (start == source.get()) {
      SHostedEffectSpan span;
      span.firstBeam = static_cast<std::uint32_t>(b0);
      span.beamCount = static_cast<std::uint32_t>(b1 - b0);
      span.beamEnd = false;
      span.bakedLast = start->Current();
      span.bakedCur = start->Pending();
      spans.push_back(span);
    }
    if (end == source.get()) {
      SHostedEffectSpan span;
      span.firstBeam = static_cast<std::uint32_t>(b0);
      span.beamCount = static_cast<std::uint32_t>(b1 - b0);
      span.beamEnd = true;
      span.bakedLast = end->Current();
      span.bakedCur = end->Pending();
      spans.push_back(span);
    }
  });
  ASSERT_TRUE(host.buffer);
  ASSERT_EQ(host.buffer->mBeams.size(), 3u);
  ASSERT_EQ(spans.size(), 4u); // single(start), pair(start), self(start + end)

  // Turn 90 degrees to face +Z and move from (20, 0, 8) to (20, 0, 10).
  const VTransform shownLast(moho::math::Vector3f(20.0f, 0.0f, 8.0f), yawQuat(0.0f));
  const VTransform shownCur(moho::math::Vector3f(20.0f, 0.0f, 10.0f), yawQuat(0.0f));
  for (const SHostedEffectSpan& span : spans) {
    EXPECT_TRUE(RebaseParticleBuffer(*host.buffer, span, shownLast, shownCur));
  }

  int selfCount = 0;
  for (const moho::SWorldBeam& beam : host.buffer->mBeams) {
    // All beams' starts match `mCurStart` = shownLast, `mLastStart` = shownCur.
    EXPECT_NEAR(beam.mCurStart.pos_.x, 20.0f, 1e-4f);
    EXPECT_NEAR(beam.mCurStart.pos_.z, 8.0f, 1e-4f);
    EXPECT_NEAR(beam.mLastStart.pos_.x, 20.0f, 1e-4f);
    EXPECT_NEAR(beam.mLastStart.pos_.z, 10.0f, 1e-4f);
    if (!beam.mFromStart) {
      // Single-entity beam's far end rotated from +X to +Z, 5 units ahead of each start sample.
      EXPECT_NEAR(beam.mCurEnd.pos_.x, 20.0f, 1e-4f);
      EXPECT_NEAR(beam.mCurEnd.pos_.z, 13.0f, 1e-4f);
      EXPECT_NEAR(beam.mLastEnd.pos_.x, 20.0f, 1e-4f);
      EXPECT_NEAR(beam.mLastEnd.pos_.z, 15.0f, 1e-4f);
    } else if (std::abs(beam.mCurEnd.pos_.x - 40.0f) > 1e-2f) {
      // Self-attached beam: both endpoints rebased onto shownLast / shownCur.
      ++selfCount;
      EXPECT_NEAR(beam.mCurEnd.pos_.x, 20.0f, 1e-4f);
      EXPECT_NEAR(beam.mCurEnd.pos_.z, 8.0f, 1e-4f);
      EXPECT_NEAR(beam.mLastEnd.pos_.x, 20.0f, 1e-4f);
      EXPECT_NEAR(beam.mLastEnd.pos_.z, 10.0f, 1e-4f);
    } else {
      // Two-entity beam's enemy endpoint stays untouched at (40, 0, 30).
      EXPECT_FLOAT_EQ(beam.mCurEnd.pos_.x, 40.0f);
      EXPECT_FLOAT_EQ(beam.mCurEnd.pos_.z, 30.0f);
      EXPECT_FLOAT_EQ(beam.mLastEnd.pos_.x, 40.0f);
      EXPECT_FLOAT_EQ(beam.mLastEnd.pos_.z, 30.0f);
    }
  }
  EXPECT_EQ(selfCount, 1);
}

TEST(
  EffectHosting,
  TickTrackedRecordsEmitterSpanAndRebasesToShownUnit
)
{
  using scfa::remote::client::RebaseParticleBuffer;
  using scfa::remote::client::SHostedEffectSpan;

  CFakeHost host;
  moho::CHostedEffectManager manager(host);
  auto target = std::make_shared<CFakeTarget>(10.0f, 0.0f, 20.0f);
  auto other = std::make_shared<CFakeTarget>(1.0f, 0.0f, 2.0f);
  moho::IEffect* const ownFx = manager.HostEmitterOnEntity(target, nullptr, 0);
  moho::IEffect* const otherFx = manager.HostEmitterOnEntity(other, nullptr, 1);
  ASSERT_NE(ownFx, nullptr);
  ASSERT_NE(otherFx, nullptr);
  MakeEmit(*otherFx, 1.0f);
  MakeEmit(*ownFx, 3.0f);

  std::size_t p0 = 0;
  std::vector<SHostedEffectSpan> spans;
  manager.TickTracked([&](const moho::IEffectFollowTarget*, const moho::IEffectFollowTarget*) {
    p0 = host.buffer ? host.buffer->mParticles.size() : 0u;
  }, [&](const moho::IEffectFollowTarget* const start, const moho::IEffectFollowTarget*) {
    if (!host.buffer || start != target.get()) {
      return;
    }
    const std::size_t p1 = host.buffer->mParticles.size();
    if (p1 > p0) {
      SHostedEffectSpan span;
      span.firstParticle = static_cast<std::uint32_t>(p0);
      span.particleCount = static_cast<std::uint32_t>(p1 - p0);
      span.bakedLast = start->Current();
      span.bakedCur = start->Pending();
      spans.push_back(span);
    }
  });
  ASSERT_TRUE(host.buffer);
  ASSERT_EQ(host.buffer->mParticles.size(), 4u);
  ASSERT_EQ(spans.size(), 1u);

  const VTransform shownLast(moho::math::Vector3f(14.0f, 0.0f, 22.0f), target->Current().orient_);
  const VTransform shownCur(moho::math::Vector3f(14.5f, 0.0f, 22.0f), target->Pending().orient_);
  EXPECT_TRUE(RebaseParticleBuffer(*host.buffer, spans[0], shownLast, shownCur));

  int atOther = 0;
  int atShown = 0;
  for (const moho::SWorldParticle& p : host.buffer->mParticles) {
    if (std::abs(p.mPos.x - 1.0f) < 1e-4f && std::abs(p.mPos.z - 2.0f) < 1e-4f) {
      ++atOther;
    } else if (std::abs(p.mPos.x - 14.0f) < 1e-4f && std::abs(p.mPos.z - 22.0f) < 1e-4f) {
      ++atShown;
    }
  }
  EXPECT_EQ(atOther, 1);
  EXPECT_EQ(atShown, 3);
}

TEST(
  EffectHosting,
  RebaseOwnEffectsKeepsStoppedLedUnitAndTransitionsUnled
)
{
  using scfa::remote::client::RebaseOwnEffects;
  using scfa::remote::client::SHostedEffectSpan;
  using scfa::remote::client::TransformPair;

  const auto at = [](const float x) {
    return VTransform(moho::math::Vector3f(x, 0.0f, 0.0f), moho::math::Quaternionf(1.0f, 0.0f, 0.0f, 0.0f));
  };

  moho::SParticleBuffer buffer;
  for (const float x : {12.0f, 20.0f, 30.0f, 44.0f}) {
    moho::SWorldParticle p;
    p.mPos = moho::math::Vector3f(x, 0.0f, 0.0f);
    p.mInterop = 1.0f;
    buffer.mParticles.push_back(p);
  }
  const std::vector<SHostedEffectSpan> spans{
    {.entityId = 1, .firstParticle = 0, .particleCount = 1, .bakedLast = at(12.0f), .bakedCur = at(12.0f)},
    {.entityId = 2, .firstParticle = 1, .particleCount = 1, .bakedLast = at(20.0f), .bakedCur = at(20.0f)},
    {.entityId = 3, .firstParticle = 2, .particleCount = 1, .bakedLast = at(30.0f), .bakedCur = at(30.0f)},
    {.entityId = 4,
     .firstParticle = 3,
     .particleCount = 1,
     .bakedLast = at(44.0f),
     .bakedCur = at(44.0f),
     .hasData = true,
     .dataLast = at(40.0f),
     .dataCur = at(40.0f)}, // died/switched army while queued: falls back to emission-time `dataLast`/`dataCur`
  };
  const std::unordered_map<std::uint32_t, TransformPair> led{};
  const std::unordered_map<std::uint32_t, TransformPair> stillLed{
    {1, {at(12.0f), at(12.0f)}}, // stopped led unit: must NOT fall back to lagging dataTransforms (10.0f)
  };
  const std::unordered_map<std::uint32_t, TransformPair> dataTransforms{
    {1, {at(10.0f), at(10.0f)}},
    {2, {at(17.0f), at(17.0f)}}, // transitioned led -> unled: must fall back to dataTransforms (17.0f)
  };
  std::shared_ptr<const moho::SParticleBuffer> lastBeams;
  RebaseOwnEffects(buffer, 10, spans, led, stillLed, dataTransforms, {}, lastBeams, -1);

  EXPECT_NEAR(buffer.mParticles[0].mPos.x, 12.0f, 1e-4f); // kept at stillLed, not pulled back to 10
  EXPECT_NEAR(buffer.mParticles[1].mPos.x, 17.0f, 1e-4f); // transitioned to unled dataTransforms
  EXPECT_NEAR(buffer.mParticles[2].mPos.x, 30.0f, 1e-4f); // unknown unit untouched
  EXPECT_NEAR(buffer.mParticles[3].mPos.x, 40.0f, 1e-4f); // dead/observer led unit rebased to span data fallback
}

/**
 * A unit in none of the driver's maps (the focus left its army while the view was queued): its effects go where the
 * packet itself draws it, not where they were made.
 */
TEST(
  EffectHosting,
  RebaseOwnEffectsReadsThePacketForUnitsInNoMap
)
{
  using scfa::remote::client::RebaseOwnEffects;
  using scfa::remote::client::SHostedEffectSpan;
  using scfa::remote::client::TransformPair;

  const auto at = [](const float x) {
    return VTransform(moho::math::Vector3f(x, 0.0f, 0.0f), moho::math::Quaternionf(1.0f, 0.0f, 0.0f, 0.0f));
  };
  const auto particlesAt = [](const std::initializer_list<float> places) {
    moho::SParticleBuffer buffer;
    for (const float x : places) {
      moho::SWorldParticle p;
      p.mPos = moho::math::Vector3f(x, 0.0f, 0.0f);
      p.mInterop = 1.0f;
      buffer.mParticles.push_back(p);
    }
    return buffer;
  };
  const auto update = [&](const std::uint32_t id, const float x) {
    moho::SEntityVariableUpdateEntry entry{};
    entry.mEntityId = static_cast<moho::EntId>(id);
    entry.mVariableData.mLastTransform = at(x);
    entry.mVariableData.mCurTransform = at(x);
    return entry;
  };
  fa::vector<moho::SEntityVariableUpdateEntry> packetUpdates;
  packetUpdates.push_back(update(1u, 13.0f));
  packetUpdates.push_back(update(1u, 99.0f)); // a second entry of one unit: the first counts
  packetUpdates.push_back(update(2u, 99.0f));
  const std::unordered_map<std::uint32_t, TransformPair> none;
  const std::unordered_map<std::uint32_t, TransformPair> data{{2u, {at(22.0f), at(22.0f)}}};
  std::shared_ptr<const moho::SParticleBuffer> lastBeams;

  const std::vector<SHostedEffectSpan> spans{
    {.entityId = 1, .firstParticle = 0, .particleCount = 1, .bakedLast = at(10.0f), .bakedCur = at(10.0f)},
    {.entityId = 2, .firstParticle = 1, .particleCount = 1, .bakedLast = at(20.0f), .bakedCur = at(20.0f)},
    {.entityId = 3, .firstParticle = 2, .particleCount = 1, .bakedLast = at(30.0f), .bakedCur = at(30.0f)},
  };
  moho::SParticleBuffer buffer = particlesAt({10.0f, 20.0f, 30.0f});
  RebaseOwnEffects(buffer, 10, spans, none, none, data, packetUpdates, lastBeams, -1);
  EXPECT_NEAR(buffer.mParticles[0].mPos.x, 13.0f, 1e-4f); // the packet's place
  EXPECT_NEAR(buffer.mParticles[1].mPos.x, 22.0f, 1e-4f); // the data's place comes before the packet's
  EXPECT_NEAR(buffer.mParticles[2].mPos.x, 30.0f, 1e-4f); // the packet doesn't have it either: left where it was

  // A led unit in no map has the data's place in its span, which needs no look at the packet.
  const std::vector<SHostedEffectSpan> ledSpan{
    {.entityId = 1,
     .firstParticle = 0,
     .particleCount = 1,
     .bakedLast = at(10.0f),
     .bakedCur = at(10.0f),
     .hasData = true,
     .dataLast = at(8.0f),
     .dataCur = at(8.0f)},
  };
  buffer = particlesAt({10.0f});
  RebaseOwnEffects(buffer, 10, ledSpan, none, none, none, packetUpdates, lastBeams, -1);
  EXPECT_NEAR(buffer.mParticles[0].mPos.x, 8.0f, 1e-4f);
}

TEST(
  EffectHosting,
  RebaseOwnEffectsCatchupBeamPreservesAndRebasesLastBeams
)
{
  using scfa::remote::client::RebaseOwnEffects;
  using scfa::remote::client::SHostedEffectSpan;
  using scfa::remote::client::TransformPair;

  const auto at = [](const float x) {
    return VTransform(moho::math::Vector3f(x, 0.0f, 0.0f), moho::math::Quaternionf(1.0f, 0.0f, 0.0f, 0.0f));
  };

  auto initial = std::make_shared<moho::SParticleBuffer>();
  moho::SWorldBeam beam;
  beam.mFromStart = false;
  beam.mCurStart = at(10.0f);
  beam.mLastStart = at(11.0f);
  beam.mCurEnd = at(15.0f);
  beam.mLastEnd = at(16.0f);
  initial->mBeams.push_back(beam);
  std::shared_ptr<const moho::SParticleBuffer> lastBeams = initial;

  // Catch-up beat: `KeepBeams` already moved `mBeams` into `lastBeams` and cleared `packetBuffer.mBeams`.
  // Include a particle emitted in the same span: particle rebases in `catchupPacket`, beam rebases in `lastBeams`.
  moho::SParticleBuffer catchupPacket;
  moho::SWorldParticle p;
  p.mPos = moho::math::Vector3f(11.0f, 0.0f, 0.0f);
  p.mInterop = 1.0f;
  catchupPacket.mParticles.push_back(p);
  const std::vector<SHostedEffectSpan> spans{
    {.entityId = 1,
     .firstParticle = 0,
     .particleCount = 1,
     .firstBeam = 0,
     .beamCount = 1,
     .beamEnd = false,
     .bakedLast = at(10.0f),
     .bakedCur = at(11.0f)},
  };
  const std::unordered_map<std::uint32_t, TransformPair> led{{1, {at(20.0f), at(21.0f)}}};
  const std::unordered_map<std::uint32_t, TransformPair> empty;

  // Mismatched `lastBeamsBeat` must leave `lastBeams` untouched (still rebases the particle in `catchupPacket`).
  RebaseOwnEffects(catchupPacket, 41, spans, led, empty, empty, {}, lastBeams, 42);
  EXPECT_NEAR(catchupPacket.mParticles[0].mPos.x, 21.0f, 1e-4f);
  EXPECT_FLOAT_EQ(lastBeams->mBeams[0].mCurStart.pos_.x, 10.0f);

  // Matching `lastBeamsBeat` preserves and rebases `lastBeams`.
  catchupPacket.mParticles[0].mPos.x = 11.0f;
  RebaseOwnEffects(catchupPacket, 42, spans, led, empty, empty, {}, lastBeams, 42);

  ASSERT_TRUE(lastBeams);
  ASSERT_EQ(lastBeams->mBeams.size(), 1u);
  EXPECT_NEAR(catchupPacket.mParticles[0].mPos.x, 21.0f, 1e-4f);
  EXPECT_NEAR(lastBeams->mBeams[0].mCurStart.pos_.x, 20.0f, 1e-4f);
  EXPECT_NEAR(lastBeams->mBeams[0].mLastStart.pos_.x, 21.0f, 1e-4f);
  EXPECT_NEAR(lastBeams->mBeams[0].mCurEnd.pos_.x, 25.0f, 1e-4f);
  EXPECT_NEAR(lastBeams->mBeams[0].mLastEnd.pos_.x, 26.0f, 1e-4f);

  // Out-of-range `firstBeam` on a catch-up beat must not spuriously clone `lastBeams`.
  const moho::SParticleBuffer* const keptPtr = lastBeams.get();
  const std::vector<SHostedEffectSpan> oobCatchup{
    {.entityId = 1, .firstBeam = 7, .beamCount = 1, .bakedLast = at(10.0f), .bakedCur = at(11.0f)},
  };
  RebaseOwnEffects(catchupPacket, 42, oobCatchup, led, empty, empty, {}, lastBeams, 42);
  EXPECT_EQ(lastBeams.get(), keptPtr);
}

TEST(
  EffectHosting,
  RebaseOwnEffectsNormalBeatRefreshesLastBeams
)
{
  using scfa::remote::client::RebaseOwnEffects;
  using scfa::remote::client::SHostedEffectSpan;
  using scfa::remote::client::TransformPair;

  const auto at = [](const float x) {
    return VTransform(moho::math::Vector3f(x, 0.0f, 0.0f), moho::math::Quaternionf(1.0f, 0.0f, 0.0f, 0.0f));
  };

  moho::SParticleBuffer packet;
  moho::SWorldBeam beam;
  beam.mFromStart = false;
  beam.mCurStart = at(10.0f);
  beam.mLastStart = at(11.0f);
  beam.mCurEnd = at(15.0f);
  beam.mLastEnd = at(16.0f);
  packet.mBeams.push_back(beam);

  auto saved = std::make_shared<moho::SParticleBuffer>();
  saved->mBeams = packet.mBeams;
  std::shared_ptr<const moho::SParticleBuffer> lastBeams = saved;

  const std::vector<SHostedEffectSpan> spans{
    {.entityId = 1, .firstBeam = 0, .beamCount = 1, .beamEnd = false, .bakedLast = at(10.0f), .bakedCur = at(11.0f)},
  };
  const std::unordered_map<std::uint32_t, TransformPair> empty;

  // No-op rebase: `lastBeams` pointer stays untouched.
  const moho::SParticleBuffer* const beforePtr = lastBeams.get();
  const std::unordered_map<std::uint32_t, TransformPair> same{{1, {at(10.0f), at(11.0f)}}};
  RebaseOwnEffects(packet, 50, spans, same, empty, empty, {}, lastBeams, 50);
  EXPECT_EQ(lastBeams.get(), beforePtr);

  // Moved unit on matching `lastBeamsBeat`: both `packet` and `lastBeams` reflect the rebased beam.
  const std::unordered_map<std::uint32_t, TransformPair> moved{{1, {at(22.0f), at(23.0f)}}};
  RebaseOwnEffects(packet, 50, spans, moved, empty, empty, {}, lastBeams, 50);
  ASSERT_TRUE(lastBeams);
  EXPECT_NE(lastBeams.get(), beforePtr);
  EXPECT_NEAR(packet.mBeams[0].mCurStart.pos_.x, 22.0f, 1e-4f);
  EXPECT_NEAR(lastBeams->mBeams[0].mCurStart.pos_.x, 22.0f, 1e-4f);
  EXPECT_NEAR(lastBeams->mBeams[0].mLastEnd.pos_.x, 28.0f, 1e-4f);

  // Out-of-range `firstBeam` with an unrelated particle change must not trigger a spurious `lastBeams` copy.
  moho::SWorldParticle p;
  p.mPos = moho::math::Vector3f(10.0f, 0.0f, 0.0f);
  p.mInterop = 0.0f;
  packet.mParticles.push_back(p);
  const moho::SParticleBuffer* const afterPtr = lastBeams.get();
  const std::vector<SHostedEffectSpan> badBeamSpan{
    {.entityId = 1,
     .firstParticle = 0,
     .particleCount = 1,
     .firstBeam = 5,
     .beamCount = 1,
     .bakedLast = at(10.0f),
     .bakedCur = at(11.0f)},
  };
  RebaseOwnEffects(packet, 50, badBeamSpan, moved, empty, empty, {}, lastBeams, 50);
  EXPECT_EQ(lastBeams.get(), afterPtr);

  // Normal beat with mismatched `lastBeamsBeat` must still rebase `packet` without overwriting `lastBeams`.
  const moho::SParticleBuffer* const mismatchPtr = lastBeams.get();
  packet.mBeams[0].mCurStart = at(10.0f);
  packet.mBeams[0].mLastStart = at(11.0f);
  packet.mBeams[0].mCurEnd = at(15.0f);
  packet.mBeams[0].mLastEnd = at(16.0f);
  RebaseOwnEffects(packet, 49, spans, moved, empty, empty, {}, lastBeams, 50);
  EXPECT_EQ(lastBeams.get(), mismatchPtr);
  EXPECT_NEAR(packet.mBeams[0].mCurStart.pos_.x, 22.0f, 1e-4f);

  // NaN and +inf `mInterop` / `mStartAge` (including `+inf * 0`) must be skipped instead of corrupting positions.
  moho::SParticleBuffer badBuf;
  moho::SWorldParticle nanP;
  nanP.mPos = moho::math::Vector3f(10.0f, 0.0f, 0.0f);
  nanP.mInterop = std::numeric_limits<float>::quiet_NaN();
  badBuf.mParticles.push_back(nanP);
  moho::SWorldParticle infP;
  infP.mPos = moho::math::Vector3f(12.0f, 0.0f, 0.0f);
  infP.mInterop = std::numeric_limits<float>::infinity();
  badBuf.mParticles.push_back(infP);
  moho::SWorldTrail nanT;
  nanT.mStartPos = moho::math::Vector3f(10.0f, 0.0f, 0.0f);
  nanT.mEndPos = moho::math::Vector3f(11.0f, 0.0f, 0.0f);
  nanT.mStartAge = std::numeric_limits<float>::quiet_NaN();
  badBuf.mTrails.push_back(nanT);
  moho::SWorldTrail infT;
  infT.mStartPos = moho::math::Vector3f(12.0f, 0.0f, 0.0f);
  infT.mEndPos = moho::math::Vector3f(13.0f, 0.0f, 0.0f);
  infT.mStartAge = std::numeric_limits<float>::infinity();
  badBuf.mTrails.push_back(infT);
  const SHostedEffectSpan badSpan{
    .firstParticle = 0,
    .particleCount = 2,
    .firstTrail = 0,
    .trailCount = 2,
    .velocityScale = 0.0f,
    .bakedLast = at(10.0f),
    .bakedCur = at(11.0f),
  };
  EXPECT_FALSE(RebaseParticleBuffer(badBuf, badSpan, at(20.0f), at(21.0f)));
  EXPECT_FLOAT_EQ(badBuf.mParticles[0].mPos.x, 10.0f);
  EXPECT_FLOAT_EQ(badBuf.mParticles[1].mPos.x, 12.0f);
  EXPECT_FLOAT_EQ(badBuf.mTrails[0].mStartPos.x, 10.0f);
  EXPECT_FLOAT_EQ(badBuf.mTrails[1].mStartPos.x, 12.0f);

  // Non-finite `velocityScale` (NaN / +inf) must fall back to 1.0f instead of producing NaN.
  moho::SParticleBuffer scaleBuf;
  moho::SWorldParticle scaleP;
  scaleP.mPos = moho::math::Vector3f(11.0f, 0.0f, 0.0f);
  scaleP.mInterop = 1.0f;
  scaleBuf.mParticles.push_back(scaleP);
  const SHostedEffectSpan nanScaleSpan{
    .firstParticle = 0,
    .particleCount = 1,
    .velocityScale = std::numeric_limits<float>::quiet_NaN(),
    .bakedLast = at(10.0f),
    .bakedCur = at(11.0f),
  };
  EXPECT_TRUE(RebaseParticleBuffer(scaleBuf, nanScaleSpan, at(20.0f), at(21.0f)));
  EXPECT_NEAR(scaleBuf.mParticles[0].mPos.x, 21.0f, 1e-4f);
  scaleBuf.mParticles[0].mPos.x = 11.0f;
  SHostedEffectSpan infScaleSpan = nanScaleSpan;
  infScaleSpan.velocityScale = std::numeric_limits<float>::infinity();
  EXPECT_TRUE(RebaseParticleBuffer(scaleBuf, infScaleSpan, at(20.0f), at(21.0f)));
  EXPECT_NEAR(scaleBuf.mParticles[0].mPos.x, 21.0f, 1e-4f);
}

namespace
{
  class CStubRules final : public moho::RRuleGameRules
  {
  public:
    void ExportToLuaState(
      LuaPlus::LuaState*
    ) override
    {}
    void UpdateLuaState(
      LuaPlus::LuaState*
    ) override
    {}
    void CancelExport(
      LuaPlus::LuaState*
    ) override
    {}
    int AssignNextOrdinal() override
    {
      return 0;
    }
    moho::RBlueprint* GetBlueprintFromOrdinal(
      int
    ) const override
    {
      return nullptr;
    }
    const moho::SRuleFootprintsBlueprint* GetFootprints() const override
    {
      return nullptr;
    }
    const moho::SNamedFootprint* FindFootprint(
      const moho::SFootprint&,
      const char*
    ) const override
    {
      return nullptr;
    }
    const moho::RRuleGameRulesBlueprintMap& GetUnitBlueprints() override
    {
      return mUnitBlueprints;
    }
    void AddUnitBlueprint(
      const char* const id,
      moho::RUnitBlueprint* const bp
    )
    {
      mUnitBlueprints[fa::string(id)] = bp;
    }
    const moho::RRuleGameRulesBlueprintMap& GetPropBlueprints() override
    {
      return mEmpty;
    }
    const moho::RRuleGameRulesBlueprintMap& GetProjectileBlueprints() override
    {
      return mEmpty;
    }
    const moho::RRuleGameRulesBlueprintMap& GetMeshBlueprints() override
    {
      return mEmpty;
    }
    moho::REntityBlueprint* GetEntityBlueprint(
      const moho::RResId&
    ) override
    {
      return nullptr;
    }
    moho::RUnitBlueprint* GetUnitBlueprint(
      const moho::RResId&
    ) override
    {
      return nullptr;
    }
    moho::RPropBlueprint* GetPropBlueprint(
      const moho::RResId&
    ) override
    {
      return nullptr;
    }
    moho::RMeshBlueprint* GetMeshBlueprint(
      const moho::RResId&
    ) override
    {
      return nullptr;
    }
    moho::RProjectileBlueprint* GetProjectileBlueprint(
      const moho::RResId&
    ) override
    {
      return nullptr;
    }
    moho::REmitterBlueprint* GetEmitterBlueprint(
      const moho::RResId&
    ) override
    {
      return nullptr;
    }
    moho::RBeamBlueprint* GetBeamBlueprint(
      const moho::RResId&
    ) override
    {
      return mBeamBp;
    }
    void SetBeamBlueprint(
      moho::RBeamBlueprint* const bp
    ) noexcept
    {
      mBeamBp = bp;
    }
    moho::RTrailBlueprint* GetTrailBlueprint(
      const moho::RResId&
    ) override
    {
      return nullptr;
    }
    moho::REffectBlueprint* GetEffectBlueprint(
      const moho::RResId&
    ) override
    {
      return nullptr;
    }
    unsigned int GetUnitCount() const override
    {
      return 0u;
    }
    const moho::EntityCategorySet* GetEntityCategory(
      const char*
    ) const override
    {
      return nullptr;
    }
    moho::EntityCategorySet ParseEntityCategory(
      const char*
    ) const override
    {
      return {};
    }
    void UpdateChecksum(
      void*,
      void*
    ) override
    {}

  private:
    moho::RRuleGameRulesBlueprintMap mEmpty;
    moho::RRuleGameRulesBlueprintMap mUnitBlueprints;
    moho::RBeamBlueprint* mBeamBp = nullptr;
  };
} // namespace

TEST(
  EffectHosting,
  ClientEffectsEndBeatRebasesAcrossLeadStopUnledAndDeath
)
{
  using scfa::remote::client::CClientEffects;
  using scfa::remote::client::CSyncRebuilder;
  using scfa::remote::client::RebaseOwnEffects;
  using scfa::remote::client::SHostedEffectSpan;
  using scfa::remote::client::TransformPair;

  const auto yawQuat = [](const float radians) {
    return moho::math::Quaternionf(std::cos(radians * 0.5f), 0.0f, std::sin(radians * 0.5f), 0.0f);
  };
  const auto poseAt = [&](const float x, const float z, const float yaw) {
    return VTransform(moho::math::Vector3f(x, 0.0f, z), yawQuat(yaw));
  };
  constexpr float kHalfPi = 1.57079632679f;
  // Real army encoding (`IsArmyUnitId`): bits [27:20] hold the army index.
  constexpr std::uint32_t kOwnId = 0x00000001u;   // army 0
  constexpr std::uint32_t kEnemyId = 0x00100002u; // army 1

  CStubRules rules;
  moho::RBeamBlueprint beamBp{};
  rules.SetBeamBlueprint(&beamBp);
  moho::RResId bpResId{};
  scfa::STR_InitFilename(&bpResId.name, "/units/uel0201/uel0201_unit.bp");
  moho::RUnitBlueprint unitBp(&rules, bpResId);
  scfa::remote::wire::SFrameCodec codec;
  CSyncRebuilder rebuilder(codec, {}, {});
  rebuilder.SetContent({&unitBp}, {});

  auto makeRec = [&](const std::uint32_t id, const std::uint8_t army, const float x, const float z) {
    scfa::remote::wire::SEntityRecord rec;
    rec.id = id;
    rec.isUnit = true;
    rec.army = army;
    rec.blueprint = 0u;
    rec.farPosition = true;
    rec.farValue = {x, 0.0f, z};
    rec.yawOnly = true; // `UnpackQuaternion(0)` is NOT identity; yaw-only 0 encodes yaw = 0 cleanly
    rec.orientation = 0u;
    rec.appearance.impact = (id == kOwnId) ? 0.5f : 1.0f;
    return rec;
  };
  auto applyFrame = [&](const std::uint32_t beat, const bool ownAlive, const float ownX, const float enemyX = 40.0f) {
    scfa::remote::wire::SViewFrame frame;
    frame.beat = beat;
    if (ownAlive) {
      frame.entities.push_back(makeRec(kOwnId, 0u, ownX, 2.0f));
    }
    frame.entities.push_back(makeRec(kEnemyId, 1u, enemyX, 30.0f));
    moho::SSyncData sync;
    ASSERT_TRUE(rebuilder.ApplyFrame(std::move(frame), 0u, sync));
  };

  // Beat 10 -> 11: data step for own unit is (+1.5, 0, 0), distinct from every lead/display step below.
  applyFrame(10u, true, 10.0f);
  applyFrame(11u, true, 11.5f);

  const auto holds = [&](const std::int32_t entity, const bool orRemoved) {
    if (entity < 0) {
      return false;
    }
    CSyncRebuilder::SHeldView view;
    return rebuilder.FindHeld(static_cast<std::uint32_t>(entity), orRemoved, view) && view.data != nullptr;
  };
  scfa::remote::client::SEffectHostWorld world;
  world.cameras = [](fa::vector<moho::GeomCamera3>& out) {
    out.push_back(moho::GeomCamera3{});
  };
  CClientEffects effects(rules, rebuilder, holds, world);
  std::vector<std::uint32_t> endedIds;
  effects.SetEndedHandler([&](const std::uint32_t id) {
    endedIds.push_back(id);
  });

  bool leadEnabled = true;
  VTransform leadLast = poseAt(14.0f, 5.0f, kHalfPi); // facing +X, step (+3.0, 0, 0)
  VTransform leadCur = poseAt(17.0f, 5.0f, kHalfPi);
  effects.SetLead([&](const std::uint32_t id, const std::uint32_t, VTransform& last, VTransform& cur) {
    if (!leadEnabled || id != kOwnId) {
      return false;
    }
    last = leadLast;
    cur = leadCur;
    return true;
  });

  const std::vector<scfa::remote::wire::SGridSlot> emptyGrids;
  effects.BeginBeat(11u, 11u, 0, emptyGrids);

  // Effect 1: single-entity beam on own unit (`BEAM_LENGTH` = 5.0 via `SetFloat`, not `values[5]`).
  scfa::remote::wire::SEffectLaneOp beamOp;
  beamOp.op = moho::EEffectOp::CreateBeam;
  beamOp.entity = static_cast<std::int32_t>(kOwnId);
  beamOp.bone = 0;
  beamOp.army = 0;
  beamOp.values = {0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 5.0f, -1.0f, 0.5f, 5.0f};
  ASSERT_TRUE(effects.Create(1u, beamOp, nullptr, nullptr));
  scfa::remote::wire::SEffectLaneOp lenOp;
  lenOp.op = moho::EEffectOp::SetFloat;
  lenOp.param = moho::BEAM_LENGTH;
  lenOp.values = {5.0f};
  effects.Change(1u, lenOp);

  // Effect 2: own emitter configured through public `Change` ops (tests `velocityScale == 0.5f` from wire `impact`).
  scfa::remote::wire::SEffectLaneOp ownEmitOp;
  ownEmitOp.op = moho::EEffectOp::CreateEmitterOnEntity;
  ownEmitOp.entity = static_cast<std::int32_t>(kOwnId);
  ownEmitOp.army = 0;
  ASSERT_TRUE(effects.Create(2u, ownEmitOp, nullptr, nullptr));
  auto setFloat = [&](const std::uint32_t id, const int param, const float val) {
    scfa::remote::wire::SEffectLaneOp op;
    op.op = moho::EEffectOp::SetFloat;
    op.param = param;
    op.values = {val};
    effects.Change(id, op);
  };
  setFloat(2u, moho::EFFECT_LIFETIME, -1.0f);
  setFloat(2u, moho::EFFECT_REPEATTIME, 100.0f);
  setFloat(2u, moho::EFFECT_FRAMECOUNT, 1.0f);
  setFloat(2u, moho::EFFECT_TEXTURE_STRIPCOUNT, 1.0f);
  setFloat(2u, moho::EFFECT_INTERPOLATE_EMISSION, 1.0f);
  scfa::remote::wire::SEffectLaneOp rateOp;
  rateOp.op = moho::EEffectOp::SetCurve;
  rateOp.param = moho::EMITTER_EMITRATE_CURVE;
  rateOp.values = {0.0f, 0.0f, 100.0f, 2.0f, 0.0f, 2.0f, 0.0f};
  effects.Change(2u, rateOp);

  // Effect 3: two-entity beam from enemy (`start`) to own unit (`end`) -> only `beamEnd == true` span recorded.
  scfa::remote::wire::SEffectLaneOp pairOp;
  pairOp.op = moho::EEffectOp::AttachBeamEntityToEntity;
  pairOp.entity = static_cast<std::int32_t>(kEnemyId);
  pairOp.bone = 0;
  pairOp.entity2 = static_cast<std::int32_t>(kOwnId);
  pairOp.bone2 = 0;
  pairOp.army = 1;
  const std::string beamBpName = "test_beam";
  ASSERT_TRUE(effects.Create(3u, pairOp, &beamBpName, nullptr));

  // Effect 4: enemy-only emitter -> must never produce a span for focus army 0.
  scfa::remote::wire::SEffectLaneOp enemyEmitOp;
  enemyEmitOp.op = moho::EEffectOp::CreateEmitterOnEntity;
  enemyEmitOp.entity = static_cast<std::int32_t>(kEnemyId);
  enemyEmitOp.army = 1;
  ASSERT_TRUE(effects.Create(4u, enemyEmitOp, nullptr, nullptr));
  setFloat(4u, moho::EFFECT_LIFETIME, -1.0f);
  setFloat(4u, moho::EFFECT_REPEATTIME, 100.0f);
  setFloat(4u, moho::EFFECT_FRAMECOUNT, 1.0f);
  setFloat(4u, moho::EFFECT_TEXTURE_STRIPCOUNT, 1.0f);
  rateOp.values = {0.0f, 0.0f, 100.0f, 1.0f, 0.0f, 1.0f, 0.0f};
  effects.Change(4u, rateOp);

  moho::SSyncData emitted11;
  emitted11.mCurBeat = 11;
  effects.EndBeat(&emitted11);
  const std::vector<SHostedEffectSpan> spans11 = effects.TakeLastSpans();

  ASSERT_TRUE(emitted11.mParticleBuffer);
  const auto* const srcBuf = static_cast<const moho::SParticleBuffer*>(emitted11.mParticleBuffer.get());
  ASSERT_EQ(srcBuf->mBeams.size(), 2u);
  ASSERT_EQ(srcBuf->mParticles.size(), 3u);
  ASSERT_EQ(spans11.size(), 3u);

  const SHostedEffectSpan* beamSpan = nullptr;
  const SHostedEffectSpan* emitterSpan = nullptr;
  const SHostedEffectSpan* beamEndSpan = nullptr;
  for (const SHostedEffectSpan& s : spans11) {
    EXPECT_EQ(s.entityId, kOwnId) << "enemy unit must not produce a span";
    EXPECT_TRUE(s.hasData);
    EXPECT_NEAR(s.bakedLast.pos_.x, 14.0f, 1e-4f);
    EXPECT_NEAR(s.bakedCur.pos_.x, 17.0f, 1e-4f);
    EXPECT_NEAR(s.dataLast.pos_.x, 10.0f, 1e-4f);
    EXPECT_NEAR(s.dataCur.pos_.x, 11.5f, 1e-4f);
    if (s.beamEnd) {
      beamEndSpan = &s;
    } else if (s.beamCount > 0u) {
      beamSpan = &s;
    } else if (s.particleCount > 0u) {
      emitterSpan = &s;
    }
  }
  ASSERT_NE(beamSpan, nullptr);
  ASSERT_NE(emitterSpan, nullptr);
  ASSERT_NE(beamEndSpan, nullptr);
  ASSERT_EQ(emitterSpan->particleCount, 2u);
  EXPECT_NEAR(emitterSpan->velocityScale, 0.5f, 1e-5f);
  EXPECT_NEAR(beamSpan->velocityScale, 0.5f, 1e-5f);
  // Second own particle must carry non-zero `mInterop == 0.5f` so `velocityScale` is actually exercised below.
  const std::size_t ownP1 = emitterSpan->firstParticle + 1u;
  ASSERT_NEAR(srcBuf->mParticles[ownP1].mInterop, 0.5f, 1e-4f);
  // Identify the enemy particle index (the one outside `[firstParticle, firstParticle + particleCount)`).
  std::size_t enemyParticleIdx = srcBuf->mParticles.size();
  for (std::size_t i = 0; i < srcBuf->mParticles.size(); ++i) {
    if (i < emitterSpan->firstParticle || i >= emitterSpan->firstParticle + emitterSpan->particleCount) {
      enemyParticleIdx = i;
      break;
    }
  }
  ASSERT_LT(enemyParticleIdx, srcBuf->mParticles.size());

  const std::size_t singleIdx = beamSpan->firstBeam;
  const std::size_t pairIdx = beamEndSpan->firstBeam;
  ASSERT_FALSE(srcBuf->mBeams[singleIdx].mFromStart);
  ASSERT_TRUE(srcBuf->mBeams[pairIdx].mFromStart);

  const std::unordered_map<std::uint32_t, TransformPair> empty;
  // Asymmetric display pose: facing +Z, step (0, 0, +4.0) -> swapping Cur/Last or applying one delta fails loudly.
  const VTransform dispLast = poseAt(20.0f, 8.0f, 0.0f);
  const VTransform dispCur = poseAt(20.0f, 12.0f, 0.0f);
  // Antipodal quaternions `-q` represent the same rotation and must produce identical results.
  VTransform dispLastNeg = dispLast;
  dispLastNeg.orient_ =
    moho::math::Quaternionf(-dispLast.orient_.w, -dispLast.orient_.x, -dispLast.orient_.y, -dispLast.orient_.z);
  VTransform dispCurNeg = dispCur;
  dispCurNeg.orient_ =
    moho::math::Quaternionf(-dispCur.orient_.w, -dispCur.orient_.x, -dispCur.orient_.y, -dispCur.orient_.z);

  auto verifyLedBeam = [&](const std::unordered_map<std::uint32_t, TransformPair>& ledMap) {
    moho::SParticleBuffer buf = *srcBuf;
    std::shared_ptr<const moho::SParticleBuffer> lastBeams;
    RebaseOwnEffects(buf, 11, spans11, ledMap, empty, empty, {}, lastBeams, 11);
    const auto checkBeams = [&](const moho::SParticleBuffer& b) {
      EXPECT_FALSE(b.mBeams[singleIdx].mFromStart);
      EXPECT_NEAR(b.mBeams[singleIdx].mCurStart.pos_.x, 20.0f, 1e-4f);
      EXPECT_NEAR(b.mBeams[singleIdx].mCurStart.pos_.z, 8.0f, 1e-4f);
      EXPECT_NEAR(b.mBeams[singleIdx].mLastStart.pos_.x, 20.0f, 1e-4f);
      EXPECT_NEAR(b.mBeams[singleIdx].mLastStart.pos_.z, 12.0f, 1e-4f);
      // Single-entity beam length 5.0 rotated from +X (baked) to +Z (displayed).
      EXPECT_NEAR(b.mBeams[singleIdx].mCurEnd.pos_.x, 20.0f, 1e-4f);
      EXPECT_NEAR(b.mBeams[singleIdx].mCurEnd.pos_.z, 13.0f, 1e-4f);
      EXPECT_NEAR(b.mBeams[singleIdx].mLastEnd.pos_.x, 20.0f, 1e-4f);
      EXPECT_NEAR(b.mBeams[singleIdx].mLastEnd.pos_.z, 17.0f, 1e-4f);
      // Two-entity beam: enemy start stays at (40, 0, 30); own end follows display poses.
      EXPECT_TRUE(b.mBeams[pairIdx].mFromStart);
      EXPECT_NEAR(b.mBeams[pairIdx].mCurStart.pos_.x, 40.0f, 1e-4f);
      EXPECT_NEAR(b.mBeams[pairIdx].mCurStart.pos_.z, 30.0f, 1e-4f);
      EXPECT_NEAR(b.mBeams[pairIdx].mLastStart.pos_.x, 40.0f, 1e-4f);
      EXPECT_NEAR(b.mBeams[pairIdx].mLastStart.pos_.z, 30.0f, 1e-4f);
      EXPECT_NEAR(b.mBeams[pairIdx].mCurEnd.pos_.x, 20.0f, 1e-4f);
      EXPECT_NEAR(b.mBeams[pairIdx].mCurEnd.pos_.z, 8.0f, 1e-4f);
      EXPECT_NEAR(b.mBeams[pairIdx].mLastEnd.pos_.x, 20.0f, 1e-4f);
      EXPECT_NEAR(b.mBeams[pairIdx].mLastEnd.pos_.z, 12.0f, 1e-4f);
    };
    checkBeams(buf);
    ASSERT_TRUE(lastBeams);
    checkBeams(*lastBeams);
    // Own particle 1 has `mInterop == 0.5f` and wire `velocityScale == 0.5f` -> t = 0.25 -> (20, 0, 9).
    // Without `velocityScale` it would land at z = 10.0f.
    EXPECT_NEAR(buf.mParticles[ownP1].mPos.x, 20.0f, 1e-4f);
    EXPECT_NEAR(buf.mParticles[ownP1].mPos.z, 9.0f, 1e-4f);
    // Enemy particle must stay untouched at (40, 0, 30).
    EXPECT_NEAR(buf.mParticles[enemyParticleIdx].mPos.x, 40.0f, 1e-4f);
    EXPECT_NEAR(buf.mParticles[enemyParticleIdx].mPos.z, 30.0f, 1e-4f);
  };
  verifyLedBeam({{kOwnId, {dispLast, dispCur}}});
  verifyLedBeam({{kOwnId, {dispLastNeg, dispCurNeg}}});

  // 2) `stillLed` distinct from BOTH `baked` and `data` -> proves `stillLed` rebases to itself (not `continue` or
  // `data`).
  {
    moho::SParticleBuffer buf = *srcBuf;
    std::shared_ptr<const moho::SParticleBuffer> lastBeams;
    const std::unordered_map<std::uint32_t, TransformPair> stillLed{
      {kOwnId, {poseAt(16.0f, 6.0f, 0.0f), poseAt(16.5f, 6.0f, 0.0f)}},
    };
    const std::unordered_map<std::uint32_t, TransformPair> laggingData{
      {kOwnId, {poseAt(10.0f, 2.0f, 0.0f), poseAt(11.5f, 2.0f, 0.0f)}},
    };
    RebaseOwnEffects(buf, 11, spans11, empty, stillLed, laggingData, {}, lastBeams, -1);
    EXPECT_NEAR(buf.mBeams[singleIdx].mCurStart.pos_.x, 16.0f, 1e-4f);
    EXPECT_NEAR(buf.mBeams[singleIdx].mCurStart.pos_.z, 6.0f, 1e-4f);
    EXPECT_NEAR(buf.mBeams[singleIdx].mLastStart.pos_.x, 16.5f, 1e-4f);
    EXPECT_NEAR(buf.mBeams[singleIdx].mLastStart.pos_.z, 6.0f, 1e-4f);
    EXPECT_NEAR(buf.mBeams[singleIdx].mCurEnd.pos_.x, 16.0f, 1e-4f);
    EXPECT_NEAR(buf.mBeams[singleIdx].mCurEnd.pos_.z, 11.0f, 1e-4f);
    EXPECT_NEAR(buf.mBeams[singleIdx].mLastEnd.pos_.x, 16.5f, 1e-4f);
    EXPECT_NEAR(buf.mBeams[singleIdx].mLastEnd.pos_.z, 11.0f, 1e-4f);
  }

  // 3) `dataTransforms` DISTINCT from `span.dataLast/dataCur` (step +4.5 != baked +3.0) -> deleting branch fails!
  {
    moho::SParticleBuffer buf = *srcBuf;
    std::shared_ptr<const moho::SParticleBuffer> lastBeams;
    const std::unordered_map<std::uint32_t, TransformPair> data{
      {kOwnId, {poseAt(30.0f, 1.0f, 0.0f), poseAt(34.5f, 1.0f, 0.0f)}},
    };
    RebaseOwnEffects(buf, 11, spans11, empty, empty, data, {}, lastBeams, -1);
    EXPECT_NEAR(buf.mBeams[singleIdx].mCurStart.pos_.x, 30.0f, 1e-4f);
    EXPECT_NEAR(buf.mBeams[singleIdx].mCurStart.pos_.z, 1.0f, 1e-4f);
    EXPECT_NEAR(buf.mBeams[singleIdx].mLastStart.pos_.x, 34.5f, 1e-4f);
    EXPECT_NEAR(buf.mBeams[singleIdx].mLastStart.pos_.z, 1.0f, 1e-4f);
    EXPECT_NEAR(buf.mBeams[singleIdx].mCurEnd.pos_.x, 30.0f, 1e-4f);
    EXPECT_NEAR(buf.mBeams[singleIdx].mCurEnd.pos_.z, 6.0f, 1e-4f);
    EXPECT_NEAR(buf.mBeams[singleIdx].mLastEnd.pos_.x, 34.5f, 1e-4f);
    EXPECT_NEAR(buf.mBeams[singleIdx].mLastEnd.pos_.z, 6.0f, 1e-4f);
  }

  // 4) Fallback when absent from all maps -> lands on `span.dataLast/dataCur` (10 -> 11.5, z=2, yaw=0).
  {
    moho::SParticleBuffer buf = *srcBuf;
    std::shared_ptr<const moho::SParticleBuffer> lastBeams;
    RebaseOwnEffects(buf, 11, spans11, empty, empty, empty, {}, lastBeams, -1);
    EXPECT_NEAR(buf.mBeams[singleIdx].mCurStart.pos_.x, 10.0f, 1e-4f);
    EXPECT_NEAR(buf.mBeams[singleIdx].mCurStart.pos_.z, 2.0f, 1e-4f);
    EXPECT_NEAR(buf.mBeams[singleIdx].mLastStart.pos_.x, 11.5f, 1e-4f);
    EXPECT_NEAR(buf.mBeams[singleIdx].mLastStart.pos_.z, 2.0f, 1e-4f);
    EXPECT_NEAR(buf.mBeams[singleIdx].mCurEnd.pos_.x, 10.0f, 1e-4f);
    EXPECT_NEAR(buf.mBeams[singleIdx].mCurEnd.pos_.z, 7.0f, 1e-4f);
    EXPECT_NEAR(buf.mBeams[singleIdx].mLastEnd.pos_.x, 11.5f, 1e-4f);
    EXPECT_NEAR(buf.mBeams[singleIdx].mLastEnd.pos_.z, 7.0f, 1e-4f);
  }

  // 5) Catch-up beat with empty `mBeams` + populated `lastBeams`: mismatch leaves untouched; match rebases both beams.
  {
    auto kept = std::make_shared<moho::SParticleBuffer>();
    kept->mBeams = srcBuf->mBeams;
    std::shared_ptr<const moho::SParticleBuffer> lastBeams = kept;
    moho::SParticleBuffer emptyBeamsBuf;
    const std::unordered_map<std::uint32_t, TransformPair> ledMap{{kOwnId, {dispLast, dispCur}}};

    RebaseOwnEffects(emptyBeamsBuf, 10, spans11, ledMap, empty, empty, {}, lastBeams, 11);
    EXPECT_EQ(lastBeams.get(), kept.get());
    EXPECT_NEAR(lastBeams->mBeams[singleIdx].mCurStart.pos_.x, 14.0f, 1e-4f);

    RebaseOwnEffects(emptyBeamsBuf, 11, spans11, ledMap, empty, empty, {}, lastBeams, 11);
    EXPECT_NE(lastBeams.get(), kept.get());
    EXPECT_NEAR(lastBeams->mBeams[singleIdx].mCurStart.pos_.x, 20.0f, 1e-4f);
    EXPECT_NEAR(lastBeams->mBeams[singleIdx].mCurStart.pos_.z, 8.0f, 1e-4f);
    EXPECT_NEAR(lastBeams->mBeams[singleIdx].mLastStart.pos_.x, 20.0f, 1e-4f);
    EXPECT_NEAR(lastBeams->mBeams[singleIdx].mLastStart.pos_.z, 12.0f, 1e-4f);
    EXPECT_NEAR(lastBeams->mBeams[singleIdx].mCurEnd.pos_.x, 20.0f, 1e-4f);
    EXPECT_NEAR(lastBeams->mBeams[singleIdx].mCurEnd.pos_.z, 13.0f, 1e-4f);
    EXPECT_NEAR(lastBeams->mBeams[singleIdx].mLastEnd.pos_.x, 20.0f, 1e-4f);
    EXPECT_NEAR(lastBeams->mBeams[singleIdx].mLastEnd.pos_.z, 17.0f, 1e-4f);
    EXPECT_NEAR(lastBeams->mBeams[pairIdx].mCurStart.pos_.x, 40.0f, 1e-4f);
    EXPECT_NEAR(lastBeams->mBeams[pairIdx].mLastStart.pos_.x, 40.0f, 1e-4f);
    EXPECT_NEAR(lastBeams->mBeams[pairIdx].mCurEnd.pos_.z, 8.0f, 1e-4f);
    EXPECT_NEAR(lastBeams->mBeams[pairIdx].mLastEnd.pos_.z, 12.0f, 1e-4f);
  }

  // Beat 12: `BeginBeat` refresh-loop runs with NON-EMPTY `mTargets` and updates `baked*` to the new lead pose.
  applyFrame(12u, true, 12.5f);
  leadLast = poseAt(18.0f, 3.0f, 0.0f);
  leadCur = poseAt(18.0f, 4.5f, 0.0f);
  effects.BeginBeat(12u, 12u, 0, emptyGrids);
  EXPECT_EQ(effects.Counts().ledTargets, 1u);
  moho::SSyncData emitted12;
  emitted12.mCurBeat = 12;
  effects.EndBeat(&emitted12);
  const std::vector<SHostedEffectSpan> spans12 = effects.TakeLastSpans();
  ASSERT_EQ(spans12.size(), 3u);
  for (const SHostedEffectSpan& s : spans12) {
    EXPECT_EQ(s.entityId, kOwnId);
    EXPECT_TRUE(s.hasData);
    EXPECT_NEAR(s.bakedLast.pos_.x, 18.0f, 1e-4f);
    EXPECT_NEAR(s.bakedLast.pos_.z, 3.0f, 1e-4f);
    EXPECT_NEAR(s.bakedCur.pos_.x, 18.0f, 1e-4f);
    EXPECT_NEAR(s.bakedCur.pos_.z, 4.5f, 1e-4f);
    EXPECT_NEAR(s.dataLast.pos_.x, 11.5f, 1e-4f);
    EXPECT_NEAR(s.dataCur.pos_.x, 12.5f, 1e-4f);
  }

  // Beat 13: `led -> unled` through `BeginBeat` -> `hasData == false`, `baked* == data*`.
  leadEnabled = false;
  applyFrame(13u, true, 13.5f);
  effects.BeginBeat(13u, 13u, 0, emptyGrids);
  moho::SSyncData emitted13;
  emitted13.mCurBeat = 13;
  effects.EndBeat(&emitted13);
  const std::vector<SHostedEffectSpan> spans13 = effects.TakeLastSpans();
  ASSERT_EQ(spans13.size(), 3u);
  for (const SHostedEffectSpan& s : spans13) {
    EXPECT_EQ(s.entityId, kOwnId);
    EXPECT_FALSE(s.hasData);
    EXPECT_NEAR(s.bakedLast.pos_.x, 12.5f, 1e-4f);
    EXPECT_NEAR(s.bakedCur.pos_.x, 13.5f, 1e-4f);
  }

  // Beat 14: observer (`focusArmy = -1`) while `kOwnId` is STILL ALIVE (unled) -> emits no spans.
  applyFrame(14u, true, 14.5f);
  effects.BeginBeat(14u, 14u, -1, emptyGrids);
  moho::SSyncData emitted14;
  emitted14.mCurBeat = 14;
  effects.EndBeat(&emitted14);
  EXPECT_TRUE(effects.TakeLastSpans().empty());

  // Beat 15: real death through `CSyncRebuilder::ApplyFrame` -> own-source effects (1, 2) end; enemy-source (3, 4)
  // survive (`CEfxBeam::Update` checks `sourceEntity.Dying()` only, not `endEntity.Dying()`).
  applyFrame(15u, false, 14.5f, 41.0f);
  effects.BeginBeat(15u, 15u, 0, emptyGrids);
  moho::SSyncData emitted15;
  emitted15.mCurBeat = 15;
  effects.EndBeat(&emitted15);
  EXPECT_EQ(effects.Alive(), 2u);
  ASSERT_EQ(endedIds.size(), 2u);
  const bool ended12 = (endedIds[0] == 1u && endedIds[1] == 2u) || (endedIds[0] == 2u && endedIds[1] == 1u);
  EXPECT_TRUE(ended12);
  EXPECT_FALSE(effects.Hosts(1u));
  EXPECT_FALSE(effects.Hosts(2u));
  EXPECT_TRUE(effects.Hosts(3u));
  EXPECT_TRUE(effects.Hosts(4u));
}

TEST(
  EffectHosting,
  KeepBeamsFromPacketIsolatesBeamsAndHandlesCatchupAndEmpty
)
{
  using scfa::remote::client::KeepBeamsFromPacket;
  using scfa::remote::client::RebaseOwnEffects;
  using scfa::remote::client::SHostedEffectSpan;
  using scfa::remote::client::TransformPair;

  const auto at = [](const float x) {
    return VTransform(moho::math::Vector3f(x, 0.0f, 0.0f), moho::math::Quaternionf(1.0f, 0.0f, 0.0f, 0.0f));
  };

  std::shared_ptr<const moho::SParticleBuffer> lastBeams;
  std::int32_t lastBeamsBeat = -1;

  // Normal beat: saves only `mBeams` (never pins `mParticles`/`mTrails`) and leaves `packet.mBeams` intact.
  auto buf = std::make_shared<moho::SParticleBuffer>();
  buf->mParticles.emplace_back();
  buf->mTrails.emplace_back();
  moho::SWorldBeam beam;
  beam.mFromStart = false;
  beam.mCurStart = at(10.0f);
  beam.mLastStart = at(12.0f);
  beam.mCurEnd = at(15.0f);
  beam.mLastEnd = at(17.0f);
  buf->mBeams.push_back(beam);

  moho::SSyncData normal;
  normal.mCurBeat = 42;
  normal.mAdvanced = true;
  normal.mParticleBuffer = buf;
  KeepBeamsFromPacket(normal, lastBeams, lastBeamsBeat);
  ASSERT_TRUE(lastBeams);
  EXPECT_EQ(lastBeamsBeat, 42);
  EXPECT_NE(lastBeams.get(), buf.get());
  EXPECT_EQ(lastBeams->mBeams.size(), 1u);
  EXPECT_TRUE(lastBeams->mParticles.empty());
  EXPECT_TRUE(lastBeams->mTrails.empty());
  EXPECT_EQ(buf->mBeams.size(), 1u);

  // Catch-up beat (`!mAdvanced`): copies `mBeams` into `lastBeams`, clears `packet.mBeams`, and feeds
  // `RebaseOwnEffects`.
  moho::SSyncData catchup;
  catchup.mCurBeat = 43;
  catchup.mAdvanced = false;
  catchup.mParticleBuffer = buf;
  KeepBeamsFromPacket(catchup, lastBeams, lastBeamsBeat);
  ASSERT_TRUE(lastBeams);
  EXPECT_EQ(lastBeamsBeat, 43);
  EXPECT_TRUE(buf->mBeams.empty());
  EXPECT_EQ(lastBeams->mBeams.size(), 1u);
  EXPECT_TRUE(lastBeams->mParticles.empty());
  EXPECT_TRUE(lastBeams->mTrails.empty());

  const std::vector<SHostedEffectSpan> spans{
    {.entityId = 1, .firstBeam = 0, .beamCount = 1, .bakedLast = at(10.0f), .bakedCur = at(12.0f)},
  };
  const std::unordered_map<std::uint32_t, TransformPair> led{{1, {at(20.0f), at(23.0f)}}};
  const std::unordered_map<std::uint32_t, TransformPair> empty;
  RebaseOwnEffects(*buf, 43, spans, led, empty, empty, {}, lastBeams, lastBeamsBeat);
  EXPECT_NEAR(lastBeams->mBeams[0].mCurStart.pos_.x, 20.0f, 1e-4f);
  EXPECT_NEAR(lastBeams->mBeams[0].mLastStart.pos_.x, 23.0f, 1e-4f);
  EXPECT_NEAR(lastBeams->mBeams[0].mCurEnd.pos_.x, 25.0f, 1e-4f);
  EXPECT_NEAR(lastBeams->mBeams[0].mLastEnd.pos_.x, 28.0f, 1e-4f);

  // Empty beams clears `lastBeams` and resets `lastBeamsBeat`.
  moho::SSyncData emptyBeams;
  emptyBeams.mCurBeat = 44;
  emptyBeams.mAdvanced = true;
  emptyBeams.mParticleBuffer = buf; // `buf->mBeams` was cleared above
  KeepBeamsFromPacket(emptyBeams, lastBeams, lastBeamsBeat);
  EXPECT_FALSE(lastBeams);
  EXPECT_EQ(lastBeamsBeat, -1);

  // Null `mParticleBuffer` also resets `lastBeams` / `lastBeamsBeat`.
  lastBeams = buf;
  lastBeamsBeat = 44;
  moho::SSyncData noBuf;
  noBuf.mCurBeat = 45;
  KeepBeamsFromPacket(noBuf, lastBeams, lastBeamsBeat);
  EXPECT_FALSE(lastBeams);
  EXPECT_EQ(lastBeamsBeat, -1);
}

TEST(
  EffectHosting,
  ServerViewClientHostsEffectsAppliesLeadAndKeepsRemoved
)
{
  using scfa::remote::client::CServerViewClient;
  using scfa::remote::client::SServerGameInfo;
  using scfa::remote::client::SViewMessage;
  using scfa::remote::wire::BitWriter;
  using scfa::remote::wire::EncodeFrame;
  using scfa::remote::wire::SEntityRecord;
  using scfa::remote::wire::SFrameCodec;
  using scfa::remote::wire::SViewFrame;

  const auto at = [](const float x) {
    return VTransform(moho::math::Vector3f(x, 0.0f, 0.0f), moho::math::Quaternionf(1.0f, 0.0f, 0.0f, 0.0f));
  };
  const auto pushVarint = [](std::vector<std::uint8_t>& out, std::uint32_t value) {
    while (value >= 0x80u) {
      out.push_back(static_cast<std::uint8_t>((value & 0x7Fu) | 0x80u));
      value >>= 7u;
    }
    out.push_back(static_cast<std::uint8_t>(value));
  };
  const auto encodeEmitterOp = [&](const moho::EEffectOp op, const std::uint32_t id, const std::int32_t entity) {
    std::vector<std::uint8_t> lane;
    lane.push_back(0u); // 0 blueprint names
    lane.push_back(0u); // 0 texture names
    lane.push_back(static_cast<std::uint8_t>(op));
    pushVarint(lane, id);
    pushVarint(lane, static_cast<std::uint32_t>(entity + 1)); // int encoded as value + 1
    pushVarint(lane, 0u);                                     // blueprint = none
    pushVarint(lane, 1u);                                     // army 0 encoded as 0 + 1
    return lane;
  };
  const auto encodeFrame = [](const SViewFrame& frame, const SViewFrame* const baseline, const SFrameCodec& codec) {
    BitWriter writer;
    EXPECT_TRUE(EncodeFrame(frame, baseline, codec, writer));
    const std::span<const std::uint8_t> bytes = writer.Bytes();
    return std::vector<std::uint8_t>(bytes.begin(), bytes.end());
  };

  constexpr std::uint32_t kOwnUnitId = 0x00000001u; // army 0 unit
  constexpr std::uint32_t kPropId = 0x20000001u;    // non-unit entity (needs no unit blueprint)

  CStubRules rules;
  moho::RResId bpResId{};
  scfa::STR_InitFilename(&bpResId.name, "/units/uel0201/uel0201_unit.bp");
  moho::RUnitBlueprint unitBp(&rules, bpResId);
  rules.AddUnitBlueprint("/units/uel0201/uel0201_unit.bp", &unitBp);

  SServerGameInfo info;
  info.army = 0;
  info.fogOfWar = false;
  CServerViewClient views(rules, info);
  const std::vector<std::string> bpNames{"/units/uel0201/uel0201_unit.bp"};
  scfa::remote::wire::SContentTables tables;
  tables.blueprints = scfa::remote::wire::COrdinalTable::Build(bpNames);
  ASSERT_TRUE(views.UseServerContent(rules, tables));

  int leadCallsBefore = 0;
  int leadCallsAfter = 0;
  // Calling `SetEffectLead` BEFORE `HostEffects` must carry into `mHosted` when `HostEffects` runs.
  views.SetEffectLead([&](const std::uint32_t id, const std::uint32_t, VTransform& last, VTransform& cur) {
    if (id != kOwnUnitId) {
      return false;
    }
    ++leadCallsBefore;
    last = at(14.0f);
    cur = at(15.0f);
    return true;
  });

  scfa::remote::client::SEffectHostWorld world;
  world.cameras = [](fa::vector<moho::GeomCamera3>& out) {
    out.push_back(moho::GeomCamera3{});
  };
  views.HostEffects(rules, world);
  ASSERT_NE(views.Hosted(), nullptr);

  // Beat 1: create own unit `kOwnUnitId` + prop `kPropId`, attach emitter to `kOwnUnitId`.
  SFrameCodec codec;
  SViewFrame frame1;
  frame1.frameId = 1u;
  frame1.beat = 1u;
  SEntityRecord ownUnit;
  ownUnit.id = kOwnUnitId;
  ownUnit.isUnit = true;
  ownUnit.army = 0u;
  ownUnit.blueprint = 0u;
  ownUnit.farPosition = true;
  ownUnit.farValue = {10.0f, 0.0f, 0.0f};
  ownUnit.yawOnly = true;
  ownUnit.orientation = 0u;
  frame1.entities.push_back(ownUnit);
  SEntityRecord prop;
  prop.id = kPropId;
  prop.isUnit = false;
  prop.army = 0u;
  prop.farPosition = true;
  prop.farValue = {10.0f, 0.0f, 20.0f};
  prop.yawOnly = true;
  prop.orientation = 0u;
  frame1.entities.push_back(prop);
  const std::vector<std::uint8_t> bytes1 = encodeFrame(frame1, nullptr, codec);
  const std::vector<std::uint8_t> fx1 =
    encodeEmitterOp(moho::EEffectOp::CreateEmitterOnEntity, 1u, static_cast<std::int32_t>(kOwnUnitId));
  SViewMessage view1;
  view1.beat = 1u;
  view1.ownEntities = 2u;
  view1.own = bytes1;
  view1.effects = fx1;
  moho::SSyncData pkt1;
  ASSERT_TRUE(views.Apply(view1, pkt1));
  EXPECT_EQ(leadCallsBefore, 1) << "SetEffectLead registered before HostEffects must be active";
  EXPECT_EQ(views.Hosted()->Counts().created, 1u);

  // Beat 2: remove `kPropId` and place `CreateEmitterAtEntity` on it (`KeepRemoved(true)`).
  SViewFrame frame2;
  frame2.frameId = 2u;
  frame2.beat = 2u;
  ownUnit.farValue = {11.0f, 0.0f, 0.0f};
  frame2.entities.push_back(ownUnit); // `kPropId` removed in this view
  const std::vector<std::uint8_t> bytes2 = encodeFrame(frame2, &frame1, codec);
  const std::vector<std::uint8_t> fx2 =
    encodeEmitterOp(moho::EEffectOp::CreateEmitterAtEntity, 2u, static_cast<std::int32_t>(kPropId));
  SViewMessage view2;
  view2.beat = 2u;
  view2.ownEntities = 1u;
  view2.own = bytes2;
  view2.effects = fx2;
  moho::SSyncData pkt2;
  ASSERT_TRUE(views.Apply(view2, pkt2));
  EXPECT_EQ(leadCallsBefore, 2);
  EXPECT_EQ(views.Hosted()->Counts().created, 2u)
    << "KeepRemoved(true) lets CreateEmitterAtEntity read removed kPropId";
  EXPECT_EQ(views.Hosted()->Counts().createFailed, 0u);

  // Beat 3: calling `SetEffectLead` AFTER `HostEffects` replaces the callback on the live `mHosted` instance.
  views.SetEffectLead([&](const std::uint32_t id, const std::uint32_t, VTransform& last, VTransform& cur) {
    if (id != kOwnUnitId) {
      return false;
    }
    ++leadCallsAfter;
    last = at(20.0f);
    cur = at(21.0f);
    return true;
  });
  SViewFrame frame3;
  frame3.frameId = 3u;
  frame3.beat = 3u;
  ownUnit.farValue = {12.0f, 0.0f, 0.0f};
  frame3.entities.push_back(ownUnit);
  const std::vector<std::uint8_t> bytes3 = encodeFrame(frame3, &frame2, codec);
  SViewMessage view3;
  view3.beat = 3u;
  view3.ownEntities = 1u;
  view3.own = bytes3;
  moho::SSyncData pkt3;
  ASSERT_TRUE(views.Apply(view3, pkt3));
  EXPECT_EQ(leadCallsBefore, 2);
  EXPECT_EQ(leadCallsAfter, 1) << "SetEffectLead called after HostEffects must replace mHosted's callback";
}

TEST(
  DecalSoundLanes,
  ServerViewClientKeepsOnlyAnEndTickLaterThanThePackets
)
{
  using scfa::remote::client::CServerViewClient;
  using scfa::remote::client::SServerGameInfo;
  using scfa::remote::client::SViewMessage;
  using scfa::remote::wire::BitWriter;
  using scfa::remote::wire::SDecalLane;
  using scfa::remote::wire::SDecalRecord;

  CStubRules rules;
  CServerViewClient views(rules, SServerGameInfo{});

  BitWriter writer;
  ASSERT_TRUE(scfa::remote::wire::EncodeFrame({}, nullptr, {}, writer));
  SDecalLane lane;
  // Against the packet's tick 100: later, equal, earlier, none.
  for (const std::uint32_t endTick : {101u, 100u, 99u, 0u}) {
    SDecalRecord record;
    record.object = static_cast<std::uint32_t>(lane.added.size()) + 1u;
    record.startTick = endTick;
    lane.added.push_back(record);
  }
  std::vector<std::uint8_t> decals;
  scfa::remote::wire::EncodeDecalLane(lane, decals);
  SViewMessage view;
  view.beat = 1u;
  view.own = writer.Bytes();
  view.decals = decals;
  moho::SSyncData packet;
  packet.mCurTick = 100; // the game's driver stamps it before `Apply`
  ASSERT_TRUE(views.Apply(view, packet));

  ASSERT_EQ(packet.mAddDecals.size(), 4u);
  EXPECT_EQ(packet.mAddDecals[0].mStartTick, 101u);
  EXPECT_EQ(packet.mAddDecals[1].mStartTick, 0u);
  EXPECT_EQ(packet.mAddDecals[2].mStartTick, 0u);
  EXPECT_EQ(packet.mAddDecals[3].mStartTick, 0u);
}

TEST(
  ServerViewClient,
  AsyncDecodeAppliesQueuedBeatsAndDoesNotDeadlockOnUnqueuedBeat
)
{
  using scfa::remote::client::CServerViewClient;
  using scfa::remote::client::SServerGameInfo;
  using scfa::remote::client::SViewMessage;
  using scfa::remote::wire::BitWriter;
  using scfa::remote::wire::SViewFrame;

  CStubRules rules;
  SServerGameInfo info;
  info.mapSizeX = 1024.0f;
  info.mapSizeZ = 1024.0f;
  info.army = 5;
  CServerViewClient views(rules, info);

  scfa::remote::wire::SFrameCodec codec;
  codec.position = scfa::remote::wire::SPositionQuantizer::ForMap(info.mapSizeX, info.mapSizeZ);

  scfa::remote::wire::SEntityRecord ownUnit;
  ownUnit.id = 0x00500001u;
  ownUnit.isUnit = false;
  SViewFrame own1;
  own1.frameId = 1u;
  own1.beat = 1u;
  own1.entities.push_back(ownUnit);
  BitWriter writer1;
  ASSERT_TRUE(scfa::remote::wire::EncodeFrame(own1, nullptr, codec, writer1));

  // Team frame carries a blip for army 5 (kind 3, army byte 5) which must be dropped by CViewFrameMerger.
  scfa::remote::wire::SEntityRecord ownBlip;
  ownBlip.id = 0x30500004u;
  ownBlip.isUnit = false;
  SViewFrame team1;
  team1.frameId = 1u;
  team1.beat = 1u;
  team1.entities.push_back(ownBlip);
  BitWriter teamWriter1;
  ASSERT_TRUE(scfa::remote::wire::EncodeFrame(team1, nullptr, codec, teamWriter1));

  SViewFrame own2 = own1;
  own2.frameId = 2u;
  own2.beat = 2u;
  BitWriter writer2;
  ASSERT_TRUE(scfa::remote::wire::EncodeFrame(own2, &own1, codec, writer2));

  // Before any async decoder is started, IsDecodeReady always returns true.
  EXPECT_TRUE(views.IsDecodeReady(1u));

  views.QueueDecode(1u, writer1.Bytes(), teamWriter1.Bytes());
  views.QueueDecode(2u, writer2.Bytes(), {});

  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
  while (!views.IsDecodeReady(1u) && std::chrono::steady_clock::now() < deadline) {
    std::this_thread::yield();
  }
  EXPECT_TRUE(views.IsDecodeReady(1u));

  SViewMessage view1;
  view1.beat = 1u;
  view1.own = writer1.Bytes();
  view1.team = teamWriter1.Bytes();
  moho::SSyncData packet1;
  EXPECT_TRUE(views.Apply(view1, packet1));
  EXPECT_EQ(views.BlipsLeftOut(), 1u);

  SViewMessage view2;
  view2.beat = 2u;
  view2.own = writer2.Bytes();
  moho::SSyncData packet2;
  EXPECT_TRUE(views.Apply(view2, packet2));
  EXPECT_EQ(views.BlipsLeftOut(), 1u);

  // Calling Apply without a matching QueueDecode must fail promptly instead of deadlocking.
  EXPECT_TRUE(views.IsDecodeReady(99u));
  SViewMessage missing;
  missing.beat = 99u;
  missing.own = writer2.Bytes();
  moho::SSyncData packet3;
  EXPECT_FALSE(views.Apply(missing, packet3));

  // Queue a newer beat (4) while requesting an older unqueued beat (3): Apply(3) must fail without
  // discarding beat 4 from the result queue, so beat 4 still applies cleanly afterwards.
  SViewFrame own4 = own2;
  own4.frameId = 4u;
  own4.beat = 4u;
  BitWriter writer4;
  ASSERT_TRUE(scfa::remote::wire::EncodeFrame(own4, &own2, codec, writer4));
  views.QueueDecode(4u, writer4.Bytes(), {});
  const auto deadline4 = std::chrono::steady_clock::now() + std::chrono::seconds(2);
  while (!views.IsDecodeReady(4u) && std::chrono::steady_clock::now() < deadline4) {
    std::this_thread::yield();
  }
  EXPECT_TRUE(views.IsDecodeReady(4u));

  SViewMessage skipped;
  skipped.beat = 3u;
  skipped.own = writer2.Bytes();
  moho::SSyncData packetSkipped;
  EXPECT_FALSE(views.Apply(skipped, packetSkipped));

  SViewMessage view4;
  view4.beat = 4u;
  view4.own = writer4.Bytes();
  moho::SSyncData packet4;
  EXPECT_TRUE(views.Apply(view4, packet4));

  views.StopDecoder();
}

TEST(
  ServerViewClient,
  SaysWhatIsHeldAfterTheViewAppliedWhileLaterOnesAreDecoded
)
{
  // Issue #721: a server's check is of the view applied last; the decode thread holds later frames by then.
  using scfa::remote::wire::BitWriter;
  using scfa::remote::wire::SViewFrame;

  CStubRules rules;
  scfa::remote::client::SServerGameInfo info;
  info.mapSizeX = 1024.0f;
  info.mapSizeZ = 1024.0f;
  scfa::remote::client::CServerViewClient views(rules, info);
  scfa::remote::wire::SFrameCodec codec;
  codec.position = scfa::remote::wire::SPositionQuantizer::ForMap(info.mapSizeX, info.mapSizeZ);

  constexpr std::uint32_t kViews = 6;
  std::vector<std::vector<std::uint8_t>> sent;
  SViewFrame frame;
  SViewFrame shown;
  for (std::uint32_t beat = 1; beat <= kViews; ++beat) {
    frame.entities.emplace_back().id = 0x00500000u + beat; // each beat's frame is another
    frame.frameId = beat;
    frame.beat = beat;
    BitWriter writer;
    ASSERT_TRUE(scfa::remote::wire::EncodeFrame(frame, beat > 1 ? &shown : nullptr, codec, writer));
    shown = frame;
    sent.emplace_back(writer.Bytes().begin(), writer.Bytes().end());
    views.QueueDecode(beat, sent.back(), {});
  }
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
  while (!views.IsDecodeReady(kViews) && std::chrono::steady_clock::now() < deadline) {
    std::this_thread::yield();
  }
  ASSERT_TRUE(views.IsDecodeReady(kViews));

  scfa::remote::client::CViewFrameMerger inStep;
  SViewFrame merged;
  for (std::uint32_t beat = 1; beat <= kViews; ++beat) {
    scfa::remote::client::SViewMessage view;
    view.beat = beat;
    view.own = sent[beat - 1u];
    moho::SSyncData packet;
    ASSERT_TRUE(views.Apply(view, packet)) << "beat " << beat;
    ASSERT_TRUE(inStep.Decode(view.own, {}, codec, merged)) << "beat " << beat;
    const auto held = views.HeldHashes();
    // The first view came whole; after it a server checks every second beat at the most.
    ASSERT_EQ(held.has_value(), beat == 1u || beat % 2u == 0u) << "beat " << beat;
    if (held) {
      EXPECT_EQ(*held, inStep.HeldHashes()) << "beat " << beat;
    }
  }
}

TEST(
  ServerViewClient,
  DecodesTheViewsItselfWhenTheSystemGivesNoThread
)
{
  using scfa::remote::wire::BitWriter;
  using scfa::remote::wire::SViewFrame;

  CStubRules rules;
  scfa::remote::client::SServerGameInfo info;
  info.mapSizeX = 1024.0f;
  info.mapSizeZ = 1024.0f;
  scfa::remote::client::CServerViewClient views(rules, info);
  scfa::remote::wire::SFrameCodec codec;
  codec.position = scfa::remote::wire::SPositionQuantizer::ForMap(info.mapSizeX, info.mapSizeZ);

  SViewFrame frame;
  frame.entities.emplace_back().id = 0x00500001u;
  SViewFrame shown;
  for (std::uint32_t beat = 1; beat <= 3; ++beat) {
    frame.frameId = beat;
    frame.beat = beat;
    BitWriter writer;
    ASSERT_TRUE(scfa::remote::wire::EncodeFrame(frame, beat > 1 ? &shown : nullptr, codec, writer));
    shown = frame;

    // Refused at the first view only: with threads to be had again, a decoder would know none of the frames before.
    moho::sim_WorkerStartLimit = beat == 1 ? 0 : -1;
    views.QueueDecode(beat, writer.Bytes(), {});
    moho::sim_WorkerStartLimit = -1;
    EXPECT_FALSE(views.DecodesAhead());
    EXPECT_EQ(views.DecodeMs(), 0.0);
    EXPECT_TRUE(views.IsDecodeReady(beat));

    scfa::remote::client::SViewMessage view;
    view.beat = beat;
    view.own = writer.Bytes();
    moho::SSyncData packet;
    EXPECT_TRUE(views.Apply(view, packet)) << "beat " << beat;
  }
}

/**
 * A beat gives a unit only the sections that changed: its data then has to be what a client that got the whole unit in
 * that beat holds, whichever section it was.
 */
TEST(
  ServerViewClient,
  AUnitUpdatedBySectionIsAsOneReadWhole
)
{
  using scfa::remote::client::CSyncRebuilder;

  CStubRules rules;
  moho::RResId blueprintId{};
  scfa::STR_InitFilename(&blueprintId.name, "/units/uel0201/uel0201_unit.bp");
  moho::RUnitBlueprint blueprint(&rules, blueprintId);
  const scfa::remote::wire::SFrameCodec codec;
  CSyncRebuilder kept(codec, {&blueprint}, {});
  kept.SetRules(&rules);

  scfa::remote::wire::SEntityRecord unit;
  unit.id = 0x00100001u;
  unit.isUnit = true;
  unit.blueprint = 0u;
  unit.yawOnly = true;
  unit.unit.stats.Edit().push_back({.name = 1u, .type = scfa::remote::wire::SUnitStat::kFloat, .bits = 7u});
  using Record = scfa::remote::wire::SEntityRecord;
  const std::vector<void (*)(Record&)> changes = {
    [](Record&) {}, // the beat that makes it
    [](Record& r) {
    r.unit.detail.Edit().fireState = 2;
  },
    [](Record& r) {
    r.unit.detail.Edit().guardedUnit = 0x00100005u;
  },
    [](Record& r) {
    r.unit.detail.Edit().economy = {1.0f, 2.0f, 3.0f, 4.0f, 5.0f, 6.0f};
  },
    [](Record& r) {
    r.unit.detail.Edit().commands = {11, 12, 13};
  },
    [](Record& r) {
    r.unit.detail.Edit().buildQueue = {21};
  },
    [](Record& r) {
    r.unit.detail.Edit().weapons.emplace_back().maxRadius = 30.0f;
  },
    [](Record& r) {
    r.unit.detail.Edit().attributes.scalars[1] = 1.5f;
  },
    [](Record& r) {
    r.unit.fuelRatio = 0.25f;
  },
    [](Record& r) {
    r.unit.unitStates = 0x21u;
  },
    [](Record& r) {
    r.unit.stats.Edit()[0].bits = 8u;
  },
    [](Record& r) {
    r.position[0] += 40u;
  },
    [](Record& r) {
    r.unit.detail.Edit().commands.clear();
  },
    [](Record& r) {
    r.unit.detail.Edit() = {};
  },
  };
  for (std::uint32_t beat = 1u; beat <= changes.size(); ++beat) {
    changes[beat - 1u](unit);
    scfa::remote::wire::SViewFrame frame;
    frame.frameId = beat;
    frame.beat = beat;
    frame.entities.push_back(unit);
    moho::SSyncData packet;
    ASSERT_TRUE(kept.ApplyFrame(frame, 0u, packet));
    if (packet.mUnitUpdates.empty()) {
      EXPECT_EQ(beat, 12u) << "only the beat that moves it changes nothing of the unit's own";
      continue;
    }
    // A packet that brings the unit's data is compared, field by field, with what the frame alone gives.
    CSyncRebuilder whole(codec, {&blueprint}, {});
    whole.SetRules(&rules);
    ASSERT_TRUE(whole.ApplyFrame(frame, 0u, packet));
    EXPECT_EQ(whole.Stats().unitDataMismatches, 0u) << "beat " << beat;
    packet.mUnitUpdates[0].mVariableData.mBuildQueue.push_back(99);
    CSyncRebuilder other(codec, {&blueprint}, {});
    other.SetRules(&rules);
    ASSERT_TRUE(other.ApplyFrame(frame, 0u, packet));
    EXPECT_EQ(other.Stats().unitDataMismatches, 1u) << "a difference is seen";
  }
}

/**
 * The server marks a unit's orders as new only on the beat they change. A player who comes back gets them in a whole
 * view after that beat, and one whose link was away gets them late: both have to link them to the commands.
 */
TEST(
  ServerViewClient,
  OrdersFromBeforeAReturnAreLinkedOnceTheyCome
)
{
  CStubRules rules;
  moho::RResId blueprintId{};
  scfa::STR_InitFilename(&blueprintId.name, "/units/ueb0101/ueb0101_unit.bp");
  moho::RUnitBlueprint blueprint(&rules, blueprintId);
  const scfa::remote::wire::SFrameCodec codec;
  scfa::remote::client::CSyncRebuilder returned(codec, {&blueprint}, {});
  returned.SetRules(&rules);
  returned.SetNoSim();

  scfa::remote::wire::SEntityRecord factory;
  factory.id = 0x00100001u;
  factory.isUnit = true;
  factory.blueprint = 0u;
  factory.yawOnly = true;
  factory.unit.detail.Edit().commands = {11};
  factory.unit.detail.Edit().buildQueue = {21, 22};
  std::uint32_t beat = 0u;
  const auto next = [&](moho::SSyncData& packet) {
    scfa::remote::wire::SViewFrame frame;
    frame.frameId = ++beat;
    frame.beat = beat;
    frame.entities.push_back(factory);
    ASSERT_TRUE(returned.ApplyFrame(frame, 0u, packet));
    ASSERT_EQ(packet.mUnitUpdates.size(), 1u) << "beat " << beat;
  };

  moho::SSyncData first;
  ASSERT_NO_FATAL_FAILURE(next(first));
  const moho::SSTIUnitVariableData& whole = first.mUnitUpdates[0].mVariableData;
  EXPECT_TRUE(whole.mDidRefresh);
  ASSERT_EQ(whole.mCommands.size(), 1u);
  ASSERT_EQ(whole.mBuildQueue.size(), 2u);
  EXPECT_EQ(whole.mBuildQueue[1], 22);

  // Other data of the unit, its health bar's or its weapons', links nothing again.
  factory.unit.workProgress = 0.5f;
  moho::SSyncData progress;
  ASSERT_NO_FATAL_FAILURE(next(progress));
  EXPECT_FALSE(progress.mUnitUpdates[0].mVariableData.mDidRefresh);
  factory.unit.detail.Edit().weapons.emplace_back().maxRadius = 30.0f;
  moho::SSyncData weapons;
  ASSERT_NO_FATAL_FAILURE(next(weapons));
  EXPECT_FALSE(weapons.mUnitUpdates[0].mVariableData.mDidRefresh);

  // The beat that said the queue changed was lost with the link.
  factory.unit.detail.Edit().buildQueue = {22};
  moho::SSyncData late;
  ASSERT_NO_FATAL_FAILURE(next(late));
  EXPECT_TRUE(late.mUnitUpdates[0].mVariableData.mDidRefresh);
  ASSERT_EQ(late.mUnitUpdates[0].mVariableData.mBuildQueue.size(), 1u);
}

/**
 * The decode thread reads the next views while the one before is applied: frames share a unit's stats and details until
 * they change.
 */
TEST(
  ServerViewClient,
  UnitsAreReadAheadWhileTheViewsBeforeAreApplied
)
{
  using scfa::remote::wire::BitWriter;
  using scfa::remote::wire::SViewFrame;

  constexpr std::uint32_t kUnits = 20u;
  constexpr std::uint32_t kBeats = 60u;
  CStubRules rules;
  moho::RResId blueprintId{};
  scfa::STR_InitFilename(&blueprintId.name, "/units/uel0201/uel0201_unit.bp");
  moho::RUnitBlueprint blueprint(&rules, blueprintId);
  rules.AddUnitBlueprint("/units/uel0201/uel0201_unit.bp", &blueprint);
  scfa::remote::client::SServerGameInfo info;
  info.mapSizeX = 1024.0f;
  info.mapSizeZ = 1024.0f;
  scfa::remote::client::CServerViewClient views(rules, info);
  scfa::remote::wire::SContentTables tables;
  tables.blueprints =
    scfa::remote::wire::COrdinalTable::Build(std::vector<std::string>{"/units/uel0201/uel0201_unit.bp"});
  ASSERT_TRUE(views.UseServerContent(rules, tables));
  scfa::remote::wire::SFrameCodec codec;
  codec.position = scfa::remote::wire::SPositionQuantizer::ForMap(info.mapSizeX, info.mapSizeZ);

  SViewFrame frame;
  for (std::uint32_t i = 0u; i < kUnits; ++i) {
    scfa::remote::wire::SEntityRecord& unit = frame.entities.emplace_back();
    unit.id = 0x00100001u + i;
    unit.isUnit = true;
    unit.blueprint = 0u;
    unit.yawOnly = true;
    unit.unit.stats.Edit().push_back({.name = 1u, .type = scfa::remote::wire::SUnitStat::kFloat});
  }
  std::vector<std::vector<std::uint8_t>> sent;
  SViewFrame before;
  for (std::uint32_t beat = 1u; beat <= kBeats; ++beat) {
    frame.frameId = beat;
    frame.beat = beat;
    for (std::uint32_t i = beat % 2u; i < kUnits; i += 2u) {
      frame.entities[i].unit.detail.Edit().economy[0] = static_cast<float>(beat);
      frame.entities[i].unit.stats.Edit()[0].bits = beat;
    }
    BitWriter writer;
    ASSERT_TRUE(scfa::remote::wire::EncodeFrame(frame, beat > 1u ? &before : nullptr, codec, writer));
    sent.emplace_back(writer.Bytes().begin(), writer.Bytes().end());
    before = frame;
  }
  for (std::uint32_t beat = 1u; beat <= kBeats; ++beat) {
    views.QueueDecode(beat, sent[beat - 1u], {});
  }
  ASSERT_TRUE(views.DecodesAhead());
  for (std::uint32_t beat = 1u; beat <= kBeats; ++beat) {
    scfa::remote::client::SViewMessage view;
    view.beat = beat;
    view.own = sent[beat - 1u];
    moho::SSyncData packet;
    ASSERT_TRUE(views.Apply(view, packet)) << "beat " << beat;
    EXPECT_GT(views.DecodeMs(), 0.0);
    std::uint32_t changed = 0u;
    for (const moho::SUnitVariableUpdateEntry& update : packet.mUnitUpdates) {
      changed += update.mVariableData.mProduced.ENERGY == static_cast<float>(beat) ? 1u : 0u;
    }
    EXPECT_EQ(changed, kUnits / 2u) << "beat " << beat;
  }
}

TEST(
  EffectHosting,
  SyncRebuilderUsesJumpStartForNewlyCreatedEntity
)
{
  using scfa::remote::client::CSyncRebuilder;
  using scfa::remote::wire::SEntityRecord;
  using scfa::remote::wire::SFrameCodec;
  using scfa::remote::wire::SViewFrame;

  SFrameCodec codec;
  codec.position = scfa::remote::wire::SPositionQuantizer::ForMap(1024.0f, 1024.0f);
  CSyncRebuilder rebuilder(codec, {}, {});

  constexpr std::uint32_t kProjId = 0x10000000u;
  constexpr std::uint32_t kStaticId = 0x00000001u;
  const float muzzleX = 649.04f;
  const float muzzleY = 20.00f;
  const float muzzleZ = 350.47f;
  const float endX = 653.73f;
  const float endY = 19.86f;
  const float endZ = 350.47f;

  SViewFrame frame;
  frame.frameId = 1u;
  frame.beat = 55u;

  SEntityRecord staticRec;
  staticRec.id = kStaticId;
  staticRec.isUnit = false;
  staticRec.farPosition = false;
  staticRec.position = {
    codec.position.x.Encode(muzzleX), codec.position.y.Encode(muzzleY), codec.position.z.Encode(muzzleZ)
  };
  staticRec.yawOnly = true;
  staticRec.orientation = 0u;
  frame.entities.push_back(staticRec);

  SEntityRecord projRec;
  projRec.id = kProjId;
  projRec.isUnit = false;
  projRec.farPosition = false;
  projRec.position = {codec.position.x.Encode(endX), codec.position.y.Encode(endY), codec.position.z.Encode(endZ)};
  projRec.jumped = true;
  projRec.jumpStarts = true;
  projRec.jumpStart = {
    codec.position.x.Encode(muzzleX), codec.position.y.Encode(muzzleY), codec.position.z.Encode(muzzleZ)
  };
  projRec.yawOnly = true;
  projRec.orientation = 0u;
  frame.entities.push_back(projRec);

  moho::SSyncData sync;
  ASSERT_TRUE(rebuilder.ApplyFrame(std::move(frame), 0u, sync));

  // Stationary new entity has mLastTransform == mCurTransform.
  CSyncRebuilder::SHeldView staticView;
  ASSERT_TRUE(rebuilder.FindHeld(kStaticId, false, staticView) && staticView.data != nullptr);
  EXPECT_EQ(staticView.data->mLastTransform.pos_, staticView.data->mCurTransform.pos_);

  // Projectile that already moved during its spawn tick keeps its muzzle start in mLastTransform.
  CSyncRebuilder::SHeldView projView;
  ASSERT_TRUE(rebuilder.FindHeld(kProjId, false, projView) && projView.data != nullptr);
  EXPECT_NEAR(projView.data->mLastTransform.pos_.x, muzzleX, codec.position.x.step * 2.0f);
  EXPECT_NEAR(projView.data->mLastTransform.pos_.y, muzzleY, codec.position.y.step * 2.0f);
  EXPECT_NEAR(projView.data->mLastTransform.pos_.z, muzzleZ, codec.position.z.step * 2.0f);
  EXPECT_NEAR(projView.data->mCurTransform.pos_.x, endX, codec.position.x.step * 2.0f);
  EXPECT_NEAR(projView.data->mCurTransform.pos_.y, endY, codec.position.y.step * 2.0f);
  EXPECT_NEAR(projView.data->mCurTransform.pos_.z, endZ, codec.position.z.step * 2.0f);
  EXPECT_EQ(rebuilder.Stats().jumps, 0u) << "spawn-tick jumpStart must not count as a mid-life warp";
}
