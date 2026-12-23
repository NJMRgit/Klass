/*
    The visual editors of the simple window rules: floatClasses and tileClasses (one class or regular expression per line, both
    drawn by ClassListEditor) and columnWidthRules (lines "class=width" like "firefox=66.667%" or "org.kde.dolphin=800px", drawn
    by ColumnWidthEditor). The hidden kcfg_ text box stays the source of truth; every edit rewrites its text.
    The grammar is the one of getSimpleWindowRules in src/lib/rules/WindowRule.ts: lines are trimmed, blank ones are ignored,
    a width rule splits at the last "=".
    License: GPL-3.0-or-later.
*/
#pragma once

#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDoubleSpinBox>
#include <QJsonArray>
#include <QJsonDocument>
#include <QPointer>

#include "ListEditorCommon.h"

namespace KlassRuleEditors
{

using KlassListEditor::RowFrame;

inline QString tr(const char *s)
{
    return QCoreApplication::translate("KlassRuleEditors", s);
}

// One KWin window picker at a time (KWin keeps a single interactive selection).
inline QPointer<QDBusPendingCallWatcher> activeWindowPick;

class ClassRow : public RowFrame
{
public:
    QLineEdit *edit = nullptr;

    explicit ClassRow(QWidget *parent)
        : RowFrame(parent)
    {
    }
};

class ClassListEditor : public KlassListEditor::ListEditorBase
{
public:
    explicit ClassListEditor(QPlainTextEdit *text, const QString &note, QWidget *parent = nullptr)
        : ListEditorBase(text, note, tr("Add class"), false, parent)
    {
        reload();
    }

protected:
    void reload() override
    {
        clearFrames();
        for (const QString &raw : sourceText().split(QLatin1Char('\n'))) {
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
        for (const ClassRow *row : rowsAs<ClassRow>()) {
            const QString line = row->edit->text().trimmed();
            if (!line.isEmpty()) {
                lines << line;
            }
        }
        return lines.join(QLatin1Char('\n'));
    }

    void addEntry() override
    {
        ClassRow *row = makeRow(QString());
        appendFrame(row);
        row->edit->setFocus(Qt::OtherFocusReason);
    }

    // the same class twice does nothing more
    void refreshWarnings() override
    {
        const QString tip = tr("This class is listed above already.");
        QSet<QString> seen;
        for (ClassRow *row : rowsAs<ClassRow>()) {
            const QString line = row->edit->text().trimmed();
            bool dup = false;
            if (!line.isEmpty()) {
                dup = seen.contains(line);
                seen.insert(line);
            }
            markDuplicate(row, dup, tip);
        }
    }

private:
    ClassRow *makeRow(const QString &line)
    {
        auto *row = new ClassRow(rowParent());
        row->raw = line;
        auto *layout = new QHBoxLayout(row);
        layout->setContentsMargins(4, 2, 4, 2);
        row->edit = new QLineEdit(line);
        row->edit->setMinimumWidth(90);
        row->edit->setPlaceholderText(tr("Window class or regular expression"));
        row->edit->setClearButtonEnabled(false);
        auto *pick = new QToolButton(row);
        QIcon pickIcon = QIcon::fromTheme(QStringLiteral("window"));
        if (pickIcon.isNull()) {
            pickIcon = QIcon::fromTheme(QStringLiteral("pointer"));
        }
        pick->setIcon(pickIcon);
        pick->setAutoRaise(true);
        const QString pickTip = tr("Pick a window to fill in its class");
        pick->setToolTip(pickTip);
        pick->setAccessibleName(pickTip);
        row->removeButton = makeRemoveButton(row, tr("Remove this class"));
        layout->addWidget(row->edit, 1);
        layout->addWidget(pick);
        layout->addWidget(row->removeButton);
        connect(row->edit, &QLineEdit::textEdited, row, [this] { write(); });
        connect(pick, &QToolButton::clicked, this, [this, row, pick] {
            if (activeWindowPick) {
                return;
            }
            pick->setEnabled(false);
            const QDBusMessage call = QDBusMessage::createMethodCall(QStringLiteral("org.kde.KWin"), QStringLiteral("/KWin"),
                                                                     QStringLiteral("org.kde.KWin"), QStringLiteral("queryWindowInfo"));
            auto *watcher = new QDBusPendingCallWatcher(QDBusConnection::sessionBus().asyncCall(call), this);
            activeWindowPick = watcher;
            QPointer<QToolButton> button(pick);
            QPointer<ClassRow> target(row);
            connect(watcher, &QDBusPendingCallWatcher::finished, this, [this, target, button](QDBusPendingCallWatcher *w) {
                w->deleteLater();
                if (activeWindowPick == w) {
                    activeWindowPick.clear();
                }
                if (button) {
                    button->setEnabled(true);
                }
                if (!target) {
                    return;
                }
                const QDBusPendingReply<QVariantMap> reply = *w;
                if (!reply.isValid()) {
                    return;
                }
                const QVariantMap info = reply.value();
                QString cls = info.value(QStringLiteral("resourceClass")).toString().trimmed();
                if (cls.isEmpty()) {
                    cls = info.value(QStringLiteral("resourceName")).toString().trimmed();
                }
                if (cls.isEmpty()) {
                    return;
                }
                target->edit->setText(cls);
                write();
                target->edit->setFocus(Qt::OtherFocusReason);
            });
        });
        return row;
    }
};

class WidthRow : public RowFrame
{
public:
    QLineEdit *classEdit = nullptr;
    QDoubleSpinBox *amount = nullptr;
    QComboBox *unit = nullptr;
    QString value; // the width as text: "66.667%", "800px"

    explicit WidthRow(QWidget *parent)
        : RowFrame(parent)
    {
    }

    QString line() const
    {
        if (kind != Bind || !touched) {
            return raw;
        }
        const QString name = classEdit->text().trimmed();
        return name.isEmpty() ? QString() : name + QLatin1Char('=') + value;
    }
};

// a width the editor can show: a number with % or px
struct Width
{
    bool ok = false;
    double amount = 0;
    bool percent = true;
};

inline Width parseWidth(const QString &text)
{
    Width out;
    const QString t = text.trimmed();
    for (const char *suffix : {"%", "px"}) {
        if (t.endsWith(QLatin1String(suffix))) {
            bool ok = false;
            const double v = t.left(t.size() - int(qstrlen(suffix))).trimmed().toDouble(&ok);
            if (ok && v > 0) {
                out.ok = true;
                out.amount = v;
                out.percent = QLatin1String(suffix) == QLatin1String("%");
            }
            return out;
        }
    }
    return out;
}

class ColumnWidthEditor : public KlassListEditor::ListEditorBase
{
public:
    explicit ColumnWidthEditor(QPlainTextEdit *text, QWidget *parent = nullptr)
        : ListEditorBase(text, tr("Each row sets the width of the columns of one window class."), tr("Add rule"), false, parent)
    {
        reload();
    }

protected:
    bool lineValid(const QString &line) const override
    {
        QString name, width;
        return split(line, name, width) && parseWidth(width).ok;
    }

    void reload() override
    {
        clearFrames();
        for (const QString &raw : sourceText().split(QLatin1Char('\n'))) {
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
        for (const WidthRow *row : rowsAs<WidthRow>()) {
            const QString line = row->line();
            if (!line.isEmpty()) {
                lines << line;
            }
        }
        return lines.join(QLatin1Char('\n'));
    }

    void addEntry() override
    {
        WidthRow *row = makeRow(QStringLiteral("=50%"), true);
        row->touched = true;
        appendFrame(row);
        row->classEdit->setFocus(Qt::OtherFocusReason);
    }

    // the first rule of a class wins
    void refreshWarnings() override
    {
        const QString tip = tr("This class has a rule above already.");
        QSet<QString> seen;
        for (WidthRow *row : rowsAs<WidthRow>()) {
            if (row->kind != WidthRow::Bind) {
                continue;
            }
            const QString name = row->classEdit->text().trimmed();
            bool dup = false;
            if (!name.isEmpty()) {
                dup = seen.contains(name);
                seen.insert(name);
            }
            markDuplicate(row, dup, tip);
        }
    }

private:
    static bool split(const QString &line, QString &name, QString &width)
    {
        const int separator = line.lastIndexOf(QLatin1Char('='));
        if (separator < 0 || separator == line.size() - 1) {
            return false;
        }
        name = line.left(separator).trimmed();
        width = line.mid(separator + 1).trimmed();
        return !name.isEmpty();
    }

    // `fresh`: a new, still empty class (the line is not valid until a class is typed)
    WidthRow *makeRow(const QString &line, bool fresh = false)
    {
        auto *row = new WidthRow(rowParent());
        row->raw = line;
        auto *layout = new QHBoxLayout(row);
        layout->setContentsMargins(4, 2, 4, 2);
        QString name, width;
        const bool parsed = fresh ? split(QStringLiteral("x") + line, name, width) : split(line, name, width);
        if (fresh) {
            name.clear();
        }
        const Width w = parseWidth(width);
        if (!parsed || !w.ok) {
            buildWarningRow(row, layout, tr("This line is not a rule of the form class=width with a width in % or px, so it does nothing. Edit it here or remove it; it is kept as it is."));
            return row;
        }
        row->classEdit = new QLineEdit(name);
        row->classEdit->setMinimumWidth(120);
        row->classEdit->setPlaceholderText(tr("Window class or regular expression"));
        row->amount = new QDoubleSpinBox;
        row->amount->setRange(1, 100000);
        row->unit = new QComboBox;
        row->unit->addItem(QStringLiteral("%"), true);
        row->unit->addItem(QStringLiteral("px"), false);
        row->removeButton = makeRemoveButton(row, tr("Remove this rule"));
        auto *arrow = new QLabel(QStringLiteral("="));
        layout->addWidget(row->classEdit, 1);
        layout->addWidget(arrow);
        layout->addWidget(row->amount);
        layout->addWidget(row->unit);
        layout->addWidget(row->removeButton);

        row->loading = true;
        row->unit->setCurrentIndex(w.percent ? 0 : 1);
        setRange(row);
        row->amount->setValue(w.amount);
        row->value = valueOf(row);
        row->loading = false;

        connect(row->classEdit, &QLineEdit::textEdited, row, [this, row] { edited(row); });
        connect(row->amount, &QDoubleSpinBox::valueChanged, row, [this, row] {
            if (!row->loading) {
                edited(row);
            }
        });
        connect(row->unit, &QComboBox::currentIndexChanged, row, [this, row] {
            if (row->loading) {
                return;
            }
            row->loading = true;
            const bool percent = row->unit->currentData().toBool();
            row->amount->setValue(percent ? 50 : 800); // a number of the other unit makes no sense
            setRange(row);
            row->loading = false;
            edited(row);
        });
        return row;
    }

    static void setRange(WidthRow *row)
    {
        const bool percent = row->unit->currentData().toBool();
        row->amount->setDecimals(percent ? 3 : 0);
        row->amount->setRange(percent ? 1 : 50, percent ? 1000 : 100000);
        row->amount->setSuffix(QString());
    }

    static QString valueOf(const WidthRow *row)
    {
        return QString::number(row->amount->value(), 'g', 8) + (row->unit->currentData().toBool() ? QStringLiteral("%") : QStringLiteral("px"));
    }

    void edited(WidthRow *row)
    {
        row->value = valueOf(row);
        row->touched = true;
        write();
    }
};

// the names of namedDesktops and desktopBindNames: a JSON array of strings like ["web", "chat"], in this order (Klass's
// DynamicDesktops.parseNames also takes a bare comma-separated list, and drops blanks and repeats)
class NameRow : public RowFrame
{
public:
    QLineEdit *edit = nullptr;
    QToolButton *up = nullptr;
    QToolButton *down = nullptr;

    explicit NameRow(QWidget *parent)
        : RowFrame(parent)
    {
    }
};

class NameListEditor : public KlassListEditor::ListEditorBase
{
public:
    explicit NameListEditor(QWidget *text, const QString &note, bool ordered, QWidget *parent = nullptr)
        : ListEditorBase(text, note, tr("Add name"), false, parent)
        , m_ordered(ordered)
    {
        reload();
    }

protected:
    static QStringList parseNames(const QString &text)
    {
        const QString t = text.trimmed();
        QStringList out;
        if (t.isEmpty()) {
            return out;
        }
        QJsonParseError error;
        const QJsonDocument doc = QJsonDocument::fromJson(t.toUtf8(), &error);
        if (error.error == QJsonParseError::NoError && doc.isArray()) {
            for (const QJsonValue &v : doc.array()) {
                if (v.isString() && !v.toString().trimmed().isEmpty()) {
                    out << v.toString();
                }
            }
        } else if (error.error == QJsonParseError::NoError) {
            return out; // a lone string or number: not worth a row
        } else {
            for (const QString &part : t.split(QLatin1Char(','))) {
                if (!part.trimmed().isEmpty()) {
                    out << part.trimmed();
                }
            }
        }
        return out;
    }

    void reload() override
    {
        clearFrames();
        for (const QString &name : parseNames(sourceText())) {
            appendFrame(makeRow(name));
        }
        finishLoad();
    }

    QString compose() const override
    {
        QStringList quoted;
        for (const NameRow *row : rowsAs<NameRow>()) {
            const QString name = row->edit->text().trimmed();
            if (!name.isEmpty()) {
                quoted << QString::fromUtf8(QJsonDocument(QJsonArray{name}).toJson(QJsonDocument::Compact)).mid(1).chopped(1);
            }
        }
        return quoted.isEmpty() ? QString() : QLatin1Char('[') + quoted.join(QStringLiteral(", ")) + QLatin1Char(']');
    }

    void addEntry() override
    {
        NameRow *row = makeRow(QString());
        appendFrame(row);
        row->edit->setFocus(Qt::OtherFocusReason);
    }

    void refreshWarnings() override
    {
        const QString tip = tr("This name is listed above already, so this one is ignored.");
        QSet<QString> seen;
        const QList<NameRow *> rows = rowsAs<NameRow>();
        for (int i = 0; i < rows.size(); ++i) {
            NameRow *row = rows.at(i);
            const QString name = row->edit->text().trimmed();
            bool dup = false;
            if (!name.isEmpty()) {
                dup = seen.contains(name);
                seen.insert(name);
            }
            markDuplicate(row, dup, tip);
            if (row->up) {
                const bool canUp = i > 0;
                if (row->up->isEnabled() != canUp) {
                    row->up->setEnabled(canUp);
                }
                const bool canDown = i < rows.size() - 1;
                if (row->down->isEnabled() != canDown) {
                    row->down->setEnabled(canDown);
                }
            }
        }
    }

private:
    NameRow *makeRow(const QString &name)
    {
        auto *row = new NameRow(rowParent());
        auto *layout = new QHBoxLayout(row);
        layout->setContentsMargins(4, 2, 4, 2);
        row->edit = new QLineEdit(name);
        row->edit->setMinimumWidth(120);
        row->edit->setPlaceholderText(tr("Name"));
        layout->addWidget(row->edit, 1);
        if (m_ordered) {
            row->up = new QToolButton;
            row->up->setIcon(QIcon::fromTheme(QStringLiteral("go-up")));
            row->up->setAutoRaise(true);
            row->up->setToolTip(tr("Move up"));
            row->down = new QToolButton;
            row->down->setIcon(QIcon::fromTheme(QStringLiteral("go-down")));
            row->down->setAutoRaise(true);
            row->down->setToolTip(tr("Move down"));
            layout->addWidget(row->up);
            layout->addWidget(row->down);
            connect(row->up, &QToolButton::clicked, row, [this, row] { move(row, -1); });
            connect(row->down, &QToolButton::clicked, row, [this, row] { move(row, 1); });
        }
        row->removeButton = makeRemoveButton(row, tr("Remove this name"));
        layout->addWidget(row->removeButton);
        connect(row->edit, &QLineEdit::textEdited, row, [this] { write(); });
        return row;
    }

    void move(NameRow *row, int by)
    {
        const QList<NameRow *> rows = rowsAs<NameRow>();
        const int from = int(rows.indexOf(row));
        const int to = from + by;
        if (from < 0 || to < 0 || to >= rows.size()) {
            return;
        }
        const QString moved = rows.at(from)->edit->text();
        rows.at(from)->edit->setText(rows.at(to)->edit->text());
        rows.at(to)->edit->setText(moved);
        write();
    }

    bool m_ordered;
};

} // namespace KlassRuleEditors
