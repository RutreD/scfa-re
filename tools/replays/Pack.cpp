// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "Pack.h"

#include "Commands.h"
#include "Options.h"
#include "Zip.h"

#include <algorithm>
#include <array>
#include <format>
#include <map>
#include <optional>

namespace scfa::replays
{
  namespace
  {
    /**
     * The archives of the original game that FAF's init file doesn't mount: FAF's packages have them, or nobody does.
     */
    constexpr std::array kUnmounted =
      {"schook.scd", "moholua.scd", "mohodata.scd", "lua.scd", "editor.scd", "ambience.scd"};
    constexpr std::string_view kVaultName = "custom_vault_path = ";
    constexpr std::string_view kVaultLine = "custom_vault_path = InitFileDir .. '/../vault'";
    constexpr std::string_view kVaultUse = "if custom_vault_path then";

    double InMegabytes(
      std::uintmax_t bytes
    )
    {
      return static_cast<double>(bytes) / 1048576.0;
    }

    /**
     * The mounted archives of the original game in <folder>.
     */
    Words MountedIn(
      const fs::path& folder
    )
    {
      Words names = NamesIn(folder);
      std::erase_if(names, [](const std::string& name) {
        return !Lower(name).ends_with(".scd") || std::ranges::contains(kUnmounted, Lower(name));
      });
      if (names.empty()) {
        throw Failure(TextOf(folder) + " has no archives of the game (*.scd)");
      }
      return names;
    }

    /**
     * What `headless --disk-trace` wrote: a kind of access and the path, on each line.
     */
    std::vector<std::pair<std::string, std::string>> ReadTraces(
      const Words& paths
    )
    {
      std::vector<std::pair<std::string, std::string>> accesses;
      for (const std::string& path : paths) {
        const std::string text = Load(PathOf(path));
        for (const std::string_view line : Lines(text)) {
          const std::size_t blank = std::min(line.find(' '), line.size());
          accesses.emplace_back(line.substr(0, blank), line.substr(std::min(blank + 1, line.size())));
        }
      }
      return accesses;
    }

    bool ReadsContent(
      const std::string& access
    )
    {
      return access == "read" || access == "map" || access == "open";
    }

    // ---- The commands ----

    constexpr auto kWord = Option::Takes::Word;
    constexpr auto kWords = Option::Takes::Words;

    int Retail(
      const Words& words
    )
    {
      constexpr std::array kOptions = {
        Option{"--fa", kWord, true, "the folder of the original game (gamedata/*.scd, maps/X1CA_*)"},
        Option{"--out", kWord, true, "gets fa/gamedata and fa/maps"},
      };
      const Options options(
        "pack retail", "The original game's part, cut down: the one that FAF does not publish.", kOptions, words
      );
      const fs::path game = PathOf(options.Get("--fa"));
      const fs::path out = PathOf(options.Get("--out")) / "fa";
      std::uintmax_t total = 0;
      for (const std::string& name : MountedIn(game / "gamedata")) {
        const fs::path to = out / "gamedata" / PathOf(name);
        const Kept kept = PackArchive(game / "gamedata" / PathOf(name), to, ContentTypes());
        total += fs::file_size(to);
        Say(std::format("fa/gamedata/{:24} {:8.1f} MB  {}", name, InMegabytes(fs::file_size(to)), kept.Told()));
      }
      // What is said in the campaign: some survival maps import it, and FAF doesn't have the campaign's maps. Without
      // it the import fails in the sim, and the game differs (26830435 at beat 200).
      for (const std::string& folder : NamesIn(game / "maps")) {
        if (!Lower(folder).starts_with("x1ca_")) {
          continue;
        }
        for (const std::string& name : NamesIn(game / "maps" / PathOf(folder))) {
          if (Lower(name).ends_with("_strings.lua")) {
            const std::string text = Load(game / "maps" / PathOf(folder) / PathOf(name));
            Save(out / "maps" / PathOf(folder) / PathOf(name), text);
            total += text.size();
            Say(std::format("fa/maps/{}/{}", folder, name));
          }
        }
      }
      Say(std::format("retail archives and campaign strings: {:.1f} MB", InMegabytes(total)));
      return 0;
    }

    int Build(
      const Words& words
    )
    {
      constexpr std::array kOptions = {
        Option{"--fa", kWord, true, "the folder of the original game (gamedata/*.scd, maps)"},
        Option{"--faf", kWord, true, "FAF's folder for the game version (gamedata/*.nx2)"},
        Option{"--init", kWord, true, "FAF's init file for it"},
        Option{"--vault", kWord, false, "a vault with the replays' maps"},
        Option{"--m28", kWord, false, "a folder with versions of M28AI (m28ai.vNNNN)"},
        Option{"--content", kWord, false, "the types that keep their bytes, with commas between them"},
        Option{"--out", kWord, true, "a folder that is empty or not there"},
      };
      const Options options("pack build", "A whole pack from the files of this computer.", kOptions, words);
      std::set<std::string> content = ContentTypes();
      if (options.Has("--content")) {
        content.clear();
        for (const std::string& type : Split(Lower(options.Get("--content")), ',')) {
          content.insert(type.starts_with('.') ? type : "." + type);
        }
      }
      const fs::path out = PathOf(options.Get("--out"));
      if (!NamesIn(out).empty()) {
        throw Failure(TextOf(out) + " is not empty");
      }
      const fs::path packages = PathOf(options.Get("--faf")) / "gamedata";
      const std::string version = GameVersionIn(packages);
      Say("game version " + version);

      JsonNode sources = Object({});
      const auto archive = [&](const fs::path& from, const std::string& to) {
        const Kept kept = PackArchive(from, out / PathOf(to), content);
        Set(sources, to, online::JsonString(FileDigest(from)));
        Say(std::format("{:32} {:8.1f} MB  {}", to, InMegabytes(fs::file_size(out / PathOf(to))), kept.Told()));
      };
      const auto tree = [&](const fs::path& from, const std::string& to) {
        const Kept kept = PackTree(from, out / PathOf(to), content);
        Say(std::format("{:32} {:8.1f} MB  {}", to, static_cast<double>(kept.bytes) / 1048576.0, kept.Told()));
      };
      for (const std::string& name : NamesIn(packages)) {
        if (Lower(name).ends_with(".nx2")) {
          archive(packages / PathOf(name), "gamedata/" + name);
        }
      }
      const fs::path game = PathOf(options.Get("--fa"));
      for (const std::string& name : MountedIn(game / "gamedata")) {
        archive(game / "gamedata" / PathOf(name), "fa/gamedata/" + name);
      }
      if (fs::is_directory(game / "maps")) {
        tree(game / "maps", "fa/maps");
      }
      fs::create_directories(out / "vault" / "maps");
      fs::create_directories(out / "vault" / "mods");
      if (options.Has("--vault")) {
        tree(PathOf(options.Get("--vault")) / "maps", "vault/maps");
      }
      if (options.Has("--m28")) {
        tree(PathOf(options.Get("--m28")), "m28");
      }
      WriteInits(Load(PathOf(options.Get("--init"))), version, out);
      Say("bin/init_ci.lua, fa_path.lua written");
      std::vector<JsonNode> types;
      std::ranges::transform(content, std::back_inserter(types), online::JsonString);
      Save(
        out / "manifest.json",
        Written(
          Object(
            {{"game_version", online::JsonString(version)},
             {"content_types", online::JsonArray(std::move(types))},
             {"sources", std::move(sources)}}
          ),
          2
        )
      );
      return 0;
    }

    int Types(
      const Words& words
    )
    {
      constexpr std::array kOptions = {
        Option{"--traces", kWords, true, "files of headless --disk-trace"},
      };
      const Options options("pack types", "Which types of files headless read, listed and opened.", kOptions, words);
      std::map<std::string, std::map<std::string, long long>> byAccess;
      std::map<std::string, long long> listings;
      std::set<std::string> content;
      for (const auto& [access, path] : ReadTraces(options.All("--traces"))) {
        if (access == "list" || access == "children") {
          ++listings[access + " " + path];
        } else if (access != "listed" && access != "child") {
          ++byAccess[access][TypeOf(path)];
          if (ReadsContent(access)) {
            content.insert(TypeOf(path));
          }
        }
      }
      for (const auto& [access, types] : byAccess) {
        std::vector<std::pair<std::string, long long>> sorted(types.begin(), types.end());
        std::ranges::stable_sort(sorted, std::ranges::greater{}, &std::pair<std::string, long long>::second);
        Words row;
        std::ranges::transform(sorted, std::back_inserter(row), [](const auto& one) {
          return std::format("{} {}", one.first, one.second);
        });
        Say(std::format("{:6} {}", access, Join(row, ", ")));
      }
      Say("listings:");
      for (const auto& [query, count] : listings) {
        Say(std::format("  {:4} {}", count, query));
      }
      Say("content types: " + Join({content.begin(), content.end()}, " "));
      Words unknown;
      for (const std::string& type : content) {
        if (!ContentTypes().contains(type) && type != ".scfareplay" && type != ".prefs") {
          unknown.push_back(type);
        }
      }
      if (unknown.empty()) {
        return 0;
      }
      Say("NOT IN CONTENT_TYPES: " + Join(unknown, " "));
      return 1;
    }

    /**
     * <path> below <folder> as the engine finds it, whatever the capitals.
     */
    std::optional<fs::path> FindBelow(
      fs::path folder,
      std::string_view path
    )
    {
      for (const std::string& part : Split(path, '/')) {
        if (part.empty()) {
          continue;
        }
        const std::optional<fs::path> next = FindIn(folder, part);
        if (!next) {
          return std::nullopt;
        }
        folder = *next;
      }
      return folder;
    }

    int Verify(
      const Words& words
    )
    {
      constexpr std::array kOptions = {
        Option{"--pack", kWord, true, "the pack"},
        Option{
          "--root", kWord, false, "ORIG=PACK: a folder of loose files and what it is in the pack; may be repeated"
        },
        Option{"--traces", kWords, true, "files of headless --disk-trace"},
      };
      const Options options(
        "pack verify", "Whether the pack has each file that the traces read, with its bytes.", kOptions, words
      );
      const fs::path pack = PathOf(options.Get("--pack"));
      std::vector<std::pair<std::string, fs::path>> roots;
      for (const std::string& root : options.All("--root")) {
        const std::size_t equal = root.find('=');
        if (equal == std::string::npos) {
          options.Refuse("--root wants ORIG=PACK");
        }
        std::string from = Lower(root.substr(0, equal));
        std::ranges::replace(from, '\\', '/');
        from.erase(from.find_last_not_of('/') + 1);
        roots.emplace_back(from + "/", pack / PathOf(root.substr(equal + 1)));
      }
      std::map<std::string, std::set<std::string>> archives; // their entries, by the name in small letters
      for (const fs::directory_entry& entry : fs::recursive_directory_iterator(pack)) {
        const std::string name = Lower(TextOf(entry.path().filename()));
        if (entry.is_regular_file() && (name.ends_with(".scd") || name.ends_with(".nx2") || name.ends_with(".zip"))) {
          const ZipReader zip(entry.path());
          for (const ZipEntry& one : zip.Entries()) {
            archives[name].insert(Lower(one.name));
          }
        }
      }
      long long checked = 0;
      long long bad = 0;
      const auto wrong = [&](const std::string& what) {
        Say(what);
        ++bad;
      };
      for (auto& [access, path] : ReadTraces(options.All("--traces"))) {
        std::ranges::replace(path, '\\', '/');
        const std::string type = TypeOf(path);
        if (!ReadsContent(access) || type == ".scfareplay" || type == ".prefs") {
          continue;
        }
        ++checked;
        if (!ContentTypes().contains(type)) {
          wrong(std::format("READ OF AN EMPTIED TYPE {} {}", access, path));
          continue;
        }
        const std::string lower = Lower(path);
        std::size_t inside = std::string::npos;
        for (const char* const end : {".scd/", ".nx2/", ".zip/"}) {
          const std::size_t at = lower.find(end);
          inside = at == std::string::npos ? inside : std::min(inside, at + 5);
        }
        if (inside != std::string::npos) {
          const std::size_t begin = lower.rfind('/', inside - 2) + 1;
          const std::string archive = lower.substr(begin, inside - 1 - begin);
          if (!archives[archive].contains(lower.substr(inside))) {
            wrong(std::format("MISSING {} {}/{}", access, archive, lower.substr(inside)));
          }
          continue;
        }
        const auto root = std::ranges::find_if(roots, [&](const auto& one) {
          return lower.starts_with(one.first);
        });
        if (root != roots.end()) {
          const std::optional<fs::path> found =
            FindBelow(root->second, std::string_view(path).substr(root->first.size()));
          if (!found || !fs::is_regular_file(*found)) {
            wrong(std::format("MISSING {} {}", access, path));
          }
        }
      }
      Say(std::format("verify: {} reads checked, {} problems", checked, bad));
      return bad == 0 ? 0 : 1;
    }
  } // namespace

  const std::set<std::string>& ContentTypes()
  {
    static const std::set<std::string> types = {".bp", ".lua", ".sca", ".scm", ".scmap"};
    return types;
  }

  std::string TypeOf(
    std::string_view name
  )
  {
    const std::size_t slash = name.find_last_of("/\\");
    const std::string_view file = slash == std::string_view::npos ? name : name.substr(slash + 1);
    const std::size_t first = file.find_first_not_of('.'); // the points at its beginning are no type
    const std::size_t point = file.rfind('.');
    return first == std::string_view::npos || point == std::string_view::npos || point < first
      ? "(none)"
      : Lower(file.substr(point));
  }

  std::string Kept::Told() const
  {
    return std::format(
      "{} files kept ({}), {} emptied ({} dropped)",
      files,
      Megabytes(static_cast<double>(bytes)),
      emptied,
      Megabytes(static_cast<double>(emptiedBytes))
    );
  }

  Kept PackArchive(
    const fs::path& from,
    const fs::path& to,
    const std::set<std::string>& content
  )
  {
    Kept kept;
    ZipReader zip(from);
    ZipWriter out(to);
    for (const ZipEntry& entry : zip.Entries()) {
      if (entry.IsFolder()) {
        out.Add(entry, "", false);
      } else if (content.contains(TypeOf(entry.name))) {
        out.Add(entry, zip.Read(entry), true);
        ++kept.files;
        kept.bytes += entry.size;
      } else {
        out.Add(entry, "", false);
        ++kept.emptied;
        kept.emptiedBytes += entry.size;
      }
    }
    out.Finish();
    return kept;
  }

  Kept PackTree(
    const fs::path& from,
    const fs::path& to,
    const std::set<std::string>& content
  )
  {
    Kept kept;
    EachFile(from, to, [&](const fs::path& file, const fs::path& copy) {
      const auto size = static_cast<std::int64_t>(fs::file_size(file));
      if (content.contains(TypeOf(TextOf(file)))) {
        fs::copy_file(file, copy, fs::copy_options::overwrite_existing);
        ++kept.files;
        kept.bytes += size;
      } else {
        Save(copy, "");
        ++kept.emptied;
        kept.emptiedBytes += size;
      }
      fs::last_write_time(copy, fs::last_write_time(file));
    });
    return kept;
  }

  std::string GameVersionIn(
    const fs::path& folder
  )
  {
    ZipReader zip(folder / "lua.nx2");
    const auto entry = std::ranges::find(zip.Entries(), "lua/version.lua", &ZipEntry::name);
    const std::string text = entry == zip.Entries().end() ? "" : zip.Read(*entry);
    const auto version = Match(text, "local Version = \"%d\"");
    return version ? std::string(version->front()) : "";
  }

  std::string InitOfPack(
    const std::string& init
  )
  {
    const std::vector<std::string_view> lines = Lines(init);
    const bool named = std::ranges::any_of(lines, [](std::string_view line) {
      return line.starts_with(kVaultName);
    });
    const auto uses = std::ranges::count_if(lines, [](std::string_view line) {
      return line.starts_with(kVaultUse);
    });
    if (!named && uses != 1) {
      throw Failure(std::format("init file: expected one '{}' line", kVaultUse));
    }
    std::string text;
    for (const std::string_view line : lines) {
      // A folder of hooks for the interface, which the runner at home mounts. headless has no interface.
      if (line.starts_with("MountDirectory('") && line.ends_with("parity_ui', '/')")) {
        continue;
      }
      if (named && line.starts_with(kVaultName)) {
        text += std::string(kVaultLine) + '\n';
        continue;
      }
      if (!named && line.starts_with(kVaultUse)) {
        text += std::string(kVaultLine) + '\n'; // right before its use: the engine resets one that is set earlier
      }
      text += std::string(line) + '\n';
    }
    return text;
  }

  void WriteInits(
    const std::string& init,
    const std::string& gameVersion,
    const fs::path& pack
  )
  {
    Save(pack / "bin" / "init_ci.lua", InitOfPack(init));
    Save(
      pack / "fa_path.lua",
      std::format(
        "fa_path = InitFileDir .. '/../fa'\nGameType = \"faf\"\nGameVersion = \"{}\"\nClientVersion = \"parity-ci\"\n",
        gameVersion
      )
    );
  }

  int PackCommand(
    const Words& words
  )
  {
    const std::string kind = words.empty() ? "" : words.front();
    const Words rest(words.begin() + (words.empty() ? 0 : 1), words.end());
    if (kind == "retail") {
      return Retail(rest);
    }
    if (kind == "build") {
      return Build(rest);
    }
    if (kind == "types") {
      return Types(rest);
    }
    if (kind == "verify") {
      return Verify(rest);
    }
    throw Usage(
      "usage: scfa_replays pack retail|build|types|verify [options]\n\n"
      "The game's data for headless, cut down to what it reads. Each of the four has a --help of its own.\n",
      kind == "--help" ? 0 : 2
    );
  }
} // namespace scfa::replays
