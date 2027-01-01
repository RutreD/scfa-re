// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/sim/CRandomStreamTypeInfo.h"

#include <new>
#include <typeinfo>

#include "moho/sim/CRandomStream.h"
#include "scfa/core/reflection/NewObjectRef.h"

namespace
{
  /**
   * Allocates a default-constructed (seed 5489) CRandomStream and wraps it in
   * an RTTI ref.
   */
  [[nodiscard]] scfa::RRef NewRef()
  {
    return scfa::NewObjectRef<moho::CRandomStream>();
  }

  /**
   * Default-constructs (seed 5489) a CRandomStream in caller storage before
   * wrapping it in an RTTI ref.
   */
  [[nodiscard]] scfa::RRef CtrRef(
    void* const storage
  )
  {
    moho::CRandomStream* const stream = storage ? new (storage) moho::CRandomStream() : nullptr;

    scfa::RRef ref{};
    scfa::AssignCRandomStreamRef(&ref, stream);
    return ref;
  }

  /**
   * Deletes a CRandomStream allocation when a reflected instance is released.
   */
  void Delete(
    void* const storage
  )
  {
    if (!storage) {
      return;
    }

    ::operator delete(storage);
  }

  /**
   * No-op destroy hook used by CRandomStream reflection metadata.
   */
  void Destruct(
    void*
  )
  {}
} // namespace

namespace moho
{
  CRandomStreamTypeInfo::CRandomStreamTypeInfo()
    : scfa::RType()
  {
    scfa::PreRegisterRType(typeid(CRandomStream), this);
  }

  CRandomStreamTypeInfo::~CRandomStreamTypeInfo() = default;

  const char* CRandomStreamTypeInfo::GetName() const
  {
    return "CRandomStream";
  }

  void CRandomStreamTypeInfo::Init()
  {
    size_ = sizeof(CRandomStream);
    newRefFunc_ = &::NewRef;
    deleteFunc_ = &Delete;
    ctorRefFunc_ = &CtrRef;
    dtrFunc_ = &Destruct;
    scfa::RType::Init();
    Finish();
  }
} // namespace moho
