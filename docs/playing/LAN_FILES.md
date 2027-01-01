# Map and sim mods from the host in a LAN game

A player who joins a LAN game without its map or one of its sim mods gets both from the host's computer. That works without internet, and for maps and mods that FAF's vault doesn't have.

## Using it

There is nothing to set up. Host or join on the launcher's **LAN** page as before.

- **The map** comes by itself. The line under the map's picture says how far it is. When the host can't give it, it comes from FAF as in any other lobby.
- **Sim mods** are code that runs in your game, so the lobby asks first. The question has the names and sizes of the six largest, and the number and the size of the others together. After **Get them** they come one after the other and stay among your mods. After **No** you leave the lobby, or, when the host turned the mod on while you were there, the mod stays off while you are in it.
- **The host** can turn on a sim mod that a player in the lobby lacks, on the Mods page and in FAF's mod manager. They are asked then. A mod they said no to can't be turned on again while they are there.
- A **Ready** given meanwhile is held until everything is there. The host can't start the game before that; the chat says whom it waits for.
- **UI mods** are never sent or asked for.

**Options > Menu Settings > Hosting > Share the map and sim mods over LAN** turns it off, for hosting and for joining. It is on by default.

Nothing of yours is replaced. When you have a folder of the same name with another version in it, the lobby says where it is, and you decide what to do with it.

When Windows asks whether the game may use the network, allow it on private networks. A LAN game needs that anyway.

## When it isn't used

FAF's lobby then does what it always did: it gets the map from FAF, and turns away a player who lacks a sim mod.

- In FAF games. The links between their players end at a program on each player's computer, so the lobby doesn't know who is on the same network.
- In games on a game server.
- With a player who isn't on the same local network, or whose engine is older or FAF's own.
- For a map or mod in an archive, or one of more than 512 MB.
- For a mod whose `mod_info.lua` does more than assign plain values, or that has a second one in it.
- For more maps once one host has given 1 GB of them in one lobby. They come unasked and stay on the computer.

Of 195 mods on one player's computer, 189 can be given. Three are larger than 512 MB, and three have a typing error in their `mod_info.lua`.

## How it works

1. Each game announces the peer feature `LanFiles` ([PEER_FEATURES.md](../modding/PEER_FEATURES.md)). It does so before FAF's script sends the host which mods the player has.
2. FAF's lobby turns a player away as soon as that list lacks one of the game's sim mods. The host's hook adds the missing ones to the list when the player can get them, remembers them, and holds the launch until the player's next list has them.
3. The player's game asks the host in a lobby message, `ScfaLanFiles1`, with a number that the answer repeats. Only then does the host pack the map, or the game's sim mods, each into one archive in the cache folder, and open a port: 53319 for the map, 53320 for the mods, or any free one when another program has it.
4. The host answers with the port, a key of 128 random bits drawn for this share, and how much room the files take, in KiB: the lobby's numbers are floats, which don't hold every size in bytes. A host that gives nothing says so at once.
5. The player's game gets the archive with Share to phone's protocol ([PHONE_SHARE.md](PHONE_SHARE.md)), checks it, and installs it like a download from FAF.

The share ends with the lobby, with the launch, and after 15 minutes in which nobody asked for anything. The next question opens it again. The archives are deleted with it. Those of a game that crashed go a day later.

## Security

What comes from another player is not trusted.

**The host gives** only the map of its lobby and the sim mods of its game. A player asks for "the map" or "the mods" and can't name a file. The server takes connections from the local network alone and answers only with the key, which goes to connected players. Local is an address in `10/8`, `172.16/12`, `192.168/16`, `169.254/16` or `127/8`, and one in the network of one of the computer's own cards: a home network can have a range of the internet's, and so does a program such as Radmin VPN. On a computer that is on the internet without a router, strangers in the provider's network are local too; they can reach the port, but they lack the key. Files whose name starts with a dot, and kinds of files that maps and mods don't use, stay on the host's computer.

**The player takes** the address from the lobby's own link, never from a message, and only one on the local network. Before anything is installed, the archive has to hold one folder (for a map the one asked for, with its scenario file; for a mod one whose `mod_info.lua` has the uid and the name that the question had, and which is no UI mod). It is refused when it has

- more than 20,000 files and folders, a path of more than 240 bytes, or more than 512 MB, packed or unpacked,
- more in it than the host said, for a mod what the player agreed to,
- files that share their bytes in the archive, which could keep the computer busy for hours,
- a path that leaves the folder, a drive, a device name, or a name that Windows reads as another one,
- a kind of file that the game doesn't read from a map or mod, programs among them,
- compiled Lua, as a crafted chunk can run native code,
- for a mod, a second file whose name ends with `mod_info.lua`: the game takes each for a mod of its own, and one with the same uid instead of the first.

A `mod_info.lua` of up to 256 KB is read twice: by a reader that takes only plain assignments, as a script could compute another uid later, and by the game's own Lua in a state without any function. When the two find another uid, name or `ui_only`, the mod is refused.

A sim mod is still code, and so are the scripts of a map, which comes unasked. They can do what those from FAF's vault can: a script that makes a compiled chunk itself and loads it is stopped only by `lua_AllowPrecompiledChunks 0`.

Everything goes over plain HTTP on the local network.

## Code

| Part | Where |
|---|---|
| Checks, the question to the host | `src/online/LanFiles.h`, `.cpp` |
| Packing and giving: `ScfaLanShare_Give`, `_State`, `_Stop` | `src/moho/app/LanShare.cpp` |
| Reading a `mod_info.lua` without running it, and with the game's Lua | `src/online/ModInfo.h`, `.cpp`, `src/moho/app/LanModInfo.h`, `.cpp` |
| Download and install (`LIBRARY_FetchFromHost`) | `src/moho/app/LauncherLibrary.cpp` |
| `CLobby:FetchFromPeer`, `lan` in `CLobby:GetPeers` | `src/moho/net/MatchLobbyLanFiles.cpp` |
| The lobby's side, for host and player | `data/scfa/modules/lua/ui/lobby/lanshare.lua`, hooked in by `lobby.lua` and `ModsManager.lua` in `data/scfa/lua/ui/lobby/` |
| Tests | `tests/online/LanFilesTests.cpp` (`scfa_online_tests`), `LuaLobbyLanFilesTests.cpp`, `LuaLanModTests.cpp` and `LanPackTests.cpp` in `tests/lua/` (`scfa_lua_tests`) |
