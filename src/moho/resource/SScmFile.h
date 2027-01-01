// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

#include "legacy/containers/Vector.h"

namespace moho
{
  /**
   * One `.scm` mesh vertex as stored in the file image (0x44 bytes).
   *
   * Three readers walk the vertex array: `RScmResource`'s constructor takes the
   * mesh bounding box over the positions, `CAniSkel::UpdateBoneBounds` grows
   * each bone's box, and `HardwareMeshBatch::Initialize` copies every vertex
   * into a `scfa::gal::MeshVertex` for the vertex formatter. The vector names
   * come from that last copy: +0x0C lands in the formatter's NORMAL input,
   * +0x18 in TANGENT, +0x24 in BINORMAL.
   */
  struct SScmVertex
  {
    float mLocalPositionX;
    float mLocalPositionY;
    float mLocalPositionZ;
    float mNormal[3];
    float mTangent[3];
    float mBinormal[3];
    float mTexCoord0[2];
    float mTexCoord1[2];
    std::uint8_t mBoneIndex; // the bone the vertex is rigidly bound to
    std::uint8_t mBoneIndex1;
    std::uint8_t mBoneIndex2;
    std::uint8_t mBoneIndex3;
  };

  static_assert(offsetof(SScmVertex, mLocalPositionX) == 0x00, "SScmVertex::mLocalPositionX offset must be 0x00");
  static_assert(offsetof(SScmVertex, mLocalPositionY) == 0x04, "SScmVertex::mLocalPositionY offset must be 0x04");
  static_assert(offsetof(SScmVertex, mLocalPositionZ) == 0x08, "SScmVertex::mLocalPositionZ offset must be 0x08");
  static_assert(offsetof(SScmVertex, mNormal) == 0x0C, "SScmVertex::mNormal offset must be 0x0C");
  static_assert(offsetof(SScmVertex, mTangent) == 0x18, "SScmVertex::mTangent offset must be 0x18");
  static_assert(offsetof(SScmVertex, mBinormal) == 0x24, "SScmVertex::mBinormal offset must be 0x24");
  static_assert(offsetof(SScmVertex, mTexCoord0) == 0x30, "SScmVertex::mTexCoord0 offset must be 0x30");
  static_assert(offsetof(SScmVertex, mTexCoord1) == 0x38, "SScmVertex::mTexCoord1 offset must be 0x38");
  static_assert(offsetof(SScmVertex, mBoneIndex) == 0x40, "SScmVertex::mBoneIndex offset must be 0x40");
  static_assert(sizeof(SScmVertex) == 0x44, "SScmVertex size must be 0x44");

  /**
   * Header of an in-memory `.scm` model file.
   *
   * Field offsets follow the SCM file header layout:
   *   - `mVertexOffset` is the byte offset of the vertex array the
   *     hardware-batch fill loop reads from.
   *   - `mVertexCount` is the vertex count.
   *   - `mIndexDataOffset` is the byte offset of the 16-bit index
   *     buffer the fill path copies verbatim into the GPU index buffer.
   */
  struct SScmFile
  {
    char mMagic[4]; // "MODL"
    std::uint32_t mVersion;
    std::uint32_t mBoneTableOffset;
    /**
     * Skinned bone count - the number of bones a pose blends and the number of
     * GPU skinning-palette slots one instance of this mesh occupies.
     * `MeshBatch::Initialize` seeds `mBoneCount` from here, and
     * `MeshInstance::UpdateInterpolatedFields` passes it to
     * `CAniPose::InterpolatePose`. Distinct from
     * `mBoneTotalCount`, which also counts attachment bones; their
     * difference is `MeshBatch::mAttachCount`.
     */
    std::uint32_t mSkinBoneCount;
    std::uint32_t mVertexOffset; // byte offset of the SScmVertex array
    std::uint32_t mExtraVertexOffset;
    std::uint32_t mVertexCount;
    std::uint32_t mIndexDataOffset; // SCM 16-bit index-data offset
    /**
     * 16-bit index count; the triangle count is this divided by three (then
     * the signed magic-divide by 3).
     */
    std::uint32_t mIndexCount;
    std::uint32_t mInfoOffset;
    std::uint32_t mInfoCount;
    /**
     * Total bone-table entries, skinned bones plus attachment bones.
     */
    std::uint32_t mBoneTotalCount;
  };

  static_assert(offsetof(SScmFile, mBoneTableOffset) == 0x08, "SScmFile::mBoneTableOffset offset must be 0x08");
  static_assert(offsetof(SScmFile, mVertexOffset) == 0x10, "SScmFile::mVertexOffset offset must be 0x10");
  static_assert(offsetof(SScmFile, mVertexCount) == 0x18, "SScmFile::mVertexCount offset must be 0x18");
  static_assert(offsetof(SScmFile, mIndexDataOffset) == 0x1C, "SScmFile::mIndexDataOffset offset must be 0x1C");
  static_assert(offsetof(SScmFile, mSkinBoneCount) == 0x0C, "SScmFile::mSkinBoneCount offset must be 0x0C");
  static_assert(offsetof(SScmFile, mIndexCount) == 0x20, "SScmFile::mIndexCount offset must be 0x20");
  static_assert(offsetof(SScmFile, mBoneTotalCount) == 0x2C, "SScmFile::mBoneTotalCount offset must be 0x2C");

  namespace scm_file
  {
    inline constexpr std::size_t kBoneNamesAt = 0x40u;     // after the fixed 0x40-byte header
    inline constexpr std::size_t kBoneRecordBytes = 0x6Cu; // `SScmBoneRecord` (CAniSkel.cpp)

    /**
     * Base pointer of the packed SCM vertex records inside the file image.
     */
    [[nodiscard]] inline const SScmVertex* GetVertices(
      const SScmFile& file
    ) noexcept
    {
      const auto* const fileBase = reinterpret_cast<const std::uint8_t*>(&file);
      return reinterpret_cast<const SScmVertex*>(fileBase + file.mVertexOffset);
    }

    /**
     * Base pointer of the packed 16-bit SCM index buffer inside the file image.
     */
    [[nodiscard]] inline const std::uint16_t* GetIndices(
      const SScmFile& file
    ) noexcept
    {
      const auto* const fileBase = reinterpret_cast<const std::uint8_t*>(&file);
      return reinterpret_cast<const std::uint16_t*>(fileBase + file.mIndexDataOffset);
    }

    /**
     * Base pointer of the packed SCM bone-name string block, which starts immediately after the fixed 0x40-byte
     * on-disk header. File-image blob access, same as `GetVertices`/`GetIndices`.
     */
    [[nodiscard]] inline const char* GetBoneNames(
      const SScmFile& file
    ) noexcept
    {
      const auto* const fileBase = reinterpret_cast<const std::uint8_t*>(&file);
      return reinterpret_cast<const char*>(fileBase + kBoneNamesAt);
    }

    /**
     * Added in our engine implementation (https://github.com/Draiget/scfa-re/issues/1000): whether a `.scm` of `size`
     * bytes holds every bone, name, vertex and index that its header, vertices and indices name. No reader looks again.
     */
    [[nodiscard]] bool FileHoldsAll(const char* bytes, std::size_t size) noexcept;

    /**
     * Fills one scratch vector with a pointer per bone into the SCM bone-name string block, which starts at file offset
     * 0x40 and stores the names back-to-back as null-terminated strings.
     */
    void FillBoneNamePointers(const SScmFile& file, fa::vector<const char*>& outNamePointers);
  } // namespace scm_file
} // namespace moho
