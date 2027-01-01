// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation: the map and the sim mods of a LAN game from the computer of its host
// (docs/playing/LAN_FILES.md), the host's side. The lobby's script (data/scfa/modules/lua/ui/lobby/lanshare.lua) says
// what its open lobby needs and tells the connected players the port and the key. Each is packed into an archive in the
// cache folder on a thread of its own, then given by Share to phone's server (online/PhoneShare.h): to addresses of the
// local network alone, behind a key drawn for this share, without announcing it. Nothing listens until a player asks.

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <random>
#include <string>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#include "lua/LuaObject.h"
#include "moho/app/LanShare.h"
#include "moho/app/LauncherPaths.h"
#include "moho/app/ModFolder.h"
#include "moho/app/OnlineLauncher.h"
#include "moho/lua/CScrLuaBinder.h"
#include "moho/lua/CScrLuaInitForm.h"
#include "online/LanFiles.h"
#include "online/PhoneShare.h"
#include "scfa/core/utils/Logging.h"

namespace
{
  /**
   * One map or mod to give: the script's name for it, and where it is or why it can't be given.
   */
  struct Item
  {
    std::string id;
    std::filesystem::path folder;
    std::filesystem::path archive;
    moho::LanArchive packed;
    std::string why;
  };

  /**
   * What the lobby gives of one kind, from the question to the end: packed on `packer`, then given by `share`.
   */
  struct Offer
  {
    std::vector<Item> items;
    std::atomic<bool> packed{false};
    std::atomic<bool> stop{false};
    std::thread packer;
    std::string key;
    std::string why; ///< the share itself doesn't start
    bool started = false;
    scfa::online::PhoneShare share;

    ~Offer()
    {
      stop = true;
      if (packer.joinable()) {
        packer.join();
      }
      share.Stop();
      for (const Item& item : items) {
        std::error_code ignored;
        std::filesystem::remove(item.archive, ignored);
      }
    }
  };

  constexpr std::array<const char*, 2> kKinds{"map", "mods"};
  /**
   * Fixed ports, so that a player can open them in a firewall that asks for numbers.
   */
  constexpr std::uint16_t kFirstPort = scfa::online::kPhoneSharePort + 1;

  /**
   * The map's and the mods'. The game's thread alone reads and changes them. Stopped before the end by
   * `LANSHARE_Shutdown`.
   */
  std::array<std::unique_ptr<Offer>, kKinds.size()> gOffers;
  /**
   * Given no more, but still packing: the game doesn't wait for a large archive to end. Stopped before the end by
   * `LANSHARE_Shutdown`.
   */
  std::vector<std::unique_ptr<Offer>> gLeaving;
  int gArchives = 0; ///< numbers the archives, as one that is leaving still has its name

  std::string RandomKey()
  {
    static constexpr char kDigits[] = "0123456789abcdef";
    std::random_device device;
    std::string key;
    for (int i = 0; i < 32; ++i) {
      key += kDigits[device() & 15u];
    }
    return key;
  }

  /**
   * Where the archives go, each under a name of this program's own: another game on this computer may give some too.
   * What a program left there that didn't end by itself goes after a day.
   */
  std::filesystem::path NextArchive(
    const char* const kind
  )
  {
    static const std::string run = RandomKey().substr(0, 8);
    const std::filesystem::path folder = moho::ONLINE_CacheFolder() / "lan-share";
    std::error_code error;
    if (gArchives == 0) {
      const auto dayAgo = std::filesystem::file_time_type::clock::now() - std::chrono::hours(24);
      for (std::filesystem::directory_iterator entry(folder, error);
           !error && entry != std::filesystem::directory_iterator();
           entry.increment(error)) {
        std::error_code ignored;
        if (entry->is_regular_file(ignored) && entry->last_write_time(ignored) < dayAgo) {
          std::filesystem::remove(entry->path(), ignored);
        }
      }
    }
    std::filesystem::create_directories(folder, error);
    return folder / (std::string(kind) + "-" + run + "-" + std::to_string(++gArchives) + ".zip");
  }

  std::optional<std::size_t> KindOf(
    lua_State* const L
  )
  {
    const std::string name = lua_isstring(L, 1) ? lua_tostring(L, 1) : "";
    for (std::size_t kind = 0; kind < kKinds.size(); ++kind) {
      if (name == kKinds[kind]) {
        return kind;
      }
    }
    return std::nullopt;
  }

  /**
   * The table {id = file, ...} at 2: what the script calls each, and a file of it as the game's file system has it.
   */
  std::vector<Item> Asked(
    lua_State* const L
  )
  {
    std::vector<Item> items;
    if (!lua_istable(L, 2)) {
      return items;
    }
    lua_pushnil(L);
    while (lua_next(L, 2) != 0) {
      // A number key would be turned into a string in place, which breaks lua_next.
      if (lua_type(L, -2) == LUA_TSTRING && lua_type(L, -1) == LUA_TSTRING) {
        Item item;
        item.id = lua_tostring(L, -2);
        if (auto folder = moho::FolderOnDisk(lua_tostring(L, -1))) {
          item.folder = std::move(*folder);
        } else {
          item.why = folder.error();
        }
        items.push_back(std::move(item));
      }
      lua_pop(L, 1);
    }
    return items;
  }

  void Pack(
    Offer& offer,
    const scfa::online::LanKind kind
  )
  {
    for (Item& item : offer.items) {
      if (offer.stop.load() || !item.why.empty()) {
        continue;
      }
      try {
        if (auto packed = moho::LIBRARY_PackForLan(item.folder, kind, item.archive, offer.stop)) {
          item.packed = std::move(*packed);
        } else {
          item.why = packed.error();
        }
      } catch (const std::exception& exception) {
        item.why = exception.what();
      }
    }
    offer.packed = true;
  }

  /**
   * The packed archives given, once: on the port of the kind, or any free one when another program has that.
   */
  void StartOnce(
    Offer& offer,
    const std::size_t kind
  )
  {
    if (offer.started || !offer.packed.load()) {
      return;
    }
    offer.started = true;
    offer.packer.join();
    scfa::online::PhoneShareSettings settings;
    for (const Item& item : offer.items) {
      if (item.why.empty()) {
        settings.files.push_back({item.id, item.archive, item.packed.packed});
      }
    }
    if (settings.files.empty()) {
      return;
    }
    settings.alias = "scfa-re";
    settings.pin = offer.key;
    settings.port = static_cast<std::uint16_t>(kFirstPort + kind);
    settings.announce = false;
    settings.page = false;
    settings.admits = [](const std::string& address) {
      return scfa::online::OnLocalNetwork(address);
    };
    const auto started = offer.share.Start(std::move(settings));
    if (!started) {
      offer.why = started.error();
      scfa::Warnf("LAN SHARE: the %s can't be given: %s", kKinds[kind], offer.why.c_str());
      return;
    }
    scfa::Logf(
      "LAN SHARE: giving the %s to this network on port %u",
      kKinds[kind],
      static_cast<unsigned>(offer.share.State().port)
    );
  }

  void SetField(
    lua_State* const L,
    const char* const key,
    const std::string& value
  )
  {
    lua_pushstring(L, key);
    lua_pushstring(L, value.c_str());
    lua_rawset(L, -3);
  }

  void SetField(
    lua_State* const L,
    const char* const key,
    const double value
  )
  {
    lua_pushstring(L, key);
    lua_pushnumber(L, static_cast<lua_Number>(value));
    lua_rawset(L, -3);
  }

  void Leave(
    std::unique_ptr<Offer>& offer
  )
  {
    std::erase_if(gLeaving, [](const std::unique_ptr<Offer>& leaving) {
      return leaving->packed.load();
    });
    if (offer && !offer->packed.load()) {
      offer->stop = true;
      gLeaving.push_back(std::move(offer));
    }
    offer.reset();
  }

  /**
   * ScfaLanShare_Give(kind, {id = file, ...}): gives these instead of what was given of that kind.
   */
  int GiveBody(
    lua_State* const L
  )
  {
    const auto kind = KindOf(L);
    if (!kind) {
      return 0;
    }
    Leave(gOffers[*kind]);
    auto offer = std::make_unique<Offer>();
    offer->items = Asked(L);
    offer->key = RandomKey();
    for (Item& item : offer->items) {
      item.archive = NextArchive(kKinds[*kind]);
    }
    offer->packer =
      std::thread([raw = offer.get(), what = *kind == 0 ? scfa::online::LanKind::Map : scfa::online::LanKind::Mod] {
      Pack(*raw, what);
    });
    gOffers[*kind] = std::move(offer);
    return 0;
  }

  /**
   * ScfaLanShare_State(kind): nil while nothing of that kind is given, else how far it is.
   */
  int StateBody(
    lua_State* const L
  )
  {
    const auto kind = KindOf(L);
    Offer* const offer = kind ? gOffers[*kind].get() : nullptr;
    if (offer == nullptr) {
      lua_pushnil(L);
      return 1;
    }
    StartOnce(*offer, *kind);
    const scfa::online::PhoneShareState share = offer->share.State();
    lua_newtable(L);
    SetField(L, "state", !offer->started ? "packing" : share.running ? "ready" : "stopped");
    SetField(L, "why", offer->why.empty() ? share.stopped : offer->why);
    SetField(L, "port", static_cast<double>(share.port));
    SetField(L, "key", offer->key);
    // {id = value} under each name: the sizes, the mods' names, and why something can't be given.
    lua_newtable(L);
    lua_newtable(L);
    lua_newtable(L);
    for (const Item& item : offer->items) {
      if (!offer->started) {
        break; // the packer still writes them
      }
      if (item.why.empty()) {
        lua_pushstring(L, item.id.c_str());
        lua_pushnumber(L, static_cast<lua_Number>(scfa::online::LanKib(item.packed.unpacked)));
        lua_rawset(L, -5);
        lua_pushstring(L, item.id.c_str());
        lua_pushstring(L, item.packed.name.c_str());
        lua_rawset(L, -4);
      } else {
        lua_pushstring(L, item.id.c_str());
        lua_pushstring(L, item.why.c_str());
        lua_rawset(L, -3);
      }
    }
    int answer = -5; // the table to return, with the last one's name and itself above it
    for (const char* const name : {"refused", "names", "kib"}) {
      lua_pushstring(L, name);
      lua_insert(L, -2);
      lua_rawset(L, answer++);
    }
    return 1;
  }

  /**
   * ScfaLanShare_Stop(): gives nothing any more.
   */
  int StopBody(
    lua_State* const
  )
  {
    for (auto& offer : gOffers) {
      Leave(offer);
    }
    return 0;
  }

  template <int (*Body)(lua_State*)>
  int Binding(
    lua_State* const luaContext
  )
  {
    LuaPlus::LuaState* const state = moho::SCR_ResolveBindingState(luaContext);
    return state != nullptr && state->m_state != nullptr ? Body(state->m_state) : 0;
  }

  void RegisterLanShareBindings()
  {
    static moho::CScrLuaBinder give(
      moho::SCR_UserLuaInitSet(),
      "ScfaLanShare_Give",
      &Binding<&GiveBody>,
      nullptr,
      "<global>",
      "ScfaLanShare_Give(kind, files) - gives players on this network the map ('map') or sim mods ('mods') whose "
      "folders hold these files, {id = file}, instead of what was given of that kind (ScfaLanShare_State)."
    );
    static moho::CScrLuaBinder state(
      moho::SCR_UserLuaInitSet(),
      "ScfaLanShare_State",
      &Binding<&StateBody>,
      nullptr,
      "<global>",
      "table|nil ScfaLanShare_State(kind) - {state = 'packing', 'ready' or 'stopped', why, port, key, kib = {id = "
      "its files' KiB}, names = {id = a mod's name}, refused = {id = why}}; nil while nothing of that kind is given."
    );
    static moho::CScrLuaBinder stop(
      moho::SCR_UserLuaInitSet(),
      "ScfaLanShare_Stop",
      &Binding<&StopBody>,
      nullptr,
      "<global>",
      "ScfaLanShare_Stop() - gives nothing any more; a transfer under way ends."
    );
  }

  struct LanShareLuaFuncDefBootstrap
  {
    LanShareLuaFuncDefBootstrap()
    {
      RegisterLanShareBindings();
    }
  };

  LanShareLuaFuncDefBootstrap gLanShareLuaFuncDefBootstrap;
} // namespace

void moho::LANSHARE_Shutdown()
{
  for (auto& offer : gOffers) {
    offer.reset();
  }
  gLeaving.clear();
}
