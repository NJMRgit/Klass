#!/usr/bin/env python3
"""Turn a niri config.kdl into Klass's shortcuts and settings.

Run "niri2klass --help" for the usage, or "man niri2klass".

With --apply the keys go into Klass's own key fields (kwinrc [Script-klass], key1_<action> and key2_<action>), which a
running Klass picks up like its other settings: no new login needed. Without --apply the [klass] section for
kglobalshortcutsrc is printed (Klass has to have run once for that). Things Klass can't do are listed on stderr.
"""
import argparse
import colorsys
from decimal import Decimal
import json
import math
import os
import re
import shlex
import subprocess
import sys
import tempfile
from pathlib import Path

PROG = "niri2klass"


class KDLParseError(Exception):
    """The niri config could not be parsed: never treat it as an empty config."""


def tr_noop(text):
    """Marks a text for translation (tools/i18n-extract.sh) and returns it as it is: the lines are English here, the settings
    page translates the reasons it shows (the text after the last ": " of a line), so a program that reads them still can."""
    return text


def die(message, code=1):
    """A runtime failure: one line on stderr, exit status 1."""
    print(f"{PROG}: {message}", file=sys.stderr)
    sys.exit(code)


def tool_version():
    """The installed Klass version, else the repository's metadata.json, else "unknown"."""
    data = Path(os.environ.get("XDG_DATA_HOME") or "~/.local/share").expanduser()
    here = Path(__file__).resolve().parent
    for source in (data / "klass" / "version", here.parent / "package" / "metadata.json", here / "package" / "metadata.json"):
        try:
            text = source.read_text()
        except OSError:
            continue
        found = re.search(r'"Version": *"([^"]*)"', text) if source.suffix == ".json" else None
        value = found.group(1) if found else text.strip()
        if value:
            return value
    return "unknown"


DEFAULT_SHORTCUTS = str(Path(os.environ.get("XDG_CONFIG_HOME") or "~/.config") / "kglobalshortcutsrc")

# Embedded copy of defaultWindowRules from src/lib/config/definition.ts (kept in sync by tools/test-niri2klass.py);
# installed niri2klass has no source tree next to it.
BUILTIN_DEFAULT_WINDOW_RULES_JSON = '[{"class":"(org\\\\.kde\\\\.)?plasmashell","tile":false},{"class":"(org\\\\.kde\\\\.)?polkit-kde-authentication-agent-1","tile":false},{"class":"(org\\\\.kde\\\\.)?kded6","tile":false},{"class":"(org\\\\.kde\\\\.)?kcalc","tile":false},{"class":"(org\\\\.kde\\\\.)?kfind","tile":true},{"class":"(org\\\\.kde\\\\.)?kruler","tile":false},{"class":"(org\\\\.kde\\\\.)?krunner","tile":false},{"class":"(org\\\\.kde\\\\.)?spectacle","tile":false},{"class":"wl-copy|wl-paste","caption":"wl-clipboard","tile":false},{"class":"steam","caption":"Steam Big Picture Mode","tile":false},{"class":"zoom","caption":"Zoom Cloud Meetings|zoom|zoom <2>","tile":false},{"class":"(org\\\\.mozilla\\\\.)?(firefox|firefox-esr|librewolf|zen|floorp|waterfox)","caption":"Picture-in-Picture","tile":false},{"class":"(org\\\\.chromium\\\\.Chromium|com\\\\.google\\\\.Chrome|com\\\\.brave\\\\.Browser|chromium|chromium-browser|[Gg]oogle-chrome|brave-browser|vivaldi-stable|microsoft-edge|opera)","caption":"Picture in picture","tile":false},{"class":"jetbrains-.*","caption":"splash","tile":false},{"class":"jetbrains-.*","caption":"Unstash Changes|Paths Affected by stash@.*","tile":true}]'

ACTIONS = {
    "focus-column-left": "focus-left",
    "focus-column-right": "focus-right",
    "focus-window-up": "focus-up",
    "focus-window-down": "focus-down",
    "focus-column-first": "focus-start",
    "focus-column-last": "focus-end",
    "move-column-left": "column-move-left",
    "move-column-right": "column-move-right",
    "move-window-up": "window-move-up",
    "move-window-down": "window-move-down",
    "move-column-to-first": "column-move-start",
    "move-column-to-last": "column-move-end",
    "focus-workspace-down": "desktop-next",
    "focus-workspace-up": "desktop-previous",
    "move-column-to-workspace-down": "column-move-to-next-desktop",
    "move-column-to-workspace-up": "column-move-to-previous-desktop",
    "move-window-to-workspace-down": "window-move-to-next-desktop",
    "move-window-to-workspace-up": "window-move-to-previous-desktop",
    "consume-or-expel-window-left": "window-consume-or-expel-left",
    "consume-or-expel-window-right": "window-consume-or-expel-right",
    "switch-focus-between-floating-and-tiling": "window-switch-focus-floating-tiling",
    "consume-window-into-column": "window-consume-into-column",
    "expel-window-from-column": "window-expel-from-column",
    "switch-preset-column-width": "cycle-preset-widths",
    "switch-preset-column-width-back": "cycle-preset-widths-reverse",
    "maximize-column": "column-width-maximize",
    "maximize-window-to-edges": "window-maximize-to-edges",
    "fullscreen-window": "window-toggle-fullscreen",
    "toggle-windowed-fullscreen": "window-toggle-windowed-fullscreen",
    "center-column": "grid-scroll-focused",
    "toggle-window-floating": "window-toggle-floating",
    "toggle-column-tabbed-display": "column-toggle-tabbed",
    "close-window": "window-close",
    "toggle-overview": "overview",
    "show-hotkey-overlay": "show-hotkey-overlay",
    "expand-column-to-available-width": "column-width-expand",
    "switch-preset-window-height": "window-height-cycle-presets",
    "switch-preset-window-height-back": "window-height-cycle-presets-reverse",
    "reset-window-height": "window-height-reset",
    "focus-window-or-workspace-up": "focus-window-or-desktop-up",
    "focus-window-or-workspace-down": "focus-window-or-desktop-down",
    "move-window-up-or-to-workspace-up": "window-move-up-or-to-desktop-up",
    "move-window-down-or-to-workspace-down": "window-move-down-or-to-desktop-down",
    "focus-column-right-or-first": "focus-column-right-or-first",
    "focus-column-left-or-last": "focus-column-left-or-last",
    "focus-window-down-or-column-left": "focus-window-down-or-column-left",
    "focus-window-down-or-column-right": "focus-window-down-or-column-right",
    "focus-window-up-or-column-left": "focus-window-up-or-column-left",
    "focus-window-up-or-column-right": "focus-window-up-or-column-right",
    "focus-window-top": "focus-window-top",
    "focus-window-bottom": "focus-window-bottom",
    "focus-window-down-or-top": "focus-window-down-or-top",
    "focus-window-up-or-bottom": "focus-window-up-or-bottom",
    "swap-window-left": "window-swap-left",
    "swap-window-right": "window-swap-right",
    "center-window": "grid-scroll-focused",
    "center-visible-columns": "column-center-visible",
    "focus-monitor-left": "focus-monitor-left",
    "focus-monitor-right": "focus-monitor-right",
    "focus-monitor-up": "focus-monitor-up",
    "focus-monitor-down": "focus-monitor-down",
    "focus-monitor-next": "focus-monitor-next",
    "focus-monitor-previous": "focus-monitor-previous",
    "move-column-to-monitor-left": "column-move-to-monitor-left",
    "move-column-to-monitor-right": "column-move-to-monitor-right",
    "move-column-to-monitor-up": "column-move-to-monitor-up",
    "move-column-to-monitor-down": "column-move-to-monitor-down",
    "move-column-to-monitor-next": "column-move-to-monitor-next",
    "move-column-to-monitor-previous": "column-move-to-monitor-previous",
    "move-window-to-monitor-left": "window-move-to-monitor-left",
    "move-window-to-monitor-right": "window-move-to-monitor-right",
    "move-window-to-monitor-up": "window-move-to-monitor-up",
    "move-window-to-monitor-down": "window-move-to-monitor-down",
    "move-window-to-monitor-next": "window-move-to-monitor-next",
    "move-window-to-monitor-previous": "window-move-to-monitor-previous",
    "focus-workspace-previous": "desktop-previous-used",
    "move-workspace-down": "desktop-move-down",
    "move-workspace-up": "desktop-move-up",
    "move-window-to-floating": "window-move-to-floating",
    "move-window-to-tiling": "window-move-to-tiling",
    "focus-floating": "focus-floating",
    "focus-tiling": "focus-tiling",
    "focus-window-previous": "focus-window-previous",
    "open-overview": "overview-open",
    "toggle-window-rule-opacity": "window-toggle-rule-opacity",
    "close-overview": "overview-close",
    # in niri's scrolling layout the width of a window is the width of its column
    "switch-preset-window-width": "cycle-preset-widths",
    "switch-preset-window-width-back": "cycle-preset-widths-reverse",
    "set-window-fullscreen": "window-set-fullscreen",
    "unset-window-fullscreen": "window-unset-fullscreen",
    "set-windowed-fullscreen": "window-set-windowed-fullscreen",
    "unset-windowed-fullscreen": "window-unset-windowed-fullscreen",
    "set-window-maximized-to-edges": "window-set-maximized-to-edges",
    "unset-window-maximized-to-edges": "window-unset-maximized-to-edges",
    # with one output these do what the plain action does (niri: no output in that direction)
    "focus-window-or-monitor-up": "focus-up",
    "focus-window-or-monitor-down": "focus-down",
    "focus-column-or-monitor-left": "focus-left",
    "focus-column-or-monitor-right": "focus-right",
    "move-column-left-or-to-monitor-left": "column-move-left",
    "move-column-right-or-to-monitor-right": "column-move-right",
}
# the same actions with focus=false (the focus stays where it was)
NO_FOCUS = {
    "move-column-left": "column-move-left-no-focus",
    "move-column-right": "column-move-right-no-focus",
    "move-column-to-first": "column-move-start-no-focus",
    "move-column-to-last": "column-move-end-no-focus",
    "move-window-up": "window-move-up-no-focus",
    "move-window-down": "window-move-down-no-focus",
    "swap-window-left": "window-swap-left-no-focus",
    "swap-window-right": "window-swap-right-no-focus",
}
NUMBERED = {
    "focus-workspace": "desktop-{}",
    "move-column-to-workspace": "column-move-to-desktop-{}",
    "move-window-to-workspace": "window-move-to-desktop-{}",
    "focus-column": "focus-{}",
    "focus-window-in-column": "focus-window-in-column-{}",
    "move-column-to-index": "column-move-to-column-{}",
}
NUMBERED_NO_FOCUS = {
    "move-column-to-index": "column-move-to-column-no-focus-{}",
}
NO_FOCUS_SLOTS = 12  # how many numbered no-focus actions Klass has
SIZE_SLOTS = 12  # how many column-width-set-N and window-height-set-N actions Klass has
MODIFIERS = {"mod": "Meta", "super": "Meta", "win": "Meta", "ctrl": "Ctrl", "control": "Ctrl", "shift": "Shift", "alt": "Alt"}
KEYS = {
    "page_down": "PgDown", "page_up": "PgUp", "next": "PgDown", "prior": "PgUp",
    "comma": ",", "period": ".", "slash": "/", "backslash": "\\", "minus": "-", "equal": "=", "plus": "+",
    "bracketleft": "[", "bracketright": "]", "semicolon": ";", "apostrophe": "'", "grave": "`",
    "return": "Return", "space": "Space", "tab": "Tab", "escape": "Esc", "backspace": "Backspace",
    "delete": "Del", "insert": "Ins", "home": "Home", "end": "End", "print": "Print",
    "left": "Left", "right": "Right", "up": "Up", "down": "Down",
}


MOD_KEYS = {"super": "Meta", "alt": "Alt", "ctrl": "Ctrl", "shift": "Shift"}  # niri's mod-key names -> Klass's
# The pointer triggers of niri's binds that Klass's effect can take: the wheel and the mouse buttons.
# TouchpadScroll* is continuous in KWin (no ticks to count) and TabletStylusButton* has no KWin hook.
POINTER_TRIGGERS = ["WheelScrollDown", "WheelScrollUp", "WheelScrollLeft", "WheelScrollRight",
                    "MouseLeft", "MouseRight", "MouseMiddle", "MouseForward", "MouseBack"]


def convert_key(niri_key, mod="Meta"):
    """`mod` is what niri's Mod stands for (input { mod-key }): Klass's name of that modifier, Meta (Super) by default."""
    *mods, key = niri_key.split("+")
    out = []
    for m in mods:
        if m.lower() not in MODIFIERS:
            return None
        out.append(mod if m.lower() == "mod" else MODIFIERS[m.lower()])
    if re.fullmatch(r"F\d{1,2}", key, re.I):
        key = key.upper()
    elif len(key) == 1:
        key = key.upper()
    elif key.lower() in KEYS:
        key = KEYS[key.lower()]
    else:
        return None  # mouse wheel, XF86 keys etc.
    order = ["Meta", "Ctrl", "Alt", "Shift"]
    return "+".join(sorted(set(out), key=order.index) + [key])


def convert_pointer_key(niri_key, mod="Meta"):
    """"Mod+Ctrl+WheelScrollDown" -> "Meta+Ctrl+WheelScrollDown" (Klass's pointerBinds setting names triggers like niri does)"""
    *mods, last = niri_key.split("+")
    trigger = next((t for t in POINTER_TRIGGERS if t.lower() == last.lower()), None)
    keys = convert_key("+".join(mods + ["A"]), mod) if trigger else None
    return None if keys is None else keys[:-1] + trigger


# why a niri action has no Klass action (a regex on the name, the reason that is told)
UNMAPPED = [
    (r"^(spawn|spawn-sh)$", tr_noop("starts a program: a Plasma command shortcut (tools/niri2klass.py --apply makes them)")),
    (r"^screenshot", tr_noop("screenshots are Spectacle's")),
    (r"^(quit|suspend|power-off-monitors|power-on-monitors|change-vt|toggle-touchpad|do-screen-transition)$", tr_noop("session and hardware actions are Plasma's")),
    (r"^switch-layout$", tr_noop("keyboard layouts are Plasma's")),
    (r"^toggle-keyboard-shortcuts-inhibit$", tr_noop("KWin has its own shortcut inhibit key")),
    (r"^(set-dynamic-cast|clear-dynamic-cast|stop-cast)", tr_noop("screencast targets are Plasma's")),
    (r"^(toggle-debug-tint|debug-toggle)", tr_noop("niri renderer debugging")),
    (r"monitor", tr_noop("monitors are numbered by position, not named, and workspaces are not tied to a monitor (the nearest are focus-monitor-*, move-*-to-monitor-* and screen-switch)")),
    (r"^(focus-workspace|move-(window|column)-to-workspace)$", tr_noop("this workspace reference is not mapped (a name with focus=false, or more than 12 names)")),
    (r"-by-id$|^focus-window$|^load-config-file$|^mru-", tr_noop("IPC and window switcher actions cannot be bound")),
]


def unmapped_reason(name, args):
    return next((reason for regex, reason in UNMAPPED if re.search(regex, name)), tr_noop("Klass has no such action"))


def key_reason(niri_key):
    trigger = niri_key.split("+")[-1]
    if re.match(r"TouchpadScroll", trigger):
        return tr_noop("touchpad scrolling gives KWin no ticks to bind")
    if re.match(r"TabletStylusButton", trigger):
        return tr_noop("stylus buttons have no KWin hook")
    if re.fullmatch(r"Mod|Super|Ctrl|Control|Shift|Alt|Win", trigger, re.I):
        return tr_noop("a modifier on its own cannot be bound")
    if re.match(r"XF86", trigger, re.I):
        return tr_noop("media and hardware keys are Plasma's (tools/niri2klass.py --apply makes command shortcuts of the spawn ones)")
    return tr_noop("key or modifier Klass does not know")


# ---- KDL parsing: a node is (name, args, props, children) ----

def tokenize(text):
    """Tokens: ("s", string) for words and quoted strings, ("q", string) for quoted ones, or one of { } ; = \\n /-"""
    toks, i, n = [], 0, len(text)
    while i < n:
        c = text[i]
        if text.startswith("//", i):
            j = text.find("\n", i)
            i = n if j < 0 else j
        elif text.startswith("/*", i):
            depth, i = 1, i + 2
            while i < n and depth:
                if text.startswith("/*", i):
                    depth, i = depth + 1, i + 2
                elif text.startswith("*/", i):
                    depth, i = depth - 1, i + 2
                else:
                    i += 1
            if depth:
                raise KDLParseError("unterminated block comment")
        elif text.startswith("/-", i):
            toks.append(("/-", "")); i += 2
        elif c == "\n":
            toks.append(("\n", "")); i += 1
        elif c.isspace():
            i += 1
        elif c == "\\" and text[i + 1:i + 2] in ("\n", "\r"):
            j = text.find("\n", i)
            if j < 0:
                raise KDLParseError("line continuation at end of file")
            i = j + 1
        elif c in "{};=":
            toks.append((c, "")); i += 1
        elif c == "(":  # type annotation like (u8)
            end = text.find(")", i)
            if end < 0:
                raise KDLParseError("unterminated type annotation")
            i = end + 1
        elif c == ")":
            raise KDLParseError("unexpected ')'")
        else:
            m = re.compile(r'r(#*)"').match(text, i)
            if m:
                end = text.find('"' + m.group(1), m.end())
                if end < 0:
                    raise KDLParseError("unterminated raw string")
                toks.append(("q", text[m.end():end])); i = end + 1 + len(m.group(1))
            elif c == '"':
                j, out = i + 1, ""
                while j < n and text[j] != '"':
                    if text[j] == "\n":
                        raise KDLParseError("newline in quoted string")
                    if text[j] == "\\" and j + 1 < n:
                        j += 1
                        out += {"n": "\n", "t": "\t", "r": "\r"}.get(text[j], text[j])
                    else:
                        out += text[j]
                    j += 1
                if j >= n:
                    raise KDLParseError("unterminated quoted string")
                toks.append(("q", out)); i = j + 1
            else:
                m = re.compile(r'[^\s{};="/\\]+(?:/(?!\*|/)[^\s{};="/\\]*)*').match(text, i)
                if not m:
                    i += 1
                    continue
                toks.append(("s", m.group())); i = m.end()
    return toks


def parse_nodes(toks, pos=0, nested=False):
    nodes = []
    while pos < len(toks):
        kind = toks[pos][0]
        if kind == "}":
            if nested:
                return nodes, pos
            raise KDLParseError("unexpected '}'")
        if kind in ("\n", ";"):
            pos += 1
            continue
        skip = kind == "/-"
        if skip:
            pos += 1
            if pos >= len(toks):
                raise KDLParseError("unexpected end of file after '/-'")
        if pos >= len(toks):
            raise KDLParseError("unexpected end of file")
        name_kind = toks[pos][0]
        if name_kind in "{};=" or name_kind in ("\n", "/-"):
            raise KDLParseError("expected a node name, got %r" % (name_kind,))
        name, args, props, children = toks[pos][1], [], {}, []
        pos += 1
        while pos < len(toks) and toks[pos][0] not in ("\n", ";", "}"):
            kind = toks[pos][0]
            if kind == "/-":
                pos += 1
                if pos >= len(toks):
                    raise KDLParseError("unexpected end of file after '/-'")
                if toks[pos][0] == "{":
                    _, pos = parse_nodes(toks, pos + 1, True)
                    if pos >= len(toks) or toks[pos][0] != "}":
                        raise KDLParseError("unclosed '{'")
                    pos += 1
                elif pos + 1 < len(toks) and toks[pos + 1][0] == "=":
                    if pos + 2 >= len(toks):
                        raise KDLParseError("property without a value")
                    pos += 3
                else:
                    pos += 1
            elif kind == "{":
                children, pos = parse_nodes(toks, pos + 1, True)
                if pos >= len(toks) or toks[pos][0] != "}":
                    raise KDLParseError("unclosed '{'")
                pos += 1
                break  # the node ends with its children
            elif pos + 1 < len(toks) and toks[pos + 1][0] == "=":
                if pos + 2 >= len(toks):
                    raise KDLParseError("property without a value")
                val_kind = toks[pos + 2][0]
                if val_kind in ("\n", ";", "{", "}", "=", "/-"):
                    raise KDLParseError("invalid property value")
                props[toks[pos][1]] = toks[pos + 2][1]; pos += 3
            elif kind == "=":
                raise KDLParseError("unexpected '='")
            else:
                args.append(toks[pos][1]); pos += 1
        if not skip:
            nodes.append((name, args, props, children))
    if nested:
        raise KDLParseError("unclosed '{'")
    return nodes, pos


def parse_kdl(path, depth=0):
    path = Path(path).expanduser()
    nodes = []
    try:
        parsed = parse_nodes(tokenize(path.read_text(errors="replace")))[0]
    except KDLParseError as error:
        raise KDLParseError("%s: malformed KDL: %s" % (path, error))
    except OSError as error:
        raise KDLParseError("can't read %s: %s" % (path, error.strerror or error))
    except (IndexError, ValueError, RecursionError) as error:
        raise KDLParseError("%s: malformed KDL: %s" % (path, error))
    for node in parsed:
        if node[0] == "include" and node[1]:
            included = (path.parent / Path(node[1][0]).expanduser())
            if depth > 8:
                print("# skipped: include", node[1][0], "(nested too deeply)", file=sys.stderr)
            elif included.is_file():
                try:
                    nodes += parse_kdl(included, depth + 1)
                except KDLParseError as error:
                    raise KDLParseError("%s: include %s: %s" % (path, node[1][0], error))
            else:
                print("# skipped: include", node[1][0], "(not found)", file=sys.stderr)
            continue
        nodes.append(node)
    return nodes

def find(nodes, name):
    return [n for n in nodes if n[0] == name]


def child(node, name):
    found = find(node[3], name) if node else []
    return found[-1] if found else None


# ---- shortcuts ----

def declared_workspaces(nodes):
    """workspace "name" { ... } at the top level, in the order of the config"""
    names = []
    for node in find(nodes, "workspace"):
        if node[1] and node[1][0] not in names and len(names) < 12:
            names.append(node[1][0])
    return names


def desktop_action(name, args, props, names):
    """Workspace binds that need more than a name lookup: a workspace by name (the Nth name of the bind list is the
    shortcut "...-named-N", 12 at most), focus=false, new workspaces, move-workspace-to-index."""
    arg = args[0] if args else None
    no_focus_suffix = "-no-focus" if is_false(props.get("focus")) else ""

    def slot(workspace):
        if workspace not in names and len(names) < 12:
            names.append(workspace)
        return names.index(workspace) + 1 if workspace in names else 0

    if name in ("focus-workspace", "move-column-to-workspace", "move-window-to-workspace"):
        kind = {"focus-workspace": "desktop", "move-column-to-workspace": "column-move-to-desktop", "move-window-to-workspace": "window-move-to-desktop"}[name]
        if arg is None:
            return None
        if arg.isdigit():
            return None if name == "focus-workspace" else f"{kind}{no_focus_suffix}-{arg}"
        return None if no_focus_suffix or not slot(arg) else f"{kind}-named-{slot(arg)}"
    if name == "set-workspace-name":
        return f"set-desktop-name-{slot(arg)}" if arg is not None and slot(arg) else None
    if name == "unset-workspace-name":
        return "unset-desktop-name" if arg is None else None
    if name == "move-workspace-to-index":
        return f"move-desktop-to-index-{arg}" if arg is not None and arg.isdigit() else None
    if name in ("move-column-to-workspace-down", "move-column-to-workspace-up"):
        return f"column-move-to-{'next' if name.endswith('down') else 'previous'}-desktop-no-focus" if no_focus_suffix else None
    if name in ("move-window-to-workspace-down", "move-window-to-workspace-up"):
        return f"window-move-to-{'next' if name.endswith('down') else 'previous'}-desktop-no-focus" if no_focus_suffix else None
    if name in ("move-column-to-new-workspace-below", "move-column-to-new-workspace-above",
                "move-window-to-new-workspace-below", "move-window-to-new-workspace-above"):
        # a workspace reference is not mapped
        return None if arg is not None else f"{'column' if name.startswith('move-column') else 'window'}-move-to-new-desktop-{'below' if name.endswith('below') else 'above'}{no_focus_suffix}"
    return None


def bool_value(value):
    """KDL boolean: true/false with an optional leading '#' (KDL v2 spells them #true/#false)."""
    if value is None:
        return None
    text = str(value).strip()
    if text.startswith("#"):
        text = text[1:]
    if text == "true":
        return True
    if text == "false":
        return False
    return None


def is_false(value):
    return bool_value(value) is False


def size_action(niri_name, value, steps, slots):
    """The Klass action for set-column-width, set-window-width and set-window-height: "+10%" keeps to the width and
    height step keys of the first such bind; any other size gets one of the numbered "set to" actions, with the size
    stored in the columnWidthSet / windowHeightSet setting."""
    kind = "window" if niri_name == "set-window-height" else "column"
    if re.fullmatch(r"[+-]\d+%", value):
        step_name = "columnWidthStep" if kind == "column" else "windowHeightStep"
        step = int(value[1:-1])
        steps.setdefault(step_name, step)
        if steps[step_name] == step:
            return ("column-width" if kind == "column" else "window-height") + ("-decrease" if value.startswith("-") else "-increase")
    lst = slots[kind]
    if value not in lst:
        if len(lst) >= SIZE_SLOTS:
            return None
        lst.append(value)
    return ("column-width-set-" if kind == "column" else "window-height-set-") + str(lst.index(value) + 1)


SIZE_CHANGE = re.compile(r"^[+-]?\d+%$|^[+-]?\d+(px)?$|^[+-]?\d+\.\d+%$")


def focus_previous_action(scope, filt):
    parts = [p for p in (scope if scope in ("workspace", "output") else "", "app" if filt == "app-id" else "") if p]
    return "-".join(["focus-window-previous"] + parts)


def bind_commands(cmds):
    """The commands of one bind: `press { action }` is a plain bind; a `release { action }` needs the key release,
    which kglobalaccel does not give (kept so read_binds can report it as skipped)."""
    if cmds and cmds[0][0] in ("press", "release"):
        return [c for node in cmds for c in (node[3] if node[0] == "press" else [node])]
    return cmds[:1]


def read_binds(path, mod="Meta", nodes=None):
    """-> binds {action: [keys]}, skipped [text], steps {setting: value}, pointer "k=action@ms" lines or None, slots {kind: [sizes]}"""
    binds, skipped, steps, pointer, slots, has_binds = {}, [], {}, [], {"column": [], "window": []}, False
    overlay = {}  # niri's hotkey-overlay-title: action -> title, or None to hide it
    if nodes is None:
        try:
            nodes = parse_kdl(path)
        except KDLParseError:
            return binds, skipped, steps, pointer, slots
    bind_names = declared_workspaces(nodes)  # the names that binds refer to; declared workspaces come first
    for blk in find(nodes, "binds"):
        has_binds = True
        for key, _, bind_props, cmds in blk[3]:
            cmds = bind_commands(cmds)
            for cmd in cmds:
                name, args, props = cmd[0], cmd[1], cmd[2]
                action = reason = None
                action = desktop_action(name, args, props, bind_names)
                if action is not None:
                    pass  # a workspace bind
                elif name in NUMBERED and args and args[0].isdigit():
                    no_focus = is_false(props.get("focus"))
                    if no_focus and (name not in NUMBERED_NO_FOCUS or int(args[0]) > NO_FOCUS_SLOTS):
                        reason = f"focus=false only for numbers up to {NO_FOCUS_SLOTS}"
                    else:
                        action = (NUMBERED_NO_FOCUS if no_focus else NUMBERED)[name].format(args[0])
                elif is_false(props.get("focus")) and name in NO_FOCUS:
                    action = NO_FOCUS[name]
                elif re.fullmatch(r"set-(column-width|window-width|window-height)", name) and args and SIZE_CHANGE.match(args[0].strip()):
                    action = size_action(name, args[0].strip(), steps, slots)
                    reason = f"more than {SIZE_SLOTS} different sizes" if action is None else None
                elif name == "set-column-display" and args and args[0] in ("tabbed", "normal"):
                    action = "column-display-" + args[0]
                elif name == "focus-window-previous":
                    action = focus_previous_action(props.get("scope"), props.get("filter"))
                else:
                    action = ACTIONS.get(name)
                description = f"bind {key} {' '.join([name] + args)}"
                klass_key = convert_key(key, mod)
                pointer_key = convert_pointer_key(key, mod) if klass_key is None else None
                if name == "release":
                    skipped.append(f"bind {key} release: " + tr_noop("release actions cannot be bound (kglobalaccel gets no key release)"))
                elif action is None:
                    skipped.append(f"{description}: {reason or unmapped_reason(name, args)}")
                elif klass_key is not None:
                    binds.setdefault(action, []).append(klass_key)
                    title = bind_props.get("hotkey-overlay-title")
                    if title is not None:
                        if title != "null":
                            if overlay.get(action) is None:
                                overlay[action] = title
                        elif action not in overlay:
                            overlay[action] = None
                elif pointer_key is not None:
                    m = re.match(r"\d+", bind_props.get("cooldown-ms", ""))
                    cooldown = int(m.group()) if m else 0
                    pointer.append(f"{pointer_key}={action}" + (f"@{cooldown}" if cooldown > 0 else ""))
                else:
                    skipped.append(f"{description}: {key_reason(key)}")
    if overlay:
        steps["hotkeyOverlayEntries"] = json.dumps(overlay, separators=(",", ":"))
    if bind_names:
        steps["desktopBindNames"] = json.dumps(bind_names, separators=(",", ":"))
    return binds, skipped, steps, ("\n".join(pointer) if has_binds else None), slots


def key_fields(binds):
    """kwinrc [Script-klass] fields for the binds: Klass has a primary and an alternate key field per action."""
    fields = {}
    for action, keys in binds.items():
        name = action.replace("-", "_")
        for slot, key in enumerate(keys[:2], start=1):
            fields[f"key{slot}_{name}"] = key
        if len(keys) > 2:
            print(f"# skipped: {action} has {len(keys)} keys, Klass keeps the first two", file=sys.stderr)
    return fields


def state_dir():
    base = os.environ.get("XDG_STATE_HOME")
    if not base:
        base = os.path.join(os.environ.get("HOME") or os.path.expanduser("~"), ".local", "state")
    return Path(base) / "klass"


def manifest_path():
    return state_dir() / "niri2klass-keys.json"


def read_manifest(path=None):
    """key fields written by an earlier --apply, saved so a later import only removes its own keys."""
    target = Path(path) if path is not None else manifest_path()
    try:
        data = json.loads(target.read_text(encoding="utf-8"))
    except (OSError, ValueError, UnicodeDecodeError):
        return set()
    if not isinstance(data, list):
        return set()
    return {key for key in data if isinstance(key, str) and re.fullmatch(r"key[12]_\w+", key)}


def write_manifest(keys):
    target = manifest_path()
    target.parent.mkdir(parents=True, exist_ok=True, mode=0o700)
    try:
        os.chmod(target.parent, 0o700)
    except OSError:
        pass
    tmp = None
    try:
        fd, tmp = tempfile.mkstemp(prefix=".niri2klass-keys.", dir=str(target.parent))
        with os.fdopen(fd, "w", encoding="utf-8") as handle:
            handle.write(json.dumps(sorted(keys), separators=(",", ":")) + "\n")
            handle.flush()
            os.fsync(handle.fileno())
        os.chmod(tmp, 0o600)
        os.replace(tmp, target)
        tmp = None
    finally:
        if tmp:
            try:
                os.unlink(tmp)
            except OSError:
                pass


def stale_key_fields(kwinrc, keep, tracked=None):
    """key fields in kwinrc [Script-klass] that an earlier import wrote and the niri config no longer sets."""
    if not tracked:
        return []
    existing, inside = set(), False
    try:
        lines = Path(kwinrc).expanduser().read_text().splitlines()
    except OSError:
        return []
    for line in lines:
        if line.startswith("["):
            inside = line.strip() == "[Script-klass]"
        elif inside and re.match(r"key[12]_\w+=", line):
            existing.add(line.split("=", 1)[0])
    return sorted((set(tracked) & existing) - set(keep))


def read_klass_section(path):
    entries, inside = {}, False
    try:
        lines = Path(path).expanduser().read_text().splitlines()
    except OSError:
        return entries
    for line in lines:
        if line.startswith("["):
            inside = line.strip() == "[klass]"
            continue
        if inside and "=" in line and not line.startswith("_k_"):
            name, value = line.split("=", 1)
            fields = re.split(r"(?<!\\),", value, maxsplit=2)
            if len(fields) == 3:
                entries[name] = (fields[1], fields[2])
    return entries


def shortcut_lines(config, shortcuts_file, warn, nodes=None):
    binds, skipped = analyse(config, nodes)[0:2]
    skipped = [line for line in skipped if not is_spawn_line(line)]
    entries = read_klass_section(shortcuts_file)
    if not entries:
        die(f"no [klass] section in {shortcuts_file}, enable Klass once first")
    out = {}
    for name in sorted(entries):
        default, description = entries[name]
        keys = "\\t".join(k.replace(",", "\\,") for k in binds.get(name, [])) or "none"
        out[name] = f"{keys},{default},{description}"
    for line in skipped + [f"bind {a} (not in this Klass version)" for a in sorted(set(binds) - set(entries))]:
        warn(line)
    return out


# ---- Karousel shortcuts ----

# Karousel registers "karousel-<name>" in the [kwin] group of kglobalshortcutsrc. Every name is also a Klass action name
# except the renamed ones; numbered families go 1-12. Nothing of Karousel 0.18 is without a Klass action.
KAROUSEL_RENAMED = {"column-toggle-stacked": "column-toggle-tabbed"}
KAROUSEL_ACTIONS = set("""
window-toggle-floating focus-left focus-right focus-up focus-down focus-next focus-previous focus-start focus-end
window-move-left window-move-right window-move-up window-move-down window-move-next window-move-previous
window-move-start window-move-end window-height-increase-up window-height-increase-down column-toggle-stacked
column-move-left column-move-right column-move-start column-move-end column-move-to-next-desktop
column-move-to-previous-desktop column-width-increase column-width-decrease column-width-maximize
column-width-minimize cycle-preset-widths cycle-preset-widths-reverse columns-width-equalize columns-squeeze-left
columns-squeeze-right grid-scroll-focused grid-scroll-left-column grid-scroll-right-column grid-scroll-left
grid-scroll-right grid-scroll-start grid-scroll-end screen-switch tail-move-to-next-desktop
tail-move-to-previous-desktop
""".split())
KAROUSEL_NUMBERED = ["focus-", "window-move-to-column-", "column-move-to-column-", "column-move-to-desktop-", "tail-move-to-desktop-"]


def karousel_to_klass(name):
    """Klass's action for a Karousel action name (without the "karousel-" prefix), None if there is none."""
    if name in KAROUSEL_ACTIONS:
        return KAROUSEL_RENAMED.get(name, name)
    for prefix in KAROUSEL_NUMBERED:
        if name.startswith(prefix) and name[len(prefix):].isdigit() and 1 <= int(name[len(prefix):]) <= 12:
            return name
    return None


def split_keys(text):
    keys = [k.replace("\\,", ",").strip() for k in re.split(r"\\t|\t", text)]
    return [k for k in keys if k and k != "none"]


def read_karousel_shortcuts(path):
    """{karousel action: (active keys, default keys)} from the [kwin] group of kglobalshortcutsrc."""
    found, inside = {}, False
    for line in Path(path).expanduser().read_text().splitlines():
        if line.startswith("["):
            inside = line.strip() == "[kwin]"
        elif inside and line.startswith("karousel-") and "=" in line:
            name, value = line.split("=", 1)
            fields = re.split(r"(?<!\\),", value, maxsplit=2)
            found[name[len("karousel-"):]] = (split_keys(fields[0]), split_keys(fields[1]) if len(fields) > 1 else [])
    return found


def karousel_binds(path, warn):
    """{Klass action: keys}: the keys the user changed in Karousel. Keys still at Karousel's default only come along
    where Klass's action has no default key (known when Klass's [klass] section is in the same file)."""
    klass = read_klass_section(path)
    binds = {}
    for name, (keys, default) in sorted(read_karousel_shortcuts(path).items()):
        target = karousel_to_klass(name)
        if target is None:
            if keys:
                warn(f"karousel-{name} (no Klass action)")
            continue
        if not keys:
            continue
        if set(keys) == set(default) and (target not in klass or klass[target][0] != "none"):
            continue
        binds[target] = keys
    return binds


def klass_current_keys(path):
    """{Klass action: keys it has now}: the key fields of kwinrc [Script-klass] if set, else the keys Plasma stores for [klass]."""
    fields, inside = {}, False
    kwinrc = Path(os.environ.get("XDG_CONFIG_HOME", "~/.config")) / "kwinrc"
    try:
        for line in kwinrc.expanduser().read_text().splitlines():
            if line.startswith("["):
                inside = line.strip() == "[Script-klass]"
            elif inside and re.match(r"key[12]_\w+=", line):
                name, value = line.split("=", 1)
                fields[name] = value.strip()
    except OSError:
        pass
    current, inside = {}, False
    for line in Path(path).expanduser().read_text().splitlines():
        if line.startswith("["):
            inside = line.strip() == "[klass]"
        elif inside and "=" in line and not line.startswith("_k_"):
            name, value = line.split("=", 1)
            own = [fields.get(f"key{slot}_{name.replace('-', '_')}", "") for slot in (1, 2)]
            if any(own):
                current[name] = [k for k in own if k and k.lower() != "none"]
            else:
                current[name] = split_keys(re.split(r"(?<!\\),", value, maxsplit=2)[0])
    return current


def clashes(binds, path):
    """{Klass action: (keys it keeps, [(key, taker)])} for actions outside the import that own a key an imported action takes."""
    taken = {}
    for action, keys in binds.items():
        for key in keys:
            taken.setdefault(key.lower(), action)
    out = {}
    for action, keys in klass_current_keys(path).items():
        if action in binds:
            continue
        lost = [(k, taken[k.lower()]) for k in keys if k.lower() in taken]
        if lost:
            out[action] = ([k for k in keys if k.lower() not in taken], lost)
    return out


# ---- settings ----

COLOR_NAMES = {
    "black": "#000000", "white": "#ffffff", "red": "#ff0000", "green": "#008000", "lime": "#00ff00",
    "blue": "#0000ff", "yellow": "#ffff00", "orange": "#ffa500", "purple": "#800080", "pink": "#ffc0cb",
    "cyan": "#00ffff", "magenta": "#ff00ff", "gray": "#808080", "grey": "#808080", "silver": "#c0c0c0",
    "brown": "#a52a2a", "transparent": "#00000000",
}


def js_round(x):
    """Math.round of the TypeScript importer: halves go up (Python's round() goes to even)"""
    return int(math.floor(x + 0.5))


def byte(x):
    return max(0, min(255, js_round(x)))


def parse_color(value):
    """'#rrggbb', or '#rrggbbaa' when the colour is not opaque (niri's colours are CSS ones)"""
    v = value.strip().lower()
    if v in COLOR_NAMES:
        return COLOR_NAMES[v]
    m = re.fullmatch(r"#([0-9a-f]{3,8})", v)
    if m and len(m.group(1)) in (3, 4, 6, 8):
        h = m.group(1)
        if len(h) in (3, 4):
            h = "".join(c * 2 for c in h)
        return "#" + (h[:6] if len(h) == 8 and h[6:] == "ff" else h)
    m = re.fullmatch(r"(rgba?|hsla?)\((.*)\)", v)
    if m:
        func, inner = m.group(1), m.group(2)
        cleaned = inner.replace(",", " ").replace("/", " ")
        token_re = re.compile(r"[+-]?(?:\d+(?:\.\d*)?|\.\d+)%?")
        parts = cleaned.split()
        if len(parts) not in (3, 4) or any(not token_re.fullmatch(part) for part in parts):
            return None
        try:
            def unit(value):
                if value.endswith("%"):
                    number = float(value[:-1]) * 255.0 / 100.0
                else:
                    number = float(value)
                if not math.isfinite(number):
                    raise ValueError("non-finite colour component")
                return max(0.0, min(1.0, number / 255.0))

            def alpha_value(value):
                if value.endswith("%"):
                    number = float(value[:-1]) / 100.0
                else:
                    number = float(value)
                if not math.isfinite(number):
                    raise ValueError("non-finite alpha")
                return max(0.0, min(1.0, number))

            if func.startswith("rgb"):
                r, g, b = (unit(part) for part in parts[:3])
            else:
                # parity with the TypeScript importer: hue counts in degrees (the '%' flag is ignored), s/l in 0-100
                hue = float(parts[0].rstrip("%"))
                sat_text, light_text = parts[1], parts[2]
                sat = float(sat_text[:-1] if sat_text.endswith("%") else sat_text) / 100.0
                light = float(light_text[:-1] if light_text.endswith("%") else light_text) / 100.0
                sat = max(0.0, min(1.0, sat))
                light = max(0.0, min(1.0, light))
                r, g, b = colorsys.hls_to_rgb((hue / 360.0) % 1.0, light, sat)
            alpha = alpha_value(parts[3]) if len(parts) == 4 else 1.0
            out = "#%02x%02x%02x" % (byte(r * 255), byte(g * 255), byte(b * 255))
            return out + ("%02x" % byte(alpha * 255) if alpha < 1 else "")
        except (ValueError, OverflowError):
            return None
    return None


def gradient_string(node, warn):
    """niri's `active-gradient from=.. to=.. angle=.. relative-to=.. in=..` as one line of the Klass settings"""
    if node is None:
        return None
    frm = parse_color(node[2].get("from", ""))
    to = parse_color(node[2].get("to", ""))
    if frm is None or to is None:
        warn(f"{node[0]} needs from and to colours")
        return None
    out = f"from={frm} to={to}"
    for name in ("angle", "relative-to", "in"):
        if name in node[2]:
            out += f" {name}={node[2][name]}"
    return out


def one_size(kind, args):
    """proportion 0.5 -> '50%', fixed 800 -> '800px'"""
    try:
        value = float(args[0])
        if not math.isfinite(value) or value <= 0:
            return None  # niri refuses these too; "inf%" or "0px" would collapse the columns
        if kind == "proportion":
            return f"{value * 100:.3f}".rstrip("0").rstrip(".") + "%"
        if kind == "fixed":
            return f"{int(value)}px"
    except (IndexError, ValueError):
        pass
    return None


def size(node):
    return next(filter(None, (one_size(n[0], n[1]) for n in node[3])), None) if node else None


def sizes(node):
    return ", ".join(filter(None, (one_size(n[0], n[1]) for n in node[3])))


MAX_PIXELS = 10000  # a number from the config is a size in pixels: infinity or 1e300 would put every window off the screen


def number(args):
    try:
        value = float(args[0])
    except (IndexError, ValueError):
        return None
    return max(-MAX_PIXELS, min(MAX_PIXELS, int(value))) if math.isfinite(value) else None


def color_setting(node, key, out, warn):
    if node is None or not node[1]:
        return
    color = parse_color(node[1][0])
    if color:
        out[key] = color
    else:
        warn(f"{key}: colour {node[1][0]!r} not understood")


def color_or_gradient(node, name, key, out, warn):
    color_setting(child(node, name + "-color"), key + "Color", out, warn)
    gradient = gradient_string(child(node, name + "-gradient"), warn)
    if gradient:
        out[key + "Gradient"] = gradient


def ring_settings(node, prefix, out, warn):
    if node is None:
        return
    if child(node, "off"):
        out[prefix + "Enabled"] = False
    elif child(node, "on"):
        out[prefix + "Enabled"] = True
    if child(node, "width") and number(child(node, "width")[1]) is not None:
        out[prefix + "Width"] = number(child(node, "width")[1])
    for state in ("active", "inactive", "urgent"):
        color_or_gradient(node, state, prefix + state.title(), out, warn)


def shadow_settings(node, out, warn):
    if node is None:
        return
    if child(node, "on"):
        out["shadowEnabled"] = True
    if child(node, "off"):
        out["shadowEnabled"] = False
    offset = child(node, "offset")
    if offset:
        for axis, key in (("x", "shadowOffsetX"), ("y", "shadowOffsetY")):
            try:
                out[key] = js_round(float(offset[2][axis]))
            except (KeyError, ValueError):
                pass
    for name, key in (("softness", "shadowSoftness"), ("spread", "shadowSpread")):
        n = child(node, name)
        if n and n[1]:
            try:
                out[key] = js_round(float(n[1][0]))
            except ValueError:
                pass
    behind = child(node, "draw-behind-window")
    if behind:
        behind_value = flag(behind)
        if behind_value is not None:
            out["shadowDrawBehindWindow"] = behind_value
    color_setting(child(node, "color"), "shadowColor", out, warn)
    color_setting(child(node, "inactive-color"), "shadowInactiveColor", out, warn)


def default_rules():
    """Klass's built-in windowRules, so ours are added to them instead of replacing them."""
    src = Path(__file__).resolve().parent.parent / "src/lib/config/definition.ts"
    try:
        m = re.search(r"defaultWindowRules = `(.*?)`;", src.read_text(), re.S)
        return json.loads(m.group(1).replace("\\\\", "\\"))
    except (OSError, AttributeError, ValueError):
        pass
    try:
        # installed niri2klass has no source tree next to it: use the embedded copy of definition.ts's defaults
        data = json.loads(BUILTIN_DEFAULT_WINDOW_RULES_JSON)
        return data if isinstance(data, list) else None
    except (ValueError, TypeError):
        return None


KNOWN_MATCHERS = {
    "app-id": "appId", "title": "title", "is-floating": "isFloating", "is-active": "isActive", "is-focused": "isFocused",
    "is-active-in-column": "isActiveInColumn", "is-urgent": "isUrgent", "is-window-cast-target": "isWindowCastTarget",
    "at-startup": "atStartup",
}


def match_of(node, warn):
    """One match or exclude line as a Klass matcher; None when it uses a matcher Klass does not know. The regexes are
    kept as niri has them: Klass's appId and title match anywhere in the string, with Rust's regex syntax."""
    props = node[2]
    unknown = [k for k in props if k not in KNOWN_MATCHERS]
    if unknown:
        warn(f"window-rule/{node[0]}: matcher {', '.join(unknown)} is not supported, a line that uses it is ignored")
        return None
    entry = {}
    for niri, klass in KNOWN_MATCHERS.items():
        if niri in props:
            if klass in ("appId", "title"):
                if props[niri]:
                    entry[klass] = props[niri]
            else:
                value = bool_value(props[niri])
                if value is None:
                    warn(f"window-rule/{node[0]}: matcher {niri} needs true or false, a line that uses it is ignored")
                    return None
                entry[klass] = value
    return entry


def flag(node):
    if node is None:
        return None
    if not node[1]:
        return True
    return bool_value(node[1][0])


def color_of(node, warn, what):
    if not node or not node[1]:
        return None
    color = parse_color(node[1][0])
    if color is None:
        warn(f"window-rule/{what}: colour {node[1][0]!r} not understood")
    return color


def state_colors(node, out, warn, what):
    """the colour and the gradient of each state of a rule's focus-ring, border or tab-indicator, in the format of the settings"""
    for state in ("active", "inactive", "urgent"):
        color = color_of(child(node, state + "-color"), warn, f"{what} {state}")
        if color:
            out[state + "Color"] = color
        gradient = gradient_string(child(node, state + "-gradient"), warn)
        if gradient:
            out[state + "Gradient"] = gradient


def float_of(value):
    """a number of a window rule as a finite, sane one (infinity or 1e300 would put windows off the screen)"""
    try:
        value = float(value)
    except (TypeError, ValueError):
        return None
    return max(-MAX_PIXELS, min(MAX_PIXELS, value)) if math.isfinite(value) else None


def num(value):
    """an int where the value is whole, like JSON.stringify of a JavaScript number"""
    return int(value) if float(value).is_integer() else value


def ring_rule(node, warn):
    out = {}
    if child(node, "off"):
        out["enabled"] = False
    elif child(node, "on"):
        out["enabled"] = True
    if child(node, "width") and number(child(node, "width")[1]) is not None:
        out["width"] = number(child(node, "width")[1])
    state_colors(node, out, warn, node[0])
    return out or None


def shadow_rule(node, warn):
    out = {}
    if child(node, "off"):
        out["enabled"] = False
    elif child(node, "on"):
        out["enabled"] = True
    for name in ("softness", "spread"):
        c = child(node, name)
        value = float_of(c[1][0]) if c and c[1] else None
        if value is not None:
            out[name] = num(value)
    offset = child(node, "offset")
    if offset:
        for prop, key in (("x", "offsetX"), ("y", "offsetY")):
            value = float_of(offset[2].get(prop))
            if value is not None:
                out[key] = num(value)
    behind = flag(child(node, "draw-behind-window"))
    if behind is not None:
        out["drawBehindWindow"] = behind
    color = color_of(child(node, "color"), warn, "shadow")
    if color:
        out["color"] = color
    inactive = color_of(child(node, "inactive-color"), warn, "shadow inactive")
    if inactive:
        out["inactiveColor"] = inactive
    return out or None


def tab_indicator_rule(node, warn):
    out = {}
    state_colors(node, out, warn, "tab-indicator")
    return out or None


POSITIONS = ("top-left", "top-right", "bottom-left", "bottom-right", "top", "bottom", "left", "right")

def rule_properties(rule, warn, radius_is_global):
    """The properties of one window-rule as the keys of a Klass rule, in niri's order."""
    out = {}
    floating = flag(child(rule, "open-floating"))
    if floating is not None:
        out["tile"] = not floating
    for niri, klass in (("default-column-width", "width"), ("default-window-height", "height")):
        node = child(rule, niri)
        if node is not None:
            out[klass] = size(node) or ""  # an empty block lets the window pick its own size
    for niri, klass in (("open-fullscreen", "fullscreen"), ("open-maximized", "maximized"),
                       ("open-maximized-to-edges", "maximizedToEdges"), ("open-focused", "focused"),
                       ("draw-border-with-background", "drawBorderWithBackground"), ("baba-is-float", "babaIsFloat"), ("tiled-state", "tiledState")):
        value = flag(child(rule, niri))
        if value is not None:
            out[klass] = value
    workspace = child(rule, "open-on-workspace")
    if workspace and workspace[1]:
        out["workspace"] = workspace[1][0]
    display = child(rule, "default-column-display")
    if display and display[1][:1] in (["tabbed"], ["normal"]):
        out["columnDisplay"] = display[1][0]
    position = child(rule, "default-floating-position")
    if position and float_of(position[2].get("x")) is not None and float_of(position[2].get("y")) is not None:
        out["floatingPosition"] = {"x": num(float_of(position[2]["x"])), "y": num(float_of(position[2]["y"]))}
        relative = position[2].get("relative-to")
        if relative in POSITIONS and relative != "top-left":
            out["floatingPosition"]["relativeTo"] = relative
    for niri, klass in (("min-width", "minWidth"), ("min-height", "minHeight"), ("max-width", "maxWidth"), ("max-height", "maxHeight")):
        node = child(rule, niri)
        if node and number(node[1]) is not None:
            out[klass] = max(0, number(node[1]))
    opacity = child(rule, "opacity")
    if opacity and opacity[1] and float_of(opacity[1][0]) is not None:
        out["opacity"] = num(max(0.0, min(1.0, float_of(opacity[1][0]))))
    for niri, klass, convert in (("focus-ring", "focusRing", ring_rule), ("border", "border", ring_rule),
                                ("shadow", "shadow", shadow_rule), ("tab-indicator", "tabIndicator", tab_indicator_rule)):
        node = child(rule, niri)
        converted = convert(node, warn) if node else None
        if converted:
            out[klass] = converted
    radius = child(rule, "geometry-corner-radius")
    if radius and not radius_is_global:
        values = [v for v in (float_of(a) for a in radius[1]) if v is not None]
        if len(values) in (1, 4):
            # the effect has one radius per window: niri's four corners (top-left first) give their largest one
            if len(values) == 4 and len(set(values)) > 1:
                warn("window-rule/geometry-corner-radius: different corners are not supported, the largest radius is used for all")
            out["cornerRadius"] = max(0, js_round(max(values)))
    return out


def window_rules(nodes, warn):
    """(Klass rules, the global geometry-corner-radius or None)"""
    rules = []
    radius = None
    warned = set()
    for rule in find(nodes, "window-rule"):
        matches = find(rule[3], "match")
        exclude_nodes = find(rule[3], "exclude")
        radius_node = child(rule, "geometry-corner-radius")
        # a rule for every window that sets geometry-corner-radius is the global setting
        radius_is_global = not matches and not exclude_nodes and radius_node is not None and len(radius_node[1]) == 1
        if radius_is_global and number(radius_node[1]) is not None:
            radius = max(0, number(radius_node[1]))
        properties = rule_properties(rule, warn, radius_is_global)
        if not properties:
            continue
        excludes = [e for e in (match_of(x, warn) for x in exclude_nodes) if e is not None]
        for m in matches or [None]:  # a rule without match lines applies to every window
            entry = {} if m is None else match_of(m, warn)
            if entry is None:
                continue
            entry.update(properties)
            if excludes:
                entry["exclude"] = excludes
            rules.append(entry)
    return rules, radius


# niri's animations: the setting of each is one text (src/lib/config/definition.ts, animWindowOpen and the others)
ANIMATIONS = [
    ("window-open", "animWindowOpen", "ease-out-expo 150"),
    ("window-close", "animWindowClose", "ease-out-quad 150"),
    ("window-movement", "animWindowMovement", "spring 1 800 0.0001"),
    ("window-resize", "animWindowResize", "spring 1 800 0.0001"),
    ("horizontal-view-movement", "animHorizontalViewMovement", "spring 1 800 0.0001"),
    ("workspace-switch", "animWorkspaceSwitch", "spring 1 1000 0.0001"),
    ("overview-open-close", "animOverviewOpenClose", "spring 1 800 0.0001"),
]
CURVES = ["linear", "ease-out-quad", "ease-out-cubic", "ease-out-expo"]


def format_number(x):
    """the way JavaScript's String(number) writes it (no exponent for the sizes that occur here)"""
    text = format(Decimal(repr(float(x))), "f")
    return text.rstrip("0").rstrip(".") if "." in text else text


def to_float(text):
    """parseFloat of the TypeScript importer: the number a text starts with, or None"""
    m = re.match(r"\s*[-+]?(\d+\.?\d*|\.\d+)([eE][-+]?\d+)?", text or "")
    return float(m.group()) if m else None


def animation_text(node, fallback, path, warn):
    """niri-config/src/animations.rs Animation::decode_node: `off`, a `spring`, or `duration-ms` and `curve` (the missing
    one of the two from the animation's default easing, or 250 ms / ease-out-cubic when the default is a spring)"""
    if child(node, "custom-shader") is not None:
        warn(f"{path}/custom-shader: niri's custom shaders are GLSL for niri's renderer, not KWin's")
    fallback_kind, *fallback_args = fallback.split(" ")
    spring = child(node, "spring")
    duration = child(node, "duration-ms")
    curve = child(node, "curve")
    if child(node, "off") is not None:
        return "off"
    if spring is not None:
        spring_default = fallback_args if fallback_kind == "spring" else ["1", "800", "0.0001"]
        values = []
        for i, prop in enumerate(("damping-ratio", "stiffness", "epsilon")):
            value = to_float(spring[2].get(prop, ""))
            values.append(spring_default[i] if value is None else format_number(value))
        return "spring " + " ".join(values)
    if duration is None and curve is None:
        return fallback
    easing_default = ["ease-out-cubic", "250"] if fallback_kind == "spring" else [fallback_kind, *fallback_args]
    curve_name, ms = easing_default[0], easing_default[1]
    bezier = []
    if duration is not None and duration[1] and to_float(duration[1][0]) is not None:
        ms = format_number(to_float(duration[1][0]))
    if curve is not None:
        name = curve[1][0] if curve[1] else ""
        points = [to_float(x) for x in curve[1][1:5]]
        if name in CURVES:
            curve_name = name
        elif name == "cubic-bezier" and len(points) == 4 and None not in points:
            curve_name = name
            bezier = [format_number(x) for x in points]
        else:
            warn(f"{path}: unknown curve {name}, niri only has linear, ease-out-quad, ease-out-cubic, ease-out-expo and cubic-bezier with 4 numbers")
    return " ".join([curve_name, ms, *bezier])


# What the importer reads, by path in the config (the blocks that hold options are looked into one level down).
# Everything else is reported as skipped, with the reason from SKIPPED_OPTIONS.
MAPPED_OPTIONS = {
    "binds", "prefer-no-csd", "layout", "input", "gestures", "window-rule", "workspace",
    "layout/gaps", "layout/struts", "layout/center-focused-column", "layout/always-center-single-column",
    "layout/preset-column-widths", "layout/preset-window-heights", "layout/default-column-width",
    "layout/default-column-display", "layout/focus-ring", "layout/border", "layout/tab-indicator", "layout/shadow",
    "layout/insert-hint", "layout/fullscreen-backdrop-color", "layout/background-color", "layout/empty-workspace-above-first",
    "input/warp-mouse-to-focus", "input/focus-follows-mouse", "input/mod-key", "input/workspace-auto-back-and-forth", "gestures/hot-corners",
    "window-rule/match", "window-rule/exclude", "window-rule/open-floating", "window-rule/open-fullscreen",
    "window-rule/default-column-width", "window-rule/default-window-height", "window-rule/geometry-corner-radius",
    "animations/off", "animations/on", "animations/slowdown", "animations/window-open", "animations/window-close",
    "animations/window-movement", "animations/window-resize", "animations/horizontal-view-movement",
    "animations/workspace-switch", "animations/overview-open-close",
    "hotkey-overlay/skip-at-startup", "hotkey-overlay/hide-not-bound",
    "window-rule/open-maximized", "window-rule/open-maximized-to-edges", "window-rule/open-focused", "window-rule/open-on-workspace",
    "window-rule/default-column-display", "window-rule/default-floating-position", "window-rule/min-width", "window-rule/min-height",
    "window-rule/max-width", "window-rule/max-height", "window-rule/opacity", "window-rule/focus-ring", "window-rule/border",
    "window-rule/shadow", "window-rule/tab-indicator",
    "window-rule/draw-border-with-background", "window-rule/baba-is-float", "window-rule/tiled-state",
    "window-rule/clip-to-geometry",  # Klass's effect clips every window that has a corner radius to its rounded corners
}
LOOKED_INTO = ["layout", "input", "gestures", "window-rule", "overview", "animations", "hotkey-overlay", "debug"]
SKIPPED_OPTIONS = {
    "include": tr_noop("KWin scripts cannot read files (tools/niri2klass.py follows includes)"),
    "output": tr_noop("only its layout, background-color, backdrop-color and hot-corners are mapped; the display setup is Plasma's (Display settings)"),
    "spawn-at-startup": tr_noop("programs start with Plasma's autostart"),
    "spawn-sh-at-startup": tr_noop("programs start with Plasma's autostart"),
    "screenshot-path": tr_noop("screenshots are Spectacle's"),
    "layer-rule": tr_noop("layer-shell surfaces (panels, wallpapers) are Plasma's"),
    "debug": tr_noop("niri debug options"),
    "environment": tr_noop("environment variables belong to Plasma (~/.config/plasma-workspace/env)"),
    "cursor": tr_noop("the cursor theme is Plasma's"),
    "clipboard": tr_noop("the clipboard is Klipper's"),
    "xwayland-satellite": tr_noop("KWin runs XWayland itself"),
    "switch-events": tr_noop("KWin scripts get no switch events"),
    "recent-windows": tr_noop("Alt+Tab is KWin's Task Switcher"),
    "config-notification": tr_noop("KWin scripts have no config reload notice"),
    "input/keyboard": tr_noop("Plasma's Keyboard settings (tools/niri2klass.py --input writes them)"),
    "input/touchpad": tr_noop("Plasma's Touchpad settings (tools/niri2klass.py --input writes them)"),
    "input/mouse": tr_noop("Plasma's Mouse settings"),
    "input/trackpoint": tr_noop("Plasma's Mouse settings"),
    "input/trackball": tr_noop("Plasma's Mouse settings"),
    "input/touch": tr_noop("Plasma's Touchscreen settings"),
    "input/tablet": tr_noop("Plasma's Drawing Tablet settings"),
    "input/mod-key-nested": tr_noop("only used when niri runs inside another window"),
    "overview/zoom": tr_noop("not configurable yet"),
    "overview/backdrop-color": tr_noop("not configurable yet"),
    "overview/workspace-shadow": tr_noop("not configurable yet"),
    "animations/config-notification-open-close": tr_noop("KWin scripts have no config reload notice to animate"),
    "animations/exit-confirmation-open-close": tr_noop("Klass has no exit confirmation dialog"),
    "animations/screenshot-ui-open": tr_noop("the screenshot UI is Spectacle's"),
    "animations/recent-windows-close": tr_noop("Alt+Tab is KWin's Task Switcher"),
    "window-rule/open-on-output": tr_noop("Klass has one layout for all screens"),
    "window-rule/on-xdg-activate": tr_noop("KWin's focus stealing prevention decides"),
    "window-rule/block-out-from": tr_noop("KWin cannot hide a window from screen casts"),
    "window-rule/variable-refresh-rate": tr_noop("adaptive sync is set per output in Plasma's Display settings"),
    "window-rule/scroll-factor": tr_noop("Plasma's input settings; KWin has no per-window scroll scaling"),
    "window-rule/pinch-sensitivity": tr_noop("Plasma's input settings"),
    "window-rule/tiled-state": tr_noop("KWin gives scripts no xdg tiled state"),
    "window-rule/background-effect": tr_noop("the blur effect has no per-window script setting"),
    "window-rule/popups": tr_noop("KWin draws popups itself"),
}


def report_unmapped(nodes, warn):
    seen = set()

    def visit(path):
        if path not in seen and path not in MAPPED_OPTIONS:
            seen.add(path)
            reason = SKIPPED_OPTIONS.get(path, tr_noop("not supported by Klass"))
            warn(f"{path}: {reason}")
    for node in nodes:
        if node[0] in LOOKED_INTO and node[0] not in SKIPPED_OPTIONS:
            for c in node[3]:
                visit(f"{node[0]}/{c[0]}")
        else:
            visit(node[0])


def mod_key(nodes, warn):
    """what niri's Mod stands for: input { mod-key "Alt" }, Super by default"""
    mod = "Meta"
    for blk in find(nodes, "input"):
        node = child(blk, "mod-key")
        if node:
            name = (node[1][0] if node[1] else "Super").lower()
            if name in MOD_KEYS:
                mod = MOD_KEYS[name]
            else:
                warn(f"input/mod-key {node[1][0]}: Klass cannot bind that modifier, Mod stays Super")
    return mod


def is_spawn_line(line):
    return ": starts a program" in line


def analyse(path, nodes=None, mod=None):
    """-> binds {action: [keys]}, skipped [text], settings {name: value}"""
    if nodes is None:
        nodes = parse_kdl(path)
    skipped = []
    warn = skipped.append
    if mod is None:
        mod = mod_key(nodes, warn)
    binds, bind_skips, steps, pointer, slots = read_binds(path, mod, nodes)
    skipped += bind_skips
    settings = read_settings_inner(nodes, warn)
    settings.update(steps)
    report_unmapped(nodes, warn)
    if pointer is not None:
        # niri has only the binds of the config: the wheel binds Klass has by default go when the config has none
        settings["pointerBinds"] = pointer
    if slots["column"]:
        settings["columnWidthSet"] = ", ".join(slots["column"])
    if slots["window"]:
        settings["windowHeightSet"] = ", ".join(slots["window"])
    return binds, skipped, settings


def read_settings(path, warn, nodes=None, mod=None):
    try:
        binds, skipped, settings = analyse(path, nodes, mod)
    except KDLParseError:
        print("# skipped: could not read", path, "(malformed KDL)", file=sys.stderr)
        return {}
    for line in skipped:
        if not is_spawn_line(line):
            warn(line)
    for key, value in list(settings.items()):  # whatever number got through: finite and a sane size
        if isinstance(value, float) and not isinstance(value, bool):
            if math.isfinite(value):
                settings[key] = max(-MAX_PIXELS, min(MAX_PIXELS, value))
            else:
                del settings[key]
        elif isinstance(value, int) and not isinstance(value, bool):
            settings[key] = max(-MAX_PIXELS, min(MAX_PIXELS, value))
    return settings


def compact_json(value):
    """JSON like JavaScript's JSON.stringify: no spaces, 8.0 written as 8"""
    def fix(item):
        if isinstance(item, float) and item.is_integer():
            return int(item)
        if isinstance(item, dict):
            return {k: fix(v) for k, v in item.items()}
        return item
    return json.dumps(fix(value), separators=(",", ":"), ensure_ascii=False)


def layout_lookup(blocks):
    layout = {}
    for blk in blocks:
        layout.update({n[0]: n for n in blk[3]})
    return lambda name: layout.get(name)


def layout_settings(blocks, out, warn, base=None, where="layout"):
    """The options of niri's LayoutPart in `blocks` (the layout {} blocks of the config, or the one of a workspace or an
    output) as Klass settings. `base` is (gaps, struts node) of the layout below it for a layout {} of a workspace or
    output; `where` says which one for the messages."""
    L = layout_lookup(blocks)

    gaps_node, struts_node = L("gaps"), L("struts")
    if base is not None:
        # an override: niri merges gaps and struts one by one over the layout below it, the outer gap is both added
        if gaps_node or struts_node:
            gap_value = number(gaps_node[1]) if gaps_node else None
            gap = gap_value if gap_value is not None else base[0]
            if gap_value is not None:
                out["gapsInnerHorizontal"] = out["gapsInnerVertical"] = gap
            struts = struts_node or base[1]
            for side in ("top", "bottom", "left", "right"):
                s = child(struts, side)
                out["gapsOuter" + side.title()] = gap + (number(s[1]) or 0 if s else 0)
    elif gaps_node and number(gaps_node[1]) is not None:
        gap = number(gaps_node[1])
        out["gapsInnerHorizontal"] = out["gapsInnerVertical"] = gap
        for side in ("top", "bottom", "left", "right"):
            s = child(struts_node, side)
            out["gapsOuter" + side.title()] = gap + (number(s[1]) or 0 if s else 0)
    elif struts_node:
        warn(tr_noop("layout/struts: ignored without gaps (Klass's gaps default is 16, niri's too, so add 'gaps 16' to use them)"))
    if L("center-focused-column"):
        mode = (L("center-focused-column")[1] or ["never"])[0]
        modes = {"never": "scrollingLazy", "always": "scrollingCentered", "on-overflow": "scrollingOnOverflow"}
        if mode in modes:
            for key in modes.values():
                out[key] = key == modes[mode]
            out["scrollingGrouped"] = False
    if L("always-center-single-column"):
        value = flag(L("always-center-single-column"))
        if value is None:
            warn("layout/always-center-single-column: invalid boolean value")
        else:
            out["alwaysCenterSingleColumn"] = value
    if L("preset-column-widths") and sizes(L("preset-column-widths")):
        out["presetWidths"] = sizes(L("preset-column-widths"))
    if L("preset-window-heights") and sizes(L("preset-window-heights")):
        out["presetHeights"] = sizes(L("preset-window-heights"))
    if L("default-column-width"):
        # an empty block lets the windows pick their own width, which is "" for Klass
        out["defaultColumnWidth"] = size(L("default-column-width")) or ""
    if L("default-column-display"):
        out["tabbedColumnsByDefault"] = (L("default-column-display")[1] or [""])[0] == "tabbed"
    ring_settings(L("focus-ring"), "focusRing", out, warn)
    ring_settings(L("border"), "border", out, warn)

    tab = L("tab-indicator")
    if tab:
        if child(tab, "off"):
            out["tabIndicatorEnabled"] = False
        elif child(tab, "on"):
            out["tabIndicatorEnabled"] = True
        for niri, klass in (("width", "tabIndicatorWidth"), ("gap", "tabIndicatorGap")):
            if child(tab, niri) and number(child(tab, niri)[1]) is not None:
                out[klass] = number(child(tab, niri)[1])
        if child(tab, "length") and "total-proportion" in child(tab, "length")[2]:
            try:
                value = float(child(tab, "length")[2]["total-proportion"])
                if math.isfinite(value):
                    out["tabIndicatorLength"] = value
                else:
                    warn("tab-indicator/length: invalid total-proportion")
            except (TypeError, ValueError):
                warn("tab-indicator/length: invalid total-proportion")
        if child(tab, "position") and child(tab, "position")[1]:
            out["tabIndicatorPosition"] = child(tab, "position")[1][0]
        if child(tab, "hide-when-single-tab"):
            out["tabIndicatorHideWhenSingleTab"] = True
        if child(tab, "place-within-column"):
            out["tabIndicatorPlaceWithinColumn"] = True
        for niri, klass in (("gaps-between-tabs", "tabIndicatorGapsBetweenTabs"), ("corner-radius", "tabIndicatorCornerRadius")):
            if child(tab, niri) and number(child(tab, niri)[1]) is not None:
                out[klass] = number(child(tab, niri)[1])
        for state in ("active", "inactive", "urgent"):
            color_or_gradient(tab, state, "tabIndicator" + state.title(), out, warn)

    shadow_settings(L("shadow"), out, warn)
    hint = L("insert-hint")
    if hint and base is not None:
        warn(f"{where}/layout/insert-hint: the insert hint is global in Klass")
    elif hint:
        if child(hint, "off"):
            out["insertHintEnabled"] = False
        elif child(hint, "on"):
            out["insertHintEnabled"] = True
        color_setting(child(hint, "color"), "insertHintColor", out, warn)
        gradient = gradient_string(child(hint, "gradient"), warn)
        if gradient:
            out["insertHintGradient"] = gradient
    color_setting(L("fullscreen-backdrop-color"), "fullscreenBackdropColor", out, warn)
    color_setting(L("background-color"), "backgroundColor", out, warn)
    if base is not None and L("empty-workspace-above-first"):
        warn(f"{where}/layout/empty-workspace-above-first: it is global in Klass")


def read_settings_inner(nodes, warn):
    out = {}
    global_blocks = find(nodes, "layout")
    layout_settings(global_blocks, out, warn)
    L = layout_lookup(global_blocks)

    out["hideTitlebars"] = bool(find(nodes, "prefer-no-csd"))
    # niri sets the tiled state together with prefer-no-csd and nothing else, so without it Klass does not either
    out["tiledState"] = out["hideTitlebars"]
    # niri always has dynamic workspaces; Klass's are an option that stays as the user set it
    if L("empty-workspace-above-first"):
        out["emptyDesktopAboveFirst"] = True
    declared = declared_workspaces(nodes)
    if declared:
        out["namedDesktops"] = json.dumps(declared, separators=(",", ":"))
        if any(child(node, "open-on-output") for node in find(nodes, "workspace")):
            warn(tr_noop("workspace blocks: open-on-output is not mapped (the names are)"))
    # niri: the layout {} of a workspace and of an output are merged over the global one (output first, workspace last)
    global_gaps = (number(L("gaps")[1]) if L("gaps") else None)
    global_gaps = (16 if global_gaps is None else global_gaps, L("struts"))
    workspace_layouts = {}
    for node in find(nodes, "workspace"):
        block = child(node, "layout")
        if node[1] and block and node[1][0] not in workspace_layouts:
            layout_out = {}
            layout_settings([block], layout_out, warn, global_gaps, f'workspace "{node[1][0]}"')
            if layout_out:
                workspace_layouts[node[1][0]] = dict(sorted(layout_out.items()))
    if workspace_layouts:
        out["desktopLayouts"] = compact_json(workspace_layouts)
    output_overrides = {}
    for node in find(nodes, "output"):
        if not node[1] or node[1][0] in output_overrides:
            continue
        entry = {}
        layout_out = {}
        block = child(node, "layout")
        if block:
            layout_settings([block], layout_out, warn, global_gaps, f'output "{node[1][0]}"')
        if "backgroundColor" not in layout_out:
            color_setting(child(node, "background-color"), "backgroundColor", layout_out, warn)  # the deprecated place of it
        if layout_out:
            entry["layout"] = dict(sorted(layout_out.items()))
        backdrop = {}
        color_setting(child(node, "backdrop-color"), "backdropColor", backdrop, warn)
        if "backdropColor" in backdrop:
            entry["backdropColor"] = backdrop["backdropColor"]
        corners = child(node, "hot-corners")
        if corners:
            named = [child(corners, n) is not None for n in ("top-left", "top-right", "bottom-left", "bottom-right")]
            entry["hotCorners"] = {"enabled": child(corners, "off") is None, "topLeft": not any(named) or named[0],
                                   "topRight": named[1], "bottomLeft": named[2], "bottomRight": named[3]}
        if entry:
            output_overrides[node[1][0]] = entry
    if output_overrides:
        out["outputOverrides"] = compact_json(output_overrides)
    for blk in find(nodes, "input"):
        if child(blk, "warp-mouse-to-focus"):
            out["cursorFollowsFocus"] = True
        if child(blk, "workspace-auto-back-and-forth"):
            out["desktopAutoBackAndForth"] = True
        follows = child(blk, "focus-follows-mouse")
        if follows:
            out["focusFollowsMouse"] = True
            m = re.match(r"\d+(\.\d+)?", follows[2].get("max-scroll-amount", ""))
            # the share of the screen the view may scroll for it; without the property there is no limit
            out["focusFollowsMouseMaxScroll"] = max(0, js_round(float(m.group()))) if m else 100
    for blk in find(nodes, "gestures"):
        corners = child(blk, "hot-corners")
        if corners:
            out["hotCorner"] = child(corners, "off") is None
            named = [child(corners, n) is not None for n in ("top-left", "top-right", "bottom-left", "bottom-right")]
            out["hotCornerTopLeft"] = not any(named) or named[0]
            out["hotCornerTopRight"], out["hotCornerBottomLeft"], out["hotCornerBottomRight"] = named[1:]
        for name, prefix, trigger, size_key in (("dnd-edge-view-scroll", "dndEdgeViewScroll", "trigger-width", "TriggerWidth"),
                                             ("dnd-edge-workspace-switch", "dndEdgeWorkspaceSwitch", "trigger-height", "TriggerHeight")):
            node = child(blk, name)
            for niri, key in ((trigger, prefix + size_key), ("delay-ms", prefix + "Delay"), ("max-speed", prefix + "MaxSpeed")):
                value = child(node, niri)
                if value and value[1]:
                    try:
                        out[key] = js_round(float(value[1][0])) if niri == "delay-ms" else float(value[1][0])
                    except ValueError:
                        pass
    for blk in find(nodes, "animations"):
        # niri: `off` of any block turns the animations off, `on` turns them on again; the last slowdown wins
        if child(blk, "off") is not None:
            out["animationsOff"] = True
        if child(blk, "on") is not None:
            out["animationsOff"] = False
        slowdown = child(blk, "slowdown")
        if slowdown and slowdown[1] and to_float(slowdown[1][0]) is not None:
            out["animationsSlowdown"] = max(0.0, to_float(slowdown[1][0]))
        # an animation node replaces the whole animation of the blocks before it
        for name, key, fallback in ANIMATIONS:
            node = child(blk, name)
            if node is not None:
                out[key] = animation_text(node, fallback, "animations/" + name, warn)
    for blk in find(nodes, "overview"):
        zoom = child(blk, "zoom")
        if zoom and zoom[1]:
            try:
                out["overviewZoom"] = max(0.0, min(1.0, float(zoom[1][0])))
            except ValueError:
                pass
        color_setting(child(blk, "backdrop-color"), "overviewBackdropColor", out, warn)
        shadow = child(blk, "workspace-shadow")
        if shadow:
            if child(shadow, "off"):
                out["overviewShadowEnabled"] = False
            if child(shadow, "on"):
                out["overviewShadowEnabled"] = True
            offset = child(shadow, "offset")
            if offset:
                for axis, key in (("x", "overviewShadowOffsetX"), ("y", "overviewShadowOffsetY")):
                    try:
                        out[key] = float(offset[2][axis])
                    except (KeyError, ValueError):
                        pass
            for name, key in (("softness", "overviewShadowSoftness"), ("spread", "overviewShadowSpread")):
                n = child(shadow, name)
                if n and n[1]:
                    try:
                        out[key] = float(n[1][0])
                    except ValueError:
                        pass
            color_setting(child(shadow, "color"), "overviewShadowColor", out, warn)
    # like niri, a hotkey-overlay block without skip-at-startup shows the overlay at every start
    for blk in find(nodes, "hotkey-overlay"):
        out["hotkeyOverlaySkipAtStartup"] = child(blk, "skip-at-startup") is not None
        out["hotkeyOverlayHideNotBound"] = child(blk, "hide-not-bound") is not None

    rules, radius = window_rules(nodes, warn)
    if radius is not None:
        out["cornerRadius"] = radius
    if rules:
        base = default_rules()
        if base is None:
            warn(tr_noop("could not read Klass's default windowRules, yours replace them"))
        out["windowRules"] = json.dumps(rules + (base or []), separators=(",", ":"))
    return out


# ---- spawn / spawn-sh binds: Plasma command shortcuts ----
# kglobalacceld turns every application .desktop file that has X-KDE-Shortcuts into a shortcut component while it runs
# (it looks again whenever the service cache changes), so no restart or login is needed. The files are ours alone:
# they carry a marker line, are written only when they change, and each run removes the ones the niri config no longer has.

SPAWN_MARKER = "X-Klass-Niri-Bind=true"
XF86_KEYS = {
    "xf86audioraisevolume": "Volume Up", "xf86audiolowervolume": "Volume Down", "xf86audiomute": "Volume Mute",
    "xf86audiomicmute": "Microphone Mute", "xf86audioplay": "Media Play", "xf86audiopause": "Media Pause",
    "xf86audiostop": "Media Stop", "xf86audioprev": "Media Previous", "xf86audionext": "Media Next",
    "xf86monbrightnessup": "Monitor Brightness Up", "xf86monbrightnessdown": "Monitor Brightness Down",
    "xf86kbdbrightnessup": "Keyboard Brightness Up", "xf86kbdbrightnessdown": "Keyboard Brightness Down",
    "xf86launch1": "Launch (1)", "xf86mail": "Launch Mail", "xf86calculator": "Launch Calculator",
}


def spawn_key(niri_key, mod="Meta"):
    """Qt key name for a bind that starts a program; like convert_key, plus the XF86 media keys."""
    key = convert_key(niri_key, mod)
    if key is None:
        *mods, last = niri_key.split("+")
        if last.lower() in XF86_KEYS:
            out = []
            for m in mods:
                ml = m.lower()
                if ml == "mod":
                    out.append(mod)
                elif ml in MODIFIERS:
                    out.append(MODIFIERS[ml])
                else:
                    return None
            order = ["Meta", "Ctrl", "Alt", "Shift"]
            key = "+".join(sorted(set(out), key=order.index) + [XF86_KEYS[last.lower()]])
    return key


def read_spawns(path, warn, nodes=None, mod="Meta"):
    """[(klass_key, args)] of the spawn and spawn-sh binds; args is the command line as a list."""
    spawns = []
    if nodes is None:
        try:
            nodes = parse_kdl(path)
        except KDLParseError:
            return spawns
    for blk in find(nodes, "binds"):
        for key, _, _, raw_cmds in blk[3]:
            for cmd in bind_commands(raw_cmds):
                name, args = cmd[0], cmd[1]
                if name not in ("spawn", "spawn-sh") or not args:
                    continue
                klass_key = spawn_key(key, mod)
                if klass_key is None or "," in klass_key:
                    warn(f"bind {key} {name} {' '.join(args)}")
                    continue
                if name == "spawn-sh":
                    args = ["sh", "-c", " ".join(args)]
                elif args[0].startswith("~/"):
                    args = [str(Path.home() / args[0][2:])] + args[1:]
                spawns.append((klass_key, args))
    return spawns


def exec_arg(arg):
    """One argument of a .desktop Exec line: quoted when it needs it (the Desktop Entry rules)."""
    arg = arg.replace("%", "%%")
    if re.fullmatch(r"[A-Za-z0-9_./:=@+,-]+", arg):
        return arg
    return '"' + re.sub(r'(["`$\\])', r"\\\1", arg) + '"'


def desktop_string(value):
    # the file format reads \\ as one backslash and \n, \r, \t as control characters: a raw line break would end the value
    return value.replace("\\", "\\\\").replace("\n", "\\n").replace("\r", "\\r").replace("\t", "\\t")


def spawn_files(spawns):
    """{file name: text}, one per bound key."""
    files = {}
    for klass_key, args in spawns:
        slug = "".join(c if c.isalnum() else f"_{ord(c):x}_" for c in klass_key)
        name = f"klass-bind-{slug}.desktop"
        command = shlex.join(args)
        text = "\n".join([
            "[Desktop Entry]",
            "# Made by niri2klass.py from a niri bind; rewritten on every run, removed with --remove-spawn.",
            "Type=Application",
            "Name=" + desktop_string(f"{command}"),
            "Exec=" + desktop_string(" ".join(exec_arg(a) for a in args)),
            "NoDisplay=true",
            "StartupNotify=false",
            "X-KDE-GlobalAccel-CommandShortcut=true",
            "X-KDE-Shortcuts=" + klass_key,
            SPAWN_MARKER,
            "",
        ])
        files[name] = text
    return files


def spawn_dir():
    return Path(os.environ.get("XDG_DATA_HOME", Path.home() / ".local/share")) / "applications"


def generated_spawn_files(directory, warn=None):
    if not directory.is_dir():
        return []
    marker = SPAWN_MARKER.encode("ascii")
    found = []
    for path in sorted(directory.glob("klass-bind-*.desktop")):
        try:
            data = path.read_bytes()
        except OSError as error:
            message = f"can't read {path}: {error}"
            if warn:
                warn(message)
            else:
                print(f"# skipped: {message}", file=sys.stderr)
            continue
        if marker in data:
            found.append(path)
    return found


def apply_spawns(files, dry):
    """Writes the files that changed, removes the stale ones; returns what it did, for printing."""
    directory = spawn_dir()
    done = []
    for old in generated_spawn_files(directory, lambda msg: print(f"# skipped: {msg}", file=sys.stderr)):
        if old.name not in files:
            if not dry:
                try:
                    old.unlink()
                except OSError as error:
                    print(f"# skipped: can't remove {old}: {error}", file=sys.stderr)
                    continue
            done.append(f"remove {old}")
    for name, text in sorted(files.items()):
        target = directory / name
        try:
            existing = target.read_text(encoding="utf-8")
        except (OSError, UnicodeDecodeError):
            existing = None
        if existing != text:
            if not dry:
                try:
                    directory.mkdir(parents=True, exist_ok=True)
                    target.write_text(text, encoding="utf-8")
                except OSError as error:
                    print(f"# skipped: can't write {target}: {error}", file=sys.stderr)
                    continue
            done.append(f"write {target}")
    if done and not dry:
        # kglobalacceld notices the changed service cache and registers (or drops) the shortcuts
        try:
            subprocess.run(["kbuildsycoca6", "--noincremental"], check=False, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        except FileNotFoundError:
            print("# kbuildsycoca6 not found: the shortcuts appear after the next login", file=sys.stderr)
    return done


# ---- the niri `input` block, only with --input ----

def touchpads():
    """(vendor, product, name) of the touchpads in /proc/bus/input/devices; Plasma keys them by decimal ids."""
    found = []
    try:
        blocks = Path("/proc/bus/input/devices").read_text().split("\n\n")
    except OSError:
        return found
    for block in blocks:
        ident = re.search(r"Vendor=([0-9a-f]+) Product=([0-9a-f]+)", block, re.I)
        name = re.search(r'^N: Name="(.*)"', block, re.M)
        if ident and name and re.search(r"touch\s*pad", name.group(1), re.I) and "mouse" in block:
            found.append((int(ident.group(1), 16), int(ident.group(2), 16), name.group(1)))
    return found


def read_input(path, warn, nodes=None):
    """[(file, [group, ...], key, value)] for kwriteconfig6, from niri's input block."""
    out = []
    if nodes is None:
        try:
            nodes = parse_kdl(path)
        except KDLParseError:
            return out
    for blk in find(nodes, "input"):
        kb = child(blk, "keyboard")
        if kb:
            xkb = child(kb, "xkb")
            if xkb:
                layout, variant, options = (child(xkb, n) for n in ("layout", "variant", "options"))
                if layout and layout[1]:
                    count = layout[1][0].count(",") + 1
                    out.append(("kxkbrc", ["Layout"], "Use", True))
                    out.append(("kxkbrc", ["Layout"], "LayoutList", layout[1][0]))
                    out.append(("kxkbrc", ["Layout"], "VariantList", variant[1][0] if variant and variant[1] else "," * (count - 1)))
                if options and options[1]:
                    out.append(("kxkbrc", ["Layout"], "ResetOldOptions", True))
                    out.append(("kxkbrc", ["Layout"], "Options", options[1][0]))
                if child(xkb, "model") or child(xkb, "rules"):
                    warn("input keyboard xkb model/rules (Plasma keeps its own)")
            delay, rate = child(kb, "repeat-delay"), child(kb, "repeat-rate")
            if delay and number(delay[1]) is not None or rate and number(rate[1]) is not None:
                out.append(("kcminputrc", ["Keyboard"], "KeyRepeat", "repeat"))
            if delay and number(delay[1]) is not None:
                out.append(("kcminputrc", ["Keyboard"], "RepeatDelay", number(delay[1])))
            if rate and number(rate[1]) is not None:
                out.append(("kcminputrc", ["Keyboard"], "RepeatRate", number(rate[1])))
        tp = child(blk, "touchpad")
        if tp:
            keys = []
            if child(tp, "natural-scroll"):
                keys.append(("NaturalScroll", True))
            if child(tp, "tap"):
                keys.append(("TapToClick", True))
            profile = child(tp, "accel-profile")
            if profile and profile[1]:
                flat = profile[1][0] == "flat"
                keys += [("PointerAccelerationProfileFlat", flat), ("PointerAccelerationProfileAdaptive", not flat)]
            if keys:
                devices = touchpads()
                if not devices:
                    warn("input touchpad: no touchpad found in /proc/bus/input/devices")
                for vendor, product, name in devices:
                    for key, value in keys:
                        out.append(("kcminputrc", ["Libinput", str(vendor), str(product), name], key, value))
    return out


def fmt(value):
    if isinstance(value, bool):
        return "true" if value else "false"
    return str(value).replace("\\", "\\\\").replace("\n", "\\n")  # an ini value is one line


def kwrite(file, group, key, value):
    groups = [group] if isinstance(group, str) else group
    args = ["kwriteconfig6", "--file", file]
    for g in groups:
        args += ["--group", g]
    args += ["--key", key]
    if isinstance(value, bool):
        args += ["--type", "bool", str(value).lower()]
    else:
        args.append(str(value))
    subprocess.run(args, check=True)


def main_karousel(pos, apply):
    warn = lambda msg: print("# skipped:", msg, file=sys.stderr)
    path = pos[0] if pos else DEFAULT_SHORTCUTS
    try:
        binds = karousel_binds(path, warn)
    except OSError as error:
        die(f"can't read {path}: {error}")
    fields = key_fields(binds)
    if not fields:
        die(f"no changed karousel-* shortcuts in the [kwin] group of {path}")
    if not read_klass_section(path):
        warn("no [klass] section in the file (enable Klass once first): can't check for keys that Klass's own actions already use")
    for action, (keep, lost) in sorted(clashes(binds, path).items()):
        name = action.replace("-", "_")
        fields[f"key1_{name}"] = keep[0] if keep else "none"
        fields[f"key2_{name}"] = keep[1] if len(keep) > 1 else ""
        for key, taker in lost:
            print(f"{action}: {key} taken by {taker}, removed")
    print("kwinrc [Script-klass]:")
    for key, value in fields.items():
        print(f"  {key}={value}")
    if apply:
        for key, value in fields.items():
            kwrite("kwinrc", "Script-klass", key, value)
        print("\nDone. Klass picks up the keys at once, no new login.")
    else:
        print("(nothing written; add --apply)")


DEFAULT_CONFIG = str(Path(os.environ.get("XDG_CONFIG_HOME") or "~/.config") / "niri" / "config.kdl")

SHELLS = ("bash", "zsh", "fish")
OPTIONS = ["--settings", "--json", "--apply", "--no-spawn", "--remove-spawn", "--karousel", "--input", "--quiet",
           "--color", "--completion", "--version", "--help"]

COMPLETIONS = {
    "bash": """# bash completion for niri2klass
_niri2klass() {
    local cur=${COMP_WORDS[COMP_CWORD]} prev=${COMP_WORDS[COMP_CWORD-1]}
    case $prev in
        --color) mapfile -t COMPREPLY < <(compgen -W "auto always never" -- "$cur"); return ;;
        --completion) mapfile -t COMPREPLY < <(compgen -W "bash zsh fish" -- "$cur"); return ;;
    esac
    if [[ $cur == -* ]]; then
        mapfile -t COMPREPLY < <(compgen -W "--settings --json --apply --no-spawn --remove-spawn --karousel --input -q --quiet --color= --completion -V --version -h --help" -- "$cur")
        [[ ${COMPREPLY[0]} == *= ]] && compopt -o nospace 2>/dev/null
    else
        mapfile -t COMPREPLY < <(compgen -f -- "$cur")
    fi
}
complete -o filenames -F _niri2klass niri2klass
""",
    "zsh": """#compdef niri2klass
# zsh completion for niri2klass
_arguments -s \\
    '--settings[print the [Script-klass] settings section]' \\
    '--json[print settings, keys and skipped lines as JSON]' \\
    '--apply[write the result with kwriteconfig6]' \\
    '--no-spawn[with --apply: no Plasma shortcuts for spawn binds]' \\
    '--remove-spawn[remove the shortcuts made from spawn binds and stop]' \\
    '--karousel[bring your Karousel shortcuts over]' \\
    '--input[the niri input block for Plasma]' \\
    '(-q --quiet)'{-q,--quiet}'[do not list what Klass cannot do]' \\
    '--color=[colour the help]:when:(auto always never)' \\
    '--completion=[print a completion script]:shell:(bash zsh fish)' \\
    '(- *)'{-h,--help}'[show help and exit]' \\
    '(- *)'{-V,--version}'[show the version and exit]' \\
    '*:file:_files'
""",
    "fish": """# fish completion for niri2klass
complete -c niri2klass -l settings -d 'Print the [Script-klass] settings section'
complete -c niri2klass -l json -d 'Print settings, keys and skipped lines as JSON'
complete -c niri2klass -l apply -d 'Write the result with kwriteconfig6'
complete -c niri2klass -l no-spawn -d 'With --apply: no Plasma shortcuts for spawn binds'
complete -c niri2klass -l remove-spawn -d 'Remove the shortcuts made from spawn binds'
complete -c niri2klass -l karousel -d 'Bring your Karousel shortcuts over'
complete -c niri2klass -l input -d 'The niri input block for Plasma'
complete -c niri2klass -s q -l quiet -d 'Do not list what Klass cannot do'
complete -c niri2klass -l color -x -a 'auto always never' -d 'Colour the help'
complete -c niri2klass -l completion -x -a 'bash zsh fish' -d 'Print a completion script'
complete -c niri2klass -s h -l help -d 'Show help and exit'
complete -c niri2klass -s V -l version -d 'Show the version and exit'
""",
}


class Parser(argparse.ArgumentParser):
    def error(self, message):
        print(f"{PROG}: {message}\nTry '{PROG} --help' for more information.", file=sys.stderr)
        sys.exit(2)


def use_color(when):
    if when == "always":
        return True
    if when == "never":
        return False
    return sys.stdout.isatty() and not os.environ.get("NO_COLOR")


def build_parser(bold):
    b = (lambda text: f"\033[1m{text}\033[0m") if bold else (lambda text: text)

    class Formatter(argparse.RawDescriptionHelpFormatter):
        def __init__(self, prog):
            super().__init__(prog, max_help_position=26, width=80)

        def add_usage(self, usage, actions, groups, prefix=None):
            super().add_usage(usage, actions, groups, b("Usage:") + " ")

        def start_section(self, heading):
            super().start_section(b(heading))

    epilog = f"""
{b("Examples:")}
  niri2klass                       Print the [klass] shortcut section for
                                  ~/.config/niri/config.kdl.
  niri2klass --settings            Show the settings it would write.
  niri2klass --apply               Write shortcuts and settings now.
  niri2klass --json my.kdl         JSON for a script (the settings page).
  niri2klass --input --apply       Take touchpad and keyboard settings too.
  niri2klass --karousel --apply    Import your Karousel shortcuts.
  niri2klass --remove-spawn        Remove the shortcuts made from spawn binds.

{b("Exit status:")}
  0   Success.
  1   Runtime failure: a file is missing or unreadable, kwriteconfig6 failed,
      no [klass] section yet (start Klass once first).
  2   Usage error: unknown option, bad argument.

{b("Files:")}
  ~/.config/niri/config.kdl     The default CONFIG (under $XDG_CONFIG_HOME).
  ~/.config/kglobalshortcutsrc  The default SHORTCUTSRC.
  ~/.config/kwinrc              Where --apply writes Klass's settings and keys.

{b("Environment:")}
  XDG_CONFIG_HOME   Base of the default paths. NO_COLOR disables --color=auto.

{b("See also:")}
  klass-mode(1), klass-update(1), man niri2klass
  https://github.com/NJMRgit/klass
"""
    parser = Parser(
        prog=PROG,
        usage=("niri2klass [OPTIONS] [CONFIG [SHORTCUTSRC]]\n"
               "       niri2klass --karousel [OPTIONS] [SHORTCUTSRC]\n"
               "       niri2klass --remove-spawn"),
        description=("Convert a niri config.kdl into Klass's shortcuts and settings. Without options\n"
                     "it prints the [klass] section for kglobalshortcutsrc; nothing is written\n"
                     "until you give --apply. Things Klass cannot do are listed on stderr as\n"
                     "\"# skipped: ...\". The settings page's \"Import niri config...\" button runs\n"
                     "this tool with --json."),
        epilog=epilog,
        formatter_class=Formatter,
        add_help=False,
        allow_abbrev=False,
    )
    args = parser.add_argument_group("Arguments")
    args.add_argument("paths", nargs="*", metavar="CONFIG [SHORTCUTSRC]",
                      help="niri config (default: $XDG_CONFIG_HOME/niri/config.kdl) and the shortcuts file to read "
                           "(default: $XDG_CONFIG_HOME/kglobalshortcutsrc)")
    out = parser.add_argument_group("Output")
    out.add_argument("--settings", action="store_true", help="print the [Script-klass] settings section")
    out.add_argument("--json", action="store_true",
                     help="print settings, shortcutKeys, keyFields and skipped as one JSON object")
    app = parser.add_argument_group("Apply")
    app.add_argument("--apply", action="store_true",
                     help="write settings and keys to kwinrc, and Plasma command shortcuts for the spawn binds "
                          "(~/.local/share/applications/klass-bind-*.desktop)")
    app.add_argument("--no-spawn", action="store_true", help="with --apply: leave the spawn binds out")
    app.add_argument("--remove-spawn", action="store_true", help="remove those shortcuts again and stop")
    kar = parser.add_argument_group("Karousel import")
    kar.add_argument("--karousel", action="store_true",
                     help="bring your Karousel shortcuts over (no niri config needed): the karousel-* keys of the [kwin] "
                          "group you changed; shows them, with --apply writes them")
    inp = parser.add_argument_group("Input")
    inp.add_argument("--input", action="store_true",
                     help="the niri input block for Plasma: touchpad natural-scroll, tap and accel-profile and key "
                          "repeat (kcminputrc), xkb layouts and options (kxkbrc); with --apply writes them")
    gen = parser.add_argument_group("General")
    gen.add_argument("-q", "--quiet", action="store_true", help="do not list the things Klass cannot do (# skipped)")
    gen.add_argument("--color", metavar="WHEN", default="auto", help="colour the help: auto (default), always or never")
    gen.add_argument("--completion", metavar="SHELL", help="print a completion script for bash, zsh or fish")
    gen.add_argument("-h", "--help", action="store_true", help="show this help and exit")
    gen.add_argument("-V", "--version", action="store_true", help="show the version and exit")
    return parser


class QuietStderr:
    """Drops the "# skipped" notes (--quiet); errors still get through. print() writes a line in pieces."""

    def __init__(self, real):
        self.real = real
        self.dropping = False

    def write(self, text):
        if self.dropping or text.startswith("# skipped"):
            self.dropping = text != "\n"
            return len(text)
        return self.real.write(text)

    def __getattr__(self, name):
        return getattr(self.real, name)


def main():
    # --color is needed before the help is built; the real check comes with the full parse
    when = "auto"
    for index, arg in enumerate(sys.argv[1:], 1):
        if arg == "--":
            break
        if arg.startswith("--color="):
            when = arg[8:]
        elif arg == "--color" and index < len(sys.argv) - 1:
            when = sys.argv[index + 1]
    if when not in ("auto", "always", "never"):
        when = "auto"
    parser = build_parser(use_color(when))
    argv = sys.argv[1:]
    tail = []
    if "--" in argv:  # everything after -- is a file name
        tail = argv[argv.index("--") + 1:]
        argv = argv[:argv.index("--")]
    ns, extra = parser.parse_known_intermixed_args(argv)
    ns.paths = ns.paths + tail
    for arg in extra:
        parser.error(f"unknown option '{arg}'" if arg.startswith("-") else f"unexpected argument '{arg}'")
    if ns.color not in ("auto", "always", "never"):
        parser.error(f"invalid argument '{ns.color}' for '--color' (use auto, always or never)")
    if ns.help:
        parser.print_help()
        return
    if ns.version:
        print(f"{PROG} {tool_version()}")
        return
    if ns.completion is not None:
        if ns.completion not in SHELLS:
            parser.error(f"unknown shell '{ns.completion}' (use bash, zsh or fish)")
        sys.stdout.write(COMPLETIONS[ns.completion])
        return
    if ns.quiet:
        sys.stderr = QuietStderr(sys.stderr)
    try:
        run(parser, ns)
    except KDLParseError as error:
        die(str(error))
    except subprocess.CalledProcessError as error:
        die(f"{' '.join(map(str, error.cmd[:1]))} failed (exit {error.returncode})")
    except FileNotFoundError as error:
        die(f"{error.filename or error}: not found" if error.filename else str(error))
    except OSError as error:
        die(str(error))
    except BrokenPipeError:
        sys.stderr = None
        os._exit(1)
    except KeyboardInterrupt:
        sys.exit(130)


def run(parser, ns):
    pos = ns.paths
    flags = {"--" + name.replace("_", "-") for name in ("settings", "json", "apply", "no_spawn", "remove_spawn", "karousel", "input")
             if getattr(ns, name)}
    if "--karousel" in flags:
        if len(pos) > 1 or flags - {"--karousel", "--apply"}:
            parser.error("--karousel takes at most SHORTCUTSRC and only --apply with it")
        return main_karousel(pos, "--apply" in flags)
    if "--remove-spawn" in flags and flags != {"--remove-spawn"}:
        parser.error("--remove-spawn cannot be combined with other options")
    if "--json" in flags and flags != {"--json"}:
        parser.error("--json cannot be combined with other options")
    if "--settings" in flags and flags & {"--json", "--apply", "--no-spawn", "--remove-spawn"}:
        parser.error("--settings cannot be combined with --json, --apply, --no-spawn or --remove-spawn")
    if "--no-spawn" in flags and "--apply" not in flags:
        parser.error("--no-spawn only goes with --apply")
    if len(pos) > 2:
        parser.error(f"unexpected argument '{pos[2]}'")
    pos = [str(Path(p).expanduser()) for p in (pos or [DEFAULT_CONFIG])]
    nodes = None
    if "--remove-spawn" not in flags:
        if not Path(pos[0]).is_file():
            die(f"can't read {pos[0]}: no such file (pass the path of your niri config.kdl)")
        if len(pos) == 2 and not Path(pos[1]).is_file():
            die(f"can't read {pos[1]}: no such file")
        nodes = parse_kdl(pos[0])
    shortcuts_file = pos[1] if len(pos) == 2 else DEFAULT_SHORTCUTS
    warn = lambda msg: print("# skipped:", msg, file=sys.stderr)

    if "--json" in flags:
        # what the TypeScript importer (src/lib/niri/import.ts) makes of the file: settings, keys and the skipped lines;
        # keyFields are the key1_/key2_ settings (what --apply writes), the settings page of Klass reads this
        binds, skipped, settings = analyse(pos[0], nodes)
        print(json.dumps({"settings": settings, "shortcutKeys": binds, "keyFields": key_fields(binds), "skipped": skipped}, sort_keys=True))
        return
    if "--remove-spawn" in flags:
        for line in apply_spawns({}, dry=False):
            print(line)
        return
    if "--input" in flags:
        changes = read_input(pos[0], warn, nodes)
        for file, groups, key, value in changes:
            print(f"{file} [{']['.join(groups)}] {key}={fmt(value)}")
        if "--apply" in flags:
            for file, groups, key, value in changes:
                kwrite(file, groups, key, value)
            print("\nDone. Key repeat and layouts apply after a new login, touchpad settings at once or after a replug.")
        else:
            print("(nothing written; add --apply)")
        if flags <= {"--input", "--apply"}:
            return
    if "--settings" in flags or "--apply" in flags:
        settings = read_settings(pos[0], warn, nodes)
    if "--apply" in flags:
        binds = analyse(pos[0], nodes)[0]
        fields = key_fields(binds)
        kwinrc = Path(os.environ.get("XDG_CONFIG_HOME", "~/.config")) / "kwinrc"
        previously_imported = read_manifest()
        stale = stale_key_fields(kwinrc, fields, previously_imported)
        print("kwinrc [Script-klass]:")
        all_values = {**settings, **fields}
        for key, value in all_values.items():
            print(f"  {key}={fmt(value)}")
        for key in stale:
            print(f"  {key} removed")
        for key, value in all_values.items():
            kwrite("kwinrc", "Script-klass", key, value)
        for key in stale:
            subprocess.run(["kwriteconfig6", "--file", "kwinrc", "--group", "Script-klass", "--key", key, "--delete"], check=True)
        write_manifest(set(fields))
        if "--no-spawn" not in flags:
            mod = mod_key(nodes, lambda msg: None)
            spawns = read_spawns(pos[0], warn, nodes, mod)
            for line in apply_spawns(spawn_files(spawns), dry=False):
                print(line)
        else:
            for line in apply_spawns({}, dry=False):
                print(line)
        print("\nDone. Klass picks up settings and shortcut keys at once, no new login.")
    elif "--settings" in flags:
        print("[Script-klass]")
        for key, value in settings.items():
            print(f"{key}={fmt(value)}")
    else:
        print("[klass]\n_k_friendly_name=Klass")
        for key, value in shortcut_lines(pos[0], shortcuts_file, warn, nodes).items():
            print(f"{key}={value}")


if __name__ == "__main__":
    main()
