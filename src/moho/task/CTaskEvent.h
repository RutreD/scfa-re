// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

#include "scfa/core/reflection/Reflection.h"
#include "moho/containers/TDatList.h"
#include "moho/misc/WeakPtr.h"

namespace moho
{
  class CTaskThread;

  struct STaskEventLinkage;

  struct STaskEventLinkage : TDatListItem<STaskEventLinkage, void>, WeakObject
  {
    WeakPtr<CTaskThread> mThreadRef;

    /**
     * Loads the weak thread reference. Inlined into
     * `scfa::SerSaveLoadHelper<STaskEventLinkage>::Deserialize`.
     */
    void MemberDeserialize(scfa::ReadArchive* archive);

    /**
     * Saves the weak thread reference. Inlined into
     * `scfa::SerSaveLoadHelper<STaskEventLinkage>::Serialize`.
     */
    void MemberSerialize(scfa::WriteArchive* archive) const;

    STaskEventLinkage()
      : WeakObject()
    {}

    /**
     * Unlinks the waiting-thread weak ref, clears all reverse weak refs owned
     * by this linkage, then unlinks from the event wait-list.
     */
    ~STaskEventLinkage();
  };

  /**
   * Wrapper namespace for free helpers operating on `WeakPtr<STaskEventLinkage>`
   * instances.
   */
  struct WeakPtr_STaskEventLinkage
  {
    /**
     * Caches reflected RTTI metadata for `WeakPtr<STaskEventLinkage>`.
     */
    static scfa::RType* sType;

    /**
     * Resolves/caches the reflected type metadata for
     * `WeakPtr<STaskEventLinkage>`.
     */
    static scfa::RType* ResolveType();

    /**
     * Loads one `WeakPtr<STaskEventLinkage>` lane through reflected type
     * metadata.
     */
    static void Read(scfa::ReadArchive* archive, void* object, const scfa::RRef& ownerRef);

    /**
     * Saves one `WeakPtr<STaskEventLinkage>` lane through reflected type
     * metadata.
     */
    static void Write(scfa::WriteArchive* archive, const void* object, const scfa::RRef& ownerRef);

    /**
     * Atomically rebinds an intrusive `WeakPtr<STaskEventLinkage>` slot to a new linkage, unlinking from the prior
     * owner's chain and inserting at the new owner's chain head. No-op if the target object is unchanged.
     */
    static WeakPtr<STaskEventLinkage>* SetObject(WeakPtr<STaskEventLinkage>* slot, STaskEventLinkage* linkage) noexcept;
  };

  class STaskEventLinkageTypeInfo : public scfa::RType
  {
  public:
    /**
     * Constructs and preregisters RTTI descriptor for `STaskEventLinkage`.
     */
    STaskEventLinkageTypeInfo();

    ~STaskEventLinkageTypeInfo() override;

    [[nodiscard]]
    const char* GetName() const override;

    /**
     * Sets reflected size/callback lanes and finalizes the linkage RTTI type.
     */
    void Init() override;

  private:
    static scfa::RRef NewRef();

    static scfa::RRef CtrRef(void* objectStorage);

    static void Delete(void* objectStorage);

    static void Destruct(void* objectStorage);
  };

  template <class T>
  class RWeakPtrType;

  class CTaskEvent;

  template <>
  class RWeakPtrType<STaskEventLinkage> final : public scfa::RType, public scfa::RIndexed
  {
  public:
    /**
     * Pre-registers this instance as the reflected type for `WeakPtr<STaskEventLinkage>`. Without it the global
     * `gRWeakPtrTypeSTaskEventLinkage` is default-constructed and never reaches `scfa::PreRegisterRType`.
     */
    RWeakPtrType();

    ~RWeakPtrType() override;

    /**
     * Builds/caches lexical type name `WeakPtr<STaskEventLinkage>`.
     */
    [[nodiscard]]
    const char* GetName() const override;

    /**
     * Returns `"NULL"` for empty weak pointers, otherwise wraps pointee lexical with brackets.
     */
    [[nodiscard]]
    fa::string GetLexical(const scfa::RRef& ref) const override;

    [[nodiscard]]
    const scfa::RIndexed* IsIndexed() const override;

    [[nodiscard]]
    const scfa::RIndexed* IsPointer() const override;

    /**
     * Sets weak-pointer size/version metadata and serializer callback lanes.
     */
    void Init() override;

    [[nodiscard]]
    scfa::RRef SubscriptIndex(void* obj, int ind) const override;

    [[nodiscard]]
    size_t GetCount(void* obj) const override;
  };

  class CTaskEvent
  {
  public:
    /**
     * Saves this object's members. Inlined into
     * `scfa::SerSaveLoadHelper<CTaskEvent>::Serialize`.
     */
    void MemberSerialize(scfa::WriteArchive* archive);

    /**
     * Loads this object's members. Inlined into
     * `scfa::SerSaveLoadHelper<CTaskEvent>::Deserialize`.
     */
    void MemberDeserialize(scfa::ReadArchive* archive);

    /**
     * Initializes default trigger state and self-linked wait-list sentinel.
     */
    CTaskEvent();

    virtual ~CTaskEvent();

    /**
     * Stages the task thread if needed, allocates a wait-link node, binds it
     * to the thread weak-link chain, and appends it to this event wait-list.
     */
    STaskEventLinkage* EventWait(CTaskThread* thread);

    /**
     * Sets signaled state; when transitioning to signaled, releases all
     * waiting linkages and unstages their owner threads.
     */
    void EventSetSignaled(bool signaled);

    /**
     * Rebuilds event wait-link intrusive list by reading owned link pointers
     * terminated by null.
     */
    void DeserializeWaitLinks(scfa::ReadArchive* archive);

    /**
     * Writes event wait-link intrusive list as owned link pointers and appends
     * null terminator pointer.
     */
    void SerializeWaitLinks(scfa::WriteArchive* archive) const;

  public:
    static scfa::RType* sType;

    bool mTriggered{false};
    TDatList<STaskEventLinkage, void> mWaitLinks;
  };

  class CTaskEventTypeInfo : public scfa::RType
  {
  public:
    /**
     * Constructs and preregisters RTTI descriptor for `CTaskEvent`.
     */
    CTaskEventTypeInfo();

    ~CTaskEventTypeInfo() override;

    [[nodiscard]]
    const char* GetName() const override;

    void Init() override;
  };

  /**
   * Materializes the startup `STaskEventLinkageTypeInfo` descriptor.
   */
  void register_STaskEventLinkageTypeInfo();

  /**
   * Materializes the startup `CTaskEventTypeInfo` descriptor.
   */
  void register_CTaskEventTypeInfo();
#if SCFA_ARCH_64BIT
  /**
   * Added in our engine implementation (sim_PoseSleep): told when a thread starts waiting on an event (set by
   * the animation code).
   */
  extern void (*gTaskEventWaitAdded)(CTaskEvent* event);
#endif
} // namespace moho
