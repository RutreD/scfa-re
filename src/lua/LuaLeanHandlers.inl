// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation (lua_LeanInterpreter): what each instruction does. Included twice, by the loop
// (LuaExecuteLean.inl), where each handler is a label, and by its tail-calling form (LuaExecuteTail.inl), where each is
// a function. The macros both define: SCFA_LEAN_OP(name) .. SCFA_LEAN_END around a handler (SCFA_LEAN_ALSO: another
// instruction it serves), _NEXT to the next instruction, _CALLENTRY and _RETENTRY into a new or a resumed frame,
// _SAVEPC, _RELOAD after every call out, _INDEX for a string key a table does not hold, _RB, _RKB and _RKC operands.
// The instruction being run is `i`, at pc - 1.

SCFA_LEAN_OP(
  Move
)
*ra = *SCFA_LEAN_RB();
SCFA_LEAN_NEXT();
SCFA_LEAN_END

SCFA_LEAN_OP(
  LoadK
)
*ra = k[LuaGetArgBx(i)];
SCFA_LEAN_NEXT();
SCFA_LEAN_END

SCFA_LEAN_OP(
  LoadBool
)
ra->value.b = LuaGetArgB(i);
ra->tt = LUA_TBOOLEAN;
if (LuaGetArgC(i) != 0) {
  ++pc; // C says skip the next instruction
}
SCFA_LEAN_NEXT();
SCFA_LEAN_END

SCFA_LEAN_OP(
  LoadNil
)
{
  StkId slot = SCFA_LEAN_RB();
  do {
    slot->tt = LUA_TNIL;
    --slot;
  } while (slot >= ra);
}
SCFA_LEAN_NEXT();
SCFA_LEAN_END

SCFA_LEAN_OP(
  GetUpval
)
{
  const int upIndex = LuaGetArgB(i);
  if (upIndex >= static_cast<int>(cl->nupvalues) || cl->upvals[upIndex] == nullptr) {
    ReportMissingUpvalue(*cl, pc - 1, false);
    ra->tt = LUA_TNIL;
    SCFA_LEAN_NEXT();
  }
  *ra = *cl->upvals[upIndex]->v;
}
SCFA_LEAN_NEXT();
SCFA_LEAN_END

SCFA_LEAN_OP(
  GetGlobal
)
{
  const TObject* const key = &k[LuaGetArgBx(i)];
  const TObject* value = luaH_getstr(static_cast<Table*>(cl->g.value.p), static_cast<TString*>(key->value.p));
  if (value->tt == LUA_TNIL) {
    value = SCFA_LEAN_INDEX(&cl->g);
    SCFA_LEAN_RELOAD();
  }
  base[LuaGetArgA(i)] = *value;
}
SCFA_LEAN_NEXT();
SCFA_LEAN_END

SCFA_LEAN_OP(
  GetTable
)
{
  StkId const table = SCFA_LEAN_RB();
  const TObject* const key = SCFA_LEAN_RKC();
  const TObject* value = nullptr;
  if (table->tt == LUA_TTABLE) {
    Table* const h = static_cast<Table*>(table->value.p);
    if (key->tt == LUA_TSTRING) {
      // luaH_get's answer for a string key is luaH_getstr's.
      value = luaH_getstr(h, static_cast<TString*>(key->value.p));
      if (value->tt != LUA_TNIL) {
        *ra = *value;
        SCFA_LEAN_NEXT();
      }
      value = SCFA_LEAN_INDEX(table);
      SCFA_LEAN_RELOAD();
      base[LuaGetArgA(i)] = *value;
      SCFA_LEAN_NEXT();
    } else {
      const TObject* const found = LuaArraySlot(h, key);
      if (found != nullptr && found->tt != LUA_TNIL) {
        *ra = *found;
        SCFA_LEAN_NEXT();
      }
      value = luaH_get(h, key);
    }
    if (value->tt == LUA_TNIL) {
      SCFA_LEAN_SAVEPC();
      value = luaV_index(L, table, key, 0);
      SCFA_LEAN_RELOAD();
    }
  } else {
    SCFA_LEAN_SAVEPC();
    value = luaV_getnotable(L, table, key, 0);
    SCFA_LEAN_RELOAD();
  }
  base[LuaGetArgA(i)] = *value;
}
SCFA_LEAN_NEXT();
SCFA_LEAN_END

SCFA_LEAN_OP(
  SetGlobal
)
SCFA_LEAN_SAVEPC();
luaV_settable(L, &cl->g, &k[LuaGetArgBx(i)], ra);
SCFA_LEAN_RELOAD();
SCFA_LEAN_NEXT();
SCFA_LEAN_END

SCFA_LEAN_OP(
  SetUpval
)
{
  const int upIndex = LuaGetArgB(i);
  if (upIndex >= static_cast<int>(cl->nupvalues) || cl->upvals[upIndex] == nullptr) {
    ReportMissingUpvalue(*cl, pc - 1, true);
    SCFA_LEAN_NEXT();
  }
  LuaSetUpvalue(L, cl->upvals[upIndex], *ra);
}
SCFA_LEAN_NEXT();
SCFA_LEAN_END

SCFA_LEAN_OP(
  SetTable
)
{
  // A string or an array key whose slot holds a value: what luaV_settable does with it
  // (luaH_set's flags reset, then the store), as no __newindex applies to a set slot.
  TObject* const key = SCFA_LEAN_RKB();
  if (ra->tt == LUA_TTABLE) {
    Table* const h = static_cast<Table*>(ra->value.p);
    TObject* const slot = (key->tt == LUA_TSTRING)
      ? const_cast<TObject*>(luaH_getstr(h, static_cast<TString*>(key->value.p)))
      : LuaArraySlot(h, key);
    if (slot != nullptr && slot->tt != LUA_TNIL) {
      h->flags = 0;
      *slot = *SCFA_LEAN_RKC();
      LuaTableWritten(h);      // lua_GcCleanLists
      LuaGcBarrierTable(L, h); // Added in our engine implementation
      SCFA_LEAN_NEXT();
    }
  }
  SCFA_LEAN_SAVEPC();
  luaV_settable(L, ra, key, SCFA_LEAN_RKC());
  SCFA_LEAN_RELOAD();
}
SCFA_LEAN_NEXT();
SCFA_LEAN_END

SCFA_LEAN_OP(
  NewTable
)
{
  // B is a floating byte: three mantissa bits and an exponent, as packed by luaO_int2fb.
  const int sizeHint = LuaGetArgB(i);
  SCFA_LEAN_SAVEPC();
  Table* const table = luaH_new(L, (sizeHint & 7) << (sizeHint >> 3), LuaGetArgC(i));
  ra->tt = static_cast<int>(table->tt);
  ra->value.p = table;
  luaC_checkGC(L);
  SCFA_LEAN_RELOAD();
}
SCFA_LEAN_NEXT();
SCFA_LEAN_END

SCFA_LEAN_OP(
  Self
)
{
  StkId const object = SCFA_LEAN_RB();
  const TObject* const key = SCFA_LEAN_RKC();
  if (key->tt != LUA_TSTRING) {
    // As LuaExecute: the code generator only emits OP_SELF with a string key.
    SCFA_LEAN_SAVEPC();
    SCFA_LEAN_LEAVE();
    return nullptr;
  }

  ra[1] = *object;
  const TObject* value = nullptr;
  if (object->tt == LUA_TTABLE) {
    value = luaH_getstr(static_cast<Table*>(object->value.p), static_cast<TString*>(key->value.p));
    if (value->tt != LUA_TNIL) {
      *ra = *value;
      SCFA_LEAN_NEXT();
    }
    value = SCFA_LEAN_INDEX(object);
  } else {
    SCFA_LEAN_SAVEPC();
    value = luaV_getnotable(L, object, key, 0);
  }
  SCFA_LEAN_RELOAD();
  base[LuaGetArgA(i)] = *value;
}
SCFA_LEAN_NEXT();
SCFA_LEAN_END

SCFA_LEAN_OP(
  Add
)
{
  const TObject* const b = SCFA_LEAN_RKB();
  const TObject* const c = SCFA_LEAN_RKC();
  if (b->tt == LUA_TNUMBER && c->tt == LUA_TNUMBER) {
    ra->value.n = platform::ScriptResult(c->value.n + b->value.n, c->value.n, b->value.n);
    ra->tt = LUA_TNUMBER;
  } else {
    SCFA_LEAN_SAVEPC();
    (void)CallBinTmOrRaiseArithmeticTypeError(kTmAdd, const_cast<TObject*>(b), L, const_cast<TObject*>(c), ra);
    SCFA_LEAN_RELOAD();
  }
}
SCFA_LEAN_NEXT();
SCFA_LEAN_END

SCFA_LEAN_OP(
  Sub
)
{
  const TObject* const b = SCFA_LEAN_RKB();
  const TObject* const c = SCFA_LEAN_RKC();
  if (b->tt == LUA_TNUMBER && c->tt == LUA_TNUMBER) {
    ra->value.n = platform::ScriptResult(b->value.n - c->value.n, b->value.n, c->value.n);
    ra->tt = LUA_TNUMBER;
  } else {
    SCFA_LEAN_SAVEPC();
    (void)CallBinTmOrRaiseArithmeticTypeError(kTmSub, const_cast<TObject*>(b), L, const_cast<TObject*>(c), ra);
    SCFA_LEAN_RELOAD();
  }
}
SCFA_LEAN_NEXT();
SCFA_LEAN_END

SCFA_LEAN_OP(
  Mul
)
{
  const TObject* const b = SCFA_LEAN_RKB();
  const TObject* const c = SCFA_LEAN_RKC();
  if (b->tt == LUA_TNUMBER && c->tt == LUA_TNUMBER) {
    ra->value.n = platform::ScriptResult(c->value.n * b->value.n, c->value.n, b->value.n);
    ra->tt = LUA_TNUMBER;
  } else {
    SCFA_LEAN_SAVEPC();
    (void)CallBinTmOrRaiseArithmeticTypeError(kTmMul, const_cast<TObject*>(b), L, const_cast<TObject*>(c), ra);
    SCFA_LEAN_RELOAD();
  }
}
SCFA_LEAN_NEXT();
SCFA_LEAN_END

SCFA_LEAN_OP(
  Div
)
{
  const TObject* const b = SCFA_LEAN_RKB();
  const TObject* const c = SCFA_LEAN_RKC();
  if (b->tt == LUA_TNUMBER && c->tt == LUA_TNUMBER) {
    ra->value.n = platform::ScriptResult(b->value.n / c->value.n, b->value.n, c->value.n);
    ra->tt = LUA_TNUMBER;
  } else {
    SCFA_LEAN_SAVEPC();
    (void)CallBinTmOrRaiseArithmeticTypeError(kTmDiv, const_cast<TObject*>(b), L, const_cast<TObject*>(c), ra);
    SCFA_LEAN_RELOAD();
  }
}
SCFA_LEAN_NEXT();
SCFA_LEAN_END

SCFA_LEAN_OP(
  BAnd
)
SCFA_LEAN_ALSO(
  BOr
)
SCFA_LEAN_ALSO(
  BShl
)
SCFA_LEAN_ALSO(
  BShr
)
SCFA_LEAN_ALSO(
  BXor
)
{
  const TObject* const b = SCFA_LEAN_RKB();
  const TObject* const c = SCFA_LEAN_RKC();
  if (b->tt == LUA_TNUMBER && c->tt == LUA_TNUMBER) {
    const std::int32_t left = LuaToBitwiseOperand(b->value.n);
    const std::int32_t right = LuaToBitwiseOperand(c->value.n);
    std::int32_t result = 0;
    switch (LuaGetOpcode(i)) {
    case kOpBAnd:
      result = left & right;
      break;
    case kOpBOr:
      result = left | right;
      break;
    case kOpBShl:
      result = left << right;
      break;
    case kOpBShr:
      result = static_cast<std::int32_t>(static_cast<std::uint32_t>(left) >> right);
      break;
    default:
      result = left ^ right;
      break; // kOpBXor
    }
    ra->value.n = LuaBitwiseResult(result);
    ra->tt = LUA_TNUMBER;
  } else {
    const int event = kTmBAnd + (LuaGetOpcode(i) - kOpBAnd);
    SCFA_LEAN_SAVEPC();
    (void)CallBinTmOrRaiseArithmeticTypeError(event, const_cast<TObject*>(b), L, const_cast<TObject*>(c), ra);
    SCFA_LEAN_RELOAD();
  }
}
SCFA_LEAN_NEXT();
SCFA_LEAN_END

SCFA_LEAN_OP(
  Unm
)
{
  const TObject* operand = SCFA_LEAN_RB();
  TObject coerced{};
  if (operand->tt != LUA_TNUMBER) {
    float parsed = 0.0f;
    if (operand->tt == LUA_TSTRING && luaO_str2d(static_cast<const TString*>(operand->value.p)->str, &parsed) != 0) {
      // Unary minus is the one arithmetic operator here that still coerces a numeric string.
      coerced.value.n = parsed;
      coerced.tt = LUA_TNUMBER;
      operand = &coerced;
    } else {
      TObject secondOperand{};
      secondOperand.tt = LUA_TNIL;
      SCFA_LEAN_SAVEPC();
      (void)CallBinTmOrRaiseArithmeticTypeError(kTmUnm, const_cast<TObject*>(operand), L, &secondOperand, ra);
      SCFA_LEAN_RELOAD();
      SCFA_LEAN_NEXT();
    }
  }
  ra->value.n = platform::Minus(operand->value.n); // a NaN keeps its sign
  ra->tt = LUA_TNUMBER;
}
SCFA_LEAN_NEXT();
SCFA_LEAN_END

SCFA_LEAN_OP(
  Not
)
ra->value.b = LuaIsFalse(SCFA_LEAN_RB()) ? 1 : 0;
ra->tt = LUA_TBOOLEAN;
SCFA_LEAN_NEXT();
SCFA_LEAN_END

SCFA_LEAN_OP(
  Concat
)
{
  const int b = LuaGetArgB(i);
  const int c = LuaGetArgC(i);
  SCFA_LEAN_SAVEPC();
  luaV_concat(L, c - b + 1, c); // may change the stack
  SCFA_LEAN_RELOAD();
  base[LuaGetArgA(i)] = base[b];
  luaC_checkGC(L);
  SCFA_LEAN_RELOAD();
}
SCFA_LEAN_NEXT();
SCFA_LEAN_END

SCFA_LEAN_OP(
  Jmp
)
pc += LuaGetArgSBx(i);
SCFA_LEAN_NEXT();
SCFA_LEAN_END

SCFA_LEAN_OP(
  Eq
)
{
  const TObject* const b = SCFA_LEAN_RKB();
  const TObject* const c = SCFA_LEAN_RKC();
  int equal = 0;
  // As LuaExecute (#376): luaV_equalval for every pair of one tag. Only tables and userdata can
  // reach an `__eq` tag method there.
  if (b->tt == c->tt) {
    if (b->tt == LUA_TTABLE || b->tt == LUA_TUSERDATA) {
      SCFA_LEAN_SAVEPC();
      equal = luaV_equalval(L, b, c) ? 1 : 0;
      SCFA_LEAN_RELOAD();
    } else {
      equal = luaV_equalval(L, b, c) ? 1 : 0;
    }
  }
  if (equal == LuaGetArgA(i)) {
    pc += LuaGetArgSBx(*pc) + 1;
  } else {
    ++pc; // skip the jump that follows
  }
}
SCFA_LEAN_NEXT();
SCFA_LEAN_END

SCFA_LEAN_OP(
  Lt
)
{
  // As LuaExecute (#376): luaV_lessthan for every comparison. Two numbers never reach a tag method.
  const TObject* const b = SCFA_LEAN_RKB();
  const TObject* const c = SCFA_LEAN_RKC();
  int less = 0;
  if (b->tt == LUA_TNUMBER && c->tt == LUA_TNUMBER) {
    less = luaV_lessthan(L, b, c);
  } else {
    SCFA_LEAN_SAVEPC();
    less = luaV_lessthan(L, b, c);
    SCFA_LEAN_RELOAD();
  }
  if (less == LuaGetArgA(i)) {
    pc += LuaGetArgSBx(*pc) + 1;
  } else {
    ++pc;
  }
}
SCFA_LEAN_NEXT();
SCFA_LEAN_END

SCFA_LEAN_OP(
  Le
)
{
  const TObject* const b = SCFA_LEAN_RKB();
  const TObject* const c = SCFA_LEAN_RKC();
  int lessEqual = 0;
  if (b->tt == LUA_TNUMBER && c->tt == LUA_TNUMBER) {
    lessEqual = luaV_lessequal(L, b, c);
  } else {
    SCFA_LEAN_SAVEPC();
    lessEqual = luaV_lessequal(L, b, c);
    SCFA_LEAN_RELOAD();
  }
  if (lessEqual == LuaGetArgA(i)) {
    pc += LuaGetArgSBx(*pc) + 1;
  } else {
    ++pc;
  }
}
SCFA_LEAN_NEXT();
SCFA_LEAN_END

SCFA_LEAN_OP(
  Test
)
{
  StkId const value = SCFA_LEAN_RB();
  if ((LuaIsFalse(value) ? 1 : 0) == LuaGetArgC(i)) {
    ++pc;
  } else {
    *ra = *value;
    pc += LuaGetArgSBx(*pc) + 1;
  }
}
SCFA_LEAN_NEXT();
SCFA_LEAN_END

SCFA_LEAN_OP(
  Call
)
SCFA_LEAN_ALSO(
  TailCall
)
{
  if (LuaGetArgB(i) != 0) {
    L->top = ra + LuaGetArgB(i);
  }
  const int nresults = LuaGetArgC(i) - 1;
  if (ra->tt == LUA_CFUNCTION && LuaInlineBuiltinCall(L, ra, nresults)) { // lua_FastBuiltins
    if (nresults >= 0) {
      L->top = L->ci->top;
    }
    SCFA_LEAN_NEXT();
  }

  StkId firstResult = nullptr;
  Proto* const leanProto = (ra->tt == LUA_TFUNCTION) ? static_cast<GCObject*>(ra->value.p)->cl.l.p : nullptr;
  if (
    leanProto != nullptr && leanProto->is_vararg == 0 && &L->ci[1] != L->end_ci &&
    L->stack_last - L->top > leanProto->maxstacksize
  ) {
    // luaD_precall's Lua branch when it needs no varargs, no larger call-info array and no
    // larger stack: the same frame, the same cleared registers.
    // Nothing here can read the caller's savedpc, which is set below as after luaD_precall.
    CallInfo* const ci = ++L->ci;
    ci->base = ra + 1;
    L->base = ci->base;
    ci->top = L->base + leanProto->maxstacksize;
    ci->savedpc = leanProto->code;
    ci->tailcalls = 0;
    ci->state = 0;
    ci->pc = nullptr;
    ci->reserved0 = 0;
    ci->reserved1 = 0;
    ci->reserved2 = 0;
    LuaClearSlots(L->top, ci->top);
    L->top = ci->top;
  }
#if !defined(TRACY_ENABLE)
  else if (
    ra->tt == LUA_CFUNCTION && moho::lua_LeanCCall && &L->ci[1] != L->end_ci &&
    L->stack_last - L->top > kLeanMinCStackSlots
  ) {
    // luaD_precall's C branch when it needs no larger call-info array or stack: the same frame,
    // call hook, call gate and C-function hook, then the call.
    SCFA_LEAN_SAVEPC();
    if (moho::lua_LeanInterpreterCheck) {
      LuaLeanCheckFrame(L->ci, "call");
    }
    CallInfo* const ci = ++L->ci;
    ci->base = ra + 1;
    L->base = ci->base;
    ci->top = L->top + kLeanMinCStackSlots;
    ci->state = kLeanFrameCFunction;
    ci->savedpc = nullptr;
    ci->tailcalls = 0;
    ci->pc = nullptr;
    ci->reserved0 = 0;
    ci->reserved1 = 0;
    ci->reserved2 = 0;
    if ((G->hookmask & kHookMaskCall) != 0) {
      luaD_callhook(L, LUA_HOOKCALL, -1);
    }
    Closure* const closure = static_cast<Closure*>(L->base[-1].value.p);
    LuaBeforeCCall(closure->c.f);
    if constexpr (kWatched) {
      lua::script_watch::InEngineFunction(true);
    }
    const int produced = closure->c.f(L);
    if constexpr (kWatched) {
      lua::script_watch::InEngineFunction(false);
    }
    firstResult = L->top - produced;
  }
#endif
  else {
    SCFA_LEAN_SAVEPC();
    if constexpr (kWatched) {
      lua::script_watch::InEngineFunction(ra->tt == LUA_CFUNCTION);
    }
    firstResult = luaD_precall(L, ra);
    if constexpr (kWatched) {
      lua::script_watch::InEngineFunction(false);
    }
  }
  if (firstResult == nullptr) { // a Lua function: run it here
    if (LuaGetOpcode(i) == kOpCall) {
      L->ci[-1].state = kFrameCalling;
      L->ci[-1].savedpc = pc - 1; // points at this OP_CALL
    } else {
      // Tail call: slide the new frame down over the caller's, so the two share one stack level.
      StkId const callerBase = L->ci[-1].base;
      StkId const source = callerBase + LuaGetArgA(i);
      if (L->openupval != nullptr) {
        luaF_close(L, callerBase);
      }

      int moved = 0;
      while (source + moved < L->top) {
        callerBase[moved - 1] = source[moved];
        ++moved;
      }

      L->top = callerBase + moved;
      L->ci[-1].top = L->top;
      L->ci[-1].savedpc = L->ci->savedpc;
      ++L->ci[-1].tailcalls; // one more call lost to the trace
      --L->ci;
      L->base = L->ci->base;
    }
    SCFA_LEAN_CALLENTRY();
  }

  if (firstResult > L->top) { // the C function yielded
    L->ci[-1].state = kFrameSuspended;
    L->ci[-1].savedpc = pc;
    if constexpr (kCheck) {
      L->ci[-1].reserved3 = static_cast<std::int32_t>(pc - cl->p->code) + 1; // savedpc is the next one now
    }
    SCFA_LEAN_LEAVE();
    return nullptr;
  }

  luaD_poscall(L, nresults, firstResult);
  if (nresults >= 0) {
    L->top = L->ci->top;
  }
  SCFA_LEAN_RELOAD();
}
SCFA_LEAN_NEXT();
SCFA_LEAN_END

SCFA_LEAN_OP(
  Return
)
{
  CallInfo* const caller = &L->ci[-1];
  const int b = LuaGetArgB(i);
  if (b != 0) {
    L->top = ra + b - 1;
  }
  if (L->openupval != nullptr) {
    SCFA_LEAN_SAVEPC();
    luaF_close(L, base);
  }
  L->ci->savedpc = pc;

  if (caller->state != kFrameCalling) {
    // Whoever called in was C code, so hand the results back.
    SCFA_LEAN_LEAVE();
    return ra;
  }

  // The caller is Lua and is waiting at its OP_CALL: finish the call and resume it here.
  const int nresults = LuaGetArgC(*caller->savedpc) - 1;
  luaD_poscall(L, nresults, ra);
  if (nresults >= 0) {
    L->top = L->ci->top;
  }
  L->ci->state = kFrameRunning;
  ++L->ci->savedpc; // step past the OP_CALL
  SCFA_LEAN_RETENTRY();
}
SCFA_LEAN_END

SCFA_LEAN_OP(
  ForLoop
)
{
  if (ra->tt != LUA_TNUMBER) {
    SCFA_LEAN_SAVEPC();
    luaG_runerror(L, "`for' initial value must be a number");
  }
  if (ra[1].tt != LUA_TNUMBER) {
    float parsed = 0.0f;
    if (ra[1].tt != LUA_TSTRING || luaO_str2d(static_cast<const TString*>(ra[1].value.p)->str, &parsed) == 0) {
      SCFA_LEAN_SAVEPC();
      luaG_runerror(L, "`for' limit must be a number");
    }
    ra[1].value.n = parsed;
    ra[1].tt = LUA_TNUMBER;
  }
  if (ra[2].tt != LUA_TNUMBER) {
    float parsed = 0.0f;
    if (ra[2].tt != LUA_TSTRING || luaO_str2d(static_cast<const TString*>(ra[2].value.p)->str, &parsed) == 0) {
      SCFA_LEAN_SAVEPC();
      luaG_runerror(L, "`for' step must be a number");
    }
    ra[2].value.n = parsed;
    ra[2].tt = LUA_TNUMBER;
  }

  const float step = ra[2].value.n;
  const float limit = ra[1].value.n;
  const float index = ra->value.n + step;
  if ((step > 0.0f) ? (index <= limit) : (index >= limit)) {
    pc += LuaGetArgSBx(i); // jump back to the body
    ra->value.n = index;
  }
}
SCFA_LEAN_NEXT();
SCFA_LEAN_END

SCFA_LEAN_OP(
  TForLoop
)
{
  const int nvar = LuaGetArgC(i) + 1;
  StkId callBase = ra + nvar + 2;
  callBase[0] = ra[0];
  callBase[1] = ra[1];
  callBase[2] = ra[2];
  L->top = callBase + 3; // iterator + state + control
  SCFA_LEAN_SAVEPC();
  if (!LuaInlineNextCall(L, callBase, nvar)) {
    (void)luaD_call(L, callBase, nvar);
  }

  L->top = L->ci->top;
  // the call may have moved the stack, so find the slots again
  SCFA_LEAN_RELOAD();
  callBase = base + LuaGetArgA(i) + 2;
  for (int slot = nvar - 1; slot >= 0; --slot) {
    callBase[slot] = callBase[slot + nvar];
  }

  if (callBase->tt != LUA_TNIL) {
    pc += LuaGetArgSBx(*pc) + 1; // go round again
  } else {
    ++pc; // control variable is nil: leave the loop
  }
}
SCFA_LEAN_NEXT();
SCFA_LEAN_END

SCFA_LEAN_OP(
  TForPrep
)
if (ra->tt == LUA_TTABLE) {
  // `for x in t' is shorthand for `for x in next, t'.
  ra[1].tt = LUA_TTABLE;
  ra[1].value.p = ra->value.p;
  SCFA_LEAN_SAVEPC();
  TString* const nextName = luaS_newlstr(L, "next", 4u);
  *ra = *luaH_getstr(static_cast<Table*>(L->_gt.value.p), nextName);
} else if (!IsCallableTag(ra->tt)) {
  SCFA_LEAN_SAVEPC();
  luaG_typeerror(L, ra, "loop over");
}
pc += LuaGetArgSBx(i);
SCFA_LEAN_NEXT();
SCFA_LEAN_END

SCFA_LEAN_OP(
  SetList
)
SCFA_LEAN_ALSO(
  SetListO
)
{
  if (ra->tt != LUA_TTABLE) {
    // As LuaExecute: only a table constructor emits these.
    SCFA_LEAN_SAVEPC();
    SCFA_LEAN_LEAVE();
    return nullptr;
  }

  Table* const table = static_cast<Table*>(ra->value.p);
  const int bc = LuaGetArgBx(i);
  int n = 0;
  if (LuaGetOpcode(i) == kOpSetList) {
    n = (bc & static_cast<int>(kLuaFieldsPerFlushM1)) + 1;
  } else {
    n = static_cast<int>(L->top - ra) - 1; // the open call's results
    L->top = L->ci->top;
  }

  SCFA_LEAN_SAVEPC();
  const int batchBase = bc & ~static_cast<int>(kLuaFieldsPerFlushM1);
  if (n > 0 && batchBase + n <= table->sizearray && moho::lua_QuickTables) {
    LuaTableWritten(table);
    LuaGcBarrierTable(L, table);
    std::copy_n(ra + 1, n, table->array + batchBase);
    n = 0;
  }
  for (; n > 0; --n) {
    *luaH_setnum(L, table, batchBase + n) = ra[n];
    LuaTableWritten(table);      // lua_GcCleanLists
    LuaGcBarrierTable(L, table); // Added in our engine implementation
  }
}
SCFA_LEAN_NEXT();
SCFA_LEAN_END

SCFA_LEAN_OP(
  Close
)
SCFA_LEAN_SAVEPC();
luaF_close(L, ra);
SCFA_LEAN_NEXT();
SCFA_LEAN_END

SCFA_LEAN_OP(
  Closure
)
{
  SCFA_LEAN_SAVEPC(); // before the pseudo-instructions below move pc
  Proto* const proto = cl->p->p[LuaGetArgBx(i)];
  const int nups = proto->nups;
  Closure* const closure = luaF_newLclosure(L, nups, &cl->g);
  closure->l.p = proto;

  // Each upvalue is described by one pseudo-instruction following the OP_CLOSURE: either
  // GETUPVAL to share the enclosing closure's, or MOVE to capture a local.
  for (int up = 0; up < nups; ++up, ++pc) {
    const int index = LuaGetArgB(*pc);
    closure->l.upvals[up] = (LuaGetOpcode(*pc) == kOpGetUpval) ? cl->upvals[index] : luaF_findupval(L, base + index);
    // Added in our engine implementation
    LuaGcBarrierNewFunction(L, valtogco(closure), valtogco(closure->l.upvals[up]));
  }

  ra->tt = static_cast<int>(closure->l.tt);
  ra->value.p = closure;
  luaC_checkGC(L);
  SCFA_LEAN_RELOAD();
}
SCFA_LEAN_NEXT();
SCFA_LEAN_END

SCFA_LEAN_OP(
  Default
)
SCFA_LEAN_NEXT();
SCFA_LEAN_END
