#!/usr/bin/env python3
"""Part of tools/i18n-extract.sh: lists the texts of a Qt Designer form (config.ui) as tr("...") calls, one per line, for xgettext.

    i18n-ui-extract.py config.ui > config.ui.cpp

What Qt's form loader asks to translate: every <string> of the properties text, toolTip, whatsThis, statusTip, title,
windowTitle, placeholderText, specialValueText and of the tab/page "title" attribute, unless it has notr="true". The
"comment" attribute of a string is the disambiguation (msgctxt). Units (px, ms, %), colours and the like are left out: they
stay as they are in every language (KlassConfig.cpp's translator answers them with nothing, so they are not looked up).
"""
import re
import sys
import xml.etree.ElementTree as ET

PROPS = {"text", "toolTip", "whatsThis", "statusTip", "title", "windowTitle", "placeholderText", "specialValueText", "suffix", "prefix"}
# placeholders are mostly examples of a format (spring 1 800 0.0001, #7fc8ff, {"web": ...}) that stay as they are; only these are words
PLACEHOLDER_WORDS = {"window's own width", "focus ring color", "same as color", "wallpaper", "Search shortcuts by name or key"}
SKIP = re.compile(r"^\s*(px|ms|s|%|°|fps|x|px/s)?\s*$|^#[0-9A-Fa-f]{3,8}$")


def c_string(text):
    out = text.replace("\\", "\\\\").replace('"', '\\"').replace("\n", "\\n").replace("\t", "\\t")
    return '"' + out + '"'


s_property = {}


def strings(root):
    """Yield translatable <string> elements from one parsed XML root.

    The root must stay the same object between passes so the Element-keyed
    ``s_property`` metadata remains valid (re-parsing produced new element
    objects and made placeholder filtering silently fail).
    """
    if not hasattr(root, "iter"):
        root = ET.parse(root).getroot()
    for prop in root.iter("property"):
        if prop.get("name") in PROPS:
            for s in prop.findall("string"):
                s_property[s] = prop.get("name")
                yield s
    for attr in root.iter("attribute"):
        if attr.get("name") in ("title", "toolTip"):
            for s in attr.findall("string"):
                s_property[s] = attr.get("name")
                yield s


# A text that differs only in a number from 1 to 9 ("Column to position 3", "Focus: window 7 in column") is one
# message with {}: the translator of KlassConfig.cpp looks the text up as it is, then with the number replaced by {}.
NUMBER = re.compile(r"(?<![\w.%#/])[1-9](?![\w.%/])")


def template(text):
    return NUMBER.sub("{}", text) if len(NUMBER.findall(text)) == 1 else None


def main(path):
    root = ET.parse(path).getroot()
    texts = []
    for s in strings(root):
        texts.append(s.text or "")
    variants = {}
    for t in texts:
        tpl = template(t)
        if tpl:
            variants.setdefault(tpl, set()).add(NUMBER.search(t).group(0))
    numbered = {tpl for tpl, digits in variants.items() if len(digits) >= 5}
    seen = set()
    for s in strings(root):
        text = s.text or ""
        name = s_property.get(s, "")
        if name == "placeholderText" and text not in PLACEHOLDER_WORDS:
            continue
        if s.get("notr") == "true" or SKIP.match(text) or not re.search(r"[A-Za-z]{2}", text):
            continue
        tpl = template(text)
        if tpl in numbered:
            text = tpl
        key = (s.get("comment") or "", text)
        if key in seen:
            continue
        seen.add(key)
        if key[0]:
            print("tr(%s, %s);" % (c_string(text), c_string(key[0])))
        else:
            print("tr(%s);" % c_string(text))


main(sys.argv[1])
