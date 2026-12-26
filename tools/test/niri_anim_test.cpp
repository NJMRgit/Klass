// Unit test of effect-cpp/common/NiriAnim.h (no Qt, no KWin): every curve kind, the spring kinds, off, retargeting.
// Build and run: tools/test-anim.sh
#include "NiriAnim.h"

#include <cstdio>
#include <cstdlib>

using namespace NiriAnim;

static int failures = 0;
static void check(bool ok, const char *what, double a = 0, double b = 0)
{
    if (!ok) {
        std::printf("FAIL %s (%g, %g)\n", what, a, b);
        ++failures;
    } else {
        std::printf("ok   %s\n", what);
    }
}
static bool near(double a, double b, double eps = 1e-6) { return std::fabs(a - b) <= eps; }

// start, end and (for the easings) monotonic from start to end, for from < to and from > to
static void easingChecks(const char *name, const Spec &spec)
{
    for (double dir : {1.0, -1.0}) {
        const double from = dir > 0 ? 2.0 : 5.0, to = dir > 0 ? 5.0 : 2.0;
        for (double factor : {1.0, 0.25, 4.0}) {
            const Anim a = spec.make(from, to, 0.0, factor);
            const double dur = a.duration();
            char buf[160];
            std::snprintf(buf, sizeof buf, "%s %s x%g: starts at from", name, dir > 0 ? "up" : "down", factor);
            check(near(a.value(0), from), buf, a.value(0), from);
            std::snprintf(buf, sizeof buf, "%s %s x%g: ends exactly at to", name, dir > 0 ? "up" : "down", factor);
            check(near(a.value(dur), to) && near(a.value(dur + 5), to) && a.isDone(dur), buf, a.value(dur), to);
            bool mono = true, inside = true;
            double prev = from;
            for (int i = 1; i <= 1000; ++i) {
                const double v = a.value(dur * i / 1000.0);
                mono = mono && (dir * (v - prev) >= -1e-9);
                inside = inside && dir * (v - from) >= -1e-9 && dir * (to - v) >= -1e-9;
                prev = v;
            }
            std::snprintf(buf, sizeof buf, "%s %s x%g: monotonic and never past the end", name, dir > 0 ? "up" : "down", factor);
            check(mono && inside, buf);
            std::snprintf(buf, sizeof buf, "%s %s x%g: lasts ms * factor", name, dir > 0 ? "up" : "down", factor);
            check(near(dur, spec.ms * factor / 1000.0), buf, dur, spec.ms * factor / 1000.0);
        }
    }
}

int main()
{
    easingChecks("linear", Spec::easingSpec(Curve::Kind::Linear, 300));
    easingChecks("ease-out-quad", Spec::easingSpec(Curve::Kind::EaseOutQuad, 150));
    easingChecks("ease-out-cubic", Spec::easingSpec(Curve::Kind::EaseOutCubic, 250));
    easingChecks("ease-out-expo", Spec::easingSpec(Curve::Kind::EaseOutExpo, 150));
    easingChecks("cubic-bezier", Spec::parse("cubic-bezier 400 0.25 0.1 0.25 1", Spec()));
    easingChecks("very short 1 ms", Spec::easingSpec(Curve::Kind::EaseOutCubic, 1));
    easingChecks("very long 20 s", Spec::easingSpec(Curve::Kind::EaseOutExpo, 20000));
    {
        const Anim lin = Spec::easingSpec(Curve::Kind::Linear, 1000).make(0, 1);
        check(near(lin.value(0.25), 0.25) && near(lin.value(0.5), 0.5), "linear is a straight line");
        const Anim q = Spec::easingSpec(Curve::Kind::EaseOutQuad, 1000).make(0, 1);
        check(near(q.value(0.5), 0.75), "ease-out-quad at half is 0.75", q.value(0.5), 0.75);
        const Anim c = Spec::easingSpec(Curve::Kind::EaseOutCubic, 1000).make(0, 1);
        check(near(c.value(0.5), 0.875), "ease-out-cubic at half is 0.875", c.value(0.5), 0.875);
        const Anim e = Spec::easingSpec(Curve::Kind::EaseOutExpo, 1000).make(0, 1);
        check(near(e.value(0.5), 1 - std::pow(2.0, -5.0)), "ease-out-expo at half");
        // an overshooting cubic-bezier may leave the range, but starts and ends right
        const Anim b = Spec::parse("cubic-bezier 500 0.2 1.5 0.4 1", Spec()).make(0, 1);
        check(near(b.value(0), 0) && near(b.value(0.5), 1) && near(b.value(2), 1), "cubic-bezier with overshoot starts and ends right");
    }
    // off: immediately at the end, at every time, including 0 (no frame at the old value)
    {
        const Anim o = Spec::parse("off", Spec()).make(3, 7);
        check(o.isOff() && o.isDone(0) && near(o.duration(), 0), "off is done at once");
        check(near(o.value(0), 7) && near(o.value(0.1), 7) && near(o.value(-1), 7), "off is at the end at every time (no wrong first frame)", o.value(0), 7);
        const Anim zero = Spec::easingSpec(Curve::Kind::EaseOutCubic, 0).make(3, 7);
        check(near(zero.value(0), 7) && zero.isDone(0), "an easing of 0 ms is at the end at time 0", zero.value(0), 7);
        const Anim noTime = Spec::springSpec(1, 800, 0.0001).makeOnClock(3, 7, 5, 0.0);
        check(noTime.isOff() && near(noTime.value(0), 7), "no time at all (time factor 0) is immediate");
    }
    // springs: damping ratios 0.2 (bounce), 1 (critical), 3 (over), 10; settle, never past the end when critical/over
    for (double damping : {0.2, 0.5, 1.0, 3.0, 10.0}) {
        for (double stiffness : {100.0, 800.0, 3000.0}) {
            for (double dir : {1.0, -1.0}) {
                const double from = dir > 0 ? 0.0 : 1.0, to = dir > 0 ? 1.0 : 0.0;
                const Anim a = Spec::springSpec(damping, stiffness, 0.0001).make(from, to, 0.0, 1.0);
                const double dur = a.duration();
                char buf[160];
                std::snprintf(buf, sizeof buf, "spring %g/%g %s: finite duration, ends at to", damping, stiffness, dir > 0 ? "up" : "down");
                check(std::isfinite(dur) && dur > 0 && near(a.value(dur), to) && near(a.value(dur + 1), to) && a.isDone(dur), buf, dur);
                double maxOver = 0, prev = from;
                bool mono = true;
                for (int i = 0; i <= 2000; ++i) {
                    const double v = a.value(dur * i / 2000.0);
                    maxOver = std::max(maxOver, dir * (v - to));
                    mono = mono && dir * (v - prev) >= -1e-9;
                    prev = v;
                }
                if (damping >= 1.0) {
                    std::snprintf(buf, sizeof buf, "spring %g/%g %s: no overshoot, monotonic", damping, stiffness, dir > 0 ? "up" : "down");
                    check(maxOver <= 1e-3 && mono, buf, maxOver);
                } else {
                    std::snprintf(buf, sizeof buf, "spring %g/%g %s: bounces past the end", damping, stiffness, dir > 0 ? "up" : "down");
                    check(maxOver > 1e-3, buf, maxOver);
                }
                // the time factor stretches it: factor 2 lasts twice as long, the same shape
                const Anim slow = Spec::springSpec(damping, stiffness, 0.0001).make(from, to, 0.0, 2.0);
                std::snprintf(buf, sizeof buf, "spring %g/%g %s: factor 2 is the same shape twice as long", damping, stiffness, dir > 0 ? "up" : "down");
                check(near(slow.value(dur), a.value(dur / 2), 1e-6) && near(slow.duration(), dur * 2, dur * 0.01), buf, slow.duration(), dur * 2);
            }
        }
    }
    // clamped values stay inside [from, to] for every setting, even when the spring starts moving the other way or an
    // easing curve overshoots; the resize cross-fade and the open fade use them as fractions of the animation
    for (const char *text : {"spring 0.2 800 0.0001", "spring 0.47 1261 0.0001", "spring 1 800 0.0001", "spring 3 800 0.0001",
                             "cubic-bezier 300 0.2 1.8 0.4 -0.8", "linear 200", "off"}) {
        const Spec spec = Spec::parse(text, Spec());
        for (double dir : {1.0, -1.0}) {
            const double from = dir > 0 ? 0.0 : 1.0, to = dir > 0 ? 1.0 : 0.0;
            for (double v0 : {-30.0, 0.0, 30.0}) {
                const Anim a = spec.make(from, to, v0, 1.0);
                const double dur = a.duration();
                bool inside = true;
                for (int i = 0; i <= 500; ++i) {
                    const double v = a.clampedValue(dur * i / 500.0);
                    inside = inside && v >= std::min(from, to) - 1e-9 && v <= std::max(from, to) + 1e-9;
                }
                char buf[180];
                std::snprintf(buf, sizeof buf, "clamped value (%s) %s v0=%g stays in [from, to]", text, dir > 0 ? "up" : "down", v0);
                check(inside, buf);
            }
        }
    }
    // retarget continuity: a new animation made from the position and velocity of one running keeps both
    for (const char *text : {"spring 1 800 0.0001", "spring 0.4 600 0.0001", "spring 3 1000 0.0001", "ease-out-cubic 400", "linear 300", "off"}) {
        const Spec spec = Spec::parse(text, Spec());
        const Anim first = spec.make(0, 1, 0.0, 1.0);
        const double t = first.isOff() ? 0.0 : first.duration() * 0.3;
        const double p = first.value(t), v = first.velocity(t);
        const Anim second = spec.make(p, 0.0, v, 1.0);
        char buf[160];
        std::snprintf(buf, sizeof buf, "retarget (%s): position continues", text);
        check(near(second.value(0), first.isOff() ? 0.0 : p), buf);
        if (spec.kind == Spec::Kind::Spring) {
            const double eps = 1e-7;
            const double v2 = (second.value(eps) - second.value(0)) / eps;
            std::snprintf(buf, sizeof buf, "retarget (%s): velocity continues", text);
            check(std::fabs(v2 - v) < std::max(0.02 * std::fabs(v), 0.02), buf, v2, v);
        }
    }
    // Anim::velocity of a straight line, and zero outside the animation
    {
        const Anim lin = Spec::easingSpec(Curve::Kind::Linear, 1000).make(0, 2);
        check(near(lin.velocity(0.5), 2.0, 1e-4) && lin.velocity(5) == 0.0 && lin.velocity(-1) == 0.0, "velocity: linear 2 per second, 0 after the end");
    }
    // the same with a time factor: the velocity handed over is per second of niri's time
    {
        const double f = 2.0;
        const Anim first = Spec::springSpec(1, 800, 0.0001).make(0, 1, 0.0, f);
        const double t = 0.1, realV = first.velocity(t);
        const Anim next = Spec::springSpec(1, 800, 0.0001).make(first.value(t), 0.0, realV * f, f);
        const double v2 = (next.value(1e-4) - next.value(0)) / 1e-4;
        check(std::fabs(v2 - realV) < 0.02 * std::fabs(realV) + 1e-3, "retarget with a time factor keeps the real speed", v2, realV);
    }
    // parse: bad text keeps the fallback; ranges as niri
    {
        const Spec fb = Spec::springSpec(1, 800, 0.0001);
        check(Spec::parse("", fb).kind == Spec::Kind::Spring && Spec::parse("nonsense 3", fb).kind == Spec::Kind::Spring, "parse: unknown text keeps the fallback");
        check(Spec::parse("spring 100 0 5", fb).damping == 10.0 && Spec::parse("spring 100 0 5", fb).stiffness == 1.0, "parse: spring values are clamped like niri");
        check(Spec::parse("ease-out-expo 150", fb).kind == Spec::Kind::Easing && Spec::parse("off", fb).kind == Spec::Kind::Off, "parse: easing and off");
    }
    // gestureSpring: settles at the target for every kind of setting
    for (const char *text : {"off", "linear 200", "ease-out-expo 150", "spring 0.3 500 0.0001", "spring 1 800 0.0001"}) {
        const Spring s = gestureSpring(Spec::parse(text, Spec()), 0.4, 3.0, 2.0);
        char buf[160];
        std::snprintf(buf, sizeof buf, "gesture spring (%s): settles at the target", text);
        check(s.duration() >= 0 && std::isfinite(s.duration()) && near(s.value(s.duration()), 3.0) && near(s.value(0), 0.4), buf);
    }
    // a gesture's release runs on the gesture factor: the off switch and a slowdown of 0 change the keyboard's animations only
    {
        Config c;
        const double on = c.gestureFactor();
        c.off = true;
        check(c.timeScale() == 0.0 && c.gestureFactor() == on && on == 1.0, "gesture factor: the animations-off switch does not touch it");
        c.off = false;
        c.slowdown = 2.0;
        check(c.gestureFactor() == 2.0, "gesture factor: niri's slowdown still stretches it");
        const Spring a1 = gestureSpring(Spec::springSpec(1.0, 800, 0.0001), 0, 1, 0.5);
        c.off = true;
        const Spring a2 = gestureSpring(Spec::springSpec(1.0, 800, 0.0001), 0, 1, 0.5);
        check(a1.duration() == a2.duration() && a1.duration() > 0, "gesture spring: the same duration with the animations on or off");
    }
    // toString is what parse reads (the live test compares it with what was written to kwinrc)
    for (const char *text : {"off", "spring 1 800 0.0001", "spring 0.4 600 0.001", "linear 300", "ease-out-quad 150", "ease-out-cubic 250", "ease-out-expo 150", "cubic-bezier 400 0.25 0.1 0.25 1"}) {
        const Spec spec = Spec::parse(text, Spec());
        check(spec.toString() == text && Spec::parse(spec.toString(), Spec()).toString() == text, text);
    }
    {
        Config c;
        c.windowOpen = Spec::parse("linear 90", c.windowOpen);
        c.overlayOpen = Spec::parse("linear 120", c.overlayOpen);
        c.overlayClose = Spec::parse("spring 1 800 0.0001", c.overlayClose);
        check(c.overlayFadeOnly && c.describe("animWindowOpen") == "linear 90" && c.describe("animOverlayOpen") == "linear 120"
              && c.describe("animOverlayClose") == "spring 1 800 0.0001" && c.describe("animOverlayMovement") == "spring 1 800 0.0001"
              && c.describe("animOverlayResize") == "spring 1 800 0.0001" && c.describe("animWorkspaceSwitch") == "spring 1 1000 0.0001"
              && c.describe("nope").empty(), "Config::describe");
    }
    // Enhanced motion overlays gentle distance timing and arcs on the configured springs.
    {
        check(motionDistanceTimeFactor(500.0) > 0.99 && motionDistanceTimeFactor(500.0) < 1.01,
              "distance timing: a typical 500 px move keeps the configured speed");
        check(motionDistanceTimeFactor(0.0) == 0.86 && motionDistanceTimeFactor(5000.0) == 1.18
              && motionDistanceTimeFactor(800.0) > motionDistanceTimeFactor(200.0),
              "distance timing: short moves are quicker, long moves slightly slower, clamped 0.86-1.18");
        check(motionArcLeadingFraction == 0.60
              && motionGestureCommitFraction == 0.25 && motionGestureFlickSeconds == 1.0,
              "motion constants: arc 60%, gesture 25% / one-second flick");
        // The user's spring character is preserved: 0.75 damping still has a small, noticeable overshoot.
        const Anim userMove = Spec::parse("spring 0.75 800 0.0001", Spec()).make(0.0, 1.0);
        double maxOver = 0.0;
        for (int i = 0; i <= 1000; ++i) {
            maxOver = std::max(maxOver, userMove.value(userMove.duration() * 0.5 * i / 1000.0) - 1.0);
        }
        check(maxOver > 0.002 && maxOver < 0.05, "enhanced motion respects the configured 0.75 spring: subtle overshoot, no hard snap", maxOver);
        // A 0.6 time factor on the leading axis reaches the target earlier while keeping its curve shape.
        const Anim leading = Spec::parse("spring 0.75 800 0.0001", Spec()).make(0.0, 1.0, 0.0, 0.6);
        const Anim trailing = Spec::parse("spring 0.75 800 0.0001", Spec()).make(0.0, 1.0, 0.0, 1.0);
        check(leading.duration() < trailing.duration() * 0.65,
              "arc motion: the leading axis finishes at about 60% of the other axis", leading.duration(), trailing.duration());
        Config c;
        check(!c.motionEnhancements, "Config::motionEnhancements is opt-in (off by default, preserving Klass/niri motion)");
        check(!c.popupGrowFromPointer, "Config::popupGrowFromPointer is opt-in (off by default, preserving Klass's popup fade)");
    }
    // Context menu grow: a quick fade at the small size, then a spring grow-out with a small overshoot at the end.
    {
        check(popupFadeSeconds > 0.05 && popupFadeSeconds < 0.2, "popup grow: the fade-in step is quick", popupFadeSeconds);
        check(popupGrowScaleFor(220.0, 180.0) < popupGrowScaleFor(500.0, 420.0)
              && popupGrowScaleFor(500.0, 420.0) <= popupGrowStartScale
              && popupGrowScaleFor(20.0, 20.0) == popupGrowMinStartScale,
              "popup grow: compact context menus start smaller than tray flyouts", popupGrowScaleFor(220.0, 180.0), popupGrowScaleFor(500.0, 420.0));
        const double from = popupGrowScaleFor(220.0, 180.0);
        const Spring g = popupGrowSpring(from);
        check(near(g.value(0.0), from) && near(g.value(g.duration()), 1.0) && near(g.value(g.duration() + 1.0), 1.0),
              "popup grow spring: starts at the small scale and settles at 1");
        double maxScale = 0.0;
        for (int i = 0; i <= 1000; ++i) {
            maxScale = std::max(maxScale, g.value(g.duration() * i / 1000.0));
        }
        check(maxScale > 1.0 && maxScale < 1.02, "popup grow spring: a small overshoot at the end, no visible bounce", maxScale);
        check(g.duration() > 0.15 && g.duration() < 0.45, "popup grow spring: settles quickly", g.duration());
        // Closing runs the same steps in reverse: shrink from 1 to the small scale, then fade at that size.
        const Spring reverse = Spring(1.0, from, 0.0, popupCloseDamping, popupCloseStiffness, popupGrowEpsilon);
        check(near(reverse.value(0.0), 1.0) && near(reverse.value(reverse.duration()), from),
              "popup close: the reverse spring starts at full size and settles at the small scale");
        double minReverse = 1.0;
        for (int i = 0; i <= 1000; ++i) {
            minReverse = std::min(minReverse, reverse.value(reverse.duration() * i / 1000.0));
        }
        check(minReverse >= from - 1e-6, "popup close: no undershoot, so the combined fade and shrink end smoothly", minReverse);
        check(near(popupCloseSpeed, 1.7), "popup close: runs 1.7x faster than the opening", popupCloseSpeed);
    }
    std::printf("%s: %d failed\n", failures ? "FAIL" : "all ok", failures);
    return failures ? 1 : 0;
}
