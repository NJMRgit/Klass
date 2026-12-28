#!/bin/sh
# Removes what install.sh put on this machine: the Klass script, the klass_animations effect, the compiled
# effects (klass_decorations, klass_desktop_switch, klass_motion, klass_swipe, klass_mirror, klass_overview, plus the
# folded-in glassfix / kwin4_effect_shapecorners effects and their settings pages), the bundled Dorkly application
# style, Klass colour schemes, QML popup fixes and the unified Klass Plasma style, and the build cache, and turns Plasma's own effects back on.
# On atomic distros it also removes the effects in ~/.local/lib/qt6/plugins, the QT_PLUGIN_PATH/QML_IMPORT_PATH files and the klass-build container.
# It lists what it is going to do and asks first, then asks again whether to delete your Klass settings and
# shortcuts too. Keep them if you only want Klass gone for a while: installing it again brings everything back as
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
echo "This removes Klass. It will:"
echo "  - switch back to Plasma mode: Plasma's effects, your focus policy, wrap-around and desktop rows come back"
echo "  - give back the keys Klass put on KWin's own actions (keys you set yourself stay)"
echo "  - remove the Klass KWin script, the klass-mode and klass-update commands (and their timers) and the shortcut"
echo "  - remove Klass's compiled effects and settings page, the bundled Dorkly style, Klass colour schemes, QML popup fixes and the unified Klass Plasma style, and the build files in ~/.cache/klass-build (sudo only for effects an older install put in Qt's plugin folder)"
own_plugins=$HOME/.local/lib/qt6/plugins
[ -n "$(find "$own_plugins/kwin" -name 'klass_*.so' -o -name 'kcm_klass.so' 2>/dev/null | head -1)" ] || [ -f "$config_dir/environment.d/klass.conf" ] || [ -f "$config_dir/environment.d/klass-qml.conf" ] &&
    echo "  - remove the effects in $own_plugins, the QT_PLUGIN_PATH/QML_IMPORT_PATH files for them and the klass-build container"
ls "$data"/applications/klass-bind-*.desktop >/dev/null 2>&1 &&
    echo "  - remove the command shortcuts niri2klass.py made from niri's spawn binds"
if [ "$purge" = true ]; then
    echo "  - delete Klass's settings and shortcuts"
elif [ "$purge" = ask ] && ! $yes; then
    echo "  - and, if you say so, delete Klass's settings and shortcuts"
fi
if ! $yes; then
    [ -r /dev/tty ] || { echo "uninstall.sh: no terminal to ask on; run it with --yes" >&2; exit 2; }
    ask "Go on?" || { echo "Nothing removed."; exit 0; }
    if [ "$purge" = ask ]; then
        if ask "Also delete Klass's settings and shortcuts? (No keeps them for a reinstall)"; then purge=true; else purge=false; fi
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
    # written back into the same file, not moved over it: a symlinked config (stow, home-manager) stays a symlink and keeps its mode
    awk -v g="[$2]" '/^\[/ { skip = ($0 == g) } !skip' "$1" >"$1.klass-tmp" && cat "$1.klass-tmp" >"$1"
    rm -f "$1.klass-tmp"
}

# KWin keeps loaded effects until the next login, and changes it can't be told about wait for one too
relogin=false
"${qdbus:-false}" org.kde.KWin /KWin >/dev/null 2>&1 || relogin=true

# ---- Plasma mode first: the script and the klass_* effects stop, Plasma's effects and your focus policy, wrap-around
# and rows come back (the script gives Plasma's borrowed shortcuts back when it stops) ----------------------------
klass_mode=$(command -v klass-mode || echo "$HOME/.local/bin/klass-mode")
if [ -x "$klass_mode" ]; then
    "$klass_mode" plasma --no-osd || true
else
    w Plugins klassEnabled false
    q org.kde.KWin /Scripting org.kde.kwin.Scripting.unloadScript klass
fi
# ---- the keys Klass gave to KWin's own actions (Plasma-mode twins): taken back, your own keys stay ----------------
twins="$config/klass-twins.conf"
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
for e in klass_animations klass_decorations klass_desktop_switch klass_motion klass_swipe klass_mirror klass_overview; do
    d Plugins ${e}Enabled
    q org.kde.KWin /Effects org.kde.kwin.Effects.unloadEffect $e
done
# what versions up to 0.10.5 left in kwinrc
old_install=false
for k in effectsEnabled motionEnabled swipeEnabled overviewEnabled decorations010; do
    [ -n "$(kreadconfig6 --file kwinrc --group Klass-install --key $k)" ] && old_install=true
done
if $old_install; then
    for e in slide overview kwin4_effect_geometry_change fade scale glide maximize; do
        d Plugins ${e}Enabled
    done
    for k in effectsEnabled motionEnabled swipeEnabled overviewEnabled decorations010; do
        d Klass-install $k
    done
fi
policy=$(kreadconfig6 --file kwinrc --group Klass-install --key focusPolicyBefore)
[ -n "$policy" ] && w Windows FocusPolicy "$policy"
rollover=$(kreadconfig6 --file kwinrc --group Klass-install --key rollOverBefore)
[ -n "$rollover" ] && w Windows RollOverDesktops "$rollover"
delete_group "$config/kwinrc" Klass-mode
d Klass-install focusPolicyBefore
d Klass-install rollOverBefore
d Plugins klassEnabled
q org.kde.KWin /KWin org.kde.KWin.reconfigure
# the updater: timers and path/login units first, then its command and state
klass_units="klass-update.timer klass-update-kwin.path klass-update-gone.path klass-update-login.service klass-theme-radius.service klass-theme-radius.path klass-kde-repair.service klass-kde-repair.path"
if command -v systemctl >/dev/null 2>&1; then
    # shellcheck disable=SC2086
    systemctl --user disable --now $klass_units >/dev/null 2>&1 || true
fi
sysd=$config_dir/systemd/user
rm -f "$sysd"/klass-update.service "$sysd"/klass-update.timer "$sysd"/klass-update-kwin.service "$sysd"/klass-update-kwin.path "$sysd"/klass-update-login.service "$sysd"/klass-update-gone.service "$sysd"/klass-update-gone.path "$sysd"/klass-theme-radius.service "$sysd"/klass-theme-radius.path "$sysd"/klass-kde-repair.service "$sysd"/klass-kde-repair.path
rm -f "$sysd"/default.target.wants/klass-update-login.service "$sysd"/default.target.wants/klass-update-kwin.path "$sysd"/default.target.wants/klass-update-gone.path "$sysd"/timers.target.wants/klass-update.timer "$sysd"/default.target.wants/klass-theme-radius.path "$sysd"/default.target.wants/klass-kde-repair.path
command -v systemctl >/dev/null 2>&1 && systemctl --user daemon-reload >/dev/null 2>&1 || true
for mo in "$data"/locale/*/LC_MESSAGES/klass.mo; do
    [ -f "$mo" ] || continue
    rm -f "$mo"
    rmdir "$(dirname "$mo")" "$(dirname "$(dirname "$mo")")" 2>/dev/null || true
done
if [ -f "$data/klass/theme-integrate.py" ] && command -v python3 >/dev/null 2>&1; then
    python3 "$data/klass/theme-integrate.py" --restore-all >/dev/null 2>&1 || true
fi
rm -rf "$data/klass" "${XDG_CACHE_HOME:-$HOME/.cache}/klass-update"
rm -f "${XDG_STATE_HOME:-$HOME/.local/state}/klass/integrations.json"
rmdir "${XDG_STATE_HOME:-$HOME/.local/state}/klass" 2>/dev/null || true
current_theme=$(kreadconfig6 --file "$config_dir/plasmarc" --group Theme --key name 2>/dev/null || true)
if [ "$current_theme" = "klass" ] || [ "$current_theme" = "klass-opaque" ]; then
    fallback_theme=breeze-dark
    plasma-apply-desktoptheme "$fallback_theme" >/dev/null 2>&1 || kwriteconfig6 --file "$config_dir/plasmarc" --group Theme --key name "$fallback_theme" >/dev/null 2>&1 || true
fi
rm -rf "$data/plasma/desktoptheme/klass" "$data/plasma/desktoptheme/klass-opaque"
rm -f "$HOME/.local/bin/klass-update" "$HOME/.local/bin/klass"
rm -f "$HOME/.local/bin/niri2klass" "$HOME/.local/bin/klass-mode" "$data/applications/klass-mode.desktop"
# man pages and shell completions
for t in klass-mode klass-update niri2klass; do
    rm -f "$data/man/man1/$t.1" "$data/bash-completion/completions/$t" "$data/zsh/site-functions/_$t" "$config_dir/fish/completions/$t.fish"
done
rmdir "$data/man/man1" "$data/man" "$data/bash-completion/completions" "$data/bash-completion" "$data/zsh/site-functions" "$data/zsh" "$config_dir/fish/completions" "$config_dir/fish" 2>/dev/null || true
$purge && delete_group "$config/kglobalshortcutsrc" "services][klass-mode.desktop"
$purge && delete_group "${XDG_STATE_HOME:-$HOME/.local/state}/kglobalshortcutsstaterc" "services][klass-mode.desktop"
command -v kbuildsycoca6 >/dev/null 2>&1 && kbuildsycoca6 --noincremental >/dev/null 2>&1 || true

# ---- files -----------------------------------------------------------------------------------------------
# the package a system file belongs to (the AUR's kwin-klass, a distro package), empty when none: such files are not ours to delete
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
kpackagetool6 --type=KWin/Script --remove klass >/dev/null 2>&1 || true
kpackagetool6 --type=KWin/Effect --remove klass_animations >/dev/null 2>&1 || true
# the plugin dir of the Qt tools, plus the usual ones in case the dev tools are gone
plugins_file=$(mktemp) || exit 1
find "$plugindir/kwin/effects/plugins" /usr/lib/qt6/plugins/kwin/effects/plugins /usr/lib64/qt6/plugins/kwin/effects/plugins /usr/lib/*/qt6/plugins/kwin/effects/plugins -name 'klass_*.so' 2>/dev/null | sort -u >"$plugins_file" || true
if [ -s "$plugins_file" ]; then
    echo "Removing the compiled effects (sudo rm):"
    cat "$plugins_file"
    while IFS= read -r f; do
        [ -n "$f" ] && sudo_rm "$f"
    done <"$plugins_file"
    relogin=true
fi
rm -f "$plugins_file"
settings_pages_file=$(mktemp) || exit 1
find "$plugindir/kwin/effects/configs" /usr/lib/qt6/plugins/kwin/effects/configs /usr/lib64/qt6/plugins/kwin/effects/configs /usr/lib/*/qt6/plugins/kwin/effects/configs -name 'kcm_klass.so' 2>/dev/null | sort -u >"$settings_pages_file" || true
while IFS= read -r f; do
    [ -n "$f" ] && sudo_rm "$f"
done <"$settings_pages_file"
rm -f "$settings_pages_file"
# the effects built into /usr (install.sh outside atomic distros) put their shaders there too; left behind, they block
# a package (the AUR's kwin-klass) from installing
shaders_file=$(mktemp) || exit 1
find /usr/share/kwin/shaders /usr/local/share/kwin/shaders -name 'klass_*' 2>/dev/null >"$shaders_file" || true
while IFS= read -r f; do
    [ -n "$f" ] && sudo_rm "$f"
done <"$shaders_file"
rm -f "$shaders_file"
rm -rf "${XDG_CACHE_HOME:-$HOME/.cache}/klass-build"
# atomic distros: effects in the home dir, the plugin path files and the build container
# Klass also installs its folded-in Glass and Rounded Corners plugins here; remove only the
# ~/.local copies (the system package versions, if any, stay untouched).
home_effects_file=$(mktemp) || exit 1
find "$own_plugins/kwin" \( -name 'klass_*.so' -o -name 'kcm_klass.so' -o -name 'glassfix.so' \
    -o -name 'kwin4_effect_shapecorners.so' -o -name 'kwin_glassfix_config.so' \
    -o -name 'kwin_shapecorners_config.so' \) 2>/dev/null >"$home_effects_file" || true
home_kcm=$own_plugins/plasma/kcms/systemsettings/kcm_kwin_effects.so
if [ -s "$home_effects_file" ] || [ -f "$home_kcm" ]; then
    while IFS= read -r f; do
        [ -n "$f" ] && rm -f -- "$f"
    done <"$home_effects_file"
    rm -f "$home_kcm"
    rm -f "$data"/kwin/shaders/klass_* "$data"/kwin/shaders/shapecorners.frag "$data"/kwin/shaders/shapecorners_core.frag
    relogin=true
fi
rm -f "$home_effects_file"
# the bundled Dorkly style, Klass colour schemes and unified Klass Plasma style (installed by install.sh)
rm -f "$own_plugins/styles/dorkly6.so" "$own_plugins/styles/darklyfork6.so" "$data/kstyle/themes/dorkly.themerc" "$data/kstyle/themes/darklyfork.themerc" "$data/color-schemes/klass.colors" "$data/color-schemes/klass-opaque.colors" "$data/color-schemes/glassd.colors" "$data/color-schemes/glassd-opaque.colors"
# New installs keep Klass's QML shadow modules in ~/.local/share/klass (removed above). Older Klass versions wrote into
# ~/.local/lib/qt6/qml/org/kde; never delete a directory there unless it is clearly Klass's, and back it up when it is.
for qml_style in desktop breeze; do
    qml_dir=$data/lib/qt6/qml/org/kde/$qml_style
    [ -e "$qml_dir" ] || continue
    if [ -f "$qml_dir/KlassPopup.js" ] && [ ! -L "$qml_dir/KlassPopup.js" ]; then
        qml_backup=$qml_dir.klass-backup
        rm -rf -- "$qml_backup" 2>/dev/null || true
        if mv -- "$qml_dir" "$qml_backup"; then
            echo "Moved the old Klass QML override $qml_dir to $qml_backup."
        else
            echo "Could not move $qml_dir aside; remove it yourself if it is Klass's." >&2
        fi
    else
        echo "Leaving $qml_dir: it does not look like a Klass-installed directory." >&2
    fi
done
if [ -f "$config_dir/kdeglobals" ] && command -v kwriteconfig6 >/dev/null 2>&1; then
    case "$(kreadconfig6 --file "$config_dir/kdeglobals" --group KDE --key widgetStyle 2>/dev/null)" in
        Dorkly|DarklyFork)
            kwriteconfig6 --file "$config_dir/kdeglobals" --group KDE --key widgetStyle --delete
            ;;
    esac
    case "$(kreadconfig6 --file "$config_dir/kdeglobals" --group General --key ColorScheme 2>/dev/null)" in
        klass|klass-opaque|glassd|glassd-opaque)
            kwriteconfig6 --file "$config_dir/kdeglobals" --group General --key ColorScheme --delete
            kwriteconfig6 --file "$config_dir/kdeglobals" --group General --key ColorSchemeHash --delete
            ;;
    esac
fi
find "$HOME/.local/lib/qt6" -type d -empty -delete 2>/dev/null || true
rmdir "$data/kwin/shaders" 2>/dev/null || true
rm -f "$config_dir/environment.d/klass.conf" "$config_dir/plasma-workspace/env/klass.sh" \
    "$config_dir/environment.d/klass-qml.conf" "$config_dir/plasma-workspace/env/klass-qml.sh" \
    "$config_dir/environment.d/klass-path.conf" "$config_dir/plasma-workspace/env/klass-path.sh" \
    "$config_dir/environment.d/50-darkly-fork.conf" "$config_dir/plasma-workspace/env/50-darkly-fork.sh" \
    "$config_dir/environment.d/50-dorkly.conf" "$config_dir/plasma-workspace/env/50-dorkly.sh"
rmdir "$data/kwin/shaders" "$own_plugins/plasma/kcms/systemsettings" "$own_plugins/plasma/kcms" "$own_plugins/plasma" "$own_plugins/kwin/effects/configs" "$own_plugins/kwin/effects" "$own_plugins/kwin" "$own_plugins/styles" "$own_plugins" "$data/kstyle/themes" "$data/kstyle" "$data/color-schemes" "$HOME/.local/lib/qt6" "$HOME/.local/lib" "$sysd" "$config_dir/systemd" "$config_dir/environment.d" "$config_dir/plasma-workspace/env" "$config_dir/plasma-workspace" 2>/dev/null || true
if command -v toolbox >/dev/null 2>&1 && toolbox list -c 2>/dev/null | awk '$2 == "klass-build" { f = 1 } END { exit !f }'; then
    toolbox rm --force klass-build >/dev/null 2>&1 && echo "Removed the klass-build toolbox."
fi
if command -v distrobox >/dev/null 2>&1 && distrobox list 2>/dev/null | awk -F'|' '{ gsub(/ /, "", $2) } $2 == "klass-build" { f = 1 } END { exit !f }'; then
    distrobox rm --force klass-build >/dev/null 2>&1 && echo "Removed the klass-build distrobox."
fi
for icon in "$data/icons/hicolor/scalable/apps/klass.svg" "$data/icons/hicolor/48x48/apps/klass.png"; do
    [ -L "$icon" ] && rm -f "$icon"
done
rmdir "$data/icons/hicolor/scalable/apps" "$data/icons/hicolor/scalable" "$data/icons/hicolor/48x48/apps" "$data/icons/hicolor/48x48" 2>/dev/null || true
# the layout the script saves between sessions (a cache; it only restores the columns after a restart)
rm -f "${XDG_CACHE_HOME:-$HOME/.cache}/klass-state.conf"

# ---- the command shortcuts niri2klass.py made from niri's spawn binds --------------------------------------
removed_binds=false
for f in "$data"/applications/klass-bind-*.desktop; do
    [ -f "$f" ] && grep -q '^X-Klass-Niri-Bind=true' "$f" || continue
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
    q org.kde.kglobalaccel /component/klass org.kde.kglobalaccel.Component.cleanUp
    delete_group "$config/kglobalshortcutsrc" klass
    delete_group "${XDG_STATE_HOME:-$HOME/.local/state}/kglobalshortcutsstaterc" klass
    delete_group "$config/kwinrc" Klass-install
    delete_group "$config/kwinrc" Script-klass
    d Plugins klassEnabled
    rm -f "$config/klass-settings-backup" "$config/klassrc" "$config/klass-theme-defaults" "$config/klass-theme-overrides.json" "$config/klass-theme-schedule.json" "$HOME/.config/klass-theme-schedule.json" "$HOME/.klass-schedule"
    klass_state=${XDG_STATE_HOME:-$HOME/.local/state}/klass
    if [ -L "$klass_state" ]; then
        echo "Leaving $klass_state: it is a symbolic link." >&2
    elif [ -d "$klass_state" ]; then
        if [ -O "$klass_state" ]; then
            rm -rf -- "$klass_state"
        else
            echo "Leaving $klass_state: it is not owned by this user." >&2
        fi
    elif [ -e "$klass_state" ]; then
        rm -f -- "$klass_state"
    fi
    for marker_dir in "${XDG_CACHE_HOME:-$HOME/.cache}" "$HOME/.cache" "${XDG_RUNTIME_DIR:-}"; do
        [ -n "$marker_dir" ] || continue
        for marker in "$marker_dir"/klass-settings-open-*; do
            [ -f "$marker" ] && [ ! -L "$marker" ] && rm -f -- "$marker"
        done
    done
    q org.kde.KWin /KWin org.kde.KWin.reconfigure
    echo "Deleted Klass's settings and shortcuts."
else
    echo "Kept Klass's settings and shortcuts; installing again brings them back."
fi

rows=$(kreadconfig6 --file kwinrc --group Desktops --key Rows --default 1)
[ "$rows" -gt 1 ] && echo "Your desktops stay one above the other ($rows rows); change it in System Settings > Virtual Desktops."
echo "Klass removed."
$relogin || exit 0
echo "Log out and log back in to finish (KWin keeps Klass's effects loaded until then)."
if ! $yes && [ -r /dev/tty ] && ask "Log out now?"; then
    qb=${qdbus:-false}
    "$qb" org.kde.Shutdown /Shutdown org.kde.Shutdown.logout >/dev/null 2>&1 ||
        "$qb" org.kde.ksmserver /KSMServer org.kde.KSMServerInterface.logout 0 0 0 >/dev/null 2>&1 ||
        echo "Couldn't log out automatically; please log out yourself." >&2
fi
