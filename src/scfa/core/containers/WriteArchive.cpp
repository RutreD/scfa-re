// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "WriteArchive.h"

#include <utility>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <ostream>

#include "String.h"
#include "TrackedPointerIndex.h"
#include "scfa/core/reflection/Reflection.h"
#include "scfa/core/reflection/SerializationError.h"
#include "lua/LuaObject.h"
#include "lua/LuaRuntimeTypes.h"
#include "platform/NanSign.h"
#include "platform/NumberText.h"

using namespace scfa;

namespace
{
  struct LegacyValueFloatLane
  {
    float number;
  };

  [[noreturn]] void ThrowSerializationError(
    const char* const message
  )
  {
    throw SerializationError(message ? message : "");
  }

  [[noreturn]] void ThrowSerializationError(
    const fa::string& message
  )
  {
    throw SerializationError(message.c_str());
  }

  const char* SafeTypeName(
    const RType* const type
  )
  {
    return type ? type->GetName() : "null";
  }

  constexpr char kArchiveTokenBytes[] = {'}', 'N', '0', '*', '{'};
  using TrackedPointerMap = fa::map<RRef, WriteArchive::TrackedPointerRecord, RRefCompare>;

  class BinaryWriteArchive;

  // Defined below `BinaryWriteArchive`, which owns the stream handle these lanes
  // write through. This replaces a deleted overlay reach-in
  // struct that cast the archive to `{ uint8_t[0x28]; FILE* stream; }` and read
  // directly. That read was out of bounds: the class was 0x24 bytes
  // here (its base was 4 short and the duplicate handle was missing), so the lane
  // picked up whatever followed the allocation and handed it to `fwrite`.

  class TextWriteArchive final : public scfa::WriteArchive
  {
  public:
    explicit TextWriteArchive(
      const std::shared_ptr<std::ostream>& stream
    )
      : mStreamRef(stream)
      , mStream(stream.get())
    {}

    /**
     * Releases stream shared-owner state and tears down `WriteArchive` base
     * bookkeeping.
     */
    ~TextWriteArchive() override = default;

    /**
     * Writes one byte span as grouped lowercase hex pairs (`32` bytes per line,
     * extra separator after every fourth byte).
     */
    void WriteBytes(
      const void* const data,
      size_t byteCount
    ) override
    {
      if (byteCount == 0u) {
        return;
      }

      const auto* const bytes = static_cast<const unsigned char*>(data);
      int lineColumn = 0;
      for (size_t i = 0; i < byteCount; ++i) {
        const unsigned char value = bytes[i];
        const fa::string encodedByte = STR_Printf("%02x", static_cast<unsigned int>(value));
        (*mStream) << encodedByte.c_str();

        ++lineColumn;
        if (lineColumn == 32) {
          mStream->put('\n');
          lineColumn = 0;
          continue;
        }

        mStream->put(' ');
        if ((lineColumn & 3) == 0) {
          mStream->put(' ');
        }
      }

      if (lineColumn != 0) {
        mStream->put('\n');
      }
    }

    /**
     * Writes one quoted, escaped text lane (`\\n`, `\\t`, `\\\"`, `\\\\`, octal
     * escapes for non-printable bytes), then terminates the record with newline.
     */
    void WriteString(
      fa::string* const value
    ) override
    {
      mStream->put('"');
      const char* const data = value->c_str();
      const size_t size = value->size();
      for (size_t i = 0; i < size; ++i) {
        const unsigned char c = static_cast<unsigned char>(data[i]);
        switch (c) {
        case '\n':
          (*mStream) << "\\n";
          break;
        case '\t':
          (*mStream) << "\\t";
          break;
        case '"':
          (*mStream) << "\\\"";
          break;
        case '\\':
          (*mStream) << "\\\\";
          break;
        default:
          if (c < 0x20u || c > 0x7Eu) {
            const fa::string octalByte = STR_Printf("%03o", static_cast<unsigned int>(c));
            (*mStream) << "\\" << octalByte.c_str();
          } else {
            mStream->put(static_cast<char>(c));
          }
          break;
        }
      }
      mStream->put('"');
      mStream->put('\n');
    }

    void WriteFloat(
      float value
    ) override
    {
      WriteScalarWithTrailingSpace(platform::NumberText("%g", value)); // as a stream writes it
    }

    void WriteUInt64(
      uint64_t value
    ) override
    {
      WriteScalarWithTrailingSpace(static_cast<unsigned long long>(value));
    }

    void WriteInt64(
      int64_t value
    ) override
    {
      WriteScalarWithTrailingSpace(static_cast<long long>(value));
    }

    void WriteULong(
      unsigned long value
    ) override
    {
      WriteScalarWithTrailingSpace(value);
    }

    void WriteLong(
      long value
    ) override
    {
      WriteScalarWithTrailingSpace(value);
    }

    void WriteUInt(
      unsigned int value
    ) override
    {
      WriteScalarWithTrailingSpace(value);
    }

    void WriteInt(
      int value
    ) override
    {
      WriteScalarWithTrailingSpace(value);
    }

    void WriteUShort(
      unsigned short value
    ) override
    {
      WriteScalarWithTrailingSpace(value);
    }

    void WriteShort(
      short value
    ) override
    {
      WriteScalarWithTrailingSpace(value);
    }

    void WriteUByte(
      unsigned __int8 value
    ) override
    {
      WriteScalarWithTrailingSpace(static_cast<int>(value));
    }

    void WriteByte(
      __int8 value
    ) override
    {
      WriteScalarWithTrailingSpace(static_cast<int>(value));
    }

    void WriteBool(
      bool value
    ) override
    {
      WriteScalarWithTrailingSpace(value);
    }

    /**
     * Writes one textual marker byte (`}N0*{`) and appends a separator space.
     */
    void WriteMarker(
      int marker
    ) override
    {
      mStream->put(kArchiveTokenBytes[marker]);
      mStream->put(' ');
    }

  private:
    template <typename T>
    void WriteScalarWithTrailingSpace(
      const T& value
    )
    {
      (*mStream) << value;
      mStream->put(' ');
    }

  private:
    std::shared_ptr<std::ostream> mStreamRef;
    std::ostream* mStream;
  };

  class BinaryWriteArchive final : public scfa::WriteArchive
  {
  public:
    explicit BinaryWriteArchive(
      const std::shared_ptr<std::FILE>& file
    )
      : mFile(file)
      , mCachedFile(file.get())
    {}

    /**
     * Runs non-deleting teardown for one binary-write archive lane, releasing
     * file shared-owner state before base `WriteArchive` destruction.
     */
    ~BinaryWriteArchive() override = default;

    /**
     * Writes one raw byte lane (`fwrite(bytes, byteCount, 1, stream)`) and
     * throws `SerializationError("nowrite")` when the stream write fails.
     */
    void WriteBytes(
      const void* const bytes,
      size_t byteCount
    ) override
    {
      if (std::fwrite(bytes, byteCount, 1u, mCachedFile) != 1u) {
        ThrowSerializationError("nowrite");
      }
    }

    /**
     * Writes one length-prefixed string lane to the archive stream and throws
     * `SerializationError("nowrite")` when either write fails.
     */
    void WriteString(
      fa::string* const value
    ) override
    {
      std::FILE* const file = mCachedFile;
      const std::uint32_t byteCount = static_cast<std::uint32_t>(value->size());

      if (!file || std::fwrite(&byteCount, sizeof(byteCount), 1u, file) != 1u) {
        ThrowSerializationError("nowrite");
      }

      if (byteCount != 0u && std::fwrite(value->raw_data_unsafe(), byteCount, 1u, file) != 1u) {
        ThrowSerializationError("nowrite");
      }
    }

    /**
     * Writes one 32-bit float lane and throws `SerializationError("nowrite")`
     * when the stream write fails.
     */
    void WriteFloat(
      float value
    ) override
    {
      WriteScalarNowrite(platform::NanToPc(value), 4u);
    }

    /**
     * Writes one 64-bit unsigned lane and throws `SerializationError("nowrite")`
     * when the stream write fails.
     */
    void WriteUInt64(
      uint64_t value
    ) override
    {
      WriteScalarNowrite(value, 8u);
    }

    /**
     * Writes one 64-bit signed lane and throws `SerializationError("nowrite")`
     * when the stream write fails.
     */
    void WriteInt64(
      int64_t value
    ) override
    {
      WriteScalarNowrite(value, 8u);
    }

    /**
     * Writes one unsigned long lane and throws `SerializationError("nowrite")`
     * when the stream write fails.
     */
    void WriteULong(
      unsigned long value
    ) override
    {
      WriteScalarNowrite(value, 4u);
    }

    /**
     * Writes one signed long lane and throws `SerializationError("nowrite")`
     * when the stream write fails.
     */
    void WriteLong(
      long value
    ) override
    {
      WriteScalarNowrite(value, 4u);
    }

    /**
     * Writes one 32-bit unsigned lane and throws `SerializationError("nowrite")`
     * when the stream write fails.
     */
    void WriteUInt(
      unsigned int value
    ) override
    {
      WriteScalarNowrite(value, 4u);
    }

    /**
     * Writes one 32-bit signed lane and throws `SerializationError("nowrite")`
     * when the stream write fails.
     */
    void WriteInt(
      int value
    ) override
    {
      WriteScalarNowrite(value, 4u);
    }

    /**
     * Writes one unsigned 16-bit lane and throws `SerializationError("nowrite")`
     * when the stream write fails.
     */
    void WriteUShort(
      unsigned short value
    ) override
    {
      WriteScalarNowrite(value, 2u);
    }

    /**
     * Writes one signed 16-bit lane and throws `SerializationError("nowrite")`
     * when the stream write fails.
     */
    void WriteShort(
      short value
    ) override
    {
      WriteScalarNowrite(value, 2u);
    }

    /**
     * Writes one unsigned byte lane and throws `SerializationError("nowrite")`
     * when the stream write fails.
     */
    void WriteUByte(
      unsigned __int8 value
    ) override
    {
      WriteScalarNowrite(value, 1u);
    }

    /**
     * Writes one signed byte lane and throws `SerializationError("nowrite")`
     * when the stream write fails.
     */
    void WriteByte(
      __int8 value
    ) override
    {
      WriteScalarNowrite(value, 1u);
    }

    /**
     * Writes one boolean lane as one byte and throws
     * `SerializationError("nowrite")` when the stream write fails.
     */
    void WriteBool(
      bool value
    ) override
    {
      WriteScalarNowrite(value, 1u);
    }

    /**
     * Writes one lexical archive marker byte (`}N0*{`) mapped from one runtime `ArchiveToken` ordinal lane and throws
     * `SerializationError("nowrite")` when the marker write fails.
     */
    void WriteMarker(
      int marker
    ) override
    {
      std::FILE* const file = mCachedFile;
      const char markerByte = kArchiveTokenBytes[marker];
      if (!file || std::fwrite(&markerByte, 1u, 1u, file) != 1u) {
        ThrowSerializationError("nowrite");
      }
    }

    /**
     * Writes one raw scalar span to the archive's stream, throwing
     * `SerializationError("nowrite")` when the write comes up short.
     */
    void WriteScalarLane(
      const void* const buffer,
      const std::size_t elementSize
    )
    {
      if (std::fwrite(buffer, elementSize, 1u, mCachedFile) != 1u) {
        ThrowSerializationError("nowrite");
      }
    }

  private:
    template <typename T>
    void WriteScalarNowrite(
      const T& value,
      std::size_t elementSize
    )
    {
      if (std::fwrite(&value, elementSize, 1u, mCachedFile) != 1u) {
        ThrowSerializationError("nowrite");
      }
    }

  private:
    /**
     * `scfa::CreateBinaryWriteArchive` sets the shared owner's `px`/`pn.pi_`
     * pair and then a plain duplicate of the same handle.
     */
    std::shared_ptr<std::FILE> mFile;
    std::FILE* mCachedFile = nullptr;
  };

  /**
   * Added in our engine implementation, see `CreateFastBinaryWriteArchive`. Each value has the width
   * `BinaryWriteArchive` gives it.
   */
  class FastBinaryWriteArchive final : public scfa::WriteArchive
  {
  public:
    explicit FastBinaryWriteArchive(
      const std::shared_ptr<std::FILE>& file
    )
      : mFile(file)
      , mBuffer(std::make_unique<char[]>(kBufferBytes))
    {
      mFastObjRefs = &mIndex;
    }

    explicit FastBinaryWriteArchive(
      scfa::WriteArchiveSink& sink
    )
      : mSink(&sink)
      , mBuffer(std::make_unique<char[]>(kBufferBytes))
    {
      mFastObjRefs = &mIndex;
    }

    ~FastBinaryWriteArchive() override
    {
      // After a failed write the caller has its exception, and a flush that fails here shows in the file's size.
      (void)Emit(mBuffer.get(), mUsed);
    }

    void WriteBytes(
      const void* const bytes,
      const size_t byteCount
    ) override
    {
      Put(bytes, byteCount);
    }

    void WriteString(
      fa::string* const value
    ) override
    {
      const std::uint32_t byteCount = static_cast<std::uint32_t>(value->size());
      Scalar<4u>(byteCount);
      if (byteCount != 0u) {
        Put(value->raw_data_unsafe(), byteCount);
      }
    }

    void WriteFloat(
      const float value
    ) override
    {
      Scalar<4u>(platform::NanToPc(value));
    }
    void WriteUInt64(
      const uint64_t value
    ) override
    {
      Scalar<8u>(value);
    }
    void WriteInt64(
      const int64_t value
    ) override
    {
      Scalar<8u>(value);
    }
    void WriteULong(
      const unsigned long value
    ) override
    {
      Scalar<4u>(value);
    }
    void WriteLong(
      const long value
    ) override
    {
      Scalar<4u>(value);
    }
    void WriteUInt(
      const unsigned int value
    ) override
    {
      Scalar<4u>(value);
    }
    void WriteInt(
      const int value
    ) override
    {
      Scalar<4u>(value);
    }
    void WriteUShort(
      const unsigned short value
    ) override
    {
      Scalar<2u>(value);
    }
    void WriteShort(
      const short value
    ) override
    {
      Scalar<2u>(value);
    }
    void WriteUByte(
      const unsigned __int8 value
    ) override
    {
      Scalar<1u>(value);
    }
    void WriteByte(
      const __int8 value
    ) override
    {
      Scalar<1u>(value);
    }
    void WriteBool(
      const bool value
    ) override
    {
      Scalar<1u>(value);
    }
    void WriteMarker(
      const int marker
    ) override
    {
      Scalar<1u>(kArchiveTokenBytes[marker]);
    }

    void EndSection(
      const bool skipOwnershipValidation
    ) override
    {
      scfa::WriteArchive::EndSection(skipOwnershipValidation);
      Flush();
    }

  private:
    static constexpr std::size_t kBufferBytes = 4uz * 1024u * 1024u;

    template <std::size_t Width, typename T>
    void Scalar(
      const T& value
    )
    {
      static_assert(Width <= sizeof(T));
      if (kBufferBytes - mUsed < Width) {
        Flush();
      }
      std::memcpy(mBuffer.get() + mUsed, &value, Width);
      mUsed += Width;
    }

    void Put(
      const void* const bytes,
      const std::size_t byteCount
    )
    {
      if (kBufferBytes - mUsed < byteCount) {
        Flush();
        if (byteCount >= kBufferBytes) {
          if (!Emit(bytes, byteCount)) {
            ThrowSerializationError("nowrite");
          }
          return;
        }
      }
      if (byteCount != 0u) {
        std::memcpy(mBuffer.get() + mUsed, bytes, byteCount);
        mUsed += byteCount;
      }
    }

    void Flush()
    {
      const std::size_t used = mUsed;
      mUsed = 0u;
      if (used != 0u && !Emit(mBuffer.get(), used)) {
        ThrowSerializationError("nowrite");
      }
    }

    [[nodiscard]] bool Emit(
      const void* const bytes,
      const std::size_t byteCount
    )
    {
      if (mSink != nullptr) {
        return mSink->Write(bytes, byteCount);
      }
      return byteCount == 0u || std::fwrite(bytes, byteCount, 1u, mFile.get()) == 1u;
    }

    std::shared_ptr<std::FILE> mFile;
    scfa::WriteArchiveSink* mSink = nullptr;
    std::unique_ptr<char[]> mBuffer;
    std::size_t mUsed = 0u;
    TrackedPointerIndex mIndex;
  };

} // namespace

/**
 * Initializes write-archive map bookkeeping and refreshes global serializer
 * helper registrations used by reflection save lanes.
 */
WriteArchive::WriteArchive()
  : mRefCounts()
  , mObjRefs()
{
  SerHelperBase::InitNewHelpers();
}

/**
 * Destroys write-archive bookkeeping state.
 */
WriteArchive::~WriteArchive() = default;

/**
 * Reads one numeric lane from a legacy value payload and forwards it to
 * `WriteFloat`.
 */
WriteArchive* WriteArchive::WriteValue(
  const void* const valueLane,
  const int /*unusedTag*/
)
{
  const auto* const value = static_cast<const LegacyValueFloatLane*>(valueLane);
  WriteFloat(platform::NanFromPc(value->number)); // WriteFloat takes it as the engine holds one
  return this;
}

/**
 * Wraps one Lua `lua_State*` pointer lane into an `RRef` and forwards it as
 * one unowned tracked pointer entry with caller-provided owner context.
 */
WriteArchive* WriteArchive::WriteTThread(
  lua_State* const threadState,
  const RRef& ownerRef
)
{
  RRef objectRef{};
  objectRef = scfa::MakeRRef<lua_State>(threadState);
  WriteRawPointer(this, objectRef, TrackedPointerState::Unowned, ownerRef);
  return this;
}

/**
 * Wraps one Lua `TString*` pointer lane into an `RRef` and forwards it as one
 * unowned tracked pointer entry with caller-provided owner context.
 */
WriteArchive* WriteArchive::WriteTString(
  TString* const value,
  const RRef& ownerRef
)
{
  RRef objectRef{};
  objectRef = scfa::MakeRRef<TString>(value);
  WriteRawPointer(this, objectRef, TrackedPointerState::Unowned, ownerRef);
  return this;
}

/**
 * Wraps one Lua `Table*` pointer lane into an `RRef` and forwards it as one
 * unowned tracked pointer entry with caller-provided owner context.
 */
WriteArchive* WriteArchive::WriteTTable(
  Table* const table,
  const RRef& ownerRef
)
{
  RRef objectRef{};
  objectRef = scfa::MakeRRef<Table>(table);
  WriteRawPointer(this, objectRef, TrackedPointerState::Unowned, ownerRef);
  return this;
}

/**
 * Wraps one Lua `LClosure*` pointer lane into an `RRef` and forwards it as
 * one unowned tracked pointer entry with caller-provided owner context.
 */
WriteArchive* WriteArchive::WriteFunction(
  LClosure* const closure,
  const RRef& ownerRef
)
{
  RRef objectRef{};
  objectRef = scfa::MakeRRef<LClosure>(closure);
  WriteRawPointer(this, objectRef, TrackedPointerState::Unowned, ownerRef);
  return this;
}

/**
 * Wraps one Lua `Udata*` pointer lane into an `RRef` and forwards it as one
 * unowned tracked pointer entry with caller-provided owner context.
 */
WriteArchive* WriteArchive::WriteUserdata(
  Udata* const userdata,
  const RRef& ownerRef
)
{
  RRef objectRef{};
  objectRef = scfa::MakeRRef<Udata>(userdata);
  WriteRawPointer(this, objectRef, TrackedPointerState::Unowned, ownerRef);
  return this;
}

/**
 * Wraps one Lua `CClosure*` pointer lane into an `RRef` and forwards it as
 * one unowned tracked pointer entry with caller-provided owner context.
 */
WriteArchive* WriteArchive::WriteCFunction(
  CClosure* const closure,
  const RRef& ownerRef
)
{
  RRef objectRef{};
  objectRef = scfa::MakeRRef<CClosure>(closure);
  WriteRawPointer(this, objectRef, TrackedPointerState::Unowned, ownerRef);
  return this;
}

/**
 * Emits a type-handle table reference or introduces a new type handle.
 */
void WriteArchive::WriteRefCounts(
  const RType* const type
)
{
  const std::uint64_t place = (reinterpret_cast<std::uintptr_t>(type) * 0x9E3779B97F4A7C15ull) >> 58u;
  RecentType& recent = mRecentTypes[static_cast<std::size_t>(place)];
  if (type != nullptr && recent.type == type) { // no type at all stops below, as before
    WriteInt(recent.number);
    return;
  }

  const fa::map<const RType*, int>::iterator it = mRefCounts.find(type);
  if (it == mRefCounts.end()) {
    WriteInt(-1);
    fa::string typeName(type->GetName());
    WriteString(&typeName);
    WriteInt(type->version_);
    recent = {type, static_cast<int>(mRefCounts.size())};
    (void)mRefCounts.insert({type, recent.number});
    return;
  }

  recent = {type, it->second};
  WriteInt(it->second);
}

/**
 * Writes one typed object payload using reflection serializer callbacks.
 */
void WriteArchive::Write(
  const RType* const type,
  const void* const object,
  const RRef& ownerRef
)
{
  if (!type->serSaveFunc_) {
    const RIndexed* pointerType = type->IsPointer();
    if (pointerType) {
      const RRef pointerRef = pointerType->SubscriptIndex(const_cast<void*>(object), 0);
      WriteRawPointer(this, pointerRef, TrackedPointerState::Unowned, ownerRef);
      return;
    }

    ThrowSerializationError(STR_Printf(
      "Error while writing out the archive: found an object of type \"%s\", and no serializer to write it.",
      SafeTypeName(type)
    ));
  }

  WriteMarker(std::to_underlying(ArchiveToken::ObjectStart));
  WriteRefCounts(type);
  type->serSaveFunc_(this, const_cast<void*>(object), type->version_, const_cast<RRef*>(&ownerRef));
  WriteMarker(std::to_underlying(ArchiveToken::ObjectTerminator));
}

/**
 * Pre-registers one non-null object pointer into the tracked-pointer map so
 * nested writes can emit `ExistingPointer` references to that object.
 */
WriteArchive& WriteArchive::PreCreatedPtr(
  const RRef& objectRef
)
{
  if (!objectRef.mObj) {
    ThrowSerializationError("Error while writing the archive: pre-created pointers may never be NULL.");
  }

  const bool known = mFastObjRefs != nullptr ? mFastObjRefs->Find(objectRef) != nullptr : mObjRefs.contains(objectRef);
  if (known) {
    ThrowSerializationError(
      "Error while writing the archive: pre-created pointer can't be registered since it was serialized before."
    );
  }

  WriteArchive::TrackedPointerRecord record{};
  record.index = static_cast<int>(mFastObjRefs != nullptr ? mFastObjRefs->Size() : mObjRefs.size());
  record.ownership = TrackedPointerState::Owned;
  if (mFastObjRefs != nullptr) {
    (void)mFastObjRefs->Insert(objectRef, record);
  } else {
    (void)mObjRefs.insert({objectRef, record});
  }
  return *this;
}

/**
 * Finalizes section ownership checks and clears pointer/type bookkeeping. iterative-left subtree teardown (matches
 * `destroy_subtree` in RbTree.h: `destroy_subtree(n->right); n = n->left; free_node(...)`).
 */
void WriteArchive::EndSection(
  const bool skipOwnershipValidation
)
{
  if (mFastObjRefs != nullptr) {
    for (std::uint32_t index = 0u; !skipOwnershipValidation && index < mFastObjRefs->Size(); ++index) {
      const TrackedPointerIndex::Entry& entry = mFastObjRefs->At(index);
      if (entry.record.ownership == TrackedPointerState::Unowned) {
        ThrowSerializationError(STR_Printf(
          "Error while creating archive: nobody claimed ownership of %s %p",
          SafeTypeName(entry.key.mType),
          static_cast<const void*>(entry.key.mObj)
        ));
      }
    }
    mFastObjRefs->Clear();
  }

  if (!skipOwnershipValidation) {
    for (TrackedPointerMap::const_iterator it = mObjRefs.begin(); it != mObjRefs.end(); ++it) {
      if (it->second.ownership == TrackedPointerState::Unowned) {
        ThrowSerializationError(STR_Printf(
          "Error while creating archive: nobody claimed ownership of %s %p",
          SafeTypeName(it->first.mType),
          static_cast<const void*>(it->first.mObj)
        ));
      }
    }
  }

  mRefCounts.clear();
  mRecentTypes.fill({});
  mObjRefs.clear();
}

/**
 * Closes active archive section by delegating to EndSection(false).
 */
void WriteArchive::Close()
{
  EndSection(false);
}

/**
 * Allocates one file-backed concrete `WriteArchive` (BinaryWriteArchive) bound
 * to the given stdio stream for save/load serializers.
 */
WriteArchive* scfa::CreateBinaryWriteArchive(
  const std::shared_ptr<std::FILE>& file
)
{
  return new BinaryWriteArchive(file);
}

WriteArchive* scfa::CreateFastBinaryWriteArchive(
  const std::shared_ptr<std::FILE>& file
)
{
  return new FastBinaryWriteArchive(file);
}

WriteArchive* scfa::CreateFastBinaryWriteArchive(
  WriteArchiveSink& sink
)
{
  return new FastBinaryWriteArchive(sink);
}

/**
 * Creates one text-backed concrete `WriteArchive` bound to an output stream.
 */
WriteArchive* scfa::CreateTextWriteArchive(
  const std::shared_ptr<std::ostream>& stream
)
{
  return new TextWriteArchive(stream);
}
