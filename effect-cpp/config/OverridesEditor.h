/*
    The visual editors for the settings desktopLayouts (desktop name -> layout settings) and outputOverrides (output name ->
    {layout, backdropColor, hotCorners}): one collapsible card per name. The hidden text box stays the source of truth; see
    JsonEditCommon.h. The settings offered are the layout keys of niri's layout {} part (LayoutProfiles.KEYS), typed after
    the widgets of the settings page.
    License: GPL-3.0-or-later.
*/
#pragma once

#include <QGuiApplication>
#include <QScreen>

#include "JsonEditCommon.h"

namespace KlassOverrides
{
using namespace KlassJsonEdit;

inline Schema outputSchema(const Schema &layout)
{
    const Schema corners{
        boolField(QStringLiteral("enabled"), tr("Hot corners on")),
        boolField(QStringLiteral("topLeft"), tr("Top left"), {}, true),
        boolField(QStringLiteral("topRight"), tr("Top right"), {}, true),
        boolField(QStringLiteral("bottomLeft"), tr("Bottom left"), {}, true),
        boolField(QStringLiteral("bottomRight"), tr("Bottom right"), {}, true),
    };
    return {
        objectField(QStringLiteral("layout"), tr("Layout settings"), layout, tr("The settings this output changes"), QJsonObject()),
        colorField(QStringLiteral("backdropColor"), tr("Overview backdrop color")),
        objectField(QStringLiteral("hotCorners"), tr("Hot corners"), corners, {}, QJsonObject{{QStringLiteral("enabled"), true}}),
    };
}

inline QStringList outputNames()
{
    QStringList names;
    for (QScreen *s : QGuiApplication::screens()) {
        names << s->name();
        const QString full = QStringList{s->manufacturer(), s->model(), s->serialNumber()}.join(QLatin1Char(' ')).trimmed();
        if (!full.isEmpty() && !names.contains(full)) {
            names << full;
        }
    }
    return names;
}

inline QString summaryOf(const QString &name, const QJsonObject &entry, bool output)
{
    const QString who = name.trimmed().isEmpty() ? tr("(no name yet)") : name.trimmed();
    QStringList parts;
    if (output) {
        const int n = entry.value(QStringLiteral("layout")).toObject().size();
        if (n > 0) {
            parts << tr("%1 layout setting(s)").arg(n);
        }
        if (entry.contains(QStringLiteral("backdropColor"))) {
            parts << tr("backdrop %1").arg(entry.value(QStringLiteral("backdropColor")).toString());
        }
        if (entry.contains(QStringLiteral("hotCorners"))) {
            parts << tr("hot corners");
        }
    } else if (!entry.isEmpty()) {
        QStringList keys = entry.keys();
        if (keys.size() > 4) {
            keys = keys.mid(0, 4) << QStringLiteral("...");
        }
        parts << keys.join(QStringLiteral(", "));
    }
    return who + QStringLiteral(": ") + (parts.isEmpty() ? tr("nothing set") : parts.join(QStringLiteral(", ")));
}

// swapInEditor(form, "desktopLayouts", [](QPlainTextEdit *t) { return KlassOverrides::create(t, false); }); true: outputOverrides
inline QWidget *create(QPlainTextEdit *text, bool output)
{
    const Schema layout = layoutSchema(text);
    const Schema schema = output ? outputSchema(layout) : layout;
    auto self = std::make_shared<QPointer<CardsEditor>>();
    auto notify = [self] {
        if (*self) {
            (*self)->edited();
        }
    };
    CardsEditor::Maker maker = [=](const QString &name, const QJsonValue &value) -> Card * {
        auto *body = new QWidget;
        auto *l = new QVBoxLayout(body);
        l->setContentsMargins(0, 0, 0, 0);
        auto *nameRow = new QHBoxLayout;
        nameRow->addWidget(new QLabel(output ? tr("Output:") : tr("Desktop name:")));
        QWidget *nameWidget = nullptr;
        std::function<QString()> getName;
        if (output) {
            auto *combo = new QComboBox;
            combo->setEditable(true);
            combo->addItems(outputNames());
            combo->setCurrentText(name);
            combo->setToolTip(tr("The connector name (DP-1) or \"Make Model Serial\" of the screen"));
            QObject::connect(combo, &QComboBox::editTextChanged, combo, [notify](const QString &) { notify(); });
            nameWidget = combo;
            getName = [combo] { return combo->currentText(); };
        } else {
            auto *line = new QLineEdit(name);
            line->setPlaceholderText(tr("the name of the virtual desktop"));
            QObject::connect(line, &QLineEdit::textChanged, line, [notify](const QString &) { notify(); });
            nameWidget = line;
            getName = [line] { return line->text(); };
        }
        nameRow->addWidget(nameWidget, 1);
        l->addLayout(nameRow);
        auto *rows = new ObjectRows(schema, output ? tr("Add setting") : tr("Add layout setting"), notify);
        rows->setValue(value.toObject());
        l->addWidget(rows);
        auto *card = new Card(body);
        card->name = getName;
        card->value = [rows] { return QJsonValue(rows->value()); };
        card->summarize = [getName, rows, output] { return summaryOf(getName(), rows->value(), output); };
        return card;
    };
    CardsEditor::Fresh fresh = [output] {
        QString name;
        if (output && !outputNames().isEmpty()) {
            name = outputNames().first();
        }
        return std::make_pair(name, QJsonValue(QJsonObject()));
    };
    auto *editor = new CardsEditor(
        text, true,
        output ? tr("Each card changes the layout, the overview backdrop color or the hot corners of one output.")
               : tr("Each card changes layout settings on the virtual desktop of that name. It wins over the output's layout."),
        output ? tr("Add output") : tr("Add desktop"), maker, fresh);
    *self = editor;
    return editor;
}

} // namespace KlassOverrides
