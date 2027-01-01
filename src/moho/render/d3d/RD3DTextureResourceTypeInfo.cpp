// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "scfa/core/reflection/Reflection.h"
#include "moho/render/d3d/RD3DTextureResourceTypeInfo.h"

#include <typeinfo>

#include "moho/render/ID3DTextureSheet.h"
#include "moho/render/d3d/RD3DTextureResource.h"
#include "moho/resource/ResourceReflectionHelpers.h"
#include "scfa/core/reflection/StaticInitPhase.h"

namespace
{
  [[nodiscard]] moho::RD3DTextureResourceTypeInfo& AcquireRD3DTextureResourceTypeInfo()
  {
    static moho::RD3DTextureResourceTypeInfo sInstance;
    return sInstance;
  }
} // namespace

namespace moho
{
  RD3DTextureResourceTypeInfo::RD3DTextureResourceTypeInfo()
    : scfa::RType()
  {
    scfa::PreRegisterRType(typeid(RD3DTextureResource), this);
  }

  RD3DTextureResourceTypeInfo::~RD3DTextureResourceTypeInfo() = default;

  const char* RD3DTextureResourceTypeInfo::GetName() const
  {
    return "RD3DTextureResource";
  }

  void RD3DTextureResourceTypeInfo::Init()
  {
    size_ = sizeof(RD3DTextureResource);
    scfa::RType::Init();
    AddBase_ID3DTextureSheet(this);
    Finish();
  }

  void RD3DTextureResourceTypeInfo::AddBase_ID3DTextureSheet(
    scfa::RType* const typeInfo
  )
  {
    resource_reflection::AddBase(typeInfo, resource_reflection::ResolveID3DTextureSheetType());
  }

  /**
   * Constructs the process-global `RD3DTextureResourceTypeInfo` object.
   */
  void register_RD3DTextureResourceTypeInfo()
  {
    (void)AcquireRD3DTextureResourceTypeInfo();
  }
} // namespace moho

namespace
{
  struct RD3DTextureResourceTypeInfoBootstrap
  {
    RD3DTextureResourceTypeInfoBootstrap()
    {
      moho::register_RD3DTextureResourceTypeInfo();
    }
  };

  [[maybe_unused]] RD3DTextureResourceTypeInfoBootstrap gRD3DTextureResourceTypeInfoBootstrap;
} // namespace

// Phase-1 pre-registration: run these descriptor registrations ahead of
// every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
SCFA_PREREGISTER_INIT(
  register_RD3DTextureResourceTypeInfo_5d5a4d,
  moho::register_RD3DTextureResourceTypeInfo
)

/**
 * Moved from moho/resource/ResourceReflectionHelpers.cpp (plan WPL.4): the reflected
 * types of the render device's texture resources, which only render code resolves.
 */
namespace moho::resource_reflection
{
  namespace
  {
  } // namespace

  /**
   * Returns cached `RD3DTextureResource` reflected type, resolving it lazily.
   */
  scfa::RType* ResolveRD3DTextureResourceType()
  {
    return scfa::CachedLookup(moho::RD3DTextureResource::sType, typeid(moho::RD3DTextureResource));
  }

  /**
   * Returns cached `ID3DTextureSheet` reflected type, resolving it lazily.
   */
  scfa::RType* ResolveID3DTextureSheetType()
  {
    return scfa::CachedLookup(moho::ID3DTextureSheet::sType, typeid(moho::ID3DTextureSheet));
  }
} // namespace moho::resource_reflection
