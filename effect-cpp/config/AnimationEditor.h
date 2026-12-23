/*
    The visual editor for the animation settings (animWindowOpen, animWindowClose, ...): one compact card per animation, drawn
    over the single-line text, which stays the source of truth. A card is a type combo, the one or two controls that type needs,
    and a strip with the curve (progress over time, in ms) and a live preview box that plays the real curve.
    The text format and the maths are niri's, the same as NiriAnim.h (Spec and Spring): "off", "spring <damping-ratio>
    <stiffness> <epsilon>", "<linear|ease-out-quad|ease-out-cubic|ease-out-expo> <ms>", "cubic-bezier <ms> <x1> <y1> <x2> <y2>".
    A text that does not follow it stays as it is, in a warning row. The precision (epsilon) of a spring is kept as it is.
    License: GPL-3.0-or-later.
*/
#pragma once

#include <QAbstractButton>
#include <QCoreApplication>
#include <QDoubleSpinBox>
#include <QElapsedTimer>
#include <QGuiApplication>
#include <QMouseEvent>
#include <QPainterPath>
#include <QPixmap>
#include <QPointer>
#include <QScreen>
#include <QSlider>
#include <QStringList>
#include <QTimer>

#include <algorithm>
#include <cmath>
#include <optional>
#include <vector>

#include "ListEditorCommon.h"
#include "NiriAnim.h"

namespace KlassAnimEditor
{

inline QString tr(const char *s)
{
    return QCoreApplication::translate("KlassAnimEditor", s);
}

struct Model
{
    enum Type { Off, Spring, Quad, Cubic, Expo, Linear, Custom };
    Type type = Spring;
    double damping = 1.0, stiffness = 800, epsilon = 0.0001;
    double ms = 150;
    double x1 = 0.25, y1 = 0.1, x2 = 0.25, y2 = 1.0;
};

inline bool operator==(const Model &a, const Model &b)
{
    return a.type == b.type && a.damping == b.damping && a.stiffness == b.stiffness && a.epsilon == b.epsilon
        && a.ms == b.ms && a.x1 == b.x1 && a.y1 == b.y1 && a.x2 == b.x2 && a.y2 == b.y2;
}

inline QString typeWord(Model::Type t)
{
    switch (t) {
    case Model::Quad: return QStringLiteral("ease-out-quad");
    case Model::Cubic: return QStringLiteral("ease-out-cubic");
    case Model::Expo: return QStringLiteral("ease-out-expo");
    case Model::Linear: return QStringLiteral("linear");
    default: return QString();
    }
}

inline QString num(double v)
{
    return QString::number(v, 'g', 8);
}

inline QString format(const Model &m)
{
    switch (m.type) {
    case Model::Off: return QStringLiteral("off");
    case Model::Spring: return QStringLiteral("spring ") + num(m.damping) + QLatin1Char(' ') + num(m.stiffness) + QLatin1Char(' ') + num(m.epsilon);
    case Model::Custom:
        return QStringLiteral("cubic-bezier ") + num(m.ms) + QLatin1Char(' ') + num(m.x1) + QLatin1Char(' ') + num(m.y1) + QLatin1Char(' ') + num(m.x2) + QLatin1Char(' ') + num(m.y2);
    default: return typeWord(m.type) + QLatin1Char(' ') + num(m.ms);
    }
}

// false if the text is not in the format (an empty text is the default: the caller handles it)
inline bool parse(const QString &text, Model &m)
{
    const QStringList words = text.simplified().split(QLatin1Char(' '), Qt::SkipEmptyParts);
    if (words.isEmpty()) {
        return false;
    }
    QList<double> n;
    for (int i = 1; i < words.size(); ++i) {
        bool ok = false;
        n << words[i].toDouble(&ok);
        if (!ok || !std::isfinite(n.last())) {
            return false;
        }
    }
    const QString &w = words[0];
    if (w == QLatin1String("off") && n.isEmpty()) {
        m.type = Model::Off;
    } else if (w == QLatin1String("spring") && n.size() == 3) {
        m.type = Model::Spring;
        m.damping = std::clamp(n[0], 0.1, 10.0);
        m.stiffness = std::max(n[1], 1.0);
        m.epsilon = std::clamp(n[2], 0.00001, 0.1);
    } else if (w == QLatin1String("cubic-bezier") && n.size() == 5) {
        m.type = Model::Custom;
        m.ms = std::max(n[0], 0.0);
        m.x1 = std::clamp(n[1], 0.0, 1.0);
        m.y1 = n[2];
        m.x2 = std::clamp(n[3], 0.0, 1.0);
        m.y2 = n[4];
    } else if (n.size() == 1 && (w == QLatin1String("linear") || w == QLatin1String("ease-out-quad") || w == QLatin1String("ease-out-cubic") || w == QLatin1String("ease-out-expo"))) {
        m.type = w == QLatin1String("linear") ? Model::Linear : w == QLatin1String("ease-out-quad") ? Model::Quad : w == QLatin1String("ease-out-cubic") ? Model::Cubic : Model::Expo;
        m.ms = std::max(n[0], 0.0);
    } else {
        return false;
    }
    return true;
}

// progress (0 to 1, a spring or a bezier may leave that range) over `seconds`, the way niri's Animation::value_at gives it
struct Curve
{
    Model m;
    double seconds = 0;
    NiriAnim::Spring spring;
    NiriAnim::Curve curve;

    explicit Curve(const Model &model)
        : m(model)
    {
        if (m.type == Model::Off) {
            seconds = 0;
        } else if (m.type == Model::Spring) {
            spring = NiriAnim::Spring(0, 1, 0, m.damping, m.stiffness, m.epsilon);
            seconds = spring.duration();
            if (!std::isfinite(seconds) || seconds > 4.0) {
                seconds = 4.0;
            }
        } else {
            seconds = m.ms / 1000.0;
            using K = NiriAnim::Curve::Kind;
            curve.kind = m.type == Model::Quad ? K::EaseOutQuad : m.type == Model::Cubic ? K::EaseOutCubic : m.type == Model::Expo ? K::EaseOutExpo : m.type == Model::Linear ? K::Linear : K::CubicBezier;
            curve.x1 = m.x1;
            curve.y1 = m.y1;
            curve.x2 = m.x2;
            curve.y2 = m.y2;
        }
    }

    double at(double t) const
    {
        if (m.type == Model::Off) {
            return t <= 0 ? 0.0 : 1.0;
        }
        if (m.type == Model::Spring) {
            return spring.value(t);
        }
        if (t <= 0) {
            return 0.0;
        }
        if (t >= seconds) {
            return 1.0;
        }
        return curve.y(t / seconds);
    }
};

// A playing preview: the shared frame driver wakes every target once per frame tick, and the target decides
// whether it still needs more frames.
class PreviewTarget
{
public:
    virtual ~PreviewTarget() = default;
    virtual bool previewTick() = 0;
    virtual QScreen *previewScreen() const = 0;
};

// One precise frame timer shared by all playing CurveViews, so the cards stay in step and a page with several
// previews does not have several independent timers drifting against the compositor's vsync.
class PreviewDriver : public QObject
{
public:
    explicit PreviewDriver(QObject *parent = nullptr)
        : QObject(parent)
    {
        m_timer.setTimerType(Qt::PreciseTimer);
        connect(&m_timer, &QTimer::timeout, this, [this] { tickAll(); });
    }

    ~PreviewDriver() override { m_timer.stop(); }

    void setPlaying(PreviewTarget *target, bool playing)
    {
        if (playing) {
            if (std::find(m_targets.begin(), m_targets.end(), target) == m_targets.end()) {
                m_targets.push_back(target);
            }
            retune();
        } else {
            const auto it = std::find(m_targets.begin(), m_targets.end(), target);
            if (it != m_targets.end()) {
                *it = m_targets.back();
                m_targets.pop_back();
            }
            if (m_targets.empty()) {
                m_timer.stop();
                disconnectScreen();
            } else {
                retune();
            }
        }
    }

    // Call when a view's screen (or DPR) changed so the timer follows that screen's refresh rate.
    void refreshScreen()
    {
        if (!m_targets.empty()) {
            retune();
        }
    }

private:
    static int frameIntervalMs(QScreen *screen)
    {
        qreal hz = screen ? screen->refreshRate() : 0.0;
        if (!(hz > 0.0) || !std::isfinite(hz)) {
            hz = 60.0;
        }
        hz = std::clamp(hz, 15.0, 360.0);
        const double frameMs = 1000.0 / hz;
        // The timer and the compositor's vsync have independent phases, so wake twice per display frame
        // (clamped to 2..16 ms): each compositor frame then has a fresh partial update ready, without a busy loop.
        return std::clamp(int(std::floor(frameMs * 0.5)), 2, 16);
    }

    void retune()
    {
        QScreen *screen = nullptr;
        for (PreviewTarget *target : m_targets) {
            if ((screen = target->previewScreen())) {
                break;
            }
        }
        if (!screen) {
            screen = QGuiApplication::primaryScreen();
        }
        if (screen != m_screen) {
            disconnectScreen();
            m_screen = screen;
            if (m_screen) {
                m_refreshConn = connect(m_screen, &QScreen::refreshRateChanged, this, [this](qreal) { retune(); });
                m_destroyedConn = connect(m_screen, &QObject::destroyed, this, [this] {
                    m_refreshConn = {};
                    m_destroyedConn = {};
                    m_screen = nullptr;
                    // The widget may not have moved to another screen yet; retune once that has settled.
                    QTimer::singleShot(0, this, [this] {
                        if (!m_targets.empty()) {
                            retune();
                        }
                    });
                });
            }
        }
        const int interval = frameIntervalMs(m_screen);
        if (m_timer.interval() != interval) {
            m_timer.setInterval(interval);
        }
        if (!m_targets.empty() && !m_timer.isActive()) {
            m_timer.start();
        }
    }

    void disconnectScreen()
    {
        if (m_refreshConn) {
            disconnect(m_refreshConn);
        }
        if (m_destroyedConn) {
            disconnect(m_destroyedConn);
        }
        m_refreshConn = {};
        m_destroyedConn = {};
        m_screen = nullptr;
    }

    void tickAll()
    {
        for (size_t i = 0; i < m_targets.size();) {
            if (!m_targets[i]->previewTick()) {
                m_targets[i] = m_targets.back();
                m_targets.pop_back();
            } else {
                ++i;
            }
        }
        if (m_targets.empty()) {
            m_timer.stop();
            disconnectScreen();
        }
    }

    QTimer m_timer;
    std::vector<PreviewTarget *> m_targets;
    QPointer<QScreen> m_screen;
    QMetaObject::Connection m_refreshConn;
    QMetaObject::Connection m_destroyedConn;
};

// Owned by the QApplication so it is torn down at the right time; the QPointer keeps the lookup safe during shutdown.
inline QPointer<PreviewDriver> &previewDriverStorage()
{
    static QPointer<PreviewDriver> driver;
    return driver;
}

inline PreviewDriver *previewDriver()
{
    QPointer<PreviewDriver> &driver = previewDriverStorage();
    if (!driver && QCoreApplication::instance()) {
        driver = new PreviewDriver(QCoreApplication::instance());
    }
    return driver;
}

inline PreviewDriver *existingPreviewDriver()
{
    return previewDriverStorage().data();
}

// the strip: the curve over time with a playhead, and under it the preview box moving along a track by the same curve
class CurveView : public QWidget, private PreviewTarget
{
public:
    std::function<void(double, double, double, double)> onHandles; // a bezier handle was dragged
    std::function<double()> timeFactor;                          // the "slow down" factor of the preview

    explicit CurveView(QWidget *parent = nullptr)
        : QWidget(parent)
    {
        setMinimumSize(160, 84);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        setFixedHeight(84);
        setCursor(Qt::PointingHandCursor);
        setToolTip(tr("Click to play the animation again"));
        m_showTimer.setSingleShot(true);
        m_showTimer.setInterval(200);
        connect(&m_showTimer, &QTimer::timeout, this, [this] {
            if (isVisible() && !m_playing) {
                replay();
            }
        });
        rebuildCurve();
    }

    ~CurveView() override
    {
        if (PreviewDriver *d = existingPreviewDriver()) {
            d->setPlaying(static_cast<PreviewTarget *>(this), false);
        }
    }

    void setModel(const Model &m)
    {
        bool changed = false;
        if (!(m == m_model)) {
            m_model = m;
            changed = true;
        }
        if (m_drag < 0) {
            // the bezier editor's vertical range: room for both handles, kept while one is dragged
            const double lo = std::min({-0.25, m.y1 - 0.15, m.y2 - 0.15});
            const double hi = std::max({1.25, m.y1 + 0.15, m.y2 + 0.15});
            if (lo != m_lo || hi != m_hi) {
                m_lo = lo;
                m_hi = hi;
                changed = true;
            }
        }
        if (changed) {
            rebuildCurve();
            update();
        }
    }

    void replay()
    {
        m_showTimer.stop();
        if (!isVisible() || !isEnabled()) {
            update();
            return;
        }
        m_clock.start();
        m_playing = true;
        m_frameValue = m_curve->at(0.0);
        m_framePlayhead = 0.0;
        m_lastBoxDirty = boxDirtyFor(m_frameValue);
        m_lastPlayheadDirty = playheadDirtyFor(m_framePlayhead);
        if (PreviewDriver *d = previewDriver()) {
            d->setPlaying(static_cast<PreviewTarget *>(this), true);
        }
        update();
    }

protected:
    void showEvent(QShowEvent *e) override
    {
        QWidget::showEvent(e);
        // Replay whenever this card's page becomes visible (e.g. switching sidebar tabs).
        if (!m_playing) {
            m_showTimer.start();
        }
    }

    void hideEvent(QHideEvent *e) override
    {
        // Do not keep ticking (or holding a pending show replay) while the page is hidden.
        m_showTimer.stop();
        if (m_playing) {
            m_playing = false;
            if (PreviewDriver *d = existingPreviewDriver()) {
                d->setPlaying(static_cast<PreviewTarget *>(this), false);
            }
        }
        refreshFrameState();
        QWidget::hideEvent(e);
    }

    void resizeEvent(QResizeEvent *e) override
    {
        QWidget::resizeEvent(e);
        // The playhead/box positions depend on the plot width, and a resize repaints the whole widget anyway.
        refreshFrameState();
    }

    void changeEvent(QEvent *e) override
    {
        QWidget::changeEvent(e);
        switch (e->type()) {
        case QEvent::EnabledChange:
        case QEvent::PaletteChange:
        case QEvent::ApplicationPaletteChange:
        case QEvent::FontChange:
        case QEvent::ApplicationFontChange:
        case QEvent::StyleChange:
        case QEvent::DevicePixelRatioChange:
        case QEvent::ScreenChangeInternal:
        case QEvent::LanguageChange:
            m_cacheValid = false;
            update();
            if (e->type() == QEvent::DevicePixelRatioChange || e->type() == QEvent::ScreenChangeInternal) {
                if (PreviewDriver *d = existingPreviewDriver()) {
                    d->refreshScreen();
                }
            }
            break;
        default:
            break;
        }
    }

    void mousePressEvent(QMouseEvent *e) override
    {
        if (m_model.type == Model::Custom) {
            const QPointF p = e->position();
            for (int i = 0; i < 2; ++i) {
                if (QLineF(p, handle(i)).length() <= 9) {
                    m_drag = i;
                    return;
                }
            }
        }
        replay();
    }

    void mouseMoveEvent(QMouseEvent *e) override
    {
        if (m_drag < 0) {
            return;
        }
        const QRectF r = plot();
        const double x = std::round(std::clamp((e->position().x() - r.left()) / r.width(), 0.0, 1.0) * 100) / 100;
        const double y = std::round(std::clamp(yFromPixel(e->position().y()), m_lo + 0.1, m_hi - 0.1) * 100) / 100;
        if (m_drag == 0) {
            m_model.x1 = x;
            m_model.y1 = y;
        } else {
            m_model.x2 = x;
            m_model.y2 = y;
        }
        rebuildCurve();
        update();
        if (onHandles) {
            onHandles(m_model.x1, m_model.y1, m_model.x2, m_model.y2);
        }
    }

    void mouseReleaseEvent(QMouseEvent *) override
    {
        if (m_drag >= 0) {
            m_drag = -1;
            setModel(m_model);
            replay();
        }
    }

    void paintEvent(QPaintEvent *e) override
    {
        ensureStaticCache();
        if (m_cache.isNull()) {
            return;
        }
        const QRegion region = e->region();
        const QRect exposed = region.boundingRect().intersected(rect());
        if (exposed.isEmpty()) {
            return;
        }
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        // Clipping (and painting only the exposed region) keeps the raster blit to the dirty strips;
        // a sub-rect drawPixmap would misalign the cached pixmap at fractional device pixel ratios.
        p.setClipRegion(region);
        p.drawPixmap(QPointF(0, 0), m_cache);

        const QPalette::ColorGroup group = isEnabled() ? QPalette::Active : QPalette::Disabled;
        const QColor ink = palette().color(group, QPalette::WindowText);
        const QColor accent = palette().color(group, QPalette::Highlight);
        QColor mid = ink;
        mid.setAlphaF(0.6);

        const QRectF r = plot();
        if (m_model.type != Model::Off && m_framePlayhead >= 0.0) {
            const double x = r.left() + m_framePlayhead * r.width();
            const QRect lineBounds = QRectF(x - 1.0, r.top(), 2.0, r.height()).toAlignedRect();
            if (exposed.intersects(lineBounds)) {
                p.setPen(QPen(mid, 1));
                p.drawLine(QPointF(x, r.top()), QPointF(x, r.bottom()));
            }
        }

        // the moving box; the track and its overshoot markers are part of the cached strip
        const QRectF box = boxRectFor(m_frameValue);
        if (exposed.intersects(box.toAlignedRect().adjusted(-2, -2, 2, 2))) {
            QColor boxColor = accent;
            if (boxColor.lightness() < 120) {
                boxColor = boxColor.lighter(155);
            } else if (boxColor.lightness() > 215) {
                boxColor = boxColor.darker(145);
            }
            const QColor boxBorder = boxColor.lightness() > 145 ? QColor(0, 0, 0, 180) : QColor(255, 255, 255, 235);
            p.setBrush(boxColor);
            p.setPen(QPen(boxBorder, 1.5));
            p.drawRoundedRect(box, 4, 4);
            p.setPen(QPen(QColor(255, 255, 255, 70), 1.0));
            p.setBrush(Qt::NoBrush);
            p.drawRoundedRect(QRectF(box.left() + 1.25, box.top() + 1.25, box.width() - 2.5, box.height() - 2.5), 3, 3);
        }
    }

private:
    double m_lo = -0.25, m_hi = 1.25;
    // Cached from m_model: building a Curve computes a Spring's duration and evaluates it, so keep it out of paint/tick.
    std::optional<Curve> m_curve;
    double m_plotLo = -0.08, m_plotHi = 1.08; // vertical range of the curve plot (overshoot included)
    double m_trackLo = 0.0, m_trackHi = 1.0;  // curve's own range, used to fit overshoot in the preview track
    // Static strip (everything except the playhead and moving box), cached until model/size/theme/DPI changes.
    QPixmap m_cache;
    bool m_cacheValid = false;
    QSize m_cacheSize;
    qreal m_cacheDpr = 0;
    qint64 m_cachePaletteKey = 0;
    QFont m_cacheFont;
    bool m_cacheEnabled = false;
    // Moving-frame state: previewTick evaluates the curve once per frame and paint uses these stored values,
    // so the dirty rectangles and what is drawn always match even if paint happens slightly after the tick.
    double m_frameValue = 1.0;
    double m_framePlayhead = -1.0; // 0..1 fraction of the plot width, or <0 when there is no playhead
    QRect m_lastBoxDirty;          // bounds of the drawn box, with room for its border/antialiasing
    QRect m_lastPlayheadDirty;     // bounds of the drawn playhead, with room for its antialiased stroke

    QRectF plot() const
    {
        return QRectF(6, 6, width() - 12, height() - 6 - 34);
    }

    QRectF trackRect() const
    {
        const QRectF r = plot();
        return QRectF(r.left(), r.bottom() + 12, r.width(), 14);
    }

    QRectF boxRectFor(double value) const
    {
        const QRectF track = trackRect();
        const double boxW = 22;
        const double span = std::max(track.width() - boxW, 1.0);
        const double f = (std::clamp(value, m_trackLo, m_trackHi) - m_trackLo) / std::max(m_trackHi - m_trackLo, 0.001);
        const double bx = track.left() + boxW / 2.0 + f * span - boxW / 2.0;
        return QRectF(bx, track.top(), boxW, track.height());
    }

    QRect boxDirtyFor(double value) const
    {
        // Room for the box's 1.5 px border and antialiasing.
        return boxRectFor(value).toAlignedRect().adjusted(-2, -2, 2, 2).intersected(rect());
    }

    QRect playheadDirtyFor(double fraction) const
    {
        if (fraction < 0.0) {
            return {};
        }
        const QRectF r = plot();
        const double x = r.left() + fraction * r.width();
        return QRectF(x - 1.0, r.top(), 2.0, r.height()).toAlignedRect().adjusted(-2, -2, 2, 2).intersected(rect());
    }

    void refreshFrameState()
    {
        if (m_playing) {
            const double t = playTime();
            m_framePlayhead = std::clamp(t / std::max(m_curve->seconds, 0.001), 0.0, 1.0);
            m_frameValue = m_curve->at(t);
        } else {
            m_frameValue = 1.0;
            m_framePlayhead = -1.0;
        }
        m_lastBoxDirty = boxDirtyFor(m_frameValue);
        m_lastPlayheadDirty = playheadDirtyFor(m_framePlayhead);
    }

    void rebuildCurve()
    {
        m_curve.emplace(m_model);
        const Curve &c = *m_curve;

        // the vertical range: the curve's own, with room for an overshoot; the bezier editor keeps a fixed one so the handles stay
        if (m_model.type == Model::Custom) {
            m_plotLo = m_lo;
            m_plotHi = m_hi;
        } else {
            double lo = 0.0, hi = 1.0;
            for (int i = 0; i <= 80; ++i) {
                const double v = c.at(c.seconds * i / 80.0);
                lo = std::min(lo, v);
                hi = std::max(hi, v);
            }
            const double pad = 0.08 * (hi - lo);
            m_plotLo = lo - pad;
            m_plotHi = hi + pad;
        }

        // Include the curve's overshoot in the track range so a spring visibly bounces back and forth
        // on its way to the end instead of being clamped there.
        m_trackLo = 0.0;
        m_trackHi = 1.0;
        if (m_model.type != Model::Off && c.seconds > 0.0) {
            constexpr int samples = 160;
            for (int i = 0; i <= samples; ++i) {
                const double v = c.at(c.seconds * i / samples);
                m_trackLo = std::min(m_trackLo, v);
                m_trackHi = std::max(m_trackHi, v);
            }
        }

        m_cacheValid = false;
        refreshFrameState();
    }

    double yPixel(double v) const
    {
        const QRectF r = plot();
        return r.bottom() - (v - m_plotLo) / (m_plotHi - m_plotLo) * r.height();
    }

    double yFromPixel(double py) const
    {
        const QRectF r = plot();
        return m_plotLo + (r.bottom() - py) / r.height() * (m_plotHi - m_plotLo);
    }

    QPointF handle(int i) const
    {
        const QRectF r = plot();
        return i == 0 ? QPointF(r.left() + m_model.x1 * r.width(), yPixel(m_model.y1)) : QPointF(r.left() + m_model.x2 * r.width(), yPixel(m_model.y2));
    }

    double factor() const
    {
        return std::max(timeFactor ? timeFactor() : 1.0, 0.05);
    }

    // seconds of animation time since the start of the play (the real time divided by the slow down)
    double playTime() const
    {
        return m_clock.elapsed() / 1000.0 / factor();
    }

    void ensureStaticCache()
    {
        if (width() <= 0 || height() <= 0) {
            m_cacheValid = false;
            return;
        }
        const qreal dpr = devicePixelRatioF();
        if (m_cacheValid
            && m_cacheSize == size()
            && m_cacheDpr == dpr
            && m_cachePaletteKey == palette().cacheKey()
            && m_cacheFont == font()
            && m_cacheEnabled == isEnabled()) {
            return;
        }
        rebuildStaticCache();
    }

    void rebuildStaticCache()
    {
        if (!m_curve) {
            rebuildCurve();
        }
        const qreal dpr = devicePixelRatioF();
        const int pw = int(std::ceil(width() * dpr));
        const int ph = int(std::ceil(height() * dpr));
        if (pw <= 0 || ph <= 0) {
            m_cacheValid = false;
            return;
        }
        QPixmap cache(pw, ph);
        cache.setDevicePixelRatio(dpr);
        cache.fill(Qt::transparent);
        {
            QPainter p(&cache);
            p.setRenderHint(QPainter::Antialiasing);
            p.setFont(font());
            const QPalette::ColorGroup group = isEnabled() ? QPalette::Active : QPalette::Disabled;
            const QColor ink = palette().color(group, QPalette::WindowText);
            const QColor accent = palette().color(group, QPalette::Highlight);
            QColor faint = ink;
            faint.setAlphaF(0.25);
            QColor mid = ink;
            mid.setAlphaF(0.6);

            const QRectF r = plot();
            p.setPen(QPen(faint, 1));
            p.setBrush(palette().color(group, QPalette::Base));
            p.drawRoundedRect(r.adjusted(-3, -3, 3, 3), 4, 4);

            const Curve &c = *m_curve;
            if (m_model.type == Model::Off) {
                p.setPen(mid);
                p.drawText(r, Qt::AlignCenter, tr("No animation: it ends at once"));
            } else {
                // the guide lines at 0 and 1
                p.setPen(QPen(faint, 1, Qt::DashLine));
                p.drawLine(QPointF(r.left(), yPixel(1)), QPointF(r.right(), yPixel(1)));
                p.drawLine(QPointF(r.left(), yPixel(0)), QPointF(r.right(), yPixel(0)));
                QPainterPath path;
                const int steps = qMax(40, int(r.width()));
                for (int i = 0; i <= steps; ++i) {
                    const double f = double(i) / steps;
                    const QPointF pt(r.left() + f * r.width(), yPixel(c.at(f * c.seconds)));
                    i == 0 ? path.moveTo(pt) : path.lineTo(pt);
                }
                p.save();
                p.setClipRect(r.adjusted(0, -3, 0, 3));
                p.setPen(QPen(accent, 2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
                p.setBrush(Qt::NoBrush);
                p.drawPath(path);
                p.restore();
                p.setPen(mid);
                QFont small = font();
                small.setPointSizeF(small.pointSizeF() * 0.85);
                p.setFont(small);
                p.drawText(r.adjusted(4, 0, -4, -2), Qt::AlignRight | Qt::AlignBottom, tr("%1 ms").arg(qRound(c.seconds * 1000)));
                if (m_model.type == Model::Custom) {
                    p.setPen(QPen(mid, 1));
                    p.drawLine(QPointF(r.left(), yPixel(0)), handle(0));
                    p.drawLine(QPointF(r.right(), yPixel(1)), handle(1));
                    p.setBrush(accent);
                    p.setPen(QPen(palette().color(group, QPalette::Base), 1.5));
                    p.drawEllipse(handle(0), 5.5, 5.5);
                    p.drawEllipse(handle(1), 5.5, 5.5);
                }
            }
            // the track and, when the curve overshoots, the marker for its normal 0..1 travel
            const QRectF track(r.left(), r.bottom() + 12, r.width(), 14);
            p.setPen(Qt::NoPen);
            p.setBrush(faint);
            p.drawRoundedRect(QRectF(track.left(), track.center().y() - 1.5, track.width(), 3), 1.5, 1.5);
            if (m_model.type != Model::Off && (m_trackLo < 0.0 || m_trackHi > 1.0)) {
                const double boxW = 22;
                const double span = std::max(track.width() - boxW, 1.0);
                const auto centerFor = [&](double value) {
                    const double f = (std::clamp(value, m_trackLo, m_trackHi) - m_trackLo) / std::max(m_trackHi - m_trackLo, 0.001);
                    return track.left() + boxW / 2.0 + f * span;
                };
                p.setBrush(mid);
                const double start = centerFor(0.0) - boxW / 2.0;
                const double end = centerFor(1.0) + boxW / 2.0;
                p.drawRoundedRect(QRectF(start, track.center().y() - 1.5, std::max(end - start, 3.0), 3), 1.5, 1.5);
            }
        }
        m_cache = cache;
        m_cacheSize = size();
        m_cacheDpr = dpr;
        m_cachePaletteKey = palette().cacheKey();
        m_cacheFont = font();
        m_cacheEnabled = isEnabled();
        m_cacheValid = true;
    }

    bool previewTick() override
    {
        if (!m_playing) {
            return false;
        }
        const QRect oldBoxDirty = m_lastBoxDirty;
        const QRect oldPlayheadDirty = m_lastPlayheadDirty;
        const double t = playTime();
        const double duration = m_curve->seconds;
        if (t >= duration) {
            m_playing = false;
            m_done = true;
            m_frameValue = 1.0;
            m_framePlayhead = -1.0;
        } else {
            m_framePlayhead = std::clamp(t / std::max(duration, 0.001), 0.0, 1.0);
            m_frameValue = m_curve->at(t);
        }
        m_lastBoxDirty = boxDirtyFor(m_frameValue);
        m_lastPlayheadDirty = playheadDirtyFor(m_framePlayhead);
        const QRect boxDirty = oldBoxDirty.united(m_lastBoxDirty);
        const QRect playheadDirty = oldPlayheadDirty.united(m_lastPlayheadDirty);
        if (!boxDirty.isEmpty()) {
            update(boxDirty);
        }
        if (!playheadDirty.isEmpty()) {
            update(playheadDirty);
        }
        return m_playing;
    }

    QScreen *previewScreen() const override
    {
        return screen();
    }

    Model m_model;
    QTimer m_showTimer;
    QElapsedTimer m_clock;
    bool m_playing = false;
    bool m_done = false;
    int m_drag = -1;
};

class Slider2 : public QWidget
{
public:
    QSlider *slider;
    QDoubleSpinBox *spin;
    std::function<void(double)> onUserChange;

    // `toSlider` / `fromSlider` map the spin box's value to the slider's position (a log slider for the stiffness)
    Slider2(const QString &label, int sliderMax, std::function<int(double)> toSlider, std::function<double(int)> fromSlider, QWidget *parent = nullptr)
        : QWidget(parent)
        , slider(new QSlider(Qt::Horizontal))
        , spin(new QDoubleSpinBox)
        , m_to(std::move(toSlider))
        , m_from(std::move(fromSlider))
    {
        auto *l = new QHBoxLayout(this);
        l->setContentsMargins(0, 0, 0, 0);
        l->setSpacing(4);
        auto *text = new QLabel(label);
        slider->setRange(0, sliderMax);
        slider->setMinimumWidth(70);
        l->addWidget(text);
        l->addWidget(slider, 1);
        l->addWidget(spin);
        connect(slider, &QSlider::valueChanged, this, [this](int pos) {
            if (m_busy) {
                return;
            }
            m_busy = true;
            spin->setValue(m_from(pos));
            m_busy = false;
            if (onUserChange) {
                onUserChange(spin->value());
            }
        });
        connect(spin, &QDoubleSpinBox::valueChanged, this, [this](double v) {
            if (m_busy) {
                return;
            }
            m_busy = true;
            slider->setValue(m_to(v));
            m_busy = false;
            if (onUserChange) {
                onUserChange(v);
            }
        });
    }

    void setValueSilently(double v)
    {
        if (spin->value() == v && slider->value() == m_to(spin->value())) {
            return;
        }
        m_busy = true;
        if (spin->value() != v) {
            spin->setValue(v);
        }
        const int pos = m_to(spin->value());
        if (slider->value() != pos) {
            slider->setValue(pos);
        }
        m_busy = false;
    }

private:
    std::function<int(double)> m_to;
    std::function<double(int)> m_from;
    bool m_busy = false;
};

class Editor : public QWidget
{
public:
    Editor(QLineEdit *text, const QString &defaultText, QWidget *parent = nullptr)
        : QWidget(parent)
        , m_text(text)
        , m_default(defaultText)
    {
        auto *outer = new QVBoxLayout(this);
        outer->setContentsMargins(0, 0, 0, 0);
        outer->addWidget(text);
        text->hide();
        text->setToolTip(QString());

        // the card
        m_card = new QFrame;
        auto *card = new QVBoxLayout(m_card);
        card->setContentsMargins(0, 2, 0, 2);
        card->setSpacing(4);
        auto *controls = new QHBoxLayout;
        controls->setSpacing(8);
        m_type = new QComboBox;
        m_type->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
        const char *names[] = {QT_TR_NOOP("Off"), QT_TR_NOOP("Spring"), QT_TR_NOOP("Ease out (quad)"), QT_TR_NOOP("Ease out (cubic)"), QT_TR_NOOP("Ease out (expo)"), QT_TR_NOOP("Linear"), QT_TR_NOOP("Custom curve")};
        for (int i = 0; i < 7; ++i) {
            m_type->addItem(tr(names[i]), i);
        }
        controls->addWidget(m_type);
        m_bounce = new Slider2(tr("Bounciness"), 90, [](double v) { return qRound(v * 100) - 10; }, [](int pos) { return (pos + 10) / 100.0; });
        m_bounce->spin->setRange(0.1, 10.0);
        m_bounce->spin->setDecimals(2);
        m_bounce->spin->setSingleStep(0.05);
        m_bounce->setToolTip(tr("The damping ratio: 1 is no bounce at all, lower values bounce more"));
        m_stiff = new Slider2(tr("Stiffness"), 1000, [](double v) { return int(std::clamp(1000.0 * std::log(std::max(v, 10.0) / 10.0) / std::log(300.0), 0.0, 1000.0)); },
                              [](int pos) { return std::round(10.0 * std::pow(300.0, pos / 1000.0)); });
        m_stiff->spin->setRange(1, 100000);
        m_stiff->spin->setDecimals(0);
        m_stiff->spin->setSingleStep(10);
        m_stiff->setToolTip(tr("How fast the spring pulls: higher is quicker"));
        m_duration = new Slider2(tr("Duration"), 1000, [](double v) { return int(std::clamp(v, 0.0, 1000.0)); }, [](int pos) { return double(pos); });
        m_duration->spin->setRange(0, 10000);
        m_duration->spin->setDecimals(0);
        m_duration->spin->setSingleStep(10);
        m_duration->spin->setSuffix(tr(" ms"));
        controls->addWidget(m_bounce, 10);
        controls->addWidget(m_stiff, 10);
        controls->addWidget(m_duration, 20);
        controls->addStretch(1);
        card->addLayout(controls);
        m_view = new CurveView;
        m_view->timeFactor = [this] { return slowdown(); };
        card->addWidget(m_view);
        m_textButton = KlassListEditor::makeEditAsTextButton(text, card, 1, {m_type, m_bounce, m_stiff, m_duration, m_view}, true, {},
                                                            [this](bool on) {
                                                                if (!on) {
                                                                    reload(); // the curve of what was typed
                                                                }
                                                            });
        controls->addWidget(m_textButton);
        outer->addWidget(m_card);

        // a text that is not in the format
        m_warn = new QFrame;
        auto *warn = new QHBoxLayout(m_warn);
        warn->setContentsMargins(4, 2, 4, 2);
        auto *icon = new QLabel;
        icon->setPixmap(QIcon::fromTheme(QStringLiteral("dialog-warning")).pixmap(22, 22));
        m_raw = new QLineEdit;
        m_raw->setMinimumWidth(120);
        m_raw->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
        m_warn->setToolTip(tr("This is not an animation in niri's format, so the default is used. Edit it here (off, spring 1 800 0.0001, ease-out-expo 150, cubic-bezier 200 0.25 0.1 0.25 1) or use Reset."));
        warn->addWidget(icon);
        warn->addWidget(m_raw, 1);
        m_warn->setAutoFillBackground(true);
        QPalette pal = m_warn->palette();
        pal.setColor(QPalette::Window, KlassListEditor::warningBackground());
        m_warn->setPalette(pal);
        outer->addWidget(m_warn);

        connect(m_type, &QComboBox::currentIndexChanged, this, [this] {
            if (!m_loading) {
                m_model.type = Model::Type(m_type->currentData().toInt());
                edited();
            }
        });
        m_bounce->onUserChange = [this](double v) { if (!m_loading) { m_model.damping = v; edited(); } };
        m_stiff->onUserChange = [this](double v) { if (!m_loading) { m_model.stiffness = v; edited(); } };
        m_duration->onUserChange = [this](double v) { if (!m_loading) { m_model.ms = v; edited(); } };
        m_view->onHandles = [this](double x1, double y1, double x2, double y2) {
            m_model.x1 = x1;
            m_model.y1 = y1;
            m_model.x2 = x2;
            m_model.y2 = y2;
            if (m_presented) {
                // the view already plays these handles; keep the comparison model in sync so a later present() is a no-op
                m_presentedModel.x1 = x1;
                m_presentedModel.y1 = y1;
                m_presentedModel.x2 = x2;
                m_presentedModel.y2 = y2;
            }
            m_touched = true;
            write();
        };
        connect(m_raw, &QLineEdit::editingFinished, this, [this] {
            const QString t = m_raw->text().trimmed();
            if (t == m_text->text()) {
                return;
            }
            m_syncing = true;
            m_text->setText(t);
            m_syncing = false;
            Model probe;
            if (t.isEmpty() || parse(t, probe)) {
                QTimer::singleShot(0, this, [this] { reload(); });
            }
        });
        connect(m_text, &QLineEdit::textChanged, this, [this] {
            if (!m_syncing && !m_textButton->isChecked()) {
                reload();
            }
        });
        m_replay.setSingleShot(true);
        m_replay.setInterval(150);
        connect(&m_replay, &QTimer::timeout, m_view, [this] { m_view->replay(); });
        reload();
    }

protected:
    void showEvent(QShowEvent *e) override
    {
        QWidget::showEvent(e);
        if (!m_linked) { // "Turn off all animations" greys the cards out; "Slow down by" stretches the preview
            m_linked = true;
            QWidget *top = window();
            if (auto *off = top->findChild<QAbstractButton *>(QStringLiteral("kcfg_animationsOff"))) {
                connect(off, &QAbstractButton::toggled, this, [this](bool on) { setEnabled(!on); });
                setEnabled(!off->isChecked());
            }
            m_slow = top->findChild<QDoubleSpinBox *>(QStringLiteral("kcfg_animationsSlowdown"));
            if (m_slow) {
                connect(m_slow, &QDoubleSpinBox::valueChanged, this, [this] { scheduleReplay(); });
            }
        }
    }

    void hideEvent(QHideEvent *e) override
    {
        // A pending edit replay must not fire while the page is hidden.
        m_replay.stop();
        QWidget::hideEvent(e);
    }

private:
    double slowdown() const
    {
        return m_slow ? std::max(m_slow->value(), 0.05) : 1.0;
    }

    void reload()
    {
        const QString raw = m_text->text().trimmed();
        Model parsed;
        Model fallback;
        const bool empty = raw.isEmpty();
        bool ok = empty;
        if (empty) {
            ok = parse(m_default, parsed);
        } else {
            ok = parse(raw, parsed);
        }
        m_touched = false;
        if (!m_layoutShown) {
            m_layoutShown = true;
            m_cardShown = ok;
            m_warnShown = !ok;
            m_card->setVisible(ok);
            m_warn->setVisible(!ok);
        } else {
            if (m_cardShown != ok) {
                m_cardShown = ok;
                m_card->setVisible(ok);
            }
            if (m_warnShown != !ok) {
                m_warnShown = !ok;
                m_warn->setVisible(!ok);
            }
        }
        if (!ok) {
            if (m_raw->text() != raw) {
                m_raw->setText(raw);
            }
            m_replay.stop();
            return;
        }
        // the values of the other types stay, so a switch of type finds its old numbers again
        const Model::Type keep = parsed.type;
        Model next = m_model;
        if (keep == Model::Spring) {
            next.damping = parsed.damping; next.stiffness = parsed.stiffness; next.epsilon = parsed.epsilon;
        } else if (keep == Model::Custom) {
            next.ms = parsed.ms; next.x1 = parsed.x1; next.y1 = parsed.y1; next.x2 = parsed.x2; next.y2 = parsed.y2;
        } else if (keep != Model::Off) {
            next.ms = parsed.ms;
        }
        next.type = keep;
        m_model = next;
        present(m_model);
    }

    void present(const Model &m)
    {
        if (m_presented && m_presentedModel == m) {
            return; // nothing the card shows has changed, so don't touch the controls or restart the replay
        }
        const bool first = !m_presented;
        const Model::Type wasType = m_presentedModel.type;
        m_loading = true;
        const int typeIndex = m_type->findData(int(m.type));
        if (m_type->currentIndex() != typeIndex) {
            m_type->setCurrentIndex(typeIndex);
        }
        if (first || m.damping != m_presentedModel.damping) {
            m_bounce->setValueSilently(m.damping);
        }
        if (first || m.stiffness != m_presentedModel.stiffness) {
            m_stiff->setValueSilently(m.stiffness);
        }
        if (first || m.ms != m_presentedModel.ms) {
            m_duration->setValueSilently(m.ms);
        }
        const bool spring = m.type == Model::Spring;
        const bool durationShown = m.type != Model::Spring && m.type != Model::Off;
        const bool viewShown = m.type != Model::Off;
        if (first) {
            m_bounce->setVisible(spring);
            m_stiff->setVisible(spring);
            m_duration->setVisible(durationShown);
        } else {
            if (spring != (wasType == Model::Spring)) {
                m_bounce->setVisible(spring);
                m_stiff->setVisible(spring);
            }
            if (durationShown != (wasType != Model::Spring && wasType != Model::Off)) {
                m_duration->setVisible(durationShown);
            }
        }
        m_view->setModel(m);
        if (first || viewShown != (wasType != Model::Off)) {
            m_view->setVisible(viewShown); // nothing to plot or play
        }
        m_loading = false;
        m_presentedModel = m;
        m_presented = true;
        if (!viewShown) {
            m_replay.stop();
        } else {
            scheduleReplay();
        }
    }

    void edited()
    {
        m_touched = true;
        present(m_model);
        write();
    }

    void write()
    {
        const QString t = format(m_model);
        if (t != m_text->text()) {
            m_syncing = true;
            m_text->setText(t);
            m_syncing = false;
        }
        // The view already has m_model: present() passes it for control edits, and a handle drag updates it directly.
    }

    void scheduleReplay()
    {
        if (m_view && m_view->isVisible() && m_view->isEnabled()) {
            m_replay.start();
        }
    }

    QLineEdit *m_text;
    QString m_default;
    QToolButton *m_textButton = nullptr;
    QFrame *m_card = nullptr;
    QFrame *m_warn = nullptr;
    QLineEdit *m_raw = nullptr;
    QComboBox *m_type = nullptr;
    Slider2 *m_bounce = nullptr;
    Slider2 *m_stiff = nullptr;
    Slider2 *m_duration = nullptr;
    CurveView *m_view = nullptr;
    QDoubleSpinBox *m_slow = nullptr;
    QTimer m_replay;
    Model m_model;
    Model m_presentedModel; // what the controls and view show; avoids redoing work for unchanged values
    bool m_presented = false;
    bool m_layoutShown = false;
    bool m_cardShown = false;
    bool m_warnShown = false;
    bool m_touched = false;
    bool m_loading = false;
    bool m_syncing = false;
    bool m_linked = false;
};

} // namespace KlassAnimEditor
