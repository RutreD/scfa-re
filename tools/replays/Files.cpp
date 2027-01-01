// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "Files.h"

#include "platform/Process.h"
#include "scfa/core/algorithms/SHA256.h"

#include "zlib.h"

#include <algorithm>
#include <cstdlib>
#include <format>
#include <fstream>
#include <iterator>
#include <random>
#include <system_error>

namespace scfa::replays
{
  namespace
  {
    std::string Hexadecimal(
      const SHA256& digest
    )
    {
      std::string text;
      for (const std::uint8_t byte : digest.Snapshot()) {
        text += std::format("{:02x}", byte);
      }
      return text;
    }

    void Write(
      const fs::path& path,
      std::string_view bytes,
      std::ios::openmode mode
    )
    {
      if (path.has_parent_path()) {
        fs::create_directories(path.parent_path());
      }
      std::ofstream out(path, std::ios::binary | mode);
      out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
      out.close();
      if (!out) {
        throw Failure(TextOf(path) + " can't be written");
      }
    }
  } // namespace

  fs::path PathOf(
    std::string_view text
  )
  {
    return {std::u8string(text.begin(), text.end())};
  }

  std::string TextOf(
    const fs::path& path
  )
  {
    const std::u8string text = path.generic_u8string();
    return {text.begin(), text.end()};
  }

  std::optional<std::string> LoadIfThere(
    const fs::path& path
  )
  {
    std::ifstream in(path, std::ios::binary);
    if (!in.is_open()) {
      return std::nullopt;
    }
    std::string bytes{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    return in.bad() ? std::nullopt : std::optional(std::move(bytes));
  }

  std::string Load(
    const fs::path& path
  )
  {
    std::optional<std::string> bytes = LoadIfThere(path);
    if (!bytes) {
      throw Failure(TextOf(path) + " can't be read");
    }
    return std::move(*bytes);
  }

  void Save(
    const fs::path& path,
    std::string_view bytes
  )
  {
    Write(path, bytes, std::ios::trunc);
  }

  void Append(
    const fs::path& path,
    std::string_view bytes
  )
  {
    Write(path, bytes, std::ios::app);
  }

  void SaveSecret(
    const fs::path& path,
    std::string_view bytes
  )
  {
    fs::path part = path;
    part += ".part";
    Save(part, ""); // nothing is in it until nobody else can open it
    fs::permissions(part, fs::perms::owner_read | fs::perms::owner_write);
    Save(part, bytes);
    Replace(part, path);
  }

  fs::path InCheckout(
    std::string_view path
  )
  {
    if (const auto program = platform::process::CurrentProgram()) {
      const fs::path own = PathOf(*program);
      for (fs::path folder = own.parent_path(); folder != folder.parent_path(); folder = folder.parent_path()) {
        if (fs::is_directory(folder / "tools" / "parity-data")) {
          return folder / PathOf(path);
        }
      }
    }
    throw Failure(std::format("this program lies in no checkout, so say where {} is", path));
  }

  JsonNode LoadJson(
    const fs::path& path
  )
  {
    auto json = online::ParseJson(Load(path));
    if (!json) {
      throw Failure(TextOf(path) + ": " + json.error());
    }
    return std::move(*json);
  }

  std::vector<JsonNode> LoadJsonLines(
    const fs::path& path
  )
  {
    std::vector<JsonNode> values;
    const std::string text = Load(path);
    for (const std::string_view line : Lines(text)) {
      if (Strip(line).empty()) {
        continue;
      }
      auto json = online::ParseJson(std::string(line));
      if (!json) {
        throw Failure(std::format("{}: {}: {}", TextOf(path), Left(std::string(line), 60), json.error()));
      }
      values.push_back(std::move(*json));
    }
    return values;
  }

  std::string Gunzip(
    std::string_view packed
  )
  {
    z_stream stream{};
    if (inflateInit2(&stream, 15 + 16) != Z_OK) {
      throw Failure("no memory to unpack");
    }
    std::string bytes;
    std::string block(1 << 18, '\0');
    stream.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(packed.data())); // zlib reads bytes and changes none
    stream.avail_in = static_cast<uInt>(packed.size());
    int status = Z_OK;
    while (status == Z_OK || (status == Z_STREAM_END && stream.avail_in != 0)) {
      if (status == Z_STREAM_END) {
        (void)inflateReset(&stream); // a file may have several parts
      }
      stream.next_out = reinterpret_cast<Bytef*>(block.data());
      stream.avail_out = static_cast<uInt>(block.size());
      status = inflate(&stream, Z_NO_FLUSH);
      bytes.append(block, 0, block.size() - stream.avail_out);
    }
    (void)inflateEnd(&stream);
    if (status != Z_STREAM_END) {
      throw Failure("the packed file is damaged");
    }
    return bytes;
  }

  std::string Gzip(
    std::string_view bytes
  )
  {
    z_stream stream{};
    if (deflateInit2(&stream, 9, Z_DEFLATED, 15 + 16, 8, Z_DEFAULT_STRATEGY) != Z_OK) {
      throw Failure("no memory to pack");
    }
    std::string packed(deflateBound(&stream, static_cast<uLong>(bytes.size())) + 32, '\0');
    stream.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(bytes.data()));
    stream.avail_in = static_cast<uInt>(bytes.size());
    stream.next_out = reinterpret_cast<Bytef*>(packed.data());
    stream.avail_out = static_cast<uInt>(packed.size());
    const int status = deflate(&stream, Z_FINISH);
    packed.resize(stream.total_out);
    (void)deflateEnd(&stream);
    if (status != Z_STREAM_END) {
      throw Failure("the file can't be packed");
    }
    return packed;
  }

  std::string DigestOf(
    std::string_view bytes
  )
  {
    SHA256 digest;
    digest.Update(bytes.data(), bytes.size());
    return Hexadecimal(digest);
  }

  std::string FileDigest(
    const fs::path& path
  )
  {
    std::ifstream in(path, std::ios::binary);
    SHA256 digest;
    std::string block(1 << 20, '\0');
    while (in) {
      in.read(block.data(), static_cast<std::streamsize>(block.size()));
      digest.Update(block.data(), static_cast<std::size_t>(in.gcount()));
    }
    if (!in.eof()) {
      throw Failure(TextOf(path) + " can't be read");
    }
    return Hexadecimal(digest);
  }

  std::vector<fs::path> FilesNamed(
    const fs::path& folder,
    std::string_view name
  )
  {
    std::vector<fs::path> files;
    std::error_code none;
    for (auto entry = fs::recursive_directory_iterator(folder, none); entry != fs::recursive_directory_iterator();
         ++entry) {
      const std::string own = TextOf(entry->path().filename());
      if (entry->is_directory()) {
        if (own.starts_with('.')) {
          entry.disable_recursion_pending();
        }
      } else if (own == name) {
        files.push_back(entry->path());
      }
    }
    std::ranges::sort(files);
    return files;
  }

  Words NamesIn(
    const fs::path& folder
  )
  {
    Words names;
    std::error_code none;
    for (const fs::directory_entry& entry : fs::directory_iterator(folder, none)) {
      names.push_back(TextOf(entry.path().filename()));
    }
    std::ranges::sort(names);
    return names;
  }

  std::optional<fs::path> FindIn(
    const fs::path& folder,
    std::string_view name
  )
  {
    for (const std::string& own : NamesIn(folder)) {
      if (Lower(own) == Lower(name)) {
        return folder / PathOf(own);
      }
    }
    return std::nullopt;
  }

  void RemoveTree(
    const fs::path& path
  )
  {
    std::error_code ignored;
    fs::remove_all(path, ignored);
  }

  void Replace(
    const fs::path& from,
    const fs::path& to
  )
  {
    if (fs::is_directory(to)) {
      RemoveTree(to);
    }
    if (to.has_parent_path()) {
      fs::create_directories(to.parent_path());
    }
    fs::rename(from, to);
  }

  void EachFile(
    const fs::path& from,
    const fs::path& to,
    const std::function<void(const fs::path& from, const fs::path& to)>& file
  )
  {
    fs::create_directories(to);
    for (const fs::directory_entry& entry : fs::recursive_directory_iterator(from)) {
      const fs::path copy = to / entry.path().lexically_relative(from);
      if (entry.is_directory()) {
        fs::create_directories(copy);
      } else {
        file(entry.path(), copy);
      }
    }
  }

  void LinkTree(
    const fs::path& from,
    const fs::path& to
  )
  {
    EachFile(from, to, [](const fs::path& file, const fs::path& copy) {
      fs::create_hard_link(file, copy);
    });
  }

  void CopyTree(
    const fs::path& from,
    const fs::path& to
  )
  {
    EachFile(from, to, [](const fs::path& file, const fs::path& copy) {
      fs::copy_file(file, copy, fs::copy_options::overwrite_existing);
      fs::last_write_time(copy, fs::last_write_time(file));
    });
  }

  TemporaryFolder::TemporaryFolder(
    std::string_view name
  )
  {
    std::random_device chance;
    do {
      path_ = fs::temp_directory_path() / PathOf(std::format("{}-{:08x}", name, chance()));
    } while (!fs::create_directories(path_));
    fs::permissions(path_, fs::perms::owner_all); // on Windows each user has such a folder of his own
  }

  TemporaryFolder::~TemporaryFolder()
  {
    RemoveTree(path_);
  }

  void TellGitHub(
    const char* variable,
    std::string_view text
  )
  {
    const char* const path = std::getenv(variable);
    if (path != nullptr && *path != '\0') {
      Append(PathOf(path), text);
    }
  }
} // namespace scfa::replays
