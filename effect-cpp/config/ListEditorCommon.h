/*
    What the visual editors of the list settings (gesture binds, mouse binds, window classes, column widths) share: the table of
    actions with human labels, the modifiers menu button, the warning row for a line that does not parse, and the scaffolding of
    a list (help text, rows, "No entries", the buttons). The hidden kcfg_ QPlainTextEdit stays the single source of truth
    (KConfig saving, defaults and the "changed" state keep working on it): every edit rewrites its text, and a change of the
    text (reset, load) reloads the rows.
    License: GPL-3.0-or-later.
*/
#pragma once

#include <KColorScheme>

#include <algorithm>

#include <QApplication>
#include <QBoxLayout>
#include <QComboBox>
#include <QJsonDocument>
#include <QFontDatabase>
#include <QFrame>
#include <QHBoxLayout>
#include <QIcon>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPainter>
#include <QPalette>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollArea>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

#include <functional>

namespace KlassListEditor
{

inline QString tr(const char *s)
{
    return QCoreApplication::translate("KlassListEditor", s);
}

struct Named
{
    const char *name;
    const char *label;
    bool gestureOnly = false; // follows the fingers: only a touchpad gesture can use it, not a shortcut-like bind
};

// the follow-the-fingers actions come first; the others are the Klass shortcut names (keep in step with
// src/lib/keyBindings/definition.ts)
inline const QList<Named> &actionTable()
{
    static const QList<Named> table = {
        {"view-scroll", QT_TR_NOOP("View: scroll"), true},
        {"desktop-switch", QT_TR_NOOP("Desktop: switch"), true},
        {"overview", QT_TR_NOOP("Overview: follow the swipe"), true},
        {"window-drag", QT_TR_NOOP("Window: drag"), true},
        {"window-toggle-floating", QT_TR_NOOP("Window: toggle floating")},
        {"window-switch-focus-floating-tiling", QT_TR_NOOP("Focus: switch between floating and tiled")},
        {"focus-left", QT_TR_NOOP("Focus: column left")},
        {"focus-right", QT_TR_NOOP("Focus: column right")},
        {"focus-up", QT_TR_NOOP("Focus: window up")},
        {"focus-down", QT_TR_NOOP("Focus: window down")},
        {"focus-next", QT_TR_NOOP("Focus: next window")},
        {"focus-previous", QT_TR_NOOP("Focus: previous window")},
        {"focus-start", QT_TR_NOOP("Focus: first column")},
        {"focus-end", QT_TR_NOOP("Focus: last column")},
        {"focus-column-right-or-first", QT_TR_NOOP("Focus: column right or first")},
        {"focus-column-left-or-last", QT_TR_NOOP("Focus: column left or last")},
        {"focus-window-down-or-column-left", QT_TR_NOOP("Focus: window down or column left")},
        {"focus-window-down-or-column-right", QT_TR_NOOP("Focus: window down or column right")},
        {"focus-window-up-or-column-left", QT_TR_NOOP("Focus: window up or column left")},
        {"focus-window-up-or-column-right", QT_TR_NOOP("Focus: window up or column right")},
        {"focus-window-top", QT_TR_NOOP("Focus: top window")},
        {"focus-window-bottom", QT_TR_NOOP("Focus: bottom window")},
        {"focus-window-down-or-top", QT_TR_NOOP("Focus: window down or top")},
        {"focus-window-up-or-bottom", QT_TR_NOOP("Focus: window up or bottom")},
        {"focus-window-or-desktop-down", QT_TR_NOOP("Focus: window or desktop down")},
        {"focus-window-or-desktop-up", QT_TR_NOOP("Focus: window or desktop up")},
        {"focus-window-previous", QT_TR_NOOP("Focus: previous-used window")},
        {"focus-window-previous-workspace", QT_TR_NOOP("Focus: previous-used window on this desktop")},
        {"focus-window-previous-output", QT_TR_NOOP("Focus: previous-used window on this screen")},
        {"focus-window-previous-app", QT_TR_NOOP("Focus: previous-used window of the same app")},
        {"focus-window-previous-workspace-app", QT_TR_NOOP("Focus: previous-used window of the same app on this desktop")},
        {"focus-window-previous-output-app", QT_TR_NOOP("Focus: previous-used window of the same app on this screen")},
        {"window-toggle-mark", QT_TR_NOOP("Window: toggle mark")},
        {"window-focus-next-mark", QT_TR_NOOP("Focus: next marked window")},
        {"window-focus-previous-mark", QT_TR_NOOP("Focus: previous marked window")},
        {"focus-floating", QT_TR_NOOP("Focus: floating windows")},
        {"focus-tiling", QT_TR_NOOP("Focus: tiled windows")},
        {"window-move-left", QT_TR_NOOP("Move: window left")},
        {"window-move-right", QT_TR_NOOP("Move: window right")},
        {"window-consume-or-expel-left", QT_TR_NOOP("Move: consume or expel window left")},
        {"window-consume-or-expel-right", QT_TR_NOOP("Move: consume or expel window right")},
        {"window-consume-into-column", QT_TR_NOOP("Move: consume window into column")},
        {"window-expel-from-column", QT_TR_NOOP("Move: expel window from column")},
        {"window-move-up", QT_TR_NOOP("Move: window up")},
        {"window-move-down", QT_TR_NOOP("Move: window down")},
        {"window-move-up-no-focus", QT_TR_NOOP("Move: window up, keep the focus in place")},
        {"window-move-down-no-focus", QT_TR_NOOP("Move: window down, keep the focus in place")},
        {"window-move-down-or-to-desktop-down", QT_TR_NOOP("Move: window down or to desktop below")},
        {"window-move-up-or-to-desktop-up", QT_TR_NOOP("Move: window up or to desktop above")},
        {"window-swap-left", QT_TR_NOOP("Move: swap window left")},
        {"window-swap-right", QT_TR_NOOP("Move: swap window right")},
        {"window-swap-left-no-focus", QT_TR_NOOP("Move: swap window left, keep the focus in place")},
        {"window-swap-right-no-focus", QT_TR_NOOP("Move: swap window right, keep the focus in place")},
        {"window-move-to-floating", QT_TR_NOOP("Window: move to floating layer")},
        {"window-move-to-tiling", QT_TR_NOOP("Window: move to tiled layer")},
        {"column-display-normal", QT_TR_NOOP("Column: display normal")},
        {"column-display-tabbed", QT_TR_NOOP("Column: display tabbed")},
        {"column-center-visible", QT_TR_NOOP("Scroll: center visible columns")},
        {"window-height-increase", QT_TR_NOOP("Height: increase")},
        {"window-height-decrease", QT_TR_NOOP("Height: decrease")},
        {"desktop-previous-used", QT_TR_NOOP("Desktop: go to last used")},
        {"window-move-next", QT_TR_NOOP("Move: window to next position")},
        {"window-move-previous", QT_TR_NOOP("Move: window to previous position")},
        {"window-move-start", QT_TR_NOOP("Move: window to start")},
        {"window-move-end", QT_TR_NOOP("Move: window to end")},
        {"window-height-increase-up", QT_TR_NOOP("Height: increase upwards")},
        {"window-height-increase-down", QT_TR_NOOP("Height: increase downwards")},
        {"column-toggle-tabbed", QT_TR_NOOP("Column: toggle tabbed")},
        {"column-toggle-pin-start", QT_TR_NOOP("Column: pin to the left edge")},
        {"column-toggle-pin-end", QT_TR_NOOP("Column: pin to the right edge")},
        {"column-move-left", QT_TR_NOOP("Move: column left")},
        {"column-move-right", QT_TR_NOOP("Move: column right")},
        {"column-move-start", QT_TR_NOOP("Move: column to start")},
        {"column-move-end", QT_TR_NOOP("Move: column to end")},
        {"column-move-left-no-focus", QT_TR_NOOP("Move: column left, keep the focus in place")},
        {"column-move-right-no-focus", QT_TR_NOOP("Move: column right, keep the focus in place")},
        {"column-move-start-no-focus", QT_TR_NOOP("Move: column to start, keep the focus in place")},
        {"column-move-end-no-focus", QT_TR_NOOP("Move: column to end, keep the focus in place")},
        {"column-move-to-next-desktop", QT_TR_NOOP("Desktop: move column to next")},
        {"column-move-to-previous-desktop", QT_TR_NOOP("Desktop: move column to previous")},
        {"column-move-to-next-desktop-no-focus", QT_TR_NOOP("Desktop: move column to next, stay on this one")},
        {"column-move-to-previous-desktop-no-focus", QT_TR_NOOP("Desktop: move column to previous, stay on this one")},
        {"window-move-to-next-desktop", QT_TR_NOOP("Desktop: move window to next")},
        {"window-move-to-previous-desktop", QT_TR_NOOP("Desktop: move window to previous")},
        {"window-move-to-next-desktop-no-focus", QT_TR_NOOP("Desktop: move window to next, stay on this one")},
        {"window-move-to-previous-desktop-no-focus", QT_TR_NOOP("Desktop: move window to previous, stay on this one")},
        {"column-width-increase", QT_TR_NOOP("Width: increase")},
        {"column-width-decrease", QT_TR_NOOP("Width: decrease")},
        {"column-width-fit-increase", QT_TR_NOOP("Width: increase to fit visible columns")},
        {"column-width-fit-decrease", QT_TR_NOOP("Width: decrease to fit visible columns")},
        {"column-width-maximize", QT_TR_NOOP("Width: toggle maximized")},
        {"window-tile-left", QT_TR_NOOP("Window: tile to the left half")},
        {"window-tile-right", QT_TR_NOOP("Window: tile to the right half")},
        {"window-tile-up", QT_TR_NOOP("Window: tile to the full width")},
        {"window-tile-down", QT_TR_NOOP("Window: untile")},
        {"window-maximize-to-edges", QT_TR_NOOP("Window: toggle maximized to edges")},
        {"column-width-minimize", QT_TR_NOOP("Width: minimize")},
        {"cycle-preset-widths", QT_TR_NOOP("Width: next preset")},
        {"cycle-preset-widths-reverse", QT_TR_NOOP("Width: previous preset")},
        {"column-width-expand", QT_TR_NOOP("Width: expand to available space")},
        {"window-height-cycle-presets", QT_TR_NOOP("Height: next preset")},
        {"window-height-cycle-presets-reverse", QT_TR_NOOP("Height: previous preset")},
        {"window-height-reset", QT_TR_NOOP("Height: reset")},
        {"columns-width-equalize", QT_TR_NOOP("Width: equalize visible columns")},
        {"columns-width-fit-visible-proportional", QT_TR_NOOP("Width: fit visible columns, keep proportions")},
        {"columns-squeeze-left", QT_TR_NOOP("Scroll: squeeze left column onto screen")},
        {"columns-squeeze-right", QT_TR_NOOP("Scroll: squeeze right column onto screen")},
        {"grid-scroll-focused", QT_TR_NOOP("Scroll: center focused window")},
        {"grid-scroll-left-column", QT_TR_NOOP("Scroll: one column left")},
        {"grid-scroll-right-column", QT_TR_NOOP("Scroll: one column right")},
        {"grid-scroll-left", QT_TR_NOOP("Scroll: left")},
        {"grid-scroll-right", QT_TR_NOOP("Scroll: right")},
        {"grid-scroll-start", QT_TR_NOOP("Scroll: to start")},
        {"grid-scroll-end", QT_TR_NOOP("Scroll: to end")},
        {"screen-switch", QT_TR_NOOP("Screen: gather all columns on this screen")},
        {"focus-monitor-left", QT_TR_NOOP("Screen: focus left")},
        {"column-move-to-monitor-left", QT_TR_NOOP("Screen: move column left")},
        {"window-move-to-monitor-left", QT_TR_NOOP("Screen: move window left")},
        {"focus-monitor-right", QT_TR_NOOP("Screen: focus right")},
        {"column-move-to-monitor-right", QT_TR_NOOP("Screen: move column right")},
        {"window-move-to-monitor-right", QT_TR_NOOP("Screen: move window right")},
        {"focus-monitor-up", QT_TR_NOOP("Screen: focus up")},
        {"column-move-to-monitor-up", QT_TR_NOOP("Screen: move column up")},
        {"window-move-to-monitor-up", QT_TR_NOOP("Screen: move window up")},
        {"focus-monitor-down", QT_TR_NOOP("Screen: focus down")},
        {"column-move-to-monitor-down", QT_TR_NOOP("Screen: move column down")},
        {"window-move-to-monitor-down", QT_TR_NOOP("Screen: move window down")},
        {"focus-monitor-next", QT_TR_NOOP("Screen: focus next")},
        {"column-move-to-monitor-next", QT_TR_NOOP("Screen: move column next")},
        {"window-move-to-monitor-next", QT_TR_NOOP("Screen: move window next")},
        {"focus-monitor-previous", QT_TR_NOOP("Screen: focus previous")},
        {"column-move-to-monitor-previous", QT_TR_NOOP("Screen: move column previous")},
        {"window-move-to-monitor-previous", QT_TR_NOOP("Screen: move window previous")},
        {"tail-move-to-next-desktop", QT_TR_NOOP("Desktop: move this and later columns to next")},
        {"tail-move-to-previous-desktop", QT_TR_NOOP("Desktop: move this and later columns to previous")},
        {"desktop-next", QT_TR_NOOP("Desktop: go to next")},
        {"desktop-previous", QT_TR_NOOP("Desktop: go to previous")},
        {"desktop-move-down", QT_TR_NOOP("Desktop: move down")},
        {"desktop-move-up", QT_TR_NOOP("Desktop: move up")},
        {"desktop-remove", QT_TR_NOOP("Desktop: remove the current desktop")},
        {"column-move-to-new-desktop-below", QT_TR_NOOP("Move column to a new desktop below this one")},
        {"column-move-to-new-desktop-above", QT_TR_NOOP("Move column to a new desktop above this one")},
        {"window-move-to-new-desktop-below", QT_TR_NOOP("Move window to a new desktop below this one")},
        {"window-move-to-new-desktop-above", QT_TR_NOOP("Move window to a new desktop above this one")},
        {"column-move-to-new-desktop-below-no-focus", QT_TR_NOOP("Desktop: move column to new below, stay on this one")},
        {"column-move-to-new-desktop-above-no-focus", QT_TR_NOOP("Desktop: move column to new above, stay on this one")},
        {"window-move-to-new-desktop-below-no-focus", QT_TR_NOOP("Desktop: move window to new below, stay on this one")},
        {"window-move-to-new-desktop-above-no-focus", QT_TR_NOOP("Desktop: move window to new above, stay on this one")},
        {"unset-desktop-name", QT_TR_NOOP("Remove the name of the current desktop (niri's unset-workspace-name)")},
        {"window-close", QT_TR_NOOP("Window: close")},
        {"window-toggle-rule-opacity", QT_TR_NOOP("Window: toggle rule opacity")},
        {"window-toggle-fullscreen", QT_TR_NOOP("Window: toggle full-screen")},
        {"window-toggle-windowed-fullscreen", QT_TR_NOOP("Window: toggle windowed full-screen")},
        {"window-set-fullscreen", QT_TR_NOOP("Window: set full-screen")},
        {"window-unset-fullscreen", QT_TR_NOOP("Window: unset full-screen (also windowed full-screen)")},
        {"window-set-windowed-fullscreen", QT_TR_NOOP("Window: set windowed full-screen")},
        {"window-unset-windowed-fullscreen", QT_TR_NOOP("Window: unset windowed full-screen")},
        {"window-set-maximized-to-edges", QT_TR_NOOP("Window: set maximized to edges")},
        {"window-unset-maximized-to-edges", QT_TR_NOOP("Window: unset maximized to edges")},
        {"overview", QT_TR_NOOP("Overview: toggle")},
        {"settings-toggle", QT_TR_NOOP("Klass: Toggle settings")},
        {"show-hotkey-overlay", QT_TR_NOOP("Klass: Show hotkey overlay")},
        {"overview-open", QT_TR_NOOP("Overview: open")},
        {"overview-close", QT_TR_NOOP("Overview: close")},
    };
    return table;
}

inline const QList<Named> &modifierTable()
{
    static const QList<Named> table = {
        {"Meta", "Meta"}, {"Ctrl", "Ctrl"}, {"Alt", "Alt"}, {"Shift", "Shift"}, {"MouseLeft", QT_TR_NOOP("Mouse left")},
        {"MouseRight", QT_TR_NOOP("Mouse right")}, {"MouseMiddle", QT_TR_NOOP("Mouse middle")}, {"MouseBack", QT_TR_NOOP("Mouse back")}, {"MouseForward", QT_TR_NOOP("Mouse forward")},
    };
    return table;
}

// the hidden kcfg_ widget of a setting is a QPlainTextEdit or a QLineEdit
inline QString sourceText(const QWidget *source)
{
    if (auto *plain = qobject_cast<const QPlainTextEdit *>(source)) {
        return plain->toPlainText();
    }
    return static_cast<const QLineEdit *>(source)->text();
}

inline void setSourceText(QWidget *source, const QString &text)
{
    if (auto *plain = qobject_cast<QPlainTextEdit *>(source)) {
        plain->setPlainText(text);
    } else {
        static_cast<QLineEdit *>(source)->setText(text);
    }
}

// "Edit as text": the raw value of the setting in a plain text box that takes the place of the visual editor, inside
// the page. Typing writes to the hidden text at once (so the page is marked as changed and Apply saves it); going
// back to the visual editor shows the rows of whatever was typed (a line the editor does not understand is kept
// and shown with a warning there).
class TextPanel : public QWidget
{
public:
    TextPanel(QWidget *source, QWidget *parent)
        : QWidget(parent)
        , m_source(source)
    {
        auto *layout = new QVBoxLayout(this);
        layout->setContentsMargins(0, 0, 0, 0);
        auto *intro = new QLabel(tr("The setting as plain text. A line the editor does not understand is kept and shown with a warning."));
        intro->setWordWrap(true);
        layout->addWidget(intro);
        intro->setVisible(qobject_cast<QPlainTextEdit *>(source) != nullptr); // a one-line setting needs no explanation
        m_edit = new QPlainTextEdit;
        m_edit->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
        m_edit->setLineWrapMode(QPlainTextEdit::WidgetWidth);
        m_edit->setTabChangesFocus(true);
        layout->addWidget(m_edit, 1);
        m_error = new QLabel;
        m_error->setWordWrap(true);
        m_error->setTextFormat(Qt::PlainText);
        QPalette red = m_error->palette();
        red.setColor(QPalette::WindowText, KColorScheme(QPalette::Active, KColorScheme::View).foreground(KColorScheme::NegativeText).color());
        m_error->setPalette(red);
        m_error->hide();
        layout->addWidget(m_error);
        QObject::connect(m_edit, &QPlainTextEdit::textChanged, this, [this] { typed(); });
        // a change from elsewhere (Defaults, a reload of the page) while the box is open
        if (auto *plain = qobject_cast<QPlainTextEdit *>(source)) {
            QObject::connect(plain, &QPlainTextEdit::textChanged, this, [this] { sourceChanged(); });
        } else if (auto *line = qobject_cast<QLineEdit *>(source)) {
            QObject::connect(line, &QLineEdit::textChanged, this, [this] { sourceChanged(); });
        }
        hide();
    }

    // fill the box from the setting; `height` is the room the visual editor took
    void open(int height)
    {
        m_edit->setMinimumHeight(qobject_cast<QLineEdit *>(m_source) ? 64 : qBound(110, height, 480));
        show();
        showSource();
        m_edit->setFocus();
    }

private:
    // JSON is shown pretty-printed (2 spaces), and stored compact again when it still parses
    static QString pretty(const QString &original)
    {
        QJsonParseError error;
        const QJsonDocument doc = QJsonDocument::fromJson(original.toUtf8(), &error);
        if (error.error != QJsonParseError::NoError || doc.isNull() || original.trimmed().isEmpty()) {
            return original;
        }
        QStringList lines = QString::fromUtf8(doc.toJson(QJsonDocument::Indented)).split(QLatin1Char('\n'));
        for (QString &line : lines) {
            int spaces = 0;
            while (spaces < line.size() && line[spaces] == QLatin1Char(' ')) {
                ++spaces;
            }
            line = QString(spaces / 2, QLatin1Char(' ')) + line.mid(spaces);
        }
        return lines.join(QLatin1Char('\n')).trimmed();
    }

    void showSource()
    {
        m_shown = pretty(sourceText(m_source));
        m_busy = true;
        m_edit->setPlainText(m_shown);
        m_busy = false;
        m_error->hide();
    }

    void sourceChanged()
    {
        if (!m_busy && isVisible() && sourceText(m_source) != m_written) {
            showSource();
        }
    }

    void typed()
    {
        if (m_busy) {
            return;
        }
        QString text = m_edit->toPlainText();
        const bool single = qobject_cast<QLineEdit *>(m_source) != nullptr;
        if (single) { // a single-line setting: the lines run together
            text = text.split(QLatin1Char('\n')).join(QLatin1Char(' ')).simplified();
        }
        m_error->hide();
        if (!single && !text.trimmed().isEmpty() && (text.trimmed().startsWith(QLatin1Char('{')) || text.trimmed().startsWith(QLatin1Char('[')))) {
            QJsonParseError error;
            const QJsonDocument doc = QJsonDocument::fromJson(text.toUtf8(), &error);
            if (error.error == QJsonParseError::NoError && !doc.isNull()) {
                if (text.trimmed() != m_shown) {
                    text = QString::fromUtf8(doc.toJson(QJsonDocument::Compact)); // valid: stored compact; otherwise as typed
                } else {
                    text = sourceText(m_source); // untouched
                }
            } else {
                m_error->setText(tr("Not valid JSON: %1").arg(error.errorString()));
                m_error->show();
            }
        }
        if (text != sourceText(m_source)) {
            m_busy = true;
            m_written = text;
            setSourceText(m_source, text);
            m_busy = false;
        }
    }

    QWidget *m_source;
    QPlainTextEdit *m_edit = nullptr;
    QLabel *m_error = nullptr;
    QString m_shown;
    QString m_written;
    bool m_busy = false;
};

// the low-key button of a footer: "Edit as text" swaps the `visual` widgets of the editor for a text box (inserted at
// `index` of `into`), and "Edit visually" swaps them back. `before` runs before the text is read (the text must show
// every row); `toggled(on)` runs after each switch, once the visual widgets are shown again when leaving (reload the rows from the text there).
inline QToolButton *makeEditAsTextButton(QWidget *source, QBoxLayout *into, int index, const QList<QWidget *> &visual,
                                         bool iconOnly = false, const std::function<void()> &before = {}, const std::function<void(bool)> &toggled = {})
{
    auto *button = new QToolButton;
    button->setAutoRaise(true);
    button->setCheckable(true);
    button->setToolButtonStyle(iconOnly ? Qt::ToolButtonIconOnly : Qt::ToolButtonTextBesideIcon);
    auto *panel = new TextPanel(source, into->parentWidget());
    into->insertWidget(index, panel, 1);
    auto look = [button](bool on) {
        button->setIcon(QIcon::fromTheme(on ? QStringLiteral("view-list-details") : QStringLiteral("document-edit")));
        button->setText(on ? tr("Edit visually") : tr("Edit as text"));
        button->setToolTip(on ? tr("Go back to the visual editor") : tr("Show this setting as plain text: to read it, or to paste a whole list"));
    };
    look(false);
    QObject::connect(button, &QToolButton::toggled, button, [=](bool on) {
        look(on);
        if (on) {
            if (before) {
                before(); // the text must show every row of the visual editor
            }
            int height = 0;
            for (QWidget *w : visual) {
                if (w->isVisibleTo(button->window())) {
                    height = std::max(height, w->height());
                }
                w->hide();
            }
            if (toggled) {
                toggled(true);
            }
            panel->open(height);
        } else {
            panel->hide();
            for (QWidget *w : visual) {
                w->show();
            }
            if (toggled) {
                toggled(false);
            }
        }
    });
    return button;
}

// the menu button of the modifiers: keys and mouse buttons that must be held
class ModsButton : public QToolButton
{
public:
    std::function<void()> onChanged; // the user changed the selection

    explicit ModsButton(const QString &tip, QWidget *parent = nullptr)
        : QToolButton(parent)
    {
        setPopupMode(QToolButton::InstantPopup);
        setToolButtonStyle(Qt::ToolButtonTextOnly);
        setMinimumWidth(fontMetrics().horizontalAdvance(QStringLiteral("Meta+Shift")) + 28);
        setToolTip(tip);
        auto *menu = new QMenu(this);
        for (const Named &m : modifierTable()) {
            QAction *act = menu->addAction(tr(m.label));
            act->setCheckable(true);
            act->setData(QLatin1String(m.name));
            connect(act, &QAction::toggled, this, [this] {
                if (m_silent) {
                    return;
                }
                refreshText();
                if (onChanged) {
                    onChanged();
                }
            });
        }
        setMenu(menu);
        refreshText();
    }

    // names in the order of modifierTable()
    QStringList mods() const
    {
        QStringList out;
        for (const QAction *act : menu()->actions()) {
            if (act->isChecked()) {
                out << act->data().toString();
            }
        }
        return out;
    }

    void setMods(const QStringList &names)
    {
        m_silent = true;
        for (QAction *act : menu()->actions()) {
            act->setChecked(names.contains(act->data().toString()));
        }
        m_silent = false;
        refreshText();
    }

    // the entries a bind can not use are greyed out
    void setAllowed(const QStringList &names)
    {
        for (QAction *act : menu()->actions()) {
            act->setEnabled(names.contains(act->data().toString()));
        }
    }

private:
    void refreshText()
    {
        QStringList labels;
        for (const Named &m : modifierTable()) {
            for (const QAction *act : menu()->actions()) {
                if (act->isChecked() && act->data().toString() == QLatin1String(m.name)) {
                    labels << tr(m.label);
                }
            }
        }
        setText(labels.isEmpty() ? tr("None") : labels.join(QLatin1Char('+')));
    }

    bool m_silent = false;
};

// a combo of the actions; `gestures` includes the ones that follow the fingers
inline QComboBox *makeActionCombo(bool gestures, QWidget *parent = nullptr)
{
    auto *box = new QComboBox(parent);
    box->setMinimumContentsLength(21); // not editable: a free text goes through "Edit as text..."
    box->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    for (const Named &a : actionTable()) {
        if (gestures || !a.gestureOnly) {
            box->addItem(tr(a.label), QLatin1String(a.name));
        }
    }
    return box;
}

// shows `action`; a name outside the list is added and stays as it is
inline void setActionCombo(QComboBox *box, const QString &action)
{
    int index = box->findData(action);
    if (index < 0) {
        box->addItem(action, action);
        index = box->count() - 1;
    }
    box->setCurrentIndex(index);
}

// the action name of what is typed or picked, or an empty string if it is none
inline QString typedAction(const QComboBox *box)
{
    const QString typed = box->currentText().trimmed();
    int index = box->findText(typed, Qt::MatchFixedString);
    if (index < 0) {
        index = box->findData(typed);
    }
    return index >= 0 ? box->itemData(index).toString() : QString();
}

inline void drawArrow(QPainter &p, const QPointF &from, const QPointF &to)
{
    p.drawLine(from, to);
    const double angle = QLineF(to, from).angle();
    for (const double turn : {28.0, -28.0}) {
        QLineF side(to, to + QPointF(1, 0));
        side.setLength(4.5);
        side.setAngle(angle + turn);
        p.drawLine(to, side.p2());
    }
}

inline QColor warningBackground()
{
    return KColorScheme(QPalette::Active, KColorScheme::View).background(KColorScheme::NeutralBackground).color();
}

// one line of the text: a valid entry, a line that does not parse, or a comment (not shown)
class RowFrame : public QFrame
{
public:
    enum Kind { Bind, Invalid, Comment };

    Kind kind = Bind;
    QString raw;
    bool touched = false;
    bool loading = false;
    int duplicateState = -1; // -1: not marked yet, 0: normal, 1: duplicate warning
    QLineEdit *rawEdit = nullptr;
    QToolButton *removeButton = nullptr;
    QLabel *warnIcon = nullptr;

    explicit RowFrame(QWidget *parent)
        : QFrame(parent)
    {
    }
};

// the scaffolding of a list editor: intro and "?" help, the rows, a dim "No entries", the buttons
class ListEditorBase : public QWidget
{
public:
    ListEditorBase(QWidget *text, const QString &note, const QString &addLabel, bool withReset, QWidget *parent)
        : QWidget(parent)
        , m_text(text)
    {
        auto *outer = new QVBoxLayout(this);
        outer->setContentsMargins(0, 0, 0, 0);

        auto *label = new QLabel(note);
        label->setWordWrap(true);
        outer->addWidget(label);
        text->setToolTip(QString());

        m_visual = new QWidget; // what "Edit as text" swaps for the text box
        auto *visualLayout = new QVBoxLayout(m_visual);
        visualLayout->setContentsMargins(0, 0, 0, 0);
        visualLayout->setSpacing(0);
        m_rows = new QWidget;
        m_rowsLayout = new QVBoxLayout(m_rows);
        m_rowsLayout->setContentsMargins(0, 0, 0, 0);
        m_rowsLayout->setSpacing(2);
        visualLayout->addWidget(m_rows);
        m_empty = new QLabel(tr("No entries"));
        m_empty->setContentsMargins(6, 4, 6, 4);
        QPalette dim = m_empty->palette();
        dim.setColor(QPalette::WindowText, dim.color(QPalette::Disabled, QPalette::WindowText));
        m_empty->setPalette(dim);
        visualLayout->addWidget(m_empty);
        outer->addWidget(m_visual);
        outer->addWidget(text); // the source of truth, never shown
        text->hide();

        auto *buttons = new QHBoxLayout;
        m_add = new QPushButton(QIcon::fromTheme(QStringLiteral("list-add")), addLabel);
        buttons->addWidget(m_add);
        QList<QWidget *> visual{m_visual, m_add};
        if (withReset) {
            m_reset = new QPushButton(QIcon::fromTheme(QStringLiteral("edit-undo")), tr("Reset to defaults"));
            buttons->addWidget(m_reset);
            visual << m_reset;
            connect(m_reset, &QPushButton::clicked, this, [this] { setSourceText(defaultText()); });
        }
        buttons->addStretch();
        m_textButton = makeEditAsTextButton(text, outer, outer->indexOf(m_visual), visual, false, [this] { beforeEditAsText(); },
                                            [this](bool on) {
                                                if (!on) {
                                                    reload(); // the rows of what was typed
                                                }
                                            });
        buttons->addWidget(m_textButton);
        outer->addLayout(buttons);

        connect(m_add, &QPushButton::clicked, this, [this] { addEntry(); });
        // a change that did not come from this editor (reset, load): show the new rows
        auto changed = [this] {
            if (!m_syncing && !m_textButton->isChecked()) {
                reload();
            }
        };
        if (auto *plain = qobject_cast<QPlainTextEdit *>(text)) {
            connect(plain, &QPlainTextEdit::textChanged, this, changed);
        } else if (auto *line = qobject_cast<QLineEdit *>(text)) {
            connect(line, &QLineEdit::textChanged, this, changed);
        }
    }

protected:
    virtual void reload() = 0;            // the rows from the text (call it once at the end of the constructor)
    virtual QString compose() const = 0;  // the text from the rows
    virtual void addEntry() = 0;          // the "Add" button
    virtual QString defaultText() const { return QString(); }
    virtual void refreshWarnings() {}     // duplicates and the like
    virtual bool lineValid(const QString &) const { return false; } // does an edited warning row parse now?
    virtual void beforeEditAsText() {}    // "Edit as text" is about to read the hidden text

    // Makes the hidden text say what the rows say, when the two differ by more than separators and blank lines (a row
    // that never reached the text would be missing from "Edit as text" and from the saved setting).
    void syncLines()
    {
        auto lines = [](const QString &text) {
            QStringList out;
            for (const QString &raw : text.split(QRegularExpression(QStringLiteral("[;\r\n]")))) {
                if (!raw.trimmed().isEmpty()) {
                    out << raw.trimmed();
                }
            }
            return out;
        };
        if (lines(compose()) != lines(sourceText())) {
            write();
        }
    }

    QString sourceText() const
    {
        if (auto *plain = qobject_cast<QPlainTextEdit *>(m_text)) {
            return plain->toPlainText();
        }
        return static_cast<QLineEdit *>(m_text)->text();
    }

    void setSourceText(const QString &text)
    {
        if (auto *plain = qobject_cast<QPlainTextEdit *>(m_text)) {
            plain->setPlainText(text);
        } else {
            static_cast<QLineEdit *>(m_text)->setText(text);
        }
    }
    const QList<RowFrame *> &frames() const { return m_frames; }
    template<class R> QList<R *> rowsAs() const
    {
        QList<R *> out;
        for (RowFrame *f : m_frames) {
            out << static_cast<R *>(f);
        }
        return out;
    }

    // call before building the rows of a load
    void clearFrames()
    {
        for (RowFrame *row : std::as_const(m_frames)) {
            row->hide();
            m_rowsLayout->removeWidget(row);
            row->deleteLater();
        }
        m_frames.clear();
        m_structureDirty = true;
    }

    QWidget *rowParent() const { return m_rows; }

    void appendFrame(RowFrame *row)
    {
        m_frames << row;
        m_rowsLayout->addWidget(row);
        m_structureDirty = true;
        if (row->kind == RowFrame::Comment) {
            row->hide();
        }
    }

    // after the rows of a load are built
    void finishLoad()
    {
        refreshWarnings();
        updateEmpty();
        invalidateSizes();
    }

    // a page that is not shown ignores layout requests, so the cached minimum sizes of everything above the rows go stale
    // (and the window would be too narrow for them); clear them by hand
    void invalidateSizes()
    {
        m_structureDirty = false;
        alignColumns();
        m_rowsLayout->invalidate();
        for (QWidget *p = this; p; p = p->parentWidget()) {
            if (p->layout()) {
                p->layout()->invalidate();
            }
            if (p->isWindow()) {
                break;
            }
        }
    }

    void removeFrame(RowFrame *row)
    {
        m_frames.removeOne(row);
        row->hide();
        m_rowsLayout->removeWidget(row);
        row->deleteLater();
        m_structureDirty = true;
        write();
    }

    // the text from the rows
    void write()
    {
        const QString text = compose();
        if (text != sourceText()) {
            m_syncing = true;
            setSourceText(text);
            m_syncing = false;
        }
        refreshWarnings();
        updateEmpty();
        if (m_structureDirty) {
            invalidateSizes();
        } else {
            alignColumns();
        }
    }

    QToolButton *makeRemoveButton(RowFrame *row, const QString &tip)
    {
        auto *button = new QToolButton;
        button->setIcon(QIcon::fromTheme(QStringLiteral("edit-delete")));
        button->setToolTip(tip);
        button->setAutoRaise(true);
        connect(button, &QToolButton::clicked, row, [this, row] { removeFrame(row); });
        return button;
    }

    // a line that does not parse stays as it is: icon, the text in a line edit, remove
    void buildWarningRow(RowFrame *row, QHBoxLayout *layout, const QString &tip, const QSize &iconBox = QSize(24, 24))
    {
        row->kind = RowFrame::Invalid;
        row->warnIcon = new QLabel;
        row->warnIcon->setPixmap(QIcon::fromTheme(QStringLiteral("dialog-warning")).pixmap(22, 22));
        row->warnIcon->setFixedSize(iconBox);
        row->warnIcon->setAlignment(Qt::AlignCenter);
        row->rawEdit = new QLineEdit(row->raw);
        row->rawEdit->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
        row->removeButton = makeRemoveButton(row, tr("Remove this line"));
        row->setToolTip(tip);
        layout->addWidget(row->warnIcon);
        layout->addWidget(row->rawEdit, 1);
        layout->addWidget(row->removeButton);
        connect(row->rawEdit, &QLineEdit::editingFinished, row, [this, row] {
            const QString text = row->rawEdit->text().trimmed();
            if (text == row->raw) {
                return;
            }
            if (text.isEmpty()) {
                removeFrame(row);
                return;
            }
            row->raw = text;
            write();
            if (lineValid(text)) {
                QTimer::singleShot(0, this, [this] { reload(); }); // it parses now: show it as an entry
            }
        });
        row->setAutoFillBackground(true);
        QPalette pal = row->palette();
        pal.setColor(QPalette::Window, warningBackground());
        row->setPalette(pal);
    }

    // a row that repeats an earlier one gets the warning colour
    static void markDuplicate(RowFrame *row, bool dup, const QString &tip)
    {
        const int state = dup ? 1 : 0;
        if (row->duplicateState != state) {
            row->duplicateState = state;
            row->setAutoFillBackground(dup);
            QPalette pal = QApplication::palette();
            if (dup) {
                pal.setColor(QPalette::Window, warningBackground());
            }
            row->setPalette(pal);
        }
        const QString tooltip = dup ? tip : QString();
        if (row->toolTip() != tooltip) {
            row->setToolTip(tooltip);
        }
    }

    // the rows of a list share their column widths: each column (a widget of the row's box layout, not the stretching
    // one) gets the width of its widest cell, so the combos line up whatever the text of the modifiers button is
    void alignColumns()
    {
        QList<QHBoxLayout *> layouts;
        int columns = 0;
        for (const RowFrame *row : std::as_const(m_frames)) {
            if (auto *l = row->kind == RowFrame::Bind ? qobject_cast<QHBoxLayout *>(row->layout()) : nullptr) {
                layouts << l;
                columns = qMax(columns, l->count());
            }
        }
        for (int c = 0; c < columns; ++c) {
            int widest = 0;
            for (QHBoxLayout *l : std::as_const(layouts)) {
                QWidget *x = c < l->count() ? l->itemAt(c)->widget() : nullptr;
                if (x && l->stretch(c) == 0) {
                    widest = qMax(widest, x->sizeHint().width());
                }
            }
            for (QHBoxLayout *l : std::as_const(layouts)) {
                QWidget *x = c < l->count() ? l->itemAt(c)->widget() : nullptr;
                if (x && l->stretch(c) == 0) {
                    if (!x->property("klassBaseMin").isValid()) {
                        x->setProperty("klassBaseMin", x->minimumWidth());
                    }
                    const int wanted = qMax(x->property("klassBaseMin").toInt(), widest);
                    if (x->minimumWidth() != wanted) {
                        x->setMinimumWidth(wanted);
                    }
                }
            }
        }
    }

    void updateEmpty()
    {
        bool any = false;
        for (const RowFrame *row : std::as_const(m_frames)) {
            any = any || row->kind != RowFrame::Comment;
        }
        if (m_empty->isHidden() != any) {
            m_empty->setVisible(!any);
        }
    }

    QPushButton *m_add = nullptr;
    QPushButton *m_reset = nullptr;
    QVBoxLayout *m_rowsLayout = nullptr;
    QWidget *m_visual = nullptr;
    QToolButton *m_textButton = nullptr;
    bool m_syncing = false;
    bool m_structureDirty = false;

private:
    QWidget *m_text;
    QWidget *m_rows = nullptr;
    QLabel *m_empty = nullptr;
    QList<RowFrame *> m_frames;
};

} // namespace KlassListEditor
