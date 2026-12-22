/*
    The visual editor for the setting gestureBinds (the touchpad gesture binds): one row per bind, drawn over the plain text box,
    which stays the single source of truth (KConfig saving, defaults and the "changed" state keep working on it). Every edit
    rewrites the text; a change of the text (reset, load) reloads the rows.
    Lines the parser does not accept stay as they are, in a row of their own; comments are kept too, out of sight.
    The grammar is the one of GestureBinds.h (keep both in step). The pieces shared with the other list editors are in
    ListEditorCommon.h.
    License: GPL-3.0-or-later.
*/
#pragma once

#include <QCheckBox>
#include <QPainterPath>
#include <QSpinBox>

#include "GestureBinds.h"
#include "ListEditorCommon.h"

namespace KlassGestureEditor
{

using KlassListEditor::ModsButton;
using KlassListEditor::Named;
using KlassListEditor::RowFrame;
using KlassListEditor::actionTable;
using KlassListEditor::modifierTable;

inline const QList<Named> &triggerTable()
{
    static const QList<Named> table = {
        {"Left", QT_TR_NOOP("Swipe left")}, {"Right", QT_TR_NOOP("Swipe right")}, {"Up", QT_TR_NOOP("Swipe up")}, {"Down", QT_TR_NOOP("Swipe down")},
        {"Horizontal", QT_TR_NOOP("Swipe left or right")}, {"Vertical", QT_TR_NOOP("Swipe up or down")}, {"Any", QT_TR_NOOP("Swipe any direction")},
        {"PinchIn", QT_TR_NOOP("Pinch in")}, {"PinchOut", QT_TR_NOOP("Pinch out")},
    };
    return table;
}

inline bool continuousAction(const QString &action)
{
    return action == QLatin1String("view-scroll") || action == QLatin1String("desktop-switch") || action == QLatin1String("window-drag");
}

// the triggers an action can have
inline QStringList allowedTriggers(const QString &action)
{
    if (action == QLatin1String("view-scroll")) {
        return {QStringLiteral("Horizontal")};
    }
    if (action == QLatin1String("desktop-switch")) {
        return {QStringLiteral("Vertical")};
    }
    if (action == QLatin1String("window-drag")) {
        return {QStringLiteral("Any")};
    }
    QStringList out = {QStringLiteral("Left"), QStringLiteral("Right"), QStringLiteral("Up"), QStringLiteral("Down")};
    if (action != QLatin1String("overview")) {
        out << QStringLiteral("Horizontal");
    }
    out << QStringLiteral("Vertical") << QStringLiteral("PinchIn") << QStringLiteral("PinchOut");
    return out;
}

// "overview" on "up or down" follows the fingers, the rest of the actions only run
inline bool following(const QString &action, const QString &trigger)
{
    return continuousAction(action) || (action == QLatin1String("overview") && trigger == QLatin1String("Vertical"));
}

inline QString triggerName(KlassGestures::Trigger trigger)
{
    using T = KlassGestures::Trigger;
    switch (trigger) {
    case T::Left: return QStringLiteral("Left");
    case T::Right: return QStringLiteral("Right");
    case T::Up: return QStringLiteral("Up");
    case T::Down: return QStringLiteral("Down");
    case T::Horizontal: return QStringLiteral("Horizontal");
    case T::Vertical: return QStringLiteral("Vertical");
    case T::PinchIn: return QStringLiteral("PinchIn");
    case T::PinchOut: return QStringLiteral("PinchOut");
    case T::Any: break;
    }
    return QStringLiteral("Any");
}

// the picture of a gesture: a touchpad, the fingers on it and the way they move
class Glyph : public QWidget
{
public:
    explicit Glyph(QWidget *parent = nullptr)
        : QWidget(parent)
    {
        setFixedSize(60, 42);
    }

    void set(int fingers, const QString &trigger)
    {
        m_fingers = fingers;
        m_trigger = trigger;
        update();
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const QColor ink = palette().color(isEnabled() ? QPalette::Active : QPalette::Disabled, QPalette::WindowText);
        QColor faint = ink;
        faint.setAlphaF(0.55);
        p.setPen(QPen(faint, 1.4));
        p.setBrush(Qt::NoBrush);
        p.drawRoundedRect(QRectF(1.5, 1.5, width() - 3, height() - 3), 7, 7);

        const double cx = width() / 2.0;
        const double cy = 16;
        QPen pen(ink, 1.7, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
        p.setPen(pen);
        const bool horizontal = m_trigger == QLatin1String("Left") || m_trigger == QLatin1String("Right") || m_trigger == QLatin1String("Horizontal");
        const bool vertical = m_trigger == QLatin1String("Up") || m_trigger == QLatin1String("Down") || m_trigger == QLatin1String("Vertical");
        const bool both = m_trigger == QLatin1String("Horizontal") || m_trigger == QLatin1String("Vertical");
        if (horizontal) {
            const bool right = m_trigger == QLatin1String("Right");
            const QPointF a(cx - 17, cy), b(cx + 17, cy);
            if (both) {
                arrow(p, a, b, true);
                arrow(p, b, a, true);
            } else {
                arrow(p, right ? a : b, right ? b : a, true);
            }
        } else if (vertical) {
            const bool down = m_trigger == QLatin1String("Down");
            const QPointF a(cx, cy - 10), b(cx, cy + 10);
            if (both) {
                arrow(p, a, b, true);
                arrow(p, b, a, true);
            } else {
                arrow(p, down ? a : b, down ? b : a, true);
            }
        } else if (m_trigger == QLatin1String("PinchIn") || m_trigger == QLatin1String("PinchOut")) {
            const bool in = m_trigger == QLatin1String("PinchIn");
            for (const int sign : {-1, 1}) {
                const QPointF outer(cx + sign * 13, cy + sign * 8), inner(cx + sign * 3, cy + sign * 2);
                arrow(p, in ? outer : inner, in ? inner : outer, true);
            }
        } else {
            for (const QPointF d : {QPointF(1, 0), QPointF(-1, 0), QPointF(0, 1), QPointF(0, -1)}) {
                arrow(p, QPointF(cx, cy) + d * 3, QPointF(cx, cy) + QPointF(d.x() * 15, d.y() * 10), true);
            }
        }
        // the fingers
        p.setPen(Qt::NoPen);
        p.setBrush(ink);
        const double step = 8;
        const double x0 = cx - step * (m_fingers - 1) / 2.0;
        for (int i = 0; i < m_fingers; ++i) {
            p.drawEllipse(QPointF(x0 + i * step, height() - 10), 2.8, 2.8);
        }
    }

private:
    static void arrow(QPainter &p, const QPointF &from, const QPointF &to, bool head)
    {
        p.drawLine(from, to);
        if (!head) {
            return;
        }
        const QLineF line(to, from);
        const double angle = line.angle();
        for (const double turn : {28.0, -28.0}) {
            QLineF side(to, to + QPointF(1, 0));
            side.setLength(4.5);
            side.setAngle(angle + turn);
            p.drawLine(to, side.p2());
        }
    }

    int m_fingers = 3;
    QString m_trigger;
};

// one line of the text: a bind, a line that does not parse, or a comment (not shown)
class Row : public RowFrame
{
public:
    int fingers = 4;
    QStringList mods;
    QString trigger = QStringLiteral("Left");
    QString action;
    QString repeat; // "", "once" or the step

    Glyph *glyph = nullptr;
    QComboBox *fingersBox = nullptr;
    QComboBox *triggerBox = nullptr;
    ModsButton *modsButton = nullptr;
    QComboBox *actionBox = nullptr;
    QComboBox *repeatBox = nullptr;
    QSpinBox *stepSpin = nullptr;

    explicit Row(QWidget *parent)
        : RowFrame(parent)
    {
    }

    QString id() const
    {
        QStringList sorted = mods;
        sorted.sort();
        return sorted.join(QLatin1Char('+')) + QLatin1Char('|') + QString::number(fingers) + QLatin1Char('|') + trigger;
    }

    QString line() const
    {
        if (kind != Bind || !touched) {
            return raw;
        }
        QStringList keys;
        for (const Named &m : modifierTable()) {
            if (mods.contains(QLatin1String(m.name))) {
                keys << QLatin1String(m.name);
            }
        }
        keys << QString::number(fingers);
        const bool pinch = trigger.startsWith(QLatin1String("Pinch"));
        keys << (pinch ? trigger : (trigger == QLatin1String("Any") ? QStringLiteral("Swipe") : QStringLiteral("Swipe") + trigger));
        QString out = keys.join(QLatin1Char('+')) + QLatin1Char('=') + action;
        if (!repeat.isEmpty() && !following(action, trigger)) {
            out += QLatin1Char('@') + repeat;
        }
        return out;
    }
};

class Editor : public KlassListEditor::ListEditorBase
{
public:
    explicit Editor(QPlainTextEdit *text, QWidget *parent = nullptr)
        : ListEditorBase(text, tr("Each row binds a touchpad gesture to an action."), tr("Add gesture"), true, parent)
    {
        reload();
    }

protected:
    QString defaultText() const override
    {
        return KlassGestures::defaultBinds();
    }

    bool lineValid(const QString &line) const override
    {
        const KlassGestures::Settings parsed = KlassGestures::parse(line);
        return parsed.errors.isEmpty() && parsed.binds.size() == 1;
    }

    // rows from the text
    void reload() override
    {
        clearFrames();
        const QStringList lines = sourceText().split(QRegularExpression(QStringLiteral("[;\r\n]")));
        for (const QString &raw : lines) {
            const QString line = raw.trimmed();
            if (!line.isEmpty()) {
                appendFrame(makeRow(line));
            }
        }
        finishLoad();
    }

    QString compose() const override
    {
        QStringList lines;
        for (const Row *row : rowsAs<Row>()) {
            lines << row->line();
        }
        return lines.join(QLatin1Char('\n'));
    }

    void addEntry() override
    {
        // a free combination, 4 fingers first
        QString trigger = QStringLiteral("Left");
        int fingers = 4;
        bool found = false;
        for (const int n : {4, 5, 3}) {
            for (const QString &t : {QStringLiteral("Left"), QStringLiteral("Right"), QStringLiteral("Up"), QStringLiteral("Down"), QStringLiteral("PinchIn"), QStringLiteral("PinchOut")}) {
                bool used = false;
                for (const Row *r : rowsAs<Row>()) {
                    used = used || (r->kind == Row::Bind && r->mods.isEmpty() && r->fingers == n && r->trigger == t);
                }
                if (!used && !found) {
                    fingers = n;
                    trigger = t;
                    found = true;
                }
            }
        }
        QString action;
        for (const Named &a : actionTable()) {
            if (!following(QLatin1String(a.name), trigger)) {
                action = QLatin1String(a.name);
                break;
            }
        }
        const QString pinch = trigger.startsWith(QLatin1String("Pinch")) ? trigger : QStringLiteral("Swipe") + trigger;
        Row *row = makeRow(QString::number(fingers) + QLatin1Char('+') + pinch + QLatin1Char('=') + action);
        row->touched = true;
        appendFrame(row);
        write();
    }

    void beforeEditAsText() override { syncLines(); }

    // a bind that repeats an earlier one is ignored by Klass; a row whose line does not parse back is shown, never dropped quietly
    void refreshWarnings() override
    {
        QSet<QString> seen;
        for (Row *row : rowsAs<Row>()) {
            if (row->kind != Row::Bind) {
                continue;
            }
            const bool dup = seen.contains(row->id());
            seen.insert(row->id());
            const bool bad = !lineValid(row->line());
            markDuplicate(row, dup || bad,
                          bad ? tr("This row could not be written as a valid line (%1), so Klass ignores it.").arg(row->line())
                              : tr("Same fingers, gesture and modifiers as a bind above: only the first one works."));
        }
    }

private:
    Row *makeRow(const QString &line)
    {
        auto *row = new Row(rowParent());
        row->raw = line;
        if (line.startsWith(QLatin1Char('#'))) {
            row->kind = Row::Comment;
            return row;
        }
        const KlassGestures::Settings parsed = KlassGestures::parse(line);
        auto *layout = new QHBoxLayout(row);
        layout->setContentsMargins(4, 2, 4, 2);
        if (!parsed.errors.isEmpty() || parsed.binds.size() != 1) {
            buildWarningRow(row, layout, tr("This line is not a valid gesture bind, so it does nothing. Edit it here or remove it; it is kept as it is."), QSize(60, 42));
            return row;
        }
        const KlassGestures::Bind &bind = parsed.binds.first();
        row->fingers = bind.fingers;
        row->trigger = triggerName(bind.trigger);
        row->action = bind.action;
        for (const Named &m : modifierTable()) {
            if (hasModifier(bind.modifiers, QLatin1String(m.name))) {
                row->mods << QLatin1String(m.name);
            }
        }
        row->repeat = bind.immediate ? (bind.step > 0 ? QString::number(bind.step) : QStringLiteral("once")) : QString();
        buildControls(row, layout);
        row->loading = true;
        populate(row);
        row->loading = false;
        return row;
    }

    static bool hasModifier(Qt::KeyboardModifiers modifiers, const QLatin1String &name)
    {
        using namespace KlassGestures;
        if (name == QLatin1String("Meta")) return modifiers & Qt::MetaModifier;
        if (name == QLatin1String("Ctrl")) return modifiers & Qt::ControlModifier;
        if (name == QLatin1String("Alt")) return modifiers & Qt::AltModifier;
        if (name == QLatin1String("Shift")) return modifiers & Qt::ShiftModifier;
        const Qt::MouseButtons buttons = buttonsOf(modifiers);
        if (name == QLatin1String("MouseLeft")) return buttons & Qt::LeftButton;
        if (name == QLatin1String("MouseRight")) return buttons & Qt::RightButton;
        if (name == QLatin1String("MouseMiddle")) return buttons & Qt::MiddleButton;
        if (name == QLatin1String("MouseBack")) return buttons & Qt::BackButton;
        return buttons & Qt::ForwardButton;
    }
    void buildControls(Row *row, QHBoxLayout *layout)
    {
        row->glyph = new Glyph;
        row->fingersBox = new QComboBox;
        for (int n = 3; n <= 5; ++n) {
            row->fingersBox->addItem(tr("%1 fingers").arg(n), n);
        }
        row->triggerBox = new QComboBox;
        row->modsButton = new ModsButton(tr("Keys or mouse buttons that must be held while you swipe"));
        row->modsButton->onChanged = [this, row] {
            if (row->loading) {
                return;
            }
            row->mods = row->modsButton->mods();
            edited(row);
        };
        row->actionBox = KlassListEditor::makeActionCombo(true);
        row->repeatBox = new QComboBox;
        row->stepSpin = new QSpinBox;
        row->stepSpin->setRange(1, 9999);
        row->stepSpin->setValue(100);
        row->stepSpin->setToolTip(tr("The action runs again for every this many units of travel"));
        row->stepSpin->setMaximumWidth(72);
        row->removeButton = makeRemoveButton(row, tr("Remove this gesture"));

        layout->addWidget(row->glyph);
        layout->addWidget(row->fingersBox);
        layout->addWidget(row->triggerBox);
        layout->addWidget(row->modsButton);
        layout->addWidget(row->actionBox, 1);
        // the repeat combo and, when "Every..." is chosen, the step share one cell (the combo shrinks to make room)
        auto *cell = new QWidget;
        auto *cellLayout = new QHBoxLayout(cell);
        cellLayout->setContentsMargins(0, 0, 0, 0);
        cellLayout->setSpacing(4);
        cellLayout->addWidget(row->repeatBox, 1);
        cellLayout->addWidget(row->stepSpin);
        layout->addWidget(cell);
        layout->addWidget(row->removeButton);

        connect(row->fingersBox, &QComboBox::currentIndexChanged, row, [this, row] {
            if (!row->loading) {
                row->fingers = row->fingersBox->currentData().toInt();
                edited(row);
            }
        });
        connect(row->triggerBox, &QComboBox::currentIndexChanged, row, [this, row] {
            if (!row->loading) {
                row->trigger = row->triggerBox->currentData().toString();
                edited(row);
            }
        });
        connect(row->repeatBox, &QComboBox::currentIndexChanged, row, [this, row] {
            if (!row->loading) {
                const QString mode = row->repeatBox->currentData().toString();
                row->repeat = mode == QLatin1String("step") ? QString::number(row->stepSpin->value()) : mode;
                edited(row);
            }
        });
        connect(row->stepSpin, &QSpinBox::valueChanged, row, [this, row](int value) {
            if (!row->loading) {
                row->repeat = QString::number(value);
                edited(row);
            }
        });
        auto commitAction = [this, row] {
            if (row->loading) {
                return;
            }
            const QString typed = row->actionBox->currentText().trimmed();
            int index = row->actionBox->findText(typed, Qt::MatchFixedString);
            if (index < 0) {
                index = row->actionBox->findData(typed);
            }
            if (index >= 0) {
                const QString name = row->actionBox->itemData(index).toString();
                if (name != row->action) {
                    row->action = name;
                    // a new action may not fit the old trigger or repeat
                    const QStringList allowed = allowedTriggers(name);
                    if (!allowed.contains(row->trigger)) {
                        row->trigger = allowed.first();
                    }
                    if (following(name, row->trigger)) {
                        row->repeat.clear();
                    }
                    edited(row);
                } else {
                    row->loading = true;
                    row->actionBox->setCurrentIndex(index);
                    row->loading = false;
                }
            } else {
                row->loading = true; // not an action: back to the old one
                setAction(row);
                row->loading = false;
            }
        };
        connect(row->actionBox, &QComboBox::activated, row, commitAction);
    }
    static void setAction(Row *row)
    {
        KlassListEditor::setActionCombo(row->actionBox, row->action);
    }

    // the controls show the fields; what an action allows limits the other controls
    void populate(Row *row)
    {
        const bool was = row->loading;
        row->loading = true;
        row->fingersBox->setCurrentIndex(qMax(0, row->fingersBox->findData(row->fingers)));
        row->triggerBox->clear();
        for (const QString &name : allowedTriggers(row->action)) {
            for (const Named &t : triggerTable()) {
                if (name == QLatin1String(t.name)) {
                    row->triggerBox->addItem(tr(t.label), name);
                }
            }
        }
        row->triggerBox->setCurrentIndex(qMax(0, row->triggerBox->findData(row->trigger)));
        row->triggerBox->setEnabled(row->triggerBox->count() > 1);
        setAction(row);
        row->repeatBox->clear();
        const bool follows = following(row->action, row->trigger);
        if (follows) {
            row->repeatBox->addItem(tr("Follows fingers"), QString());
            row->repeatBox->setEnabled(false);
        } else {
            row->repeatBox->addItem(tr("On release"), QString());
            row->repeatBox->addItem(tr("At threshold"), QStringLiteral("once"));
            row->repeatBox->addItem(tr("Every..."), QStringLiteral("step"));
            row->repeatBox->setEnabled(true);
            const bool step = !row->repeat.isEmpty() && row->repeat != QLatin1String("once");
            row->repeatBox->setCurrentIndex(step ? 2 : (row->repeat == QLatin1String("once") ? 1 : 0));
            if (step) {
                row->stepSpin->setValue(row->repeat.toInt());
            }
        }
        row->repeatBox->setToolTip(follows ? tr("The action follows your fingers; letting go early cancels it")
                                           : tr("On release: the action runs when you let go past the threshold. At the threshold: it runs as soon "
                                                "as the travel passes it. Every: it runs again for every this many units of travel."));
        row->stepSpin->setVisible(!follows && row->repeatBox->currentIndex() == 2);
        row->repeatBox->setMaximumWidth(row->stepSpin->isVisibleTo(row) || (!follows && row->repeatBox->currentIndex() == 2) ? 88 : QWIDGETSIZE_MAX);
        row->modsButton->setMods(row->mods);
        row->glyph->set(row->fingers, row->trigger);
        row->loading = was;
    }

    void edited(Row *row)
    {
        row->touched = true;
        populate(row);
        write();
    }

    void remove(Row *row)
    {
        removeFrame(row);
    }
};

} // namespace KlassGestureEditor
