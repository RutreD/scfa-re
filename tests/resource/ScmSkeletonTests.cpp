// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation: the skeleton a model resource builds the first time it is asked for.
//
// A model resource has no skeleton until someone asks; the sim, the renderer and the loader threads can all ask
// first. Every one of them must get the same skeleton, built once, and holding it must keep the model.
//
// The model here is a whole file image made in memory (a header, two bone names, two bones, three vertices and one
// triangle), so the tests need no game data.

#include <bit>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <random>
#include <string>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

#include "moho/animation/CAniSkel.h"
#include "moho/resource/ResourceFactory.h"
#include "moho/resource/RScmResource.h"
#include "moho/resource/SScmFile.h"
#include "moho/resource/RScaResource.h"
#include "platform/NanSign.h"

namespace
{
  /**
   * One bone as a model file stores it.
   */
  struct BoneImage
  {
    float basis[3][4];
    float restPosition[4];
    float localPosition[3];
    float localRotation[4]; // w, x, y, z
    std::uint32_t nameOffset;
    std::int32_t parent;
    std::uint32_t unused[2];
  };

  constexpr char kBoneNames[] = "root\0arm";
  constexpr std::uint32_t kBoneCount = 2u;
  constexpr std::uint32_t kVertexCount = 3u;
  constexpr std::uint32_t kIndexCount = 3u;

  /**
   * Where each part of the image starts. The names follow the header's 64 bytes; every later part starts on a
   * four-byte boundary.
   */
  constexpr std::size_t kNamesAt = 64u;
  constexpr std::size_t kBonesAt = 96u;
  constexpr std::size_t kVerticesAt = kBonesAt + kBoneCount * sizeof(BoneImage);
  constexpr std::size_t kIndicesAt = kVerticesAt + kVertexCount * sizeof(moho::SScmVertex);
  constexpr std::size_t kImageBytes = kIndicesAt + 8u;

  static_assert(kNamesAt + sizeof(kBoneNames) <= kBonesAt, "the bone names run into the bones");

  BoneImage MakeBone(
    const std::size_t nameAt,
    const std::int32_t parent,
    const float x
  )
  {
    BoneImage bone{};
    bone.basis[0][0] = 1.0f;
    bone.basis[1][1] = 1.0f;
    bone.basis[2][2] = 1.0f;
    bone.restPosition[0] = x;
    bone.localPosition[0] = x;
    bone.localRotation[0] = 1.0f;
    bone.nameOffset = static_cast<std::uint32_t>(nameAt);
    bone.parent = parent;
    return bone;
  }

  moho::SScmVertex MakeVertex(
    const float x,
    const float y,
    const float z,
    const std::uint8_t bone
  )
  {
    moho::SScmVertex vertex{};
    vertex.mLocalPositionX = x;
    vertex.mLocalPositionY = y;
    vertex.mLocalPositionZ = z;
    vertex.mNormal[1] = 1.0f;
    vertex.mBoneIndex = bone;
    return vertex;
  }

  /**
   * The model: bone "root" at the origin with two vertices, and its child "arm" ten units along x with one.
   */
  std::shared_ptr<const moho::SScmFile> MakeModelFile()
  {
    const auto image = std::make_shared<std::vector<std::uint8_t>>(kImageBytes, std::uint8_t{0});
    std::uint8_t* const bytes = image->data();

    moho::SScmFile header{};
    std::memcpy(header.mMagic, "MODL", 4u);
    header.mVersion = 5u;
    header.mBoneTableOffset = static_cast<std::uint32_t>(kBonesAt);
    header.mSkinBoneCount = kBoneCount;
    header.mVertexOffset = static_cast<std::uint32_t>(kVerticesAt);
    header.mVertexCount = kVertexCount;
    header.mIndexDataOffset = static_cast<std::uint32_t>(kIndicesAt);
    header.mIndexCount = kIndexCount;
    header.mBoneTotalCount = kBoneCount;
    std::memcpy(bytes, &header, sizeof(header));

    std::memcpy(bytes + kNamesAt, kBoneNames, sizeof(kBoneNames));

    const std::array<BoneImage, kBoneCount> bones{
      MakeBone(kNamesAt, -1, 0.0f),
      MakeBone(kNamesAt + 5u, 0, 10.0f),
    };
    std::memcpy(bytes + kBonesAt, bones.data(), sizeof(bones));

    const std::array<moho::SScmVertex, kVertexCount> vertices{
      MakeVertex(1.0f, 2.0f, 3.0f, 0u),
      MakeVertex(-4.0f, 5.0f, 6.0f, 0u),
      MakeVertex(2.0f, -1.0f, 0.5f, 1u),
    };
    std::memcpy(bytes + kVerticesAt, vertices.data(), sizeof(vertices));

    const std::array<std::uint16_t, kIndexCount> indices{0u, 1u, 2u};
    std::memcpy(bytes + kIndicesAt, indices.data(), sizeof(indices));

    // The file pointer shares the image's count, so the image lives as long as anyone holds the file.
    return std::shared_ptr<const moho::SScmFile>(image, reinterpret_cast<const moho::SScmFile*>(bytes));
  }

  std::shared_ptr<moho::RScmResource> MakeModel()
  {
    return std::make_shared<moho::RScmResource>("/units/test/test_lod0.scm", MakeModelFile());
  }

  /**
   * An animation of two bones and three frames, of the version before 5 whose rotations are turned in place.
   */
  std::vector<char> MakeAnimation()
  {
    constexpr std::size_t kAt = sizeof(moho::SScaHeader) + 12u; // the names in between
    constexpr std::size_t kFrameBytes = 8u + 2u * sizeof(moho::SScaAnimKey);
    std::vector<char> bytes(kAt + sizeof(moho::SScaAnimDataHeader) + 3u * kFrameBytes, '\0');
    moho::SScaHeader header{};
    std::memcpy(&header.magic, "ANIM", 4u);
    header.version = 4u;
    header.boneCount = 3u; // the frames
    header.field_0C = std::bit_cast<std::uint32_t>(1.5f);
    header.keysPerBone = 2u; // the bones in one
    header.field_14 = static_cast<std::uint32_t>(sizeof(moho::SScaHeader));
    header.animDataOffset = static_cast<std::uint32_t>(kAt);
    std::memcpy(bytes.data(), &header, sizeof(header));
    std::memcpy(bytes.data() + sizeof(header), kBoneNames, sizeof(kBoneNames));
    return bytes;
  }

  /**
   * `bytes` with the 32-bit word at `at` replaced.
   */
  std::vector<char> With(
    std::vector<char> bytes,
    const std::size_t at,
    const std::uint32_t word
  )
  {
    std::memcpy(bytes.data() + at, &word, sizeof(word));
    return bytes;
  }

  /**
   * What `load` makes of a file with these bytes.
   */
  template <class Load>
  auto LoadedFrom(
    const std::vector<char>& bytes,
    const char* const extension,
    const Load& load
  )
  {
    const std::filesystem::path path =
      std::filesystem::path(testing::TempDir()) / ("scfa-model-" + std::to_string(std::random_device{}()) + extension);
    std::ofstream(path, std::ios::binary).write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    auto made = load(path.string().c_str());
    std::error_code ignored;
    std::filesystem::remove(path, ignored);
    return made;
  }
} // namespace

// https://github.com/Draiget/scfa-re/issues/1000: no reader looks at the file's size again, so what the header names
// has to be in the file. The buffers are as long as the file, so AddressSanitizer sees a read behind it.
TEST(
  ScmSkeleton,
  AModelThatIsCutOffIsNotLoaded
)
{
  const std::shared_ptr<const moho::SScmFile> file = MakeModelFile();
  const std::vector<char> whole(
    reinterpret_cast<const char*>(file.get()), reinterpret_cast<const char*>(file.get()) + kImageBytes
  );
  constexpr std::size_t kUsedBytes = kIndicesAt + kIndexCount * sizeof(std::uint16_t);
  for (std::size_t length = 0u; length <= whole.size(); ++length) {
    const std::vector<char> cut(whole.begin(), whole.begin() + static_cast<std::ptrdiff_t>(length));
    EXPECT_EQ(moho::scm_file::FileHoldsAll(cut.data(), cut.size()), length >= kUsedBytes) << length;
  }

  const std::size_t offsets[] = {
    offsetof(moho::SScmFile, mBoneTableOffset),
    offsetof(moho::SScmFile, mSkinBoneCount),
    offsetof(moho::SScmFile, mVertexOffset),
    offsetof(moho::SScmFile, mVertexCount),
    offsetof(moho::SScmFile, mIndexDataOffset),
    offsetof(moho::SScmFile, mIndexCount),
    offsetof(moho::SScmFile, mBoneTotalCount)
  };
  for (const std::size_t at : offsets) {
    for (const std::uint32_t word : {static_cast<std::uint32_t>(whole.size()), 0x7FFFFFFFu, 0x80000000u, 0xFFFFFFFFu}) {
      const std::vector<char> wrong = With(whole, at, word);
      EXPECT_FALSE(moho::scm_file::FileHoldsAll(wrong.data(), wrong.size())) << at << " " << word;
    }
  }

  // One bone more than there are in the header's skin, a bone of a vertex and a vertex of a triangle, each one too far.
  const std::vector<char> skin = With(whole, offsetof(moho::SScmFile, mSkinBoneCount), kBoneCount + 1u);
  EXPECT_FALSE(moho::scm_file::FileHoldsAll(skin.data(), skin.size()));
  for (std::size_t vertex = 0u; vertex < kVertexCount; ++vertex) {
    std::vector<char> bone = whole;
    bone[kVerticesAt + vertex * sizeof(moho::SScmVertex) + offsetof(moho::SScmVertex, mBoneIndex)] = kBoneCount;
    EXPECT_FALSE(moho::scm_file::FileHoldsAll(bone.data(), bone.size())) << vertex;
  }
  for (std::size_t index = 0u; index < kIndexCount; ++index) {
    std::vector<char> triangle = whole;
    triangle[kIndicesAt + index * sizeof(std::uint16_t)] = kVertexCount;
    EXPECT_FALSE(moho::scm_file::FileHoldsAll(triangle.data(), triangle.size())) << index;
  }

  // A model without geometry, as the simulation keeps it, may have any offset for what it does not have.
  std::vector<char> bones = With(whole, offsetof(moho::SScmFile, mVertexCount), 0u);
  bones = With(bones, offsetof(moho::SScmFile, mIndexCount), 0u);
  bones.resize(kVerticesAt);
  EXPECT_TRUE(moho::scm_file::FileHoldsAll(bones.data(), bones.size()));

  moho::CScmResourceFactory factory;
  const auto load = [&factory](const char* const path) {
    return factory.LoadImpl(path);
  };
  const std::shared_ptr<moho::RScmResource> loaded = LoadedFrom(whole, ".scm", load);
  ASSERT_NE(loaded, nullptr);
  EXPECT_EQ(loaded->GetSkeleton()->mBones.size(), std::size_t{kBoneCount});
  EXPECT_EQ(LoadedFrom(std::vector<char>(whole.begin(), whole.begin() + 64), ".scm", load), nullptr);
}

TEST(
  ScmSkeleton,
  AnAnimationThatIsCutOffIsNotLoaded
)
{
  const std::vector<char> whole = MakeAnimation();
  for (std::size_t length = 0u; length <= whole.size(); ++length) {
    const std::vector<char> cut(whole.begin(), whole.begin() + static_cast<std::ptrdiff_t>(length));
    EXPECT_EQ(moho::ScaFileHoldsAll(cut.data(), cut.size()), length == whole.size()) << length;
  }

  const std::size_t offsets[] = {
    offsetof(moho::SScaHeader, boneCount),
    offsetof(moho::SScaHeader, keysPerBone),
    offsetof(moho::SScaHeader, field_14),
    offsetof(moho::SScaHeader, animDataOffset)
  };
  for (const std::size_t at : offsets) {
    for (const std::uint32_t word : {static_cast<std::uint32_t>(whole.size()), 0x7FFFFFFFu, 0x80000000u, 0xFFFFFFFFu}) {
      const std::vector<char> wrong = With(whole, at, word);
      EXPECT_FALSE(moho::ScaFileHoldsAll(wrong.data(), wrong.size())) << at << " " << word;
    }
  }
  // Durations that would name a frame before the first: infinite, no number, below zero.
  for (const std::uint32_t word : {0x7F800000u, 0x7FC00000u, 0xBF800000u, 0xFFC00000u}) {
    const std::vector<char> wrong = With(whole, offsetof(moho::SScaHeader, field_0C), word);
    EXPECT_FALSE(moho::ScaFileHoldsAll(wrong.data(), wrong.size())) << word;
  }

  const auto load = [](const char* const path) {
    moho::RScaResource resource;
    return resource.LoadScaFile(path);
  };
  EXPECT_TRUE(LoadedFrom(whole, ".sca", load));
  EXPECT_FALSE(LoadedFrom(
    With(whole, offsetof(moho::SScaHeader, animDataOffset), static_cast<std::uint32_t>(whole.size())), ".sca", load
  ));
  EXPECT_FALSE(LoadedFrom(std::vector<char>(whole.begin(), whole.begin() + 8), ".sca", load));
}

TEST(
  ScmSkeleton,
  TheImageIsLaidOutAsTheLoaderReadsIt
)
{
  EXPECT_EQ(sizeof(BoneImage), 108u);
  EXPECT_EQ(kVerticesAt % alignof(moho::SScmVertex), 0u);
  EXPECT_STREQ(kBoneNames + 5, "arm");
}

TEST(
  ScmSkeleton,
  AModelHasNoSkeletonUntilItIsAsked
)
{
  const std::shared_ptr<moho::RScmResource> model = MakeModel();
  EXPECT_EQ(model->mSkeleton.load(), nullptr);

  // The model's own box and size come from the vertices alone.
  EXPECT_FLOAT_EQ(model->mBounds.Min.x, -4.0f);
  EXPECT_FLOAT_EQ(model->mBounds.Min.y, -1.0f);
  EXPECT_FLOAT_EQ(model->mBounds.Min.z, 0.5f);
  EXPECT_FLOAT_EQ(model->mBounds.Max.x, 2.0f);
  EXPECT_FLOAT_EQ(model->mBounds.Max.y, 5.0f);
  EXPECT_FLOAT_EQ(model->mBounds.Max.z, 6.0f);
  EXPECT_FLOAT_EQ(model->mSize, 6.0f * 1.2f);
  EXPECT_EQ(model->mSkeleton.load(), nullptr);
}

TEST(
  ScmSkeleton,
  TheSkeletonHoldsTheBonesOfTheFile
)
{
  const std::shared_ptr<moho::RScmResource> model = MakeModel();
  const std::shared_ptr<const moho::CAniSkel> skeleton = model->GetSkeleton();
  ASSERT_NE(skeleton, nullptr);

  ASSERT_EQ(skeleton->mBones.size(), std::size_t{kBoneCount});
  EXPECT_EQ(skeleton->FindBoneIndex("root"), 0);
  EXPECT_EQ(skeleton->FindBoneIndex("arm"), 1);
  EXPECT_EQ(skeleton->FindBoneIndex("leg"), -1);
  EXPECT_EQ(skeleton->GetBone(kBoneCount), nullptr);

  const moho::SAniSkelBone* const root = skeleton->GetBone(0u);
  const moho::SAniSkelBone* const arm = skeleton->GetBone(1u);
  ASSERT_NE(root, nullptr);
  ASSERT_NE(arm, nullptr);
  EXPECT_STREQ(root->mBoneName, "root");
  EXPECT_STREQ(arm->mBoneName, "arm");
  EXPECT_EQ(root->mParentBoneIndex, -1);
  EXPECT_EQ(arm->mParentBoneIndex, 0);
  EXPECT_FLOAT_EQ(arm->mLocalTransform.pos_.x, 10.0f);
  EXPECT_FLOAT_EQ(arm->mBoneTransform.pos_.x, 10.0f);
  EXPECT_FLOAT_EQ(arm->mBoneTransform.orient_.w, 1.0f);

  // A bone's box starts as a point at the origin and grows by its own vertices, moved to where the bone rests.
  EXPECT_FLOAT_EQ(root->mBoundsMinX, -4.0f);
  EXPECT_FLOAT_EQ(root->mBoundsMinY, 0.0f);
  EXPECT_FLOAT_EQ(root->mBoundsMinZ, 0.0f);
  EXPECT_FLOAT_EQ(root->mBoundsMaxX, 1.0f);
  EXPECT_FLOAT_EQ(root->mBoundsMaxY, 5.0f);
  EXPECT_FLOAT_EQ(root->mBoundsMaxZ, 6.0f);
  EXPECT_FLOAT_EQ(arm->mBoundsMinX, 0.0f);
  EXPECT_FLOAT_EQ(arm->mBoundsMinY, -1.0f);
  EXPECT_FLOAT_EQ(arm->mBoundsMinZ, 0.0f);
  EXPECT_FLOAT_EQ(arm->mBoundsMaxX, 12.0f);
  EXPECT_FLOAT_EQ(arm->mBoundsMaxY, 0.0f);
  EXPECT_FLOAT_EQ(arm->mBoundsMaxZ, 0.5f);
}

TEST(
  ScmSkeleton,
  EveryRequestReturnsTheSameSkeleton
)
{
  const std::shared_ptr<moho::RScmResource> model = MakeModel();
  const std::shared_ptr<const moho::CAniSkel> first = model->GetSkeleton();
  const std::shared_ptr<const moho::CAniSkel> second = model->GetSkeleton();
  ASSERT_NE(first, nullptr);
  EXPECT_EQ(first.get(), second.get());
  EXPECT_EQ(first.get(), model->mSkeleton.load());

  // Two models of the same file build a skeleton each.
  const std::shared_ptr<moho::RScmResource> other = MakeModel();
  EXPECT_NE(other->GetSkeleton().get(), first.get());
}

TEST(
  ScmSkeleton,
  ThreadsAskingTogetherGetOneSkeleton
)
{
  // Every attempt takes a model that has no skeleton yet. The askers wait at a gate, so their first requests overlap.
  constexpr std::size_t kAskers = 12u;
  constexpr std::size_t kAsksEach = 3u;
  constexpr int kAttempts = 250;

  for (int attempt = 0; attempt < kAttempts; ++attempt) {
    const std::shared_ptr<moho::RScmResource> model = MakeModel();
    std::vector<const moho::CAniSkel*> seen(kAskers * kAsksEach, nullptr);
    std::atomic<std::size_t> atGate{0u};
    std::atomic<bool> gateOpen{false};

    std::vector<std::thread> askers;
    for (std::size_t asker = 0u; asker < kAskers; ++asker) {
      askers.emplace_back([&model, &seen, &atGate, &gateOpen, asker] {
        atGate.fetch_add(1u);
        while (!gateOpen.load()) {
          std::this_thread::yield();
        }
        for (std::size_t ask = 0u; ask < kAsksEach; ++ask) {
          seen[asker * kAsksEach + ask] = model->GetSkeleton().get();
        }
      });
    }
    while (atGate.load() < kAskers) {
      std::this_thread::yield();
    }
    gateOpen.store(true);
    for (std::thread& asker : askers) {
      asker.join();
    }

    // The model outlives the askers, so the pointers they saw can be compared after they are gone.
    const moho::CAniSkel* const built = model->mSkeleton.load();
    ASSERT_NE(built, nullptr) << "attempt " << attempt;
    for (std::size_t slot = 0u; slot < seen.size(); ++slot) {
      ASSERT_EQ(seen[slot], built) << "attempt " << attempt << ", asker " << slot / kAsksEach;
    }
    ASSERT_EQ(built->mBones.size(), std::size_t{kBoneCount}) << "attempt " << attempt;
    ASSERT_EQ(built->FindBoneIndex("arm"), 1) << "attempt " << attempt;
  }
}

TEST(
  ScmSkeleton,
  AHeldSkeletonKeepsItsModel
)
{
  std::shared_ptr<moho::RScmResource> model = MakeModel();
  const std::weak_ptr<moho::RScmResource> watch = model;
  std::shared_ptr<const moho::CAniSkel> skeleton = model->GetSkeleton();
  std::shared_ptr<const moho::CAniSkel> again = model->GetSkeleton();

  model.reset();
  ASSERT_FALSE(watch.expired()) << "the skeleton does not hold its model";
  ASSERT_NE(skeleton->GetBone(1u), nullptr);
  EXPECT_STREQ(skeleton->GetBone(1u)->mBoneName, "arm");

  skeleton.reset();
  ASSERT_FALSE(watch.expired()) << "the second handle does not hold the model";
  EXPECT_EQ(again->FindBoneIndex("root"), 0);

  again.reset();
  EXPECT_TRUE(watch.expired());
}

TEST(
  ScmSkeleton,
  AModelNoOneAskedIsFreedWithoutASkeleton
)
{
  std::shared_ptr<const moho::SScmFile> file = MakeModelFile();
  const std::weak_ptr<const moho::SScmFile> watch = file;
  std::shared_ptr<moho::RScmResource> model = std::make_shared<moho::RScmResource>("/units/test/test_lod0.scm", file);
  file.reset();
  EXPECT_FALSE(watch.expired());

  model.reset();
  EXPECT_TRUE(watch.expired());
}

TEST(
  ScmSkeleton,
  DroppingTheGeometryKeepsTheBones
)
{
  std::shared_ptr<const moho::SScmFile> file = MakeModelFile();
  const std::weak_ptr<const moho::SScmFile> whole = file;
  const std::shared_ptr<moho::RScmResource> model =
    std::make_shared<moho::RScmResource>("/units/test/test_lod0.scm", file);
  file.reset();

  model->DropGeometry();
  EXPECT_TRUE(whole.expired()) << "the whole image is still held";
  ASSERT_NE(model->mFile, nullptr);
  EXPECT_EQ(model->mFile->mVertexCount, 0u);
  EXPECT_EQ(model->mFile->mIndexCount, 0u);
  EXPECT_EQ(model->mFile->mBoneTotalCount, kBoneCount);

  const std::shared_ptr<const moho::CAniSkel> skeleton = model->GetSkeleton();
  ASSERT_NE(skeleton, nullptr);
  EXPECT_EQ(skeleton->mFile.get(), model->mFile.get());

  // The names now point into the short copy, and the boxes made from the dropped vertices stay.
  const char* const shortImage = reinterpret_cast<const char*>(model->mFile.get());
  const moho::SAniSkelBone* const root = skeleton->GetBone(0u);
  const moho::SAniSkelBone* const arm = skeleton->GetBone(1u);
  ASSERT_NE(root, nullptr);
  ASSERT_NE(arm, nullptr);
  EXPECT_EQ(root->mBoneName, shortImage + kNamesAt);
  EXPECT_EQ(arm->mBoneName, shortImage + kNamesAt + 5u);
  EXPECT_STREQ(arm->mBoneName, "arm");
  EXPECT_EQ(skeleton->FindBoneIndex("root"), 0);
  EXPECT_EQ(skeleton->FindBoneIndex("arm"), 1);
  EXPECT_FLOAT_EQ(root->mBoundsMinX, -4.0f);
  EXPECT_FLOAT_EQ(arm->mBoundsMaxX, 12.0f);

  // The model's own box was taken when it was made.
  EXPECT_FLOAT_EQ(model->mBounds.Max.z, 6.0f);
}

/**
 * Models and animations hold floats as a PC does (src/platform/NanSign.h).
 */
TEST(
  ScmSkeleton,
  TheFloatsOfAModelAndAnAnimationComeAsAPcHoldsThem
)
{
  const std::uint32_t invalid = 0xFFC00000u; // what an exporter on a PC writes for 0 / 0
  const std::uint32_t inEngine = std::bit_cast<std::uint32_t>(platform::NanFromPc(std::bit_cast<float>(invalid)));

  const std::shared_ptr<const moho::SScmFile> file = MakeModelFile();
  auto* const bytes = const_cast<std::uint8_t*>(reinterpret_cast<const std::uint8_t*>(file.get()));
  std::memcpy(bytes + kBonesAt + offsetof(BoneImage, localPosition), &invalid, sizeof(invalid));
  const moho::CAniSkel skeleton(file);
  const moho::SAniSkelBone* const root = skeleton.GetBone(0u);
  ASSERT_NE(root, nullptr);
  EXPECT_EQ(std::bit_cast<std::uint32_t>(root->mLocalTransform.pos_.x), inEngine);
  EXPECT_EQ(root->mParentBoneIndex, -1); // as bits a NaN, but no float

  // An animation of one frame and one bone, every float invalid; the words of flags stay.
  constexpr std::size_t kWords = sizeof(moho::SScaHeader) / 4u + 7u + 2u + 7u;
  std::array<std::uint32_t, kWords> clip;
  clip.fill(invalid);
  moho::SScaHeader header{};
  header.version = 5u;
  header.boneCount = 1u;   // of frames
  header.keysPerBone = 1u; // of bones
  header.field_0C = invalid;
  header.animDataOffset = sizeof(header);
  std::memcpy(clip.data(), &header, sizeof(header));
  char* const begin = reinterpret_cast<char*>(clip.data());
  if constexpr (platform::kNanSignDiffers) {
    moho::TurnNansOfScaFile(begin, begin + sizeof(clip));
  }
  constexpr std::size_t kRoot = sizeof(moho::SScaHeader) / 4u;
  for (std::size_t i = kRoot; i < kWords; ++i) {
    EXPECT_EQ(clip[i], i == kRoot + 8u ? invalid : inEngine) << i;
  }

  // The header says more frames than there are: the rest of the memory is left alone.
  std::array<std::uint32_t, kWords + 4u> cut;
  cut.fill(invalid);
  header.boneCount = 1000u;
  std::memcpy(cut.data(), &header, sizeof(header));
  char* const cutBegin = reinterpret_cast<char*>(cut.data());
  if constexpr (platform::kNanSignDiffers) {
    moho::TurnNansOfScaFile(cutBegin, cutBegin + kWords * 4u);
  }
  EXPECT_EQ(cut[kWords], invalid);

  // It ends behind the time of the first frame.
  if constexpr (platform::kNanSignDiffers) {
    moho::TurnNansOfScaFile(cutBegin, cutBegin + (kRoot + 8u) * 4u);
  }
  EXPECT_EQ(cut[kRoot + 8u], invalid);

  // The offset points into the header, whose words are no floats, or behind the file: nothing changes.
  for (const std::uint32_t offset : {0u, static_cast<std::uint32_t>(kWords * 4u + 4u)}) {
    std::array<std::uint32_t, kWords> wild;
    wild.fill(invalid);
    header.animDataOffset = offset;
    header.boneCount = invalid;
    std::memcpy(wild.data(), &header, sizeof(header));
    const std::array<std::uint32_t, kWords> before = wild;
    char* const wildBegin = reinterpret_cast<char*>(wild.data());
    if constexpr (platform::kNanSignDiffers) {
      moho::TurnNansOfScaFile(wildBegin, wildBegin + sizeof(wild));
    }
    EXPECT_EQ(wild, before) << offset;
  }
}
