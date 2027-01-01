// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/mesh/MeshAutoLod.h"

#include <algorithm>
#include <cfloat>
#include <chrono>
#include <cstring>
#include <future>
#include <numeric>
#include <system_error>
#include <utility>

#include <meshoptimizer.h>

#include "moho/resource/SScmFile.h"
#include "platform/GiveWay.h"

namespace moho::autolod
{
  namespace
  {
    constexpr std::size_t kAttributeCount = 7U; // normal, then both texture coordinates
    constexpr float kNearest = 1.0e-3f;         // the smallest distance pixels are counted at

    [[nodiscard]] bool SamePosition(
      const SScmVertex& left,
      const SScmVertex& right
    ) noexcept
    {
      return std::memcmp(&left.mLocalPositionX, &right.mLocalPositionX, sizeof(float) * 3U) == 0;
    }

    [[nodiscard]] bool PositionLess(
      const SScmVertex& left,
      const SScmVertex& right
    ) noexcept
    {
      return std::memcmp(&left.mLocalPositionX, &right.mLocalPositionX, sizeof(float) * 3U) < 0;
    }

    [[nodiscard]] bool IndicesInRange(
      const std::uint16_t* const indices,
      const std::uint32_t indexCount,
      const std::uint32_t vertexCount
    ) noexcept
    {
      for (std::uint32_t index = 0U; index < indexCount; ++index) {
        if (indices[index] >= vertexCount) {
          return false;
        }
      }
      return true;
    }
  } // namespace

  std::vector<std::uint8_t> BoneBoundaryLocks(
    const SScmVertex* const vertices,
    const std::uint32_t vertexCount,
    const std::uint16_t* const indices,
    const std::uint32_t indexCount
  )
  {
    std::vector<std::uint8_t> locks(vertexCount, 0U);
    if (vertexCount == 0U || !IndicesInRange(indices, indexCount, vertexCount)) {
      return locks;
    }

    // A triangle that joins two bones keeps all three corners.
    for (std::uint32_t first = 0U; first + 2U < indexCount; first += 3U) {
      const std::uint16_t a = indices[first];
      const std::uint16_t b = indices[first + 1U];
      const std::uint16_t c = indices[first + 2U];
      const std::uint8_t bone = vertices[a].mBoneIndex;
      if (vertices[b].mBoneIndex != bone || vertices[c].mBoneIndex != bone) {
        locks[a] = locks[b] = locks[c] = 1U;
      }
    }

    // So do vertices of different bones at one position: two parts that touch.
    std::vector<std::uint32_t> order(vertexCount);
    std::iota(order.begin(), order.end(), 0U);
    std::sort(order.begin(), order.end(), [vertices](const std::uint32_t left, const std::uint32_t right) {
      return PositionLess(vertices[left], vertices[right]);
    });
    for (std::uint32_t begin = 0U; begin < vertexCount;) {
      std::uint32_t end = begin + 1U;
      bool mixed = false;
      while (end < vertexCount && SamePosition(vertices[order[begin]], vertices[order[end]])) {
        mixed = mixed || vertices[order[end]].mBoneIndex != vertices[order[begin]].mBoneIndex;
        ++end;
      }
      if (mixed) {
        for (std::uint32_t at = begin; at < end; ++at) {
          locks[order[at]] = 1U;
        }
      }
      begin = end;
    }
    return locks;
  }

  LevelSet Generate(
    const SScmVertex* const vertices,
    const std::uint32_t vertexCount,
    const std::uint16_t* const indices,
    const std::uint32_t indexCount,
    const Options& options
  )
  {
    LevelSet result;
    const std::uint32_t usableIndexCount = indexCount - indexCount % 3U;
    if (
      vertexCount == 0U || usableIndexCount < 3U || options.maximumLevels == 0U ||
      !IndicesInRange(indices, usableIndexCount, vertexCount)
    ) {
      return result;
    }

    std::vector<unsigned int> source(indices, indices + usableIndexCount);
    std::vector<unsigned int> simplified(usableIndexCount);

    std::vector<float> attributes(static_cast<std::size_t>(vertexCount) * kAttributeCount);
    for (std::uint32_t vertex = 0U; vertex < vertexCount; ++vertex) {
      float* const out = &attributes[static_cast<std::size_t>(vertex) * kAttributeCount];
      const SScmVertex& in = vertices[vertex];
      out[0] = in.mNormal[0];
      out[1] = in.mNormal[1];
      out[2] = in.mNormal[2];
      out[3] = in.mTexCoord0[0];
      out[4] = in.mTexCoord0[1];
      out[5] = in.mTexCoord1[0];
      out[6] = in.mTexCoord1[1];
    }
    const float weights[kAttributeCount] = {
      options.normalWeight,
      options.normalWeight,
      options.normalWeight,
      options.texCoordWeight,
      options.texCoordWeight,
      options.texCoordWeight,
      options.texCoordWeight,
    };

    std::vector<std::uint8_t> locks = BoneBoundaryLocks(vertices, vertexCount, indices, usableIndexCount);
    for (std::uint8_t& lock : locks) {
      lock = lock != 0U ? static_cast<std::uint8_t>(meshopt_SimplifyVertex_Lock) : std::uint8_t{0U};
    }

    const unsigned int simplifyOptions = meshopt_SimplifyErrorAbsolute |
      (options.pruneLooseParts ? meshopt_SimplifyPrune : 0U) |
      (options.clampAttributeError ? meshopt_SimplifyErrorClamped : 0U);
    const std::uint32_t floorIndexCount = std::max(options.minimumTriangles, 1U) * 3U;

    std::uint32_t previousCount = usableIndexCount;
    float previousError = 0.0f;
    for (std::uint32_t level = 0U; level < options.maximumLevels; ++level) {
      std::uint32_t target = static_cast<std::uint32_t>(static_cast<float>(previousCount) * options.levelRatio);
      target = std::max(target - target % 3U, floorIndexCount);
      if (target >= previousCount) {
        break;
      }

      // Always from the original triangles, so a level's error is its distance from the model.
      float error = 0.0f;
      const std::size_t count = meshopt_simplifyWithAttributes(
        simplified.data(),
        source.data(),
        source.size(),
        &vertices[0].mLocalPositionX,
        vertexCount,
        sizeof(SScmVertex),
        attributes.data(),
        sizeof(float) * kAttributeCount,
        weights,
        kAttributeCount,
        locks.data(),
        target,
        FLT_MAX,
        simplifyOptions,
        &error
      );
      if (count < 3U || static_cast<float>(count) > static_cast<float>(previousCount) * options.minimumGain) {
        break;
      }

      meshopt_optimizeVertexCache(simplified.data(), simplified.data(), count, vertexCount);

      Level entry;
      entry.firstIndex = static_cast<std::uint32_t>(result.indices.size());
      entry.indexCount = static_cast<std::uint32_t>(count);
      entry.error = std::max(error, previousError);
      result.levels.push_back(entry);
      for (std::size_t index = 0U; index < count; ++index) {
        result.indices.push_back(static_cast<std::uint16_t>(simplified[index]));
      }

      previousCount = static_cast<std::uint32_t>(count);
      previousError = entry.error;
    }
    return result;
  }

  namespace
  {
    struct Job
    {
      std::vector<SScmVertex> vertices;
      std::vector<std::uint16_t> indices;
      Options options;
      std::shared_ptr<ComingLevels> result;
    };

    void Work(
      const std::vector<Job>& jobs
    )
    {
      for (const Job& job : jobs) {
        job.result->levels = Generate(
          job.vertices.data(),
          static_cast<std::uint32_t>(job.vertices.size()),
          job.indices.data(),
          static_cast<std::uint32_t>(job.indices.size()),
          job.options
        );
        job.result->ready.store(true, std::memory_order_release);
      }
    }

    std::vector<Job>& WaitingJobs()
    {
      static std::vector<Job> jobs;
      return jobs;
    }
  } // namespace

  std::shared_ptr<const ComingLevels> GenerateInBackground(
    const SScmVertex* const vertices,
    const std::uint32_t vertexCount,
    const std::uint16_t* const indices,
    const std::uint32_t indexCount,
    const Options& options
  )
  {
    auto result = std::make_shared<ComingLevels>();
    if (vertices == nullptr || indices == nullptr) {
      result->ready.store(true, std::memory_order_release);
      return result;
    }
    WaitingJobs().push_back(Job{{vertices, vertices + vertexCount}, {indices, indices + indexCount}, options, result});
    TendBackground();
    return result;
  }

  void TendBackground()
  {
    // Never destroyed: the program doesn't wait at its end for lists nobody will draw. The thread uses its jobs only.
    [[clang::no_destroy]] static std::future<void> running;
    std::vector<Job>& waiting = WaitingJobs();
    if (waiting.empty()) {
      return;
    }
    if (running.valid() && running.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
      return;
    }
    const auto jobs = std::make_shared<const std::vector<Job>>(std::exchange(waiting, {}));
    try {
      running = std::async(std::launch::async, [jobs] {
        // The models are drawn without these levels until they come.
        const auto giveWay = platform::GiveWay(platform::GiveWay::Thread::OfThisAsync);
        Work(*jobs);
      });
    } catch (const std::system_error&) {
      Work(*jobs); // no thread to be had
    }
  }

  int SelectLevel(
    const LevelSet& levels,
    const float distance,
    const float scale,
    const float pixelsPerUnitAtDistanceOne,
    const float pixelThreshold
  ) noexcept
  {
    const float pixelsPerUnit = scale * pixelsPerUnitAtDistanceOne / std::max(distance, kNearest);
    int chosen = -1;
    for (std::size_t level = 0U; level < levels.levels.size(); ++level) {
      if (levels.levels[level].error * pixelsPerUnit > pixelThreshold) {
        break;
      }
      chosen = static_cast<int>(level);
    }
    return chosen;
  }

  float PixelsAcross(
    const float radius,
    const float distance,
    const float pixelsPerUnitAtDistanceOne
  ) noexcept
  {
    return 2.0f * radius * pixelsPerUnitAtDistanceOne / std::max(distance, kNearest);
  }

  namespace
  {
    [[nodiscard]] bool SameNoCase(
      const std::string_view text,
      const std::string_view lowerCase
    ) noexcept
    {
      return std::ranges::equal(text, lowerCase, [](const char a, const char b) {
        return (a >= 'A' && a <= 'Z' ? static_cast<char>(a - 'A' + 'a') : a) == b;
      });
    }
  } // namespace

  bool IsWreckModel(
    const std::string_view shader,
    const std::string_view blueprintId
  ) noexcept
  {
    constexpr std::string_view kUnitWreck = "_wreck";
    constexpr std::string_view kMapWreckage = "/env/wreckage/";
    return shader.starts_with("Wreckage") ||
      (blueprintId.size() >= kUnitWreck.size() &&
       SameNoCase(blueprintId.substr(blueprintId.size() - kUnitWreck.size()), kUnitWreck)) ||
      SameNoCase(blueprintId.substr(0U, kMapWreckage.size()), kMapWreckage);
  }
} // namespace moho::autolod
