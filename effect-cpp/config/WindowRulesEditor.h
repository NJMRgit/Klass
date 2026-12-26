/*
    The visual editor for the setting windowRules (a JSON array of rule objects, like niri's window-rule): one collapsible
    card per rule with "Matches", "Except" and "Properties" rows. The hidden text box stays the source of truth; see
    JsonEditCommon.h. The keys and value types are those of src/lib/rules/WindowRule.ts (keep both in step).
    License: GPL-3.0-or-later.
*/
#pragma once

#include <QSet>

#include "JsonEditCommon.h"

namespace KlassWindowRules
{
using namespace KlassJsonEdit;

// cached once: these schemas are shared by every card and refreshed summary
inline const Schema &matchSchema()
{
    static const Schema schema{
        textField(QStringLiteral("class"), tr("Window class (regex)"), tr("Regular expression for the whole window class"), QStringLiteral("^firefox$")),
        textField(QStringLiteral("caption"), tr("Window title, whole (regex)"), tr("Klass's own regex for the whole caption")),
        textField(QStringLiteral("appId"), tr("App id (regex)"), tr("niri's app-id: a regex that matches anywhere"), QStringLiteral("^steam$")),
        textField(QStringLiteral("title"), tr("Title (regex)"), tr("niri's title: a regex that matches anywhere")),
        boolField(QStringLiteral("isFloating"), tr("Is floating")),
        boolField(QStringLiteral("isActive"), tr("Is active"), tr("The window of its column or desktop that is on top")),
        boolField(QStringLiteral("isFocused"), tr("Is focused")),
        boolField(QStringLiteral("isActiveInColumn"), tr("Is active in its column")),
        boolField(QStringLiteral("isUrgent"), tr("Is urgent (wants attention)")),
        boolField(QStringLiteral("isWindowCastTarget"), tr("Is a screen cast target")),
        boolField(QStringLiteral("atStartup"), tr("Opened at startup"), tr("Only within the first 60 seconds after Klass starts")),
    };
    return schema;
}

inline const QSet<QString> &matchKeys()
{
    static const QSet<QString> keys = [] {
        QSet<QString> out;
        for (const Field &f : matchSchema()) {
            out.insert(f.key);
        }
        return out;
    }();
    return keys;
}

// "Active color", "Inactive gradient" ...: whole texts, so that a translation can put the words in its own order
inline QString stateLabel(const QString &state, bool gradient)
{
    if (state == QLatin1String("active")) {
        return gradient ? tr("Active gradient") : tr("Active color");
    }
    if (state == QLatin1String("inactive")) {
        return gradient ? tr("Inactive gradient") : tr("Inactive color");
    }
    if (state == QLatin1String("urgent")) {
        return gradient ? tr("Urgent gradient") : tr("Urgent color");
    }
    return state.left(1).toUpper() + state.mid(1) + (gradient ? QStringLiteral(" gradient") : QStringLiteral(" color"));
}

inline Schema colorsOf(const QStringList &names)
{
    Schema s;
    for (const QString &n : names) {
        s << colorField(n + QStringLiteral("Color"), stateLabel(n, false));
    }
    return s;
}

inline Schema gradientsOf(const QStringList &names)
{
    Schema s;
    for (const QString &n : names) {
        s << textField(n + QStringLiteral("Gradient"), stateLabel(n, true),
                       tr("A gradient as in the Appearance tab"));
    }
    return s;
}

inline const Schema &lookSchema(bool ring)
{
    const auto build = [](bool withRing) {
        Schema s;
        if (withRing) {
            s << boolField(QStringLiteral("enabled"), tr("Enabled"))
              << numberField(QStringLiteral("width"), tr("Width"), 0, 99, 0, 1, QStringLiteral(" px"))
              << boolField(QStringLiteral("useAccent"), tr("Use the accent color"));
        }
        const QStringList states{QStringLiteral("active"), QStringLiteral("inactive"), QStringLiteral("urgent")};
        s << colorsOf(states) << gradientsOf(states);
        return s;
    };
    static const Schema withRing = build(true);
    static const Schema plain = build(false);
    return ring ? withRing : plain;
}

inline const Schema &shadowSchema()
{
    static const Schema schema{
        boolField(QStringLiteral("enabled"), tr("Enabled")),
        numberField(QStringLiteral("offsetX"), tr("Offset X"), -999, 999, 0, 1, QStringLiteral(" px")),
        numberField(QStringLiteral("offsetY"), tr("Offset Y"), -999, 999, 0, 1, QStringLiteral(" px")),
        numberField(QStringLiteral("softness"), tr("Softness"), 0, 999, 0, 1, QStringLiteral(" px")),
        numberField(QStringLiteral("spread"), tr("Spread"), -999, 999, 0, 1, QStringLiteral(" px")),
        boolField(QStringLiteral("drawBehindWindow"), tr("Draw behind the window")),
        colorField(QStringLiteral("color"), tr("Color")),
        colorField(QStringLiteral("inactiveColor"), tr("Inactive color")),
    };
    return schema;
}

inline const Schema &propertySchema()
{
    static const Schema schema = [] {
        const QStringList sides{QStringLiteral("top-left"), QStringLiteral("top-right"), QStringLiteral("bottom-left"),
                                QStringLiteral("bottom-right"), QStringLiteral("top"), QStringLiteral("bottom"),
                                QStringLiteral("left"), QStringLiteral("right")};
        Schema position{
            numberField(QStringLiteral("x"), tr("X"), -100000, 100000, 2, 1, {}, tr("Distance from the corner or edge; a share of the screen below 1 as niri")),
            numberField(QStringLiteral("y"), tr("Y"), -100000, 100000, 2, 1),
            enumField(QStringLiteral("relativeTo"), tr("Relative to"), sides),
        };
        position[0].initial = 0;
        position[1].initial = 0;
        const Field tile = boolField(QStringLiteral("tile"), tr("Tile it (no = open floating)"), tr("false: the window opens floating"), false);
        return Schema{
            tile,
            textField(QStringLiteral("width"), tr("Width"), tr("A share (50%), pixels (800px), a fraction (1/3) or fixed"), QStringLiteral("50%")),
            textField(QStringLiteral("height"), tr("Height"), tr("Like the width"), QStringLiteral("50%")),
            boolField(QStringLiteral("fullscreen"), tr("Open full-screen")),
            boolField(QStringLiteral("maximized"), tr("Open maximized (column)")),
            boolField(QStringLiteral("maximizedToEdges"), tr("Open maximized to the edges")),
            boolField(QStringLiteral("focused"), tr("Take the focus when opened")),
            textField(QStringLiteral("workspace"), tr("Open on desktop (name)"), tr("A virtual desktop name")),
            enumField(QStringLiteral("columnDisplay"), tr("Column display"), {QStringLiteral("normal"), QStringLiteral("tabbed")}),
            objectField(QStringLiteral("floatingPosition"), tr("Floating position"), position, tr("niri's default-floating-position"),
                        QJsonObject{{QStringLiteral("x"), 0}, {QStringLiteral("y"), 0}}),
            numberField(QStringLiteral("minWidth"), tr("Minimum width"), 0, 100000, 0, 1, QStringLiteral(" px")),
            numberField(QStringLiteral("minHeight"), tr("Minimum height"), 0, 100000, 0, 1, QStringLiteral(" px")),
            numberField(QStringLiteral("maxWidth"), tr("Maximum width"), 0, 100000, 0, 1, QStringLiteral(" px")),
            numberField(QStringLiteral("maxHeight"), tr("Maximum height"), 0, 100000, 0, 1, QStringLiteral(" px")),
            numberField(QStringLiteral("opacity"), tr("Opacity (0 to 1)"), 0, 1, 2, 0.05),
            objectField(QStringLiteral("focusRing"), tr("Focus ring"), lookSchema(true)),
            objectField(QStringLiteral("border"), tr("Border"), lookSchema(true)),
            objectField(QStringLiteral("shadow"), tr("Shadow"), shadowSchema()),
            objectField(QStringLiteral("tabIndicator"), tr("Tab indicator"), lookSchema(false)),
            colorField(QStringLiteral("fullscreenBackdropColor"), tr("Full-screen backdrop color")),
            numberField(QStringLiteral("cornerRadius"), tr("Corner radius"), 0, 999, 1, 1, QStringLiteral(" px")),
            boolField(QStringLiteral("drawBorderWithBackground"), tr("Draw the border with a background"),
                      tr("false: the border and focus ring are outlines only; true: a solid rectangle under the window")),
            boolField(QStringLiteral("babaIsFloat"), tr("Bob up and down (baba is float)")),
            boolField(QStringLiteral("tiledState"), tr("Tell the window it is tiled"), tr("false lets the window keep its own rounded corners and shadow")),
        };
    }();
    return schema;
}

// the body of one rule card
class RuleBody : public QWidget
{
public:
    RuleBody(const QJsonObject &rule, std::function<void()> changed)
        : m_changed(std::move(changed))
        , m_matchSchema(matchSchema())
    {
        auto *l = new QVBoxLayout(this);
        l->setContentsMargins(0, 0, 0, 0);
        QJsonObject matches;
        QJsonObject rest;
        QJsonArray except;
        bool exceptOk = rule.value(QStringLiteral("exclude")).isArray();
        for (const QJsonValue &e : rule.value(QStringLiteral("exclude")).toArray()) {
            exceptOk = exceptOk && e.isObject();
        }
        for (auto it = rule.begin(); it != rule.end(); ++it) {
            if (matchKeys().contains(it.key())) {
                matches.insert(it.key(), it.value());
            } else if (it.key() == QStringLiteral("exclude") && exceptOk) {
                except = it.value().toArray();
            } else {
                rest.insert(it.key(), it.value());
            }
        }

        l->addWidget(heading(tr("Matches (all of them must hold; none = every window)")));
        m_matches = new ObjectRows(m_matchSchema, tr("Add match"), m_changed);
        m_matches->setValue(matches);
        l->addWidget(m_matches);

        l->addWidget(heading(tr("Except (a window that fits any of these is skipped)")));
        m_exceptBox = new QVBoxLayout;
        m_exceptBox->setSpacing(3);
        l->addLayout(m_exceptBox);
        auto *addExcept = new QToolButton;
        addExcept->setText(tr("Add exception"));
        addExcept->setIcon(QIcon::fromTheme(QStringLiteral("list-add")));
        addExcept->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        auto *bar = new QHBoxLayout;
        bar->addWidget(addExcept);
        bar->addStretch();
        l->addLayout(bar);
        QObject::connect(addExcept, &QToolButton::clicked, this, [this] {
            addExceptRow(QJsonObject());
            m_changed();
        });
        for (const QJsonValue &e : except) {
            addExceptRow(e.toObject());
        }

        l->addWidget(heading(tr("Properties")));
        m_props = new ObjectRows(propertySchema(), tr("Add property"), m_changed);
        m_props->setValue(rest);
        l->addWidget(m_props);
    }

    QJsonObject value() const
    {
        QJsonObject rule = m_matches->value();
        QJsonArray except;
        for (const auto &e : m_excepts) {
            except.append(e->value());
        }
        if (!except.isEmpty()) {
            rule.insert(QStringLiteral("exclude"), except);
        }
        const QJsonObject props = m_props->value();
        for (auto it = props.begin(); it != props.end(); ++it) {
            rule.insert(it.key(), it.value());
        }
        return rule;
    }

private:
    static QLabel *heading(const QString &text)
    {
        auto *l = new QLabel(QStringLiteral("<b>%1</b>").arg(text.toHtmlEscaped()));
        l->setWordWrap(true);
        return l;
    }

    void addExceptRow(const QJsonObject &match)
    {
        auto *row = new QFrame;
        row->setFrameShape(QFrame::StyledPanel);
        auto *v = new QVBoxLayout(row);
        v->setContentsMargins(4, 4, 4, 4);
        auto *head = new QHBoxLayout;
        head->addWidget(new QLabel(tr("An exception")));
        head->addStretch();
        auto *rm = new QToolButton;
        rm->setText(tr("Remove this exception"));
        rm->setIcon(QIcon::fromTheme(QStringLiteral("list-remove")));
        rm->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        rm->setAutoRaise(true);
        head->addWidget(rm);
        v->addLayout(head);
        auto *rows = new ObjectRows(m_matchSchema, tr("Add match"), m_changed);
        rows->setValue(match);
        v->addWidget(rows);
        m_exceptBox->addWidget(row);
        m_excepts.push_back(rows);
        QObject::connect(rm, &QToolButton::clicked, this, [this, row, rows] {
            m_excepts.erase(std::remove(m_excepts.begin(), m_excepts.end(), rows), m_excepts.end());
            row->hide();
            row->deleteLater();
            m_changed();
        });
    }

    std::function<void()> m_changed;
    const Schema &m_matchSchema;
    ObjectRows *m_matches = nullptr;
    ObjectRows *m_props = nullptr;
    QVBoxLayout *m_exceptBox = nullptr;
    std::vector<ObjectRows *> m_excepts;
};

inline QString scalarText(const QJsonValue &v)
{
    return v.isObject() || v.isArray() ? QString() : compactJson(v);
}

// "appId ^steam$, title Friends List -> float"
inline QString summaryOf(const QJsonObject &rule)
{
    QStringList match;
    QStringList props;
    for (const Field &f : matchSchema()) {
        if (!rule.contains(f.key)) {
            continue;
        }
        const QJsonValue v = rule.value(f.key);
        if (v.isBool()) {
            match << (v.toBool() ? f.key : QStringLiteral("not ") + f.key);
        } else {
            match << f.key + QLatin1Char(' ') + (v.isString() ? v.toString() : compactJson(v));
        }
    }
    const int excepts = rule.value(QStringLiteral("exclude")).toArray().size();
    if (excepts > 0) {
        match << tr("except %1").arg(excepts);
    }
    QStringList order = rule.keys();
    if (order.removeOne(QStringLiteral("tile"))) {
        order.prepend(QStringLiteral("tile"));
    }
    const QSet<QString> &matchedKeys = matchKeys();
    for (const QString &key : order) {
        if (matchedKeys.contains(key) || key == QStringLiteral("exclude")) {
            continue;
        }
        const QJsonValue value = rule.value(key);
        if (key == QStringLiteral("tile") && value.isBool()) {
            props << (value.toBool() ? tr("tile") : tr("float"));
        } else {
            const QString s = scalarText(value);
            props << (s.isEmpty() ? key : key + QLatin1Char(' ') + (value.isString() ? value.toString() : s));
        }
    }
    if (props.size() > 4) {
        props = props.mid(0, 4) << QStringLiteral("...");
    }
    return (match.isEmpty() ? tr("every window") : match.join(QStringLiteral(", "))) + QStringLiteral(" -> ")
        + (props.isEmpty() ? tr("nothing set") : props.join(QStringLiteral(", ")));
}

// swapInEditor(form, "windowRules", [](QPlainTextEdit *t) { return KlassWindowRules::create(t); })
inline QWidget *create(QPlainTextEdit *text)
{
    auto self = std::make_shared<QPointer<CardsEditor>>();
    CardsEditor::Maker maker = [self](const QString &, const QJsonValue &value) -> Card * {
        auto cardPtr = std::make_shared<QPointer<Card>>();
        auto cardChanged = [self, cardPtr] {
            if (*self) {
                (*self)->edited(*cardPtr ? *cardPtr : nullptr);
            }
        };
        auto *body = new RuleBody(value.toObject(), cardChanged);
        auto *card = new Card(body);
        *cardPtr = card;
        card->value = [body] { return QJsonValue(body->value()); };
        card->summarize = [body] { return summaryOf(body->value()); };
        return card;
    };
    CardsEditor::Fresh fresh = [] { return std::make_pair(QString(), QJsonValue(QJsonObject())); };
    auto *editor = new CardsEditor(text, false,
                                   tr("Each card is a rule like niri's window-rule: what it matches and what it sets. The last rule "
                                      "that sets a property wins."),
                                   tr("Add rule"), maker, fresh);
    *self = editor;
    return editor;
}

} // namespace KlassWindowRules
