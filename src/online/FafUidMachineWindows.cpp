// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation (issue #542): this computer's details for the lobby's unique_id on Windows
// (FafUid.h), read from WMI's root\cimv2 the way FAF's faf-uid reads them: per property the first instance whose value
// is a string (a 32-bit number as its low 16 bits in decimal, as faf-uid prints it), else "invalid"; the screen as a
// system-DPI-aware program sees the primary monitor.

#include "online/FafUid.h"

#include <string>
#include <tuple>
#include <utility>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <oleauto.h>
#include <wbemidl.h>

namespace scfa::online
{
  namespace
  {
    const std::string kInvalid = "invalid";

    std::string Narrow(
      const wchar_t* const text,
      const std::size_t length
    )
    {
      if (length == 0) {
        return {};
      }
      const int count = ::WideCharToMultiByte(CP_UTF8, 0, text, static_cast<int>(length), nullptr, 0, nullptr, nullptr);
      std::string out(static_cast<std::size_t>(count), '\0');
      (void)::WideCharToMultiByte(CP_UTF8, 0, text, static_cast<int>(length), out.data(), count, nullptr, nullptr);
      return out;
    }

    /**
     * A BSTR that frees itself.
     */
    class Bstr
    {
    public:
      explicit Bstr(
        const wchar_t* const text
      )
        : mText(::SysAllocString(text))
      {}
      ~Bstr()
      {
        ::SysFreeString(mText);
      }
      Bstr(const Bstr&) = delete;
      Bstr& operator=(const Bstr&) = delete;
      [[nodiscard]] BSTR Get() const
      {
        return mText;
      }

    private:
      BSTR mText;
    };

    /**
     * WMI's root\cimv2 for this thread, as faf-uid connects to it; IsOpen() false when any step failed.
     */
    class Wmi
    {
    public:
      Wmi()
      {
        const HRESULT com = ::CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        mUninitialize = SUCCEEDED(com); // RPC_E_CHANGED_MODE: the thread is a single-threaded one already
        // Process-wide, and refused once anything in the process set it (RPC_E_TOO_LATE); WMI works either way.
        (void)::CoInitializeSecurity(
          nullptr,
          -1,
          nullptr,
          nullptr,
          RPC_C_AUTHN_LEVEL_DEFAULT,
          RPC_C_IMP_LEVEL_IMPERSONATE,
          nullptr,
          EOAC_NONE,
          nullptr
        );
        IWbemLocator* locator = nullptr;
        if (
          FAILED(
            ::CoCreateInstance(
              CLSID_WbemLocator, nullptr, CLSCTX_INPROC_SERVER, IID_IWbemLocator, reinterpret_cast<void**>(&locator)
            )
          )
        ) {
          return;
        }
        const Bstr space(L"root\\cimv2");
        const HRESULT connected = locator->ConnectServer(
          space.Get(), nullptr, nullptr, nullptr, WBEM_FLAG_CONNECT_USE_MAX_WAIT, nullptr, nullptr, &mServices
        );
        locator->Release();
        if (FAILED(connected)) {
          mServices = nullptr;
          return;
        }
        if (
          FAILED(
            ::CoSetProxyBlanket(
              mServices,
              RPC_C_AUTHN_WINNT,
              RPC_C_AUTHZ_NONE,
              nullptr,
              RPC_C_AUTHN_LEVEL_CALL,
              RPC_C_IMP_LEVEL_IMPERSONATE,
              nullptr,
              EOAC_NONE
            )
          )
        ) {
          mServices->Release();
          mServices = nullptr;
        }
      }
      ~Wmi()
      {
        if (mServices != nullptr) {
          mServices->Release();
        }
        if (mUninitialize) {
          ::CoUninitialize();
        }
      }
      Wmi(const Wmi&) = delete;
      Wmi& operator=(const Wmi&) = delete;

      /**
       * `property` of the first instance of `table` (matching `filter`) that has one, else "invalid".
       */
      [[nodiscard]] std::string Value(
        const wchar_t* const table,
        const wchar_t* const property,
        const wchar_t* const filter = nullptr
      ) const
      {
        if (mServices == nullptr) {
          return kInvalid;
        }
        std::wstring query = L"SELECT * FROM ";
        query += table;
        if (filter != nullptr) {
          query += L" WHERE ";
          query += filter;
        }
        const Bstr language(L"WQL");
        const Bstr text(query.c_str());
        IEnumWbemClassObject* rows = nullptr;
        if (FAILED(mServices->ExecQuery(language.Get(), text.Get(), WBEM_FLAG_FORWARD_ONLY, nullptr, &rows))) {
          return kInvalid;
        }
        std::string found = kInvalid;
        bool have = false;
        for (;;) {
          IWbemClassObject* row = nullptr;
          ULONG count = 0;
          if (rows->Next(WBEM_INFINITE, 1, &row, &count) != WBEM_S_NO_ERROR || count == 0 || row == nullptr) {
            break;
          }
          VARIANT value;
          ::VariantInit(&value);
          const HRESULT got = row->Get(property, 0, &value, nullptr, nullptr);
          if (SUCCEEDED(got) && !have) {
            if (value.vt == VT_BSTR) {
              found = Narrow(value.bstrVal, ::SysStringLen(value.bstrVal));
              have = true;
            } else if (value.vt == VT_I4) {
              found = std::to_string(static_cast<int>(value.iVal)); // faf-uid prints the low 16 bits
              have = true;
            }
          }
          ::VariantClear(&value);
          row->Release();
          if (FAILED(got) || have) {
            break;
          }
        }
        rows->Release();
        return found;
      }

    private:
      IWbemServices* mServices = nullptr;
      bool mUninitialize = false;
    };

    /**
     * The primary monitor's size as a system-DPI-aware program measures it (faf-uid calls SetProcessDPIAware).
     */
    std::pair<std::string, std::string> ScreenSize()
    {
      using SetContext = DPI_AWARENESS_CONTEXT(WINAPI*)(DPI_AWARENESS_CONTEXT);
      const auto set = reinterpret_cast<SetContext>(
        reinterpret_cast<void*>(::GetProcAddress(::GetModuleHandleW(L"user32.dll"), "SetThreadDpiAwarenessContext"))
      );
      DPI_AWARENESS_CONTEXT previous = nullptr;
      if (set != nullptr) {
        previous = set(DPI_AWARENESS_CONTEXT_SYSTEM_AWARE);
      }
      const int width = ::GetSystemMetrics(SM_CXSCREEN);
      const int height = ::GetSystemMetrics(SM_CYSCREEN);
      if (set != nullptr && previous != nullptr) {
        (void)set(previous);
      }
      return {std::to_string(width), std::to_string(height)};
    }
  } // namespace

  FafUidMachine FafUid_ReadMachine()
  {
    const Wmi wmi;
    FafUidMachine m;
    m.uuid = wmi.Value(L"Win32_ComputerSystemProduct", L"UUID");
    m.model = wmi.Value(L"Win32_ComputerSystem", L"Model");
    m.manufacturer = wmi.Value(L"Win32_ComputerSystem", L"Manufacturer");
    std::tie(m.displayWidth, m.displayHeight) = ScreenSize();
    m.memorySerial0 = wmi.Value(L"Win32_PhysicalMemory", L"SerialNumber");
    m.motherboardVendor = wmi.Value(L"Win32_BaseBoard", L"Manufacturer");
    m.motherboardName = wmi.Value(L"Win32_BaseBoard", L"Product");
    m.disksControllerId = wmi.Value(L"Win32_IDEController", L"DeviceID");
    m.disksVolumeSerial = wmi.Value(L"Win32_LogicalDisk", L"VolumeSerialNumber", L"DeviceID=\"C:\"");
    m.biosManufacturer = wmi.Value(L"Win32_BIOS", L"Manufacturer");
    m.biosSmbiosVersion = wmi.Value(L"Win32_BIOS", L"SMBIOSBIOSVersion");
    m.biosSerial = wmi.Value(L"Win32_BIOS", L"SerialNumber");
    m.biosDescription = wmi.Value(L"Win32_BIOS", L"Description");
    m.biosDate = wmi.Value(L"Win32_BIOS", L"ReleaseDate");
    m.biosVersion = wmi.Value(L"Win32_BIOS", L"Version");
    m.processorName = wmi.Value(L"Win32_Processor", L"Name");
    m.processorId = wmi.Value(L"Win32_Processor", L"ProcessorId");
    m.osType = "Windows";
    m.osVersion = wmi.Value(L"Win32_OperatingSystem", L"Version");
    return m;
  }
} // namespace scfa::online
