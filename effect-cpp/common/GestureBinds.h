/*
    The touchpad gesture binds (kwinrc [Script-klass] gestureBinds), parsed like src/lib/gestures/GestureBinds.ts does
    (keep both in step): one bind per line, "<modifiers>+<fingers>+Swipe<trigger>=<action>[@<step>|@once]"
    (modifiers: Meta Ctrl Alt Shift MouseLeft MouseRight MouseMiddle MouseBack MouseForward).
    License: GPL-3.0-or-later.
*/
#pragma once

#include <QCoreApplication>
#include <QList>
#include <QPair>
#include <QRegularExpression>
#include <QString>
#include <QStringList>
#include <Qt>
#include <chrono>

namespace KlassGestures
{

// A held mouse button as a modifier ("MouseBack+3+SwipeLeft=focus-left"): the button's bit is kept in the modifier set
// next to the keyboard ones (Qt's button values, 0x1 to 0x10, never overlap the keyboard modifier values).
inline Qt::KeyboardModifiers buttonBit(Qt::MouseButton button)
{
    return Qt::KeyboardModifiers(int(button));
}

inline Qt::KeyboardModifiers buttonBits(Qt::MouseButtons buttons)
{
    return Qt::KeyboardModifiers(int(buttons & (Qt::LeftButton | Qt::RightButton | Qt::MiddleButton | Qt::BackButton | Qt::ForwardButton)));
}

// the buttons among a bind's modifiers
inline Qt::MouseButtons buttonsOf(Qt::KeyboardModifiers modifiers)
{
    return Qt::MouseButtons(int(modifiers) & int(Qt::LeftButton | Qt::RightButton | Qt::MiddleButton | Qt::BackButton | Qt::ForwardButton));
}

enum class Kind { Discrete, ViewScroll, DesktopSwitch, Overview, WindowDrag };
enum class Trigger { Left, Right, Up, Down, Horizontal, Vertical, PinchIn, PinchOut, Any };

struct Bind
{
    int fingers = 3;
    Qt::KeyboardModifiers modifiers;
    Trigger trigger = Trigger::Horizontal;
    Kind kind = Kind::Discrete;
    QString action; // the Klass shortcut name a discrete bind runs
    int step = 0;   // discrete: run again every this many units of travel (0: once per swipe)
    bool immediate = false; // discrete: "@N" or "@once": runs as the travel crosses the threshold, not cancellable
};

struct Settings
{
    QList<Bind> binds;
    double threshold = 100.0; // units of travel before a discrete bind runs
    QStringList errors;
};

inline QString defaultBinds()
{
    return QStringLiteral("3+SwipeHorizontal=view-scroll\n3+SwipeVertical=desktop-switch\n4+SwipeVertical=overview");
}

// the old switches drop the default line of their gesture
inline QString migrate(const QString &text, bool scroll, bool desktopSwitch, bool overview)
{
    QStringList kept;
    for (const QString &raw : text.split(QRegularExpression(QStringLiteral("[;\r\n]")))) {
        const int equals = raw.indexOf(QLatin1Char('='));
        if (equals >= 0) {
            const QString action = raw.mid(equals + 1).trimmed();
            const QString trigger = raw.left(equals).trimmed();
            if (trigger.endsWith(QLatin1String("SwipeHorizontal")) || trigger.endsWith(QLatin1String("SwipeVertical"))) {
                if ((!scroll && action == QLatin1String("view-scroll")) || (!desktopSwitch && action == QLatin1String("desktop-switch"))
                    || (!overview && action == QLatin1String("overview"))) {
                    continue;
                }
            }
        }
        kept << raw;
    }
    return kept.join(QLatin1Char('\n'));
}

// action names are not checked here (the script checked them and an unknown one only fails to run)
inline Settings parse(const QString &text)
{
    Settings out;
    QStringList seen;
    for (const QString &raw : text.split(QRegularExpression(QStringLiteral("[;\r\n]")))) {
        const QString line = raw.trimmed();
        if (line.isEmpty() || line.startsWith(QLatin1Char('#'))) {
            continue;
        }
        const int equals = line.indexOf(QLatin1Char('='));
        if (equals < 0) {
            out.errors << line + QStringLiteral(": no '='");
            continue;
        }
        QStringList keys = line.left(equals).split(QLatin1Char('+'));
        for (QString &key : keys) {
            key = key.trimmed();
        }
        QString action = line.mid(equals + 1).trimmed();
        QString stepText;
        const int at = action.indexOf(QLatin1Char('@'));
        if (at >= 0) {
            stepText = action.mid(at + 1).trimmed();
            action = action.left(at).trimmed();
        }
        const QString triggerText = keys.takeLast();
        const QString fingersText = keys.isEmpty() ? QString() : keys.takeLast();
        Bind bind;
        const bool pinch = triggerText.startsWith(QLatin1String("Pinch"));
        bool ok = pinch || triggerText.startsWith(QLatin1String("Swipe"));
        const QString name = pinch ? triggerText : triggerText.mid(5);
        static const QList<QPair<QString, Trigger>> names = {
            {QStringLiteral("Left"), Trigger::Left}, {QStringLiteral("Right"), Trigger::Right}, {QStringLiteral("Up"), Trigger::Up},
            {QStringLiteral("Down"), Trigger::Down}, {QStringLiteral("Horizontal"), Trigger::Horizontal}, {QStringLiteral("Vertical"), Trigger::Vertical},
            {QStringLiteral("PinchIn"), Trigger::PinchIn}, {QStringLiteral("PinchOut"), Trigger::PinchOut}, {QString(), Trigger::Any},
        };
        bool found = false;
        for (const auto &entry : names) {
            if (entry.first == name) {
                bind.trigger = entry.second;
                found = true;
            }
        }
        ok = ok && found;
        const int fingers = fingersText.toInt();
        ok = ok && fingers >= 3 && fingers <= 5;
        bind.fingers = fingers;
        for (const QString &key : std::as_const(keys)) {
            if (key == QLatin1String("Meta")) {
                bind.modifiers |= Qt::MetaModifier;
            } else if (key == QLatin1String("Ctrl")) {
                bind.modifiers |= Qt::ControlModifier;
            } else if (key == QLatin1String("Alt")) {
                bind.modifiers |= Qt::AltModifier;
            } else if (key == QLatin1String("Shift")) {
                bind.modifiers |= Qt::ShiftModifier;
            } else if (key == QLatin1String("MouseLeft")) {
                bind.modifiers |= buttonBit(Qt::LeftButton);
            } else if (key == QLatin1String("MouseRight")) {
                bind.modifiers |= buttonBit(Qt::RightButton);
            } else if (key == QLatin1String("MouseMiddle")) {
                bind.modifiers |= buttonBit(Qt::MiddleButton);
            } else if (key == QLatin1String("MouseBack")) {
                bind.modifiers |= buttonBit(Qt::BackButton);
            } else if (key == QLatin1String("MouseForward")) {
                bind.modifiers |= buttonBit(Qt::ForwardButton);
            } else {
                ok = false;
            }
        }
        const bool axis = bind.trigger == Trigger::Horizontal || bind.trigger == Trigger::Vertical;
        bind.immediate = !stepText.isEmpty();
        if (action == QLatin1String("overview-toggle")) {
            action = QStringLiteral("overview");
        }
        if (action == QLatin1String("view-scroll")) {
            bind.kind = Kind::ViewScroll;
        } else if (action == QLatin1String("desktop-switch")) {
            bind.kind = Kind::DesktopSwitch;
        } else if (action == QLatin1String("overview") && axis) {
            bind.kind = Kind::Overview;
        } else if (action == QLatin1String("window-drag")) {
            bind.kind = Kind::WindowDrag;
        }
        if (bind.kind == Kind::WindowDrag) {
            ok = ok && stepText.isEmpty() && bind.trigger == Trigger::Any;
        } else if (bind.trigger == Trigger::Any) {
            ok = false; // a swipe in any direction can only drag the window
        } else if (bind.kind != Kind::Discrete) {
            ok = ok && stepText.isEmpty()
                && bind.trigger == (bind.kind == Kind::ViewScroll ? Trigger::Horizontal : Trigger::Vertical);
        } else if (!stepText.isEmpty() && stepText != QLatin1String("once")) {
            bind.step = stepText.toInt();
            ok = ok && bind.step >= 1;
        }
        ok = ok && !action.isEmpty();
        bind.action = action;
        const QString id = QString::number(int(bind.modifiers)) + QLatin1Char('+') + QString::number(fingers) + QLatin1Char('+') + (name.isEmpty() ? QStringLiteral("Any") : name);
        if (!ok || seen.contains(id)) {
            out.errors << line;
            continue;
        }
        seen << id;
        out.binds << bind;
    }
    return out;
}

// the bind a swipe runs: a direction's own bind first, then the axis's, then a bind for any direction. At each step a bind
// whose modifiers are exactly the ones held at the start wins; after it, a gesture that follows the fingers and has no
// modifiers is taken whatever is held, as before the binds existed ("Meta+4+SwipeVertical=overview" beside
// "4+SwipeVertical=desktop-switch": Meta picks the overview, no modifier the desktop switch)
inline const Bind *find(const QList<Bind> &binds, int fingers, Qt::KeyboardModifiers modifiers, bool horizontal, bool positive)
{
    const Trigger direction = horizontal ? (positive ? Trigger::Right : Trigger::Left) : (positive ? Trigger::Down : Trigger::Up);
    const Trigger axis = horizontal ? Trigger::Horizontal : Trigger::Vertical;
    for (const Trigger wanted : {direction, axis, Trigger::Any}) {
        for (const Bind &bind : binds) {
            if (bind.fingers == fingers && bind.trigger == wanted && bind.modifiers == modifiers) {
                return &bind;
            }
        }
        for (const Bind &bind : binds) {
            if (bind.fingers == fingers && bind.trigger == wanted && bind.modifiers == Qt::KeyboardModifiers()
                && bind.kind != Kind::Discrete && bind.kind != Kind::WindowDrag) {
                return &bind;
            }
        }
    }
    return nullptr;
}

// the mouse buttons that any bind uses as a modifier
inline Qt::MouseButtons modifierButtons(const QList<Bind> &binds)
{
    Qt::MouseButtons out;
    for (const Bind &bind : binds) {
        out |= buttonsOf(bind.modifiers);
    }
    return out;
}

// a bind of this kind that a swipe with these modifiers can run (one without modifiers follows the fingers whatever is held)
inline bool hasKindFor(const QList<Bind> &binds, int fingers, Kind kind, Qt::KeyboardModifiers modifiers)
{
    for (const Bind &bind : binds) {
        if (bind.fingers == fingers && bind.kind == kind && (bind.modifiers == modifiers || bind.modifiers == Qt::KeyboardModifiers())) {
            return true;
        }
    }
    return false;
}

// finger counts that have a bind of this kind (continuous ones take no modifiers)
inline bool hasKind(const QList<Bind> &binds, int fingers, Kind kind)
{
    for (const Bind &bind : binds) {
        if (bind.fingers == fingers && bind.kind == kind) {
            return true;
        }
    }
    return false;
}

inline bool isPinch(Trigger trigger)
{
    return trigger == Trigger::PinchIn || trigger == Trigger::PinchOut;
}

inline bool hasDiscrete(const QList<Bind> &binds, int fingers, Qt::KeyboardModifiers modifiers)
{
    for (const Bind &bind : binds) {
        if (bind.fingers == fingers && bind.kind == Kind::Discrete && bind.modifiers == modifiers && !isPinch(bind.trigger)) {
            return true;
        }
    }
    return false;
}

inline bool hasPinch(const QList<Bind> &binds, int fingers, Qt::KeyboardModifiers modifiers)
{
    for (const Bind &bind : binds) {
        if (bind.fingers == fingers && bind.modifiers == modifiers && isPinch(bind.trigger)) {
            return true;
        }
    }
    return false;
}

inline const Bind *findPinch(const QList<Bind> &binds, int fingers, Qt::KeyboardModifiers modifiers, bool in)
{
    for (const Bind &bind : binds) {
        if (bind.fingers == fingers && bind.modifiers == modifiers && bind.trigger == (in ? Trigger::PinchIn : Trigger::PinchOut)) {
            return &bind;
        }
    }
    return nullptr;
}

// The progress of a pinch is its scale distance. In: (1 - scale) / 0.3, Out: (scale - 1) / 0.4, so that the default
// threshold of 100 units sits at a pinch to 0.7 times the size (out to 1.4 times); the threshold setting scales both.
inline double pinchProgress(bool in, double scale, double threshold)
{
    const double k = threshold / 100.0;
    return in ? (1.0 - scale) / (0.3 * k) : (scale - 1.0) / (0.4 * k);
}

// When a finger lifts early, libinput cancels the gesture and starts a new one with the fingers that are left. A gesture of
// ours that has ended (or was cancelled) leaves its time and finger count in application properties, shared by klass_swipe and
// klass_desktop_switch (whichever order their spies run in): a gesture with fewer fingers that begins within SwallowMs of
// that is the rest of the same touch, and is swallowed (consumed, nothing runs).
inline constexpr qint64 SwallowMs = 300;

inline qint64 steadyMs()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

inline void markGestureEnd(int fingers)
{
    QCoreApplication::instance()->setProperty("klassGestureEndMs", steadyMs());
    QCoreApplication::instance()->setProperty("klassGestureEndFingers", fingers);
}

inline bool swallowsGesture(int fingers)
{
    const QVariant at = QCoreApplication::instance()->property("klassGestureEndMs");
    if (!at.isValid()) {
        return false;
    }
    return fingers < QCoreApplication::instance()->property("klassGestureEndFingers").toInt() && steadyMs() - at.toLongLong() < SwallowMs;
}

} // namespace KlassGestures
