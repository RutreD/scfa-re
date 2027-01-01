// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "SourceLines.h"

/**
 * The engine's code never asks for memory in the form that answers with a null pointer. Null already means "no such
 * thing" to the next reader, who then goes on without an object that the system refused, or uses the pointer.
 *
 * A line of src that names `nothrow` or `nothrow_t` in front of a `//` comment is refused. What to write instead:
 *
 * 1. plain `new` or std::make_unique: a refusal ends the game with the number of bytes
 *    (src/scfa/core/memory/MemoryRefusal.h).
 * 2. NewObjectRef<T>() in the factory of a reflected type (src/scfa/core/reflection/NewObjectRef.h).
 * 3. AskForRefusable for the few things that the game can do without; each has its name in RefusableRequest.
 *
 * Only src/scfa/core/utils/Global.cpp names it, for the forms that the C++ library itself calls.
 *
 * A line that throws a bare std::bad_alloc is refused too: MemoryRefused::Throw ends the game at the request, and a
 * bare one goes to whatever handler comes first.
 */
namespace scfa::gates::nothrow_new
{
  [[nodiscard]] const source::LineRule& Rule();
} // namespace scfa::gates::nothrow_new
