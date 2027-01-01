// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation: platform/speed/Speed.h on Windows.
//
// By its documentation Windows gives a window that is covered or not in focus less speed, and on Windows 11 no
// millisecond timer, unless the process asks for them:
// https://learn.microsoft.com/en-us/windows/win32/procthread/quality-of-service
// https://learn.microsoft.com/en-us/windows/win32/api/processthreadsapi/nf-processthreadsapi-setprocessinformation

#include "platform/speed/Speed.h"

#include <Windows.h>

#include <powersetting.h>
#include <powrprof.h>

#include <atomic>
#include <format>

namespace platform::speed
{
  namespace
  {
    /**
     * Windows 8 and later have it, and the game starts without it too.
     */
    using SetInformation = decltype(&::SetProcessInformation);

    [[nodiscard]] SetInformation FindSetInformation()
    {
      const HMODULE kernel = ::GetModuleHandleW(L"kernel32.dll");
      return kernel != nullptr ? reinterpret_cast<SetInformation>(::GetProcAddress(kernel, "SetProcessInformation"))
                               : nullptr;
    }

    /**
     * Full speed and the millisecond timer, also behind another window.
     */
    class FullSpeed final : public Request
    {
    public:
      [[nodiscard]] const char* Name() const override
      {
        return "full speed behind other windows";
      }

      [[nodiscard]] Answer Ask(
        const Need&
      ) override
      {
        if (mHeld.held) {
          return mHeld;
        }
        if (mSet == nullptr) {
          mHeld = {false, "this Windows does not know it"};
        } else if (Decide(kSpeed | kTimer)) {
          mHeld = {true, "with the millisecond timer"};
        } else if (Decide(kSpeed)) {
          mHeld = {true, "this Windows never takes the timer away"};
        } else {
          mHeld = {false, std::format("Windows refused it (error {})", ::GetLastError())};
        }
        return mHeld;
      }

      void GiveBack() override
      {
        (void)Decide(0); // Windows decides again
        mHeld = {};
      }

      [[nodiscard]] Answer Look() override
      {
        return mHeld; // nothing but this process changes it
      }

    private:
      static constexpr ULONG kSpeed = PROCESS_POWER_THROTTLING_EXECUTION_SPEED;         // Windows 10
      static constexpr ULONG kTimer = PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION; // Windows 11

      [[nodiscard]] bool Decide(
        const ULONG what
      ) const
      {
        // Not throttled in what the process decides itself.
        PROCESS_POWER_THROTTLING_STATE state{
          .Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION, .ControlMask = what, .StateMask = 0
        };
        return mSet(::GetCurrentProcess(), ProcessPowerThrottling, &state, sizeof(state)) != FALSE;
      }

      SetInformation mSet = FindSetInformation();
      Answer mHeld;
    };

    /**
     * The computer stays awake, and its display while the player looks at it. Windows holds it for the thread.
     */
    class StayAwake final : public Request
    {
    public:
      [[nodiscard]] const char* Name() const override
      {
        return "no sleep";
      }

      [[nodiscard]] Answer Ask(
        const Need& need
      ) override
      {
        const DWORD display = need.display ? ES_DISPLAY_REQUIRED : 0U;
        mHeld = ::SetThreadExecutionState(ES_CONTINUOUS | ES_SYSTEM_REQUIRED | display) == 0
          ? Answer{false, "Windows refused it"}
          : Answer{true, need.display ? "the display stays on" : "the display may go off"};
        return mHeld;
      }

      void GiveBack() override
      {
        (void)::SetThreadExecutionState(ES_CONTINUOUS);
        mHeld = {};
      }

      [[nodiscard]] Answer Look() override
      {
        return mHeld;
      }

    private:
      Answer mHeld;
    };

    /**
     * Windows 11 2024 has an energy saver that also a computer on mains power can have on: GUID_ENERGY_SAVER_STATUS of
     * winnt.h, which older SDKs lack.
     */
    constexpr GUID kEnergySaver{0x550e8400, 0xe29b, 0x41d4, {0xa7, 0x16, 0x44, 0x66, 0x55, 0x44, 0x00, 0x00}};
    constexpr int kNotTold = -1;
    std::atomic<int> sEnergySaver{kNotTold}; ///< 0 it is off

    ULONG CALLBACK TakeEnergySaver(
      void*,
      const ULONG type,
      void* const setting
    )
    {
      const auto* const told = static_cast<const POWERBROADCAST_SETTING*>(setting);
      if (type == PBT_POWERSETTINGCHANGE && told != nullptr && told->DataLength >= sizeof(DWORD)) {
        sEnergySaver = static_cast<int>(*reinterpret_cast<const DWORD*>(told->Data));
      }
      return ERROR_SUCCESS;
    }

    /**
     * Windows tells the value at once and every change from then on, until the program ends.
     */
    void HearOfEnergySaver()
    {
      const HMODULE power = ::LoadLibraryExW(L"powrprof.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32); // stays loaded
      const auto hear = power != nullptr ? reinterpret_cast<decltype(&::PowerSettingRegisterNotification)>(
                                             ::GetProcAddress(power, "PowerSettingRegisterNotification")
                                           )
                                         : nullptr;
      if (hear == nullptr) {
        return;
      }
      static DEVICE_NOTIFY_SUBSCRIBE_PARAMETERS sTake{.Callback = &TakeEnergySaver, .Context = nullptr};
      HPOWERNOTIFY registration = nullptr;
      if (hear(&kEnergySaver, DEVICE_NOTIFY_CALLBACK, &sTake, &registration) != ERROR_SUCCESS) {
        return;
      }
      for (int tries = 0; tries < 20 && sEnergySaver == kNotTold; ++tries) {
        ::Sleep(5);
      }
    }
  } // namespace

  std::vector<std::unique_ptr<Request>> SystemRequests()
  {
    std::vector<std::unique_ptr<Request>> requests;
    requests.push_back(std::make_unique<FullSpeed>());
    requests.push_back(std::make_unique<StayAwake>());
    return requests;
  }

  bool SystemSavesPower()
  {
    static const bool sHears = [] {
      HearOfEnergySaver();
      return true;
    }();
    (void)sHears;
    if (sEnergySaver > 0) {
      return true;
    }
    SYSTEM_POWER_STATUS status{};
    return ::GetSystemPowerStatus(&status) != FALSE && status.SystemStatusFlag == 1; // "battery saver" is on
  }
} // namespace platform::speed
