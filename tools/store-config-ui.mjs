// Makes the settings page of the KDE Store version from the full one:   node tools/store-config-ui.mjs IN.ui OUT.ui
//
// The store download is only the script, it has no compiled effects. A setting that does nothing without them must not be
// shown there. tools/gen_config_ui.py marks the rows of those settings (EFFECT_ONLY) with the dynamic property
// klassEffectOnly on their widgets; this removes every marked row, then the group boxes and tabs that are left without a
// setting, the connections to removed widgets, and puts a notice with the link to the full version at the top.
// The full page (package/contents/ui/config.ui) is not changed by this.
import { readFileSync, writeFileSync } from "node:fs";

const MARK = "klassEffectOnly";
const RELEASES = "https://github.com/NJMRgit/klass/releases";
const NOTICE = "This is the KDE Store version of Klass, the script without its compiled effects. Settings that need "
    + "the effects (animations, shadows, rounded corners, the overview and a few more) are hidden. "
    + `The full version has them all: <a href="${RELEASES}">${RELEASES}</a>, or press the button below and Apply.`;

const BUTTON_TIP = "Opens a terminal that downloads the full version from GitHub, checks it and runs its installer. "
    + "Press this, then Apply: the terminal opens when the settings are applied. Nothing runs before that.";

// a small parser for the .ui files: elements with raw attributes, children and raw text (escapes stay as they are)
function parse(text) {
    const root = { tag: "#root", attrs: "", children: [] };
    const stack = [root];
    for (const token of text.match(/<[^>]*>|[^<]+/g) ?? []) {
        const top = stack[stack.length - 1];
        if (token.startsWith("<?") || token.startsWith("<!")) {
            top.children.push({ raw: token });
        } else if (token.startsWith("</")) {
            stack.pop();
        } else if (token.startsWith("<")) {
            const m = /^<([^\s/>]+)([^>]*?)(\/?)>$/.exec(token);
            const node = { tag: m[1], attrs: m[2], children: [] };
            top.children.push(node);
            if (m[3] === "") {
                stack.push(node);
            } else {
                node.selfClosed = true;
            }
        } else {
            top.children.push({ raw: token });
        }
    }
    return root;
}

function serialize(node) {
    if (node.raw !== undefined) {
        return node.raw;
    }
    if (node.tag === "#root") {
        return node.children.map(serialize).join("");
    }
    if (node.selfClosed) {
        return `<${node.tag}${node.attrs}/>`;
    }
    return `<${node.tag}${node.attrs}>${node.children.map(serialize).join("")}</${node.tag}>`;
}

const elements = (node) => node.children.filter((c) => c.tag !== undefined);
const attr = (node, name) => new RegExp(`\\b${name}="([^"]*)"`).exec(node.attrs)?.[1];
const text = (node) => node.children.map((c) => c.raw ?? text(c)).join("");

function walk(node, visit) {
    visit(node);
    for (const child of elements(node)) {
        walk(child, visit);
    }
}

function find(node, test) {
    let found = null;
    walk(node, (n) => { if (found === null && test(n)) { found = n; } });
    return found;
}

function hasKcfg(node) {
    return find(node, (n) => n.tag === "widget" && (attr(n, "name") ?? "").startsWith("kcfg_")) !== null;
}

// the widget that an <item> holds, if it has the mark as one of its own properties
function marked(item) {
    const widget = elements(item).find((c) => c.tag === "widget");
    return widget !== undefined && elements(widget).some((p) => p.tag === "property" && attr(p, "name") === MARK);
}

// drops the marked rows of a form layout, the rows after them move up
function dropRows(layout) {
    const items = elements(layout).filter((c) => c.tag === "item");
    const gone = new Set(items.filter(marked).map((i) => attr(i, "row")));
    if (gone.size === 0) {
        return;
    }
    const kept = [...new Set(items.map((i) => attr(i, "row")))].filter((r) => !gone.has(r));
    for (const item of items) {
        const row = attr(item, "row");
        if (gone.has(row)) {
            layout.children.splice(layout.children.indexOf(item), 1);
        } else {
            item.attrs = item.attrs.replace(/\brow="\d+"/, `row="${kept.indexOf(row)}"`);
        }
    }
}

function removeWhere(root, test) {
    walk(root, (n) => {
        if (n.children === undefined) {
            return;
        }
        n.children = n.children.filter((c) => !test(c));
    });
}

const [input, output] = process.argv.slice(2);
const doc = parse(readFileSync(input, "utf8"));

walk(doc, (n) => {
    if (n.tag === "layout" && attr(n, "class") === "QFormLayout") {
        dropRows(n);
    }
});

// a group box with no setting left, then a tab (Shortcuts has none of the marks, its rows are all kept; Credits has no settings)
const keepGroup = (w) => attr(w, "name") === "group_Credits";
removeWhere(doc, (c) => c.tag === "item" && elements(c).some((w) => w.tag === "widget" && attr(w, "class") === "QGroupBox" && !hasKcfg(w) && !keepGroup(w)));
removeWhere(doc, (c) => c.tag === "widget" && (attr(c, "name") ?? "").startsWith("tab_") && !hasKcfg(c));

// connections to widgets that are gone (the insert hint's accent check box greys out its color)
const names = new Set();
walk(doc, (n) => { if (n.tag === "widget" && attr(n, "name") !== undefined) { names.add(attr(n, "name")); } });
const connections = find(doc, (n) => n.tag === "connections");
if (connections !== null) {
    connections.children = connections.children.filter((c) => {
        if (c.tag !== "connection") {
            return true;
        }
        const ends = elements(c).filter((e) => e.tag === "sender" || e.tag === "receiver").map(text);
        return ends.every((e) => names.has(e));
    });
}

const main = find(doc, (n) => n.tag === "layout" && attr(n, "name") === "layout_main");
const esc = (t) => t.replace(/&/g, "&amp;").replace(/</g, "&lt;").replace(/>/g, "&gt;");
const label = parse(
    '<item><widget class="QLabel" name="label_storeNotice">'
    + `<property name="text"><string>${esc(NOTICE)}</string></property>`
    + '<property name="textFormat"><enum>Qt::RichText</enum></property>'
    + '<property name="wordWrap"><bool>true</bool></property>'
    + '<property name="openExternalLinks"><bool>true</bool></property>'
    + "</widget></item>").children[0];

// The generic settings page can only bind widgets to settings, it can not run anything. So the small button below flips a
// hidden check box (kcfg_installFullRequest, an entry of config/main.xml that the full page does not have); Apply writes
// that to kwinrc, and the script (LightInstall.qml) starts the same terminal installer as the popup when it sees the value
// change. Flipping, not setting, so that it works every time and the script never has to write the value back.
const button = parse(
    '<item><layout class="QHBoxLayout" name="layout_installFull">'
    + '<item><widget class="QPushButton" name="button_installFull">'
    + '<property name="text"><string>Install full version</string></property>'
    + `<property name="toolTip"><string>${esc(BUTTON_TIP)}</string></property>`
    + "</widget></item>"
    + '<item><widget class="QCheckBox" name="kcfg_installFullRequest"><property name="visible"><bool>false</bool></property></widget></item>'
    + '<item><spacer name="spacer_installFull"><property name="orientation"><enum>Qt::Horizontal</enum></property>'
    + '<property name="sizeHint" stdset="0"><size><width>40</width><height>20</height></size></property></spacer></item>'
    + "</layout></item>").children[0];
main.children.unshift(button);
main.children.unshift(label);

const connection = parse(
    '<connection><sender>button_installFull</sender><signal>clicked()</signal>'
    + "<receiver>kcfg_installFullRequest</receiver><slot>toggle()</slot></connection>").children[0];
if (connections !== null) {
    connections.children.push(connection);
} else {
    doc.children.find((c) => c.tag === "ui").children.push({ tag: "connections", attrs: "", children: [connection] });
}

writeFileSync(output, serialize(doc));
