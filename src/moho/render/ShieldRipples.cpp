// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/render/ShieldRipples.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <string>
#include <string_view>

#include "scfa/core/utils/Logging.h"
#include "scfa/gal/Device.hpp"
#include "scfa/gal/GpuDriven.h"
#include "moho/console/CConCommand.h"
#include "moho/entity/EntityId.h"
#include "moho/entity/UserEntity.h"
#include "moho/math/QuaternionMath.h"
#include "moho/math/VMatrix4.h"
#include "moho/mesh/Mesh.h"
#include "moho/render/EffectCover.h"
#include "moho/render/ShieldRippleMath.h"
#include "moho/render/ShieldRipplesShader.h"
#include "moho/render/camera/GeomCamera3.h"
#include "moho/resource/RScmResource.h"
#include "moho/resource/blueprints/RMeshBlueprint.h"
#include "moho/sim/CWldSession.h"
#include "moho/sim/UserArmy.h"

namespace moho
{
  int ren_ShieldRipples = 0;

  namespace
  {
    float ren_ShieldRipplesStrength = 1.0f;
    int ren_ShieldRipplesDebug = 0;

    TConVar<int> gTConVar_ren_ShieldRipples(
      "ren_ShieldRipples",
      "A hit on a shield dome sends a wave over it and the domes overlapping it: 1 electric arcs, 2 a lightning ring, "
      "3 bolts from the hit, 4 a ring of light; 0 off, the default. Direct3D 11, 12 and Vulkan",
      &ren_ShieldRipples
    );
    TConVar<float> gTConVar_ren_ShieldRipplesStrength(
      "ren_ShieldRipplesStrength",
      "ren_ShieldRipples: how bright the waves are (1 the default)",
      &ren_ShieldRipplesStrength
    );
    TConVar<int> gTConVar_ren_ShieldRipplesDebug(
      "ren_ShieldRipplesDebug",
      "ren_ShieldRipples: 1 writes each hit, and the first dome its wave carries on into, to the log",
      &ren_ShieldRipplesDebug
    );

    constexpr std::uint32_t kAround = 48U; // a ball's cells round it
    constexpr std::uint32_t kDown = 24U;
    constexpr std::size_t kMostHits = 256U;
    constexpr std::size_t kMostDomes = 64U; // drawn in a frame
    constexpr std::size_t kMostWaves = 12U; // on one dome
    constexpr std::size_t kMostFresh = 512U;
    constexpr float kSpill = 0.55f;               // of a wave's strength, on a dome it carries on into
    constexpr float kTail = 1.2f;                 // seconds a wave lasts past its way round the dome
    constexpr float kHalfTurn = 3.14159265f;      // radians
    constexpr std::int32_t kLostTicks = 2;        // a dome's lost health is a hit's damage for this many game ticks
    constexpr float kStrength[2] = {0.35f, 1.2f}; // of the lightest hit's wave and the heaviest's
    constexpr float kWidth[2] = {0.6f, 2.2f};     // of the two, in the widths a dome's size gives

    struct DomeRecord
    {
      float place[4];
      float tint[4];
      float more[4];
    };

    struct WaveRecord
    {
      float from[4];
      float shape[4];
    };

    struct RippleConstants
    {
      VMatrix4 viewProjection;
      float eye[4];
      float grid[4];
    };
    static_assert(sizeof(RippleConstants) == 96, "RippleConstants matches the shader's cbuffer");

    enum class Kind : std::uint8_t
    {
      Neither,
      Dome,
      Impact,
    };

    [[nodiscard]] std::string ShaderOf(
      const UserEntity& entity
    )
    {
      const auto* const blueprint = static_cast<const RMeshBlueprint*>(entity.mVariableData.mMeshBlueprint);
      if (blueprint == nullptr || blueprint->mLods.begin() == blueprint->mLods.end()) {
        return {};
      }
      std::string shader(blueprint->mLods.begin()->mShaderName.c_str());
      for (char& c : shader) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
      }
      return shader;
    }

    /**
     * A dome is its own entity drawn with a shield shader; a unit's personal shield is the unit's mesh.
     */
    [[nodiscard]] Kind KindOf(
      const UserEntity& entity,
      const std::string_view shader
    )
    {
      if (shader.find("shield") == std::string_view::npos || entity.IsUserUnit() != nullptr) {
        return Kind::Neither;
      }
      if (shader.find("impact") != std::string_view::npos) {
        return Kind::Impact;
      }
      for (const std::string_view other : {"fill", "phase", "personal", "cartographic"}) {
        if (shader.find(other) != std::string_view::npos) {
          return Kind::Neither;
        }
      }
      return Kind::Dome;
    }

    /**
     * The mesh is as high as it is wide. A flattened shield (the Czar's) is left to the game: the waves run on a ball.
     */
    [[nodiscard]] bool IsRound(
      const UserEntity& entity
    )
    {
      const RScmResource* const resource = entity.mVariableData.mScmResource.get();
      if (resource == nullptr) {
        return false;
      }
      const moho::math::Vector3f size = resource->mBounds.Max - resource->mBounds.Min;
      const float least = std::min({size.x, size.y, size.z});
      const float most = std::max({size.x, size.y, size.z});
      if (least > 0.0f && least >= 0.85f * most) {
        return true;
      }
      if (ren_ShieldRipplesDebug > 0) {
        scfa::Logf("ShieldRipples: a shield %.2f x %.2f x %.2f is no ball and gets no waves", size.x, size.y, size.z);
      }
      return false;
    }

    [[nodiscard]] std::array<float, 3> TintOf(
      const std::string_view shader
    )
    {
      struct Entry
      {
        std::string_view name;
        std::array<float, 3> tint;
      };
      static constexpr Entry kTints[] = {
        {"uef", {0.32f, 0.58f, 1.0f}},
        {"cybran", {1.0f, 0.3f, 0.34f}},
        {"aeon", {0.42f, 1.0f, 0.62f}},
        {"seraphim", {0.5f, 0.86f, 1.0f}},
        {"nomads", {1.0f, 0.66f, 0.3f}},
      };
      for (const Entry& entry : kTints) {
        if (shader.find(entry.name) != std::string_view::npos) {
          return entry.tint;
        }
      }
      return {0.5f, 0.76f, 1.0f};
    }

    /**
     * The ball a dome or an impact stands for; no radius when the entity has no place yet.
     */
    [[nodiscard]] shieldripple::Ball BallOf(
      const UserEntity& entity,
      const MeshInstance& mesh
    )
    {
      const moho::math::Vector3f at = mesh.GetInterpolatedPos();
      const float radius = 0.5f * entity.mVariableData.mScale.x;
      shieldripple::Ball ball{};
      ball.center[0] = at.x;
      ball.center[1] = at.y;
      ball.center[2] = at.z;
      ball.radius =
        std::isfinite(at.x) && std::isfinite(at.y) && std::isfinite(at.z) && std::isfinite(radius) ? radius : 0.0f;
      return ball;
    }

    [[nodiscard]] bool SameBall(
      const shieldripple::Ball& a,
      const shieldripple::Ball& b
    )
    {
      const float apart[3] = {a.center[0] - b.center[0], a.center[1] - b.center[1], a.center[2] - b.center[2]};
      const float slack = 0.05f * a.radius + 0.1f;
      return shieldripple::Dot(apart, apart) < slack * slack &&
        std::fabs(a.radius - b.radius) < 0.02f * a.radius + 0.01f;
    }

    [[nodiscard]] float HealthOf(
      const UserEntity& entity
    )
    {
      const float health = entity.mVariableData.mHealth;
      return std::isfinite(health) ? std::max(health, 0.0f) : 0.0f;
    }

    [[nodiscard]] std::int32_t ArmyOf(
      const UserEntity& entity
    )
    {
      return entity.mArmy != nullptr ? entity.mArmy->mArmyIndex : -1;
    }

    /**
     * A wave crosses a small dome in about a second and a half, the largest in about three.
     */
    [[nodiscard]] float SpeedOn(
      const float radius
    )
    {
      return 9.0f + 0.35f * radius;
    }

    /**
     * How long a wave of middling size is on a dome, front to back: its ring and the trough behind it.
     */
    [[nodiscard]] float LengthOn(
      const float radius
    )
    {
      return std::clamp(0.16f * radius, 1.0f, 4.0f);
    }

    [[nodiscard]] float Between(
      const float (&ends)[2],
      const float size
    )
    {
      return ends[0] + (ends[1] - ends[0]) * size;
    }
  } // namespace

  ShieldRipples& ShieldRipples::Get()
  {
    static ShieldRipples sRipples;
    return sRipples;
  }

  bool ShieldRipples::IsActive()
  {
    if (ren_ShieldRipples <= 0) {
      return false;
    }
    scfa::gal::Device* const device = scfa::gal::Device::GetInstance();
    if (device == nullptr) {
      return false;
    }
    if (device != mDevice) {
      mDevice = device;
      mDomeBuffer.reset();
      mWaveBuffer.reset();
      mProgram.reset();
      if ((device->GetGpuDrivenFeatures() & scfa::gal::kGpuFeatureVertexPulling) != 0U) {
        scfa::gal::GpuProgramDesc draw{};
        draw.source = kShieldRipplesShaderSource;
        draw.sourceBytes = sizeof(kShieldRipplesShaderSource) - 1U;
        draw.colorWriteMask = 0x07U; // alpha is the glow amount and the water mask
        draw.depthTest = true;
        draw.depthFunc = scfa::gal::GpuCompare::LessEqual;
        draw.name = "ShieldRipples";
        draw.vertexEntry = "RippleVS";
        draw.pixelEntry = "RipplePS";
        draw.blend = scfa::gal::GpuBlend::PremultipliedOver; // adds, less what the light covers (Grid.w)
        mProgram = device->CreateGpuProgram(draw);
      }
      mSupported = mProgram != nullptr;
      scfa::Logf("Shield ripples: %s on this renderer", mSupported ? "drawn" : "not");
    }
    return mSupported;
  }

  void ShieldRipples::Add(
    const UserEntity& entity
  )
  {
    const std::string shader = ShaderOf(entity);
    switch (KindOf(entity, shader)) {
    case Kind::Dome:
      Remove(entity); // never listed twice
      if (IsRound(entity)) {
        mDomes.push_back(Dome{.entity = &entity});
      }
      break;
    case Kind::Impact:
      // its place and turn are read at the next frame, when all of this tick's entity data has arrived
      if (ren_ShieldRipples > 0 && mFresh.size() < kMostFresh) {
        mFresh.push_back(&entity);
      }
      break;
    default:
      break;
    }
  }

  void ShieldRipples::Remove(
    const UserEntity& entity
  )
  {
    std::erase_if(mDomes, [&entity](const Dome& dome) {
      return dome.entity == &entity;
    });
    std::erase(mFresh, &entity);
    for (Hit& hit : mHits) {
      if (hit.dome == &entity) {
        hit.dome = nullptr; // its wave stays where the dome was
      }
    }
  }

  bool ShieldRipples::TakesSharedHits(
    Dome& dome
  )
  {
    if (dome.shares < 0) {
      // a dome hangs on the unit that makes it, and the game picks the shields to share with by that unit's kinds
      const UserEntity& entity = *dome.entity;
      const std::uint32_t parent = entity.mVariableData.mAttachmentParentRef;
      const UserEntity* const owner = entity.mSession != nullptr && parent != ToRaw(EEntityIdSentinel::Invalid)
        ? entity.mSession->LookupEntityId(static_cast<EntId>(parent))
        : nullptr;
      if (owner == nullptr) {
        return false; // not known yet
      }
      const bool shares = owner->IsInCategory("BUBBLESHIELDSPILLOVERCHECK") ||
        (owner->IsInCategory("SHIELD") && owner->IsInCategory("DEFENSE"));
      dome.shares = shares ? 1 : 0;
    }
    return dome.shares > 0;
  }

  void ShieldRipples::Settle(
    const float tick
  )
  {
    // The game lowers a dome's health when it is hit and shows the impact a tick later, and under heavy fire it shows
    // only some of the hits: what a dome lost in the ticks before this one is the damage of the impacts that now come.
    // The pass does not see every tick: a slow frame or a fast game skips some, and with the option off none is seen.
    const auto now = static_cast<std::int32_t>(std::floor(tick));
    const std::int32_t lostAt = shieldripple::LossTick(mSettledAt, now);
    const std::int32_t lostWithin =
      mSettledAt >= 0 ? std::clamp(now - mSettledAt, kLostTicks, shieldripple::kLongestGap) : kLostTicks;
    mSettledAt = now;
    for (Dome& dome : mDomes) {
      const float health = HealthOf(*dome.entity);
      if (dome.health >= 0.0f && health < dome.health && lostAt >= 0) {
        dome.lost.Add(lostAt, dome.health - health);
      }
      dome.health = health;
    }
    struct Share
    {
      Dome* dome;
      float damage;  // of each impact on the dome in this frame
      bool sameTick; // the dome lost it in this tick, not before (ren_ShieldRipplesDebug tells)
    };
    static std::vector<Share> sShares;
    sShares.clear();
    for (const UserEntity* const impact : mFresh) {
      const MeshInstance* const mesh = impact->GetMeshInstance();
      if (mesh == nullptr || mesh->isHidden != 0U) {
        continue; // a hit the player's army doesn't see
      }
      // the game puts the impact at the dome's middle, as large as the dome, and turns it to face the hit
      shieldripple::Ball ball = BallOf(*impact, *mesh);
      const moho::math::Vector3f facing = QuatForwardAxis(impact->mVariableData.mCurTransform.orient_);
      Hit hit{};
      hit.from[0] = facing.x;
      hit.from[1] = facing.y;
      hit.from[2] = facing.z;
      if (!(ball.radius > 0.5f) || !shieldripple::Normalize(hit.from)) {
        continue;
      }
      hit.damage = -1.0f;
      bool onDome = false;
      bool sameTick = false;
      for (Dome& dome : mDomes) {
        const MeshInstance* const domeMesh = dome.entity->GetMeshInstance();
        if (domeMesh == nullptr) {
          continue;
        }
        const shieldripple::Ball domeBall = BallOf(*dome.entity, *domeMesh);
        if (SameBall(domeBall, ball)) {
          ball = domeBall;
          onDome = true;
          hit.dome = dome.entity;
          hit.army = ArmyOf(*dome.entity);
          auto share = std::find_if(sShares.begin(), sShares.end(), [&dome](const Share& other) {
            return other.dome == &dome;
          });
          if (share == sShares.end()) {
            // The impacts that come for a dome in one frame share what it lost in the ticks before. What it lost in
            // this tick belongs to the impacts of the next one, so a light hit does not take the damage of a heavy
            // one that landed a tick after it; it is taken only when nothing older is left.
            bool lostNow = false;
            const float lost = dome.lost.Take(now, lostWithin, lostNow);
            const auto together = static_cast<float>(
              std::count_if(mFresh.begin(), mFresh.end(), [&domeBall](const UserEntity* const other) {
              const MeshInstance* const otherMesh = other->GetMeshInstance();
              return otherMesh != nullptr && otherMesh->isHidden == 0U &&
                SameBall(domeBall, BallOf(*other, *otherMesh));
            })
            );
            sShares.push_back(
              Share{.dome = &dome, .damage = lost > 0.0f ? lost / std::max(together, 1.0f) : -1.0f, .sameTick = lostNow}
            );
            share = sShares.end() - 1;
          }
          hit.damage = share->damage;
          sameTick = share->sameTick;
          break;
        }
      }
      if (!onDome) {
        continue; // a shield that is no round dome of its own shows its hits this way too
      }
      std::copy(std::begin(ball.center), std::end(ball.center), std::begin(hit.center));
      hit.radius = ball.radius;
      hit.madeAt = tick;
      hit.lasts = kHalfTurn * ball.radius / SpeedOn(ball.radius) + kTail;
      // a shell that lands as several pieces is one wave, of all their damage
      const auto same = std::find_if(mHits.begin(), mHits.end(), [&hit](const Hit& other) {
        return other.dome == hit.dome && hit.madeAt - other.madeAt < 1.5f &&
          shieldripple::Dot(hit.from, other.from) > 0.985f;
      });
      if (same != mHits.end()) {
        same->damage =
          same->damage >= 0.0f && hit.damage >= 0.0f ? same->damage + hit.damage : std::max(same->damage, hit.damage);
        continue;
      }
      if (mHits.size() >= kMostHits) {
        mHits.erase(mHits.begin());
      }
      mHits.push_back(hit);
      if (ren_ShieldRipplesDebug > 0) {
        scfa::Logf(
          "ShieldRipples: hit at tick %.1f on the dome at (%.1f %.1f %.1f) radius %.2f towards (%.2f %.2f %.2f), "
          "damage %.0f%s, size %.2f, army %d",
          tick,
          hit.center[0],
          hit.center[1],
          hit.center[2],
          hit.radius,
          hit.from[0],
          hit.from[1],
          hit.from[2],
          hit.damage,
          sameTick ? " lost in this tick" : "",
          shieldripple::WaveSize(hit.damage),
          hit.army
        );
      }
    }
    mFresh.clear();
  }

  void ShieldRipples::Render(
    const GeomCamera3& camera,
    const float waterLevel
  )
  {
    const CWldSession* const session = WLD_GetActiveSession();
    if (session != mSession) {
      mSession = session; // the waves still running are another game's
      mSettledAt = -1;
      mHits.clear();
    }
    if (session == nullptr) {
      return;
    }
    const float tick = static_cast<float>(session->mGameTick) + MeshInstance::sCurrentInterpolant;
    Settle(tick);
    // a wave is kept while it may still run on a dome it carried on into; a rewound replay hasn't made it yet
    std::erase_if(mHits, [tick](const Hit& hit) {
      const float age = (tick - hit.madeAt) * 0.1f;
      return age > 3.0f * hit.lasts || age < -0.5f;
    });
    if (mHits.empty()) {
      return;
    }
    // a wave stays with its dome when the dome moves, in view or not
    for (Hit& hit : mHits) {
      const MeshInstance* const mesh = hit.dome != nullptr ? hit.dome->GetMeshInstance() : nullptr;
      if (mesh == nullptr) {
        continue;
      }
      const shieldripple::Ball now = BallOf(*hit.dome, *mesh);
      if (now.radius > 0.0f) {
        std::copy(std::begin(now.center), std::end(now.center), std::begin(hit.center));
      }
    }

    static std::vector<DomeRecord> sDomes;
    static std::vector<WaveRecord> sWaves;
    sDomes.clear();
    sWaves.clear();
    for (Dome& dome : mDomes) {
      if (sDomes.size() >= kMostDomes) {
        break;
      }
      const MeshInstance* const mesh = dome.entity->GetMeshInstance();
      if (mesh == nullptr || mesh->isHidden != 0U) {
        continue;
      }
      const shieldripple::Ball ball = BallOf(*dome.entity, *mesh);
      moho::math::Sphere3f around{};
      around.Center = {ball.center[0], ball.center[1], ball.center[2]};
      around.Radius = ball.radius;
      if (!(ball.radius > 0.5f) || !camera.solid2.Intersects(around)) {
        continue;
      }
      const UserArmy* const army = dome.entity->mArmy;
      std::array<WaveRecord, kMostWaves> waves{};
      std::array<float, kMostWaves> weights{};
      std::size_t count = 0U;
      for (Hit& hit : mHits) {
        shieldripple::Ball source{};
        std::copy(std::begin(hit.center), std::end(hit.center), std::begin(source.center));
        source.radius = hit.radius;
        const float speed = SpeedOn(hit.radius);
        WaveRecord wave{};
        float age = (tick - hit.madeAt) * 0.1f;
        float lasts = hit.lasts;
        const float size = shieldripple::WaveSize(hit.damage);
        float strength = Between(kStrength, size);
        if (hit.dome == nullptr && SameBall(ball, source)) {
          hit.dome = dome.entity; // its dome was given a new mesh
        }
        if (hit.dome == dome.entity) {
          std::copy(std::begin(hit.from), std::end(hit.from), std::begin(wave.from));
        } else {
          // the game shares a hit with the allied shields, of the kinds it asks for, that overlap the one hit
          const bool allied = hit.army >= 0 && army != nullptr &&
            (army->mArmyIndex == hit.army || army->IsAlly(static_cast<std::uint32_t>(hit.army)));
          float entry[3];
          float run = 0.0f;
          if (!allied || !shieldripple::Entry(source, hit.from, ball, entry, run) || !TakesSharedHits(dome)) {
            continue;
          }
          std::copy(std::begin(entry), std::end(entry), std::begin(wave.from));
          if (ren_ShieldRipplesDebug > 0 && !hit.told) {
            hit.told = true;
            scfa::Logf(
              "ShieldRipples: the wave of tick %.1f carries on into the dome at (%.1f %.1f %.1f) radius %.2f after "
              "%.2f s",
              hit.madeAt,
              ball.center[0],
              ball.center[1],
              ball.center[2],
              ball.radius,
              run / speed
            );
          }
          age -= run / speed;
          lasts = kHalfTurn * ball.radius / speed + kTail;
          strength *= kSpill;
        }
        if (age <= 0.0f || age >= lasts) {
          continue;
        }
        wave.from[3] = age;
        wave.shape[0] = strength;
        wave.shape[1] = speed;
        wave.shape[2] = LengthOn(hit.radius) * Between(kWidth, size);
        wave.shape[3] = lasts;
        const float weight = strength * std::exp(-1.4f * age / lasts);
        std::size_t slot = count;
        if (count == kMostWaves) {
          slot = static_cast<std::size_t>(std::min_element(weights.begin(), weights.end()) - weights.begin());
          if (weights[slot] >= weight) {
            continue;
          }
        } else {
          ++count;
        }
        waves[slot] = wave;
        weights[slot] = weight;
      }
      if (count == 0U) {
        continue;
      }
      const std::array<float, 3> tint = TintOf(ShaderOf(*dome.entity));
      DomeRecord record{};
      std::copy(std::begin(ball.center), std::end(ball.center), std::begin(record.place));
      record.place[3] = ball.radius;
      std::copy(tint.begin(), tint.end(), std::begin(record.tint));
      record.tint[3] = static_cast<float>(sWaves.size());
      record.more[0] = static_cast<float>(count);
      record.more[1] = static_cast<float>(std::clamp(ren_ShieldRipples, 1, 4));
      // in game time, so they stand still while the game is paused; short enough for a float to stay exact
      record.more[2] = std::fmod(tick * 0.1f, 600.0f);
      sDomes.push_back(record);
      sWaves.insert(sWaves.end(), waves.begin(), waves.begin() + static_cast<std::ptrdiff_t>(count));
    }
    if (sDomes.empty()) {
      return;
    }

    if (mDomeBuffer == nullptr || mWaveBuffer == nullptr) {
      scfa::gal::GpuBufferDesc domes{};
      domes.name = "ShieldRippleDomes";
      domes.stride = sizeof(DomeRecord);
      domes.capacity = static_cast<std::uint32_t>(kMostDomes);
      mDomeBuffer = mDevice->CreateGpuBuffer(domes);
      scfa::gal::GpuBufferDesc waves{};
      waves.name = "ShieldRippleWaves";
      waves.stride = sizeof(WaveRecord);
      waves.capacity = static_cast<std::uint32_t>(kMostDomes * kMostWaves);
      mWaveBuffer = mDevice->CreateGpuBuffer(waves);
      if (mDomeBuffer == nullptr || mWaveBuffer == nullptr) {
        mDomeBuffer.reset();
        mWaveBuffer.reset();
        return;
      }
    }
    mDevice->UpdateGpuBuffer(*mDomeBuffer, 0U, static_cast<std::uint32_t>(sDomes.size()), sDomes.data());
    mDevice->UpdateGpuBuffer(*mWaveBuffer, 0U, static_cast<std::uint32_t>(sWaves.size()), sWaves.data());

    RippleConstants constants{};
    constants.viewProjection = camera.viewProjection;
    const auto& eye = camera.inverseView.r[3];
    constants.eye[0] = eye.x;
    constants.eye[1] = eye.y;
    constants.eye[2] = eye.z;
    constants.eye[3] = waterLevel;
    constants.grid[0] = static_cast<float>(kAround);
    constants.grid[1] = static_cast<float>(kDown);
    constants.grid[2] = std::clamp(ren_ShieldRipplesStrength, 0.0f, 8.0f);
    constants.grid[3] = effectcover::Cover();

    scfa::gal::GpuDrawCall draw{};
    draw.bindings.constants = &constants;
    draw.bindings.constantBytes = sizeof(constants);
    draw.bindings.readBuffers[0] = mDomeBuffer.get();
    draw.bindings.readBuffers[1] = mWaveBuffer.get();
    draw.program = mProgram.get();
    draw.vertexCountPerInstance = kAround * kDown * 6U;
    draw.instanceCount = static_cast<std::uint32_t>(sDomes.size());
    mDevice->DrawGpuProgram(draw);
  }
} // namespace moho
