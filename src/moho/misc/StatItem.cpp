// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "StatItem.h"
#include "moho/lua/CScrLuaInitForm.h"
#include "platform/Interlocked.h"

#include <utility>
#include <atomic>
#include <algorithm>
#include <bit>
#include <cfloat>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <intrin.h>
#include <new>
#include <stdexcept>
#include <string>
#if !SCFA_PLATFORM_ANDROID // bionic has no <sys/timeb.h>, and _ftime64 is the shim's on POSIX
#include <sys/timeb.h>
#endif
#include <typeinfo>
#include <vector>

#include "scfa/core/containers/ArchiveSerialization.h"
#include "scfa/core/containers/String.h"
#include "scfa/core/reflection/SerializationError.h"
#include "scfa/core/streams/FileStream.h"
#include "scfa/core/streams/Stream.h"
#include "scfa/core/utils/Global.h"
#include "scfa/core/utils/Logging.h"
#include "lua/LuaObject.h"
#include "moho/app/WinApp.h"
#include "moho/console/CConCommand.h"
#include "moho/lua/CScrLuaObjectFactory.h"
#include "moho/lua/CScrLuaBinder.h"
#include "platform/Platform.h"

#include "scfa/core/reflection/StaticInitPhase.h"
#include "legacy/thread/Mutex.h"
#include "platform/NanSign.h"
#include "platform/NumberText.h"

namespace
{
  using StatTreeLink = moho::TDatTreeItem<moho::StatItem>::Link;
  using StatTreeNode = moho::TDatTreeItem<moho::StatItem>::Node;

  constexpr const char* kRootStatName = "Root";
  constexpr const char* kBeginLoggingStatsLuaHelpText = "Begin logging stats";
  constexpr const char* kEndLoggingStatsLuaHelpText =
    "EndLoggingStats(bool exit) - End logging stats and optionally exit app";
  char gCTimeStampStringBuffer[32]{};

  moho::EStatTypeTypeInfo gEStatTypeTypeInfo;
  moho::EPulseModeTypeInfo gEPulseModeTypeInfo;

  /**
   * Default-constructs the `scfa::SerHelperBase` base (which self-links this
   * helper onto the process-global pending-helper list) and binds the load/save
   * callback fields; `Init()` is dispatched later, from
   * `scfa::SerHelperBase::InitNewHelpers`.
   *
   * Previously modeled in this file as a hand-rolled
   * `{ void* mVtable; SerHelperBase* mHelperNext, mHelperPrev; ... }` POD that
   * was never actually constructed anywhere in `src` (a plain global of this
   * wrong type, with no real `SerHelperBase` base, never self-registers onto
   * the pending-helper list) -- `EStatType`'s serialize/deserialize callbacks
   * were never installed under any code path. `SerHelperBase`'s own ctor now
   * performs the real self-registration.
   */
  scfa::PrimitiveSerHelper<moho::EStatType, int> gEStatTypePrimitiveSerializer;

  /**
   * Same shape/defect as `gEStatTypePrimitiveSerializer` above, for
   * `EPulseMode`.
   *
   * Same "never actually constructed" defect as `EStatTypePrimitiveSerializer`
   * above.
   */
  scfa::PrimitiveSerHelper<moho::EPulseMode, int> gEPulseModePrimitiveSerializer;
  moho::StatItemTypeInfo gStatItemTypeInfo;
  moho::StatItemSerializer gStatItemSerializer;
  moho::StatsRType<moho::StatItem> gStatsRTypeStatItem;

  template <typename TObject>
  void MaterializeReflectionSingleton(
    TObject& singleton
  )
  {
    (void)singleton;
  }

  /**
   * Builds a typed reflected reference for `StatItem*`.
   */
  [[nodiscard]] scfa::RRef MakeStatItemRef(
    moho::StatItem* object
  )
  {
    return scfa::MakeTypedRef(object, scfa::RTypeOf<moho::StatItem>());
  }

  /**
   * Builds a typed reflected reference for `Stats<StatItem>*`.
   */
  [[nodiscard]] scfa::RRef MakeStatsStatItemRef(
    moho::Stats<moho::StatItem>* object
  )
  {
    return scfa::MakeTypedRef(object, scfa::RTypeOf<moho::Stats<moho::StatItem>>());
  }

  /**
   * Upcasts one reflected reference lane to `StatItem*`.
   */
  [[nodiscard]] moho::StatItem* CastStatItemFromRef(
    const scfa::RRef& source
  )
  {
    const scfa::RRef upcast = scfa::REF_UpcastPtr(source, scfa::RTypeOf<moho::StatItem>());
    return static_cast<moho::StatItem*>(upcast.mObj);
  }

  /**
   * Reads one tracked pointer lane, enforces `Unowned -> Owned` transition, and
   * upcasts to `StatItem`.
   */
  [[nodiscard]] moho::StatItem* ReadOwnedArchiveStatItemPointer(
    scfa::ReadArchive* archive,
    const scfa::RRef& ownerRef
  )
  {
    scfa::TrackedPointerInfo& tracked = scfa::ReadRawPointer(archive, ownerRef);
    if (!tracked.object) {
      return nullptr;
    }

    if (tracked.state != scfa::TrackedPointerState::Unowned) {
      throw scfa::SerializationError("Ownership clash while loading an archive");
    }

    scfa::RRef source{};
    source.mObj = tracked.object;
    source.mType = tracked.type;

    moho::StatItem* const item = CastStatItemFromRef(source);
    if (!item) {
      const char* const expectedName = scfa::RTypeOf<moho::StatItem>()->GetName();
      const char* const actualName = tracked.type ? tracked.type->GetName() : "null";
      const fa::string msg = scfa::STR_Printf(
        "Archive read failure: expected a pointer to some object of type \"%s\", but found an object of type \"%s\" "
        "instead",
        expectedName ? expectedName : "StatItem",
        actualName ? actualName : "null"
      );
      throw scfa::SerializationError(msg.c_str());
    }

    tracked.state = scfa::TrackedPointerState::Owned;
    return item;
  }

  void DeserializeStatsStatItem(
    scfa::ReadArchive* archive,
    void* objectPtr,
    int,
    scfa::RRef* /*ownerRef*/
  )
  {
    auto* const stats = static_cast<moho::Stats<moho::StatItem>*>(objectPtr);
    SCFA_ASSERT(stats != nullptr);

    fa::mutex::scoped_lock lock(stats->mLock);
    const scfa::RRef owner{};
    moho::StatItem* loadedRoot = nullptr;
    archive->ReadPointerOwned(&loadedRoot, &owner);

    stats->mItem.reset(loadedRoot);
  }

  void SerializeStatsStatItem(
    scfa::WriteArchive* archive,
    void* objectPtr,
    int,
    scfa::RRef* ownerRef
  )
  {
    auto* const stats = static_cast<moho::Stats<moho::StatItem>*>(objectPtr);
    SCFA_ASSERT(stats != nullptr);

    fa::mutex::scoped_lock lock(stats->mLock);
    const scfa::RRef rootRef = MakeStatItemRef(stats->mItem.get());
    const scfa::RRef owner = ownerRef ? *ownerRef : scfa::RRef{};
    scfa::WriteRawPointer(archive, rootRef, scfa::TrackedPointerState::Owned, owner);
  }

  /**
   * The `Stats<StatItem>` load-construct hook: heap-allocates the container, runs its constructor, and publishes it to
   * the archive as an unowned construct result, leaving the member payload to the loader.
   */
  void ConstructStatsStatItem(
    scfa::ReadArchive* const,
    const int,
    scfa::RRef* const,
    scfa::SerConstructResult* const result
  )
  {
    if (!result) {
      return;
    }

    auto* const stats = new moho::Stats<moho::StatItem>();
    result->SetUnowned(MakeStatsStatItemRef(stats), 0u);
  }

  void DeleteStatsStatItem(
    void* object
  )
  {
    SCFA_NONVIRTUAL_DESTROY(delete static_cast<moho::Stats<moho::StatItem>*>(object));
  }

  [[nodiscard]] scfa::RRef CreateStatItemRefOwned()
  {
    auto* const item = new moho::StatItem(kRootStatName);
    return MakeStatItemRef(item);
  }

  void DeleteStatItemOwned(
    void* object
  )
  {
    delete static_cast<moho::StatItem*>(object);
  }

  [[nodiscard]] scfa::RRef ConstructStatItemRefInPlace(
    void* objectStorage
  )
  {
    auto* const item = static_cast<moho::StatItem*>(objectStorage);
    if (item) {
      new (item) moho::StatItem(kRootStatName);
    }
    return MakeStatItemRef(item);
  }

  void DestroyStatItemInPlace(
    void* object
  )
  {
    auto* const item = static_cast<moho::StatItem*>(object);
    if (item) {
      item->~StatItem();
    }
  }

  /**
   * Assigns `newRef` + `ctorRef` callback lanes for `StatItem` reflected type.
   */
  void AssignStatItemTypeCreateCallbacks(
    scfa::RType* type
  ) noexcept
  {
    if (!type) {
      return;
    }

    type->newRefFunc_ = &CreateStatItemRefOwned;
    type->ctorRefFunc_ = &ConstructStatItemRefInPlace;
  }

  /**
   * Assigns `delete` + `dtr` callback lanes for `StatItem` reflected type.
   */
  void AssignStatItemTypeDestroyCallbacks(
    scfa::RType* type
  ) noexcept
  {
    if (!type) {
      return;
    }

    type->deleteFunc_ = &DeleteStatItemOwned;
    type->dtrFunc_ = &DestroyStatItemInPlace;
  }

  /**
   * Patches all `StatItem` lifecycle callback lanes in one reflected type view.
   */
  void AssignStatItemTypeLifecycleCallbacks(
    scfa::RType* type
  ) noexcept
  {
    if (!type) {
      return;
    }

    AssignStatItemTypeCreateCallbacks(type);
    AssignStatItemTypeDestroyCallbacks(type);
  }

  [[nodiscard]] StatTreeNode* AsSelfNode(
    moho::StatItem* item
  ) noexcept
  {
    return &item->mSiblings;
  }

  [[nodiscard]] StatTreeLink* AsChildHead(
    moho::StatItem* item
  ) noexcept
  {
    return &item->mChildren;
  }

  /**
   * Walks one stat-path token vector through direct-child chains and optionally
   * creates missing child nodes segment-by-segment.
   */
  [[nodiscard]] moho::StatItem* WalkStatPath(
    moho::StatItem* root,
    const fa::vector<fa::string>& tokens,
    const bool allowCreate,
    bool* const didCreate
  )
  {
    if (didCreate != nullptr) {
      *didCreate = false;
    }
    if (root == nullptr) {
      return nullptr;
    }

    const std::size_t tokenCount = tokens.size();
    if (tokenCount == 0u) {
      return root;
    }

    moho::StatItem* current = root;
    std::size_t index = 0u;
    for (; index < tokenCount; ++index) {
      moho::StatItem* const found = current->FindDirectChildByName(tokens[index]);
      if (found == nullptr) {
        break;
      }
      current = found;
    }

    if (index == tokenCount) {
      return current;
    }
    if (!allowCreate) {
      return nullptr;
    }

    if (didCreate != nullptr) {
      *didCreate = true;
    }

    moho::StatItem* parent = current;
    moho::StatItem* lastCreated = nullptr;
    for (; index < tokenCount; ++index) {
      moho::StatItem* const child = new moho::StatItem(tokens[index].c_str());
      parent->AttachChild(child);
      parent = child;
      lastCreated = child;
    }
    return lastCreated;
  }

  [[nodiscard]] std::int32_t ReadAtomicI32(
    volatile std::int32_t* value
  )
  {
    return platform::AtomicLoad(value);
  }

  [[nodiscard]] std::int32_t AtomicExchangeI32(
    volatile std::int32_t* value,
    const std::int32_t wanted
  )
  {
    return platform::AtomicExchange(value, wanted);
  }

  [[nodiscard]] std::int32_t AtomicStoreSlotFromPtr(
    volatile std::int32_t* const slot,
    const std::int32_t* const wanted
  )
  {
    return platform::AtomicExchange(slot, wanted ? *wanted : 0);
  }

  [[nodiscard]] std::int32_t StorePrimaryValueBits_IntPath(
    moho::StatItem* const item,
    const std::int32_t* wanted
  )
  {
    return AtomicStoreSlotFromPtr(&item->mPrimaryValueBits, wanted);
  }

  [[nodiscard]] std::int32_t StorePrimaryValueBits_FloatPath(
    moho::StatItem* const item,
    const std::int32_t* wanted
  )
  {
    return AtomicStoreSlotFromPtr(&item->mPrimaryValueBits, wanted);
  }

  [[nodiscard]] std::int32_t SyncRealtimeValueBitsFromPrimary(
    moho::StatItem* const item
  )
  {
    for (;;) {
      const std::int32_t observedRealtime = platform::AtomicLoad(&item->mRealtimeValueBits);
      const std::int32_t observedPrimary = platform::AtomicLoad(&item->mPrimaryValueBits);
      const std::int32_t exchanged =
        platform::AtomicCompareExchange(&item->mRealtimeValueBits, observedPrimary, observedRealtime);
      if (exchanged == observedRealtime) {
        return exchanged;
      }
    }
  }

  [[nodiscard]] std::int32_t ReadNumericSlot(
    moho::StatItem* item,
    const bool useRealtimeValue
  )
  {
    volatile std::int32_t* const slot = useRealtimeValue ? &item->mRealtimeValueBits : &item->mPrimaryValueBits;
    return ReadAtomicI32(slot);
  }

  [[nodiscard]] float AsFloatBits(
    const std::int32_t value
  )
  {
    return std::bit_cast<float>(value);
  }

  void EnsureStatSampleCapacity(
    moho::StatSampleBuffer& sampleBuffer,
    const std::size_t requiredCount
  )
  {
    const std::size_t currentCount =
      sampleBuffer.begin ? static_cast<std::size_t>(sampleBuffer.end - sampleBuffer.begin) : 0u;
    const std::size_t currentCapacity =
      sampleBuffer.begin ? static_cast<std::size_t>(sampleBuffer.capacityEnd - sampleBuffer.begin) : 0u;
    if (currentCapacity >= requiredCount) {
      return;
    }

    std::size_t targetCapacity = (currentCapacity == 0u) ? 1u : (currentCapacity + (currentCapacity >> 1));
    if (targetCapacity < requiredCount) {
      targetCapacity = requiredCount;
    }

    auto* const newStorage =
      static_cast<moho::StatSamplePoint*>(operator new(targetCapacity * sizeof(moho::StatSamplePoint)));
    if (currentCount != 0u && sampleBuffer.begin != nullptr) {
      // Raw array move is required: StatSamplePoint is trivially relocatable and this is the
      // buffer's own capacity-growth path (no per-element source operation exists).
      std::memcpy(newStorage, sampleBuffer.begin, currentCount * sizeof(moho::StatSamplePoint));
    }

    operator delete(sampleBuffer.begin);
    sampleBuffer.begin = newStorage;
    sampleBuffer.end = newStorage + currentCount;
    sampleBuffer.capacityEnd = newStorage + targetCapacity;
  }

  /**
   * Appends one `(frameIndex, value)` sample into the stat item's logging
   * sample history range, growing capacity when needed.
   */
  void AppendStatSample(
    moho::StatItem* item,
    const std::int32_t frameIndex,
    const float value
  )
  {
    if (!item) {
      return;
    }

    moho::StatSampleBuffer& sampleBuffer = item->mSampleHistory;
    const std::size_t sampleCount =
      sampleBuffer.begin ? static_cast<std::size_t>(sampleBuffer.end - sampleBuffer.begin) : 0u;

    EnsureStatSampleCapacity(sampleBuffer, sampleCount + 1u);
    moho::StatSamplePoint* const dst = sampleBuffer.end;
    dst->frameIndex = frameIndex;
    dst->value = value;
    sampleBuffer.end = dst + 1;
  }

  /**
   * Recursively traverses the stat tree and appends one sample for each
   * non-string, non-zero numeric stat item.
   */
  void CaptureNonZeroSamplesRecursive(
    moho::StatItem* item,
    const std::int32_t frameIndex
  )
  {
    if (!item) {
      return;
    }

    const moho::EStatType type = item->mType;
    if (type != moho::EStatType::kNone && type != moho::EStatType::kString) {
      const bool useRealtimeValue = (item->mUseRealtimeSlot == std::to_underlying(moho::EPulseMode::kTick));
      const float sampleValue = item->GetFloat(useRealtimeValue);
      if (sampleValue != 0.0f) {
        AppendStatSample(item, frameIndex, sampleValue);
      }
    }

    for (StatTreeLink* node = AsChildHead(item)->mNext; node != nullptr && node != AsChildHead(item);
         node = node->mNext) {
      moho::StatItem* const child = moho::StatItem::OwnerOf(node);
      if (!child) {
        break;
      }
      CaptureNonZeroSamplesRecursive(child, frameIndex);
    }
  }

  /**
   * Commits one logging batch by rebasing every item's sample-end lane to the
   * sample-begin lane across the full stat tree.
   */
  void CommitStatSampleRangesRecursive(
    moho::StatItem* item
  )
  {
    if (!item) {
      return;
    }

    item->mSampleHistory.Clear();
    for (StatTreeLink* node = AsChildHead(item)->mNext; node != nullptr && node != AsChildHead(item);
         node = node->mNext) {
      moho::StatItem* const child = moho::StatItem::OwnerOf(node);
      if (!child) {
        break;
      }
      CommitStatSampleRangesRecursive(child);
    }
  }

  /**
   * Computes `(avg, max, min, count)` over one stat item's captured sample
   * history lane.
   */
  bool TryComputeStatSampleAggregate(
    const moho::StatItem* item,
    float* outAverage,
    float* outMaximum,
    float* outMinimum,
    int* outCount
  )
  {
    if (!outAverage || !outMaximum || !outMinimum || !outCount || !item) {
      return false;
    }

    const moho::StatSamplePoint* const begin = item->mSampleHistory.begin;
    const moho::StatSamplePoint* const end = item->mSampleHistory.end;

    float sum = 0.0f;
    *outMinimum = FLT_MAX;
    *outMaximum = -FLT_MAX;
    *outAverage = 0.0f;

    for (const moho::StatSamplePoint* it = begin; it != end; ++it) {
      const float sampleValue = it->value;
      if (*outMinimum > sampleValue) {
        *outMinimum = sampleValue;
      }
      if (sampleValue > *outMaximum) {
        *outMaximum = sampleValue;
      }
      sum += sampleValue;
    }

    const int count = begin ? static_cast<int>(end - begin) : 0;
    *outCount = count;
    if (count <= 0) {
      return false;
    }

    *outAverage = sum / static_cast<float>(count);
    return true;
  }

  /**
   * Emits one depth-tagged stat report line per node with captured samples and
   * tracks maximum name width per depth for later formatting passes.
   */
  bool BuildStatReportRecursive(
    moho::StatItem* item,
    std::string& report,
    const unsigned int depth,
    std::vector<int>& depthNameWidths
  )
  {
    if (!item) {
      return false;
    }

    float average = 0.0f;
    float maximum = -FLT_MAX;
    float minimum = FLT_MAX;
    int sampleCount = 0;

    const bool hasSamples = TryComputeStatSampleAggregate(item, &average, &maximum, &minimum, &sampleCount);
    const std::size_t insertionOffset = report.size();

    bool wroteAnyLine = hasSamples;
    if (hasSamples) {
      if (depth == 1u) {
        report.append("\r\n");
      }
      report.append(
        scfa::STR_Printf(
          "*COLDEPTH%d*%s $$: calls[%6d] min[%9.2f] max[%9.2f] avg[%10.3f]\r\n",
          depth,
          item->mName.c_str(),
          sampleCount,
          minimum,
          maximum,
          average
        )
          .to_std()
      );
    }

    bool childWroteLine = false;
    for (StatTreeLink* node = AsChildHead(item)->mNext; node != nullptr && node != AsChildHead(item);
         node = node->mNext) {
      moho::StatItem* const child = moho::StatItem::OwnerOf(node);
      if (!child) {
        break;
      }
      if (BuildStatReportRecursive(child, report, depth + 1u, depthNameWidths)) {
        childWroteLine = true;
      }
    }

    if (!hasSamples) {
      if (!childWroteLine || depth == 0u) {
        return false;
      }

      report.insert(insertionOffset, scfa::STR_Printf("*COLDEPTH%d*%s\r\n", depth, item->mName.c_str()).to_std());
      wroteAnyLine = true;
      if (depth == 1u) {
        report.insert(insertionOffset, "\r\n");
      }
    }

    if (depthNameWidths.size() <= depth) {
      depthNameWidths.resize(depth + 1u, 0);
    }

    const int nameWidth = static_cast<int>(item->mName.size());
    if (depthNameWidths[depth] < nameWidth) {
      depthNameWidths[depth] = nameWidth;
    }

    return wroteAnyLine;
  }

  /**
   * Replaces `*COLDEPTHN*` tags with depth indentation and aligns `$$` marker
   * lanes using dot fill to produce fixed-width stat report columns.
   */
  void ApplyDepthPlaceholderFormatting(
    std::string& report,
    const std::vector<int>& depthNameWidths
  )
  {
    int totalNameWidth = 1;
    for (const int width : depthNameWidths) {
      totalNameWidth += width;
    }

    int indent = 0;
    for (std::size_t depth = 0; depth < depthNameWidths.size(); ++depth) {
      const std::string placeholder = scfa::STR_Printf("*COLDEPTH%d*", static_cast<int>(depth)).to_std();

      std::size_t searchPos = 0u;
      for (;;) {
        const std::size_t placeholderPos = report.find(placeholder, searchPos);
        if (placeholderPos == std::string::npos) {
          break;
        }

        report.erase(placeholderPos, placeholder.size());
        report.insert(placeholderPos, static_cast<std::size_t>(indent), ' ');

        const std::size_t newlinePos = report.find('\n', placeholderPos);
        const std::size_t alignPos = report.find("$$", placeholderPos);
        if (alignPos < newlinePos) {
          report.erase(alignPos, 2u);

          const std::size_t dotCount = placeholderPos + static_cast<std::size_t>(totalNameWidth) - alignPos;
          report.insert(alignPos, dotCount, '.');
        }

        searchPos = placeholderPos;
      }

      indent += depthNameWidths[depth];
    }
  }
} // namespace

namespace moho
{
  scfa::RType* StatItem::sType = nullptr;
  scfa::RType* Stats<StatItem>::sType = nullptr;
  static StatItem* sPrintStatsBoogers = nullptr;
  static StatItem* sPrintStatsBoogersFarts = nullptr;
  static StatItem* sPrintStatsInsert = nullptr;
  static StatItem* sPrintStatsDoubleFarts = nullptr;
  static StatItem* sPrintStatsBoogersSquirtInit = nullptr;
  static StatItem* sPrintStatsAnother = nullptr;
  static StatItem* sPrintStatsDeepStuff = nullptr;
  static StatItem* sPrintStatsBoogersSquirt = nullptr;
  static StatItem* sPrintStatsDouble = nullptr;

  /**
   * Captures one wall-clock timestamp via CRT `time64`/`ftime64` lanes and
   * stores second + millisecond components.
   */
  CTimeStamp::CTimeStamp() noexcept
  {
    time = static_cast<std::int64_t>(_time64(nullptr));

    __timeb64 currentTime{};
    _ftime64(&currentTime);
    millis = static_cast<std::uint16_t>(currentTime.millitm);
    ftime = static_cast<std::int64_t>(currentTime.time);
  }

  /**
   * Converts this timestamp into one local-calendar field bundle for
   * YYYY-MM-DD.HH-MM style formatting and weekday/yearday metadata.
   */
  bool CTimeStamp::GetInfo(
    SInfo& outInfo,
    const bool useFineTime
  ) const noexcept
  {
    const __time64_t* const selectedTime =
      useFineTime ? static_cast<const __time64_t*>(&ftime) : static_cast<const __time64_t*>(&time);
    /**
     * `_localtime64(selectedTime)` below compiles to these two out-of-line
     * MSVC8 CRT bodies.
     */
    const std::tm* const localTime = _localtime64(selectedTime);
    if (localTime == nullptr) {
      return false;
    }

    outInfo.year = static_cast<std::uint16_t>(localTime->tm_year + 1900);
    outInfo.month = static_cast<std::uint8_t>(localTime->tm_mon + 1);
    outInfo.day = static_cast<std::uint8_t>(localTime->tm_mday);
    outInfo.hour = static_cast<std::uint8_t>(localTime->tm_hour);
    outInfo.minute = static_cast<std::uint8_t>(localTime->tm_min);
    outInfo.second = static_cast<std::uint8_t>(localTime->tm_sec);
    outInfo.weekDay = static_cast<std::uint8_t>(localTime->tm_wday);
    outInfo.yearDay = static_cast<std::uint16_t>(localTime->tm_yday);
    return true;
  }

  /**
   * Formats this timestamp with CRT `ctime64`, copies into one process-global
   * text buffer, strips trailing newline, and returns buffer pointer.
   */
  const char* CTimeStamp::GetString() const noexcept
  {
    const char* const source = _ctime64(static_cast<const __time64_t*>(&time));
    if (source == nullptr) {
      return nullptr;
    }

    std::strcpy(gCTimeStampStringBuffer, source);
    if (char* const newline = std::strchr(gCTimeStampStringBuffer, '\n'); newline != nullptr) {
      *newline = '\0';
    }
    return gCTimeStampStringBuffer;
  }

  void StatSampleBuffer::Reset() noexcept
  {
    if (begin) {
      operator delete(begin);
      begin = nullptr;
    }
    end = nullptr;
    capacityEnd = nullptr;
  }

  void StatSampleBuffer::Clear() noexcept
  {
    end = begin;
  }

  std::size_t StatSampleBuffer::Size() const noexcept
  {
    return begin ? static_cast<std::size_t>(end - begin) : 0u;
  }

  StatSampleBuffer::~StatSampleBuffer() noexcept
  {
    Reset();
  }

  void StatItem::ResetTreeLinks()
  {
    StatTreeNode* const selfNode = AsSelfNode(this);
    selfNode->mPrev = selfNode;
    selfNode->mNext = selfNode;
    selfNode->mParent = nullptr;
    selfNode->mOwner = this;

    StatTreeLink* const childHead = AsChildHead(this);
    childHead->mPrev = childHead;
    childHead->mNext = childHead;
    mChildOwner = this;
    mTreeMeta = 0;
  }

  void StatItem::DetachSelfNode()
  {
    StatTreeNode* const selfNode = AsSelfNode(this);
    if (selfNode->mNext != nullptr && selfNode->mPrev != nullptr) {
      selfNode->mNext->mPrev = selfNode->mPrev;
      selfNode->mPrev->mNext = selfNode->mNext;
    }
    selfNode->mPrev = selfNode;
    selfNode->mNext = selfNode;
    selfNode->mParent = nullptr;
  }

  void StatItem::AttachChild(
    StatItem* const child
  )
  {
    if (child == nullptr) {
      return;
    }

    child->DetachSelfNode();

    StatTreeNode* const childNode = AsSelfNode(child);
    childNode->mParent = this;

    StatTreeLink* const parentHead = AsChildHead(this);
    childNode->mPrev = parentHead->mPrev;
    childNode->mNext = parentHead;
    parentHead->mPrev = childNode;
    childNode->mPrev->mNext = childNode;
  }

  StatItem* StatItem::FindDirectChildByName(
    const fa::string& token
  )
  {
    for (StatTreeLink* node = AsChildHead(this)->mNext; node != nullptr && node != AsChildHead(this);
         node = node->mNext) {
      StatItem* const child = moho::StatItem::OwnerOf(node);
      if (child == nullptr) {
        break;
      }
      if (child->mName == token) {
        return child;
      }
    }
    return nullptr;
  }

  void StatItem::VisitChildren(
    void (*const visit)(StatItem* child, void* context),
    void* const context
  )
  {
    for (StatTreeLink* node = AsChildHead(this)->mNext; node != nullptr && node != AsChildHead(this);
         node = node->mNext) {
      StatItem* const child = moho::StatItem::OwnerOf(node);
      if (child == nullptr) {
        break;
      }
      visit(child, context);
    }
  }

  Stats<StatItem>::Stats()
    : mItem(new StatItem(kRootStatName))
  {}

  Stats<StatItem>::~Stats() = default;

  void Stats<StatItem>::Delete(
    const char* statPath
  )
  {
    fa::mutex::scoped_lock lock(mLock);
    StatItem* const item = GetItem(statPath, false);
    if (item == mItem.get()) {
      throw std::runtime_error("Do not be doing that, boss.");
    }
    if (item) {
      delete item;
    }
  }

  StatItem* Stats<StatItem>::GetItem(
    const scfa::StrArg statPath,
    const bool allowCreate
  )
  {
    fa::mutex::scoped_lock lock(mLock);

    fa::vector<fa::string> tokens;
    scfa::STR_GetTokens(statPath, "_", tokens);

    bool didCreate = false;
    StatItem* const item = WalkStatPath(mItem.get(), tokens, allowCreate, &didCreate);
    if (didCreate && item != nullptr) {
      item->SynchronizeAsInt();
    }
    return item;
  }

  StatItem* Stats<StatItem>::GetFloatItem(
    const scfa::StrArg statPath
  )
  {
    fa::mutex::scoped_lock lock(mLock);

    fa::vector<fa::string> tokens;
    scfa::STR_GetTokens(statPath, "_", tokens);

    bool didCreate = false;
    StatItem* const item = WalkStatPath(mItem.get(), tokens, true, &didCreate);
    if (didCreate && item != nullptr) {
      item->SynchronizeAsFloat();
    }
    return item;
  }

  StatItem* Stats<StatItem>::GetStringItem(
    const scfa::StrArg statPath
  )
  {
    fa::mutex::scoped_lock lock(mLock);

    fa::vector<fa::string> tokens;
    scfa::STR_GetTokens(statPath, "_", tokens);

    bool didCreate = false;
    StatItem* const item = WalkStatPath(mItem.get(), tokens, true, &didCreate);
    if (didCreate && item != nullptr) {
      fa::mutex::scoped_lock itemLock(item->mLock);
      item->mType = EStatType::kString;
    }
    return item;
  }

  StatItem* Stats<StatItem>::GetIntItem(
    const scfa::StrArg statPath
  )
  {
    return GetItem(statPath, true);
  }

  EngineStats::EngineStats()
    : Stats<StatItem>()
    , mLogFileName("stats.log")
    , mResolvedLogFilePath()
    , mLogFrameCount(0)
    , mIsLogging(0)
  {}

  EngineStats::~EngineStats() = default;

  StatItem* EngineStats::GetItem3(
    const scfa::StrArg statPath
  )
  {
    return GetFloatItem(statPath);
  }

  StatItem* EngineStats::GetItem_0(
    const scfa::StrArg statPath
  )
  {
    return GetStringItem(statPath);
  }

  StatItem* EngineStats::FindItem(
    const char* const statPath
  )
  {
    return GetFloatItem(statPath ? statPath : "");
  }

  StatItem* EngineStats::GetItem2(
    const scfa::StrArg statPath
  )
  {
    return GetIntItem(statPath);
  }

  EngineStats* GetEngineStats()
  {
    if (!sEngineStats) {
      sEngineStats.reset(new EngineStats());
    }
    return sEngineStats.get();
  }

  /**
   * Builds a local-time filename prefix as `YYYY-MM-DD.HH-MM`.
   */
  fa::string LOG_GenerateFilenamePrefix()
  {
    CTimeStamp timestamp{};
    timestamp.time = static_cast<std::int64_t>(_time64(nullptr));

    __timeb64 coarseTime{};
    _ftime64(&coarseTime);
    timestamp.millis = static_cast<std::uint16_t>(coarseTime.millitm);
    timestamp.ftime = static_cast<std::int64_t>(coarseTime.time);

    CTimeStamp::SInfo timeInfo{};
    (void)timestamp.GetInfo(timeInfo, false);
    return scfa::STR_Printf(
      "%4d-%02d-%02d.%02d-%02d", timeInfo.year, timeInfo.month, timeInfo.day, timeInfo.hour, timeInfo.minute
    );
  }

  /**
   * Resolves the final log file path, writes SupComMark summary + per-stat
   * report, clears captured sample history, and returns composite score.
   */
  float EngineStats::EndLogging()
  {
    if (mIsLogging == 0 || mLogFileName.empty()) {
      mIsLogging = 0;
      return 0.0f;
    }

    const fa::string prefix = LOG_GenerateFilenamePrefix();
    mResolvedLogFilePath = prefix + "-" + mLogFileName;

    scfa::FileStream logFile(mResolvedLogFilePath.c_str(), scfa::Stream::ModeSend, 0u, 0x1000);
    scfa::TextWriter writer(&logFile, 2);
    writer.WriteCString("Stats Log Report \n\n");
    writer.Printf("Recorded frames        : %d\n", mLogFrameCount);

    const CTimeStamp timestamp{};
    const char* const timestampText = timestamp.GetString();
    writer.Printf("Timestamp              : %s\n\n", timestampText != nullptr ? timestampText : "");

    StatItem* const simSyncItem = GetEngineStats()->GetItem("Sim_Sync", false);
    StatItem* const simDispatchItem = GetEngineStats()->GetItem("Sim_Dispatch", false);
    StatItem* const frameTimeItem = GetEngineStats()->GetItem("Frame_Time", false);
    (void)GetEngineStats()->GetItem("Frame_FPS", false);

    float average = 0.0f;
    float maximum = 0.0f;
    float minimum = 0.0f;
    int sampleCount = 0;

    float simSampleAverage = 0.0f;
    float renderSampleAverage = 0.0f;
    if (simSyncItem && TryComputeStatSampleAggregate(simSyncItem, &average, &maximum, &minimum, &sampleCount)) {
      simSampleAverage = average;
    }
    if (simDispatchItem && TryComputeStatSampleAggregate(simDispatchItem, &average, &maximum, &minimum, &sampleCount)) {
      simSampleAverage += average;
    }
    if (frameTimeItem && TryComputeStatSampleAggregate(frameTimeItem, &average, &maximum, &minimum, &sampleCount)) {
      renderSampleAverage = average;
    }

    const float simScore = 10000.0f - (simSampleAverage * 50.0f);
    const float renderScore = 10000.0f - (renderSampleAverage * 75.757576f);
    const float compositeScore = simScore + renderScore;

    writer.Printf("SupComMark (sim)       : %7.0f\n", simScore);
    writer.Printf("SupComMark (render)    : %7.0f\n", renderScore);
    writer.Printf("SupComMark (composite) : %7.0f\n", compositeScore);
    writer.Printf("(Hint: SupComMark scores stand for overall system performance.  Higher is better.)\n\n");

    StatItem* const rootItem = GetEngineStats()->mItem.get();
    std::string reportBody;
    std::vector<int> depthNameWidths;
    BuildStatReportRecursive(rootItem, reportBody, 0u, depthNameWidths);
    ApplyDepthPlaceholderFormatting(reportBody, depthNameWidths);

    writer.WriteString(fa::string(reportBody.c_str()));

    if (rootItem) {
      CommitStatSampleRangesRecursive(rootItem);
    }

    mIsLogging = 0;
    return compositeScore;
  }

  /**
   * Builds one Lua table node for the requested stat item and recursively
   * emits children into `Children`.
   */
  void STAT_GetLuaTable(
    LuaPlus::LuaState* const state,
    StatItem* const item,
    LuaPlus::LuaObject& outObject
  )
  {
    SCFA_ASSERT(state != nullptr);
    SCFA_ASSERT(item != nullptr);
    if (state == nullptr || item == nullptr) {
      return;
    }

    fa::mutex::scoped_lock lock(item->mLock);

    outObject.AssignNewTable(state, 0, 0);
    item->ToLua(state, &outObject);

    StatTreeLink* const childHead = AsChildHead(item);
    if (childHead == nullptr || childHead->mNext == childHead) {
      return;
    }

    LuaPlus::LuaObject children(state);
    children.AssignNewTable(state, 0, 0);

    for (StatTreeLink* node = childHead->mNext; node != nullptr && node != childHead;) {
      StatTreeLink* const next = node->mNext;
      StatItem* const child = moho::StatItem::OwnerOf(node);
      if (child == nullptr) {
        break;
      }

      LuaPlus::LuaObject childObject(state);
      STAT_GetLuaTable(state, child, childObject);
      // `children.Insert(childObject)` -- the Lua `table.insert(t, v)` append,
      // which also records the length via `luaL_setn`.
      children.Insert(childObject);

      node = next;
    }

    outObject.SetObject("Children", children);
  }

  void CON_ClearStats(
    const fa::vector<fa::string>& args
  )
  {

    const fa::string* targetPath = nullptr;
    if (args.size() >= 2u) {
      targetPath = ConCommandArg(args, 1u);
    }

    const char* const statPath = targetPath ? targetPath->c_str() : "";
    GetEngineStats()->Delete(statPath);
  }

  void CON_BeginLoggingStats(
    const fa::vector<fa::string>& args
  )
  {
    EngineStats* const engineStats = GetEngineStats();

    const fa::string* requestedPath = nullptr;
    if (args.size() >= 2u) {
      requestedPath = ConCommandArg(args, 1u);
    } else {
      requestedPath = &engineStats->mLogFileName;
    }

    if (requestedPath && !requestedPath->empty()) {
      engineStats->mLogFileName.assign(*requestedPath, 0, fa::string::npos);
    }

    engineStats->mLogFrameCount = 0;
    engineStats->mIsLogging = 1;
  }

  /**
   * Walks one stats subtree and logs `name: value` lines with depth-based
   * indentation.
   */
  static void DumpStatsTreeRecursive(
    StatItem* const root,
    const int depth
  )
  {
    if (!root) {
      return;
    }

    for (StatTreeLink* node = AsChildHead(root)->mNext; node != nullptr && node != AsChildHead(root);
         node = node->mNext) {
      StatItem* const child = moho::StatItem::OwnerOf(node);
      if (!child) {
        break;
      }

      fa::string valueText;
      child->GetString(false, &valueText);

      fa::string indent;
      indent.assign(static_cast<std::size_t>(depth * 4), ' ');

      const fa::string line = indent + child->mName + ": " + valueText;
      scfa::Logf("%s", line.c_str());

      DumpStatsTreeRecursive(child, depth + 1);
    }
  }

  /**
   * Atomically stores one 32-bit payload into the cached `Double` stat item
   * primary numeric slot and returns the previous lane value.
   */
  static std::int32_t StorePrintStatsDoubleSlotBits(
    const std::int32_t* const valueBits
  )
  {
    if (!sPrintStatsDouble) {
      return 0;
    }
    return AtomicStoreSlotFromPtr(&sPrintStatsDouble->mPrimaryValueBits, valueBits);
  }

  /**
   * Populates one debug stats subtree with representative values and emits a
   * recursive text dump to the log sink.
   */
  void CON_PrintStats(
    const fa::vector<fa::string>& /*args*/
  )
  {
    if (!sPrintStatsBoogers) {
      sPrintStatsBoogers = GetEngineStats()->GetItem("Boogers", true);
      if (sPrintStatsBoogers) {
        (void)sPrintStatsBoogers->Release(0);
      }
    }
    if (sPrintStatsBoogers) {
      const std::int32_t bits = 1;
      (void)StorePrimaryValueBits_IntPath(sPrintStatsBoogers, &bits);
    }

    if (!sPrintStatsBoogersFarts) {
      sPrintStatsBoogersFarts = GetEngineStats()->GetItem3("Boogers_Farts");
      if (sPrintStatsBoogersFarts) {
        (void)sPrintStatsBoogersFarts->Release(0);
      }
    }
    if (sPrintStatsBoogersFarts) {
      const std::int32_t bits = std::bit_cast<std::int32_t>(1.0f);
      (void)StorePrimaryValueBits_FloatPath(sPrintStatsBoogersFarts, &bits);
    }

    if (!sPrintStatsInsert) {
      sPrintStatsInsert = GetEngineStats()->GetItem("Insert", true);
      if (sPrintStatsInsert) {
        (void)sPrintStatsInsert->Release(0);
      }
    }
    if (sPrintStatsInsert) {
      const std::int32_t bits = 54;
      (void)StorePrimaryValueBits_IntPath(sPrintStatsInsert, &bits);
    }

    if (!sPrintStatsDoubleFarts) {
      sPrintStatsDoubleFarts = GetEngineStats()->GetItem_0("Boogers_Farts_DoubleFarts");
      if (sPrintStatsDoubleFarts) {
        (void)sPrintStatsDoubleFarts->Release(0);
      }
    }
    if (sPrintStatsDoubleFarts) {
      const fa::string value("Boogers!");
      sPrintStatsDoubleFarts->SetValue(value);
    }

    if (!sPrintStatsBoogersSquirtInit) {
      sPrintStatsBoogersSquirtInit = GetEngineStats()->GetItem("Boogers_Squirt", true);
      if (sPrintStatsBoogersSquirtInit) {
        (void)sPrintStatsBoogersSquirtInit->Release(0);
      }
    }
    if (sPrintStatsBoogersSquirtInit) {
      const std::int32_t bits = 27;
      (void)StorePrimaryValueBits_IntPath(sPrintStatsBoogersSquirtInit, &bits);
    }

    if (!sPrintStatsAnother) {
      sPrintStatsAnother = GetEngineStats()->GetItem3("Another");
      if (sPrintStatsAnother) {
        (void)sPrintStatsAnother->Release(0);
      }
    }
    if (sPrintStatsAnother) {
      const std::int32_t bits = std::bit_cast<std::int32_t>(15.0f);
      (void)StorePrimaryValueBits_FloatPath(sPrintStatsAnother, &bits);
    }

    if (!sPrintStatsDeepStuff) {
      sPrintStatsDeepStuff = GetEngineStats()->GetItem_0("Really_Deeep_Stuff_And_Stuff");
      if (sPrintStatsDeepStuff) {
        (void)sPrintStatsDeepStuff->Release(0);
      }
    }
    if (sPrintStatsDeepStuff) {
      const fa::string value("woohoo!");
      sPrintStatsDeepStuff->SetValue(value);
    }

    if (!sPrintStatsBoogersSquirt) {
      sPrintStatsBoogersSquirt = GetEngineStats()->GetItem("Boogers_Squirt", true);
      if (sPrintStatsBoogersSquirt) {
        (void)sPrintStatsBoogersSquirt->Release(0);
      }
    }
    if (sPrintStatsBoogersSquirt) {
      (void)sPrintStatsBoogersSquirt->AddPrimaryBits(1);
    }

    if (!sPrintStatsDouble) {
      sPrintStatsDouble = GetEngineStats()->FindItem("Double");
      if (sPrintStatsDouble) {
        (void)sPrintStatsDouble->Release(0);
      }
    }
    {
      const std::int32_t bits = std::bit_cast<std::int32_t>(15.0f);
      (void)StorePrintStatsDoubleSlotBits(&bits);
    }

    EngineStats* const engineStats = GetEngineStats();
    DumpStatsTreeRecursive(engineStats ? engineStats->mItem.get() : nullptr, 0);
  }

  void CON_EndLoggingStats(
    const fa::vector<fa::string>& /*args*/
  )
  {
    (void)GetEngineStats()->EndLogging();
  }

  /**
   * Captures one logging frame worth of non-zero stat samples and advances the
   * running log-frame index.
   */
  static void CaptureLoggingFrameSamples(
    EngineStats* const engineStats
  )
  {
    if (!engineStats) {
      return;
    }

    StatItem* const rootItem = GetEngineStats()->mItem.get();
    if (rootItem) {
      CaptureNonZeroSamplesRecursive(rootItem, engineStats->mLogFrameCount);
    }
    ++engineStats->mLogFrameCount;
  }

  /**
   * Applies frame-pulse clears across the stat tree and captures one logging
   * sample frame when logging is active.
   */
  void STAT_Frame()
  {
    EngineStats* const engineStats = GetEngineStats();
    StatItem* const rootItem = engineStats ? engineStats->mItem.get() : nullptr;
    if (rootItem) {
      rootItem->ClearChildren(std::to_underlying(EPulseMode::kFrame));
    }

    if (engineStats && engineStats->mIsLogging != 0) {
      CaptureLoggingFrameSamples(engineStats);
    }
  }

  int cfunc_BeginLoggingStatsL(
    LuaPlus::LuaState* const state
  )
  {
    if (!state || !state->m_state) {
      return 0;
    }

    lua_State* const rawState = state->m_state;
    const int argumentCount = lua_gettop(rawState);
    if (argumentCount != 1) {
      luaL_error(rawState, "%s\n  requires %d args, but got %d", kBeginLoggingStatsLuaHelpText, 1, argumentCount);
    }

    LuaPlus::LuaStackObject stackArg(state, 1);
    const char* const argPath = stackArg.GetString();

    EngineStats* const engineStats = GetEngineStats();
    const char* selectedPath = argPath;
    if (!selectedPath || *selectedPath == '\0') {
      selectedPath = engineStats->mLogFileName.c_str();
    }

    if (selectedPath && *selectedPath != '\0') {
      engineStats->mLogFileName = selectedPath;
    }

    engineStats->mIsLogging = 1;
    engineStats->mLogFrameCount = 0;
    return 0;
  }

  int cfunc_BeginLoggingStats(
    lua_State* const luaContext
  )
  {
    return cfunc_BeginLoggingStatsL(luaContext ? luaContext->stateUserData : nullptr);
  }

  CScrLuaInitForm* func_BeginLoggingStats_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_CoreLuaInitSet(),
      "BeginLoggingStats",
      &moho::cfunc_BeginLoggingStats,
      nullptr,
      "<global>",
      kBeginLoggingStatsLuaHelpText
    );
    return &binder;
  }

  int cfunc_EndLoggingStatsL(
    LuaPlus::LuaState* const state
  )
  {
    if (!state || !state->m_state) {
      return 0;
    }

    lua_State* const rawState = state->m_state;
    const int argumentCount = lua_gettop(rawState);
    if (argumentCount < 0 || argumentCount > 1) {
      LuaPlus::LuaState::Error(
        state, "%s\n  accepts %d to %d arguments, but received %d", kEndLoggingStatsLuaHelpText, 0, 1, argumentCount
      );
    }

    lua_settop(rawState, 1);
    const float compositeScore = GetEngineStats()->EndLogging();

    const int argType = lua_type(rawState, 1);
    bool shouldExit = (argType == LUA_TNIL);
    if (!shouldExit) {
      LuaPlus::LuaStackObject stackArg(state, 1);
      shouldExit = stackArg.GetBoolean();
    }

    if (shouldExit) {
      const char* const logPath = GetEngineStats()->mResolvedLogFilePath.c_str();
      const fa::string message = scfa::STR_Printf(
        "Performance test run finished!\n"
        "\n"
        "Your 'SupComMark' composite score is: %7.0f   (bigger is better)\n"
        "\n"
        "Detailed performance results can be found at: %s\n",
        compositeScore,
        logPath ? logPath : ""
      );
      WIN_OkBox("Complete!", message.c_str());

      // Added in our engine implementation (plan WPL.4):
      // `TheApp->ExitMainLoop()` when there is an application object, through
      // the client's hook (WinApp.h).
      if (sAppExitMainLoop != nullptr) {
        sAppExitMainLoop();
      }
    }

    return 0;
  }

  int cfunc_EndLoggingStats(
    lua_State* const luaContext
  )
  {
    return cfunc_EndLoggingStatsL(luaContext ? luaContext->stateUserData : nullptr);
  }

  CScrLuaInitForm* func_EndLoggingStats_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_CoreLuaInitSet(),
      "EndLoggingStats",
      &moho::cfunc_EndLoggingStats,
      nullptr,
      "<global>",
      kEndLoggingStatsLuaHelpText
    );
    return &binder;
  }

  StatItem::StatItem(
    const char* name
  )
    : mPrimaryValueBits(0)
    , mValue()
    , mRealtimeValueBits(0)
    , mScratchValue()
    , mSampleTag(0)
    , mSampleHistory{}
    , mName(name ? name : "")
    , mType(EStatType::kNone)
    , mUseRealtimeSlot(0)
    , mLock()
  {
    ResetTreeLinks();
  }

  StatItem::~StatItem()
  {
    for (StatTreeLink* node = AsChildHead(this)->mNext; node != nullptr && node != AsChildHead(this);) {
      StatItem* const child = moho::StatItem::OwnerOf(node);
      if (child == nullptr) {
        break;
      }

      StatTreeLink* const next = node->mNext;
      delete child;
      node = next;
    }

    DetachSelfNode();
    ResetTreeLinks();
  }

  void StatItem::SetValueCopy(
    fa::string* outValue
  )
  {
    fa::mutex::scoped_lock lock(mLock);
    outValue->assign(mValue, 0, fa::string::npos);
  }

  void StatItem::SetValue(
    const fa::string& value
  )
  {
    fa::mutex::scoped_lock lock(mLock);
    mValue.assign(value, 0, fa::string::npos);
  }

  std::int32_t StatItem::Release(
    const std::int32_t value
  )
  {
    return AtomicExchangeI32(&mUseRealtimeSlot, value);
  }

  void StatItem::Clear(
    const bool recursive
  )
  {
    constexpr std::int32_t kZeroBits = 0;
    switch (mType) {
    case EStatType::kFloat:
      (void)StorePrimaryValueBits_FloatPath(this, &kZeroBits);
      break;
    case EStatType::kInt:
      (void)StorePrimaryValueBits_IntPath(this, &kZeroBits);
      break;
    case EStatType::kString: {
      fa::mutex::scoped_lock lock(mLock);
      mValue.clear();
      break;
    }
    default:
      break;
    }

    if (!recursive) {
      return;
    }

    for (StatTreeLink* node = AsChildHead(this)->mNext; node != nullptr && node != AsChildHead(this);
         node = node->mNext) {
      StatItem* const child = moho::StatItem::OwnerOf(node);
      if (!child) {
        break;
      }
      child->Clear(true);
    }
  }

  void StatItem::ClearChildren(
    const std::int32_t pulseMode
  )
  {
    if (mUseRealtimeSlot == pulseMode) {
      if (pulseMode == std::to_underlying(EPulseMode::kTick) && mType != EStatType::kString) {
        (void)SyncRealtimeValueBitsFromPrimary(this);
      }
      Clear(false);
    }

    for (StatTreeLink* node = AsChildHead(this)->mNext; node != nullptr && node != AsChildHead(this);
         node = node->mNext) {
      StatItem* const child = moho::StatItem::OwnerOf(node);
      if (!child) {
        break;
      }
      child->ClearChildren(pulseMode);
    }
  }

  void StatItem::SerializeList(
    scfa::WriteArchive* const archive
  ) const
  {
    SCFA_ASSERT(archive != nullptr);
    if (!archive) {
      return;
    }

    const scfa::RRef nullOwner{};
    for (StatTreeLink* node = AsChildHead(const_cast<StatItem*>(this))->mNext;
         node != nullptr && node != AsChildHead(const_cast<StatItem*>(this));
         node = node->mNext) {
      StatItem* const child = moho::StatItem::OwnerOf(node);
      if (!child) {
        break;
      }
      const scfa::RRef childRef = MakeStatItemRef(child);
      scfa::WriteRawPointer(archive, childRef, scfa::TrackedPointerState::Owned, nullOwner);
    }

    const scfa::RRef nullChild = MakeStatItemRef(nullptr);
    scfa::WriteRawPointer(archive, nullChild, scfa::TrackedPointerState::Owned, nullOwner);
  }

  void StatItem::DeserializeList(
    scfa::ReadArchive* const archive
  )
  {
    SCFA_ASSERT(archive != nullptr);
    if (!archive) {
      return;
    }

    const scfa::RRef nullOwner{};
    for (;;) {
      StatItem* const child = ReadOwnedArchiveStatItemPointer(archive, nullOwner);
      if (!child) {
        break;
      }
      AttachChild(child);
    }
  }

  void StatItem::MemberDeserialize(
    scfa::ReadArchive* const archive
  )
  {
    SCFA_ASSERT(archive != nullptr);
    if (!archive) {
      return;
    }

    fa::mutex::scoped_lock lock(mLock);

    static scfa::RType* sEStatType = nullptr;
    static scfa::RType* sEPulseMode = nullptr;
    if (!sEStatType) {
      sEStatType = scfa::LookupRType(typeid(EStatType));
    }
    if (!sEPulseMode) {
      sEPulseMode = scfa::LookupRType(typeid(EPulseMode));
    }

    archive->Read(sEStatType, &mType, scfa::RRef{});
    switch (mType) {
    case EStatType::kNone:
      break;
    case EStatType::kFloat: {
      float primary = 0.0f;
      float realtime = 0.0f;
      archive->ReadFloat(&primary);
      archive->ReadFloat(&realtime);
      mPrimaryValueBits = std::bit_cast<std::int32_t>(primary);
      mRealtimeValueBits = std::bit_cast<std::int32_t>(realtime);
      break;
    }
    case EStatType::kInt: {
      int primary = 0;
      int realtime = 0;
      archive->ReadInt(&primary);
      archive->ReadInt(&realtime);
      mPrimaryValueBits = primary;
      mRealtimeValueBits = realtime;
      break;
    }
    case EStatType::kString:
      archive->ReadString(&mValue);
      archive->ReadString(&mScratchValue);
      break;
    default:
      scfa::HandleAssertFailure("invariant broken: Reached the supposably unreachable.", 360, __FILE__);
      break;
    }

    archive->ReadString(&mName);
    archive->Read(sEPulseMode, const_cast<std::int32_t*>(&mUseRealtimeSlot), scfa::RRef{});
    DeserializeList(archive);
  }

  void StatItem::MemberSerialize(
    scfa::WriteArchive* const archive
  ) const
  {
    SCFA_ASSERT(archive != nullptr);
    if (!archive) {
      return;
    }

    fa::mutex::scoped_lock lock(mLock);

    static scfa::RType* sEStatType = nullptr;
    static scfa::RType* sEPulseMode = nullptr;
    if (!sEStatType) {
      sEStatType = scfa::LookupRType(typeid(EStatType));
    }
    if (!sEPulseMode) {
      sEPulseMode = scfa::LookupRType(typeid(EPulseMode));
    }

    archive->Write(sEStatType, const_cast<EStatType*>(&mType), scfa::RRef{});
    switch (mType) {
    case EStatType::kNone:
      break;
    case EStatType::kFloat:
      archive->WriteFloat(AsFloatBits(mPrimaryValueBits));
      archive->WriteFloat(AsFloatBits(mRealtimeValueBits));
      break;
    case EStatType::kInt:
      archive->WriteInt(mPrimaryValueBits);
      archive->WriteInt(mRealtimeValueBits);
      break;
    case EStatType::kString:
      archive->WriteString(const_cast<fa::string*>(&mValue));
      archive->WriteString(const_cast<fa::string*>(&mScratchValue));
      break;
    default:
      scfa::HandleAssertFailure("invariant broken: Reached the supposably unreachable.", 360, __FILE__);
      break;
    }

    archive->WriteString(const_cast<fa::string*>(&mName));
    archive->Write(sEPulseMode, const_cast<std::int32_t*>(&mUseRealtimeSlot), scfa::RRef{});
    SerializeList(archive);
  }

  fa::string* StatItem::GetString(
    const bool useRealtimeValue,
    fa::string* outValue
  )
  {
    if (mType == EStatType::kFloat) {
      *outValue = platform::NumberText("%.2f", AsFloatBits(ReadNumericSlot(this, useRealtimeValue))).c_str();
      return outValue;
    }

    if (mType == EStatType::kInt) {
      *outValue = scfa::STR_Printf("%i", ReadNumericSlot(this, useRealtimeValue));
      return outValue;
    }

    SetValueCopy(outValue);
    return outValue;
  }

  int StatItem::GetInt(
    const bool useRealtimeValue
  )
  {
    if (mType == EStatType::kFloat) {
      return static_cast<int>(AsFloatBits(ReadNumericSlot(this, useRealtimeValue)));
    }

    if (mType == EStatType::kInt) {
      return ReadNumericSlot(this, useRealtimeValue);
    }

    fa::string value;
    SetValueCopy(&value);
    return platform::ReadInt(value.c_str());
  }

  float StatItem::GetFloat(
    const bool useRealtimeValue
  )
  {
    if (mType == EStatType::kFloat) {
      return AsFloatBits(ReadNumericSlot(this, useRealtimeValue));
    }

    if (mType == EStatType::kInt) {
      return static_cast<float>(ReadNumericSlot(this, useRealtimeValue));
    }

    fa::string value;
    SetValueCopy(&value);
    return platform::ReadFloat(value.c_str());
  }

  /**
   * Atomically replaces the primary numeric lane with `*value` (or `0` when
   * `value == nullptr`) and returns the previous integer bits.
   */
  std::int32_t StatItem::SetInt(
    const std::int32_t* const value
  )
  {
    return AtomicStoreSlotFromPtr(&mPrimaryValueBits, value);
  }

  /**
   * Atomically adds one float delta to the primary numeric lane by repeatedly
   * CAS-ing the stored float bit pattern until the exchange succeeds.
   */
  std::int32_t StatItem::AddFloat(
    float* const delta
  )
  {
    return platform::AtomicAddFloat(&mPrimaryValueBits, *delta);
  }

  /**
   * Atomically replaces this stat-item's `mType` field with `EStatType::kInt` (value 2) using a load + compare-and-swap
   * retry loop. Functionally identical to `SynchronizeAsInt`, so we keep it as a distinct method.
   */
  void StatItem::Synchronize()
  {
    std::atomic_ref<EStatType>(mType).store(EStatType::kInt);
  }

  void StatItem::SynchronizeAsInt()
  {
    std::atomic_ref<EStatType>(mType).store(EStatType::kInt);
  }

  void StatItem::SynchronizeAsFloat()
  {
    std::atomic_ref<EStatType>(mType).store(EStatType::kFloat);
  }

  void StatItem::ToLua(
    LuaPlus::LuaState* /*state*/,
    LuaPlus::LuaObject* outObject
  )
  {
    outObject->SetString("Name", mName.c_str());
    if (mType == EStatType::kNone) {
      return;
    }

    const bool useRealtimeValue = (mUseRealtimeSlot == 1);
    switch (mType) {
    case EStatType::kFloat:
      outObject->SetNumber("Value", GetFloat(useRealtimeValue));
      outObject->SetString("Type", "Float");
      break;
    case EStatType::kInt:
      outObject->SetInteger("Value", GetInt(useRealtimeValue));
      outObject->SetString("Type", "Integer");
      break;
    case EStatType::kString: {
      fa::string value;
      GetString(useRealtimeValue, &value);
      if (!value.empty()) {
        outObject->SetString("Value", value.c_str());
      }
      outObject->SetString("Type", "String");
      break;
    }
    default:
      break;
    }
  }

  StatItemTypeInfo::StatItemTypeInfo()
    : scfa::RType()
  {
    scfa::PreRegisterRType(typeid(StatItem), this);
  }

  StatItemTypeInfo::~StatItemTypeInfo() = default;

  const char* StatItemTypeInfo::GetName() const
  {
    return "StatItem";
  }

  void StatItemTypeInfo::Init()
  {
    size_ = sizeof(StatItem);
    AssignStatItemTypeLifecycleCallbacks(this);
    scfa::RType::Init();
    Finish();
  }

  EStatTypeTypeInfo::EStatTypeTypeInfo()
    : scfa::REnumType()
  {
    scfa::PreRegisterRType(typeid(EStatType), this);
  }

  EStatTypeTypeInfo::~EStatTypeTypeInfo() = default;

  const char* EStatTypeTypeInfo::GetName() const
  {
    return "EStatType";
  }

  void EStatTypeTypeInfo::AddEnums()
  {
    mPrefix = "STAT_TYPE_";
    AddEnum(StripPrefix("STAT_TYPE_NONE"), static_cast<std::int32_t>(EStatType::kNone));
    AddEnum(StripPrefix("STAT_TYPE_FLOAT"), static_cast<std::int32_t>(EStatType::kFloat));
    AddEnum(StripPrefix("STAT_TYPE_INT"), static_cast<std::int32_t>(EStatType::kInt));
    AddEnum(StripPrefix("STAT_TYPE_STRING"), static_cast<std::int32_t>(EStatType::kString));
  }

  void EStatTypeTypeInfo::Init()
  {
    size_ = sizeof(EStatType);
    scfa::RType::Init();
    AddEnums();
    Finish();
  }

  EPulseModeTypeInfo::EPulseModeTypeInfo()
    : scfa::REnumType()
  {
    scfa::PreRegisterRType(typeid(EPulseMode), this);
  }

  EPulseModeTypeInfo::~EPulseModeTypeInfo() = default;

  const char* EPulseModeTypeInfo::GetName() const
  {
    return "EPulseMode";
  }

  void EPulseModeTypeInfo::AddEnums()
  {
    mPrefix = "STAT_PULSE_";
    AddEnum(StripPrefix("STAT_PULSE_NONE"), std::to_underlying(EPulseMode::kNone));
    AddEnum(StripPrefix("STAT_PULSE_TICK"), std::to_underlying(EPulseMode::kTick));
    AddEnum(StripPrefix("STAT_PULSE_FRAME"), std::to_underlying(EPulseMode::kFrame));
  }

  void EPulseModeTypeInfo::Init()
  {
    size_ = sizeof(EPulseMode);
    scfa::RType::Init();
    AddEnums();
    Finish();
  }

  StatsRType<StatItem>::StatsRType()
    : scfa::RType()
  {
    scfa::PreRegisterRType(typeid(Stats<StatItem>), this);
  }

  StatsRType<StatItem>::~StatsRType() = default;

  const char* StatsRType<StatItem>::GetName() const
  {
    static const fa::string sName = scfa::STR_Printf("Stats<%s>", scfa::RTypeOf<moho::StatItem>()->GetName());
    return sName.c_str();
  }

  void StatsRType<StatItem>::Init()
  {
    size_ = sizeof(Stats<StatItem>);
    version_ = 1;
    serLoadFunc_ = &DeserializeStatsStatItem;
    serSaveFunc_ = &SerializeStatsStatItem;
    serConstructFunc_ = &ConstructStatsStatItem;
    deleteFunc_ = &DeleteStatsStatItem;
  }

  /**
   * Materializes the global reflection descriptor for `EStatType`.
   */
  void RegisterEStatTypeTypeInfoBootstrap()
  {
    MaterializeReflectionSingleton(gEStatTypeTypeInfo);
  }

  /**
   * Materializes the global reflection descriptor for `EPulseMode`.
   */
  void RegisterEPulseModeTypeInfoBootstrap()
  {
    MaterializeReflectionSingleton(gEPulseModeTypeInfo);
  }

  /**
   * Materializes the global reflection descriptor for `StatItem`.
   */
  void RegisterStatItemTypeInfoBootstrap()
  {
    MaterializeReflectionSingleton(gStatItemTypeInfo);
  }

  /**
   * Forces this translation unit's global `StatItemSerializer` instance (`gStatItemSerializer`) to link into the
   * reflection bootstrap sequence.
   */
  void RegisterStatItemSerializerBootstrap()
  {
    (void)gStatItemSerializer;
  }

  /**
   * Materializes the global reflection descriptor for `Stats<StatItem>`.
   */
  void RegisterStatsRTypeStatItemBootstrap()
  {
    MaterializeReflectionSingleton(gStatsRTypeStatItem);
  }

  /**
   * `gEStatTypePrimitiveSerializer`/`gEPulseModePrimitiveSerializer` used to be wired up here via a manual
   * `register_PrimitiveSerHelper_EStatType()`/ `register_PrimitiveSerHelper_EPulseModeTypeInfo()` call.
   */
  void RegisterStatItemReflectionBootstrapBatch()
  {
    RegisterEStatTypeTypeInfoBootstrap();
    RegisterEPulseModeTypeInfoBootstrap();
    RegisterStatItemTypeInfoBootstrap();
    RegisterStatItemSerializerBootstrap();
    RegisterStatsRTypeStatItemBootstrap();
  }

  StatItem* ResolveStatByMode(
    void* statsRoot,
    const scfa::StrArg name,
    const int mode
  )
  {
    auto* const stats = static_cast<Stats<StatItem>*>(statsRoot);
    if (!stats) {
      return nullptr;
    }
    return stats->GetItem(name, mode != 0);
  }

  StatItem* ResolveStatFloat(
    void* statsRoot,
    const scfa::StrArg name
  )
  {
    auto* const stats = static_cast<Stats<StatItem>*>(statsRoot);
    if (!stats) {
      return nullptr;
    }
    return stats->GetFloatItem(name);
  }

  StatItem* ResolveStatString(
    void* statsRoot,
    const scfa::StrArg name
  )
  {
    auto* const stats = static_cast<Stats<StatItem>*>(statsRoot);
    if (!stats) {
      return nullptr;
    }
    return stats->GetStringItem(name);
  }
#if SCFA_SERVER_MODE
  /**
   * Added in our engine implementation, server mode: see the declaration.
   */
  void STAT_VisitItems(
    Stats<StatItem>& stats,
    const std::function<void(const fa::string& path, StatItem& item)>& visit
  )
  {
    fa::mutex::scoped_lock lock(stats.mLock);
    const std::function<void(StatItem*, const fa::string&)> walk =
      [&](StatItem* const parent, const fa::string& prefix) {
      for (StatTreeLink* node = AsChildHead(parent)->mNext; node != nullptr && node != AsChildHead(parent);
           node = node->mNext) {
        StatItem* const child = moho::StatItem::OwnerOf(node);
        if (child == nullptr) {
          break;
        }
        const fa::string path = prefix.empty() ? child->mName : (prefix + "_") + child->mName;
        visit(path, *child);
        walk(child, path);
      }
    };
    if (stats.mItem) {
      walk(stats.mItem.get(), fa::string());
    }
  }

  /**
   * Added in our engine implementation, server mode: see the declaration.
   */
  void STAT_CollectItems(
    Stats<StatItem>& stats,
    std::vector<StatItem*>& out
  )
  {
    out.clear();
    fa::mutex::scoped_lock lock(stats.mLock);
    if (!stats.mItem) {
      return;
    }
    // `STAT_VisitItems`' order (each item, then its children), without a path or a recursion.
    struct SFrame
    {
      StatItem* parent;
      StatTreeLink* node;
    };
    thread_local std::vector<SFrame> stack; // a server reads thousands of trees a beat
    stack.clear();
    stack.push_back({stats.mItem.get(), AsChildHead(stats.mItem.get())->mNext});
    while (!stack.empty()) {
      SFrame& top = stack.back();
      StatTreeLink* const node = top.node;
      if (node == nullptr || node == AsChildHead(top.parent) || moho::StatItem::OwnerOf(node) == nullptr) {
        stack.pop_back();
        continue;
      }
      top.node = node->mNext;
      StatItem* const child = moho::StatItem::OwnerOf(node);
      out.push_back(child);
      stack.push_back({child, AsChildHead(child)->mNext});
    }
  }
#endif

} // namespace moho

namespace
{
  struct StatItemSerializerBootstrap
  {
    StatItemSerializerBootstrap()
    {
      moho::RegisterStatItemReflectionBootstrapBatch();
    }
  };

  StatItemSerializerBootstrap gStatItemSerializerBootstrap;

  /**
   * Drives this file's two Lua binder definitions. Their register_ thunks
   * exist but nothing calls those either, so without this the binders are
   * never constructed and the globals do not exist.
   */
  struct StatItemLuaFuncDefBootstrap
  {
    StatItemLuaFuncDefBootstrap()
    {
      (void)moho::func_BeginLoggingStats_LuaFuncDef();
      (void)moho::func_EndLoggingStats_LuaFuncDef();
    }
  };

  const StatItemLuaFuncDefBootstrap gStatItemLuaFuncDefBootstrap{};
} // namespace

// EStatType/EPulseMode's primitive-serializer registration used to be
// phase-1 pre-registered here via register_PrimitiveSerHelper_EStatType()/
// register_PrimitiveSerHelper_EPulseModeTypeInfo(). Both are gone now that
// gEStatTypePrimitiveSerializer/gEPulseModePrimitiveSerializer are real
// scfa::PrimitiveSerHelper<T,int> instances whose own constructors do the
// self-registration (see RegisterStatItemReflectionBootstrapBatch above).
