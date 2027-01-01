// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <array>
#include <cstdio>
#include <cstdint>
#include <iosfwd>
#include <map>

#include "ArchiveSerialization.h"
#include "legacy/containers/Map.h"
#include <memory>

namespace fa
{
  struct string;
}

struct lua_State;
struct TString;
struct Table;
struct LClosure;
struct Udata;
struct CClosure;

namespace scfa
{
  class RRef;
  class RType;
  class TrackedPointerIndex;

  class WriteArchive
  {
  public:
    /**
     * Initializes archive reflection/type bookkeeping maps and refreshes
     * global serializer helper registrations for write flows.
     */
    WriteArchive();

    /**
     * The mapped half of one tracked-pointer entry. The type is not in here: it
     * is in the key, because the tree is keyed on the whole `RRef`, `_Lbound`
     * orders on `mType` first and `mObj` second, and the insert guard gives
     * `0x0AAAAAA9` = `0xFFFFFFFF / 0x18 - 1`, so with an 0x08 key the record is
     * 0x10.
     *
     * The trailing two words are plain data: the map's teardown runs no
     * destructor on the record, so they are not a `boost::shared_ptr`, and no
     * writer in this tree sets them.
     */
    struct TrackedPointerRecord
    {
      int index = -1;
      TrackedPointerState ownership = TrackedPointerState::Reserved;
      void* sharedObject = nullptr;
      void* sharedControl = nullptr;
    };

  public:
    /**
     * Destroys write-archive bookkeeping state.
     */
    virtual ~WriteArchive();

    virtual void WriteBytes(const void*, size_t) = 0;

    virtual void WriteString(fa::string*) = 0;

    virtual void WriteFloat(float) = 0;

    virtual void WriteUInt64(uint64_t) = 0;

    virtual void WriteInt64(int64_t) = 0;

    virtual void WriteULong(unsigned long) = 0;

    virtual void WriteLong(long) = 0;

    virtual void WriteUInt(unsigned int) = 0;

    virtual void WriteInt(int) = 0;

    virtual void WriteUShort(unsigned short) = 0;

    virtual void WriteShort(short) = 0;

    virtual void WriteUByte(unsigned __int8) = 0;

    virtual void WriteByte(__int8) = 0;

    virtual void WriteBool(bool) = 0;

    /**
     * Finalizes section ownership checks and clears pointer/type bookkeeping.
     */
    virtual void EndSection(bool);

    /**
     * Closes active archive section by delegating to EndSection(false).
     */
    virtual void Close();

    virtual void WriteMarker(int) = 0;

    /**
     * Writes one typed object payload using reflection serializer callbacks.
     */
    void Write(const scfa::RType* type, const void* object, const scfa::RRef& ownerRef);

    /**
     * Registers one already-created object pointer in tracked-pointer state
     * so subsequent pointer writes reference it as an existing entry.
     */
    WriteArchive& PreCreatedPtr(const scfa::RRef& objectRef);

    /**
     * Emits a type-handle table reference or introduces a new type handle.
     */
    void WriteRefCounts(const scfa::RType* type);

    /**
     * Reads one numeric lane from a legacy value payload and forwards it to
     * `WriteFloat`.
     */
    WriteArchive* WriteValue(const void* valueLane, int unusedTag);

    /**
     * Wraps one Lua `lua_State*` as an `RRef` and emits it as an unowned
     * tracked pointer lane using caller-provided owner context.
     */
    WriteArchive* WriteTThread(lua_State* threadState, const scfa::RRef& ownerRef);

    /**
     * Wraps one Lua `TString*` as an `RRef` and emits it as an unowned
     * tracked pointer lane using caller-provided owner context.
     */
    WriteArchive* WriteTString(TString* value, const scfa::RRef& ownerRef);

    /**
     * Wraps one Lua `Table*` as an `RRef` and emits it as an unowned
     * tracked pointer lane using caller-provided owner context.
     */
    WriteArchive* WriteTTable(Table* table, const scfa::RRef& ownerRef);

    /**
     * Wraps one Lua `LClosure*` as an `RRef` and emits it as an unowned
     * tracked pointer lane using caller-provided owner context.
     */
    WriteArchive* WriteFunction(LClosure* closure, const scfa::RRef& ownerRef);

    /**
     * Wraps one Lua `Udata*` as an `RRef` and emits it as an unowned
     * tracked pointer lane using caller-provided owner context.
     */
    WriteArchive* WriteUserdata(Udata* userdata, const scfa::RRef& ownerRef);

    /**
     * Wraps one Lua `CClosure*` as an `RRef` and emits it as an unowned
     * tracked pointer lane using caller-provided owner context.
     */
    WriteArchive* WriteCFunction(CClosure* closure, const scfa::RRef& ownerRef);

    /**
     * Writes one tracked pointer in `state`; defined, with the addresses of its
     * instantiations, after `RType` in scfa/core/reflection/Reflection.h.
     */
    template <class T>
    WriteArchive* WritePointer(T* value, TrackedPointerState state, const RRef& ownerRef);

  protected:
    /**
     * Both are the legacy `fa::map`, not the modern `std::map`.
     */
    fa::map<const RType*, int> mRefCounts;

    /**
     * Added in our engine implementation: the numbers of types asked for lately, each in the place its address gives
     * it, so that not every object written walks the tree above.
     */
    struct RecentType
    {
      const RType* type = nullptr;
      int number = 0;
    };
    std::array<RecentType, 64> mRecentTypes{};

    fa::map<RRef, TrackedPointerRecord, RRefCompare> mObjRefs;

    /**
     * One 4-byte slot that this class's own ctor and dtor never touch, and
     * which none of `Close`/`EndSection`/`PreCreatedPtr`/`Write`/
     * `WriteRawPointer` reads.
     */
    TrackedPointerIndex* mFastObjRefs = nullptr;

    friend void
    WriteRawPointer(WriteArchive* archive, const RRef& objectRef, TrackedPointerState state, const RRef& ownerRef);
  };

  // The size gate holds now. It could not while the two members were
  // `std::map`, whose size depends on the toolchain's iterator-debugging
  // level and so differs between the isolated-TU check and the full Debug
  // build; `fa::map` is the same in both.

  /**
   * Creates one file-backed concrete `WriteArchive` for save/load serializers.
   */
  WriteArchive* CreateBinaryWriteArchive(const std::shared_ptr<std::FILE>& file);

  /**
   * Added in our engine implementation: the same format as `CreateBinaryWriteArchive`, for a replay keyframe. Tracked
   * pointers go through a hash index, and writes through a memory buffer instead of one `fwrite` per value.
   */
  WriteArchive* CreateFastBinaryWriteArchive(const std::shared_ptr<std::FILE>& file);

  /**
   * Added in our engine implementation: where a fast archive's bytes go instead of a file.
   */
  class WriteArchiveSink
  {
  public:
    virtual ~WriteArchiveSink() = default;
    [[nodiscard]] virtual bool Write(const void* bytes, std::size_t byteCount) = 0;
  };

  /**
   * The same, into a sink that outlives the archive.
   */
  WriteArchive* CreateFastBinaryWriteArchive(WriteArchiveSink& sink);

  /**
   * Creates one text-backed concrete `WriteArchive` bound to an output stream.
   */
  WriteArchive* CreateTextWriteArchive(const std::shared_ptr<std::ostream>& stream);
} // namespace scfa
