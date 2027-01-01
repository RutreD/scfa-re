// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation (see UnitReadAhead.h).

#include "moho/render/UnitReadAhead.h"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <memory>
#include <string>
#include <vector>

#include "legacy/containers/String.h"
#include "moho/console/CConCommand.h"
#include "moho/render/d3d/CD3DDevice.h"
#include "moho/render/d3d/RD3DTextureResource.h"
#include "moho/resource/blueprints/RMeshBlueprint.h"
#include "moho/resource/blueprints/RUnitBlueprint.h"
#include "moho/resource/ResourceManager.h"
#include "moho/resource/ResourceReflectionHelpers.h"
#include "moho/resource/RScmResource.h"
#include "moho/serialization/PrefetchHandleBase.h"
#include "moho/sim/CWldSession.h"
#include "moho/sim/RRuleGameRules.h"
#include "platform/PlatformDefines.h"

namespace moho
{
  bool ren_UnitReadAhead = true;

  namespace
  {
    TConVar<bool> gTConVar_ren_UnitReadAhead(
      "ren_UnitReadAhead",
      "The models and textures of a unit kind are read by a worker from the order that builds it on, and its textures "
      "go to the graphics card one a frame (1, the default), instead of all in the frame that first draws it (0).",
      &ren_UnitReadAhead
    );

    using Clock = std::chrono::steady_clock;

    /**
     * How long an order's files are kept for a unit that hasn't come yet.
     */
    constexpr std::chrono::seconds kKept{120};
    /**
     * Kinds kept at once; the oldest goes first. A kind's textures are about 4 MB.
     */
    constexpr std::size_t kMostKinds = SCFA_ARCH_64BIT ? 48U : 12U;

    struct File
    {
      std::string path;
      PrefetchHandleBase handle;
      std::shared_ptr<RD3DTextureResource> texture; // set once it is on the card
      bool isTexture = false;
      bool done = false;
    };

    struct Kind
    {
      const RMeshBlueprint* mesh = nullptr;
      Clock::time_point since{};
      std::vector<File> files;
      bool done = false;
    };

    /**
     * Never freed: its resources may not outlive the managers that go before the statics; Clear empties it.
     */
    std::vector<Kind>& Kinds()
    {
      static std::vector<Kind>* const kinds = new std::vector<Kind>();
      return *kinds;
    }

    void AddFile(
      Kind& kind,
      const fa::string& path,
      const bool isTexture
    )
    {
      if (path.empty() || std::any_of(kind.files.begin(), kind.files.end(), [&path](const File& file) {
        return file.path == path.c_str();
      })) {
        return;
      }
      File file;
      file.path = path.c_str();
      file.isTexture = isTexture;
      file.handle = RES_GetResourceManager()->PrefetchResourceSoon(
        path.c_str(), isTexture ? resource_reflection::ResolveRD3DTextureResourceType() : RScmResource::sType
      );
      file.done = !file.handle.mPtr; // no such file: the unit's own load says so
      kind.files.push_back(std::move(file));
    }

    /**
     * Whether `file` took this frame's turn.
     */
    [[nodiscard]] bool Finish(
      File& file
    )
    {
      if (!RES_GetResourceManager()->IsPrefetched(file.handle)) {
        return false;
      }
      file.done = true;
      if (!file.isTexture) {
        return false; // the handle keeps what the worker read
      }
      file.texture = std::static_pointer_cast<RD3DTextureResource>(
        RES_GetResource(file.path.c_str(), nullptr, resource_reflection::ResolveRD3DTextureResourceType())
      );
      file.handle = PrefetchHandleBase();
      if (!file.texture || file.texture->IsOnCard()) {
        return false; // a unit that is there already uses it
      }
      RD3DTextureResource::TextureHandle made;
      (void)file.texture->GetTexture(made);
      return true;
    }
  } // namespace

  void unit_read_ahead::NoteOrder(
    const CWldSession& session,
    REntityBlueprint* const blueprint
  )
  {
    if (!ren_UnitReadAhead || blueprint == nullptr || session.mRules == nullptr || RScmResource::sType == nullptr) {
      return;
    }
    if (CD3DDevice* const device = D3D_GetDevice(); device == nullptr || device->GetGalDevice() == nullptr) {
      return; // no picture (headless)
    }
    scfa::RRef reference{};
    reference = scfa::MakeRRef<REntityBlueprint>(blueprint);
    const scfa::RRef unitReference = scfa::REF_UpcastPtr(reference, RUnitBlueprint::StaticGetClass());
    if (unitReference.mObj == nullptr) {
      return;
    }
    const auto& unit = *static_cast<const RUnitBlueprint*>(unitReference.mObj);
    const RMeshBlueprint* const mesh = session.mRules->GetMeshBlueprint(unit.Display.MeshBlueprint);
    std::vector<Kind>& kinds = Kinds();
    if (mesh == nullptr || std::any_of(kinds.begin(), kinds.end(), [mesh](const Kind& kind) {
      return kind.mesh == mesh;
    })) {
      return;
    }
    if (kinds.size() >= kMostKinds) {
      kinds.erase(kinds.begin());
    }
    Kind kind;
    kind.mesh = mesh;
    kind.since = Clock::now();
    for (const RMeshBlueprintLOD& lod : mesh->mLods) {
      AddFile(kind, lod.mMeshName, false);
      AddFile(kind, lod.mAlbedoName, true);
      AddFile(kind, lod.mNormalsName, true);
      AddFile(kind, lod.mSpecularName, true);
      AddFile(kind, lod.mLookupName, true);
      AddFile(kind, lod.mSecondaryName, true);
    }
    kinds.push_back(std::move(kind));
  }

  void unit_read_ahead::OnFrame()
  {
    std::vector<Kind>& kinds = Kinds();
    if (kinds.empty()) {
      return;
    }
    const Clock::time_point now = Clock::now();
    std::erase_if(kinds, [now](const Kind& kind) {
      return !ren_UnitReadAhead || now - kind.since > kKept;
    });
    for (Kind& kind : kinds) {
      if (kind.done) {
        continue;
      }
      kind.done = true;
      for (File& file : kind.files) {
        if (!file.done && Finish(file)) {
          kind.done = false; // looked at again next frame
          return;
        }
        kind.done = kind.done && file.done;
      }
    }
  }

  void unit_read_ahead::Clear()
  {
    Kinds().clear();
  }
} // namespace moho
