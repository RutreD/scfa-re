// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "scfa/core/reflection/RFloatType.h"

#include <cstdio>
#include <cstdlib>
#include <typeinfo>

#include "scfa/core/containers/String.h"
#include "scfa/core/reflection/Reflection.h"

#include "scfa/core/reflection/StaticInitPhase.h"
#include "platform/NanSign.h"
#include "platform/NumberText.h"

/**
 * Parses the incoming null-terminated string using the CRT `atof` lane and
 * returns the parsed value.
 */
extern "C" double __cdecl EngineAtofForward(
  const char* text
)
{
  return platform::ReadNumber(text != nullptr ? text : "0");
}

// ---------------------------------------------------------------------------
// RFloatType
// ---------------------------------------------------------------------------

/**
 * The float at `ref.mObj` as `%f` writes it.
 */
fa::string RFloatType::GetLexical(
  const scfa::RRef& ref
) const
{
  return platform::NumberText("%f", *static_cast<const float*>(ref.mObj)).c_str();
}

/**
 * Parses the null-terminated string `str` as a double via `atof`, stores the
 * result as a `float` at `*static_cast<float*>(ref.mObj)`, and returns `true`.
 */
bool RFloatType::SetLexical(
  const scfa::RRef& ref,
  const char* const str
) const
{
  *static_cast<float*>(ref.mObj) = platform::NanFromPc(static_cast<float>(EngineAtofForward(str)));
  return true;
}

// ---------------------------------------------------------------------------
// floatTypeInfo
// ---------------------------------------------------------------------------

/**
 * Initialises the `scfa::RType` base, then registers `this` instance under `typeid(float)` in the scfa pre-registration
 * map so that `LookupRType` can resolve it later.
 */
floatTypeInfo::floatTypeInfo()
{
  scfa::PreRegisterRType(typeid(float), this);
}

/**
 * Returns the reflection type label string `"float"`.
 */
const char* floatTypeInfo::GetName() const
{
  return "float";
}

/**
 * Sets the primitive size (`mSize = 4`) and calls `Finish()` to complete
 * descriptor initialisation.
 */
void floatTypeInfo::Init()
{
  size_ = static_cast<int>(sizeof(float));
  Finish();
}

namespace
{
  [[nodiscard]] floatTypeInfo& Acquire()
  {
    static floatTypeInfo sInstance;
    return sInstance;
  }

  struct Bootstrap
  {
    Bootstrap()
    {
      register_floatTypeInfoStartup();
    }
  };
  Bootstrap gBootstrap;
} // namespace

/**
 * Brings the `floatTypeInfo` singleton into existence so its constructor can pre-register `typeid(float)`. Without this
 * the descriptor is never constructed and every reflected `float` field resolves to a null `RType`.
 */
void register_floatTypeInfoStartup()
{
  (void)Acquire();
}

/**
 * Phase-1 pre-registration: run these descriptor registrations ahead of
 * every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
 */
SCFA_PREREGISTER_INIT(
  register_floatTypeInfoStartup_f1479a,
  register_floatTypeInfoStartup
)
