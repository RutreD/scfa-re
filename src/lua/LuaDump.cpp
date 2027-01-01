// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "lua/LuaJoinedOps.h"
#include "lua/LuaUndump.h"

#include <cstddef>
#include <cstdint>

// Every byte this file emits is read back by `LuaLoadChunkHeader` /
// `LuaLoadProtoObject` there, so the two must be read together: a change on one
// side is a format change on both.
//
// The whole family occupies one contiguous run, wedged between a LuaError.cpp
// function and a LuaObject.cpp one. That island is what a separate translation
// unit looks like in the link order, which is why this is its own `.cpp` rather
// than more weight on LuaObject.cpp.
//
// * `LuaLoadChunkHeader` (LuaObject.cpp) reads exactly those two bytes back
//   and folds them into the 0x0501 it demands;
// * there is no `DumpWString` and no `LUA_TWSTRING` case. The constant
//   dispatch is a two-step compare chain - so only `LUA_TNUMBER` and
//   `LUA_TSTRING` carry a payload and every other tag falls through writing
//   nothing.
//
// `lua_Number` is 4 bytes here (this fork builds with `LUA_NUMBER=float`),
// which the header self-test confirms twice over: it declares
// `sizeof(lua_Number)` as 4 and then writes the probe value with a single
// `movss`. This build does not define LUA_NUMBER, so the number lane below is
// spelled `float` explicitly rather than `lua_Number`.

namespace LuaPlus
{
  namespace
  {
    /**
     * Everything the chunk writer threads through its sub-dumpers -
     * upstream's `DumpState`, file-private in `ldump.c` there and here.
     */
    struct DumpState
    {
      lua_State* state;      // DumpState::L
      lua_Chunkwriter write; // DumpState::write
      void* writerData;      // DumpState::data
    };

    /**
     * The four bytes every binary chunk opens with, and the same literal
     * `LuaLoadSignature` matches on the way back in.
     */
    constexpr char kLuaChunkSignature[] = "\x1BLua";

    /**
     * Version and format halves of the word `LuaLoadChunkHeader` rebuilds
     * as `format | (version << 8)` and requires to equal 0x0501.
     */
    constexpr int kLuaChunkVersion = 5;
    constexpr int kLuaChunkFormat = 1;

    /**
     * Instruction field widths, checked byte for byte by the loader's
     * `LuaTestTypeSize(6/8/9/9, ..., "OP"/"A"/"B"/"C")` calls.
     */
    constexpr int kLuaInstructionSizeOp = 6;
    constexpr int kLuaInstructionSizeA = 8;
    constexpr int kLuaInstructionSizeB = 9;
    constexpr int kLuaInstructionSizeC = 9;

    /**
     * Upstream's `TEST_NUMBER`: a multiple of pi big enough that a format
     * mismatch cannot survive the round trip. Held and loaded with `movss`; as
     * a `float` it lands exactly on 31415926, which is the integer the loader
     * compares against.
     *
     * Spelled `float` explicitly: the dump format is 4-byte numbers no matter
     * how `lua_Number` is configured (src/CMakeLists.txt defines
     * LUA_NUMBER=float), and a `lua_Number`-typed dump under a double build
     * wrote 8-byte numbers that `LuaLoadChunkHeader` (it demands 4) rejects.
     */
    constexpr float kLuaNumberFormatProbe = static_cast<float>(3.14159265358979323846e7);

    /**
     * Upstream's `DumpBlock`. Inlined at every use in this build. The sink's return value is discarded - a writer that
     * reports failure does not abort the dump, and `lua_dump` still reports success.
     */
    void LuaDumpBlock(
      const void* const block,
      const std::size_t size,
      DumpState* const dumpState
    )
    {
      (void)(*dumpState->write)(dumpState->state, block, size, dumpState->writerData);
    }

    /**
     * Upstream's `DumpByte`; inlined everywhere.
     */
    void LuaDumpByte(
      const int value,
      DumpState* const dumpState
    )
    {
      const char byteValue = static_cast<char>(value);
      LuaDumpBlock(&byteValue, sizeof(byteValue), dumpState);
    }

    /**
     * Upstream's `DumpInt`; inlined everywhere.
     */
    void LuaDumpInt(
      const int value,
      DumpState* const dumpState
    )
    {
      LuaDumpBlock(&value, sizeof(value), dumpState);
    }

    /**
     * Upstream's `DumpSize`. Same four bytes as `LuaDumpInt`, but kept distinct because the format declares
     * `sizeof(int)` and `sizeof(size_t)` separately and the loader checks both.
     */
    void LuaDumpSize(
      const std::size_t value,
      DumpState* const dumpState
    )
    {
      const std::uint32_t size = static_cast<std::uint32_t>(value);
      LuaDumpBlock(&size, sizeof(size), dumpState);
    }

    /**
     * Upstream's `DumpNumber`; inlined as a `movss` into the scratch slot
     * followed by a 4-byte block write.
     */
    void LuaDumpNumber(
      const float value,
      DumpState* const dumpState
    )
    {
      LuaDumpBlock(&value, sizeof(value), dumpState);
    }

    /**
     * Writes one interned string as a `size_t` byte count followed by that many bytes, the trailing NUL included; a
     * null string writes a zero count and nothing else.
     */
    void LuaDumpString(
      const TString* const string,
      DumpState* const dumpState
    )
    {
      if (string == nullptr) {
        LuaDumpSize(0u, dumpState);
        return;
      }

      const std::size_t size = string->len + 1u; // the trailing NUL travels with it
      LuaDumpSize(size, dumpState);
      LuaDumpBlock(string->str, size, dumpState);
    }

    /**
     * Writes the bytecode stream: the instruction count, then that many
     * 4-byte instructions verbatim.
     */
    void LuaDumpCode(
      const Proto* const prototype,
      DumpState* const dumpState
    )
    {
      LuaDumpInt(prototype->sizecode, dumpState);
      for (int at = 0; at < prototype->sizecode; ++at) {
        const Instruction instruction = lua::joined_ops::Plain(prototype->code[at]);
        LuaDumpBlock(&instruction, sizeof(instruction), dumpState);
      }
    }

    /**
     * Writes the opcode-to-source-line map: the entry count, then that many 4-byte line numbers verbatim. This one the
     * compiler emitted twice, and an inlined copy inside `DumpFunction`.
     */
    void LuaDumpLines(
      const Proto* const prototype,
      DumpState* const dumpState
    )
    {
      LuaDumpInt(prototype->sizelineinfo, dumpState);
      LuaDumpBlock(prototype->lineinfo, static_cast<std::size_t>(prototype->sizelineinfo) * sizeof(int), dumpState);
    }

    /**
     * Writes the local-variable debug table: the entry count, then each entry's name, first live pc and last live pc.
     */
    void LuaDumpLocals(
      const Proto* const prototype,
      DumpState* const dumpState
    )
    {
      const int count = prototype->sizelocvars;
      LuaDumpInt(count, dumpState);

      for (int index = 0; index < count; ++index) {
        const LocVar& local = prototype->locvars[index];
        LuaDumpString(local.varname, dumpState);
        LuaDumpInt(local.startpc, dumpState);
        LuaDumpInt(local.endpc, dumpState);
      }
    }

    /**
     * Writes the upvalue debug names: the count, then one string each. `DumpString` is inlined into the loop, same as
     * in `DumpLocals`.
     */
    void LuaDumpUpvalues(
      const Proto* const prototype,
      DumpState* const dumpState
    )
    {
      const int count = prototype->sizeupvalues;
      LuaDumpInt(count, dumpState);

      for (int index = 0; index < count; ++index) {
        LuaDumpString(prototype->upvalues[index], dumpState);
      }
    }

    void LuaDumpProtoObject(const Proto* prototype, const TString* parentSource, DumpState* dumpState);

    /**
     * Writes the constant pool - a tag byte per entry followed by its payload - and then, recursively, every prototype
     * defined inside this one.
     */
    void LuaDumpConstants(
      const Proto* const prototype,
      DumpState* const dumpState
    )
    {
      const int constantCount = prototype->sizek;
      LuaDumpInt(constantCount, dumpState);

      for (int index = 0; index < constantCount; ++index) {
        const TObject& constant = prototype->k[index];
        LuaDumpByte(constant.tt, dumpState);
        switch (constant.tt) {
        case LUA_TNUMBER:
          LuaDumpNumber(constant.value.n, dumpState);
          break;
        case LUA_TSTRING:
          LuaDumpString(static_cast<const TString*>(constant.value.p), dumpState);
          break;
        default:
          break;
        }
      }

      const int nestedCount = prototype->sizep;
      LuaDumpInt(nestedCount, dumpState);

      for (int index = 0; index < nestedCount; ++index) {
        LuaDumpProtoObject(prototype->p[index], prototype->source, dumpState);
      }
    }

    /**
     * Writes one prototype whole: its chunk name, the line it was defined on, its four byte-sized counts, then the line
     * map, locals, upvalue names, constants (which recurse into nested prototypes) and finally the bytecode.
     */
    void LuaDumpProtoObject(
      const Proto* const prototype,
      const TString* const parentSource,
      DumpState* const dumpState
    )
    {
      LuaDumpString((prototype->source == parentSource) ? nullptr : prototype->source, dumpState);
      LuaDumpInt(prototype->lineDefined, dumpState);
      LuaDumpByte(prototype->nups, dumpState);
      LuaDumpByte(prototype->numparams, dumpState);
      LuaDumpByte(prototype->is_vararg, dumpState);
      LuaDumpByte(prototype->maxstacksize, dumpState);
      LuaDumpLines(prototype, dumpState);
      LuaDumpLocals(prototype, dumpState);
      LuaDumpUpvalues(prototype, dumpState);
      LuaDumpConstants(prototype, dumpState);
      LuaDumpCode(prototype, dumpState);
    }

    /**
     * Writes the twelve-field chunk header: signature, version, format, endianness, the sizes of `int`, `size_t` and
     * `Instruction`, the four instruction field widths, the size of `lua_Number`.
     */
    void LuaDumpChunkHeader(
      DumpState* const dumpState
    )
    {
      LuaDumpBlock(kLuaChunkSignature, sizeof(kLuaChunkSignature) - 1u, dumpState);
      LuaDumpByte(kLuaChunkVersion, dumpState);
      LuaDumpByte(kLuaChunkFormat, dumpState);
      LuaDumpByte(luaU_endianness(), dumpState);
      LuaDumpByte(static_cast<int>(sizeof(int)), dumpState);
      LuaDumpByte(static_cast<int>(sizeof(std::uint32_t)), dumpState); // LuaDumpSize's width
      LuaDumpByte(static_cast<int>(sizeof(Instruction)), dumpState);
      LuaDumpByte(kLuaInstructionSizeOp, dumpState);
      LuaDumpByte(kLuaInstructionSizeA, dumpState);
      LuaDumpByte(kLuaInstructionSizeB, dumpState);
      LuaDumpByte(kLuaInstructionSizeC, dumpState);
      LuaDumpByte(static_cast<int>(sizeof(float)), dumpState); // the fork's 4-byte number
      LuaDumpNumber(kLuaNumberFormatProbe, dumpState);
    }
  } // namespace

  /**
   * Dumps one compiled chunk: the header, then the main prototype and everything nested inside it. The main prototype
   * is written with a null parent chunk name, so its own name is always spelled out in full. Reports nothing.
   */
  void luaU_dump(
    lua_State* const state,
    const Proto* const mainPrototype,
    const lua_Chunkwriter writer,
    void* const writerData
  )
  {
    DumpState dumpState{};
    dumpState.state = state;
    dumpState.write = writer;
    dumpState.writerData = writerData;

    LuaDumpChunkHeader(&dumpState);
    LuaDumpProtoObject(mainPrototype, nullptr, &dumpState);
  }
} // namespace LuaPlus
