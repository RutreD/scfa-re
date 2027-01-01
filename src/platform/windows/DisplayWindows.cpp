// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation (issue #1113): what Windows knows of a display beside SDL.

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <SDL3/SDL_rect.h>

#include <Windows.h>

#include "platform/Edid.h"
#include "platform/sdl/WindowSdlPlatform.h"
#include "scfa/view/DisplayKind.h"
#include "scfa/view/DisplayRecord.h"

namespace
{
  using scfa::view::Connection;

  [[nodiscard]] Connection ConnectionOf(
    const DISPLAYCONFIG_VIDEO_OUTPUT_TECHNOLOGY technology
  )
  {
    switch (technology) {
    case DISPLAYCONFIG_OUTPUT_TECHNOLOGY_INTERNAL:
    case DISPLAYCONFIG_OUTPUT_TECHNOLOGY_LVDS:
    case DISPLAYCONFIG_OUTPUT_TECHNOLOGY_DISPLAYPORT_EMBEDDED:
    case DISPLAYCONFIG_OUTPUT_TECHNOLOGY_UDI_EMBEDDED:
      return Connection::BuiltIn;
    case DISPLAYCONFIG_OUTPUT_TECHNOLOGY_DISPLAYPORT_EXTERNAL:
      return Connection::DisplayPort;
    default:
      return Connection::Unknown;
    }
  }

  [[nodiscard]] std::string Utf8(
    const wchar_t* const wide
  )
  {
    std::string utf8(128 * 3, '\0');
    const int length =
      ::WideCharToMultiByte(CP_UTF8, 0, wide, -1, utf8.data(), static_cast<int>(utf8.size()), nullptr, nullptr);
    utf8.resize(length > 0 ? static_cast<std::size_t>(length) - 1 : 0);
    return utf8;
  }

  /**
   * The EDID that Windows keeps for the monitor at `devicePath`, \\\\?\\DISPLAY#<model>#<instance>#{...}.
   */
  [[nodiscard]] std::vector<std::uint8_t> StoredEdid(
    const std::wstring& devicePath
  )
  {
    const std::size_t model = devicePath.find(L'#');
    const std::size_t instance = model == std::wstring::npos ? model : devicePath.find(L'#', model + 1);
    const std::size_t end = instance == std::wstring::npos ? instance : devicePath.find(L'#', instance + 1);
    if (end == std::wstring::npos) {
      return {};
    }
    const std::wstring key = LR"(SYSTEM\CurrentControlSet\Enum\DISPLAY\)" +
      devicePath.substr(model + 1, instance - model - 1) + L"\\" + devicePath.substr(instance + 1, end - instance - 1) +
      LR"(\Device Parameters)";
    std::vector<std::uint8_t> bytes(1024);
    auto size = static_cast<DWORD>(bytes.size());
    const LSTATUS read =
      ::RegGetValueW(HKEY_LOCAL_MACHINE, key.c_str(), L"EDID", RRF_RT_REG_BINARY, nullptr, bytes.data(), &size);
    bytes.resize(read == ERROR_SUCCESS ? size : 0);
    return bytes;
  }

  [[nodiscard]] std::vector<DISPLAYCONFIG_PATH_INFO> ActivePaths()
  {
    std::vector<DISPLAYCONFIG_PATH_INFO> paths;
    std::vector<DISPLAYCONFIG_MODE_INFO> modes;
    LONG result = ERROR_INSUFFICIENT_BUFFER;
    for (int attempt = 0; attempt < 3 && result == ERROR_INSUFFICIENT_BUFFER; ++attempt) { // one may come meanwhile
      UINT32 pathCount = 0;
      UINT32 modeCount = 0;
      if (::GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &pathCount, &modeCount) != ERROR_SUCCESS) {
        return {};
      }
      paths.resize(pathCount);
      modes.resize(modeCount);
      result = ::QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &pathCount, paths.data(), &modeCount, modes.data(), nullptr);
      paths.resize(result == ERROR_SUCCESS ? pathCount : 0);
    }
    return paths;
  }
} // namespace

namespace platform::window::sdl
{
  void AddToDisplayRecord(
    const SDL_Rect& bounds,
    scfa::view::DisplayRecord& display
  )
  {
    const POINT middle{bounds.x + bounds.w / 2, bounds.y + bounds.h / 2};
    MONITORINFOEXW monitor{};
    monitor.cbSize = sizeof(monitor);
    if (::GetMonitorInfoW(::MonitorFromPoint(middle, MONITOR_DEFAULTTONEAREST), &monitor) == FALSE) {
      return;
    }
    std::optional<scfa::view::DisplayRecord> found; // two of them where both show the same picture
    for (const DISPLAYCONFIG_PATH_INFO& path : ActivePaths()) {
      DISPLAYCONFIG_SOURCE_DEVICE_NAME source{};
      source.header = {
        DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME, sizeof(source), path.sourceInfo.adapterId, path.sourceInfo.id
      };
      if (
        ::DisplayConfigGetDeviceInfo(&source.header) != ERROR_SUCCESS ||
        std::wstring_view(source.viewGdiDeviceName) != monitor.szDevice
      ) {
        continue;
      }
      DISPLAYCONFIG_TARGET_DEVICE_NAME target{};
      target.header = {
        DISPLAYCONFIG_DEVICE_INFO_GET_TARGET_NAME, sizeof(target), path.targetInfo.adapterId, path.targetInfo.id
      };
      if (::DisplayConfigGetDeviceInfo(&target.header) != ERROR_SUCCESS) {
        continue;
      }
      scfa::view::DisplayRecord one = display;
      one.connection = ConnectionOf(target.outputTechnology);
      if (const auto edid = ReadEdid(StoredEdid(target.monitorDevicePath))) {
        one.millimetres = edid->millimetres;
      }
      if (std::string name = Utf8(target.monitorFriendlyDeviceName); !name.empty()) {
        one.name = std::move(name); // SDL has the first one's
      }
      found = found ? FartherOf(*found, one) : one;
    }
    if (found) {
      display = *std::move(found);
    }
  }
} // namespace platform::window::sdl
