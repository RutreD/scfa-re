// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// What scfa-re-setup's tests share: temporary folders, environment variables, files, packages (zip and .tar.gz), a
// release key of their own, and the hooks set so nothing reaches the real FAF or GitHub.

#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <expected>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <random>
#include <string>
#include <vector>

#include "Setup.h"
#include "mbedtls/md5.h"
#include "online/Zip.h"
#include "platform/PlatformDefines.h"
#include "update/FafGameFiles.h"
#include "update/ReleaseSigning.h"
#include "update/Utf8Path.h"
#include "zlib.h"

#if SCFA_PLATFORM_WINDOWS
#include <winsock2.h> // before Windows.h, whose old winsock.h would clash with TestServer.h's sockets
#include <Windows.h>
#endif

namespace scfa::setup::test
{
  /**
   * A folder of its own, removed with everything in it at the end.
   */
  class TempDir
  {
  public:
    TempDir()
    {
      static std::atomic<unsigned> counter{0};
      std::random_device random;
      mPath = std::filesystem::temp_directory_path() / "scfa-setup-tests" /
        (std::to_string(random()) + "-" + std::to_string(counter++));
      std::filesystem::create_directories(mPath);
    }
    ~TempDir()
    {
      std::error_code ignored;
      std::filesystem::remove_all(mPath, ignored);
    }
    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;

    [[nodiscard]] const std::filesystem::path& Path() const noexcept
    {
      return mPath;
    }
    [[nodiscard]] std::filesystem::path operator/(
      const std::string& name
    ) const
    {
      return mPath / moho::PathFromUtf8(name);
    }

  private:
    std::filesystem::path mPath;
  };

  inline void SetEnv(
    const char* const name,
    const std::string& value
  )
  {
#if SCFA_PLATFORM_WINDOWS
    ::_putenv_s(name, value.c_str());
    ::_wputenv_s(moho::PathFromUtf8(name).c_str(), moho::PathFromUtf8(value).c_str());
    ::SetEnvironmentVariableA(name, value.c_str());
#else
    ::setenv(name, value.c_str(), 1);
#endif
  }

  inline std::string Read(
    const std::filesystem::path& path
  )
  {
    std::ifstream in(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
  }

  inline void Write(
    const std::filesystem::path& path,
    const std::string& text
  )
  {
    std::filesystem::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out << text;
  }

  inline bool Exists(
    const std::filesystem::path& path
  )
  {
    std::error_code error;
    return std::filesystem::exists(path, error);
  }

  /**
   * Every regular file below `root` with its text, by its path with forward slashes.
   */
  inline std::map<std::string, std::string> ReadAll(
    const std::filesystem::path& root
  )
  {
    std::map<std::string, std::string> out;
    std::error_code error;
    for (const auto& entry : std::filesystem::recursive_directory_iterator(root, error)) {
      if (entry.is_regular_file()) {
        std::string relative = moho::PathToUtf8(entry.path().lexically_relative(root));
        std::ranges::replace(relative, '\\', '/');
        out[relative] = Read(entry.path());
      }
    }
    return out;
  }

  inline std::string Md5Of(
    const std::string& text
  )
  {
    unsigned char digest[16];
    mbedtls_md5(reinterpret_cast<const unsigned char*>(text.data()), text.size(), digest);
    static constexpr char kDigits[] = "0123456789abcdef";
    std::string hex;
    for (const unsigned char byte : digest) {
      hex += kDigits[byte >> 4];
      hex += kDigits[byte & 15];
    }
    return hex;
  }

  struct Entry
  {
    std::string name;
    std::string body;
    bool exec = false;
    bool dir = false;
    bool link = false;
  };

  inline void MakeZip(
    const std::filesystem::path& path,
    const std::vector<Entry>& entries
  )
  {
    std::vector<scfa::online::ZipEntry> files;
    for (const Entry& e : entries) {
      files.push_back({e.name, e.body});
    }
    const auto zip = scfa::online::WriteZip(files);
    ASSERT_TRUE(zip.has_value()) << zip.error();
    Write(path, *zip);
  }

  /**
   * A .tar.gz as tar and gzip write it: 512-byte ustar headers, the bodies padded, two blocks of zeros at the end.
   */
  inline void MakeTarGz(
    const std::filesystem::path& path,
    const std::vector<Entry>& entries
  )
  {
    std::string tar;
    for (const Entry& e : entries) {
      char header[512] = {};
      std::snprintf(header, 100, "%s", e.name.c_str());
      std::snprintf(header + 100, 8, "%07o", e.dir ? 0755 : e.exec ? 0755 : 0644);
      std::snprintf(header + 108, 8, "%07o", 0);
      std::snprintf(header + 116, 8, "%07o", 0);
      const std::size_t size = e.dir || e.link ? 0 : e.body.size();
      std::snprintf(header + 124, 12, "%011zo", size);
      std::snprintf(header + 136, 12, "%011o", 0);
      header[156] = e.dir ? '5' : e.link ? '2' : '0';
      if (e.link) {
        std::snprintf(header + 157, 100, "%s", "/etc/passwd");
      }
      std::memcpy(
        header + 257,
        "ustar\0"
        "00",
        8
      );
      std::memset(header + 148, ' ', 8);
      unsigned sum = 0;
      for (const char c : header) {
        sum += static_cast<unsigned char>(c);
      }
      std::snprintf(header + 148, 8, "%06o", sum);
      tar.append(header, sizeof header);
      if (size > 0) {
        tar += e.body;
        tar.append((512 - size % 512) % 512, '\0');
      }
    }
    tar.append(1024, '\0');
    z_stream z{};
    ASSERT_EQ(deflateInit2(&z, Z_BEST_SPEED, Z_DEFLATED, 31, 8, Z_DEFAULT_STRATEGY), Z_OK);
    std::string gz(deflateBound(&z, static_cast<uLong>(tar.size())) + 64, '\0');
    z.next_in = reinterpret_cast<Bytef*>(tar.data());
    z.avail_in = static_cast<uInt>(tar.size());
    z.next_out = reinterpret_cast<Bytef*>(gz.data());
    z.avail_out = static_cast<uInt>(gz.size());
    ASSERT_EQ(deflate(&z, Z_FINISH), Z_STREAM_END);
    gz.resize(z.total_out);
    deflateEnd(&z);
    Write(path, gz);
  }

  /**
   * A release key of the tests' own.
   */
  inline moho::Ed25519Key TestSeed()
  {
    moho::Ed25519Key seed{};
    for (std::size_t i = 0; i < seed.size(); ++i) {
      seed[i] = static_cast<std::uint8_t>(i * 7 + 3);
    }
    return seed;
  }

  /**
   * release.json for the files given (name -> SHA-256), signed with `seed`; its path.
   */
  inline std::filesystem::path WriteSignedManifest(
    const std::filesystem::path& dir,
    const std::string& tag,
    const moho::Ed25519Key& seed,
    const std::map<std::string, std::string>& files
  )
  {
    std::string json = R"({"schema": 1, "tag": ")" + tag + R"(", "files": {)";
    bool first = true;
    for (const auto& [name, sum] : files) {
      json += (first ? "" : ", ") + std::string("\"") + name + R"(": {"sha256": ")" + sum + "\"}";
      first = false;
    }
    json += "}}";
    const std::filesystem::path path = dir / "release.json";
    Write(path, json);
    Write(dir / "release.json.sig", moho::SignEd25519(seed, json));
    return path;
  }

  /**
   * SHA256SUMS.txt next to the files named, for their bytes.
   */
  inline void WriteSums(
    const std::filesystem::path& dir,
    const std::vector<std::string>& files
  )
  {
    std::string text;
    for (const std::string& f : files) {
      text += scfa::update::FileSha256(dir / f) + "  " + f + "\n";
    }
    Write(dir / "SHA256SUMS.txt", text);
  }

  /**
   * Every test starts with hooks that keep it off the real FAF and GitHub, waits that pass at once, no shortcuts.
   */
  class SetupTest : public ::testing::Test
  {
  protected:
    void SetUp() override
    {
      Hooks& hooks = CurrentHooks();
      hooks = Hooks{};
      hooks.githubApi = "http://127.0.0.1:1";
      hooks.githubDownloads = "http://127.0.0.1:1";
      hooks.releaseKey = moho::Ed25519PublicKey(TestSeed());
      hooks.download.firstWait = std::chrono::milliseconds(1);
      hooks.download.longestWait = std::chrono::milliseconds(2);
      hooks.download.idleTimeoutMs = 5000;
      hooks.openPage = [](const std::string&) {};
      hooks.makeShortcuts = [](const System&, const ShortcutWanted&) {
        return std::expected<std::vector<std::string>, std::string>(std::vector<std::string>{});
      };
      hooks.afterInstall = [](const System&, bool) {};
      hooks.fafClientPrefs = [this] {
        return mData / "client.prefs";
      };
      hooks.fafClientRunning = [] {
        return false;
      };
      SetEnv("SCFA_ONLINE_OAUTH", "http://127.0.0.1:1");
      SetEnv("SCFA_ONLINE_API", "http://127.0.0.1:1");
      // The game's data folder, where the sign-in is handed over, inside the test.
      SetEnv("LOCALAPPDATA", moho::PathToUtf8(mData.Path()));
      SetEnv("XDG_DATA_HOME", moho::PathToUtf8(mData.Path()));
    }

    /**
     * A system that installs into a folder of the test's own.
     */
    [[nodiscard]] System FakeSystem(
      const std::string& suffix,
      const std::string& exe
    ) const
    {
      System s;
      s.arch = "x64";
      s.fafData = mFaf.Path();
      s.installDir = mInstall / "bin_x64";
      s.exeName = exe;
      s.assetSuffix = suffix;
      return s;
    }

    TempDir mData;
    TempDir mFaf;
    TempDir mInstall;
  };
} // namespace scfa::setup::test
