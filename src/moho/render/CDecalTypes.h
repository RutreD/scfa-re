// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

#include "legacy/containers/String.h"
#include "moho/containers/TDatList.h"
#include "moho/math/Vector3.h"

namespace scfa
{
  class ReadArchive;
  class RType;
  class WriteArchive;
} // namespace scfa

namespace moho
{
  class CDecalHandle;

  using CDecalHandleListNode = TDatListItem<CDecalHandle, void>;
  using CDecalHandleList = TDatList<CDecalHandle, void>;

  struct SDecalInfo
  {
    static scfa::RType* sType;

    /**
     * Initializes one default decal payload with empty textures/type and
     * default fidelity.
     */
    SDecalInfo();

    /**
     * Copies position/size/rotation + texture/type strings and seeds runtime
     * decal metadata fields.
     */
    SDecalInfo(
      const moho::math::Vector3f& size,
      const moho::math::Vector3f& position,
      const moho::math::Vector3f& rotation,
      const fa::string& textureNamePrimary,
      const fa::string& textureNameSecondary,
      bool isSplat,
      float lodParam,
      std::uint32_t startTick,
      const fa::string& typeName,
      std::uint32_t armyIndex,
      std::uint32_t fidelity
    );

    /**
     * Destroys one decal-info payload. Compiler-synthesized body destroys trailing string `mType` (deallocating when
     * capacity exceeds the SSO limit of 0x10).
     */
    ~SDecalInfo();

    /**
     * Loads decal position/size/rotation vectors plus texture/type lanes and
     * runtime metadata fields from archive payload.
     */
    void MemberDeserialize(scfa::ReadArchive* archive);

    /**
     * Saves decal position/size/rotation vectors, texture/type lanes, and
     * runtime metadata fields to archive payload.
     */
    void MemberSerialize(scfa::WriteArchive* archive) const;

    moho::math::Vector3f mPos;
    moho::math::Vector3f mSize;
    moho::math::Vector3f mRot;
    std::uint32_t mObj;
    std::uint32_t mArmy;
    std::uint32_t mFidelity;
    fa::string mTexName1;
    fa::string mTexName2;
    std::uint8_t mIsSplat;
    float mLODParam;
    std::uint32_t mStartTick;
    fa::string mType;
  };
} // namespace moho
