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
#include <QDoubleSpinBox>
#include <QElapsedTimer>
#include <QMouseEvent>
#include <QPainterPath>
#include <QSlider>
#include <QStringList>

#include <cmath>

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

// the strip: the curve over time with a playhead, and under it the preview box moving along a track by the same curve
class CurveView : public QWidget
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
        m_timer.setInterval(16);
        connect(&m_timer, &QTimer::timeout, this, [this] { tick(); });
    }

    void setModel(const Model &m)
    {
        m_model = m;
        if (m_drag < 0) {
            // the bezier editor's vertical range: room for both handles, kept while one is dragged
            m_lo = std::min({-0.25, m.y1 - 0.15, m.y2 - 0.15});
            m_hi = std::max({1.25, m.y1 + 0.15, m.y2 + 0.15});
        }
        update();
    }

    void replay()
    {
        if (!isVisible() || !isEnabled()) {
            update();
            return;
        }
        m_clock.start();
        m_playing = true;
        m_timer.start();
        update();
    }

protected:
    void showEvent(QShowEvent *) override
    {
        // Replay whenever this card's page becomes visible (e.g. switching sidebar tabs).
        QTimer::singleShot(200, this, [this] {
            if (isVisible()) {
                replay();
            }
        });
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

    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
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

        const Curve c(m_model);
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
            // the playhead
            if (m_playing) {
                const double f = std::clamp(playTime() / std::max(c.seconds, 0.001), 0.0, 1.0);
                p.setPen(QPen(mid, 1));
                p.drawLine(QPointF(r.left() + f * r.width(), r.top()), QPointF(r.left() + f * r.width(), r.bottom()));
            }
        }
        // the track and the box
        const QRectF track(r.left(), r.bottom() + 12, r.width(), 14);
        p.setPen(Qt::NoPen);
        p.setBrush(faint);
        p.drawRoundedRect(QRectF(track.left(), track.center().y() - 1.5, track.width(), 3), 1.5, 1.5);

        // Include the curve's overshoot in the track range so a spring visibly bounces back and forth
        // on its way to the end instead of being clamped there.
        double vlo = 0.0, vhi = 1.0;
        if (m_model.type != Model::Off && c.seconds > 0.0) {
            const int samples = 160;
            for (int i = 0; i <= samples; ++i) {
                const double value = c.at(c.seconds * i / samples);
                vlo = std::min(vlo, value);
                vhi = std::max(vhi, value);
            }
        }
        const double boxW = 22;
        const double span = std::max(track.width() - boxW, 1.0);
        const auto centerFor = [&](double value) {
            const double f = (std::clamp(value, vlo, vhi) - vlo) / std::max(vhi - vlo, 0.001);
            return track.left() + boxW / 2.0 + f * span;
        };
        if (m_model.type != Model::Off && (vlo < 0.0 || vhi > 1.0)) {
            // Mark the normal 0..1 travel; the box uses the extra room for the spring's overshoot.
            p.setBrush(mid);
            const double start = centerFor(0.0) - boxW / 2.0;
            const double end = centerFor(1.0) + boxW / 2.0;
            p.drawRoundedRect(QRectF(start, track.center().y() - 1.5, std::max(end - start, 3.0), 3), 1.5, 1.5);
        }
        const double v = m_playing ? valueNow(c) : 1.0; // at rest the box is where the animation ends
        const double bx = centerFor(v) - boxW / 2.0;
        QColor boxColor = accent;
        if (boxColor.lightness() < 120) {
            boxColor = boxColor.lighter(155);
        } else if (boxColor.lightness() > 215) {
            boxColor = boxColor.darker(145);
        }
        const QColor boxBorder = boxColor.lightness() > 145 ? QColor(0, 0, 0, 180) : QColor(255, 255, 255, 235);
        p.setBrush(boxColor);
        p.setPen(QPen(boxBorder, 1.5));
        p.drawRoundedRect(QRectF(bx, track.top(), boxW, track.height()), 4, 4);
        p.setPen(QPen(QColor(255, 255, 255, 70), 1.0));
        p.setBrush(Qt::NoBrush);
        p.drawRoundedRect(QRectF(bx + 1.25, track.top() + 1.25, boxW - 2.5, track.height() - 2.5), 3, 3);
    }

private:
    double m_lo = -0.25, m_hi = 1.25;

    QRectF plot() const
    {
        return QRectF(6, 6, width() - 12, height() - 6 - 34);
    }

    // the vertical range: the curve's own, with room for an overshoot; the bezier editor keeps a fixed one so the handles stay
    void range(double &lo, double &hi) const
    {
        lo = 0;
        hi = 1;
        if (m_model.type == Model::Custom) {
            lo = m_lo;
            hi = m_hi;
            return;
        }
        const Curve c(m_model);
        for (int i = 0; i <= 80; ++i) {
            const double v = c.at(c.seconds * i / 80.0);
            lo = std::min(lo, v);
            hi = std::max(hi, v);
        }
        const double pad = 0.08 * (hi - lo);
        lo -= pad;
        hi += pad;
    }

    double yPixel(double v) const
    {
        double lo, hi;
        range(lo, hi);
        const QRectF r = plot();
        return r.bottom() - (v - lo) / (hi - lo) * r.height();
    }

    double yFromPixel(double py) const
    {
        double lo, hi;
        range(lo, hi);
        const QRectF r = plot();
        return lo + (r.bottom() - py) / r.height() * (hi - lo);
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

    double valueNow(const Curve &c) const
    {
        return c.at(playTime());
    }

    void tick()
    {
        const Curve c(m_model);
        if (playTime() >= c.seconds) {
            m_playing = false;
            m_done = true;
            m_timer.stop();
        }
        update();
    }

    Model m_model;
    QTimer m_timer;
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
        m_busy = true;
        spin->setValue(v);
        slider->setValue(m_to(spin->value()));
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
                connect(m_slow, &QDoubleSpinBox::valueChanged, this, [this] { m_replay.start(); });
            }
        }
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
        m_card->setVisible(ok);
        m_warn->setVisible(!ok);
        if (!ok) {
            m_raw->setText(raw);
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
        m_loading = true;
        m_type->setCurrentIndex(m_type->findData(int(m.type)));
        m_bounce->setValueSilently(m.damping);
        m_stiff->setValueSilently(m.stiffness);
        m_duration->setValueSilently(m.ms);
        m_bounce->setVisible(m.type == Model::Spring);
        m_stiff->setVisible(m.type == Model::Spring);
        m_duration->setVisible(m.type != Model::Spring && m.type != Model::Off);
        m_view->setModel(m);
        m_view->setVisible(m.type != Model::Off); // nothing to plot or play
        m_loading = false;
        m_replay.start();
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
        m_view->setModel(m_model);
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
    bool m_touched = false;
    bool m_loading = false;
    bool m_syncing = false;
    bool m_linked = false;
};

} // namespace KlassAnimEditor
