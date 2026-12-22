#!/bin/sh
# Removes what install.sh put on this machine: the Kiri script, the kiri_animations effect, the compiled
# effects (kiri_decorations, kiri_desktop_switch, kiri_motion, kiri_swipe, kiri_mirror, kiri_overview, plus the
# folded-in glassfix / kwin4_effect_shapecorners effects and their settings pages) and the build cache, and turns Plasma's own effects back on.
# On atomic distros it also removes the effects in ~/.local/lib/qt6/plugins, the QT_PLUGIN_PATH files and the kiri-build container.
# It lists what it is going to do and asks first, then asks again whether to delete your Kiri settings and
# shortcuts too. Keep them if you only want Kiri gone for a while: installing it again brings everything back as
# it was. At the end it asks to log out when KWin needs a new session.
#   ./uninstall.sh
#   ./uninstall.sh --yes            no questions, keep the settings
#   ./uninstall.sh --yes --purge    no questions, delete the settings too
set -e

yes=false
purge=ask
for arg in "$@"; do
    case $arg in
        --yes) yes=true ;;
        --purge) purge=true ;;
        *) echo "uninstall.sh: unknown option $arg" >&2; exit 2 ;;
    esac
done

ask() {
    printf '%s [y/N] ' "$1"
    read -r answer </dev/tty || answer=
    case $answer in [yY]*) return 0 ;; *) return 1 ;; esac
}

data=${XDG_DATA_HOME:-$HOME/.local/share}
config_dir=${XDG_CONFIG_HOME:-$HOME/.config}
echo "This removes Kiri. It will:"
echo "  - switch back to Plasma mode: Plasma's effects, your focus policy, wrap-around and desktop rows come back"
echo "  - give back the keys Kiri put on KWin's own actions (keys you set yourself stay)"
echo "  - remove the Kiri KWin script, the kiri-mode and kiri-update commands (and their timers) and the shortcut"
echo "  - remove Kiri's compiled effects and settings page, and the build files in ~/.cache/kiri-build (sudo only for effects an older install put in Qt's plugin folder)"
own_plugins=$HOME/.local/lib/qt6/plugins
[ -n "$(find "$own_plugins/kwin" -name 'kiri_*.so' -o -name 'kcm_kiri.so' 2>/dev/null | head -1)" ] || [ -f "$config_dir/environment.d/kiri.conf" ] &&
    echo "  - remove the effects in $own_plugins, the QT_PLUGIN_PATH files for them and the kiri-build container"
ls "$data"/applications/kiri-bind-*.desktop >/dev/null 2>&1 &&
    echo "  - remove the command shortcuts niri2kiri.py made from niri's spawn binds"
if [ "$purge" = true ]; then
    echo "  - delete Kiri's settings and shortcuts"
elif [ "$purge" = ask ] && ! $yes; then
    echo "  - and, if you say so, delete Kiri's settings and shortcuts"
fi
if ! $yes; then
    [ -r /dev/tty ] || { echo "uninstall.sh: no terminal to ask on; run it with --yes" >&2; exit 2; }
    ask "Go on?" || { echo "Nothing removed."; exit 0; }
    if [ "$purge" = ask ]; then
        if ask "Also delete Kiri's settings and shortcuts? (No keeps them for a reinstall)"; then purge=true; else purge=false; fi
    fi
fi
[ "$purge" = ask ] && purge=false

SUDO=sudo
[ "$(id -u)" = 0 ] && SUDO=
config=${XDG_CONFIG_HOME:-$HOME/.config}
qdbus=
for c in qdbus6 qdbus-qt6 qdbus; do
    command -v "$c" >/dev/null 2>&1 && { qdbus=$c; break; }
done
if [ -z "$qdbus" ]; then
    for c in /usr/lib*/qt6/bin/qdbus* /usr/lib/*/qt6/bin/qdbus*; do
        [ -x "$c" ] && { qdbus=$c; break; }
    done
fi
# where Qt (and so KWin) looks for plugins (differs per distro)
qt_plugins() {
    for c in qtpaths6 qtpaths-qt6 qmake6 qmake-qt6 qtpaths qmake; do
        command -v "$c" >/dev/null 2>&1 || continue
        d=$("$c" -query QT_INSTALL_PLUGINS 2>/dev/null) || d=
        [ -d "$d" ] || d=$("$c" --query QT_INSTALL_PLUGINS 2>/dev/null) || d=
        [ -d "$d" ] && { echo "$d"; return; }
    done
}
plugindir=$(qt_plugins)
q() { "${qdbus:-false}" "$@" >/dev/null 2>&1 || true; }
w() { kwriteconfig6 --file kwinrc --group "$1" --key "$2" "$3"; }
d() { kwriteconfig6 --file kwinrc --group "$1" --key "$2" --delete; }

# delete a whole [group] from an ini file
delete_group() {
    [ -f "$1" ] || return 0
    awk -v g="[$2]" '/^\[/ { skip = ($0 == g) } !skip' "$1" >"$1.kiri-tmp" && mv "$1.kiri-tmp" "$1"
}

# KWin keeps loaded effects until the next login, and changes it can't be told about wait for one too
relogin=false
"${qdbus:-false}" org.kde.KWin /KWin >/dev/null 2>&1 || relogin=true

# ---- Plasma mode first: the script and the kiri_* effects stop, Plasma's effects and your focus policy, wrap-around
# and rows come back (the script gives Plasma's borrowed shortcuts back when it stops) ----------------------------
kiri_mode=$(command -v kiri-mode || echo "$HOME/.local/bin/kiri-mode")
if [ -x "$kiri_mode" ]; then
    "$kiri_mode" plasma --no-osd || true
else
    w Plugins kiriEnabled false
    q org.kde.KWin /Scripting org.kde.kwin.Scripting.unloadScript kiri
fi
# ---- the keys Kiri gave to KWin's own actions (Plasma-mode twins): taken back, your own keys stay ----------------
twins="$config/kiri-twins.conf"
if [ -f "$twins" ]; then
    given=$(kreadconfig6 --file "$twins" --group Twins --key given)
    old_ifs=$IFS
    IFS='|'
    for entry in $given; do
        IFS=$old_ifs
        name=${entry%%~*}
        ours=${entry#*~}
        ours=${ours%%~*}
        [ -n "$name" ] && [ "$name" != "$entry" ] || continue
        now=$(dbus-send --session --print-reply --dest=org.kde.kglobalaccel /kglobalaccel org.kde.KGlobalAccel.shortcut \
            "array:string:kwin,$name,KWin,$name" 2>/dev/null | awk '$1 == "int32" { print $2 }') || now=
        left=
        for key in $now; do
            case ".$ours." in *".$key."*) ;; *) left="${left:+$left,}$key" ;; esac
        done
        dbus-send --session --type=method_call --dest=org.kde.kglobalaccel /kglobalaccel org.kde.KGlobalAccel.setForeignShortcut \
            "array:string:kwin,$name,KWin,$name" "array:int32:$left" >/dev/null 2>&1 || true
        IFS='|'
    done
    IFS=$old_ifs
    rm -f "$twins"
fi
for e in kiri_animations kiri_decorations kiri_desktop_switch kiri_motion kiri_swipe kiri_mirror kiri_overview; do
    d Plugins ${e}Enabled
    q org.kde.KWin /Effects org.kde.kwin.Effects.unloadEffect $e
done
# what versions up to 0.10.5 left in kwinrc
old_install=false
for k in effectsEnabled motionEnabled swipeEnabled overviewEnabled decorations010; do
    [ -n "$(kreadconfig6 --file kwinrc --group Kiri-install --key $k)" ] && old_install=true
done
if $old_install; then
    for e in slide overview kwin4_effect_geometry_change fade scale glide maximize; do
        d Plugins ${e}Enabled
    done
    for k in effectsEnabled motionEnabled swipeEnabled overviewEnabled decorations010; do
        d Kiri-install $k
    done
fi
policy=$(kreadconfig6 --file kwinrc --group Kiri-install --key focusPolicyBefore)
[ -n "$policy" ] && w Windows FocusPolicy "$policy"
rollover=$(kreadconfig6 --file kwinrc --group Kiri-install --key rollOverBefore)
[ -n "$rollover" ] && w Windows RollOverDesktops "$rollover"
delete_group "$config/kwinrc" Kiri-mode
d Kiri-install focusPolicyBefore
d Kiri-install rollOverBefore
d Plugins kiriEnabled
q org.kde.KWin /KWin org.kde.KWin.reconfigure
# the updater: timers and path/login units first, then its command and state
if command -v systemctl >/dev/null 2>&1; then
    systemctl --user disable --now kiri-update.timer kiri-update-kwin.path kiri-update-gone.path kiri-update-login.service >/dev/null 2>&1 || true
fi
sysd=$config_dir/systemd/user
rm -f "$sysd"/kiri-update.service "$sysd"/kiri-update.timer "$sysd"/kiri-update-kwin.service "$sysd"/kiri-update-kwin.path "$sysd"/kiri-update-login.service "$sysd"/kiri-update-gone.service "$sysd"/kiri-update-gone.path
rm -f "$sysd"/default.target.wants/kiri-update-login.service "$sysd"/default.target.wants/kiri-update-kwin.path "$sysd"/default.target.wants/kiri-update-gone.path "$sysd"/timers.target.wants/kiri-update.timer
command -v systemctl >/dev/null 2>&1 && systemctl --user daemon-reload >/dev/null 2>&1 || true
for mo in "$data"/locale/*/LC_MESSAGES/kiri.mo; do
    [ -f "$mo" ] || continue
    rm -f "$mo"
    rmdir "$(dirname "$mo")" "$(dirname "$(dirname "$mo")")" 2>/dev/null || true
done
rm -rf "$data/kiri" "${XDG_CACHE_HOME:-$HOME/.cache}/kiri-update"
rm -f "$HOME/.local/bin/kiri-update"
rm -f "$HOME/.local/bin/niri2kiri" "$HOME/.local/bin/kiri-mode" "$data/applications/kiri-mode.desktop"
# man pages and shell completions
for t in kiri-mode kiri-update niri2kiri; do
    rm -f "$data/man/man1/$t.1" "$data/bash-completion/completions/$t" "$data/zsh/site-functions/_$t" "$config_dir/fish/completions/$t.fish"
done
rmdir "$data/man/man1" "$data/man" "$data/bash-completion/completions" "$data/bash-completion" "$data/zsh/site-functions" "$data/zsh" "$config_dir/fish/completions" "$config_dir/fish" 2>/dev/null || true
$purge && delete_group "$config/kglobalshortcutsrc" "services][kiri-mode.desktop"
$purge && delete_group "${XDG_STATE_HOME:-$HOME/.local/state}/kglobalshortcutsstaterc" "services][kiri-mode.desktop"
command -v kbuildsycoca6 >/dev/null 2>&1 && kbuildsycoca6 --noincremental >/dev/null 2>&1 || true

# ---- files -----------------------------------------------------------------------------------------------
# the package a system file belongs to (the AUR's kwin-kiri, a distro package), empty when none: such files are not ours to delete
pkg_owner() {
    if command -v pacman >/dev/null 2>&1; then
        pacman -Qqo "$1" 2>/dev/null || true
    elif command -v rpm >/dev/null 2>&1; then
        rpm -qf --qf '%{NAME}\n' "$1" 2>/dev/null | grep -v ' ' || true
    elif command -v dpkg >/dev/null 2>&1; then
        dpkg -S "$1" 2>/dev/null | cut -d: -f1 || true
    fi
}
sudo_rm() {
    for f; do
        owner=$(pkg_owner "$f")
        if [ -n "$owner" ]; then
            echo "Leaving $f: it belongs to the package $owner, remove that package instead."
            continue
        fi
        $SUDO rm -f "$f" || echo "Could not remove $f (sudo failed); remove it yourself." >&2
    done
}
kpackagetool6 --type=KWin/Script --remove kiri >/dev/null 2>&1 || true
kpackagetool6 --type=KWin/Effect --remove kiri_animations >/dev/null 2>&1 || true
# the plugin dir of the Qt tools, plus the usual ones in case the dev tools are gone
plugins=$(find "$plugindir/kwin/effects/plugins" /usr/lib/qt6/plugins/kwin/effects/plugins /usr/lib64/qt6/plugins/kwin/effects/plugins /usr/lib/*/qt6/plugins/kwin/effects/plugins -name 'kiri_*.so' 2>/dev/null | sort -u || true)
if [ -n "$plugins" ]; then
    echo "Removing the compiled effects (sudo rm):"
    echo "$plugins"
    sudo_rm $plugins
    relogin=true
fi
settings_pages=$(find "$plugindir/kwin/effects/configs" /usr/lib/qt6/plugins/kwin/effects/configs /usr/lib64/qt6/plugins/kwin/effects/configs /usr/lib/*/qt6/plugins/kwin/effects/configs -name 'kcm_kiri.so' 2>/dev/null | sort -u || true)
sudo_rm $settings_pages
# the effects built into /usr (install.sh outside atomic distros) put their shaders there too; left behind, they block
# a package (the AUR's kwin-kiri) from installing
shaders=$(find /usr/share/kwin/shaders /usr/local/share/kwin/shaders -name 'kiri_*' 2>/dev/null || true)
sudo_rm $shaders
rm -rf "${XDG_CACHE_HOME:-$HOME/.cache}/kiri-build"
# atomic distros: effects in the home dir, the plugin path files and the build container
# Kiri also installs its folded-in Glass and Rounded Corners plugins here; remove only the
# ~/.local copies (the system package versions, if any, stay untouched).
home_effects=$(find "$own_plugins/kwin" \( -name 'kiri_*.so' -o -name 'kcm_kiri.so' -o -name 'glassfix.so' \
    -o -name 'kwin4_effect_shapecorners.so' -o -name 'kwin_glassfix_config.so' \
    -o -name 'kwin_shapecorners_config.so' \) 2>/dev/null || true)
if [ -n "$home_effects" ]; then
    for f in $home_effects; do rm -f "$f"; done
    rm -f "$data"/kwin/shaders/kiri_* "$data"/kwin/shaders/shapecorners.frag "$data"/kwin/shaders/shapecorners_core.frag
    relogin=true
fi
find "$HOME/.local/lib/qt6" -type d -empty -delete 2>/dev/null || true
rmdir "$data/kwin/shaders" 2>/dev/null || true
rm -f "$config_dir/environment.d/kiri.conf" "$config_dir/plasma-workspace/env/kiri.sh" \
    "$config_dir/environment.d/kiri-path.conf" "$config_dir/plasma-workspace/env/kiri-path.sh"
rmdir "$data/kwin/shaders" "$HOME/.local/lib" "$sysd" "$config_dir/systemd" "$config_dir/environment.d" "$config_dir/plasma-workspace/env" "$config_dir/plasma-workspace" 2>/dev/null || true
if command -v toolbox >/dev/null 2>&1 && toolbox list -c 2>/dev/null | awk '$2 == "kiri-build" { f = 1 } END { exit !f }'; then
    toolbox rm --force kiri-build >/dev/null 2>&1 && echo "Removed the kiri-build toolbox."
fi
if command -v distrobox >/dev/null 2>&1 && distrobox list 2>/dev/null | awk -F'|' '{ gsub(/ /, "", $2) } $2 == "kiri-build" { f = 1 } END { exit !f }'; then
    distrobox rm --force kiri-build >/dev/null 2>&1 && echo "Removed the kiri-build distrobox."
fi
for icon in "$data/icons/hicolor/scalable/apps/kiri.svg" "$data/icons/hicolor/48x48/apps/kiri.png"; do
    [ -L "$icon" ] && rm -f "$icon"
done
rmdir "$data/icons/hicolor/scalable/apps" "$data/icons/hicolor/scalable" "$data/icons/hicolor/48x48/apps" "$data/icons/hicolor/48x48" 2>/dev/null || true
# the layout the script saves between sessions (a cache; it only restores the columns after a restart)
rm -f "${XDG_CACHE_HOME:-$HOME/.cache}/kiri-state.conf"

# ---- the command shortcuts niri2kiri.py made from niri's spawn binds --------------------------------------
removed_binds=false
for f in "$data"/applications/kiri-bind-*.desktop; do
    [ -f "$f" ] && grep -q '^X-Kiri-Niri-Bind=true' "$f" || continue
    rm -f "$f"
    removed_binds=true
    # the key the user may have changed in System Settings is stored under [services]
    $purge && delete_group "$config/kglobalshortcutsrc" "services][$(basename "$f")"
    $purge && delete_group "${XDG_STATE_HOME:-$HOME/.local/state}/kglobalshortcutsstaterc" "services][$(basename "$f")"
done
if $removed_binds; then
    command -v kbuildsycoca6 >/dev/null 2>&1 && kbuildsycoca6 --noincremental >/dev/null 2>&1 || true
    echo "Removed the command shortcuts made from niri's spawn binds."
fi

# ---- settings and shortcuts ------------------------------------------------------------------------------
if $purge; then
    # kglobalaccel forgets shortcuts of a component that is no longer running
    q org.kde.kglobalaccel /component/kiri org.kde.kglobalaccel.Component.cleanUp
    delete_group "$config/kglobalshortcutsrc" kiri
    delete_group "${XDG_STATE_HOME:-$HOME/.local/state}/kglobalshortcutsstaterc" kiri
    delete_group "$config/kwinrc" Kiri-install
    delete_group "$config/kwinrc" Script-kiri
    d Plugins kiriEnabled
    rm -f "$config/kiri-settings-backup" "$config/kirirc"
    q org.kde.KWin /KWin org.kde.KWin.reconfigure
    echo "Deleted Kiri's settings and shortcuts."
else
    echo "Kept Kiri's settings and shortcuts; installing again brings them back."
fi

rows=$(kreadconfig6 --file kwinrc --group Desktops --key Rows --default 1)
[ "$rows" -gt 1 ] && echo "Your desktops stay one above the other ($rows rows); change it in System Settings > Virtual Desktops."
echo "Kiri removed."
$relogin || exit 0
echo "Log out and log back in to finish (KWin keeps Kiri's effects loaded until then)."
if ! $yes && [ -r /dev/tty ] && ask "Log out now?"; then
    qb=${qdbus:-false}
    "$qb" org.kde.Shutdown /Shutdown org.kde.Shutdown.logout >/dev/null 2>&1 ||
        "$qb" org.kde.ksmserver /KSMServer org.kde.KSMServerInterface.logout 0 0 0 >/dev/null 2>&1 ||
        echo "Couldn't log out automatically; please log out yourself." >&2
fi
