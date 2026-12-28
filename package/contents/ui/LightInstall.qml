import QtQuick
import QtCore as QC
import org.kde.kwin
import org.kde.plasma.core as PlasmaCore
import org.kde.plasma.components as PlasmaComponents3
import org.kde.plasma.plasma5support as P5
import org.kde.kirigami as Kirigami

// Only the KDE Store build (Edition.light) loads this. A small popup, once: this is the light version, and a button that
// opens the user's terminal to install the full one (contents/tools/install-full.sh downloads that release, checks its
// sha256 and runs its install.sh; nothing runs before the button is pressed). A Qt.Popup window, as the hotkey overlay is.
Item {
    id: offer

    // the version of this script (the release the full install is taken from; install-full.sh status says it) and where
    // install-full.sh is (set by main.qml)
    property string version: ""
    property string launcher: ""
    property rect screenRect: Qt.rect(0, 0, 1280, 720)

    // klassrc is Klass's own file (see HotkeyOverlay); "askedFor" is the version the popup was last shown for
    QC.Settings {
        id: store
        category: "LightInstall"
        location: QC.StandardPaths.writableLocation(QC.StandardPaths.GenericConfigLocation) + "/klassrc"
        property bool dontAsk: false
        property string askedFor: ""
    }

    // the script asks install-full.sh whether a full install is on this machine already (then there is nothing to offer)
    function offerIfWanted() {
        store.sync();
        if (launcher === "" || store.dontAsk || dialog.visible) {
            return;
        }
        runner.connectSource("sh " + quote(launcher) + " status");
    }

    function quote(text) {
        return "'" + String(text).replace(/'/g, "'\\''") + "'";
    }

    function open() {
        if (Workspace.activeScreen) {
            screenRect = Workspace.activeScreen.geometry;
        }
        store.askedFor = version;
        store.sync();
        dialog.visible = true;
        place();
        content.forceActiveFocus();
    }

    function close() {
        dialog.visible = false;
    }

    function place() {
        if (!dialog.visible) {
            return;
        }
        dialog.x = Math.round(screenRect.x + (screenRect.width - content.width) / 2);
        dialog.y = Math.round(screenRect.y + (screenRect.height - content.height) / 2);
    }

    P5.DataSource {
        id: runner
        engine: "executable"
        connectedSources: []
        onNewData: (source, data) => {
            disconnectSource(source);
            const out = String(data["stdout"] ?? "").trim();
            if (source === offer.requestRead) {
                offer.onRequestValue(out === "true" ? "true" : "false");
            } else if (source.endsWith(" status")) {
                const words = out.split(" ");
                if (words[0] === "light" && words.length > 1 && store.askedFor !== words[1]) {
                    offer.version = words[1];
                    offer.open();
                }
            } else {
                offer.launching = false;
                console.log("Klass: install-full.sh launch finished with " + data["exit code"] + " " + out);
            }
        }
    }

    // The button "Install full version" on the store version's settings page (tools/store-config-ui.mjs) flips the setting
    // installFullRequest in kwinrc when Apply is pressed. The script notes its value when it starts, and every time kwinrc
    // changes (main.qml) it looks again: another value is a press of the button. Works also after the popup was dismissed
    // for good, and nothing runs before the button is pressed.
    readonly property string requestRead: "kreadconfig6 --file kwinrc --group Script-klass --key installFullRequest --default false"
    property string lastRequest: ""

    function checkRequest() {
        runner.connectSource(requestRead);
    }

    property bool launching: false

    function onRequestValue(value) {
        const text = String(value ?? "").trim().toLowerCase();
        const normalized = text === "true" ? "true" : "false";
        if (lastRequest === "") {
            lastRequest = normalized;
            return;
        }
        if (normalized !== lastRequest) {
            lastRequest = normalized;
            // Only a fresh explicit positive request may launch the installer;
            // clearing the key, "false", unknown values and same-value kwinrc
            // rewrites fail closed. The store page button toggles the boolean,
            // so its next press flips true -> false and does nothing.
            if (normalized === "true") {
                installFull();
            }
        }
    }

    function installFull() {
        if (launching || launcher === "") {
            return;
        }
        launching = true;
        close();
        runner.connectSource("sh " + quote(launcher) + " launch");
    }

    function dismissForever() {
        store.dontAsk = true;
        store.sync();
        close();
    }

    PlasmaCore.Dialog {
        id: dialog
        title: "klass-light-install"
        flags: Qt.Popup | Qt.FramelessWindowHint
        location: PlasmaCore.Types.Floating
        visible: false

        mainItem: FocusScope {
            id: content
            focus: true
            readonly property int padding: Kirigami.Units.gridUnit
            width: Kirigami.Units.gridUnit * 26 + padding * 2
            height: padding * 2 + stack.height
            Keys.onPressed: (event) => {
                if (event.key === Qt.Key_Escape) {
                    offer.close();
                    event.accepted = true;
                }
            }
            onWidthChanged: offer.place()
            onHeightChanged: offer.place()

            Column {
                id: stack
                x: content.padding
                y: content.padding
                width: parent.width - content.padding * 2
                spacing: Kirigami.Units.largeSpacing

                Kirigami.Heading {
                    level: 3
                    font.weight: Font.Bold
                    // i18n: the title of the popup in the KDE Store version of Klass
                    text: i18nd("klass", "This is the light version of Klass")
                    width: parent.width
                    horizontalAlignment: Text.AlignHCenter
                }

                PlasmaComponents3.Label {
                    width: parent.width
                    wrapMode: Text.WordWrap
                    // i18n: the popup of the KDE Store version; the full version has these effects, built for the user's KWin
                    text: i18nd("klass", "It has no overview, no touchpad gestures and no window decorations (focus ring, borders, rounded corners). The full version adds them.")
                }

                PlasmaComponents3.Label {
                    width: parent.width
                    wrapMode: Text.WordWrap
                    opacity: 0.7
                    // i18n: the popup of the KDE Store version; %1 is a version number such as 1.3. A terminal opens, so the user sees every step
                    text: i18nd("klass", "A terminal opens that downloads Klass %1 from GitHub, checks it and runs its installer.", offer.version)
                }

                Row {
                    anchors.horizontalCenter: parent.horizontalCenter
                    spacing: Kirigami.Units.largeSpacing

                    PlasmaComponents3.Button {
                        // i18n: a button of the popup of the KDE Store version: install the full version now
                        text: i18nd("klass", "Install full version")
                        highlighted: true
                        onClicked: offer.installFull()
                    }
                    PlasmaComponents3.Button {
                        // i18n: a button of the popup of the KDE Store version: close it, it comes back with the next version
                        text: i18nd("klass", "Not now")
                        onClicked: offer.close()
                    }
                    PlasmaComponents3.Button {
                        // i18n: a button of the popup of the KDE Store version: never show it again
                        text: i18nd("klass", "Don't ask again")
                        onClicked: offer.dismissForever()
                    }
                }
            }
        }
    }
}
