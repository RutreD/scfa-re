// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation: see SystemBus.h. The calls: https://dbus.freedesktop.org/doc/api/html/

#include "platform/linux/SystemBus.h"

#include <dlfcn.h>

#include <cstddef>
#include <functional>
#include <utility>

namespace platform::linux_desktop
{
  namespace
  {
    using Connection = void; // DBusConnection
    struct Message;

    /**
     * DBusError, whose first two members are for its users.
     */
    struct Error
    {
      const char* name = nullptr;
      const char* message = nullptr;
      std::uint32_t bits = 0;
      void* padding = nullptr;
    };

    /**
     * DBusMessageIter, which belongs to libdbus; it has 72 bytes, and this has room to spare.
     */
    struct Cursor
    {
      alignas(std::max_align_t) std::byte bytes[256];
    };

    constexpr int kSystemBus = 1; // DBUS_BUS_SYSTEM
    constexpr int kText = 's';    // DBUS_TYPE_STRING
    constexpr int kNumber = 'u';  // DBUS_TYPE_UINT32
    constexpr int kVariant = 'v'; // DBUS_TYPE_VARIANT
    constexpr int kMostMs = 5000;

    struct Library
    {
      std::uint32_t (*threads)() = nullptr;
      void (*errorInit)(Error*) = nullptr;
      void (*errorFree)(Error*) = nullptr;
      Connection* (*open)(int, Error*) = nullptr;
      void (*exitOnDisconnect)(Connection*, std::uint32_t) = nullptr;
      void (*close)(Connection*) = nullptr;
      void (*unref)(Connection*) = nullptr;
      Message* (*call)(const char*, const char*, const char*, const char*) = nullptr;
      void (*unrefMessage)(Message*) = nullptr;
      void (*initAppend)(Message*, Cursor*) = nullptr;
      std::uint32_t (*append)(Cursor*, int, const void*) = nullptr;
      Message* (*send)(Connection*, Message*, int, Error*) = nullptr;
      std::uint32_t (*initRead)(Message*, Cursor*) = nullptr;
      int (*typeOf)(Cursor*) = nullptr;
      void (*enter)(Cursor*, Cursor*) = nullptr;
      void (*read)(Cursor*, void*) = nullptr;
      bool complete = false;
    };

    /**
     * libdbus, once for the process, and never closed: its threads' state lives in it.
     */
    [[nodiscard]] const Library& Bus()
    {
      static const Library library = [] {
        Library found;
        void* const module = ::dlopen("libdbus-1.so.3", RTLD_NOW | RTLD_LOCAL);
        if (module == nullptr) {
          return found;
        }
        found.complete = true;
        const auto find = [&]<class Function>(Function*& function, const char* const name) {
          function = reinterpret_cast<Function*>(::dlsym(module, name));
          found.complete = found.complete && function != nullptr;
        };
        find(found.threads, "dbus_threads_init_default");
        find(found.errorInit, "dbus_error_init");
        find(found.errorFree, "dbus_error_free");
        find(found.open, "dbus_bus_get_private");
        find(found.exitOnDisconnect, "dbus_connection_set_exit_on_disconnect");
        find(found.close, "dbus_connection_close");
        find(found.unref, "dbus_connection_unref");
        find(found.call, "dbus_message_new_method_call");
        find(found.unrefMessage, "dbus_message_unref");
        find(found.initAppend, "dbus_message_iter_init_append");
        find(found.append, "dbus_message_iter_append_basic");
        find(found.send, "dbus_connection_send_with_reply_and_block");
        find(found.initRead, "dbus_message_iter_init");
        find(found.typeOf, "dbus_message_iter_get_arg_type");
        find(found.enter, "dbus_message_iter_recurse");
        find(found.read, "dbus_message_iter_get_basic");
        found.complete = found.complete && found.threads() != 0U;
        return found;
      }();
      return library;
    }

    /**
     * Takes the words out of an error, which has some.
     */
    [[nodiscard]] std::string Words(
      Error& error
    )
    {
      std::string words = error.message != nullptr ? error.message : "no answer";
      Bus().errorFree(&error);
      return words;
    }

    /**
     * Sends a call with what `write` puts into it, and gives the answer to `read`, which says whether it was as
     * expected.
     */
    [[nodiscard]] SystemBus::Answer<void> Exchange(
      Connection* const connection,
      const SystemBus::Service& service,
      const char* const interfaceName,
      const char* const method,
      const std::function<bool(Cursor&)>& write,
      const std::function<bool(Cursor*)>& read
    )
    {
      const Library& bus = Bus();
      Message* const question = bus.call(service.name, service.path, interfaceName, method);
      if (question == nullptr) {
        return std::unexpected("no memory");
      }
      Cursor in{};
      bus.initAppend(question, &in);
      if (!write(in)) {
        bus.unrefMessage(question);
        return std::unexpected("no memory");
      }
      Error error;
      bus.errorInit(&error);
      Message* const answer = bus.send(connection, question, kMostMs, &error);
      bus.unrefMessage(question);
      if (answer == nullptr) {
        return std::unexpected(Words(error));
      }
      Cursor out{};
      const bool expected = read(bus.initRead(answer, &out) != 0U ? &out : nullptr);
      bus.unrefMessage(answer);
      if (!expected) {
        return std::unexpected("an answer of another kind");
      }
      return {};
    }
  } // namespace

  SystemBus::Answer<std::unique_ptr<SystemBus>> SystemBus::Open()
  {
    const Library& bus = Bus();
    if (!bus.complete) {
      return std::unexpected("this system has no libdbus-1.so.3");
    }
    Error error;
    bus.errorInit(&error);
    void* const connection = bus.open(kSystemBus, &error);
    if (connection == nullptr) {
      return std::unexpected(Words(error));
    }
    bus.exitOnDisconnect(connection, 0U); // or the end of the bus would be the end of the game
    std::unique_ptr<SystemBus> opened(new SystemBus);
    opened->mConnection = connection;
    return opened;
  }

  SystemBus::~SystemBus()
  {
    if (mConnection != nullptr) {
      Bus().close(mConnection);
      Bus().unref(mConnection);
    }
  }

  SystemBus::Answer<std::string> SystemBus::Text(
    const Service& service,
    const char* const property
  )
  {
    const Library& bus = Bus();
    std::string text;
    const Answer<void> done = Exchange(mConnection, service, "org.freedesktop.DBus.Properties", "Get", [&](Cursor& in) {
      return bus.append(&in, kText, &service.interfaceName) != 0U && bus.append(&in, kText, &property) != 0U;
    }, [&](Cursor* const out) {
      if (out == nullptr || bus.typeOf(out) != kVariant) {
        return false;
      }
      Cursor inner{};
      bus.enter(out, &inner);
      if (bus.typeOf(&inner) != kText) {
        return false;
      }
      const char* value = nullptr;
      bus.read(&inner, static_cast<void*>(&value));
      text = value;
      return true;
    });
    if (!done.has_value()) {
      return std::unexpected(done.error());
    }
    return text;
  }

  SystemBus::Answer<std::uint32_t> SystemBus::Number(
    const Service& service,
    const char* const method,
    const std::initializer_list<const char*> texts
  )
  {
    const Library& bus = Bus();
    std::uint32_t number = 0;
    const Answer<void> done = Exchange(mConnection, service, service.interfaceName, method, [&](Cursor& in) {
      for (const char* const& text : texts) {
        if (bus.append(&in, kText, static_cast<const void*>(&text)) == 0U) {
          return false;
        }
      }
      return true;
    }, [&](Cursor* const out) {
      if (out == nullptr || bus.typeOf(out) != kNumber) {
        return false;
      }
      bus.read(out, &number);
      return true;
    });
    if (!done.has_value()) {
      return std::unexpected(done.error());
    }
    return number;
  }

  SystemBus::Answer<void> SystemBus::Tell(
    const Service& service,
    const char* const method,
    const std::uint32_t number
  )
  {
    return Exchange(mConnection, service, service.interfaceName, method, [&](Cursor& in) {
      return Bus().append(&in, kNumber, &number) != 0U;
    }, [](Cursor*) {
      return true;
    });
  }
} // namespace platform::linux_desktop
