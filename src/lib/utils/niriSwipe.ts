// like niri's touchpad view gesture: the release spring and the choice of where the view comes to rest

class NiriSpring implements NiriAnimation {
    private readonly from: number;
    private readonly to: number;
    private readonly velocity: number;
    private readonly damping: number;
    private readonly stiffness: number;
    private readonly epsilon: number;
    public readonly duration: number;

    constructor(
        from: number,
        to: number,
        velocity: number,
        dampingRatio: number,
        stiffness: number,
        epsilon: number,
    ) {
        const finite = (value: number, fallback: number) => Number.isFinite(value) ? value : fallback;
        this.from = finite(from, 0);
        this.to = finite(to, 0);
        this.velocity = finite(velocity, 0);
        this.stiffness = Math.max(finite(stiffness, 0), 0);
        this.damping = Math.max(finite(dampingRatio, 0), 0) * 2 * Math.sqrt(this.stiffness);
        this.epsilon = Math.max(finite(epsilon, 0.0001), 0);
        this.duration = this.computeDuration();
    }

    public value(t: number) {
        if (t <= 0) {
            return this.from;
        }
        if (t >= this.duration) {
            return this.to;
        }
        return this.oscillate(t);
    }

    private oscillate(t: number) {
        const beta = this.damping / 2;
        const omega0 = Math.sqrt(this.stiffness);
        const x0 = this.from - this.to;
        const envelope = Math.exp(-beta * t);
        if (Math.abs(beta - omega0) <= 1.1920929e-7) {
            return this.to + envelope * (x0 + (beta * x0 + this.velocity) * t);
        } else if (beta < omega0) {
            const omega1 = Math.sqrt(omega0 * omega0 - beta * beta);
            return this.to + envelope * (x0 * Math.cos(omega1 * t) + ((beta * x0 + this.velocity) / omega1) * Math.sin(omega1 * t));
        }
        const omega2 = Math.sqrt(beta * beta - omega0 * omega0);
        const cosh = (Math.exp(omega2 * t) + Math.exp(-omega2 * t)) / 2;
        const sinh = (Math.exp(omega2 * t) - Math.exp(-omega2 * t)) / 2;
        return this.to + envelope * (x0 * cosh + ((beta * x0 + this.velocity) / omega2) * sinh);
    }

    private computeDuration() {
        const delta = 0.001;
        const beta = this.damping / 2;
        const finiteResult = (value: number) => Number.isFinite(value) && value >= 0 ? value : 0;
        if (!Number.isFinite(beta) || beta <= 2.220446049250313e-16) {
            return 0; // a spring that never decays would hold the animation forever
        }
        if (!Number.isFinite(this.stiffness) || this.stiffness <= 0 || !Number.isFinite(this.epsilon) ||
            this.epsilon <= 0 || this.epsilon >= 1) {
            return 0;
        }
        if (Math.abs(this.to - this.from) <= 2.220446049250313e-16) {
            return 0;
        }
        const omega0 = Math.sqrt(this.stiffness);
        const x0 = -Math.log(this.epsilon) / beta;
        if (!Number.isFinite(x0)) {
            return 0;
        }
        if (Math.abs(beta - omega0) <= 1.1920929e-7 || beta < omega0) {
            return finiteResult(x0);
        }
        let y0 = this.oscillate(x0);
        let m = (this.oscillate(x0 + delta) - y0) / delta;
        let x1 = (this.to - y0 + m * x0) / m;
        let y1 = this.oscillate(x1);
        for (let i = 0; Math.abs(this.to - y1) > this.epsilon; i++) {
            if (i > 1000) {
                return 0;
            }
            const previousX1 = x1;
            y0 = y1;
            m = (this.oscillate(previousX1 + delta) - y0) / delta;
            x1 = (this.to - y0 + m * previousX1) / m;
            y1 = this.oscillate(x1);
            if (!Number.isFinite(y1)) {
                return finiteResult(previousX1);
            }
        }
        return finiteResult(x1);
    }
}

// what the view settles with: niri's horizontal-view-movement, a spring or an easing (or nothing when it is off)
interface NiriAnimation {
    readonly duration: number; // seconds
    value(t: number): number;
}

// like niri's easing curves
function niriCurve(name: string, points: number[]): (x: number) => number {
    const point = (t: number, a: number, b: number) => {
        const omt = 1 - t;
        return 3 * omt * omt * t * a + 3 * omt * t * t * b + t * t * t;
    };
    switch (name) {
    case "ease-out-quad":
        return x => 1 - (1 - x) * (1 - x);
    case "ease-out-cubic":
        return x => 1 - Math.pow(1 - x, 3);
    case "ease-out-expo":
        return x => 1 - Math.pow(2, -10 * x);
    case "cubic-bezier":
        return x => {
            if (x <= 2.220446049250313e-16) {
                return 0;
            }
            if (1 - 2.220446049250313e-16 <= x) {
                return 1;
            }
            let lo = 0;
            let hi = 1;
            for (let i = 0; i <= 30; i++) {
                const guess = (lo + hi) / 2;
                if (x < point(guess, points[0], points[2])) {
                    hi = guess;
                } else {
                    lo = guess;
                }
            }
            return point((lo + hi) / 2, points[1], points[3]);
        };
    }
    return x => x;
}

class NiriEasing implements NiriAnimation {
    public readonly duration: number;
    private readonly curve: (x: number) => number;

    constructor(private readonly from: number, private readonly to: number, ms: number, curve: string, points: number[]) {
        const duration = Number.isFinite(ms) ? Math.max(ms, 0) / 1000 : 0;
        this.duration = Number.isFinite(duration) ? duration : 0;
        this.curve = niriCurve(curve, points);
    }

    public value(t: number) {
        if (t <= 0) {
            return this.from;
        }
        if (t >= this.duration) {
            return this.to;
        }
        return this.curve(t / this.duration) * (this.to - this.from) + this.from;
    }
}

// the animation of one setting text ("off", "spring 1 800 0.0001", "ease-out-expo 150"); `timeFactor` stretches time
// like niri's slowdown; text that is not understood leaves `fallback`
function niriAnimation(text: string, fallback: string, from: number, to: number, velocity: number, timeFactor = 1): NiriAnimation {
    const parse = (value: string) => {
        const words = value.trim().split(/\s+/).filter(word => word !== "");
        const numbers = words.slice(1).map(word => {
            if (!/^[+-]?(?:\d+(?:\.\d*)?|\.\d+)(?:[eE][+-]?\d+)?$/.test(word)) {
                return NaN;
            }
            const n = Number(word);
            return Number.isFinite(n) ? n : NaN;
        });
        return { kind: words[0] ?? "", numbers: numbers };
    };
    let spec = parse(text);
    const maxAnimationMs = 1000000;
    const known = (s: { kind: string, numbers: number[] }) => {
        if (!s.numbers.every(n => Number.isFinite(n))) {
            return false;
        }
        if (s.kind === "off") {
            return s.numbers.length === 0;
        }
        if (s.kind === "spring") {
            return s.numbers.length === 3 && s.numbers[1] > 0;
        }
        if (s.kind === "cubic-bezier") {
            return s.numbers.length === 5 && s.numbers[0] >= 0 && s.numbers[0] <= maxAnimationMs;
        }
        return ["linear", "ease-out-quad", "ease-out-cubic", "ease-out-expo"].includes(s.kind) &&
            s.numbers.length === 1 && s.numbers[0] >= 0 && s.numbers[0] <= maxAnimationMs;
    };
    if (!known(spec)) {
        spec = parse(fallback);
    }
    if (!known(spec)) {
        spec = parse("off");
    }
    const factor = Number.isFinite(timeFactor) && timeFactor > 0 ? Math.min(timeFactor, 1000) : 1;
    const n = spec.numbers;
    if (spec.kind === "off") {
        return new NiriEasing(to, to, 0, "linear", []);
    }
    if (spec.kind === "spring") {
        // niri's limits: damping-ratio 0.1 to 10, stiffness at least 1, epsilon 0.00001 to 0.1
        return new NiriSpring(from, to, velocity / factor, clamp(n[0], 0.1, 10), Math.min(Math.max(n[1], 1), 1000000) / (factor * factor), clamp(n[2], 0.00001, 0.1));
    }
    if (spec.kind === "cubic-bezier") {
        return new NiriEasing(from, to, n[0] * factor, spec.kind, [clamp(n[1], 0, 1), clamp(n[2], -100, 100), clamp(n[3], 0, 1), clamp(n[4], -100, 100)]);
    }
    return new NiriEasing(from, to, n[0] * factor, spec.kind, []);
}

// horizontal-view-movement (a spring 1.0 / 800 / 0.0001 by default), slowed down by the animations block (the global off switch does not touch it)
function niriViewAnimation(config: { animHorizontalViewMovement: string, animationsOff: boolean, animationsSlowdown: number }, from: number, to: number, velocity: number): NiriAnimation {
    // the fingers' release is not an animation the off switch turns off: it ends the same with the animations on or off
    const slowdown = Number.isFinite(config.animationsSlowdown) ? Math.max(config.animationsSlowdown, 0.001) : 1;
    return niriAnimation(config.animHorizontalViewMovement, "spring 1 800 0.0001", from, to, velocity, slowdown);
}

namespace NiriSnap {
    export interface Column { x: number, width: number }
    export interface Input {
        columns: Column[];
        viewWidth: number;
        gaps: number;
        center: "never" | "always" | "on-overflow";
        currentView: number;
        targetView: number;
    }
    export interface Result {
        column: number;
        view: number;
        retargeted: boolean;
    }

    function padding(input: Input, width: number) {
        return clamp((input.viewWidth - width) / 2, 0, input.gaps);
    }

    // niri's compute_new_view_offset, as a view position
    function fit(input: Input, curX: number, colX: number, width: number) {
        const viewWidth = input.viewWidth;
        if (viewWidth <= width) {
            return colX;
        }
        const pad = padding(input, width);
        const newX = colX - pad;
        const newRight = colX + width + pad;
        if (curX <= newX && newRight <= curX + viewWidth) {
            return curX;
        }
        const distLeft = Math.abs(curX - newX);
        const distRight = Math.abs((curX + viewWidth) - newRight);
        return distLeft <= distRight ? colX - pad : colX - (viewWidth - pad - width);
    }

    export function choose(input: Input): Result | null {
        const columns = input.columns;
        const n = columns.length;
        if (n === 0) {
            return null;
        }
        const w = input.viewWidth;
        const gaps = input.gaps;
        const centering = input.center === "always";
        const snaps: { view: number, column: number }[] = [];

        if (centering) {
            columns.forEach((c, i) => {
                snaps.push({ view: w <= c.width ? c.x : c.x - (w - c.width) / 2, column: i });
            });
        } else {
            const overflow = input.center === "on-overflow";
            const points = (c: Column, prev: Column|undefined, next: Column|undefined) => {
                const pad = padding(input, c.width);
                const center = w <= c.width ? c.x : c.x - (w - c.width) / 2;
                const isOverflowing = (adj: Column|undefined) => overflow && adj !== undefined && adj.width + 3 * gaps + c.width > w;
                return {
                    left: isOverflowing(next) ? center : c.x - pad,
                    right: isOverflowing(prev) ? center + w : c.x + c.width + pad,
                };
            };
            const leftmost = points(columns[0], undefined, columns[1]).left;
            const rightmost = points(columns[n - 1], columns[n - 2], undefined).right - w;
            snaps.push({ view: leftmost, column: 0 });
            snaps.push({ view: rightmost, column: n - 1 });
            columns.forEach((c, i) => {
                const p = points(c, columns[i - 1], columns[i + 1]);
                if (leftmost < p.left && p.left < rightmost) {
                    snaps.push({ view: p.left, column: i });
                }
                const right = p.right - w;
                if (leftmost < right && right < rightmost) {
                    snaps.push({ view: right, column: i });
                }
            });
        }
        snaps.sort((a, b) => a.view - b.view);
        let target = snaps[0];
        for (const snap of snaps) {
            if (Math.abs(snap.view - input.targetView) < Math.abs(target.view - input.targetView)) {
                target = snap;
            }
        }
        let column = target.column;
        if (!centering) {
            // focus the furthest column towards the direction of the gesture that is still entirely visible
            if (input.targetView >= input.currentView) {
                for (let i = column + 1; i < n; i++) {
                    const c = columns[i];
                    if (target.view + w < c.x + c.width + padding(input, c.width)) {
                        break;
                    }
                    column = i;
                }
            } else {
                for (let i = column - 1; i >= 0; i--) {
                    const c = columns[i];
                    if (c.x - padding(input, c.width) < target.view) {
                        break;
                    }
                    column = i;
                }
            }
        }
        // like niri, the animation starts over towards a target that does not show the column fully, without the velocity
        const c = columns[column];
        const fitted = centering && w > c.width ? c.x - (w - c.width) / 2 : fit(input, target.view, c.x, c.width);
        if (Math.abs(fitted - target.view) >= 1) {
            return { column: column, view: fitted, retargeted: true };
        }
        return { column: column, view: target.view, retargeted: false };
    }
}
