# Share to phone

The Android app needs Forged Alliance's files and FAF's game files before its first game. **Share to phone** lets it take both from a computer that runs the game, over the local network. No cable is needed, and FAF's packages don't have to be downloaded a second time. The UI mods that are on on the computer come along.

## Using it

1. On the computer, open **Options > Share to phone** in the game's launcher and choose **Android**. The tab asks whether the app is on the phone already:
   - **No, download APK** gets the newest Android app from GitHub and shows a QR code. Scan it with the phone's camera to download the app, install it, then press **Transfer game files** on the computer.
   - **Yes, installed** goes straight to the game files.

   Then press **Start sharing**. The tab shows a QR code, the computer's address and a six-digit PIN.
2. On the phone, do one of these:
   - Scan the QR code with the camera and open the link. The app opens and takes the game files the phone lacks at once. Without the app, the page that opens says to install it, and its **Open in the app** works afterwards.
   - In the app's first-start page, choose **Game files** at the bottom if you want a custom folder on device storage (such as `/sdcard/SCFA`) instead of **Default (internal)**, then tap **Scan QR** (built-in camera scanner) or **PC / PIN** (lists computers that share on the network and lets you enter the PIN or IP manually). Once game files are installed, **PC / PIN** becomes **PC / UI mods**. If the computer doesn't answer (for example, because the QR code names an address of its VPN), the app looks for others that share on the network and asks whether to take one of them instead. You can reopen this screen later from **Options > Game files > Open** in the launcher (which saves preferences and restarts into setup) or by holding the app's icon and choosing **Game files**.
   - If no computer shows up, enter the address and the PIN by hand.
3. The app takes the UI mods first, then Forged Alliance's files, then FAF's. Both sides show transferred volume, speed and smoothed ETA. If the phone disconnects or closes, the computer shows a paused state. Keep the game open on the computer until the app says **Ready**; once the phone reports completion, sharing stops automatically and the computer shows a notification.

A phone that has the game files gets the UI mods alone: open **Options > Game files** (or hold the app's icon and choose **Game files**), then **PC / UI mods** and **UI mods only**. Re-importing from a computer checks existing files (size and archive structure) and transfers only missing or invalid ones, and **Game files** also includes a **Verify files** button beside **Play** to compare all FA and FAF files against the computer's share (missing files, size mismatches, and full archive CRC32) with one-tap **Repair**. Of FAF's packages it checks only the CRC32, as the computer may have another FAF version. A repair that breaks off goes on with the next transfer, and the page keeps naming the issues until then.

Without a computer, **Download from Steam** in the app gets Forged Alliance's files (about 8.5 GB) with a Steam account that owns the game. Sign in by scanning the QR code with Steam's app or opening its link on the same phone, or with the account's name and password, which you then confirm as Steam asks. The sign-in goes only to Steam and isn't kept, so a download that broke off asks for it again and then goes on where it stopped.

With Forged Alliance's files on the phone, FAF's need no computer: **Download FAF's files** gets them from FAF's servers, and **Update FAF's files** their newest version.

The phone and the computer must be on the same network. When Windows asks whether the game may use the network, allow it on private networks. Otherwise the phone can't reach the computer. Since Android 17 the phone asks too whether the app may reach devices on the local network: allow it, or choose it later in Android's settings under the app's permissions, **Nearby devices**.

The tab exists on Windows, Linux and macOS. The Android build has no tab, because there the phone is the other side.

## What it sends

| Name in the share | Taken from | Goes to on the phone |
|---|---|---|
| `fa/<folder>/...` | `gamedata`, `fonts`, `sounds`, `movies` and `maps` below `fa_path` | `fa/` |
| `faf/bin/init_faf.lua` | FAF's data folder | (not used, see below) |
| `faf/gamedata/<package>.nx2` | FAF's data folder, the ten packages FAF's init file mounts | `faf/gamedata/` (legacy `.faforever/` is migrated automatically) |
| `mods/<folder>/...` | the folders of the UI mods that are on when the sharing starts, without what starts with a dot | `shared-mods/`, then the player's mods |
| `mods/list.json` | made for the share: those mods' names, versions and UIDs, as a profile file (Options > Profile) without a profile | `shared-mods/` |

`fa_path` comes from the `fa_path.lua` beside FAF's `bin` folder. FAF's data folder is the one the game runs on (the folder above its init file).

The computer doesn't claim a FAF version. The app still asks FAF for its newest version and each package's size, as a download from FAF does. It takes a package from the computer only when the computer's copy has that size, and downloads every other package from FAF. The init file always comes from FAF. So the phone needs internet access for FAF's file list, but most bytes come over the local network.

The UI mods wait in `shared-mods/` until the game starts. The launcher then moves each folder to the player's mods, over an older one of its name, turns the listed mods on beside those that are on already, and says so in a notice, or in a dialog when one isn't on. Only UI mods are turned on. When a folder can't be moved, the older one stays. While a new folder takes its place, the older one is in `shared-mods.replaced/`, beside the transfer's folder, which the next transfer fills anew. A start that was cut off there leaves it, and the next one puts it back first.

An archive that doesn't open on the computer is left out, and the phone names it; the other files go in. One that replaces a file the verification found damaged is read whole first (CRC32), so a copy with the same damage doesn't go in. A FAF package like that comes from FAF's servers instead.

A mod that can't come along holds up nothing else. The computer leaves out one that it can't read, or that is an archive and so has no folder to give, and names it under **Start sharing**; the phone names one that it couldn't receive. The list still has such a mod, so the phone's launcher also names it as not installed. When the computer goes away during the mods, the transfer ends there, and the mods that were in whole are kept. An earlier transfer's that still wait give way only to a mod that is in whole.

A transfer that stops goes on where it stopped, also inside a file. While the app is open it tries Forged Alliance's files again by itself until nothing has come in for two minutes, so a phone that loses its Wi-Fi for a moment only pauses. A FAF package is tried twice more; once the computer can't give one, that package and the ones after it come from FAF. After a failure, or when the app was closed during a transfer, the dialog has the computer's address and PIN filled in: **Take files** goes on while the computer still shares. A share started again has a new PIN: the old one is refused as wrong, the app forgets the computer, and it is chosen again with the new PIN. A link's transfer goes on as it began, also when the link is opened again: with the computer's UI mods, or without them where it left them out. Otherwise the address and PIN are kept until both kinds of files are in, or **Cancel** is tapped.

## Protocol

The share borrows [LocalSend](https://github.com/localsend/localsend)'s protocol (v2) instead of its code. LocalSend is written in Dart and Rust, while the game and the app are C++ and Java. The share uses port **53318** for TCP and UDP (LocalSend's 53317 plus one), so LocalSend's own apps neither collide with the share nor list the computer.

- **Announcement.** Every second, UDP to LocalSend's multicast group `224.0.0.167:53318`, TTL 1, on every IPv4 network of the computer. The group is in `224.0.0.0/24` because some Android phones take multicast only there. Physical LAN adapters are prioritized over virtual or VPN adapters when picking the address shown in the QR code and UI. The payload is LocalSend's JSON: `alias` (the computer's name), `version` `"2.0"`, `deviceModel`, `deviceType` `"desktop"`, `fingerprint` (random for each start), `port`, `protocol` `"http"`, `download` `true`, `announce` `true`. The app holds a Wi-Fi multicast lock while its list is open.
- **`POST /api/localsend/v2/prepare-download?pin=<PIN>`** answers `401` without the right PIN. With it, the answer is `{"info": {...}, "sessionId": "<32 hex>", "files": {"<id>": {"id", "fileName", "size", "fileType"}}}`.
- **`GET /api/localsend/v2/download?sessionId=<id>&fileId=<id>`** sends the file with `200`. With `Range: bytes=N-`, it sends the rest from byte N with `206` and `Content-Range`. A range at or past the end gets `416`, an unknown session `403`, an unknown file `404`. A file sent whole leaves the connection open for the next request, for up to ten seconds and unless the request says `Connection: close`; every other answer ends it. The app takes eight files at a time. Most of the game's files are small, and over Wi-Fi a new connection for each takes longer than its bytes.
- **`POST /api/localsend/v2/plan?sessionId=<id>&bytes=<N>&files=<M>`** is sent by the app after checking existing files so the computer's progress bar and ETA reflect the actual bytes and files being transferred (instead of the whole share size). For a transfer that goes on, `bytes` leaves out what an earlier try brought: the computer counts what it sends in this session against it.
- **`POST /api/localsend/v2/done?sessionId=<id>`** is sent by the app when the transfer finishes; it marks the share complete and stops sharing automatically once no other session is open and every phone that took the app has asked for the files. A new session ends the older ones from its address that have no download running, as an app that failed or was closed doesn't say so; a download or a plan of an ended session opens it again.
- **`POST /api/localsend/v2/cancel?sessionId=<id>`** is sent by the app when the player cancels; it marks the transfer cancelled.
- **`GET /?pin=<PIN>`** is what the QR code (`http://<address>:53318/?pin=<PIN>`) opens. With the right PIN and a `Host` header it leads into the app by `intent://share?host=&port=&pin=&name=#Intent;scheme=scfare;package=dev.draiget.scfare;S.browser_fallback_url=...;end`. A browser whose `User-Agent` names Android gets it as a `302` redirect, which the browser follows into the app as the camera opened the address. Any other browser gets a page with the link. The fallback is this address with `&page`, the page; the browser opens it when the app isn't installed. When an APK is available on the computer, the fallback page also includes a **Download APK** link to `/apk?pin=<PIN>`.
- **`GET /apk?pin=<PIN>`** serves the Android APK (local file, cached copy, or downloaded from the latest GitHub release) behind the same PIN (`401` for a wrong or missing one, `429` after too many), with `Range: bytes=N-` support (`206` / `416`). The launcher tab starts with the **Android** button, then asks whether the APK is already installed; choosing **No** prepares the APK, shows its QR code (`http://<address>:53318/apk?pin=<PIN>`), and highlights **Transfer game files** once the full download finishes.

## Security

- Sharing is off until the player starts it on the computer. It stops after **15 minutes** in which no phone asks for anything or downloads a file. Only a connection that has shown the PIN or a session counts for that. It also stops once every phone has its files; one that took the app from the computer and has not asked for the files yet is waited for.
- After **five wrong PINs** from one address, that address gets `429` until sharing is started again, also with the right PIN. **Fifty wrong PINs** from all addresses together stop the share. The same wrong PIN again from one address counts once: a browser may still ask with the PIN of a share that has ended.
- One address may hold 6 connections at a time, or 28 once it has shown the PIN, and the share holds 32; one whose last answer is out no longer counts, and at most 64 threads serve them all. When all are taken, the oldest one without the PIN is closed for the new one, so strangers' connections don't keep a phone out. A request's head has ten seconds to arrive whole.
- Everything goes over plain HTTP on the local network, behind the PIN. The app therefore allows cleartext HTTP (`usesCleartextTraffic`). FAF's and GitHub's servers stay HTTPS.
- The share gives only the files listed above, by number, and the one APK at `/apk`. A request can't name a path.
- The app takes a link only while game files are missing, and leaves the computer's UI mods out when the phone has mods of its own, so a link can't replace what the phone has. It takes it only for an address on a local network: in the subnet of one of the phone's own networks, or in `10/8`, `172.16/12`, `192.168/16` or `169.254/16`. So a web page can't send the app to a server elsewhere.
- The PIN goes only to the computer that the dialog shows as selected when the player taps **Take files** or **Verify**, or that was scanned. When that one doesn't answer, the app names another one and its address, and sends it the PIN only after the player agrees: anyone on the network can announce a computer.
- A path in the share's list that leaves the folder it is for (`..`, a root, a backslash) isn't taken.

## Code

| Side | Where |
|---|---|
| Server, file list, announcements | `src/online/PhoneShare.h`, `.cpp`, `src/online/OwnNetworks.h`, `.cpp` |
| QR code (byte mode, level M, versions 1 to 9) | `src/online/QrCode.h`, `.cpp` |
| Launcher bindings `ScfaPhoneShare_Start`, `_Stop`, `_State`, `_Qr`, `_PrepareApk`, `_CancelApk`, `_ApkState` | `src/moho/app/LauncherPhoneShare.cpp` |
| Options tab | `data/scfa/modules/lua/ui/launcher/phonepage.lua` |
| Which UI mods go, and turning them on on the phone | `ForShare`, `TakeShared` in `data/scfa/modules/lua/ui/launcher/profilefile.lua` |
| Where a mounted mod is on the computer | `src/moho/app/ModFolder.h`, `.cpp` |
| Moving them to the player's mods | `src/moho/app/SharedMods.h`, `.cpp`, `FafLibrary_TakeSharedMods` in `src/moho/app/LauncherLibrary.cpp` |
| App: finding computers, the PIN, the download | `android/.../PcShare.java`, `QrScanActivity.java`, `RestartToSetupActivity.java`, `TransferStats.java`, `GameFiles.receive`, `GameFiles.receiveMods`, `GameFiles.verifyHomeAgainstOffer`, `FafFiles.download` |
| Tests | `tests/online/PhoneShareTests.cpp`, `tests/online/QrCodeTests.cpp` (`scfa_online_tests`), `tests/lua/LuaLauncherProfileFileTests.cpp` (`scfa_lua_tests`), `android/.../GameFilesStorageTest.java`, `GameFilesVerifyTest.java`, `FafFilesTest.java`, `PcShareTest.java`, `TransferStatsTest.java` |
