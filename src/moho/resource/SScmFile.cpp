// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/resource/SScmFile.h"

#include <algorithm>
#include <cstddef>
#include <cstring>

#include "moho/resource/FileNames.h"

namespace moho::scm_file
{
  bool FileHoldsAll(
    const char* const bytes,
    const std::size_t size
  ) noexcept
  {
    if (size < sizeof(SScmFile)) {
      return false;
    }
    SScmFile file;
    std::memcpy(&file, bytes, sizeof(file));
    const auto holds = [size](const std::uint64_t at, const std::uint64_t count, const std::uint64_t bytesOfOne) {
      return count == 0u || at + count * bytesOfOne <= size;
    };
    if (
      !resource_file::HoldsNames(bytes, size, kBoneNamesAt, file.mBoneTotalCount) ||
      !holds(file.mBoneTableOffset, file.mBoneTotalCount, kBoneRecordBytes) ||
      !holds(file.mVertexOffset, file.mVertexCount, sizeof(SScmVertex)) ||
      !holds(file.mIndexDataOffset, file.mIndexCount, sizeof(std::uint16_t))
    ) {
      return false;
    }

    // The numbers of bones and vertices inside the file are used as they are too.
    std::uint32_t bonesUsed = file.mSkinBoneCount;
    const char* const vertexBones = bytes + file.mVertexOffset + offsetof(SScmVertex, mBoneIndex);
    for (std::size_t vertex = 0; vertex < file.mVertexCount; ++vertex) {
      const std::uint32_t bone = static_cast<std::uint8_t>(vertexBones[vertex * sizeof(SScmVertex)]);
      bonesUsed = std::max(bonesUsed, bone + 1u);
    }
    std::uint32_t verticesUsed = 0u;
    const char* const indices = bytes + file.mIndexDataOffset;
    for (std::size_t at = 0; at < file.mIndexCount; ++at) {
      std::uint16_t vertex = 0u;
      std::memcpy(&vertex, indices + at * sizeof(vertex), sizeof(vertex));
      verticesUsed = std::max(verticesUsed, vertex + 1u);
    }
    return bonesUsed <= file.mBoneTotalCount && verticesUsed <= file.mVertexCount;
  }

  /**
   * Fills one scratch vector with a pointer per bone into the SCM bone-name string block at file offset 0x40. The names
   * sit back-to-back as null-terminated strings, so each entry starts one past the previous terminator.
   */
  void FillBoneNamePointers(
    const SScmFile& file,
    fa::vector<const char*>& outNamePointers
  )
  {
    const std::uint32_t boneCount = file.mBoneTotalCount;
    outNamePointers.resize(boneCount);

    const char* cursor = GetBoneNames(file);
    for (std::uint32_t boneIndex = 0; boneIndex < boneCount; ++boneIndex) {
      outNamePointers.begin()[boneIndex] = cursor;
      cursor += std::strlen(cursor) + 1;
    }
  }
} // namespace moho::scm_file
