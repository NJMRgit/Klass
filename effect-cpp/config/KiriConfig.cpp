// Kiri's settings page: KWin's generic script page (config.ui + main.xml on kwinrc [Script-kiri]) with a reset
// button next to every setting and a "Reset page" button on every tab. Resetting only changes the widgets;
// Apply or OK saves, like any other change.
#include <algorithm>

#include <KCModule>
#include <KConfigDialogManager>
#include <KConfigGroup>
#include <KConfigLoader>
#include <KColorScheme>
#include <KGlobalAccel>
#include <KGlobalShortcutInfo>
#include <KKeySequenceWidget>
#include "KeyNone.h"
#include "ThemePanel.h"
#include <KPluginFactory>
#include <KSharedConfig>

#include <QColor>
#include <QAbstractItemView>
#include <QBuffer>
#include <QHelpEvent>
#include <QScreen>
#include <QScrollBar>
#include <QSlider>
#include <QToolTip>
#include <QCheckBox>
#include <QComboBox>
#include <QDBusConnection>
#include <QFontDatabase>
#include <QDBusInterface>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QElapsedTimer>
#include <QDBusObjectPath>
#include <QDBusReply>
#include <algorithm>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QProcess>
#include <QTemporaryFile>
#include <QFileInfo>
#include <QFormLayout>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QKeySequence>
#include <QLabel>
#include <QMetaProperty>
#include <QPalette>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRadioButton>
#include <QScrollArea>
#include <QStyle>
#include <QSet>
#include <QShortcut>
#include <QStackedWidget>
#include <QStandardPaths>
#include <QTimer>
#include <QTabBar>
#include <QTabWidget>
#include <QToolButton>
#include <QCollator>
#include <QMap>
#include <QRegularExpression>
#include <QTranslator>
#include <QUiLoader>
#include <QVBoxLayout>

#include <KLocalizedString>

#include <cmath>
#include <functional>

#include "AnimationEditor.h"
#include "GestureEditor.h"
#include "OverridesEditor.h"
#include "PointerBindEditor.h"
#include "SimpleRuleEditors.h"
#include "WindowRulesEditor.h"
#include "ReconfigureEffects.h"
#include "SettingsBackup.h"

namespace
{

// the value a widget holds, the way KConfigDialogManager reads it
struct Prop
{
    QByteArray name;
    QMetaMethod notify;
};

Prop propertyOf(QWidget *w)
{
    Prop p;
    QByteArray name = w->property("kcfg_property").toByteArray();
    if (name.isEmpty()) {
        if (qobject_cast<QPlainTextEdit *>(w)) {
            name = "plainText";
        } else if (w->inherits("QComboBox")) {
            name = "currentIndex";
        } else {
            for (const QMetaObject *m = w->metaObject(); m && name.isEmpty(); m = m->superClass()) {
                name = KConfigDialogManager::propertyMap()->value(QString::fromLatin1(m->className()));
            }
        }
    }
    if (name.isEmpty()) {
        const QMetaProperty user = w->metaObject()->userProperty();
        if (user.isValid()) {
            name = user.name();
        }
    }
    p.name = name;
    if (qobject_cast<QPlainTextEdit *>(w)) {
        p.notify = w->metaObject()->method(w->metaObject()->indexOfSignal("textChanged()"));
        return p;
    }
    QByteArray sig = w->property("kcfg_propertyNotify").toByteArray();
    if (sig.size() > 1) {
        sig = sig.mid(1); // SIGNAL() prefixes the code digit
        p.notify = w->metaObject()->method(w->metaObject()->indexOfSignal(QMetaObject::normalizedSignature(sig.constData())));
    }
    if (!p.notify.isValid()) {
        const int index = w->metaObject()->indexOfProperty(name.constData());
        if (index >= 0) {
            p.notify = w->metaObject()->property(index).notifySignal();
        }
    }
    return p;
}

// the layout (the given one or one nested in it) that holds the widget
QLayout *layoutOf(QLayout *root, QWidget *w)
{
    if (!root) {
        return nullptr;
    }
    if (root->indexOf(w) >= 0) {
        return root;
    }
    for (int i = 0; i < root->count(); ++i) {
        if (QLayout *found = layoutOf(root->itemAt(i)->layout(), w)) {
            return found;
        }
    }
    return nullptr;
}

// is the widget's value the default? Types differ (colour or key sequence widget, text in the file)
bool sameValue(QVariant value, QVariant def)
{
    if (value.metaType().id() == QMetaType::QKeySequence) {
        return value.value<QKeySequence>().toString(QKeySequence::PortableText) == def.toString();
    }
    if (value.metaType().id() == QMetaType::QColor) {
        return value.value<QColor>() == QColor(def.toString());
    }
    if (value.metaType().id() == QMetaType::Double) {
        return std::abs(value.toDouble() - def.toDouble()) < 1e-9;
    }
    if (def.metaType() != value.metaType() && !def.convert(value.metaType())) {
        return false;
    }
    return value == def;
}

// The page uses Qt's own widgets and KKeySequenceWidget. A plain QUiLoader looks for that one in the Designer plugins,
// which means loading all of them (and the libraries they pull in: KIO, KNewStuff, Sonnet, Qt Quick ...) at every start.
class UiLoader : public QUiLoader
{
public:
    using QUiLoader::QUiLoader;

    QWidget *createWidget(const QString &className, QWidget *parent, const QString &name) override
    {
        if (className == QLatin1String("KKeySequenceWidget")) {
            auto *w = new KKeySequenceWidget(parent);
            w->setObjectName(name);
            return w;
        }
        return QUiLoader::createWidget(className, parent, name);
    }
};

// Kiri's texts are in English in the source and in config.ui (what the form loader and every tr() of the page's classes
// ask Qt to translate) and are looked up in Kiri's own catalog, kiri.mo (po/ in the repository), with ki18n. One
// translator for all of it, so no text has to be wrapped twice. The context of Qt's tr() is not used (the texts are
// unique); a disambiguation (the "comment" of a text in Designer) becomes the msgctxt. A text without a translation
// answers with nothing, so Qt's own translations (button boxes, file dialogs) still apply.
// true once any text found a translation: the page is not in English (the Shortcuts tab then sorts its rows by what they are called now)
static bool s_pageTranslated = false;

class KiriTranslator : public QTranslator
{
public:
    using QTranslator::QTranslator;

    QString translate(const char *context, const char *source, const char *disambiguation, int n) const override
    {
        Q_UNUSED(context)
        Q_UNUSED(n)
        if (!source || !*source) {
            return QString();
        }
        const QString text = QString::fromUtf8(source);
        const QByteArray comment = disambiguation ? QByteArray(disambiguation) : QByteArray();
        auto lookup = [&comment](const QString &what) {
            const QByteArray utf8 = what.toUtf8();
            KLocalizedString message = comment.isEmpty() ? ki18nd("kiri", utf8.constData()) : ki18ndc("kiri", comment.constData(), utf8.constData());
            // Qt fills in %1 ... itself (tr("%1 fingers").arg(n)): each one is handed back as it is, else ki18n marks it
            // "(I18N_ARGUMENT_MISSING)"
            static const QRegularExpression placeholder(QStringLiteral("%([1-9])"));
            int highest = 0;
            for (auto it = placeholder.globalMatch(what); it.hasNext();) {
                highest = std::max(highest, it.next().captured(1).toInt());
            }
            for (int i = 1; i <= highest; ++i) {
                message = message.subs(QStringLiteral("%") + QString::number(i));
            }
            const QString result = message.toString();
            return result == what ? QString() : result;
        };
        QString translated = lookup(text);
        if (translated.isEmpty()) {
            // "Column to position 3" is the message "Column to position {}" (the 9 rows of a numbered action share it)
            static const QRegularExpression number(QStringLiteral("(?<![\\w.%#/])([1-9])(?![\\w.%/])"));
            const QRegularExpressionMatch match = number.match(text);
            if (match.hasMatch() && !number.match(text, match.capturedEnd()).hasMatch()) {
                QString general = text;
                general.replace(match.capturedStart(1), 1, QStringLiteral("{}"));
                translated = lookup(general);
                translated.replace(QStringLiteral("{}"), match.captured(1));
            }
        }
        if (!translated.isEmpty()) {
            s_pageTranslated = true;
        }
        return translated;
    }
    bool isEmpty() const override
    {
        return false;
    }
};

} // namespace

class KiriConfig : public KCModule
{
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.kde.kiri.Settings")

public:
    KiriConfig(const QString &pluginId, const QString &action, QWidget *parent)
        : KCModule(parent, KPluginMetaData())
        , m_id(pluginId)
    {
        QCoreApplication::installTranslator(new KiriTranslator(this)); // before any text is made
        widget()->installEventFilter(this); // the Show event starts the work that waits for the window
        createUi();
        QTimer::singleShot(1000, this, &KiriConfig::afterShow); // in case the window is never shown (no Show event)
        // lets the hotkey overlay show an action in a settings window that is open already
        QDBusConnection bus = QDBusConnection::sessionBus();
        if (bus.registerService(QStringLiteral("org.kde.kiri.Settings"))) {
            m_ownsService = true;
            bus.registerObject(QStringLiteral("/Settings"), this, QDBusConnection::ExportScriptableSlots);
        }
        if (!action.isEmpty()) {
            // after the window is shown, so the scroll area knows its size
            QTimer::singleShot(0, this, [this, action] {
                selectShortcut(action);
            });
        }
    }

    void load() override
    {
        KCModule::load();
        if (m_themePanel) {
            m_themePanel->load();
        }
        refreshAll();
        refreshKeyHints();
    }

    void save() override
    {
        if (m_themePanel) {
            m_themePanel->save();
        }
        const auto unbound = KeyNone::unboundBeforeSave(emptyKeyItems());
        KCModule::save();
        KeyNone::restoreNone(unbound, m_loader);
        // KConfigLoader sends no change notification: tell the effects, or they keep the old values until KWin restarts
        ReconfigureEffects::send();
        // a reset to the defaults can leave the group empty: that is deliberate, so install.sh must not bring the old settings back
        auto rc = KSharedConfig::openConfig(QStringLiteral("kwinrc"));
        rc->reparseConfiguration();
        // Shared theme colours (Glass tint, Round-Corners outline/shadow) live in other kwinrc
        // groups. Refresh those effects now that the file has been reparsed, so their colours
        // change in the same Apply as Kiri's own effects.
        ReconfigureEffects::sendExternal();
        if (rc->group(QStringLiteral("Script-") + m_id).keyList().isEmpty()) {
            SettingsBackup::clear();
        } else {
            SettingsBackup::sync();
        }
    }

    void defaults() override
    {
        buildShortcuts(); // its fields must go back to the defaults too
        KCModule::defaults();
        for (KConfigSkeletonItem *item : emptyKeyItems()) {
            if (KeyNone::isNone(item)) {
                item->setProperty(item->getDefault()); // "none" does not survive a reset
            }
        }
        refreshAll();
    }

    ~KiriConfig() override
    {
        // System Settings keeps running after the page is closed: the next page takes the name over
        if (m_ownsService) {
            QDBusConnection::sessionBus().unregisterObject(QStringLiteral("/Settings"));
            QDBusConnection::sessionBus().unregisterService(QStringLiteral("org.kde.kiri.Settings"));
        }
    }

public Q_SLOTS:
    Q_SCRIPTABLE void showShortcut(const QString &action)
    {
        static const QRegularExpression actionName(QStringLiteral("^[a-z0-9-]+$"));
        if (actionName.match(action).hasMatch()) {
            selectShortcut(action);
        }
    }

private Q_SLOTS:
    void keyChanged()
    {
        // a key typed into a field that was "none" is a key now
        if (auto *w = qobject_cast<QWidget *>(sender()); w && !KeyNone::blank(w->property("keySequence").value<QKeySequence>())) {
            const auto s = m_settings.constFind(w);
            if (s != m_settings.constEnd() && KeyNone::isNone(s->item)) {
                s->item->setProperty(s->item->getDefault());
            }
        }
        const auto it = m_keyRowOf.constFind(sender());
        if (it != m_keyRowOf.constEnd()) {
            refreshKeyRow(*it);
        }
    }

    // a widget changed: show or hide its reset button and update its page button
    void refresh()
    {
        const auto it = m_unitOf.constFind(sender());
        if (it == m_unitOf.constEnd()) {
            return;
        }
        refreshUnit(*it);
        refreshPage(m_units[*it].page);
    }

private:
    // the widgets one reset button looks after: one setting, or a row of shortcuts, or a group of radio buttons
    struct Unit
    {
        QList<QWidget *> widgets;
        QToolButton *button = nullptr;
        int page = 0;
    };
    struct Setting
    {
        Prop prop;
        KConfigSkeletonItem *item = nullptr;
    };

    void createUi()
    {
        auto *layout = new QVBoxLayout(widget());
        auto fail = [&](const QString &text) { layout->addWidget(new QLabel(text)); };

        const QString root = QStandardPaths::locate(QStandardPaths::GenericDataLocation, QStringLiteral("kwin/scripts/") + m_id, QStandardPaths::LocateDirectory);
        if (root.isEmpty()) {
            return fail(tr("Could not locate the Kiri package"));
        }
        QFile xml(root + QStringLiteral("/contents/config/main.xml"));
        QFile ui(root + QStringLiteral("/contents/ui/config.ui"));
        const QString missing = !xml.exists() ? xml.fileName() : !ui.open(QFile::ReadOnly) ? ui.fileName() : QString();
        if (!missing.isEmpty()) {
            // the usual cause: Kiri was installed from GitHub's "Source code" download or a git clone, which is not built
            return fail(tr("Could not read %1\n\nThis happens when Kiri is installed from the source code instead of a release.\n"
                           "Install kiri_<version>.tar.gz from https://github.com/SeniorMatt/kiri/releases with ./install.sh.")
                            .arg(missing));
        }

        KConfigGroup group = KSharedConfig::openConfig(QStringLiteral("kwinrc"))->group(QStringLiteral("Script-") + m_id);
        m_loader = new KConfigLoader(group, &xml, this);
        m_uiLoader = new UiLoader(this);
        m_uiLoader->clearPluginPaths();
        // The Shortcuts tab is four fifths of the page (hundreds of key fields): it is cut out of the file and built after
        // the window is shown, or when it is first needed.
        QByteArray data = ui.readAll();
        const QByteArray shortcuts = cutShortcutsTab(data);
        QBuffer buffer(&data);
        buffer.open(QIODevice::ReadOnly);
        QWidget *form = m_uiLoader->load(&buffer, widget());
        if (!form) {
            return fail(tr("Error loading the settings page: %1").arg(m_uiLoader->errorString()));
        }
        layout->addWidget(form);
        m_form = form;
        // sttm's mode editor, folded in as the Theme tab. Add it before the page arrays are sized
        // below so the reset-button and page bookkeeping cover it too.
        if (auto *themeTabs = form->findChild<QTabWidget *>()) {
            m_themePanel = new ThemePanel(this);
            themeTabs->addTab(m_themePanel->widget(), tr("Theme"));
        }
        qApp->installEventFilter(this); // the wheel guard (see eventFilter); one filter covers the widgets the editors create later too
        for (QWidget *w : form->findChildren<QWidget *>()) {
            if (isWheelGuarded(w)) {
                w->setFocusPolicy(Qt::StrongFocus);
            }
        }
        addConfig(m_loader, form);
        auto *tabs = form->findChild<QTabWidget *>();
        if (tabs) {
            m_pageUnits.resize(tabs->count());
            m_pageButtons.resize(tabs->count());
            // Wide enough for every tab to show without the tab bar's scroll arrows, and tall enough for a page to be usable.
            // Each tab scrolls inside itself; the window gets this as its minimum size (fitWindow), so the window's own
            // scroll area never has anything to scroll.
            const QMargins m = pageMargins();
            const int lines = 24;
            form->setMinimumSize(tabs->tabBar()->sizeHint().width() + m.left() + m.right(), lines * form->fontMetrics().lineSpacing());
            applyPageMargins(form);
        }
        QWidget *holder = shortcuts.isEmpty() ? nullptr : form->findChild<QWidget *>(QStringLiteral("tab_Shortcuts"));
        if (holder && holder->layout() && tabs && tabs->indexOf(holder) >= 0) {
            m_shortcutsUi = shortcuts;
            m_shortcutsHolder = holder;
            m_shortcutsTab = tabs->indexOf(holder);
            connect(tabs, &QTabWidget::currentChanged, this, [this](int index) {
                if (index == m_shortcutsTab) {
                    buildShortcuts();
                }
            });
        } else if (!shortcuts.isEmpty()) {
            return fail(tr("Error loading the settings page: %1").arg(QStringLiteral("tab_Shortcuts")));
        } else {
            m_shortcutsBuilt = true;
        }
        addResetButtons(form);
        addImportButton(form);
        addListEditors(form);
        if (m_shortcutsBuilt) {
            setupShortcuts(form);
        }
    }

    // Cuts the Shortcuts tab out of the page's XML and returns a file with only that tab (renamed, so the empty tab
    // that stays in the page keeps the name); empty when the file does not look as expected. The connection between
    // the group list and the page stack goes with it.
    static QByteArray cutShortcutsTab(QByteArray &data)
    {
        const QByteArray open = "<widget class=\"QWidget\" name=\"tab_Shortcuts\">";
        const int start = data.indexOf(open);
        if (start < 0) {
            return {};
        }
        // the end of the widget element: count <widget ...> against </widget>
        int depth = 0;
        int end = -1;
        for (int pos = start; pos < data.size();) {
            const int next = data.indexOf("<widget ", pos);
            const int close = data.indexOf("</widget>", pos);
            if (close < 0) {
                break;
            }
            if (next >= 0 && next < close) {
                ++depth;
                pos = next + 8;
            } else {
                --depth;
                pos = close + 9;
                if (depth == 0) {
                    end = pos;
                    break;
                }
            }
        }
        const int titleEnd = data.indexOf("</attribute>", start);
        if (end < 0 || titleEnd < 0 || titleEnd > end) {
            return {};
        }
        QByteArray page = data.mid(start, end - start);
        page.replace(0, open.size(), "<widget class=\"QWidget\" name=\"page_Shortcuts\">");
        const QByteArray connectionOpen = "<connection><sender>list_shortcutGroups</sender>";
        QByteArray connection;
        const int c = data.indexOf(connectionOpen);
        if (c >= 0) {
            const int ce = data.indexOf("</connection>", c);
            if (ce >= 0) {
                connection = data.mid(c, ce + 13 - c);
                data.remove(c, ce + 13 - c);
            }
        }
        // what stays: the tab with its title and an empty layout (no margins: the page has its own)
        const QByteArray placeholder = data.mid(start, titleEnd + 12 - start) + "<layout class=\"QVBoxLayout\"><property name=\"margin\"><number>0</number></property>"
                                                                                  "<property name=\"spacing\"><number>0</number></property></layout></widget>";
        data.replace(start, end - start, placeholder);
        return QByteArray("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<ui version=\"4.0\"><class>KiriShortcuts</class>") + page + "<connections>" + connection
            + "</connections></ui>";
    }

    // the Shortcuts tab: load it into the empty tab, bind its settings, add the reset buttons and the key hints
    void buildShortcuts()
    {
        if (m_shortcutsBuilt) {
            return;
        }
        m_shortcutsBuilt = true;
        QBuffer buffer(&m_shortcutsUi);
        buffer.open(QIODevice::ReadOnly);
        QWidget *page = m_uiLoader->load(&buffer, m_shortcutsHolder);
        m_shortcutsUi.clear();
        if (!page) {
            return;
        }
        static_cast<QBoxLayout *>(m_shortcutsHolder->layout())->addWidget(page);
        m_shortcutsPageLayout = page->layout();
        addConfig(m_loader, page);
        // the manager fills the new fields from the file, like the others
        addResetButtons(page);
        setupShortcuts(page);
        refreshAll();
        startWork();
        QTimer::singleShot(0, this, &KiriConfig::fitWindow);
    }

    // the margins every page has: the style's, the same on every tab
    QMargins pageMargins()
    {
        QStyle *style = widget()->style();
        return QMargins(style->pixelMetric(QStyle::PM_LayoutLeftMargin, nullptr, widget()), style->pixelMetric(QStyle::PM_LayoutTopMargin, nullptr, widget()),
                        style->pixelMetric(QStyle::PM_LayoutRightMargin, nullptr, widget()), style->pixelMetric(QStyle::PM_LayoutBottomMargin, nullptr, widget()));
    }

    void applyPageMargins(QWidget *root)
    {
        const QMargins m = pageMargins();
        const auto contents = root->findChildren<QWidget *>(QRegularExpression(QStringLiteral("^scrollContents_")));
        for (QWidget *w : contents) {
            if (!w->layout()) {
                continue;
            }
            // the lists inside the Shortcuts tab sit in the tab's margins already; they only keep clear of their scroll bar
            const bool inner = w->objectName().startsWith(QLatin1String("scrollContents_shortcuts_"));
            w->layout()->setContentsMargins(inner ? QMargins(0, 0, m.right(), 0) : m);
        }
    }

    // the window gets the form's minimum size (plus its own frame) as its own: smaller, its scroll area would show bars
    void fitWindow()
    {
        QWidget *w = widget();
        QWidget *win = w->window();
        QScrollArea *outer = nullptr;
        for (QWidget *p = w->parentWidget(); p && p != win->parentWidget() && !outer; p = p->parentWidget()) {
            outer = qobject_cast<QScrollArea *>(p);
        }
        if (!outer || win == w || !m_form) {
            return;
        }
        // a page that was never shown has all its widgets "hidden" as far as the layouts can tell and reports a tiny
        // minimum size: show every page once (no repaint happens in between), then measure
        if (auto *tabs = m_form->findChild<QTabWidget *>()) {
            const QSignalBlocker block(tabs); // the Shortcuts tab builds itself when it is really opened
            const int current = tabs->currentIndex();
            for (int i = 0; i < tabs->count(); ++i) {
                if (i != current && i != m_shortcutsTab) {
                    tabs->setCurrentIndex(i);
                }
            }
            tabs->setCurrentIndex(current);
        }
        // every page is at least as wide as its widest row (the list editors' rows), so no page scrolls sideways: the
        // window's minimum width grows to that instead
        const auto areas = m_form->findChildren<QScrollArea *>(QRegularExpression(QStringLiteral("^scroll_")));
        for (QScrollArea *area : areas) {
            if (area->objectName().startsWith(QLatin1String("scroll_shortcuts_")) || !area->widget()) {
                continue;
            }
            // the pages that were never shown are not polished yet, and their widgets report smaller hints (combo boxes
            // above all), and a hidden page keeps stale layout sizes: polish and invalidate them, then ask
            const auto inside = area->widget()->findChildren<QWidget *>();
            for (QWidget *child : inside) {
                child->ensurePolished();
                if (child->layout()) {
                    child->layout()->invalidate(); // a hidden page ignores the layout requests: its cached sizes are stale
                }
            }
            area->widget()->ensurePolished();
            if (area->widget()->layout()) {
                area->widget()->layout()->invalidate();
                area->widget()->layout()->activate();
            }
            const int bar = area->style()->pixelMetric(QStyle::PM_ScrollBarExtent, nullptr, area);
            area->setMinimumWidth(area->widget()->minimumSizeHint().width() + bar + 2 * area->frameWidth());
            area->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        }
        for (QWidget *above = m_form; above && above != win; above = above->parentWidget()) {
            if (above->layout()) {
                above->layout()->invalidate(); // the minimum widths of the pages count from here up
            }
        }
        if (auto *tabs = m_form->findChild<QTabWidget *>()) {
            for (QWidget *above = tabs; above && above != m_form; above = above->parentWidget()) {
                if (above->layout()) {
                    above->layout()->invalidate();
                }
            }
            if (tabs->currentWidget() && tabs->currentWidget()->layout()) {
                tabs->currentWidget()->layout()->invalidate();
            }
            if (auto *stack = tabs->findChild<QStackedWidget *>()) {
                stack->layout()->invalidate();
            }
        }
        // the form's own explicit minimum size (set in load) would hide the width its pages need: raise it to that
        m_form->setMinimumSize(m_form->minimumSizeHint().expandedTo(m_form->minimumSize()));
        if (w->layout()) {
            w->layout()->invalidate();
        }
        const QSize need = w->minimumSizeHint().expandedTo(m_form->minimumSize());
        w->setMinimumSize(need);
        win->setMinimumSize(need + (win->size() - outer->maximumViewportSize()));
    }

    // The rows of a category are in the order of their English names (like System Settings sorts them); in another language
    // they are sorted again by what they are called there.
    void sortShortcutRows(QWidget *root)
    {
        if (!s_pageTranslated) {
            return;
        }
        QCollator collator;
        collator.setNumericMode(true);
        collator.setCaseSensitivity(Qt::CaseInsensitive);
        const auto grids = root->findChildren<QGridLayout *>(QRegularExpression(QStringLiteral("^grid_shortcuts_")));
        for (QGridLayout *grid : grids) {
            struct Cell
            {
                QWidget *widget;
                int row, col, rowSpan, colSpan;
            };
            QMap<int, QList<Cell>> rows;
            bool simple = true;
            for (int i = 0; i < grid->count(); ++i) {
                int r, c, rs, cs;
                grid->getItemPosition(i, &r, &c, &rs, &cs);
                if (r == 0) {
                    continue; // the headings
                }
                QWidget *w = grid->itemAt(i)->widget();
                if (!w || rs != 1) {
                    simple = false;
                    break;
                }
                rows[r].append({w, r, c, rs, cs});
            }
            if (!simple || rows.size() < 2) {
                continue;
            }
            auto labelOf = [](const QList<Cell> &row) {
                for (const Cell &cell : row) {
                    if (cell.col == 0) {
                        if (auto *label = qobject_cast<QLabel *>(cell.widget)) {
                            return label->text();
                        }
                    }
                }
                return QString();
            };
            QList<int> numbers = rows.keys();
            QList<int> order = numbers;
            std::stable_sort(order.begin(), order.end(), [&](int a, int b) { return collator.compare(labelOf(rows[a]), labelOf(rows[b])) < 0; });
            for (const auto &row : std::as_const(rows)) {
                for (const Cell &cell : row) {
                    grid->removeWidget(cell.widget);
                }
            }
            for (int k = 0; k < order.size(); ++k) {
                for (const Cell &cell : rows[order[k]]) {
                    grid->addWidget(cell.widget, numbers[k], cell.col, cell.rowSpan, cell.colSpan);
                }
            }
        }
    }

    void setupShortcuts(QWidget *root)
    {
        {
            const QMargins m = pageMargins();
            if (auto *holder = m_shortcutsHolder ? m_shortcutsHolder->layout() : nullptr) {
                holder->setContentsMargins(0, 0, 0, 0);
            }
            if (root->layout()) {
                root->layout()->setContentsMargins(m);
            }
            applyPageMargins(root);
            // the lists take the height the window has, they do not ask for a tall page (that would make the window's own scroll area scroll)
            // the category list looks like the page around it (no white block next to the grey list)
            if (auto *categories = root->findChild<QListWidget *>(QStringLiteral("list_shortcutGroups"))) {
                categories->setFrameShape(QFrame::NoFrame);
                categories->viewport()->setBackgroundRole(QPalette::Window);
                // wide enough for the longest category name of the language, so it never needs a horizontal scroll bar
                int widest = 0;
                for (int i = 0; i < categories->count(); ++i) {
                    widest = std::max(widest, categories->fontMetrics().horizontalAdvance(categories->item(i)->text()));
                }
                categories->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
                categories->setMinimumWidth(widest + 28 + categories->style()->pixelMetric(QStyle::PM_ScrollBarExtent, nullptr, categories));
            }
            sortShortcutRows(root);
            // room for the longest action names on one line
            const auto grids = root->findChildren<QGridLayout *>(QRegularExpression(QStringLiteral("^grid_shortcuts_")));
            for (QGridLayout *grid : grids) {
                grid->setColumnMinimumWidth(0, 34 * root->fontMetrics().averageCharWidth());
            }
            for (const char *name : {"stack_shortcuts", "list_shortcutGroups"}) {
                if (auto *list = root->findChild<QWidget *>(QString::fromLatin1(name))) {
                    QSizePolicy policy = list->sizePolicy();
                    policy.setVerticalPolicy(QSizePolicy::Ignored);
                    list->setSizePolicy(policy);
                }
            }
        }
        addShortcutHints(root);
        addOverlayControls(root);
        m_active = activeKeys();
        m_activeStale = false;
        setupSearch(root);
    }

    struct KeyRow;

    // ---- search over every category, like System Settings' Shortcuts page: the rows that match move into one list
    // under a heading with their category, and go back when the search is cleared
    struct MovedWidget
    {
        QWidget *widget;
        QGridLayout *grid;
        int row, col, rowSpan, colSpan;
    };

    void setupSearch(QWidget *root)
    {
        m_search = root->findChild<QLineEdit *>(QStringLiteral("edit_shortcutSearch"));
        auto *stack = root->findChild<QStackedWidget *>(QStringLiteral("stack_shortcuts"));
        auto *groups = root->findChild<QListWidget *>(QStringLiteral("list_shortcutGroups"));
        if (!m_search || !stack || !groups || !stack->parentWidget()) {
            return;
        }
        auto *box = qobject_cast<QBoxLayout *>(layoutOf(stack->parentWidget()->layout(), stack));
        if (!box) {
            return;
        }
        m_searchTimer = new QTimer(this);
        m_searchTimer->setSingleShot(true);
        m_searchTimer->setInterval(120);
        connect(m_searchTimer, &QTimer::timeout, this, [this] { applySearch(); });
        connect(m_search, &QLineEdit::textChanged, this, [this](const QString &text) {
            if (text.trimmed().isEmpty()) {
                m_searchTimer->stop();
                applySearch();
            } else {
                m_searchTimer->start();
            }
        });
        // picking a category ends the search
        auto endSearch = [this] { m_search->clear(); };
        connect(groups, &QListWidget::currentRowChanged, this, endSearch);
        connect(groups, &QListWidget::itemClicked, this, endSearch);
        // Ctrl+F in the tab goes to the search field
        auto *find = new QShortcut(QKeySequence::Find, m_shortcutsHolder ? m_shortcutsHolder : root);
        find->setContext(Qt::WidgetWithChildrenShortcut);
        connect(find, &QShortcut::activated, this, [this] {
            m_search->setFocus();
            m_search->selectAll();
        });

        m_results = new QScrollArea;
        m_results->setFrameShape(QFrame::NoFrame);
        m_results->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        m_results->setWidgetResizable(true);
        auto *content = new QWidget;
        auto *outer = new QVBoxLayout(content);
        outer->setContentsMargins(0, 0, pageMargins().right(), 0);
        m_resultsGrid = new QGridLayout;
        m_resultsGrid->setVerticalSpacing(2);
        outer->addLayout(m_resultsGrid);
        outer->addStretch();
        m_results->setWidget(content);
        m_results->hide();
        box->addWidget(m_results);
        // the same column widths as the pages
        if (!m_keyRows.isEmpty()) {
            QGridLayout *first = m_keyRows.first().grid;
            for (int col = 0; col < 6; ++col) {
                m_resultsGrid->setColumnStretch(col, first->columnStretch(col));
                m_resultsGrid->setColumnMinimumWidth(col, first->columnMinimumWidth(col));
            }
        }
    }

    void endSearchView()
    {
        for (int i = m_moved.size() - 1; i >= 0; --i) {
            const MovedWidget &m = m_moved[i];
            m_resultsGrid->removeWidget(m.widget);
            m.grid->addWidget(m.widget, m.row, m.col, m.rowSpan, m.colSpan);
        }
        m_moved.clear();
        qDeleteAll(m_resultsExtras);
        m_resultsExtras.clear();
    }

    // the keys a row has now (its own, or the ones System Settings has), normalised: "meta+r"
    QStringList searchKeys(const KeyRow &row)
    {
        QStringList keys;
        for (int slot = 0; slot < 2; ++slot) {
            const QKeySequence own = row.field[slot]->property("keySequence").value<QKeySequence>();
            const QString key = own.isEmpty() ? m_active.value(row.action).value(slot) : own.toString(QKeySequence::PortableText);
            if (!key.isEmpty()) {
                keys << QKeySequence::fromString(key, QKeySequence::PortableText).toString(QKeySequence::PortableText).toLower();
            }
        }
        return keys;
    }

    // a word with a "+" is a key ("Meta+R"): it must be one of the row's keys as a whole (not Meta+Right); any other
    // word is looked for in the name, the category and the keys
    bool searchMatches(const KeyRow &row, const QListWidget *groups, const QStringList &words)
    {
        const QStringList keys = searchKeys(row);
        const QString text = ((row.name ? row.name->text() : QString()) + QLatin1Char(' ') + (groups->item(row.page) ? groups->item(row.page)->text() : QString())
                              + QLatin1Char(' ') + keys.join(QLatin1Char(' '))).toLower();
        for (const QString &word : words) {
            if (word.size() > 1 && word.contains(QLatin1Char('+')) && !word.startsWith(QLatin1Char('+'))) {
                const QString key = QKeySequence::fromString(word, QKeySequence::PortableText).toString(QKeySequence::PortableText).toLower();
                if (key.isEmpty() ? !keys.contains(word) : !keys.contains(key)) {
                    return false;
                }
            } else if (!text.contains(word)) {
                return false;
            }
        }
        return true;
    }

    void applySearch()
    {
        auto *groups = m_form->findChild<QListWidget *>(QStringLiteral("list_shortcutGroups"));
        auto *stack = m_form->findChild<QStackedWidget *>(QStringLiteral("stack_shortcuts"));
        if (!m_search || !m_results || !groups || !stack) {
            return;
        }
        endSearchView();
        const QStringList words = m_search->text().toLower().split(QRegularExpression(QStringLiteral("\\s+")), Qt::SkipEmptyParts);
        if (words.isEmpty()) {
            m_searching = false;
            m_results->hide();
            stack->show();
            if (QListWidgetItem *item = groups->item(groups->currentRow())) {
                item->setSelected(true);
            }
            return;
        }
        if (m_activeStale) {
            m_activeStale = false;
            m_active = activeKeys();
        }
        m_searching = true;
        groups->clearSelection(); // no category is shown
        stack->hide();
        m_results->show();
        QList<int> order;
        for (int i = 0; i < m_keyRows.size(); ++i) {
            order << i;
        }
        std::sort(order.begin(), order.end(), [this](int a, int b) {
            return m_keyRows[a].page != m_keyRows[b].page ? m_keyRows[a].page < m_keyRows[b].page : m_keyRows[a].gridRow < m_keyRows[b].gridRow;
        });
        constexpr int MaxHits = 80;
        int hits = 0;
        int shown = 0;
        int page = -1;
        int target = 0;
        for (int i : std::as_const(order)) {
            const KeyRow &row = m_keyRows[i];
            if (!searchMatches(row, groups, words)) {
                continue;
            }
            ++hits;
            if (shown >= MaxHits) {
                continue;
            }
            ++shown;
            if (row.page != page) {
                page = row.page;
                auto *heading = new QLabel(groups->item(page) ? groups->item(page)->text() : QString());
                QFont font = heading->font();
                font.setBold(true);
                heading->setFont(font);
                heading->setContentsMargins(0, target == 0 ? 0 : 10, 0, 2);
                m_resultsGrid->addWidget(heading, target++, 0, 1, 6);
                m_resultsExtras << heading;
            }
            for (int col = 0; col < 6; ++col) {
                QLayoutItem *item = row.grid->itemAtPosition(row.gridRow, col);
                if (!item || !item->widget()) {
                    continue;
                }
                int r, c, rs, cs;
                row.grid->getItemPosition(row.grid->indexOf(item->widget()), &r, &c, &rs, &cs);
                if (c != col) {
                    continue;
                }
                QWidget *w = item->widget();
                m_moved.append({w, row.grid, r, c, rs, cs});
                row.grid->removeWidget(w);
                m_resultsGrid->addWidget(w, target, c, rs, cs);
                if (col != 3) {
                    w->setVisible(true);
                }
            }
            ++target;
        }
        QString note;
        if (hits == 0) {
            note = tr("No shortcut matches");
        } else if (hits > shown) {
            note = tr("%1 more matches, type more to narrow them down").arg(hits - shown);
        }
        if (!note.isEmpty()) {
            auto *label = new QLabel(note);
            label->setEnabled(false);
            label->setContentsMargins(0, 10, 0, 0);
            m_resultsGrid->addWidget(label, target++, 0, 1, 6);
            m_resultsExtras << label;
        }
    }

    // leaves the search so a row can be shown in its own page
    void clearSearch()
    {
        if (m_search && !m_search->text().isEmpty()) {
            m_search->clear();
        }
    }

    // The hotkey overlay's check boxes (the last column of the Shortcuts tab, and the Programs page) are
    // another view of the setting hotkeyOverlayEntries, a JSON object kept in a hidden text field: an action or a
    // program's .desktop file -> a title (shown with it), true (shown) or null (hidden); a missing one is shown or
    // not as niri's list says (`isDefault`). The setting is read and written like any other, so the niri import,
    // "Restore Defaults" and Apply keep working.
    struct OverlayRow
    {
        QString id;
        bool isDefault = false;
        QCheckBox *show = nullptr;
    };

    QJsonObject overlayEntries() const
    {
        const QJsonDocument doc = QJsonDocument::fromJson(m_overlayEntries->toPlainText().toUtf8());
        return doc.isObject() ? doc.object() : QJsonObject();
    }

    void refreshOverlay()
    {
        if (m_overlaySync) {
            return;
        }
        m_overlaySync = true;
        const QJsonObject entries = overlayEntries();
        for (const OverlayRow &row : std::as_const(m_overlayRows)) {
            const QJsonValue value = entries.value(row.id);
            const bool shown = value.isUndefined() ? row.isDefault : value.isBool() ? value.toBool() : !value.isNull();
            row.show->setChecked(shown);
        }
        m_overlaySync = false;
    }

    void overlayRowChanged(int index)
    {
        if (m_overlaySync) {
            return;
        }
        const OverlayRow &row = m_overlayRows.at(index);
        QJsonObject entries = overlayEntries();
        const QJsonValue old = entries.value(row.id);
        if (!row.show->isChecked()) {
            // hidden; a title stays in the setting only while the row is shown
            if (row.isDefault || !old.isUndefined()) {
                entries.insert(row.id, QJsonValue::Null);
            }
        } else if (!old.isString()) {
            // shown: niri's list shows it by itself, anything else needs an entry; a title already there is kept
            if (row.isDefault) {
                entries.remove(row.id);
            } else {
                entries.insert(row.id, true);
            }
        }
        m_overlaySync = true;
        m_overlayEntries->setPlainText(entries.isEmpty() ? QString() : QString::fromUtf8(QJsonDocument(entries).toJson(QJsonDocument::Compact)));
        m_overlaySync = false;
    }

    void addOverlayRow(const QString &id, bool isDefault, QCheckBox *show)
    {
        const int index = m_overlayRows.size();
        m_overlayRows.append({id, isDefault, show});
        connect(show, &QCheckBox::toggled, this, [this, index] { overlayRowChanged(index); });
    }

    // programs that have a shortcut in System Settings (kglobalshortcutsrc: a group per .desktop file with "_launch").
    // Asking kglobalacceld takes a while, so it happens in the background after the window is shown, and the page is
    // added to the list when it is ready.
    struct Program
    {
        QString id, name, key;
    };

    // one step of the background job; true when it did something and has more to do right now
    bool programsStep()
    {
        switch (m_progStage) {
        case 0: {
            if (!m_shortcutsBuilt) {
                return false;
            }
            if (!m_form || !m_form->findChild<QListWidget *>(QStringLiteral("list_shortcutGroups")) || !m_form->findChild<QStackedWidget *>(QStringLiteral("stack_shortcuts"))) {
                m_progStage = 4;
                return false;
            }
            m_progStage = 1;
            auto *watcher = new QDBusPendingCallWatcher(QDBusConnection::sessionBus().asyncCall(QDBusMessage::createMethodCall(QStringLiteral("org.kde.kglobalaccel"), QStringLiteral("/kglobalaccel"),
                                                                                                                              QStringLiteral("org.kde.KGlobalAccel"), QStringLiteral("allComponents"))),
                                                        this);
            connect(watcher, &QDBusPendingCallWatcher::finished, this, [this](QDBusPendingCallWatcher *w) {
                w->deleteLater();
                const QDBusPendingReply<QList<QDBusObjectPath>> reply = *w;
                // a component's path is its name with every other character turned into "_": only .desktop files matter here
                QList<QDBusObjectPath> wanted;
                if (reply.isValid()) {
                    const QList<QDBusObjectPath> paths = reply.value();
                    for (const QDBusObjectPath &path : paths) {
                        if (path.path().endsWith(QLatin1String("_desktop"))) {
                            wanted << path;
                        }
                    }
                }
                m_progPending = wanted.size();
                m_progStage = wanted.isEmpty() ? 4 : 2;
                for (const QDBusObjectPath &path : std::as_const(wanted)) {
                    auto *props = new QDBusPendingCallWatcher(QDBusConnection::sessionBus().asyncCall(QDBusMessage::createMethodCall(QStringLiteral("org.kde.kglobalaccel"), path.path(),
                                                                                                                                    QStringLiteral("org.freedesktop.DBus.Properties"), QStringLiteral("GetAll"))
                                                                                                      << QStringLiteral("org.kde.kglobalaccel.Component")),
                                                              this);
                    connect(props, &QDBusPendingCallWatcher::finished, this, [this](QDBusPendingCallWatcher *pw) {
                        pw->deleteLater();
                        const QDBusPendingReply<QVariantMap> got = *pw;
                        if (got.isValid()) {
                            const QVariantMap map = got.value();
                            const QString id = map.value(QStringLiteral("uniqueName")).toString();
                            if (id.endsWith(QLatin1String(".desktop")) && id != QLatin1String("kiri-mode.desktop")) {
                                m_progCandidates.append({id, map.value(QStringLiteral("friendlyName")).toString(), QString()});
                            }
                        }
                        if (--m_progPending == 0) {
                            m_progStage = 3;
                            scheduleWork();
                        }
                    });
                }
            });
            return false;
        }
        case 3: {
            if (m_progIndex < m_progCandidates.size()) {
                Program program = m_progCandidates.at(m_progIndex++);
                const auto keys = KGlobalAccel::self()->globalShortcut(program.id, QStringLiteral("_launch"));
                if (!keys.isEmpty() && !keys.first().isEmpty()) {
                    program.key = keys.first().toString(QKeySequence::PortableText);
                    if (program.name.isEmpty()) {
                        program.name = program.id;
                    }
                    m_programs.append(program);
                }
                return true;
            }
            m_progStage = 4;
            addProgramsPage();
            return false;
        }
        default:
            return false; // 1, 2: waiting for kglobalacceld's answers; 4: done
        }
    }

    void addProgramsPage()
    {
        auto *groups = m_form->findChild<QListWidget *>(QStringLiteral("list_shortcutGroups"));
        auto *stack = m_form->findChild<QStackedWidget *>(QStringLiteral("stack_shortcuts"));
        QList<Program> programs = m_programs;
        std::sort(programs.begin(), programs.end(), [](const Program &a, const Program &b) { return a.name.localeAwareCompare(b.name) < 0; });
        if (programs.isEmpty() || !groups || !stack) {
            return;
        }

        auto *page = new QWidget;
        auto *outer = new QVBoxLayout(page);
        outer->setContentsMargins(0, 0, pageMargins().right(), 0);
        auto *note = new QLabel(tr("Programs with a shortcut in System Settings. The hotkey overlay lists the ones with a Meta key as \"Spawn <name>\"; tick or untick one to change that."));
        note->setWordWrap(true);
        outer->addWidget(note);
        auto *grid = new QGridLayout;
        grid->setVerticalSpacing(2);
        grid->addWidget(new QLabel(tr("Program")), 0, 0);
        grid->addWidget(new QLabel(tr("Shortcut")), 0, 1);
        auto *header = new QLabel(tr("Overlay"));
        header->setToolTip(tr("Show in the hotkey overlay (Meta+Shift+/)"));
        grid->addWidget(header, 0, 2, Qt::AlignHCenter);
        int row = 1;
        for (const Program &program : std::as_const(programs)) {
            grid->addWidget(new QLabel(program.name), row, 0);
            auto *key = new QLabel(QKeySequence(program.key, QKeySequence::PortableText).toString(QKeySequence::NativeText));
            key->setEnabled(false);
            grid->addWidget(key, row, 1);
            auto *show = new QCheckBox;
            show->setToolTip(tr("Show in the hotkey overlay (Meta+Shift+/)"));
            grid->addWidget(show, row, 2, Qt::AlignHCenter);
            addOverlayRow(program.id, program.key.contains(QLatin1String("Meta")), show);
            ++row;
        }
        grid->setColumnStretch(3, 1);
        outer->addLayout(grid);
        outer->addStretch();
        auto *scroll = new QScrollArea;
        scroll->setFrameShape(QFrame::NoFrame);
        scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        scroll->setWidgetResizable(true);
        scroll->setWidget(page);
        groups->addItem(tr("Programs"));
        stack->addWidget(scroll);
        refreshOverlay();
    }

    void addOverlayControls(QWidget *root)
    {
        m_overlayEntries = root->findChild<QPlainTextEdit *>(QStringLiteral("kcfg_hotkeyOverlayEntries"));
        if (!m_overlayEntries) {
            return;
        }
        const auto boxes = root->findChildren<QCheckBox *>(QRegularExpression(QStringLiteral("^overlayShow_")));
        for (QCheckBox *show : boxes) {
            addOverlayRow(show->objectName().mid(12).replace(QLatin1Char('_'), QLatin1Char('-')), show->property("overlayDefault").toBool(), show);
        }
        connect(m_overlayEntries, &QPlainTextEdit::textChanged, this, [this] { refreshOverlay(); });
        refreshOverlay();
        fitShortcutPages(root);
    }

    // the grids shrink to the page (long names and warnings wrap), so they never need a horizontal scroll bar
    void fitShortcutPages(QWidget *form)
    {
        const auto areas = form->findChildren<QScrollArea *>();
        for (QScrollArea *area : areas) {
            if (area->objectName().startsWith(QLatin1String("scroll_shortcuts_")) || area->parentWidget() == form->findChild<QStackedWidget *>(QStringLiteral("stack_shortcuts"))) {
                area->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
            }
        }
    }

    // opened from the hotkey overlay: the Shortcuts tab, on the row of `action`, its key field focused
    void selectShortcut(const QString &action)
    {
        buildShortcuts();
        clearSearch();
        QString key = action;
        key.replace(QLatin1Char('-'), QLatin1Char('_'));
        auto *field = widget()->findChild<QWidget *>(QStringLiteral("kcfg_key1_") + key);
        auto *tabs = widget()->findChild<QTabWidget *>(QStringLiteral("tabContainer"));
        auto *groups = widget()->findChild<QListWidget *>(QStringLiteral("list_shortcutGroups"));
        auto *stack = widget()->findChild<QStackedWidget *>(QStringLiteral("stack_shortcuts"));
        if (!field || !tabs || !groups || !stack) {
            return;
        }
        if (auto *tab = widget()->findChild<QWidget *>(QStringLiteral("tab_Shortcuts"))) {
            tabs->setCurrentWidget(tab);
        }
        for (int i = 0; i < stack->count(); ++i) {
            if (stack->widget(i)->isAncestorOf(field)) {
                groups->setCurrentRow(i);
                if (auto *scroll = stack->widget(i)->findChild<QScrollArea *>()) {
                    scroll->ensureWidgetVisible(field);
                }
                break;
            }
        }
        field->setFocus(Qt::OtherFocusReason);
    }

    // The list settings' text boxes get visual editors (the kcfg_ text box stays the setting; an editor only rewrites its
    // text). Every text setting has one except the niri config paste.
    void addListEditors(QWidget *form)
    {
        swapInEditor(form, "gestureBinds", [](QPlainTextEdit *text) { return new KiriGestureEditor::Editor(text); });
        swapInEditor(form, "windowRules", [](QPlainTextEdit *text) { return KiriWindowRules::create(text); });
        swapInEditor(form, "desktopLayouts", [](QPlainTextEdit *text) { return KiriOverrides::create(text, false); });
        swapInEditor(form, "outputOverrides", [](QPlainTextEdit *text) { return KiriOverrides::create(text, true); });
        swapInEditor(form, "pointerBinds", [](QPlainTextEdit *text) { return new KiriPointerEditor::Editor(text); });
        swapInEditor(form, "floatClasses", [](QPlainTextEdit *text) {
            return new KiriRuleEditors::ClassListEditor(text, QCoreApplication::translate("KiriRuleEditors", "Windows of these classes are never tiled."));
        });
        swapInEditor(form, "tileClasses", [](QPlainTextEdit *text) {
            return new KiriRuleEditors::ClassListEditor(text, QCoreApplication::translate("KiriRuleEditors", "Windows of these classes are always tiled."));
        });
        swapInEditor(form, "columnWidthRules", [](QPlainTextEdit *text) { return new KiriRuleEditors::ColumnWidthEditor(text); });
        swapInLineEditor(form, "namedDesktops", [](QLineEdit *text) {
            return new KiriRuleEditors::NameListEditor(text, QCoreApplication::translate("KiriRuleEditors", "Desktops that always exist, at the top, in this order."), true);
        });
        swapInLineEditor(form, "desktopBindNames", [](QLineEdit *text) {
            return new KiriRuleEditors::NameListEditor(text, QCoreApplication::translate("KiriRuleEditors", "The first name is what \"Desktop: focus named 1\" goes to, the second is for 2, and so on."), true);
        });
        swapInLineEditor(form, "animWindowOpen", [](QLineEdit *text) { return new KiriAnimEditor::Editor(text, QStringLiteral("ease-out-expo 150")); });
        swapInLineEditor(form, "animWindowClose", [](QLineEdit *text) { return new KiriAnimEditor::Editor(text, QStringLiteral("ease-out-quad 150")); });
        swapInLineEditor(form, "animWindowMovement", [](QLineEdit *text) { return new KiriAnimEditor::Editor(text, QStringLiteral("spring 1 800 0.0001")); });
        swapInLineEditor(form, "animWindowResize", [](QLineEdit *text) { return new KiriAnimEditor::Editor(text, QStringLiteral("spring 1 800 0.0001")); });
        swapInLineEditor(form, "animOverlayOpen", [](QLineEdit *text) { return new KiriAnimEditor::Editor(text, QStringLiteral("ease-out-expo 150")); });
        swapInLineEditor(form, "animOverlayClose", [](QLineEdit *text) { return new KiriAnimEditor::Editor(text, QStringLiteral("ease-out-quad 150")); });
        swapInLineEditor(form, "animOverlayMovement", [](QLineEdit *text) { return new KiriAnimEditor::Editor(text, QStringLiteral("spring 1 800 0.0001")); });
        swapInLineEditor(form, "animOverlayResize", [](QLineEdit *text) { return new KiriAnimEditor::Editor(text, QStringLiteral("spring 1 800 0.0001")); });
        swapInLineEditor(form, "animHorizontalViewMovement", [](QLineEdit *text) { return new KiriAnimEditor::Editor(text, QStringLiteral("spring 1 800 0.0001")); });
        swapInLineEditor(form, "animWorkspaceSwitch", [](QLineEdit *text) { return new KiriAnimEditor::Editor(text, QStringLiteral("spring 1 1000 0.0001")); });
        swapInLineEditor(form, "animOverviewOpenClose", [](QLineEdit *text) { return new KiriAnimEditor::Editor(text, QStringLiteral("spring 1 800 0.0001")); });
        // more editors: one swapInEditor line each
    }

    // puts `make(text)` where the text box of `name` was; the editor takes the text box in (hidden) and owns it
    void swapInEditor(QWidget *form, const char *name, const std::function<QWidget *(QPlainTextEdit *)> &make)
    {
        swapInWidget<QPlainTextEdit>(form, name, [&make](QWidget *w) { return make(static_cast<QPlainTextEdit *>(w)); });
    }

    // the same for a single-line setting
    void swapInLineEditor(QWidget *form, const char *name, const std::function<QWidget *(QLineEdit *)> &make)
    {
        swapInWidget<QLineEdit>(form, name, [&make](QWidget *w) { return make(static_cast<QLineEdit *>(w)); });
    }

    template<class W>
    void swapInWidget(QWidget *form, const char *name, const std::function<QWidget *(QWidget *)> &make)
    {
        W *text = form->findChild<W *>(QStringLiteral("kcfg_") + QLatin1String(name));
        QLayout *where = text && text->parentWidget() ? layoutOf(text->parentWidget()->layout(), text) : nullptr;
        QWidget *editor = nullptr;
        if (auto *grid = qobject_cast<QGridLayout *>(where)) {
            int row, col, rowSpan, colSpan;
            grid->getItemPosition(grid->indexOf(text), &row, &col, &rowSpan, &colSpan);
            grid->removeWidget(text);
            editor = make(text);
            grid->addWidget(editor, row, col, rowSpan, colSpan);
        } else if (auto *box = qobject_cast<QBoxLayout *>(where)) {
            const int index = box->indexOf(text);
            box->removeWidget(text);
            editor = make(text);
            box->insertWidget(index, editor);
        } else if (auto *formLayout = qobject_cast<QFormLayout *>(where)) {
            int row;
            QFormLayout::ItemRole role;
            formLayout->getWidgetPosition(text, &row, &role);
            const QFormLayout::TakeRowResult taken = formLayout->takeRow(text);
            editor = make(text);
            if (taken.labelItem && taken.labelItem->widget()) {
                formLayout->insertRow(row, taken.labelItem->widget(), editor);
                delete taken.labelItem;
            } else {
                formLayout->insertRow(row, editor);
            }
            delete taken.fieldItem;
        }
        if (!editor) {
            return;
        }
        // take the button out first: inserting into the hash can move its nodes, so an iterator into it would dangle
        if (QToolButton *button = m_anchors.take(text)) {
            m_anchors.insert(editor, button);
            editor->installEventFilter(this);
            text->setProperty("kiriAnchor", QVariant::fromValue<QWidget *>(editor));
            place(editor, button);
        }
    }

    // "Import niri config..." under the paste box: converts a niri config.kdl with niri2kiri --json and puts the
    // result into the widgets (Apply or OK saves, like any other change)
    void addImportButton(QWidget *form)
    {
        QWidget *anchor = form->findChild<QWidget *>(QStringLiteral("kcfg_niriConfigEnabled"));
        auto *grid = anchor && anchor->parentWidget() ? qobject_cast<QFormLayout *>(anchor->parentWidget()->layout()) : nullptr;
        if (!grid) {
            return;
        }
        auto *button = new QPushButton(QIcon::fromTheme(QStringLiteral("document-import")), tr("Import niri config..."));
        button->setToolTip(tr("Convert a niri config.kdl into this dialog's settings, shortcuts and window rules, once. "
                              "Nothing is saved until you press Apply. Things Kiri has no use for are listed afterwards."));
        grid->addRow(button);
        connect(button, &QPushButton::clicked, this, [this, form] {
            importNiri(form);
        });
    }

    static QString findConverter()
    {
        for (const char *name : {"niri2kiri", "niri2kiri.py"}) {
            const QString found = QStandardPaths::findExecutable(QString::fromLatin1(name));
            if (!found.isEmpty()) {
                return found;
            }
        }
        const QStringList dirs{QDir::homePath() + QStringLiteral("/.local/bin"), QDir::homePath() + QStringLiteral("/bin"), QStringLiteral("/usr/local/bin"), QStringLiteral("/usr/bin")};
        for (const QString &dir : dirs) {
            for (const char *name : {"niri2kiri", "niri2kiri.py"}) {
                const QFileInfo info(dir + QLatin1Char('/') + QLatin1String(name));
                if (info.isExecutable()) {
                    return info.filePath();
                }
            }
        }
        return {};
    }

    void importNiri(QWidget *form)
    {
        buildShortcuts();
        QWidget *box = form->window();
        const QString tool = findConverter();
        if (tool.isEmpty()) {
            QMessageBox::warning(box, tr("Import niri config"),
                                 tr("The converter niri2kiri was not found. It is installed by Kiri's install.sh (as ~/.local/bin/niri2kiri); "
                                    "run ./install.sh again from the release, or copy tools/niri2kiri.py to ~/.local/bin/niri2kiri."));
            return;
        }
        auto *paste = form->findChild<QPlainTextEdit *>(QStringLiteral("kcfg_niriConfig"));
        QString file;
        QTemporaryFile temp;
        if (paste && !paste->toPlainText().trimmed().isEmpty()
            && QMessageBox::question(box, tr("Import niri config"), tr("Import the config pasted in the box below (Yes), or choose a file (No)?")) == QMessageBox::Yes) {
            if (!temp.open()) {
                return;
            }
            temp.write(paste->toPlainText().toUtf8());
            temp.flush();
            file = temp.fileName();
        } else {
            const QString start = QDir::homePath() + QStringLiteral("/.config/niri/config.kdl");
            file = QFileDialog::getOpenFileName(box, tr("Choose a niri config"), QFileInfo::exists(start) ? start : QDir::homePath() + QStringLiteral("/.config/niri"),
                                                tr("niri config (*.kdl);;All files (*)"));
            if (file.isEmpty()) {
                return;
            }
        }
        QProcess proc;
        proc.start(tool, {QStringLiteral("--json"), file});
        if (!proc.waitForFinished(30000) || proc.exitStatus() != QProcess::NormalExit || proc.exitCode() != 0) {
            QMessageBox::warning(box, tr("Import niri config"), tr("niri2kiri failed:\n%1").arg(QString::fromUtf8(proc.readAllStandardError()).left(1500)));
            return;
        }
        QJsonParseError err;
        const QJsonObject json = QJsonDocument::fromJson(proc.readAllStandardOutput(), &err).object();
        if (!json.contains(QStringLiteral("settings"))) {
            QMessageBox::warning(box, tr("Import niri config"), tr("niri2kiri printed something unexpected (%1).").arg(err.errorString()));
            return;
        }

        QHash<QString, QWidget *> byKey;
        for (auto it = m_settings.constBegin(); it != m_settings.constEnd(); ++it) {
            byKey.insert(it.key()->objectName().mid(5), const_cast<QWidget *>(it.key()));
        }
        int changed = 0, same = 0, keys = 0;
        QStringList noWidget;
        auto put = [&](const QString &key, const QJsonValue &value, bool isKey) {
            QWidget *w = byKey.value(key);
            if (!w) {
                noWidget << key;
                return;
            }
            const Setting &s = m_settings[w];
            const QByteArray prop = s.prop.name;
            const QVariant old = w->property(prop.constData());
            QVariant now;
            if (old.metaType().id() == QMetaType::QKeySequence) {
                now = QVariant::fromValue(QKeySequence(value.toString(), QKeySequence::PortableText));
            } else if (auto *combo = qobject_cast<QComboBox *>(w)) {
                int index = combo->findData(value.toVariant());
                if (index < 0) {
                    index = combo->findText(value.toVariant().toString(), Qt::MatchFixedString);
                }
                if (index < 0) {
                    noWidget << key;
                    return;
                }
                now = index;
            } else if (qobject_cast<QRadioButton *>(w)) {
                if (!value.toBool()) {
                    return; // radio buttons are switched on, never off: the group does the rest
                }
                now = true;
            } else if (value.isBool()) {
                now = value.toBool();
            } else if (value.isDouble()) {
                now = old.metaType().id() == QMetaType::Double ? QVariant(value.toDouble()) : QVariant(int(std::lround(value.toDouble())));
            } else {
                now = value.toVariant().toString();
            }
            if (sameValue(old, now) || (old.metaType().id() == QMetaType::QKeySequence && old.value<QKeySequence>() == now.value<QKeySequence>())) {
                ++same;
            } else {
                w->setProperty(prop.constData(), now);
                ++changed;
            }
            keys += isKey;
        };
        const QJsonObject settings = json[QStringLiteral("settings")].toObject();
        for (auto it = settings.constBegin(); it != settings.constEnd(); ++it) {
            put(it.key(), it.value(), false);
        }
        const QJsonObject keyFields = json[QStringLiteral("keyFields")].toObject();
        for (auto it = keyFields.constBegin(); it != keyFields.constEnd(); ++it) {
            put(it.key(), it.value(), true);
        }
        // the converted values are real settings now: stop the in-memory overlay from applying the text again
        if (auto *enabled = form->findChild<QCheckBox *>(QStringLiteral("kcfg_niriConfigEnabled"))) {
            enabled->setChecked(false);
        }
        refreshAll();
        setNeedsSave(true);

        int spawns = 0;
        QStringList skipped;
        for (const QJsonValue &v : json[QStringLiteral("skipped")].toArray()) {
            const QString line = v.toString();
            if (line.contains(QLatin1String("starts a program"))) {
                ++spawns;
            } else {
                skipped << translateSkipped(line);
            }
        }
        QString text = tr("Filled in %1 settings and %2 shortcut keys in this dialog (%3 of them already had that value). Press Apply to save them.")
                           .arg(changed + same - keys).arg(keys).arg(same);
        if (spawns) {
            text += tr("\n\n%1 binds that start programs were not imported. To turn them into Plasma shortcuts, run: niri2kiri --apply <your config.kdl>").arg(spawns);
        }
        text += tr("\n\nSkipped: %1 things Kiri has no use for (details below).").arg(skipped.size() + noWidget.size());
        text += tr("\n\n\"Use this niri config\" was switched off, so the pasted text no longer overrides your settings.");
        QMessageBox done(QMessageBox::Information, tr("Import niri config"), text, QMessageBox::Ok, box);
        QStringList detail = skipped;
        for (const QString &k : std::as_const(noWidget)) {
            detail << tr("%1: no setting on this page").arg(k);
        }
        done.setDetailedText(detail.join(QLatin1Char('\n')));
        done.exec();
    }

    // niri2kiri lists, in English, what it could not use: "<what>: <reason>". The reasons are a fixed set (tools/niri2kiri.py,
    // tr_noop), so a line is shown with its reason translated; the program reads the English lines (it counts the binds that
    // start programs in them). The niri words in the first part stay as they are.
    static QString translateSkipped(const QString &line)
    {
        auto translated = [](const QString &text) {
            const QByteArray utf8 = text.toUtf8();
            const QString result = QCoreApplication::translate("KiriConfig", utf8.constData());
            return result == text ? QString() : result;
        };
        QString whole = translated(line);
        if (!whole.isEmpty()) {
            return whole;
        }
        static const QRegularExpression slotsRule(QStringLiteral("^(.*: )focus=false only for numbers up to (\\d+)$"));
        static const QRegularExpression sizes(QStringLiteral("^(.*: )more than (\\d+) different sizes$"));
        QRegularExpressionMatch match = slotsRule.match(line);
        if (match.hasMatch()) {
            return match.captured(1) + tr("focus=false only for numbers up to %1").arg(match.captured(2));
        }
        match = sizes.match(line);
        if (match.hasMatch()) {
            return match.captured(1) + tr("more than %1 different sizes").arg(match.captured(2));
        }
        for (int at = line.indexOf(QLatin1String(": ")); at >= 0; at = line.indexOf(QLatin1String(": "), at + 2)) {
            const QString reason = translated(line.mid(at + 2));
            if (!reason.isEmpty()) {
                return line.left(at + 2) + reason;
            }
        }
        return line;
    }

    // Shortcuts tab: an empty field shows the key System Settings has for that action (grey), and a key that another
    // action also uses colours the action's name (the clash is its tooltip). Nothing is written to kwinrc or to other components.
    struct KeyRow
    {
        QString action; // the config name's tail ("focus_left")
        QWidget *field[2] = {nullptr, nullptr};
        QLabel *name = nullptr; // the action's name: coloured, with the clash as its tooltip, while another action has a key
        QString nameTip; // its tooltip without the clash
        QGridLayout *grid = nullptr;
        int gridRow = 0;
        int page = -1; // the category (the page of the stack)
        QStringList active; // keys now active in System Settings, one per field
        bool queued = false;
    };

    // the keys kglobalacceld has for Kiri's actions, from kglobalshortcutsrc: "keys,default keys,friendly name"
    QHash<QString, QStringList> activeKeys() const
    {
        QHash<QString, QStringList> result;
        KSharedConfig::Ptr rc = KSharedConfig::openConfig(QStringLiteral("kglobalshortcutsrc"), KConfig::SimpleConfig);
        rc->reparseConfiguration();
        const KConfigGroup group = rc->group(QStringLiteral("kiri"));
        const auto names = group.keyList();
        for (const QString &name : names) {
            const QStringList parts = group.readEntry(name, QStringList());
            if (!parts.isEmpty()) {
                const QString keys = parts.first();
                result.insert(QString(name).replace(QLatin1Char('-'), QLatin1Char('_')),
                              keys == QLatin1String("none") ? QStringList() : keys.split(QLatin1Char('\t'), Qt::SkipEmptyParts));
            }
        }
        return result;
    }

    // KWin's own actions that Kiri copies its keys to (Plasma mode); they are not clashes
    static bool isTwin(const KGlobalShortcutInfo &info)
    {
        static const QSet<QString> twins{QStringLiteral("Window Move Center"), QStringLiteral("Window Close"), QStringLiteral("Window Fullscreen"),
                                         QStringLiteral("Window Maximize"), QStringLiteral("Switch to Next Desktop"),
                                         QStringLiteral("Switch to Previous Desktop"), QStringLiteral("Overview")};
        return info.componentUniqueName() == QLatin1String("kwin")
            && (twins.contains(info.uniqueName()) || info.uniqueName().startsWith(QLatin1String("Switch to Desktop ")));
    }

    void addShortcutHints(QWidget *form)
    {
        auto *stack = m_form->findChild<QStackedWidget *>(QStringLiteral("stack_shortcuts"));
        QHash<QString, KeyRow> rows;
        const auto fields = form->findChildren<QWidget *>();
        for (QWidget *w : fields) {
            const QString name = w->objectName();
            if (!w->inherits("KKeySequenceWidget") || (!name.startsWith(QLatin1String("kcfg_key1_")) && !name.startsWith(QLatin1String("kcfg_key2_")))) {
                continue;
            }
            const int slot = name.at(8).digitValue() - 1;
            KeyRow &row = rows[name.mid(10)];
            row.action = name.mid(10);
            row.field[slot] = w;
        }
        for (KeyRow &row : rows) {
            if (!row.field[0] || !row.field[1]) {
                continue;
            }
            auto *grid = qobject_cast<QGridLayout *>(layoutOf(row.field[0]->parentWidget()->layout(), row.field[0]));
            if (!grid) {
                continue;
            }
            int r, c, rs, cs;
            grid->getItemPosition(grid->indexOf(row.field[0]), &r, &c, &rs, &cs);
            row.grid = grid;
            row.gridRow = r;
            if (QLayoutItem *item = grid->itemAtPosition(r, 0)) {
                row.name = qobject_cast<QLabel *>(item->widget());
                row.nameTip = row.name ? row.name->toolTip() : QString();
                if (row.name) {
                    // the .ui's size policy replaces the one word wrap sets: without this a long name is cut by the row
                    QSizePolicy policy = row.name->sizePolicy();
                    policy.setHeightForWidth(true);
                    row.name->setSizePolicy(policy);
                }
            }
            if (stack) {
                for (int i = 0; i < stack->count() && row.page < 0; ++i) {
                    if (stack->widget(i)->isAncestorOf(row.field[0])) {
                        row.page = i;
                    }
                }
            }
            m_keyRows.append(row);
        }
        for (int i = 0; i < m_keyRows.size(); ++i) {
            for (QWidget *w : m_keyRows[i].field) {
                m_keyRowOf.insert(w, i);
                connect(w, SIGNAL(keySequenceChanged(QKeySequence)), this, SLOT(keyChanged()));
            }
        }
        refreshKeyHints();
    }

    void refreshKeyHints()
    {
        // what System Settings has now is read when the first row is done, the rows follow one by one in the background
        m_activeStale = true;
        m_conflicts.clear();
        for (int i = 0; i < m_keyRows.size(); ++i) {
            refreshKeyRow(i);
        }
    }

    // text of the button inside the key widget; empty fields show the active key in grey
    static void showHint(QWidget *w, const QString &key)
    {
        auto *button = w->findChild<QPushButton *>();
        if (!button) {
            return;
        }
        QPalette pal = w->palette();
        if (w->property("keySequence").value<QKeySequence>().isEmpty() && !key.isEmpty()) {
            button->setText(key);
            w->setToolTip(QObject::tr("The key System Settings has for this action"));
            pal.setColor(QPalette::ButtonText, pal.color(QPalette::Disabled, QPalette::ButtonText));
        }
        button->setPalette(pal);
    }

    // Looking at kglobalacceld for clashes takes about a millisecond per key (and a page has hundreds), so rows are
    // queued and done in the background, a few milliseconds at a time, after the window is shown.
    void refreshKeyRow(int i)
    {
        if (!m_keyRows[i].queued) {
            m_keyRows[i].queued = true;
            m_dirtyRows.append(i);
        }
        scheduleWork();
    }

    void scheduleWork()
    {
        if (m_workStarted && !m_workScheduled) {
            m_workScheduled = true;
            QTimer::singleShot(0, this, &KiriConfig::work);
        }
    }

    // the window is shown: the Shortcuts tab follows a moment later (the window gets painted first), then the hints
    void afterShow()
    {
        if (m_shortcutsBuilt) {
            startWork();
        } else {
            QTimer::singleShot(100, this, [this] { buildShortcuts(); });
        }
    }

    // runs when the window is shown (or a little later when it never is); stops for events every 8 ms
    void startWork()
    {
        if (!m_workStarted) {
            m_workStarted = true;
            scheduleWork();
        }
    }

    void work()
    {
        m_workScheduled = false;
        QElapsedTimer clock;
        clock.start();
        while (clock.elapsed() < 8) {
            if (!m_dirtyRows.isEmpty()) {
                const int i = m_dirtyRows.takeFirst();
                m_keyRows[i].queued = false;
                processKeyRow(i);
            } else if (!programsStep()) {
                if (m_dirtyRows.isEmpty()) {
                    m_conflicts.clear(); // answers may differ the next time
                }
                return;
            }
        }
        scheduleWork();
    }

    // the other actions that have this key (cached until the queue is empty)
    QStringList othersWith(const QString &key, const QString &action)
    {
        const QString cacheKey = key + QLatin1Char('\n') + action;
        const auto it = m_conflicts.constFind(cacheKey);
        if (it != m_conflicts.constEnd()) {
            return *it;
        }
        const QString kiriComponent = QStringLiteral("kiri");
        const auto infos = KGlobalAccel::globalShortcutsByKey(QKeySequence::fromString(key, QKeySequence::PortableText));
        QStringList others;
        for (const KGlobalShortcutInfo &info : infos) {
            const bool same = info.componentUniqueName() == kiriComponent && info.uniqueName().replace(QLatin1Char('-'), QLatin1Char('_')) == action;
            if (!same && !isTwin(info)) {
                others << info.friendlyName();
            }
        }
        others.removeDuplicates();
        m_conflicts.insert(cacheKey, others);
        return others;
    }

    void processKeyRow(int i)
    {
        if (m_activeStale) {
            m_activeStale = false;
            m_active = activeKeys();
        }
        KeyRow &row = m_keyRows[i];
        row.active = m_active.value(row.action);
        QStringList shown;
        for (int slot = 0; slot < 2; ++slot) {
            const QKeySequence own = row.field[slot]->property("keySequence").value<QKeySequence>();
            const QString key = own.isEmpty() ? row.active.value(slot) : own.toString(QKeySequence::PortableText);
            // the button repaints its text after the change signal, so set ours afterwards
            QTimer::singleShot(0, row.field[slot], [w = row.field[slot], k = row.active.value(slot)] {
                showHint(w, k);
            });
            if (!key.isEmpty()) {
                shown << key;
            }
        }
        QStringList warnings;
        for (const QString &key : std::as_const(shown)) {
            const QStringList others = othersWith(key, row.action);
            if (!others.isEmpty()) {
                warnings << tr("%1 is also %2").arg(key, others.join(QLatin1String(", ")));
            }
        }
        if (!row.name) {
            return;
        }
        // no extra text under the name: the name gets the theme's warning colour and the clash is its tooltip
        QPalette pal = row.name->palette();
        if (warnings.isEmpty()) {
            row.name->setPalette(QPalette());
            row.name->setToolTip(row.nameTip);
            return;
        }
        pal.setBrush(QPalette::WindowText, KColorScheme(QPalette::Active, KColorScheme::Window).foreground(KColorScheme::NeutralText));
        row.name->setPalette(pal);
        QString tip = warnings.join(QLatin1Char('\n')) + QLatin1String("\n\n")
            + tr("Both actions use this key; only one of them gets it. Change one of them in System Settings > Shortcuts.");
        if (!row.nameTip.isEmpty()) {
            tip += QLatin1String("\n\n") + row.nameTip;
        }
        row.name->setToolTip(tip);
    }

    // the widgets under `root` (the whole page, or the Shortcuts tab when that is built later)
    void addResetButtons(QWidget *root)
    {
        auto *tabs = m_form->findChild<QTabWidget *>();
        if (!tabs) {
            return;
        }
        const int firstUnit = m_units.size();
        QHash<QWidget *, int> radioUnits; // radio buttons of one group box are one setting
        const auto widgets = root->findChildren<QWidget *>();
        for (QWidget *w : widgets) {
            if (!w->objectName().startsWith(QLatin1String("kcfg_"))) {
                continue;
            }
            KConfigSkeletonItem *item = m_loader->findItemByName(w->objectName().mid(5));
            if (!item) {
                continue;
            }
            Setting s{propertyOf(w), item};
            if (s.prop.name.isEmpty()) {
                continue;
            }
            m_settings.insert(w, s);

            int page = -1;
            for (int i = 0; i < tabs->count() && page < 0; ++i) {
                if (tabs->widget(i)->isAncestorOf(w)) {
                    page = i;
                }
            }
            if (page < 0) {
                continue;
            }
            // shortcut fields sit two to a row of a grid, one button serves both
            QLayout *where = layoutOf(w->parentWidget()->layout(), w);
            auto *grid = qobject_cast<QGridLayout *>(where);
            auto *form = qobject_cast<QFormLayout *>(where);
            const bool radio = qobject_cast<QRadioButton *>(w);
            int unit = -1;
            if (grid) {
                int row, col, rs, cs;
                grid->getItemPosition(grid->indexOf(w), &row, &col, &rs, &cs);
                const QPair<QLayout *, int> key(grid, row);
                if (!m_rowUnits.contains(key)) {
                    m_rowUnits[key] = newUnit(page);
                    QToolButton *button = m_units[m_rowUnits[key]].button;
                    QSizePolicy policy = button->sizePolicy();
                    policy.setRetainSizeWhenHidden(true); // the column keeps its width
                    button->setSizePolicy(policy);
                    grid->addWidget(button, row, 3);
                }
                unit = m_rowUnits[key];
            } else if (form) {
                QWidget *group = w->parentWidget();
                if (radio && radioUnits.contains(group)) {
                    unit = radioUnits[group];
                } else {
                    unit = newUnit(page);
                    if (radio) {
                        radioUnits[group] = unit;
                    }
                    placeBeside(form, w, m_units[unit].button);
                }
            }
            if (unit < 0) {
                continue;
            }
            m_units[unit].widgets << w;
            m_unitOf.insert(w, unit);
            if (s.prop.notify.isValid()) {
                const QMetaMethod slot = metaObject()->method(metaObject()->indexOfSlot("refresh()"));
                connect(w, s.prop.notify, this, slot);
            }
        }
        for (int u = firstUnit; u < m_units.size(); ++u) {
            connect(m_units[u].button, &QToolButton::clicked, this, [this, u] {
                resetUnit(u);
            });
        }

        // "Reset page" at the bottom right of every tab
        for (int i = 0; i < tabs->count(); ++i) {
            if (m_pageButtons[i] || (i == m_shortcutsTab && !m_shortcutsBuilt)) {
                continue;
            }
            auto *button = new QPushButton(QIcon::fromTheme(QStringLiteral("edit-undo")), tr("Reset page"));
            button->setToolTip(tr("Reset every setting on this page to its default"));
            auto *row = new QHBoxLayout;
            const QMargins m = pageMargins();
            const bool inPage = i == m_shortcutsTab && m_shortcutsPageLayout;
            row->setContentsMargins(inPage ? 0 : m.left(), 0, inPage ? 0 : m.right(), inPage ? 0 : m.bottom());
            row->addStretch();
            row->addWidget(button);
            static_cast<QBoxLayout *>(i == m_shortcutsTab && m_shortcutsPageLayout ? m_shortcutsPageLayout : tabs->widget(i)->layout())->addLayout(row);
            m_pageButtons[i] = button;
            connect(button, &QPushButton::clicked, this, [this, i] {
                for (int u : std::as_const(m_pageUnits[i])) {
                    resetUnit(u);
                }
            });
        }
        if (root == m_form) {
            refreshAll();
        }
    }

    int newUnit(int page)
    {
        Unit unit;
        unit.page = page;
        unit.button = new QToolButton;
        unit.button->setIcon(QIcon::fromTheme(QStringLiteral("edit-undo")));
        unit.button->setToolTip(tr("Reset to default"));
        unit.button->setAutoRaise(true);
        unit.button->setFocusPolicy(Qt::TabFocus);
        unit.button->setFixedSize(unit.button->sizeHint());
        // hidden while the value is the default
        unit.button->hide();
        m_units << unit;
        m_pageUnits[page] << m_units.size() - 1;
        return m_units.size() - 1;
    }

    // The button floats just right of the widget (it is not part of the layout, so the widget keeps the size it
    // has without it). The form keeps a strip free at its right edge for the button.
    void placeBeside(QFormLayout *form, QWidget *w, QToolButton *button)
    {
        if (!m_stripped.contains(form)) {
            m_stripped.insert(form);
            QMargins m = form->contentsMargins();
            form->setContentsMargins(m.left(), m.top(), m.right() + ButtonStrip, m.bottom());
        }
        button->setParent(w->parentWidget());
        m_anchors.insert(w, button);
        w->installEventFilter(this);
        place(w, button);
    }

    static void place(QWidget *w, QToolButton *button)
    {
        button->move(w->geometry().right() + 4, w->geometry().top() + (w->height() - button->sizeHint().height()) / 2);
        button->raise();
        button->setVisible(button->property("wanted").toBool() && w->isVisible());
    }

public:
    bool eventFilter(QObject *o, QEvent *e) override
    {
        if (e->type() == QEvent::Show && o == widget()) {
            QTimer::singleShot(0, this, &KiriConfig::afterShow);
            QTimer::singleShot(0, this, &KiriConfig::fitWindow);
        }
        // scrolling the page over a combo box or spin box that has no focus scrolls the page: the box gets the
        // focus by a click or Tab only (StrongFocus), and its wheel event goes to the parent
        if ((e->type() == QEvent::Polish || e->type() == QEvent::Wheel) && m_form && o->isWidgetType()) {
            auto *w = static_cast<QWidget *>(o);
            if (e->type() == QEvent::Polish) {
                if (isWheelGuarded(w) && m_form->isAncestorOf(w)) {
                    w->setFocusPolicy(Qt::StrongFocus);
                }
            } else if (m_form->isAncestorOf(w)) {
                QWidget *box = w;
                while (box && box != m_form && !isWheelGuarded(box)) {
                    box = box->parentWidget();
                }
                if (box && box != m_form) {
                    QWidget *focus = QApplication::focusWidget();
                    if (focus != box && !(focus && box->isAncestorOf(focus)) && box->parentWidget()) {
                        QApplication::sendEvent(box->parentWidget(), e);
                        return true;
                    }
                }
            }
        }
        // a combo box's popup list never elides an item and is as wide as its widest one
        if (e->type() == QEvent::Show && o->isWidgetType() && m_form && qstrcmp(o->metaObject()->className(), "QComboBoxPrivateContainer") == 0) {
            widenPopup(static_cast<QWidget *>(o));
        }
        // tooltips wrap at a readable width, not at the edge of the screen
        if (e->type() == QEvent::ToolTip && o->isWidgetType() && m_form && m_form->isAncestorOf(static_cast<QWidget *>(o))) {
            auto *w = static_cast<QWidget *>(o);
            const QString tip = w->toolTip();
            if (!tip.isEmpty() && !Qt::mightBeRichText(tip)) {
                QToolTip::showText(static_cast<QHelpEvent *>(e)->globalPos(), wrappedTip(tip, w), w);
                return true;
            }
        }
        switch (e->type()) {
        case QEvent::Move:
        case QEvent::Resize:
        case QEvent::Show:
        case QEvent::Hide:
        case QEvent::ParentChange: {
            const auto it = m_anchors.constFind(o);
            if (it != m_anchors.constEnd()) {
                place(static_cast<QWidget *>(o), *it);
            }
            break;
        }
        default:
            break;
        }
        return KCModule::eventFilter(o, e);
    }

private:
    // the tooltip as rich text in a table, about 50 characters wide at most (the text is kept whole)
    static QString wrappedTip(const QString &tip, const QWidget *w)
    {
        const QFontMetrics fm(QToolTip::font());
        const int most = fm.averageCharWidth() * 52;
        int widest = 0;
        for (const QString &line : tip.split(QLatin1Char('\n'))) {
            widest = qMax(widest, fm.horizontalAdvance(line));
        }
        Q_UNUSED(w)
        QString html = tip.toHtmlEscaped();
        html.replace(QLatin1Char('\n'), QStringLiteral("<br/>"));
        return QStringLiteral("<table width='%1'><tr><td>%2</td></tr></table>").arg(qMin(widest + 12, most)).arg(html);
    }

    static void widenPopup(QWidget *container)
    {
        auto *box = qobject_cast<QComboBox *>(container->parentWidget());
        if (!box || !box->view()) {
            return;
        }
        box->view()->setTextElideMode(Qt::ElideNone);
        const int bar = box->view()->verticalScrollBar() && box->view()->verticalScrollBar()->isVisible() ? box->view()->verticalScrollBar()->width() : 0;
        const int want = box->view()->sizeHintForColumn(0) + bar + 2 * container->style()->pixelMetric(QStyle::PM_DefaultFrameWidth) + 24;
        if (want <= container->width()) {
            return;
        }
        QRect r = container->geometry();
        r.setWidth(want);
        const QRect screen = box->screen() ? box->screen()->availableGeometry() : QRect(0, 0, 100000, 100000);
        if (r.right() > screen.right()) {
            r.moveRight(screen.right());
        }
        if (r.left() < screen.left()) {
            r.moveLeft(screen.left());
        }
        container->setGeometry(r);
    }

    static bool isWheelGuarded(const QWidget *w)
    {
        return qobject_cast<const QComboBox *>(w) || qobject_cast<const QAbstractSpinBox *>(w) || qobject_cast<const QSlider *>(w);
    }

    // the items of the key fields (key1_*, key2_*) that show no key
    QList<KConfigSkeletonItem *> emptyKeyItems() const
    {
        QList<KConfigSkeletonItem *> result;
        for (auto it = m_settings.constBegin(); it != m_settings.constEnd(); ++it) {
            const QString name = it.key()->objectName();
            if ((name.startsWith(QLatin1String("kcfg_key1_")) || name.startsWith(QLatin1String("kcfg_key2_")))
                && KeyNone::blank(it.key()->property("keySequence").value<QKeySequence>())) {
                result << it.value().item;
            }
        }
        return result;
    }

    bool isDefault(const QWidget *w) const
    {
        const Setting &s = m_settings[w];
        if (KeyNone::isNone(s.item) && KeyNone::blank(w->property("keySequence").value<QKeySequence>())) {
            return false; // "none" is a setting of its own: the reset button brings the default key back
        }
        return sameValue(w->property(s.prop.name.constData()), s.item->getDefault());
    }

    bool unitIsDefault(int u) const
    {
        const auto &widgets = m_units[u].widgets;
        return std::all_of(widgets.begin(), widgets.end(), [this](QWidget *w) { return isDefault(w); });
    }

    void refreshUnit(int u)
    {
        QToolButton *button = m_units[u].button;
        button->setProperty("wanted", !unitIsDefault(u));
        QWidget *anchor = m_units[u].widgets.value(0);
        if (anchor) {
            if (auto *proxy = anchor->property("kiriAnchor").value<QWidget *>()) {
                anchor = proxy;
            }
        }
        if (anchor && m_anchors.contains(anchor)) {
            place(anchor, button);
        } else {
            button->setVisible(button->property("wanted").toBool());
        }
    }

    void refreshPage(int page)
    {
        const auto &units = m_pageUnits[page];
        if (!m_pageButtons[page]) {
            return;
        }
        m_pageButtons[page]->setEnabled(!std::all_of(units.begin(), units.end(), [this](int u) { return unitIsDefault(u); }));
    }

    void refreshAll()
    {
        for (int u = 0; u < m_units.size(); ++u) {
            refreshUnit(u);
        }
        for (int i = 0; i < m_pageButtons.size(); ++i) {
            refreshPage(i);
        }
    }

    void resetUnit(int u)
    {
        // the radio button that is on by default goes first, the others follow its group
        auto widgets = m_units[u].widgets;
        std::stable_sort(widgets.begin(), widgets.end(), [this](QWidget *a, QWidget *b) {
            return m_settings[a].item->getDefault().toBool() > m_settings[b].item->getDefault().toBool();
        });
        for (QWidget *w : std::as_const(widgets)) {
            if (isDefault(w)) {
                continue;
            }
            const Setting &s = m_settings[w];
            QVariant def = s.item->getDefault();
            if (s.prop.name == "color") {
                def = QColor(def.toString());
            }
            w->setProperty(s.prop.name.constData(), def);
            if (KeyNone::isNone(s.item)) {
                s.item->setProperty(s.item->getDefault());
            }
        }
        refreshUnit(u);
        refreshPage(m_units[u].page);
    }

    static constexpr int ButtonStrip = 28; // px kept free at the right of a form for the reset buttons
    QString m_id;
    // this page holds org.kde.kiri.Settings (another one open at the same time may not)
    bool m_ownsService = false;
    QList<KeyRow> m_keyRows;
    QLineEdit *m_search = nullptr;
    QTimer *m_searchTimer = nullptr;
    QScrollArea *m_results = nullptr;
    QGridLayout *m_resultsGrid = nullptr;
    QList<MovedWidget> m_moved;
    QList<QWidget *> m_resultsExtras;
    bool m_searching = false;
    QHash<const QObject *, int> m_keyRowOf;
    QList<int> m_dirtyRows;
    QHash<QString, QStringList> m_active;
    QHash<QString, QStringList> m_conflicts;
    bool m_activeStale = true;
    bool m_workStarted = false;
    bool m_workScheduled = false;
    QWidget *m_form = nullptr;
    QUiLoader *m_uiLoader = nullptr;
    ThemePanel *m_themePanel = nullptr;
    // the Shortcuts tab is loaded after the others (see createUi); this is its file until then
    QByteArray m_shortcutsUi;
    QWidget *m_shortcutsHolder = nullptr;
    QLayout *m_shortcutsPageLayout = nullptr;
    int m_shortcutsTab = -1;
    bool m_shortcutsBuilt = false;
    int m_progStage = 0;
    int m_progPending = 0;
    int m_progIndex = 0;
    QList<Program> m_progCandidates;
    QList<Program> m_programs;
    QList<OverlayRow> m_overlayRows;
    QPlainTextEdit *m_overlayEntries = nullptr;
    bool m_overlaySync = false;
    QSet<QFormLayout *> m_stripped;
    QHash<const QObject *, QToolButton *> m_anchors;
    KConfigLoader *m_loader = nullptr;
    QHash<const QWidget *, Setting> m_settings;
    QHash<const QObject *, int> m_unitOf;
    QHash<QPair<QLayout *, int>, int> m_rowUnits;
    QList<Unit> m_units;
    QList<QList<int>> m_pageUnits;
    QList<QPushButton *> m_pageButtons;
};

class KiriConfigFactory : public KPluginFactory
{
    Q_OBJECT
    Q_PLUGIN_METADATA(IID "org.kde.KPluginFactory" FILE "kiri_config.json")
    Q_INTERFACES(KPluginFactory)

protected:
    QObject *create(const char *iface, QWidget *parentWidget, QObject *, const QVariantList &args) override
    {
        if (qstrcmp(iface, "KCModule") != 0 || args.isEmpty()) {
            return nullptr;
        }
        // "kiri <action>": the second word is a shortcut to show (from the hotkey overlay)
        return new KiriConfig(args.at(0).toString(), args.size() > 1 ? args.at(1).toString() : QString(), parentWidget);
    }
};

#include "KiriConfig.moc"
