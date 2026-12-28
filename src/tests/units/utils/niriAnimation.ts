tests.register("niriAnimation and NiriSpring: invalid or infinite numbers stay finite", 1, () => {
    const finite = (a: NiriAnimation, label: string) => {
        Assert.assert(Number.isFinite(a.duration) && a.duration >= 0, { message: label + " duration " + a.duration });
        for (const t of [0, 0.001, 0.5, a.duration / 2]) {
            Assert.assert(Number.isFinite(a.value(t)), { message: label + " value at " + t });
        }
    };
    finite(niriAnimation("linear Inf", "linear 80", 0, 100, 0), "Inf");
    finite(niriAnimation("linear Infinity", "linear 80", 0, 100, 0), "Infinity");
    finite(niriAnimation("linear 1e999", "linear 80", 0, 100, 0), "overflow");
    finite(niriAnimation("spring 1 800 Infinity", "linear 80", 0, 100, 0), "spring Infinity");
    finite(niriAnimation("spring 1 800 0.0001", "off", 0, 100, 0, Infinity), "infinite slowdown");
    finite(niriAnimation("ease-out-cubic 1e999", "off", 0, 100, 0), "easing overflow");
    finite(niriAnimation("cubic-bezier 100 0.25 0.1 0.25 1e999", "linear 80", 0, 1, 0), "bezier overflow");
    finite(niriAnimation("linear 1000000000", "linear 80", 0, 100, 0), "too long");
    finite(niriAnimation("garbage", "garbage", 0, 100, 0), "bad fallback");

    for (const args of [
        [NaN, 100, 0, 1, 800, 0.0001],
        [0, Infinity, 0, 1, 800, 0.0001],
        [0, 100, NaN, 1, 800, 0.0001],
        [0, 100, 0, Infinity, 800, 0.0001],
        [0, 100, 0, 1, NaN, 0.0001],
        [0, 100, 0, 1, 800, NaN],
        [0, 100, 0, 0, 800, 0.0001],
        [0, 100, 0, 1, 800, 0],
    ] as [number, number, number, number, number, number][]) {
        const spring = new NiriSpring(...args);
        Assert.assert(Number.isFinite(spring.duration), { message: "spring duration " + spring.duration + " for " + JSON.stringify(args) });
        Assert.assert(Number.isFinite(spring.value(0.1)), { message: "spring value for " + JSON.stringify(args) });
    }
    const normal = new NiriSpring(0, 100, 50, 1, 800, 0.0001);
    Assert.assert(Number.isFinite(normal.duration) && normal.duration > 0, { message: "normal spring duration" });
});
