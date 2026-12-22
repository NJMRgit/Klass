/*
    The visual editor for the setting pointerBinds (the mouse wheel and button binds): one row per bind, drawn over the plain text
    box, which stays the single source of truth. Every edit rewrites the text (one bind per line); a change of the text
    (reset, load) reloads the rows. Lines the parser does not accept stay as they are, in a row of their own.
    The grammar is the one of Effect::registerPointerBinds in DecorationsEffect.cpp:
    "<modifiers>+<trigger>=<action>[@<cooldown ms>]", separated by new lines or ;
    License: GPL-3.0-or-later.
*/
#pragma once

#include <QSpinBox>

#include "ListEditorCommon.h"

namespace KlassPointerEditor
{

using KlassListEditor::ModsButton;
using KlassListEditor::Named;
using KlassListEditor::RowFrame;
using KlassListEditor::modifierTable;

inline QString tr(const char *s)
{
    return QCoreApplication::translate("KlassPointerEditor", s);
}

inline const QList<Named> &triggerTable()
{
    static const QList<Named> table = {
        {"WheelScrollUp", QT_TR_NOOP("Wheel up")},   {"WheelScrollDown", QT_TR_NOOP("Wheel down")},     {"WheelScrollLeft", QT_TR_NOOP("Wheel left")},
        {"WheelScrollRight", QT_TR_NOOP("Wheel right")}, {"MouseLeft", QT_TR_NOOP("Left button")},      {"MouseRight", QT_TR_NOOP("Right button")},
        {"MouseMiddle", QT_TR_NOOP("Middle button")},    {"MouseBack", QT_TR_NOOP("Back button")},      {"MouseForward", QT_TR_NOOP("Forward button")},
    };
    return table;
}

inline bool isWheel(const QString &trigger)
{
    return trigger.startsWith(QLatin1String("WheelScroll"));
}

inline bool knownTrigger(const QString &trigger)
{
    for (const Named &t : triggerTable()) {
        if (trigger == QLatin1String(t.name)) {
            return true;
        }
    }
    return false;
}

inline bool isKey(const QString &name)
{
    return name == QLatin1String("Meta") || name == QLatin1String("Ctrl") || name == QLatin1String("Alt") || name == QLatin1String("Shift");
}

// a held mouse button works with a wheel trigger only, and not the left one
inline QStringList allowedMods(const QString &trigger)
{
    QStringList out = {QStringLiteral("Meta"), QStringLiteral("Ctrl"), QStringLiteral("Alt"), QStringLiteral("Shift")};
    if (isWheel(trigger)) {
        out << QStringLiteral("MouseRight") << QStringLiteral("MouseMiddle") << QStringLiteral("MouseBack") << QStringLiteral("MouseForward");
    }
    return out;
}

inline QString defaultBinds()
{
    return QStringLiteral(
        "Meta+WheelScrollDown=desktop-next@150\n"
        "Meta+WheelScrollUp=desktop-previous@150\n"
        "Meta+Ctrl+WheelScrollDown=column-move-to-next-desktop@150\n"
        "Meta+Ctrl+WheelScrollUp=column-move-to-previous-desktop@150\n"
        "Meta+WheelScrollRight=focus-right\n"
        "Meta+WheelScrollLeft=focus-left\n"
        "Meta+Ctrl+WheelScrollRight=column-move-right\n"
        "Meta+Ctrl+WheelScrollLeft=column-move-left\n"
        "Meta+Shift+WheelScrollDown=focus-right\n"
        "Meta+Shift+WheelScrollUp=focus-left\n"
        "Meta+Ctrl+Shift+WheelScrollDown=column-move-right\n"
        "Meta+Ctrl+Shift+WheelScrollUp=column-move-left");
}

struct Parsed
{
    bool ok = false;
    QStringList mods; // in the order of modifierTable()
    QString trigger;
    QString action;
    int cooldown = 0;
};

// the same rules as the effect: a valid entry has known modifiers, a known trigger, an action; a held mouse button needs a wheel trigger
inline Parsed parseLine(const QString &line)
{
    Parsed out;
    const int equals = line.indexOf(QLatin1Char('='));
    if (equals < 0) {
        return out;
    }
    QStringList keys = line.left(equals).trimmed().split(QLatin1Char('+'));
    QString action = line.mid(equals + 1).trimmed();
    if (action.contains(QLatin1Char('@'))) {
        bool ok = false;
        out.cooldown = action.section(QLatin1Char('@'), 1).trimmed().toInt(&ok);
        if (!ok || out.cooldown < 0) {
            return out;
        }
        action = action.section(QLatin1Char('@'), 0, 0).trimmed();
    }
    out.trigger = keys.takeLast().trimmed();
    out.action = action;
    if (action.isEmpty() || !knownTrigger(out.trigger)) {
        return out;
    }
    QStringList found;
    int buttons = 0;
    for (QString key : keys) {
        key = key.trimmed();
        bool known = false;
        for (const Named &m : modifierTable()) {
            known = known || key == QLatin1String(m.name);
        }
        if (!known || found.contains(key)) {
            return out;
        }
        buttons += !isKey(key);
        found << key;
    }
    if (buttons > 1 || (buttons == 1 && (!isWheel(out.trigger) || found.contains(QLatin1String("MouseLeft"))))) {
        return out;
    }
    for (const Named &m : modifierTable()) {
        if (found.contains(QLatin1String(m.name))) {
            out.mods << QLatin1String(m.name);
        }
    }
    out.ok = true;
    return out;
}

// a mouse seen from above: the wheel's arrow, or the button that is pressed; held buttons are shaded
class Glyph : public QWidget
{
public:
    explicit Glyph(QWidget *parent = nullptr)
        : QWidget(parent)
    {
        setFixedSize(60, 42);
    }

    void set(const QString &trigger, const QStringList &held)
    {
        m_trigger = trigger;
        m_held = held;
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
        QColor shade = ink;
        shade.setAlphaF(0.25);
        QColor strong = palette().color(QPalette::Highlight);

        const QRectF body(width() / 2.0 - 11, 2.5, 22, height() - 5);
        const double split = body.top() + 15; // the buttons above, the palm below
        auto fillLeft = [&](const QColor &c) {
            QPainterPath path;
            path.addRoundedRect(body, 9, 9);
            QPainterPath half;
            half.addRect(QRectF(body.left(), body.top(), body.width() / 2 - 2, split - body.top()));
            p.fillPath(path.intersected(half), c);
        };
        auto fillRight = [&](const QColor &c) {
            QPainterPath path;
            path.addRoundedRect(body, 9, 9);
            QPainterPath half;
            half.addRect(QRectF(body.center().x() + 2, body.top(), body.width() / 2 - 2, split - body.top()));
            p.fillPath(path.intersected(half), c);
        };
        auto fillMiddle = [&](const QColor &c) {
            p.setPen(Qt::NoPen);
            p.setBrush(c);
            p.drawRoundedRect(QRectF(body.center().x() - 2, body.top() + 3, 4, 10), 2, 2);
        };
        auto fillSide = [&](bool back, const QColor &c) {
            p.setPen(Qt::NoPen);
            p.setBrush(c);
            p.drawRoundedRect(QRectF(body.left() - 3, body.top() + (back ? 19 : 12), 3.5, 6), 1.5, 1.5);
        };

        // held buttons first (shaded), then the one the trigger presses
        for (const QString &h : m_held) {
            paintButton(h, shade, fillLeft, fillRight, fillMiddle, fillSide);
        }
        if (!isWheel(m_trigger)) {
            paintButton(m_trigger, strong, fillLeft, fillRight, fillMiddle, fillSide);
        }
        p.setPen(QPen(faint, 1.4));
        p.setBrush(Qt::NoBrush);
        p.drawRoundedRect(body, 9, 9);
        p.drawLine(QPointF(body.left(), split), QPointF(body.right(), split));
        p.drawLine(QPointF(body.center().x(), body.top()), QPointF(body.center().x(), split));
        // the wheel
        p.setPen(QPen(ink, 1.4));
        p.setBrush(isWheel(m_trigger) ? strong : Qt::NoBrush);
        p.drawRoundedRect(QRectF(body.center().x() - 2, body.top() + 3, 4, 10), 2, 2);

        if (isWheel(m_trigger)) {
            p.setPen(QPen(ink, 1.7, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            const QPointF c(body.center().x(), body.top() + 8);
            using KlassListEditor::drawArrow;
            if (m_trigger == QLatin1String("WheelScrollUp")) {
                drawArrow(p, QPointF(body.right() + 9, c.y() + 8), QPointF(body.right() + 9, c.y() - 8));
            } else if (m_trigger == QLatin1String("WheelScrollDown")) {
                drawArrow(p, QPointF(body.right() + 9, c.y() - 8), QPointF(body.right() + 9, c.y() + 8));
            } else if (m_trigger == QLatin1String("WheelScrollLeft")) {
                drawArrow(p, QPointF(body.right() + 17, c.y()), QPointF(body.right() + 2, c.y()));
            } else {
                drawArrow(p, QPointF(body.right() + 2, c.y()), QPointF(body.right() + 17, c.y()));
            }
        }
    }

private:
    template<class A, class B, class C, class D>
    static void paintButton(const QString &name, const QColor &c, A &&left, B &&right, C &&middle, D &&side)
    {
        if (name == QLatin1String("MouseLeft")) {
            left(c);
        } else if (name == QLatin1String("MouseRight")) {
            right(c);
        } else if (name == QLatin1String("MouseMiddle")) {
            middle(c);
        } else if (name == QLatin1String("MouseBack")) {
            side(true, c);
        } else if (name == QLatin1String("MouseForward")) {
            side(false, c);
        }
    }

    QString m_trigger;
    QStringList m_held;
};

class Row : public RowFrame
{
public:
    QStringList mods;
    QString trigger = QStringLiteral("WheelScrollDown");
    QString action;
    int cooldown = 0;

    Glyph *glyph = nullptr;
    ModsButton *modsButton = nullptr;
    QComboBox *triggerBox = nullptr;
    QComboBox *actionBox = nullptr;
    QSpinBox *cooldownSpin = nullptr;

    explicit Row(QWidget *parent)
        : RowFrame(parent)
    {
    }

    QString id() const
    {
        return mods.join(QLatin1Char('+')) + QLatin1Char('|') + trigger;
    }

    QString line() const
    {
        if (kind != Bind || !touched) {
            return raw;
        }
        QStringList keys = mods;
        keys << trigger;
        QString out = keys.join(QLatin1Char('+')) + QLatin1Char('=') + action;
        if (cooldown > 0) {
            out += QLatin1Char('@') + QString::number(cooldown);
        }
        return out;
    }
};

class Editor : public KlassListEditor::ListEditorBase
{
public:
    explicit Editor(QPlainTextEdit *text, QWidget *parent = nullptr)
        : ListEditorBase(text, tr("Each row binds the mouse wheel or a mouse button, with the keys held, to an action."),
                         tr("Add bind"), true, parent)
    {
        reload();
    }

protected:
    QString defaultText() const override
    {
        return defaultBinds();
    }

    bool lineValid(const QString &line) const override
    {
        return parseLine(line).ok;
    }

    void reload() override
    {
        clearFrames();
        for (const QString &raw : sourceText().split(QRegularExpression(QStringLiteral("[;\r\n]")))) {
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
        // the first free wheel direction with Meta held
        QString trigger = QStringLiteral("WheelScrollDown");
        for (const QString &t : {QStringLiteral("WheelScrollDown"), QStringLiteral("WheelScrollUp"), QStringLiteral("WheelScrollRight"), QStringLiteral("WheelScrollLeft")}) {
            bool used = false;
            for (const Row *r : rowsAs<Row>()) {
                used = used || (r->kind == Row::Bind && r->mods == QStringList{QStringLiteral("Meta")} && r->trigger == t);
            }
            if (!used) {
                trigger = t;
                break;
            }
        }
        Row *row = makeRow(QStringLiteral("Meta+") + trigger + QStringLiteral("=focus-right"));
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
                              : tr("Same modifiers and trigger as a bind above: both would run."));
        }
    }

private:
    Row *makeRow(const QString &line)
    {
        auto *row = new Row(rowParent());
        row->raw = line;
        auto *layout = new QHBoxLayout(row);
        layout->setContentsMargins(4, 2, 4, 2);
        const Parsed parsed = parseLine(line);
        if (!parsed.ok) {
            buildWarningRow(row, layout, tr("This line is not a valid mouse bind, so it does nothing. Edit it here or remove it; it is kept as it is."), QSize(60, 42));
            return row;
        }
        row->mods = parsed.mods;
        row->trigger = parsed.trigger;
        row->action = parsed.action;
        row->cooldown = parsed.cooldown;

        row->glyph = new Glyph;
        row->modsButton = new ModsButton(tr("Keys or mouse buttons that must be held (a held mouse button works with the wheel)"));
        row->triggerBox = new QComboBox;
        for (const Named &t : triggerTable()) {
            row->triggerBox->addItem(tr(t.label), QLatin1String(t.name));
        }
        row->actionBox = KlassListEditor::makeActionCombo(false);
        row->cooldownSpin = new QSpinBox;
        row->cooldownSpin->setRange(0, 10000);
        row->cooldownSpin->setSingleStep(50);
        row->cooldownSpin->setSuffix(tr(" ms"));
        row->cooldownSpin->setSpecialValueText(tr("No cooldown"));
        row->cooldownSpin->setToolTip(tr("The bind runs at most once in this time (a wheel notch gives many events)"));
        row->removeButton = makeRemoveButton(row, tr("Remove this bind"));
        layout->addWidget(row->glyph);
        layout->addWidget(row->modsButton);
        layout->addWidget(row->triggerBox);
        layout->addWidget(row->actionBox, 1);
        layout->addWidget(row->cooldownSpin);
        layout->addWidget(row->removeButton);

        row->modsButton->onChanged = [this, row] {
            if (!row->loading) {
                row->mods = row->modsButton->mods();
                edited(row);
            }
        };
        connect(row->triggerBox, &QComboBox::currentIndexChanged, row, [this, row] {
            if (row->loading) {
                return;
            }
            row->trigger = row->triggerBox->currentData().toString();
            if (!isWheel(row->trigger)) { // held mouse buttons need the wheel
                QStringList keep;
                for (const QString &m : std::as_const(row->mods)) {
                    if (isKey(m)) {
                        keep << m;
                    }
                }
                row->mods = keep;
            }
            edited(row);
        });
        connect(row->cooldownSpin, &QSpinBox::valueChanged, row, [this, row](int value) {
            if (!row->loading) {
                row->cooldown = value;
                edited(row);
            }
        });
        auto commitAction = [this, row] {
            if (row->loading) {
                return;
            }
            const QString name = KlassListEditor::typedAction(row->actionBox);
            row->loading = true;
            if (!name.isEmpty() && name != row->action) {
                row->action = name;
                row->loading = false;
                edited(row);
                return;
            }
            KlassListEditor::setActionCombo(row->actionBox, row->action); // not an action: back to the old one
            row->loading = false;
        };
        connect(row->actionBox, &QComboBox::activated, row, commitAction);

        row->loading = true;
        populate(row);
        row->loading = false;
        return row;
    }

    void populate(Row *row)
    {
        const bool was = row->loading;
        row->loading = true;
        row->triggerBox->setCurrentIndex(qMax(0, row->triggerBox->findData(row->trigger)));
        row->modsButton->setMods(row->mods);
        row->modsButton->setAllowed(allowedMods(row->trigger));
        KlassListEditor::setActionCombo(row->actionBox, row->action);
        row->cooldownSpin->setValue(row->cooldown);
        row->glyph->set(row->trigger, row->mods.filter(QStringLiteral("Mouse")));
        row->loading = was;
    }

    void edited(Row *row)
    {
        row->touched = true;
        populate(row);
        write();
    }
};

} // namespace KlassPointerEditor
