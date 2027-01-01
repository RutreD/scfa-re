// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation (issue #542): this computer's details for the lobby's unique_id on Linux and
// macOS (FafUid.h), read from the files and commands FAF's faf-uid reads on each, with its trimming: a file or
// command's text without the white space at its end; a value it can't read is "invalid". The two systems read
// different sources, so each has its own part below.

#include "online/FafUid.h"

#include <cctype>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <regex>
#include <string>

#include "online/Json.h"
#include "platform/PlatformDefines.h"

namespace scfa::online
{
  namespace
  {
    const std::string kInvalid = "invalid";

    void TrimEnd(
      std::string& text
    )
    {
      while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back())) != 0) {
        text.pop_back();
      }
    }

    /**
     * What `command` prints through the shell, trimmed; "invalid" when it can't start.
     */
    std::string Run(
      const char* const command
    )
    {
      FILE* const pipe = ::popen(command, "r");
      if (pipe == nullptr) {
        return kInvalid;
      }
      std::string out;
      char buffer[128];
      while (std::fgets(buffer, sizeof(buffer), pipe) != nullptr) {
        out += buffer;
      }
      (void)::pclose(pipe);
      TrimEnd(out);
      return out;
    }

    /**
     * The first group of `pattern` in `text`, else "invalid".
     */
    std::string Match(
      const std::string& text,
      const char* const pattern
    )
    {
      std::smatch found;
      if (std::regex_search(text, found, std::regex(pattern))) {
        return found[1];
      }
      return kInvalid;
    }

#if SCFA_PLATFORM_LINUX // /sys, /proc and the Linux tools faf-uid's Linux build reads
    std::string ReadFile(
      const char* const path
    )
    {
      std::ifstream in(path, std::ios::binary);
      if (!in.good()) {
        return kInvalid;
      }
      std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
      TrimEnd(text);
      return text;
    }

    /**
     * A DMI file, else the same name under /sys/class/virtual (faf-uid's fallback).
     */
    std::string Dmi(
      const std::string& name
    )
    {
      std::string value = ReadFile(("/sys/class/dmi/id/" + name).c_str());
      if (value == kInvalid) {
        value = ReadFile(("/sys/class/virtual/dmi/id/" + name).c_str());
      }
      return value;
    }

    /**
     * jsoncpp's asString for what lsblk prints: a string as it is, null "", a number or bool as text.
     */
    std::string AsString(
      const JsonNode* const node
    )
    {
      if (node == nullptr) {
        return {};
      }
      switch (node->kind) {
      case JsonNode::Kind::String:
      case JsonNode::Kind::Number:
        return node->text;
      case JsonNode::Kind::Bool:
        return node->boolean ? "true" : "false";
      default:
        return {};
      }
    }

    bool IsRootDevice(
      const JsonNode& device
    )
    {
      const JsonNode* const mount = device.Get("mountpoint");
      if (mount != nullptr && mount->kind != JsonNode::Kind::Null) {
        return AsString(mount) == "/";
      }
      const JsonNode* const children = device.Get("children");
      if (children != nullptr && children->kind != JsonNode::Kind::Null) {
        bool root = false;
        for (const JsonNode& child : children->items) {
          root = IsRootDevice(child) || root;
        }
        return root;
      }
      return false;
    }

    /**
     * The serial number of the disk that holds "/", from lsblk.
     */
    std::string RootDiskSerial()
    {
      const auto parsed = ParseJson(Run("lsblk --json -o SERIAL,NAME,MOUNTPOINT"));
      if (!parsed) {
        return kInvalid;
      }
      if (const JsonNode* const devices = parsed->Get("blockdevices"); devices != nullptr) {
        for (const JsonNode& device : devices->items) {
          if (IsRootDevice(device)) {
            return AsString(device.Get("serial"));
          }
        }
      }
      return kInvalid;
    }
#endif
  } // namespace

  FafUidMachine FafUid_ReadMachine()
  {
    FafUidMachine m;
#if SCFA_PLATFORM_LINUX // /sys, /proc and the Linux tools faf-uid's Linux build reads
    m.uuid = ReadFile("/var/lib/dbus/machine-id");
    m.model = ReadFile("/sys/class/dmi/id/product_name");
    m.manufacturer = ReadFile("/sys/class/dmi/id/sys_vendor");
    m.displayWidth = Match(Run("xrandr"), "current (\\d+) x \\d+");
    m.displayHeight = Match(Run("xrandr"), "current \\d+ x (\\d+)");
    m.memorySerial0 = kInvalid;
    m.motherboardVendor = Dmi("board_vendor");
    m.motherboardName = Dmi("board_name");
    m.disksControllerId = Match(Run("lspci -n"), "..:..\\..\\s0106:\\s(....:....)\\s");
    m.disksVolumeSerial = RootDiskSerial();
    m.biosManufacturer = Dmi("bios_vendor");
    m.biosVersion = Dmi("bios_version");
    m.biosSmbiosVersion = m.biosVersion;
    m.biosSerial = kInvalid;
    m.biosDescription = kInvalid;
    m.biosDate = Dmi("bios_date");
    const std::string cpuinfo = ReadFile("/proc/cpuinfo");
    m.processorName = cpuinfo == kInvalid ? kInvalid : Match(cpuinfo, "model name\\s*: (.*)");
    m.processorId = kInvalid;
    m.osType = Run("uname -s");
    m.osVersion = Run("uname -r");
#else // macOS: ioreg, sysctl and system_profiler, as faf-uid's macOS build reads them; no output is "invalid" there
    const auto run = [](const char* const command) {
      std::string out = Run(command);
      return out.empty() ? kInvalid : out;
    };
    m.uuid = run("ioreg -rd1 -c IOPlatformExpertDevice | awk '/IOPlatformUUID/ { gsub(/\"/, \"\", $3); print $3 }'");
    m.model = run("sysctl -n hw.model");
    m.manufacturer = "Apple Inc.";
    const std::string displays = run("system_profiler SPDisplaysDataType");
    m.displayWidth = Match(displays, "Resolution:\\s+(\\d+)\\s+x\\s+\\d+");
    m.displayHeight = Match(displays, "Resolution:\\s+\\d+\\s+x\\s+(\\d+)");
    m.memorySerial0 = kInvalid;
    m.motherboardVendor = "Apple Inc.";
    m.motherboardName = run("sysctl -n hw.model");
    m.disksControllerId = kInvalid;
    m.disksVolumeSerial = run("ioreg -rd1 -c IOMedia | awk '/\"UUID\" =/ { gsub(/\"/, \"\", $3); print $3; exit }'");
    m.biosManufacturer = "Apple Inc.";
    m.biosVersion = run("system_profiler SPHardwareDataType | awk -F': ' '/System Firmware Version/ {print $2; exit}'");
    m.biosSmbiosVersion = m.biosVersion;
    m.biosSerial =
      run("ioreg -rd1 -c IOPlatformExpertDevice | awk '/IOPlatformSerialNumber/ { gsub(/\"/, \"\", $3); print $3 }'");
    m.biosDescription = kInvalid;
    m.biosDate = kInvalid;
    m.processorName = run("sysctl -n machdep.cpu.brand_string");
    m.processorId = kInvalid;
    m.osType = run("uname -s");
    m.osVersion = run("sw_vers -productVersion");
#endif
    return m;
  }
} // namespace scfa::online
