// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "ReadArchive.h"

#include <utility>
#include <cstdint>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <istream>
#include <limits>
#include <sstream>
#include <string>
#include <string_view>

#include "platform/NanSign.h"

#include "scfa/core/containers/String.h"

#include <memory>
#include "scfa/core/reflection/Reflection.h"
#include "scfa/core/utils/SharedPtrUtils.h"
#include "scfa/core/reflection/SerializationError.h"
#include "moho/ai/CAiAttackerImpl.h"
#include "moho/ai/CAiPathFinder.h"
#include "moho/ai/CAiPathNavigator.h"
#include "moho/ai/CAiPathSpline.h"
#include "moho/ai/CAiPersonality.h"
#include "moho/ai/CAiBrain.h"
#include "moho/ai/EAiResult.h"
#include "moho/ai/IAiAttacker.h"
#include "moho/ai/IAiBuilder.h"
#include "moho/ai/IAiCommandDispatch.h"
#include "moho/ai/IAiFormationDB.h"
#include "moho/ai/IAiNavigator.h"
#include "moho/ai/IAiReconDB.h"
#include "moho/ai/IAiSiloBuild.h"
#include "moho/ai/IAiTransport.h"
#include "moho/ai/IFormationInstance.h"
#include "moho/animation/CAniActor.h"
#include "moho/animation/CAniPose.h"
#include "moho/animation/IAniManipulator.h"
#include "moho/ai/IAiSteering.h"
#include "moho/audio/CSndParams.h"
#include "moho/audio/HSound.h"
#include "moho/audio/ISoundManager.h"
#include "moho/collision/CColPrimitiveBase.h"
#include "moho/command/CCommandDb.h"
#include "moho/entity/Entity.h"
#include "moho/entity/Motor.h"
#include "moho/entity/EntityDb.h"
#include "moho/entity/Shield.h"
#include "moho/entity/REntityBlueprint.h"
#include "moho/entity/PositionHistory.h"
#include "moho/entity/intel/CIntel.h"
#include "moho/entity/intel/CIntelPosHandle.h"
#include "moho/entity/CTextureScroller.h"
#include "moho/effects/rendering/IEffect.h"
#include "moho/effects/rendering/IEffectManager.h"
#include "moho/misc/CEconomyEvent.h"
#include "moho/misc/Listener.h"
#include "moho/misc/StatItem.h"
#include "moho/resource/blueprints/RProjectileBlueprint.h"
#include "moho/sim/ReconBlip.h"
#include "moho/render/CDecalBuffer.h"
#include "moho/render/CDecalHandle.h"
#include "moho/sim/CArmyStats.h"
#include "moho/sim/CEconStorage.h"
#include "moho/sim/CPlatoon.h"
#include "moho/sim/CSquad.h"
#include "moho/sim/COGrid.h"
#include "moho/sim/CInfluenceMap.h"
#include "moho/sim/CRandomStream.h"
#include "moho/sim/RRuleGameRules.h"
#include "moho/sim/Sim.h"
#include "moho/sim/SimArmy.h"
#include "moho/sim/STIMap.h"
#include "moho/sim/SPhysConstants.h"
#include "moho/sim/SPhysBody.h"
#include "moho/task/CCommandTask.h"
#include "moho/task/CTask.h"
#include "moho/task/CTaskEvent.h"
#include "moho/resource/CParticleTexture.h"
#include "moho/resource/blueprints/RMeshBlueprint.h"
#include "moho/resource/blueprints/REmitterBlueprint.h"
#include "moho/resource/blueprints/RTrailBlueprint.h"
#include "moho/resource/blueprints/RUnitBlueprint.h"
#include "moho/path/IPathTraveler.h"
#include "moho/path/PathTables.h"
#include "moho/task/CTaskThread.h"
#include "moho/unit/CUnitCommand.h"
#include "moho/unit/CUnitCommandQueue.h"
#include "moho/unit/CUnitMotion.h"
#include "moho/unit/core/IUnit.h"
#include "moho/unit/core/Unit.h"
#include "moho/unit/core/UnitWeapon.h"
#include "moho/unit/tasks/CAcquireTargetTask.h"
#include "moho/unit/tasks/CFireWeaponTask.h"
#include "String.h"
#include "lua/LuaObject.h"
#include "platform/NumberText.h"
#include "platform/OpenFile.h"

using namespace scfa;

namespace
{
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

  [[nodiscard]] scfa::RType* CachedListenerNavPathType()
  {
    static scfa::RType* cached = nullptr;
    if (!cached) {
      constexpr const char* kTypeNames[] = {
        "Moho::Listener<Moho::NavPath const &>",
        "Listener<Moho::NavPath const &>",
        "Moho::Listener<Moho::SNavPath const &>",
        "Listener<Moho::SNavPath const &>",
      };
      for (const char* const typeName : kTypeNames) {
        cached = scfa::REF_FindTypeNamed(typeName);
        if (cached) {
          break;
        }
      }

      if (!cached) {
        cached = scfa::LookupRType(typeid(moho::Listener<const moho::SNavPath&>));
      }
    }
    return cached;
  }

  // Per-type reflected upcasts. Each of these is a distinct function that the
  // ReadPointerOwned_* readers call rather than open-coding
  // the REF_UpcastPtr sequence; they lazily resolve the target RType, upcast
  // the reference, and hand back the pointee (null when the runtime type does
  // not derive from the requested one, which the caller turns into an error).

  // Reflected per-type upcasts. Each of these is its own function that the
  // corresponding reader calls, rather than open-coding the REF_UpcastPtr
  // sequence at the call site.

  /**
   * Upcasts one reflected reference to `moho::CParticleTexture`, returning null when
   * the reference does not denote that type.
   */
  [[nodiscard]] moho::CParticleTexture* UpcastToCParticleTexture(
    const scfa::RRef& source
  )
  {
    const scfa::RRef upcast = scfa::REF_UpcastPtr(source, scfa::RTypeOf<moho::CParticleTexture>());
    return static_cast<moho::CParticleTexture*>(upcast.mObj);
  }

  class BinaryReadArchive final : public scfa::ReadArchive
  {
  public:
    explicit BinaryReadArchive(
      const std::shared_ptr<std::FILE>& file
    )
      : mFile(file)
      , mCachedFile(file.get())
    {}

    /**
     * Runs non-deleting teardown for one binary-read archive lane, releasing
     * file shared-owner state before base `ReadArchive` destruction.
     */
    ~BinaryReadArchive() override = default;

    /**
     * Reads one contiguous byte range from the backing FILE and throws
     * serialization failure on EOF/read errors.
     */
    void ReadBytes(
      void* const bytes,
      const size_t byteCount
    ) override
    {
      // A failed fread throws "eof" at the end of the stream and "noread" on a
      // stream error.
      //
      // A short read with NEITHER flag set falls out of the branch and
      // returns normally - it is not an error. A zero-length read is not
      // special-cased either: `fread(p, 0, 1, f)` returns 0, so at EOF a
      // 0-byte read throws "eof" here. Both behaviours were lost to an
      // earlier defensive rewrite (null guards, an early return on
      // `byteCount == 0`, and an unconditional throw) that this restores.
      if (std::fread(bytes, byteCount, 1, mCachedFile) == 1) {
        return;
      }

      if (std::feof(mCachedFile) != 0) {
        ThrowSerializationError("eof");
      }

      if (std::ferror(mCachedFile) != 0) {
        ThrowSerializationError("noread");
      }
    }

    /**
     * Reads one length-prefixed string payload by first loading a 32-bit byte
     * count, resizing the destination string, and then reading raw bytes.
     */
    void ReadString(
      fa::string* const out
    ) override
    {
      unsigned int byteCount = 0;
      ReadInt2(&byteCount);
      CheckCount(byteCount);

      const size_t currentSize = out->size();
      if (byteCount > currentSize) {
        std::string resized = out->to_std();
        resized.resize(byteCount, '\0');
        out->assign_owned(std::string_view(resized.data(), resized.size()));
      } else {
        out->erase(byteCount);
      }

      if (byteCount != 0U) {
        ReadBytes(out->raw_data_mut_unsafe(), byteCount);
      }
    }

    void ReadFloat(
      float* const value
    ) override
    {
      ReadFloat2(value);
      *value = platform::NanFromPc(*value);
    }

    /**
     * Reads one 64-bit primitive lane used by this archive vtable slot.
     */
    void ReadUInt64(
      std::uint64_t* const value
    ) override
    {
      ReadUInt642(value);
    }

    /**
     * Reads one signed 64-bit primitive lane from the stream.
     */
    void ReadInt64(
      __int64* const value
    ) override
    {
      ReadInt642(value);
    }

    /**
     * Reads one unsigned long lane from the stream.
     *
     * GUARDED(sim-parity): a long takes four bytes in a file.
     * - **Place:**
     *   https://github.com/Draiget/scfa-re/blob/master/docs/platforms/data/types-and-layout.md#long-in-a-file
     * - **Differs:** long has 8 bytes on 64-bit Linux, macOS and Android, 4 on Windows.
     * - **Right:** 4 bytes, as the original game's files.
     * - **Use:** ReadLong, ReadULong, WriteLong and WriteULong.
     * - **Never:** as many bytes as sizeof(long) says.
     * - **Test:** ScfaBinaryArchive.PrimitivesHaveTheirDocumentedBytes, ScfaBinaryArchive.PrimitivesReadBack
     */
    void ReadULong(
      unsigned long* const value
    ) override
    {
      // The archive's long is 32 bits. Read it as such and widen, so an LP64 `unsigned long`
      // (Linux) gets all of its bytes set (plan WPL.6, C3); on Windows the two types are the
      // same.
      std::uint32_t stored = 0;
      ReadULong2(&stored);
      *value = static_cast<unsigned long>(stored);
    }

    /**
     * Reads one signed long lane from the stream.
     */
    void ReadLong(
      long* const value
    ) override
    {
      // 32 bits in the archive, sign-extended into an LP64 `long` (see ReadULong).
      std::int32_t stored = 0;
      ReadLong2(&stored);
      *value = static_cast<long>(stored);
    }

    /**
     * Thunk lane that forwards 32-bit primitive reads to `ReadInt2`.
     */
    void ReadUInt(
      unsigned int* const value
    ) override
    {
      ReadInt2(value);
    }

    /**
     * Thunk lane forwarding signed 32-bit reads to `ReadUInt2`.
     */
    void ReadInt(
      int* const value
    ) override
    {
      ReadUInt2(value);
    }

    /**
     * Reads one unsigned 16-bit primitive lane from the stream.
     */
    void ReadUShort(
      unsigned short* const value
    ) override
    {
      ReadUShort2(value);
    }

    /**
     * Reads one signed 16-bit primitive lane from the stream.
     */
    void ReadShort(
      short* const value
    ) override
    {
      ReadShort2(value);
    }

    /**
     * Reads one unsigned byte lane through the shared one-byte read helper.
     */
    void ReadUByte(
      unsigned __int8* const value
    ) override
    {
      ReadUByte2(value);
    }

    /**
     * Reads one signed byte lane through the shared one-byte read helper.
     */
    void ReadByte(
      __int8* const value
    ) override
    {
      ReadByte2(value);
    }

    /**
     * Thunk lane forwarding bool reads to `ReadBool2`.
     */
    void ReadBool(
      bool* const value
    ) override
    {
      ReadBool2(value);
    }

    /**
     * Reads one marker byte and maps lexical archive tokens (`} N 0 * {`) to
     * runtime `ArchiveToken` integers; throws on unknown marker bytes.
     */
    int NextMarker() override
    {
      signed char marker = 0;
      ReadBool2(&marker);

      switch (marker) {
      case '}':
        return std::to_underlying(ArchiveToken::ObjectTerminator);
      case 'N':
        return std::to_underlying(ArchiveToken::NewObjectToken);
      case '0':
        return std::to_underlying(ArchiveToken::NullPointerToken);
      case '*':
        return std::to_underlying(ArchiveToken::ExistingPointerToken);
      case '{':
        return std::to_underlying(ArchiveToken::ObjectStart);
      default:
        ThrowSerializationError(
          STR_Printf("Error while reading archive: wrong marker token 0x%02x", static_cast<int>(marker))
        );
      }
    }

    std::uint64_t BytesLeft() override
    {
      const std::optional<std::uint64_t> left = platform::BytesLeft(mCachedFile);
      return left ? *left : ReadArchive::BytesLeft();
    }

  private:
    /**
     * Reads one byte lane from the backing FILE and throws `SerializationError("eof")`/`SerializationError("noread")`
     * on stream failure states.
     */
    void ReadBool2(
      void* const outValue
    )
    {
      std::FILE* const file = mCachedFile;
      if (std::fread(outValue, 1u, 1u, file) != 1) {
        if (std::feof(file) != 0) {
          ThrowSerializationError("eof");
        }

        if (std::ferror(file) != 0) {
          ThrowSerializationError("noread");
        }
      }
    }

    /**
     * One-byte signed lane helper used by `ReadByte`.
     */
    void ReadByte2(
      void* const outValue
    )
    {
      ReadBool2(outValue);
    }

    /**
     * One-byte unsigned lane helper used by `ReadUByte`.
     */
    void ReadUByte2(
      void* const outValue
    )
    {
      ReadBool2(outValue);
    }

    /**
     * Two-byte signed lane helper used by `ReadShort`.
     */
    void ReadShort2(
      void* const outValue
    )
    {
      ReadBytes(static_cast<char*>(outValue), sizeof(short));
    }

    /**
     * Two-byte unsigned lane helper used by `ReadUShort`.
     */
    void ReadUShort2(
      void* const outValue
    )
    {
      ReadBytes(static_cast<char*>(outValue), sizeof(unsigned short));
    }

    /**
     * Reads one 32-bit lane directly from the backing FILE and throws
     * `SerializationError("eof")`/`SerializationError("noread")` on stream failure states.
     */
    void ReadUInt2(
      void* const outValue
    )
    {
      std::FILE* const file = mCachedFile;
      if (std::fread(outValue, 4u, 1u, file) != 1) {
        if (std::feof(file) != 0) {
          ThrowSerializationError("eof");
        }

        if (std::ferror(file) != 0) {
          ThrowSerializationError("noread");
        }
      }
    }

    /**
     * Thunk lane forwarding 32-bit primitive reads to `ReadUInt2`.
     */
    void ReadInt2(
      void* const outValue
    )
    {
      ReadUInt2(outValue);
    }

    /**
     * Signed long lane helper used by `ReadLong`.
     */
    void ReadLong2(
      void* const outValue
    )
    {
      ReadUInt2(outValue);
    }

    /**
     * Unsigned long lane helper used by `ReadULong`.
     */
    void ReadULong2(
      void* const outValue
    )
    {
      ReadUInt2(outValue);
    }

    /**
     * Signed 64-bit lane helper used by `ReadInt64`.
     */
    void ReadInt642(
      void* const outValue
    )
    {
      ReadBytes(static_cast<char*>(outValue), sizeof(__int64));
    }

    /**
     * 64-bit lane helper used by the vtable slot as `ReadUInt64`.
     */
    void ReadUInt642(
      void* const outValue
    )
    {
      ReadBytes(static_cast<char*>(outValue), sizeof(unsigned __int64));
    }

    /**
     * 32-bit float lane helper used by `ReadFloat`.
     */
    void ReadFloat2(
      void* const outValue
    )
    {
      ReadBytes(static_cast<char*>(outValue), sizeof(float));
    }

    /**
     * `scfa::CreateBinaryReadArchive` allocates 0x44 and sets three members in
     * this order: the shared owner's `px` and `pn.pi_`, then
     * a plain duplicate of the same handle. Every read slot
     * dereferences that duplicate rather than the smart pointer --
     * `BinaryReadArchive::ReadBytes` is `fread(..., this->str)`, and its
     * `feof`/`ferror` retries use it too. Keeping it is what makes this class
     * 0x44 rather than 0x40.
     */
    std::shared_ptr<std::FILE> mFile;
    std::FILE* mCachedFile = nullptr;
  };

  class TextReadArchive : public scfa::ReadArchive
  {
  public:
    /**
     * Runs `scfa::ReadArchive` base construction, installs the `TextReadArchive` vtable.
     */
    explicit TextReadArchive(
      const std::shared_ptr<std::istream>& stream
    )
      : mStream(stream)
      , mCachedStream(stream.get())
    {
      mCachedStream->clear();
    }

    /**
     * Releases the stream shared-owner lane and then runs `scfa::ReadArchive`
     * base destruction.
     */
    ~TextReadArchive() override = default;

    /**
     * Extracts one unsigned 64-bit token from the text stream lane.
     */
    void ReadUInt64(
      std::uint64_t* const value
    ) override
    {
      (*mCachedStream) >> *value;
    }

    /**
     * Extracts one signed 64-bit token from the text stream lane.
     */
    void ReadInt64(
      __int64* const value
    ) override
    {
      (*mCachedStream) >> *value;
    }

    /**
     * Extracts one unsigned long token from the text stream lane.
     */
    void ReadULong(
      unsigned long* const value
    ) override
    {
      auto read = static_cast<std::uint32_t>(*value); // 32 bits, as in the binary archive
      (*mCachedStream) >> read;
      *value = read;
    }

    /**
     * Extracts one signed long primitive from the text stream lane.
     */
    void ReadLong(
      long* const value
    ) override
    {
      auto read = static_cast<std::int32_t>(*value); // 32 bits, as in the binary archive
      (*mCachedStream) >> read;
      *value = read;
    }

    /**
     * Extracts one unsigned 32-bit primitive from the text stream lane.
     */
    void ReadUInt(
      unsigned int* const value
    ) override
    {
      (*mCachedStream) >> *value;
    }

    /**
     * Extracts one signed 32-bit primitive from the text stream lane.
     */
    void ReadInt(
      int* const value
    ) override
    {
      (*mCachedStream) >> *value;
    }

    /**
     * Extracts one unsigned 16-bit primitive from the text stream lane.
     */
    void ReadUShort(
      unsigned short* const value
    ) override
    {
      (*mCachedStream) >> *value;
    }

    /**
     * Extracts one signed 16-bit primitive from the text stream lane.
     */
    void ReadShort(
      short* const value
    ) override
    {
      (*mCachedStream) >> *value;
    }

    /**
     * Reads one integer token from the text stream and truncates it to the low
     * unsigned-byte lane.
     */
    void ReadUByte(
      unsigned __int8* const value
    ) override
    {
      int parsedValue = 0;
      (*mCachedStream) >> parsedValue;
      *value = static_cast<unsigned __int8>(parsedValue);
    }

    /**
     * Reads one integer token from the text stream and truncates it to the low
     * signed-byte lane.
     */
    void ReadByte(
      __int8* const value
    ) override
    {
      int parsedValue = 0;
      (*mCachedStream) >> parsedValue;
      *value = static_cast<__int8>(parsedValue);
    }

    /**
     * Extracts one bool token from the text archive stream lane.
     */
    void ReadBool(
      bool* const value
    ) override
    {
      (*mCachedStream) >> *value;
    }

    /**
     * Reads `byteCount` raw bytes from the text stream, one whitespace-separated
     * hexadecimal token per byte.
     */
    void ReadBytes(
      void* const data,
      const size_t byteCount
    ) override
    {
      auto* const bytes = static_cast<char*>(data);
      std::istream& stream = *mCachedStream;
      std::string token;
      for (size_t index = 0; index < byteCount; ++index) {
        stream >> token;
        bytes[index] = static_cast<char>(scfa::STR_Xtoi(token.c_str()));
      }
    }

    /**
     * Reads one float token; the sentinel text "1.#INF" decodes to +infinity,
     * otherwise the token is parsed as a floating-point value.
     */
    void ReadFloat(
      float* const value
    ) override
    {
      std::istream& stream = *mCachedStream;
      std::string token;
      stream >> token;
      if (token.empty()) {
        return; // the archive ended: the old value stays
      }
      if (token != "1.#INF") {
        *value = platform::ReadFloat(token.c_str()); // 0 for a text that is no number
      } else {
        *value = std::numeric_limits<float>::infinity();
      }
    }

    /**
     * Parses one double-quoted string primitive, decoding backslash escapes (`\n`, `\t`, `\"`, `\\`, and up to 3-digit
     * octal `\NNN`) into `out`. Throws SerializationError on a malformed or truncated primitive.
     */
    void ReadString(
      fa::string* const out
    ) override
    {
      std::istream& stream = *mCachedStream;
      stream >> std::ws;
      if (stream.get() != '"') {
        ThrowSerializationError("Error while reading the archive: bad string primitive.");
      }

      std::string decoded;
      int ch = stream.get();
      if (ch == std::char_traits<char>::eof()) {
        ThrowSerializationError("Error while reading the archive: bad string primitive.");
      }

      while (ch != '"') {
        if (ch == '\\') {
          const int escape = stream.get();
          switch (escape) {
          case 'n':
            decoded.push_back('\n');
            break;
          case 't':
            decoded.push_back('\t');
            break;
          case '"':
            decoded.push_back('"');
            break;
          case '\\':
            decoded.push_back('\\');
            break;
          default: {
            if (escape < '0' || escape > '7') {
              ThrowSerializationError("Error while reading the archive: bad string primitive.");
            }
            int octalValue = escape - '0';
            int extraDigits = 0;
            while (true) {
              const int next = stream.get();
              if (next < '0' || next > '7') {
                stream.putback(static_cast<char>(next));
                decoded.push_back(static_cast<char>(octalValue));
                break;
              }
              octalValue = octalValue * 8 + (next - '0');
              if (++extraDigits >= 2) {
                decoded.push_back(static_cast<char>(octalValue));
                break;
              }
            }
            break;
          }
          }
        } else {
          decoded.push_back(static_cast<char>(ch));
        }

        ch = stream.get();
        if (ch == std::char_traits<char>::eof()) {
          ThrowSerializationError("Error while reading the archive: bad string primitive.");
        }
      }

      out->assign_owned(std::string_view(decoded.data(), decoded.size()));
    }

    /**
     * Reads one section-marker token from the text stream and maps it to the archive marker code (`N`=1, `0`=2, `*`=3,
     * `{`=4, `}`=0); throws on any other character.
     */
    int NextMarker() override
    {
      std::istream& stream = *mCachedStream;
      char marker = 0;
      stream >> marker;
      switch (marker) {
      case 'N':
        return 1;
      case '0':
        return 2;
      case '*':
        return 3;
      case '{':
        return 4;
      case '}':
        return 0;
      default:
        ThrowSerializationError(
          scfa::STR_Printf("Error while reading archive: wrong marker token 0x%02x", marker).c_str()
        );
      }
    }

    /**
     * The ctor fills three lanes in declaration order: the shared owner's `px`
     * and `pn.pi_`, then a plain duplicate of the same handle. Every read slot
     * dereferences that duplicate rather than the
     * smart pointer -- exactly as the sibling `BinaryReadArchive` caches its
     * `std::FILE*`. Keeping it is what makes this class 0x44 rather than 0x40,
     * which is the size `CreateTextReadArchive` allocates.
     */
    std::shared_ptr<std::istream> mStream;
    std::istream* mCachedStream = nullptr;
  };

  /**
   * Appends one reflected `TypeHandle` lane to the archive-local handle table,
   * preserving the in-capacity fast path and vector-growth fallback behavior.
   */
  TypeHandle* AppendTypeHandle(
    fa::vector<TypeHandle>& typeHandles,
    const TypeHandle& handle
  )
  {
    const std::size_t insertIndex = typeHandles.size();
    typeHandles.push_back(handle);
    return &typeHandles[insertIndex];
  }
} // namespace

/**
 * Heap-allocates and constructs one `TextReadArchive` bound to the given input stream, returning it through the
 * polymorphic `scfa::ReadArchive*` factory interface. Returns `nullptr` if allocation fails.
 */
ReadArchive* scfa::CreateTextReadArchive(
  const std::shared_ptr<std::istream>& stream
)
{
  // The allocation size comes from sizeof(TextReadArchive) now that the class
  // declares its own stream lanes.
  return new TextReadArchive(stream);
}

/**
 * Initializes read-archive type/pointer tracking lanes and refreshes global
 * serializer helper registrations used by reflection load paths.
 */
ReadArchive::ReadArchive()
  : mTypeHandles()
  , mTrackedPtrs()
  , mNullTrackedPointer{}
{
  SerHelperBase::InitNewHelpers();
}

/**
 * Destroys read-archive bookkeeping state.
 */
ReadArchive::~ReadArchive() = default;

std::uint64_t ReadArchive::BytesLeft()
{
  return std::numeric_limits<std::uint64_t>::max();
}

void ReadArchive::CheckCount(
  const std::int64_t count
)
{
  // Every item takes a byte at least. Asking the file costs a system call, so short lists are left to the reads.
  constexpr std::int64_t kShortList = 4096;
  if (count < 0 || (count > kShortList && static_cast<std::uint64_t>(count) > BytesLeft())) {
    ThrowSerializationError("State check did not pass: a list is longer than the archive");
  }
}

void ReadArchive::ReadCount(
  unsigned int* const outCount
)
{
  ReadUInt(outCount);
  CheckCount(*outCount);
}

/**
 * Reads or resolves reflected type/version handle from archive token stream.
 */
TypeHandle ReadArchive::ReadTypeHandle()
{
  int index = 0;
  ReadInt(&index);

  if (index == -1) {
    fa::string typeName;
    ReadString(&typeName);

    RType* type = REF_FindTypeNamed(typeName.c_str());
    if (!type) {
      ThrowSerializationError(STR_Printf("Unknown type: \"%s\"", typeName.c_str()));
    }

    int version = 0;
    ReadInt(&version);

    TypeHandle handle{};
    handle.type = type;
    handle.version = version;
    static_cast<void>(AppendTypeHandle(mTypeHandles, handle));
    return handle;
  }

  if (index < 0 || static_cast<size_t>(index) >= mTypeHandles.size()) {
    ThrowSerializationError(STR_Printf(
      "Error while reading the archive: found a reference to type number%d, yet only %d types were declared.",
      index,
      static_cast<int>(mTypeHandles.size())
    ));
  }

  return mTypeHandles[static_cast<size_t>(index)];
}

/**
 * Reads one typed object payload using reflection serializer callbacks.
 */
void ReadArchive::Read(
  const RType* const type,
  void* const object,
  const RRef& ownerRef
)
{
  if (!type->serLoadFunc_) {
    const RIndexed* pointerType = type->IsPointer();
    if (pointerType) {
      const TrackedPointerInfo tracked = ReadRawPointer(this, ownerRef);
      RRef source{};
      source.mObj = tracked.object;
      source.mType = tracked.type;
      pointerType->AssignPointer(object, source);
      return;
    }

    ThrowSerializationError(STR_Printf(
      "Archive read error: found an object of type \"%s\", and there is no loader registered for it.",
      SafeTypeName(type)
    ));
  }

  const int marker = NextMarker();
  if (marker != std::to_underlying(ArchiveToken::ObjectStart)) {
    ArchiveToken tokenCopy = static_cast<ArchiveToken>(marker);
    const RRef tokenRef = RRef_ArchiveToken(&tokenCopy);
    const fa::string tokenLexical = tokenRef.mType ? tokenRef.GetLexical() : STR_Printf("%d", marker);
    ThrowSerializationError(STR_Printf(
      "Error while reading the archive: wanted to see an OBJECT_START token that starts a \"%s\", but found a %s "
      "instead.",
      SafeTypeName(type),
      tokenLexical.c_str()
    ));
  }

  const TypeHandle handle = ReadTypeHandle();
  if (handle.type != type) {
    ThrowSerializationError(STR_Printf(
      "Archive read failed: found an object of type \"%s\", where one of \"%s\" was expected.",
      SafeTypeName(handle.type),
      SafeTypeName(type)
    ));
  }

  type->serLoadFunc_(this, object, handle.version, const_cast<RRef*>(&ownerRef));

  if (NextMarker() != std::to_underlying(ArchiveToken::ObjectTerminator)) {
    ThrowSerializationError(STR_Printf(
      "Error while reading the archive: data for the object of type \"%s\" ended improperly.", SafeTypeName(type)
    ));
  }
}

/**
 * Reads one tracked pointer lane, enforces `UNOWNED -> SHARED` ownership
 * transition, and upcasts the pointee to `moho::CParticleTexture`.
 */
ReadArchive* ReadArchive::ReadPointer_CParticleTexture(
  moho::CParticleTexture** const outValue,
  const RRef* const ownerRef
)
{
  if (!outValue) {
    return this;
  }

  const RRef owner = ownerRef ? *ownerRef : scfa::RRef{};
  TrackedPointerInfo& tracked = scfa::ReadRawPointer(this, owner);
  if (!tracked.object) {
    *outValue = nullptr;
    return this;
  }

  if (tracked.state == TrackedPointerState::Unowned) {
    tracked.state = TrackedPointerState::Shared;
  }
  if (tracked.state != TrackedPointerState::Shared) {
    ThrowSerializationError("Ownership clash while loading an archive");
  }

  RRef source{};
  source.mObj = tracked.object;
  source.mType = tracked.type;

  *outValue = UpcastToCParticleTexture(source);
  if (!*outValue) {
    const char* const expectedName = SafeTypeName(scfa::RTypeOf<moho::CParticleTexture>());
    const char* const actualName = source.GetTypeName();
    ThrowSerializationError(STR_Printf(
      "Archive read failure: expected a pointer to some object of type \"%s\", but found an object of type \"%s\" "
      "instead",
      expectedName ? expectedName : "CParticleTexture",
      actualName ? actualName : "null"
    ));
  }

  return this;
}

/**
 * Reads one tracked pointer lane and upcasts it to `moho::Listener<const moho::SNavPath&>`, raising
 * `SerializationError` when the pointer is not Listener<NavPath const &>-compatible.
 */
ReadArchive* ReadArchive::ReadPointer_Listener_NavPath(
  moho::Listener<const moho::SNavPath&>** const outValue,
  const RRef* const ownerRef
)
{
  if (!outValue) {
    return this;
  }

  const RRef owner = ownerRef ? *ownerRef : scfa::RRef{};
  const TrackedPointerInfo& tracked = scfa::ReadRawPointer(this, owner);

  RRef source{};
  source.mObj = tracked.object;
  source.mType = tracked.type;
  if (!source.mObj) {
    *outValue = nullptr;
    return this;
  }

  const scfa::RRef upcast = scfa::REF_UpcastPtr(source, CachedListenerNavPathType());
  *outValue = static_cast<moho::Listener<const moho::SNavPath&>*>(upcast.mObj);
  if (*outValue) {
    return this;
  }

  const char* const expectedName = SafeTypeName(CachedListenerNavPathType());
  const char* const actualName = source.GetTypeName();
  ThrowSerializationError(STR_Printf(
    "Archive read failure: expected a pointer to some object of type \"%s\", but found an object of type \"%s\" "
    "instead",
    expectedName ? expectedName : "Listener<NavPath const &>",
    actualName ? actualName : "null"
  ));
  return this;
}

/**
 * Repeatedly reads `Listener<const SNavPath&>` pointers from `archive` and relinks each non-null listener node into the
 * intrusive ring immediately before the broadcaster sentinel `listHead`.
 */
void scfa::ReadAndLinkNavPathListeners(
  ReadArchive* const archive,
  void* const objectPtr,
  int,
  scfa::RRef* const ownerRef
)
{
  auto* const listHead = static_cast<moho::Broadcaster<const moho::SNavPath&>*>(objectPtr);
  if (archive == nullptr || listHead == nullptr) {
    return;
  }

  moho::Listener<const moho::SNavPath&>* listener = nullptr;
  archive->ReadPointer_Listener_NavPath(&listener, ownerRef);
  while (listener != nullptr) {
    listHead->AddListener(listener);
    archive->ReadPointer_Listener_NavPath(&listener, ownerRef);
  }
}

/**
 * Reads one tracked pointer lane, enforces `UNOWNED -> SHARED` ownership
 * transition, and upcasts the pointee to `moho::IFormationInstance`.
 */
ReadArchive* ReadArchive::ReadPointerWeak_IFormationInstance(
  moho::IFormationInstance** const outValue,
  const RRef* const ownerRef
)
{
  if (!outValue) {
    return this;
  }

  const RRef owner = ownerRef ? *ownerRef : scfa::RRef{};
  TrackedPointerInfo& tracked = scfa::ReadRawPointer(this, owner);
  if (!tracked.object) {
    *outValue = nullptr;
    return this;
  }

  if (tracked.state == TrackedPointerState::Unowned) {
    tracked.state = TrackedPointerState::Shared;
  }
  if (tracked.state != TrackedPointerState::Shared) {
    ThrowSerializationError("Ownership clash while loading an archive");
  }

  RRef source{};
  source.mObj = tracked.object;
  source.mType = tracked.type;

  const scfa::RRef upcast = scfa::REF_UpcastPtr(source, scfa::RTypeOf<moho::IFormationInstance>());
  *outValue = static_cast<moho::IFormationInstance*>(upcast.mObj);
  if (!*outValue) {
    const char* const expectedName = SafeTypeName(scfa::RTypeOf<moho::IFormationInstance>());
    const char* const actualName = source.GetTypeName();
    ThrowSerializationError(STR_Printf(
      "Archive read failure: expected a pointer to some object of type \"%s\", but found an object of type \"%s\" "
      "instead",
      expectedName ? expectedName : "IFormationInstance",
      actualName ? actualName : "null"
    ));
  }

  return this;
}

/**
 * Appends one tracked-pointer table lane for an object that already exists
 * at the time its serializer starts reading nested payload.
 */
ReadArchive& ReadArchive::TrackPointer(
  const RRef& objectRef
)
{
  mTrackedPtrs.push_back(TrackedPointerInfo{objectRef.mObj, objectRef.mType, {}, TrackedPointerState::Owned});
  return *this;
}

/**
 * Releases tracked pointer/type-handle section state, including releasing shared control blocks for tracked
 * shared-pointer lanes.
 */
void ReadArchive::EndSection(
  const bool aborted
)
{
  // Objects of a load that broke off have fields nothing was read into, and their destructors use those: they are
  // left alone, as the half-loaded sim is.
  if (!aborted) {
    for (TrackedPointerInfo& tracked : mTrackedPtrs) {
      if (tracked.state == TrackedPointerState::Unowned) {
        RRef{tracked.object, tracked.type}.Delete();
      }
    }
  }

  mTypeHandles.clear();
  mTrackedPtrs.clear();
}

/**
 * Allocates one file-backed concrete `ReadArchive` (BinaryReadArchive) bound to
 * the given stdio stream for save/load serializers.
 */
ReadArchive* scfa::CreateBinaryReadArchive(
  const std::shared_ptr<std::FILE>& file
)
{
  return new BinaryReadArchive(file);
}
