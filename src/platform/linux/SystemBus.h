// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstdint>
#include <expected>
#include <initializer_list>
#include <memory>
#include <string>

namespace platform::linux_desktop
{
  /**
   * Added in our engine implementation (issue #931): a connection to the system's services (D-Bus), through
   * libdbus-1.so.3, which is loaded at run time: the game needs it no more than SDL does. Each call waits for the
   * service, for five seconds at most. One thread at a time.
   */
  class SystemBus
  {
  public:
    struct Service
    {
      const char* name;
      const char* path;
      const char* interfaceName;
    };

    /**
     * An answer, or why there is none, in the words of the bus.
     */
    template <class Result>
    using Answer = std::expected<Result, std::string>;

    [[nodiscard]] static Answer<std::unique_ptr<SystemBus>> Open();
    ~SystemBus();
    SystemBus(const SystemBus&) = delete;
    SystemBus& operator=(const SystemBus&) = delete;

    /**
     * A property that is a text.
     */
    [[nodiscard]] Answer<std::string> Text(const Service& service, const char* property);
    /**
     * Calls a method that takes texts and answers with a number.
     */
    [[nodiscard]] Answer<std::uint32_t>
    Number(const Service& service, const char* method, std::initializer_list<const char*> texts);
    /**
     * Calls a method that takes a number and answers with nothing.
     */
    Answer<void> Tell(const Service& service, const char* method, std::uint32_t number);

  private:
    SystemBus() = default;

    void* mConnection = nullptr; // DBusConnection
  };
} // namespace platform::linux_desktop
