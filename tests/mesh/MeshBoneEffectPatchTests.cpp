// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Host test of the mesh.fx source patch that moves the bones into the bone palette texture
// (src/moho/mesh/MeshBoneEffectPatch): it must patch a source of the shape it relies on, leave no read of the constant
// arrays and no bone index without the base's high byte, and refuse, untouched, a source where either could be left.
// When SCFA_STOCK_FX_DIR names a folder with FAF's stock mesh.fx (extract it from effects.nx2; the file is not part of
// this repository), the real file is checked the same way.

#include <cstdlib>
#include <fstream>
#include <iterator>
#include <string>

#include <gtest/gtest.h>

#include "moho/mesh/MeshBoneEffectPatch.h"
#include "../StockEffects.h"

namespace
{
  std::size_t Count(
    const std::string& s,
    const std::string& needle
  )
  {
    std::size_t n = 0;
    for (std::size_t p = s.find(needle); p != std::string::npos; p = s.find(needle, p + needle.size())) {
      ++n;
    }
    return n;
  }

  /**
   * The parts of mesh.fx the patch looks at, with the same text.
   */
  const char* kMinimal = R"FX(
#define BONE_MAXIMUM            80
typedef uint4 anim_t;
float4      transPalette[BONE_MAXIMUM];
float4      rotPalette[BONE_MAXIMUM];

float4x4 ComputePaletteMatrix( int index)
{
    float4 translation = transPalette[index];
    return ComputeMatrix( translation.w, translation.xyz, rotPalette[index]);
}
float4x4 ComputeWorldMatrix( int index, float3 row0, float3 row1, float3 row2, float3 row3)
{
    return mul(ComputePaletteMatrix(index),float4x4(float4(row0,0),float4(row1,0),float4(row2,0),float4(row3,1)));
}
void Offset( int bone, inout float3 position)
{
    position += 1 / transPalette[bone].w;
}
float4 DepthVS( float3 position : POSITION, int boneIndex[4] : BLENDINDICES, anim_t anim : TEXCOORD5) : POSITION
{
    float4x4 worldMatrix = ComputeWorldMatrix( anim.y + boneIndex[0], 0, 0, 0, 0);
    Offset( anim.y+boneIndex[0], position);
    float scale = transPalette[anim.y + boneIndex[0]].w;
    float dissolve = 0.003922 * anim.z;
    return mul( float4(position * scale * dissolve, 1), worldMatrix);
}
)FX";

  void ExpectWholePatch(
    const std::string& original,
    const std::string& patched,
    const moho::meshbones::PatchResult& result
  )
  {
    // every bone index carries the base's high byte, and none is left with the low byte alone
    EXPECT_EQ(Count(original, "anim.y"), static_cast<std::size_t>(result.indexSites));
    EXPECT_EQ(
      Count(patched, "(anim.x * 256 + anim.y) * 4 + boneIndex[0]"), static_cast<std::size_t>(result.indexSites)
    );
    EXPECT_EQ(Count(patched, "anim.y"), static_cast<std::size_t>(result.indexSites));
    // the arrays stay declared (the engine still finds them by name) and nothing reads them
    EXPECT_EQ(Count(patched, "transPalette"), 1U);
    EXPECT_EQ(Count(patched, "rotPalette"), 1U);
    EXPECT_EQ(
      Count(original, "transPalette[") + Count(original, "rotPalette[") - 2U,
      static_cast<std::size_t>(result.paletteReads)
    );
    // the texture is declared once, ahead of its first read
    EXPECT_EQ(Count(patched, "texture     boneTexture;"), 1U);
    EXPECT_LT(patched.find("float4 ScfaBoneTrans("), patched.find("ScfaBoneTrans(index)"));
    EXPECT_LT(patched.find("rotPalette[BONE_MAXIMUM]"), patched.find("texture     boneTexture;"));
  }
} // namespace

TEST(
  MeshBoneEffectPatch,
  PatchesEveryBoneIndexAndPaletteRead
)
{
  std::string source = kMinimal;
  const moho::meshbones::PatchResult result = moho::meshbones::PatchMeshEffect(source);
  ASSERT_TRUE(result.patched) << result.error;
  EXPECT_EQ(result.indexSites, 3);
  EXPECT_EQ(result.paletteReads, 4);
  ExpectWholePatch(kMinimal, source, result);
  EXPECT_NE(source.find("float4 translation = ScfaBoneTrans(index);"), std::string::npos);
  EXPECT_NE(source.find("ScfaBoneRot(index)"), std::string::npos);
  EXPECT_NE(source.find("1 / ScfaBoneTrans(bone).w"), std::string::npos);
  EXPECT_NE(source.find("ScfaBoneTrans(((anim.x * 256 + anim.y) * 4 + boneIndex[0])).w"), std::string::npos);
  // the other lanes of anim are left alone
  EXPECT_NE(source.find("0.003922 * anim.z"), std::string::npos);
}

TEST(
  MeshBoneEffectPatch,
  IsNotAppliedTwice
)
{
  std::string source = kMinimal;
  ASSERT_TRUE(moho::meshbones::PatchMeshEffect(source).patched);
  const std::string once = source;
  const moho::meshbones::PatchResult again = moho::meshbones::PatchMeshEffect(source);
  EXPECT_FALSE(again.patched);
  EXPECT_FALSE(again.error.empty());
  EXPECT_EQ(source, once);
}

TEST(
  MeshBoneEffectPatch,
  RefusesABoneIndexItDoesNotKnow
)
{
  // A shader that builds its index another way would read another model's bones.
  std::string source = kMinimal;
  source += "float4 OtherVS( anim_t anim : TEXCOORD5) : POSITION { return transPalette[anim.y]; }\n";
  const std::string original = source;
  const moho::meshbones::PatchResult result = moho::meshbones::PatchMeshEffect(source);
  EXPECT_FALSE(result.patched);
  EXPECT_FALSE(result.error.empty());
  EXPECT_EQ(source, original);
}

TEST(
  MeshBoneEffectPatch,
  RefusesTheArraysPassedWhole
)
{
  std::string source = kMinimal;
  source += "float4 First( float4 palette[BONE_MAXIMUM]) { return palette[0]; }\n"
            "float4 UseVS() : POSITION { return First( transPalette); }\n";
  const std::string original = source;
  const moho::meshbones::PatchResult result = moho::meshbones::PatchMeshEffect(source);
  EXPECT_FALSE(result.patched);
  EXPECT_EQ(source, original);
}

TEST(
  MeshBoneEffectPatch,
  RefusesASourceWithoutTheArrays
)
{
  std::string source = "float4 VS( float4 p : POSITION) : POSITION { return p; }\n";
  const std::string original = source;
  const moho::meshbones::PatchResult result = moho::meshbones::PatchMeshEffect(source);
  EXPECT_FALSE(result.patched);
  EXPECT_FALSE(result.error.empty());
  EXPECT_EQ(source, original);
}

TEST(
  MeshBoneEffectPatch,
  HashIsStable
)
{
  EXPECT_EQ(moho::meshbones::PatchHash(), moho::meshbones::PatchHash());
  EXPECT_NE(moho::meshbones::PatchHash(), 0U);
}

TEST(
  MeshBoneEffectPatch,
  StockMeshEffect
)
{
  const std::string original = stock_effects::Read("mesh.fx");
  if (original.empty()) {
    GTEST_SKIP() << stock_effects::kNoFolder;
  }
  std::string source = original;
  const moho::meshbones::PatchResult result = moho::meshbones::PatchMeshEffect(source);
  ASSERT_TRUE(result.patched) << result.error;
  EXPECT_GT(result.indexSites, 30);
  ExpectWholePatch(original, source, result);
}
