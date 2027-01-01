// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/mesh/MeshBoneEffectPatch.h"

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <initializer_list>
#include <string>
#include <string_view>

/**
 * Pure text: the switch and the rebuild are in MeshBoneTextureSwitch.cpp, so a test builds this file alone.
 */
namespace moho::meshbones
{
  namespace
  {
    constexpr std::string_view kTransDeclaration = "transPalette[BONE_MAXIMUM]";
    constexpr std::string_view kRotDeclaration = "rotPalette[BONE_MAXIMUM]";

    /**
     * Goes in after the two arrays' declarations, ahead of everything that reads them. Two texels to a bone, 1024
     * texels to a row (HardwareMeshBatch's BonePaletteTexture): the translation with the scale in w, then the rotation.
     */
    constexpr std::string_view kDeclarations = R"HLSL(
// ---- FAF bone palette texture (MeshBoneEffectPatch.cpp, ren_MeshBoneTexture) ----
texture     boneTexture;
// 1 / width, 1 / height, width; set by the engine along with the texture.
float4      boneTextureSize = float4(1.0 / 1024.0, 1.0, 1024.0, 0.0);

sampler2D boneSampler = sampler_state
{
    Texture   = (boneTexture);
    MipFilter = NONE;
    MinFilter = POINT;
    MagFilter = POINT;
    AddressU  = CLAMP;
    AddressV  = CLAMP;
};

float4 ScfaBoneTexel( float texel)
{
    float row = floor( texel * boneTextureSize.x);
    return tex2Dlod( boneSampler, float4(( texel - row * boneTextureSize.z + 0.5) * boneTextureSize.x, ( row + 0.5) * boneTextureSize.y, 0, 0));
}

float4 ScfaBoneTrans( int index)
{
    return ScfaBoneTexel( index * 2.0);
}

float4 ScfaBoneRot( int index)
{
    return ScfaBoneTexel( index * 2.0 + 1.0);
}
)HLSL";

    constexpr std::string_view kIndexReplacement = "((anim.x * 256 + anim.y) * 4 + boneIndex[0])";
    static_assert(kPlaceBones == 4, "kIndexReplacement spells the place size out");

    [[nodiscard]] std::size_t SkipSpaces(
      const std::string& text,
      std::size_t at
    ) noexcept
    {
      while (at < text.size() && (text[at] == ' ' || text[at] == '\t')) {
        ++at;
      }
      return at;
    }

    [[nodiscard]] bool IsNamePart(
      const char c
    ) noexcept
    {
      return std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '_';
    }

    /**
     * The end of `anim.y + boneIndex[0]` when it begins at `at` (spaces around the plus are free), else npos.
     */
    [[nodiscard]] std::size_t BoneIndexEnd(
      const std::string& text,
      const std::size_t at
    ) noexcept
    {
      constexpr std::string_view kAnim = "anim.y";
      constexpr std::string_view kBone = "boneIndex[0]";
      if (text.compare(at, kAnim.size(), kAnim) != 0 || (at > 0 && (IsNamePart(text[at - 1]) || text[at - 1] == '.'))) {
        return std::string::npos;
      }
      std::size_t cursor = SkipSpaces(text, at + kAnim.size());
      if (cursor >= text.size() || text[cursor] != '+') {
        return std::string::npos;
      }
      cursor = SkipSpaces(text, cursor + 1);
      if (text.compare(cursor, kBone.size(), kBone) != 0) {
        return std::string::npos;
      }
      return cursor + kBone.size();
    }

    /**
     * Turns every `<array>[<index>]` after `from` into `<call>(<index>)`. False, with nothing sensible to build, when
     * an index doesn't close within its statement.
     */
    [[nodiscard]] bool ReplaceArrayReads(
      std::string& text,
      const std::size_t from,
      const std::string_view array,
      const std::string_view call,
      int& reads
    )
    {
      std::size_t at = from;
      while ((at = text.find(array, at)) != std::string::npos) {
        const std::size_t open = at + array.size();
        if ((at > 0 && IsNamePart(text[at - 1])) || open >= text.size() || text[open] != '[') {
          at = open;
          continue;
        }
        // The index may hold brackets of its own (boneIndex[0]).
        std::size_t close = open + 1;
        for (int depth = 1; close < text.size(); ++close) {
          if (text[close] == ';' || text[close] == '{' || text[close] == '}') {
            return false;
          }
          depth += text[close] == '[' ? 1 : (text[close] == ']' ? -1 : 0);
          if (depth == 0) {
            break;
          }
        }
        if (close >= text.size()) {
          return false;
        }
        std::string replacement(call);
        replacement += '(';
        replacement.append(text, open + 1, close - open - 1);
        replacement += ')';
        text.replace(at, close + 1 - at, replacement);
        at += replacement.size();
        ++reads;
      }
      return true;
    }
  } // namespace

  PatchResult PatchMeshEffect(
    std::string& source
  )
  {
    PatchResult result;
    if (source.find("boneTexture") != std::string::npos) {
      result.error = "the effect has a bone texture of its own";
      return result;
    }
    const std::size_t transAt = source.find(kTransDeclaration);
    const std::size_t rotAt = source.find(kRotDeclaration);
    if (transAt == std::string::npos || rotAt == std::string::npos) {
      result.error = "the bone palette arrays are not declared as expected";
      return result;
    }
    const std::size_t declarationsEnd = source.find('\n', std::max(transAt, rotAt));
    if (declarationsEnd == std::string::npos) {
      result.error = "nothing follows the bone palette arrays";
      return result;
    }

    std::string text = source;
    for (std::size_t at = declarationsEnd; at < text.size(); ++at) {
      const std::size_t end = BoneIndexEnd(text, at);
      if (end == std::string::npos) {
        continue;
      }
      text.replace(at, end - at, kIndexReplacement);
      at += kIndexReplacement.size() - 1;
      ++result.indexSites;
    }
    if (result.indexSites == 0) {
      result.error = "no bone index of the form anim.y + boneIndex[0]";
      return result;
    }
    // A bone index built any other way would keep reading the low byte alone, and draw its model with another's bones.
    constexpr std::string_view kLowByte = "anim.y";
    std::size_t lowBytes = 0;
    for (std::size_t at = text.find(kLowByte); at != std::string::npos; at = text.find(kLowByte, at + 1)) {
      ++lowBytes;
    }
    if (lowBytes != static_cast<std::size_t>(result.indexSites)) {
      result.error = "anim.y is read outside the bone indices the patch knows";
      return result;
    }

    if (
      !ReplaceArrayReads(text, declarationsEnd, "transPalette", "ScfaBoneTrans", result.paletteReads) ||
      !ReplaceArrayReads(text, declarationsEnd, "rotPalette", "ScfaBoneRot", result.paletteReads)
    ) {
      result.error = "a read of the bone palette arrays the patch can't rewrite";
      return result;
    }
    if (result.paletteReads == 0) {
      result.error = "nothing reads the bone palette arrays";
      return result;
    }
    if (
      text.find("transPalette", declarationsEnd) != std::string::npos ||
      text.find("rotPalette", declarationsEnd) != std::string::npos
    ) {
      result.error = "the bone palette arrays are used other than by index";
      return result;
    }

    text.insert(declarationsEnd + 1, kDeclarations);
    source = std::move(text);
    result.patched = true;
    return result;
  }

  std::uint32_t PatchHash() noexcept
  {
    std::uint32_t hash = 2166136261u;
    for (const std::string_view part : {kDeclarations, kIndexReplacement}) {
      for (const char c : part) {
        hash = (hash ^ static_cast<unsigned char>(c)) * 16777619u;
      }
    }
    return hash;
  }
} // namespace moho::meshbones
