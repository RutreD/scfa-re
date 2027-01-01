// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// RScaResource implementation.

#include <algorithm>
#include <cstdlib>
#include "moho/resource/RScaResource.h"
#include "scfa/core/containers/ReadArchive.h"
#include "scfa/core/containers/WriteArchive.h"
#include "scfa/core/utils/SharedPtrUtils.h"
#include "scfa/core/utils/Logging.h"
#include "moho/misc/FileWaitHandleSet.h"
#include "moho/resource/FileNames.h"
#include "moho/resource/ResourceManager.h"
#include "moho/serialization/PrefetchHandleBase.h"

#include <cstddef>
#include <cstring>
#include <new>
#include <typeinfo>
#include "scfa/core/reflection/StaticInitPhase.h"
#include "platform/NanSign.h"

namespace moho
{

  scfa::RType* RScaResource::sType = nullptr;

  namespace
  {

    class RScaResourceTypeInfo final : public scfa::RType
    {
    public:
      [[nodiscard]] const char* GetName() const override
      {
        return "RScaResource";
      }

      void Init() override
      {
        size_ = sizeof(RScaResource);
        scfa::RType::Init();
        Finish();
      }
    };

  } // namespace

  /**
   * Constructs/preregisters reflection metadata for `RScaResource`.
   */
  [[nodiscard]] scfa::RType* preregister_RScaResourceTypeInfo()
  {
    static RScaResourceTypeInfo typeInfo;
    scfa::PreRegisterRType(typeid(RScaResource), &typeInfo);
    return &typeInfo;
  }

  void TurnNansOfScaFile(
    char* const begin,
    char* const end
  )
  {
    if (end - begin < static_cast<std::ptrdiff_t>(sizeof(SScaHeader))) {
      return;
    }
    const std::size_t size = static_cast<std::size_t>(end - begin);
    // Turns the floats at `at` that the file holds, and says whether it holds all `count`.
    const auto turn = [begin, size](const std::size_t at, const std::size_t count) {
      const std::size_t held = at > size ? 0u : std::min(count, (size - at) / sizeof(float));
      for (std::size_t i = 0; i < held; ++i) {
        float value;
        std::memcpy(&value, begin + at + i * sizeof(float), sizeof(value));
        value = platform::NanFromPc(value);
        std::memcpy(begin + at + i * sizeof(float), &value, sizeof(value));
      }
      return held == count;
    };
    const auto* const header = reinterpret_cast<const SScaHeader*>(begin);
    // The words of the header are no floats but the duration, so nothing that lies over them is turned.
    if (header->animDataOffset < sizeof(SScaHeader) || header->animDataOffset > size) {
      return;
    }
    turn(offsetof(SScaHeader, field_0C), 1u);
    if (!turn(header->animDataOffset, sizeof(SScaAnimDataHeader) / sizeof(float))) {
      return;
    }
    // The header's first count is that of the frames, its second that of the bones in one (CAnimationManipulator.cpp).
    std::size_t frame = header->animDataOffset + sizeof(SScaAnimDataHeader);
    for (std::uint32_t index = 0; index < header->boneCount; ++index) {
      // The time, a word of flags, the keys. More keys than the file has room for end it below.
      const std::size_t keys = std::min<std::size_t>(header->keysPerBone, size / sizeof(SScaAnimKey) + 1u);
      if (!turn(frame, 1u) || !turn(frame + 8u, keys * (sizeof(SScaAnimKey) / sizeof(float)))) {
        return;
      }
      frame += 8u + keys * sizeof(SScaAnimKey);
    }
  }

  bool ScaFileHoldsAll(
    const char* const bytes,
    const std::size_t size
  ) noexcept
  {
    if (size < sizeof(SScaHeader)) {
      return false;
    }
    SScaHeader header;
    std::memcpy(&header, bytes, sizeof(header));
    // The header's first count is that of the frames, its second that of the bones in one (CAnimationManipulator.cpp).
    const std::uint32_t frames = header.boneCount;
    const std::uint32_t tracks = header.keysPerBone;
    if (!resource_file::HoldsNames(bytes, size, header.field_14, tracks)) {
      return false;
    }
    if (frames == 0u && header.version >= 5u) {
      return true; // nobody reads what would follow
    }
    const std::uint64_t firstFrame = std::uint64_t{header.animDataOffset} + sizeof(SScaAnimDataHeader);
    if (firstFrame > size) {
      return false;
    }
    // The names are in the file, so there are no more bones than it has bytes, and this product fits.
    const std::uint64_t frameBytes = 8u + std::uint64_t{tracks} * sizeof(SScaAnimKey);
    // The duration decides which frame is read, so it has to be a number, and none below zero.
    constexpr std::uint32_t kInfinityBits = 0x7F800000u;
    constexpr std::uint32_t kMinusZeroBits = 0x80000000u;
    const bool durationIsOne = header.field_0C < kInfinityBits || header.field_0C == kMinusZeroBits;
    return frames <= (size - firstFrame) / frameBytes && (frames == 0u || durationIsOne);
  }

  /**
   * Reads an SCA animation file from disk via DISK_ReadFile, copies the buffer into the resource, and applies a
   * quaternion rotation fixup for files with version < 5.
   */
  bool RScaResource::LoadScaFile(
    const char* filename
  )
  {
    scfa::MemBuffer<char> fileData = DISK_ReadFile(filename);

    if (!fileData.mBegin) {
      return false;
    }
    if (!ScaFileHoldsAll(fileData.mBegin, fileData.Size())) {
      scfa::Warnf("The animation %s is damaged: its header names more than the file has. It is not loaded.", filename);
      return false;
    }

    // Store filename and take ownership of the file data buffer.
    new (&mFilename) fa::string(filename, std::strlen(filename));
    mMem = fileData;

    // Parse header pointers.
    auto* header = reinterpret_cast<SScaHeader*>(fileData.mBegin);
    mStart = fileData.mBegin;
    mEnd = fileData.mBegin + header->animDataOffset;

    // Apply quaternion rotation fixup for version < 5 files.
    // Old versions stored quaternions as [w, x, y, z]; the fixup rotates
    // them to [x, w, y, z] by cycling the four components.
    if (header->version < 5u) {
      // Fix up the animation data section header quaternion.
      auto* animHeader = reinterpret_cast<SScaAnimDataHeader*>(mEnd);
      float w = animHeader->rotation[0];
      float x = animHeader->rotation[1];
      float y = animHeader->rotation[2];
      float z = animHeader->rotation[3];
      animHeader->rotation[0] = z;
      animHeader->rotation[1] = w;
      animHeader->rotation[2] = x;
      animHeader->rotation[3] = y;

      // Fix up each per-bone key quaternion.
      const std::uint32_t boneCount = header->boneCount;
      const std::uint32_t keysPerBone = header->keysPerBone;
      // Stride per bone: 8-byte bone header + keysPerBone * 28-byte keys.
      const std::uint32_t boneStride = 8u + keysPerBone * sizeof(SScaAnimKey);

      for (std::uint32_t bone = 0; bone < boneCount; ++bone) {
        char* boneBase = mEnd + sizeof(SScaAnimDataHeader) + bone * boneStride;

        for (std::uint32_t key = 0; key < keysPerBone; ++key) {
          auto* animKey = reinterpret_cast<SScaAnimKey*>(boneBase + 8u + key * sizeof(SScaAnimKey));
          float kw = animKey->rotation[0];
          float kx = animKey->rotation[1];
          float ky = animKey->rotation[2];
          float kz = animKey->rotation[3];
          animKey->rotation[0] = kz;
          animKey->rotation[1] = kw;
          animKey->rotation[2] = kx;
          animKey->rotation[3] = ky;
        }
      }
    }

    if constexpr (platform::kNanSignDiffers) {
      TurnNansOfScaFile(fileData.mBegin, fileData.mEnd);
    }
    return true;
  }

  /**
   * Allocates a fresh `RScaResource` straight into the returned handle, parses
   * the SCA file via `LoadScaFile`, and empties the handle when parsing fails.
   */
  std::shared_ptr<RScaResource> CScaResourceFactory::LoadImpl(
    const scfa::StrArg path
  )
  {
    std::shared_ptr<RScaResource> resource(new RScaResource());
    if (!resource->LoadScaFile(path)) {
      resource.reset();
    }
    return resource;
  }

  /**
   * Asks the resource manager for the animation at `path` and returns it as an owning handle: `RES_GetResource`'s
   * `shared_ptr<void>` is converted in place and the temporary released.
   */
  std::shared_ptr<RScaResource> GetScaResource(
    const scfa::StrArg path
  )
  {
    scfa::RType* resourceType = RScaResource::sType;
    if (resourceType == nullptr) {
      resourceType = scfa::LookupRType(typeid(RScaResource));
      RScaResource::sType = resourceType;
    }

    const std::shared_ptr<RScaResource> resource =
      std::static_pointer_cast<RScaResource>(RES_GetResource(path, nullptr, resourceType));
    return resource;
  }

  /**
   * Resolves `RScaResource`'s reflected type and publishes it under the `"anims"` prefetch key. Without it
   * `Prefetcher:Update` rejects the `anims` lane of the prefetch table the in-game UI builds.
   */
  void register_RScaResourceAnimPrefetchType()
  {
    // Changed in our engine implementation: by type_info, resolved at first use (static-init order, see
    // RES_RegisterPrefetchType).
    if (RScaResource::sType != nullptr) {
      RES_RegisterPrefetchType("anims", RScaResource::sType);
    } else {
      RES_RegisterPrefetchType("anims", typeid(RScaResource));
    }
  }

  namespace
  {
    /**
     * The process-lifetime `.sca` factory; constructing it attaches it to the
     * resource manager, which is what gives `RES_GetResource` a factory for
     * `RScaResource` (without it every PlayAnim gets an expired handle).
     * Defined ahead of the bootstrap below.
     */
    CScaResourceFactory sScaResourceFactory;

    struct RScaResourcePrefetchBootstrap
    {
      RScaResourcePrefetchBootstrap()
      {
        moho::register_RScaResourceAnimPrefetchType();
      }
    };

    RScaResourcePrefetchBootstrap gRScaResourcePrefetchBootstrap;
  } // namespace

} // namespace moho

// Phase-1 pre-registration: run these descriptor registrations ahead of
// every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
SCFA_PREREGISTER_INIT(
  preregister_RScaResourceTypeInfo_ed4da3,
  moho::preregister_RScaResourceTypeInfo
)

namespace moho
{
  void RScaResource::MemberConstruct(
    scfa::ReadArchive& archive,
    const int,
    const scfa::RRef&,
    scfa::SerConstructResult& result
  )
  {
    fa::string path;
    archive.ReadString(&path);
    result.SetShared(GetScaResource(path.c_str()), 1u);
  }

  void RScaResource::MemberSaveConstructArgs(
    scfa::WriteArchive& archive,
    const int,
    const scfa::RRef&,
    scfa::SerSaveConstructArgsResult& result
  )
  {
    fa::string mountedPath;
    (void)FILE_ToMountedPath(&mountedPath, mFilename.c_str());
    archive.WriteString(&mountedPath);
    result.SetShared(1u);
  }

  struct RScaResourceSaveConstruct : scfa::SerSaveConstructHelper<RScaResource>
  {};

  struct RScaResourceConstruct : scfa::SerConstructHelper<RScaResource>
  {};
} // namespace moho

namespace
{
  moho::RScaResourceSaveConstruct gRScaResourceSaveConstruct;

  moho::RScaResourceConstruct gRScaResourceConstruct;
} // namespace
