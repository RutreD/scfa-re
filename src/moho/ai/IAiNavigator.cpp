// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/ai/IAiNavigator.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <new>
#include <stdexcept>
#include <typeinfo>

#include "scfa/core/containers/ArchiveSerialization.h"
#include "scfa/core/containers/String.h"
#include "scfa/core/reflection/Reflection.h"
#include "moho/ai/CAiNavigatorAir.h"
#include "moho/ai/CAiNavigatorImpl.h"
#include "moho/ai/CAiNavigatorLand.h"
#include "moho/misc/Listener.h"
#include "scfa/core/reflection/StaticInitPhase.h"
#include "scfa/core/memory/MemoryRefusal.h"

using namespace moho;

namespace moho
{
  class RBroadcasterRType_EAiNavigatorEvent final : public scfa::RType
  {
  public:
    /**
     * Deserializes listener pointer lanes and relinks them into the target
     * broadcaster ring.
     */
    static void SerLoad(scfa::ReadArchive* archive, void* objectPtr, int version, scfa::RRef* ownerRef);

    /**
     * Serializes broadcaster listener pointers as `UNOWNED` and appends a null
     * pointer sentinel.
     */
    static void SerSave(scfa::WriteArchive* archive, void* objectPtr, int version, scfa::RRef* ownerRef);

    [[nodiscard]] const char* GetName() const override;

    /**
     * Sizes the reflected broadcaster lane and installs its serializer pair.
     */
    void Init() override
    {
      size_ = sizeof(Broadcaster<EAiNavigatorEvent>);
      version_ = 1;
      serLoadFunc_ = &RBroadcasterRType_EAiNavigatorEvent::SerLoad;
      serSaveFunc_ = &RBroadcasterRType_EAiNavigatorEvent::SerSave;
      Finish();
    }
  };

  class RListenerRType_EAiNavigatorEvent final : public scfa::RType
  {
  public:
    [[nodiscard]] const char* GetName() const override;

    /**
     * Sizes the reflected listener lane. Unlike the broadcaster side this type
     * carries no serializers and no version stamp.
     */
    void Init() override
    {
      size_ = sizeof(Listener<EAiNavigatorEvent>);
      Finish();
    }
  };
} // namespace moho

namespace
{
  using BroadcasterNavigatorType = moho::RBroadcasterRType_EAiNavigatorEvent;
  using ListenerNavigatorType = moho::RListenerRType_EAiNavigatorEvent;

  [[nodiscard]] BroadcasterNavigatorType* AcquireBroadcasterNavigatorType()
  {
    static BroadcasterNavigatorType sInstance;
    return &sInstance;
  }

  [[nodiscard]] ListenerNavigatorType* AcquireListenerNavigatorType()
  {
    static ListenerNavigatorType sInstance;
    return &sInstance;
  }

  [[nodiscard]] scfa::RType* ResolveEAiNavigatorEventType()
  {
    static scfa::RType* cached = nullptr;
    if (!cached) {
      cached = scfa::LookupRType(typeid(moho::EAiNavigatorEvent));
      if (!cached) {
        cached = scfa::REF_FindTypeNamed("EAiNavigatorEvent");
      }
    }
    return cached;
  }

  /**
   * Writes one `Listener<EAiNavigatorEvent>` pointer lane as `UNOWNED` to the
   * target archive.
   */
  [[nodiscard]] scfa::WriteArchive* WriteUnownedListenerEAiNavigatorEvent(
    moho::Listener<moho::EAiNavigatorEvent>* const listener,
    scfa::WriteArchive* const archive,
    const scfa::RRef* const ownerRef
  )
  {

    const scfa::RRef nullOwner{};
    archive->WritePointer<moho::Listener<moho::EAiNavigatorEvent>>(
      listener, scfa::TrackedPointerState::Unowned, ownerRef ? *ownerRef : nullOwner
    );
    return archive;
  }

  /**
   * Constructs/registers the broadcaster reflection type for
   * `EAiNavigatorEvent`.
   */
  [[nodiscard]] scfa::RType* RegisterBroadcasterEAiNavigatorEventType()
  {
    scfa::RType* const type = AcquireBroadcasterNavigatorType();
    scfa::PreRegisterRType(typeid(moho::Broadcaster<moho::EAiNavigatorEvent>), type);
    return type;
  }

  /**
   * Constructs/registers the listener reflection type for
   * `EAiNavigatorEvent`.
   */
  [[nodiscard]] scfa::RType* RegisterListenerEAiNavigatorEventType()
  {
    scfa::RType* const type = AcquireListenerNavigatorType();
    scfa::PreRegisterRType(typeid(moho::Listener<moho::EAiNavigatorEvent>), type);
    return type;
  }

  // deleting destructor for `moho::RBroadcasterRType<moho::EAiNavigatorEvent>`
  // (the dtor slot inherited from `scfa::RObject`'s vtable shape).

} // namespace

/**
 * Builds the runtime type name `Broadcaster<EAiNavigatorEvent>` once from the
 * registered enum reflection type name and returns it.
 */
const char* moho::RBroadcasterRType_EAiNavigatorEvent::GetName() const
{
  static const fa::string sName = scfa::STR_Printf("Broadcaster<%s>", ResolveEAiNavigatorEventType()->GetName());
  return sName.c_str();
}

/**
 * Deserializes listener pointer lanes and relinks each listener node into the
 * destination broadcaster ring.
 */
void moho::RBroadcasterRType_EAiNavigatorEvent::SerLoad(
  scfa::ReadArchive* const archive,
  void* const objectPtr,
  const int,
  scfa::RRef* const ownerRef
)
{
  auto* const broadcaster = static_cast<moho::Broadcaster<moho::EAiNavigatorEvent>*>(objectPtr);
  SCFA_ASSERT(archive != nullptr);
  SCFA_ASSERT(broadcaster != nullptr);
  if (!archive || !broadcaster) {
    return;
  }

  moho::Listener<moho::EAiNavigatorEvent>* listener = nullptr;
  archive->ReadPointer(&listener, ownerRef);
  while (listener != nullptr) {
    broadcaster->AddListener(listener);
    archive->ReadPointer(&listener, ownerRef);
  }
}

/**
 * Serializes listener pointers from one broadcaster ring as `UNOWNED` and
 * writes one null sentinel pointer terminator.
 */
void moho::RBroadcasterRType_EAiNavigatorEvent::SerSave(
  scfa::WriteArchive* const archive,
  void* const objectPtr,
  const int,
  scfa::RRef* const ownerRef
)
{
  auto* const broadcaster = static_cast<moho::Broadcaster<moho::EAiNavigatorEvent>*>(objectPtr);
  SCFA_ASSERT(archive != nullptr);
  SCFA_ASSERT(broadcaster != nullptr);
  if (!archive || !broadcaster) {
    return;
  }

  for (moho::Listener<moho::EAiNavigatorEvent>* const listener : broadcaster->mListeners.owners()) {
    (void)WriteUnownedListenerEAiNavigatorEvent(listener, archive, ownerRef);
  }
  (void)WriteUnownedListenerEAiNavigatorEvent(nullptr, archive, ownerRef);
}

/**
 * Builds the runtime type name `Listener<EAiNavigatorEvent>` once from the
 * registered enum reflection type name and returns it.
 */
const char* moho::RListenerRType_EAiNavigatorEvent::GetName() const
{
  static const fa::string sName = scfa::STR_Printf("Listener<%s>", ResolveEAiNavigatorEventType()->GetName());
  return sName.c_str();
}

namespace
{
  constexpr std::uint32_t kMaxPathCellCount = 0x3FFFFFFFu;

  /**
   * Throws the legacy MSVC vector length exception used when a nav-path cell
   * span would exceed the 32-bit allocator bound.
   */
  [[noreturn]] void ThrowPathCellVectorTooLong()
  {
    throw std::length_error("vector<T> overlong");
  }

  /**
   * Allocates one contiguous SOCellPos span after validating the 32-bit byte
   * multiplication bound used by the original allocator lane.
   */
  [[nodiscard]] SOCellPos* AllocatePathCellStorageChecked(
    const std::uint32_t count
  )
  {
    if (count != 0u && (std::numeric_limits<std::uint32_t>::max() / count) < sizeof(SOCellPos)) {
      scfa::MemoryRefused::ThrowForMany(count, sizeof(SOCellPos));
    }

    return static_cast<SOCellPos*>(::operator new(sizeof(SOCellPos) * static_cast<std::size_t>(count)));
  }

  /**
   * Initializes one empty path span with exact capacity `count` and keeps the
   * start/finish pointers aligned to the allocated base.
   */
  [[nodiscard]] bool InitializePathStorageExact(
    SNavPath& path,
    const std::uint32_t count
  )
  {
    if (count > kMaxPathCellCount) {
      ThrowPathCellVectorTooLong();
    }

    SOCellPos* const storage =
      (count != 0u) ? AllocatePathCellStorageChecked(count) : static_cast<SOCellPos*>(::operator new(0));
    path.start = storage;
    path.finish = storage;
    path.capacity = storage + count;
    return true;
  }

  /**
   * Copies one `[sourceBegin, sourceEnd)` cell range into `destination` and
   * returns the advanced destination pointer.
   */
  [[nodiscard]] SOCellPos* CopyCellsForwardUnchecked(
    SOCellPos* destination,
    const SOCellPos* sourceBegin,
    const SOCellPos* sourceEnd
  ) noexcept
  {
    while (sourceBegin != sourceEnd) {
      *destination = *sourceBegin;
      ++destination;
      ++sourceBegin;
    }
    return destination;
  }

  /**
   * Performs one backward copy over overlapping ranges and returns the updated
   * destination start pointer.
   */
  [[nodiscard]] SOCellPos* MoveCellsBackward(
    SOCellPos* destinationEnd,
    const SOCellPos* sourceBegin,
    const SOCellPos* sourceEnd
  ) noexcept
  {
    return std::copy_backward(sourceBegin, sourceEnd, destinationEnd);
  }

  /**
   * Writes `count` copies of one SOCellPos value into destination storage and
   * returns the remaining write count (always zero when finished).
   */
  std::uint32_t FillCellsWithValue(
    std::uint32_t count,
    const SOCellPos& value,
    SOCellPos* destination
  ) noexcept
  {
    std::uintptr_t destinationAddress = reinterpret_cast<std::uintptr_t>(destination);
    while (count > 0u) {
      if (destinationAddress != 0u) {
        *reinterpret_cast<SOCellPos*>(destinationAddress) = value;
      }
      --count;
      destinationAddress += sizeof(SOCellPos);
    }
    return count;
  }

  /**
   * Stack-call bridge variant of forward range copy for SOCellPos spans.
   */
  [[nodiscard]] SOCellPos* CopyCellsForwardUncheckedStackBridge(
    SOCellPos* destination,
    const SOCellPos* sourceBegin,
    const SOCellPos* sourceEnd
  ) noexcept
  {
    return CopyCellsForwardUnchecked(destination, sourceBegin, sourceEnd);
  }

  [[nodiscard]] std::size_t ComputeGrowthCapacity(
    const std::size_t currentCapacity,
    const std::size_t requiredCount
  )
  {
    std::size_t grown = 0;
    if (currentCapacity <= (kMaxPathCellCount / 2u)) {
      grown = currentCapacity + (currentCapacity / 2u);
    }
    if (grown < requiredCount) {
      grown = requiredCount;
    }
    return grown;
  }

  /**
   * Returns the legacy maximum nav-path cell count accepted by the vector-like
   * path storage lane.
   */
  [[nodiscard]] constexpr std::uint32_t GetPathCellLimit() noexcept
  {
    return kMaxPathCellCount;
  }

  /**
   * Alias lane for the same legacy nav-path cell count limit.
   */
  [[nodiscard]] constexpr std::uint32_t GetPathCellLimitAlias() noexcept
  {
    return kMaxPathCellCount;
  }

  /**
   * Computes the cell-span distance between two raw stored dword addresses.
   */
  [[nodiscard]] std::int32_t CountPathCellSpan(
    const SOCellPos* const end,
    const SOCellPos* const begin
  ) noexcept
  {
    if (!end || !begin || end < begin) {
      return 0;
    }

    return static_cast<std::int32_t>(end - begin);
  }

  /**
   * Inserts `insertCount` copies of `value` at `insertPos` within one nav-path
   * span while preserving vector-style growth and overlap behavior.
   */
  SOCellPos* InsertCellCopiesAt(
    SNavPath& path,
    SOCellPos* insertPos,
    const std::uint32_t insertCount,
    const SOCellPos& value
  )
  {
    if (insertCount == 0u) {
      return insertPos ? insertPos : path.start;
    }

    const std::size_t size = path.Count();
    if (size > kMaxPathCellCount || insertCount > (kMaxPathCellCount - size)) {
      ThrowPathCellVectorTooLong();
    }

    const std::size_t capacity = path.CapacityCount();
    const std::size_t insertIndex = (path.start && insertPos) ? static_cast<std::size_t>(insertPos - path.start) : 0u;
    SOCellPos* const position = path.start ? (path.start + insertIndex) : nullptr;
    const std::size_t requiredSize = size + insertCount;

    if (capacity >= requiredSize) {
      SOCellPos* const oldFinish = path.finish;
      const std::size_t tailCount = static_cast<std::size_t>(oldFinish - position);
      if (tailCount >= insertCount) {
        SOCellPos* const tailSource = oldFinish - insertCount;
        path.finish = std::copy(tailSource, oldFinish, oldFinish);
        (void)MoveCellsBackward(oldFinish, position, tailSource);
        (void)FillCellsWithValue(insertCount, value, position);
      } else {
        const std::uint32_t spillCount = insertCount - static_cast<std::uint32_t>(tailCount);
        (void)FillCellsWithValue(spillCount, value, oldFinish);
        path.finish = oldFinish + spillCount;
        path.finish = std::copy(position, oldFinish, path.finish);
        (void)FillCellsWithValue(static_cast<std::uint32_t>(tailCount), value, position);
      }
      return position;
    }

    const std::size_t grownCapacity = ComputeGrowthCapacity(capacity, requiredSize);
    if (grownCapacity > kMaxPathCellCount) {
      ThrowPathCellVectorTooLong();
    }

    SOCellPos* const newStorage = (grownCapacity != 0u)
      ? AllocatePathCellStorageChecked(static_cast<std::uint32_t>(grownCapacity))
      : static_cast<SOCellPos*>(::operator new(0));

    SOCellPos* write = std::copy(path.start, position, newStorage);
    (void)FillCellsWithValue(insertCount, value, write);
    write += insertCount;
    write = std::copy(position, path.finish, write);

    if (path.start) {
      ::operator delete(path.start);
    }

    path.start = newStorage;
    path.finish = write;
    path.capacity = newStorage + grownCapacity;
    return path.start + insertIndex;
  }
} // namespace

std::size_t SNavPath::Count() const noexcept
{
  if (!start || !finish || finish < start) {
    return 0;
  }
  return static_cast<std::size_t>(CountPathCellSpan(finish, start));
}

std::int32_t SNavPath::CountInt() const noexcept
{
  return static_cast<std::int32_t>(Count());
}

std::size_t SNavPath::CapacityCount() const noexcept
{
  if (!start || !capacity || capacity < start) {
    return 0;
  }
  return static_cast<std::size_t>(CountPathCellSpan(capacity, start));
}

void SNavPath::ClearContent() noexcept
{
  if (start) {
    finish = start;
  }
}

void SNavPath::FreeStorage() noexcept
{
  if (start) {
    ::operator delete(start);
  }
  start = nullptr;
  finish = nullptr;
  capacity = nullptr;
}

void SNavPath::EnsureCapacity(
  const std::size_t requiredCount
)
{
  if (requiredCount > kMaxPathCellCount) {
    ThrowPathCellVectorTooLong();
  }

  const std::size_t currentCapacity = CapacityCount();
  if (currentCapacity >= requiredCount) {
    return;
  }

  const std::size_t currentSize = Count();
  std::size_t newCapacity = std::max(requiredCount, std::max<std::size_t>(4, currentCapacity * 2));
  if (newCapacity > GetPathCellLimit()) {
    newCapacity = requiredCount;
  }

  auto* const storage = AllocatePathCellStorageChecked(static_cast<std::uint32_t>(newCapacity));

  if (start && currentSize > 0) {
    (void)CopyCellsForwardUnchecked(storage, start, finish);
  }

  if (start) {
    ::operator delete(start);
  }

  start = storage;
  finish = storage + currentSize;
  capacity = storage + newCapacity;
}

/**
 * Assigns one source span into this path storage and clears content when the
 * source is empty.
 */
void SNavPath::AssignCopy(
  const SNavPath& src
)
{
  if (this == &src) {
    return;
  }

  const std::size_t count = src.Count();
  if (count == 0) {
    ClearContent();
    return;
  }

  if (count > CapacityCount()) {
    FreeStorage();
    (void)InitializePathStorageExact(*this, static_cast<std::uint32_t>(count));
  }

  finish = std::copy(src.start, src.start + count, start);
}

/**
 * Prepends one cell range at path front, preserving existing ordering while
 * growing capacity when required.
 */
void SNavPath::PrependCells(
  const SOCellPos* const begin,
  const SOCellPos* const end
)
{
  if (!begin || !end || end <= begin) {
    return;
  }

  const std::uint32_t prependCount = static_cast<std::uint32_t>(CountPathCellSpan(end, begin));
  const std::size_t currentCount = Count();
  if (prependCount > (GetPathCellLimitAlias() - currentCount)) {
    ThrowPathCellVectorTooLong();
  }

  const std::size_t requiredCount = currentCount + prependCount;
  const std::size_t currentCapacity = CapacityCount();
  if (currentCapacity >= requiredCount) {
    SOCellPos* const oldFinish = finish;
    if (currentCount >= prependCount) {
      SOCellPos* const tailSource = oldFinish - prependCount;
      finish = std::copy(tailSource, oldFinish, oldFinish);
      (void)MoveCellsBackward(oldFinish, start, tailSource);
      (void)CopyCellsForwardUncheckedStackBridge(start, begin, end);
    } else {
      const std::uint32_t tailCount = static_cast<std::uint32_t>(currentCount);
      finish = std::copy(begin + tailCount, end, oldFinish);
      finish = std::copy(start, oldFinish, finish);
      (void)CopyCellsForwardUncheckedStackBridge(start, begin, begin + tailCount);
    }
    return;
  }

  std::size_t newCapacity = ComputeGrowthCapacity(currentCapacity, requiredCount);
  if (newCapacity > GetPathCellLimit()) {
    ThrowPathCellVectorTooLong();
  }

  SOCellPos* const newStorage = (newCapacity != 0u)
    ? AllocatePathCellStorageChecked(static_cast<std::uint32_t>(newCapacity))
    : static_cast<SOCellPos*>(::operator new(0));

  SOCellPos* write = std::copy(begin, end, newStorage);
  write = std::copy(start, finish, write);

  if (start) {
    ::operator delete(start);
  }

  start = newStorage;
  finish = write;
  capacity = newStorage + newCapacity;
}

void SNavPath::AppendCell(
  const SOCellPos& cell
)
{
  if (!start || finish >= capacity) {
    (void)InsertCellCopiesAt(*this, finish ? finish : start, 1u, cell);
    return;
  }

  *finish = cell;
  ++finish;
}

scfa::RType* IAiNavigator::sType = nullptr;

/**
 * Allocates one `CAiNavigatorLand` instance bound to `unit` and returns it as
 * the `IAiNavigator` interface pointer.
 */
IAiNavigator* moho::AI_CreatePathingNavigator(
  Unit* const unit
)
{
  auto* const navigator = new CAiNavigatorLand(unit);
  return navigator;
}

/**
 * Allocates one `CAiNavigatorAir` instance bound to `unit` and returns it as
 * the `IAiNavigator` interface pointer.
 */
IAiNavigator* moho::AI_CreateAirNavigator(
  Unit* const unit
)
{
  auto* const navigator = new CAiNavigatorAir(unit);
  return navigator;
}

IAiNavigator::~IAiNavigator() = default;

/**
 * Loads IAiNavigator broadcaster listener payload through reflected
 * `Broadcaster<EAiNavigatorEvent>` metadata.
 */
void IAiNavigator::MemberDeserialize(
  scfa::ReadArchive* const archive
)
{
  if (!archive) {
    return;
  }

  const scfa::RRef ownerRef{};
  archive->Read(
    scfa::RTypeOf<Broadcaster<EAiNavigatorEvent>>(), static_cast<Broadcaster<EAiNavigatorEvent>*>(this), ownerRef
  );
}

/**
 * Saves IAiNavigator broadcaster listener payload through reflected
 * `Broadcaster<EAiNavigatorEvent>` metadata.
 */
void IAiNavigator::MemberSerialize(
  scfa::WriteArchive* const archive
) const
{
  if (!archive) {
    return;
  }

  const scfa::RRef ownerRef{};
  archive->Write(
    scfa::RTypeOf<Broadcaster<EAiNavigatorEvent>>(), static_cast<const Broadcaster<EAiNavigatorEvent>*>(this), ownerRef
  );
}

/**
 * Registers the broadcaster reflection lane for `EAiNavigatorEvent` and
 * installs process-exit cleanup.
 */
void moho::register_RBroadcasterRType_EAiNavigatorEvent()
{
  (void)RegisterBroadcasterEAiNavigatorEventType();
}

/**
 * Registers the listener reflection lane for `EAiNavigatorEvent` and installs
 * process-exit cleanup.
 */
void moho::register_RListenerRType_EAiNavigatorEvent()
{
  (void)RegisterListenerEAiNavigatorEventType();
}

namespace
{
  struct IAiNavigatorReflectionBootstrap
  {
    IAiNavigatorReflectionBootstrap()
    {
      (void)moho::register_RBroadcasterRType_EAiNavigatorEvent();
      (void)moho::register_RListenerRType_EAiNavigatorEvent();
    }
  };

  [[maybe_unused]] IAiNavigatorReflectionBootstrap gIAiNavigatorReflectionBootstrap;
} // namespace

// Phase-1 pre-registration: run these descriptor registrations ahead of
// every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
SCFA_PREREGISTER_INIT(
  RegisterBroadcasterEAiNavigatorEventType_2f6ef0,
  RegisterBroadcasterEAiNavigatorEventType
)
SCFA_PREREGISTER_INIT(
  RegisterListenerEAiNavigatorEventType_2f6ef0,
  RegisterListenerEAiNavigatorEventType
)

namespace moho
{
  struct IAiNavigatorSerializer : scfa::SerSaveLoadHelper<IAiNavigator>
  {};
} // namespace moho

namespace
{
  moho::IAiNavigatorSerializer gIAiNavigatorSerializer;
} // namespace
