#!/bin/bash
# The macOS app's program (Contents/MacOS/ForgedAlliance, cmake/ScfaMacosApp.cmake): what runs when "Forged Alliance
# (scfa-re)" is opened. It does what tools/release/linux/scfa-launch does on Linux, with dialogs instead of a terminal:
#
#   1. Finds Forged Alliance: the folder chosen before, FAF's fa_path.lua, ~/Games/scfa/ForgedAlliance, Steam, and
#      Steam or GOG inside a CrossOver or Whisky bottle; else it asks for the folder, or downloads the game from Steam
#      with the app's scfa-re-setup in a Terminal window.
#   2. The first time, downloads FAF's game files with the app's scfa-re-setup after a FAF sign-in in the browser
#      (setup keeps the sign-in, so the game starts signed in, and writes FAF's fa_path.lua as FAF's client would).
#   3. Puts FAF's init files next to a fa_path.lua of its own naming those folders, in ~/Library/Caches/scfa-re/init
#      (this script never edits FAF's), and becomes the game in this process, so the Dock shows the app's icon.
#
# Settings: ~/Library/Application Support/scfa-re/app.conf, plain NAME=value lines (FA, FAF, ARGS), read, never run.
# ARGS are the game's switches, split at spaces (default: /windowed 2048 1280). Delete the file to choose again.
# Logs: ~/Library/Logs/scfa-re/launcher.log (this script and setup) and game.log (the game's /log).
# macOS runs this with its own bash 3.2: no bash 4 features here.
set -u

here="$(cd "$(dirname "$0")" && pwd -P)"
title="Forged Alliance (scfa-re)"

# A dialog (osascript; texts go in as arguments, never into the script).
alert() {
  osascript - "$title" "$1" << 'OSA' > /dev/null 2>&1
on run argv
  display dialog (item 2 of argv) with title (item 1 of argv) buttons {"OK"} default button "OK" with icon caution
end run
OSA
}

# The first matching Lua `name = "value"` line in FAF's fa_path.lua, if the file exists.
lua_value() {
  local values
  values="$(sed -n "s/^[[:space:]]*$1[[:space:]]*=[[:space:]]*\"\\(.*\\)\"[[:space:]]*\$/\\1/p" "$2" 2> /dev/null)"
  printf '%s\n' "${values%%$'\n'*}"
}

# A start from FAF's client that the app can't play: the client shows its player nothing but the exit code.
refuse() {
  echo "error: $1" >&2
  alert "$1"
  exit 1
}

# FAF's Java client puts its managed exe first. It has already prepared the game and chosen the log and ICE port.
# The engine resolves a relative /init beside itself, so give it the full path to FAF's copy.
if [[ ${1-} == /*/ForgedAlliance.exe ]]; then
  bin="${1%/*}"
  if [[ ${2-} != /init || ${3-} != init.lua || ! -r "$bin/init.lua" || ! -r "$bin/../fa_path.lua" ]]; then
    refuse "The app can't play this start from FAF Client: it expects /init init.lua and FAF's game files in $bin."
  fi
  mod="$(lua_value GameType "$bin/../fa_path.lua")"
  version="$(lua_value GameVersion "$bin/../fa_path.lua")"
  if [[ $mod != faf || ! $version =~ ^[0-9]+$ ||
    ",@SCFA_APP_GAME_VERSIONS@," != *",$version,"* ]]; then
    refuse "This version of the app can't play this game (${mod:-unknown} ${version:-unknown}). It plays standard FAF on the \
game versions it was tested with: after a FAF update, look for a newer version of the app. To play without the app, \
restore the previous command in FAF Client's settings."
  fi
  shift 3
  cd "$bin" || exit 1
  exec "$here/scfa_client" /init "$bin/init.lua" "$@"
fi

support="$HOME/Library/Application Support/scfa-re"
conf="$support/app.conf"
init="$HOME/Library/Caches/scfa-re/init"
logs="$HOME/Library/Logs/scfa-re"
mkdir -p "$support" "$init/bin" "$logs"
exec >>"$logs/launcher.log" 2>&1
echo "== $(date '+%Y-%m-%d %H:%M:%S') $here"

# --- More dialogs, as alert above ------------------------------------------
confirm() { # $1 text, $2 the button that goes on; true when it is clicked
  osascript - "$title" "$1" "$2" <<'OSA' >/dev/null 2>&1
on run argv
  display dialog (item 2 of argv) with title (item 1 of argv) buttons {"Quit", item 3 of argv} default button 2 cancel button 1
end run
OSA
}
choose_folder() {
  osascript - "$1" <<'OSA' 2>/dev/null
on run argv
  POSIX path of (choose folder with prompt (item 1 of argv))
end run
OSA
}
game_source() { # which button the player clicks: "Quit", "Choose folder" or "Download from Steam"
  osascript - "$title" "$1" << 'OSA' 2> /dev/null
on run argv
  button returned of (display dialog (item 2 of argv) with title (item 1 of argv) buttons {"Quit", "Choose folder", "Download from Steam"} default button 2)
end run
OSA
}
# Setup in a Terminal window, as its sign-in to Steam shows a QR code there or takes the account's name and password.
steam_in_terminal() {
  {
    echo '#!/bin/bash'
    printf 'if %q --steam --faf-data %q; then\n' "$here/scfa-re-setup" "$faf"
    printf '  printf "\\n%%s\\n" %q\n' "Forged Alliance is ready. Open $title again to play."
    echo 'fi'
  } > "$support/steam.command"
  chmod +x "$support/steam.command"
  open -a Terminal "$support/steam.command"
}
notify() {
  osascript - "$title" "$1" <<'OSA' >/dev/null 2>&1
on run argv
  display notification (item 2 of argv) with title (item 1 of argv)
end run
OSA
}
fail() {
  echo "error: $1"
  alert "$1"$'\n\nDetails: ~/Library/Logs/scfa-re/launcher.log'
  exit 1
}

# --- Small readers ------------------------------------------------------------------------------------------------
conf_value() { [ -f "$conf" ] && sed -n "s/^$1=//p" "$conf" | head -n 1; }
lua_string() { printf '"%s"' "$(printf '%s' "$1" | sed 's/\\/\\\\/g; s/"/\\"/g')"; }
fa_ok() { [ -n "$1" ] && [ -f "$1/gamedata/units.scd" ]; }
faf_ok() {
  # setup's mark of a download that didn't finish (tools/setup/Setup.h, kUnfinishedName)
  [ -f "$1/bin/init_faf.lua" ] && [ ! -e "$1/.scfa-re-setup-downloading" ] && ls "$1"/gamedata/*.nx2 >/dev/null 2>&1
}

fa="$(conf_value FA)"
faf="$(conf_value FAF)"
args_text="$(conf_value ARGS)"
[ -n "$faf" ] || faf="$HOME/.faforever"
[ -f "$conf" ] && grep -q '^ARGS=' "$conf" || args_text="/windowed 2048 1280"

# --- Forged Alliance --------------------------------------------------------------------------------------------------
if ! fa_ok "$fa"; then
  fa=""
  candidates=("$(lua_value fa_path "$faf/fa_path.lua")"
    "$HOME/Games/scfa/ForgedAlliance"
    "$HOME/Library/Application Support/Steam/steamapps/common/Supreme Commander Forged Alliance")
  for bottle in "$HOME/Library/Application Support/CrossOver/Bottles"/* \
                "$HOME/Library/Containers/com.isaacmarovitz.Whisky/Bottles"/*; do
    [ -d "$bottle/drive_c" ] || continue
    candidates+=("$bottle/drive_c/Program Files (x86)/Steam/steamapps/common/Supreme Commander Forged Alliance"
                 "$bottle/drive_c/GOG Games/Supreme Commander Forged Alliance"
                 "$bottle/drive_c/Program Files (x86)/GOG Galaxy/Games/Supreme Commander Forged Alliance")
  done
  for candidate in "${candidates[@]}"; do
    if fa_ok "$candidate"; then
      fa="$candidate"
      break
    fi
  done
  if ! fa_ok "$fa"; then
    case "$(game_source "Forged Alliance's files aren't on this Mac.

If you have a copy of the game's folder, choose it. If you own the game on Steam, they can be downloaded (about 8.5 GB): a Terminal window opens for the sign-in to Steam. Open the app again when it says that the game is ready.")" in
      "Choose folder") ;;
      "Download from Steam")
        steam_in_terminal || fail "Terminal couldn't be opened for the download from Steam."
        exit 0
        ;;
      *) exit 0 ;;
    esac
  fi
fi
while ! fa_ok "$fa"; do
  [ -n "$fa" ] && alert "That folder isn't Forged Alliance: it has no gamedata/units.scd. Choose the folder that holds gamedata, fonts and sounds."
  fa="$(choose_folder "Choose your Supreme Commander: Forged Alliance folder (the one with gamedata, fonts and sounds):")"
  [ -n "$fa" ] || exit 0
  fa="${fa%/}"
done
fa="$(cd "$fa" && pwd -P)"
echo "Forged Alliance: $fa"

# --- FAF's game files ---------------------------------------------------------------------------------------------
if ! faf_ok "$faf"; then
  confirm "The game needs Forged Alliance Forever's game files (about 1 GB, once).

Your browser will open FAF's sign-in page with a code filled in: sign in with your FAF account and approve it. A notification says when the download is done, and the game starts." "Sign in and download" || exit 0
  out="$logs/setup.out"
  : >"$out"
  "$here/scfa-re-setup" -y --fa-dir "$fa" --faf-data "$faf" >"$out" 2>&1 &
  setup=$!
  told=""
  while kill -0 "$setup" 2>/dev/null; do
    code="$(sed -n 's/.*approve the code \([^:]*\):.*/\1/p' "$out" | head -n 1)"
    if [ -n "$code" ] && [ -z "$told" ]; then
      notify "Sign in to FAF in your browser and approve the code $code."
      told=1
    fi
    sleep 1
  done
  wait "$setup"
  status=$?
  cat "$out"
  [ "$status" -eq 0 ] || fail "FAF's game files couldn't be downloaded: $(grep -m 1 '^error:' "$out" || tail -n 1 "$out")"
  faf_ok "$faf" || fail "FAF's game files are still missing in $faf."
  notify "FAF's game files are ready."
fi
echo "FAF data: $faf"
printf 'FA=%s\nFAF=%s\nARGS=%s\n' "$fa" "$faf" "$args_text" >"$conf"

# --- The init folder (as scfa-launch makes it) ------------------------------------------------------------------------
# Every featured mod's init file: the launcher starts the game again on the one a game needs.
cp -f "$faf"/bin/init_*.lua "$init/bin/" || fail "FAF's init files couldn't be copied from $faf/bin."
vault="$(lua_value custom_vault_path "$faf/fa_path.lua")"
{
  echo "-- Written by the app at each start; FAF's own is $faf/fa_path.lua"
  echo "fa_path = $(lua_string "$fa")"
  [ -n "$vault" ] && [ -d "$vault" ] && echo "custom_vault_path = $(lua_string "$vault")"
  # The rest of FAF's (GameType, GameVersion, ...), which init_faf.lua may read.
  [ -f "$faf/fa_path.lua" ] && grep -vE '^[[:space:]]*(fa_path|custom_vault_path)[[:space:]]*=' "$faf/fa_path.lua" | tr -d '\r'
} >"$init/fa_path.lua.new"
mv -f "$init/fa_path.lua.new" "$init/fa_path.lua"
ln -sfn "$faf/gamedata" "$init/gamedata"
# Co-op's movies and voices, which its init file mounts from beside the bin folder.
if [ -d "$faf/movies" ]; then ln -sfn "$faf/movies" "$init/movies"; else rm -f "$init/movies"; fi

# --- The game, in this process ----------------------------------------------------------------------------------------
read -r -a switches <<<"$args_text"
passed=()
for arg in "$@"; do
  case "$arg" in -psn_*) ;; *) passed+=("$arg") ;; esac # Finder's process serial number, from older macOS
done
echo "start: scfa_client /init $init/bin/init_faf.lua /log $logs/game.log ${switches[*]-} ${passed[*]-}"
# The engine finds its own files beside its program, whatever the current folder. A program inside an app writes its
# crash reports to the current folder (ReportFolderOf in src/scfa/core/diagnostics/CrashReport.h), as a file more would
# break the app's signature.
cd "$logs" || fail "can't enter $logs"
exec "$here/scfa_client" /init "$init/bin/init_faf.lua" /log "$logs/game.log" \
  ${switches[@]+"${switches[@]}"} ${passed[@]+"${passed[@]}"}
