// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "CSimConVarInstanceBase.h"

#include <cstdlib>
#include <new>
#include <utility>

#include "moho/console/CConCommand.h"
#include "platform/NanSign.h"
#include "platform/NumberText.h"

using namespace moho;

namespace
{
  [[nodiscard]] const std::string* GetArgToken(
    const moho::CSimConCommand::ParsedCommandArgs& args,
    const std::size_t index
  ) noexcept
  {
    if (index >= args.size()) {
      return nullptr;
    }
    return &args[index];
  }

  [[nodiscard]] float ParseFloatArg(
    const std::string* const token
  ) noexcept
  {
    if (token == nullptr) {
      return 0.0f;
    }
    return platform::ReadFloat(token->c_str());
  }

  [[nodiscard]] bool TokenEq(
    const std::string* const token,
    const char* const text
  ) noexcept
  {
    return token != nullptr && text != nullptr && *token == text;
  }

  [[nodiscard]] bool TokenEqNoCase(
    const std::string* const token,
    const char* const text
  ) noexcept
  {
    return token != nullptr && text != nullptr && scfa::STR_EqualsNoCase(token->c_str(), text);
  }

  [[nodiscard]] int ParseIntArg(
    const std::string* const token
  ) noexcept
  {
    return platform::ReadInt(token != nullptr ? token->c_str() : "");
  }

  template <typename TValue>
  void ApplyIntegralSimConVarArgs(
    const moho::CSimConCommand::ParsedCommandArgs& args,
    TValue* const value
  ) noexcept
  {
    if (value == nullptr) {
      return;
    }

    const std::string* const op = GetArgToken(args, 1u);
    const std::string* const rhs = GetArgToken(args, 2u);

    if (TokenEq(op, "=") && rhs != nullptr) {
      *value = static_cast<TValue>(ParseIntArg(rhs));
      return;
    }
    if (TokenEq(op, "+=") && rhs != nullptr) {
      *value = static_cast<TValue>(*value + static_cast<TValue>(ParseIntArg(rhs)));
      return;
    }
    if (TokenEq(op, "-=") && rhs != nullptr) {
      *value = static_cast<TValue>(*value - static_cast<TValue>(ParseIntArg(rhs)));
      return;
    }
    if (TokenEq(op, "*=") && rhs != nullptr) {
      *value = static_cast<TValue>(*value * static_cast<TValue>(ParseIntArg(rhs)));
      return;
    }
    if (TokenEq(op, "/=") && rhs != nullptr) {
      *value = static_cast<TValue>(*value / static_cast<TValue>(ParseIntArg(rhs)));
      return;
    }
    if (TokenEq(op, "%=") && rhs != nullptr) {
      *value = static_cast<TValue>(*value % static_cast<TValue>(ParseIntArg(rhs)));
      return;
    }
    if (TokenEq(op, "&=") && rhs != nullptr) {
      *value = static_cast<TValue>(*value & static_cast<TValue>(ParseIntArg(rhs)));
      return;
    }
    if (TokenEq(op, "|=") && rhs != nullptr) {
      *value = static_cast<TValue>(*value | static_cast<TValue>(ParseIntArg(rhs)));
      return;
    }
    if (TokenEq(op, "^=") && rhs != nullptr) {
      *value = static_cast<TValue>(*value ^ static_cast<TValue>(ParseIntArg(rhs)));
      return;
    }

    if (TokenEqNoCase(op, "on") || TokenEqNoCase(op, "true")) {
      *value = static_cast<TValue>(1);
      return;
    }
    if (TokenEqNoCase(op, "off") || TokenEqNoCase(op, "false")) {
      *value = static_cast<TValue>(0);
      return;
    }
    if (TokenEqNoCase(op, "tog")) {
      *value = static_cast<TValue>((*value == static_cast<TValue>(0)) ? 1 : 0);
      return;
    }

    if (op != nullptr) {
      *value = static_cast<TValue>(ParseIntArg(op));
    }
  }

  void ApplyIntSimConVarArgs(
    const moho::CSimConCommand::ParsedCommandArgs& args,
    int* const value
  ) noexcept
  {
    ApplyIntegralSimConVarArgs<int>(args, value);
  }

  void ApplyUInt8SimConVarArgs(
    const moho::CSimConCommand::ParsedCommandArgs& args,
    std::uint8_t* const value
  ) noexcept
  {
    ApplyIntegralSimConVarArgs<std::uint8_t>(args, value);
  }

  [[nodiscard]] int HandleBoolSimConVarArgs(
    const moho::CSimConCommand::ParsedCommandArgs& args,
    const char* const name,
    bool* const value
  ) noexcept
  {
    if (value == nullptr) {
      return 0;
    }

    if (args.size() < 2u) {
      *value = !*value;
      CON_Printf("toggled %s equals %s", name ? name : "", *value ? "on" : "off");
      return 0;
    }

    const std::string* const op = GetArgToken(args, 1u);
    const std::string* const rhs = GetArgToken(args, 2u);

    if (TokenEq(op, "=") && rhs != nullptr) {
      const int parsed = ParseIntArg(rhs);
      *value = parsed != 0;
      return parsed;
    }
    if (TokenEqNoCase(op, "on") || TokenEqNoCase(op, "true")) {
      *value = true;
      return 0;
    }
    if (TokenEqNoCase(op, "off") || TokenEqNoCase(op, "false")) {
      *value = false;
      return 0;
    }
    if (TokenEqNoCase(op, "show")) {
      CON_Printf("flag %s is %s", name ? name : "", *value ? "on" : "off");
      return 0;
    }
    if (TokenEqNoCase(op, "tog")) {
      *value = !*value;
      return 0;
    }

    const int parsed = ParseIntArg(op);
    *value = parsed != 0;
    return *value ? 1 : 0;
  }

  [[nodiscard]] int HandleStringSimConVarArgs(
    const moho::CSimConCommand::ParsedCommandArgs& args,
    const char* const name,
    fa::string* const value
  )
  {
    if (value == nullptr) {
      return 0;
    }

    if (args.size() >= 2u) {
      const std::string* const op = GetArgToken(args, 1u);
      const std::string* const rhs = GetArgToken(args, 2u);

      if (TokenEq(op, "=") && rhs != nullptr) {
        value->assign_owned(rhs->c_str());
      } else if (op != nullptr) {
        value->assign_owned(op->c_str());
      }
      return 1;
    }

    CON_Printf("string %s == %s", name ? name : "", value->c_str());
    return 0;
  }

  void ApplyFloatSimConVarArgs(
    const moho::CSimConCommand::ParsedCommandArgs& args,
    float* const value
  ) noexcept
  {
    if (value == nullptr) {
      return;
    }

    const std::string* const op = GetArgToken(args, 1u);
    const std::string* const rhs = GetArgToken(args, 2u);

    if (op == nullptr) {
      return;
    }

    if (*op == "=" && rhs != nullptr) {
      *value = ParseFloatArg(rhs);
      return;
    }
    if (*op == "+=" && rhs != nullptr) {
      *value += ParseFloatArg(rhs);
      return;
    }
    if (*op == "-=" && rhs != nullptr) {
      *value -= ParseFloatArg(rhs);
      return;
    }
    if (*op == "*=" && rhs != nullptr) {
      *value *= ParseFloatArg(rhs);
      return;
    }
    if (*op == "/=" && rhs != nullptr) {
      *value /= ParseFloatArg(rhs);
      return;
    }

    *value = ParseFloatArg(op);
  }
} // namespace

/**
 * Base constructor lane that installs the abstract convar-instance vtable and
 * binds the command-name lane.
 */
CSimConVarInstanceBase::CSimConVarInstanceBase(
  const char* const name
)
  : mName(name)
{}

/**
 * Base constructor lane that initializes the abstract convar-instance vtable;
 * the second constructor lane is an equivalent alias.
 */
CSimConVarInstanceBase::CSimConVarInstanceBase() = default;

/**
 * Base convar-instance destructor body.
 */
CSimConVarInstanceBase::~CSimConVarInstanceBase() = default;

/**
 * Constructs one `TSimConVarInstance<fa::string>` in-place from `(name, value)`, consuming the by-value default-value
 * string (its heap buffer, if any, is released once its content has been moved into `mValue`).
 */
moho::TSimConVarInstance<fa::string>* moho::ConstructTSimConVarInstanceString(
  moho::TSimConVarInstance<fa::string>* const instance,
  const char* const name,
  fa::string value
) noexcept
{
  if (instance == nullptr) {
    return nullptr;
  }

  ::new (static_cast<void*>(instance)) moho::TSimConVarInstance<fa::string>();
  instance->mName = name;
  instance->mValue = std::move(value);
  return instance;
}

/**
 * Handles int sim-convar command arguments and prints current value when no
 * RHS token is provided.
 */
template <>
int moho::TSimConVarInstance<int>::HandleConsoleCommand(
  void* commandArgs
)
{
  auto* const args = static_cast<CSimConCommand::ParsedCommandArgs*>(commandArgs);
  if (args != nullptr && args->size() >= 2u) {
    ApplyIntSimConVarArgs(*args, &mValue);
    return 1;
  }

  CON_Printf("int %s == %d", mName ? mName : "", mValue);
  return 0;
}

/**
 * Handles bool sim-convar command arguments using legacy bool parser
 * semantics (`=`, on/off/true/false/show/tog, numeric fallback).
 */
template <>
int moho::TSimConVarInstance<bool>::HandleConsoleCommand(
  void* commandArgs
)
{
  auto* const args = static_cast<CSimConCommand::ParsedCommandArgs*>(commandArgs);
  return args != nullptr ? HandleBoolSimConVarArgs(*args, mName, &mValue) : HandleBoolSimConVarArgs({}, mName, &mValue);
}

/**
 * Handles uint8 sim-convar command arguments and prints current value when no
 * RHS token is provided.
 */
template <>
int moho::TSimConVarInstance<std::uint8_t>::HandleConsoleCommand(
  void* commandArgs
)
{
  auto* const args = static_cast<CSimConCommand::ParsedCommandArgs*>(commandArgs);
  if (args != nullptr && args->size() >= 2u) {
    ApplyUInt8SimConVarArgs(*args, &mValue);
    return 1;
  }

  CON_Printf("uint8 %s == %d", mName ? mName : "", static_cast<int>(mValue));
  return 0;
}

/**
 * Returns pointer to the float value lane.
 */
template <>
void* moho::TSimConVarInstance<float>::GetValueStorage()
{
  return &mValue;
}

/**
 * Returns pointer to the bool value lane.
 */
template <>
void* moho::TSimConVarInstance<bool>::GetValueStorage()
{
  return &mValue;
}

/**
 * Returns pointer to the int value lane.
 */
template <>
void* moho::TSimConVarInstance<int>::GetValueStorage()
{
  return &mValue;
}

/**
 * Builds one reflected int reference for this convar value and copies it into
 * `outRef`.
 */
template <>
scfa::RRef* moho::TSimConVarInstance<int>::GetValueRef(
  scfa::RRef* const outRef
)
{
  if (outRef == nullptr) {
    return nullptr;
  }

  scfa::RRef intValueRef{};
  intValueRef = scfa::MakeRRef<int>(&mValue);
  outRef->mObj = intValueRef.mObj;
  outRef->mType = intValueRef.mType;
  return outRef;
}

/**
 * Builds one reflected bool reference for this convar value and copies it
 * into `outRef`.
 */
template <>
scfa::RRef* moho::TSimConVarInstance<bool>::GetValueRef(
  scfa::RRef* const outRef
)
{
  if (outRef == nullptr) {
    return nullptr;
  }

  scfa::RRef boolValueRef{};
  boolValueRef = scfa::MakeRRef<bool>(&mValue);
  outRef->mObj = boolValueRef.mObj;
  outRef->mType = boolValueRef.mType;
  return outRef;
}

/**
 * Builds one reflected uint8 reference for this convar value and copies it
 * into `outRef`.
 */
template <>
scfa::RRef* moho::TSimConVarInstance<std::uint8_t>::GetValueRef(
  scfa::RRef* const outRef
)
{
  if (outRef == nullptr) {
    return nullptr;
  }

  scfa::RRef uint8ValueRef{};
  uint8ValueRef = scfa::MakeRRef<unsigned char>(&mValue);
  outRef->mObj = uint8ValueRef.mObj;
  outRef->mType = uint8ValueRef.mType;
  return outRef;
}

/**
 * Builds one reflected string reference for this convar value and copies it
 * into `outRef`.
 */
template <>
scfa::RRef* moho::TSimConVarInstance<fa::string>::GetValueRef(
  scfa::RRef* const outRef
)
{
  if (outRef == nullptr) {
    return nullptr;
  }

  scfa::RRef stringValueRef{};
  stringValueRef = scfa::MakeRRef<fa::string>(&mValue);
  outRef->mObj = stringValueRef.mObj;
  outRef->mType = stringValueRef.mType;
  return outRef;
}

/**
 * Handles string sim-convar command arguments (`= value` or direct
 * assignment); prints current value when no RHS argument is provided.
 */
template <>
int moho::TSimConVarInstance<fa::string>::HandleConsoleCommand(
  void* commandArgs
)
{
  auto* const args = static_cast<CSimConCommand::ParsedCommandArgs*>(commandArgs);
  return args != nullptr ? HandleStringSimConVarArgs(*args, mName, &mValue)
                         : HandleStringSimConVarArgs({}, mName, &mValue);
}

/**
 * Builds one reflected float reference for this convar value and copies it
 * into `outRef`.
 */
template <>
scfa::RRef* moho::TSimConVarInstance<float>::GetValueRef(
  scfa::RRef* const outRef
)
{
  if (outRef == nullptr) {
    return nullptr;
  }

  scfa::RRef floatValueRef{};
  floatValueRef = scfa::MakeRRef<float>(&mValue);
  outRef->mObj = floatValueRef.mObj;
  outRef->mType = floatValueRef.mType;
  return outRef;
}

/**
 * Handles float sim-convar command arguments and prints current value when no
 * RHS token is provided.
 */
template <>
int moho::TSimConVarInstance<float>::HandleConsoleCommand(
  void* commandArgs
)
{
  auto* const args = static_cast<CSimConCommand::ParsedCommandArgs*>(commandArgs);
  if (args != nullptr && args->size() >= 2u) {
    ApplyFloatSimConVarArgs(*args, &mValue);
    return 1;
  }

  CON_Printf("float %s == %.4f", mName ? mName : "", mValue);
  return 0;
}
