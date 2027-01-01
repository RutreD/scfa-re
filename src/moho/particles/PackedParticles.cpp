// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/particles/PackedParticles.h"

#include <algorithm>
#include <bit>
#include <functional>
#include <numeric>
#include <string_view>
#include <unordered_map>
#include <utility>

#include "moho/resource/CParticleTexture.h"

namespace moho
{
  namespace
  {
    /**
     * What decides a particle's bucket, with a number for each different path of a texture.
     */
    struct LookKey
    {
      std::uint32_t texture = 0U;
      std::uint32_t ramp = 0U;
      std::uint32_t layer = 0U; // the bits of mSortOrder
      std::uint32_t modes = 0U;
      std::string_view tag;

      [[nodiscard]] bool operator==(const LookKey&) const = default;
    };

    struct LookKeyHash
    {
      [[nodiscard]] std::size_t operator()(
        const LookKey& key
      ) const noexcept
      {
        std::uint64_t hash = std::hash<std::string_view>{}(key.tag);
        for (const std::uint32_t part : {key.texture, key.ramp, key.layer, key.modes}) {
          hash = (hash ^ part) * 0x9E3779B97F4A7C15ULL;
          hash ^= hash >> 32U;
        }
        return static_cast<std::size_t>(hash);
      }
    };

    /**
     * The number of a texture's path; 0 is no texture. The object's own resource is the main thread's, not read here.
     */
    class PathNumbers
    {
    public:
      [[nodiscard]] std::uint32_t Of(
        CParticleTexture* const texture
      )
      {
        if (texture == nullptr) {
          return 0U;
        }
        const auto [known, isNew] = mByTexture.try_emplace(texture, 0U);
        if (isNew) {
          const auto next = static_cast<std::uint32_t>(mByPath.size() + 1U);
          known->second = mByPath.try_emplace(texture->mTexturePath.view(), next).first->second;
        }
        return known->second;
      }

      [[nodiscard]] std::vector<CountedPtr_CParticleTexture> Textures() const
      {
        std::vector<CountedPtr_CParticleTexture> all(mByTexture.size());
        std::ranges::transform(mByTexture, all.begin(), [](const auto& each) {
          CountedPtr_CParticleTexture one;
          one.reset(each.first);
          return one;
        });
        return all;
      }

    private:
      std::unordered_map<CParticleTexture*, std::uint32_t> mByTexture;
      std::unordered_map<std::string_view, std::uint32_t> mByPath;
    };

    [[nodiscard]] std::uint32_t ModesOf(
      const SWorldParticle& particle
    )
    {
      return (static_cast<std::uint32_t>(std::to_underlying(particle.mBlendMode)) << 16U) ^
        (static_cast<std::uint32_t>(std::to_underlying(particle.mZMode)) << 1U) ^ (particle.mDragEnabled ? 1U : 0U);
    }

    /**
     * Whether the two are in one group for certain, without asking for their paths.
     */
    [[nodiscard]] bool LooksLike(
      const SWorldParticle& one,
      const SWorldParticle& two
    )
    {
      return one.mTexture.tex == two.mTexture.tex && one.mRampTexture.tex == two.mRampTexture.tex &&
        std::bit_cast<std::uint32_t>(one.mSortOrder) == std::bit_cast<std::uint32_t>(two.mSortOrder) &&
        ModesOf(one) == ModesOf(two) && one.mTypeTag.view() == two.mTypeTag.view();
    }
  } // namespace

  void PackParticle(
    const SWorldParticle& particle,
    SParticleInstance& instance
  ) noexcept
  {
    instance.posX = particle.mPos.x;
    instance.posY = particle.mPos.y;
    instance.posZ = particle.mPos.z;
    instance.angle = particle.mAngle;
    instance.beginSize = particle.mBeginSize;
    instance.sizeDeltaPerFrame = (particle.mEndSize - particle.mBeginSize) * (1.0f / particle.mLifetime);
    instance.dirX = particle.mDir.x;
    instance.dirY = particle.mDir.y;
    instance.dirZ = particle.mDir.z;
    instance.rotationCurve = particle.mRotationCurve;
    instance.accelX = particle.mAccel.x;
    instance.accelY = particle.mAccel.y;
    instance.accelZ = particle.mAccel.z;
    instance.interop = particle.mInterop;
    instance.lifetime = particle.mLifetime;
    instance.framerate = particle.mFramerate;
    instance.value1 = particle.mValue1;
    instance.textureSelection = particle.mTextureSelection;
    instance.rampSelection = particle.mRampSelection;
    instance.value3 = particle.mValue3;
    instance.resistance = particle.mResistance;
    // A drag emitter with resistance 0 (seraphim_airmoveexhaust_01_emit) then hands the shader an
    // infinity, and Direct3D 12 and Vulkan turn its particles' positions into NaN and draw nothing;
    // with 0 they stay where they were born.
    instance.inverseResistance = particle.mResistance != 0.0f ? 1.0f / particle.mResistance : 0.0f;
    instance.inverseResistanceSq = instance.inverseResistance * instance.inverseResistance;
  }

  std::shared_ptr<const PackedParticles> PackParticles(
    const std::span<const SWorldParticle> particles
  )
  {
    auto packed = std::make_shared<PackedParticles>();
    packed->groupOf.resize(particles.size());

    PathNumbers paths;
    std::unordered_map<LookKey, std::uint32_t, LookKeyHash> groupByLook;
    std::uint32_t group = 0U;
    for (std::size_t index = 0U; index < particles.size(); ++index) {
      const SWorldParticle& particle = particles[index];
      // An emitter's particles follow one another.
      if (index == 0U || !LooksLike(particles[index - 1U], particle)) {
        const LookKey key{
          .texture = paths.Of(particle.mTexture.tex),
          .ramp = paths.Of(particle.mRampTexture.tex),
          .layer = std::bit_cast<std::uint32_t>(particle.mSortOrder),
          .modes = ModesOf(particle),
          .tag = particle.mTypeTag.view(),
        };
        const auto [known, isNew] = groupByLook.try_emplace(key, static_cast<std::uint32_t>(packed->groups.size()));
        if (isNew) {
          packed->groups.push_back({.like = particle});
        }
        group = known->second;
      }
      packed->groupOf[index] = group;
      ++packed->groups[group].count;
    }
    packed->textures = paths.Textures();

    std::uint32_t first = 0U;
    for (PackedParticles::Group& each : packed->groups) {
      each.first = first;
      first += each.count;
      each.count = 0U; // counted again as its particles go in
    }
    packed->instances.resize(particles.size());
    packed->order.resize(particles.size());
    for (std::size_t index = 0U; index < particles.size(); ++index) {
      PackedParticles::Group& own = packed->groups[packed->groupOf[index]];
      const std::uint32_t at = own.first + own.count++;
      PackParticle(particles[index], packed->instances[at]);
      packed->order[at] = static_cast<std::uint32_t>(index);
    }
    return packed;
  }

  PackedParticleRun PackOneRun(
    const std::span<const SWorldParticle> particles
  )
  {
    auto packed = std::make_shared<PackedParticles>();
    packed->instances.resize(particles.size());
    packed->order.resize(particles.size());
    std::iota(packed->order.begin(), packed->order.end(), 0U);
    for (std::size_t index = 0U; index < particles.size(); ++index) {
      PackParticle(particles[index], packed->instances[index]);
    }
    return {.packed = std::move(packed), .first = 0U, .count = static_cast<std::uint32_t>(particles.size())};
  }

  PackedParticleRun MergePackedRuns(
    const PackedParticleRun& one,
    const PackedParticleRun& two
  )
  {
    auto merged = std::make_shared<PackedParticles>();
    const std::uint32_t count = one.count + two.count;
    merged->instances.reserve(count);
    merged->order.reserve(count);
    std::uint32_t fromOne = 0U;
    std::uint32_t fromTwo = 0U;
    while (fromOne < one.count || fromTwo < two.count) {
      const bool takeOne = fromTwo == two.count ||
        (fromOne < one.count && one.packed->order[one.first + fromOne] < two.packed->order[two.first + fromTwo]);
      const PackedParticles& from = takeOne ? *one.packed : *two.packed;
      const std::uint32_t at = takeOne ? one.first + fromOne++ : two.first + fromTwo++;
      merged->instances.push_back(from.instances[at]);
      merged->order.push_back(from.order[at]);
    }
    return {.packed = std::move(merged), .first = 0U, .count = count};
  }
} // namespace moho
