#!/bin/bash
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
repo=$(cd "$here/.." && pwd)
tool="$repo/tools/theme-kde.py"
base=$(mktemp -d)
trap 'rm -rf "$base"' EXIT
fail=0
pass() { echo "ok   $1"; }
bad() { echo "FAIL $1"; fail=1; }
check() { if eval "$2"; then pass "$1"; else bad "$1"; fi; }

setup_env() {
  local n=$1
  E="$base/$n"
  export HOME="$E/home" XDG_CONFIG_HOME="$E/config" XDG_DATA_HOME="$E/data" XDG_STATE_HOME="$E/state"
  export XDG_DATA_DIRS="$E/sys"
  mkdir -p "$HOME" "$XDG_CONFIG_HOME" "$XDG_DATA_HOME" "$XDG_STATE_HOME" "$E/sys"
  STATE="$XDG_STATE_HOME/klass/theme-kde.json"
  CFG="$XDG_CONFIG_HOME/kdeglobals"
}

make_mini_papirus() {
  local pack="$XDG_DATA_HOME/icons/$1"
  local d="$pack/48x48/places"
  mkdir -p "$d" "$pack"
  printf '[Icon Theme]\nName=%s\nInherits=breeze,hicolor\nFollowsColorScheme=true\n' "$1" > "$pack/index.theme"
  for n in folder-blue.svg folder-blue-download.svg folder-blue-image-people.svg folder-bluegrey-download.svg folder-red.svg user-blue-home.svg; do
    cat > "$d/$n" <<'SVG'
<svg xmlns="http://www.w3.org/2000/svg" width="48" height="48"><path style="fill:#4877b1" d="M0 0"/><rect style="fill:#5294e2" width="40" height="26"/><path style="fill:#1d344f" d="M1 1"/><rect style="fill:#ffffff"/><rect style="fill:#e4e4e4"/></svg>
SVG
  done
  ln -s folder-blue.svg "$d/folder.svg"
  ln -s user-blue-home.svg "$d/user-home.svg"
  ln -s folder-blue-download.svg "$d/folder-download.svg"
  ln -s folder-blue-download.svg "$d/folder-blue-downloads.svg"
  ln -s folder-blue-image-people.svg "$d/folder-public.svg"
  ln -s folder-bluegrey-download.svg "$d/folder-grey-alias.svg"
  ln -s folder-red.svg "$d/folder-red-alias.svg"
  mkdir -p "$pack/96x96"
  ln -s ../48x48/places "$pack/96x96/places"
}

make_mini_breeze() {
  local name=$1
  mkdir -p "$XDG_DATA_DIRS/icons/$name"
  printf '[Icon Theme]\nName=%s\nFollowsColorScheme=true\n' "$name" > "$XDG_DATA_DIRS/icons/$name/index.theme"
}

# ---- accent: existing value restored, other keys preserved ----
setup_env accent1
mkdir -p "$XDG_CONFIG_HOME"
printf '[General]\nAccentColor=10,20,30\nColorScheme=klass-opaque\n\n[KDE]\nFoo=bar\n' > "$CFG"
python3 "$tool" --glass on --active 73,205,255 --lightness 0 --no-icons --no-notify
new=$(sed -n 's/^AccentColor=//p' "$CFG")
check "accent written rgb format" '[[ "$new" =~ ^[0-9]+,[0-9]+,[0-9]+$ ]]'
check "accent changed from old" '[ "$new" != "10,20,30" ]'
check "other key preserved" 'grep -q "^Foo=bar$" "$CFG"'
check "scheme key preserved" 'grep -q "^ColorScheme=klass-opaque$" "$CFG"'
check "state file created" '[ -f "$STATE" ]'
before=$(sha256sum "$CFG" "$STATE")
python3 "$tool" --glass on --active 73,205,255 --lightness 0 --no-icons --no-notify
after=$(sha256sum "$CFG" "$STATE")
check "idempotent apply leaves config/state unchanged" '[ "$before" = "$after" ]'
python3 "$tool" --glass on --active 73,205,255 --lightness 100 --no-icons --no-notify
light=$(sed -n 's/^AccentColor=//p' "$CFG")
check "light accent differs" '[ "$light" != "$new" ]'
python3 "$tool" --restore --no-notify
check "restore puts previous accent back" '[ "$(sed -n "s/^AccentColor=//p" "$CFG")" = "10,20,30" ]'
check "restore keeps other keys" 'grep -q "^Foo=bar$" "$CFG"'
check "restore removes state file" '[ ! -e "$STATE" ]'

# ---- accent: originally absent key -> deleted on restore ----
setup_env accent2
mkdir -p "$XDG_CONFIG_HOME"
printf '[General]\nColorScheme=klass\n' > "$CFG"
python3 "$tool" --glass off --active 176,114,0 --lightness 100 --no-icons --no-notify
check "accent applied when absent" 'grep -q "^AccentColor=" "$CFG"'
python3 "$tool" --restore-all --no-notify
check "restore deletes absent-original key" '! grep -q "^AccentColor=" "$CFG"'
check "existing file kept when other keys remain" '[ -f "$CFG" ] && grep -q "^ColorScheme=klass$" "$CFG"'

# ---- accent: originally absent file -> removed on restore ----
setup_env accent3
python3 "$tool" --glass off --active 116,122,0 --lightness 50 --no-icons --no-notify
check "created config for accent" '[ -f "$CFG" ]'
python3 "$tool" --restore --no-notify
check "restore removes created empty config" '[ ! -e "$CFG" ]'

# ---- icons: Papirus family/variants + recolor + idempotence + restore ----
setup_env icons1
make_mini_breeze breeze; make_mini_breeze breeze-dark
for p in Papirus Papirus-Dark Papirus-Light; do make_mini_papirus "$p"; done
printf '[General]\nColorScheme=klass\n\n[Icons]\nTheme=Papirus-Light\n' > "$CFG"
python3 "$tool" --glass on --active 73,205,255 --lightness 0 --no-notify
check "dark selects Papirus-Dark (family preserved)" '[ "$(sed -n "s/^Theme=//p" "$CFG")" = "Papirus-Dark" ]'
P="$XDG_DATA_HOME/icons/Papirus-Dark/48x48/places"
check "folder.svg points to generated accent" '[ "$(readlink "$P/folder.svg")" = "folder-klass-accent.svg" ]'
check "user-home points to generated accent" '[ "$(readlink "$P/user-home.svg")" = "user-klass-accent-home.svg" ]'
check "folder-download points to generated accent" '[ "$(readlink "$P/folder-download.svg")" = "folder-klass-accent-download.svg" ]'
check "folder-public alias handled consistently" '[ "$(readlink "$P/folder-public.svg")" = "folder-klass-accent-image-people.svg" ]'
check "blue alias link handled" '[ "$(readlink "$P/folder-blue-downloads.svg")" = "folder-klass-accent-download.svg" ]'
check "grey alias untouched" '[ "$(readlink "$P/folder-grey-alias.svg")" = "folder-bluegrey-download.svg" ]'
check "red alias untouched" '[ "$(readlink "$P/folder-red-alias.svg")" = "folder-red.svg" ]'
check "generated svg exists" '[ -f "$P/folder-klass-accent.svg" ]'
check "generated svg recolored" '! grep -q "#5294e2" "$P/folder-klass-accent.svg" && grep -qi "#46b7e1" "$P/folder-klass-accent.svg"'
check "generated user-home svg recolored" '! grep -q "#5294e2" "$P/user-klass-accent-home.svg" && grep -qi "#46b7e1" "$P/user-klass-accent-home.svg"'
check "source blue svg untouched" 'grep -q "#5294e2" "$P/folder-blue.svg"'
check "all three packs recolored" '[ -f "$XDG_DATA_HOME/icons/Papirus/48x48/places/folder-klass-accent.svg" ] && [ -f "$XDG_DATA_HOME/icons/Papirus-Light/48x48/places/folder-klass-accent.svg" ]'
check "symlinked places dir not duplicated" '[ ! -e "$XDG_DATA_HOME/icons/Papirus/96x96/folder-klass-accent.svg" ]'
mt1=$(stat -c '%Y %n' "$P/folder-klass-accent.svg" "$P/folder-klass-accent-download.svg" "$CFG" "$STATE")
sleep 1
python3 "$tool" --glass on --active 73,205,255 --lightness 0 --no-notify
mt2=$(stat -c '%Y %n' "$P/folder-klass-accent.svg" "$P/folder-klass-accent-download.svg" "$CFG" "$STATE")
check "idempotent icon apply does not rewrite files" '[ "$mt1" = "$mt2" ]'
python3 "$tool" --glass on --active 234,133,170 --lightness 0 --no-notify
check "accent update rewrites generated svg" '! grep -qi "#46b7e1" "$P/folder-klass-accent.svg" && grep -qi "#d0688e" "$P/folder-klass-accent.svg"'
check "state keeps original targets across updates" 'grep -q '"folder-klass-accent.svg"' "$STATE"'
python3 "$tool" --glass off --active 234,133,170 --lightness 100 --no-notify
check "light selects Papirus-Light" '[ "$(sed -n "s/^Theme=//p" "$CFG")" = "Papirus-Light" ]'
python3 "$tool" --restore-all --no-notify
check "restore original icon selection" '[ "$(sed -n "s/^Theme=//p" "$CFG")" = "Papirus-Light" ]'
check "restore symlink folder.svg" '[ "$(readlink "$P/folder.svg")" = "folder-blue.svg" ]'
check "restore symlink user-home" '[ "$(readlink "$P/user-home.svg")" = "user-blue-home.svg" ]'
check "restore symlink folder-download" '[ "$(readlink "$P/folder-download.svg")" = "folder-blue-download.svg" ]'
check "restore symlink blue alias" '[ "$(readlink "$P/folder-blue-downloads.svg")" = "folder-blue-download.svg" ]'
check "generated files removed" '[ ! -e "$P/folder-klass-accent.svg" ] && [ ! -e "$P/folder-klass-accent-download.svg" ] && [ ! -e "$P/folder-klass-accent-image-people.svg" ] && [ ! -e "$P/user-klass-accent-home.svg" ]'
check "accent key removed (absent originally)" '! grep -q "^AccentColor=" "$CFG"'
check "state file removed after restore" '[ ! -e "$STATE" ]'

# ---- Breeze variant + unsupported pack preserved ----
setup_env icons2
make_mini_breeze breeze; make_mini_breeze breeze-dark
printf '[Icons]\nTheme=breeze\n' > "$CFG"
python3 "$tool" --glass on --active 76,91,91 --lightness 0 --no-notify
check "dark selects breeze-dark" '[ "$(sed -n "s/^Theme=//p" "$CFG")" = "breeze-dark" ]'
python3 "$tool" --glass off --active 76,91,91 --lightness 100 --no-notify
check "light selects breeze" '[ "$(sed -n "s/^Theme=//p" "$CFG")" = "breeze" ]'
python3 "$tool" --restore --no-notify
check "breeze selection restored" '[ "$(sed -n "s/^Theme=//p" "$CFG")" = "breeze" ]'

setup_env icons3
make_mini_papirus Papirus-Dark
printf '[Icons]\nTheme=custom-pack\n' > "$CFG"
python3 "$tool" --glass on --active 73,205,255 --lightness 0 --no-notify
check "unsupported icon theme untouched" '[ "$(sed -n "s/^Theme=//p" "$CFG")" = "custom-pack" ]'
check "papirus still recolored for supported pack" '[ -f "$XDG_DATA_HOME/icons/Papirus-Dark/48x48/places/folder-klass-accent.svg" ]'
python3 "$tool" --restore --no-notify
check "unsupported icon theme still custom after restore" '[ "$(sed -n "s/^Theme=//p" "$CFG")" = "custom-pack" ]'
check "papirus restored" '[ "$(readlink "$XDG_DATA_HOME/icons/Papirus-Dark/48x48/places/folder.svg")" = "folder-blue.svg" ]'

# ---- status ----
python3 "$tool" --status > "$base/status.txt"
check "status lists Breeze" 'grep -q "Breeze" "$base/status.txt"'
check "status lists Papirus" 'grep -q "Papirus" "$base/status.txt"'

# ---- monochrome dynamically recoloured icon theme ----
setup_env mono1
mkdir -p "$XDG_DATA_HOME/icons/char-white/places/16" "$XDG_DATA_HOME/icons/char-white/apps/16"
cat > "$XDG_DATA_HOME/icons/char-white/index.theme" <<'THEME'
[Icon Theme]
Name=char-white
Comment=Monochrome test source
FollowsColorScheme=true

[places/16]
Context=Places
Size=16
Type=Fixed
THEME
cat > "$XDG_DATA_HOME/icons/char-white/places/16/folder.svg" <<'SVG'
<svg xmlns="http://www.w3.org/2000/svg" width="16" height="16">
  <defs><style type="text/css">
    .ColorScheme-Text { color:#bbccdd; } .ColorScheme-Highlight { color:#1AD6AB; }
  </style></defs>
  <path fill="currentColor" class="ColorScheme-Text" d="M0 0h16v16H0z"/>
</svg>
SVG
ln -s folder.svg "$XDG_DATA_HOME/icons/char-white/places/16/folder-copy.svg"
ln -s 16 "$XDG_DATA_HOME/icons/char-white/apps/22"
cat > "$XDG_DATA_HOME/icons/char-white/apps/16/steam.svg" <<'SVG'
<svg xmlns="http://www.w3.org/2000/svg" width="16" height="16">
  <defs><style type="text/css">.ColorScheme-Text { color:#bbccdd; }</style></defs>
  <path fill="currentColor" class="ColorScheme-Text" d="M0 0h16v16H0z"/>
</svg>
SVG
# Breeze fallback fills system icons that char-white does not ship.
mkdir -p "$XDG_DATA_DIRS/icons/breeze/actions/22" "$XDG_DATA_DIRS/icons/breeze/preferences/22"
cat > "$XDG_DATA_DIRS/icons/breeze/index.theme" <<'THEME'
[Icon Theme]
Name=Breeze
FollowsColorScheme=true
Directories=actions/22,preferences/22

[actions/22]
Context=Actions
Size=22
Type=Fixed

[preferences/22]
Context=Preferences
Size=22
Type=Fixed
THEME
cat > "$XDG_DATA_DIRS/icons/breeze/actions/22/brightness-high.svg" <<'SVG'
<svg xmlns="http://www.w3.org/2000/svg" width="22" height="22">
  <defs><style type="text/css">.ColorScheme-Text { color:#232629; }</style></defs>
  <path fill="currentColor" class="ColorScheme-Text" d="M0 0h22v22H0z"/>
</svg>
SVG
cat > "$XDG_DATA_DIRS/icons/breeze/preferences/22/preferences-desktop-display-randr.svg" <<'SVG'
<svg xmlns="http://www.w3.org/2000/svg" width="22" height="22">
  <defs><style type="text/css">.ColorScheme-Accent { color:#3daee9; }</style></defs>
  <path fill="currentColor" class="ColorScheme-Accent" d="M0 0h22v22H0z"/>
</svg>
SVG
cat > "$CFG" <<'GLOBALS'
[General]
ColorScheme=klass

[Icons]
Theme=char-white
GLOBALS
python3 "$tool" --glass on --active 73,205,255 --lightness 0 --no-notify
MONO_NAME=$(sed -n 's/^Theme=//p' "$CFG")
MONO="$XDG_DATA_HOME/icons/$MONO_NAME"
check "mono creates versioned Klass-Mono theme" '[ -f "$MONO/index.theme" ] && case "$MONO_NAME" in Klass-Mono-*) true;; *) false;; esac'
check "mono theme name updated" 'grep -q "^Name=Klass Mono$" "$MONO/index.theme"'
check "mono glyph classes mapped to accent colour" 'grep -q "Klass-Accent" "$MONO/places/16/folder.svg" && ! grep -q "ColorScheme-" "$MONO/places/16/folder.svg"'
check "mono glyph uses lightened readable accent" 'grep -q "Klass-Accent" "$MONO/places/16/folder.svg" && ! grep -qi "#bbccdd" "$MONO/places/16/folder.svg"'
check "mono bakes explicit glyph colour" 'grep -q "fill=\"#" "$MONO/places/16/folder.svg" && ! grep -q "currentColor" "$MONO/places/16/folder.svg"'
check "mono adds missing Breeze system icons" '[ -f "$MONO/actions/22/brightness-high.svg" ] && grep -q "Klass-Accent" "$MONO/actions/22/brightness-high.svg" && ! grep -q "ColorScheme-" "$MONO/actions/22/brightness-high.svg"'
check "mono merges Breeze icon directories" 'grep -q "preferences/22" "$MONO/index.theme" && grep -q "^\[preferences/22\]$" "$MONO/index.theme"'
check "mono preserves file symlinks" '[ -L "$MONO/places/16/folder-copy.svg" ] && [ "$(readlink "$MONO/places/16/folder-copy.svg")" = "folder.svg" ]'
check "mono preserves directory symlinks" '[ -L "$MONO/apps/22" ] && [ "$(readlink "$MONO/apps/22")" = "16" ]'
check "mono adds Steam tray alias" '[ -L "$MONO/apps/16/steam_tray_mono.svg" ] && [ "$(readlink "$MONO/apps/16/steam_tray_mono.svg")" = "steam.svg" ]'
mt1=$(stat -c '%Y %n' "$MONO/places/16/folder.svg" "$MONO/index.theme" "$CFG" "$STATE")
sleep 1
python3 "$tool" --glass on --active 73,205,255 --lightness 0 --no-notify
mt2=$(stat -c '%Y %n' "$MONO/places/16/folder.svg" "$MONO/index.theme" "$CFG" "$STATE")
check "mono apply is idempotent" '[ "$mt1" = "$mt2" ]'
mono_before=$(find "$XDG_DATA_HOME"/icons/Klass-Mono* -type f -exec sha256sum {} + | sort | sha256sum)
cfg_before=$(sha256sum "$CFG")
python3 "$tool" --repair --no-notify
check "repair after apply leaves mono/icon config unchanged" '[ "$(find "$XDG_DATA_HOME"/icons/Klass-Mono* -type f -exec sha256sum {} + | sort | sha256sum)" = "$mono_before" ] && [ "$(sha256sum "$CFG")" = "$cfg_before" ]'
python3 "$tool" --repair --no-sync-icons --no-notify
check "repair --no-sync-icons skips mono sync without touching config" '[ "$(find "$XDG_DATA_HOME"/icons/Klass-Mono* -type f -exec sha256sum {} + | sort | sha256sum)" = "$mono_before" ] && [ "$(sha256sum "$CFG")" = "$cfg_before" ]'
cp "$MONO/places/16/folder.svg" "$base/mono-before.svg"
mono_before_hash=$(sha256sum "$MONO/places/16/folder.svg" | awk '{print $1}')
python3 "$tool" --glass on --active 234,133,170 --lightness 0 --no-notify
MONO2_NAME=$(sed -n 's/^Theme=//p' "$CFG")
MONO2="$XDG_DATA_HOME/icons/$MONO2_NAME"
check "mono accent change gets a new theme id" '[ "$MONO2_NAME" != "$MONO_NAME" ] && [ -f "$MONO2/index.theme" ]'
check "mono accent change keeps cached previous theme" '[ -f "$MONO/index.theme" ] && [ "$(sha256sum "$MONO/places/16/folder.svg" | awk '"'"'{print $1}'"'"')" = "$mono_before_hash" ]'
check "mono accent change recolours generated glyphs" '! cmp -s "$MONO2/places/16/folder.svg" "$base/mono-before.svg"'
mono_cached_mtime=$(stat -c '%y' "$MONO/places/16/folder.svg" "$MONO/index.theme")
python3 "$tool" --glass on --active 73,205,255 --lightness 0 --no-notify
MONO3_NAME=$(sed -n 's/^Theme=//p' "$CFG")
check "mono switching back reuses cached theme id" '[ "$MONO3_NAME" = "$MONO_NAME" ]'
check "mono cached switch does not rewrite glyphs" '[ "$(stat -c '"'"'%y'"'"' "$MONO/places/16/folder.svg" "$MONO/index.theme")" = "$mono_cached_mtime" ]'
check "mono cached switch keeps both variants" '[ -d "$MONO" ] && [ -d "$MONO2" ]'
python3 "$tool" --restore-all --no-notify
check "mono restore restores source theme" '[ "$(sed -n "s/^Theme=//p" "$CFG")" = "char-white" ]'
check "mono restore removes generated theme cache" '! ls -d "$XDG_DATA_HOME/icons"/Klass-Mono* >/dev/null 2>&1'

# ---- pre-set accent keeps restore state ----
setup_env accentpre
mkdir -p "$XDG_CONFIG_HOME"
printf '[General]\nAccentColor=10,20,30\nColorScheme=klass\n' > "$CFG"
python3 "$tool" --set-accent --no-notify --active 73,205,255 --lightness 0
check "set-accent writes new accent before scheme apply" '[ "$(sed -n "s/^AccentColor=//p" "$CFG")" != "10,20,30" ]'
check "set-accent records original accent in state" 'grep -q "\"value\": \"10,20,30\"" "$STATE" && grep -q "\"had_key\": true" "$STATE"'
python3 "$tool" --glass on --active 234,133,170 --lightness 0 --no-icons --no-notify
python3 "$tool" --restore-all --no-notify
check "restore after set-accent returns original accent" '[ "$(sed -n "s/^AccentColor=//p" "$CFG")" = "10,20,30" ]'

# ---- prewarm cached icon variants for all modes ----
setup_env prewarm1
mkdir -p "$XDG_DATA_HOME/icons/char-white/places/16" "$XDG_DATA_HOME/color-schemes"
cat > "$XDG_DATA_HOME/icons/char-white/index.theme" <<'THEME'
[Icon Theme]
Name=char-white
Comment=Monochrome test source
FollowsColorScheme=true

[places/16]
Context=Places
Size=16
Type=Fixed
THEME
cat > "$XDG_DATA_HOME/icons/char-white/places/16/folder.svg" <<'SVG'
<svg xmlns="http://www.w3.org/2000/svg" width="16" height="16">
  <defs><style type="text/css">.ColorScheme-Text { color:#bbccdd; }</style></defs>
  <path fill="currentColor" class="ColorScheme-Text" d="M0 0h16v16H0z"/>
</svg>
SVG
cat > "$XDG_DATA_HOME/color-schemes/klass.colors" <<'COLORS'
[Colors:Button]
BackgroundNormal=20,20,20,40
ForegroundNormal=230,230,230

[Colors:Helpers]
BackgroundNormal=30,30,30

[Colors:Header]
BackgroundNormal=30,30,30
ForegroundNormal=230,230,230

[Colors:Selection]
BackgroundNormal=50,50,50
ForegroundNormal=240,240,240

[Colors:Tooltip]
BackgroundNormal=40,40,40
ForegroundNormal=230,230,230

[Colors:View]
BackgroundNormal=35,35,35,1
ForegroundNormal=230,230,230

[Colors:Window]
BackgroundNormal=35,35,35,1
ForegroundNormal=230,230,230
COLORS
cat > "$base/prewarm-modes.sh" <<'MODES'
#!/bin/sh
MORNING_TINT="#5049cdff"
MORNING_OUTLINE_COLOR_ACTIVE="73,205,255"
MORNING_OUTLINE_COLOR_INACTIVE="82,166,197"
MORNING_GLASS_ENABLED="true"
MORNING_LIGHT_THEME="0"
NOON_TINT="#50b07200"
NOON_OUTLINE_COLOR_ACTIVE="176,114,0"
NOON_OUTLINE_COLOR_INACTIVE="112,86,37"
NOON_GLASS_ENABLED="false"
NOON_LIGHT_THEME="90"
MODES
printf '[General]\nColorScheme=klass\n\n[Icons]\nTheme=char-white\n' > "$CFG"
python3 "$tool" --prewarm-script "$base/prewarm-modes.sh" --prewarm-no-wait --no-notify
prewarm_count=$(find "$XDG_DATA_HOME/icons" -maxdepth 1 -type d -name 'Klass-Mono-*' | wc -l)
check "prewarm builds cached variants for all modes" '[ "$prewarm_count" -eq 2 ]'
check "prewarm leaves icon selection untouched" '[ "$(sed -n "s/^Theme=//p" "$CFG")" = "char-white" ]'
check "prewarm leaves no temp dirs behind" '! find "$XDG_DATA_HOME/icons" -maxdepth 1 -name ".Klass-Mono-*" | grep -q .'
prewarm_mtimes=$(find "$XDG_DATA_HOME/icons" -maxdepth 2 -name '.klass-mono.json' -printf '%T@ %p\n' | sort)
python3 "$tool" --prewarm-script "$base/prewarm-modes.sh" --prewarm-no-wait --no-notify
check "prewarm is idempotent once cached" '[ "$(find "$XDG_DATA_HOME/icons" -maxdepth 2 -name ".klass-mono.json" -printf '"'"'%T@ %p\n'"'"' | sort)" = "$prewarm_mtimes" ]'

# ---- cached icon switch before colour-scheme apply ----
setup_env prepicons
mkdir -p "$XDG_DATA_HOME/icons/char-white/places/16"
cat > "$XDG_DATA_HOME/icons/char-white/index.theme" <<'THEME'
[Icon Theme]
Name=char-white
Comment=Monochrome test source
FollowsColorScheme=true

[places/16]
Context=Places
Size=16
Type=Fixed
THEME
cat > "$XDG_DATA_HOME/icons/char-white/places/16/folder.svg" <<'SVG'
<svg xmlns="http://www.w3.org/2000/svg" width="16" height="16">
  <defs><style type="text/css">.ColorScheme-Text { color:#bbccdd; }</style></defs>
  <path fill="currentColor" class="ColorScheme-Text" d="M0 0h16v16H0z"/>
</svg>
SVG
printf '[General]\nColorScheme=klass\n\n[Icons]\nTheme=char-white\n' > "$CFG"
python3 "$tool" --prepare-icons --glass on --active 73,205,255 --lightness 0 --no-notify
PREP_NAME=$(sed -n 's/^Theme=//p' "$CFG")
check "prepare-icons selects a cached Klass-Mono variant early" 'case "$PREP_NAME" in Klass-Mono-*) [ -d "$XDG_DATA_HOME/icons/$PREP_NAME" ];; *) false;; esac'
check "prepare-icons records original icon theme for restore" 'grep -q "\"value\": \"char-white\"" "$STATE"'
python3 "$tool" --apply --glass on --active 73,205,255 --lightness 0 --no-notify
check "later apply preserves prepare-icons restore state" 'grep -q "\"value\": \"char-white\"" "$STATE"'
python3 "$tool" --restore-all --no-notify
check "restore after prepare-icons returns source theme" '[ "$(sed -n "s/^Theme=//p" "$CFG")" = "char-white" ]'

# ---- Klass translucent accent alpha repair ----
setup_env accent4
mkdir -p "$XDG_DATA_HOME/color-schemes"
cat > "$XDG_DATA_HOME/color-schemes/klass.colors" <<'COLORS'
[Colors:Button]
BackgroundAlternate=105,105,105

[Colors:Selection]
BackgroundAlternate=116,116,116,155
BackgroundNormal=50,50,50,85
DecorationFocus=66,14,210
ForegroundActive=252,252,252
ForegroundInactive=211,218,227
ForegroundNormal=225,225,225

[Colors:View]
BackgroundNormal=35,35,35,1
COLORS
cat > "$CFG" <<'GLOBALS'
[General]
AccentColor=3,98,134
ColorScheme=klass

[Colors:Button]
BackgroundAlternate=2,68,93,0
BackgroundNormal=0,0,0,45
ForegroundActive=3,98,134
ForegroundNormal=195,199,209

[Colors:Selection]
BackgroundAlternate=2,68,93,0
BackgroundNormal=2,68,93,0
DecorationFocus=3,98,134
ForegroundActive=3,98,134
ForegroundInactive=255,255,255,1
ForegroundNormal=255,255,255,1

[Colors:View]
BackgroundNormal=35,35,35,1
GLOBALS
python3 "$tool" --repair --no-notify
check "repair restores selection background alpha" 'grep -q "^BackgroundNormal=2,68,93,179$" "$CFG"'
check "repair restores selection alternate alpha" 'grep -q "^BackgroundAlternate=2,68,93,179$" "$CFG"'
check "repair restores button alternate alpha" 'grep -q "^BackgroundAlternate=2,68,93,179$" "$CFG"'
check "repair makes selected text opaque" 'grep -q "^ForegroundNormal=255,255,255$" "$CFG" && grep -q "^ForegroundInactive=255,255,255$" "$CFG"'
check "repair keeps translucent view background" 'grep -q "^BackgroundNormal=35,35,35,1$" "$CFG"'
check "repair keeps accent keys" 'grep -q "^AccentColor=3,98,134$" "$CFG" && grep -q "^DecorationFocus=3,98,134$" "$CFG"'
check "repair restores readable selected active text" 'grep -q "^ForegroundActive=255,255,255$" "$CFG"'
check "repair replaces black button fill without making it opaque" 'grep -q "^BackgroundNormal=55,59,66,45$" "$CFG"'
check "repair gives low-contrast button foregrounds readable ink" 'awk "/^\[Colors:Button\]/{f=1;next} /^\[/{f=0} f" "$CFG" | grep -q "^ForegroundActive=255,255,255$"'
hash1=$(sha256sum "$CFG")
python3 "$tool" --repair --no-notify
hash2=$(sha256sum "$CFG")
check "repair is idempotent" '[ "$hash1" = "$hash2" ]'

# ---- opaque accent highlight contrast repair ----
setup_env accent5
mkdir -p "$XDG_DATA_HOME/color-schemes"
cat > "$XDG_DATA_HOME/color-schemes/klass-opaque.colors" <<'COLORS'
[Colors:Selection]
BackgroundNormal=234,133,170
ForegroundNormal=20,22,24
ForegroundActive=20,22,24

[Colors:View]
BackgroundNormal=227,192,205
COLORS
cat > "$CFG" <<'GLOBALS'
[General]
AccentColor=165,28,79
ColorScheme=klass-opaque

[Colors:Selection]
BackgroundNormal=183,77,116
ForegroundActive=165,28,79
ForegroundNormal=255,255,255

[Colors:View]
BackgroundNormal=227,192,205
GLOBALS
python3 "$tool" --repair --no-sync-icons --no-notify
check "opaque repair restores readable selected active text" 'grep -q "^ForegroundActive=255,255,255$" "$CFG"'
check "opaque repair keeps accent-blended selection background" 'grep -q "^BackgroundNormal=183,77,116$" "$CFG"'
check "opaque repair keeps opaque view background" 'grep -q "^BackgroundNormal=227,192,205$" "$CFG"'

exit $fail
