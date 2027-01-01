// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "lua/LuaJoinedOps.h"

#include "legacy/containers/String.h"
#include "lua/LuaNameRecords.h"
#include "lua/LuaObject.h"
#include "scfa/core/utils/Logging.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <bitset>
#include <cstdint>

namespace moho
{
  extern bool lua_JoinedOps;    // LuaObjectBaseLib.inl
  extern bool lua_TailDispatch; // LuaObjectBaseLib.inl
  extern bool lua_LoopAhead;    // LuaObjectBaseLib.inl
} // namespace moho

namespace lua::joined_ops
{
  namespace
  {
    constexpr int kFirstConstant = 250; // operands from here on name a constant

    constexpr int A(
      const Instruction i
    ) noexcept
    {
      return static_cast<int>(i >> 24u);
    }
    constexpr int B(
      const Instruction i
    ) noexcept
    {
      return static_cast<int>((i >> 15u) & 0x1FFu);
    }
    constexpr int C(
      const Instruction i
    ) noexcept
    {
      return static_cast<int>((i >> 6u) & 0x1FFu);
    }

    enum class Kind
    {
      Other,
      Move,
      Constant,
      Bool,
      Upval,
      Global,
      Name,
      Number,
      Register,
      Add,
      Equal,
      Less,
      Test,
      Call,
      Return,
    };

    /**
     * What `code[pc]` is here; Other past the end.
     */
    Kind KindAt(
      const Proto& proto,
      const int pc
    ) noexcept
    {
      if (pc >= proto.sizecode) {
        return Kind::Other;
      }
      const Instruction i = proto.code[pc];
      switch (i & 0x3Fu) {
      case 0:
        return Kind::Move;
      case 1:
        return Kind::Constant;
      case 2:
        return C(i) == 0 ? Kind::Bool : Kind::Other; // else it skips the next one
      case 4:
        return Kind::Upval;
      case 5:
        return Kind::Global;
      case 6: {
        const int key = C(i) - kFirstConstant;
        if (key < 0) {
          return Kind::Register;
        }
        const int tag = key < proto.sizek ? proto.k[key].tt : LUA_TNIL;
        return tag == LUA_TSTRING ? Kind::Name : tag == LUA_TNUMBER ? Kind::Number : Kind::Other;
      }
      case 12:
        return Kind::Add;
      case 25:
        return B(i) < kFirstConstant && C(i) < kFirstConstant ? Kind::Equal : Kind::Other;
      case 26:
        return Kind::Less;
      case 28:
        return Kind::Test;
      case 29:
        return Kind::Call;
      case 31:
        return Kind::Return;
      default:
        return Kind::Other;
      }
    }

    /**
     * The joined opcode for the instruction at `pc`, or kNone.
     */
    int Choose(
      const Proto& proto,
      const int pc
    ) noexcept
    {
      const Kind next = KindAt(proto, pc + 1);
      const Kind third = KindAt(proto, pc + 2);
      switch (KindAt(proto, pc)) {
      case Kind::Move:
        return next == Kind::Call ? kMoveCall
          : next != Kind::Move    ? kNone
          : third == Kind::Call   ? kMoveMoveCall
                                  : kMoveMove;
      case Kind::Constant:
        return next == Kind::Call ? kConstantCall : kNone;
      case Kind::Bool: {
        const int loaded = A(proto.code[pc]);
        if (next == Kind::Return) {
          return kBoolReturn;
        }
        return next == Kind::Equal && C(proto.code[pc + 1]) == loaded && B(proto.code[pc + 1]) != loaded ? kBoolEqual
                                                                                                         : kNone;
      }
      case Kind::Upval:
        return next == Kind::Register ? kUpvalRegister
          : next != Kind::Name        ? kNone
          : third == Kind::Register   ? kUpvalNameRegister
                                      : kUpvalName;
      case Kind::Global:
        return next == Kind::Name ? kGlobalName : next == Kind::Move && third == Kind::Call ? kGlobalMoveCall : kNone;
      case Kind::Name:
        return next == Kind::Name  ? kNameName
          : next == Kind::Number   ? kNameNumber
          : next == Kind::Register ? kNameRegister
          : next == Kind::Test     ? kNameTest
                                   : kReadName;
      case Kind::Number:
        return next == Kind::Number ? kNumberNumber : next == Kind::Call ? kNumberCall : kReadNumber;
      case Kind::Register:
        return next == Kind::Register ? kRegisterRegister : next == Kind::Test ? kRegisterTest : kReadRegister;
      case Kind::Add:
        return next == Kind::Register ? kAddRegister : next == Kind::Less ? kAddLess : kNone;
      default:
        return kNone;
      }
    }
#if SCFA_ARCH_64BIT // lua_LoopAhead
    /**
     * Notes what the body of the loop whose OP_TFORLOOP is at `pc` reads first from the loop's value. A glance along
     * the code, whatever its jumps do: the names only say which memory to ask for.
     */
    void NoteLoop(
      Proto& proto,
      const int pc
    ) noexcept
    {
      constexpr int kMostLooked = 48;
      if (pc + 1 >= proto.sizecode || C(proto.code[pc]) != 1 || (proto.code[pc + 1] & 0x3Fu) != kJumpOpcode) {
        return; // not two loop variables
      }
      const int jump = static_cast<int>((proto.code[pc + 1] >> 6u) & 0x3FFFFu) - 0x1FFFF;
      const int body = pc + 2 + jump;
      if (body < 0 || body >= pc) {
        return;
      }
      std::array<int, 2> names{}; // constant + 1
      std::bitset<256> holds;     // registers with the value
      holds.set(static_cast<std::size_t>(A(proto.code[pc])) + 3u);
      for (int at = body; at < std::min(pc, body + kMostLooked) && names[1] == 0; ++at) {
        const Instruction i = Plain(proto.code[at]);
        const auto opcode = i & 0x3Fu;
        const bool copies = opcode == 0u && B(i) < 256 && holds[static_cast<std::size_t>(B(i))];
        // v.name or v:name()
        if ((opcode == 6u || opcode == 11u) && B(i) < 256 && holds[static_cast<std::size_t>(B(i))]) {
          const int constant = C(i) - kFirstConstant;
          if (
            constant >= 0 && constant < std::min(proto.sizek, 255) && proto.k[constant].tt == LUA_TSTRING &&
            names[0] != constant + 1
          ) {
            (names[0] == 0 ? names[0] : names[1]) = constant + 1;
          }
        }
        if (opcode <= 6u || (opcode >= 10u && opcode <= 23u)) { // writes its register A
          holds.set(static_cast<std::size_t>(A(i)), copies);
        }
      }
      proto.code[pc] = (proto.code[pc] & ~kLoopNameBits) | (static_cast<Instruction>(names[0]) << kLoopNameShift);
      proto.code[pc + 1] =
        (proto.code[pc + 1] & ~kJumpNameBits) | (static_cast<Instruction>(names[1]) << kJumpNameShift);
    }
#endif
  } // namespace

  void Join(
    Proto* const proto
  )
  {
    name_records::Make(proto);
#if SCFA_ARCH_64BIT // lua_JoinedOps
    const bool on = moho::lua_JoinedOps && moho::lua_TailDispatch;
#else
    constexpr bool on = false;
#endif
    std::uint64_t count = 0;
    for (int pc = 0; pc < proto->sizecode; ++pc) {
      Instruction& i = proto->code[pc];
      const int opcode = static_cast<int>(i & 0x3Fu);
      if (opcode >= kFirst) { // from a compiled chunk that isn't ours
        i |= static_cast<Instruction>(kNone);
      } else if (opcode == 38) { // OP_CLOSURE: one word for each outer variable follows, which it reads itself
        const int inner = static_cast<int>((i >> 6u) & 0x3FFFFu);
        pc += inner < proto->sizep ? proto->p[inner]->nups : 0;
      } else if (const int joined = on ? Choose(*proto, pc) : kNone; joined != kNone) {
        i = (i & ~0x3Fu) | static_cast<Instruction>(joined);
        ++count;
      }
#if SCFA_ARCH_64BIT // lua_LoopAhead
      else if (opcode == static_cast<int>(kLoopOpcode) && on && moho::lua_LoopAhead) {
        NoteLoop(*proto, pc);
      }
#endif
    }
    static std::atomic<std::uint64_t> sJoined{0};
    const std::uint64_t before = sJoined.fetch_add(count, std::memory_order_relaxed);
    if (std::bit_width(before + count) > std::max(std::bit_width(before), 12)) { // at 4,096 places and each doubling
      scfa::Logf("lua_JoinedOps: %llu places in the loaded scripts", static_cast<unsigned long long>(before + count));
    }
  }

  void JoinAll(
    Proto* const proto
  )
  {
    Join(proto);
    for (int n = 0; n < proto->sizep; ++n) {
      JoinAll(proto->p[n]);
    }
  }
} // namespace lua::joined_ops
