#!/usr/bin/env python3
"""Part of tools/i18n-check.sh: compares every translation in a .po file with its source text."""
import re
import sys
from collections import Counter

# words of niri's configuration and Klass's settings that stay as they are, besides every lowercase-hyphenated word
KEYWORDS = [
    "ease-out-expo", "ease-out-cubic", "cubic-bezier", "window-rule", "app-id", "title", "regex",
    "Meta", "Ctrl", "Alt", "Shift", "Mod", "WheelScrollDown", "WheelScrollUp", "WheelScrollLeft", "WheelScrollRight",
    "MouseBack", "MouseForward", "JSON", "KDL", "sudo", "install.sh", "klass-update", "klass-mode", "qdbus6", "kwinrc",
]
PRODUCTS = ["Klass", "niri", "KWin", "KDE", "Plasma", "Karousel"]
# hyphenated English words that are prose, not niri words
PROSE = {"previous-used", "full-screen", "one-time", "log-out", "re-read", "see-through", "three-finger", "four-finger", "two-finger",
         "edge-to-edge", "screen-edge", "re-fullscreen", "top-left", "cross-fade", "open-floating", "set-up", "built-in", "per-window"}
# texts that are not texts (the language code of the translation)
SKIP = {"en"}
# a translation may show the key names the way KDE shows them in that language (the key itself is stored in English)
KEY_LABELS = {"de": {"Ctrl": "Strg", "Shift": "Umschalt"}}
# translatable although they are on KEYWORDS (a word of the sentence, not a value of the configuration)
TRANSLATABLE_KEYWORDS = {"regex", "title"}

PLACEHOLDER = re.compile(r"%\d+|\{\}|</?(?:b|i|u|br|p|a|code|tt|html|span|font|table|tr|td)\b[^>]*>|\\n")
HYPHENATED = re.compile(r"(?<![\w-])[a-z]+(?:-[a-z0-9]+)+(?![\w-])")
MODKEY = re.compile(r"\b(?:Mod|Meta|Ctrl|Alt|Shift|Super)\+(?:[A-Z][A-Za-z0-9_]*|\d|F\d+|[/?!])")


def unquote(parts):
    escapes = {"n": "\n", '"': '"', "\\": "\\"}
    return "".join(re.sub(r'\\(["\\n])', lambda m: escapes[m.group(1)], p) for p in parts)


def parse(path):
    entries = []
    cur = None
    field = None
    for raw in open(path, encoding="utf8"):
        line = raw.rstrip("\n")
        if line.startswith("#,") and cur is not None and "fuzzy" in line:
            cur["fuzzy"] = True
        m = re.match(r"^(msgctxt|msgid_plural|msgid|msgstr(?:\[\d+\])?) \"(.*)\"$", line)
        if m:
            key, val = m.group(1), m.group(2)
            if key in ("msgctxt", "msgid") and (cur is None or cur.get("done")):
                cur = {"fields": {}, "done": False}
                entries.append(cur)
            if key.startswith("msgstr"):
                cur["done"] = True
            field = key
            cur["fields"][field] = [val]
            continue
        m = re.match(r"^\"(.*)\"$", line)
        if m and cur is not None and field:
            cur["fields"][field].append(m.group(1))
    out = []
    for e in entries:
        out.append({k: unquote(v) for k, v in e["fields"].items()})
    return out


def tokens(source):
    found = []
    for t in HYPHENATED.findall(source):
        if t not in PROSE:
            found.append(t)
    found += MODKEY.findall(source)
    for k in KEYWORDS:
        if k in TRANSLATABLE_KEYWORDS:
            continue
        if re.search(r"(?<![\w-])" + re.escape(k) + r"(?![\w-])", source):
            found.append(k)
    if re.search(r"\bspring(?= [A-Z0-9])", source):  # the keyword of niri's animation format, not the physical spring
        found.append("spring ")
    for p in PRODUCTS:
        if re.search(r"\b" + p + r"\b", source):
            found.append(p)
    return found


def main(path):
    bad = 0
    lang = path.rsplit("/", 1)[-1].split(".")[0]
    for e in parse(path):
        mid = e.get("msgid", "")
        if mid == "" or mid in SKIP:
            continue
        if mid in KEY_LABELS.get(lang, {}):
            if e.get("msgstr") != KEY_LABELS[lang][mid]:
                bad += 1
                print("FAIL %s: %r should be %r" % (path, mid, KEY_LABELS[lang][mid]))
            continue
        sources = [mid] + ([e["msgid_plural"]] if "msgid_plural" in e else [])
        strs = [v for k, v in e.items() if k.startswith("msgstr")]
        for s in strs:
            problems = []
            # a plural text has its own %1 in each form; one of the sources must fit
            for src in sources:
                if Counter(PLACEHOLDER.findall(src)) == Counter(PLACEHOLDER.findall(s)):
                    break
            else:
                problems.append("placeholders %s -> %s" % (PLACEHOLDER.findall(sources[0]), PLACEHOLDER.findall(s)))
            for t in tokens(mid):
                if t not in s:
                    problems.append("lost %r" % t)
            if re.search(r"(?<!&)&(?!&)", s.replace("&&", "")) and not re.search(r"(?<!&)&(?!&)", mid.replace("&&", "")):
                problems.append("a single & would become a keyboard mnemonic (write && for an ampersand)")
            if ": " in mid and ": " not in s:
                problems.append('lost ": "')
            if s[:1].isspace() != mid[:1].isspace() or s[-1:].isspace() != mid[-1:].isspace() or ("  " in s and "  " not in mid):
                problems.append("stray spaces")
            if problems:
                bad += 1
                print("FAIL %s: %r: %s" % (path, mid[:70], "; ".join(sorted(set(problems)))))
    return 1 if bad else 0


sys.exit(main(sys.argv[1]))
