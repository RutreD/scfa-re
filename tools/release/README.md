# Nightly releases

The [Nightly release workflow](../../.github/workflows/nightly-release.yml) publishes master's head as the latest release when that night's [Replay parity](../parity-data/README.md) run has new desyncs in at most 5 % of the replays it played, and the newest [Shipped tests](../../.github/workflows/shipped-tests.yml) on master passed. Replay parity takes about 5 h 30 min. Its nightly schedule is off, so no nightly is published by itself now: a release is built by starting this workflow by hand (`publish` ticked, `parity_run` naming a parity run).

| Job | What it does |
|---|---|
| `plan` | The tag: the UTC year and month, the month's next number and `-nightly`, for example `2026.11.001-nightly`, a real release being the same without `-nightly`. Releases and nightlies share the numbers, which go back to 001 each month and always have at least three digits, so a number can't be read as a day. The newest release or nightly the commit descends from, for the change list; one made on a branch of its own, with only its changelog on top of a commit of master, counts for what comes after that commit. It builds nothing when that tag's release already exists, as master did not move |
| `fa-lua` | Runs [tools/fa-lua/Refresh.cmake](../fa-lua/Refresh.cmake) on a fresh clone of FAForever/fa, so `scfa-lua.nx2` is made for FAF's files of that night; `build` and `build-linux` pack it from this job's files, which they keep outside `data/fa-lua` (`SCFA_FA_LUA_DIR`): a replaced tracked file would make the exe `-dirty`. The summary lists what differs from the commit's `data/fa-lua`. A merge conflict leaves that file out (exit code 3); any other failure leaves the commit's data in place |
| `build` | Calls `scfa package game --target windows-x64` and `windows-x86` ([docs/development/BUILDING.md](../../docs/development/BUILDING.md#the-game-that-people-download)), which builds `main_x64.exe` and `main.exe` with clang-cl and zips each: exe, pdb, the DXC DLLs, in the x64 one `server_x64.exe` and `scfa-faf-wrap.exe` ([with which FAF's client starts the engine](../../docs/network/LEGACY_GPGNET.md)), `scfa-lua.nx2` (FAF interface Lua we ship until FAF releases it, [docs/reference/SWITCHES.md](../../docs/reference/SWITCHES.md#faf-lua-fixes-scfa-luanx2)) and `INSTALL.txt` ([x64](INSTALL_x64.txt), [x86](INSTALL_x86.txt)). The exe reports the nightly tag as its version. The engine's own data is inside the exe, not beside it (issue #700): `scfa.nx2`, packed from `data/scfa` and the interface's typeface and logo, which `scfa-ui.nx2` holds in a development build, as [cmake/ScfaDataArchive.cmake](../../cmake/ScfaDataArchive.cmake) says. FAF Develop takes the exe alone |
| `build-linux` | Calls `scfa package game --target linux-x64` in a container of the row `LINUX image` of [`tools.cmake`](../../cmake/settings/tools.cmake) with the pinned toolchain ([tools/linux/toolchain.sh](../linux/toolchain.sh)). It builds the native Linux engine (`scfa_client`) and its server and packs it with [linux/package.sh](linux/package.sh): `ForgedAlliance`, `server`, the DXC libraries, `scfa/`, `scfa-lua.nx2`, `scfa-ui.nx2`, [scfa-launch](linux/scfa-launch), the picture of setup's menu and desktop entries (`scfa-re.png`) and `INSTALL.txt` ([Linux](INSTALL_linux-x64.txt)). The package needs the glibc of the row `LINUX oldest-glibc`; the step fails when anything in it needs a newer one (issue #394) |
| `build-android` | Calls `scfa package game --target android-arm64`, which builds the Android client (`libscfa_client.so`, arm64, the pinned NDK) and packs it into the app with Gradle (`android/`), as `scfa-engine-<tag>-android-arm64.apk`. The job then signs the APK with the project's release key, so each release installs over the one before; the job checks that its certificate is that key's. The key is three repository secrets: `SCFA_ANDROID_KEYSTORE_BASE64` (the PKCS12 keystore as base64, written to a file for the build), `SCFA_ANDROID_KEYSTORE_PASSWORD` and `SCFA_ANDROID_KEY_PASSWORD`; the key's alias, `scfa`, is set in the workflow, as a secret would mask every "scfa" in the log ([build.gradle.kts](../../android/app/build.gradle.kts)). Without them the release goes out without the APK, with a warning |
| `build-macos` | Calls `scfa package game --target macos-arm64` on GitHub's own Mac, so a release needs nobody with a Mac. [The Mac app](#the-mac-app) says how it is signed. When this job fails, the release goes out without the app, its notes say so and the run is marked as failed |
| `check-linux` | Loads that package in the plain container images of the Linuxes that its script names ([linux/check-package.sh](linux/check-package.sh)); the release waits for it |
| `release` | Checks that every package's program reports the tag as its version, so a `-dirty` build is never signed or published ([Release.cmake](Release.cmake), `version`; the builds check it too, with `SCFA_EXPECT_VERSION`). Checks that each Windows exe carries the commit's `data/scfa` and the interface's typeface, and that its package has no loose `scfa\` or `scfa-ui.nx2`, which only a development build would use (`embedded-data`). Writes the notes (`notes`, [check/ReleaseNotes.h](check/ReleaseNotes.h)): what changed, links to every commit since the previous release or nightly, the parity counts and the checksums; and `player-notes.md`, the notes for players (below); for FAF Develop also `faf-notes.json` and `faf-notes.md` ([Notes for FAF](#notes-for-faf)). Publishes them with the zips and the two exes on their own as a full release marked as the latest, so the repository's release link and `/releases/latest` point at it |

## release.json and its signature

Every release also carries `release.json` ([check/Manifest.h](check/Manifest.h)): each file with its SHA-256, which file is the package for which system (`windows-x64`, `windows-x86`, `linux-x64`, and `android-arm64` for the APK, which the phone's own installer installs) and which is the setup for Windows and Linux, and the FAF game versions:

| Field | What |
|---|---|
| `channel` | `nightly` for a nightly, `release` for a release, or `faf-develop` for a release started with `faf_develop` ticked: the one chosen for FAF Develop, which FAF's deploy job requires. A nightly can't be marked |
| `faf_game_versions.tested` | the game version this release's own parity run played (the parity plan's `game_version`, from its corpus), with that run's counts under `parity` |
| `faf_game_versions.replay_checked` | the game versions this commit's replay checks cover: one per corpus in [tools/parity-data/corpus](../parity-data/corpus). The exe has the same list built in (`GetEngineInfo().TestedGameVersions`, the version resource's `FafTestedGameVersions`, the log's second line) |
| `faf_game_versions.oldest`, `latest` | the game versions whose engine patches the engine carries (`src/moho/sim/FafGameVersionNumber.h`) |

The notes say the same in one line ("Tested on FAF game version …"). The release job signs `release.json` with the project's Ed25519 key, the repository secret `RELEASE_SIGNING_KEY` ([tools/release-sign](../release-sign)), and publishes the 64-byte signature as `release.json.sig`. The public key is [release-signing.pub.pem](release-signing.pub.pem), compiled once into the game, setup and the signing tool (`src/update/ReleaseSigning.h`); `scfa_setup_tests` checks that the PEM file and the compiled key agree. Without the secret the release goes out unsigned, with a warning, and then neither the game nor setup installs it. The workflow [Sign a release](../../.github/workflows/sign-release.yml) adds a missing signature (`gh workflow run sign-release.yml -f tag=<tag> -f run_id=<the Nightly release run that built it>`), as long as that run's artifacts are there: 7 days.

The game updates itself only from a signed release: with "Update automatically" on (the default) the launcher downloads the newest release's package and setup, checks the signature and each SHA-256, and starts that setup, which waits for the game to close, installs it with its undo, and starts the game again when the player chose Restart now (`src/moho/app/LauncherUpdates.cpp`, `data/scfa/modules/lua/ui/launcher/updates.lua`). The Android app only says that a release is out and opens its APK in the phone's browser, and Android takes it over the app when it is signed with the same key. A development build never installs a release over itself. Setup checks a release's `release.json` too when the release has one.

[check/ParityGate.h](check/ParityGate.h) decides from the parity report: it divides the new desyncs (a `desync` verdict that the expected file doesn't list) by the replays that reached a checksum verdict (`pass`, `desync`, `expected-desync`), and cancels the release when that is more than 5 %, or when no replay reached one. Crashes, timeouts and other failures don't count. A release published with new failures says so in its notes and names them ([check/ReleaseNotes.h](check/ReleaseNotes.h)). A parity run that failed publishes nothing, and neither does a parity run started by hand, which may have played any commit or set.

The `plan` job also asks how the newest finished Shipped tests on master ended ([shipped-form.js](../../.github/scripts/shipped-form.js), `release`): all tests on the code that people download. When they failed, never came to an end or are more than 7 days old, a release that starts by itself is not published. One started by hand goes on, and the run's summary says how the tests stand. It also says how many commits of the release those tests did not see.

## Notes for players

Every release and nightly carries `player-notes.md`: one line for each `Player-Note:` trailer of the commits since the previous one, or a line saying there are none. FAF Develop's changelog in the game's lobby shows it (issue #323), so a note says in a player's words what changed for them, and most commits have none. The trailer goes in the commit message's last paragraph, one per line:

```
feat(render): Direct3D 12 and Vulkan decode textures with DirectXTex when d3dx11_43.dll is missing (#318)

Players without the DirectX End-User Runtime of June 2010 ...

Player-Note: Direct3D 12 and Vulkan work without installing the DirectX runtime.
```

## The Mac app

`scfa-engine-<tag>-macos-arm64.zip` is made on the row `MACOS runner` with the Xcode whose compiler the project pins ([ScfaXcode.cmake](../../cmake/ScfaXcode.cmake)). [check-app.sh](macos/check-app.sh) unpacks nothing itself: it gets the app as it came out of the finished archive, looks whether each program and library is for arm64 and the oldest macOS alone and finds its libraries on another Mac, and starts the server and the installer in it.

| | Without a Developer ID | With one |
|---|---|---|
| Signature | for no one in particular (`codesign --sign -`) | the project's, [checked by Apple](https://developer.apple.com/documentation/security/notarizing-macos-software-before-distribution) ([sign.sh](macos/sign.sh)) |
| A player opens it | once through **System Settings**, as the notes and [docs/playing/MACOS.md](../../docs/playing/MACOS.md#opening-it-the-first-time) say | like any other app; the notes leave that out by themselves |

A Developer ID needs an account in Apple's Developer Program, which only the project's owner can open (#272). These five repository secrets then switch it on. When the first or the third is there and another is missing, the job fails:

| Secret | What |
|---|---|
| `SCFA_MACOS_CERTIFICATE_BASE64` | the certificate **Developer ID Application** with its private key, exported from Keychain Access as a `.p12` file, as base64 |
| `SCFA_MACOS_CERTIFICATE_PASSWORD` | the password of that file |
| `SCFA_MACOS_NOTARY_KEY_BASE64` | a team key of App Store Connect for notarization, the `.p8` file as base64 |
| `SCFA_MACOS_NOTARY_KEY_ID` | the ID of that key |
| `SCFA_MACOS_NOTARY_ISSUER` | its issuer ID |

This way has not been run with a real certificate yet.

## Notes for FAF

FAF's changelog takes the engine's notes from the releases of FAF's mirror (FAForever/scfa-re), through FAF's changelog generator (issue #712). A release marked for FAF Develop (`faf_develop`) therefore carries its notes for FAF as `faf-notes.json` and `faf-notes.md`, which the mirror's release puts in its text and attaches. They hold two parts:

- **Summary:** a few lines for FAF's players, under the categories of FAF's changelog (Bug Fixes, Balance, Features, Graphics, AI, Performance, Other Changes). FAF's changelog shows these.
- **All changes:** every note since the previous release sent to FAF, under our headings. FAF's changelog links to it.

Both leave out what FAF's players don't get: FAF ships the Windows exe alone, started by its own client with the lobby from FAF's own Lua. So notes whose commit scope is our launcher, lobby, servers or another system, or whose text names one of them, stay out, and so do commits that change only our copy of FAF's Lua fixes (`data/fa-lua`), which FAF's build doesn't carry ([check/FafNotes.cpp](check/FafNotes.cpp), `kOtherScopes`, `kOtherWords` and `kOurLuaFixes`).

1. **Draft:** `cmake -P tools/release/Release.cmake faf-draft` writes `tools/release/faf/<next tag>.md` from the `Player-Note:` lines since the previous release that has such a file, or that carries `faf-notes.json` (it asks `gh`). Add `tag=<tag>`, `previous=<tag>`, `sha=<commit>` or `out=<file>` for others, `print` to only read it, `force` to write it again. It works on Windows too. Its summary starts as every note under FAF's categories.
2. **Cut** the summary down to the few lines FAF's players should read, and check that the full list holds nothing FAF doesn't get. Commit it with the release's changelog.
3. **Start** the release with `faf_develop` ticked as well. The `plan` job stops when the file is missing, unless `auto_changelog` is ticked, in which case the uncut draft goes out.

`cmake -P tools/release/Release.cmake faf-notes tag=<tag> in=<file> out=<faf-notes.json> markdown=<faf-notes.md>` checks the file (a summary heading must be one of FAF's categories) and writes both files; the release job runs it.

## Retries

A desync never fails a parity run: the report lists it. So a failed job in the nightly is CI's own, such as a lost runner, a timeout or a download error. The run's `retry` job then starts the [Nightly retry workflow](../../.github/workflows/nightly-retry.yml), which waits for the run to end and re-runs its failed jobs. Nightly release does the same when one of its jobs fails. A run gets three attempts at most.

GitHub starts no workflow from what the workflow token does, so a parity run that Nightly retry re-ran doesn't start Nightly release when it ends. Its `release` job starts it instead, with `publish` and `parity_run`, and only when the report passes the same gate. A re-run started by a person starts Nightly release as a first attempt does.

Started by hand, the workflow builds the commit and writes the notes as artifacts. It publishes only with `publish` ticked, and such a build has passed no parity run, as its notes say. Give `parity_run` to report a run in the notes, with any new failures named, and `note` for a line of your own, such as what was fixed after that run.

## Releases

A release is started by hand like a nightly, with `release` ticked as well: its tag is the month's next number without `-nightly` (`2026.11.014`), its title `2026.11.014 x64\Linux`. Before starting it, commit its changelog to master as `docs/changelog/data/<tag>.json`: what changed since the previous release, written for players and testers, grouped by what they notice, each entry with its type (new, changed, faster, fixed, removed). [docs/changelog](../../docs/changelog/README.md) shows every version's; [tools/docs/changelog.py](../docs/changelog.py) makes the pages from the data. The notes put the entries on top, each with a badge for its type, then links to the release's page in the changelog, where each entry has its commit, and to every commit since the release or nightly before, then the parity run; the `plan` job stops when the file is missing. The number is counted when the run starts, so name the file after the number the next nightly would take.

### A release in three steps

The changelog is drafted from the commits, so a release needs only a read-through:

1. **Draft:** `python tools/docs/changelog.py draft` writes `docs/changelog/data/<next tag>.json` and its page, `docs/changelog/<next tag>.md`, from the `Player-Note:` lines since the previous release. Each note goes under the heading players read (Speed, Gameplay, Interface, Launcher, Replays, Graphics, Sound, Network, Crash and desync reports, Linux, macOS and Android, Other changes; `HEADINGS` in [changelog.py](../docs/changelog.py) maps commit scopes to them) with the type of its commit: `feat` new, `fix` fixed, `perf` faster, or the type the note itself opens with ([CONTRIBUTING.md](../../CONTRIBUTING.md#player-notes)). A repeated note is listed once and `Player-Note: none` is left out. The draft also lists the release's new Lua functions, read from the source ([lua_api.py](../docs/lua_api.py)); `python tools/docs/lua_api.py release <tag>` then marks them as new in that release in [docs/reference](../../docs/reference/README.md), to commit with the data file.
2. **Read and edit** the data file: merge notes that say the same thing, move a note to a better area, correct a type, put the biggest change first, and add a `summary` line for the list of versions. An entry's `commits` (a list of hashes; the draft fills in the commit each note came from) become its links on the page: keep the hashes of the notes you merge. `python tools/docs/changelog.py render` writes the pages again; commit the data file and the pages to master.
3. **Start** Nightly release with `release` and `publish` ticked (`gh workflow run nightly-release.yml -f ref=master -f release=true -f publish=true`, optionally `-f parity_run=<run id>`).

For a fast release with no read-through, tick `auto_changelog` as well and skip steps 1 and 2: the notes then use the same entries, made in the run. A nightly's notes list them the same way, since the nightly or release before it. The launcher shows a release's notes in "What's new", with each badge as its word in brackets, so the entries are what players read.

When master has moved on too far since the parity run, release the commit that was tested: make a branch named `release/<tag>` at that commit, commit the changelog there, push it and start the workflow with the hash of that commit as `ref`. The branch only brings the commit to GitHub. Don't push the tag yourself: the workflow makes it, and publishes nothing for a commit that already has one. After publishing, the workflow deletes the branch, as the tag holds the commit from then on; it stays, with a warning, when it holds anything newer than the release. Then cherry-pick the changelog commit to master.

Nightly tags and releases stay until someone deletes them; nothing removes old ones.

## The version a build shows

A clean build of a commit tagged `YYYY.MM.NNN` or `YYYY.MM.NNN-nightly` shows that tag in the label players see, in the lobby and on the F11 panel: `scfa-re, Draiget & contributors, build 2026.11.001 x64`. If a commit has both, the release wins. Any other build shows the newest such number in its history and then its commit, `2026.11.007-550a314` for a build made after `2026.11.007-nightly`, with `-dirty` after it when tracked files had local edits; a build with no such tag in its history shows the commit alone. So tag a real release before building it, and pick the month's next number, counting nightlies. The older `v1.1.2` and `2026.05.11.001-nightly` tags stay as they are and are not shown this way.
