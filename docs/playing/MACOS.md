# Forged Alliance (scfa-re) on a Mac

Each [release](https://github.com/Draiget/scfa-re/releases/latest) has the Mac app, `scfa-engine-<version>-macos-arm64.zip`: **Forged Alliance (scfa-re)**, one app for every Apple processor. You can also build it yourself from the source. FAF's client isn't needed: the app downloads FAF's game files itself the first time it opens. The macOS client is still in progress (#273), so expect rough edges.

> The app you build is yours to use, change and share. Whoever passes it on offers its source code under the same licence, and a changed game has a name of its own ([LEGAL.md](../../LEGAL.md)).

## Install a release

1. Download `scfa-engine-<version>-macos-arm64.zip` from the [latest release](https://github.com/Draiget/scfa-re/releases/latest). `shasum -a 256 <file>` gives the number that `SHA256SUMS.txt` has for it.
2. Double-click it, which unpacks it, and move **Forged Alliance (scfa-re)** into Applications.
3. Open it. The first start is described under [Play](#play).

The app does not update itself: install the next release over it in the same way. Your settings and FAF's files stay.

### Opening it the first time

The release's notes say whether Apple has checked the app. When it has not, macOS says that it cannot check who made it, and does not open it. If you trust this project, Apple's own way is:

1. Try to open the app once, and close the message.
2. Open **System Settings** and click **Privacy & Security**.
3. Scroll down and click **Open Anyway**. The button is there for about an hour after you tried.
4. Confirm it. From then on the app opens like any other.

[Safely open apps on your Mac](https://support.apple.com/en-us/102445) is Apple's page on this, with the risks. Do it only for a file from this project's [Releases](https://github.com/Draiget/scfa-re/releases) page whose SHA-256 is right, and leave the protection of your Mac on for everything else.

## You need

- An Apple silicon Mac (M1 or later) with macOS from the row `MACOS oldest-macos` of [`tools.cmake`](../../cmake/settings/tools.cmake) on.
- To build the app: room for DXC and FFmpeg, which it compiles as well as the engine, and an Xcode whose macOS SDK is at least `RELEASE` of the row `MACOS sdk` in [`cmake/settings/tools.cmake`](../../cmake/settings/tools.cmake). [Which Xcode has it](https://xcodereleases.com/). With an older one, see [Another Xcode](#another-xcode). The compiler itself is LLVM's, and the build fetches it.
- **Supreme Commander: Forged Alliance** from Steam or GOG, with its files on this Mac ([Getting the game files](#getting-the-game-files)).
- A free [FAF account](https://www.faforever.com).

## Build the app

In Terminal:

```sh
git clone --recursive https://github.com/Draiget/scfa-re.git
cd scfa-re
tools/release/macos/build.sh --open
```

[tools/release/macos/build.sh](../../tools/release/macos/build.sh) does three things:

1. It gets what the build needs. For Apple's Command Line Tools macOS opens their installer; run the script again afterwards. CMake and Ninja come from Homebrew, or as a private copy when Homebrew isn't there.
2. It makes the app with `scfa package`.
3. It copies the app into Applications (`~/Applications` when `/Applications` isn't writable).

`--open` starts the app afterwards, and `--help` lists the other options.

The same app without the installing:

```sh
scfa package
```

It is then in `tmp/release/macos-arm64`, with the settings that every download has: [The game that people download](../development/BUILDING.md#the-game-that-people-download).

### Playing with others

Multiplayer needs every player on the same engine. The checkout above is the newest code, which can differ from what Windows and Linux players run. To build the release they have, the one [Releases](https://github.com/Draiget/scfa-re/releases/latest) shows as the latest:

```sh
tools/release/macos/build.sh --latest-release --open
```

It clones that release beside this checkout (`../scfa-re-<tag>`) and builds it with that release's own copy of the script, which releases carry from the first one after the script was added. When a new release comes out, run it again. Your settings and FAF's files stay. Finder's **Get Info** on the app shows which build it is, under **Version**.

## Play

Open **Forged Alliance (scfa-re)** from Applications, Launchpad or Spotlight. The first time:

1. It looks for Forged Alliance: in FAF's settings, `~/Games/scfa/ForgedAlliance`, Steam, and Steam or GOG inside a CrossOver or Whisky bottle. When it finds none, it asks: **Choose folder** takes the folder that holds `gamedata`, `fonts` and `sounds`, and **Download from Steam** [downloads the game](#getting-the-game-files).
2. It asks to download FAF's game files (about 1 GB). Your browser opens FAF's sign-in page with a code filled in: sign in and approve it. A notification says when the download is done, and the game starts. The game keeps that sign-in for playing online.

After that the app goes straight into the game, whose own launcher keeps FAF's game files up to date.

The first time you host a game **On my PC**, macOS may ask whether `server` may accept incoming connections: allow it, or other players can't join.

During a match or a replay, Cmd+Q and **Quit** in the Dock ask first, as closing the window does. With the option **Quick Exit** none of them asks. Logging out, restarting or shutting down the Mac ends the game without a question.

## Start a game from FAF Client

If you use [FAF's Java client on Apple silicon](https://github.com/FAForever/downlords-faf-client/tree/develop/scripts/mac), it can start the native app for a **FAF** custom game. Follow the client's guide to build and start the Java client. Skip the Wine setup and use the settings below in place of the Wine commands.

1. In FAF Client, open **Settings → Forged Alliance Forever**. Set **Game Location** to the original game folder (the one with `gamedata`), turn off **Relative Game Paths** and leave **Execution directory** empty.
2. Choose **Java ICE Adapter**. Save your previous **Command Line Format for Executable** so you can restore it. Replace it with this line, including the quotes and `%s`. If the app is elsewhere, use its full path.

   ```text
   "/Applications/Forged Alliance (scfa-re).app/Contents/MacOS/ForgedAlliance" %s
   ```

3. Join a **FAF** game under **Custom Games**. Leave the client open until the game exits so it can save the replay.

FAF replaces `%s` with the path to its own `ForgedAlliance.exe`. The [app](../../tools/release/macos/launcher.sh) uses that folder to find the game files FAF prepared. It runs the native game with FAF's log, [connection](../network/LEGACY_GPGNET.md) and replay settings. Opening the app from Finder still uses the app's own settings.

The command applies to replays and other game types too. If the game type is not standard FAF, or the game version is missing from the [versions tested with replays](../../tools/parity-data/README.md) for this build, the app says so in a dialog and the game doesn't start. After a FAF update you may need a newer app. To go back, restore the previous command or clear the field if it was empty.

## Getting the game files

The engine needs Forged Alliance's data: its `gamedata`, `fonts`, `sounds`, `movies` and `maps` folders. The game itself is for Windows, but only its data is used, so it just has to be on the Mac. `~/Games/scfa/ForgedAlliance` is found without asking.

- **From a Windows PC:** copy the whole install folder, for example `C:\Program Files (x86)\Steam\steamapps\common\Supreme Commander Forged Alliance`.
- **Steam, without a PC:** choose **Download from Steam** when the app asks for the game. It opens a Terminal window and downloads the game (about 8.5 GB) into `~/Games/scfa/ForgedAlliance` with a Steam account that owns it. Scan the QR code with Steam's phone app, or type your account's name, password and Steam Guard code. The sign-in goes only to Steam and isn't saved. An interrupted download goes on when you start it again. The same from Terminal:

  ```sh
  "/Applications/Forged Alliance (scfa-re).app/Contents/MacOS/scfa-re-setup" --steam
  ```

- **GOG:** download the Windows offline installer from your GOG library and unpack it. If the files land one folder down, move them up so that `gamedata` sits directly in `ForgedAlliance`.

  ```sh
  brew install innoextract
  innoextract --gog -d ~/Games/scfa/ForgedAlliance ~/Downloads/setup_supreme_commander_forged_alliance_*.exe
  ```

- **CrossOver or Whisky:** a copy installed in a bottle through Steam or GOG is found by itself.

## Where things are

| What | Where |
|---|---|
| The app | `/Applications/Forged Alliance (scfa-re).app` (or `~/Applications`) |
| FAF's game files | `~/.faforever`, shared with FAF's own client |
| The app's settings | `~/Library/Application Support/scfa-re/app.conf`: `FA=`, `FAF=` and `ARGS=` lines |
| The game's own settings, sign-in and caches | `~/Library/Application Support` and `~/Library/Caches` |
| Logs and crash reports | `~/Library/Logs/scfa-re/`: `launcher.log` (the app's start and FAF's download), `game.log`, and `scfa_crash_<date>.txt` after a crash |

- **Another game folder:** delete `app.conf`, and the app asks again.
- **Window size and other switches:** edit `ARGS=` in `app.conf`, for example `ARGS=/windowed 2880 1800`. Sizes are in pixels, so on a Retina display 2048×1280 is a 1024×640 window.

## Troubleshooting

- **The app quits at once, or shows a dialog about a missing file:** read `~/Library/Logs/scfa-re/launcher.log` and `game.log`. After a crash, a `scfa_crash_<date>.txt` sits in the same folder: attach it and `game.log` to an [issue](https://github.com/Draiget/scfa-re/issues) and say it is the macOS build.
- **FAF's sign-in code expired, or the download stopped:** open the app again. Files that already finished are kept.
- **"The build needs a macOS SDK ... or newer":** see [Another Xcode](#another-xcode).
- **"The build needs LLVM ... or newer":** `./scfa fetch` brings it.
- **`ld: tapi error: malformed file ... unknown architecture arm64e`:** the linker and the macOS SDK came from different Xcodes, for example after a macOS update brought newer Command Line Tools. The build takes both from one Xcode, so this means `-DCMAKE_OSX_SYSROOT` names another one: leave it out.
- **macOS does not open the app:** Apple has not checked it. [Opening it the first time](#opening-it-the-first-time) has the steps.

### Another Xcode

A build takes the active Xcode when its SDK is new enough: `RELEASE` of `MACOS sdk` in [`cmake/settings/tools.cmake`](../../cmake/settings/tools.cmake). When it is older, put a newer Xcode ([list](https://xcodereleases.com/)) into `/Applications`, beside yours and under a name of its own, such as `Xcode_<version>.app`. Every build finds it there and says so; which one is active on your Mac stays as it is.

## What the app holds

The build makes it with `cmake/ScfaMacosApp.cmake`:

| In `Contents/` | What |
|---|---|
| `MacOS/ForgedAlliance` | the app's start ([tools/release/macos/launcher.sh](../../tools/release/macos/launcher.sh)): finds the game and FAF's files, prepares FAF's init folder as Linux's `scfa-launch` does, then becomes the game |
| `MacOS/scfa_client` | the engine |
| `MacOS/server` | the server the game starts to host a game On my PC |
| `MacOS/scfa-re-setup` | downloads FAF's game files after a FAF sign-in (`scfa-re-setup --help`) |
| `MacOS/libMoltenVK.dylib`, `libdxcompiler.dylib` | Vulkan on Metal, and the shader compiler |
| `Resources/scfa`, `scfa-lua.nx2`, `scfa-ui.nx2` | the engine's own data, FAF interface fixes and pictures, with links in `MacOS`, where the engine looks for them |
| `Resources/AppIcon.icns`, `Info.plist` | the icon (`docs/images/logo.png`) and the version |

CMake options, which `release` takes as `-D<name>=<value>`: `SCFA_MACOS_APP_NAME` (the app's name), `SCFA_MACOS_APP_SERVER=OFF` (no server), `SCFA_MACOS_SIGN_IDENTITY` (`-` signs it for no one in particular; a Developer ID also turns on the hardened runtime that notarization asks for). [The Mac app](../../tools/release/README.md#the-mac-app) says how a release is signed.

The build scripts started from ones Warren wrote for his own Mac.
