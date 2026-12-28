/*
    niri's animation maths, ported from niri (GPL-3.0-or-later): src/animation/{mod,spring}.rs.
    The spring is the closed-form damped oscillator (based on libadwaita's AdwSpringAnimation, LGPL-2.1-or-later),
    so a value only depends on the time since the start, exactly like in niri.
*/
#pragma once

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <sstream>
#include <string>
#include <vector>

namespace NiriAnim
{

// niri's defaults (niri-config/src/animations.rs)
struct Defaults
{
    // window-movement, window-resize, horizontal-view-movement: spring 1.0 / 800 / 0.0001
    static constexpr double moveDamping = 1.0, moveStiffness = 800, moveEpsilon = 0.0001;
    static constexpr double resizeDamping = 1.0, resizeStiffness = 800, resizeEpsilon = 0.0001;
    // workspace-switch: spring 1.0 / 1000 / 0.0001
    static constexpr double workspaceDamping = 1.0, workspaceStiffness = 1000, workspaceEpsilon = 0.0001;
    // window-open: 150 ms ease-out-expo, window-close: 150 ms ease-out-quad
    static constexpr double openMs = 150, closeMs = 150;
};

// Config values come from an editable kwinrc, so every numeric value crossing into the animation maths must be
// finite and bounded before it reaches sqrt/exp/log or a repaint loop.
inline double finiteClamp(double value, double lo, double hi, double fallback)
{
    if (!std::isfinite(value)) {
        return fallback;
    }
    return std::clamp(value, lo, hi);
}

inline double finiteOr(double value, double fallback = 0.0)
{
    return std::isfinite(value) ? value : fallback;
}

inline double easeOutExpo(double x)
{
    return 1.0 - std::pow(2.0, -10.0 * x);
}
inline double easeOutQuad(double x)
{
    return 1.0 - (1.0 - x) * (1.0 - x);
}
inline double easeOutCubic(double x)
{
    const double u = 1.0 - x;
    return 1.0 - u * u * u;
}

class Spring
{
public:
    Spring() = default;
    Spring(double from, double to, double initialVelocity, double dampingRatio, double stiffness, double epsilon)
        : m_from(finiteOr(from))
        , m_to(finiteOr(to))
        , m_v0(finiteOr(initialVelocity))
    {
        const double damping = finiteClamp(dampingRatio, 0.001, 100.0, 1.0);
        const double normalizedStiffness = finiteClamp(stiffness, 1e-6, 1e9, 800.0);
        m_stiffness = normalizedStiffness;
        m_damping = damping * 2.0 * std::sqrt(normalizedStiffness);
        m_epsilon = finiteClamp(epsilon, 1e-9, 1.0, 0.0001);
        m_duration = finiteDuration(computeDuration(), 0.0);
        m_clampedDuration = finiteDuration(computeClampedDuration(), m_duration);
    }

    // seconds until the spring is at rest
    double duration() const { return m_duration; }
    // seconds until the spring first reaches its target
    double clampedDuration() const { return m_clampedDuration; }
    double to() const { return m_to; }
    double from() const { return m_from; }

    // like niri's Animation::value_at / clamped_value, t in seconds since the start
    double value(double t) const
    {
        if (std::isnan(t)) {
            return m_to;
        }
        if (t <= 0) {
            return m_from;
        }
        if (!(t < m_duration)) {
            return m_to;
        }
        const double v = oscillate(t);
        return std::isfinite(v) ? v : m_to;
    }
    double clampedValue(double t) const
    {
        if (std::isnan(t)) {
            return m_to;
        }
        if (!(t < m_clampedDuration)) {
            return m_to;
        }
        // a negative initial velocity or an overshoot can leave the segment before the first reach: a clamped value
        // never does (the cross-fade of a resize and the open fade use it as a fraction)
        return std::clamp(value(t), std::min(m_from, m_to), std::max(m_from, m_to));
    }
    bool isDone(double t) const { return !(t < m_duration); }

private:
    static double finiteDuration(double d, double fallback)
    {
        if (!std::isfinite(d) || d < 0.0) {
            return fallback;
        }
        return std::min(d, 1.0e6);
    }

    double oscillate(double t) const
    {
        if (!std::isfinite(t)) {
            return m_to;
        }
        const double m = 1.0;
        const double beta = m_damping / (2.0 * m);
        const double omega0 = std::sqrt(m_stiffness / m);
        const double x0 = m_from - m_to;
        const double envelope = std::exp(-beta * t);
        if (std::fabs(beta - omega0) <= double(std::numeric_limits<float>::epsilon())) {
            return m_to + envelope * (x0 + (beta * x0 + m_v0) * t);
        } else if (beta < omega0) {
            const double omega1 = std::sqrt(omega0 * omega0 - beta * beta);
            return m_to + envelope * (x0 * std::cos(omega1 * t) + ((beta * x0 + m_v0) / omega1) * std::sin(omega1 * t));
        }
        const double omega2 = std::sqrt(beta * beta - omega0 * omega0);
        return m_to + envelope * (x0 * std::cosh(omega2 * t) + ((beta * x0 + m_v0) / omega2) * std::sinh(omega2 * t));
    }

    double computeDuration() const
    {
        const double delta = 0.001;
        const double beta = m_damping / 2.0;
        if (std::fabs(beta) <= std::numeric_limits<double>::epsilon() || beta < 0) {
            return std::numeric_limits<double>::infinity();
        }
        if (std::fabs(m_to - m_from) <= std::numeric_limits<double>::epsilon()) {
            return 0;
        }
        const double omega0 = std::sqrt(m_stiffness);
        double x0 = -std::log(m_epsilon) / beta;
        if (!std::isfinite(x0) || x0 <= 0.0) {
            return 0.0;
        }
        if (std::fabs(beta - omega0) <= double(std::numeric_limits<float>::epsilon()) || beta < omega0) {
            return x0;
        }
        double y0 = oscillate(x0);
        double m = (oscillate(x0 + delta) - y0) / delta;
        if (!std::isfinite(y0) || !std::isfinite(m) || std::fabs(m) <= 1e-18) {
            return 0.0;
        }
        double x1 = (m_to - y0 + m * x0) / m;
        double y1 = oscillate(x1);
        int i = 0;
        while (std::fabs(m_to - y1) > m_epsilon) {
            if (i > 1000) {
                return 0;
            }
            x0 = x1;
            y0 = y1;
            m = (oscillate(x0 + delta) - y0) / delta;
            if (!std::isfinite(m) || std::fabs(m) <= 1e-18) {
                return std::isfinite(x0) ? x0 : 0.0;
            }
            x1 = (m_to - y0 + m * x0) / m;
            y1 = oscillate(x1);
            if (!std::isfinite(y1) || !std::isfinite(x1)) {
                return std::isfinite(x0) ? x0 : 0.0;
            }
            ++i;
        }
        return x1;
    }

    double computeClampedDuration() const
    {
        const double beta = m_damping / 2.0;
        if (std::fabs(beta) <= std::numeric_limits<double>::epsilon() || beta < 0) {
            return std::numeric_limits<double>::infinity();
        }
        if (std::fabs(m_to - m_from) <= std::numeric_limits<double>::epsilon()) {
            return 0;
        }
        int i = 1;
        double y = oscillate(i / 1000.0);
        if (!std::isfinite(y)) {
            return m_duration;
        }
        const double eps = std::numeric_limits<double>::epsilon();
        while ((m_to - m_from > eps && m_to - y > m_epsilon) || (m_from - m_to > eps && y - m_to > m_epsilon)) {
            if (i > 3000) {
                return m_duration;
            }
            ++i;
            y = oscillate(i / 1000.0);
            if (!std::isfinite(y)) {
                return m_duration;
            }
        }
        const double result = i / 1000.0;
        return std::isfinite(result) ? result : m_duration;
    }

    double m_from = 0, m_to = 0, m_v0 = 0;
    double m_damping = 0, m_stiffness = 0, m_epsilon = 0;
    double m_duration = 0, m_clampedDuration = 0;
};

// Enhanced motion keeps the user's configured spring character (damping,
// stiffness, epsilon and easing) and only layers gentle distance timing and
// axis arcs on top of it.  The animation itself is a normal Spring/Anim, so it
// reaches its target continuously instead of snapping at a hard cutoff.
inline double motionDistanceTimeFactor(double distancePx)
{
    if (!std::isfinite(distancePx)) {
        return 1.0;
    }
    const double d = std::fabs(distancePx);
    // Typical 500-600 px moves keep the configured speed (~1.0); short moves
    // are a little quicker and very long moves a little slower, clamped so
    // nothing feels sluggish.
    return std::clamp(0.86 + 0.28 * d / 1000.0, 0.86, 1.18);
}

constexpr double motionArcLeadingFraction = 0.60;
constexpr double motionGestureCommitFraction = 0.25;
constexpr double motionGestureFlickSeconds = 1.0;

// Optional pointer-origin growth for context menus and flyouts. It replaces KWin's separate popup fade: opening
// fades in quickly while the spring grows from the small size at the pointer (with a small overshoot at the end);
// closing combines the shrink and fade-out in one spring, faster than the opening.
// The smaller the popup, the smaller its starting scale, so compact context menus also visibly grow from the pointer.
constexpr double popupGrowStartScale = 0.88; // largest starting scale, for big tray flyouts
constexpr double popupGrowMinStartScale = 0.45; // smallest, for compact context menus
constexpr double popupGrowSmallSide = 200.0; // up to this smaller side a menu uses the smallest starting scale
constexpr double popupGrowLargeSide = 340.0; // from this smaller side on a flyout keeps the full starting scale
constexpr double popupFadeSeconds = 0.16;
constexpr double popupCloseSpeed = 1.7; // the close (one combined shrink+fade step) runs 1.7x faster than the opening
constexpr double popupCloseDamping = 1.0; // no overshoot on the way out, so the fade and shrink end smoothly together
constexpr double popupCloseStiffness = 300.0;
constexpr double popupGrowDamping = 0.78;
constexpr double popupGrowStiffness = 500.0;
constexpr double popupGrowEpsilon = 0.002;
// Compact context menus must visibly grow out of the pointer; a tray flyout is already large and needs only a subtle
// inset. Interpolate between the two by the popup's smaller side.
inline double popupGrowScaleFor(double width, double height)
{
    const double side = std::min(width, height);
    const double t = std::clamp((side - popupGrowSmallSide) / (popupGrowLargeSide - popupGrowSmallSide), 0.0, 1.0);
    return popupGrowMinStartScale + t * (popupGrowStartScale - popupGrowMinStartScale);
}

// niri's easing curves (niri-config Curve, src/animation/{mod,bezier}.rs)
struct Curve
{
    enum class Kind { Linear, EaseOutQuad, EaseOutCubic, EaseOutExpo, CubicBezier };
    Kind kind = Kind::EaseOutCubic;
    double x1 = 0, y1 = 0, x2 = 0, y2 = 0;

    double y(double x) const
    {
        if (std::isnan(x)) {
            return 0.0;
        }
        x = std::clamp(x, 0.0, 1.0);
        switch (kind) {
        case Kind::Linear:
            return x;
        case Kind::EaseOutQuad:
            return easeOutQuad(x);
        case Kind::EaseOutCubic:
            return easeOutCubic(x);
        case Kind::EaseOutExpo:
            return easeOutExpo(x);
        case Kind::CubicBezier:
            return bezier(x);
        }
        return x;
    }

private:
    // based on libadwaita, like niri's bezier.rs
    static double point(double t, double a, double b)
    {
        const double omt = 1.0 - t;
        return 3.0 * omt * omt * t * a + 3.0 * omt * t * t * b + t * t * t;
    }
    double bezier(double x) const
    {
        if (x <= std::numeric_limits<double>::epsilon()) {
            return 0.0;
        }
        if (1.0 - std::numeric_limits<double>::epsilon() <= x) {
            return 1.0;
        }
        double lo = 0.0, hi = 1.0;
        for (int i = 0; i <= 30; i++) {
            const double guess = (lo + hi) / 2.0;
            if (x < point(guess, x1, x2)) {
                hi = guess;
            } else {
                lo = guess;
            }
        }
        return point((lo + hi) / 2.0, y1, y2);
    }
};

// One animation as niri's config describes it (`off`, `spring ...`, or `duration-ms` and `curve`), from `from` to `to`.
// The same calls as Spring has, so that the effects take either. Times are seconds since the start.
class Anim
{
public:
    Anim() = default;
    static Anim off(double from, double to)
    {
        Anim a;
        a.m_off = true;
        a.m_from = from;
        a.m_to = to;
        return a;
    }
    static Anim spring(double from, double to, double initialVelocity, double dampingRatio, double stiffness, double epsilon)
    {
        Anim a;
        a.m_spring = Spring(from, to, initialVelocity, dampingRatio, stiffness, epsilon);
        a.m_isSpring = true;
        a.m_from = finiteOr(from);
        a.m_to = finiteOr(to);
        return a;
    }
    static Anim easing(double from, double to, double durationMs, const Curve &curve)
    {
        Anim a;
        a.m_curve = curve;
        a.m_duration = finiteClamp(durationMs, 0.0, 600000.0, 0.0) / 1000.0;
        a.m_from = finiteOr(from);
        a.m_to = finiteOr(to);
        return a;
    }

    bool isOff() const { return m_off; }
    double duration() const { return m_off ? 0.0 : (m_isSpring ? m_spring.duration() : m_duration); }
    // like niri's Animation::value_at / clamped_value
    double value(double t) const
    {
        if (m_off) {
            return m_to; // nothing to animate: not even the first frame shows the old value
        }
        if (m_isSpring) {
            return m_spring.value(t);
        }
        if (m_duration <= 0) {
            return m_to; // an easing of 0 ms is the same
        }
        if (std::isnan(t)) {
            return m_to;
        }
        if (t <= 0) {
            return m_from;
        }
        if (!(t < m_duration)) {
            return m_to; // niri: after the duration the animation is at its target, whatever the curve gives at 1
        }
        const double v = m_curve.y(t / m_duration) * (m_to - m_from) + m_from;
        return std::isfinite(v) ? v : m_to;
    }
    double clampedValue(double t) const
    {
        if (m_isSpring) {
            return m_spring.clampedValue(t);
        }
        if (std::isnan(t)) {
            return m_to;
        }
        return std::clamp(value(t), std::min(m_from, m_to), std::max(m_from, m_to));
    }
    // the speed at t (value units per second of this animation's own time), by a central difference; 0 before the start,
    // after the end, and for `off`. For handing an interrupted animation's speed to the next one.
    double velocity(double t) const
    {
        if (m_off || t < 0 || isDone(t)) {
            return 0.0;
        }
        const double h = 1e-4;
        const double a = std::max(t - h, 0.0);
        const double b = std::min(t + h, duration());
        return b > a ? (value(b) - value(a)) / (b - a) : 0.0;
    }
    bool isDone(double t) const { return m_off || (m_isSpring ? m_spring.isDone(t) : !(t < m_duration)); }
    double from() const { return m_from; }
    double to() const { return m_to; }

private:
    bool m_off = false;
    bool m_isSpring = false;
    Spring m_spring;
    Curve m_curve;
    double m_duration = 0;
    double m_from = 0, m_to = 0;
};

// One animation setting, as Klass's config keeps it (the text that tools/niri2klass.py and the importer write):
//   "off"
//   "spring <damping-ratio> <stiffness> <epsilon>"
//   "<linear|ease-out-quad|ease-out-cubic|ease-out-expo> <duration-ms>"
//   "cubic-bezier <duration-ms> <x1> <y1> <x2> <y2>"
struct Spec
{
    enum class Kind { Off, Spring, Easing };
    Kind kind = Kind::Spring;
    double damping = 1.0, stiffness = 800, epsilon = 0.0001;
    double ms = 150;
    Curve curve;

    static Spec springSpec(double damping, double stiffness, double epsilon)
    {
        Spec s;
        s.kind = Kind::Spring;
        s.damping = damping;
        s.stiffness = stiffness;
        s.epsilon = epsilon;
        return s;
    }
    static Spec easingSpec(Curve::Kind curve, double ms)
    {
        Spec s;
        s.kind = Kind::Easing;
        s.curve.kind = curve;
        s.ms = ms;
        return s;
    }

    // a text that is not understood leaves `fallback`
    static Spec parse(const std::string &text, const Spec &fallback)
    {
        // Bound the work done on a malformed/oversized config line before any allocation or recursion.
        constexpr size_t MaxTextLength = 4096;
        constexpr size_t MaxTokens = 16;
        if (text.size() > MaxTextLength) {
            return fallback;
        }
        std::istringstream in(text);
        std::string word;
        if (!(in >> word)) {
            return fallback;
        }
        std::vector<double> n;
        std::string token;
        while (in >> token) {
            if (n.size() >= MaxTokens) {
                return fallback;
            }
            errno = 0;
            char *end = nullptr;
            const double v = std::strtod(token.c_str(), &end);
            if (end == token.c_str() || *end != '\0' || errno == ERANGE || !std::isfinite(v)) {
                return fallback; // reject nan/inf, overflows and trailing garbage in a token
            }
            n.push_back(v);
        }
        if (word == "off") {
            if (!n.empty()) {
                return fallback;
            }
            Spec s = fallback;
            s.kind = Kind::Off;
            return s;
        }
        if (word == "spring") {
            if (n.size() != 3) {
                return fallback;
            }
            // niri: damping-ratio 0.1 to 10, stiffness at least 1, epsilon 0.00001 to 0.1
            return springSpec(finiteClamp(n[0], 0.1, 10.0, fallback.damping),
                              finiteClamp(n[1], 1.0, 1.0e6, fallback.stiffness),
                              finiteClamp(n[2], 0.00001, 0.1, fallback.epsilon));
        }
        if (word == "cubic-bezier") {
            if (n.size() != 5) {
                return fallback;
            }
            Spec s = fallback;
            s.kind = Kind::Easing;
            s.ms = finiteClamp(n[0], 0.0, 600000.0, 150.0);
            s.curve = Curve{Curve::Kind::CubicBezier,
                            finiteClamp(n[1], 0.0, 1.0, 0.0),
                            finiteClamp(n[2], -10.0, 10.0, 0.0),
                            finiteClamp(n[3], 0.0, 1.0, 1.0),
                            finiteClamp(n[4], -10.0, 10.0, 0.0)};
            return s;
        }
        if (n.size() == 1 && (word == "linear" || word == "ease-out-quad" || word == "ease-out-cubic" || word == "ease-out-expo")) {
            Spec s = fallback;
            s.kind = Kind::Easing;
            s.ms = finiteClamp(n[0], 0.0, 600000.0, 150.0);
            s.curve.kind = word == "linear" ? Curve::Kind::Linear : word == "ease-out-quad" ? Curve::Kind::EaseOutQuad : word == "ease-out-cubic" ? Curve::Kind::EaseOutCubic : Curve::Kind::EaseOutExpo;
            return s;
        }
        return fallback;
    }
    // the text parse() reads
    std::string toString() const
    {
        std::ostringstream out;
        switch (kind) {
        case Kind::Off:
            return "off";
        case Kind::Spring:
            out << "spring " << damping << ' ' << stiffness << ' ' << epsilon;
            return out.str();
        case Kind::Easing:
            switch (curve.kind) {
            case Curve::Kind::Linear:
                out << "linear " << ms;
                break;
            case Curve::Kind::EaseOutQuad:
                out << "ease-out-quad " << ms;
                break;
            case Curve::Kind::EaseOutCubic:
                out << "ease-out-cubic " << ms;
                break;
            case Curve::Kind::EaseOutExpo:
                out << "ease-out-expo " << ms;
                break;
            case Curve::Kind::CubicBezier:
                out << "cubic-bezier " << ms << ' ' << curve.x1 << ' ' << curve.y1 << ' ' << curve.x2 << ' ' << curve.y2;
                break;
            }
            return out.str();
        }
        return "off";
    }

    // `timeFactor` stretches the time (KWin's animation speed setting, niri's slowdown): a spring gets 1 / factor^2 of its
    // stiffness and the velocity per second shrinks with it, an easing lasts factor times as long
    Anim make(double from, double to, double initialVelocity = 0.0, double timeFactor = 1.0) const
    {
        const double factor = finiteClamp(timeFactor, 1.0e-6, 1.0e6, 1.0);
        switch (kind) {
        case Kind::Off:
            return Anim::off(from, to);
        case Kind::Spring: {
            const double d = finiteClamp(damping, 0.001, 100.0, 1.0);
            const double k = finiteClamp(stiffness, 1.0e-6, 1.0e9, 800.0);
            const double e = finiteClamp(epsilon, 1.0e-9, 1.0, 0.0001);
            return Anim::spring(from, to, finiteOr(initialVelocity) / factor, d, k / (factor * factor), e);
        }
        case Kind::Easing:
            return Anim::easing(from, to, finiteClamp(ms, 0.0, 600000.0, 150.0) * factor, curve);
        }
        return Anim::off(from, to);
    }

    // The same for an effect that stretches time itself (its clock runs at clockSpeed(timeFactor)): the animation is made on
    // niri's own time, and no time at all (animations off, KWin's speed at instant) makes it an immediate one
    Anim makeOnClock(double from, double to, double initialVelocity, double timeFactor) const
    {
        return (std::isfinite(timeFactor) && timeFactor > 0.0) ? make(from, to, initialVelocity) : Anim::off(from, to);
    }
};

// How fast an effect's clock has to run for the time factor (KWin's animation speed times niri's slowdown, 0 when the
// animations are off): 1 / factor, and so fast that everything is over in the next frame when there is no time at all.
// (A fallback of 1.0 for "off" once made the drag release of klass_swipe animate at normal speed.)
inline double clockSpeed(double timeFactor)
{
    return (std::isfinite(timeFactor) && timeFactor > 0.0)
        ? 1.0 / finiteClamp(timeFactor, 1.0e-6, 1.0e6, 1.0)
        : 1e6;
}

// The `animations` block, per effect plugin (every plugin has its own copy and loads it from kwinrc, see AnimConfig.h)
struct Config
{
    bool off = false;       // niri: animations { off }
    double slowdown = 1.0;  // niri: animations { slowdown N }
    bool motionEnhancements = false; // optional distance timing and per-axis motion arcs
    // the touchpad gesture switches of Klass's settings: a gesture that is off is not taken at all, KWin and tools such as
    // InputActions get it
    bool gestureScroll = true;        // 3 fingers horizontal
    bool gestureDesktopSwitch = true; // 3 fingers vertical
    bool gestureOverview = true;      // 4 fingers vertical
    bool desktopSwitchSlideWallpaper = true; // off: only the windows slide when the desktops switch
    Spec windowOpen = Spec::easingSpec(Curve::Kind::EaseOutExpo, Defaults::openMs);
    Spec windowClose = Spec::easingSpec(Curve::Kind::EaseOutQuad, Defaults::closeMs);
    // layer-shell overlays (gsr-ui and the like): Klass's own animation category
    Spec overlayOpen = Spec::easingSpec(Curve::Kind::EaseOutExpo, Defaults::openMs);
    Spec overlayClose = Spec::easingSpec(Curve::Kind::EaseOutQuad, Defaults::closeMs);
    Spec overlayMovement = Spec::springSpec(Defaults::moveDamping, Defaults::moveStiffness, Defaults::moveEpsilon);
    Spec overlayResize = Spec::springSpec(Defaults::resizeDamping, Defaults::resizeStiffness, Defaults::resizeEpsilon);
    bool overlayFadeOnly = true; // overlays open and close by fading only, without the open/close scale
    bool popupGrowFromPointer = false; // menus/flyouts fade in at a small size, then grow from the pointer on a small spring
    Spec horizontalViewMovement = Spec::springSpec(1.0, 800, 0.0001);
    Spec windowMovement = Spec::springSpec(Defaults::moveDamping, Defaults::moveStiffness, Defaults::moveEpsilon);
    Spec windowResize = Spec::springSpec(Defaults::resizeDamping, Defaults::resizeStiffness, Defaults::resizeEpsilon);
    Spec workspaceSwitch = Spec::springSpec(Defaults::workspaceDamping, Defaults::workspaceStiffness, Defaults::workspaceEpsilon);
    Spec overviewOpenClose = Spec::springSpec(1.0, 800, 0.0001);

    // the setting an animation key (kwinrc's animWindowOpen, ...) has in this copy of the config, as text; "" for an unknown key
    std::string describe(const std::string &key) const
    {
        const Spec *spec = key == "animWindowOpen" ? &windowOpen
            : key == "animWindowClose" ? &windowClose
            : key == "animOverlayOpen" ? &overlayOpen
            : key == "animOverlayClose" ? &overlayClose
            : key == "animOverlayMovement" ? &overlayMovement
            : key == "animOverlayResize" ? &overlayResize
            : key == "animHorizontalViewMovement" ? &horizontalViewMovement
            : key == "animWindowMovement" ? &windowMovement
            : key == "animWindowResize" ? &windowResize
            : key == "animWorkspaceSwitch" ? &workspaceSwitch
            : key == "animOverviewOpenClose" ? &overviewOpenClose
                                             : nullptr;
        return spec ? spec->toString() : std::string();
    }

    // the clock rate niri gives every animation: 1 / slowdown, and no time at all when they are off
    double timeScale() const { return off ? 0.0 : 1.0 / finiteClamp(slowdown, 0.001, 1000.0, 1.0); }
    // the divisor of time for what the fingers drive (a gesture's release): niri's slowdown only, so neither the off switch
    // nor KWin's animation speed changes how a gesture feels
    double gestureFactor() const { return finiteClamp(slowdown, 0.001, 1000.0, 1.0); }

    // built once per change of the settings (a spring works out its duration with a loop)
    Anim move;      // window-movement, offset multiplier 1 -> 0
    Anim viewMove;  // horizontal-view-movement, the same
    Anim resize;    // window-resize, 0 -> 1
    Anim open;      // window-open, 0 -> 1
    Anim close;     // window-close, 0 -> 1
    Anim overlayOpenAnim;   // overlay-open, 0 -> 1
    Anim overlayCloseAnim;  // overlay-close, 0 -> 1
    Anim overlayMove;       // overlay-movement, 1 -> 0
    Anim overlayResizeAnim; // overlay-resize, 0 -> 1
    void rebuild()
    {
        open = windowOpen.make(0.0, 1.0);
        close = windowClose.make(0.0, 1.0);
        move = windowMovement.make(1.0, 0.0);
        viewMove = horizontalViewMovement.make(1.0, 0.0);
        resize = windowResize.make(0.0, 1.0);
        overlayOpenAnim = overlayOpen.make(0.0, 1.0);
        overlayCloseAnim = overlayClose.make(0.0, 1.0);
        overlayMove = overlayMovement.make(1.0, 0.0);
        overlayResizeAnim = overlayResize.make(0.0, 1.0);
    }
    Config() { rebuild(); }
};

inline Config &config()
{
    static Config c;
    return c;
}

// The spring a context menu or flyout grows on after its quick fade-in, from the given small scale to 1. Its damping
// is below 1 so it overshoots slightly at the end; callers run it on the normal animation clock.
inline Spring popupGrowSpring(double from = popupGrowStartScale)
{
    return Spring(from, 1.0, 0.0, popupGrowDamping, popupGrowStiffness, popupGrowEpsilon);
}

// The spring that carries a gesture preview (value `from` to `to`, `velocity` per second of animation time) after the fingers
// let go, derived from the user's own setting `spec`: a spring is used as configured, an easing becomes the critically damped
// spring that settles in about the same time, and "off" becomes an immediate one. The caller runs it on the clock the
// animations use (time divided by NiriAnim::timeFactor(), see the effects), like the springs of AnimConfig.
inline Spring gestureSpring(const Spec &spec, double from, double to, double velocity)
{
    switch (spec.kind) {
    case Spec::Kind::Spring:
        return Spring(from, to, velocity, spec.damping, spec.stiffness, spec.epsilon);
    case Spec::Kind::Easing: {
        const double ms = finiteClamp(spec.ms, 0.0, 600000.0, 150.0);
        const double omega = 6.6 / std::max(ms / 1000.0, 0.02);
        return Spring(from, to, velocity, 1.0, omega * omega, 0.0005);
    }
    default:
        return Spring(from, to, 0.0, 1.0, 1.0e7, 0.01);
    }
}

// niri's animations for moving (offset multiplier 1 -> 0), for the view moving, and for resizing (0 -> 1)
inline const Anim &moveSpring() { return config().move; }
inline const Anim &viewMoveSpring() { return config().viewMove; }
inline const Anim &resizeSpring() { return config().resize; }
inline const Anim &openAnim() { return config().open; }
inline const Anim &closeAnim() { return config().close; }
// the same for layer-shell overlays (Klass's own category): open, close, move, resize
inline const Anim &overlayOpenAnim() { return config().overlayOpenAnim; }
inline const Anim &overlayCloseAnim() { return config().overlayCloseAnim; }
inline const Anim &overlayMoveSpring() { return config().overlayMove; }
inline const Anim &overlayResizeSpring() { return config().overlayResizeAnim; }

} // namespace NiriAnim
