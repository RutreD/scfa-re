// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "moho/core/TypePool.h"
#include <atomic>
#include <cstddef>
#include <cstdint>

#include "legacy/thread/Mutex.h"
#include "scfa/core/containers/String.h"
#include "legacy/containers/String.h"
#include "moho/containers/TDatTreeItem.h"
#include "moho/misc/Stats.h"
#include "platform/Interlocked.h"

namespace LuaPlus
{
  class LuaObject;
  class LuaState;
} // namespace LuaPlus

namespace moho
{
  enum class EStatType : std::uint32_t
  {
    kNone = 0,
    kFloat = 1,
    kInt = 2,
    kString = 3,
  };

  enum class EPulseMode : std::int32_t
  {
    kNone = 0,
    kTick = 1,
    kFrame = 0x7FFFFFFF,
  };

  struct StatSamplePoint
  {
    std::int32_t frameIndex{0};
    float value{0.0f};
  };

  struct StatSampleBuffer
  {
    StatSamplePoint* begin{nullptr};
    StatSamplePoint* end{nullptr};
    StatSamplePoint* capacityEnd{nullptr};

    void Reset() noexcept;
    void Clear() noexcept;
    [[nodiscard]] std::size_t Size() const noexcept;
    ~StatSampleBuffer() noexcept;
  };

  struct CTimeStamp
  {
    struct SInfo
    {
      std::uint16_t year{0};
      std::uint8_t month{0};
      std::uint8_t day{0};
      std::uint8_t hour{0};
      std::uint8_t minute{0};
      std::uint8_t second{0};
      std::uint8_t weekDay{0};
      std::uint16_t yearDay{0};
    };

    /**
     * Captures current wall-clock second lanes and millisecond remainder lanes
     * from CRT time/ftime calls.
     */
    CTimeStamp() noexcept;

    /**
     * Formats the timestamp as ctime text, strips trailing newline, and
     * returns one process-global text buffer.
     */
    [[nodiscard]] const char* GetString() const noexcept;

    /**
     * Converts one timestamp lane to local-calendar fields and stores year,
     * month/day, clock time, weekday, and yearday into the output record.
     */
    [[nodiscard]] bool GetInfo(SInfo& outInfo, bool useFineTime) const noexcept;

    std::int64_t time{0};
    std::int64_t ftime{0};
    std::uint16_t millis{0};
  };

  class StatItem : public TDatTreeItem<StatItem>
  {
  public:
    SCFA_TYPE_POOLED(
      StatItem
    ) // Added in our engine implementation (sim_TypePools): its own dense pool

    /**
     * Added in our engine implementation: atomic add on the primary lane, returning
     * the value before it.
     */
    std::int32_t AddPrimaryBits(
      const std::int32_t delta
    ) noexcept
    {
      return platform::AtomicAdd(&mPrimaryValueBits, delta);
    }

    /**
     * Added in our engine implementation: atomic exchange on the primary lane, returning
     * the value before it.
     */
    std::int32_t ExchangePrimaryBits(
      const std::int32_t value
    ) noexcept
    {
      return platform::AtomicExchange(&mPrimaryValueBits, value);
    }

    /**
     * Added in our engine implementation: atomic store on the primary lane.
     */
    void StorePrimaryBits(
      const std::int32_t value
    ) noexcept
    {
      platform::AtomicField(&mPrimaryValueBits).store(value);
    }

    explicit StatItem(const char* name);

    virtual ~StatItem();

    virtual void ToLua(LuaPlus::LuaState* state, LuaPlus::LuaObject* outObject);

    fa::string* GetString(bool useRealtimeValue, fa::string* outValue);

    [[nodiscard]] int GetInt(bool useRealtimeValue);

    [[nodiscard]] float GetFloat(bool useRealtimeValue);

    /**
     * Atomically adds `*delta` to this stat's primary numeric lane using a
     * compare-and-swap retry loop over the stored float bit pattern.
     */
    [[nodiscard]] std::int32_t AddFloat(float* delta);

    /**
     * Atomically replaces the primary numeric lane with `*value` (or `0` when
     * `value == nullptr`) and returns the previous integer bits.
     */
    [[nodiscard]] std::int32_t SetInt(const std::int32_t* value);

    void SetValueCopy(fa::string* outValue);

    void SetValue(const fa::string& value);

    [[nodiscard]] std::int32_t Release(std::int32_t value);

    /**
     * Clears this stat item's current payload and optionally clears descendants.
     */
    void Clear(bool recursive);

    /**
     * Applies pulse-mode clear rules on this node and recursively visits child
     * nodes.
     */
    void ClearChildren(std::int32_t pulseMode);

    /**
     * Serializes owned child pointers as a null-terminated list. `const` for the same reason `MemberSerialize` (which
     * is this method's only caller) is `const` -- it only walks the intrusive child chain, never mutates it.
     */
    void SerializeList(scfa::WriteArchive* archive) const;

    /**
     * Loads owned child pointers until a null terminator and reattaches them.
     */
    void DeserializeList(scfa::ReadArchive* archive);

    /**
     * Loads stat payload lanes, name, pulse mode, and owned children from archive.
     */
    void MemberDeserialize(scfa::ReadArchive* archive);

    /**
     * Saves stat payload lanes, name, pulse mode, and owned children to archive. `const`-qualified to match
     * `scfa::SerSaveLoadHelper<StatItem>::Serialize`.
     */
    void MemberSerialize(scfa::WriteArchive* archive) const;

    /**
     * Atomically replaces this stat-item's `mType` field with `EStatType::kInt` via a load + compare-and-swap retry
     * loop. Used to mark this stat as holding an integer payload.
     */
    void Synchronize();

    void SynchronizeAsInt();

    void SynchronizeAsFloat();

    void AttachChild(StatItem* child);
    [[nodiscard]] StatItem* FindDirectChildByName(const fa::string& token);

    /**
     * Added in our engine implementation: calls `visit` with each direct child (the editor's
     * per-play instance counts).
     */
    void VisitChildren(void (*visit)(StatItem* child, void* context), void* context);

    /**
     * Added in our engine implementation: the item's name (the last part of its stat path).
     */
    [[nodiscard]] const fa::string& Name() const noexcept
    {
      return mName;
    }

    static scfa::RType* sType;

  private:
    void ResetTreeLinks();
    void DetachSelfNode();

  public:
    fa::string mName;
    EStatType mType{EStatType::kNone};
    volatile std::int32_t mUseRealtimeSlot{0};
    std::uint32_t mTreeMeta;

    /**
     * Numeric slot used when `useRealtimeValue == false`.
     */
    volatile std::int32_t mPrimaryValueBits;

    /**
     * String value storage for `EStatType::kString`.
     */
    fa::string mValue;

    /**
     * Numeric slot used when `useRealtimeValue == true`.
     */
    volatile std::int32_t mRealtimeValueBits;

    fa::string mScratchValue;

    std::uint32_t mSampleTag{0};
    StatSampleBuffer mSampleHistory;


    mutable fa::mutex mLock;
  };

  /**
   * This template instantiation fixes that. The sibling
   * `EStatTypePrimitiveSerializer`/`EPulseModePrimitiveSerializer` aliases
   * below already used the correct shape.
   */
  struct StatItemSerializer : scfa::SerSaveLoadHelper<StatItem>
  {};

  class StatItemTypeInfo final : public scfa::RType
  {
  public:
    /**
     * Constructs and preregisters the reflection descriptor for `StatItem`.
     */
    StatItemTypeInfo();

    ~StatItemTypeInfo() override;

    [[nodiscard]] const char* GetName() const override;

    void Init() override;
  };

  class EStatTypeTypeInfo final : public scfa::REnumType
  {
  public:
    EStatTypeTypeInfo();

    ~EStatTypeTypeInfo() override;

    [[nodiscard]] const char* GetName() const override;

    void Init() override;

  private:
    void AddEnums();
  };

  class EPulseModeTypeInfo final : public scfa::REnumType
  {
  public:
    EPulseModeTypeInfo();

    ~EPulseModeTypeInfo() override;

    [[nodiscard]] const char* GetName() const override;

    void Init() override;

  private:
    void AddEnums();
  };

  template <>
  class StatsRType<StatItem> final : public scfa::RType
  {
  public:
    StatsRType();

    ~StatsRType() override;

    [[nodiscard]] const char* GetName() const override;

    void Init() override;
  };

  /**
   * Unit stat-tree lookup helpers used by Unit::GetStat* wrappers.
   */
  [[nodiscard]] StatItem* ResolveStatByMode(void* statsRoot, scfa::StrArg name, int mode);
  [[nodiscard]] StatItem* ResolveStatFloat(void* statsRoot, scfa::StrArg name);
  [[nodiscard]] StatItem* ResolveStatString(void* statsRoot, scfa::StrArg name);
} // namespace moho
