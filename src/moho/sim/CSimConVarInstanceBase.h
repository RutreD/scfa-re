// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <string>
#include <string_view>
#include <type_traits>
#include <typeinfo>

#include "scfa/core/containers/String.h"
#include "scfa/core/reflection/Reflection.h"
#include "scfa/core/utils/Logging.h"
#include "legacy/containers/String.h"
#include "moho/sim/CSimConCommand.h"
#include "platform/NanSign.h"
#include "platform/NumberText.h"

namespace moho
{
  namespace detail
  {
    [[nodiscard]] inline bool ParseBoolToken(
      const std::string_view token,
      bool& outValue
    ) noexcept
    {
      const char* const text = token.data();
      if (
        token == "1" || scfa::STR_EqualsNoCase(text, "true") || scfa::STR_EqualsNoCase(text, "on") ||
        scfa::STR_EqualsNoCase(text, "yes")
      ) {
        outValue = true;
        return true;
      }
      if (
        token == "0" || scfa::STR_EqualsNoCase(text, "false") || scfa::STR_EqualsNoCase(text, "off") ||
        scfa::STR_EqualsNoCase(text, "no")
      ) {
        outValue = false;
        return true;
      }

      return false;
    }

    template <typename T>
    [[nodiscard]] bool ParseSimConValue(
      const std::string& token,
      T& outValue
    )
    {
      if constexpr (std::is_same_v<T, bool>) {
        bool parsed = false;
        if (!ParseBoolToken(token, parsed)) {
          return false;
        }
        outValue = parsed;
        return true;
      } else if constexpr (std::is_same_v<T, int>) {
        char* endPtr = nullptr;
        errno = 0;
        const int parsed = platform::ReadInt(token.c_str(), &endPtr);
        if (endPtr == token.c_str() || (endPtr && *endPtr != '\0') || errno == ERANGE) {
          return false;
        }
        outValue = parsed;
        return true;
      } else if constexpr (std::is_same_v<T, float>) {
        char* endPtr = nullptr;
        errno = 0;
        const double read = platform::ReadNumber(token.c_str(), &endPtr);
        const float parsed = platform::NanFromPc(static_cast<float>(read));
        const bool outside = errno == ERANGE || std::isinf(parsed) != std::isinf(read) || (parsed == 0) != (read == 0);
        if (endPtr == token.c_str() || (endPtr && *endPtr != '\0') || outside) {
          return false;
        }
        outValue = parsed;
        return true;
      } else if constexpr (std::is_same_v<T, std::uint8_t>) {
        int parsed = 0;
        if (!ParseSimConValue<int>(token, parsed)) {
          return false;
        }
        if (parsed < 0 || parsed > 255) {
          return false;
        }
        outValue = static_cast<std::uint8_t>(parsed);
        return true;
      } else if constexpr (std::is_same_v<T, fa::string>) {
        outValue.assign_owned(token.c_str());
        return true;
      } else {
        return false;
      }
    }

    template <typename T>
    void LogSimConValue(
      const char* const name,
      const T& value
    )
    {
      if constexpr (std::is_same_v<T, bool>) {
        scfa::Logf("bool %s == %s", name ? name : "", value ? "on" : "off");
      } else if constexpr (std::is_same_v<T, int>) {
        scfa::Logf("int %s == %d", name ? name : "", value);
      } else if constexpr (std::is_same_v<T, float>) {
        scfa::Logf("float %s == %.4f", name ? name : "", value);
      } else if constexpr (std::is_same_v<T, std::uint8_t>) {
        scfa::Logf("uint8 %s == %d", name ? name : "", static_cast<int>(value));
      } else if constexpr (std::is_same_v<T, fa::string>) {
        scfa::Logf("string %s == %s", name ? name : "", value.c_str());
      }
    }

    template <typename T>
    [[nodiscard]] scfa::RType* CachedRType()
    {
      static scfa::RType* sType = nullptr;
      if (!sType) {
        sType = scfa::LookupRType(typeid(T));
      }
      return sType;
    }
  } // namespace detail

  class CSimConVarInstanceBase
  {
  public:
    /**
     * Initializes one base sim-convar instance object with a bound command
     * name lane.
     */
    explicit CSimConVarInstanceBase(const char* name);

    /**
     * Initializes one base sim-convar instance object and installs the `CSimConVarInstanceBase` vtable lane; the second
     * constructor lane is an equivalent alias.
     */
    CSimConVarInstanceBase();

    /**
     * Scalar-deleting destructor for base convar-instance objects.
     */
    virtual ~CSimConVarInstanceBase();

    /**
     * Handles console command args for this typed convar instance.
     */
    virtual int HandleConsoleCommand(void* commandArgs) = 0;

    /**
     * Returns pointer to underlying typed value storage used by Sim convar readers.
     */
    virtual void* GetValueStorage() = 0;

    /**
     * Exports the typed value as a reflection `scfa::RRef`.
     */
    virtual scfa::RRef* GetValueRef(scfa::RRef* outRef) = 0;

  public:
    const char* mName;
  };

  /**
   * Both instances are constructed via `TSimConVar<T>::CreateInstance()` above.
   */
  template <typename T>
  class TSimConVarInstance : public CSimConVarInstanceBase
  {
  public:
    int HandleConsoleCommand(
      void* commandArgs
    ) override
    {
      auto* const args = static_cast<CSimConCommand::ParsedCommandArgs*>(commandArgs);
      if (args != nullptr && args->size() >= 2u) {
        T parsed{};
        if (detail::ParseSimConValue<T>((*args)[1], parsed)) {
          mValue = parsed;
          return 1;
        }
      }

      detail::LogSimConValue<T>(mName, mValue);
      return 0;
    }

    /**
     * Returns the address of the typed value (`mValue`).
     */
    void* GetValueStorage() override
    {
      return &mValue;
    }

    scfa::RRef* GetValueRef(
      scfa::RRef* outRef
    ) override
    {
      if (!outRef) {
        return nullptr;
      }

      outRef->mObj = &mValue;
      outRef->mType = detail::CachedRType<T>();
      return outRef;
    }

  public:
    T mValue;
  };

  /**
   * Handles int sim-convar command arguments via the shared int parser helper;
   * prints current value when fewer than two tokens are provided.
   */
  template <>
  int TSimConVarInstance<int>::HandleConsoleCommand(void* commandArgs);

  /**
   * Handles bool sim-convar command arguments using legacy bool parsing
   * semantics (`=`, on/off/true/false/show/tog, numeric fallback).
   */
  template <>
  int TSimConVarInstance<bool>::HandleConsoleCommand(void* commandArgs);

  /**
   * Handles uint8 sim-convar command arguments via the shared uint8 parser
   * helper; prints current value when fewer than two tokens are provided.
   */
  template <>
  int TSimConVarInstance<std::uint8_t>::HandleConsoleCommand(void* commandArgs);

  /**
   * Handles string sim-convar command arguments (`= value` or direct
   * assignment); prints current value when fewer than two tokens are provided.
   */
  template <>
  int TSimConVarInstance<fa::string>::HandleConsoleCommand(void* commandArgs);

  /**
   * Handles float sim-convar command arguments using the float command parser semantics (`=`, `+=`, `-=`, `*=`, `/=`,
   * direct value); prints current value when no RHS token is provided.
   */
  template <>
  int TSimConVarInstance<float>::HandleConsoleCommand(void* commandArgs);

  /**
   * Returns pointer to the float value lane.
   */
  template <>
  void* TSimConVarInstance<float>::GetValueStorage();

  /**
   * Returns pointer to the bool value lane.
   */
  template <>
  void* TSimConVarInstance<bool>::GetValueStorage();

  /**
   * Returns pointer to the int value lane.
   */
  template <>
  void* TSimConVarInstance<int>::GetValueStorage();

  /**
   * Builds one reflected bool reference for this convar value and copies it
   * into `outRef`.
   */
  template <>
  scfa::RRef* TSimConVarInstance<bool>::GetValueRef(scfa::RRef* outRef);

  /**
   * Builds one reflected int reference for this convar value and copies it
   * into `outRef`.
   */
  template <>
  scfa::RRef* TSimConVarInstance<int>::GetValueRef(scfa::RRef* outRef);

  /**
   * Builds one reflected uint8 reference for this convar value and copies it
   * into `outRef`.
   */
  template <>
  scfa::RRef* TSimConVarInstance<std::uint8_t>::GetValueRef(scfa::RRef* outRef);

  /**
   * Builds one reflected string reference for this convar value and copies it
   * into `outRef`.
   */
  template <>
  scfa::RRef* TSimConVarInstance<fa::string>::GetValueRef(scfa::RRef* outRef);

  /**
   * Builds one reflected float reference for this convar value and copies it
   * into `outRef`.
   */
  template <>
  scfa::RRef* TSimConVarInstance<float>::GetValueRef(scfa::RRef* outRef);

  /**
   * Constructs one `TSimConVarInstance<fa::string>` in-place at `instance` from `(name, value)`. `value` is taken by
   * value and moved into `mValue`. Wired from `TSimConVar<fa::string>::CreateInstance()` (CSimConVarBase.cpp).
   */
  [[nodiscard]] TSimConVarInstance<fa::string>* ConstructTSimConVarInstanceString(
    TSimConVarInstance<fa::string>* instance,
    const char* name,
    fa::string value
  ) noexcept;
} // namespace moho
