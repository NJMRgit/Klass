/*
    Shared parts of the visual editors for the settings that hold JSON (windowRules, desktopLayouts, outputOverrides):
      ObjectRows   a JSON object shown as rows "key combo + typed value editor", unknown keys kept as "kept: key = value" rows
      Card/CardList  collapsible cards with move up/down, duplicate and remove
      CardsEditor  the whole editor over a hidden kcfg_ text box: the text stays the single source of truth, every edit
                   rewrites it, a change of the text (load, defaults) reloads the cards. Text that does not parse is never
                   dropped: a warning shows it read-only until the user presses "Start over".
    License: GPL-3.0-or-later.
*/
#pragma once

#include <QAbstractButton>
#include <QApplication>
#include <QCheckBox>
#include <QColor>
#include <QColorDialog>
#include <QComboBox>
#include <QCoreApplication>
#include <QDoubleSpinBox>
#include <QEvent>
#include <QFormLayout>
#include <QFrame>
#include <QGridLayout>
#include <QGroupBox>
#include <QHash>
#include <QHBoxLayout>
#include <QIcon>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMouseEvent>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QRegularExpression>
#include <QSet>
#include <QSpinBox>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

#include <cmath>
#include <functional>

#include "KlassColor.h"
#include "ListEditorCommon.h"
#include <memory>
#include <vector>

namespace KlassJsonEdit
{

inline QString tr(const char *text)
{
    return QCoreApplication::translate("KlassJsonEdit", text);
}

// the widget whose editor signalled the change, so CardsEditor refreshes only its card
inline QWidget *&editOrigin()
{
    thread_local QWidget *origin = nullptr;
    return origin;
}

class EditOriginGuard
{
public:
    explicit EditOriginGuard(QWidget *widget)
        : m_previous(editOrigin())
    {
        editOrigin() = widget;
    }
    ~EditOriginGuard() { editOrigin() = m_previous; }
    EditOriginGuard(const EditOriginGuard &) = delete;
    EditOriginGuard &operator=(const EditOriginGuard &) = delete;

private:
    QWidget *m_previous;
};

enum class Kind { Bool, Int, Double, String, Color, Enum, Object };

struct Field;
using Schema = QList<Field>;

// one known key of a JSON object and how to edit its value
struct Field
{
    QString key;
    QString label;
    QString tip;
    Kind kind = Kind::String;
    double lo = 0;
    double hi = 1000000;
    double step = 1;
    int decimals = 0;
    QString suffix;
    QString placeholder;
    QStringList choices;      // Enum: the stored values
    QStringList choiceLabels; // Enum: what is shown (the values when empty)
    bool byIndex = false;     // Enum: stored as the number of the choice
    QJsonValue initial;       // the value of a new row (a default per kind when null)
    std::shared_ptr<const Schema> sub; // Object: the known keys inside
};

inline Field boolField(const QString &key, const QString &label, const QString &tip = {}, bool initial = true)
{
    Field f;
    f.key = key;
    f.label = label;
    f.tip = tip;
    f.kind = Kind::Bool;
    f.initial = initial;
    return f;
}

inline Field textField(const QString &key, const QString &label, const QString &tip = {}, const QString &placeholder = {})
{
    Field f;
    f.key = key;
    f.label = label;
    f.tip = tip;
    f.placeholder = placeholder;
    return f;
}

inline Field colorField(const QString &key, const QString &label, const QString &tip = {})
{
    Field f = textField(key, label, tip);
    f.kind = Kind::Color;
    return f;
}

inline Field numberField(const QString &key, const QString &label, double lo, double hi, int decimals = 0, double step = 1,
                         const QString &suffix = {}, const QString &tip = {})
{
    Field f;
    f.key = key;
    f.label = label;
    f.tip = tip;
    f.kind = decimals == 0 ? Kind::Int : Kind::Double;
    f.lo = lo;
    f.hi = hi;
    f.decimals = decimals;
    f.step = step;
    f.suffix = suffix;
    return f;
}

inline Field enumField(const QString &key, const QString &label, const QStringList &choices, const QString &tip = {})
{
    Field f;
    f.key = key;
    f.label = label;
    f.tip = tip;
    f.kind = Kind::Enum;
    f.choices = choices;
    return f;
}

inline Field objectField(const QString &key, const QString &label, const Schema &sub, const QString &tip = {},
                         const QJsonObject &initial = {})
{
    Field f;
    f.key = key;
    f.label = label;
    f.tip = tip;
    f.kind = Kind::Object;
    f.sub = std::make_shared<const Schema>(sub);
    f.initial = initial;
    return f;
}

inline QJsonValue defaultFor(const Field &f)
{
    if (!f.initial.isNull() && !f.initial.isUndefined()) {
        return f.initial;
    }
    switch (f.kind) {
    case Kind::Bool: return true;
    case Kind::Int:
    case Kind::Double: return std::min(std::max(0.0, f.lo), f.hi);
    case Kind::String: return QString();
    case Kind::Color: return QStringLiteral("#ffffff");
    case Kind::Enum: return f.byIndex ? QJsonValue(0) : QJsonValue(f.choices.value(0));
    case Kind::Object: return QJsonObject();
    }
    return QJsonValue();
}

// can the editor of this field show the value without changing it?
inline bool accepts(const Field &f, const QJsonValue &v)
{
    switch (f.kind) {
    case Kind::Bool: return v.isBool();
    case Kind::Int: return v.isDouble() && v.toDouble() == std::floor(v.toDouble()) && v.toDouble() >= f.lo && v.toDouble() <= f.hi;
    case Kind::Double: return v.isDouble() && v.toDouble() >= f.lo && v.toDouble() <= f.hi;
    case Kind::String:
    case Kind::Color: return v.isString() && !v.toString().contains(QLatin1Char('\n'));
    case Kind::Enum:
        if (f.byIndex) {
            const double d = v.toDouble(-1);
            return v.isDouble() && d == std::floor(d) && d >= 0 && d < f.choices.size();
        }
        return v.isString() && f.choices.contains(v.toString());
    case Kind::Object: return v.isObject();
    }
    return false;
}

inline QString compactJson(const QJsonValue &v)
{
    if (v.isObject()) {
        return QString::fromUtf8(QJsonDocument(v.toObject()).toJson(QJsonDocument::Compact));
    }
    if (v.isArray()) {
        return QString::fromUtf8(QJsonDocument(v.toArray()).toJson(QJsonDocument::Compact));
    }
    if (v.isString()) {
        return QString::fromUtf8(QJsonDocument(QJsonArray{v}).toJson(QJsonDocument::Compact)).mid(1).chopped(1);
    }
    if (v.isBool()) {
        return v.toBool() ? QStringLiteral("true") : QStringLiteral("false");
    }
    if (v.isDouble()) {
        return QString::number(v.toDouble(), 'g', 15);
    }
    return QStringLiteral("null");
}

inline QToolButton *toolButton(const char *icon, const QString &fallback, const QString &tip)
{
    auto *b = new QToolButton;
    b->setAutoRaise(true);
    b->setToolTip(tip);
    const QIcon i = QIcon::fromTheme(QLatin1String(icon));
    if (i.isNull()) {
        b->setText(fallback);
    } else {
        b->setIcon(i);
    }
    return b;
}

// a QLabel that tells when it was clicked
class ClickLabel : public QLabel
{
public:
    std::function<void()> onClick;
    using QLabel::QLabel;

protected:
    void mouseReleaseEvent(QMouseEvent *event) override
    {
        QLabel::mouseReleaseEvent(event);
        if (event->button() == Qt::LeftButton && onClick) {
            onClick();
        }
    }
};

struct Editor
{
    QWidget *widget = nullptr;
    std::function<QJsonValue()> get;
};

class ObjectRows;
Editor makeEditor(const Field &f, const QJsonValue &v, const std::function<void()> &changed);

// a colour value as the effects read it (KlassColor::parse) for the swatch; invalid when it does not parse
inline QColor parseColor(const QString &text)
{
    [[maybe_unused]] static const bool paletteLoaded = (KlassColor::reload(), true);
    return KlassColor::parseOr(text, QColor());
}

// a JSON object as rows: a key combo, the editor of its value type, a remove button. Keys outside the schema, and values
// the editor of their key cannot show without changing them, stay as read-only "kept" rows.
class ObjectRows : public QWidget
{
public:
    ObjectRows(Schema schema, const QString &addText, std::function<void()> changed, QWidget *parent = nullptr)
        : QWidget(parent)
        , m_schema(std::move(schema))
        , m_changed(std::move(changed))
    {
        auto *outer = new QVBoxLayout(this);
        outer->setContentsMargins(0, 0, 0, 0);
        outer->setSpacing(3);
        m_rows = new QVBoxLayout;
        m_rows->setSpacing(3);
        outer->addLayout(m_rows);
        auto *bar = new QHBoxLayout;
        m_add = new QToolButton;
        m_add->setText(addText);
        m_add->setIcon(QIcon::fromTheme(QStringLiteral("list-add")));
        m_add->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        m_add->setPopupMode(QToolButton::InstantPopup);
        m_menu = new QMenu(m_add);
        m_add->setMenu(m_menu);
        QObject::connect(m_menu, &QMenu::aboutToShow, this, [this] { fillMenu(); });
        bar->addWidget(m_add);
        bar->addStretch();
        outer->addLayout(bar);
        for (int i = 0; i < m_schema.size(); ++i) {
            m_fieldIndex.insert(m_schema.at(i).key, i);
        }
    }

    QJsonObject value() const
    {
        QJsonObject obj;
        for (const auto &row : m_data) {
            obj.insert(row->key, row->ed.get());
        }
        return obj;
    }

    void setValue(const QJsonObject &obj)
    {
        for (const auto &row : m_data) {
            row->w->hide();
            row->w->deleteLater();
        }
        m_data.clear();
        for (const Field &f : m_schema) {
            if (obj.contains(f.key) && accepts(f, obj.value(f.key))) {
                addRow(f, obj.value(f.key), false);
            }
        }
        for (auto it = obj.begin(); it != obj.end(); ++it) {
            const Field *f = find(it.key());
            if (!f || !accepts(*f, it.value())) {
                addKept(it.key(), it.value());
            }
        }
    }

private:
    struct Row
    {
        QWidget *w = nullptr;
        QString key;
        Editor ed;
        QComboBox *combo = nullptr;
        QWidget *holder = nullptr;
    };

    const Field *find(const QString &key) const
    {
        const auto it = m_fieldIndex.constFind(key);
        return it == m_fieldIndex.constEnd() ? nullptr : &m_schema.at(*it);
    }

    bool used(const QString &key) const
    {
        for (const auto &row : m_data) {
            if (row->key == key) {
                return true;
            }
        }
        return false;
    }

    void changed()
    {
        if (m_changed) {
            EditOriginGuard guard(this);
            m_changed();
        }
    }

    void fillMenu()
    {
        m_menu->clear();
        QSet<QString> usedKeys;
        for (const auto &row : m_data) {
            usedKeys.insert(row->key);
        }
        bool any = false;
        for (const Field &f : m_schema) {
            if (usedKeys.contains(f.key)) {
                continue;
            }
            any = true;
            QAction *act = m_menu->addAction(f.label);
            act->setToolTip(f.tip);
            const Field copy = f;
            QObject::connect(act, &QAction::triggered, this, [this, copy] { addRow(copy, defaultFor(copy), true); });
        }
        if (!any) {
            m_menu->addAction(tr("(everything is set)"))->setEnabled(false);
        }
    }

    void removeRow(Row *r)
    {
        for (auto it = m_data.begin(); it != m_data.end(); ++it) {
            if (it->get() == r) {
                r->w->hide();
                r->w->deleteLater();
                m_data.erase(it);
                break;
            }
        }
        changed();
    }

    void addKept(const QString &key, const QJsonValue &v)
    {
        auto row = std::make_shared<Row>();
        row->key = key;
        row->w = new QWidget(this);
        auto *h = new QHBoxLayout(row->w);
        h->setContentsMargins(0, 0, 0, 0);
        h->setSpacing(4);
        const QString json = compactJson(v);
        auto *label = new QLabel(tr("kept: %1 = %2").arg(key, json));
        label->setTextFormat(Qt::PlainText);
        label->setToolTip(tr("Klass does not edit this value here; it stays as it is"));
        label->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        label->setEnabled(false);
        auto *rm = toolButton("list-remove", QStringLiteral("-"), tr("Remove"));
        h->addWidget(label, 1);
        h->addWidget(rm);
        row->ed.get = [v] { return v; };
        row->ed.widget = label;
        Row *r = row.get();
        QObject::connect(rm, &QToolButton::clicked, this, [this, r] { removeRow(r); });
        m_rows->addWidget(row->w);
        m_data.push_back(row);
    }

    void addRow(const Field &f, const QJsonValue &v, bool notify)
    {
        auto row = std::make_shared<Row>();
        row->key = f.key;
        row->w = new QWidget(this);
        auto *h = new QHBoxLayout(row->w);
        h->setContentsMargins(0, 0, 0, 0);
        h->setSpacing(4);
        row->combo = new QComboBox;
        row->combo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        row->combo->setMinimumContentsLength(20);
        for (const Field &other : m_schema) {
            row->combo->addItem(other.label, other.key);
        }
        const int fieldIndex = m_fieldIndex.value(f.key, -1);
        row->combo->setCurrentIndex(fieldIndex >= 0 ? fieldIndex : row->combo->findData(f.key));
        row->combo->setToolTip(f.tip);
        row->holder = new QWidget;
        auto *hv = new QHBoxLayout(row->holder);
        hv->setContentsMargins(0, 0, 0, 0);
        row->ed = makeEditor(f, v, [this] { changed(); });
        hv->addWidget(row->ed.widget);
        auto *rm = toolButton("list-remove", QStringLiteral("-"), tr("Remove"));
        h->addWidget(row->combo, 0, Qt::AlignTop);
        h->addWidget(row->holder, 1);
        h->addWidget(rm, 0, Qt::AlignTop);
        Row *r = row.get();
        QObject::connect(row->combo, &QComboBox::activated, this, [this, r](int index) {
            const QString key = r->combo->itemData(index).toString();
            if (key == r->key) {
                return;
            }
            const Field *nf = find(key);
            if (!nf || used(key)) {
                r->combo->setCurrentIndex(r->combo->findData(r->key)); // taken by another row
                return;
            }
            r->key = key;
            r->combo->setToolTip(nf->tip);
            QWidget *old = r->ed.widget;
            r->holder->layout()->removeWidget(old);
            old->hide();
            old->deleteLater();
            r->ed = makeEditor(*nf, defaultFor(*nf), [this] { changed(); });
            r->holder->layout()->addWidget(r->ed.widget);
            changed();
        });
        QObject::connect(rm, &QToolButton::clicked, this, [this, r] { removeRow(r); });
        m_rows->addWidget(row->w);
        m_data.push_back(row);
        if (notify) {
            changed();
        }
    }

    Schema m_schema;
    std::function<void()> m_changed;
    QVBoxLayout *m_rows = nullptr;
    QToolButton *m_add = nullptr;
    QMenu *m_menu = nullptr;
    QHash<QString, int> m_fieldIndex;
    std::vector<std::shared_ptr<Row>> m_data;
};

// the editor widget of one value, filled before its signals are connected
inline Editor makeEditor(const Field &f, const QJsonValue &v, const std::function<void()> &changed)
{
    Editor ed;
    switch (f.kind) {
    case Kind::Bool: {
        auto *box = new QComboBox;
        box->addItems({tr("yes"), tr("no")});
        box->setCurrentIndex(v.toBool(true) ? 0 : 1);
        QObject::connect(box, &QComboBox::currentIndexChanged, box, [box, changed](int) {
            EditOriginGuard guard(box);
            changed();
        });
        ed.widget = box;
        ed.get = [box] { return QJsonValue(box->currentIndex() == 0); };
        break;
    }
    case Kind::Int: {
        auto *spin = new QSpinBox;
        spin->setRange(int(f.lo), int(f.hi));
        spin->setSuffix(f.suffix);
        spin->setValue(int(v.toDouble()));
        QObject::connect(spin, &QSpinBox::valueChanged, spin, [spin, changed](int) {
            EditOriginGuard guard(spin);
            changed();
        });
        ed.widget = spin;
        ed.get = [spin] { return QJsonValue(spin->value()); };
        break;
    }
    case Kind::Double: {
        auto *spin = new QDoubleSpinBox;
        spin->setDecimals(f.decimals);
        spin->setRange(f.lo, f.hi);
        spin->setSingleStep(f.step);
        spin->setSuffix(f.suffix);
        spin->setValue(v.toDouble());
        QObject::connect(spin, &QDoubleSpinBox::valueChanged, spin, [spin, changed](double) {
            EditOriginGuard guard(spin);
            changed();
        });
        ed.widget = spin;
        ed.get = [spin] { return QJsonValue(spin->value()); };
        break;
    }
    case Kind::String: {
        auto *line = new QLineEdit(v.toString());
        line->setPlaceholderText(f.placeholder);
        QObject::connect(line, &QLineEdit::textChanged, line, [line, changed](const QString &) {
            EditOriginGuard guard(line);
            changed();
        });
        ed.widget = line;
        ed.get = [line] { return QJsonValue(line->text()); };
        break;
    }
    case Kind::Color: {
        auto *box = new QWidget;
        auto *h = new QHBoxLayout(box);
        h->setContentsMargins(0, 0, 0, 0);
        h->setSpacing(4);
        auto *line = new QLineEdit(v.toString());
        line->setPlaceholderText(QStringLiteral("#RRGGBB"));
        auto *swatch = new QToolButton;
        swatch->setToolTip(tr("Pick a color"));
        swatch->setFixedWidth(34);
        auto paint = [line, swatch] {
            const QColor c = parseColor(line->text());
            const QString style = c.isValid() ? QStringLiteral("QToolButton { background-color: %1; }").arg(c.name(QColor::HexArgb)) : QString();
            const QString text = c.isValid() ? QString() : QStringLiteral("?");
            if (swatch->styleSheet() != style) {
                swatch->setStyleSheet(style);
            }
            if (swatch->text() != text) {
                swatch->setText(text);
            }
        };
        paint();
        QObject::connect(line, &QLineEdit::textChanged, line, [line, paint, changed](const QString &) {
            paint();
            EditOriginGuard guard(line);
            changed();
        });
        QObject::connect(swatch, &QToolButton::clicked, line, [line, swatch] {
            QColor c = QColorDialog::getColor(parseColor(line->text()), swatch, tr("Color"), QColorDialog::ShowAlphaChannel);
            if (c.isValid()) {
                line->setText(c.alpha() == 255 ? c.name().toUpper()
                                                : c.name().toUpper() + QStringLiteral("%1").arg(c.alpha(), 2, 16, QLatin1Char('0')).toUpper());
            }
        });
        h->addWidget(line, 1);
        h->addWidget(swatch);
        ed.widget = box;
        ed.get = [line] { return QJsonValue(line->text()); };
        break;
    }
    case Kind::Enum: {
        auto *combo = new QComboBox;
        for (int i = 0; i < f.choices.size(); ++i) {
            combo->addItem(f.choiceLabels.value(i, f.choices.at(i)), f.choices.at(i));
        }
        combo->setCurrentIndex(f.byIndex ? int(v.toDouble()) : combo->findData(v.toString()));
        QObject::connect(combo, &QComboBox::currentIndexChanged, combo, [combo, changed](int) {
            EditOriginGuard guard(combo);
            changed();
        });
        ed.widget = combo;
        const bool byIndex = f.byIndex;
        ed.get = [combo, byIndex] {
            return byIndex ? QJsonValue(combo->currentIndex()) : QJsonValue(combo->currentData().toString());
        };
        break;
    }
    case Kind::Object: {
        auto *frame = new QFrame;
        frame->setFrameShape(QFrame::StyledPanel);
        auto *l = new QVBoxLayout(frame);
        l->setContentsMargins(4, 4, 4, 4);
        auto *rows = new ObjectRows(*f.sub, tr("Add"), changed);
        rows->setValue(v.toObject());
        l->addWidget(rows);
        ed.widget = frame;
        ed.get = [rows] { return QJsonValue(rows->value()); };
        break;
    }
    }
    if (!f.tip.isEmpty() && ed.widget) {
        ed.widget->setToolTip(f.tip);
    }
    return ed;
}

// one entry of a list or map as a collapsible card
class Card : public QFrame
{
public:
    std::function<QJsonValue()> value;
    std::function<QString()> name;      // set for entries that have a name (map keys)
    std::function<QString()> summarize;
    std::function<void()> onUp, onDown, onDuplicate, onRemove;

    Card(QWidget *body)
        : m_body(body)
    {
        setFrameShape(QFrame::StyledPanel);
        auto *outer = new QVBoxLayout(this);
        outer->setContentsMargins(4, 3, 4, 3);
        outer->setSpacing(3);
        auto *header = new QHBoxLayout;
        header->setSpacing(2);
        m_toggle = new QToolButton;
        m_toggle->setAutoRaise(true);
        m_toggle->setArrowType(Qt::RightArrow);
        m_toggle->setToolTip(tr("Show or hide the details"));
        header->addWidget(m_toggle);
        m_summary = new ClickLabel;
        m_summary->setTextFormat(Qt::PlainText);
        m_summary->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        m_summary->setMinimumWidth(40);
        header->addWidget(m_summary, 1);
        auto *up = toolButton("go-up", QStringLiteral("^"), tr("Move up"));
        auto *down = toolButton("go-down", QStringLiteral("v"), tr("Move down"));
        auto *dup = toolButton("edit-copy", QStringLiteral("2x"), tr("Duplicate"));
        auto *rm = toolButton("edit-delete", QStringLiteral("x"), tr("Remove"));
        for (auto *b : {up, down, dup, rm}) {
            header->addWidget(b);
        }
        outer->addLayout(header);
        QObject::connect(up, &QToolButton::clicked, this, [this] { if (onUp) onUp(); });
        QObject::connect(down, &QToolButton::clicked, this, [this] { if (onDown) onDown(); });
        QObject::connect(dup, &QToolButton::clicked, this, [this] { if (onDuplicate) onDuplicate(); });
        QObject::connect(rm, &QToolButton::clicked, this, [this] { if (onRemove) onRemove(); });
        if (m_body) {
            auto *indent = new QHBoxLayout;
            indent->setContentsMargins(18, 0, 0, 0);
            indent->addWidget(m_body);
            outer->addLayout(indent);
            m_body->hide();
            QObject::connect(m_toggle, &QToolButton::clicked, this, [this] { setExpanded(!m_body->isVisible()); });
            m_summary->onClick = [this] { setExpanded(!m_body->isVisible()); };
        } else {
            m_toggle->setEnabled(false);
            m_toggle->setArrowType(Qt::NoArrow);
        }
    }

    void setExpanded(bool on)
    {
        if (m_body) {
            m_body->setVisible(on);
            m_toggle->setArrowType(on ? Qt::DownArrow : Qt::RightArrow);
        }
    }

    void refresh()
    {
        const QString s = summarize ? summarize() : QString();
        if (m_summary->text() != s) {
            m_summary->setText(s);
        }
        if (m_summary->toolTip() != s) {
            m_summary->setToolTip(s);
        }
    }

private:
    QWidget *m_body;
    QToolButton *m_toggle;
    ClickLabel *m_summary;
};

// the cards over a text setting: parses it, lists the cards, writes every edit back
class CardsEditor : public QWidget
{
public:
    // makes the card of an entry; `value` is not an object (or not what the card can show) -> a raw card via rawCard()
    using Maker = std::function<Card *(const QString &name, const QJsonValue &value)>;
    using Fresh = std::function<std::pair<QString, QJsonValue>()>;

    // object: a JSON object name -> entry (cards have names); otherwise a JSON array
    CardsEditor(QPlainTextEdit *text, bool object, const QString &intro, const QString &addText, Maker maker, Fresh fresh,
                QWidget *parent = nullptr)
        : QWidget(parent)
        , m_text(text)
        , m_object(object)
        , m_maker(std::move(maker))
        , m_fresh(std::move(fresh))
    {
        auto *outer = new QVBoxLayout(this);
        outer->setContentsMargins(0, 0, 0, 0);
        text->setToolTip(QString());
        auto *note = new QLabel(intro);
        note->setWordWrap(true);
        outer->addWidget(note);

        m_warning = new QFrame;
        m_warning->setFrameShape(QFrame::StyledPanel);
        m_warning->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Maximum);
        auto *wl = new QVBoxLayout(m_warning);
        auto *wtext = new QLabel(tr("The saved text is not valid here, so it cannot be shown as cards. It is kept as it is, "
                                    "shown below. Starting over clears it."));
        wtext->setWordWrap(true);
        wl->addWidget(wtext);
        m_raw = new QPlainTextEdit;
        m_raw->setReadOnly(true);
        m_raw->setMaximumHeight(120);
        wl->addWidget(m_raw);
        auto *start = new QPushButton(tr("Start over (clears it)"));
        wl->addWidget(start, 0, Qt::AlignLeft);
        outer->addWidget(m_warning);
        m_warning->hide();

        m_cardsHolder = new QWidget;
        m_cardsBox = new QVBoxLayout(m_cardsHolder);
        m_cardsBox->setContentsMargins(0, 0, 0, 0);
        m_cardsBox->setSpacing(4);
        outer->addWidget(m_cardsHolder);
        m_add = new QPushButton(QIcon::fromTheme(QStringLiteral("list-add")), addText);
        auto *bar = new QHBoxLayout;
        bar->addWidget(m_add);
        bar->addStretch();
        m_textButton = KlassListEditor::makeEditAsTextButton(text, outer, outer->indexOf(m_cardsHolder), {m_warning, m_cardsHolder, m_add}, false,
                                                            [this] { flush(); },
                                                            [this](bool on) {
                                                                if (!on) {
                                                                    load(); // the cards of what was typed
                                                                }
                                                            });
        bar->addWidget(m_textButton);
        outer->addLayout(bar);

        outer->addStretch(1);
        outer->addWidget(text); // stays hidden: it is only the storage
        text->hide();

        m_writeTimer = new QTimer(this);
        m_writeTimer->setSingleShot(true);
        m_writeTimer->setInterval(120);
        QObject::connect(m_writeTimer, &QTimer::timeout, this, [this] { writeNow(); });

        QObject::connect(m_add, &QPushButton::clicked, this, [this] {
            const auto fresh = m_fresh();
            Card *c = addCard(fresh.first, fresh.second);
            c->setExpanded(true);
            c->refresh();
            requestWrite();
        });
        QObject::connect(start, &QPushButton::clicked, this, [this] {
            write(m_object ? QString() : QStringLiteral("[]"));
            load();
        });
        QObject::connect(text, &QPlainTextEdit::textChanged, this, [this] {
            if (!m_syncing && !m_textButton->isChecked()) {
                load();
            }
        });
        load();
        if (QCoreApplication *app = QCoreApplication::instance()) {
            app->installEventFilter(this);
        }
    }

    ~CardsEditor() override
    {
        if (QCoreApplication *app = QCoreApplication::instance()) {
            app->removeEventFilter(this);
        }
    }

    // an entry the cards cannot show: a card with the JSON as it is
    Card *rawCard(const QString &name, const QJsonValue &value)
    {
        auto *c = new Card(nullptr);
        c->value = [value] { return value; };
        if (m_object) {
            c->name = [name] { return name; };
        }
        c->summarize = [name, value, this] {
            return (m_object ? name + QStringLiteral(": ") : QString()) + tr("kept: ") + compactJson(value);
        };
        return c;
    }

    // called by the cards after any edit (the card is optional: an edit callback of one card can pass itself)
    void edited(Card *changedCard = nullptr)
    {
        Card *changed = changedCard;
        if (!changed || !m_cards.contains(changed)) {
            changed = cardFromWidget(editOrigin());
        }
        if (!changed) {
            changed = cardFromWidget(QApplication::focusWidget());
        }
        if (changed) {
            changed->refresh();
        } else {
            for (Card *c : m_cards) {
                c->refresh();
            }
        }
        if (m_syncing) {
            return;
        }
        requestWrite();
    }

    // apply a debounced write now, e.g. before leaving the visual editor or saving
    void flush()
    {
        if (m_writePending) {
            m_writeTimer->stop();
            writeNow();
        }
    }

protected:
    bool eventFilter(QObject *watched, QEvent *event) override
    {
        if (!m_writePending || !m_writeTimer) {
            return QWidget::eventFilter(watched, event);
        }
        const auto inside = [this](QObject *o) {
            return o == this || (o && o->isWidgetType() && isAncestorOf(static_cast<QWidget *>(o)));
        };
        bool flushNow = false;
        switch (event->type()) {
        case QEvent::FocusOut:
        case QEvent::FocusAboutToChange:
        case QEvent::ShortcutOverride:
        case QEvent::Shortcut:
        case QEvent::WindowDeactivate:
        case QEvent::ApplicationStateChange:
        case QEvent::Hide:
        case QEvent::Close:
        case QEvent::Quit:
            flushNow = true;
            break;
        case QEvent::MouseButtonPress:
        case QEvent::MouseButtonDblClick:
        case QEvent::Wheel:
        case QEvent::MetaCall:
            flushNow = !inside(watched);
            break;
        case QEvent::KeyPress: {
            auto *key = static_cast<QKeyEvent *>(event);
            const bool command = key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter || key->key() == Qt::Key_Escape
                || key->modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier);
            flushNow = !inside(watched) || command;
            break;
        }
        default:
            break;
        }
        if (flushNow) {
            flush();
        }
        return QWidget::eventFilter(watched, event);
    }

private:
    Card *cardFromWidget(QWidget *widget) const
    {
        if (!widget) {
            return nullptr;
        }
        for (QObject *o = widget; o; o = o->parent()) {
            if (auto *card = dynamic_cast<Card *>(o)) {
                return m_cards.contains(card) ? card : nullptr;
            }
        }
        return nullptr;
    }

    void requestWrite()
    {
        if (m_syncing) {
            return;
        }
        m_writePending = true;
        m_writeTimer->start();
    }

    void writeNow()
    {
        if (!m_writePending) {
            return;
        }
        if (m_writeTimer) {
            m_writeTimer->stop();
        }
        m_writePending = false;
        if (m_syncing) {
            return;
        }
        QString out;
        if (m_object) {
            QJsonObject obj;
            for (Card *c : m_cards) {
                const QString name = c->name ? c->name().trimmed() : QString();
                if (!name.isEmpty()) {
                    obj.insert(name, c->value());
                }
            }
            out = obj.isEmpty() ? QString() : QString::fromUtf8(QJsonDocument(obj).toJson(QJsonDocument::Indented)).trimmed();
        } else {
            QJsonArray arr;
            for (Card *c : m_cards) {
                arr.append(c->value());
            }
            out = QString::fromUtf8(QJsonDocument(arr).toJson(QJsonDocument::Indented)).trimmed();
        }
        write(out);
    }

    void write(const QString &s)
    {
        if (m_text->toPlainText() == s) {
            return;
        }
        m_syncing = true;
        m_text->setPlainText(s);
        m_syncing = false;
    }

    void clearCards()
    {
        for (Card *c : m_cards) {
            c->hide();
            c->deleteLater();
        }
        m_cards.clear();
    }

    Card *addCard(const QString &name, const QJsonValue &value, int at = -1)
    {
        Card *c = value.isObject() ? m_maker(name, value) : nullptr;
        if (!c) {
            c = rawCard(name, value);
        }
        c->onUp = [this, c] { move(c, -1); };
        c->onDown = [this, c] { move(c, 1); };
        c->onRemove = [this, c] {
            m_cards.removeOne(c);
            c->hide();
            c->deleteLater();
            requestWrite();
        };
        c->onDuplicate = [this, c] {
            const QString name = c->name ? c->name() : QString();
            Card *copy = addCard(m_object && !name.isEmpty() ? name + QStringLiteral(" copy") : name, c->value(), m_cards.indexOf(c) + 1);
            copy->setExpanded(true);
            requestWrite();
        };
        if (at < 0 || at > m_cards.size()) {
            at = m_cards.size();
        }
        m_cards.insert(at, c);
        m_cardsBox->insertWidget(at, c);
        c->refresh();
        return c;
    }

    void move(Card *c, int by)
    {
        const int from = m_cards.indexOf(c);
        const int to = from + by;
        if (from < 0 || to < 0 || to >= m_cards.size()) {
            return;
        }
        m_cards.move(from, to);
        m_cardsBox->removeWidget(c);
        m_cardsBox->insertWidget(to, c);
        requestWrite();
    }

    void load()
    {
        if (m_writeTimer) {
            m_writeTimer->stop();
        }
        m_writePending = false;
        clearCards();
        const QString raw = m_text->toPlainText();
        bool ok = true;
        QJsonDocument doc;
        if (!raw.trimmed().isEmpty()) {
            QJsonParseError err;
            doc = QJsonDocument::fromJson(raw.toUtf8(), &err);
            ok = err.error == QJsonParseError::NoError && (m_object ? doc.isObject() : doc.isArray());
        }
        m_warning->setVisible(!ok);
        m_add->setVisible(ok);
        if (!ok) {
            m_raw->setPlainText(raw);
            return;
        }
        // addCard() before the card is filled must not write: the text is the source
        m_syncing = true;
        if (m_object) {
            const QJsonObject obj = doc.object();
            for (auto it = obj.begin(); it != obj.end(); ++it) {
                addCard(it.key(), it.value());
            }
        } else {
            for (const QJsonValue &v : doc.array()) {
                addCard(QString(), v);
            }
        }
        m_syncing = false;
    }

    QPlainTextEdit *m_text;
    bool m_object;
    Maker m_maker;
    Fresh m_fresh;
    bool m_syncing = false;
    bool m_writePending = false;
    QTimer *m_writeTimer = nullptr;
    QFrame *m_warning = nullptr;
    QPlainTextEdit *m_raw = nullptr;
    QWidget *m_cardsHolder = nullptr;
    QToolButton *m_textButton = nullptr;
    QVBoxLayout *m_cardsBox = nullptr;
    QPushButton *m_add = nullptr;
    QList<Card *> m_cards;
};

// the plain label of a widget of the settings page: "Group: row label" (or the check box text)
inline QString settingLabel(QWidget *w)
{
    QString label;
    if (auto *button = qobject_cast<QAbstractButton *>(w)) {
        label = button->text();
    }
    QString group;
    for (QWidget *f = w; f && f->parentWidget(); f = f->parentWidget()) {
        QWidget *p = f->parentWidget();
        if (auto *form = qobject_cast<QFormLayout *>(p->layout())) {
            if (label.isEmpty()) {
                if (auto *l = qobject_cast<QLabel *>(form->labelForField(f))) {
                    label = l->text();
                }
            }
        }
        if (auto *box = qobject_cast<QGroupBox *>(p)) {
            group = box->title();
            break;
        }
    }
    label.remove(QLatin1Char('&'));
    if (!group.isEmpty() && !label.isEmpty()) {
        return group + QStringLiteral(": ") + label;
    }
    return label.isEmpty() ? group : label;
}

// the layout settings a desktop or output may override (the keys niri's layout {} part has), typed after the page's widgets
inline Schema layoutSchema(QWidget *anyWidgetOfThePage)
{
    static const QRegularExpression keys(QStringLiteral(
        "^(gapsInnerHorizontal|gapsInnerVertical|gapsOuter(Top|Bottom|Left|Right)|presetWidths|presetHeights|defaultColumnWidth|"
        "scrolling(Lazy|Centered|Grouped|OnOverflow)|alwaysCenterSingleColumn|maximizeSingleColumn|tabbedColumnsByDefault|"
        "tabIndicator(?!Style|Bar|Title).*|focusRing.*|border.*|shadow.*|backgroundColor|fullscreenBackdropColor)$"));
    QWidget *page = anyWidgetOfThePage;
    while (page && page->parentWidget()) {
        page = page->parentWidget();
    }
    Schema schema;
    if (!page) {
        return schema;
    }
    for (QWidget *w : page->findChildren<QWidget *>(QRegularExpression(QStringLiteral("^kcfg_")))) {
        const QString key = w->objectName().mid(5);
        if (!keys.match(key).hasMatch()) {
            continue;
        }
        Field f;
        f.key = key;
        f.label = settingLabel(w);
        if (f.label.isEmpty()) {
            f.label = key;
        }
        f.tip = w->toolTip();
        if (auto *spin = qobject_cast<QSpinBox *>(w)) {
            f.kind = Kind::Int;
            f.lo = spin->minimum();
            f.hi = spin->maximum();
            f.suffix = spin->suffix();
        } else if (auto *dspin = qobject_cast<QDoubleSpinBox *>(w)) {
            f.kind = Kind::Double;
            f.lo = dspin->minimum();
            f.hi = dspin->maximum();
            f.decimals = dspin->decimals();
            f.step = dspin->singleStep();
            f.suffix = dspin->suffix();
        } else if (qobject_cast<QAbstractButton *>(w)) {
            f.kind = Kind::Bool;
        } else if (auto *combo = qobject_cast<QComboBox *>(w)) {
            f.kind = Kind::Enum;
            f.byIndex = true;
            for (int i = 0; i < combo->count(); ++i) {
                f.choices << QString::number(i);
                f.choiceLabels << combo->itemText(i);
            }
        } else if (auto *line = qobject_cast<QLineEdit *>(w)) {
            f.kind = key.contains(QStringLiteral("Color")) ? Kind::Color : Kind::String;
            f.placeholder = line->placeholderText();
        } else if (qobject_cast<QPlainTextEdit *>(w)) {
            f.kind = Kind::String;
        } else {
            continue;
        }
        schema.append(f);
    }
    return schema;
}

} // namespace KlassJsonEdit
