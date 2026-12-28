/*
    Klass overview. License: GPL-3.0-or-later.
*/
#include <chrono>
#include "OverviewEffect.h"
#include "KlassFullScreen.h"

#include "effect/effecthandler.h"
#include "effect/effectwindow.h"
#include "window.h"
#include "workspace.h"

#include "core/output.h"
#include "scene/item.h"
#include "scene/surfaceitem.h"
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
#include <QDir>
#include <QFileInfo>
#include <QFileSystemWatcher>
#include <QKeyEvent>
#include <QKeySequence>
#include <QStandardPaths>
#include <QStringList>
#include "KlassDBus.h"
#include <ctime>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusPendingCallWatcher>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMutex>
#include <QMutexLocker>
#include <QSettings>
#include <QSaveFile>
#include <QTemporaryFile>
#include <QJsonObject>
#include <QLoggingCategory>
#include <QRegularExpression>
#include <algorithm>
#include <cmath>
#include <QTimer>
#include <QGuiApplication>
#include <QMatrix4x4>
#include <QVector3D>
#include <QVector4D>
#include <core/colorspace.h>
#include <QPalette>
#include <functional>
#include <QUrl>

Q_LOGGING_CATEGORY(KLASS_OVERVIEW, "klass.overview", QtInfoMsg)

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

// Layouts are sent again whenever a window moves or a desktop scrolls. They are structurally identical when only the
// desktop "scroll" values differ: those updates must not rebuild the desktop id sets or reload the QML model.
bool sameLayoutObjectExcept(const QJsonObject &a, const QJsonObject &b, const char *skip)
{
    for (auto it = a.begin(); it != a.end(); ++it) {
        if (it.key() == QLatin1String(skip)) {
            continue;
        }
        const auto jt = b.constFind(it.key());
        if (jt == b.constEnd() || *jt != it.value()) {
            return false;
        }
    }
    for (auto it = b.begin(); it != b.end(); ++it) {
        if (it.key() == QLatin1String(skip)) {
            continue;
        }
        if (!a.contains(it.key())) {
            return false;
        }
    }
    return true;
}

bool sameLayoutScreen(const QJsonObject &a, const QJsonObject &b)
{
    if (!sameLayoutObjectExcept(a, b, "desktops")) {
        return false;
    }
    const QJsonArray da = a.value(QStringLiteral("desktops")).toArray();
    const QJsonArray db = b.value(QStringLiteral("desktops")).toArray();
    if (da.size() != db.size()) {
        return false;
    }
    for (qsizetype i = 0; i < da.size(); ++i) {
        if (!sameLayoutObjectExcept(da.at(i).toObject(), db.at(i).toObject(), "scroll")) {
            return false;
        }
    }
    return true;
}

bool sameLayoutStructure(const QJsonObject &a, const QJsonObject &b)
{
    const QJsonArray sa = a.value(QStringLiteral("screens")).toArray();
    const QJsonArray sb = b.value(QStringLiteral("screens")).toArray();
    if (sa.isEmpty() || sb.isEmpty()) {
        if (!sa.isEmpty() || !sb.isEmpty()) {
            return false;
        }
        return sameLayoutScreen(a, b);
    }
    if (!sameLayoutObjectExcept(a, b, "screens") || sa.size() != sb.size()) {
        return false;
    }
    for (qsizetype i = 0; i < sa.size(); ++i) {
        if (!sameLayoutScreen(sa.at(i).toObject(), sb.at(i).toObject())) {
            return false;
        }
    }
    return true;
}

// klass_motion still has a window animation (move, resize, open or close) running: the scene must stay up until the real
// windows are at rest too, so the hand-over from the tiles cannot pop if a layout change happened during the close.
bool motionBusy()
{
    QObject *motion = KWin::effects->property("klassMotionObject").value<QObject *>();
    if (!motion) {
        return false;
    }
    int busy = 0;
    return QMetaObject::invokeMethod(motion, "debugBusy", Qt::DirectConnection, Q_RETURN_ARG(int, busy)) && busy > 0;
}

// QuickSceneView's private QuickViewItem is created as a direct SurfaceItem child of the scene's overlay item and normally
// keeps Item's default sRGB color description. The overview paints its pixels directly in the output blending color space
// (tiles via their shader, everything else through the DstConvert layer), so declare its surface as that space too: KWin
// then composites the HDR / wide-gamut colors without clipping them through sRGB.
// Item::setColorDescription/setRenderingIntent are protected in KWin's Scene Item API and the QuickSceneView's private
// QuickViewItem is not exported, so there is no public accessor to call here. This accessor derives from Item only to
// name the inherited protected members; it is only ever invoked on a real KWin::Item (verified with dynamic_cast to
// SurfaceItem below). Layout and vtable are unchanged (the helper adds no data or virtuals), but this relies on KWin's
// Item still having those protected setters; revisit it when the KWin headers change.
struct ItemColorExposer : KWin::Item
{
    static void setDescription(KWin::Item *item, const std::shared_ptr<KWin::ColorDescription> &description)
    {
        if (item) {
            static_cast<ItemColorExposer *>(item)->setColorDescription(description);
        }
    }
    static void setIntent(KWin::Item *item, KWin::RenderingIntent intent)
    {
        if (item) {
            static_cast<ItemColorExposer *>(item)->setRenderingIntent(intent);
        }
    }
};

void syncViewSpace(KWin::QuickSceneView *view, KWin::LogicalOutput *output, bool srgbTarget)
{
    if (!view || !output || !KWin::effects || !KWin::effects->scene()) {
        return;
    }
    const std::shared_ptr<KWin::ColorDescription> &target = srgbTarget ? KWin::ColorDescription::sRGB : output->blendingColor();
    if (!target) {
        return;
    }
    const KWin::Rect geometry = view->geometry();
    const QPointF pos(geometry.x(), geometry.y());
    const QSizeF size(geometry.width(), geometry.height());
    for (KWin::Item *item : KWin::effects->scene()->overlayItem()->childItems()) {
        if (!item || !item->isVisible()) {
            continue;
        }
        auto *surface = dynamic_cast<KWin::SurfaceItem *>(item);
        if (!surface) {
            continue;
        }
        if (surface->position() != pos || surface->size() != size) {
            continue;
        }
        // RelativeColorimetricWithBPC has the same black-point-compensated conversion matrix as Perceptual, but KWin
        // only runs the HDR tone mapper for RenderingIntent::Perceptual. Without that, rendering the view into an SDR
        // render target (KWin screencast / screenshots, which use sRGB) would tone-map every overview pixel from the
        // output's 409 nit peak down to 80 nits and darken the whole overview on hand-over to the desktop.
        if (surface->colorDescription() != target) {
            ItemColorExposer::setDescription(surface, target);
        }
        if (surface->renderingIntent() != KWin::RenderingIntent::RelativeColorimetricWithBPC) {
            ItemColorExposer::setIntent(surface, KWin::RenderingIntent::RelativeColorimetricWithBPC);
        }
        return;
    }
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
                m_effect->invokeKlassAction(b.action);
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
        const KConfigGroup group = config.group(QStringLiteral("klass"));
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
        m_effect->noteKeyboardModifiers(event->modifiers);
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
        KlassModifierOnly::cancel();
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
        addGroup(config.group(QStringLiteral("klass")), {QStringLiteral("overview"), QStringLiteral("overview-open"), QStringLiteral("overview-close")});
        // the session (lock, logout), power, audio, media and screenshots: every shortcut of these components
        for (const QString &component : {QStringLiteral("ksmserver"), QStringLiteral("kmix"), QStringLiteral("org_kde_powerdevil"), QStringLiteral("mediacontrol")}) {
            addGroup(config.group(component), {});
        }
        // a modifier bound alone to a Klass shortcut (Meta = Overview: toggle). The launcher's own Meta tap is not in this group,
        // so it stays swallowed.
        addAlone(config.group(QStringLiteral("klass")));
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

// the compositor thread's own CPU time (KLASS_OVERVIEW_FRAMES): what a frame costs when nothing else competes for the CPU
static qint64 threadCpuUs()
{
    timespec ts;
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts);
    return qint64(ts.tv_sec) * 1000000 + ts.tv_nsec / 1000;
}



// KLASS_OVERVIEW_FRAMES: logs a handler that took more than 3 ms of the compositor thread (wall time and CPU time)
namespace
{
struct FtScope
{
    const char *name;
    qint64 wall0, cpu0;
    static bool on()
    {
        static const bool value = qEnvironmentVariableIsSet("KLASS_OVERVIEW_FRAMES");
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
        static const qint64 limit = qEnvironmentVariable("KLASS_OVERVIEW_FRAMES").toLongLong() > 1 ? qEnvironmentVariable("KLASS_OVERVIEW_FRAMES").toLongLong() : 3000;
        if (wall > limit) {
            qCInfo(KLASS_OVERVIEW).nospace() << "EV " << wall0 / 1000 << " " << name << " wall=" << wall << " cpu=" << cpu;
        }
    }
};
}
#define FT_SCOPE(n) FtScope ftScope_(n)

// kwinrc's mtime+size, to notice theme settings written by kwriteconfig6 (klass/ThemePanel) which send no KConfigWatcher
// notification: the overview reloads the Glass/ShapeCorners colours when it opens instead of showing the previous mode.
// klass also records the active mode in its private state file at the end of every switch; include it so a mode change
// is noticed even when only the wallpaper or another shared setting changed (and while the overview is already open).
static QStringList scheduleFiles()
{
    const QString xdgState = qEnvironmentVariable("XDG_STATE_HOME");
    const QString stateHome = xdgState.isEmpty() ? QDir::homePath() + QStringLiteral("/.local/state") : xdgState;
    return {stateHome + QStringLiteral("/klass/schedule"), QDir::homePath() + QStringLiteral("/.klass-schedule")};
}

static qint64 themeStamp()
{
    qint64 stamp = 0;
    const QFileInfo info(QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + QStringLiteral("/kwinrc"));
    if (info.exists()) {
        stamp = info.lastModified().toMSecsSinceEpoch() * 4099 + info.size();
    }
    for (const QString &path : scheduleFiles()) {
        const QFileInfo schedule(path);
        if (schedule.exists()) {
            stamp = stamp * 31 + schedule.lastModified().toMSecsSinceEpoch() * 17 + schedule.size();
        }
    }
    return stamp;
}

// KConfig stores a Colour as "r,g,b" (or "#rrggbb"), while Klass's colours may also be named scheme roles
static QColor shapeConfigColor(const QString &value, const QColor &fallback)
{
    const QString text = value.trimmed();
    const QStringList parts = text.split(QLatin1Char(','));
    if (parts.size() >= 3) {
        bool okR = false, okG = false, okB = false;
        const int r = parts[0].trimmed().toInt(&okR);
        const int g = parts[1].trimmed().toInt(&okG);
        const int b = parts[2].trimmed().toInt(&okB);
        if (okR && okG && okB) {
            int a = 255;
            if (parts.size() > 3) {
                bool okA = false;
                const int parsed = parts[3].trimmed().toInt(&okA);
                if (okA) {
                    a = std::clamp(parsed, 0, 255);
                }
            }
            return QColor(std::clamp(r, 0, 255), std::clamp(g, 0, 255), std::clamp(b, 0, 255), a);
        }
    }
    const QColor color = KlassColor::parseOr(text, fallback);
    return color.isValid() ? color : fallback;
}

static QColor shapePaletteColor(bool active, int role, int alpha)
{
    const QPalette palette = QGuiApplication::palette();
    const int count = static_cast<int>(QPalette::NColorRoles);
    if (role < 0 || role >= count) {
        role = static_cast<int>(QPalette::Highlight);
    }
    QColor color = palette.color(active ? QPalette::Active : QPalette::Inactive, static_cast<QPalette::ColorRole>(role));
    if (!color.isValid()) {
        color = KlassColor::accent();
    }
    color.setAlpha(std::clamp(alpha, 0, 255));
    return color;
}

void OverviewEffect::reconfigure(ReconfigureFlags)
{
    KlassColor::reload();
    loadShapeCorners();
    refreshBlurPasses();
    m_themeStamp = themeStamp();
    loadHotCorner();
    NiriAnim::reload();
    Q_EMIT optionsChanged();
    effects->addRepaintFull();
}

static QVariantMap blurPassesMap(const BlurMatch::Passes &passes)
{
    const QColor tint = passes.tint;
    const double tintGray = tint.alpha() > 0 ? 0.299 * tint.redF() + 0.587 * tint.greenF() + 0.114 * tint.blueF() : 0.0;
    return {
        {QStringLiteral("iterations"), passes.iterations},
        {QStringLiteral("offset"), passes.offset},
        {QStringLiteral("radiusScale"), passes.radiusScale},
        {QStringLiteral("saturation"), passes.saturation},
        {QStringLiteral("noise"), passes.noise},
        {QStringLiteral("glassKernel"), passes.glassKernel},
        {QStringLiteral("brightness"), passes.brightness},
        {QStringLiteral("contrast"), passes.contrast},
        {QStringLiteral("oklabSaturation"), passes.oklabSaturation},
        {QStringLiteral("saturationCompensation"), passes.saturationCompensation},
        {QStringLiteral("tintR"), tint.redF()},
        {QStringLiteral("tintG"), tint.greenF()},
        {QStringLiteral("tintB"), tint.blueF()},
        {QStringLiteral("tintStrength"), tint.alphaF()},
        {QStringLiteral("tintGray"), tintGray},
        {QStringLiteral("autoTintAlpha"), passes.autoTintAlpha},
        {QStringLiteral("autoTintAlphaMin"), passes.autoTintAlphaMin},
        {QStringLiteral("autoTintAlphaMax"), passes.autoTintAlphaMax},
        {QStringLiteral("edgeLighting"), passes.edgeLighting},
        {QStringLiteral("edgeSize"), passes.edgeSize},
        {QStringLiteral("refractionNormalPow"), passes.refractionNormalPow}};
}

void OverviewEffect::refreshBlurPasses()
{
    QVariantMap decoration = blurPassesMap(BlurMatch::passes(true));
    QVariantMap content = blurPassesMap(BlurMatch::passes(false));
    if (m_decorationBlurPasses == decoration && m_contentBlurPasses == content) {
        return;
    }
    m_decorationBlurPasses = std::move(decoration);
    m_contentBlurPasses = std::move(content);
    m_blurRevision++;
    Q_EMIT blurChanged();
    if (isRunning()) {
        effects->addRepaintFull();
    }
}

void OverviewEffect::syncThemeIfChanged()
{
    const qint64 stamp = themeStamp();
    if (stamp == m_themeStamp) {
        return;
    }
    m_themeStamp = stamp;
    loadShapeCorners();
    refreshBlurPasses();
    Q_EMIT optionsChanged();
}

void OverviewEffect::loadShapeCorners()
{
    ShapeStyle next;
    next.loaded = effects->isEffectLoaded(QStringLiteral("kwin4_effect_shapecorners"));
    auto config = KSharedConfig::openConfig(QStringLiteral("kwinrc"));
    config->reparseConfiguration();
    const KConfigGroup group = config->group(QStringLiteral("Round-Corners"));
    next.activeRadius = std::max(0.0, group.readEntry("Size", 20.0));
    next.inactiveRadius = std::max(0.0, group.readEntry("InactiveCornerRadius", 20.0));
    next.useSquircle = group.readEntry("UseSquircleShape", true);
    next.squircleBlend = std::clamp(group.readEntry("Squircleness", 0.55), 0.0, 1.0);
    next.includeNormal = group.readEntry("IncludeNormalWindows", true);
    next.includeDialogs = group.readEntry("IncludeDialogs", true);
    next.inclusions = group.readEntry("Inclusions", QStringList());
    next.exclusions = group.readEntry("Exclusions", QStringList());
    next.disableRoundTile = group.readEntry("DisableRoundTile", true);
    next.disableOutlineTile = group.readEntry("DisableOutlineTile", true);
    next.disableRoundMaximize = group.readEntry("DisableRoundMaximize", true);
    next.disableOutlineMaximize = group.readEntry("DisableOutlineMaximize", true);
    next.disableRoundFullScreen = group.readEntry("DisableRoundFullScreen", true);
    next.disableOutlineFullScreen = group.readEntry("DisableOutlineFullScreen", true);

    const auto readOutline = [&](bool active, const char *thicknessKey, const char *usePaletteKey, const char *paletteKey,
                                 const char *colorKey, const char *alphaKey, const char *gradientKey, const char *color2Key,
                                 const char *angleKey, double thicknessDefault, int paletteDefault, int alphaDefault,
                                 const QString &colorDefault, const QString &color2Default, double angleDefault) {
        ShapeOutline out;
        out.thickness = std::max(0.0, group.readEntry(thicknessKey, thicknessDefault));
        const int alpha = std::clamp(group.readEntry(alphaKey, alphaDefault), 0, 255);
        if (group.readEntry(usePaletteKey, false)) {
            out.color1 = shapePaletteColor(active, group.readEntry(paletteKey, paletteDefault), alpha);
        } else {
            out.color1 = shapeConfigColor(group.readEntry(colorKey, colorDefault), QColor(Qt::black));
            out.color1.setAlpha(alpha);
        }
        if (group.readEntry(gradientKey, false)) {
            out.color2 = shapeConfigColor(group.readEntry(color2Key, color2Default), QColor(Qt::white));
            out.angle = group.readEntry(angleKey, angleDefault);
        } else {
            out.color2 = out.color1;
            out.angle = 0;
        }
        return out;
    };

    next.active[0] = readOutline(true, "OutlineThickness", "ActiveOutlineUsePalette", "ActiveOutlinePalette", "OutlineColor",
                                 "ActiveOutlineAlpha", "OutlineIsGradient", "OutlineColor2", "OutlineGradientAngle", 1.0, 12, 255,
                                 QStringLiteral("#000000"), QStringLiteral("#000000"), 45.0);
    next.active[1] = readOutline(true, "SecondOutlineThickness", "ActiveSecondOutlineUsePalette", "ActiveSecondOutlinePalette",
                                 "SecondOutlineColor", "ActiveSecondOutlineAlpha", "SecondOutlineIsGradient", "SecondOutlineColor2",
                                 "SecondOutlineGradientAngle", 1.0, 12, 85, QStringLiteral("#ffffff"), QStringLiteral("#ffffff"), 45.0);
    next.active[2] = readOutline(true, "OuterOutlineThickness", "ActiveOuterOutlineUsePalette", "ActiveOuterOutlinePalette",
                                 "OuterOutlineColor", "ActiveOuterOutlineAlpha", "OuterOutlineIsGradient", "OuterOutlineColor2",
                                 "OuterOutlineGradientAngle", 0.0, 12, 255, QStringLiteral("#000000"), QStringLiteral("#000000"), 45.0);
    next.inactive[0] = readOutline(false, "InactiveOutlineThickness", "InactiveOutlineUsePalette", "InactiveOutlinePalette",
                                   "InactiveOutlineColor", "InactiveOutlineAlpha", "InactiveOutlineIsGradient", "InactiveOutlineColor2",
                                   "InactiveOutlineGradientAngle", 1.0, 12, 255, QStringLiteral("#000000"), QStringLiteral("#000000"), 45.0);
    next.inactive[1] = readOutline(false, "InactiveSecondOutlineThickness", "InactiveSecondOutlineUsePalette", "InactiveSecondOutlinePalette",
                                   "InactiveSecondOutlineColor", "InactiveSecondOutlineAlpha", "InactiveSecondOutlineIsGradient",
                                   "InactiveSecondOutlineColor2", "InactiveSecondOutlineGradientAngle", 1.0, 12, 85,
                                   QStringLiteral("#ffffff"), QStringLiteral("#ffffff"), 45.0);
    next.inactive[2] = readOutline(false, "InactiveOuterOutlineThickness", "InactiveOuterOutlineUsePalette", "InactiveOuterOutlinePalette",
                                   "InactiveOuterOutlineColor", "InactiveOuterOutlineAlpha", "InactiveOuterOutlineIsGradient",
                                   "InactiveOuterOutlineColor2", "InactiveOuterOutlineGradientAngle", 0.0, 12, 255,
                                   QStringLiteral("#000000"), QStringLiteral("#000000"), 45.0);

    m_shape = next;
    m_shapeActive = shapeMap(true);
    m_shapeInactive = shapeMap(false);
}

QVariantMap OverviewEffect::shapeMap(bool active) const
{
    QVariantMap out;
    const ShapeOutline *outlines = active ? m_shape.active : m_shape.inactive;
    out.insert(QStringLiteral("radius"), active ? m_shape.activeRadius : m_shape.inactiveRadius);
    out.insert(QStringLiteral("squircle"), m_shape.useSquircle);
    out.insert(QStringLiteral("blend"), m_shape.squircleBlend);
    out.insert(QStringLiteral("o1t"), outlines[0].thickness);
    out.insert(QStringLiteral("o1c1"), outlines[0].color1);
    out.insert(QStringLiteral("o1c2"), outlines[0].color2);
    out.insert(QStringLiteral("o1a"), outlines[0].angle);
    out.insert(QStringLiteral("o2t"), outlines[1].thickness);
    out.insert(QStringLiteral("o2c1"), outlines[1].color1);
    out.insert(QStringLiteral("o2c2"), outlines[1].color2);
    out.insert(QStringLiteral("o2a"), outlines[1].angle);
    out.insert(QStringLiteral("o3t"), outlines[2].thickness);
    out.insert(QStringLiteral("o3c1"), outlines[2].color1);
    out.insert(QStringLiteral("o3c2"), outlines[2].color2);
    out.insert(QStringLiteral("o3a"), outlines[2].angle);
    return out;
}

static QString shapeCaptionAfterDash(const QString &caption)
{
    static const QString sep = QStringLiteral(" — ");
    const qsizetype index = caption.indexOf(sep);
    return index < 0 ? caption : caption.mid(index + sep.size());
}

bool OverviewEffect::shapeExcluded(const EffectWindow *w, bool &included) const
{
    const QString cls = w->windowClass();
    const QString caption = shapeCaptionAfterDash(w->caption());
    const auto matches = [&](const QStringList &patterns) {
        for (const QString &pattern : patterns) {
            if (!pattern.isEmpty() && (cls.contains(pattern, Qt::CaseInsensitive) || caption.contains(pattern, Qt::CaseInsensitive))) {
                return true;
            }
        }
        return false;
    };
    included = matches(m_shape.inclusions);
    return matches(m_shape.exclusions);
}

bool OverviewEffect::shapeHasOutline(const ShapeOutline outlines[3])
{
    for (int i = 0; i < 3; i++) {
        if (outlines[i].thickness > 0.0 && outlines[i].color1.alpha() > 0 && outlines[i].color2.alpha() > 0) {
            return true;
        }
    }
    return false;
}

bool OverviewEffect::shapeIsMaximized(const EffectWindow *w) const
{
    const KWin::Window *window = w->window();
    if (window && window->maximizeMode() == MaximizeFull) {
        return true;
    }
    const RectF frame = w->frameGeometry();
    const RectF area = effects->clientArea(MaximizeArea, w);
    const qreal scale = w->screen() ? std::max<qreal>(0.1, w->screen()->scale()) : 1.0;
    const qreal tolerance = std::max<qreal>(1.0, 0.5 + 1.0 / scale);
    return std::abs(frame.x() - area.x()) <= tolerance && std::abs(frame.y() - area.y()) <= tolerance
        && std::abs(frame.width() - area.width()) <= tolerance && std::abs(frame.height() - area.height()) <= tolerance;
}

bool OverviewEffect::shapeIsTiled(const EffectWindow *w) const
{
    if (!m_shape.disableRoundTile && !m_shape.disableOutlineTile) {
        return false;
    }
    const RectF area = effects->clientArea(MaximizeArea, w);
    if (area.width() <= 0 || area.height() <= 0) {
        return false;
    }
    struct Frame
    {
        RectF geometry;
        bool target = false;
    };
    QList<Frame> frames;
    const auto windows = effects->stackingOrder();
    for (EffectWindow *other : windows) {
        if (!other) {
            continue;
        }
        if (other != w) {
            if (!(other->isNormalWindow() || other->isDialog()) || other->isSpecialWindow() || other->isMinimized() || other->isHidden()
                || other->screen() != w->screen()) {
                continue;
            }
        }
        frames.append(Frame{other->frameGeometry(), other == w});
    }
    const auto checkOrientation = [&](bool vertical) {
        const double start = vertical ? area.y() : area.x();
        const double end = vertical ? area.y() + area.height() : area.x() + area.width();
        QList<bool> used(frames.size(), false);
        std::function<bool(double, double, int, bool)> walk = [&](double cursor, double gap, int depth, bool seen) {
            if (std::abs(cursor - end) <= 1.0) {
                return depth >= 2 && seen;
            }
            if (cursor > end || depth > 5) {
                return false;
            }
            for (int i = 0; i < frames.size(); i++) {
                const Frame &f = frames[i];
                const double fstart = vertical ? f.geometry.y() : f.geometry.x();
                const double fsize = vertical ? f.geometry.height() : f.geometry.width();
                if (fsize <= 0 || used[i] || std::abs(fstart - cursor) > 1.0) {
                    continue;
                }
                used[i] = true;
                if (walk(cursor + fsize + gap, gap, depth + 1, seen || f.target)) {
                    return true;
                }
                used[i] = false;
            }
            return false;
        };
        for (int i = 0; i < frames.size(); i++) {
            const Frame &f = frames[i];
            const double fstart = vertical ? f.geometry.y() : f.geometry.x();
            const double fsize = vertical ? f.geometry.height() : f.geometry.width();
            const double gap = fstart - start;
            if (fsize <= 0 || gap < -1.0 || gap > 40.0) {
                continue;
            }
            std::fill(used.begin(), used.end(), false);
            used[i] = true;
            if (walk(fstart + fsize + gap, gap, 1, f.target)) {
                return true;
            }
        }
        return false;
    };
    return checkOrientation(false) || checkOrientation(true);
}

OverviewEffect::OverviewEffect()
{
    if (qEnvironmentVariableIsSet("KLASS_OVERVIEW_FRAMES")) {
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
                qCInfo(KLASS_OVERVIEW).nospace() << "STALL " << wall / 1000 << " wall=" << wall - last->first << " cpu=" << cpu - last->second << " run=" << isRunning();
            }
            *last = {wall, cpu};
        });
        dog->start();
    }
    // keep the views alive after the overview closes, so opening it again right away reuses them
#ifndef KLASS_KWIN_66 // KWin 6.6 has no view caching: the views are built again at every opening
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
    const auto watchColor = [this](LogicalOutput *output) {
        connect(output, &LogicalOutput::blendingColorChanged, this, [this]() {
            m_colorRevision++;
            for (LogicalOutput *o : effects->screens()) {
                syncViewSpace(viewForScreen(o), o, m_targetSrgb);
            }
            Q_EMIT optionsChanged();
            effects->addRepaintFull();
        });
    };
    for (LogicalOutput *output : effects->screens()) {
        watchColor(output);
    }
    connect(effects, &EffectsHandler::screenAdded, this, watchColor);
    connect(workspace(), &Workspace::outputOrderChanged, this, &OverviewEffect::mainScreenChanged);
    m_clock.start();
    KlassDBus::registerObject(QStringLiteral("/KlassOverview"), this);
    setSource(QUrl(QStringLiteral("qrc:/klass/overview/qml/Main.qml")));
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
        // The overview draws window thumbnails. KWin renders them offscreen during preFrameRender, before the frame's
        // prePaintScreen, but Qt Quick only learns of the new texture in the event loop, after that frame: the view is
        // repainted a frame late, and the thumbnail source then still waits for its fence, so every second frame would be
        // skipped and a video would show at half its rate unless the pointer moved (each move repainted the scene again).
        // Marking the view dirty here, before prepainting, lets QuickSceneEffect draw the fresh thumbnail in the same frame.
        connect(w, &EffectWindow::windowDamaged, this, [this](EffectWindow *window) {
            if (!isRunning()) {
                return;
            }
            if (LogicalOutput *screen = window ? window->screen() : nullptr) {
                if (QuickSceneView *view = viewForScreen(screen)) {
                    view->markDirty();
                }
            } else {
                for (LogicalOutput *output : effects->screens()) {
                    if (QuickSceneView *view = viewForScreen(output)) {
                        view->markDirty();
                    }
                }
            }
            // A repaint is asked for here too: the scene of the real desktop underneath the overview can hold the
            // damage, and the overview shows the window only through its thumbnail, which is drawn in preFrameRender
            effects->addRepaintFull();
        });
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
    KlassColor::reload();
    loadShapeCorners();
    refreshBlurPasses();
    m_themeStamp = themeStamp();
    loadHotCorner();
    m_animWatch = NiriAnim::watch(this);
    // the Plasma accent and the colour scheme can change at any time
    m_colorWatcher = KConfigWatcher::create(KSharedConfig::openConfig(QStringLiteral("kdeglobals")));
    // a scheme change notifies many groups at once: one reload for all of them
    m_colorReload.setSingleShot(true);
    connect(&m_colorReload, &QTimer::timeout, this, [this]() {
        KlassColor::reload();
        loadShapeCorners();
        loadHotCorner();
        Q_EMIT optionsChanged();
    });
    connect(m_colorWatcher.data(), &KConfigWatcher::configChanged, this, [this](const KConfigGroup &group) {
        if (PlasmaAccent::isAccentGroup(group.name())) {
            m_colorReload.start(0);
        }
    });
    // klass's state schedule records the active mode at the end of every theme switch; watch it so a running
    // overview (and its cached blur textures) refreshes immediately, even when kwinrc itself is unchanged.
    m_themeWatcher = new QFileSystemWatcher(this);
    auto watchSchedule = [this]() {
        for (const QString &schedulePath : scheduleFiles()) {
            if (QFileInfo::exists(schedulePath) && !m_themeWatcher->files().contains(schedulePath)) {
                m_themeWatcher->addPath(schedulePath);
            }
        }
        QString dir = QFileInfo(scheduleFiles().constFirst()).absolutePath();
        while (!QDir().exists(dir)) {
            const QString parent = QFileInfo(dir).absolutePath();
            if (parent == dir || parent == QDir::homePath()) {
                dir.clear();
                break;
            }
            dir = parent;
        }
        if (!dir.isEmpty() && !m_themeWatcher->directories().contains(dir)) {
            m_themeWatcher->addPath(dir);
        }
    };
    watchSchedule();
    connect(m_themeWatcher, &QFileSystemWatcher::fileChanged, this, [this, watchSchedule](const QString &path) {
        if (!scheduleFiles().contains(path)) {
            return;
        }
        QTimer::singleShot(0, this, [this, watchSchedule]() {
            watchSchedule();
            syncThemeIfChanged();
            if (isRunning()) {
                effects->addRepaintFull();
            }
        });
        QTimer::singleShot(250, this, watchSchedule);
    });
    connect(m_themeWatcher, &QFileSystemWatcher::directoryChanged, this, [this, watchSchedule](const QString &) {
        watchSchedule();
        syncThemeIfChanged();
        if (isRunning()) {
            effects->addRepaintFull();
        }
    });

    m_watcher = KConfigWatcher::create(KSharedConfig::openConfig(QStringLiteral("kwinrc")));
    connect(m_watcher.data(), &KConfigWatcher::configChanged, this, [this](const KConfigGroup &group) {
        const QString name = group.name();
        bool theme = false;
        if (name == QLatin1String("Round-Corners") || name == QLatin1String("Plugins")) {
            loadShapeCorners();
            Q_EMIT optionsChanged();
            theme = true;
        }
        // Glass's tint, colour grading, blur passes and force-blur match live in [Effect-blurplus]; a morning/noon theme
        // switch changes TintColor there while ShapeCorners' outline colours change in [Round-Corners].
        if (name == QLatin1String("Effect-blurplus") || name == QLatin1String("Plugins")) {
            refreshBlurPasses();
            theme = true;
        }
        if (theme) {
            m_themeStamp = themeStamp();
        }
        if (name == QLatin1String("Script-klass") || name == QLatin1String("Plugins")) {
            loadHotCorner();
        }
    });
    if (input()) {
        m_pointerPos = input()->globalPointer();
        m_metaHeld = input()->keyboardModifiers().testFlag(Qt::MetaModifier);
        m_keyFilter = std::make_unique<InhibitedKeyFilter>(this);
        input()->installInputEventFilter(m_keyFilter.get());
        m_keyGate = std::make_unique<OverviewKeyGate>(this);
        input()->installInputEventFilter(m_keyGate.get());
    }
    effects->setProperty("klassOverviewObject", QVariant::fromValue<QObject *>(this));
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

// niri's hot corner: the 1x1 pixel at the top-left of an output toggles the overview once per entry; no button may be held, a full-screen window covers it; a pointer check, not KWin's screen edge; the toggle goes through Klass's "overview" shortcut
// a gradient's first colour, standing in for it; `fallback` without one
static QColor gradientFrom(const QString &gradient, const QColor &fallback)
{
    for (const auto &[name, value] : KlassColor::gradientParts(gradient)) {
        if (name == QLatin1String("from")) {
            return KlassColor::parseOr(value, fallback);
        }
    }
    return fallback;
}

void OverviewEffect::loadHotCorner()
{
    auto config = KSharedConfig::openConfig(QStringLiteral("kwinrc"));
    config->reparseConfiguration();
    const KConfigGroup klass = config->group(QStringLiteral("Script-klass"));
    m_hotCorner = config->group(QStringLiteral("Plugins")).readEntry("klassEnabled", false) && klass.readEntry("hotCorner", true);
    m_corners[0] = klass.readEntry("hotCornerTopLeft", true);
    m_corners[1] = klass.readEntry("hotCornerTopRight", false);
    m_corners[2] = klass.readEntry("hotCornerBottomLeft", false);
    m_corners[3] = klass.readEntry("hotCornerBottomRight", false);
    m_cornersOn = m_hotCorner;
    m_outputs.clear();
    const QJsonObject overrides = QJsonDocument::fromJson(klass.readEntry("outputOverrides", QString()).toUtf8()).object();
    for (auto it = overrides.constBegin(); it != overrides.constEnd(); ++it) {
        const QJsonObject entry = it.value().toObject();
        OutputOptions options;
        options.id = it.key().toLower();
        options.backdrop = KlassColor::parseOr(entry.value(QStringLiteral("backdropColor")).toString(), QColor());
        if (entry.contains(QStringLiteral("hotCorners"))) {
            const QJsonObject corners = entry.value(QStringLiteral("hotCorners")).toObject();
            options.hasCorners = true;
            options.cornersOn = corners.value(QStringLiteral("enabled")).toBool(true);
            options.corners[0] = corners.value(QStringLiteral("topLeft")).toBool(false);
            options.corners[1] = corners.value(QStringLiteral("topRight")).toBool(false);
            options.corners[2] = corners.value(QStringLiteral("bottomLeft")).toBool(false);
            options.corners[3] = corners.value(QStringLiteral("bottomRight")).toBool(false);
            if (options.cornersOn && config->group(QStringLiteral("Plugins")).readEntry("klassEnabled", false)) {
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
        return m_styleSet && m_style.contains(QLatin1String(key)) ? m_style.value(QLatin1String(key)).toVariant() : klass.readEntry(key, fallback);
    };
    const qreal zoom = std::clamp(style("overviewZoom", 0.5).toDouble(), 0.05, 1.0);
    m_backdrop = KlassColor::parseOr(style("overviewBackdropColor", QStringLiteral("#262626")).toString(), QColor(0x26, 0x26, 0x26));
    m_backdropBlur = style("overviewBackdropBlur", false).toBool();
    m_backdropBlurRadius = std::clamp(style("overviewBackdropBlurRadius", 48).toInt(), 0, 64);
    m_desktopCornerRadius = std::max(0, style("overviewDesktopCornerRadius", 0).toInt());
    m_minimap = style("overviewMinimap", false).toBool();
    m_shadowOn = style("overviewShadowEnabled", true).toBool();
    m_shadowSoftness = style("overviewShadowSoftness", 40.0).toDouble();
    m_shadowSpread = style("overviewShadowSpread", 10.0).toDouble();
    m_shadowOffsetX = style("overviewShadowOffsetX", 0.0).toDouble();
    m_shadowOffsetY = style("overviewShadowOffsetY", 10.0).toDouble();
    m_shadowColor = KlassColor::parseOr(style("overviewShadowColor", QStringLiteral("#00000050")).toString(), QColor(0, 0, 0, 0x50));
    // klass_decorations' window shadow; an inactive window's is the configured colour at 3/4 of its alpha unless set
    m_winShadowOn = style("shadowEnabled", false).toBool();
    m_winShadowOffsetX = style("shadowOffsetX", 0).toDouble();
    m_winShadowOffsetY = style("shadowOffsetY", 5).toDouble();
    m_winShadowSoftness = std::max(0.0, style("shadowSoftness", 30).toDouble());
    m_winShadowSpread = style("shadowSpread", 5).toDouble();
    m_winShadowBehind = style("shadowDrawBehindWindow", false).toBool();
    m_winShadowColor = KlassColor::parseOr(style("shadowColor", QStringLiteral("#00000077")).toString(), QColor(0, 0, 0, 0x77));
    m_winShadowInactive = m_winShadowColor;
    m_winShadowInactive.setAlphaF(m_winShadowColor.alphaF() * 0.75);
    if (const QString inactive = style("shadowInactiveColor", QString()).toString(); !inactive.isEmpty()) {
        m_winShadowInactive = KlassColor::parseOr(inactive, m_winShadowInactive);
    }
    m_ringOn = style("focusRingEnabled", true).toBool();
    m_ringWidth = style("focusRingWidth", 4).toInt();
    m_ringColor = KlassColor::parseOr(style("focusRingActiveColor", QStringLiteral("#7fc8ff")).toString(), QColor(0x7f, 0xc8, 0xff));
    if (style("focusRingUseAccent", false).toBool()) {
        m_ringColor = KlassColor::accent();
    }
    m_ringColor = gradientFrom(style("focusRingActiveGradient", QString()).toString(), m_ringColor);
    m_borderOn = style("borderEnabled", false).toBool();
    m_borderWidth = std::max(0, style("borderWidth", 4).toInt());
    m_borderActive = KlassColor::parseOr(style("borderActiveColor", QStringLiteral("#ffc87f")).toString(), QColor(0xff, 0xc8, 0x7f));
    if (style("borderUseAccent", false).toBool()) {
        m_borderActive = KlassColor::accent();
    }
    m_borderActive = gradientFrom(style("borderActiveGradient", QString()).toString(), m_borderActive);
    m_borderInactive = KlassColor::parseOr(style("borderInactiveColor", QStringLiteral("#505050")).toString(), QColor(0x50, 0x50, 0x50));
    m_borderInactive = gradientFrom(style("borderInactiveGradient", QString()).toString(), m_borderInactive);
    m_cornerRadius = std::max(0, style("cornerRadius", 0).toInt());
    m_hintColor = KlassColor::parseOr(style("insertHintColor", QStringLiteral("#7fc8ff80")).toString(), QColor(127, 200, 255, 128));
    m_insertHintEnabled = style("insertHintEnabled", true).toBool();
    // the accent gives the colour, the configured colour keeps its transparency; a gradient still wins
    if (style("insertHintUseAccent", false).toBool() && style("insertHintGradient", QString()).toString().isEmpty()) {
        const int alpha = m_hintColor.alpha();
        m_hintColor = KlassColor::accent();
        m_hintColor.setAlpha(alpha);
    }
    m_windowIcons = style("overviewWindowIcons", false).toBool();
    m_windowTitles = style("overviewWindowTitles", QStringLiteral("off")).toString();
    qCInfo(KLASS_OVERVIEW) << "overview ring" << m_ringOn << m_ringWidth << m_ringColor.name();
    m_dnd = {
        {QStringLiteral("viewWidth"), klass.readEntry("dndEdgeViewScrollTriggerWidth", 30.0)},
        {QStringLiteral("viewDelay"), klass.readEntry("dndEdgeViewScrollDelay", 100)},
        {QStringLiteral("viewSpeed"), klass.readEntry("dndEdgeViewScrollMaxSpeed", 1500.0)},
        {QStringLiteral("wsHeight"), klass.readEntry("dndEdgeWorkspaceSwitchTriggerHeight", 50.0)},
        {QStringLiteral("wsDelay"), klass.readEntry("dndEdgeWorkspaceSwitchDelay", 450)},
        {QStringLiteral("wsSpeed"), klass.readEntry("dndEdgeWorkspaceSwitchMaxSpeed", 1500.0)},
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

void OverviewEffect::pointerMoved(const QPointF &pos, const QPointF &, Qt::MouseButtons buttons, Qt::MouseButtons, Qt::KeyboardModifiers modifiers, Qt::KeyboardModifiers)
{
    noteKeyboardModifiers(modifiers);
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
    const bool inside = inHotCorner(pos) && (buttons == Qt::NoButton || isRunning());
    const bool was = std::exchange(m_insideCorner, inside);
    if (!inside || was || effects->isScreenLocked()) {
        return;
    }
    invokeAction(QStringLiteral("overview"), true);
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
        if (w->isNormalWindow() && !klassInvisible(w) && !w->isMinimized() && w->isOnCurrentDesktop() && w->isOnCurrentActivity()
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
        qCDebug(KLASS_OVERVIEW) << "dnd hold activates" << hit->caption();
        effects->activateWindow(hit);
    }
}

void OverviewEffect::invokeKlassAction(const QString &action)
{
    invokeAction(action, false);
}

void OverviewEffect::invokeAction(const QString &action, bool pointer)
{
    const auto send = [this](const QString &name) {
        QDBusMessage message = QDBusMessage::createMethodCall(QStringLiteral("org.kde.kglobalaccel"), QStringLiteral("/component/klass"),
                                                              QStringLiteral("org.kde.kglobalaccel.Component"), QStringLiteral("invokeShortcut"));
        message << name;
        auto *watcher = new QDBusPendingCallWatcher(QDBusConnection::sessionBus().asyncCall(message), this);
        connect(watcher, &QDBusPendingCallWatcher::finished, watcher, [name](QDBusPendingCallWatcher *w) {
            if (w->isError()) {
                qCWarning(KLASS_OVERVIEW) << "invoking the Klass shortcut" << name << "failed:" << w->error().message();
            }
            w->deleteLater();
        });
    };
    if (pointer) {
        send(QStringLiteral("pointer-shortcut"));
    }
    send(action);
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
    const bool wasRunning = isRunning();
    setRunning(on);
    if (wasRunning != isRunning()) {
        Q_EMIT activeChanged();
    }
    if (!on) {
        if (m_targetSrgb) {
            m_targetSrgb = false;
            Q_EMIT targetSpaceChanged();
        }
        m_visibleRefs.clear();
        return;
    }
    for (LogicalOutput *output : effects->screens()) {
        syncViewSpace(viewForScreen(output), output, m_targetSrgb);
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
    // a reload builds the new instance before this one is deleted: only unpublish our own registration
    if (effects->property("klassOverviewObject").value<QObject *>() == this) {
        effects->setProperty("klassOverviewObject", QVariant());
    }
    KlassDBus::unregisterObject(QStringLiteral("/KlassOverview"), this);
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
        qCInfo(KLASS_OVERVIEW).nospace() << "animation: first frame " << m_firstFrameMs << " ms, "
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

// klass_swipe's picture of the view (see SwipeEffect::viewState): while a 3-finger swipe or its settle runs, the strip is
// painted from it, so it moves exactly like the windows outside the overview do: with the fingers, then with niri's
// spring from the release velocity
QVariantMap OverviewEffect::swipeState() const
{
    QObject *swipe = effects->property("klassSwipeObject").value<QObject *>();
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
        if (motionBusy()) {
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

void OverviewEffect::prePaintScreen(ScreenPrePaintData &data KLASS_PT_DECL)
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
        static const bool timing = qEnvironmentVariableIsSet("KLASS_OVERVIEW_FRAMES");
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
        static const bool trace = qEnvironmentVariableIsSet("KLASS_OVERVIEW_TRACE");
        if (trace) {
            QString shown;
            for (auto it = m_scrolls.cbegin(); it != m_scrolls.cend(); ++it) {
                shown += QStringLiteral(" %1=%2").arg(it.key()).arg(it->shown, 0, 'f', 1);
            }
            qCInfo(KLASS_OVERVIEW).nospace() << "TRACE view " << std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count() / 1000 << " progress=" << m_progress << shown;
            qCInfo(KLASS_OVERVIEW).nospace() << "TRACE frame running=" << isRunning() << " open=" << m_open << " closedZoom=" << m_closedZoom << " progress=" << m_progress
                                            << " ws=" << m_wsTick << " pending=" << pendingSwitch(t);
        }
    } else {
        m_moving = false;
    }
    if (m_progTraceOn && m_progTrace.size() < 20000) {
        m_progTrace << QStringLiteral("[%1,%2,%3]").arg(now()).arg(m_progress, 0, 'f', 4).arg(m_scrolls.isEmpty() ? 0.0 : m_scrolls.cbegin()->shown, 0, 'f', 2);
    }
    if (isRunning()) {
        const bool srgbTarget = data.frame == nullptr;
        if (srgbTarget != m_targetSrgb) {
            m_targetSrgb = srgbTarget;
            Q_EMIT targetSpaceChanged();
            for (LogicalOutput *output : effects->screens()) {
                if (QuickSceneView *view = viewForScreen(output)) {
                    view->markDirty();
                }
            }
        }
        for (LogicalOutput *output : effects->screens()) {
            syncViewSpace(viewForScreen(output), output, m_targetSrgb);
        }
    }
    flushPointer();
    static const bool timing = qEnvironmentVariableIsSet("KLASS_OVERVIEW_FRAMES");
    if (timing && isRunning()) {
        const auto us = [] { return std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); };
        const qint64 q0 = us();
        m_ftCpu = threadCpuUs();
        QuickSceneEffect::prePaintScreen(data KLASS_PT_ARG);
        m_ftPre = us() - q0;
        m_ftStart = q0;
        return;
    }
    QuickSceneEffect::prePaintScreen(data KLASS_PT_ARG);
}

void OverviewEffect::prePaintWindow(RenderView *view, EffectWindow *w, WindowPrePaintData &data KLASS_PT_DECL)
{
    static const bool trace = qEnvironmentVariableIsSet("KLASS_OVERVIEW_TRACE");
    if (trace && w->isNormalWindow() && !w->isOnCurrentDesktop()) {
        qCInfo(KLASS_OVERVIEW).nospace() << "TRACE other-desktop window painted: " << w->caption() << " running=" << isRunning() << " open=" << m_open
                                        << " closedZoom=" << m_closedZoom << " progress=" << m_progress << " ws=" << m_wsTick << " refs=" << m_visibleRefs.size();
    }
    QuickSceneEffect::prePaintWindow(view, w, data KLASS_PT_ARG);
}

// the next frame is asked for once this one is painted, or KWin draws it only when something else changes
void OverviewEffect::postPaintScreen()
{
    static const bool timing = qEnvironmentVariableIsSet("KLASS_OVERVIEW_FRAMES");
    if (timing && isRunning() && m_ftStart > 0) {
        const qint64 end = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
        // FT: start (ms), gap since the last frame start (us), layout apply, tick, QuickSceneEffect::prePaintScreen, prePaint-to-postPaint
        qCInfo(KLASS_OVERVIEW).nospace() << "FT " << m_ftStart / 1000 << " gap=" << (m_ftLast ? m_ftStart - m_ftLast : 0) << " apply=" << m_ftApply << " tick=" << m_ftTick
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
        qCWarning(KLASS_OVERVIEW) << "bad layout json";
        return;
    }
    const QJsonObject obj = doc.object();
    const qint64 t = now();
    // one layout, or one per screen when the desktops are per screen
    QJsonArray screens = obj.value(QStringLiteral("screens")).toArray();
    if (screens.isEmpty()) {
        screens.append(obj);
    }

    const bool structureSame = m_hasLayoutObject && sameLayoutStructure(m_lastLayoutObject, obj);
    const bool layoutSame = structureSame && layout == m_layout;
    const bool idle = !isRunning();
    QSet<QString> seen;
    bool offsetsChanged = false;
    bool scrollChanged = false;
    QVariantMap scrolls;
    if (!structureSame) {
        m_deskIds.clear();
    }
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
            scrolls.insert(id, scroll);
            if (!structureSame) {
                seen.insert(id);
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
                if (it->published != scroll) {
                    it->published = scroll;
                }
            }
            if (it == m_scrolls.end()) {
                Scroll sc;
                sc.shown = sc.target = sc.published = scroll;
                it = m_scrolls.insert(id, sc);
                m_viewOffsets.insert(id, scroll);
                offsetsChanged = true;
                scrollChanged = true;
            } else if (idle) {
                // nothing of the overview is on screen: the first frame must show the strip where the script put it
                if (it->target != scroll || it->shown != scroll || it->animating) {
                    scrollChanged = true;
                }
                it->target = it->shown = scroll;
                it->animating = false;
                it->localUntil = 0;
                const auto shown = m_viewOffsets.constFind(id);
                if (shown == m_viewOffsets.constEnd() || shown->toDouble() != scroll) {
                    m_viewOffsets.insert(id, scroll);
                    offsetsChanged = true;
                }
            } else if (t < it->localUntil) {
                // the user is scrolling it (right-drag, touchpad scroll): the layout lags behind and answers an older
                // message; taking it as the target would pull the strip back under the pointer for a frame.
                // It is only remembered (published): the script's place, clamped at the strip's ends, is taken when the user stops
            } else if (std::abs(scroll - it->target) > 0.5) {
                it->target = scroll;
                scrollChanged = true;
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
    if (!structureSame) {
        for (auto it = m_scrolls.begin(); it != m_scrolls.end();) {
            if (!seen.contains(it.key())) {
                m_viewOffsets.remove(it.key());
                offsetsChanged = true;
                it = m_scrolls.erase(it);
            } else {
                ++it;
            }
        }
    }

    m_layout = layout;
    m_layoutScrolls = scrolls;
    m_lastLayoutObject = obj;
    m_hasLayoutObject = true;
    if (structureSame) {
        // Only the desktop scrolls changed: the tiles and desktop rows stay as they are, and the scroll spring moves
        // the strip. Nothing of the QML model needs to be rebuilt.
        if (!layoutSame) {
            Q_EMIT layoutScrollsChanged();
        }
        if (offsetsChanged) {
            Q_EMIT viewOffsetsChanged();
        }
        if (isRunning() && scrollChanged) {
            effects->addRepaintFull();
        }
        return;
    }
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
    // Klass's own desktop switch is taken over below; KWin's effects (its overview, window switcher, screenshot) keep the screen
    if (const Effect *active = effects->activeFullScreenEffect();
        active && active != this && QByteArrayView(active->metaObject()->className()) != QByteArrayView("KWin::DesktopSwitchEffect")) {
        return false;
    }
    syncThemeIfChanged();
    // a touch drag that was cut off by the last closing (no end phase ever came) must not block this one
    m_touch = false;
    if (m_zoom != m_zoomConfig) {
        m_zoom = m_zoomConfig;
        Q_EMIT optionsChanged();
    }
    // the zoom starts from where the animating effects' pictures are now, so nothing jumps
    effects->setProperty("klassOverviewOpening", true);
    effects->setProperty("klassOverviewOpening", QVariant());
    if (effects->hasActiveFullScreenEffect() && effects->activeFullScreenEffect() != this) {
        effects->setActiveFullScreenEffect(nullptr);
    }
    const QVariantMap rects = effects->property("klassMotionRects").toMap();
    const QVariant visual = effects->property("klassSwitchVisual");
    effects->setProperty("klassMotionRects", QVariant());
    effects->setProperty("klassSwitchVisual", QVariant());
    m_openCall = now();
    m_closedZoom = false;
#ifndef KLASS_KWIN_66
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
    const QVariantMap visuals = effects->property("klassSwitchVisuals").toMap();
    effects->setProperty("klassSwitchVisuals", QVariant());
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
    if (isRunning() || effects->isScreenLocked() || effects->hasActiveFullScreenEffect() || KlassFullScreen::active(effects->activeWindow())) {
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
    qCInfo(KLASS_OVERVIEW).nospace() << "warm-up: scene built in " << built << " ms, drawn in " << timer.elapsed() - built << " ms";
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
    syncThemeIfChanged();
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
        if (layout == m_layout || layout == m_pendingLayout) {
            return QStringLiteral("ok");
        }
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

void OverviewEffect::removeDesktop(const QString &desktopId, const QString &output)
{
    if (now() < m_noCloseUntil || desktopId.isEmpty()) {
        return;
    }
    queue(jsonString({{"t", "remove"}, {"d", desktopId}, {"o", output}}));
}

void OverviewEffect::noteKeyboardModifiers(Qt::KeyboardModifiers modifiers)
{
    const bool held = modifiers.testFlag(Qt::MetaModifier);
    if (held == m_metaHeld) {
        return;
    }
    m_metaHeld = held;
    Q_EMIT metaHeldChanged();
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

void OverviewEffect::dropWindowNew(const QString &windowId, int edge, const QString &output)
{
    m_noCloseUntil = now() + 700;
    queue(jsonString({{"t", "dropnew"}, {"w", windowId}, {"e", edge < 0 ? -1 : 1}, {"o", output}}));
}

void OverviewEffect::dropFloatingNew(const QString &windowId, int edge, qreal x, qreal y, const QString &output)
{
    m_noCloseUntil = now() + 700;
    queue(jsonString({{"t", "dropfnew"}, {"w", windowId}, {"e", edge < 0 ? -1 : 1}, {"x", x}, {"y", y}, {"o", output}}));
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
    QVariantMap look{{QStringLiteral("blur"), false}, {QStringLiteral("contentBlur"), false}, {QStringLiteral("round"), m_cornerRadius > 0},
                     {QStringLiteral("outline"), false}, {QStringLiteral("shape"), false}};
    EffectWindow *w = effects->findWindow(QUuid::fromString(windowId));
    if (!w) {
        return look;
    }
    look[QStringLiteral("blur")] = m_blur.blurs(w);
    look[QStringLiteral("contentBlur")] = look[QStringLiteral("blur")].toBool() && m_blur.usesContentBlur(w);
    // the thumbnail's texture holds the whole visible window, shadow included: where the frame is in it (0..1)
    const RectF visible = w->window()->visibleGeometry();
    const qreal left = std::floor(visible.left()), top = std::floor(visible.top());
    const qreal texW = std::ceil(visible.right()) - left, texH = std::ceil(visible.bottom()) - top;
    const RectF frame = w->frameGeometry();
    if (texW > 0 && texH > 0) {
        look[QStringLiteral("crop")] = QVariantList{(frame.left() - left) / texW, (frame.top() - top) / texH, frame.width() / texW, frame.height() / texH};
    }
    // bare: the normal view paints the window without ring, border and rounded corners, as it fills its screen or its
    // maximize area (klass_decorations' expanded windows; a windowed full-screen one keeps them); the overview fades them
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
    bool shapeApplied = false;
    if (m_shape.loaded && w->window() && !(w->windowClass().trimmed().isEmpty() && w->caption().trimmed().isEmpty())) {
        bool included = false;
        const bool excluded = shapeExcluded(w, included);
        const QString firstClass = w->windowClass().split(QLatin1Char(' ')).constFirst();
        static const QSet<QString> hardExceptions{
            QStringLiteral("kwin"), QStringLiteral("kwin_x11"), QStringLiteral("kwin_wayland"), QStringLiteral("kscreenlocker_greet"),
            QStringLiteral("ksmserver"), QStringLiteral("krunner"), QStringLiteral("ksplashqml"), QStringLiteral("ksmserver-logout-greeter"),
        };
        const bool hardExcluded = hardExceptions.contains(firstClass);
        const bool kind = (w->isNormalWindow() && m_shape.includeNormal) || (w->isDialog() && m_shape.includeDialogs) || included;
        if (!excluded && !hardExcluded && kind) {
            const bool fullScreen = w->isFullScreen();
            const bool maximized = shapeIsMaximized(w);
            const bool tiled = shapeIsTiled(w);
            const bool anyRadius = m_shape.activeRadius > 0 || m_shape.inactiveRadius > 0;
            const bool round = anyRadius && !(fullScreen && m_shape.disableRoundFullScreen) && !(maximized && m_shape.disableRoundMaximize)
                && !(tiled && m_shape.disableRoundTile);
            const bool outlineAllowed = !(fullScreen && m_shape.disableOutlineFullScreen) && !(maximized && m_shape.disableOutlineMaximize)
                && !(tiled && m_shape.disableOutlineTile);
            const bool anyOutline = shapeHasOutline(m_shape.active) || shapeHasOutline(m_shape.inactive);
            const bool outline = outlineAllowed && anyOutline;
            if (round || outline) {
                look[QStringLiteral("shape")] = true;
                look[QStringLiteral("round")] = round;
                look[QStringLiteral("outline")] = outline;
                shapeApplied = true;
            }
        }
    }
    if (!shapeApplied && m_cornerRadius > 0) {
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

double OverviewEffect::workspaceDuration() const
{
    const double factor = NiriAnim::timeFactor();
    return factor > 0 ? NiriAnim::config().workspaceSwitch.make(0.0, 1.0).duration() * factor * 1000.0 : 0.0;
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
    const NiriAnim::Spec &spec = kind == 4 ? config.workspaceSwitch : kind == 3 ? config.windowClose : kind == 2 ? config.windowOpen : kind == 1 ? config.windowResize : config.windowMovement;
    const NiriAnim::Anim anim = spec.make(from, to, 0.0, factor);
    if (anim.isOff() || anim.duration() <= 0) {
        return -1;
    }
    const int handle = m_glideSeq++;
    // it starts when it was asked for, on the frames' clock: the next frame paints the time passed since then, like a window that
    // starts animating in klass_motion (its start is the wall clock), so a tile and the real window it hands over to agree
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

QVariantMap OverviewEffect::screenColor(const QString &outputName) const
{
    QVariantMap out;
    QMatrix4x4 toBlend;
    QMatrix4x4 toScreen;
    double srcOffset = 0.2, srcScale = 79.8, dstOffset = 0.0, dstScale = 409.0, maxWhite = 300.0;
    LogicalOutput *output = nullptr;
    for (LogicalOutput *o : effects->screens()) {
        if (o && o->name() == outputName) {
            output = o;
            break;
        }
    }
    if (output && output->blendingColor()) {
        const auto &src = ColorDescription::sRGB;
        const auto &dst = output->blendingColor();
        toBlend = src->toOther(*dst, RenderingIntent::Perceptual);
        bool invertible = false;
        const QMatrix4x4 inverse = toBlend.inverted(&invertible);
        if (invertible) {
            toScreen = inverse;
        }
        const auto srcTf = src->transferFunction();
        const auto dstTf = dst->transferFunction();
        srcOffset = srcTf.minLuminance;
        srcScale = srcTf.maxLuminance - srcTf.minLuminance;
        dstOffset = dstTf.minLuminance;
        dstScale = dstTf.maxLuminance - dstTf.minLuminance;
        const double maxLuminance = src->maxHdrLuminance().value_or(src->referenceLuminance());
        const auto &fromXYZ = src->containerColorimetry().fromXYZ();
        const QVector3D masteringWhite = fromXYZ * (src->masteringColorimetry().white() * maxLuminance).asVector();
        const QVector3D white = toBlend.map(masteringWhite);
        maxWhite = std::max({double(white.x()), double(white.y()), double(white.z()), 1e-3});
    }
    const auto rows = [](const QMatrix4x4 &m) {
        QVariantList list;
        list.reserve(16);
        for (int r = 0; r < 4; r++) {
            const QVector4D row = m.row(r);
            list << row.x() << row.y() << row.z() << row.w();
        }
        return list;
    };
    out.insert(QStringLiteral("toBlend"), rows(toBlend));
    out.insert(QStringLiteral("toScreen"), rows(toScreen));
    out.insert(QStringLiteral("srcOffset"), srcOffset);
    out.insert(QStringLiteral("srcScale"), srcScale);
    out.insert(QStringLiteral("dstOffset"), dstOffset);
    out.insert(QStringLiteral("dstScale"), dstScale);
    out.insert(QStringLiteral("maxWhite"), maxWhite);
    return out;
}

QVariantMap OverviewEffect::decorationBlurPasses() const
{
    return m_decorationBlurPasses;
}

QVariantMap OverviewEffect::contentBlurPasses() const
{
    return m_contentBlurPasses;
}

QString OverviewEffect::storeState(const QString &json)
{
    QJsonParseError parseError{};
    const QJsonDocument doc = QJsonDocument::fromJson(json.toUtf8(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
        return QStringLiteral("bad json");
    }
    const QJsonObject obj = doc.object();
    const QJsonValue stateValue = obj.value(QStringLiteral("state"));
    if (!stateValue.isString()) {
        return QStringLiteral("bad state");
    }
    const QString state = stateValue.toString();
    if (state.size() > 16 * 1024 * 1024) {
        return QStringLiteral("state too large");
    }

    // The state always goes to Klass's own cache file; any client-supplied path must name that same file.
    // file: URLs, traversal and symlinks are rejected, and the write goes through a temporary file + QSaveFile rename.
    const QString cacheDirPath = QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation);
    if (cacheDirPath.isEmpty()) {
        return QStringLiteral("no cache directory");
    }
    QDir cacheDir(cacheDirPath);
    if (!cacheDir.exists() && !QDir().mkpath(cacheDirPath)) {
        return QStringLiteral("no cache directory");
    }
    const QString targetPath = cacheDir.filePath(QStringLiteral("klass-state.conf"));
    if (obj.contains(QStringLiteral("path"))) {
        const QJsonValue pathValue = obj.value(QStringLiteral("path"));
        if (!pathValue.isString()) {
            return QStringLiteral("bad path");
        }
        const QString requested = pathValue.toString();
        if (requested.isEmpty() || requested.startsWith(QLatin1String("file:"), Qt::CaseInsensitive)) {
            return QStringLiteral("bad path");
        }
        const QFileInfo requestedInfo(requested);
        if (!requestedInfo.isAbsolute() || QDir::cleanPath(requestedInfo.absoluteFilePath()) != QDir::cleanPath(targetPath)) {
            return QStringLiteral("bad path");
        }
    }
    const QFileInfo targetInfo(targetPath);
    if (targetInfo.isSymLink()) {
        return QStringLiteral("bad target");
    }
    const QString canonicalDir = QFileInfo(cacheDirPath).canonicalFilePath();
    if (canonicalDir.isEmpty()) {
        return QStringLiteral("bad directory");
    }
    if (targetInfo.exists()) {
        if (!targetInfo.isFile()) {
            return QStringLiteral("bad target");
        }
        const QString canonicalTarget = targetInfo.canonicalFilePath();
        if (canonicalTarget.isEmpty() || !canonicalTarget.startsWith(canonicalDir + QLatin1Char('/'))) {
            return QStringLiteral("bad target");
        }
    } else if (targetInfo.absoluteDir().canonicalPath() != canonicalDir) {
        return QStringLiteral("bad directory");
    }

    QTemporaryFile temp(cacheDir.filePath(QStringLiteral("klass-state-XXXXXX.conf")));
    temp.setAutoRemove(true);
    if (!temp.open()) {
        return QStringLiteral("write failed");
    }
    const QString tempPath = temp.fileName();
    temp.close();
    {
        // the same file and key the script's own QtCore.Settings reads (group KlassState, key state)
        QSettings settings(tempPath, QSettings::IniFormat);
        settings.beginGroup(QStringLiteral("KlassState"));
        settings.setValue(QStringLiteral("state"), state);
        settings.endGroup();
        settings.sync();
        if (settings.status() != QSettings::NoError) {
            return QStringLiteral("write failed");
        }
    }
    QFile tempFile(tempPath);
    if (!tempFile.open(QIODevice::ReadOnly)) {
        return QStringLiteral("write failed");
    }
    const QByteArray data = tempFile.readAll();
    tempFile.close();
    if (QFileInfo(targetPath).isSymLink()) {
        return QStringLiteral("bad target");
    }
    const QFileDevice::Permissions permissions = targetInfo.exists()
        ? targetInfo.permissions()
        : (QFileDevice::ReadOwner | QFileDevice::WriteOwner);
    QSaveFile out(targetPath);
    if (!out.open(QIODevice::WriteOnly)) {
        return QStringLiteral("write failed");
    }
    out.setPermissions(permissions);
    if (out.write(data) != data.size()) {
        out.cancelWriting();
        return QStringLiteral("write failed");
    }
    if (!out.commit()) {
        return QStringLiteral("write failed");
    }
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
        const double zoom = std::max(0.001, m_zoom);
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
    if (!KlassTestHooks::enabled()) {
        return QStringLiteral("disabled");
    }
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
    const double zoom = std::max(0.001, m_zoom);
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
