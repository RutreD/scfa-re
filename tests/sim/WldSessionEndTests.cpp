// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// What a session takes with it when it ends (CWldSession::~CWldSession). A lockstep sim's last sync deletes the sim's
// entities and orders before that; a server game's client has no sim that sends one, so the session still holds them
// all. An entity left behind keeps its mesh in the renderer's cache under its blueprint's address, which the next
// game's rules use again.

#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "lua/LuaObject.h"
#include "moho/command/CommandIssueHelper.h"
#include "moho/command/CommandManager.h"
#include "moho/entity/UserEntity.h"
#include "moho/mesh/Mesh.h"
#include "moho/misc/WeakPtr.h"
#include "moho/resource/RScmResource.h"
#include "moho/resource/ResourceManager.h"
#include "moho/resource/SScmFile.h"
#include "moho/resource/blueprints/RMeshBlueprint.h"
#include "moho/sim/CWldMap.h"
#include "moho/sim/CWldSession.h"
#include "moho/sim/RRuleGameRules.h"
#include "moho/sim/WldSessionInfo.h"

namespace
{
  constexpr std::uint32_t kPropIds = 0x2FF00000u; // props of no army

  /**
   * A session with no rules, no launch and no ground: it holds entities and ends as any other.
   */
  [[nodiscard]] std::unique_ptr<moho::CWldSession> MakeSession()
  {
    fa::auto_ptr<LuaPlus::LuaState> state(new LuaPlus::LuaState(LuaPlus::LuaState::LIB_BASE));
    fa::auto_ptr<moho::RRuleGameRules> rules;
    fa::auto_ptr<moho::CWldMap> map(new moho::CWldMap());
    map->mTerrainRes = moho::WLD_CreateHeadlessTerrainRes();
    moho::SWldSessionInfo info{};
    return std::make_unique<moho::CWldSession>(state, rules, map, info);
  }

  /**
   * Counts itself while it lives, and takes a mesh as an entity update gives it one.
   */
  class CountedEntity final : public moho::UserEntity
  {
  public:
    static inline int sAlive = 0;

    CountedEntity(
      moho::CWldSession& session,
      const std::uint32_t id
    )
      : UserEntity(session, moho::SCreateEntityParams{.mEntityId = kPropIds + id})
    {
      ++sAlive;
    }

    ~CountedEntity() override
    {
      --sAlive;
    }

    void TakeMesh(
      const moho::RMeshBlueprint& blueprint
    )
    {
      mVariableData.mMeshBlueprint = &blueprint;
      mVariableData.mScale = {1.0f, 1.0f, 1.0f};
      CreateMeshInstance(false);
    }
  };

  /**
   * The smallest model the loader takes: one bone and one triangle.
   */
  [[nodiscard]] std::string WriteModel(
    const std::filesystem::path& path
  )
  {
    constexpr std::size_t kBoneBytes = 108u;
    constexpr std::size_t kNameAt = 64u;
    constexpr std::size_t kBoneAt = 80u;
    constexpr std::size_t kVerticesAt = kBoneAt + kBoneBytes;
    constexpr std::size_t kIndicesAt = kVerticesAt + 3u * sizeof(moho::SScmVertex);
    std::vector<char> image(kIndicesAt + 8u, '\0');

    moho::SScmFile header{};
    std::memcpy(header.mMagic, "MODL", 4u);
    header.mVersion = 5u;
    header.mBoneTableOffset = static_cast<std::uint32_t>(kBoneAt);
    header.mSkinBoneCount = 1u;
    header.mVertexOffset = static_cast<std::uint32_t>(kVerticesAt);
    header.mVertexCount = 3u;
    header.mIndexDataOffset = static_cast<std::uint32_t>(kIndicesAt);
    header.mIndexCount = 3u;
    header.mBoneTotalCount = 1u;
    std::memcpy(image.data(), &header, sizeof(header));
    std::memcpy(image.data() + kNameAt, "root", 5u);

    // The bone: an identity basis, a rotation of none, its name and no parent.
    const float one = 1.0f;
    for (const std::size_t at : {0u, 20u, 40u, 76u}) {
      std::memcpy(image.data() + kBoneAt + at, &one, sizeof(one));
    }
    const auto nameAt = static_cast<std::uint32_t>(kNameAt);
    const std::int32_t noParent = -1;
    std::memcpy(image.data() + kBoneAt + 92u, &nameAt, sizeof(nameAt));
    std::memcpy(image.data() + kBoneAt + 96u, &noParent, sizeof(noParent));

    const std::uint16_t indices[3] = {0u, 1u, 2u};
    std::memcpy(image.data() + kIndicesAt, indices, sizeof(indices));
    std::ofstream(path, std::ios::binary).write(image.data(), static_cast<std::streamsize>(image.size()));
    return path.generic_string();
  }

  void Describe(
    moho::RMeshBlueprint& blueprint,
    const std::string& model,
    const char* const shader
  )
  {
    moho::RMeshBlueprintLOD lod;
    lod.mMeshName = model.c_str();
    lod.mShaderName = shader;
    blueprint.mLods.clear();
    blueprint.mLods.push_back(lod);
  }
} // namespace

TEST(
  WldSessionEnd,
  EntitiesAndOrdersNoLastSyncDeletedGoWithTheSession
)
{
  ASSERT_EQ(CountedEntity::sAlive, 0);
  std::unique_ptr<moho::CWldSession> session = MakeSession();
  for (std::uint32_t id = 1; id <= 3; ++id) {
    session->AddEntity(new CountedEntity(*session, id));
  }
  // A prop reclaimed out of sight: the sim is done with it, the client shows it until the spot is seen.
  session->OrphanEntity(session->LookupEntityId(static_cast<moho::EntId>(kPropIds + 2u)));
  EXPECT_EQ(CountedEntity::sAlive, 3);

  std::vector<moho::WeakPtr<moho::UserCommandIssueHelper>> orders;
  for (const std::int32_t id : {1, 2}) {
    moho::SSTICommandConstantData order{};
    order.cmd = id;
    orders.emplace_back(moho::FindOrCreateCommandIssueHelper(*session->mCommandManager, order, 0u, 0));
    ASSERT_NE(orders.back().GetObjectPtr(), nullptr);
  }

  session.reset();
  EXPECT_EQ(CountedEntity::sAlive, 0);
  for (const moho::WeakPtr<moho::UserCommandIssueHelper>& order : orders) {
    EXPECT_EQ(order.GetObjectPtr(), nullptr);
  }
}

TEST(
  WldSessionEnd,
  TheNextGamesBlueprintAtAnOldAddressGetsItsOwnMesh
)
{
  if (moho::RES_GetResourceManager() == nullptr) {
    moho::RES_EnsureResourceManager();
  }
  moho::RES_ActivatePendingFactories();
  const std::filesystem::path file = std::filesystem::temp_directory_path() / "scfa_session_end_test.scm";
  const std::string model = WriteModel(file);
  ASSERT_NE(moho::GetModel(model.c_str(), nullptr), nullptr);

  moho::RMeshBlueprint blueprint(nullptr, moho::RResId{});
  Describe(blueprint, model, "Wreckage");
  std::unique_ptr<moho::CWldSession> session = MakeSession();
  auto* const wreck = new CountedEntity(*session, 1u);
  session->AddEntity(wreck);
  wreck->TakeMesh(blueprint);
  ASSERT_NE(wreck->GetMeshInstance(), nullptr);
  session.reset();

  // The next game: its rules put another blueprint where the last game's was.
  Describe(blueprint, model, "TMeshAlpha");
  session = MakeSession();
  auto* const tree = new CountedEntity(*session, 2u);
  session->AddEntity(tree);
  tree->TakeMesh(blueprint);
  ASSERT_NE(tree->GetMeshInstance(), nullptr);
  EXPECT_STREQ(tree->GetMeshInstance()->GetMesh()->lods.front()->lodBlueprintCopy->mShaderName.c_str(), "TMeshAlpha");
  session.reset();

  std::error_code ignored;
  std::filesystem::remove(file, ignored);
}
