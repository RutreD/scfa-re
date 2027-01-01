// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// scfa-re-setup: unpacking a package, putting its files in place with their undo, and taking them out again
// (Setup.h).

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <set>
#include <system_error>

#include "Setup.h"
#include "online/Json.h"
#include "online/Zip.h"
#include "update/FafGameFiles.h"
#include "update/Utf8Path.h"
#include "zlib.h"

namespace scfa::setup
{
  namespace
  {
    using scfa::online::JsonNode;

    /**
     * The release's own release.json, kept with its signature next to the exe (tools/release/check/Manifest.h).
     */
    constexpr char kReleaseManifestName[] = "release.json";

    /**
     * The names of FAF's faf-uid program an older setup put next to the engine and recorded in extras.
     */
    constexpr const char* kRetiredUid[] = {"faf-uid.exe", "faf-uid"};

    bool Contains(
      const std::vector<std::string>& list,
      const std::string& item
    )
    {
      return std::ranges::find(list, item) != list.end();
    }

    std::filesystem::path Native(
      const std::string& relative
    )
    {
      return moho::PathFromUtf8(relative);
    }

    /**
     * Renames an install's state from the installer's old name to the current one.
     */
    void AdoptLegacyState(
      const std::filesystem::path& dir
    )
    {
      std::error_code error;
      if (std::filesystem::exists(dir / kRecordName, error)) {
        return;
      }
      std::filesystem::rename(dir / kLegacyRecordName, dir / kRecordName, error);
      if (error) {
        return;
      }
      if (std::filesystem::exists(dir / kLegacyOriginalsName, error)) {
        std::filesystem::rename(dir / kLegacyOriginalsName, dir / kOriginalsName, error);
      }
    }

    std::vector<std::string> StringList(
      const JsonNode& record,
      const char* const key
    )
    {
      std::vector<std::string> out;
      if (const JsonNode* const list = record.Get(key); list != nullptr && list->kind == JsonNode::Kind::Array) {
        for (const JsonNode& item : list->items) {
          out.push_back(item.text);
        }
      }
      return out;
    }

    JsonNode JsonList(
      const std::vector<std::string>& items
    )
    {
      std::vector<JsonNode> nodes;
      for (const std::string& item : items) {
        nodes.push_back(scfa::online::JsonString(item));
      }
      return scfa::online::JsonArray(std::move(nodes));
    }

    std::expected<void, std::string> WriteBytes(
      const std::filesystem::path& target,
      const std::string_view bytes,
      const bool executable
    )
    {
      std::error_code error;
      std::filesystem::create_directories(target.parent_path(), error);
      {
        std::ofstream out(target, std::ios::binary | std::ios::trunc);
        out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        out.close(); // a full disk may refuse just the last bytes, which leave the buffer only here
        if (!out) {
          return std::unexpected("unwritable: " + moho::PathToUtf8(target));
        }
      }
      using std::filesystem::perms;
      const perms mode = executable
        ? perms::owner_all | perms::group_read | perms::group_exec | perms::others_read | perms::others_exec
        : perms::owner_read | perms::owner_write | perms::group_read | perms::others_read;
      std::filesystem::permissions(target, mode, std::filesystem::perm_options::replace, error); // the umask may have
                                                                                                 // taken bits off
      return {};
    }

    /**
     * The folders the files lived in go, deepest first, while they are empty.
     */
    void RemoveEmptyDirs(
      const std::filesystem::path& root,
      const std::vector<std::string>& files
    )
    {
      std::set<std::string> dirs;
      for (const std::string& file : files) {
        for (std::size_t slash = file.rfind('/'); slash != std::string::npos && slash > 0;
             slash = file.rfind('/', slash - 1)) {
          dirs.insert(file.substr(0, slash));
        }
      }
      std::vector<std::string> list(dirs.begin(), dirs.end());
      std::ranges::sort(list, [](const std::string& a, const std::string& b) {
        return std::ranges::count(a, '/') > std::ranges::count(b, '/');
      });
      std::error_code error;
      for (const std::string& dir : list) {
        std::filesystem::remove(root / Native(dir), error); // fails, harmlessly, when not empty
      }
    }

    /**
     * Whether the player still has one of these shortcuts in `folder`: where setup put it, moved there with the folder
     * (a desktop that OneDrive took over), or as a link of the player's own to another one.
     */
    bool KeptIn(
      const std::vector<std::string>& shortcuts,
      const std::filesystem::path& folder
    )
    {
      return std::ranges::any_of(shortcuts, [&](const std::string& shortcut) {
        const std::filesystem::path made = moho::PathFromUtf8(shortcut);
        const std::filesystem::path here = folder / made.filename();
        std::error_code error;
        return std::filesystem::exists(here, error) &&
          (!std::filesystem::exists(made, error) || std::filesystem::equivalent(here, made, error));
      });
    }

    /**
     * A .tar.gz read as it is inflated: exactly `size` bytes at a time.
     */
    class GzipReader
    {
    public:
      explicit GzipReader(
        const std::filesystem::path& file
      )
        : mIn(file, std::ios::binary)
      {
        mOk = static_cast<bool>(mIn) && inflateInit2(&mZ, 16 + MAX_WBITS) == Z_OK;
      }
      ~GzipReader()
      {
        inflateEnd(&mZ);
      }
      GzipReader(const GzipReader&) = delete;
      GzipReader& operator=(const GzipReader&) = delete;

      [[nodiscard]] bool Ok() const noexcept
      {
        return mOk;
      }

      /**
       * `size` bytes into `out`; false when the stream ends or is damaged first.
       */
      bool Read(
        char* out,
        std::size_t size
      )
      {
        while (size > 0 && mOk) {
          if (mZ.avail_in == 0 && !mEnded) {
            mIn.read(mInput, sizeof mInput);
            mZ.next_in = reinterpret_cast<Bytef*>(mInput);
            mZ.avail_in = static_cast<uInt>(mIn.gcount());
            if (mZ.avail_in == 0) {
              mOk = false;
              return false;
            }
          }
          mZ.next_out = reinterpret_cast<Bytef*>(out);
          mZ.avail_out = static_cast<uInt>(std::min<std::size_t>(size, 1u << 20));
          const uInt asked = mZ.avail_out;
          const int result = inflate(&mZ, Z_NO_FLUSH);
          const std::size_t got = asked - mZ.avail_out;
          out += got;
          size -= got;
          if (result == Z_STREAM_END) {
            mEnded = true;
            if (size > 0) {
              mOk = false;
            }
          } else if (result != Z_OK && !(result == Z_BUF_ERROR && got > 0)) {
            mOk = false;
          }
        }
        return mOk || size == 0;
      }

    private:
      std::ifstream mIn;
      z_stream mZ{};
      char mInput[1 << 16];
      bool mOk = false;
      bool mEnded = false;
    };

    std::uint64_t Octal(
      const char* field,
      const std::size_t size
    )
    {
      std::uint64_t value = 0;
      for (std::size_t i = 0; i < size && field[i] != '\0' && field[i] != ' '; ++i) {
        if (field[i] < '0' || field[i] > '7') {
          return value;
        }
        value = value * 8 + static_cast<std::uint64_t>(field[i] - '0');
      }
      return value;
    }

    std::string Field(
      const char* field,
      const std::size_t size
    )
    {
      return std::string(field, strnlen(field, size));
    }
  } // namespace

  std::expected<InstallRecord, std::string> ReadRecord(
    const std::filesystem::path& dir
  )
  {
    AdoptLegacyState(dir);
    std::error_code error;
    if (!std::filesystem::is_regular_file(dir / kRecordName, error)) {
      return std::unexpected(std::string("no ") + kRecordName);
    }
    const auto json = scfa::online::ParseJson(ReadFile(dir / kRecordName));
    if (!json) {
      return std::unexpected(std::string(kRecordName) + ": " + json.error());
    }
    InstallRecord record;
    record.version = json->String("version");
    record.installed = json->String("installed");
    record.files = StringList(*json, "files");
    record.originals = StringList(*json, "originals");
    record.shortcuts = StringList(*json, "shortcuts");
    record.extras = StringList(*json, "extras");
    return record;
  }

  std::expected<void, std::string> WriteRecord(
    const std::filesystem::path& dir,
    const InstallRecord& record
  )
  {
    std::vector<std::pair<std::string, JsonNode>> members = {
      {"version", scfa::online::JsonString(record.version)},
      {"installed", scfa::online::JsonString(record.installed)},
      {"files", JsonList(record.files)},
    };
    if (!record.originals.empty()) {
      members.emplace_back("originals", JsonList(record.originals));
    }
    if (!record.shortcuts.empty()) {
      members.emplace_back("shortcuts", JsonList(record.shortcuts));
    }
    if (!record.extras.empty()) {
      members.emplace_back("extras", JsonList(record.extras));
    }
    return WriteBytes(
      dir / kRecordName, scfa::online::ToJson(scfa::online::JsonObject(std::move(members))) + "\n", false
    );
  }

  std::expected<std::string, std::string> CleanEntry(
    const std::string_view name
  )
  {
    std::string n(name);
    std::ranges::replace(n, '\\', '/');
    if (n.starts_with('/') || (n.size() >= 2 && n[1] == ':')) {
      return std::unexpected("entry \"" + std::string(name) + "\" has an absolute path");
    }
    std::vector<std::string> parts;
    std::size_t at = 0;
    while (at <= n.size()) {
      std::size_t end = n.find('/', at);
      if (end == std::string::npos) {
        end = n.size();
      }
      const std::string part = n.substr(at, end - at);
      if (part == "..") {
        return std::unexpected("entry \"" + std::string(name) + "\" leaves the folder");
      }
      if (!part.empty() && part != ".") {
        parts.push_back(part);
      }
      at = end + 1;
    }
    std::string clean;
    for (const std::string& part : parts) {
      clean += (clean.empty() ? "" : "/") + part;
    }
    return clean;
  }

  std::expected<std::vector<std::string>, std::string> ExtractZip(
    const std::filesystem::path& file,
    const std::filesystem::path& dest
  )
  {
    const auto entries = scfa::online::ReadZip(ReadFile(file));
    if (!entries) {
      return std::unexpected(entries.error());
    }
    std::vector<std::string> files;
    std::error_code error;
    for (const scfa::online::ZipEntry& entry : *entries) {
      const auto rel = CleanEntry(entry.name);
      if (!rel) {
        return std::unexpected(rel.error());
      }
      if (rel->empty()) {
        continue;
      }
      const std::filesystem::path target = dest / Native(*rel);
      if (entry.name.ends_with('/') || entry.name.ends_with('\\')) {
        std::filesystem::create_directories(target, error);
        continue;
      }
      if (const auto written = WriteBytes(target, entry.data, false); !written) {
        return std::unexpected(written.error());
      }
      files.push_back(*rel);
    }
    std::ranges::sort(files);
    return files;
  }

  std::expected<std::vector<std::string>, std::string> ExtractTarGz(
    const std::filesystem::path& file,
    const std::filesystem::path& dest
  )
  {
    GzipReader in(file);
    if (!in.Ok()) {
      return std::unexpected(moho::PathToUtf8(file) + " isn't a gzip file");
    }
    std::vector<std::string> files;
    std::string longName; // a GNU 'L' or a pax 'x' entry's name for the next entry
    std::error_code error;
    char header[512];
    for (;;) {
      if (!in.Read(header, sizeof header)) {
        return std::unexpected(std::string("the archive ends in the middle"));
      }
      if (std::all_of(header, header + sizeof header, [](const char c) {
        return c == '\0';
      })) {
        break; // the end: a block of zeros (a second one follows)
      }
      const std::uint64_t size = Octal(header + 124, 12);
      const char type = header[156];
      const std::uint64_t padded = (size + 511) / 512 * 512;
      if (size > (2ull << 30)) {
        return std::unexpected(std::string("an entry is larger than 2 GB"));
      }
      std::string body(static_cast<std::size_t>(padded), '\0');
      if (padded > 0 && !in.Read(body.data(), body.size())) {
        return std::unexpected(std::string("the archive ends in the middle"));
      }
      body.resize(static_cast<std::size_t>(size));
      if (type == 'L') {
        longName = Field(body.data(), body.size());
        continue;
      }
      if (type == 'x') {
        // "<length> path=<name>\n" records; only the name matters here.
        for (std::size_t at = 0; at < body.size();) {
          const std::size_t space = body.find(' ', at);
          const std::size_t length = space == std::string::npos ? 0 : std::strtoull(body.c_str() + at, nullptr, 10);
          if (length == 0 || at + length > body.size()) {
            break;
          }
          const std::string record = body.substr(space + 1, at + length - space - 2);
          if (record.starts_with("path=")) {
            longName = record.substr(5);
          }
          at += length;
        }
        continue;
      }
      if (type == 'g') {
        continue; // pax global header
      }
      std::string name = longName;
      longName.clear();
      if (name.empty()) {
        name = Field(header, 100);
        if (std::memcmp(header + 257, "ustar", 5) == 0) {
          if (const std::string prefix = Field(header + 345, 155); !prefix.empty()) {
            name = prefix + "/" + name;
          }
        }
      }
      const auto rel = CleanEntry(name);
      if (!rel) {
        return std::unexpected(rel.error());
      }
      if (rel->empty()) {
        continue;
      }
      const std::filesystem::path target = dest / Native(*rel);
      if (type == '5') {
        std::filesystem::create_directories(target, error);
      } else if (type == '0' || type == '\0' || type == '7') {
        const bool executable = (Octal(header + 100, 8) & 0111) != 0;
        if (const auto written = WriteBytes(target, body, executable); !written) {
          return std::unexpected(written.error());
        }
        files.push_back(*rel);
      } else {
        return std::unexpected("entry \"" + name + "\" is not a file or folder");
      }
    }
    std::ranges::sort(files);
    return files;
  }

  std::expected<std::vector<std::string>, std::string> SwapIn(
    const std::filesystem::path& dir,
    const std::filesystem::path& stage,
    const std::filesystem::path& backup,
    const std::vector<std::string>& files
  )
  {
    struct Moved
    {
      std::filesystem::path dst;
      bool replaced = false;
      std::filesystem::path saved{};
    };
    std::vector<Moved> done;
    std::error_code ignored;
    const auto undo = [&] {
      for (auto it = done.rbegin(); it != done.rend(); ++it) {
        std::filesystem::remove(it->dst, ignored);
        if (it->replaced) {
          std::filesystem::rename(it->saved, it->dst, ignored);
        }
      }
    };
    std::vector<std::string> replaced;
    for (const std::string& rel : files) {
      const std::filesystem::path native = Native(rel);
      const std::filesystem::path src = stage / native;
      Moved mv{dir / native};
      std::error_code error;
      if (std::filesystem::exists(std::filesystem::symlink_status(mv.dst, error))) {
        mv.saved = backup / native;
        std::filesystem::create_directories(mv.saved.parent_path(), error);
        if (error) {
          undo();
          return std::unexpected(error.message());
        }
        std::filesystem::rename(mv.dst, mv.saved, error);
        if (error) {
          undo();
          return std::unexpected("can't replace " + moho::PathToUtf8(mv.dst) + ": " + error.message());
        }
        mv.replaced = true;
      }
      std::filesystem::create_directories(mv.dst.parent_path(), error);
      if (!error) {
        std::filesystem::rename(src, mv.dst, error);
      }
      if (error) {
        if (mv.replaced) {
          std::filesystem::rename(mv.saved, mv.dst, ignored);
        }
        undo();
        return std::unexpected("can't put " + moho::PathToUtf8(mv.dst) + " in place: " + error.message());
      }
      done.push_back(mv);
      if (mv.replaced) {
        replaced.push_back(rel);
      }
    }
    return replaced;
  }

  std::vector<std::string> DropRetiredUid(
    const std::filesystem::path& installDir,
    const std::vector<std::string>& extras
  )
  {
    std::vector<std::string> kept;
    for (const std::string& file : extras) {
      if (std::ranges::any_of(kRetiredUid, [&](const char* name) {
        return file == name;
      })) {
        std::error_code error;
        if (std::filesystem::remove(installDir / Native(file), error)) {
          std::printf("  Removed %s: the engine signs in to FAF's lobby without it.\n", file.c_str());
        }
        continue;
      }
      kept.push_back(file);
    }
    return kept;
  }

  std::expected<void, std::string> Install(
    const System& s,
    const Options& o,
    const Package& p
  )
  {
    std::error_code error;
    std::filesystem::create_directories(s.installDir, error);
    if (error) {
      return std::unexpected(moho::PathToUtf8(s.installDir) + ": " + error.message());
    }
    const auto fetched = FetchPackage(p, s.installDir);
    if (!fetched) {
      return std::unexpected(fetched.error());
    }
    const auto& [file, temp] = *fetched;
    const std::filesystem::path stage = s.installDir / kStageName;
    const std::filesystem::path backup = s.installDir / kBackupName;
    std::filesystem::remove_all(stage, error);
    std::filesystem::remove_all(backup, error);
    struct Cleanup
    {
      std::filesystem::path stage, backup, download;
      ~Cleanup()
      {
        std::error_code ignored;
        std::filesystem::remove_all(stage, ignored);
        std::filesystem::remove_all(backup, ignored);
        if (!download.empty()) {
          std::filesystem::remove(download, ignored);
        }
      }
    } cleanup{stage, backup, temp ? file : std::filesystem::path()};

    std::printf("Unpacking...\n");
    auto files = p.name.ends_with(".zip") ? ExtractZip(file, stage) : ExtractTarGz(file, stage);
    if (!files) {
      return std::unexpected("can't unpack " + p.name + ": " + files.error());
    }
    if (!Contains(*files, s.exeName)) {
      return std::unexpected(p.name + " has no " + s.exeName);
    }

    // The game could have been started since the checks ran.
    if (const auto running = InstallRunning(s); running && *running) {
      return std::unexpected(std::string("a game is running; close it and run setup again"));
    }
    InstallRecord old = ReadRecord(s.installDir).value_or(InstallRecord{});
    const auto replaced = SwapIn(s.installDir, stage, backup, *files);
    if (!replaced) {
      return std::unexpected(replaced.error());
    }

    // The release's signed release.json goes next to the exe: the engine checks it, and that it lists the exe, before
    // another program may run its lobby (src/moho/app/OutsideLaunch.h). An install without one leaves none behind.
    if (!p.manifest.empty() && !p.manifestSig.empty()) {
      const std::pair<std::string, const std::string*> extra[] = {
        {kReleaseManifestName, &p.manifest},
        {std::string(kReleaseManifestName) + ".sig", &p.manifestSig},
      };
      for (const auto& [name, data] : extra) {
        if (const auto written = WriteBytes(s.installDir / name, *data, false); !written) {
          return written;
        }
        files->push_back(name);
      }
    }

    InstallRecord record;
    record.version = p.tag;
    record.installed = UtcNow();
    record.files = *files;
    record.originals = old.originals;
    record.shortcuts = old.shortcuts;
    record.extras = old.extras;
    // A replaced file setup didn't put there is someone else's: keep it for --uninstall.
    const std::filesystem::path originals = s.installDir / kOriginalsName;
    for (const std::string& rel : *replaced) {
      if (o.adopt) {
        break; // --adopt: what the package replaces is an earlier install of the engine
      }
      if (Contains(old.files, rel) || Contains(record.originals, rel)) {
        continue;
      }
      const std::filesystem::path dst = originals / Native(rel);
      std::filesystem::create_directories(dst.parent_path(), error);
      if (!error) {
        std::filesystem::rename(backup / Native(rel), dst, error);
        if (!error) {
          record.originals.push_back(rel);
        }
      }
    }
    std::ranges::sort(record.originals);
    // Files an earlier install put here that this package no longer has. The program FAF's client starts stays while
    // the client does: it starts FAF's game when the engine beside it is too old.
    for (const std::string& f : old.files) {
      if (!Contains(*files, f)) {
        if (f == kWrapName && ClientStartsEngine(s)) {
          record.files.push_back(f);
          continue;
        }
        std::filesystem::remove(s.installDir / Native(f), error);
      }
    }
    RemoveEmptyDirs(s.installDir, old.files);
    // An update (the game's updater passes --no-shortcut) still remakes the shortcuts an earlier install made, each
    // where the player kept it: what they start, or their name, may have changed (faf-launch became scfa-launch on
    // 2026-12-08). It adds none where there is none, whether the player removed it or no install made one there yet:
    // only a player who runs setup gets something new on the desktop. The ones the new set doesn't hold are removed.
    const ShortcutWanted wanted = [&](const std::filesystem::path& folder) {
      return !o.noShortcut || KeptIn(old.shortcuts, folder);
    };
    const Hooks& hooks = CurrentHooks();
    const auto links = hooks.makeShortcuts ? hooks.makeShortcuts(s, wanted) : CreateShortcuts(s, wanted);
    if (!links) {
      std::printf("  The shortcut could not be made: %s\n", links.error().c_str());
    } else {
      for (const std::string& l : old.shortcuts) {
        const std::filesystem::path before = moho::PathFromUtf8(l);
        // The same file under another name too: ~/Desktop may be a link to the desktop's folder.
        const bool remade = std::ranges::any_of(*links, [&](const std::string& link) {
          return std::filesystem::equivalent(moho::PathFromUtf8(link), before, error);
        });
        if (!remade) {
          std::filesystem::remove(before, error);
        }
      }
      record.shortcuts = *links;
      for (const std::string& l : *links) {
        std::printf("  Shortcut: %s\n", l.c_str());
      }
    }
    record.extras = DropRetiredUid(s.installDir, record.extras);
    if (const auto written = WriteRecord(s.installDir, record); !written) {
      return written;
    }
    std::printf("\n%s is installed in %s.\n", p.tag.c_str(), moho::PathToUtf8(s.installDir).c_str());
    if (CurrentHooks().afterInstall) {
      CurrentHooks().afterInstall(s, !record.shortcuts.empty());
    } else {
      AfterInstall(s, !record.shortcuts.empty());
    }
    return {};
  }

  std::expected<void, std::string> Uninstall(
    const System& s,
    const Options& o
  )
  {
    const auto record = ReadRecord(s.installDir);
    if (!record) {
      std::error_code error;
      if (!std::filesystem::exists(s.installDir / kRecordName, error)) {
        return std::unexpected(
          "setup has installed nothing in " + moho::PathToUtf8(s.installDir) + " (no " + kRecordName + " there)"
        );
      }
      return std::unexpected(record.error());
    }
    if (const auto running = InstallRunning(s); running && *running) {
      return std::unexpected(std::string("a game is running; close it first"));
    }
    if (
      !o.yes &&
      !Ask(
        "Remove " + record->version + " (" + std::to_string(record->files.size()) + " files) from " +
          moho::PathToUtf8(s.installDir) + ", and its shortcuts?",
        false
      )
    ) {
      return {};
    }
    // First, as the client could start no game at all once its program is gone.
    if (const auto client = UnlinkFafClient(s, !o.yes); !client) {
      return client;
    }
    std::error_code error;
    for (const std::string& f : record->files) {
      std::filesystem::remove(s.installDir / Native(f), error);
      if (error) {
        return std::unexpected(moho::PathToUtf8(s.installDir / Native(f)) + ": " + error.message());
      }
    }
    // Put back what was there before setup wrote over it.
    const std::filesystem::path originals = s.installDir / kOriginalsName;
    for (const std::string& f : record->originals) {
      const std::filesystem::path dst = s.installDir / Native(f);
      std::filesystem::create_directories(dst.parent_path(), error);
      if (error) {
        return std::unexpected(error.message());
      }
      if (std::filesystem::exists(originals / Native(f), error)) {
        std::filesystem::rename(originals / Native(f), dst, error);
        if (error) {
          return std::unexpected("can't put back " + moho::PathToUtf8(dst) + ": " + error.message());
        }
      }
    }
    if (!record->originals.empty()) {
      RemoveEmptyDirs(originals, record->originals);
      std::filesystem::remove(originals, error);
      std::printf("Put back %zu file(s) that were there before setup.\n", record->originals.size());
    }
    for (const std::string& f : record->extras) {
      std::filesystem::remove(s.installDir / Native(f), error);
    }
    RemoveEmptyDirs(s.installDir, record->files);
    for (const std::string& l : record->shortcuts) {
      std::filesystem::remove(moho::PathFromUtf8(l), error);
    }
    std::filesystem::remove(s.installDir / kRecordName, error);
    if (error) {
      return std::unexpected(error.message());
    }
    std::filesystem::remove(s.installDir, error); // only if empty
    std::printf("Removed %s from %s.\n", record->version.c_str(), moho::PathToUtf8(s.installDir).c_str());
    return {};
  }
} // namespace scfa::setup
