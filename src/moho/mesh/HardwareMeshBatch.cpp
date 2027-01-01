// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "MeshBatch.h"
#include "MeshDrawLimits.h"
#include "legacy/math/X87Math.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <new>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "Mesh.h"
#include "scfa/core/utils/Global.h"
#include "scfa/core/utils/Logging.h"

#include "moho/animation/CAniPose.h"
#include "moho/animation/CAniSkel.h"
#include "moho/app/UserWorkerPool.h"
#include "moho/math/QuaternionMath.h"
#include "moho/math/VMatrix4.h"
#include "scfa/gal/EffectVariable.hpp"
#include "scfa/gal/Device.hpp"
#include "scfa/gal/DeviceContext.hpp"
#include "moho/console/CConCommand.h"
#include "moho/mesh/MeshBoneEffectPatch.h"
#include "moho/mesh/ShaderDictionary.h"
#include "scfa/gal/DrawIndexedContext.hpp"
#include "scfa/gal/Error.hpp"
#include "scfa/gal/IndexBufferContext.hpp"
#include "scfa/gal/MeshVertex.h"
#include "scfa/gal/RenderProfiler.h"
#include "scfa/gal/Texture.hpp"
#include "scfa/gal/TextureContext.h"
#include "scfa/gal/VertexBufferContext.hpp"
// The Direct3D 9 backend is Windows-only (the Linux client, issue #255).
#if SCFA_PLATFORM_WINDOWS
#include "scfa/gal/backends/d3d9/DeviceD3D9.hpp"
#include "scfa/gal/backends/d3d9/EffectTechniqueD3D9.hpp"
#endif
#include "scfa/gal/EffectTechnique.hpp"
#include "scfa/gal/MeshFormatter.h"
// The Direct3D 9 backend is Windows-only (the Linux client, issue #255).
#if SCFA_PLATFORM_WINDOWS
#include "scfa/gal/backends/d3d9/Float16HardwareVertexFormatterD3D9.hpp"
#include "scfa/gal/backends/d3d9/IndexBufferD3D9.hpp"
#include "scfa/gal/backends/d3d9/VertexBufferD3D9.hpp"
#include "scfa/gal/backends/d3d9/VertexFormatD3D9.hpp"
#endif
#include "moho/render/GeometryDebug.h"
#include "moho/render/d3d/CD3DDevice.h"
#include "moho/render/d3d/CD3DEffectTechnique.h"
#include "moho/render/d3d/ShaderVar.h"
#include "moho/render/lights/WreckGlowPatch.h"
#include "moho/resource/RScmResource.h"
#include "moho/resource/SScmFile.h"
#include "moho/terrain/water/WaterReflections.h"

namespace moho
{
  namespace
  {
    bool ren_MeshParallelRecords = true;
    TConVar<bool> gTConVar_ren_MeshParallelRecords(
      "ren_MeshParallelRecords",
      "Direct3D 11, 12 and Vulkan, with ren_MeshBoneTexture: the bones and the vertex record of every mesh a pass "
      "gathered are written on the user worker pool, once a frame, unskinned meshes included (1, the default), or "
      "bones and records one by one, and an unskinned mesh's record again in every pass (0).",
      &ren_MeshParallelRecords
    );

    /**
     * Wrap period the mesh shader's animated-time lane is reduced modulo;
     * shared with the frame/effect shader-time lanes in Mesh.cpp.
     */
    constexpr float kMeshShaderTimeWrapSeconds = 36000.0f;

    /**
     * Normalized dissolve is handed to the shader as a byte.
     */
    constexpr float kDissolveToByteScale = 255.0f;

    /**
     * Y a bone is parked at when the pose hides it or its remap index is out of
     * range; combined with a zero scale it collapses the bone's geometry.
     */
    constexpr float kHiddenBoneDepth = -1000.0f;

    /**
     * Scales the three basis rows of a row-major transform in place, leaving the
     * translation row untouched.
     */
    void ScaleTransformRows(
      VMatrix4& transform,
      const moho::math::Vector3f& scale
    )
    {
      const float axisScale[3] = {scale.x, scale.y, scale.z};

      for (std::size_t row = 0; row < 3; ++row) {
        transform.r[row].x *= axisScale[row];
        transform.r[row].y *= axisScale[row];
        transform.r[row].z *= axisScale[row];
        transform.r[row].w *= axisScale[row];
      }
    }

    /**
     * Writes one instance's bones into a skinning palette: bone `i`'s translation goes to `transPalette[i * stride]`
     * and its rotation to `rotPalette[i * stride]`.
     */
    void FillInstanceBonePalettes(
      const MeshInstance& meshInstance,
      const CAniPose& pose,
      const CAniSkel& skeleton,
      const fa::vector<std::int32_t>& boneRemapIndices,
      const std::int32_t boneCount,
      SkinPaletteEntry* const transPalette,
      SkinPaletteEntry* const rotPalette,
      const std::size_t stride
    )
    {
      const auto poseBoneCount = static_cast<std::uint32_t>(pose.mBones.end() - pose.mBones.begin());
      const float instanceScale = meshInstance.scale.x;

      for (std::int32_t boneIndex = 0; boneIndex < boneCount; ++boneIndex) {
        const std::size_t slot = static_cast<std::size_t>(boneIndex) * stride;
        const auto remapIndex = static_cast<std::uint32_t>(boneRemapIndices[static_cast<std::size_t>(boneIndex)]);

        const CAniPoseBone* const poseBone = remapIndex < poseBoneCount ? &pose.mBones.begin()[remapIndex] : nullptr;

        if (poseBone == nullptr || poseBone->mVisible == 0) {
          transPalette[slot] = SkinPaletteEntry{0.0f, kHiddenBoneDepth, 0.0f, 0.0f};
          rotPalette[slot] = SkinPaletteEntry{0.0f, 0.0f, 0.0f, 1.0f};
          continue;
        }

        const SAniSkelBone* const restBone = skeleton.GetBone(remapIndex);
        const moho::math::Quaternionf restRotation = restBone->mBoneTransform.orient_;
        const moho::math::Vector3f restOffset = restBone->mBoneTransform.pos_;

        const VTransform composite = poseBone->GetCompositeTransform();

        moho::math::Vector3f scaledOffset{
          restOffset.x * instanceScale,
          restOffset.y * instanceScale,
          restOffset.z * instanceScale,
        };

        moho::math::Vector3f rotatedOffset{};
        MultQuadVec(&rotatedOffset, &scaledOffset, &composite.orient_);

        transPalette[slot] = SkinPaletteEntry{
          composite.pos_.x + rotatedOffset.x,
          rotatedOffset.y + composite.pos_.y,
          rotatedOffset.z + composite.pos_.z,
          instanceScale,
        };

        // Hamilton product `composite.orient_ * restRotation`, transcribed from the
        // four inlined SSE blocks in `HardwareMeshBatch::Func9`/`FillBatch`. Both
        // operands are ordinary `(w,x,y,z)`-storage quaternions -
        // `moho::math::Quaternion` keeps `m_afTuple[0]=w,[1]=x,[2]=y, [3]=z` - so
        // this is the plain textbook product, with no scalar-lane reinterpret.
        // Naming the loaded slots `c0..c3` / `r0..r3` by memory index - c1*r1 -
        // c2*r2 - c2*r1 Float addition does not associate.
        const moho::math::Quaternionf& c = composite.orient_;
        const moho::math::Quaternionf& b = restRotation;
        moho::math::Quaternionf composed{
          ((c.w * b.w - c.x * b.x) - c.y * b.y) - c.z * b.z,
          ((c.w * b.x + c.y * b.z) + c.x * b.w) - c.z * b.y,
          ((c.w * b.y + c.z * b.x) + c.y * b.w) - c.x * b.z,
          ((c.x * b.y + c.w * b.z) + c.z * b.w) - c.y * b.x,
        };
        NormalizeQuatInPlace(&composed);

        // The palette hands the shader xyzw; the engine stores w, x, y, z.
        rotPalette[slot] = SkinPaletteEntry{composed.x, composed.y, composed.z, composed.w};
      }
    }

    /**
     * The fade of the pass that last chose `meshInstance`'s detail level, as its vertex record holds it.
     */
    [[nodiscard]] std::uint8_t DissolveByte(
      const MeshInstance& meshInstance
    )
    {
      return static_cast<std::uint8_t>(static_cast<std::int32_t>(meshInstance.dissolve * kDissolveToByteScale));
    }

    /**
     * The mesh effect's two bone palette texture parameters, which it only
     * declares when compiled with FAF_BONE_TEXTURE.
     */
    struct BoneTextureShaderVars
    {
      ShaderVar texture{};
      ShaderVar size{};

      BoneTextureShaderVars()
      {
        RegisterShaderVar("boneTexture", &texture, "mesh");
        RegisterShaderVar("boneTextureSize", &size, "mesh");
      }
    };

    [[nodiscard]] BoneTextureShaderVars& GetBoneTextureShaderVars()
    {
      // Never destroyed: the effect unlinks its shader-vars when it goes, and
      // that may happen after static destruction would have run.
      static BoneTextureShaderVars* const vars = new BoneTextureShaderVars();
      return *vars;
    }

    /**
     * Added in our engine implementation: the skinning palette as a vertex texture.
     *
     * The shipped renderer uploads each draw's bones into the two 80-entry shader-constant palettes, so a skinned draw
     * instances at most 80 / bones meshes - four ACUs - and every draw of every pass computes its bones again. When
     * the mesh effect reads the palette from this texture instead (compiled with FAF_BONE_TEXTURE, or patched by
     * `ren_MeshBoneTexture`), each bone is two float4 texels - translation with the instance scale in w, then the
     * rotation quaternion - packed 512 bones to a 1024-texel row. Every instance's bones get a place of their own, and
     * its vertex record carries the place as two bytes (`anim.x` high, `anim.y` low), counted in `Unit()` bones, so
     * one draw can carry as many instances as fit its vertex stream.
     *
     * An instance's bones are written once a frame for the batch that draws it and stay where they are until the next
     * frame begins: every later bucket, pass and shadow tile finds the place in the instance, and next to it the
     * vertex record its first draw formatted. `MeshRenderer::Batch` writes the bones its buckets still lack and
     * uploads once; an instance nobody prepared is written on the spot and the texture uploaded again before its
     * draw. An upload resends the texture, which draws already issued never see change: a frame only appends.
     *
     * Bones [0, 256) always hold the identity: unskinned batches carry their transform in the vertex record and index
     * the palette with their own one-byte bone indices from place 0, as the constant path seeds it.
     */
    class BonePaletteTexture
    {
    public:
      static constexpr std::uint32_t kWidth = 1024u;
      static constexpr std::uint32_t kBonesPerRow = kWidth / 2u;
      static constexpr std::uint32_t kIdentityBones = 256u;
      /**
       * A place travels as two bytes.
       */
      static constexpr std::uint32_t kMaxPlaces = 0x10000u;
      static constexpr std::uint32_t kMinRows = 8u;
      static constexpr std::uint32_t kNoBase = 0xFFFFFFFFu;
      static constexpr std::uint32_t kNoRecord = 0xFFFFFFFFu;
      /**
       * Uploads in a row a texture may be four times taller than its bones need before it is made again.
       */
      static constexpr std::uint32_t kShrinkAfter = 240u;

      BonePaletteTexture()
      {
        // An identity bone: no translation, unit scale, identity quaternion.
        mTexels.assign(2u * kIdentityBones, SkinPaletteEntry{0.0f, 0.0f, 0.0f, 1.0f});
      }

      /**
       * Starts over when a new frame began since the last set of buckets.
       */
      void BeginSet()
      {
        if (mFrame != MeshInstance::sFrameSerial || mUnit != meshbones::PlaceBones()) {
          mFrame = MeshInstance::sFrameSerial;
          Restart();
        }
      }

      /**
       * Keeps only the identity block: no instance's place or record holds any more.
       */
      void Restart()
      {
        mTexels.resize(2u * kIdentityBones);
        mRecords.clear();
        mPending.clear();
        mRecordsEnd = 0u;
        mUnit = meshbones::PlaceBones();
        if (++mEpoch == 0u) {
          mEpoch = 1u; // 0 is an instance nothing was written for
        }
        mDirty = true;
      }

      /**
       * The place of `meshInstance`'s bones when this frame wrote them for `batch`, else kNoBase.
       */
      [[nodiscard]] std::uint32_t Find(
        const MeshInstance& meshInstance,
        const std::uint32_t batch
      ) const noexcept
      {
        return (meshInstance.boneEpoch == mEpoch && meshInstance.boneBatch == batch) ? meshInstance.boneBase : kNoBase;
      }

      /**
       * The place of one posed instance's bones, written now unless this frame already wrote them for `batch`; kNoBase
       * when the texture is full.
       */
      [[nodiscard]] std::uint32_t WriteInstance(
        MeshInstance& meshInstance,
        const CAniPose& pose,
        const CAniSkel& skeleton,
        const fa::vector<std::int32_t>& boneRemapIndices,
        const std::int32_t boneCount,
        const std::uint32_t batch
      )
      {
        if (const std::uint32_t found = Find(meshInstance, batch); found != kNoBase) {
          return found;
        }

        const auto bones = static_cast<std::uint32_t>(std::max(boneCount, 0));
        const auto first = static_cast<std::uint32_t>(mTexels.size() / 2u);
        if (first / mUnit >= kMaxPlaces) {
          return kNoBase;
        }
        // Whole places, so the next instance begins on one.
        const std::uint32_t taken = (bones + mUnit - 1u) / mUnit * mUnit;
        mTexels.resize(mTexels.size() + 2u * static_cast<std::size_t>(taken));
        mDirty = true;
        if (bones > 0u) {
          SkinPaletteEntry* const texels = &mTexels[2u * static_cast<std::size_t>(first)];
          FillInstanceBonePalettes(meshInstance, pose, skeleton, boneRemapIndices, boneCount, texels, texels + 1, 2u);
        }

        meshInstance.boneEpoch = mEpoch;
        meshInstance.boneBatch = batch;
        meshInstance.boneBase = first / mUnit;
        meshInstance.boneRecord = kNoRecord;
        mWritten += bones;
        geomdebug::NoteBones(bones);
        return meshInstance.boneBase;
      }

      /**
       * The vertex record kept for `meshInstance` and `batch` this frame, `stride` bytes, or null. A record holds the
       * fade of the view it was formatted for, and another view of the frame may fade the model differently, so only
       * one formatted with `dissolve` serves.
       */
      [[nodiscard]] const std::uint8_t* Record(
        const MeshInstance& meshInstance,
        const std::uint32_t batch,
        const std::uint32_t stride,
        const std::uint8_t dissolve
      ) const noexcept
      {
        if (Find(meshInstance, batch) == kNoBase || meshInstance.boneRecord == kNoRecord || stride != mRecordStride) {
          return nullptr;
        }
        const std::uint8_t* const kept = mRecords.data() + meshInstance.boneRecord;
        return kept[0] == dissolve ? kept + 1 : nullptr;
      }

      /**
       * Whether this frame kept a record for `meshInstance` and `batch`, for any fade.
       */
      [[nodiscard]] bool HasRecord(
        const MeshInstance& meshInstance,
        const std::uint32_t batch
      ) const noexcept
      {
        return Find(meshInstance, batch) != kNoBase && meshInstance.boneRecord != kNoRecord;
      }

      /**
       * Keeps the vertex record just formatted, with `dissolve`, for an instance whose bones this frame wrote for
       * `batch`.
       */
      void KeepRecord(
        MeshInstance& meshInstance,
        const std::uint32_t batch,
        const std::uint8_t* const record,
        const std::uint32_t stride,
        const std::uint8_t dissolve
      )
      {
        if (Find(meshInstance, batch) == kNoBase) {
          return;
        }
        if (stride != mRecordStride) {
          if (!mRecords.empty()) {
            return;
          }
          mRecordStride = stride;
        }
        meshInstance.boneRecord = static_cast<std::uint32_t>(mRecords.size());
        mRecords.push_back(dissolve);
        mRecords.insert(mRecords.end(), record, record + stride);
      }

      /**
       * Takes the places for what this frame still lacks of one instance, for `WritePending`: its bones when `batch` is
       * skinned, and with `stride` its vertex record for the fade it has now. Each instance once a set. A full texture
       * leaves the instance to FillBatch, which starts the texture over.
       */
      void Want(
        const HardwareMeshBatch& batch,
        MeshInstance& meshInstance,
        const std::uint32_t bones,
        const std::uint32_t stride
      )
      {
        Pending pending{&batch, &meshInstance, kNoBase, kNoRecord};
        if (Find(meshInstance, batch.mBoneBatchId) != kNoBase) {
          if (bones != 0u) {
            CountReuse();
          }
        } else {
          std::uint32_t place = 0u; // the identity block
          if (bones != 0u) {
            const auto first = static_cast<std::uint32_t>(mTexels.size() / 2u);
            place = first / mUnit;
            if (place >= kMaxPlaces) {
              return;
            }
            pending.firstBone = first;
            mTexels.resize(mTexels.size() + 2u * static_cast<std::size_t>((bones + mUnit - 1u) / mUnit * mUnit));
            mDirty = true;
            mWritten += bones;
            geomdebug::NoteBones(bones);
          }
          meshInstance.boneEpoch = mEpoch;
          meshInstance.boneBatch = batch.mBoneBatchId;
          meshInstance.boneBase = place;
          meshInstance.boneRecord = kNoRecord;
        }
        if (stride != 0u && mRecords.empty() && mRecordsEnd == 0u) {
          mRecordStride = stride;
        }
        if (
          stride != 0u && stride == mRecordStride &&
          (meshInstance.boneRecord == kNoRecord || mRecords[meshInstance.boneRecord] != DissolveByte(meshInstance))
        ) {
          mRecordsEnd = std::max(mRecordsEnd, mRecords.size());
          pending.record = static_cast<std::uint32_t>(mRecordsEnd);
          meshInstance.boneRecord = pending.record;
          mRecordsEnd += 1u + static_cast<std::size_t>(stride);
        }
        if (pending.firstBone != kNoBase || pending.record != kNoRecord) {
          mPending.push_back(pending);
        }
      }

      /**
       * Writes what `Want` took places for, on the worker pool when it is worth a job.
       */
      void WritePending()
      {
        if (mPending.empty()) {
          return;
        }
        mRecords.resize(std::max(mRecords.size(), mRecordsEnd));
        const auto write = [this](const std::size_t begin, const std::size_t end) {
          for (std::size_t index = begin; index < end; ++index) {
            const Pending& pending = mPending[index];
            MeshInstance& instance = *pending.instance;
            instance.UpdateInterpolatedFields();
            if (pending.firstBone != kNoBase) {
              SkinPaletteEntry* const texels = &mTexels[2u * static_cast<std::size_t>(pending.firstBone)];
              pending.batch->WriteBones(instance, texels);
            }
            if (pending.record != kNoRecord) {
              std::uint8_t* const record = mRecords.data() + pending.record;
              record[0] = DissolveByte(instance);
              pending.batch->FormatPlaced(instance, record[0], record + 1);
            }
          }
        };
        constexpr std::size_t kParallelMin = 128U;
        constexpr std::size_t kParallelGrain = 32U;
        if (mPending.size() >= kParallelMin && CUserWorkerPool::ConfiguredWorkerCount() != 0U) {
          CUserWorkerPool::Get().ParallelFor(mPending.size(), kParallelGrain, write);
        } else {
          write(0U, mPending.size());
        }
        SCFA_PROFILE_COUNT("mesh.records.written", static_cast<std::int64_t>(mPending.size()));
        mPending.clear();
      }

      /**
       * A later set of buckets found an instance's bones written.
       */
      void CountReuse() noexcept
      {
        ++mReused;
        geomdebug::NoteBoneReuse();
      }

      /**
       * Bones per place: a record's two bytes times this is its instance's first bone.
       */
      [[nodiscard]] std::uint32_t Unit() const noexcept
      {
        return mUnit;
      }

      /**
       * Sends the palette to the GPU when it changed since the last upload (or the texture does not exist yet), growing
       * the texture as needed, and binds it to the mesh effect.
       */
      void Upload()
      {
        SCFA_PROFILE_COUNT("mesh.bones.written", mWritten);
        SCFA_PROFILE_COUNT("mesh.bones.reused", mReused);
        mWritten = 0u;
        mReused = 0u;
        if (!mDirty && mTexture) {
          return;
        }
        const scfa::gal::CpuProfileScope profileUpload("MeshBonesUpload");

        const auto bones = static_cast<std::uint32_t>(mTexels.size() / 2u);
        const std::uint32_t rows = (bones + kBonesPerRow - 1u) / kBonesPerRow;
        std::uint32_t height = kMinRows;
        while (height < rows) {
          height *= 2u;
        }
        // Every upload sends the whole texture, so one that stays far taller than its bones need is made again.
        mTooTall = (mTexture && height * 4u <= mRows) ? mTooTall + 1u : 0u;
        if (!mTexture || rows > mRows || mTooTall >= kShrinkAfter) {
          CreateTexture(height);
          mTooTall = 0u;
        }
        SCFA_PROFILE_COUNT("mesh.bones.uploads", 1);
        SCFA_PROFILE_COUNT("mesh.bones.uploadkb", mRows * kWidth * sizeof(SkinPaletteEntry) / 1024u);

        const RECT wholeLevel{};
        const scfa::gal::TextureLockRect lock =
          mTexture->Lock(0, wholeLevel, static_cast<int>(scfa::gal::MohoD3DLockFlags::Discard));
        auto* const destination = static_cast<std::uint8_t*>(lock.bits);
        for (std::uint32_t row = 0; row < rows; ++row) {
          const std::size_t firstTexel = static_cast<std::size_t>(row) * kWidth;
          const std::size_t texels = std::min<std::size_t>(kWidth, mTexels.size() - firstTexel);
          // Raw GPU upload: texel row blob into the locked, pitched texture.
          std::copy_n(
            &mTexels[firstTexel],
            texels,
            reinterpret_cast<SkinPaletteEntry*>(
              destination + static_cast<std::size_t>(row) * static_cast<std::size_t>(lock.pitch)
            )
          );
        }
        (void)mTexture->Unlock(lock);
        mDirty = false;

        Bind();
      }

      /**
       * Drops the texture - a default-pool resource - ahead of a device reset or shutdown, unbinding it from the effect
       * first: the effect holds a reference of its own. The next upload recreates it.
       */
      void Release()
      {
        if (mTexture) {
          BoneTextureShaderVars& vars = GetBoneTextureShaderVars();
          if (vars.texture.Exists()) {
            vars.texture.mEffectVariable->SetTexture(std::shared_ptr<scfa::gal::Texture>{});
          }
        }
        mTexture.reset();
        mRows = 0u;
        Restart();
      }

    private:
      void CreateTexture(
        const std::uint32_t rows
      )
      {
        scfa::gal::TextureContext context{};
        context.source_ = 2u; // no file data: an empty texture
        context.usage_ = 2u;  // dynamic, in the default pool
        context.format_ = scfa::gal::kTextureFormatFloat4;
        context.mipmapLevels_ = 1u;
        context.width_ = kWidth;
        context.height_ = rows;
        mTexture = scfa::gal::Device::GetInstance()->CreateTexture(&context);
        mRows = rows;
        scfa::Logf("Mesh bone palette texture: %ux%u, room for %u bones", kWidth, rows, rows * kBonesPerRow);
      }

      void Bind()
      {
        BoneTextureShaderVars& vars = GetBoneTextureShaderVars();
        if (vars.texture.Exists()) {
          vars.texture.mEffectVariable->SetTexture(mTexture);
        }
        if (vars.size.Exists()) {
          const float size[4] = {
            1.0f / static_cast<float>(kWidth), 1.0f / static_cast<float>(mRows), static_cast<float>(kWidth), 0.0f
          };
          vars.size.mEffectVariable->SetVector(size);
        }
      }

      /**
       * What one instance lacks: the first of its bones to write, or kNoBase, and its record's place, or kNoRecord.
       */
      struct Pending
      {
        const HardwareMeshBatch* batch;
        MeshInstance* instance;
        std::uint32_t firstBone;
        std::uint32_t record;
      };

      std::vector<Pending> mPending;
      std::size_t mRecordsEnd = 0u; // where the next pending record goes in mRecords
      std::vector<SkinPaletteEntry> mTexels;
      std::vector<std::uint8_t> mRecords; // the frame's kept vertex records: the fade byte, then mRecordStride bytes
      std::shared_ptr<scfa::gal::Texture> mTexture;
      std::uint32_t mRows = 0u;
      std::uint32_t mTooTall = 0u;
      std::uint32_t mRecordStride = 0u;
      std::uint32_t mUnit = 1u;
      std::uint32_t mEpoch = 1u; // what an instance's place and record are valid for; changes with every Restart
      std::uint32_t mFrame = 0u;
      std::uint32_t mWritten = 0u; // bones, since the last upload
      std::uint32_t mReused = 0u;  // instances found written, since the last upload
      bool mDirty = true;
    };

    [[nodiscard]] BonePaletteTexture& GetBonePaletteTexture()
    {
      // Never destroyed, for the reason GetBoneTextureShaderVars gives.
      static BonePaletteTexture* const palette = new BonePaletteTexture();
      return *palette;
    }

    /**
     * Added in our engine implementation: one dynamic vertex buffer that every
     * hardware batch appends its per-instance records to.
     *
     * The shipped batches each own a dynamic buffer and lock it with DISCARD
     * for every draw, so a frame renames hundreds of small buffers. Here each
     * draw's records go in behind the previous draw's with NOOVERWRITE - the
     * GPU may still be reading what came before, never the new part - and
     * only a draw that no longer fits discards the buffer and starts again at
     * its front.
     */
    class InstanceRingBuffer
    {
    public:
      static constexpr std::uint32_t kDefaultRecords = 0x4000u;

      /**
       * Copies `count` records of `stride` bytes in and returns the first one's index.
       */
      [[nodiscard]] std::uint32_t Append(
        const void* const records,
        const std::uint32_t count,
        const std::uint32_t stride
      )
      {
        if (!mBuffer || stride != mStride || count > mCapacity) {
          std::uint32_t capacity = kDefaultRecords;
          while (capacity < count) {
            capacity *= 2u;
          }

          scfa::gal::VertexBufferContext context;
          context.vertexCount_ = capacity;
          context.stride_ = stride;
          context.type_ = 3U;  // a per-instance stream
          context.usage_ = 2U; // dynamic
          mBuffer = scfa::gal::Device::GetInstance()->CreateVertexBuffer(&context);
          scfa::gal::Device::GetInstance()->CopyLockedRangeOnly(*mBuffer); // a draw reads the run just appended
          mCapacity = capacity;
          mStride = stride;
          mCursor = capacity; // so the first append discards
        }

        scfa::gal::MohoD3DLockFlags flags = scfa::gal::MohoD3DLockFlags::NoOverwrite;
        if (count > mCapacity - mCursor) {
          mCursor = 0u;
          flags = scfa::gal::MohoD3DLockFlags::Discard;
        }

        void* const destination = mBuffer->Lock(mCursor * stride, count * stride, flags);
        // Raw GPU upload: instance record blob into the locked buffer.
        std::copy_n(
          static_cast<const std::uint8_t*>(records),
          static_cast<std::size_t>(count) * stride,
          static_cast<std::uint8_t*>(destination)
        );
        mBuffer->Unlock();

        const std::uint32_t first = mCursor;
        mCursor += count;
        return first;
      }

      [[nodiscard]] const std::shared_ptr<scfa::gal::VertexBuffer>& Buffer() const noexcept
      {
        return mBuffer;
      }

      /**
       * Drops the buffer, a default-pool resource, ahead of a device reset or shutdown.
       */
      void Release() noexcept
      {
        mBuffer.reset();
        mCapacity = 0u;
        mStride = 0u;
        mCursor = 0u;
      }

    private:
      std::shared_ptr<scfa::gal::VertexBuffer> mBuffer;
      std::uint32_t mCapacity = 0u;
      std::uint32_t mStride = 0u;
      std::uint32_t mCursor = 0u;
    };

    [[nodiscard]] InstanceRingBuffer& GetInstanceRingBuffer()
    {
      // Never destroyed, for the reason GetBoneTextureShaderVars gives.
      static InstanceRingBuffer* const ring = new InstanceRingBuffer();
      return *ring;
    }

    bool ren_MeshPackedVertices = true;
    TConVar<bool> gTConVar_ren_MeshPackedVertices(
      "ren_MeshPackedVertices",
      "Direct3D 12 / Vulkan: a static mesh vertex takes 36 bytes where its values fit, 44 where its texture "
      "coordinates leave "
      "0 to 1 (1, the default), or 72 (0). Read when a mesh's batch is created.",
      &ren_MeshPackedVertices
    );

    /**
     * The static vertex layout a mesh's values allow.
     */
    enum class PackedLayout
    {
      None,   ///< a direction is longer than one: `HardwareVertex`, 72 bytes
      Wide,   ///< unit directions, a texture coordinate outside 0 to 1: `PackedWideUvHardwareVertex`, 44 bytes
      Narrow, ///< unit directions, texture coordinates from 0 to 1: `PackedHardwareVertex`, 36 bytes
    };

    [[nodiscard]] PackedLayout LayoutVerticesFit(
      const SScmVertex* const vertices,
      const std::int32_t count
    )
    {
      constexpr float kDirectionLimit = 1.001f;
      const auto directionFits = [](const float* const direction) {
        return std::abs(direction[0]) <= kDirectionLimit && std::abs(direction[1]) <= kDirectionLimit &&
          std::abs(direction[2]) <= kDirectionLimit;
      };
      const auto texCoordFits = [](const float value) {
        return value >= 0.0f && value <= 1.0f;
      };
      bool texCoordsFit = true;
      for (std::int32_t index = 0; index < count; ++index) {
        const SScmVertex& vertex = vertices[index];
        if (!directionFits(vertex.mNormal) || !directionFits(vertex.mTangent) || !directionFits(vertex.mBinormal)) {
          return PackedLayout::None;
        }
        texCoordsFit = texCoordsFit && texCoordFits(vertex.mTexCoord0[0]) && texCoordFits(vertex.mTexCoord0[1]) &&
          texCoordFits(vertex.mTexCoord1[0]) && texCoordFits(vertex.mTexCoord1[1]);
      }
      return texCoordsFit ? PackedLayout::Narrow : PackedLayout::Wide;
    }

    /**
     * `std::lround` for the small values packed here, without the library call: it was a quarter of a
     * 70 ms frame that built new units' meshes. The sum is exact in double, so the result is the same.
     */
    [[nodiscard]] std::int32_t RoundHalfAway(
      const float value
    ) noexcept
    {
      const double wide = static_cast<double>(value);
      return static_cast<std::int32_t>(wide < 0.0 ? wide - 0.5 : wide + 0.5);
    }

    void PackDirection(
      std::int8_t* const packed,
      const float* const direction
    )
    {
      for (int axis = 0; axis < 3; ++axis) {
        packed[axis] = static_cast<std::int8_t>(RoundHalfAway(std::clamp(direction[axis], -1.0f, 1.0f) * 127.0f));
      }
      packed[3] = 0;
    }

    [[nodiscard]] std::uint16_t PackTexCoord(
      const float value
    )
    {
      return static_cast<std::uint16_t>(RoundHalfAway(value * 65535.0f));
    }

    /**
     * Every 256 meshes, how many vertices went in which format, for the memory this saves.
     */
    void NotePackedVertices(
      const PackedLayout layout,
      const std::int32_t vertexCount
    )
    {
      static std::uint32_t meshes[3] = {0U, 0U, 0U};
      static std::uint64_t vertices[3] = {0U, 0U, 0U};
      const auto slot = static_cast<std::size_t>(layout);
      ++meshes[slot];
      vertices[slot] += static_cast<std::uint64_t>(vertexCount);
      if (((meshes[0] + meshes[1] + meshes[2]) & 0xFFU) == 0U) {
        constexpr double kMegabyte = 1024.0 * 1024.0;
        const double saved = (static_cast<double>(vertices[2]) *
                                (sizeof(scfa::gal::HardwareVertex) - sizeof(scfa::gal::PackedHardwareVertex)) +
                              static_cast<double>(vertices[1]) *
                                (sizeof(scfa::gal::HardwareVertex) - sizeof(scfa::gal::PackedWideUvHardwareVertex))) /
          kMegabyte;
        scfa::Logf(
          "Mesh vertices: %u meshes packed (%llu vertices), %u packed with float texture coordinates (%llu vertices), "
          "%.1f MB saved; "
          "%u kept the original format (%llu vertices)",
          meshes[2],
          static_cast<unsigned long long>(vertices[2]),
          meshes[1],
          static_cast<unsigned long long>(vertices[1]),
          saved,
          meshes[0],
          static_cast<unsigned long long>(vertices[0])
        );
      }
    }

    /**
     * The ring buffer record FillBatch put the current draw's first instance at.
     */
    std::uint32_t sDrawFirstInstanceRecord = 0u;

    /**
     * Added in our engine implementation: the single-pass technique a batch's
     * first draw began and left open, so the batch's further draws only commit
     * their parameter changes instead of beginning the technique and its pass
     * all over again. `HardwareMeshBatch::EndBatch` closes it. Batches draw one
     * at a time.
     */
    scfa::gal::EffectTechnique* sOpenPassTechnique = nullptr;
  } // namespace

  /**
   * Destroys one `HardwareMeshBatch`: releases this batch's own GPU resources through `ReleaseGpuResources`.
   */
  HardwareMeshBatch::~HardwareMeshBatch()
  {
    ReleaseGpuResources();
  }

  /**
   * Releases every GPU-resource handle this batch owns and resets the base batch counters this instance derived during
   * `Initialize`.
   */
  void HardwareMeshBatch::ReleaseGpuResources() noexcept
  {
    mVertexCount = 0;
    mIndexCount = 0;
    mBoneCount = 0;
    mAttachCount = 0;
    mMaxInstancesPerDraw = 0;
    mActiveInstanceBudget = 0;

    mIndexBuffer.reset();
    mStaticVertexBuffer.reset();
    mDynamicVertexBuffer.reset();
    mVertexFormat.reset();

    if (mScratchVertexData != nullptr) {
      ::operator delete[](mScratchVertexData);
      mScratchVertexData = nullptr;
    }
  }

  /**
   * Added in our engine implementation (ren_ModernProps): missiles, some units and effects draw with the shaders of
   * trees and rocks. Their folder tells them apart.
   */
  static bool DrawsLikePropButIsNone(
    const fa::string& annotation,
    const RScmResource& model
  )
  {
    const std::string shader = ResolveShaderAnnotationName(annotation).c_str();
    if (shader != "NormalMappedAlpha" && shader != "VertexNormal" && shader != "NormalMappedTerrain") {
      return false;
    }
    std::string path = model.mName.c_str();
    std::ranges::transform(path, path.begin(), [](const unsigned char c) {
      return static_cast<char>(std::tolower(c));
    });
    return path.contains("/projectiles/") || path.contains("/units/") || path.contains("/effects/");
  }

  /**
   * Seeds the base batch counters, then builds the static GPU buffers for the mesh: derives the max instances-per-draw
   * budget from the device's primitive cap (non-remap batches only).
   */
  void HardwareMeshBatch::Initialize(
    const MeshLOD* const lod,
    const bool remapToReferenceResource,
    const std::shared_ptr<RScmResource> referenceResource,
    const std::shared_ptr<RScmResource> currentResource
  )
  {
    // Base initialization seeds mUseBoneRemap / mCurrentResource / counters
    // (vertex/index/triangle/bone counts) from the mesh resource.
    MeshBatch::Initialize(lod, remapToReferenceResource, referenceResource, currentResource);
    mIsWreckage = std::string_view(lod->mat.mShaderAnnotation.c_str()).starts_with("Wreckage");
    mIsNoProp = DrawsLikePropButIsNone(lod->mat.mShaderAnnotation, *currentResource);

    scfa::gal::Device* const device = scfa::gal::Device::GetInstance();
    const scfa::gal::DeviceContext* const deviceContext = device->GetDeviceContext();

    const SScmFile* const mesh = currentResource->mFile.get();

    // --- Static index buffer, in the same order as the SCM triangles. ---
    // Added in our engine implementation (ren_MeshAutoLod): the LOD's generated levels, once made, follow it.
    const autolod::LevelSet* const autoLevels = lod != nullptr ? lod->autoLevels.get() : nullptr;
    const std::size_t autoIndexCount = autoLevels != nullptr ? autoLevels->indices.size() : 0U;
    mAutoLevelRanges.clear();
    SelectAutoLevel(0U);
    {
      scfa::gal::IndexBufferContext indexContext;
      indexContext.size_ = static_cast<std::uint32_t>(mIndexCount) + static_cast<std::uint32_t>(autoIndexCount);
      // Some D3D11 drivers truncate a triangle list at index 0xffff. This is
      // a valid SCM vertex. Widen only the GPU buffer for meshes that can use it.
      const bool wide = deviceContext->mDeviceType == scfa::gal::DeviceApi::Direct3D11 && mVertexCount > UINT16_MAX &&
        indexContext.size_ <= UINT32_MAX / sizeof(std::uint32_t);
      indexContext.format_ = wide ? 2U : 1U;
      indexContext.type_ = 1U;
      mIndexBuffer = device->CreateIndexBuffer(&indexContext);

      const auto copyIndices = [&](auto* dest) {
        auto* const next = std::copy_n(scm_file::GetIndices(*mesh), mIndexCount, dest);
        if (autoIndexCount != 0U) {
          std::copy_n(autoLevels->indices.data(), autoIndexCount, next);
        }
      };
      auto* const mapped = mIndexBuffer->Lock(0U, 0U, scfa::gal::MohoD3DLockFlags::None);
      if (wide) {
        copyIndices(reinterpret_cast<std::uint32_t*>(mapped));
      } else {
        copyIndices(reinterpret_cast<std::uint16_t*>(mapped));
      }
      if (autoIndexCount != 0U) {
        for (const autolod::Level& level : autoLevels->levels) {
          mAutoLevelRanges.push_back(
            IndexRange{static_cast<std::uint32_t>(mIndexCount) + level.firstIndex, level.indexCount}
          );
        }
      }
      mIndexBuffer->Unlock();
      device->ReleaseBufferCopy(
        *mIndexBuffer
      ); // Added in our engine implementation: nothing locks a mesh's buffers again
    }

    // --- Vertex declaration + static vertex buffer. ---
    scfa::gal::MeshFormatter* const formatter = scfa::gal::GetHardwareVertexFormatter();
    const SScmVertex* const sourceVertices = scm_file::GetVertices(*mesh);

    // Changed in our engine implementation (ren_MeshPackedVertices): half the memory on the renderers that
    // take the packed format. A mesh whose texture coordinates leave 0 to 1 keeps them as floats (44
    // bytes); one with a direction longer than one keeps the original format.
    const scfa::gal::DeviceApi deviceApi = deviceContext->mDeviceType;
    const PackedLayout layout =
      (ren_MeshPackedVertices &&
       (deviceApi == scfa::gal::DeviceApi::Direct3D12 || deviceApi == scfa::gal::DeviceApi::Vulkan))
      ? LayoutVerticesFit(sourceVertices, mVertexCount)
      : PackedLayout::None;
    NotePackedVertices(layout, mVertexCount);
    std::uint32_t vertexStride = 0U;
    switch (layout) {
    case PackedLayout::Narrow:
      mVertexFormat = device->CreateVertexFormat(scfa::gal::kPackedHardwareVertexFormat);
      vertexStride = static_cast<std::uint32_t>(sizeof(scfa::gal::PackedHardwareVertex));
      break;
    case PackedLayout::Wide:
      mVertexFormat = device->CreateVertexFormat(scfa::gal::kPackedWideUvHardwareVertexFormat);
      vertexStride = static_cast<std::uint32_t>(sizeof(scfa::gal::PackedWideUvHardwareVertex));
      break;
    case PackedLayout::None:
      mVertexFormat = formatter->CreateVertexFormat(0);
      vertexStride = formatter->GetVertexStride(0, 0);
      break;
    }

    scfa::gal::VertexBufferContext vertexContext;
    vertexContext.vertexCount_ = static_cast<std::uint32_t>(mVertexCount);
    vertexContext.stride_ = vertexStride;
    vertexContext.type_ = 2U;
    vertexContext.usage_ = 1U;

    mStaticVertexBuffer = device->CreateVertexBuffer(&vertexContext);

    auto* mappedVertices =
      static_cast<std::uint8_t*>(mStaticVertexBuffer->Lock(0U, 0U, scfa::gal::MohoD3DLockFlags::None));

    for (std::int32_t vertexIndex = 0; vertexIndex < mVertexCount; ++vertexIndex) {
      const SScmVertex& source = sourceVertices[vertexIndex];

      if (layout == PackedLayout::Wide) {
        auto& packed = *reinterpret_cast<scfa::gal::PackedWideUvHardwareVertex*>(mappedVertices);
        packed.position[0] = source.mLocalPositionX;
        packed.position[1] = source.mLocalPositionY;
        packed.position[2] = source.mLocalPositionZ;
        PackDirection(packed.normal, source.mNormal);
        PackDirection(packed.tangent, source.mTangent);
        PackDirection(packed.binormal, source.mBinormal);
        packed.texCoords[0] = source.mTexCoord0[0];
        packed.texCoords[1] = source.mTexCoord0[1];
        packed.texCoords[2] = source.mTexCoord1[0];
        packed.texCoords[3] = source.mTexCoord1[1];
        packed.boneIndices[0] = source.mBoneIndex;
        packed.boneIndices[1] = source.mBoneIndex1;
        packed.boneIndices[2] = source.mBoneIndex2;
        packed.boneIndices[3] = source.mBoneIndex3;
        mappedVertices += vertexStride;
        continue;
      }
      if (layout == PackedLayout::Narrow) {
        auto& packed = *reinterpret_cast<scfa::gal::PackedHardwareVertex*>(mappedVertices);
        packed.position[0] = source.mLocalPositionX;
        packed.position[1] = source.mLocalPositionY;
        packed.position[2] = source.mLocalPositionZ;
        PackDirection(packed.normal, source.mNormal);
        PackDirection(packed.tangent, source.mTangent);
        PackDirection(packed.binormal, source.mBinormal);
        packed.texCoords[0] = PackTexCoord(source.mTexCoord0[0]);
        packed.texCoords[1] = PackTexCoord(source.mTexCoord0[1]);
        packed.texCoords[2] = PackTexCoord(source.mTexCoord1[0]);
        packed.texCoords[3] = PackTexCoord(source.mTexCoord1[1]);
        packed.boneIndices[0] = source.mBoneIndex;
        packed.boneIndices[1] = source.mBoneIndex1;
        packed.boneIndices[2] = source.mBoneIndex2;
        packed.boneIndices[3] = source.mBoneIndex3;
        mappedVertices += vertexStride;
        continue;
      }

      scfa::gal::MeshVertex staging{};
      staging.position[0] = source.mLocalPositionX;
      staging.position[1] = source.mLocalPositionY;
      staging.position[2] = source.mLocalPositionZ;
      staging.normal[0] = source.mNormal[0];
      staging.normal[1] = source.mNormal[1];
      staging.normal[2] = source.mNormal[2];
      staging.tangent[0] = source.mTangent[0];
      staging.tangent[1] = source.mTangent[1];
      staging.tangent[2] = source.mTangent[2];
      staging.binormal[0] = source.mBinormal[0];
      staging.binormal[1] = source.mBinormal[1];
      staging.binormal[2] = source.mBinormal[2];
      staging.texCoord0[0] = source.mTexCoord0[0];
      staging.texCoord0[1] = source.mTexCoord0[1];
      staging.texCoord1[0] = source.mTexCoord1[0];
      staging.texCoord1[1] = source.mTexCoord1[1];
      staging.boneIndices[0] = source.mBoneIndex;
      staging.boneIndices[1] = source.mBoneIndex1;
      staging.boneIndices[2] = source.mBoneIndex2;
      staging.boneIndices[3] = source.mBoneIndex3;

      formatter->WriteFormattedVertex(0, mappedVertices, staging, 0);
      mappedVertices += vertexStride;
    }

    mStaticVertexBuffer->Unlock();
    device->ReleaseBufferCopy(*mStaticVertexBuffer); // Added in our engine implementation: as the index buffer above
  }

  /**
   * Grows the dynamic per-instance vertex buffer (and its CPU scratch mirror) so it can hold `instanceCount` instances,
   * clamped to the batch's max-instances-per-draw budget.
   */
  void HardwareMeshBatch::PrepareBatch(
    const std::int32_t instanceCount
  )
  {
    const std::int32_t instanceCap = InstanceCap(UsesBoneTexture());
    if (instanceCount <= mActiveInstanceBudget || mActiveInstanceBudget >= instanceCap) {
      return;
    }

    // New budget = min(requested, cap).
    mActiveInstanceBudget = (instanceCount < instanceCap) ? instanceCount : instanceCap;

    scfa::gal::MeshFormatter* const formatter = scfa::gal::GetHardwareVertexFormatter();
    const std::uint32_t perInstanceStride = formatter->GetVertexStride(1, 0);

    // Reallocate the CPU staging mirror to match the new instance budget.
    if (mScratchVertexData != nullptr) {
      ::operator delete[](mScratchVertexData);
    }
    mScratchVertexData =
      ::operator new(static_cast<std::size_t>(perInstanceStride) * static_cast<std::size_t>(mActiveInstanceBudget));
  }

  /**
   * Binds this batch's GPU vertex declaration and static index buffer on the
   * active device before drawing.
   */
  void HardwareMeshBatch::BindBuffers()
  {
    scfa::gal::Device* const device = scfa::gal::Device::GetInstance();
    device->SetVertexDeclaration(mVertexFormat);
    device->SetBufferIndices(mIndexBuffer);
  }

  /**
   * Hardware-instanced draw of one packed slice.
   */
  void HardwareMeshBatch::DrawBatch(
    const std::int32_t packedCount
  )
  {
    if (packedCount == 0) {
      return;
    }

    CD3DDevice* const d3dDevice = D3D_GetDevice();
    auto* const device = scfa::gal::Device::GetInstance();

    // Ensure the process-wide hardware vertex formatter singleton is realized
    // before the draw (the call is kept only for its lazy-init side effect).
    (void)scfa::gal::GetHardwareVertexFormatter();

    CD3DEffect* const effect = d3dDevice->GetCurEffect();
    if (effect == nullptr) {
      return;
    }

    // FAF: bones FillBatch had to write for this draw alone reach the GPU
    // first. When MeshRenderer::Batch prepared them all this does nothing.
    if (UsesBoneTexture()) {
      GetBonePaletteTexture().Upload();
    }

    // Stream 0: static geometry, drawn once per `packedCount` instances.
    device->SetVertexBuffer(0, mStaticVertexBuffer, packedCount, 0);
    // Stream 1: per-instance dynamic data, one advance per instance. FAF: read
    // from the shared ring buffer, where FillBatch appended this draw.
    device->SetVertexBuffer(1, GetInstanceRingBuffer().Buffer(), 1, static_cast<int>(sDrawFirstInstanceRecord));

    scfa::gal::DrawIndexedContext drawContext;
    drawContext.topology_ = scfa::gal::DrawContext::TOPOLOGY_TRIANGLELIST;
    drawContext.vertexCount_ = mVertexCount;
    const std::uint32_t first = mDrawRange.count != 0U ? mDrawRange.first : 0U;
    const std::uint32_t count = mDrawRange.count != 0U ? mDrawRange.count : static_cast<std::uint32_t>(mIndexCount);
    const std::uint32_t limit = device->GetDeviceContext()->mMaxPrimitiveCount;

    // Issue every slice inside the same pass, with the same palette, vertex
    // streams and instance records. Only the requested index range advances.
    const auto draw = [&]() {
      try {
        meshdraw::ForEachSlice(first, count, limit, [&](const std::uint32_t start, const std::uint32_t length) {
          drawContext.startIndex_ = start;
          drawContext.indexCount_ = length;
          device->DrawIndexedPrimitive(&drawContext);
        });
      } catch (const scfa::gal::Error& error) {
        scfa::Die("%s(%d) %s", error.GetFile(), error.GetLine(), error.what());
      }
    };

    scfa::gal::EffectTechnique* const technique = effect->mCurrentTechnique.get();

    // FAF: a batch too big for one draw began the technique and its pass anew
    // for every draw, re-applying every state of the pass each time. A
    // single-pass technique now stays begun from the batch's first draw to
    // EndBatch, and the later draws only commit the parameters that changed
    // since (the skinning palettes). Multi-pass techniques keep the loop below.
    // The two open-pass draws are FAF's, as the per-pass draw below does.
    if (sOpenPassTechnique != nullptr && technique == sOpenPassTechnique) {
#if SCFA_PLATFORM_WINDOWS
      // Only the Direct3D 9 device keeps a pass open (below), so the technique is a D3D9 one.
      static_cast<scfa::gal::EffectTechniqueD3D9*>(technique)->CommitChanges();
#endif
      draw();
      return;
    }

    const int passCount = technique->BeginTechnique();
    if (passCount == 1 && device->GetDeviceContext()->mDeviceType == scfa::gal::DeviceApi::Direct3D9) {
      technique->BeginPass(0);
      draw();
      sOpenPassTechnique = technique;
      return;
    }

    for (int pass = 0; pass < passCount; ++pass) {
      technique->BeginPass(pass);
      // Only the draw is guarded; a gal
      // error is fatal, the handler hands the error's file, line and text to
      // `scfa::Die`.
      draw();
      technique->EndPass();
    }
    technique->EndTechnique();
    // drawContext destructor runs automatically (RAII).
  }

  /**
   * End-of-batch hook. The hardware batch has no per-batch teardown work. FAF divergence: ends the pass and technique
   * DrawBatch left open for the batch's draws.
   */
  void HardwareMeshBatch::EndBatch()
  {
    if (sOpenPassTechnique != nullptr) {
      scfa::gal::EffectTechnique* const technique = sOpenPassTechnique;
      sOpenPassTechnique = nullptr;
      technique->EndPass();
      technique->EndTechnique();
    }
  }

  /**
   * Packs one draw call's worth of per-instance vertex records. It walks
   * `[*current, end)` - advancing `*current` as it goes, so the caller's loop
   * resumes where this one stopped - and for every instance that still has a
   * live pose it stages one instance vertex into the CPU scratch buffer through
   * the hardware vertex formatter's stream-class-1 packer, then uploads the
   * whole run into the dynamic per-instance vertex buffer in one lock.
   *
   * Skinned batches (`mUseBoneRemap`) additionally fill this instance's slice of
   * the two global GPU skinning palettes: `transPalette` takes the bone's world
   * position with the instance's scale in `w`, `rotPalette` takes the composite
   * bone rotation as `xyzw`. A bone the pose hides - or one whose remap index
   * falls outside either the pose or the skeleton - is pushed to y = -1000 with
   * zero scale, which is how the shipped shader makes it disappear. Unskinned
   * batches instead carry the instance transform itself in the vertex record and
   * leave the palettes at the identity this function seeds them to on entry.
   *
   * Both palettes are uploaded to the mesh effect once, after the run.
   *
   * Returns the number of instances actually packed, which is what
   * `MeshBatch::Render` hands to `DrawBatch`.
   */
  bool ren_MeshPaletteUsedOnly = true;
  namespace
  {
    TConVar<bool> gTConVar_ren_MeshPaletteUsedOnly(
      "ren_MeshPaletteUsedOnly",
      "Direct3D 12 / Vulkan: a mesh batch sends only the bones its instances use (1, the default), or both whole bone "
      "palettes (0). Read at each batch.",
      &ren_MeshPaletteUsedOnly
    );

    /**
     * Hands the first bones of the two constant palettes, those of `instances` instances, to the mesh effect.
     */
    void SendBonePalettes(
      const std::int32_t instances,
      const std::int32_t boneCount
    )
    {
      MeshShaderPaletteVar& transPaletteVar = meshShaderVarTransPalette;
      MeshShaderPaletteVar& rotPaletteVar = meshShaderVarRotPalette;
      std::uint32_t transEntries = static_cast<std::uint32_t>(transPaletteVar.mPalette.size());
      std::uint32_t rotEntries = static_cast<std::uint32_t>(rotPaletteVar.mPalette.size());
      // Changed in our engine implementation (ren_MeshPaletteUsedOnly): this draw reads only the bones
      // of the instances packed above. Direct3D 12 and Vulkan take just those; the older renderers keep
      // their whole array.
      const scfa::gal::DeviceApi deviceApi = scfa::gal::Device::GetInstance()->GetDeviceContext()->mDeviceType;
      if (
        ren_MeshPaletteUsedOnly && deviceApi != scfa::gal::DeviceApi::Direct3D9 &&
        deviceApi != scfa::gal::DeviceApi::Direct3D10 && deviceApi != scfa::gal::DeviceApi::Direct3D11
      ) {
        const std::uint32_t used = static_cast<std::uint32_t>(std::max(std::max(instances, 1) * boneCount, 1));
        transEntries = std::min(transEntries, used);
        rotEntries = std::min(rotEntries, used);
      }
      if (transPaletteVar.Exists()) {
        transPaletteVar.mEffectVariable->SetValue(
          transPaletteVar.mPalette.begin(), transEntries * static_cast<std::uint32_t>(sizeof(SkinPaletteEntry))
        );
      }
      if (rotPaletteVar.Exists()) {
        rotPaletteVar.mEffectVariable->SetValue(
          rotPaletteVar.mPalette.begin(), rotEntries * static_cast<std::uint32_t>(sizeof(SkinPaletteEntry))
        );
      }
    }
  } // namespace

  void HardwareMeshBatch::StageLook(
    const MeshInstance& instance,
    const std::uint8_t dissolve,
    scfa::gal::MeshVertex& staging
  ) const
  {
    staging.color = instance.color;
    staging.meshColor = instance.meshColor;
    // `fmod(float, float)`.
    staging.shaderTime =
      static_cast<float>(fa::fmod(static_cast<float>(instance.gameTick), kMeshShaderTimeWrapSeconds));
    // Added in our engine implementation (ren_WreckGlow): the shader's clock starts over after an hour, when an old
    // wreck would look new again; it counts as made with the map then.
    if (mIsWreckage && lights::ren_WreckGlow != 0) {
      const auto frameTick = static_cast<std::int32_t>(MeshRenderer::GetInstance()->instanceListSize);
      if (frameTick - instance.gameTick > static_cast<std::int32_t>(kMeshShaderTimeWrapSeconds) - 100) {
        staging.shaderTime = 0.0f;
      }
    }
    staging.useSecondaryData = mUseSecondaryData;
    staging.parameter = (&instance.parameters)[mParameterAnnotation];
    staging.scroll[0] =
      instance.scroll1.x + ((instance.scroll2.x - instance.scroll1.x) * MeshInstance::sCurrentInterpolant);
    staging.scroll[1] =
      instance.scroll1.y + ((instance.scroll2.y - instance.scroll1.y) * MeshInstance::sCurrentInterpolant);
    // Meshes with a second texture place scroll with it; the shaders of trees and rocks leave it alone otherwise.
    if (mIsNoProp && mUseSecondaryData == 0U) {
      staging.scroll[1] = 1.0f;
    }
    staging.dissolve = dissolve;
  }

  void HardwareMeshBatch::StagePlace(
    const MeshInstance& instance,
    scfa::gal::MeshVertex& staging
  )
  {
    VMatrix4 place;
    place.Set(instance.curOrientation, instance.interpolatedPosition);
    ScaleTransformRows(place, instance.scale);
    CopyTransform4x4(&staging.transform, place);
  }

  void HardwareMeshBatch::WriteBones(
    const MeshInstance& instance,
    SkinPaletteEntry* const texels
  ) const
  {
    const CAniPose& pose = *instance.curPose;
    FillInstanceBonePalettes(instance, pose, *pose.mSkeleton, mBoneRemapIndices, mBoneCount, texels, texels + 1, 2u);
  }

  void HardwareMeshBatch::FormatPlaced(
    const MeshInstance& instance,
    const std::uint8_t dissolve,
    std::uint8_t* const record
  ) const
  {
    scfa::gal::MeshVertex staging{};
    StageLook(instance, dissolve, staging);
    // Where its bones are, or the identity block at 0 and its own transform.
    staging.instanceIndex = static_cast<std::uint8_t>(instance.boneBase >> 8u);
    staging.bonePaletteBase = static_cast<std::uint8_t>(instance.boneBase & 0xFFu);
    if (mUseBoneRemap != 0) {
      CopyTransform4x4(&staging.transform, VMatrix4::sIdentity);
    } else {
      StagePlace(instance, staging);
    }
    scfa::gal::GetHardwareVertexFormatter()->WriteFormattedVertex(1, record, staging, 0);
  }

  std::int32_t HardwareMeshBatch::FillBatch(
    MeshInstance**& current,
    MeshInstance** const end,
    const bool reflectedOnly
  )
  {
    // FAF: whether the mesh effect reads the bones from the bone palette
    // texture instead of the two shader-constant palettes.
    const bool boneTexture = UsesBoneTexture();

    // FAF divergence (see MeshBatch::Initialize): a batch with a zero instance
    // budget cannot draw. Consume the whole run, so MeshBatch::Render's loop
    // ends instead of re-entering here forever, and do it before the palette
    // seed below, which indexes by bone and would write past the palette for a
    // skeleton larger than it.
    const std::int32_t instanceCap = InstanceCap(boneTexture);
    if (instanceCap <= 0) {
      current = end;
      return 0;
    }

    MeshShaderPaletteVar& transPaletteVar = meshShaderVarTransPalette;
    MeshShaderPaletteVar& rotPaletteVar = meshShaderVarRotPalette;
    SkinPaletteEntry* const transPalette = transPaletteVar.mPalette.begin();
    SkinPaletteEntry* const rotPalette = rotPaletteVar.mPalette.begin();

    scfa::gal::MeshFormatter* const formatter = scfa::gal::GetHardwareVertexFormatter();

    // Seed every bone slot this batch owns with an identity transform, so a
    // batch that packs fewer instances than the palette holds leaves no stale
    // bones behind. (The bone palette texture keeps its own identity block.)
    if (!boneTexture) {
      for (std::int32_t boneIndex = 0; boneIndex < mBoneCount; ++boneIndex) {
        transPalette[boneIndex] = SkinPaletteEntry{0.0f, 0.0f, 0.0f, 1.0f};
        rotPalette[boneIndex] = SkinPaletteEntry{0.0f, 0.0f, 0.0f, 1.0f};
      }
    }

    // One draw is capped by the dynamic buffer's instance budget; the caller
    // re-enters for whatever is left over. FAF: and by the current cap, which
    // may have shrunk since PrepareBatch sized the budget.
    const std::int32_t remaining = static_cast<std::int32_t>(end - current);
    const std::int32_t instanceBudget = std::min({remaining, mActiveInstanceBudget, instanceCap});
    if (instanceBudget == 0) {
      return 0;
    }

    // Added in our engine implementation: with the bones in the bone palette texture, the record an instance's first
    // draw of the frame formats serves its later passes and shadow tiles. Not under the geometry debug view, which
    // tints by the level drawn.
    BonePaletteTexture& bonePalette = GetBonePaletteTexture();
    if (boneTexture) {
      bonePalette.BeginSet(); // a draw outside MeshRenderer::Batch may be the frame's first
    }
    const bool keepRecords =
      boneTexture && (mUseBoneRemap != 0 || ren_MeshParallelRecords) && !geomdebug::ren_GeometryDebug;

    scfa::gal::MeshVertex staging{};
    const std::uint32_t instanceStride = formatter->GetVertexStride(1, 0);

    std::int32_t packedCount = 0;
    std::uint32_t scratchOffset = 0;
    const bool shipsMirror = reflectedOnly && water::WaterMirrorShare() > 0.0f;

    while (current != end) {
      MeshInstance* const meshInstance = *current;

      // The reflection pass only draws instances that are flagged reflectable.
      if (!reflectedOnly || meshInstance->isReflected == 1U || (shipsMirror && meshInstance->isReflected != 0U)) {
        const std::uint8_t dissolveByte = DissolveByte(*meshInstance);
        if (keepRecords) {
          const std::uint8_t* const kept =
            bonePalette.Record(*meshInstance, mBoneBatchId, instanceStride, dissolveByte);
          if (kept != nullptr) {
            std::memcpy(static_cast<std::uint8_t*>(mScratchVertexData) + scratchOffset, kept, instanceStride);
            scratchOffset += instanceStride;
            ++packedCount;
            ++current;
            if (packedCount >= instanceBudget) {
              break;
            }
            continue;
          }
          if (bonePalette.HasRecord(*meshInstance, mBoneBatchId)) {
            SCFA_PROFILE_COUNT("mesh.bones.refaded", 1); // kept for another view's fade
          }
        }

        // Changed in our engine implementation: the instance holds its pose and the pose its
        // skeleton through this draw, so they need no counted copies, which were over 1 % of a
        // frame.
        meshInstance->UpdateInterpolatedFields();
        const CAniPose* const pose = meshInstance->curPose.get();

        // An instance whose pose (or whose pose's skeleton) has gone away is
        // skipped without consuming a slot in the draw.
        const CAniSkel* const skeleton = pose != nullptr ? pose->mSkeleton.get() : nullptr;

        if (pose != nullptr && skeleton != nullptr) {
          staging.instanceIndex = static_cast<std::uint8_t>(packedCount);
          StageLook(*meshInstance, dissolveByte, staging);
          if (geomdebug::ren_GeometryDebug) {
            // The geometry debug view: team colour by the level drawn.
            staging.color = static_cast<std::int32_t>(geomdebug::LevelColor(mDrawLevel));
          }

          bool packInstance = true;
          if (mUseBoneRemap != 0 && boneTexture) {
            // FAF: skinned, with the bones in the bone palette texture. The
            // record carries the bones' place, high byte where the instance
            // index went; MeshRenderer::Batch usually wrote the bones already.
            CopyTransform4x4(&staging.transform, VMatrix4::sIdentity);

            std::uint32_t base =
              bonePalette.WriteInstance(*meshInstance, *pose, *skeleton, mBoneRemapIndices, mBoneCount, mBoneBatchId);
            if (base == BonePaletteTexture::kNoBase) {
              // The texture is full. Draw what is packed and start the texture
              // over on the next call - or now, when nothing is packed yet.
              if (packedCount > 0) {
                break;
              }
              bonePalette.Restart();
              base =
                bonePalette.WriteInstance(*meshInstance, *pose, *skeleton, mBoneRemapIndices, mBoneCount, mBoneBatchId);
            }
            packInstance = (base != BonePaletteTexture::kNoBase);
            staging.instanceIndex = static_cast<std::uint8_t>(base >> 8u);
            staging.bonePaletteBase = static_cast<std::uint8_t>(base & 0xFFu);
          } else if (mUseBoneRemap != 0) {
            // Skinned: the vertex record carries no transform of its own - every
            // vertex is placed by the bone palette entries filled below.
            staging.bonePaletteBase =
              static_cast<std::uint8_t>(static_cast<std::int8_t>(packedCount) * static_cast<std::int8_t>(mBoneCount));
            CopyTransform4x4(&staging.transform, VMatrix4::sIdentity);

            FillInstanceBonePalettes(
              *meshInstance,
              *pose,
              *skeleton,
              mBoneRemapIndices,
              mBoneCount,
              transPalette + staging.bonePaletteBase,
              rotPalette + staging.bonePaletteBase,
              1u
            );
          } else {
            // Unskinned: one instance transform, scaled per axis, in the record.
            staging.bonePaletteBase = 0;
            if (boneTexture) {
              // FAF: base 0 of the bone palette texture, its identity block.
              staging.instanceIndex = 0;
            }

            meshInstance->UpdateInterpolatedFields();

            StagePlace(*meshInstance, staging);
          }

          if (packInstance) {
            std::uint8_t* const record = static_cast<std::uint8_t*>(mScratchVertexData) + scratchOffset;
            formatter->WriteFormattedVertex(1, record, staging, 0);
            if (keepRecords) {
              bonePalette.KeepRecord(*meshInstance, mBoneBatchId, record, instanceStride, dissolveByte);
            }

            scratchOffset += instanceStride;
            ++packedCount;
          }
        }
      }

      ++current;
      if (packedCount >= instanceBudget) {
        break;
      }
    }

    // Upload the packed run in one discard lock, then publish both palettes to
    // the mesh effect.
    //
    // FAF divergence: the run is appended to the shared instance ring buffer
    // rather than discarding a buffer of this batch's own, and the constant
    // palettes only go out when the shader reads them.
    if (packedCount > 0) {
      sDrawFirstInstanceRecord =
        GetInstanceRingBuffer().Append(mScratchVertexData, static_cast<std::uint32_t>(packedCount), instanceStride);
    }

    if (!boneTexture) {
      SendBonePalettes(packedCount, mBoneCount);
    }

    return packedCount;
  }

  /**
   * True when the loaded mesh effect declares `boneTexture`, i.e. it was compiled with FAF_BONE_TEXTURE (see
   * `CD3DEffect::InitEffectFromFile`) and reads the skinning palette from the bone palette texture.
   */
  bool HardwareMeshBatch::UsesBoneTexture()
  {
    return GetBoneTextureShaderVars().texture.Exists();
  }

  /**
   * How many instances one draw of this batch may carry. That is the budget `Initialize` derived, except for a skinned
   * batch whose bones come from the bone palette texture: the 80-bone palette no longer limits it.
   */
  std::int32_t HardwareMeshBatch::InstanceCap(
    const bool boneTexture
  ) const
  {
    if (mUseBoneRemap == 0 || !boneTexture) {
      return mMaxInstancesPerDraw;
    }
    if (mBoneCount <= 0 || mVertexCount <= 0 || mTriangleCount <= 0) {
      return 0;
    }

    const scfa::gal::DeviceContext* const context = scfa::gal::Device::GetInstance()->GetDeviceContext();
    const auto primitiveCap =
      static_cast<std::uint32_t>(meshdraw::InstanceBudget(context->mMaxPrimitiveCount, mTriangleCount));
    return static_cast<std::int32_t>(std::min(primitiveCap, InstanceRingBuffer::kDefaultRecords));
  }

  /**
   * Added in our engine implementation. Empties the bone palette texture down to its identity block when a new frame
   * began. `MeshRenderer::PrepareBonePalettes` calls it for each batch map it builds.
   */
  void HardwareMeshBatch::BeginBonePalettes()
  {
    GetBonePaletteTexture().BeginSet();
  }

  bool HardwareMeshBatch::PreparesRecords()
  {
    return ren_MeshParallelRecords;
  }

  /**
   * Writes the bones of every posed instance of one skinned bucket into the bone palette texture, unless this frame
   * already did; `FillBatch` finds each instance's place in the instance. With ren_MeshParallelRecords the vertex
   * records too, of unskinned buckets as well, and `UploadBonePalettes` writes them all.
   */
  void HardwareMeshBatch::PrepareBonePalettes(
    const fa::vector<MeshInstance*>& instances
  )
  {
    BonePaletteTexture& palette = GetBonePaletteTexture();
    if (ren_MeshParallelRecords) {
      const std::uint32_t bones = mUseBoneRemap != 0 ? static_cast<std::uint32_t>(std::max(mBoneCount, 0)) : 0u;
      if (mUseBoneRemap != 0 && bones == 0u) {
        return;
      }
      const std::uint32_t stride = geomdebug::ren_GeometryDebug ? 0u : RecordStride();
      for (MeshInstance* const meshInstance : instances) {
        const CAniPose* const pose = meshInstance->curPose.get();
        if (pose != nullptr && pose->mSkeleton.get() != nullptr) {
          palette.Want(*this, *meshInstance, bones, stride);
        }
      }
      return;
    }
    if (mUseBoneRemap == 0 || mBoneCount <= 0 || instances.empty()) {
      return;
    }

    for (MeshInstance* const meshInstance : instances) {
      if (palette.Find(*meshInstance, mBoneBatchId) != BonePaletteTexture::kNoBase) {
        palette.CountReuse();
        continue;
      }
      // No counted copies, as in FillBatch.
      meshInstance->UpdateInterpolatedFields();
      const CAniPose* const pose = meshInstance->curPose.get();
      const CAniSkel* const skeleton = pose != nullptr ? pose->mSkeleton.get() : nullptr;
      if (pose != nullptr && skeleton != nullptr) {
        // A full texture leaves the instance to FillBatch, which starts the texture over.
        (void)palette.WriteInstance(*meshInstance, *pose, *skeleton, mBoneRemapIndices, mBoneCount, mBoneBatchId);
      }
    }
  }

  /**
   * Added in our engine implementation.
   *
   * Sends the bones written since the last upload to the GPU.
   */
  void HardwareMeshBatch::UploadBonePalettes()
  {
    GetBonePaletteTexture().WritePending();
    GetBonePaletteTexture().Upload();
  }

  std::uint32_t HardwareMeshBatch::RecordStride()
  {
    return scfa::gal::GetHardwareVertexFormatter()->GetVertexStride(1, 0);
  }

  void HardwareMeshBatch::FormatRecord(
    const MeshInstance& instance,
    std::uint8_t* const record
  ) const
  {
    // As FillBatch writes one that carries its own place: no bones, and none of the values that change by the frame.
    scfa::gal::MeshVertex staging{};
    staging.color = instance.color;
    staging.meshColor = instance.meshColor;
    staging.shaderTime =
      static_cast<float>(fa::fmod(static_cast<float>(instance.gameTick), kMeshShaderTimeWrapSeconds));
    staging.useSecondaryData = mUseSecondaryData;
    staging.parameter = (&instance.parameters)[mParameterAnnotation];
    staging.scroll[0] = instance.scroll2.x;
    staging.scroll[1] = instance.scroll2.y;
    staging.dissolve = 0xFFU;
    VMatrix4 place;
    place.Set(instance.startTransform.orient_, instance.startTransform.pos_);
    ScaleTransformRows(place, instance.scale);
    CopyTransform4x4(&staging.transform, place);
    scfa::gal::GetHardwareVertexFormatter()->WriteFormattedVertex(1, record, staging, 0);
  }

  void HardwareMeshBatch::RenderRecords(
    const std::uint8_t* const records,
    const std::int32_t count
  )
  {
    const bool boneTexture = UsesBoneTexture();
    const std::int32_t most =
      std::min(InstanceCap(boneTexture), static_cast<std::int32_t>(InstanceRingBuffer::kDefaultRecords));
    if (most <= 0 || count <= 0) {
      return;
    }
    if (!boneTexture) { // each vertex goes through a bone, here one that changes nothing
      SkinPaletteEntry* const translations = meshShaderVarTransPalette.mPalette.begin();
      SkinPaletteEntry* const rotations = meshShaderVarRotPalette.mPalette.begin();
      std::fill_n(translations, mBoneCount, SkinPaletteEntry{0.0f, 0.0f, 0.0f, 1.0f});
      std::fill_n(rotations, mBoneCount, SkinPaletteEntry{0.0f, 0.0f, 0.0f, 1.0f});
      SendBonePalettes(1, mBoneCount);
    }
    const std::uint32_t stride = RecordStride();
    BindBuffers();
    for (std::int32_t first = 0; first < count; first += most) {
      const std::int32_t part = std::min(most, count - first);
      sDrawFirstInstanceRecord = GetInstanceRingBuffer().Append(
        records + static_cast<std::size_t>(first) * stride, static_cast<std::uint32_t>(part), stride
      );
      DrawBatch(part);
      SCFA_PROFILE_COUNT("mesh.draws", 1);
      SCFA_PROFILE_COUNT("mesh.instances", part);
      SCFA_PROFILE_COUNT("mesh.triangles", static_cast<std::int64_t>(part) * mTriangleCount);
      geomdebug::NoteMeshDraw(part, mTriangleCount, mTriangleCount, 0U);
    }
    EndBatch();
  }

  /**
   * Added in our engine implementation. Releases the two default-pool resources every hardware batch shares - the bone
   * palette texture and the instance ring buffer - which a device reset needs gone. Both come back on first use.
   */
  void HardwareMeshBatch::ReleaseSharedBuffers()
  {
    GetBonePaletteTexture().Release();
    GetInstanceRingBuffer().Release();
    sOpenPassTechnique = nullptr;
  }

  /**
   * The base `MeshBatch` constructor, this class's vptr, the handles and scratch pointer
   * null, then `Initialize` (called directly -- the dynamic type is known) with by-value copies of both resources.
   */
  HardwareMeshBatch::HardwareMeshBatch(
    const MeshLOD* const lod,
    const bool remapToReferenceResource,
    std::shared_ptr<RScmResource> referenceResource,
    std::shared_ptr<RScmResource> currentResource
  )
    : MeshBatch()
    , mStaticVertexBuffer()
    , mDynamicVertexBuffer()
    , mScratchVertexData(nullptr)
  {
    // Added in our engine implementation: never 0, which an instance nothing was written for holds.
    static std::atomic<std::uint32_t> sLastBoneBatchId{0};
    do {
      mBoneBatchId = ++sLastBoneBatchId;
    } while (mBoneBatchId == 0u);
    Initialize(lod, remapToReferenceResource, referenceResource, currentResource);
  }
  /**
   * The world transforms the mesh effect places `meshInstance` with under `batch`, as row-major 3x4 matrices that take
   * a column vector (the ray scene's form): one per skinned bone, or a single one for an unskinned batch.
   */
  bool MeshInstanceRayTransforms(
    const MeshBatch& batch,
    MeshInstance& meshInstance,
    std::vector<std::array<float, 12>>& out
  )
  {
    out.clear();
    const auto store = [&out](const float (&rows)[4][3]) {
      std::array<float, 12> transform{};
      for (int row = 0; row < 3; ++row) {
        for (int column = 0; column < 3; ++column) {
          transform[static_cast<std::size_t>(row * 4 + column)] = rows[column][row];
        }
        transform[static_cast<std::size_t>(row * 4 + 3)] = rows[3][row];
      }
      out.push_back(transform);
    };
    meshInstance.UpdateInterpolatedFields();
    if (batch.mUseBoneRemap == 0) {
      VMatrix4 instanceTransform;
      instanceTransform.Set(meshInstance.curOrientation, meshInstance.interpolatedPosition);
      ScaleTransformRows(instanceTransform, meshInstance.scale);
      const float rows[4][3] = {
        {instanceTransform.r[0].x, instanceTransform.r[0].y, instanceTransform.r[0].z},
        {instanceTransform.r[1].x, instanceTransform.r[1].y, instanceTransform.r[1].z},
        {instanceTransform.r[2].x, instanceTransform.r[2].y, instanceTransform.r[2].z},
        {instanceTransform.r[3].x, instanceTransform.r[3].y, instanceTransform.r[3].z},
      };
      store(rows);
      return true;
    }
    const CAniPose* const pose = meshInstance.curPose.get();
    const CAniSkel* const skeleton = (pose != nullptr) ? pose->mSkeleton.get() : nullptr;
    if (pose == nullptr || skeleton == nullptr || batch.mBoneCount <= 0) {
      return false;
    }
    const auto boneCount = static_cast<std::size_t>(batch.mBoneCount);
    std::vector<SkinPaletteEntry> translations(boneCount);
    std::vector<SkinPaletteEntry> rotations(boneCount);
    FillInstanceBonePalettes(
      meshInstance,
      *pose,
      *skeleton,
      batch.mBoneRemapIndices,
      batch.mBoneCount,
      translations.data(),
      rotations.data(),
      1U
    );
    for (std::size_t bone = 0U; bone < boneCount; ++bone) {
      const SkinPaletteEntry& t = translations[bone];
      const SkinPaletteEntry& q = rotations[bone];
      const float s = t.w;
      const float x2 = 2.0f * q.x;
      const float y2 = 2.0f * q.y;
      const float z2 = 2.0f * q.z;
      const float w2 = 2.0f * q.w;
      const float xx2 = q.x * x2;
      const float yy2 = q.y * y2;
      const float zz2 = q.z * z2;
      const float xy2 = q.x * y2;
      const float xz2 = q.x * z2;
      const float xw2 = q.x * w2;
      const float yz2 = q.y * z2;
      const float yw2 = q.y * w2;
      const float zw2 = q.z * w2;
      const float rows[4][3] = {
        {s * (1.0f - (yy2 + zz2)), s * (xy2 + zw2), s * (xz2 - yw2)},
        {s * (xy2 - zw2), s * (1.0f - (xx2 + zz2)), s * (yz2 + xw2)},
        {s * (xz2 + yw2), s * (yz2 - xw2), s * (1.0f - (xx2 + yy2))},
        {t.x, t.y, t.z},
      };
      store(rows);
    }
    return true;
  }

} // namespace moho
