// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/terrain/water/WaveSystem.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include <stdexcept>

#include "legacy/containers/Vector.h"
#include "scfa/core/streams/BinaryReader.h"
#include "scfa/core/streams/BinaryWriter.h"
#include "scfa/core/time/Timer.h"
#include "lua/LuaObject.h"
#include "lua/LuaTableIterator.h"
#include "moho/math/MathReflection.h"
#include "moho/particles/CParticleTextureCountedPtr.h"
#include "moho/particles/CWorldParticles.h"
#include "moho/particles/SWorldParticle.h"
#include "moho/resource/CParticleTexture.h"
#include "moho/sim/COGrid.h"
#include "moho/sim/CRandomStream.h"

namespace
{
  constexpr std::int32_t kWaveSpatialRoutingMask = 0x800;
  constexpr float kWaveDefaultDissolveCutoff = 0.0f;
  constexpr float kWaveBoundsHalfHeight = 0.1f;
  [[maybe_unused]] constexpr float kPi = 3.1415925f;

  void ReleaseParticleTextureRef(
    moho::CParticleTexture*& texture
  ) noexcept
  {
    if (texture == nullptr) {
      return;
    }

    (void)static_cast<moho::CountedObject*>(texture)->ReleaseReferenceAtomic();
    texture = nullptr;
  }

  void AssignParticleTextureRef(
    moho::CParticleTexture*& slot,
    moho::CParticleTexture* const newTexture
  ) noexcept
  {
    if (slot == newTexture) {
      return;
    }

    ReleaseParticleTextureRef(slot);
    slot = newTexture;
    if (slot != nullptr) {
      static_cast<moho::CountedObject*>(slot)->AddReferenceAtomic();
    }
  }

  /**
   * Invokes scalar deleting destructor semantics for each non-null generator
   * pointer in one half-open range.
   */
  void DestroyWaveGeneratorRange(
    moho::WaveGenerator* const* const begin,
    moho::WaveGenerator* const* const end
  )
  {
    for (moho::WaveGenerator* const* it = begin; it != end; ++it) {
      delete *it;
    }
  }

  /**
   * The reallocate/insert-one arm of `WaveSystem::mWaveGenerators`'s append (the capacity-full path of the
   * vector<WaveGenerator*>::push_back the engine open-codes in WaveSystem::Load).
   */
  moho::WaveGenerator** InsertWaveGeneratorWithGrow(
    scfa::core::FastVector<moho::WaveGenerator*>& vec,
    moho::WaveGenerator** const pos,
    moho::WaveGenerator* const value
  )
  {
    using Generator = moho::WaveGenerator*;

    Generator* const start = vec.start_;
    Generator* const end = vec.end_;
    Generator* const capacityEnd = vec.capacity_;

    constexpr std::size_t kMaxCount = 0x3FFFFFFFu;

    const std::size_t currentSize = static_cast<std::size_t>(end - start);
    const std::size_t currentCapacity = static_cast<std::size_t>(capacityEnd - start);

    // _Xlen guard: the legacy count field is 30-bit; refuse to grow past it.
    if (kMaxCount - currentSize < 1u) {
      throw std::length_error("vector<T> overlong");
    }

    const std::size_t requiredSize = currentSize + 1u;

    if (currentCapacity >= requiredSize) {
      // In-place-fit arm: reserved capacity already covers the new element.
      const std::size_t tailCount = static_cast<std::size_t>(end - pos);
      if (tailCount == 0u) {
        // pos == end: the new slot is one past the live range.
        *end = value;
        vec.end_ = end + 1;
        return pos;
      }

      // Shift the live tail [pos, end) right by one slot, then drop value at pos.
      std::memmove(pos + 1, pos, tailCount * sizeof(Generator));
      vec.end_ = end + 1;
      *pos = value;
      return pos;
    }

    // Grow arm: 1.5x growth, floored to size+1, capped at 0x3FFFFFFF.
    std::size_t newCapacity = currentCapacity + (currentCapacity >> 1);
    if (kMaxCount - (currentCapacity >> 1) < currentCapacity) {
      // 1.5x would overflow the count field; fall back to the exact required size.
      newCapacity = requiredSize;
    }
    if (newCapacity < requiredSize) {
      newCapacity = requiredSize;
    }

    Generator* const newBuffer = fa::detail::allocate_checked<Generator>(newCapacity);

    const std::size_t prefixCount = static_cast<std::size_t>(pos - start);
    if (prefixCount != 0u) {
      std::memmove(newBuffer, start, prefixCount * sizeof(Generator));
    }

    Generator* const insertSlot = newBuffer + prefixCount;
    *insertSlot = value;

    const std::size_t tailCount = static_cast<std::size_t>(end - pos);
    if (tailCount != 0u) {
      std::memmove(insertSlot + 1, pos, tailCount * sizeof(Generator));
    }

    if (start != nullptr) {
      ::operator delete(static_cast<void*>(start));
    }

    vec.start_ = newBuffer;
    vec.end_ = newBuffer + requiredSize;
    vec.capacity_ = newBuffer + newCapacity;
    return insertSlot;
  }
} // namespace

namespace moho
{
  /**
   * Default-initializes every scalar lane via the member initializers, then
   * delegates to `PopulateFromLua` for the real field population.
   */
  WaveParameters::WaveParameters(
    LuaPlus::LuaObject& source
  )
  {
    PopulateFromLua(source);
  }

  /**
   * Builds one preset directly from typed engine values.
   */
  WaveParameters::WaveParameters(
    const fa::string& texturePath,
    const fa::string& rampPath,
    const moho::math::Vector3f& position,
    const float period,
    const float periodVariance,
    const float speed,
    const float speedVariance,
    const float lifetime,
    const float lifetimeVariance,
    const moho::math::Vector2f& scale,
    const float scaleVariance,
    const moho::math::Vector3f& velocityDelta,
    const float frameCount,
    const float frameRate,
    const float frameRateVariance,
    const float stripCount
  )
    : mTexturePath(texturePath)
    , mRampPath(rampPath)
    , mPosition(position)
    , mPeriod(period)
    , mPeriodVariance(periodVariance)
    , mSpeed(speed)
    , mSpeedVariance(speedVariance)
    , mLifetime(lifetime)
    , mLifetimeVariance(lifetimeVariance)
    , mScale(scale)
    , mScaleVariance(scaleVariance)
    , mVelocityDelta(velocityDelta)
    , mFrameCount(frameCount)
    , mFrameRate(frameRate)
    , mFrameRateVariance(frameRateVariance)
    , mStripCount(stripCount)
  {}

  /**
   * Tidies `mRampPath` then `mTexturePath` (reverse declaration order).
   */
  WaveParameters::~WaveParameters()
  {
    mRampPath.tidy(true, 0u);
    mTexturePath.tidy(true, 0u);
  }

  /**
   * Reads `texture`/`ramp` (strings), `position`/`velocityDelta` (1-based 3-element Lua arrays), the unconditional
   * scalar lanes (period/periodVariance/speed/speedVariance/lifetime/lifetimeVariance/ scale/scaleVariance).
   */
  void WaveParameters::PopulateFromLua(
    LuaPlus::LuaObject& source
  )
  {
    mTexturePath = source["texture"].GetString();
    mRampPath = source["ramp"].GetString();

    LuaPlus::LuaObject positionTable = source["position"];
    mPosition.x = static_cast<float>(positionTable[1].GetNumber());
    mPosition.y = static_cast<float>(positionTable[2].GetNumber());
    mPosition.z = static_cast<float>(positionTable[3].GetNumber());

    mPeriod = static_cast<float>(source["period"].GetNumber());
    mPeriodVariance = static_cast<float>(source["periodVariance"].GetNumber());
    mSpeed = static_cast<float>(source["speed"].GetNumber());
    mSpeedVariance = static_cast<float>(source["speedVariance"].GetNumber());
    mLifetime = static_cast<float>(source["lifetime"].GetNumber());
    mLifetimeVariance = static_cast<float>(source["lifetimeVariance"].GetNumber());

    mScale.x = static_cast<float>(source["scale"][1].GetNumber());
    mScale.y = static_cast<float>(source["scale"][2].GetNumber());
    mScaleVariance = static_cast<float>(source["scaleVariance"].GetNumber());

    LuaPlus::LuaObject velocityDeltaTable = source["velocityDelta"];
    mVelocityDelta.x = static_cast<float>(velocityDeltaTable[1].GetNumber());
    mVelocityDelta.y = static_cast<float>(velocityDeltaTable[2].GetNumber());
    mVelocityDelta.z = static_cast<float>(velocityDeltaTable[3].GetNumber());

    mFrameCount = source["frameCount"].IsNil() ? 1.0f : static_cast<float>(source["frameCount"].GetNumber());
    mFrameRate = source["frameRate"].IsNil() ? 1.0f : static_cast<float>(source["frameRate"].GetNumber());
    mFrameRateVariance =
      source["frameRateVariance"].IsNil() ? 0.0f : static_cast<float>(source["frameRateVariance"].GetNumber());
    mStripCount = source["stripCount"].IsNil() ? 1.0f : static_cast<float>(source["stripCount"].GetNumber());
  }

  /**
   * Default-initializes `mName`/`mPreview`/`mWaves` via the member
   * initializers, then delegates to `LoadParametersFromLua`.
   */
  WavePattern::WavePattern(
    LuaPlus::LuaObject& source
  )
  {
    LoadParametersFromLua(source);
  }

  /**
   * Tidies `mPreview` then `mName`. `mWaves` (the last-declared member) is torn down automatically by
   * `fa::vector<WaveParameters>::~vector()`.
   */
  WavePattern::~WavePattern()
  {
    mPreview.tidy(true, 0u);
    mName.tidy(true, 0u);
  }

  /**
   * Clears any existing `mWaves` contents (a no-op here since the constructor path always starts from a freshly-built
   * empty vector), reads `name`/`preview`, then appends one `WaveParameters` per entry of the `parameters` array table.
   */
  void WavePattern::LoadParametersFromLua(
    LuaPlus::LuaObject& source
  )
  {
    mWaves.clear();

    mName = source["name"].GetString();
    mPreview = source["preview"].GetString();

    LuaPlus::LuaObject parametersTable = source["parameters"];
    for (LuaPlus::LuaTableIterator iter(parametersTable, 1); iter; iter.Next()) {
      mWaves.push_back(WaveParameters(iter.GetValue()));
    }
  }

  void WaveGenerator::LoadSerializedState(
    scfa::BinaryReader& reader,
    const std::int32_t formatVersion
  )
  {
    reader.ReadString(&mPrimaryTexturePath);
    reader.ReadString(&mRampTexturePath);

    reader.ReadExact(mPosition.x);
    reader.ReadExact(mPosition.y);
    reader.ReadExact(mPosition.z);
    reader.ReadExact(mAngle);
    reader.ReadExact(mDirection.x);
    reader.ReadExact(mDirection.y);
    reader.ReadExact(mDirection.z);
    reader.ReadExact(mMinLifetime);
    reader.ReadExact(mMaxLifetime);
    reader.ReadExact(mMinUpdateInterval);
    reader.ReadExact(mMaxUpdateInterval);
    reader.ReadExact(mBeginSize);
    reader.ReadExact(mEndSize);

    if (formatVersion <= 51) {
      mRampValueScale = 1.0f;
      mMinFramerate = 1.0f;
      mMaxFramerate = 0.0f;
      mTextureSelectionRange = 1.0f;
    } else {
      reader.ReadExact(mRampValueScale);
      reader.ReadExact(mMinFramerate);
      reader.ReadExact(mMaxFramerate);
      reader.ReadExact(mTextureSelectionRange);
    }

    RefreshTextureHandlesAndSchedule();
  }

  /**
   * Recomputes spatial AABB/basis payload from wave-generator scalar lanes
   * and updates the attached spatial-db entry bounds.
   */
  void WaveGenerator::RebuildSpatialBounds()
  {
    const float sampledLifetime = static_cast<float>(MathGlobalRandomRange(mMinLifetime, mMaxLifetime));
    const float speedMagnitude =
      std::sqrt((mDirection.x * mDirection.x) + (mDirection.y * mDirection.y) + (mDirection.z * mDirection.z));
    const float dominantSize = std::max(mBeginSize, mEndSize);
    const float radius = (speedMagnitude * sampledLifetime) + (dominantSize * 0.5f);

    mBounds.Min.x = mPosition.x - radius;
    mBounds.Min.y = mPosition.y - kWaveBoundsHalfHeight;
    mBounds.Min.z = mPosition.z - radius;
    mBounds.Max.x = mPosition.x + radius;
    mBounds.Max.y = mPosition.y + kWaveBoundsHalfHeight;
    mBounds.Max.z = mPosition.z + radius;

    mBoundsCenter = mPosition;

    const float rotation = kPi - mAngle;
    const float c = std::cos(rotation);
    const float s = std::sin(rotation);
    mBoundsAxes.vX.x = c;
    mBoundsAxes.vX.y = 0.0f;
    mBoundsAxes.vX.z = s;
    mBoundsAxes.vY.x = 0.0f;
    mBoundsAxes.vY.y = 1.0f;
    mBoundsAxes.vY.z = 0.0f;
    mBoundsAxes.vZ.x = -s;
    mBoundsAxes.vZ.y = 0.0f;
    mBoundsAxes.vZ.z = c;

    mBoundsHalfExtents.x = radius;
    mBoundsHalfExtents.y = kWaveBoundsHalfHeight;
    mBoundsHalfExtents.z = radius;

    mSpatialEntry.UpdateBounds(mBounds);
  }

  /**
   * Rebuilds texture handles from stored path lanes, and refreshes spatial
   * bounds.
   */
  void WaveGenerator::RefreshTextureHandlesAndSchedule()
  {
    CParticleTexture* const newPrimaryTexture = new CParticleTexture(mPrimaryTexturePath.c_str());
    AssignParticleTextureRef(mPrimaryTexture, newPrimaryTexture);

    CParticleTexture* const newRampTexture = new CParticleTexture(mRampTexturePath.c_str());
    AssignParticleTextureRef(mRampTexture, newRampTexture);

    const float nowSeconds = scfa::time::GetSystemTimer().ElapsedSeconds();
    const float randomInitialOffset = static_cast<float>(MathGlobalRandomRange(0.0f, mMaxUpdateInterval));
    mCurrentTime = static_cast<double>(nowSeconds - randomInitialOffset);
    mUpdateInterval = MathGlobalRandomRange(mMinUpdateInterval, mMaxUpdateInterval);

    RebuildSpatialBounds();
  }

  /**
   * Initializes one wave generator, loads serialized lanes from reader, and
   * rebuilds texture/schedule/bounds runtime state.
   */
  WaveGenerator::WaveGenerator(
    SpatialDB<WaveGenerator>* const spatialStorage,
    const std::int32_t formatVersion,
    scfa::BinaryReader& reader
  )
    : mSpatialEntry{}
    , mBounds{}
    , mBoundsCenter{0.0f, 0.0f, 0.0f}
    , mBoundsAxes()
    , mBoundsHalfExtents{0.0f, 0.0f, 0.0f}
    , mCurrentTime(0.0)
    , mUpdateInterval(0.0)
    , mPrimaryTexturePath()
    , mPrimaryTexture(nullptr)
    , mRampTexturePath()
    , mRampTexture(nullptr)
    , mPosition{0.0f, 0.0f, 0.0f}
    , mAngle(0.0f)
    , mDirection{0.0f, 0.0f, 0.0f}
    , mMinLifetime(0.0f)
    , mMaxLifetime(0.0f)
    , mMinUpdateInterval(0.0f)
    , mMaxUpdateInterval(0.0f)
    , mBeginSize(0.0f)
    , mEndSize(0.0f)
    , mRampValueScale(1.0f)
    , mMinFramerate(1.0f)
    , mMaxFramerate(1.0f)
    , mTextureSelectionRange(1.0f)
  {
    mSpatialEntry.Register(spatialStorage, this, kWaveSpatialRoutingMask);
    mSpatialEntry.UpdateDissolveCutoff(kWaveDefaultDissolveCutoff);
    LoadSerializedState(reader, formatVersion);
  }

  /**
   * Initializes one wave generator directly from runtime parameter lanes,
   * then rebuilds texture handles, schedule timing, and spatial bounds.
   */
  WaveGenerator::WaveGenerator(
    SpatialDB<WaveGenerator>* const spatialStorage,
    const fa::string& primaryTexturePath,
    const fa::string& rampTexturePath,
    const moho::math::Vector3f& position,
    const float angle,
    const moho::math::Vector3f& direction,
    const moho::math::Vector2f& lifetimeRange,
    const moho::math::Vector2f& updateIntervalRange,
    const moho::math::Vector2f& sizeRange,
    const float rampValueScale,
    const moho::math::Vector2f& framerateRange,
    const float textureSelectionRange
  )
    : mSpatialEntry{}
    , mBounds{}
    , mBoundsCenter{0.0f, 0.0f, 0.0f}
    , mBoundsAxes()
    , mBoundsHalfExtents{0.0f, 0.0f, 0.0f}
    , mCurrentTime(0.0)
    , mUpdateInterval(0.0)
    , mPrimaryTexturePath(primaryTexturePath)
    , mPrimaryTexture(nullptr)
    , mRampTexturePath(rampTexturePath)
    , mRampTexture(nullptr)
    , mPosition(position)
    , mAngle(angle)
    , mDirection(direction)
    , mMinLifetime(lifetimeRange.x)
    , mMaxLifetime(lifetimeRange.y)
    , mMinUpdateInterval(updateIntervalRange.x)
    , mMaxUpdateInterval(updateIntervalRange.y)
    , mBeginSize(sizeRange.x)
    , mEndSize(sizeRange.y)
    , mRampValueScale(rampValueScale)
    , mMinFramerate(framerateRange.x)
    , mMaxFramerate(framerateRange.y)
    , mTextureSelectionRange(textureSelectionRange)
  {
    mSpatialEntry.Register(spatialStorage, this, kWaveSpatialRoutingMask);
    mSpatialEntry.UpdateDissolveCutoff(kWaveDefaultDissolveCutoff);
    RefreshTextureHandlesAndSchedule();
  }

  /**
   * Releases texture references, resets texture paths, and clears spatial-db
   * registration state for this generator.
   */
  WaveGenerator::~WaveGenerator()
  {
    ReleaseParticleTextureRef(mRampTexture);
    mRampTexturePath.tidy(true, 0u);
    ReleaseParticleTextureRef(mPrimaryTexture);
    mPrimaryTexturePath.tidy(true, 0u);
  }

  void WaveGenerator::Save(
    scfa::BinaryWriter& writer
  ) const
  {
    writer.WriteString(mPrimaryTexturePath);
    writer.WriteString(mRampTexturePath);
    writer.Write(mPosition.x);
    writer.Write(mPosition.y);
    writer.Write(mPosition.z);
    writer.Write(mAngle);
    writer.Write(mDirection.x);
    writer.Write(mDirection.y);
    writer.Write(mDirection.z);
    writer.Write(mMinLifetime);
    writer.Write(mMaxLifetime);
    writer.Write(mMinUpdateInterval);
    writer.Write(mMaxUpdateInterval);
    writer.Write(mBeginSize);
    writer.Write(mEndSize);
    writer.Write(mRampValueScale);
    writer.Write(mMinFramerate);
    writer.Write(mMaxFramerate);
    writer.Write(mTextureSelectionRange);
  }

  /**
   * Initializes wave runtime lanes, spatial registration entry, and the
   * inline generator-cache storage window.
   */
  WaveSystem::WaveSystem()
    : mSpatialMeshInstance()
    , mWaveGenerators()
    , mGeneratorCache()
  {}

  /**
   * Releases owned wave generators and restores generator cache storage to
   * inline state before member teardown.
   */
  WaveSystem::~WaveSystem()
  {
    ClearWaveGeneratorState();
  }

  /**
   * Deletes all owned wave-generator objects and resets both generator
   * storage lanes to empty runtime state.
   */
  void WaveSystem::ClearWaveGeneratorState()
  {
    DestroyWaveGeneratorRange(mWaveGenerators.begin(), mWaveGenerators.end());
    mWaveGenerators.clear();
    mGeneratorCache.ResetStorageToInline();
  }

  /**
   * Clears existing generators, resizes embedded spatial storage for current
   * map dimensions, then loads and appends serialized wave generators.
   */
  void WaveSystem::Load(
    const std::int32_t formatVersion,
    const std::int32_t mapHeight,
    const std::int32_t mapWidth,
    scfa::BinaryReader& reader
  )
  {
    ClearWaveGeneratorState();
    mSpatialMeshInstance.ResizeForMap(mapWidth, mapHeight);

    std::int32_t generatorCount = 0;
    reader.ReadExact(generatorCount);
    if (generatorCount <= 0) {
      return;
    }

    for (std::int32_t index = 0; index < generatorCount; ++index) {
      WaveGenerator* const generator = new WaveGenerator(&mSpatialMeshInstance, formatVersion, reader);

      // Binary append shape: fast in-place store when storage is allocated and has
      // spare capacity, otherwise route through the grow lane by name. This is the
      // vector<WaveGenerator*>::push_back the engine open-codes as
      // `insert(end(), 1, value)` on the capacity-full path.
      WaveGenerator** const first = mWaveGenerators.start_;
      WaveGenerator** const last = mWaveGenerators.end_;
      WaveGenerator** const capacityEnd = mWaveGenerators.capacity_;
      if (first != nullptr && static_cast<std::size_t>(last - first) < static_cast<std::size_t>(capacityEnd - first)) {
        *last = generator;
        mWaveGenerators.end_ = last + 1;
      } else {
        (void)InsertWaveGeneratorWithGrow(mWaveGenerators, last, generator);
      }
    }
  }

  /**
   * Writes generator count and each wave-generator payload in save order.
   */
  void WaveSystem::Save(
    scfa::BinaryWriter& writer
  ) const
  {
    const std::int32_t generatorCount = static_cast<std::int32_t>(mWaveGenerators.size());
    writer.Write(generatorCount);

    for (WaveGenerator* const generator : mWaveGenerators) {
      generator->Save(writer);
    }
  }

  /**
   * When the randomized update interval has elapsed, emits one world particle: seeds a `SWorldParticle` from the
   * generator's texture handles and scalar lanes.
   */
  void WaveGenerator::Update(
    double time
  )
  {
    if (time - mCurrentTime <= mUpdateInterval) {
      return;
    }

    SWorldParticle particle;
    particle.mTypeTag = "TRampAnimateFlat";
    (void)AssignCountedParticleTexturePtr(&particle.mTexture, mPrimaryTexture);
    (void)AssignCountedParticleTexturePtr(&particle.mRampTexture, mRampTexture);

    particle.mPos = mPosition;
    particle.mBlendMode = SWorldParticle::BlendMode::Mode0;
    particle.mLifetime = static_cast<float>(MathGlobalRandomRange(mMinLifetime, mMaxLifetime));
    particle.mBeginSize = mBeginSize;
    particle.mEndSize = mEndSize;
    particle.mAngle = mAngle;
    particle.mDir = mDirection;
    particle.mFramerate = static_cast<float>(MathGlobalRandomRange(mMinFramerate, mMaxFramerate));
    particle.mValue1 = static_cast<float>(1.0 / mRampValueScale);
    particle.mValue3 = static_cast<float>(1.0 / mTextureSelectionRange);

    // Random texture selection: scale the raw MT sample by the (integer-truncated)
    // texture-selection range in fixed point (high 32 bits of the 64-bit product),
    // then normalize by mValue3 (== 1 / mTextureSelectionRange). Only the raw draw
    // is taken under the global random mutex.
    const std::uint32_t textureSelectionScale =
      static_cast<std::uint32_t>(static_cast<std::int64_t>(mTextureSelectionRange));
    std::uint32_t randomSample = 0u;
    {
      std::lock_guard<std::mutex> randomLock(math_GlobalRandomMutex);
      randomSample = math_GlobalRandomStream.twister.NextUInt32();
    }
    const std::uint32_t scaledSelection = static_cast<std::uint32_t>(
      (static_cast<std::uint64_t>(textureSelectionScale) * static_cast<std::uint64_t>(randomSample)) >> 32
    );
    particle.mTextureSelection =
      static_cast<float>(static_cast<double>(scaledSelection) * static_cast<double>(particle.mValue3));
    particle.mRampSelection = 0.0f;

    sWorldParticles.AddWorldParticle(particle, nullptr);

    mUpdateInterval = MathGlobalRandomRange(mMinUpdateInterval, mMaxUpdateInterval);
    mCurrentTime = time;
  }

  /**
   * Per-frame wave update: no-ops when there are no registered generators or the frame-delta guard fails; every 5th
   * tick rebuilds the in-view generator cache from the spatial DB.
   */
  void WaveSystem::Update(
    const GeomCamera3& camera,
    const float elapsedSeconds,
    const std::int32_t tick
  )
  {
    if (mWaveGenerators.empty() || elapsedSeconds > 200.0f) {
      return;
    }

    const double now = scfa::time::GetSystemTimer().ElapsedSeconds();

    if (tick % 5 == 0) {
      // CollectInView takes the base scfa::fastvector<T>& and does an
      // unconditional delete[] when it needs to grow (FastVector::Reserve
      // has no originalVec_ to check). mGeneratorCache is a
      // FastVectorN<WaveGenerator*,100> - member storage, not a stack
      // local, but still SBO'd - so reinterpret_cast'ing it down to the
      // base type let the tree walk delete[] the inline buffer the moment
      // more than 100 generators are in view, corrupting this WaveSystem's
      // own field the same way CDecoder::DecodeCells corrupted a caller's
      // stack (00d79258). Collect into a genuinely heap-backed local
      // instead and copy the results in.
      scfa::fastvector<WaveGenerator*> collectedInView{};
      mSpatialMeshInstance.CollectInView(
        const_cast<GeomCamera3*>(&camera), collectedInView, static_cast<EEntityType>(ENTITYTYPE_Entity)
      );

      mGeneratorCache.clear();
      for (WaveGenerator* const generator : collectedInView) {
        mGeneratorCache.push_back(generator);
      }
    }

    for (WaveGenerator** it = mGeneratorCache.begin(); it != mGeneratorCache.end(); ++it) {
      (*it)->Update(now);
    }
  }
} // namespace moho
