import QtQuick 6.0
import org.kde.kirigami as Kirigami

// Loaded only when a colour setting names a scheme role that SystemPalette does not
// provide (for example "link" or "inactive-text"), so the common hex colours and
// the base SystemPalette roles do not pull in Kirigami at script startup.
QtObject {
    readonly property color disabledText: Kirigami.Theme.disabledTextColor
    readonly property color link: Kirigami.Theme.linkColor
    readonly property color visitedLink: Kirigami.Theme.visitedLinkColor
    readonly property color focus: Kirigami.Theme.focusColor
    readonly property color hover: Kirigami.Theme.hoverColor
    readonly property color negative: Kirigami.Theme.negativeTextColor
    readonly property color neutral: Kirigami.Theme.neutralTextColor
    readonly property color positive: Kirigami.Theme.positiveTextColor
}
