/*
    Kiri overview. License: GPL-3.0-or-later.
*/
#include <chrono>
#include "OverviewEffect.h"
#include "FullScreenGame.h"

#include "effect/effecthandler.h"
#include "effect/effectwindow.h"
#include "window.h"
#include "workspace.h"

#include "core/output.h"
#include "scene/workspacescene.h"
#include "wayland/seat.h"
#include "wayland_server.h"
#include "input.h"
#include "input_event.h"
#include "ModifierOnly.h"
#include "main.h"
#include "inputmethod.h"

#include <KConfigGroup>
#include <KSharedConfig>
#include <QFileInfo>
#include <QKeyEvent>
#include <QKeySequence>
#include <QStandardPaths>
#include "KiriDBus.h"
#include <ctime>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusPendingCallWatcher>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMutex>
#include <QMutexLocker>
#include <QSettings>
#include <QThreadPool>
#include <QJsonObject>
#include <QLoggingCategory>
#include <QRegularExpression>
#include <algorithm>
#include <cmath>
#include <QTimer>
#include <QUrl>

Q_LOGGING_CATEGORY(KIRI_OVERVIEW, "kiri.overview", QtInfoMsg)

namespace KWin
{

namespace
{
// niri's animations: overview-open-close, workspace-switch and horizontal-view-movement, by default springs
// `factor` is the time factor the animation runs on: NiriAnim::timeFactor(), or NiriAnim::gestureTimeFactor() for what the fingers drive
NiriAnim::Anim makeProgress(double from, double to, double velocity, double factor)
{
    return NiriAnim::config().overviewOpenClose.makeOnClock(from, to, velocity, factor);
}
NiriAnim::Anim makeWorkspace(double from, double to, double velocity, double factor)
{
    return NiriAnim::config().workspaceSwitch.makeOnClock(from, to, velocity, factor);
}
NiriAnim::Anim makeView(double from, double to, double velocity, double factor)
{
    return NiriAnim::config().horizontalViewMovement.makeOnClock(from, to, velocity, factor);
}

QString jsonString(const QJsonObject &object)
{
    return QString::fromUtf8(QJsonDocument(object).toJson(QJsonDocument::Compact));
}
} // namespace

// KWin's global shortcuts do not fire while the focused window holds a keyboard grab or a shortcuts inhibitor (SDL and Wine
// games grab the keyboard, Steam's Proton ones too), and the key goes to the game instead. The overview must open over
// anything, like niri's: this filter runs after KWin's shortcut filter, so it only sees the keys that one let through, and
// presses the overview's own keys (read from kglobalshortcutsrc) on the user's behalf
class InhibitedKeyFilter : public InputEventFilter
{
public:
    explicit InhibitedKeyFilter(OverviewEffect *effect)
        : InputEventFilter(InputFilterOrder::Effects)
        , m_effect(effect)
    {
    }

    bool keyboardKey(KeyboardKeyEvent *event) override
    {
        if (event->state == KeyboardKeyState::Released) {
            return m_swallowed.remove(event->nativeScanCode);
        }
        if (event->state == KeyboardKeyState::Repeated) {
            return m_swallowed.contains(event->nativeScanCode);
        }
        reload();
        const Qt::KeyboardModifiers mods = event->modifiersRelevantForGlobalShortcuts;
        for (const Binding &b : std::as_const(m_bindings)) {
            if (b.key == event->key && b.mods == mods) {
                m_swallowed.insert(event->nativeScanCode);
                m_effect->invokeKiriAction(b.action);
                return true;
            }
        }
        return false;
    }

private:
    struct Binding
    {
        QString action;
        Qt::Key key;
        Qt::KeyboardModifiers mods;
    };

    // the file is looked at once a second at most, on a key press
    void reload()
    {
        if (m_checked.isValid() && m_checked.elapsed() < 1000) {
            return;
        }
        m_checked.restart();
        const QString path = QStandardPaths::locate(QStandardPaths::GenericConfigLocation, QStringLiteral("kglobalshortcutsrc"));
        const QDateTime modified = QFileInfo(path).lastModified();
        if (modified == m_modified) {
            return;
        }
        m_modified = modified;
        m_bindings.clear();
        KConfig config(path, KConfig::SimpleConfig);
        const KConfigGroup group = config.group(QStringLiteral("kiri"));
        for (const char *action : {"overview", "overview-open"}) {
            const QStringList entry = group.readEntry(action, QStringList());
            if (entry.isEmpty()) {
                continue;
            }
            for (const QString &text : entry.first().split(QLatin1Char('\t'), Qt::SkipEmptyParts)) {
                const QKeySequence seq = QKeySequence::fromString(text, QKeySequence::PortableText);
                if (seq.count() == 1 && seq[0].key() != Qt::Key_unknown) {
                    m_bindings.push_back({QString::fromLatin1(action), seq[0].key(), seq[0].keyboardModifiers()});
                }
            }
        }
    }

    OverviewEffect *m_effect;
    QList<Binding> m_bindings;
    QSet<quint32> m_swallowed;
    QDateTime m_modified;
    QElapsedTimer m_checked;
};

// While the overview is open, plain typing and the keys without a shortcut go to the overview's scene, and Meta alone does not
// open the launcher; every shortcut with Ctrl, Alt or Meta works as outside the overview (niri). The key goes to the scene, as KWin's own effects filter would do, but
// before KWin's shortcut filter (which runs first and would fire the shortcut). Let through to the shortcuts: the overview's
// own toggles, the keys of the session (lock, logout), power, audio and media, and the screenshot shortcuts (read from
// kglobalshortcutsrc), every XF86 key (volume, brightness, media, power, mic mute, backlight...), Print and Ctrl+Alt+Del.
// Meta pressed and released alone is swallowed, and the launcher's modifier-only state is reset. While an input method
// grabs the keyboard, plain typing is left to KWin's own path (which hands it to the input method).
class OverviewKeyGate : public InputEventFilter
{
public:
    explicit OverviewKeyGate(OverviewEffect *effect)
        : InputEventFilter(InputFilterOrder::TabBox)
        , m_effect(effect)
    {
    }

    bool keyboardKey(KeyboardKeyEvent *event) override
    {
        // a key that went down before the overview opened (or whose press was let through) goes up the way it did before
        if (event->state == KeyboardKeyState::Released && (m_passed.remove(event->nativeScanCode) || !m_gated.remove(event->nativeScanCode))) {
            return false;
        }
        if (!m_effect->isRunning() || !effects || !effects->hasKeyboardGrab()) {
            return false;
        }
        if (event->state == KeyboardKeyState::Pressed) {
            m_gated.insert(event->nativeScanCode);
        }
        // niri: every bind works in the overview. A key with Ctrl, Alt or Meta held goes to the global shortcuts as usual
        // (Meta+1 switches the desktop, Meta+Shift+C or Ctrl+Alt+T start a terminal); only plain typing goes to the search,
        // and Meta alone stays here so that releasing it cannot open the launcher
        const bool modifierKey = event->key == Qt::Key_Meta || event->key == Qt::Key_Super_L || event->key == Qt::Key_Super_R
            || event->key == Qt::Key_Control || event->key == Qt::Key_Alt || event->key == Qt::Key_Shift || event->key == Qt::Key_AltGr;
        if (event->state == KeyboardKeyState::Pressed && !modifierKey
            && (event->modifiersRelevantForGlobalShortcuts & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier))) {
            m_gated.remove(event->nativeScanCode);
            m_passed.insert(event->nativeScanCode);
            return false;
        }
        // a modifier that is bound alone (Meta = Overview: toggle): its press and release go to KWin, which fires the shortcut
        // on the release. A modifier nobody bound alone stays here, so the launcher's Meta tap is still swallowed.
        if (event->state == KeyboardKeyState::Pressed && modifierKey && isBoundAlone(event->key)) {
            m_gated.remove(event->nativeScanCode);
            m_passed.insert(event->nativeScanCode);
            return false;
        }
        if (event->state == KeyboardKeyState::Pressed && isAllowed(event)) {
            m_gated.remove(event->nativeScanCode);
            m_passed.insert(event->nativeScanCode);
            return false;
        }
        if (event->state == KeyboardKeyState::Repeated && m_passed.contains(event->nativeScanCode)) {
            return false;
        }
        // typing with an input method active: KWin's effects filter gives it to the input method first
        if (!event->text.isEmpty() && !(event->modifiers & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier))
            && kwinApp()->inputMethod() && kwinApp()->inputMethod()->keyboardGrab()) {
            m_gated.remove(event->nativeScanCode);
            return false;
        }
        KiriModifierOnly::cancel();
        QKeyEvent keyEvent(event->state == KeyboardKeyState::Released ? QEvent::KeyRelease : QEvent::KeyPress,
                           event->key,
                           event->modifiers,
                           event->nativeScanCode,
                           event->nativeVirtualKey,
                           0,
                           event->text,
                           event->state == KeyboardKeyState::Repeated);
        keyEvent.setAccepted(false);
        effects->grabbedKeyboardEvent(&keyEvent);
        return true;
    }

private:
    bool isBoundAlone(Qt::Key key)
    {
        reload();
        const bool meta = key == Qt::Key_Meta || key == Qt::Key_Super_L || key == Qt::Key_Super_R;
        for (const Qt::Key bound : std::as_const(m_alone)) {
            if (bound == key || (meta && bound == Qt::Key_Meta)) {
                return true;
            }
        }
        return false;
    }

    bool isAllowed(KeyboardKeyEvent *event)
    {
        const Qt::KeyboardModifiers mods = event->modifiersRelevantForGlobalShortcuts;
        // the XF86 keysyms (0x1008FF00 to 0x1008FFFF) pressed alone: volume, brightness, media, power, mic mute, backlight...
        if (mods == Qt::NoModifier && event->nativeVirtualKey >= 0x1008FF00 && event->nativeVirtualKey <= 0x1008FFFF) {
            return true;
        }
        if (mods == Qt::NoModifier && event->key == Qt::Key_Print) {
            return true;
        }
        if (mods == (Qt::ControlModifier | Qt::AltModifier) && (event->key == Qt::Key_Delete)) {
            return true;
        }
        reload();
        for (const auto &b : std::as_const(m_bindings)) {
            if (b.first == event->key && b.second == mods) {
                return true;
            }
        }
        return false;
    }

    // kglobalshortcutsrc is looked at once a second at most, on a key press
    void reload()
    {
        if (m_checked.isValid() && m_checked.elapsed() < 1000) {
            return;
        }
        m_checked.restart();
        const QString path = QStandardPaths::locate(QStandardPaths::GenericConfigLocation, QStringLiteral("kglobalshortcutsrc"));
        const QDateTime modified = QFileInfo(path).lastModified();
        if (modified == m_modified) {
            return;
        }
        m_modified = modified;
        m_bindings.clear();
        m_alone.clear();
        KConfig config(path, KConfig::SimpleConfig);
        auto addGroup = [this](const KConfigGroup &group, const QStringList &only) {
            const QStringList keys = only.isEmpty() ? group.keyList() : only;
            for (const QString &name : keys) {
                const QStringList entry = group.readEntry(name, QStringList());
                if (entry.isEmpty()) {
                    continue;
                }
                for (const QString &text : entry.first().split(QLatin1Char('\t'), Qt::SkipEmptyParts)) {
                    const QKeySequence seq = QKeySequence::fromString(text, QKeySequence::PortableText);
                    if (seq.count() == 1 && seq[0].key() != Qt::Key_unknown) {
                        m_bindings.push_back({seq[0].key(), seq[0].keyboardModifiers()});
                    }
                }
            }
        };
        auto addAlone = [this](const KConfigGroup &group) {
            for (const QString &name : group.keyList()) {
                const QStringList entry = group.readEntry(name, QStringList());
                if (entry.isEmpty()) {
                    continue;
                }
                for (const QString &text : entry.first().split(QLatin1Char('\t'), Qt::SkipEmptyParts)) {
                    const QKeySequence seq = QKeySequence::fromString(text, QKeySequence::PortableText);
                    if (seq.count() == 1 && (seq[0].key() == Qt::Key_Meta || seq[0].key() == Qt::Key_Control || seq[0].key() == Qt::Key_Alt || seq[0].key() == Qt::Key_Shift)) {
                        m_alone.push_back(seq[0].key());
                    }
                }
            }
        };
        addGroup(config.group(QStringLiteral("kiri")), {QStringLiteral("overview"), QStringLiteral("overview-open"), QStringLiteral("overview-close")});
        // the session (lock, logout), power, audio, media and screenshots: every shortcut of these components
        for (const QString &component : {QStringLiteral("ksmserver"), QStringLiteral("kmix"), QStringLiteral("org_kde_powerdevil"), QStringLiteral("mediacontrol")}) {
            addGroup(config.group(component), {});
        }
        // a modifier bound alone to a Kiri shortcut (Meta = Overview: toggle). The launcher's own Meta tap is not in this group,
        // so it stays swallowed.
        addAlone(config.group(QStringLiteral("kiri")));
        addGroup(config.group(QStringLiteral("services")).group(QStringLiteral("org.kde.spectacle.desktop")), {});
        addGroup(config.group(QStringLiteral("org.kde.spectacle.desktop")), {});
    }

    OverviewEffect *m_effect;
    QList<QPair<Qt::Key, Qt::KeyboardModifiers>> m_bindings;
    QList<Qt::Key> m_alone;
    QSet<quint32> m_passed;
    QSet<quint32> m_gated;
    QDateTime m_modified;
    QElapsedTimer m_checked;
};

// the compositor thread's own CPU time (KIRI_OVERVIEW_FRAMES): what a frame costs when nothing else competes for the CPU
static qint64 threadCpuUs()
{
    timespec ts;
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts);
    return qint64(ts.tv_sec) * 1000000 + ts.tv_nsec / 1000;
}



// KIRI_OVERVIEW_FRAMES: logs a handler that took more than 3 ms of the compositor thread (wall time and CPU time)
namespace
{
struct FtScope
{
    const char *name;
    qint64 wall0, cpu0;
    static bool on()
    {
        static const bool value = qEnvironmentVariableIsSet("KIRI_OVERVIEW_FRAMES");
        return value;
    }
    static qint64 wallUs() { return std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
    explicit FtScope(const char *n) : name(n), wall0(on() ? wallUs() : 0), cpu0(on() ? threadCpuUs() : 0) {}
    ~FtScope()
    {
        if (!on()) {
            return;
        }
        const qint64 wall = wallUs() - wall0, cpu = threadCpuUs() - cpu0;
        static const qint64 limit = qEnvironmentVariable("KIRI_OVERVIEW_FRAMES").toLongLong() > 1 ? qEnvironmentVariable("KIRI_OVERVIEW_FRAMES").toLongLong() : 3000;
        if (wall > limit) {
            qCInfo(KIRI_OVERVIEW).nospace() << "EV " << wall0 / 1000 << " " << name << " wall=" << wall << " cpu=" << cpu;
        }
    }
};
}
#define FT_SCOPE(n) FtScope ftScope_(n)

OverviewEffect::OverviewEffect()
{
    if (qEnvironmentVariableIsSet("KIRI_OVERVIEW_FRAMES")) {
        // a watchdog for the compositor thread: a late tick of this timer is a stretch of work (or of waiting for the CPU) that
        // no event could interrupt; the thread's own CPU time over it tells the two apart
        auto *dog = new QTimer(this);
        dog->setTimerType(Qt::PreciseTimer);
        dog->setInterval(2);
        auto last = std::make_shared<std::pair<qint64, qint64>>(0, 0);
        connect(dog, &QTimer::timeout, this, [this, last]() {
            const qint64 wall = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
            const qint64 cpu = threadCpuUs();
            if (last->first > 0 && wall - last->first > 12000) {
                qCInfo(KIRI_OVERVIEW).nospace() << "STALL " << wall / 1000 << " wall=" << wall - last->first << " cpu=" << cpu - last->second << " run=" << isRunning();
            }
            *last = {wall, cpu};
        });
        dog->start();
    }
    // keep the views alive after the overview closes, so opening it again right away reuses them
#ifndef KIRI_KWIN_66 // KWin 6.6 has no view caching: the views are built again at every opening
    setViewCachingEnabled(true);
    // a cached view keeps the size and scale its output had when it was built: after the scale, the mode or the
    // rotation of an output changed, the overview would fill only a part of it (or too much)
    const auto watchOutput = [this](LogicalOutput *output) {
        connect(output, &LogicalOutput::geometryChanged, this, [this]() { m_viewsStale = true; });
        connect(output, &LogicalOutput::scaleChanged, this, [this]() { m_viewsStale = true; });
    };
    for (LogicalOutput *output : effects->screens()) {
        watchOutput(output);
    }
    connect(effects, &EffectsHandler::screenAdded, this, watchOutput);
#endif
    connect(workspace(), &Workspace::outputOrderChanged, this, &OverviewEffect::mainScreenChanged);
    m_clock.start();
    KiriDBus::registerObject(QStringLiteral("/KiriOverview"), this);
    setSource(QUrl(QStringLiteral("qrc:/kiri/overview/qml/Main.qml")));
    // a window's frame or shadow changes after the layout that sized its tile (the client commits its new size later): the
    // tile crops its thumbnail to the frame, so it looks the window up again, or the crop shows the transparent margin
    auto watchLook = [this](EffectWindow *w) {
        const auto changed = [this](EffectWindow *window) {
            if (isRunning()) {
                Q_EMIT windowLookChanged(window->internalId().toString());
            }
        };
        connect(w, &EffectWindow::windowFrameGeometryChanged, this, changed);
        connect(w, &EffectWindow::windowExpandedGeometryChanged, this, changed);
    };
    for (EffectWindow *w : effects->stackingOrder()) {
        watchLook(w);
    }
    connect(effects, &EffectsHandler::windowClosed, this, [this](EffectWindow *w) {
        if (isRunning()) {
            Q_EMIT windowClosed(w->internalId().toString());
        }
    });
    connect(effects, &EffectsHandler::windowAdded, this, [this, watchLook](EffectWindow *w) {
        watchLook(w);
        if (isRunning()) {
            holdWindow(w);
        }
    });
    connect(effects, &EffectsHandler::windowDeleted, this, [this](EffectWindow *w) {
        m_visibleRefs.erase(w);
    });
    if (waylandServer() && waylandServer()->seat()) {
        auto *seat = waylandServer()->seat();
        connect(seat, &SeatInterface::dragStarted, this, [this]() { setSeatDrag(true); });
        connect(seat, &SeatInterface::dragEnded, this, [this]() { setSeatDrag(false); });
        m_dndHoldTimer.setInterval(50);
        connect(&m_dndHoldTimer, &QTimer::timeout, this, &OverviewEffect::dndHoldTick);
    }
    KiriColor::reload();
    loadHotCorner();
    m_animWatch = NiriAnim::watch(this);
    // the Plasma accent and the colour scheme can change at any time
    m_colorWatcher = KConfigWatcher::create(KSharedConfig::openConfig(QStringLiteral("kdeglobals")));
    // a scheme change notifies many groups at once: one reload for all of them
    m_colorReload.setSingleShot(true);
    connect(&m_colorReload, &QTimer::timeout, this, [this]() {
        KiriColor::reload();
        loadHotCorner();
    });
    connect(m_colorWatcher.data(), &KConfigWatcher::configChanged, this, [this](const KConfigGroup &group) {
        if (PlasmaAccent::isAccentGroup(group.name())) {
            m_colorReload.start(0);
        }
    });
    m_watcher = KConfigWatcher::create(KSharedConfig::openConfig(QStringLiteral("kwinrc")));
    connect(m_watcher.data(), &KConfigWatcher::configChanged, this, [this](const KConfigGroup &group) {
        if (group.name() == QLatin1String("Script-kiri") || group.name() == QLatin1String("Plugins")) {
            loadHotCorner();
        }
    });
    if (input()) {
        m_keyFilter = std::make_unique<InhibitedKeyFilter>(this);
        input()->installInputEventFilter(m_keyFilter.get());
        m_keyGate = std::make_unique<OverviewKeyGate>(this);
        input()->installInputEventFilter(m_keyGate.get());
    }
    effects->setProperty("kiriOverviewObject", QVariant::fromValue<QObject *>(this));
    connect(effects, &EffectsHandler::mouseChanged, this, &OverviewEffect::pointerMoved);
    connect(effects, &EffectsHandler::screenAboutToLock, this, [this]() {
        if (isRunning()) {
            m_open = false;
            m_gesture = false;
            m_progress = 0;
            m_progressAnimating = false;
            m_closedZoom = false;
            run(false);
            effects->addRepaintFull();
            Q_EMIT progressChanged();
            Q_EMIT closingChanged();
        }
    });
}

// niri's hot corner: the 1x1 pixel at the top-left of an output toggles the overview once per entry; no button may be held, a full-screen window covers it; a pointer check, not KWin's screen edge; the toggle goes through Kiri's "overview" shortcut
// a gradient's first colour, standing in for it; `fallback` without one
static QColor gradientFrom(const QString &gradient, const QColor &fallback)
{
    for (const auto &[name, value] : KiriColor::gradientParts(gradient)) {
        if (name == QLatin1String("from")) {
            return KiriColor::parseOr(value, fallback);
        }
    }
    return fallback;
}

void OverviewEffect::loadHotCorner()
{
    auto config = KSharedConfig::openConfig(QStringLiteral("kwinrc"));
    config->reparseConfiguration();
    const KConfigGroup kiri = config->group(QStringLiteral("Script-kiri"));
    m_hotCorner = config->group(QStringLiteral("Plugins")).readEntry("kiriEnabled", false) && kiri.readEntry("hotCorner", true);
    m_corners[0] = kiri.readEntry("hotCornerTopLeft", true);
    m_corners[1] = kiri.readEntry("hotCornerTopRight", false);
    m_corners[2] = kiri.readEntry("hotCornerBottomLeft", false);
    m_corners[3] = kiri.readEntry("hotCornerBottomRight", false);
    m_cornersOn = m_hotCorner;
    m_outputs.clear();
    const QJsonObject overrides = QJsonDocument::fromJson(kiri.readEntry("outputOverrides", QString()).toUtf8()).object();
    for (auto it = overrides.constBegin(); it != overrides.constEnd(); ++it) {
        const QJsonObject entry = it.value().toObject();
        OutputOptions options;
        options.id = it.key().toLower();
        options.backdrop = KiriColor::parseOr(entry.value(QStringLiteral("backdropColor")).toString(), QColor());
        if (entry.contains(QStringLiteral("hotCorners"))) {
            const QJsonObject corners = entry.value(QStringLiteral("hotCorners")).toObject();
            options.hasCorners = true;
            options.cornersOn = corners.value(QStringLiteral("enabled")).toBool(true);
            options.corners[0] = corners.value(QStringLiteral("topLeft")).toBool(false);
            options.corners[1] = corners.value(QStringLiteral("topRight")).toBool(false);
            options.corners[2] = corners.value(QStringLiteral("bottomLeft")).toBool(false);
            options.corners[3] = corners.value(QStringLiteral("bottomRight")).toBool(false);
            if (options.cornersOn && config->group(QStringLiteral("Plugins")).readEntry("kiriEnabled", false)) {
                m_hotCorner = true;
            }
        }
        m_outputs.push_back(options);
    }
    if (!m_hotCorner) {
        m_insideCorner = false;
    }
    // niri's overview shows the layout zoomed, so the ring is the normal one, scaled; off when the focus ring is off.
    // A gradient has no single colour here: its first colour stands in for it
    // the script's look (setStyle) wins over kwinrc, which is only the first guess: the settings page saves without telling KWin's watchers
    const auto style = [&](const char *key, const QVariant &fallback) {
        return m_styleSet && m_style.contains(QLatin1String(key)) ? m_style.value(QLatin1String(key)).toVariant() : kiri.readEntry(key, fallback);
    };
    const qreal zoom = std::clamp(style("overviewZoom", 0.5).toDouble(), 0.0, 1.0);
    m_backdrop = KiriColor::parseOr(style("overviewBackdropColor", QStringLiteral("#262626")).toString(), QColor(0x26, 0x26, 0x26));
    m_backdropBlur = style("overviewBackdropBlur", false).toBool();
    m_backdropBlurRadius = std::clamp(style("overviewBackdropBlurRadius", 48).toInt(), 0, 64);
    m_desktopCornerRadius = std::max(0, style("overviewDesktopCornerRadius", 0).toInt());
    m_minimap = style("overviewMinimap", false).toBool();
    m_shadowOn = style("overviewShadowEnabled", true).toBool();
    m_shadowSoftness = style("overviewShadowSoftness", 40.0).toDouble();
    m_shadowSpread = style("overviewShadowSpread", 10.0).toDouble();
    m_shadowOffsetX = style("overviewShadowOffsetX", 0.0).toDouble();
    m_shadowOffsetY = style("overviewShadowOffsetY", 10.0).toDouble();
    m_shadowColor = KiriColor::parseOr(style("overviewShadowColor", QStringLiteral("#00000050")).toString(), QColor(0, 0, 0, 0x50));
    // kiri_decorations' window shadow; an inactive window's is the configured colour at 3/4 of its alpha unless set
    m_winShadowOn = style("shadowEnabled", false).toBool();
    m_winShadowOffsetX = style("shadowOffsetX", 0).toDouble();
    m_winShadowOffsetY = style("shadowOffsetY", 5).toDouble();
    m_winShadowSoftness = std::max(0.0, style("shadowSoftness", 30).toDouble());
    m_winShadowSpread = style("shadowSpread", 5).toDouble();
    m_winShadowBehind = style("shadowDrawBehindWindow", false).toBool();
    m_winShadowColor = KiriColor::parseOr(style("shadowColor", QStringLiteral("#00000077")).toString(), QColor(0, 0, 0, 0x77));
    m_winShadowInactive = m_winShadowColor;
    m_winShadowInactive.setAlphaF(m_winShadowColor.alphaF() * 0.75);
    if (const QString inactive = style("shadowInactiveColor", QString()).toString(); !inactive.isEmpty()) {
        m_winShadowInactive = KiriColor::parseOr(inactive, m_winShadowInactive);
    }
    m_ringOn = style("focusRingEnabled", true).toBool();
    m_ringWidth = style("focusRingWidth", 4).toInt();
    m_ringColor = KiriColor::parseOr(style("focusRingActiveColor", QStringLiteral("#7fc8ff")).toString(), QColor(0x7f, 0xc8, 0xff));
    if (style("focusRingUseAccent", false).toBool()) {
        m_ringColor = KiriColor::accent();
    }
    m_ringColor = gradientFrom(style("focusRingActiveGradient", QString()).toString(), m_ringColor);
    m_borderOn = style("borderEnabled", false).toBool();
    m_borderWidth = std::max(0, style("borderWidth", 4).toInt());
    m_borderActive = KiriColor::parseOr(style("borderActiveColor", QStringLiteral("#ffc87f")).toString(), QColor(0xff, 0xc8, 0x7f));
    if (style("borderUseAccent", false).toBool()) {
        m_borderActive = KiriColor::accent();
    }
    m_borderActive = gradientFrom(style("borderActiveGradient", QString()).toString(), m_borderActive);
    m_borderInactive = KiriColor::parseOr(style("borderInactiveColor", QStringLiteral("#505050")).toString(), QColor(0x50, 0x50, 0x50));
    m_borderInactive = gradientFrom(style("borderInactiveGradient", QString()).toString(), m_borderInactive);
    m_cornerRadius = std::max(0, style("cornerRadius", 0).toInt());
    m_hintColor = KiriColor::parseOr(style("insertHintColor", QStringLiteral("#7fc8ff80")).toString(), QColor(127, 200, 255, 128));
    // the accent gives the colour, the configured colour keeps its transparency; a gradient still wins
    if (style("insertHintUseAccent", false).toBool() && style("insertHintGradient", QString()).toString().isEmpty()) {
        const int alpha = m_hintColor.alpha();
        m_hintColor = KiriColor::accent();
        m_hintColor.setAlpha(alpha);
    }
    m_windowIcons = style("overviewWindowIcons", false).toBool();
    m_windowTitles = style("overviewWindowTitles", QStringLiteral("off")).toString();
    qCInfo(KIRI_OVERVIEW) << "overview ring" << m_ringOn << m_ringWidth << m_ringColor.name();
    m_dnd = {
        {QStringLiteral("viewWidth"), kiri.readEntry("dndEdgeViewScrollTriggerWidth", 30.0)},
        {QStringLiteral("viewDelay"), kiri.readEntry("dndEdgeViewScrollDelay", 100)},
        {QStringLiteral("viewSpeed"), kiri.readEntry("dndEdgeViewScrollMaxSpeed", 1500.0)},
        {QStringLiteral("wsHeight"), kiri.readEntry("dndEdgeWorkspaceSwitchTriggerHeight", 50.0)},
        {QStringLiteral("wsDelay"), kiri.readEntry("dndEdgeWorkspaceSwitchDelay", 100)},
        {QStringLiteral("wsSpeed"), kiri.readEntry("dndEdgeWorkspaceSwitchMaxSpeed", 1500.0)},
    };
    m_zoomConfig = zoom;
    if (!isRunning()) {
        m_zoom = zoom;
    }
    Q_EMIT optionsChanged();
}

const OverviewEffect::OutputOptions *OverviewEffect::optionsOf(const QString &outputName) const
{
    for (const OutputOptions &options : m_outputs) {
        if (options.id == outputName.toLower()) {
            return &options;
        }
    }
    return nullptr;
}

QColor OverviewEffect::backdropFor(const QString &outputName) const
{
    const OutputOptions *options = optionsOf(outputName);
    return options && options->backdrop.isValid() ? QColor(options->backdrop.red(), options->backdrop.green(), options->backdrop.blue()) : m_backdrop;
}

bool OverviewEffect::inHotCorner(const QPointF &pos) const
{
    for (LogicalOutput *output : effects->screens()) {
        const RectF g = output->geometry();
        const QPointF corners[4] = {g.topLeft(), QPointF(g.right() - 1, g.top()), QPointF(g.left(), g.bottom() - 1), QPointF(g.right() - 1, g.bottom() - 1)};
        const OutputOptions *options = optionsOf(output->name());
        const bool *flags = options && options->hasCorners ? options->corners : m_corners;
        const bool on = options && options->hasCorners ? options->cornersOn : m_cornersOn;
        for (int i = 0; i < 4; i++) {
            if (!on || !flags[i] || pos.x() < corners[i].x() || pos.x() >= corners[i].x() + 1 || pos.y() < corners[i].y() || pos.y() >= corners[i].y() + 1) {
                continue;
            }
            // not while you play: only the focused full-screen window turns the corner off. A full-screen window kept in the
            // strip still has its full-screen geometry when it is scrolled away or behind another column, so checking every
            // one of them turned the corner off for the whole workspace
            if (!isRunning()) {
                EffectWindow *w = effects->activeWindow();
                if (w && w->isFullScreen() && w->isOnCurrentDesktop() && !w->isMinimized() && w->screen() == output && w->frameGeometry().contains(corners[i] + QPointF(0.5, 0.5))) {
                    return false;
                }
            }
            return true;
        }
    }
    return false;
}

void OverviewEffect::flushPointer()
{
    if (m_pointerPending) {
        m_pointerPending = false;
        Q_EMIT pointerChanged();
    }
}

void OverviewEffect::pointerMoved(const QPointF &pos, const QPointF &, Qt::MouseButtons buttons, Qt::MouseButtons, Qt::KeyboardModifiers, Qt::KeyboardModifiers)
{
    const bool held = buttons.testFlag(Qt::LeftButton);
    if (pos != m_pointerPos) {
        m_pointerPos = pos;
        // A mouse can report a move every millisecond. While the button is held (a press on a tile or a drag) the scene
        // follows the pointer once per frame, just before the views are drawn, instead of running the drag code for
        // every event that would be overtaken before it is painted anyway
        if (held && m_leftHeld && isRunning()) {
            m_pointerPending = true;
            effects->addRepaintFull();
        } else {
            m_pointerPending = false;
            // the cached scene stays loaded while the overview is closed: only a running one follows the pointer
            if (isRunning()) {
                Q_EMIT pointerChanged();
            }
        }
    }
    if (held != m_leftHeld) {
        // the scene sees the last position before the press or release, which ends a drag
        flushPointer();
        m_leftHeld = held;
        Q_EMIT leftHeldChanged();
    }
    if (!m_hotCorner) {
        return;
    }
    // only coming into the corner triggers it: a click made while resting in it is not coming in again
    const bool inside = inHotCorner(pos);
    const bool was = std::exchange(m_insideCorner, inside);
    if (!inside || was || (buttons != Qt::NoButton && !isRunning()) || effects->isScreenLocked()) {
        return;
    }
    invokeKiriAction(QStringLiteral("overview"));
}

// niri's DnD hold: the pointer held over a window for 750 ms during a drag-and-drop activates it; in the overview qml/Main.qml does the same
void OverviewEffect::setSeatDrag(bool on)
{
    if (m_seatDrag == on) {
        return;
    }
    m_seatDrag = on;
    m_dndHoldTarget.clear();
    if (on) {
        m_dndHoldTimer.start();
    } else {
        m_dndHoldTimer.stop();
    }
    Q_EMIT seatDragChanged();
}

QPointF OverviewEffect::cursorPosition() const
{
    return m_touch ? m_touchPos : effects->cursorPos();
}

bool OverviewEffect::touchDrag(const QString &phase, double dx, double dy)
{
    if (phase == QLatin1String("b")) {
        if (!isRunning() || isClosing() || m_touch) {
            return false;
        }
        m_touch = true;
        m_touchPos = effects->cursorPos();
        Q_EMIT touchBegan();
        if (!m_touch) {
            return false; // no tile to carry
        }
        return true;
    }
    if (!m_touch) {
        return false;
    }
    if (phase == QLatin1String("m")) {
        if (!isRunning()) {
            m_touch = false;
            return false;
        }
        const QRectF screens = QRectF(effects->virtualScreenGeometry());
        m_touchPos = QPointF(std::clamp(m_touchPos.x() + dx, screens.left(), screens.right() - 1), std::clamp(m_touchPos.y() + dy, screens.top(), screens.bottom() - 1));
        Q_EMIT touchMoved();
        effects->addRepaintFull();
    } else {
        Q_EMIT touchEnded(phase == QLatin1String("c"));
        m_touch = false;
    }
    return true;
}

void OverviewEffect::dndHoldTick()
{
    if (!m_seatDrag || isRunning() || effects->isScreenLocked()) {
        m_dndHoldTarget.clear();
        return;
    }
    const QPointF pos = effects->cursorPos();
    if (pos == m_dndHoldPos) {
        return;
    }
    m_dndHoldPos = pos;
    EffectWindow *hit = nullptr;
    QString target;
    const auto windows = effects->stackingOrder();
    for (auto it = windows.crbegin(); it != windows.crend(); ++it) {
        EffectWindow *w = *it;
        if (w->isNormalWindow() && !kiriInvisible(w) && !w->isMinimized() && w->isOnCurrentDesktop() && w->isOnCurrentActivity()
            && w->frameGeometry().contains(pos)) {
            target = w->internalId().toString();
            hit = w;
            break;
        }
    }
    if (target.isEmpty()) {
        m_dndHoldTarget.clear();
        return;
    }
    if (target != m_dndHoldTarget) {
        m_dndHoldTarget = target;
        m_dndHoldSince = now();
        return;
    }
    if (now() - m_dndHoldSince >= 750) {
        m_dndHoldTarget.clear();
        qCDebug(KIRI_OVERVIEW) << "dnd hold activates" << hit->caption();
        effects->activateWindow(hit);
    }
}

void OverviewEffect::invokeKiriAction(const QString &action)
{
    QDBusMessage message = QDBusMessage::createMethodCall(QStringLiteral("org.kde.kglobalaccel"), QStringLiteral("/component/kiri"),
                                                          QStringLiteral("org.kde.kglobalaccel.Component"), QStringLiteral("invokeShortcut"));
    message << action;
    auto *watcher = new QDBusPendingCallWatcher(QDBusConnection::sessionBus().asyncCall(message), this);
    connect(watcher, &QDBusPendingCallWatcher::finished, watcher, [action](QDBusPendingCallWatcher *w) {
        if (w->isError()) {
            qCWarning(KIRI_OVERVIEW) << "invoking the Kiri shortcut" << action << "failed:" << w->error().message();
        }
        w->deleteLater();
    });
}

// KWin hides the windows of other desktops, which freezes their clients: while the overview runs every window stays visible to KWin
// niri: the closing animation never blocks input. Once it starts, the keyboard grab of the scene is let go, so keys and focus
// take the normal path (a launcher or window that gets focus keeps it); opening it again takes the grab back. The scene's
// own stop releases the grab, so it is handed back just before that.
void OverviewEffect::syncKeyGrab()
{
    if (!isRunning() || !effects) {
        return;
    }
    const bool want = m_open || m_gesture;
    if (!want && !m_keysFreed && effects->hasKeyboardGrab()) {
        effects->ungrabKeyboard();
        m_keysFreed = true;
    } else if (want && m_keysFreed) {
        if (!effects->hasKeyboardGrab()) {
            effects->grabKeyboard(this);
        }
        m_keysFreed = false;
    }
}

void OverviewEffect::run(bool on)
{
    if (m_keysFreed) {
        m_keysFreed = false;
        if (!effects->hasKeyboardGrab()) {
            effects->grabKeyboard(this);
        }
    }
    setRunning(on);
    if (!on) {
        m_visibleRefs.clear();
        return;
    }
    for (EffectWindow *w : effects->stackingOrder()) {
        holdWindow(w);
    }
}

void OverviewEffect::holdWindow(EffectWindow *w)
{
    if (!m_visibleRefs.contains(w)) {
        m_visibleRefs.emplace(w, std::make_unique<EffectWindowVisibleRef>(w, EffectWindow::PAINT_DISABLED_BY_DESKTOP));
    }
}

bool OverviewEffect::touchDown(qint32 id, const QPointF &pos, std::chrono::microseconds time)
{
    if (!isRunning()) {
        return false;
    }
    const bool taken = QuickSceneEffect::touchDown(id, pos, time);
    if (taken) {
        m_screenTouches.insert(id);
    }
    return taken;
}

bool OverviewEffect::touchMotion(qint32 id, const QPointF &pos, std::chrono::microseconds time)
{
    return (isRunning() || m_screenTouches.contains(id)) && QuickSceneEffect::touchMotion(id, pos, time);
}

bool OverviewEffect::touchUp(qint32 id, std::chrono::microseconds time)
{
    const bool known = m_screenTouches.remove(id);
    return (isRunning() || known) && QuickSceneEffect::touchUp(id, time);
}

void OverviewEffect::touchCancel()
{
    const bool known = !m_screenTouches.isEmpty();
    m_screenTouches.clear();
    if (isRunning() || known) {
        QuickSceneEffect::touchCancel();
    }
}

OverviewEffect::~OverviewEffect()
{
    if (m_keyFilter && input()) {
        input()->uninstallInputEventFilter(m_keyFilter.get());
    }
    if (m_keyGate && input()) {
        input()->uninstallInputEventFilter(m_keyGate.get());
    }
    effects->setProperty("kiriOverviewObject", QVariant());
    KiriDBus::unregisterObject(QStringLiteral("/KiriOverview"), this);
}

void OverviewEffect::setDrag(const QVariantMap &drag)
{
    if (drag != m_drag) {
        m_drag = drag;
        if (drag.isEmpty()) {
            m_dropTarget.clear();
        }
        Q_EMIT dragChanged();
    }
}

void OverviewEffect::setDropTarget(const QVariantMap &target)
{
    m_dropTarget = target;
}

QString OverviewEffect::mainScreen() const
{
    const auto outputs = workspace()->outputOrder();
    return outputs.isEmpty() ? QString() : outputs.first()->name();
}

void OverviewEffect::setSearchText(const QString &text)
{
    FT_SCOPE("setSearchText");
    if (text != m_searchText) {
        m_searchText = text;
        Q_EMIT searchTextChanged();
    }
}


// the speed of the zoom now, so that a toggle during the animation turns it around smoothly
double OverviewEffect::progressVelocity() const
{
    if (!m_progressAnimating) {
        return 0;
    }
    const double s = seconds(m_progressStart, m_progressFactor);
    constexpr double dt = 0.002;
    return (m_progressSpring.value(s + dt) - m_progressSpring.value(s)) / dt;
}

// The time an animation starts on the animation clock. While nothing moves no frames are painted, so the next frame would
// count the whole idle gap (up to 100 ms) as animation time and the animation would skip its first frames: an idle
// overview, with no windows repainting, closed with a jump. Start counting from now instead.
qint64 OverviewEffect::animStart()
{
    if (!m_moving && m_lastFrame > 0) {
        m_lastFrame = std::max(m_lastFrame, now());
    }
    return m_anim;
}

void OverviewEffect::startProgress(double to, double velocity, bool gesture)
{
    m_progressFactor = gesture ? NiriAnim::gestureTimeFactor() : NiriAnim::timeFactor();
    m_progressSpring = makeProgress(m_progress, to, velocity, m_progressFactor);
    m_progressStart = animStart();
    m_progressAnimating = true;
    effects->addRepaintFull();
}

void OverviewEffect::startWorkspace(Ws &ws, double to)
{
    FT_SCOPE("startWorkspace");
    ws.target = to;
    // a new target while it moves carries the speed on
    ws.spring = makeWorkspace(ws.index, to, ws.animating ? ws.spring.velocity(seconds(ws.start, ws.factor)) : 0.0, NiriAnim::timeFactor());
    ws.factor = NiriAnim::timeFactor();
    ws.start = animStart();
    ws.animating = true;
    effects->addRepaintFull();
}

qreal OverviewEffect::wsIndexOf(const QString &outputName) const
{
    const auto it = m_ws.constFind(outputName);
    return it == m_ws.constEnd() ? 0.0 : it->index;
}

// the name of the output whose geometry starts at (x, y), which is how a layout names its screen
QString OverviewEffect::outputNameAt(double x, double y) const
{
    for (LogicalOutput *output : effects->screens()) {
        const auto g = output->geometry();
        if (std::lround(g.x()) == std::lround(x) && std::lround(g.y()) == std::lround(y)) {
            return output->name();
        }
    }
    return QString();
}

void OverviewEffect::resetLayoutCurrent()
{
    for (Ws &ws : m_ws) {
        ws.layoutCurrent = -1;
    }
}

// a desktop switch asked for by the user has not yet shown up in the layout
bool OverviewEffect::pendingSwitch(qint64 t) const
{
    return std::any_of(m_ws.cbegin(), m_ws.cend(), [t](const Ws &ws) {
        return ws.pendingCurrent >= 0 && t < ws.pendingUntil;
    });
}

// seconds on a spring that started at `start`, scaled by the time factor it was made with (0: animations off, over at once)
double OverviewEffect::seconds(qint64 start, double factor) const
{
    return (m_anim - start) / 1000.0 * NiriAnim::clockSpeed(factor);
}

void OverviewEffect::logFrames()
{
    if (m_frames > 0) {
        // one line per animation, so that lag can be read from the journal
        qCInfo(KIRI_OVERVIEW).nospace() << "animation: first frame " << m_firstFrameMs << " ms, "
                                        << m_frames << " frames, average " << double(m_frameSum) / m_frames << " ms, max "
                                        << m_frameMax << " ms, " << m_frameSlow << " over 25 ms, slowest frame took " << m_costMax << " ms";
    }
    m_frames = 0;
    m_frameSum = 0;
    m_frameMax = 0;
    m_frameSlow = 0;
    m_costMax = 0;
    m_prePaint = 0;
    m_ftLast = 0;
    m_firstFrameMs = 0;
    m_lastFrame = 0;
}

// kiri_swipe's picture of the view (see SwipeEffect::viewState): while a 3-finger swipe or its settle runs, the strip is
// painted from it, so it moves exactly like the windows outside the overview do: with the fingers, then with niri's
// spring from the release velocity
QVariantMap OverviewEffect::swipeState() const
{
    QObject *swipe = effects->property("kiriSwipeObject").value<QObject *>();
    QVariantMap out;
    if (swipe && QMetaObject::invokeMethod(swipe, "viewState", Qt::DirectConnection, Q_RETURN_ARG(QVariantMap, out))) {
        return out;
    }
    return {};
}

bool OverviewEffect::swipeMoves(const QString &key, const QVariantMap &swipe) const
{
    const auto it = m_deskIds.constFind(key);
    if (it == m_deskIds.constEnd()) {
        return false;
    }
    const QStringList ids = swipe.value(QStringLiteral("ids")).toStringList();
    return std::any_of(ids.cbegin(), ids.cend(), [it](const QString &id) {
        return it->contains(id);
    });
}

void OverviewEffect::moveWithSwipe(Scroll &sc, const QVariantMap &swipe)
{
    const int id = swipe.value(QStringLiteral("id")).toInt();
    const double shift = swipe.value(QStringLiteral("shift")).toDouble();
    const double nowS = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    if (!sc.swiping || sc.swipeId != id) {
        // a new swipe goes on from what is shown, like the picture outside does
        sc.swiping = true;
        sc.swipeId = id;
        sc.anchorShown = sc.shown;
        sc.anchorShift = shift;
        sc.absolute = false;
        sc.residual = 0;
        sc.animating = false;
        sc.localUntil = 0;
    }
    // the content moves against the shift: the scroll grows as the picture shifts left
    const double relative = sc.anchorShown - (shift - sc.anchorShift);
    if (!swipe.value(QStringLiteral("absolute")).toBool()) {
        sc.shown = relative;
        return;
    }
    const double own = swipe.value(QStringLiteral("x0")).toDouble() + swipe.value(QStringLiteral("s0")).toDouble() - shift;
    if (!sc.absolute) {
        // the script's begin has arrived: from here the picture's own place, what was shown fades into it (no jump)
        sc.absolute = true;
        sc.residual = relative - own;
        sc.residualSince = nowS;
    }
    const double p = std::clamp((nowS - sc.residualSince) / 0.2, 0.0, 1.0);
    sc.shown = own + sc.residual * (1.0 - p * p * (3.0 - 2.0 * p));
}

bool OverviewEffect::tick()
{
    FT_SCOPE("tick");
    const qint64 t = now();
    bool more = false;

    if (m_progressAnimating) {
        const double s = seconds(m_progressStart, m_progressFactor);
        if (m_progressSpring.isDone(s)) {
            m_progressAnimating = false;
            m_progress = m_progressSpring.to();
        } else {
            m_progress = m_progressSpring.value(s);
            more = true;
        }
        {
            FT_SCOPE("emit progressChanged");
            Q_EMIT progressChanged();
        }
        if (!m_progressAnimating && !m_open && !m_gesture) {
            m_progress = 0;
            m_closedZoom = true;
            Q_EMIT progressChanged();
        }
    }

    bool wsMoved = false;
    for (Ws &ws : m_ws) {
        if (!ws.animating) {
            continue;
        }
        const double s = seconds(ws.start, ws.factor);
        if (ws.spring.isDone(s)) {
            ws.animating = false;
            ws.index = ws.spring.to();
        } else {
            ws.index = ws.spring.value(s);
            more = true;
        }
        wsMoved = true;
    }
    if (wsMoved) {
        m_wsTick++;
        FT_SCOPE("emit wsIndexChanged");
        Q_EMIT wsIndexChanged();
    }

    bool offsetsChanged = false;
    const QVariantMap swipe = [this] {
        FT_SCOPE("swipeState");
        return swipeState();
    }();
    const bool swipeActive = swipe.value(QStringLiteral("active")).toBool();
    for (auto it = m_scrolls.begin(); it != m_scrolls.end(); ++it) {
        Scroll &sc = it.value();
        if (swipeActive && swipeMoves(it.key(), swipe)) {
            moveWithSwipe(sc, swipe);
            m_viewOffsets.insert(it.key(), sc.shown);
            offsetsChanged = true;
            more = true;
            continue;
        }
        sc.swiping = false;
        if (sc.hasPublished && t < sc.localUntil) {
            more = true; // frames keep coming until he has stopped, so the settle starts on time
        }
        if (sc.hasPublished && t >= sc.localUntil) {
            // the user stopped: the script's place (clamped at the strip's ends) is the target again
            sc.hasPublished = false;
            sc.target = sc.published;
        }
        if (!sc.animating && t >= sc.localUntil && std::abs(sc.shown - sc.target) > 0.5) {
            // after a touchpad scroll the settle is the fingers' own: the same with the animations on or off
            sc.factor = sc.gesture ? NiriAnim::gestureTimeFactor() : NiriAnim::timeFactor();
            sc.spring = makeView(sc.shown, sc.target, 0, sc.factor);
            sc.start = animStart();
            sc.animating = true;
        }
        if (sc.animating) {
            const double s = seconds(sc.start, sc.factor);
            if (sc.spring.isDone(s)) {
                sc.animating = false;
                sc.shown = sc.target;
            } else {
                sc.shown = sc.spring.value(s);
                more = true;
            }
            m_viewOffsets.insert(it.key(), sc.shown);
            offsetsChanged = true;
        }
    }
    if (offsetsChanged) {
        FT_SCOPE("emit viewOffsetsChanged(t)");
        Q_EMIT viewOffsetsChanged();
    }
    // the tiles' springs step on the same clock, in the same frame, as the scroll above
    if (!m_glides.isEmpty()) {
        more = true;
        FT_SCOPE("emit glideTick");
        Q_EMIT glideTick();
    }
    // closed, but the script has not yet moved to the chosen desktop: wait for it, or the real screen would jump
    if (m_closedZoom && !m_open && !m_gesture && pendingSwitch(t)) {
        more = true;
    }
    if (m_closedZoom && !more && !m_open && !m_gesture) {
        // closed and the desktops sit where they are on the real screen: hand the screen back, after KWin hid the windows of the other desktops for a frame
        if (!m_visibleRefs.empty()) {
            m_visibleRefs.clear();
            return true;
        }
        m_closedZoom = false;
        run(false);
        // repaint all of the screen now and once more after this frame
        effects->addRepaintFull();
        m_repaintAfter = true;
        logFrames();
        return false;
    }
    return more;
}

void OverviewEffect::prePaintScreen(ScreenPrePaintData &data KIRI_PT_DECL)
{
    if (isRunning()) {
        const qint64 t = now();
        // only frames the animation asked for count; an idle gap while the overview is open is not a late frame
        if (m_lastFrame > 0 && m_moving && t - m_lastFrame < 2000) {
            m_frames++;
            m_frameSum += t - m_lastFrame;
            m_frameMax = std::max<qint64>(m_frameMax, t - m_lastFrame);
            if (t - m_lastFrame > 25) {
                m_frameSlow++;
            }
        }
        // the springs run on their own clock of at most 100 ms per frame, so a hitch does not make the zoom skip ahead
        m_anim += (m_lastFrame > 0) ? std::min<qint64>(t - m_lastFrame, 100) : 0;
        m_prePaint = t;
        if (m_lastFrame == 0 && m_openCall > 0) {
            m_firstFrameMs = t - m_openCall;
            m_openCall = 0;
        }
        m_lastFrame = t;
        // the script's layout of this frame: the tiles' springs start on this frame's clock, like the view's scroll below
        const auto cpuNow = [] { return std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); };
        static const bool timing = qEnvironmentVariableIsSet("KIRI_OVERVIEW_FRAMES");
        qint64 c0 = timing ? cpuNow() : 0;
        if (!m_pendingLayout.isNull()) {
            applyLayout(QString(std::exchange(m_pendingLayout, QString())));
        }
        const qint64 c1 = timing ? cpuNow() : 0;
        m_moving = tick();
        if (timing) {
            m_ftApply = c1 - c0;
            m_ftTick = cpuNow() - c1;
        }
        static const bool trace = qEnvironmentVariableIsSet("KIRI_OVERVIEW_TRACE");
        if (trace) {
            QString shown;
            for (auto it = m_scrolls.cbegin(); it != m_scrolls.cend(); ++it) {
                shown += QStringLiteral(" %1=%2").arg(it.key()).arg(it->shown, 0, 'f', 1);
            }
            qCInfo(KIRI_OVERVIEW).nospace() << "TRACE view " << std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count() / 1000 << " progress=" << m_progress << shown;
            qCInfo(KIRI_OVERVIEW).nospace() << "TRACE frame running=" << isRunning() << " open=" << m_open << " closedZoom=" << m_closedZoom << " progress=" << m_progress
                                            << " ws=" << m_wsTick << " pending=" << pendingSwitch(t);
        }
    } else {
        m_moving = false;
    }
    if (m_progTraceOn) {
        m_progTrace << QStringLiteral("[%1,%2,%3]").arg(now()).arg(m_progress, 0, 'f', 4).arg(m_scrolls.isEmpty() ? 0.0 : m_scrolls.cbegin()->shown, 0, 'f', 2);
    }
    flushPointer();
    static const bool timing = qEnvironmentVariableIsSet("KIRI_OVERVIEW_FRAMES");
    if (timing && isRunning()) {
        const auto us = [] { return std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); };
        const qint64 q0 = us();
        m_ftCpu = threadCpuUs();
        QuickSceneEffect::prePaintScreen(data KIRI_PT_ARG);
        m_ftPre = us() - q0;
        m_ftStart = q0;
        return;
    }
    QuickSceneEffect::prePaintScreen(data KIRI_PT_ARG);
}

void OverviewEffect::prePaintWindow(RenderView *view, EffectWindow *w, WindowPrePaintData &data KIRI_PT_DECL)
{
    static const bool trace = qEnvironmentVariableIsSet("KIRI_OVERVIEW_TRACE");
    if (trace && w->isNormalWindow() && !w->isOnCurrentDesktop()) {
        qCInfo(KIRI_OVERVIEW).nospace() << "TRACE other-desktop window painted: " << w->caption() << " running=" << isRunning() << " open=" << m_open
                                        << " closedZoom=" << m_closedZoom << " progress=" << m_progress << " ws=" << m_wsTick << " refs=" << m_visibleRefs.size();
    }
    QuickSceneEffect::prePaintWindow(view, w, data KIRI_PT_ARG);
}

// the next frame is asked for once this one is painted, or KWin draws it only when something else changes
void OverviewEffect::postPaintScreen()
{
    static const bool timing = qEnvironmentVariableIsSet("KIRI_OVERVIEW_FRAMES");
    if (timing && isRunning() && m_ftStart > 0) {
        const qint64 end = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
        // FT: start (ms), gap since the last frame start (us), layout apply, tick, QuickSceneEffect::prePaintScreen, prePaint-to-postPaint
        qCInfo(KIRI_OVERVIEW).nospace() << "FT " << m_ftStart / 1000 << " gap=" << (m_ftLast ? m_ftStart - m_ftLast : 0) << " apply=" << m_ftApply << " tick=" << m_ftTick
                                        << " pre=" << m_ftPre << " cost=" << end - m_ftStart << " cpu=" << threadCpuUs() - m_ftCpu << " moving=" << m_moving;
        m_ftLast = m_ftStart;
        m_ftStart = 0;
    }
    if (isRunning() && m_prePaint > 0) {
        const qint64 cost = now() - m_prePaint;
        m_costMax = std::max(m_costMax, cost);
        m_prePaint = 0;
    }
    if ((m_moving && isRunning()) || m_repaintAfter) {
        m_repaintAfter = false;
        effects->addRepaintFull();
    }
    QuickSceneEffect::postPaintScreen();
}


void OverviewEffect::applyLayout(const QString &layout)
{
    FT_SCOPE("applyLayout");
    m_pendingLayout = QString();
    const QJsonDocument doc = QJsonDocument::fromJson(layout.toUtf8());
    if (!doc.isObject()) {
        qCWarning(KIRI_OVERVIEW) << "bad layout json";
        return;
    }
    const QJsonObject obj = doc.object();
    const qint64 t = now();
    // one layout, or one per screen when the desktops are per screen
    QJsonArray screens = obj.value(QStringLiteral("screens")).toArray();
    if (screens.isEmpty()) {
        screens.append(obj);
    }

    const bool idle = !isRunning();
    QStringList seen;
    m_deskIds.clear();
    for (const QJsonValue &sv : std::as_const(screens)) {
        const QJsonObject lay = sv.toObject();
        const QJsonObject rect = lay.value(QStringLiteral("screen")).toObject();
        const QString output = outputNameAt(rect.value(QStringLiteral("x")).toDouble(), rect.value(QStringLiteral("y")).toDouble());
        const int current = lay.value(QStringLiteral("current")).toInt(0);
        const QJsonArray desktops = lay.value(QStringLiteral("desktops")).toArray();
        Ws &ws = m_ws[output];
        ws.count = desktops.size();

        for (const QJsonValue &v : desktops) {
            const QJsonObject d = v.toObject();
            const QString id = output + QLatin1Char('/') + d.value(QStringLiteral("id")).toString();
            const double scroll = d.value(QStringLiteral("scroll")).toDouble();
            seen << id;
            {
                QSet<QString> &ids = m_deskIds[id];
                auto plain = [](QString w) { return w.remove(QLatin1Char('{')).remove(QLatin1Char('}')).toLower(); };
                for (const QJsonValue &cv : d.value(QStringLiteral("cols")).toArray()) {
                    for (const QJsonValue &wv : cv.toObject().value(QStringLiteral("wins")).toArray()) {
                        ids.insert(plain(wv.toObject().value(QStringLiteral("id")).toString()));
                    }
                }
            }
            auto it = m_scrolls.find(id);
            if (it != m_scrolls.end()) {
                it->published = scroll;
            }
            if (it == m_scrolls.end()) {
                Scroll sc;
                sc.shown = sc.target = sc.published = scroll;
                it = m_scrolls.insert(id, sc);
                m_viewOffsets.insert(id, scroll);
            } else if (idle) {
                // nothing of the overview is on screen: the first frame must show the strip where the script put it
                it->target = it->shown = scroll;
                it->animating = false;
                it->localUntil = 0;
                m_viewOffsets.insert(id, scroll);
            } else if (t < it->localUntil) {
                // the user is scrolling it (right-drag, touchpad scroll): the layout lags behind and answers an older
                // message; taking it as the target would pull the strip back under the pointer for a frame.
                // It is only remembered (published): the script's place, clamped at the strip's ends, is taken when the user stops
            } else if (std::abs(scroll - it->target) > 0.5) {
                it->target = scroll;
                if (!it->swiping) {
                    // a new target while it moves carries the speed on
                    const double velocity = it->animating ? it->spring.velocity(seconds(it->start, it->factor)) : 0.0;
                    it->factor = it->gesture ? NiriAnim::gestureTimeFactor() : NiriAnim::timeFactor();
                    it->spring = makeView(it->shown, scroll, velocity, it->factor);
                    it->start = animStart();
                    it->animating = true;
                }
            }
        }

        const bool first = ws.layoutCurrent < 0;
        if (ws.pendingCurrent >= 0 && t < ws.pendingUntil) {
            if (current == ws.pendingCurrent) {
                ws.pendingCurrent = -1;
            }
        } else if (first || current != ws.layoutCurrent) {
            ws.pendingCurrent = -1;
            if (first && !isRunning()) {
                ws.index = ws.target = current;
                ws.animating = false;
                m_wsTick++;
                Q_EMIT wsIndexChanged();
            } else {
                startWorkspace(ws, current);
            }
        }
        ws.layoutCurrent = current;
    }
    for (auto it = m_scrolls.begin(); it != m_scrolls.end();) {
        if (!seen.contains(it.key())) {
            m_viewOffsets.remove(it.key());
            it = m_scrolls.erase(it);
        } else {
            ++it;
        }
    }

    m_layout = layout;
    {
        FT_SCOPE("emit layoutChanged");
        Q_EMIT layoutChanged();
    }
    {
        FT_SCOPE("emit viewOffsetsChanged(a)");
        Q_EMIT viewOffsetsChanged();
    }
    effects->addRepaintFull();
}


// starts the scene; another full-screen effect (the desktop switch) is taken over, like niri cuts it short
bool OverviewEffect::acquire()
{
    FT_SCOPE("acquire");
    if (isRunning()) {
        return true;
    }
    // Kiri's own desktop switch is taken over below; KWin's effects (its overview, window switcher, screenshot) keep the screen
    if (const Effect *active = effects->activeFullScreenEffect();
        active && active != this && QByteArrayView(active->metaObject()->className()) != QByteArrayView("KWin::DesktopSwitchEffect")) {
        return false;
    }
    // a touch drag that was cut off by the last closing (no end phase ever came) must not block this one
    m_touch = false;
    if (m_zoom != m_zoomConfig) {
        m_zoom = m_zoomConfig;
        Q_EMIT optionsChanged();
    }
    // the zoom starts from where the animating effects' pictures are now, so nothing jumps
    effects->setProperty("kiriOverviewOpening", true);
    effects->setProperty("kiriOverviewOpening", QVariant());
    if (effects->hasActiveFullScreenEffect() && effects->activeFullScreenEffect() != this) {
        effects->setActiveFullScreenEffect(nullptr);
    }
    const QVariantMap rects = effects->property("kiriMotionRects").toMap();
    const QVariant visual = effects->property("kiriSwitchVisual");
    effects->setProperty("kiriMotionRects", QVariant());
    effects->setProperty("kiriSwitchVisual", QVariant());
    m_openCall = now();
    m_closedZoom = false;
#ifndef KIRI_KWIN_66
    if (m_viewsStale) {
        // start and stop the scene once without caching: that drops the views of the old size, run() below builds new ones
        m_viewsStale = false;
        m_warmed = false;
        m_warmedKeys.clear();
        setViewCachingEnabled(false);
        setRunning(true);
        setRunning(false);
        setViewCachingEnabled(true);
    }
#endif
    // a search typed in an earlier opening would leave every other window at a fifth of its opacity
    setSearchText(QString());
    m_events.clear();
    for (Ws &ws : m_ws) {
        ws.pendingCurrent = -1;
    }
    run(true);
    if (!isRunning()) {
        return false;
    }
    // each output starts from where its own desktops were; without a per-output position, all from the one there is
    const QVariantMap visuals = effects->property("kiriSwitchVisuals").toMap();
    effects->setProperty("kiriSwitchVisuals", QVariant());
    if (visual.isValid() || !visuals.isEmpty()) {
        for (auto it = m_ws.begin(); it != m_ws.end(); ++it) {
            const auto v = visuals.constFind(it.key());
            if (v != visuals.constEnd()) {
                it->index = v->toDouble();
            } else if (visual.isValid() && visuals.isEmpty()) {
                it->index = visual.toDouble();
            } else {
                continue;
            }
            startWorkspace(*it, it->target);
        }
        m_wsTick++;
        Q_EMIT wsIndexChanged();
    }
    m_startRects = rects;
    Q_EMIT startRectsChanged();
    return true;
}

void OverviewEffect::startOpen(bool gesture)
{
    FT_SCOPE("startOpen");
    if (effects->isScreenLocked()) {
        return;
    }
    const bool wasRunning = isRunning();
    m_open = true;
    m_gesture = false;
    m_closedZoom = false;
    if (!wasRunning) {
        m_progress = 0;
        if (!acquire()) {
            m_open = false;
            return;
        }
        Q_EMIT progressChanged();
    }
    startProgress(1.0, progressVelocity(), gesture);
    syncKeyGrab();
    Q_EMIT closingChanged();
}

// Builds and draws the scene once, shortly after login, so that the first opening is as quick as the later ones: the first
// start compiles Main.qml and creates the views (30 to 200 ms), and the first frames compile the shaders and set up the
// blur passes (another 100 to 300 ms, the more the colder the shader caches). All of it happens inside this one call: no
// frame is painted while the scene runs, so nothing shows on screen, and the keyboard and pointer grab that starting the
// scene takes never sees an event. The views stay cached afterwards (see setViewCachingEnabled), which is what makes later
// openings quick. The scene is drawn just as it is when open (enabled, fully opaque): drawn disabled or nearly
// transparent, the first opening still spent 10 to 30 ms per frame on its first frames.
QString OverviewEffect::warm(const QString &layout)
{
    FT_SCOPE("warm");
    if (m_warmed && !isRunning()) {
        // a window that appeared (or moved to another desktop or output) since the last warm-up has no tile built yet:
        // its thumbnail and the shaders of its tile would be made on the first frames of the next opening
        applyLayout(layout);
        if (warmedCovers()) {
            return QStringLiteral("done");
        }
    }
    // (and not under a full-screen game: building the scene would cost it frames)
    if (isRunning() || effects->isScreenLocked() || effects->hasActiveFullScreenEffect() || KiriFullScreen::active(effects->activeWindow())) {
        // something else is on screen: the compositor must not stall now, so try again later
        if (m_warmRetries++ < 5) {
            QTimer::singleShot(10000, this, [this, layout]() {
                warm(layout);
            });
        }
        return QStringLiteral("busy");
    }
    QElapsedTimer timer;
    timer.start();
    resetLayoutCurrent();
    applyLayout(layout);
    m_open = false;
    m_gesture = false;
    m_progress = 0;
    if (!acquire()) {
        return QStringLiteral("refused");
    }
    const qint64 built = timer.elapsed();
    const auto render = [this]() {
        // the window thumbnails draw their windows only when KWin is about to paint a frame (WindowThumbnailSource
        // listens to preFrameRender), and no frame is painted here: without this the tiles would have no picture, and
        // the first opening would still draw all the windows and build the tile shaders for them
        effects->makeOpenGLContextCurrent();
        Q_EMIT effects->scene()->preFrameRender();
        for (LogicalOutput *output : effects->screens()) {
            if (QuickSceneView *view = viewForScreen(output)) {
                view->update(nullptr);
            }
        }
    };
    // closed, half and fully open, so that what only the opening overview draws (the zoomed rows, the blur passes) is built too
    for (const double p : {0.0, 0.5, 1.0}) {
        m_progress = p;
        Q_EMIT progressChanged();
        render();
    }
    m_progress = 0;
    Q_EMIT progressChanged();
    m_warmed = true;
    if (m_warmedKeys.size() > 2000) {
        // windows that closed long ago: start the list over
        m_warmedKeys.clear();
    }
    for (auto it = m_deskIds.cbegin(); it != m_deskIds.cend(); ++it) {
        for (const QString &w : it.value()) {
            m_warmedKeys.insert(it.key() + QLatin1Char('|') + w);
        }
    }
    m_openCall = 0;
    m_progressAnimating = false;
    run(false);
    logFrames();
    effects->addRepaintFull();
    qCInfo(KIRI_OVERVIEW).nospace() << "warm-up: scene built in " << built << " ms, drawn in " << timer.elapsed() - built << " ms";
    return QStringLiteral("ok");
}

bool OverviewEffect::warmedCovers() const
{
    if (!m_warmed) {
        return false;
    }
    for (auto it = m_deskIds.cbegin(); it != m_deskIds.cend(); ++it) {
        for (const QString &w : it.value()) {
            if (!m_warmedKeys.contains(it.key() + QLatin1Char('|') + w)) {
                return false;
            }
        }
    }
    return true;
}

QString OverviewEffect::open(const QString &layout)
{
    FT_SCOPE("open");
    if (!isRunning()) {
        resetLayoutCurrent();
        // the first opening (before the idle warm-up came) or one with a window the warm-up has not seen: build and draw the
        // scene now, before it shows, so its first frame already has every tile painted
        if (!m_viewsStale) {
            applyLayout(layout);
            if (!warmedCovers()) {
                warm(layout);
            }
        }
    }
    applyLayout(layout);
    // not running counts as closed whatever m_open says
    if (!isRunning() || !m_open || m_gesture) {
        startOpen();
    }
    return QStringLiteral("ok");
}

QString OverviewEffect::close()
{
    FT_SCOPE("close");
    if (isRunning() && (m_open || m_gesture)) {
        m_open = false;
        m_gesture = false;
        startProgress(0.0, progressVelocity());
        syncKeyGrab();
        Q_EMIT closingChanged();
    } else if (!isRunning()) {
        m_open = false;
        m_gesture = false;
    }
    return QStringLiteral("ok");
}

QString OverviewEffect::toggle(const QString &layout)
{
    FT_SCOPE("toggle");
    if (isRunning() && m_open && !m_gesture) {
        applyLayout(layout);
        return close();
    }
    return open(layout);
}

QString OverviewEffect::setLayout(const QString &layout)
{
    FT_SCOPE("setLayout");
    if (isRunning()) {
        // the script sends one whenever its layout changed: they are applied once, on the frame that paints them
        m_pendingLayout = layout;
        effects->addRepaintFull();
    }
    return QStringLiteral("ok");
}

QString OverviewEffect::gesture(const QString &json)
{
    FT_SCOPE("gesture");
    const QJsonObject obj = QJsonDocument::fromJson(json.toUtf8()).object();
    if (obj.contains(QStringLiteral("layout"))) {
        const QJsonValue l = obj.value(QStringLiteral("layout"));
        if (!isRunning()) {
            resetLayoutCurrent();
        }
        applyLayout(l.isString() ? l.toString() : jsonString(l.toObject()));
    }
    if (obj.contains(QStringLiteral("p"))) {
        if (effects->isScreenLocked()) {
            return QStringLiteral("locked");
        }
        const double p = std::clamp(obj.value(QStringLiteral("p")).toDouble(), -0.05, 1.05);
        if (!isRunning() && p != 0 && !acquire()) {
            return QStringLiteral("refused");
        }
        m_gesture = true;
        m_open = true;
        m_progressAnimating = false;
        m_progress = p;
        syncKeyGrab();
        Q_EMIT progressChanged();
        Q_EMIT closingChanged();
        effects->addRepaintFull();
    }
    if (obj.contains(QStringLiteral("settle"))) {
        const bool open = obj.value(QStringLiteral("settle")).toBool();
        const double v = obj.value(QStringLiteral("v")).toDouble();
        m_gesture = false;
        if (isRunning()) {
            m_open = open;
            startProgress(open ? 1.0 : 0.0, v, true);
        } else if (open && !effects->isScreenLocked()) {
            startOpen(true);
        } else {
            m_open = false;
        }
        syncKeyGrab();
        Q_EMIT closingChanged();
    }
    return QStringLiteral("ok");
}

void OverviewEffect::queue(const QString &json)
{
    m_events << json;
    while (m_events.size() > 256) {
        m_events.removeFirst();
    }
}

QString OverviewEffect::poll()
{
    FT_SCOPE("poll");
    QString out = QStringLiteral("{\"open\":%1,\"run\":%3,\"p\":%2,\"events\":[")
                      .arg(isRunning() && m_open ? QStringLiteral("true") : QStringLiteral("false"))
                      .arg(m_progress, 0, 'f', 4)
                      .arg(isRunning() ? QStringLiteral("true") : QStringLiteral("false"));
    out += m_events.join(QLatin1Char(','));
    out += QStringLiteral("]}");
    m_events.clear();
    return out;
}


void OverviewEffect::activateWindow(const QString &windowId, const QString &desktopId, int desktopIndex, const QString &output)
{
    if (now() < m_noCloseUntil) {
        return;
    }
    queue(jsonString({{"t", "activate"}, {"w", windowId}, {"d", desktopId}, {"o", output}}));
    Ws &ws = m_ws[output];
    ws.pendingCurrent = desktopIndex;
    ws.pendingUntil = now() + 600;
    if (std::abs(ws.target - desktopIndex) > 1e-6) {
        startWorkspace(ws, desktopIndex);
    }
    close();
}

void OverviewEffect::activateDesktop(int desktopIndex, const QString &output)
{
    if (now() < m_noCloseUntil) {
        return;
    }
    queue(jsonString({{"t", "goto"}, {"i", desktopIndex}, {"o", output}}));
    Ws &ws = m_ws[output];
    ws.pendingCurrent = desktopIndex;
    ws.pendingUntil = now() + 600;
    if (std::abs(ws.target - desktopIndex) > 1e-6) {
        startWorkspace(ws, desktopIndex);
    }
    close();
}

void OverviewEffect::goToDesktop(int index, const QString &output)
{
    Ws &ws = m_ws[output];
    index = std::clamp(index, 0, std::max(0, ws.count - 1));
    if (index == ws.pendingCurrent || (ws.pendingCurrent < 0 && index == ws.layoutCurrent)) {
        return;
    }
    queue(jsonString({{"t", "goto"}, {"i", index}, {"o", output}}));
    ws.pendingCurrent = index;
    ws.pendingUntil = now() + 600;
    startWorkspace(ws, index);
}

void OverviewEffect::stepDesktop(int direction, const QString &output)
{
    goToDesktop(int(std::lround(m_ws[output].target)) + direction, output);
}

// a tiled window is held in the overview: the script takes it out of its column so the others re-lay out
void OverviewEffect::dragStarted(const QString &windowId, const QString &output)
{
    queue(jsonString({{"t", "dragstart"}, {"w", windowId}, {"o", output}}));
}

void OverviewEffect::dragCancelled(const QString &windowId, const QString &output)
{
    queue(jsonString({{"t", "dragend"}, {"w", windowId}, {"o", output}}));
}

void OverviewEffect::dropWindow(const QString &windowId, const QString &desktopId, int column, int tile, const QString &output)
{
    m_noCloseUntil = now() + 700;
    queue(jsonString({{"t", "drop"}, {"w", windowId}, {"d", desktopId}, {"c", column}, {"i", tile}, {"o", output}}));
}

void OverviewEffect::dropFloating(const QString &windowId, const QString &desktopId, qreal x, qreal y, const QString &output)
{
    m_noCloseUntil = now() + 700;
    queue(jsonString({{"t", "dropf"}, {"w", windowId}, {"d", desktopId}, {"x", x}, {"y", y}, {"o", output}}));
}

void OverviewEffect::scrollView(const QString &desktopId, qreal delta, const QString &output, bool gesture)
{
    const QString key = output + QLatin1Char('/') + desktopId;
    auto it = m_scrolls.find(key);
    if (it == m_scrolls.end()) {
        return;
    }
    it->target += delta;
    it->shown = it->target;
    it->hasPublished = true;
    it->animating = false;
    it->localUntil = now() + 400;
    it->gesture = gesture;
    m_viewOffsets.insert(key, it->shown);
    queue(jsonString({{"t", "scroll"}, {"d", desktopId}, {"x", it->target}, {"o", output}}));
    Q_EMIT viewOffsetsChanged();
    effects->addRepaintFull();
}

// like the normal view: full-screen and maximized windows have square corners
QVariantMap OverviewEffect::tileLook(const QString &windowId)
{
    FT_SCOPE("tileLook");
    QVariantMap look{{QStringLiteral("blur"), false}, {QStringLiteral("round"), m_cornerRadius > 0}};
    EffectWindow *w = effects->findWindow(QUuid::fromString(windowId));
    if (!w) {
        return look;
    }
    look[QStringLiteral("blur")] = m_blur.blurs(w);
    // the thumbnail's texture holds the whole visible window, shadow included: where the frame is in it (0..1)
    const RectF visible = w->window()->visibleGeometry();
    const qreal left = std::floor(visible.left()), top = std::floor(visible.top());
    const qreal texW = std::ceil(visible.right()) - left, texH = std::ceil(visible.bottom()) - top;
    const RectF frame = w->frameGeometry();
    if (texW > 0 && texH > 0) {
        look[QStringLiteral("crop")] = QVariantList{(frame.left() - left) / texW, (frame.top() - top) / texH, frame.width() / texW, frame.height() / texH};
    }
    // bare: the normal view paints the window without ring, border and rounded corners, as it fills its screen or its
    // maximize area (kiri_decorations' expanded windows; a windowed full-screen one keeps them); the overview fades them
    // out towards the hand-over
    bool bare = w->isFullScreen() && !w->screen();
    if (!bare) {
        if (const auto *output = w->screen()) {
            const auto screen = output->geometry();
            bare = frame.width() >= screen.width() - 0.5 && frame.height() >= screen.height() - 0.5;
            if (!bare && w->isNormalWindow()) {
                const auto area = effects->clientArea(MaximizeArea, w);
                bare = area.width() > 0 && frame.width() >= area.width() - 0.5 && frame.height() >= area.height() - 0.5
                    && frame.left() <= area.left() + 0.5 && frame.top() <= area.top() + 0.5;
            }
        }
    }
    look[QStringLiteral("bare")] = bare;
    // the normal view draws the shadow under normal windows and dialogs, not under expanded (maximized, full-screen) ones
    look[QStringLiteral("shadow")] = m_winShadowOn && !bare && !w->isSpecialWindow() && (w->isNormalWindow() || w->isDialog());
    if (m_cornerRadius > 0) {
        look[QStringLiteral("round")] = !w->isSpecialWindow() && (w->isNormalWindow() || w->isDialog()) && !bare;
    }
    return look;
}

double OverviewEffect::moveCurve(double ms) const
{
    const double factor = NiriAnim::timeFactor();
    return factor > 0 ? NiriAnim::moveSpring().value(ms / 1000.0 / factor) : 0.0;
}

double OverviewEffect::moveDuration() const
{
    return NiriAnim::moveSpring().duration() * NiriAnim::timeFactor() * 1000.0;
}

double OverviewEffect::closeDuration() const
{
    return NiriAnim::closeAnim().duration() * NiriAnim::timeFactor() * 1000.0;
}

bool OverviewEffect::windowGone(const QString &windowId) const
{
    const EffectWindow *w = effects->findWindow(QUuid(windowId));
    return !w || w->isDeleted();
}

int OverviewEffect::glideStart(int kind, double from, double to)
{
    const double factor = NiriAnim::timeFactor();
    if (factor <= 0) {
        return -1;
    }
    const NiriAnim::Config &config = NiriAnim::config();
    const NiriAnim::Spec &spec = kind == 3 ? config.windowClose : kind == 2 ? config.windowOpen : kind == 1 ? config.windowResize : config.windowMovement;
    const NiriAnim::Anim anim = spec.make(from, to, 0.0, factor);
    if (anim.isOff() || anim.duration() <= 0) {
        return -1;
    }
    const int handle = m_glideSeq++;
    // it starts when it was asked for, on the frames' clock: the next frame paints the time passed since then, like a window that
    // starts animating in kiri_motion (its start is the wall clock), so a tile and the real window it hands over to agree
    const qint64 sinceFrame = m_lastFrame > 0 ? std::clamp<qint64>(now() - m_lastFrame, 0, 100) : 0;
    m_glides.insert(handle, Glide{anim, m_anim + sinceFrame});
    effects->addRepaintFull();
    return handle;
}

double OverviewEffect::glideValue(int handle) const
{
    const auto it = m_glides.constFind(handle);
    return it == m_glides.constEnd() ? 0.0 : it->anim.value((m_anim - it->start) / 1000.0);
}

bool OverviewEffect::glideDone(int handle) const
{
    const auto it = m_glides.constFind(handle);
    return it == m_glides.constEnd() || it->anim.isDone((m_anim - it->start) / 1000.0);
}

void OverviewEffect::glideFree(int handle)
{
    m_glides.remove(handle);
}

double OverviewEffect::animMs(double ms) const
{
    return ms * NiriAnim::timeFactor();
}

QVariantMap OverviewEffect::blurPasses() const
{
    const BlurMatch::Passes passes = BlurMatch::passes();
    return {{QStringLiteral("iterations"), passes.iterations},
            {QStringLiteral("offset"), passes.offset},
            {QStringLiteral("saturation"), passes.saturation},
            {QStringLiteral("noise"), passes.noise}};
}

QString OverviewEffect::storeState(const QString &json)
{
    // the newest state wins: a write that has not begun when the next one arrives is replaced, one thread writes at a time
    struct Slot
    {
        QMutex lock;
        QString path;
        QString state;
        bool pending = false;
        bool writing = false;
    };
    static Slot slot;
    const QJsonObject obj = QJsonDocument::fromJson(json.toUtf8()).object();
    QString path = obj.value(QStringLiteral("path")).toString();
    if (path.startsWith(QLatin1String("file:"))) {
        path = QUrl(path).toLocalFile();
    }
    if (path.isEmpty() || !obj.contains(QStringLiteral("state"))) {
        return QStringLiteral("bad");
    }
    {
        const QMutexLocker locker(&slot.lock);
        slot.path = path;
        slot.state = obj.value(QStringLiteral("state")).toString();
        slot.pending = true;
        if (slot.writing) {
            return QStringLiteral("ok");
        }
        slot.writing = true;
    }
    QThreadPool::globalInstance()->start([] {
        for (;;) {
            QString path, state;
            {
                const QMutexLocker locker(&slot.lock);
                if (!slot.pending) {
                    slot.writing = false;
                    return;
                }
                slot.pending = false;
                path = slot.path;
                state = slot.state;
            }
            // the same file and key the script's own QtCore.Settings reads (group KiriState, key state)
            QSettings settings(path, QSettings::IniFormat);
            settings.beginGroup(QStringLiteral("KiriState"));
            settings.setValue(QStringLiteral("state"), state);
            settings.endGroup();
            settings.sync();
        }
    });
    return QStringLiteral("ok");
}

QString OverviewEffect::setStyle(const QString &json)
{
    FT_SCOPE("setStyle");
    const QJsonDocument doc = QJsonDocument::fromJson(json.toUtf8());
    if (doc.isObject()) {
        m_style = doc.object();
        m_styleSet = true;
        loadHotCorner();
    }
    return QString();
}

void OverviewEffect::requestClose()
{
    if (now() < m_noCloseUntil) {
        return;
    }
    close();
}

void OverviewEffect::focusColumn(const QString &desktopId, int direction, const QString &output)
{
    queue(jsonString({{"t", "focuscol"}, {"d", desktopId}, {"dir", direction}, {"o", output}}));
}

// niri's overview_scroll_swipe_gesture for a touchpad: a vertical scroll drags the desktops, a horizontal one scrolls the view; a scroll ends after a pause in the events
void OverviewEffect::touchpadScroll(qreal right, qreal down, const QString &desktopId, const QString &output)
{
    Ws &ws = m_ws[output];
    if (!m_open || ws.count < 1) {
        return;
    }
    if (m_swipeOn && m_swipeOutput != output) {
        // fingers moved to another screen: the scroll on the first one is over
        endTouchpadScroll();
    }
    if (!m_swipeOn) {
        m_swipeOn = true;
        m_swipeAxis = 0;
        m_swipeAccX = m_swipeAccY = 0;
        m_swipeTracker = NiriSwipe::SwipeTracker();
        m_swipeStart = ws.index;
        m_swipeDesktop = desktopId;
        m_swipeOutput = output;
        ws.animating = false;
        ws.target = ws.index;
        m_swipeEnd.setSingleShot(true);
        m_swipeEnd.setInterval(120);
        disconnect(&m_swipeEnd, nullptr, this, nullptr);
        connect(&m_swipeEnd, &QTimer::timeout, this, &OverviewEffect::endTouchpadScroll);
    }
    m_swipeEnd.start();
    if (m_swipeAxis == 0) {
        // the first events of a scroll nearly always carry a bit of the other axis: wait for a few px of travel, then the larger side wins
        m_swipeAccX += right;
        m_swipeAccY += down;
        if (std::hypot(m_swipeAccX, m_swipeAccY) < 16.0) {
            return;
        }
        m_swipeAxis = std::abs(m_swipeAccY) > std::abs(m_swipeAccX) ? 2 : 1;
        right = m_swipeAccX;
        down = m_swipeAccY;
    }
    m_swipeVertical = m_swipeAxis == 2;
    if (m_swipeVertical) {
        // like niri's workspace_switch_gesture_update: the zoom reduces the effect somewhat
        const double zoom = m_zoom;
        const double scale = (zoom - 1.0) / 2.5 + 1.0;
        m_swipeTracker.push(down / scale, now());
        NiriSwipe::RubberBand band = NiriSwipe::WorkspaceGesture::Band;
        band.limit /= zoom;
        ws.index = band.clamp(0, std::max(0, ws.count - 1), m_swipeStart + m_swipeTracker.pos() / NiriSwipe::WorkspaceGesture::Movement);
        ws.target = ws.index;
        m_wsTick++;
        Q_EMIT wsIndexChanged();
        effects->addRepaintFull();
    } else {
        scrollView(m_swipeDesktop, right, output, true);
    }
}

QString OverviewEffect::debugScroll(double right, double down)
{
    const QString key = m_scrolls.isEmpty() ? QString() : m_scrolls.keys().first();
    const int slash = key.indexOf(QLatin1Char('/'));
    if (slash < 0) {
        return QStringLiteral("none");
    }
    touchpadScroll(right, down, key.mid(slash + 1), key.left(slash));
    return QStringLiteral("%1 %2").arg(m_swipeAxis).arg(m_scrolls.value(key).target, 0, 'f', 1);
}

void OverviewEffect::endTouchpadScroll()
{
    if (!m_swipeOn) {
        return;
    }
    m_swipeOn = false;
    if (m_swipeAxis != 2) {
        return;
    }
    Ws &ws = m_ws[m_swipeOutput];
    // like niri's workspace_switch_gesture_end
    m_swipeTracker.push(0.0, now());
    const double zoom = m_zoom;
    NiriSwipe::RubberBand band = NiriSwipe::WorkspaceGesture::Band;
    band.limit /= zoom;
    const double movement = NiriSwipe::WorkspaceGesture::Movement;
    const double hi = std::max(0, ws.count - 1);
    double velocity = m_swipeTracker.velocity() / movement;
    const double currentPos = m_swipeTracker.pos() / movement;
    const double end = std::clamp(m_swipeStart + m_swipeTracker.projectedEndPos() / movement, 0.0, hi);
    velocity *= band.clampDerivative(0, hi, m_swipeStart + currentPos);
    const int target = int(std::lround(end));
    ws.target = target;
    ws.spring = makeWorkspace(ws.index, target, velocity, NiriAnim::gestureTimeFactor()); // the fingers' own release, the same with animations off
    ws.factor = NiriAnim::gestureTimeFactor();
    ws.start = animStart();
    ws.animating = true;
    queue(jsonString({{"t", "goto"}, {"i", target}, {"o", m_swipeOutput}}));
    ws.pendingCurrent = target;
    ws.pendingUntil = now() + 600;
    effects->addRepaintFull();
}

// like niri's dnd_scroll_gesture_scroll: the desktops follow the drag at the top/bottom edge
void OverviewEffect::dndEdgeWorkspace(qreal delta, const QString &output)
{
    Ws &ws = m_ws[output];
    if (ws.count < 1) {
        return;
    }
    ws.animating = false;
    ws.index = std::clamp(ws.index + delta, 0.0, double(ws.count - 1));
    ws.target = ws.index;
    m_dndWs = true;
    m_dndOutput = output;
    m_wsTick++;
    Q_EMIT wsIndexChanged();
    effects->addRepaintFull();
}

void OverviewEffect::dndEdgeEnd(const QString &)
{
    if (!m_dndWs) {
        return;
    }
    m_dndWs = false;
    Ws &ws = m_ws[m_dndOutput];
    const int target = int(std::lround(ws.index));
    startWorkspace(ws, target);
    queue(jsonString({{"t", "goto"}, {"i", target}, {"o", m_dndOutput}}));
    ws.pendingCurrent = target;
    ws.pendingUntil = now() + 600;
}

} // namespace KWin
